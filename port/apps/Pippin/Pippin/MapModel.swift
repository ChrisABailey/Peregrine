// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Combine
import CoreLocation
import PippinKit
import SwiftUI
import UIKit
import os

/// What the rider colors the calculated route by, on the route sheet.
enum RouteColoringChoice: String {
    case pathType
    case slope
}

/// The state that changes on every frame or camera step: the camera, the
/// frame, and the readouts drawn from it. Written only by `MapModel`.
///
/// Kept off `MapModel`'s own publisher because a presented `Menu` or sheet is
/// rebuilt whenever the view holding it is invalidated. Were these on
/// `MapModel`, every GPS step would re-run `MapScreen.body` and replace the
/// rows under a finger mid-tap. Views that draw this state read it through
/// `LiveMapReader`.
@MainActor
final class LiveMapState: ObservableObject {
    @Published fileprivate(set) var viewport: PPViewport?
    @Published fileprivate(set) var frame: PPFrame?
    @Published fileprivate(set) var underlay: PPUnderlay?
    @Published fileprivate(set) var mapBackground: CGColor?
    @Published fileprivate(set) var status: String = ""
    @Published fileprivate(set) var ownship: PPOwnship?
    @Published fileprivate(set) var trip: PPTrip?
    @Published fileprivate(set) var guidance: PPGuidance?
    @Published fileprivate(set) var courseDeviation: PPCourseDeviation?
}

/// View model for the map screen: the camera, the last rendered frame, and
/// the render loop between them.
///
/// Threading:
///   * `viewport` (the camera) lives on the main thread as an immutable value.
///     Gestures derive a new one and publish it.
///   * `PPMap` (pack, renderer, canvas) is touched only on `renderQueue`. It
///     takes a viewport and returns a `PPFrame` whose image is already a copy.
///   * At most one render is in flight at a time.
///
/// The `CADisplayLink` pauses itself when nothing is dirty; `setNeedsRender()`
/// wakes it. Three dirty flags exist because a frame does not depend only on
/// the camera: `needsRender` for camera moves, `contentDirty` for anything
/// else drawn (route edit, mode change), and `shipDirty` for a fix, which a
/// camera step serves because the ownship is a sprite. The "same viewport,
/// skip the render" shortcut is only valid when `contentDirty` is clear.
///
/// The base map is drawn into a guard band larger than the screen and kept at
/// rest, so a drag starts covered. During a pan or turn the band is redrawn
/// early, ahead of the finger, when the screen predicted one draw ahead nears
/// its edge; during a pinch a base draw over `liveRenderBudgetMs` hands the
/// gesture to the preview transform in `MapScreen` until settle.
@MainActor
final class MapModel: ObservableObject {
    /// The per-frame state, published separately so a frame redraws only the
    /// views that read it. See `LiveMapState`.
    let live = LiveMapState()

    /// The camera. Every writer (pan, pinch, twist, resize, moving-map answer)
    /// goes through this property, so the crosshair label and the location
    /// accuracy policy are refreshed from one setter rather than at each site.
    private(set) var viewport: PPViewport? {
        get { live.viewport }
        set {
            live.viewport = newValue
            if pickProfile != nil { refreshPickPlace() }
            reconsiderLocationAccuracy()
            if usesOpenWaters { followAisView() }
        }
    }
    /// The last finished frame, and the viewport it was drawn at.
    private(set) var frame: PPFrame? {
        get { live.frame }
        set { live.frame = newValue }
    }

    /// The map two zoom levels out, shown under the base so the screen past
    /// the guard band is soft rather than blank. Built when the loop is idle;
    /// see `pauseOrBuildUnderlay`.
    private(set) var underlay: PPUnderlay? {
        get { live.underlay }
        set { live.underlay = newValue }
    }

    /// The style's background colour, painted behind every layer. Kept when
    /// the underlay is dropped: a colour costs nothing to hold.
    private(set) var mapBackground: CGColor? {
        get { live.mapBackground }
        set { live.mapBackground = newValue }
    }
    private(set) var status: String {
        get { live.status }
        set { live.status = newValue }
    }

    #if DEBUG
    /// `-PPShowStats YES`. Read once at launch, and consulted before the
    /// per-frame readout is formatted at all: nothing draws it otherwise.
    static let showsStats = UserDefaults.standard.bool(forKey: "PPShowStats")
    #endif
    @Published private(set) var failure: String?

    /// Ownship position as of the last drawn frame (the render queue's answer).
    private(set) var ownship: PPOwnship? {
        get { live.ownship }
        set { live.ownship = newValue }
    }

    /// Trip computer readout as of the last frame, or nil outside GPS mode.
    /// Arrives on the frame because the trip computer is fed on the render queue.
    private(set) var trip: PPTrip? {
        get { live.trip }
        set { live.trip = newValue }
    }

    /// The next turn, or nil when there is no banner to draw: outside GPS
    /// mode, with no planned route, or past the destination. Arrives on the
    /// frame for the trip's reason — the state machine is fed on the render
    /// queue, where both feeds have already become one stream.
    private(set) var guidance: PPGuidance? {
        get { live.guidance }
        set {
            let shown = arrival.hidesGuidance ? nil : newValue
            live.guidance = shown
            updateRideActivity(shown, trip: trip)
            let button = Self.detourButton(for: shown)
            if button != detourButton { detourButton = button }
        }
    }

    /// The detour button under the turn banner, or nil. Published apart from
    /// `live` and only on change: a view rebuilt with every frame of the
    /// moving map drops taps.
    @Published private(set) var detourButton: DetourButton?

    private static func detourButton(for guidance: PPGuidance?) -> DetourButton? {
        guard let guidance else { return nil }
        if guidance.detourKind != .none {
            return DetourText.offer(turnAround: guidance.detourKind == .turnAround,
                                    extraMeters: guidance.detourExtraMeters,
                                    backMeters: guidance.detourBackMeters,
                                    units: DisplayUnits.shared.units)
        }
        return guidance.detouring ? DetourText.end : nil
    }

    /// The course deviation indicator for a straight-leg route, or nil outside
    /// GPS mode, with no such route, or past its last point.
    private(set) var courseDeviation: PPCourseDeviation? {
        get { live.courseDeviation }
        set { live.courseDeviation = arrival.hidesGuidance ? nil : newValue }
    }

    /// What the guidance says, out loud and in the hand (GD4). Not published:
    /// the alerts are an effect of a frame arriving, not state a view draws.
    private let alerts = TurnAlerts()

    /// The same events as notifications, while the app is in the background.
    private let notices = TurnNotifications()

    /// The next turn on the lock screen and Dynamic Island while following a
    /// route.
    private let rideActivity = RideActivity()

    /// The planned route's end has been reached on this ride. Background GPS
    /// stops for an arrived ride; cleared by a new route, a new recording or
    /// leaving GPS mode.
    private var arrivedRide = false

    /// Shows the arrived banner and clears the arrived route. Stays idle in a
    /// flavor that is not search-first, whose route stays on the map.
    private var arrival = Arrival() {
        didSet { if arrivalBanner != arrival.banner { arrivalBanner = arrival.banner } }
    }

    /// The "Arrived" banner, or nil. Replaces the turn banner while shown.
    @Published private(set) var arrivalBanner: ArrivalBanner?
    private var arrivalTask: Task<Void, Never>?

    /// Route changes sent to the render queue and not yet published. An
    /// arrival reported meanwhile is for a route already on its way out.
    private var routeChangesInFlight = 0

    /// The next `route` is the arrived one being cleared: the ride it ended
    /// stays arrived.
    private var routeClearedByArrival = false

    /// Counts arrived routes cleared from the map. An open route tool reads a
    /// change as its route having gone.
    @Published private(set) var arrivedRouteClears = 0

    /// The next `route` is a detour applied or ended on the current ride,
    /// which keeps its Live Activity: one cannot be started again until the
    /// app is in the foreground.
    private var routeContinuesRide = false

    /// The route on the map, or nil until one has been loaded or set. A
    /// snapshot taken on the render queue; see `PPRoute.h`.
    @Published private(set) var route: PPRoute? {
        didSet {
            if gpsMode && route != nil { notices.requestPermission() }
            // A changed route is a new ride: the old card goes, and the next
            // guidance snapshot starts a fresh one.
            if routeContinuesRide {
                routeContinuesRide = false
            } else {
                rideActivity.end()
            }
            if routeClearedByArrival {
                routeClearedByArrival = false
            } else if arrivedRide {
                arrivedRide = false
                ridingDidChange()
            }
            if route?.beachStretches.isEmpty == false { WindFeed.shared.refresh() }
            updateBeachWind()
            // The sidecar follows `routeStart`, which is fixed (no file) with
            // no route. Only a route going away removes it: an empty route
            // published before the saved one loads must not.
            if route?.exists != true {
                startReplanPending = false
                routeStart = .fixed
                if oldValue?.exists == true { saveRouteStart() }
            }
        }
    }

    /// Where the route's Start comes from, whether its ride has begun, and the
    /// End's search name. `.fixed` with no route. Kept beside `current.fvrte`.
    @Published private(set) var routeStart: RouteStartState = .fixed {
        didSet { if routeStart != oldValue { saveRouteStart() } }
    }

    /// The route is planned from the rider's position and its ride has not
    /// begun, which the GPS button marks with a ring.
    var startRingShown: Bool {
        StartRing.isShown(searchFirst: AppFlavor.current.searchFirst,
                          routeExists: route?.exists == true,
                          awaitsRide: routeStart.awaitsRide, gpsMode: gpsMode)
    }

    /// GPS mode is on and the route's Start rule is still to be applied: there
    /// is no fix, or a route change is in flight.
    private var startReplanPending = false

    /// A plan is in flight; bound to the sheet's spinner.
    @Published private(set) var isPlanning = false
    @Published private(set) var feedIsRunning = false

    /// Whether the receiver is currently in its coarse (battery-saving)
    /// tier. Shown on the `-PPShowStats` line; a tier change has no visible
    /// effect otherwise.
    var receiverIsCoarse: Bool { locationPolicy.current == .coarse }
    @Published private(set) var locationAuthorization: PPLocationAuthorization =
        .notDetermined

    /// GPS mode: the map follows the ship and the road snapper is on. Whether
    /// the chart also turns with the rider is `courseUp`.
    @Published private(set) var gpsMode = false { didSet { ridingDidChange() } }

    private static let launchPitchDegrees = UserDefaults.standard.double(forKey: "PPPitch")

    /// The tilt course-up following applies: `-PPPitch` if given, else the
    /// pack's `display.follow_pitch_deg`. Clamped to 45 by `PPViewport.pitched(_:)`.
    var followPitchDegrees: Double {
        Self.launchPitchDegrees > 0
            ? Self.launchPitchDegrees : renderer?.followPitchDegrees ?? 45
    }

    /// A drag in GPS mode flattens the chart until the last finger lifts:
    /// the pan arithmetic and the band are flat, and the next fix brings the
    /// camera back to the ship anyway.
    private var flattenedForDrag = false

    /// Course-up: the chart turns so the way ahead is up the screen, and the
    /// map recentres continuously. Remembered outside GPS mode so the next
    /// press of the GPS button comes up in the same state. Startup value is
    /// the pack's `movingmap.course_up`.
    @Published private(set) var courseUp = true

    /// The points on the map in document (and draw) order. A snapshot taken on
    /// the render queue. Sheets re-read a point from here after an edit rather
    /// than trusting what the editor typed; see `point(id:)`.
    @Published private(set) var points: [PPMapPoint] = []

    /// Whether the point overlay is drawn. Not a document property.
    @Published private(set) var pointsVisible = true

    /// The hints for the gestures that have no visible affordance.
    private var hints = MapHints()

    /// The document's embedded artwork, for the editor's symbol picker. Read
    /// once with the points; nothing adds artwork at runtime.
    @Published private(set) var pointSymbols: [PPPointSymbol] = []

    /// The extra fields the point document declares, in display order. Read
    /// once with the points.
    @Published private(set) var pointFields: [PPPointField] = []

    /// The point whose info sheet is up, or nil. Setting it also highlights
    /// the marker.
    @Published private(set) var selectedPoint: PPMapPoint?

    /// A transient message for the user. Separate from `status`, which every
    /// finished frame overwrites. See `MapNotice`.
    @Published private(set) var notice: MapNotice?
    private var noticeTask: Task<Void, Never>?

    /// A base draw slower than this stops live rendering during a pinch and
    /// leaves the preview transform to carry it until settle. 40 ms is two
    /// frames at 60 Hz. Pans and turns are governed by the band instead.
    private let liveRenderBudgetMs = 40.0

    private let renderer: Renderer?

    /// The pack's tide table, or nil when it carries none.
    var tide: PPTide? { renderer?.tide }

    private let renderQueue = DispatchQueue(
        label: "org.peregrine.Pippin.render", qos: .userInitiated)

    private var memoryWarning: NSObjectProtocol?
    private var windWatch: AnyCancellable?
    /// The overlay holds wind chevrons, so an empty update must still be sent.
    private var hasBeachWind = false
    private var link: CADisplayLink?
    private var needsRender = false
    private var renderInFlight = false
    private var gestureActive = false

    /// Something other than the camera changed the picture. Defeats the
    /// same-viewport shortcut in `tick()`.
    private var contentDirty = false

    /// A fix or a demo poll is waiting for the moving map's tick. The ship is
    /// a sprite, so a camera step serves it without drawing a frame.
    private var shipDirty = false

    /// Decides whether a fix is worth a frame. Stateful (remembers whether the
    /// ship was visible last time), so it is stored rather than made per fix.
    private var renderGate = RenderGate()

    /// Whether the scene is visible enough to draw.
    private var scenePolicy = ScenePolicy()

    #if DEBUG
    /// Frame and fix counters at each scene edge, for checking that drawing
    /// stops in the background while fixes keep arriving.
    private static let sceneLog = Logger(subsystem: "org.peregrine.Pippin", category: "scene")
    #endif

    /// The first frame after a return from the background is drawn exactly at
    /// the screen, with no band, before anything else.
    private var resumeFrameOwed = false

    /// Decides how hard the receiver should work. Stateful like `renderGate`.
    private var locationPolicy = LocationPolicy()

    /// The display link's rate by mode and the follow-frame threshold.
    private lazy var framePolicy = FramePolicy(
        followFPS: renderer?.followFramesPerSecond ?? FramePolicy.defaultFollowFPS,
        minMovePoints: renderer?.followMinMovePoints ?? FramePolicy.defaultMinMovePoints)

    /// The rate last handed to the display link, so it is set on a change only.
    private var appliedFrameRate: FramePolicy.Rate?

    /// The ownship symbol's reach in points; a launch-time constant from the pack.
    private var ownshipSymbolRadius: Double { renderer?.ownshipSymbolRadius ?? 0 }

    /// The phone's receiver. Nil until `startFeed()`, so the permission prompt
    /// does not appear at launch.
    private var locationSource: PPLocationSource?
    private var locationProxy: AnyObject?

    /// Clock for the demo feed. A live receiver pushes fixes and wakes the
    /// loop itself; a `ScriptedSource` has no thread and only emits when a
    /// render polls it, so the demo needs a timer to request those renders.
    /// Four ticks a second is enough for a 1 Hz track.
    private var demoTimer: Timer?
    private let demoPollInterval = 0.25

    /// `startFeed` has been called and not stopped. Distinct from
    /// `feedIsRunning`, which an authorization refusal clears. Makes a second
    /// `onAppear` a no-op.
    private var feedRequested = false

    /// `loadSavedRoute` / `loadPoints` have run. A second `onAppear` must not
    /// re-read the documents underneath an edit.
    private var routeLoaded = false
    private var pointsLoaded = false

    /// `recoverInterruptedRide` has run; a second `onAppear` must not.
    private var rideRecoveryChecked = false

    init() {
        var launchNotice: String?
        var layerSwitches: [MapLayerSwitch] = []
        // Runs on every exit, so a pack that failed to open shows no layers.
        defer {
            MapLayerState.shared.attach(layerSwitches) { [weak self] file, visible in
                self?.setLayer(file, visible: visible)
            }
        }
        guard let pack = ActivePack.url else {
            renderer = nil
            failure = "The data pack is missing from the app bundle."
            return
        }
        do {
            let map = try PPMap(dataPack: pack)
            let choices = MapLayerState.storedChoices()
            map.applyLayerChoices(off: choices.off, on: choices.on)
            layerSwitches = map.layers.map {
                MapLayerSwitch(file: $0.file, name: $0.name, visible: $0.isVisible)
            }
            launchNotice = Self.openInstalledCharts(on: map)
            // Document locations are a Foundation question, answered here.
            // When and in what order to write is the C++ store's business.
            map.setRouteDocumentURL(Self.routeDocumentURL())
            map.setPointsDocumentURL(Self.pointsDocumentURL())
            renderer = Renderer(map: map)
            alerts.amplitude = map.alertAmplitude
            WindFeed.shared.configure(map.wind)
            // `$forecast` fires before the property changes, so the new value
            // is passed through rather than read back.
            windWatch = WindFeed.shared.$forecast.dropFirst().sink { [weak self] forecast in
                self?.updateBeachWind(forecast)
            }
            aisFeed.deliver = { [weak self] frames in self?.pushAis(frames) }
            aisReceiver.deliverLines = { [weak self] lines, heard in
                self?.pushAis(lines: lines, heard: heard)
            }
            aisReceiver.deliverFix = { [weak self] fix in self?.receive(fix) }
            if aisTraffic, let renderer {
                renderQueue.async { renderer.setAisVisible(true) }
            }
            if receiverWanted { aisReceiver.start() }
            courseUp = renderer?.initialCourseUp ?? true
            // Centred on the pack with its zoom limits applied; no surface
            // until the view reports one.
            viewport = map.initialViewport()
        } catch {
            renderer = nil
            failure = error.localizedDescription
        }
        // Restore the stored symbol size before the first frame so the launch
        // does not flash the pack's default. Clamped in case the pack's step
        // list has shrunk since it was stored.
        setSymbolStep(UserDefaults.standard.integer(forKey: Self.symbolStepKey),
                      persist: false)
        startDisplayLink()
        #if DEBUG
        energy.update(following: gpsMode, recording: isRecording)
        // `-PPFollow YES`: enter GPS mode once the receiver has had time to
        // start, for unattended energy runs on a device. `-PPScale N` then
        // sets the chart to 1:N, after the zoom-out rule has had its say.
        if UserDefaults.standard.bool(forKey: "PPFollow") {
            DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak self] in
                guard let self else { return }
                self.setGpsMode(true)
                let scale = UserDefaults.standard.double(forKey: "PPScale")
                if scale > 0, let vp = self.viewport {
                    self.viewport = vp.moved(toCenter: vp.center, scaleDenominator: scale,
                                             rotationDegrees: vp.rotationDegrees)
                    self.setNeedsRender()
                }
            }
        }
        #endif
        if let launchNotice { post(launchNotice) }
        if renderer?.drawsCharts == true {
            attachChartDownloader()
            checkChartUpdatesIfDue()
        }
        rideActivity.endStale()
        // The Live Activity button and the notification action.
        DetourAction.apply = { [weak self] in self?.applyDetour() }
        // The cached base map is the only large allocation not currently
        // needed; dropping it costs one render.
        memoryWarning = NotificationCenter.default.addObserver(
            forName: UIApplication.didReceiveMemoryWarningNotification,
            object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated {
                    guard let self, let renderer = self.renderer else { return }
                    self.dropUnderlay()
                    self.renderQueue.async { renderer.invalidateBaseLayer() }
                }
            }
    }

    deinit {
        if let memoryWarning {
            NotificationCenter.default.removeObserver(memoryWarning)
        }
        link?.invalidate()
        demoTimer?.invalidate()
        noticeTask?.cancel()
    }

    // MARK: - View callbacks

    /// Recomputes the viewport for a new surface size and display scale. On
    /// the first layout the camera is placed at the pack's home view.
    func resize(to size: CGSize, scale: CGFloat) {
        guard let current = viewport, size.width > 0, size.height > 0 else { return }
        let hadSurface = current.hasSurface
        var next = current.resized(to: size, displayScale: scale)
        if !hadSurface { next = next.atHomeView() }
        viewport = next
        setNeedsRender()
    }

    // MARK: - Gestures (arithmetic is in PPViewport)

    func gestureBegan() {
        coast = nil
        gestureActive = true
        baseDrawsThisGesture = 0
        panVelocity = .zero
        turningThisGesture = false
        applyFrameRate()
    }

    /// The last finger lifted. A release faster than the pack's
    /// `fling_min_speed_pt` starts a coast, and the gesture lasts until it
    /// ends; there is no fling while following, where the next fix would pull
    /// the map straight back.
    func gestureEnded(releaseVelocity: CGVector? = nil) {
        if let v = releaseVelocity, !gpsMode, let renderer,
           let momentum = Momentum(velocity: v,
                                   decelerationRate: renderer.flingDecelerationRate,
                                   minSpeed: renderer.flingMinSpeedPoints) {
            coast = Coast(momentum, start: CACurrentMediaTime())
            turningThisGesture = false
            setNeedsRender()
            return
        }
        endGesture()
    }

    /// True while a fling is coasting.
    var isCoasting: Bool { coast != nil }

    /// Stops a coast where it is. The touch that called this is spent on
    /// stopping; see `MapGestureView.CoastStopRecognizer`.
    func stopCoast() {
        guard coast != nil else { return }
        coast = nil
        endGesture()
    }

    private func endGesture() {
        gestureActive = false
        panVelocity = .zero
        turningThisGesture = false
        if flattenedForDrag {
            flattenedForDrag = false
            applyPitch()
        }
        applyFrameRate()
        // Settle frame: replace whatever the preview transform was showing.
        setNeedsRender()
    }

    /// Moves a running coast to the display link's time. Each step is a pan,
    /// so it is rotation-aware and leads the band like a drag. Stops when the
    /// speed has decayed or the centre clamp at the pack's edge bites.
    private func advanceCoast() {
        guard var running = coast else { return }
        guard !gpsMode, let before = viewport else { stopCoast(); return }
        let step = running.step(at: CACurrentMediaTime())
        coast = running
        pan(by: CGSize(width: step.delta.dx, height: step.delta.dy),
            velocity: step.velocity)
        if let after = viewport {
            let was = after.point(forGeo: before.center)
            let now = after.point(forGeo: after.center)
            let applied = CGVector(dx: was.x - now.x, dy: was.y - now.y)
            if Momentum.clampBit(requested: step.delta, applied: applied) {
                stopCoast()
                return
            }
        }
        if step.finished { stopCoast() }
    }

    /// Pans the content by `translation` in points. `velocity` is the finger's,
    /// in points per second; the band is drawn ahead of it.
    func pan(by translation: CGSize, velocity: CGVector = .zero) {
        panVelocity = velocity
        if gestureActive, !flattenedForDrag, viewport?.pitchDegrees ?? 0 > 0 {
            flattenedForDrag = true
            applyPitch()
        }
        guard let current = viewport else { return }
        viewport = current.panned(
            by: CGVector(dx: translation.width, dy: translation.height))
        setNeedsRender()
    }

    /// Zooms by `factor` (> 1 is in), keeping the position under `anchor` fixed.
    func zoom(by factor: CGFloat, about anchor: CGPoint) {
        guard let current = viewport else { return }
        viewport = current.zoomed(by: Double(factor),
                                  about: current.flatPoint(forScreen: anchor))
        setNeedsRender()
    }

    /// Rotates by `degrees` clockwise since the last callback, keeping the
    /// position under `anchor` fixed. Ignored in GPS mode, where the camera
    /// owns the rotation.
    func rotate(by degrees: CGFloat, about anchor: CGPoint) {
        guard !gpsMode, let current = viewport else { return }
        viewport = current.rotated(by: Double(degrees), about: anchor)
        if gestureActive { turningThisGesture = true }
        setNeedsRender()
    }

    // MARK: - Position feed

    /// Starts the position feed: the recorded demo ride when `-PPDemoFeed YES`
    /// is passed to a DEBUG build, otherwise the phone's receiver. Starting
    /// the feed does not make the map follow it; see `setGpsMode`.
    func startFeed() {
        guard renderer != nil, !feedRequested else { return }
        feedRequested = true
        // Replay is DEBUG only. Release packs do not carry the recorded ride
        // (`stage_data.py --release`).
        #if DEBUG
        if UserDefaults.standard.bool(forKey: "PPDemoFeed") {
            onRenderQueue({ $0.startDemoFeed() }) { model, result in
                switch result {
                case .success:
                    model.feedIsRunning = true
                    model.startDemoTimer()
                    model.setShipDirty()
                case .failure(let error):
                    model.feedRequested = false
                    model.failure = error.localizedDescription
                }
            }
            return
        }
        #endif

        let source = PPLocationSource()
        let proxy = LocationProxy(
            onFix: { [weak self] fix in self?.receivePhoneFix(fix) },
            onAuthorization: { [weak self] auth in self?.receive(auth) },
            onHeading: { [weak self] degrees in self?.receiveCompass(degrees) },
            onFailure: { [weak self] error in
                // Non-fatal. `PPLocationSource` already swallows
                // kCLErrorLocationUnknown.
                self?.status = error.localizedDescription
            })
        // The source holds its delegate weakly; keep the proxy alive here.
        locationProxy = proxy
        source.delegate = proxy
        source.allowsBackgroundUpdates = hasBackgroundJob
        locationSource = source
        updateCompass()
        locationAuthorization = source.authorization
        source.start()
        feedIsRunning = true
    }

    // MARK: - GPS mode

    /// Toggles GPS mode. Entering asks the map to follow; leaving asks it to
    /// stop and unwind the chart to north.
    func toggleGpsMode() {
        guard renderer != nil else { return }
        setGpsMode(!gpsMode)
    }

    func setGpsMode(_ on: Bool) {
        guard let renderer, on != gpsMode else { return }
        if on {
            stopCoast()
            // Request full accuracy first: the receiver may have been idling
            // coarse, and GNSS warm-up starts from this call.
            demandFullAccuracy()
            // A denied receiver is reported at the moment it is needed, not
            // at launch.
            if !feedIsRunning && locationAuthorization != .authorized {
                post(Self.authorizationNotice(locationAuthorization))
                return
            }
            applyZoomOutRule()
        }
        gpsMode = on
        applyPitch()
        renderQueue.async { renderer.setGpsMode(on) }
        // Asked when there is a route to be guided along, not at launch;
        // `route`'s observer covers a route planned while following.
        if on && route != nil { notices.requestPermission() }
        if on {
            beginRideFromStart()
        } else {
            notices.clear()
            rideActivity.end()
            arrivedRide = false
            startReplanPending = false
            handleArrival(.gpsOff)
        }
        // Mode change without a camera move.
        setContentDirty()
    }

    /// Applies the route's start rule as guidance begins: a Start at the
    /// rider's position not yet ridden is replaced by the fix and replanned,
    /// or by the first fix when there is none yet. While a route change is in
    /// flight `route` and `routeStart` are the ones being replaced, so the
    /// rule waits for it to land. `arrived` is a fix just received, which
    /// `currentLocation` shows only after the next frame.
    private func beginRideFromStart(at arrived: PPGeoPoint? = nil) {
        startReplanPending = routeChangesInFlight > 0
        guard !startReplanPending, let route, route.exists else { return }
        let fix = arrived ?? currentLocation
        switch routeStart.actionOnGpsOn(hasFix: fix != nil) {
        case .none:
            break
        case .waitForFix:
            startReplanPending = true
        case .replan:
            if let fix { replanStart(from: fix) }
        }
    }

    /// Moves waypoint 0 to `fix` and replans under the route's own options;
    /// the route is then started.
    private func replanStart(from fix: PPGeoPoint) {
        startReplanPending = false
        guard let route, route.exists, let first = route.waypoints.first else { return }
        var waypoints = route.waypoints
        waypoints[0] = PPWaypoint(label: first.label, coordinate: fix)
        setRoute(waypoints: waypoints, profile: route.profile, beachUse: route.beachUse,
                 avoidHills: route.avoidHills, start: routeStart.afterReplan)
    }

    /// The start state saved beside the route document; fixed when the
    /// flavor does not plan from the rider's position or nothing is saved.
    private static func savedRouteStart() -> RouteStartState {
        guard AppFlavor.current.searchFirst, let document = routeDocumentURL() else {
            return .fixed
        }
        return RouteStartState.read(from: RouteStartState.sidecarURL(for: document))
    }

    /// Writes the start state beside the route document, or removes it when
    /// there is no route or the start is fixed and started with no End name,
    /// which is what a missing sidecar means.
    private func saveRouteStart() {
        guard AppFlavor.current.searchFirst,
              let document = Self.routeDocumentURL() else { return }
        let sidecar = RouteStartState.sidecarURL(for: document)
        if route?.exists == true && routeStart != .fixed {
            try? routeStart.write(to: sidecar)
        } else {
            try? FileManager.default.removeItem(at: sidecar)
        }
    }

    /// Tilts the camera while following course-up and flattens it otherwise.
    /// North-up following is flat, and so is every view in an app flavor
    /// that does not tilt. A pick is flat even while following: its
    /// crosshair reads the flat centre.
    private func applyPitch() {
        guard let current = viewport else { return }
        let tilted = AppFlavor.current.tiltsWhileFollowing
            && gpsMode && courseUp && pickProfile == nil && !flattenedForDrag
        let pitch = tilted ? followPitchDegrees : 0
        guard current.pitchDegrees != pitch else { return }
        viewport = current.pitched(pitch)
        setNeedsRender()
    }

    // MARK: - Riding state

    /// Whether anything needs fixes with the app in the background: a
    /// recording, or following a route that has not been arrived.
    private var hasBackgroundJob: Bool {
        isRecording || (gpsMode && !arrivedRideIsOver)
    }

    /// The route was arrived and its clear, if any, has been written. Until
    /// then the receiver keeps the app from being suspended.
    private var arrivedRideIsOver: Bool { arrivedRide && !arrival.isClearing }

    /// Following or recording started or stopped, or the route was arrived.
    private func ridingDidChange() {
        updateCompass()
        updateIdleTimer()
        locationSource?.allowsBackgroundUpdates = hasBackgroundJob
        reconsiderLocationAccuracy()
        applyFrameRate()
        #if DEBUG
        energy.update(following: gpsMode, recording: isRecording)
        #endif
    }

    #if DEBUG
    /// The per-ride energy log, Debug builds only. Frames are the render
    /// loop's own counters; see `EnergyRecorder`.
    private lazy var energy = EnergyRecorder { [weak self] in
        guard let self else { return EnergyCounters() }
        return EnergyCounters(frames: self.baseDraws + self.baseHits,
                              baseDraws: self.baseDraws,
                              cacheHits: self.baseHits,
                              fixes: self.fixCount)
    }
    #endif

    // MARK: - Auto-Lock

    /// Keeps the screen awake while following, so the moving map stays in
    /// view. Recording alone does not: fixes reach the recorder in the
    /// background, and a lit screen in a pocket costs more than the receiver.
    /// The flag only binds while the app is frontmost, so nothing needs
    /// unwinding on a scene-phase change. Low Power Mode overrides it.
    private func updateIdleTimer() {
        let keepAwake = gpsMode
        guard UIApplication.shared.isIdleTimerDisabled != keepAwake else { return }
        UIApplication.shared.isIdleTimerDisabled = keepAwake
    }

    // MARK: - Compass

    /// The compass button. In GPS mode it toggles course-up. Otherwise it is
    /// on screen only because the user rotated the map, and it returns the
    /// chart to north without changing `courseUp`.
    func toggleCompass() {
        guard renderer != nil else { return }
        if gpsMode {
            setCourseUp(!courseUp)
        } else {
            returnToNorth()
        }
    }

    func setCourseUp(_ on: Bool) {
        guard let renderer, on != courseUp else { return }
        courseUp = on
        renderQueue.async { renderer.setCourseUp(on) }
        applyPitch()
        setContentDirty()
    }

    /// Slews the chart back to north using the same machinery as leaving GPS mode.
    func returnToNorth() {
        guard let renderer else { return }
        renderQueue.async { renderer.requestNorthUp() }
        setContentDirty()
    }

    /// Screen angle of north in degrees clockwise from up. This is the chart's
    /// own rotation, not its negative: `rotationDegrees` turns the content
    /// clockwise and carries north (screen angle 0) round with it.
    var northScreenAngleDegrees: Double { viewport?.rotationDegrees ?? 0 }

    /// Whether the chart is rotated by more than half a degree. The camera
    /// already collapses anything under a tenth to zero; the wider threshold
    /// keeps the compass from flickering on rounding.
    var isChartTurned: Bool {
        guard let rotation = viewport?.rotationDegrees else { return false }
        return rotation > 0.5 && rotation < 359.5
    }

    /// On entry to GPS mode, widens the scale until both the ship and the
    /// route's start are visible. Runs once, not per frame. Skipped when there
    /// is no route or no fix yet.
    private func applyZoomOutRule() {
        guard let vp = viewport, vp.hasSurface,
              let ship = ownship?.coordinate,
              let start = route?.waypoints.first?.coordinate
        else { return }
        let widened = vp.widened(toShow: start, from: ship)
        guard !widened.isEquivalent(to: vp) else { return }
        viewport = widened
        setNeedsRender()
    }

    /// Shows a notice and clears it after a delay. A notice that is also a
    /// button stays up longer so it can be read and reached.
    private func post(_ notice: MapNotice) {
        self.notice = notice
        noticeTask?.cancel()
        let seconds = notice.opensSettings ? 16.0 : 8.0
        noticeTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled else { return }
            self?.notice = nil
        }
    }

    func post(_ text: String) { post(MapNotice(text: text)) }

    /// The notice for a missing ownship. Denied/restricted is the only
    /// actionable state, so only that one opens Settings.
    private static func authorizationNotice(
        _ authorization: PPLocationAuthorization
    ) -> MapNotice {
        switch authorization {
        case .denied, .restricted:
            return MapNotice(
                text: "Location is off for \(AppName.display). "
                    + "Tap to open Settings.",
                opensSettings: true)
        default:
            return MapNotice(text: "Waiting for location…")
        }
    }

    /// Runs the compass while following with the map on screen; it aims the
    /// course-up map until the first GPS course at riding speed.
    private func updateCompass() {
        guard let source = locationSource else { return }
        let on = gpsMode && scenePolicy.draws
        if on { source.interfaceOrientation = Self.interfaceOrientation() }
        source.headingUpdatesEnabled = on
    }

    private func receiveCompass(_ degrees: Double) {
        guard let renderer, gpsMode else { return }
        // iPad rotates; the reading after a rotation is turned to the new top.
        locationSource?.interfaceOrientation = Self.interfaceOrientation()
        renderQueue.async { renderer.push(compassHeading: degrees) }
        setShipDirty()
    }

    private static func interfaceOrientation() -> PPInterfaceOrientation {
        let scene = UIApplication.shared.connectedScenes
            .compactMap { $0 as? UIWindowScene }.first
        switch scene?.effectiveGeometry.interfaceOrientation {
        case .portraitUpsideDown: return .portraitUpsideDown
        case .landscapeLeft: return .landscapeLeft
        case .landscapeRight: return .landscapeRight
        default: return .portrait
        }
    }

    private func receive(_ fix: PPFix) {
        guard let renderer else { return }
        // Every fix is forwarded: the heading resolver, trip computer and
        // recorder all need the full history. Only the frame is gated.
        if scenePolicy.draws {
            renderQueue.async { renderer.push(fix) }
        } else {
            // No frame will carry this fix's events, so they are drained here.
            renderQueue.async { [weak self] in
                renderer.push(fix)
                let events = renderer.takeGuidanceEvents()
                let guidance = renderer.currentGuidance()
                let trip = renderer.currentTrip()
                Task { @MainActor in
                    self?.deliver(events)
                    self?.updateRideActivity(guidance, trip: trip)
                    self?.noticeDetour(guidance)
                }
            }
        }
        fixCount += 1
        if startReplanPending, gpsMode, fix.hasPosition { beginRideFromStart(at: fix.coordinate) }
        if renderIsWorthIt(for: fix) { setShipDirty() }
        reconsiderLocationAccuracy(for: fix)
    }

    /// Where the ship would be drawn, and on what surface. A nil point means
    /// the question cannot be asked (no position or no surface); callers
    /// treat that as the expensive case.
    private func shipPosition(for fix: PPFix?) -> (point: CGPoint?, surface: CGSize) {
        guard let fix, fix.hasPosition, let vp = viewport, vp.hasSurface else {
            return (nil, .zero)
        }
        return (vp.point(forGeo: fix.coordinate), vp.sizeInPoints)
    }

    /// Asks `RenderGate` whether this fix deserves a frame. Projects the raw
    /// fix, which is correct outside GPS mode (the snapper only runs while
    /// following); inside GPS mode the gate answers true before looking.
    private func renderIsWorthIt(for fix: PPFix) -> Bool {
        let ship = shipPosition(for: fix)
        return renderGate.shouldRender(
            shipAt: ship.point,
            inSurface: ship.surface,
            symbolRadius: CGFloat(ownshipSymbolRadius),
            following: gpsMode,
            recording: isRecording)
    }

    // MARK: - Receiver accuracy policy

    /// Re-evaluates the accuracy policy and tells the receiver. Called on
    /// every fix, every camera move, every riding change and every scene
    /// edge; costs one projection and no queue hop. No-op for the demo feed,
    /// which has no receiver.
    private func reconsiderLocationAccuracy(for fix: PPFix? = nil) {
        guard let source = locationSource else { return }
        let ship = shipPosition(for: fix ?? source.lastFix)
        let wanted = locationPolicy.accuracy(
            shipAt: ship.point,
            inSurface: ship.surface,
            following: gpsMode,
            recording: isRecording,
            inBackground: !scenePolicy.draws,
            arrived: arrivedRideIsOver)
        switch wanted {
        case .navigation: source.accuracyMode = .navigation
        case .coarse: source.accuracyMode = .coarse
        case .stopped: source.accuracyMode = .stopped
        }
    }

    /// Forces navigation accuracy immediately. Called before entering GPS
    /// mode or starting a recording, since GNSS warm-up can take tens of
    /// seconds and must not wait for the next fix.
    private func demandFullAccuracy() {
        locationPolicy.demandNavigation()
        locationSource?.accuracyMode = .navigation
    }

    private func receive(_ authorization: PPLocationAuthorization) {
        locationAuthorization = authorization
        // Denied is not reported as a failure; the GPS button says so when pressed.
        if authorization != .authorized { feedIsRunning = false }
    }

    func stopFeed() {
        locationSource?.stop()
        locationSource = nil
        locationProxy = nil
        demoTimer?.invalidate()
        demoTimer = nil
        // The scripted source is polled by every render, so it must be
        // stopped on the C++ side too.
        if let renderer { renderQueue.async { renderer.stopDemoFeed() } }
        feedIsRunning = false
        feedRequested = false
    }

    private func startDemoTimer() {
        demoTimer?.invalidate()
        let timer = Timer(timeInterval: demoPollInterval, repeats: true) {
            [weak self] _ in
            MainActor.assumeIsolated { self?.setShipDirty() }
        }
        // `.common` so the timer keeps firing while a gesture is tracking.
        RunLoop.main.add(timer, forMode: .common)
        demoTimer = timer
    }

    // MARK: - Recording state

    /// Whether a ride is being written. The model's copy drives the UI and is
    /// set before the queue hop; `PPMap`'s copy drives the file.
    @Published private(set) var isRecording = false { didSet { ridingDidChange() } }

    /// Points written so far, refreshed while the sheet is open.
    @Published private(set) var recordedPointCount = 0

    /// The rides on disk, newest first. Re-read when the sheet opens and
    /// after a recording stops.
    @Published private(set) var rides: [RecordedRide] = []

    /// The file being written, kept out of `rides` so the sheet does not list
    /// it twice. It joins the list when recording stops, or on the next
    /// launch if the app never got to stop.
    private var recordingURL: URL?

    // MARK: - Render-queue round trips

    /// Runs `work` on the render queue and hands what it returns to `then` on
    /// the main actor. The hop, the weak capture and the guard are the same
    /// at every call site, so only the two closures are written out. `then`
    /// takes the model rather than capturing it, which is what keeps the
    /// escaping closure from holding it alive.
    private func onRenderQueue<T>(
        _ work: @escaping (Renderer) -> T,
        then: @escaping @MainActor (MapModel, T) -> Void
    ) {
        guard let renderer else { return }
        renderQueue.async { [weak self] in
            let result = work(renderer)
            Task { @MainActor in
                guard let self else { return }
                then(self, result)
            }
        }
    }

    /// The shape of the four route mutators: one renderer call returning the
    /// new route, published with a redraw. `planning` brackets the round trip
    /// with the sheet's spinner; `then` is for what a particular mutator does
    /// once the route is on screen.
    private func publishRoute(planning: Bool = false,
                              _ body: @escaping (Renderer) -> PPRoute,
                              then: (@MainActor (MapModel) -> Void)? = nil) {
        guard renderer != nil else { return }
        if planning { isPlanning = true }
        routeChangeRequested()
        onRenderQueue(body) { model, route in
            model.routeChangesInFlight -= 1
            if planning { model.isPlanning = false }
            model.route = route
            model.setContentDirty()
            then?(model)
            if model.startReplanPending && model.gpsMode { model.beginRideFromStart() }
        }
    }

    /// Called as a route change is sent to the render queue. A clear owed to
    /// an arrival is dropped here rather than when the change is published,
    /// or it could be queued behind the new route and delete it.
    private func routeChangeRequested() {
        routeChangesInFlight += 1
        handleArrival(.anotherRoute)
    }

    // MARK: - Route

    /// Sends the overlay a wind chevron mark for each of the route's beach
    /// stretches, from the forecast hour the rider reaches it; the same
    /// sample the route sheet names.
    private func updateBeachWind() { updateBeachWind(WindFeed.shared.forecast) }

    private func updateBeachWind(_ forecast: PPWindForecast?) {
        let settings = WindFeed.shared.settings
        var marks: [PPBeachWindMark] = []
        if let route, route.isCalculated, let settings, let forecast {
            for (index, stretch) in route.beachStretches.enumerated()
            where stretch.headingDegrees.isFinite {
                guard let sample = forecast.sample(at: stretch.enterTime) else { continue }
                marks.append(PPBeachWindMark(
                    stretch: index,
                    towardDegrees: sample.fromDegrees + 180,
                    alongMetersPerSecond: sample.tailwind(heading: stretch.headingDegrees),
                    seawardDegrees: settings.seaward(heading: stretch.headingDegrees)))
            }
        }
        guard !marks.isEmpty || hasBeachWind else { return }
        hasBeachWind = !marks.isEmpty
        let warnAt = settings?.alongWarnMetersPerSecond ?? 0
        onRenderQueue({ $0.setBeachWind(marks, warnAt: warnAt) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// Reads `Documents/current.fvrte` and replans it. Called once from the
    /// screen's `onAppear`. Runs on the render queue because the plan is not
    /// stored in the document.
    func loadSavedRoute() {
        guard renderer != nil, !routeLoaded else { return }
        routeLoaded = true
        onRenderQueue({ $0.loadSavedRoute() }) { model, result in
            switch result {
            case .success(let route):
                // An empty route is a first launch, not an error.
                guard route.exists else { return }
                model.route = route
                model.routeStart = Self.savedRouteStart()
                model.setContentDirty()
            case .failure(let error):
                model.status = error.localizedDescription
            }
        }
    }

    /// The route has a line a watch or chartplotter could follow: two stops,
    /// and roads planned unless the legs are straight.
    var routeExportsGpx: Bool {
        guard let route, route.waypoints.count >= 2 else { return false }
        return route.isStraight || route.isCalculated
    }

    /// Writes the current route as `<title>.gpx` in the temporary directory
    /// and hands back the share payload; nil with the reason posted on failure.
    func exportRouteGpx(title: String, done: @escaping @MainActor (SharePayload?) -> Void) {
        guard renderer != nil else { done(nil); return }
        let url = RouteShare.temporaryURL(title: title, ext: "gpx")
        onRenderQueue({ $0.writeRoute(toGpxURL: url, name: title) }) { model, result in
            switch result {
            case .success:
                done(SharePayload(items: [url], subject: title))
            case .failure(let error):
                model.post("Route not exported: \(error.localizedDescription)")
                done(nil)
            }
        }
    }

    /// Makes a shared `.fvrte` the current route. `done` is told whether it
    /// took; a refused file posts its reason.
    func importRoute(from url: URL, done: @escaping @MainActor (Bool) -> Void) {
        guard renderer != nil else { done(false); return }
        isPlanning = true
        routeChangeRequested()
        onRenderQueue({ $0.importRoute(from: url) }) { model, result in
            model.routeChangesInFlight -= 1
            model.isPlanning = false
            switch result {
            case .success(let route):
                model.route = route
                // A received route starts where its sender put it.
                model.routeStart = .fixed
                model.setContentDirty()
                done(true)
            case .failure(let error):
                model.post(error.localizedDescription)
                done(false)
            }
        }
    }

    /// Replaces the waypoints, replans, and writes the document. `isPlanning`
    /// covers the round trip. A non-nil `start` becomes the route's start
    /// state once the route is published; nil keeps the current one.
    func setRoute(waypoints: [PPWaypoint], profile: String,
                  start: RouteStartState? = nil) {
        publishRoute(planning: true,
                     { $0.setRoute(waypoints: waypoints, profile: profile) },
                     then: { $0.routePlanned(start: start) })
    }

    /// As above, also setting the route's beach use.
    func setRoute(waypoints: [PPWaypoint], profile: String, beachUse: PPBeachUse) {
        publishRoute(planning: true,
                     { $0.setRoute(waypoints: waypoints, profile: profile,
                                   beachUse: beachUse) },
                     then: { $0.offerWaypointHint() })
    }

    /// As above, also setting whether the route avoids hills.
    func setRoute(waypoints: [PPWaypoint], profile: String, beachUse: PPBeachUse,
                  avoidHills: Bool, start: RouteStartState? = nil) {
        publishRoute(planning: true,
                     { $0.setRoute(waypoints: waypoints, profile: profile,
                                   beachUse: beachUse, avoidHills: avoidHills) },
                     then: { $0.routePlanned(start: start) })
    }

    /// A planned route is on the map: records its start state and offers the
    /// drag hint. A Start awaiting the ride that lands while GPS mode is
    /// already on (Go Now racing its own plan, or an edit mid-ride) begins
    /// the ride at once rather than waiting for the next GPS toggle.
    private func routePlanned(start: RouteStartState?) {
        if let start, route?.exists == true {
            routeStart = start
            if gpsMode && start.awaitsRide { beginRideFromStart() }
        }
        offerWaypointHint()
    }

    /// Offers the drag hint on a route the rider just planned. Not on the one
    /// restored at launch: that arrives while the first frame and its notices
    /// are still landing, and it would go unread. A single stop has nothing
    /// worth dragging.
    private func offerWaypointHint() {
        guard let route, route.exists, route.waypoints.count >= 2,
              let hint = hints.dragWaypoint() else { return }
        post(hint)
    }

    func clearRoute() {
        publishRoute { $0.clearRoute() }
    }

    // MARK: - Dragging a route waypoint

    /// The waypoint label the finger has hold of, or nil. While set, the
    /// gesture view does not pan, zoom or rotate.
    @Published private(set) var draggingWaypoint: String?

    /// Latest drag position waiting for the render queue. Touch events arrive
    /// at up to 120 Hz and each hop also replans and draws, so only the
    /// newest position is kept.
    private var pendingDragPoint: CGPoint?
    private var dragHopInFlight = false

    /// Hit-tests and grabs the waypoint under `screenPoint` in one hop, and
    /// reports on the main thread whether one was found. The gesture needs
    /// the answer: a miss must let the map pan, a hit must not.
    func grabRouteWaypoint(at screenPoint: CGPoint,
                           then handle: @escaping (Bool) -> Void) {
        guard let renderer, let vp = viewport, route?.exists == true else {
            handle(false)
            return
        }
        let tolerance = renderer.routeWaypointHitTolerance
        let flat = vp.flatPoint(forScreen: screenPoint)
        onRenderQueue({ renderer -> String? in
            guard let label = renderer.routeWaypointLabel(near: flat,
                                                          in: vp,
                                                          tolerance: tolerance),
                  renderer.beginRouteWaypointDrag(label, at: flat, in: vp)
            else { return nil }
            return label
        }) { model, grabbed in
            model.draggingWaypoint = grabbed
            if grabbed != nil {
                // The route under the finger is being edited.
                model.handleArrival(.anotherRoute)
                // Highlight halo; overlay-only pass.
                model.setContentDirty()
            }
            handle(grabbed != nil)
        }
    }

    /// Records the finger's position. Cheap to call at touch rate.
    func dragRouteWaypoint(to screenPoint: CGPoint) {
        guard draggingWaypoint != nil else { return }
        pendingDragPoint = screenPoint
        pumpWaypointDrag()
    }

    private func pumpWaypointDrag() {
        guard !dragHopInFlight, let point = pendingDragPoint,
              renderer != nil, let vp = viewport else { return }
        pendingDragPoint = nil
        dragHopInFlight = true
        let flat = vp.flatPoint(forScreen: point)
        onRenderQueue({ $0.dragRouteWaypoint(to: flat, in: vp) }) { model, _ in
            model.dragHopInFlight = false
            model.setContentDirty()
            model.pumpWaypointDrag()
        }
    }

    /// Ends the drag: replan, write, and publish the committed route. Any
    /// pending move is dropped; `EndDrag` commits the release position itself.
    func dropRouteWaypoint(at screenPoint: CGPoint) {
        guard draggingWaypoint != nil else { return }
        hints.waypointWasDragged()
        // A dragged Start is a place now, not the rider's position; a dragged
        // End is named by the road under it, not by the search that set it.
        if draggingWaypoint == route?.waypoints.first?.label {
            routeStart = routeStart.withFixedStart
        } else if draggingWaypoint == route?.waypoints.last?.label {
            routeStart = routeStart.withoutDestination
        }
        draggingWaypoint = nil
        pendingDragPoint = nil
        guard let vp = viewport else { return }
        let flat = vp.flatPoint(forScreen: screenPoint)
        publishRoute(planning: true) {
            $0.endRouteWaypointDrag(at: flat, in: vp)
        }
    }

    /// Cancels the drag (phone call, system gesture, backgrounding). The
    /// waypoint returns to where it was and nothing is written.
    func cancelRouteWaypointDrag() {
        guard draggingWaypoint != nil else { return }
        draggingWaypoint = nil
        pendingDragPoint = nil
        publishRoute { $0.cancelRouteWaypointDrag() }
    }

    // MARK: - Dragging a pin

    /// The id of the pin the finger has hold of, or nil.
    @Published private(set) var draggingPoint: Int64?

    /// Latest pin drag position waiting for the render queue; coalesced like
    /// `pendingDragPoint`.
    private var pendingPointDrag: CGPoint?
    private var pointDragHopInFlight = false

    /// Hit-tests and grabs the pin under `screenPoint` in one hop, and
    /// reports on the main thread whether one was found. Hidden pins are not
    /// grabbed.
    func grabPoint(at screenPoint: CGPoint,
                   then handle: @escaping (Bool) -> Void) {
        guard renderer != nil, pointsVisible, let vp = viewport else {
            handle(false)
            return
        }
        let flat = vp.flatPoint(forScreen: screenPoint)
        onRenderQueue({ renderer -> Int64? in
            guard let hit = renderer.point(near: flat, in: vp),
                  renderer.beginPointDrag(hit.pointId, at: flat, in: vp)
            else { return nil }
            return hit.pointId
        }) { model, grabbed in
            model.draggingPoint = grabbed
            if grabbed != nil { model.setContentDirty() }
            handle(grabbed != nil)
        }
    }

    /// Records the finger's position. Cheap to call at touch rate.
    func dragPoint(to screenPoint: CGPoint) {
        guard draggingPoint != nil else { return }
        pendingPointDrag = screenPoint
        pumpPointDrag()
    }

    private func pumpPointDrag() {
        guard !pointDragHopInFlight, let point = pendingPointDrag,
              renderer != nil, let vp = viewport else { return }
        pendingPointDrag = nil
        pointDragHopInFlight = true
        let flat = vp.flatPoint(forScreen: point)
        onRenderQueue({ $0.dragPoint(to: flat, in: vp) }) { model, _ in
            model.pointDragHopInFlight = false
            model.setContentDirty()
            model.pumpPointDrag()
        }
    }

    /// Ends the drag at the release position, writes the document, and
    /// re-reads the set. The selection is left as it was before the grab.
    func dropPoint(at screenPoint: CGPoint) {
        guard draggingPoint != nil else { return }
        draggingPoint = nil
        pendingPointDrag = nil
        guard let vp = viewport else {
            cancelPointDrag()
            return
        }
        let flat = vp.flatPoint(forScreen: screenPoint)
        let keep = selectedPoint?.pointId ?? 0
        mutatePoints {
            _ = $0.endPointDrag(at: flat, in: vp)
            return keep
        }
    }

    /// Cancels the drag; the pin returns to where it was and nothing is
    /// written.
    func cancelPointDrag() {
        guard draggingPoint != nil else { return }
        draggingPoint = nil
        pendingPointDrag = nil
        onRenderQueue({ $0.cancelPointDrag() }) { model, _ in
            model.setContentDirty()
        }
    }

    // MARK: - Points

    /// Reads the user's point set, seeding it from the pack on first launch.
    /// Called once from the screen's `onAppear`.
    func loadPoints() {
        guard renderer != nil, !pointsLoaded else { return }
        pointsLoaded = true
        onRenderQueue({ renderer in
            (result: renderer.loadPoints(),
             snapshot: renderer.points(),
             palette: renderer.pointSymbols(),
             fields: renderer.pointFields(),
             visible: renderer.pointsVisible(),
             seeded: renderer.pointsWereSeeded())
        }) { model, loaded in
            model.points = loaded.snapshot
            model.pointSymbols = loaded.palette
            model.pointFields = loaded.fields
            model.pointsVisible = loaded.visible
            if case .failure(let error) = loaded.result {
                model.post(error.localizedDescription)
            } else if loaded.seeded && !loaded.snapshot.isEmpty {
                model.post("\(loaded.snapshot.count) pins came with the map — "
                           + "tap to edit or long press and drag to move. "
                           + "Hold on the map or hold the Pins button to add "
                           + "a new pin.")
            }
            model.setContentDirty()
        }
    }

    /// The Pins button. Also the moment the add-a-pin hint is offered: the
    /// button the hint names is the one under the finger, and the hint is
    /// misleading with the pins hidden, since adding is refused there.
    func togglePoints() {
        setPointsVisible(!pointsVisible)
        if pointsVisible, let hint = hints.addPoint() { post(hint) }
    }

    func setPointsVisible(_ on: Bool) {
        guard renderer != nil, on != pointsVisible else { return }
        pointsVisible = on
        // Hiding the set closes any sheet open on one of them.
        if !on { selectedPoint = nil }
        onRenderQueue({ $0.setPointsVisible(on) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// Hit-tests a tap against the point overlay on the render queue. The
    /// viewport is passed rather than read on the other side so the answer is
    /// about the map the user saw when the finger landed.
    func point(under tap: CGPoint, then handle: @escaping (PPMapPoint?) -> Void) {
        guard renderer != nil, pointsVisible, let vp = viewport else {
            handle(nil)
            return
        }
        let flat = vp.flatPoint(forScreen: tap)
        onRenderQueue({ $0.point(near: flat, in: vp) }) { _, hit in handle(hit) }
    }

    /// The coordinate a tap places: a pin under the finger gives its own
    /// position and name, anywhere else the ground under the tap. Nil
    /// coordinate before the first layout and above a tilted view's horizon.
    func tapTarget(at tap: CGPoint,
                   then handle: @escaping (PPGeoPoint?, String?) -> Void) {
        guard let vp = viewport else { return handle(nil, nil) }
        let flat = vp.flatPoint(forScreen: tap)
        guard flat.x.isFinite, flat.y.isFinite else { return handle(nil, nil) }
        let ground = vp.geo(at: flat)
        point(under: tap) { hit in
            if let hit {
                handle(hit.coordinate, hit.name.isEmpty ? nil : hit.name)
            } else {
                handle(ground, nil)
            }
        }
    }

    /// Names the base map feature under a press on the render queue, and
    /// reports it with the press's coordinate. Nil feature when nothing named
    /// was drawn there; nil coordinate only before the first layout.
    func chartFeature(under press: CGPoint,
                      then handle: @escaping (PPGeoPoint?, PPChartFeature?) -> Void) {
        guard renderer != nil, let vp = viewport else {
            handle(nil, nil)
            return
        }
        let flat = vp.flatPoint(forScreen: press)
        // NaN above the horizon of a tilted view: no ground there.
        guard flat.x.isFinite, flat.y.isFinite else {
            handle(nil, nil)
            return
        }
        let coordinate = vp.geo(at: flat)
        onRenderQueue({ $0.chartFeature(near: flat, in: vp) }) { _, feature in
            handle(coordinate, feature)
        }
    }

    /// The route, road and base map feature under a tap, looked up on the
    /// render queue. Nil when there is none, before the first layout, and
    /// above a tilted view's horizon.
    func mapInfo(under tap: CGPoint, then handle: @escaping (PPMapInfo?) -> Void) {
        guard renderer != nil, let vp = viewport else { return handle(nil) }
        let flat = vp.flatPoint(forScreen: tap)
        guard flat.x.isFinite, flat.y.isFinite else { return handle(nil) }
        onRenderQueue({ $0.mapInfo(near: flat, in: vp) }) { _, info in
            handle(info)
        }
    }

    /// Highlights a point (or nothing) and opens/closes the sheet on it.
    func select(_ point: PPMapPoint?) {
        selectedPoint = point
        let id = point?.pointId ?? 0
        onRenderQueue({ $0.setSelectedPoint(id) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// The document's current version of a point, or nil if it has gone.
    func point(id: Int64) -> PPMapPoint? {
        points.first { $0.pointId == id }
    }

    /// The palette row a `symbolId` names, or nil (including for an id no
    /// longer in the table; the overlay then draws the bare shape).
    func symbol(id: Int64) -> PPPointSymbol? {
        id == 0 ? nil : pointSymbols.first { $0.symbolId == id }
    }

    /// Adds a point and writes the document. Selection moves to the stored
    /// point so the sheet holds the id the document assigned.
    func addPoint(_ point: PPMapPoint) {
        // The gesture has been found; its hint is finished. A place shared in
        // from another app goes through `acceptSharedPlace` and does not
        // count, because no one learned the hold from it.
        hints.pointWasAdded()
        mutatePoints { $0.add(point).pointId }
    }

    func updatePoint(_ point: PPMapPoint) {
        mutatePoints { $0.update(point) ? point.pointId : 0 }
    }

    func deletePoint(id: Int64) {
        mutatePoints {
            _ = $0.removePoint(id: id)
            return 0  // nothing is selected after a delete
        }
    }

    /// Common shape for the edits: run `body` on the render queue, use the id
    /// it returns as the id to select, re-read the whole set, and publish.
    ///
    /// The set is re-read rather than patched because the document is the
    /// authority (it assigns ids and may refuse an edit). `then` runs on the
    /// main actor after the publish, for callers that must act on the screen
    /// afterwards; `body`'s second return value crosses the hop with it, so
    /// what the render queue learned does not need a shared mutable box.
    private func mutatePoints<T>(_ body: @escaping (Renderer) -> (Int64, T),
                                 then: (@MainActor (Int64, T) -> Void)? = nil) {
        onRenderQueue({ renderer in
            let (selectId, payload) = body(renderer)
            renderer.setSelectedPoint(selectId)
            return (selectId, payload, renderer.points(),
                    renderer.pointWriteError())
        }) { model, edit in
            let (selectId, payload, snapshot, writeError) = edit
            model.points = snapshot
            model.selectedPoint =
                selectId == 0 ? nil
                              : snapshot.first { $0.pointId == selectId }
            // A failed write is not a refused edit: the point is on screen
            // and correct, so this is a notice, not an alert.
            if !writeError.isEmpty {
                model.post("Saved to the map but not to disk: \(writeError)")
            }
            model.setContentDirty()
            then?(selectId, payload)
        }
    }

    /// The common case: the edit has nothing to report beyond the id.
    private func mutatePoints(_ body: @escaping (Renderer) -> Int64,
                              then: (@MainActor (Int64) -> Void)? = nil) {
        mutatePoints({ (body($0), ()) },
                     then: then.map { done in { id, _ in done(id) } })
    }

    // MARK: - Shared places

    /// The palette icon a shared place wears: the teardrop pin. A point
    /// started from a long press on the map wears it too.
    static let sharedPlaceSymbol = "marker"

    /// Adds a place shared in from another app as a point and reports the id
    /// it ended up on (0 on refusal). The point gets a yellow pin badge, the
    /// "Shared" category, and the address as remarks (with a warning line
    /// when the position is a search result). No editor is shown; the
    /// info sheet opens on it instead.
    func acceptSharedPlace(_ place: SharedPlace,
                           then: @escaping @MainActor (Int64) -> Void) {
        PippinLog.share.notice(
            "app: accepting \(place.latitude, privacy: .public),\(place.longitude, privacy: .public) \(place.displayName, privacy: .public)")

        // A share can arrive on a cold launch before `onAppear` has loaded the
        // points. Adding to an unloaded overlay would write a one-point
        // document over the user's own. `loadPoints()` is idempotent and the
        // queue is serial, so calling it here orders the load ahead of the add.
        loadPoints()

        let coordinate = PPGeoPointMake(place.latitude, place.longitude)
        let name = place.displayName
        let remarks = Self.sharedPlaceRemarks(place)

        mutatePoints({ renderer -> (Int64, Bool) in
            let existing = renderer.points()
            // Sharing the same place twice must not stack two markers.
            // Fifteen metres is about the width of a building.
            if let near = existing.first(where: {
                Self.metres(from: $0.coordinate, to: coordinate) < 15
            }) {
                return (near.pointId, true)
            }
            // Looked up by name: ids differ between documents, and a
            // document without the icon falls back to a plain yellow circle.
            let pin = renderer.pointSymbols().first { $0.name == Self.sharedPlaceSymbol }
            let point = PPMapPoint(
                pointId: 0,
                name: name,
                coordinate: coordinate,
                shape: PPPointShapeCircle,
                // Match the size the set already uses; same rule as PointDraft.
                sizePx: existing.first?.sizePx ?? 22,
                colorHex: PointPalette.yellowHex,
                symbolId: pin?.symbolId ?? 0,
                category: "Shared",
                elevationFt: 0,
                remarks: remarks,
                phone: "",
                url: "")
            return (renderer.add(point).pointId, false)
        }, then: { [weak self] id, wasAlreadyHere in
            guard let self else { return }
            self.showSharedPlace(id: id, at: coordinate, name: name,
                                 wasAlreadyHere: wasAlreadyHere)
            then(id)
        })
    }

    /// The remarks for a shared point: the address, preceded by a warning
    /// line when the position came from a search rather than the link.
    private static func sharedPlaceRemarks(_ place: SharedPlace) -> String {
        guard place.isApproximate else { return place.address }
        let warning = "Position from Apple's search for '\(place.searchQuery)' — check it"
        return place.address.isEmpty ? warning : warning + "\n" + place.address
    }

    /// Posts the notice for a shared point and, when not following, centres
    /// the map on it.
    private func showSharedPlace(id: Int64, at coordinate: PPGeoPoint,
                                 name: String, wasAlreadyHere: Bool) {
        guard id != 0 else {
            PippinLog.share.error("app: the document refused the point")
            post("That place could not be added.")
            return
        }
        PippinLog.share.notice(
            "app: point \(id, privacy: .public) is on the overlay, \(wasAlreadyHere ? "already there" : "new", privacy: .public)")

        // Off the pack is not an error: the point is saved and will draw when
        // a pack that covers it is installed. Say so rather than centring on
        // nothing.
        if let bounds = renderer?.homeBounds, !Self.contains(bounds, coordinate) {
            post("\(name) saved, but it is outside this map.")
            return
        }

        post(wasAlreadyHere ? "\(name) is already saved." : "Added \(name).")

        // In GPS mode the camera owns the centre; do not move the rider's view.
        guard !gpsMode, let current = viewport else { return }
        stopCoast()
        viewport = current.moved(toCenter: coordinate,
                                 scaleDenominator: current.scaleDenominator,
                                 rotationDegrees: current.rotationDegrees)
        setNeedsRender()
    }

    /// Metres between two coordinates, on the WGS84 ellipsoid.
    private static func metres(from a: PPGeoPoint, to b: PPGeoPoint) -> Double {
        CLLocation(latitude: a.latitude, longitude: a.longitude)
            .distance(from: CLLocation(latitude: b.latitude,
                                       longitude: b.longitude))
    }

    private static func contains(_ bounds: PPGeoBounds, _ point: PPGeoPoint) -> Bool {
        point.latitude >= bounds.southWest.latitude
            && point.latitude <= bounds.northEast.latitude
            && point.longitude >= bounds.southWest.longitude
            && point.longitude <= bounds.northEast.longitude
    }

    // MARK: - Recording

    func toggleRecording() {
        if isRecording { stopRecording() } else { startRecording() }
    }

    /// Starts writing `Documents/trips/ride-<date>.gpx`. Requires a feed but
    /// not GPS mode: following and recording are independent.
    func startRecording() {
        guard renderer != nil, !isRecording else { return }
        // Before anything else, so GNSS warm-up starts now.
        demandFullAccuracy()
        guard feedIsRunning || locationAuthorization == .authorized else {
            post(Self.authorizationNotice(locationAuthorization))
            return
        }
        // A recording started after arrival is a new job of its own.
        arrivedRide = false
        let started = Date()
        guard let url = RideLibrary.newRideURL(at: started) else {
            post("Cannot make a file for the \(AppFlavor.current.trackNoun).")
            return
        }
        let name = RideLibrary.titleFormatter.string(from: started)
        isRecording = true
        recordingURL = url
        recordedPointCount = 0
        RideLibrary.markRecording(url, startedAt: started)
        onRenderQueue({ $0.startRecording(to: url, name: name) }) { model, result in
            if case .failure(let error) = result {
                // Roll back: the recorder never opened.
                model.isRecording = false
                model.recordingURL = nil
                RideLibrary.clearRecordingMarker()
                model.post("Could not start recording: \(error.localizedDescription)")
            } else {
                model.post("Recording this \(AppFlavor.current.trackNoun). It continues with the "
                           + "screen locked.")
            }
        }
    }

    func stopRecording() {
        guard renderer != nil, isRecording else { return }
        isRecording = false
        // Cleared here, not in the completion: a recording restarted before
        // the completion lands has already written its own marker.
        RideLibrary.clearRecordingMarker()
        onRenderQueue({ renderer -> Int in
            let count = renderer.recordedPointCount()
            renderer.stopRecording()
            return count
        }) { model, count in
            model.recordedPointCount = count
            // Clear before listing, or the finished ride is filtered out.
            model.recordingURL = nil
            model.refreshRides()
            model.post(count == 0
                       ? "Nothing was recorded — no fixes arrived."
                       : "\(AppFlavor.current.trackTitle) saved, \(count) points. Hold the record "
                         + "button to share it.")
        }
    }

    /// Fetches the recorder's count from the render queue. Called by the
    /// sheet while it is open, not per frame.
    func refreshRecordedCount() {
        guard renderer != nil, isRecording else { return }
        onRenderQueue({ $0.recordedPointCount() }) { model, count in
            model.recordedPointCount = count
        }
    }

    /// Keeps a ride left open by a recording the app did not live to stop,
    /// and says so once. Runs at the first appearance, before the feed and
    /// before anything can start a recording.
    func recoverInterruptedRide() {
        guard !rideRecoveryChecked else { return }
        rideRecoveryChecked = true
        guard let started = RideLibrary.recoverInterruptedRide() else { return }
        let when = RideLibrary.titleFormatter.string(from: started)
        post("The \(AppFlavor.current.trackNoun) started \(when) was cut short when the app closed. "
             + "It is kept in Saved \(AppFlavor.current.trackTitle)s.")
    }

    /// Re-reads `Documents/trips/`. Called when a ride ends or the sheet opens.
    func refreshRides() {
        let current = recordingURL
        rides = RideLibrary.rides().filter { $0.url != current }
    }

    func deleteRide(_ ride: RecordedRide) {
        RideLibrary.delete(ride)
        refreshRides()
    }

    var pointHitTolerance: Double { renderer?.pointHitTolerance ?? 22.0 }

    /// The last valid fix, or nil.
    var currentLocation: PPGeoPoint? { ownship?.coordinate }

    /// How long a press is held before it grabs a waypoint. The gesture view
    /// reads this before the renderer may exist, hence the default.
    var routeWaypointHoldSeconds: Double {
        renderer?.routeWaypointHoldSeconds ?? 0.5
    }

    var routeProfileNames: [String] { renderer?.routeProfileNames ?? [] }

    /// The pack joins stops with rhumb lines and plans no roads.
    var routeLegsAreStraight: Bool { renderer?.routeLegsAreStraight ?? false }

    /// The road graph has a beach, so the route sheet offers "Use beach:".
    var beachAvailable: Bool { renderer?.beachAvailable ?? false }
    /// The road graph has elevation, so the route sheet offers "Avoid hills".
    var elevationAvailable: Bool { renderer?.elevationAvailable ?? false }
    var routeDefaultProfile: String { renderer?.routeDefaultProfile ?? "bicycle" }

    // MARK: - Symbol size

    /// The symbol sizes the menu offers, smallest first, from the pack.
    var symbolZoomSteps: [Double] { renderer?.symbolZoomSteps ?? [1.0] }

    /// Index into `symbolZoomSteps`. Stored as an index rather than a factor
    /// so a stored choice survives a pack that retunes its steps.
    @Published private(set) var symbolStep: Int = 0

    private static let symbolStepKey = "PPSymbolStep"

    /// Sets the symbol size step, persists it, and redraws. The clamp lives
    /// here so `symbolStep` is always a valid index; `persist` is false when
    /// restoring a stored choice made against a pack whose steps have since
    /// changed.
    func setSymbolStep(_ step: Int, persist: Bool = true) {
        let clamped = max(0, min(step, symbolZoomSteps.count - 1))
        guard clamped != symbolStep || !persist else { return }
        symbolStep = clamped
        if persist {
            UserDefaults.standard.set(clamped, forKey: Self.symbolStepKey)
        }
        applySymbolZoom()
    }

    /// Hands the current step's factor to the map. `PPMap` drops its cached
    /// base map on the set.
    private func applySymbolZoom() {
        guard renderer != nil else { return }
        let zoom = symbolZoomSteps[symbolStep]
        dropUnderlay()
        onRenderQueue({ $0.setSymbolZoom(zoom) }) { model, _ in
            model.setContentDirty()
        }
    }

    // MARK: - Charts

    /// Progress in [0, 1] while a chart zip installs; nil otherwise.
    @Published private(set) var chartImportProgress: Double?

    /// The pack draws ENC charts, so an imported chart set can replace them.
    var importsCharts: Bool { renderer?.drawsCharts ?? false }

    /// `Library/Application Support/Charts`, created if absent and excluded
    /// from backup, since the charts can be downloaded again.
    nonisolated static func chartStoreURL() -> URL? {
        guard var url = DocumentFolder.support?
            .appendingPathComponent("Charts", isDirectory: true) else { return nil }
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try? url.setResourceValues(values)
        return url
    }

    /// Opens the installed chart set in place of the pack's own charts.
    /// Returns a notice when a set is installed but will not open, or opens
    /// with cells whose updates did not all apply.
    private static func openInstalledCharts(on map: PPMap) -> String? {
        guard map.drawsCharts, let storeURL = chartStoreURL() else { return nil }
        let store = PPChartStore(directoryURL: storeURL)
        guard let set = store.currentSetURL else { return nil }
        do {
            try map.openCharts(at: set)
            store.removeStaleSets()
            return outdatedChartsText(map.outdatedChartCellCount)
        } catch {
            return "Imported charts did not open: \(error.localizedDescription)"
        }
    }

    /// The region downloading and its fraction (nil until the size is known);
    /// nil when no download runs.
    @Published private(set) var chartDownload: (region: ChartRegion, fraction: Double?)?

    /// Regions a failed download can resume.
    @Published private(set) var resumableChartRegions: Set<String> = []

    /// An imported chart set is installed, so there is something to check.
    @Published private(set) var hasInstalledCharts = false

    /// The region the last check found changes for; Download Charts marks its row.
    @Published private(set) var chartUpdateRegion: String?

    /// A chart update check is running.
    @Published private(set) var checkingChartUpdates = false

    private static let chartCheckDateKey = "chartUpdateCheckDate"
    /// A launch checks NOAA's catalog again once the last check is this old.
    private static let chartCheckInterval: TimeInterval = 7 * 24 * 3600

    /// Compares the installed set with NOAA's catalog and posts the result.
    func checkForChartUpdates() { runChartUpdateCheck(userInitiated: true) }

    private func checkChartUpdatesIfDue() {
        if let storeURL = Self.chartStoreURL() {
            hasInstalledCharts = PPChartStore(directoryURL: storeURL).currentSetURL != nil
        }
        let last = UserDefaults.standard.object(forKey: Self.chartCheckDateKey) as? Date
        if let last, Date().timeIntervalSince(last) < Self.chartCheckInterval { return }
        runChartUpdateCheck(userInitiated: false)
    }

    private func runChartUpdateCheck(userInitiated: Bool) {
        guard hasInstalledCharts, !checkingChartUpdates,
              let storeURL = Self.chartStoreURL() else { return }
        checkingChartUpdates = true
        let store = PPChartStore(directoryURL: storeURL)
        Task { [weak self] in
            let result: Result<PPChartUpdateCheck, Error>
            do {
                let catalog = try await ChartCatalog.fetch(allowsExpensive: userInitiated)
                // The catalog is about 10 MB of XML; parse it off the main thread.
                result = await Task.detached(priority: .utility) {
                    Result { try store.checkForUpdates(catalogAt: catalog) }
                }.value
            } catch {
                result = .failure(error)
            }
            self?.finishChartUpdateCheck(result, userInitiated: userInitiated)
        }
    }

    private func finishChartUpdateCheck(_ result: Result<PPChartUpdateCheck, Error>,
                                        userInitiated: Bool) {
        checkingChartUpdates = false
        switch result {
        case .failure(let error):
            if userInitiated { post(ChartUpdateText.failed(error.localizedDescription)) }
        case .success(let check):
            UserDefaults.standard.set(Date(), forKey: Self.chartCheckDateKey)
            chartUpdateRegion = check.upToDate ? nil : check.regionID
            // A launch check speaks only when there is something to install.
            guard userInitiated || chartUpdateRegion != nil else { return }
            post(ChartUpdateText.result(regionID: check.regionID,
                                        editions: check.editionCells.count,
                                        updated: check.updatedCells.count,
                                        withdrawn: check.cancelledCells.count,
                                        added: check.addedCells.count))
        }
    }

    /// Starts downloading `region` from NOAA; the zip is imported when it arrives.
    func downloadCharts(_ region: ChartRegion) {
        guard importsCharts, chartDownload == nil, chartImportProgress == nil else { return }
        chartDownload = (region, nil)
        resumableChartRegions.remove(region.id)
        ChartDownloader.shared.start(region)
    }

    /// Stops the running download and discards what it fetched.
    func cancelChartDownload() {
        ChartDownloader.shared.cancel()
        chartDownload = nil
    }

    private func attachChartDownloader() {
        let downloader = ChartDownloader.shared
        resumableChartRegions = downloader.resumableRegionIDs()
        downloader.onProgress = { [weak self] region, fraction in
            guard let self, self.chartImportProgress == nil else { return }
            // A late progress callback must not bring back a cancelled download.
            if self.chartDownload == nil, !downloader.isDownloading { return }
            self.chartDownload = (region, fraction)
        }
        downloader.onFinished = { [weak self] region, zip in
            self?.chartDownloadFinished(region, zip: zip)
        }
        downloader.onFailed = { [weak self] region, reason, resumable in
            guard let self else { return }
            self.chartDownload = nil
            if resumable { self.resumableChartRegions.insert(region.id) }
            self.post(ChartDownloadText.failed(region, reason: reason, resumable: resumable))
        }
        Task { [weak self] in
            if let (region, zip) = await downloader.attach() {
                self?.chartDownloadFinished(region, zip: zip)
            }
        }
    }

    private func chartDownloadFinished(_ region: ChartRegion, zip: URL) {
        chartDownload = nil
        importCharts(from: zip, removingAfter: true)
    }

    /// Installs a chart zip and draws it. The unpack runs off the main
    /// thread; the map swaps sets on the render queue. `removingAfter`
    /// deletes the zip once the import ends, for a downloaded one.
    func importCharts(from url: URL, removingAfter: Bool = false) {
        guard importsCharts, chartImportProgress == nil,
              let storeURL = Self.chartStoreURL() else {
            if removingAfter { try? FileManager.default.removeItem(at: url) }
            return
        }
        chartImportProgress = 0
        let store = PPChartStore(directoryURL: storeURL)
        store.catalogDirectoryURL = renderer?.chartCatalogURL
        Task.detached(priority: .userInitiated) { [weak self] in
            let scoped = url.startAccessingSecurityScopedResource()
            defer {
                if scoped { url.stopAccessingSecurityScopedResource() }
                if removingAfter { try? FileManager.default.removeItem(at: url) }
            }
            var shownPercent = -1
            let result = Result {
                try store.importZip(at: url) { fraction in
                    let percent = Int(fraction * 100)
                    if percent != shownPercent {
                        shownPercent = percent
                        // Ignored once the import has finished: a late update
                        // would otherwise leave the banner up.
                        Task { @MainActor in
                            guard let self, self.chartImportProgress != nil else { return }
                            self.chartImportProgress = fraction
                        }
                    }
                    return true
                }
            }
            await self?.finishChartImport(result, store: store)
        }
    }

    private func finishChartImport(_ result: Result<PPChartSet, Error>, store: PPChartStore) {
        let set: PPChartSet
        switch result {
        case .failure(let error):
            chartImportProgress = nil
            post("Charts not imported: \(error.localizedDescription)")
            return
        case .success(let installed):
            set = installed
        }
        dropUnderlay()
        onRenderQueue({ renderer -> Result<PPGeoBounds, Error> in
            Result {
                let bounds = try renderer.openCharts(at: set.directoryURL)
                store.removeStaleSets()
                return bounds
            }
        }) { model, opened in
            model.chartImportProgress = nil
            switch opened {
            case .failure(let error):
                model.post("Charts installed but not opened: \(error.localizedDescription)")
            case .success(let bounds):
                model.adoptChartBounds(bounds)
                model.hasInstalledCharts = true
                model.chartUpdateRegion = nil
                model.post(Self.chartsInstalledText(set))
                model.setContentDirty()
            }
        }
    }

    /// Makes `bounds` the box the camera stays in. A view outside it moves to
    /// the new charts' home view; one inside keeps its camera.
    private func adoptChartBounds(_ bounds: PPGeoBounds) {
        renderer?.homeBounds = bounds
        guard let current = viewport else { return }
        let next = current.withCenterBounds(bounds)
        viewport = (current.hasSurface && !Self.contains(bounds, current.center))
            ? next.atHomeView() : next
    }

    /// "Installed 687 chart cells with 200 updates applied." with withdrawn,
    /// unreadable and out-of-date cells counted.
    private static func chartsInstalledText(_ set: PPChartSet) -> String {
        var text = "Installed \(set.cellCount) chart cells"
        text += set.updatesApplied > 0 ? " with \(set.updatesApplied) updates applied." : "."
        let withdrawn = set.cancelledCells.count
        if withdrawn > 0 { text += " \(withdrawn) withdrawn by NOAA are left out." }
        let bad = set.unreadableCells.count
        if bad > 0 { text += " \(bad) could not be read and are left out." }
        if set.updatesFailed > 0 {
            text += " \(set.updatesFailed) updates could not be applied;"
            text += " \(set.outdatedCells.count) cells are not fully up to date."
        }
        return text
    }

    /// "3 chart cells are not fully up to date.", or nil when none is behind.
    private static func outdatedChartsText(_ count: Int) -> String? {
        guard count > 0 else { return nil }
        return count == 1 ? "1 chart cell is not fully up to date."
            : "\(count) chart cells are not fully up to date."
    }

    /// Switches the base map between the pack's light and dark style sheets.
    /// Packs without `osm.style_dark` keep the light sheet.
    func setDarkMap(_ dark: Bool) {
        guard let renderer, renderer.hasDarkStyle else { return }
        dropUnderlay()
        onRenderQueue({ $0.setDarkStyle(dark) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// The mariner's chart settings, persisted; applied only on chart packs.
    @Published private(set) var chartSettings = ChartSettings.load(from: .standard)

    /// Sets, persists and draws the chart settings.
    func setChartSettings(_ settings: ChartSettings) {
        guard settings != chartSettings else { return }
        chartSettings = settings
        settings.save(to: .standard)
        dropUnderlay()
        onRenderQueue({ $0.setChartSettings(settings) }) { model, _ in
            model.setContentDirty()
        }
    }

    // MARK: - Feature layers

    /// Shows or hides a layer on the render queue and redraws.
    private func setLayer(_ file: String, visible: Bool) {
        onRenderQueue({ $0.setLayer(file: file, visible: visible) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// The topmost feature of a visible layer under a tap, reported on the
    /// main actor. Nil at once when no layer is on, so data without layers
    /// takes no extra hop.
    func layerFeature(under tap: CGPoint, then handle: @escaping (PPLayerFeature?) -> Void) {
        guard renderer != nil, MapLayerState.shared.layers.contains(where: \.visible),
              let vp = viewport else { return handle(nil) }
        let flat = vp.flatPoint(forScreen: tap)
        guard flat.x.isFinite, flat.y.isFinite else { return handle(nil) }
        onRenderQueue({ $0.layerFeature(near: flat, in: vp) }) { _, feature in
            handle(feature)
        }
    }

    /// The ENC features drawn under a tap, topmost first, reported on the
    /// main actor; empty when the pack draws no charts or nothing is there.
    func chartFeatures(under tap: CGPoint,
                       then handle: @escaping ([PPChartFeatureInfo]) -> Void) {
        guard let renderer, renderer.drawsCharts, let vp = viewport else {
            handle([])
            return
        }
        let flat = vp.flatPoint(forScreen: tap)
        guard flat.x.isFinite, flat.y.isFinite else {
            handle([])
            return
        }
        onRenderQueue({ $0.chartFeatures(near: flat, in: vp) }) { _, features in
            handle(features)
        }
    }

    // MARK: - AIS traffic

    /// The Open Waters stream; on while `usesOpenWaters` and the app is on screen.
    let aisFeed = AisFeed()

    /// The AIS overlay is drawn and its sources run. Persisted; only offered on Osprey.
    @Published private(set) var aisTraffic = AppFlavor.current.offersAisTraffic
        && UserDefaults.standard.bool(forKey: MapModel.aisTrafficKey)
    static let aisTrafficKey = "aisTraffic"

    /// Open Waters is a source of AIS traffic. Persisted; on by default.
    @Published private(set) var aisOpenWaters =
        UserDefaults.standard.object(forKey: MapModel.aisOpenWatersKey) as? Bool ?? true
    static let aisOpenWatersKey = "aisOpenWaters"

    /// The local receiver; see `receiverWanted`.
    let aisReceiver = AisReceiver()

    private var usesOpenWaters: Bool { aisTraffic && aisOpenWaters }

    /// The receiver runs for traffic, or for the boat's position while the
    /// overlay is off.
    private var receiverWanted: Bool {
        let r = aisReceiver.settings
        return AppFlavor.current.offersAisTraffic && r.enabled && (aisTraffic || r.usePosition)
    }

    /// Turns AIS traffic on or off, persists it, and starts or stops its sources.
    func setAisTraffic(_ on: Bool) {
        guard on != aisTraffic, renderer != nil else { return }
        aisTraffic = on
        UserDefaults.standard.set(on, forKey: Self.aisTrafficKey)
        refreshAisSources()
        onRenderQueue({ $0.setAisVisible(on) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// Turns the Open Waters source on or off and persists it.
    func setAisOpenWaters(_ on: Bool) {
        guard on != aisOpenWaters else { return }
        aisOpenWaters = on
        UserDefaults.standard.set(on, forKey: Self.aisOpenWatersKey)
        refreshAisSources()
        // The table does not track sources, so its targets are dropped
        // together; the receiver's return with their next reports.
        if !on && aisTraffic {
            onRenderQueue({ $0.setAisVisible(false); $0.setAisVisible(true) }) { model, _ in
                model.setContentDirty()
            }
        }
    }

    /// Stores the receiver's settings, reconnecting it as needed.
    func setAisReceiver(_ settings: AisReceiverSettings) {
        aisReceiver.update(settings)
        refreshAisSources()
    }

    /// Starts or stops each source to match the settings. Nothing runs while
    /// the app is off screen.
    private func refreshAisSources() {
        guard renderer != nil else { return }
        if usesOpenWaters && scenePolicy.draws {
            followAisView()
        } else {
            aisFeed.stop()
        }
        if receiverWanted && scenePolicy.draws {
            aisReceiver.start()
        } else {
            aisReceiver.stop()
        }
    }

    private func pushAis(lines: [String], heard: Date) {
        guard aisTraffic else { return }
        pendingAisLines.append((lines, heard.timeIntervalSince1970))
        scheduleAisFlush()
    }

    /// A phone GPS fix, dropped while the boat's receiver supplies the position.
    private func receivePhoneFix(_ fix: PPFix) {
        if aisReceiver.suppliesPosition { return }
        receive(fix)
    }

    /// Starts the stream for the chart on screen, or tells a running one the
    /// chart moved. Nothing while the app is off screen.
    private func followAisView() {
        guard scenePolicy.draws, let bounds = visibleBounds() else { return }
        if aisFeed.isOn {
            aisFeed.viewChanged(bounds)
        } else {
            aisFeed.start(view: bounds)
        }
    }

    private func pushAis(_ frames: [PPOpenWatersFrame]) {
        guard usesOpenWaters else { return }
        pendingOpenWatersFrames.append(contentsOf: frames)
        scheduleAisFlush()
    }

    /// Seconds between AIS hand-overs to the renderer. Each one redraws the
    /// overlay band; targets report every 2 s at the fastest, so the picture
    /// loses little and an idle chart redraws far less often.
    private static let aisFlushInterval: TimeInterval = 2
    private var pendingAisLines: [(lines: [String], heardAt: TimeInterval)] = []
    private var pendingOpenWatersFrames: [PPOpenWatersFrame] = []
    private var aisFlushScheduled = false
    private var lastAisFlush = Date.distantPast

    /// Flushes now when the last flush is old enough, otherwise once at the
    /// end of the interval.
    private func scheduleAisFlush() {
        guard !aisFlushScheduled else { return }
        let wait = Self.aisFlushInterval - Date().timeIntervalSince(lastAisFlush)
        guard wait > 0 else { flushAis(); return }
        aisFlushScheduled = true
        DispatchQueue.main.asyncAfter(deadline: .now() + wait) { [weak self] in
            guard let self else { return }
            self.aisFlushScheduled = false
            self.flushAis()
        }
    }

    /// Hands the buffered AIS input to the renderer. Input buffered for a
    /// source that has since been turned off is dropped.
    private func flushAis() {
        let lines = pendingAisLines
        let frames = pendingOpenWatersFrames
        pendingAisLines.removeAll()
        pendingOpenWatersFrames.removeAll()
        lastAisFlush = Date()
        guard let renderer else { return }
        let sendLines = aisTraffic && !lines.isEmpty
        let sendFrames = usesOpenWaters && !frames.isEmpty
        guard sendLines || sendFrames else { return }
        renderQueue.async {
            if sendLines {
                for batch in lines { renderer.push(aisLines: batch.lines, heardAt: batch.heardAt) }
            }
            if sendFrames { renderer.push(openWatersFrames: frames) }
        }
        setContentDirty()
    }

    /// The box around the screen's four corners on the ground; corners past
    /// the horizon of a tilted view are left out. Nil before the first layout.
    private func visibleBounds() -> PPGeoBounds? {
        guard let vp = viewport, vp.hasSurface else { return nil }
        let size = vp.sizeInPoints
        let corners = [CGPoint.zero, CGPoint(x: size.width, y: 0),
                       CGPoint(x: 0, y: size.height), CGPoint(x: size.width, y: size.height)]
            .map { vp.geo(at: $0) }
            .filter { $0.latitude.isFinite && $0.longitude.isFinite }
        guard let first = corners.first else { return nil }
        var south = first.latitude, north = first.latitude
        var west = first.longitude, east = first.longitude
        for c in corners.dropFirst() {
            south = min(south, c.latitude)
            north = max(north, c.latitude)
            west = min(west, c.longitude)
            east = max(east, c.longitude)
        }
        return PPGeoBounds(southWest: PPGeoPointMake(south, west),
                           northEast: PPGeoPointMake(north, east))
    }

    /// What the rider colors the route by. Saved in UserDefaults under
    /// `routeColoringKey`; path type unless the rider picked slope.
    @Published private(set) var routeColoring = MapModel.savedRouteColoring()
    nonisolated static let routeColoringKey = "routeColoring"

    nonisolated static func savedRouteColoring() -> RouteColoringChoice {
        UserDefaults.standard.string(forKey: routeColoringKey)
            .flatMap(RouteColoringChoice.init(rawValue:)) ?? .pathType
    }

    /// The coloring the map draws for `choice`: slope needs elevation and
    /// falls back to path type; Osprey's routes stay plain.
    nonisolated static func drawnColoring(_ choice: RouteColoringChoice,
                                          elevation: Bool) -> PPRouteColoring {
        guard AppFlavor.current == .pippin else { return .plain }
        return choice == .slope && elevation ? .slope : .pathType
    }

    /// Sets and persists the route coloring, and redraws.
    func setRouteColoring(_ choice: RouteColoringChoice) {
        guard choice != routeColoring else { return }
        routeColoring = choice
        UserDefaults.standard.set(choice.rawValue, forKey: Self.routeColoringKey)
        let drawn = Self.drawnColoring(choice, elevation: elevationAvailable)
        onRenderQueue({ $0.setRouteColoring(drawn) }) { model, _ in
            model.setContentDirty()
        }
    }

    /// The rider's map-key slider positions: profile → setting id → stop
    /// index. Only stops off the shipped default are kept. Saved in
    /// UserDefaults under `routeAdjustmentsKey`.
    @Published private(set) var routeAdjustments = MapModel.savedRouteAdjustments()
    /// Per pack: the sliders name the pack's own route rules.
    nonisolated static var routeAdjustmentsKey: String { ActivePack.key("routeAdjustments") }

    /// The adjustments saved by an earlier launch, or none.
    nonisolated static func savedRouteAdjustments() -> [String: [String: Int]] {
        UserDefaults.standard.dictionary(forKey: routeAdjustmentsKey)
            as? [String: [String: Int]] ?? [:]
    }

    /// How long the previous line stays drawn after a re-plan, seconds.
    static let routeGhostSeconds = 4.0

    /// The adjustments when the map key appeared; nil while it is not up.
    private var adjustmentsAtKeyOpen: [String: [String: Int]]?
    private var ghostTask: Task<Void, Never>?

    /// The number of settings adjusted on `profile`.
    func adjustedSettingCount(profile: String) -> Int {
        routeAdjustments[profile]?.count ?? 0
    }

    /// Called when the map key appears.
    func mapKeyOpened() {
        if adjustmentsAtKeyOpen == nil { adjustmentsAtKeyOpen = routeAdjustments }
    }

    /// Called when the map key goes away. Re-plans a calculated route whose
    /// profile's adjustments changed while it was up, and posts the result.
    func mapKeyClosed() {
        guard let before = adjustmentsAtKeyOpen else { return }
        adjustmentsAtKeyOpen = nil
        guard renderer != nil, let route, route.isCalculated else { return }
        let profile = route.profile.isEmpty ? routeDefaultProfile : route.profile
        guard before[profile] != routeAdjustments[profile] else { return }
        isPlanning = true
        routeChangeRequested()
        onRenderQueue({ $0.replanForAdjustments() }) { model, replan in
            model.routeChangesInFlight -= 1
            model.isPlanning = false
            model.route = replan.route
            model.setContentDirty()
            model.post(ReplanNotice.text(
                previousMeters: replan.previousLengthMeters,
                meters: replan.route.lengthMeters,
                avoidedRoad: replan.avoidedRoad,
                lineChanged: replan.lineChanged,
                units: DisplayUnits.shared.units))
            if replan.lineChanged { model.scheduleGhostClear() }
        }
    }

    /// Makes the detour on offer the guided line: one tap, no confirm. The
    /// route document is not edited.
    func applyDetour() {
        guard renderer != nil else { return }
        routeChangeRequested()
        onRenderQueue({ $0.applyDetour() }) { model, route in
            model.routeChangesInFlight -= 1
            guard let route else { return }
            model.routeContinuesRide = true
            model.route = route
            // The off-route notice describes the line just replaced.
            model.notices.clear()
            model.setContentDirty()
        }
    }

    /// Back to the planned line and its guidance.
    func cancelDetour() {
        guard renderer != nil else { return }
        routeChangeRequested()
        onRenderQueue({ $0.cancelDetour() }) { model, route in
            model.routeChangesInFlight -= 1
            guard let route else { return }
            model.routeContinuesRide = true
            model.route = route
            model.notices.clear()
            model.setContentDirty()
        }
    }

    private func scheduleGhostClear() {
        ghostTask?.cancel()
        ghostTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(Self.routeGhostSeconds))
            guard !Task.isCancelled, let self else { return }
            self.onRenderQueue({ $0.clearRouteGhost() }) { model, _ in
                model.setContentDirty()
            }
        }
    }

    /// Moves `setting` on `profile` to `stop`. A nil stop, or the shipped
    /// default stop, drops the adjustment. Applies to the next plan and the
    /// next legend; a route on screen is re-planned when the key closes.
    func setRouteAdjustment(profile: String, setting: String, stop: Int?, defaultStop: Int) {
        var choices = routeAdjustments[profile] ?? [:]
        if let stop, stop != defaultStop { choices[setting] = stop } else { choices[setting] = nil }
        routeAdjustments[profile] = choices.isEmpty ? nil : choices
        pushRouteAdjustments()
    }

    /// Drops every adjustment on `profile`.
    func resetRouteAdjustments(profile: String) {
        guard routeAdjustments[profile] != nil else { return }
        routeAdjustments[profile] = nil
        pushRouteAdjustments()
    }

    private func pushRouteAdjustments() {
        let snapshot = routeAdjustments
        UserDefaults.standard.set(snapshot, forKey: Self.routeAdjustmentsKey)
        onRenderQueue({ $0.setRouteAdjustments(snapshot) }) { _, _ in }
    }

    // MARK: - Crosshair pick

    /// What is under the crosshair, or nil when no pick is running or before
    /// the first answer. `isUsable == false` is an answer, not nil.
    @Published private(set) var pickPlace: PPPlace?

    /// What the pick would snap to, or nil when nothing is within tolerance.
    /// Answered in the same hop as `pickPlace` so the two never disagree.
    @Published private(set) var pickSnap: PPSnapTarget?

    /// The profile the running pick uses; nil when none is running.
    private var pickProfile: String?

    /// One place query at a time with the latest request kept, same shape as
    /// `renderInFlight` / `needsRender`. A drag writes the viewport at display
    /// rate and every write would otherwise queue a stale query.
    private var placeQueryInFlight = false
    private var placeQueryPending = false

    /// The profile a place is described with when nothing has said otherwise:
    /// the route's profile if there is a route, else the pack default.
    var namingProfile: String {
        guard let profile = route?.profile, !profile.isEmpty else {
            return routeDefaultProfile
        }
        return profile
    }

    /// Starts a crosshair pick with `profile`. Clears the C++ side's place
    /// memory so the last pick's road does not get a head start elsewhere.
    func beginPick(profile: String) {
        pickProfile = profile
        applyPitch()
        pickPlace = nil
        pickSnap = nil
        if let renderer {
            // Queued ahead of the query that follows; the queue is serial.
            renderQueue.async { renderer.forgetNamedPlace() }
        }
        refreshPickPlace()
    }

    func endPick() {
        pickProfile = nil
        applyPitch()
        pickPlace = nil
        pickSnap = nil
    }

    private func refreshPickPlace() {
        guard let renderer, let profile = pickProfile,
              let coordinate = crosshairCoordinate,
              let vp = viewport, vp.hasSurface else { return }
        if placeQueryInFlight {
            placeQueryPending = true
            return
        }
        placeQueryInFlight = true
        // The crosshair is drawn at the surface centre, so the snap is asked
        // about that same pixel rather than a re-projected coordinate.
        let centre = Self.centrePoint(of: vp.sizeInPoints)
        let tolerance = renderer.snapTolerance
        onRenderQueue({ renderer in
            // One hop for both so the two answers land together.
            (place: renderer.describePlace(at: coordinate, profile: profile,
                                           remembering: true),
             snap: renderer.snapTarget(near: centre, in: vp,
                                       tolerance: tolerance))
        }) { model, answer in
            model.placeQueryInFlight = false
            // The pick ended while this was in flight.
            guard model.pickProfile != nil else { return }
            model.pickPlace = answer.place
            model.pickSnap = answer.snap
            if model.placeQueryPending {
                model.placeQueryPending = false
                model.refreshPickPlace()
            }
        }
    }

    /// Describes one fixed coordinate without touching the crosshair's place
    /// memory. Callers ask once per place, so a plain hop suffices.
    func describePlace(at coordinate: PPGeoPoint) async -> PPPlace? {
        guard let renderer else { return nil }
        let profile = namingProfile
        return await withCheckedContinuation { continuation in
            renderQueue.async {
                continuation.resume(returning: renderer.describePlace(
                    at: coordinate, profile: profile, remembering: false))
            }
        }
    }

    // MARK: - Search

    /// Searches the overlay stack on the render queue. The first search of a
    /// launch loads the road graph. The caller is a debounced text field, so
    /// no coalescing is needed here; cancellation of a query already inside
    /// the C++ is not wired up because queries over this pack take
    /// milliseconds. An empty query returns [] without a hop.
    func search(for text: String) async -> [PPSearchResult] {
        let query = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty, let renderer else { return [] }
        let vp = viewport
        return await withCheckedContinuation { continuation in
            renderQueue.async {
                continuation.resume(returning: renderer.search(for: query, in: vp))
            }
        }
    }

    /// Records a search term that produced a result the user accepted. Not
    /// done in `search(for:)`: cancelled prefix queries can still resume and
    /// would store a partial term.
    func rememberSearch(_ text: String) {
        let term = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !term.isEmpty else { return }
        lastSearchText = term
    }

    /// What the search box opens on: the last successful term, or the pack's
    /// `search.initial_text` until there has been one. A per-pack user default
    /// rather than a pack key because it is a fact about this install.
    var lastSearchText: String {
        get {
            let stored = UserDefaults.standard.string(forKey: Self.lastSearchKey)
            if let stored, !stored.isEmpty { return stored }
            return renderer?.searchInitialText ?? ""
        }
        set {
            UserDefaults.standard.set(newValue, forKey: Self.lastSearchKey)
        }
    }

    private static var lastSearchKey: String { ActivePack.key("PPLastSearchText") }

    /// Frames a search result: centred, zoomed to its extent, and biased up
    /// the screen so the sheet does not cover it. Ignored in GPS mode, where
    /// the camera owns the centre.
    func frame(_ result: PPSearchResult) {
        guard !gpsMode, let current = viewport, current.hasSurface,
              let renderer else { return }
        stopCoast()
        viewport = current.framing(result.bounds,
                                   minScaleDenominator: renderer.searchFrameMinScale,
                                   topBias: renderer.searchFrameTopBias)
        setNeedsRender()
    }

    /// The coordinate under the crosshair. The single definition used by both
    /// the label and the stored coordinate, so they cannot disagree. Asks
    /// `PPViewport` rather than approximating pixels-per-degree.
    var crosshairCoordinate: PPGeoPoint? {
        guard let vp = viewport, vp.hasSurface else { return nil }
        return vp.geo(at: Self.centrePoint(of: vp.sizeInPoints))
    }

    /// The centre pixel of a surface. The `- 1` matches the renderer's pixel
    /// centre convention, so the label, the stored coordinate and the snap
    /// query all ask about the same pixel.
    private static func centrePoint(of size: CGSize) -> CGPoint {
        CGPoint(x: (size.width - 1) / 2, y: (size.height - 1) / 2)
    }

    /// The coordinate a pick actually takes: the snap target if there is one,
    /// else the crosshair. Every call site reads this and none re-derives it.
    var pickCoordinate: PPGeoPoint? {
        pickSnap?.coordinate ?? crosshairCoordinate
    }

    // MARK: - Scene phase

    /// Starts or stops drawing as the scene enters or leaves the background.
    /// Fixes keep flowing to the trip computer, recorder and guidance either
    /// way; only frames stop.
    func setScenePhase(_ phase: SceneVisibility) {
        let transition = scenePolicy.enter(phase)
        defer { updateCompass() }
        #if DEBUG
        defer {
            if transition != .none {
                let edge = transition == .suspend ? "suspend" : "resume"
                let frames = baseHits + baseDraws + cameraSteps
                let receiver = "\(locationPolicy.current)"
                Self.sceneLog.info(
                    "\(edge, privacy: .public) frames=\(frames) fixes=\(self.fixCount) receiver=\(receiver, privacy: .public)")
            }
        }
        #endif
        switch transition {
        case .none:
            break
        case .suspend:
            link?.isPaused = true
            aisFeed.stop()
            aisReceiver.stop()
            if coast != nil { stopCoast() }
            handleArrival(.sceneBackground)
            // Arrived in the foreground and kept riding: leaving the screen
            // ends the recording, as an arrival in the background does.
            if arrivedRide && isRecording { stopRecording() }
            reconsiderLocationAccuracy()
        case .resume:
            reconsiderLocationAccuracy()
            refreshAisSources()
            notices.clear()
            if let renderer { renderQueue.async { renderer.resumeFromBackground() } }
            resumeFrameOwed = true
            setContentDirty()
        }
        if phase == .active { handleArrival(.sceneActive) }
    }

    /// Hands guidance events to whichever of the two can be heard: the
    /// alerts on screen, notifications off it.
    private func deliver(_ events: [PPGuidanceEvent]) {
        guard !events.isEmpty else { return }
        #if DEBUG
        if !scenePolicy.draws {
            Self.sceneLog.info("notify \(events.map(\.description).joined(separator: " "), privacy: .public)")
        }
        #endif
        if scenePolicy.draws {
            alerts.play(events)
        } else {
            notices.post(events, units: DisplayUnits.shared.units)
        }
        if events.contains(where: { $0.kind == .arrived }) { routeArrived() }
    }

    /// The end of the planned route. The Live Activity shows its final card;
    /// in the background the recording is saved and the receiver stops. The
    /// search-first flavor also shows the banner and clears the route.
    private func routeArrived() {
        guard !arrivedRide else { return }
        arrivedRide = true
        rideActivity.arrive()
        if AppFlavor.current.searchFirst, gpsMode, route?.exists == true,
           routeChangesInFlight == 0, draggingWaypoint == nil {
            handleArrival(.arrived(destination: routeStart.destination,
                                   foreground: scenePolicy.draws))
            // Takes down what the arriving frame may have set.
            guidance = nil
            courseDeviation = nil
        }
        if !scenePolicy.draws && isRecording { stopRecording() }
        ridingDidChange()
    }

    /// Feeds the arrival rules and does what they ask.
    private func handleArrival(_ event: Arrival.Event) {
        let shownBefore = arrival.banner
        for action in arrival.handle(event) {
            switch action {
            case .startTimer:
                arrivalTask?.cancel()
                arrivalTask = Task { @MainActor [weak self] in
                    try? await Task.sleep(for: .seconds(ArrivalBanner.seconds))
                    guard !Task.isCancelled else { return }
                    self?.handleArrival(.timerFired)
                }
            case .cancelTimer:
                arrivalTask?.cancel()
                arrivalTask = nil
            case .clearRoute:
                clearArrivedRoute()
            }
        }
        if let banner = arrival.banner, banner != shownBefore {
            UIAccessibility.post(notification: .announcement, argument: banner.spokenText)
        }
    }

    /// Clears the arrived route and leaves the ride arrived. Off screen a
    /// recording is ended first; the receiver is released only once the clear
    /// has landed, since the app may be suspended as soon as it stops.
    private func clearArrivedRoute() {
        if !scenePolicy.draws && arrivedRide && isRecording { stopRecording() }
        onRenderQueue({ $0.clearRoute() }) { model, route in
            model.routeClearedByArrival = true
            model.route = route
            model.arrivedRouteClears += 1
            model.setContentDirty()
            model.handleArrival(.routeCleared)
            model.ridingDidChange()
        }
    }

    /// Hands the guidance snapshot to the Live Activity. Nil guidance is not
    /// an end: it is also what the snapshot says on the frame that arrives.
    private func updateRideActivity(_ guidance: PPGuidance?, trip: PPTrip?) {
        guard gpsMode, route != nil, !arrivedRide, !arrival.hidesGuidance,
              let guidance else { return }
        guard guidance.onRoute else {
            let offer = Self.detourButton(for: guidance).flatMap { $0.ends ? nil : $0 }
            rideActivity.show(RideActivityPolicy.offRoute(detour: offer?.label ?? "",
                                                          detourSymbol: offer?.systemImage ?? ""))
            return
        }
        let speed = trip.flatMap { $0.hasSpeed ? $0.speedMetersPerSecond : nil }
        rideActivity.show(RideActivityPolicy.approaching(
            turn: TurnNotifications.turn(guidance.maneuver),
            then: guidance.hasThen ? TurnNotifications.turn(guidance.thenManeuver) : nil,
            distanceMeters: guidance.distanceMeters,
            road: guidance.road,
            roadClass: guidance.roadClass,
            continues: guidance.continues,
            speedMetersPerSecond: speed,
            now: Date(),
            units: DisplayUnits.shared.units))
    }

    /// Puts the detour on offer on the off-route notification. Background
    /// only, like the guidance notifications.
    private func noticeDetour(_ guidance: PPGuidance?) {
        guard gpsMode, route != nil, !arrivedRide, !arrival.hidesGuidance,
              let guidance else { return }
        var offer: DetourNoticeOffer?
        if !guidance.onRoute, guidance.detourKind != .none,
           let button = Self.detourButton(for: guidance) {
            offer = DetourNoticeOffer(turnAround: guidance.detourKind == .turnAround,
                                      label: button.label)
        }
        notices.showDetour(offer, onRoute: guidance.onRoute)
    }

    // MARK: - Render loop

    private func startDisplayLink() {
        let proxy = DisplayLinkProxy { [weak self] in
            // The link fires on the main thread; a hop here would put the
            // render a frame late.
            MainActor.assumeIsolated { self?.tick() }
        }
        let link = CADisplayLink(target: proxy, selector: #selector(DisplayLinkProxy.fire))
        // `.common` so the loop runs while a gesture is tracking.
        link.add(to: .main, forMode: .common)
        link.isPaused = true
        self.link = link
        applyFrameRate()
    }

    /// Hands the display link the rate `framePolicy` gives the current mode.
    private func applyFrameRate() {
        guard let link else { return }
        let rate = framePolicy.rate(gesture: gestureActive, following: gpsMode)
        guard rate != appliedFrameRate else { return }
        appliedFrameRate = rate
        switch rate {
        case .system:
            link.preferredFrameRateRange = .default
        case .fixed(let fps):
            link.preferredFrameRateRange =
                CAFrameRateRange(minimum: fps, maximum: fps, preferred: fps)
        }
    }

    private func setNeedsRender() {
        needsRender = true
        wakeLink()
    }

    /// Unpauses the display link, unless the scene is in the background.
    private func wakeLink() {
        if scenePolicy.draws { link?.isPaused = false }
    }

    /// Marks the picture stale without a camera move.
    private func setContentDirty() {
        contentDirty = true
        setNeedsRender()
    }

    /// Asks for a moving-map tick without marking the picture stale.
    private func setShipDirty() {
        shipDirty = true
        setNeedsRender()
    }

    /// Base-cache counters. Cumulative because a hit and a miss look identical
    /// on screen and the settle frame overwrites the last hit's numbers.
    private var baseHits = 0
    private var baseDraws = 0
    private var lastHitMs = 0.0

    /// Fixes received since launch, for the energy log.
    private var fixCount = 0

    /// Follow frames advanced without drawing, since launch.
    private var cameraSteps = 0

    /// The camera has been stepped away from the drawn frame, so one drawn
    /// frame is owed before the loop pauses.
    private var stepLeftFrameBehind = false

    /// Cost of the last base draw, kept apart from the frame time: a cached
    /// frame reports only its overlay pass.
    private var lastBaseDrawMs = 0.0

    /// Base maps drawn during the current gesture. A pinch's first is always
    /// allowed; see `tick()`.
    private var baseDrawsThisGesture = 0

    /// The finger's last velocity in points per second, for the band's lead.
    private var panVelocity = CGVector.zero

    /// The fling in progress. `gestureActive` stays true while it runs.
    private var coast: Coast?

    /// The chart has been turned by two fingers during this gesture, so the
    /// band is drawn rotation-safe.
    private var turningThisGesture = false

    /// The last frame's base is resampled on screen, or is not the resting
    /// band, so one exact banded frame is owed when the map stops. See
    /// `settle`.
    private var settleOwed = false

    /// The underlay camera last asked for, drawn or failed. A build is started
    /// only when this no longer serves the live camera, so a failure is not
    /// retried every tick.
    private var underlayKey: PPViewport?

    /// Bumped whenever the underlay is dropped, so a build already on the
    /// render queue cannot bring back pixels drawn under the old settings.
    private var underlayGeneration = 0

    /// Soft and blank frames since launch, for `-PPShowStats`: frames on which
    /// some of the screen was the underlay, or the background colour.
    private var softFrames = 0
    private var blankFrames = 0
    private var lastCountedViewport: PPViewport?

    /// Drops the underlay; the next idle loop builds a new one.
    private func dropUnderlay() {
        underlay = nil
        underlayKey = nil
        underlayGeneration += 1
    }

    /// Called where the loop has nothing to draw. Starts an underlay build
    /// when the current one no longer serves the camera, and otherwise pauses
    /// the display link. The render queue is serial, so the build runs only
    /// here or in place of a follow step, never ahead of a frame that is
    /// already waiting.
    private func pauseOrBuildUnderlay(_ vp: PPViewport?) {
        if !buildUnderlayIfStale(vp) { link?.isPaused = true }
    }

    /// Starts an underlay build when the current one no longer serves `vp`.
    /// Returns true when a build was started.
    @discardableResult
    private func buildUnderlayIfStale(_ vp: PPViewport?) -> Bool {
        guard !gestureActive, let renderer, let vp, vp.hasSurface, frame != nil,
              !(underlayKey?.underlayServes(vp) ?? false) else {
            return false
        }
        underlayKey = vp.forUnderlay()
        renderInFlight = true
        let generation = underlayGeneration
        renderQueue.async { [weak self] in
            let result = renderer.renderUnderlay(for: vp)
            Task { @MainActor in
                guard let self else { return }
                self.renderInFlight = false
                // Finished after the app left the screen: rebuilt on return.
                guard self.scenePolicy.draws else {
                    self.underlayKey = nil
                    return
                }
                if generation == self.underlayGeneration,
                   case .success(let underlay) = result {
                    self.underlay = underlay
                    self.mapBackground = underlay.backgroundColor
                }
                // The next tick pauses if nothing else is due.
                self.wakeLink()
            }
        }
        return true
    }

    #if DEBUG
    /// Counts the displayed frame as soft or blank when the base does not
    /// reach the whole live screen. Only frames on which the camera moved are
    /// counted, so an idle display link adds nothing.
    private func countCoverage(_ vp: PPViewport) {
        guard Self.showsStats, let frame,
              lastCountedViewport.map({ !vp.isEquivalent(to: $0) }) ?? true
        else { return }
        lastCountedViewport = vp
        switch frame.baseViewport.coverage(of: vp, underlay: underlay?.viewport) {
        case .sharp: break
        case .underlay: softFrames += 1
        case .background: blankFrames += 1
        @unknown default: break
        }
    }
    #endif

    /// The band to draw the base at for `vp`, or nil for the screen itself.
    /// None when the scale changed since the last frame (no cached base can
    /// serve a zoom, so the band would be paid for and never used) and on the
    /// first frame (no cache yet). `lead` shifts it ahead of a pan, in points.
    private func band(for vp: PPViewport, lead: CGVector = .zero) -> PPViewport? {
        guard let renderer, let last = frame, renderer.bandMargin > 0 else { return nil }
        if last.viewport.scaleDenominator != vp.scaleDenominator { return nil }
        let centre = lead == .zero
            ? vp : vp.panned(by: lead)
        return centre.grown(byMargin: renderer.bandMargin,
                            rotationSafe: gestureActive && turningThisGesture)
    }

    /// Where the pan will have carried the camera `seconds` from now, in
    /// points of content movement, capped inside the band's margin.
    private func lead(for vp: PPViewport, seconds: Double) -> CGVector {
        guard let renderer, panVelocity != .zero else { return .zero }
        let m = renderer.bandMargin
        return CGVector(
            dx: PPBandLead(Double(panVelocity.dx), seconds,
                           m * vp.sizeInPoints.width),
            dy: PPBandLead(Double(panVelocity.dy), seconds,
                           m * vp.sizeInPoints.height))
    }

    /// During a same-scale gesture: true when the base must be drawn now,
    /// because it no longer covers the live camera or because the screen,
    /// predicted one base draw ahead, is within `bandRefreshFraction` of the
    /// band margin of its edge.
    private func bandRefreshDue(_ vp: PPViewport, base: PPViewport,
                                renderer: Renderer) -> Bool {
        if !base.covers(vp, maxTurnDegrees: renderer.baseMaxTurnDegrees) { return true }
        let ahead = lead(for: vp, seconds: lastBaseDrawMs / 1000)
        let predicted = ahead == .zero
            ? vp : vp.panned(by: ahead)
        let shortSide = min(vp.sizeInPoints.width, vp.sizeInPoints.height)
        let marginPx = renderer.bandMargin * Double(shortSide * vp.displayScale)
        return base.bandHeadroom(for: predicted)
            < renderer.bandRefreshFraction * marginPx
    }

    private func tick() {
        guard scenePolicy.draws else {
            link?.isPaused = true
            return
        }
        advanceCoast()
        #if DEBUG
        if let vp = viewport, vp.hasSurface { countCoverage(vp) }
        #endif
        guard !renderInFlight else { return }
        guard needsRender, let renderer, let vp = viewport, vp.hasSurface else {
            // A stepped camera at rest is shown through a sub-point preview
            // transform; draw it once exactly before pausing.
            if stepLeftFrameBehind, let renderer, let vp = viewport, vp.hasSurface {
                draw(vp, renderer: renderer, band: band(for: vp), reuseBase: true)
                return
            }
            // Nothing to draw: pause, unless a settle frame is owed.
            if !settle(renderer: renderer, viewport: viewport) {
                pauseOrBuildUnderlay(viewport)
            }
            return
        }
        if resumeFrameOwed {
            resumeFrameOwed = false
            needsRender = false
            contentDirty = false
            shipDirty = false
            draw(vp, renderer: renderer, band: nil, reuseBase: false)
            return
        }
        var reuseBase = true
        var drawBand = band(for: vp)
        if gestureActive, let last = frame {
            if last.baseViewport.scaleDenominator != vp.scaleDenominator {
                // A pinch misses every frame. After its first draw, a slow
                // base leaves the preview transform to carry it.
                if baseDrawsThisGesture > 0, lastBaseDrawMs > liveRenderBudgetMs {
                    return
                }
            } else if bandRefreshDue(vp, base: last.baseViewport, renderer: renderer) {
                reuseBase = false
                drawBand = band(for: vp, lead: lead(for: vp, seconds: lastBaseDrawMs / 1000))
            }
        }
        // Already showing this viewport and nothing else changed.
        if reuseBase, !contentDirty, let last = frame, vp.isEquivalent(to: last.viewport) {
            needsRender = false
            if shipDirty {
                shipDirty = false
                step(vp, renderer: renderer)
                return
            }
            if !settle(renderer: renderer, viewport: vp) {
                pauseOrBuildUnderlay(vp)
            }
            return
        }
        // A step keeps the cached base, so it must still reach the screen. On
        // a tilted view a small turn sweeps the far corners well past the band.
        if gpsMode, !gestureActive, !contentDirty, let last = frame,
           let moved = followMovement(from: last.viewport, to: vp),
           !framePolicy.drawsFollowFrame(movement: moved),
           last.baseViewport.covers(vp, maxTurnDegrees: 180) {
            // Following never lets the loop pause, so a stale underlay is
            // built in place of this step; the step runs on the next tick.
            if buildUnderlayIfStale(vp) { return }
            needsRender = false
            shipDirty = false
            step(vp, renderer: renderer)
            return
        }

        needsRender = false
        contentDirty = false
        shipDirty = false
        draw(vp, renderer: renderer, band: drawBand, reuseBase: reuseBase)
    }

    /// How far the picture moves from the drawn camera to the live one, in
    /// points, or nil when they differ in anything but centre and rotation.
    private func followMovement(from drawn: PPViewport, to live: PPViewport) -> CGFloat? {
        guard drawn.scaleDenominator == live.scaleDenominator,
              drawn.sizeInPoints == live.sizeInPoints,
              drawn.displayScale == live.displayScale,
              drawn.mmPerPixel == live.mmPerPixel else { return nil }
        let old = live.point(forGeo: drawn.center)
        let now = live.point(forGeo: live.center)
        return FramePolicy.movement(
            centerShift: CGVector(dx: old.x - now.x, dy: old.y - now.y),
            rotationDelta: live.rotationDegrees - drawn.rotationDegrees,
            surface: live.sizeInPoints)
    }

    /// Advances the moving map without drawing. The last frame stays on
    /// screen and `MapScreen`'s preview transform carries the sub-point move.
    private func step(_ vp: PPViewport, renderer: Renderer) {
        renderInFlight = true
        renderQueue.async { [weak self] in
            let step = renderer.stepCamera(at: vp)
            Task { @MainActor in
                guard let self else { return }
                self.renderInFlight = false
                // Finished after the app left the screen; the resume frame
                // replaces it, but its events are still owed.
                guard self.scenePolicy.draws else {
                    self.deliver(step?.guidanceEvents ?? [])
                    return
                }
                if let step {
                    self.cameraSteps += 1
                    // A step at the drawn camera leaves nothing to redraw.
                    if !(self.frame?.viewport.isEquivalent(to: vp) ?? false) {
                        self.stepLeftFrameBehind = true
                    }
                    self.ownship = step.ownship
                    self.trip = step.trip
                    self.guidance = step.guidance
                    self.courseDeviation = step.courseDeviation
                    self.deliver(step.guidanceEvents)
                    self.applyCamera(hasUpdate: step.hasCameraUpdate,
                                     center: step.cameraCenter,
                                     rotation: step.cameraRotationDegrees,
                                     animating: step.cameraIsAnimating)
                }
                self.wakeLink()
            }
        }
    }

    /// Draws the resting band when the loop is about to pause with a
    /// resampled base on screen, or with a base that is not the resting band
    /// (none after a pinch, led or rotation-safe after a drag or turn). The
    /// band is drawn at the live camera and lands on the screen's pixels, so
    /// `MapScreen` displays it unfiltered and the next drag starts covered.
    /// Returns true when a settle was started.
    @discardableResult
    private func settle(renderer: Renderer?, viewport vp: PPViewport?) -> Bool {
        guard settleOwed, let renderer, let vp, vp.hasSurface,
              !gestureActive else { return false }
        needsRender = false
        contentDirty = false
        shipDirty = false
        let resting = vp.grown(byMargin: renderer.bandMargin)
        draw(vp, renderer: renderer, band: resting, reuseBase: false)
        return true
    }

    /// True when `frame` needs a settle: its base is not the size of the
    /// resting band, or, on a flat view, is not on the screen's pixels.
    private func owesSettle(_ frame: PPFrame) -> Bool {
        guard let renderer else { return false }
        let base = frame.baseViewport
        let resting = frame.viewport.grown(byMargin: renderer.bandMargin)
        // A tilted screen always resamples its base through the perspective,
        // and its band is centred ahead of the camera, where the projection's
        // x scale differs; alignment can never hold, so a settle would redraw
        // the same band on every frame.
        if frame.viewport.pitchDegrees == 0, !base.isPixelAligned(to: frame.viewport) {
            return true
        }
        return base.sizeInPoints != resting.sizeInPoints
    }

    private func draw(_ vp: PPViewport, renderer: Renderer,
                      band: PPViewport?, reuseBase: Bool) {
        renderInFlight = true
        stepLeftFrameBehind = false
        renderQueue.async { [weak self] in
            let result = renderer.render(vp, band: band, reuseBase: reuseBase)
            Task { @MainActor in
                guard let self else { return }
                self.renderInFlight = false
                // Finished after the app left the screen; not published, and
                // the resume frame replaces it, but its events are still owed.
                guard self.scenePolicy.draws else {
                    if case .success(let frame) = result { self.deliver(frame.guidanceEvents) }
                    return
                }
                switch result {
                case .success(let frame):
                    self.frame = frame
                    if frame.baseWasDrawn {
                        self.baseDraws += 1
                        self.lastBaseDrawMs = frame.baseMilliseconds
                        if self.gestureActive { self.baseDrawsThisGesture += 1 }
                    } else {
                        self.baseHits += 1
                        self.lastHitMs = frame.renderMilliseconds
                    }
                    self.settleOwed = self.owesSettle(frame)
                    self.ownship = frame.ownship
                    self.trip = frame.trip
                    self.guidance = frame.guidance
                    self.courseDeviation = frame.courseDeviation
                    // After the banner, so the sound and the words a rider
                    // looks up to read describe the same corner.
                    self.deliver(frame.guidanceEvents)
                    #if DEBUG
                    if Self.showsStats { self.status = self.describe(frame) }
                    #endif
                    self.applyCamera(hasUpdate: frame.hasCameraUpdate,
                                     center: frame.cameraCenter,
                                     rotation: frame.cameraRotationDegrees,
                                     animating: frame.cameraIsAnimating)
                case .failure(let error):
                    self.failure = error.localizedDescription
                    // Do not retry a failed settle on every tick.
                    self.settleOwed = false
                }
                // The next tick pauses the loop if nothing is dirty.
                self.wakeLink()
            }
        }
    }

    /// Applies the moving-map camera's answer from a frame or a step. The
    /// scale is left alone (the camera has no opinion on it), and a live
    /// gesture wins outright: the next tick re-bases from wherever the finger
    /// left off.
    private func applyCamera(hasUpdate: Bool, center: PPGeoPoint,
                             rotation: Double, animating: Bool) {
        if hasUpdate, !gestureActive, let vp = viewport {
            viewport = vp.moved(toCenter: center,
                                scaleDenominator: vp.scaleDenominator,
                                rotationDegrees: rotation)
        }
        // Keep the loop awake for the rest of a slew.
        if animating { setNeedsRender() }
    }

    // MARK: - Misc

    var styleName: String { renderer?.styleName ?? "" }

    /// The style carries a map key. Fixed for the pack.
    var hasLegend: Bool { renderer?.hasLegend ?? false }

    /// The map key at the current camera's scale, drawn on the render queue
    /// after any style switch already queued. Empty before the first layout.
    func legend(swatchSize: CGSize) async -> [PPLegendGroup] {
        guard let renderer, let vp = viewport, vp.hasSurface else { return [] }
        return await withCheckedContinuation { continuation in
            renderQueue.async {
                continuation.resume(returning: renderer.legend(at: vp, swatchSize: swatchSize))
            }
        }
    }
    var hasLabelFont: Bool { renderer?.hasLabelFont ?? false }

    /// `current.fvrte` in the active pack's data directory (`ActivePack`).
    /// Nil only if Foundation cannot name it; the route is then not persisted.
    static func routeDocumentURL() -> URL? {
        ActivePack.documents?.appendingPathComponent("current.fvrte")
    }

    /// `points.fvpoints` in the active pack's data directory. The pack's copy
    /// is read-only; the point store seeds this file from it on first launch.
    private static func pointsDocumentURL() -> URL? {
        ActivePack.documents?.appendingPathComponent("points.fvpoints")
    }

    #if DEBUG

    /// The `-PPShowStats` line. `12/68 ms` is a 12 ms overlay pass over a base
    /// that cost 68; `3/– ms` is an overlay pass over a cached base. Feature
    /// and draw counts belong to the base, so on a hit they are the cached
    /// frame's. `soft` and `blank` count moving frames on which the base fell
    /// short of the screen; `under` is the last underlay's draw time.
    private func describe(_ frame: PPFrame) -> String {
        let base = frame.baseWasDrawn
            ? String(format: "%.0f", frame.baseMilliseconds) : "–"
        return String(
            format: "z%ld · %lu features · %lu draws · %.0f/%@ ms · %d/%d cached @%.0f · %d stepped · %d soft %d blank · under %@ · 1:%@",
            frame.queryZoom, frame.featuresQueried, frame.drawsEmitted,
            frame.renderMilliseconds - frame.baseMilliseconds, base,
            baseHits, baseHits + baseDraws, lastHitMs, cameraSteps,
            softFrames, blankFrames,
            underlay.map { String(format: "%.0f ms", $0.renderMilliseconds) } ?? "–",
            Self.scaleFormatter.string(from: NSNumber(value: frame.viewport.scaleDenominator))
                ?? "?")
    }

    private static let scaleFormatter: NumberFormatter = {
        let f = NumberFormatter()
        f.numberStyle = .decimal
        f.maximumFractionDigits = 0
        return f
    }()

    #endif  // DEBUG
}

/// Wraps `PPMap` with the promise that only the render queue touches it.
/// Launch-time constants are read once at construction on the main thread so
/// nothing later has to hop the queue for a value that cannot change.
private final class Renderer: @unchecked Sendable {
    private let map: PPMap
    let styleName: String
    let hasLabelFont: Bool
    /// The pack names a dark style sheet. Fixed for the pack.
    let hasDarkStyle: Bool
    let routeProfileNames: [String]
    /// The pack joins stops with rhumb lines. Fixed for the pack.
    let routeLegsAreStraight: Bool
    /// The graph has beach arcs. Fixed for the pack.
    let beachAvailable: Bool
    /// The graph carries elevation. Fixed for the pack.
    let elevationAvailable: Bool
    let routeDefaultProfile: String
    let pointHitTolerance: Double
    /// The ownship symbol's reach in points; the render gate's margin.
    let ownshipSymbolRadius: Double
    /// The pack's `movingmap.course_up`.
    let initialCourseUp: Bool
    /// The map's extent; shared places outside it are saved but not shown.
    /// Main thread; replaced when an imported chart set opens.
    var homeBounds: PPGeoBounds
    /// Base-cache guard band, from `display.base_cache_band_margin`.
    let bandMargin: Double
    /// `display.band_refresh_fraction`: how close to the band's edge a
    /// gesture may predict the screen before the band is redrawn.
    let bandRefreshFraction: Double
    /// Base-cache rotation tolerance; must match what `PPMap` uses.
    let baseMaxTurnDegrees: Double
    /// Search framing: the closest scale a result is framed at, and how far
    /// up the screen it is pushed.
    let searchFrameMinScale: Double
    let searchFrameTopBias: Double
    /// The pack's seed text for the search box.
    let searchInitialText: String
    /// The pack's symbol-size steps.
    let symbolZoomSteps: [Double]
    /// `display.fling_min_speed_pt` and `display.fling_deceleration`.
    let flingMinSpeedPoints: Double
    let flingDecelerationRate: Double
    /// `display.follow_pitch_deg`: the tilt course-up following applies.
    let followPitchDegrees: Double
    /// `display.follow_fps` and `display.min_move_pt`, for `FramePolicy`.
    let followFramesPerSecond: Double
    let followMinMovePoints: Double
    /// The pack's tide table, or nil. Immutable, so read from any thread.
    let tide: PPTide?
    /// The style has a legend, and the rule file's name for its header.
    let hasLegend: Bool
    let legendRulesName: String
    /// The pack draws ENC charts. Fixed for the pack.
    let drawsCharts: Bool
    /// The pack's S-57 catalogue, for chart imports; nil without charts.
    let chartCatalogURL: URL?

    init(map: PPMap) {
        self.map = map
        drawsCharts = map.drawsCharts
        chartCatalogURL = map.chartCatalogURL
        // The rule file lives in a read-only bundle, so its profiles are
        // constants too.
        styleName = map.styleName
        hasLabelFont = map.hasLabelFont
        hasDarkStyle = map.hasDarkStyle
        routeProfileNames = map.routeProfileNames
        routeLegsAreStraight = map.routeLegsAreStraight
        beachAvailable = map.beachAvailable
        elevationAvailable = map.elevationAvailable
        if let depart = TideClock.override { map.routeDepartureOverride = depart }
        map.routeColoring = MapModel.drawnColoring(MapModel.savedRouteColoring(),
                                                   elevation: elevationAvailable)
        map.routeAdjustments = MapModel.savedRouteAdjustments()
            .mapValues { $0.mapValues { NSNumber(value: $0) } }
        if drawsCharts { Self.apply(ChartSettings.load(from: .standard), to: map) }
        map.overlaysFollowSymbolZoom = AppFlavor.current.overlaysFollowSymbolSize
        routeDefaultProfile = map.routeDefaultProfile
        pointHitTolerance = map.pointHitTolerance
        ownshipSymbolRadius = map.ownshipSymbolRadiusInPoints
        initialCourseUp = map.isCourseUpEnabled
        homeBounds = map.homeBounds
        bandMargin = map.baseCacheBandMargin
        bandRefreshFraction = map.baseCacheRefreshFraction
        baseMaxTurnDegrees = map.baseCacheMaxTurnDegrees
        searchFrameMinScale = map.searchFrameMinScale
        searchFrameTopBias = map.searchFrameTopBias
        searchInitialText = map.searchInitialText
        symbolZoomSteps = map.symbolZoomSteps.map(\.doubleValue)
        flingMinSpeedPoints = map.flingMinSpeedPoints
        flingDecelerationRate = map.flingDecelerationRate
        followPitchDegrees = map.followPitchDegrees
        followFramesPerSecond = map.followFramesPerSecond
        followMinMovePoints = map.followMinMovePoints
        tide = map.tide
        hasLegend = map.hasLegend
        legendRulesName = map.legendRulesName
    }

    /// Render queue only. See `PPMap.h` for `band` and `reuseBase`.
    func render(_ viewport: PPViewport, band: PPViewport?,
                reuseBase: Bool) -> Result<PPFrame, Error> {
        Result { try map.render(viewport, band: band, reuseBase: reuseBase) }
    }

    /// Render queue only. See `PPMap.stepCameraAtViewport:`.
    func stepCamera(at viewport: PPViewport) -> PPCameraStep? {
        map.stepCamera(at: viewport)
    }

    /// Render queue only. See `PPMap.darkStyle`.
    func setDarkStyle(_ dark: Bool) {
        map.darkStyle = dark
    }

    /// Render queue only. See `PPMap`'s chart settings.
    func setChartSettings(_ settings: ChartSettings) {
        Self.apply(settings, to: map)
    }

    private static func apply(_ settings: ChartSettings, to map: PPMap) {
        map.chartSafetyContour = settings.safetyContour
        map.chartSafetyDepth = settings.safetyDepth
        map.chartCategory = PPChartCategory(rawValue: settings.category.rawValue) ?? .all
        map.chartPalette = PPChartPalette(rawValue: settings.palette.rawValue) ?? .automatic
        map.chartDepthsInFeet = settings.depthUnit == .feet
        map.chartNavaidNames = !settings.hideNavaidNames
    }

    /// Render queue only. See `PPMap.chartFeaturesNear:inViewport:tolerance:`.
    func chartFeatures(near tap: CGPoint, in viewport: PPViewport) -> [PPChartFeatureInfo] {
        map.chartFeatures(near: tap, in: viewport, tolerance: map.chartFeatureHitTolerance)
    }

    /// Render queue only. See `PPMap.setLayer(file:visible:)`.
    func setLayer(file: String, visible: Bool) {
        map.setLayer(file: file, visible: visible)
    }

    /// Render queue only. See `PPMap.layerFeature(near:in:tolerance:)`.
    func layerFeature(near tap: CGPoint, in viewport: PPViewport) -> PPLayerFeature? {
        map.layerFeature(near: tap, in: viewport, tolerance: map.chartFeatureHitTolerance)
    }

    /// Render queue only. See `PPMap.aisVisible`.
    func setAisVisible(_ on: Bool) {
        map.aisVisible = on
    }

    /// Render queue only. See `PPMap.pushOpenWatersFrames:`.
    func push(openWatersFrames frames: [PPOpenWatersFrame]) {
        map.push(openWatersFrames: frames)
    }

    /// Render queue only. See `PPMap.pushAisLines:heardAt:`.
    func push(aisLines lines: [String], heardAt: TimeInterval) {
        map.push(aisLines: lines, heardAt: heardAt)
    }

    /// Render queue only. See `PPMap.routeColoring`.
    func setRouteColoring(_ coloring: PPRouteColoring) {
        map.routeColoring = coloring
    }

    /// Render queue only. See `PPMap.replanForAdjustments`.
    func replanForAdjustments() -> PPRouteReplan {
        map.replanForAdjustments()
    }

    /// Render queue only. See `PPMap.clearRouteGhost`.
    func clearRouteGhost() {
        map.clearRouteGhost()
    }

    /// Render queue only. See `PPMap.applyDetour`.
    func applyDetour() -> PPRoute? {
        map.applyDetour()
    }

    /// Render queue only. See `PPMap.cancelDetour`.
    func cancelDetour() -> PPRoute? {
        map.cancelDetour()
    }

    /// Render queue only. See `PPMap.routeAdjustments`.
    func setRouteAdjustments(_ adjustments: [String: [String: Int]]) {
        map.routeAdjustments = adjustments.mapValues { $0.mapValues { NSNumber(value: $0) } }
    }

    /// Render queue only. See `PPMap.legendForViewport:swatchSize:appName:`.
    func legend(at viewport: PPViewport, swatchSize: CGSize) -> [PPLegendGroup] {
        map.legend(for: viewport, swatchSize: swatchSize, appName: AppName.display)
    }

    /// Render queue only. Drops the cached base map; see `PPMap.symbolZoom`.
    func setSymbolZoom(_ zoom: Double) {
        map.symbolZoom = zoom
    }

    /// Render queue only. Drops the cached base map.
    func invalidateBaseLayer() {
        map.invalidateBaseLayer()
    }

    /// Render queue only. See `PPMap.openChartsAtURL:error:`. Returns the
    /// new set's extent, for `homeBounds` on the main thread.
    func openCharts(at url: URL) throws -> PPGeoBounds {
        try map.openCharts(at: url)
        return map.homeBounds
    }

    /// Render queue only. See `PPMap.renderUnderlayForViewport:`.
    func renderUnderlay(for viewport: PPViewport) -> Result<PPUnderlay, Error> {
        Result { try map.renderUnderlay(for: viewport) }
    }

    /// Render queue only.
    func push(_ fix: PPFix) {
        map.push(fix)
    }

    /// Render queue only. See `PPMap.pushCompassHeading:`.
    func push(compassHeading degrees: Double) {
        map.push(compassHeading: degrees)
    }

    /// Render queue only. See `PPMap.resumeFromBackground`.
    func resumeFromBackground() {
        map.resumeFromBackground()
    }

    /// Render queue only. See `PPMap.takeGuidanceEvents`.
    func takeGuidanceEvents() -> [PPGuidanceEvent] {
        map.takeGuidanceEvents()
    }

    /// Render queue only. See `PPMap.currentGuidance`.
    func currentGuidance() -> PPGuidance? { map.currentGuidance() }

    /// Render queue only.
    func currentTrip() -> PPTrip? { map.currentTrip() }

    /// Render queue only.
    func setGpsMode(_ on: Bool) {
        map.isGpsModeEnabled = on
    }

    /// Render queue only. An ObjC BOOL property with an `is…` getter imports
    /// under that name for both reads and writes.
    func setCourseUp(_ on: Bool) {
        map.isCourseUpEnabled = on
    }

    func requestNorthUp() {
        map.requestNorthUp()
    }

    /// Render queue only.
    func stopDemoFeed() {
        map.stopDemoFeed()
    }

    /// Render queue only.
    func startDemoFeed() -> Result<Void, Error> {
        Result { try map.startDemoFeed() }
    }

    /// Render queue only. May load the road graph on first call.
    func describePlace(at coordinate: PPGeoPoint, profile: String,
                       remembering: Bool) -> PPPlace {
        map.describePlace(at: coordinate, profile: profile,
                          remembering: remembering)
    }

    func forgetNamedPlace() {
        map.forgetNamedPlace()
    }

    /// Render queue only.
    func snapTarget(near screenPoint: CGPoint, in viewport: PPViewport,
                    tolerance: Double) -> PPSnapTarget? {
        map.snapTarget(near: screenPoint, in: viewport, tolerance: tolerance)
    }

    var snapTolerance: Double { map.snapTolerance }

    /// Render queue only. The first call builds the search overlays and reads
    /// the road file.
    func search(for text: String, in viewport: PPViewport?) -> [PPSearchResult] {
        map.search(for: text, in: viewport)
    }

    // MARK: Route (render queue only)

    /// A first launch is a route whose `exists` is false, not nil or an error.
    func loadSavedRoute() -> Result<PPRoute, Error> {
        Result { try map.loadSavedRoute() }
    }

    func importRoute(from url: URL) -> Result<PPRoute, Error> {
        Result { try map.importRoute(from: url) }
    }

    func writeRoute(toGpxURL url: URL, name: String) -> Result<Void, Error> {
        Result { try map.writeRoute(toGpxURL: url, name: name) }
    }

    func setRoute(waypoints: [PPWaypoint], profile: String) -> PPRoute {
        map.setRoute(waypoints: waypoints, profile: profile)
    }

    func setRoute(waypoints: [PPWaypoint], profile: String,
                  beachUse: PPBeachUse) -> PPRoute {
        map.setRoute(waypoints: waypoints, profile: profile, beachUse: beachUse)
    }

    func setRoute(waypoints: [PPWaypoint], profile: String, beachUse: PPBeachUse,
                  avoidHills: Bool) -> PPRoute {
        map.setRoute(waypoints: waypoints, profile: profile, beachUse: beachUse,
                     avoidHills: avoidHills)
    }

    func clearRoute() -> PPRoute {
        map.clearRoute()
    }

    func setBeachWind(_ marks: [PPBeachWindMark], warnAt: Double) {
        map.setBeachWind(marks, warnAt: warnAt)
    }

    // MARK: Waypoint drag (render queue only)

    func routeWaypointLabel(near screenPoint: CGPoint, in viewport: PPViewport,
                            tolerance: Double) -> String? {
        map.routeWaypointLabel(near: screenPoint, in: viewport,
                               tolerance: tolerance)
    }

    var routeWaypointHitTolerance: Double { map.routeWaypointHitTolerance }
    var routeWaypointHoldSeconds: Double { map.routeWaypointHoldSeconds }

    func beginRouteWaypointDrag(_ label: String, at screenPoint: CGPoint,
                                in viewport: PPViewport) -> Bool {
        map.beginRouteWaypointDrag(label, at: screenPoint, in: viewport)
    }

    @discardableResult
    func dragRouteWaypoint(to screenPoint: CGPoint,
                           in viewport: PPViewport) -> Bool {
        map.dragRouteWaypoint(to: screenPoint, in: viewport)
    }

    func endRouteWaypointDrag(at screenPoint: CGPoint,
                              in viewport: PPViewport) -> PPRoute {
        map.endRouteWaypointDrag(at: screenPoint, in: viewport)
    }

    func cancelRouteWaypointDrag() -> PPRoute {
        map.cancelRouteWaypointDrag()
    }

    // MARK: Points (render queue only)

    func loadPoints() -> Result<Void, Error> {
        Result { try map.loadPoints() }
    }

    func points() -> [PPMapPoint] { map.points }
    func pointSymbols() -> [PPPointSymbol] { map.pointSymbols }
    func pointFields() -> [PPPointField] { map.pointFields }
    func pointsVisible() -> Bool { map.arePointsVisible }
    // `arePointsVisible` imports under that name for reads and writes.
    func setPointsVisible(_ on: Bool) { map.arePointsVisible = on }
    func pointsWereSeeded() -> Bool { map.pointsWereSeeded }
    func setSelectedPoint(_ id: Int64) { map.selectedPointId = id }
    func pointWriteError() -> String { map.pointWriteError }

    /// Hit-tests the point overlay with the pack's tolerance.
    func point(near tap: CGPoint, in viewport: PPViewport) -> PPMapPoint? {
        map.point(near: tap, in: viewport, tolerance: map.pointHitTolerance)
    }

    /// Names the base map feature under a press with the pack's tolerance.
    /// Render queue only. See `PPMap.mapInfo(near:in:tolerance:)`.
    func mapInfo(near tap: CGPoint, in viewport: PPViewport) -> PPMapInfo? {
        map.mapInfo(near: tap, in: viewport, tolerance: map.chartFeatureHitTolerance)
    }

    func chartFeature(near press: CGPoint, in viewport: PPViewport) -> PPChartFeature? {
        map.chartFeature(near: press, in: viewport,
                         tolerance: map.chartFeatureHitTolerance)
    }

    /// Render queue only.
    func startRecording(to url: URL, name: String) -> Result<Void, Error> {
        Result { try map.startRecording(to: url, name: name) }
    }

    func stopRecording() { map.stopRecording() }
    func recordedPointCount() -> Int { Int(map.recordedPointCount) }

    func beginPointDrag(_ id: Int64, at screenPoint: CGPoint,
                        in viewport: PPViewport) -> Bool {
        map.beginPointDrag(id, at: screenPoint, in: viewport)
    }

    @discardableResult
    func dragPoint(to screenPoint: CGPoint, in viewport: PPViewport) -> Bool {
        map.dragPoint(to: screenPoint, in: viewport)
    }

    @discardableResult
    func endPointDrag(at screenPoint: CGPoint, in viewport: PPViewport) -> Bool {
        map.endPointDrag(at: screenPoint, in: viewport)
    }

    func cancelPointDrag() { map.cancelPointDrag() }

    func add(_ point: PPMapPoint) -> PPMapPoint { map.add(point) }
    func update(_ point: PPMapPoint) -> Bool { map.update(point) }
    func removePoint(id: Int64) -> Bool { map.removePoint(id: id) }
}

// MARK: - Notices

/// A transient message for the user, and whether tapping it opens Settings.
/// A flag rather than a closure: only one notice is actionable, and a flag
/// keeps the banner non-hit-testable in every other case.
struct MapNotice: Equatable {
    let text: String
    /// Tapping the notice opens this app's page in Settings.
    var opensSettings = false
}

// MARK: - Gesture hints

/// The hints for the two gestures with nothing on screen to suggest them:
/// holding the Pins button to add a pin, and holding a route stop to drag it.
///
/// Each is offered at most once per launch until the rider performs it, and
/// never after. Once ever is missed on a phone that is opened for two minutes
/// at a time; every time is nagging.
@MainActor
struct MapHints {
    private static let addedPointKey = "PPHasAddedPoint"
    private static let draggedWaypointKey = "PPHasDraggedWaypoint"

    private var addShownThisLaunch = false
    private var dragShownThisLaunch = false

    /// The add-a-place hint, or nil when it is not due.
    mutating func addPoint() -> String? {
        guard !addShownThisLaunch,
              !UserDefaults.standard.bool(forKey: Self.addedPointKey)
        else { return nil }
        addShownThisLaunch = true
        return "Hold the Pins button or long press on the map to add a pin"
    }

    /// The drag-a-stop hint, or nil when it is not due.
    mutating func dragWaypoint() -> String? {
        guard !dragShownThisLaunch,
              !UserDefaults.standard.bool(forKey: Self.draggedWaypointKey)
        else { return nil }
        dragShownThisLaunch = true
        return "Hold a route stop, then drag it to move the route."
    }

    /// Retires the add-a-place hint for good.
    func pointWasAdded() {
        UserDefaults.standard.set(true, forKey: Self.addedPointKey)
    }

    /// Retires the drag-a-stop hint for good.
    func waypointWasDragged() {
        UserDefaults.standard.set(true, forKey: Self.draggedWaypointKey)
    }
}

// MARK: - Receiver delegate

/// Adapts `PPLocationSourceDelegate` (which requires an `NSObject`) to
/// closures, so `MapModel` can stay a plain Swift type. All callbacks arrive
/// on the main thread because `CLLocationManager` delivers to the run loop it
/// was created on.
private final class LocationProxy: NSObject, PPLocationSourceDelegate {
    private let onFix: @MainActor (PPFix) -> Void
    private let onAuthorization: @MainActor (PPLocationAuthorization) -> Void
    private let onHeading: @MainActor (Double) -> Void
    private let onFailure: @MainActor (Error) -> Void

    init(onFix: @escaping @MainActor (PPFix) -> Void,
         onAuthorization: @escaping @MainActor (PPLocationAuthorization) -> Void,
         onHeading: @escaping @MainActor (Double) -> Void,
         onFailure: @escaping @MainActor (Error) -> Void) {
        self.onFix = onFix
        self.onAuthorization = onAuthorization
        self.onHeading = onHeading
        self.onFailure = onFailure
    }

    func locationSource(_ source: PPLocationSource, didProduceHeading trueDegrees: Double) {
        MainActor.assumeIsolated { onHeading(trueDegrees) }
    }

    func locationSource(_ source: PPLocationSource, didProduce fix: PPFix) {
        MainActor.assumeIsolated { onFix(fix) }
    }

    func locationSource(_ source: PPLocationSource,
                        didChangeAuthorization authorization: PPLocationAuthorization) {
        MainActor.assumeIsolated { onAuthorization(authorization) }
    }

    func locationSource(_ source: PPLocationSource, didFailWithError error: Error) {
        MainActor.assumeIsolated { onFailure(error) }
    }
}

/// `CADisplayLink` retains its target, so the target is this proxy rather
/// than the model.
private final class DisplayLinkProxy: NSObject {
    private let body: () -> Void
    init(body: @escaping () -> Void) { self.body = body }
    @objc func fire() { body() }
}
