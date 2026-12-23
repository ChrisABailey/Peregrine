// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import AppKit
import CxxStdlib
import PeregrineCore
import UniformTypeIdentifiers

/// One map window: the map widget over a status bar (feedback from the map and
/// overlays on the left, scale and series in the centre, position and terrain
/// height under the cursor on the right), with the toolbar, menus and dialogs
/// DeskKit's model calls for.
final class MapWindowController: NSWindowController, NSMenuItemValidation {
    let host: fv.desk.DeskHost
    let canvas: MapCanvasView
    private let compass = CompassButton()
    /// The window title when no overlay file is open: the app and the catalog.
    private var catalogTitle = "Peregrine"
    private let scaleLabel = MapWindowController.label()
    private let productLabel = MapWindowController.label()
    private let feedbackLabel = MapWindowController.label()
    private let positionLabel = MapWindowController.label(monospaced: true)
    private let elevationLabel = MapWindowController.label(monospaced: true)
    private var toolbar: CommandToolbar!
    private var jobSheet: JobSheet?
    /// An OSM tile build's progress in the status bar; the window stays usable.
    private let jobRow = NSStackView()
    private let jobBar = NSProgressIndicator()
    private let jobLabel = MapWindowController.label()
    /// Open options windows, by HostOptionsKind.
    private var optionsWindows: [Int32: OptionsWindowController] = [:]
    private var dataSourcesWindow: DataSourcesWindowController?
    private var overlayManagerWindow: OverlayManagerWindowController?
    private var packBuilderWindow: PackBuilderWindowController?
    private var appearanceObservation: NSKeyValueObservation?
    private var profileWindow: ProfileWindowController?
    private var ownshipWindow: OwnshipWindowController?
    private var routeKeyWindow: RouteKeyWindowController?
    private var layersPanel: LayersPanelController?
    private static let layersShownKey = "layers_panel.shown"
    private var findWindow: FindWindowController?
    private var addWebLayerWindow: AddWebLayerWindowController?
    private var featureFormWindow: FeatureFormWindowController?
    private var attributeTableWindow: AttributeTableWindowController?
    private var layerStyleWindow: LayerStyleWindowController?
    private var propertiesWindow: PropertiesWindowController?
    private var itemInfoWindow: ItemInfoWindowController?
    private var selectWindow: SelectByAttributesWindowController?
    private var ruleFilterWindow: RuleFilterWindowController?
    private var ruleStyleWindow: RuleStyleWindowController?
    private var newLayerWindow: NewLayerWindowController?
    /// Called after the menu model changed; the app rebuilds the menu bar.
    var onMenusChanged: (() -> Void)?

    init() {
        host = fv.desk.DeskHost.Create()
        host.SetPropertiesTabs(true)
        host.SetAppDataDir(std.string(Bundle.main.resourcePath ?? ""))
        let settingsError = String(host.LoadSettings(std.string("")))
        Self.adoptUserDefaults(host)
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString")
            as? String ?? "(unversioned)"
        let logError = String(host.StartLog(std.string(""), std.string(version)))
        if !logError.isEmpty {
            FileHandle.standardError.write(Data("Peregrine: no log file: \(logError)\n".utf8))
        }
        // Overlay packages: the bundle's own, then the user's (port/extensions-plan.md §1c).
        let systemPackages = Bundle.main.resourceURL?.appendingPathComponent("packages").path ?? ""
        let hostVersion = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString")
            as? String ?? ""
        host.LoadPackages(std.string(systemPackages), std.string(""), std.string(hostVersion))
        // The user's tools.json: tools added to or hidden from the Tools menu.
        let toolsError = String(host.LoadToolConfig(std.string("")))
        if !toolsError.isEmpty {
            FileHandle.standardError.write(Data("Peregrine: \(toolsError)\n".utf8))
        }
        // Tools ▸ Build Pippin Pack…: template, rules and font staged under Resources/pack-builder.
        host.EnablePackBuilder(std.string(""))
        // File ▸ Open Pippin Pack…; a pack session draws with the pack's dark style in Dark Mode.
        host.EnablePackSession()
        canvas = MapCanvasView(host: host)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 1100, height: 750),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable],
                              backing: .buffered, defer: false)
        window.title = "Peregrine"
        window.minSize = NSSize(width: 400, height: 300)
        window.tabbingMode = .disallowed
        super.init(window: window)
        appearanceObservation = NSApp.observe(\.effectiveAppearance, options: [.initial]) { [weak self] app, _ in
            let dark = app.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
            DispatchQueue.main.async { self?.host.SetDarkAppearance(dark) }
        }

        // Three equal thirds keep the scale centred whatever the sides hold.
        jobBar.isIndeterminate = false
        jobBar.minValue = 0
        jobBar.maxValue = 1
        jobBar.controlSize = .small
        jobBar.widthAnchor.constraint(equalToConstant: 80).isActive = true
        let jobCancel = NSButton(title: "Cancel", target: self, action: #selector(cancelJob(_:)))
        jobCancel.controlSize = .small
        jobCancel.bezelStyle = .inline
        for v in [jobBar, jobLabel, jobCancel] as [NSView] { jobRow.addArrangedSubview(v) }
        jobRow.spacing = 6
        jobRow.isHidden = true
        let left = NSStackView(views: [feedbackLabel, jobRow])
        let centre = NSStackView()
        centre.addView(scaleLabel, in: .center)
        centre.addView(productLabel, in: .center)
        let right = NSStackView()
        right.addView(positionLabel, in: .trailing)
        right.addView(elevationLabel, in: .trailing)
        for s in [left, centre, right] { s.spacing = 16 }
        let bar = StatusBarView(views: [left, centre, right])
        bar.orientation = .horizontal
        bar.distribution = .fillEqually
        bar.spacing = 16
        bar.edgeInsets = NSEdgeInsets(top: 4, left: 10, bottom: 4, right: 10)
        // The map and the layers panel docked at its right; the map takes the slack.
        let split = NSSplitView()
        split.isVertical = true
        split.dividerStyle = .thin
        split.addArrangedSubview(canvas)
        split.setHoldingPriority(.defaultLow, forSubviewAt: 0)
        let content = NSView()
        for v in [split, bar] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            split.topAnchor.constraint(equalTo: content.topAnchor),
            split.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            split.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            split.bottomAnchor.constraint(equalTo: bar.topAnchor),
            bar.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            bar.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            bar.bottomAnchor.constraint(equalTo: content.bottomAnchor),
        ])
        window.contentView = content
        window.initialFirstResponder = canvas
        compass.translatesAutoresizingMaskIntoConstraints = false
        compass.isHidden = true
        compass.onClick = { [weak self] in self?.execute("map.rotate.north") }
        content.addSubview(compass, positioned: .above, relativeTo: split)
        NSLayoutConstraint.activate([
            compass.topAnchor.constraint(equalTo: canvas.topAnchor, constant: 12),
            compass.trailingAnchor.constraint(equalTo: canvas.trailingAnchor, constant: -12),
            compass.widthAnchor.constraint(equalToConstant: CompassButton.diameter),
            compass.heightAnchor.constraint(equalToConstant: CompassButton.diameter),
        ])
        let layers = LayersPanelController(host: host) { [weak self] in self?.execute($0) }
        layersPanel = layers
        split.addArrangedSubview(layers.view)
        split.setHoldingPriority(.defaultLow + 10, forSubviewAt: 1)
        setLayersShown(host.ShellFlag(std.string(Self.layersShownKey), false))
        canvas.onStatusChange = { [weak self] in self?.refreshStatus() }
        canvas.onError = { [weak self] in self?.present(error: "Peregrine", detail: $0) }
        canvas.onTick = { [weak self] in self?.handle($0) }
        window.toolbarStyle = .unified
        toolbar = CommandToolbar(host: host, target: self)
        toolbar.update(window)
        let context = Unmanaged.passUnretained(self).toOpaque()
        host.SetRequestHandler({ context in
            guard let context else { return }
            let me = Unmanaged<MapWindowController>.fromOpaque(context).takeUnretainedValue()
            MainActor.assumeIsolated { Dialogs.answer(me.host) }
        }, context)
        refreshStatus()
        if !settingsError.isEmpty {
            DispatchQueue.main.async { [weak self] in
                self?.present(error: "Settings could not be read", detail: settingsError)
            }
        }
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    private static func label(monospaced: Bool = false) -> NSTextField {
        let l = NSTextField(labelWithString: "")
        l.font = monospaced ? .monospacedDigitSystemFont(ofSize: 12, weight: .regular)
                            : .systemFont(ofSize: 12)
        l.lineBreakMode = .byTruncatingTail
        l.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        return l
    }

    /// Shows the compass while the chart is turned, its arrow on north.
    private func updateCompass() {
        let degrees = host.Rotation()
        compass.isHidden = degrees == 0
        if degrees != 0 { compass.show(northAt: degrees) }
    }

    /// Copies the host's status bar text and hover tool tip into the window.
    func refreshStatus() {
        scaleLabel.stringValue = String(host.StatusScale())
        productLabel.stringValue = String(host.StatusProduct())
        feedbackLabel.stringValue = String(host.StatusFeedback())
        positionLabel.stringValue = String(host.StatusPosition())
        elevationLabel.stringValue = String(host.StatusElevation())
        let tip = String(host.HoverToolTip())
        let next: String? = tip.isEmpty ? nil : tip
        if canvas.toolTip != next { canvas.toolTip = next }
    }

    // MARK: Catalog and commands

    /// Opens a catalog; on failure shows the error and keeps the current one.
    @discardableResult
    func openCatalog(_ url: URL) -> Bool {
        let error = String(host.OpenCatalog(std.string(url.path)))
        guard error.isEmpty else {
            present(error: "Could not open the map catalog", detail: error)
            return false
        }
        catalogDidChange()
        refreshStatus()
        return true
    }

    /// Opens the last catalog at its last view, else the user's default catalog,
    /// which is made on first launch with the world base map from the bundle.
    /// A problem that still left a catalog open is shown, not fatal.
    /// Returns whether a catalog is open.
    @discardableResult
    func openStartupCatalog() -> Bool {
        let error = String(host.OpenStartupCatalog(std.string("")))
        let path = String(host.CatalogPath())
        let opened = !path.isEmpty && path != ":memory:"
        if opened { catalogDidChange() }
        refreshStatus()
        if !error.isEmpty { present(error: "Could not open the map catalog", detail: error) }
        return opened
    }

    /// Titles the window after the open catalog and remembers it for the
    /// next launch and the Open Recent menu.
    private func catalogDidChange() {
        let path = String(host.CatalogPath())
        guard !path.isEmpty, path != ":memory:" else { return }
        let url = URL(fileURLWithPath: path)
        catalogTitle = "Peregrine \u{2014} \(url.deletingPathExtension().lastPathComponent)"
        updateTitle()
        window?.representedURL = url
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
    }

    /// Titles the window after the current or topmost overlay file, or the
    /// catalog when no overlay file is open.
    private func updateTitle() {
        let document = String(host.DocumentName())
        let title = document.isEmpty ? catalogTitle : document
        if window?.title != title { window?.title = title }
        let pack = String(host.PackSessionName())
        let subtitle = pack.isEmpty ? "" : "Pippin pack: \(pack)"
        if window?.subtitle != subtitle { window?.subtitle = subtitle }
    }

    /// Reacts to what the host reports each display refresh: menus, the
    /// catalog, a background job and notices.
    private func handle(_ t: fv.desk.HostTick) {
        updateTitle()
        updateCompass()
        if t.menus_changed {
            if let window { toolbar.update(window) }
            onMenusChanged?()
        }
        if t.catalog_changed { catalogDidChange() }
        if t.job_changed { updateJob() }
        if t.options_requested {
            let kind = host.TakeOptionsRequest()
            if kind >= 0 { showOptions(kind) }
        }
        if t.sources_requested && host.TakeSourcesRequest() { showDataSources() }
        if t.overlay_manager_requested && host.TakeOverlayManagerRequest() { showOverlayManager() }
        if t.pack_builder_requested && host.TakePackBuilderRequest() { showPackBuilder() }
        if t.pack_builder_changed { packBuilderWindow?.reload() }
        if t.open_pack_requested && host.TakeOpenPackRequest() { chooseAndOpenPack() }
        if t.profile_requested && host.TakeRouteProfileRequest() { showRouteProfile() }
        if t.profile_changed { profileWindow?.reload() }
        if t.ownship_requested && host.TakeOwnshipRequest() { showOwnship() }
        if t.ownship_changed { ownshipWindow?.reload() }
        if t.route_key_requested && host.TakeRouteKeyRequest() { showRouteKey() }
        if t.route_key_hide_requested && host.TakeRouteKeyHideRequest() { routeKeyWindow?.close() }
        routeKeyWindow?.refresh()
        if t.layers_requested && host.TakeLayersRequest() { setLayersShown(true) }
        if t.layers_hide_requested && host.TakeLayersHideRequest() { setLayersShown(false) }
        if t.layers_changed, let panel = layersPanel, !panel.view.isHidden { panel.reload() }
        if t.find_requested && host.TakeFindRequest() { showFind() }
        if t.web_requested && host.TakeAddWebLayerRequest() { showAddWebLayer() }
        if t.web_changed { addWebLayerWindow?.reload() }
        if t.form_requested && host.TakeFeatureFormRequest() { showFeatureForm() }
        if t.table_requested && host.TakeAttributeTableRequest() { showAttributeTable() }
        if t.style_requested && host.TakeLayerStyleRequest() { showLayerStyle() }
        if t.new_layer_requested && host.TakeNewLayerRequest() { showNewLayer() }
        if t.properties_requested && host.TakeLayerPropertiesRequest() { showProperties() }
        if t.info_requested && host.TakeItemInfoRequest() { showItemInfo() }
        if t.select_requested && host.TakeSelectByAttributesRequest() { showSelectByAttributes() }
        let afterRule: () -> Void = { [weak self] in self?.layersPanel?.reload() }
        let ruleParent = window
        if t.add_rule_requested && host.TakeAddRuleRequest() {
            RulePrompts.addRule(host: host, window: ruleParent, done: afterRule)
        }
        if t.rule_rename_requested && host.TakeRuleRenameRequest() {
            RulePrompts.rename(host: host, window: ruleParent, done: afterRule)
        }
        if t.rule_type_requested && host.TakeRuleTypeRequest() {
            RulePrompts.changeType(host: host, window: ruleParent, done: afterRule)
        }
        if t.rule_filter_requested && host.TakeRuleFilterRequest() { showRuleFilter() }
        if t.rule_style_requested && host.TakeRuleStyleRequest() { showRuleStyle() }
        if t.features_changed { featuresDidChange() }
        let notice = String(host.TakeNotice())
        if !notice.isEmpty { present(notice: notice) }
    }

    /// Brings up the options window of `kind` on the model the core just
    /// opened, reusing the window when it is already showing.
    private func showOptions(_ kind: Int32) {
        if let existing = optionsWindows[kind] {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = OptionsWindowController(host: host, kind: kind)
        controller.onClose = { [weak self] in self?.optionsWindows[kind] = nil }
        optionsWindows[kind] = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the Map Data Sources window, reusing it when it is showing.
    private func showDataSources() {
        if let existing = dataSourcesWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = DataSourcesWindowController(host: host)
        controller.onClose = { [weak self] in self?.dataSourcesWindow = nil }
        controller.presentError = { message, detail, parent in
            let alert = NSAlert()
            alert.alertStyle = .warning
            alert.messageText = message
            alert.informativeText = detail
            if let parent { alert.beginSheetModal(for: parent) } else { alert.runModal() }
        }
        dataSourcesWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the Overlay Manager, reusing it when it is showing.
    @discardableResult
    func showOverlayManager() -> OverlayManagerWindowController {
        if let existing = overlayManagerWindow {
            existing.reload()
            existing.showWindow(nil)
            return existing
        }
        let controller = OverlayManagerWindowController(host: host)
        controller.onClose = { [weak self] in self?.overlayManagerWindow = nil }
        overlayManagerWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
        return controller
    }

    /// Brings up Build Pippin Pack, reusing it when it is showing.
    private func showPackBuilder() {
        if let existing = packBuilderWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = PackBuilderWindowController(host: host)
        controller.onClose = { [weak self] in self?.packBuilderWindow = nil }
        controller.onOpenPack = { [weak self] path in self?.openPack(path) }
        packBuilderWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// File ▸ Open Pippin Pack…: a pack folder, its pack.json or a .pippinpack.
    private func chooseAndOpenPack() {
        guard let window else { return }
        let panel = NSOpenPanel()
        panel.message = "Choose a Pippin pack: its folder, pack.json or a .pippinpack file."
        panel.prompt = "Open Pack"
        panel.canChooseDirectories = true
        panel.canChooseFiles = true
        panel.allowsMultipleSelection = false
        var types: [UTType] = [.json]
        if let pack = UTType(filenameExtension: "pippinpack") { types.append(pack) }
        panel.allowedContentTypes = types
        panel.beginSheetModal(for: window) { [weak self] response in
            guard response == .OK, let url = panel.url else { return }
            self?.openPack(url.path)
        }
    }

    /// Opens `path` as a pack session, reporting a failure.
    func openPack(_ path: String) {
        let error = String(host.OpenPack(std.string(path)))
        if !error.isEmpty {
            present(error: "Could not open the pack", detail: error)
        } else {
            let skipped = String(host.PackSessionProblems())
            if !skipped.isEmpty { present(error: "Some of the pack's layers were not opened", detail: skipped) }
        }
        window?.makeKeyAndOrderFront(nil)
    }

    /// Opens the Overlay Manager on the install confirmation for `path`, as a
    /// double-clicked .pgpkg does.
    func installPackage(path: String) {
        showOverlayManager().confirmInstall(path: path)
    }

    /// Brings up the route elevation profile window, reusing it when it is showing.
    private func showRouteProfile() {
        if let existing = profileWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = ProfileWindowController(host: host)
        controller.onClose = { [weak self] in self?.profileWindow = nil }
        profileWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the Ownship window, reusing it when it is showing.
    private func showOwnship() {
        if let existing = ownshipWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = OwnshipWindowController(host: host)
        controller.onClose = { [weak self] in self?.ownshipWindow = nil }
        ownshipWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the Route Key window, reusing it when it is showing, and
    /// tells the core so the toggle shows it checked.
    private func showRouteKey() {
        if let existing = routeKeyWindow {
            existing.refresh()
            existing.showWindow(nil)
            return
        }
        let controller = RouteKeyWindowController(host: host)
        controller.onClose = { [weak self] in
            self?.routeKeyWindow = nil
            self?.host.SetRouteKeyShown(false)
        }
        routeKeyWindow = controller
        if let main = window, let panel = controller.window {
            // Beside the map's top-right corner, clear of the toolbar.
            let frame = main.frame
            panel.setFrameTopLeftPoint(NSPoint(x: frame.maxX - panel.frame.width - 16,
                                               y: frame.maxY - 80))
        }
        controller.showWindow(nil)
        host.SetRouteKeyShown(true)
    }

    /// Brings up the Find dialog, reusing it when it is showing.
    private func showFind() {
        if let existing = findWindow {
            existing.showWindow(nil)
            existing.focusField()
            return
        }
        let controller = FindWindowController(host: host)
        controller.onClose = { [weak self] in self?.findWindow = nil }
        findWindow = controller
        if let panel = controller.window, let main = window {
            // Under the map window's top-left corner, inside the screen.
            let frame = main.frame
            panel.setFrameTopLeftPoint(NSPoint(x: frame.minX + 40, y: frame.maxY - 60))
        }
        controller.showWindow(nil)
        controller.focusField()
    }

    private func showAddWebLayer() {
        if let existing = addWebLayerWindow {
            existing.showWindow(nil)
            existing.focusField()
            return
        }
        let controller = AddWebLayerWindowController(host: host)
        controller.onClose = { [weak self] in self?.addWebLayerWindow = nil }
        addWebLayerWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
        controller.focusField()
    }

    /// Shows or hides the docked layers panel, tells the core (the toolbar
    /// toggle's checked state) and remembers the choice for the next launch.
    private func setLayersShown(_ shown: Bool) {
        guard let panel = layersPanel else { return }
        if shown { panel.reload() }
        panel.view.isHidden = !shown
        host.SetLayersShown(shown)
        host.SetShellFlag(std.string(Self.layersShownKey), shown)
    }

    /// Brings up the feature form on the model the core just opened.
    private func showFeatureForm() {
        if let existing = featureFormWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = FeatureFormWindowController(host: host)
        controller.onClose = { [weak self] in self?.featureFormWindow = nil }
        featureFormWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the attribute table on the model the core just opened.
    private func showAttributeTable() {
        if let existing = attributeTableWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = AttributeTableWindowController(host: host)
        controller.onClose = { [weak self] in self?.attributeTableWindow = nil }
        attributeTableWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the style dialog on the model the core just opened.
    private func showLayerStyle() {
        if let existing = layerStyleWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = LayerStyleWindowController(host: host)
        controller.onClose = { [weak self] in self?.layerStyleWindow = nil }
        layerStyleWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the Properties dialog of a layer or source, rebuilt for the
    /// tabs the core just opened.
    private func showProperties() {
        if let existing = propertiesWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = PropertiesWindowController(host: host)
        controller.onClose = { [weak self] in self?.propertiesWindow = nil }
        propertiesWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up Get Info on the sheet the map menu just asked for.
    private func showItemInfo() {
        if let existing = itemInfoWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = ItemInfoWindowController(host: host)
        controller.onClose = { [weak self] in self?.itemInfoWindow = nil }
        itemInfoWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up Select by Attributes on the query the core just opened.
    private func showSelectByAttributes() {
        if let existing = selectWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = SelectByAttributesWindowController(host: host)
        controller.onClose = { [weak self] in self?.selectWindow = nil }
        selectWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the rule filter builder the core just opened.
    private func showRuleFilter() {
        if let existing = ruleFilterWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = RuleFilterWindowController(host: host)
        controller.onClose = { [weak self] in self?.ruleFilterWindow = nil }
        ruleFilterWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the style pages of the rule the core just opened.
    private func showRuleStyle() {
        if let existing = ruleStyleWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = RuleStyleWindowController(host: host)
        controller.onClose = { [weak self] in self?.ruleStyleWindow = nil }
        ruleStyleWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Brings up the New Feature Layer dialog on a fresh model.
    private func showNewLayer() {
        if let existing = newLayerWindow {
            existing.reload()
            existing.showWindow(nil)
            return
        }
        let controller = NewLayerWindowController(host: host)
        controller.onClose = { [weak self] in self?.newLayerWindow = nil }
        newLayerWindow = controller
        controller.window?.center()
        controller.showWindow(nil)
    }

    /// Closes a form, table or style dialog whose model closed, follows the
    /// tabs of Properties, and refreshes the table. The form is not rebuilt
    /// here: it holds the user's edits.
    private func featuresDidChange() {
        if !host.FeatureFormOpen() { featureFormWindow?.close() }
        // The style dialog shows one feature's style; a layer's style is a tab of Properties.
        if !(host.LayerStyleOpen() && host.LayerStyleIsFeature()) { layerStyleWindow?.dismiss() }
        if let propertiesWindow, !propertiesWindow.refresh() { propertiesWindow.close() }
        if let selectWindow, !selectWindow.refresh() { selectWindow.close() }
        if let ruleFilterWindow, !ruleFilterWindow.refresh() { ruleFilterWindow.close() }
        // Unedited pages follow undo and the rule menu; a draft with edits is left alone.
        if let ruleStyleWindow {
            if !ruleStyleWindow.refresh() { ruleStyleWindow.close() }
            else if !host.RuleStyleDirty() { ruleStyleWindow.reload() }
        }
        if host.AttributeTableOpen() { attributeTableWindow?.reload() } else { attributeTableWindow?.close() }
    }

    /// Shows, advances or dismisses the progress of a background job: a sheet
    /// for a catalog build or import, the status bar for an OSM tile build.
    private func updateJob() {
        guard host.JobActive() else {
            jobSheet?.end()
            jobSheet = nil
            jobRow.isHidden = true
            return
        }
        if host.JobIsOsmTiles() {
            jobSheet?.end()
            jobSheet = nil
            jobRow.isHidden = false
            jobBar.doubleValue = host.JobFraction()
            jobLabel.stringValue = String(host.JobText())
            return
        }
        jobRow.isHidden = true
        if jobSheet == nil, let window {
            let sheet = JobSheet(title: "Building the map catalog") { [weak self] in
                self?.host.CancelJob()
            }
            sheet.begin(on: window)
            jobSheet = sheet
        }
        jobSheet?.update(fraction: host.JobFraction(), text: String(host.JobText()))
    }

    @objc private func cancelJob(_ sender: Any?) { host.CancelJob() }

    /// Moves the camera; `scale` defaults to the current one.
    func goTo(lat: Double, lon: Double, scale: Double? = nil) {
        host.GoTo(lat, lon, scale ?? host.ScaleDenom())
    }

    /// Remembers the camera for the next launch with the same catalog.
    func saveView() {
        // The remembered camera is the user's own, not a pack session's home view.
        if host.PackSessionName().size() > 0 { host.ClosePack() }
        host.RememberView()
        _ = host.SaveUserSettings()
    }

    /// Returns to the camera saved by `saveView()`; false when there is none.
    @discardableResult
    func restoreView() -> Bool { host.RestoreView() }

    /// Moves interface state an earlier build kept in UserDefaults into the
    /// shared shell state, once, then removes it from UserDefaults.
    private static func adoptUserDefaults(_ host: fv.desk.DeskHost) {
        let d = UserDefaults.standard
        if let path = d.string(forKey: "LastCatalog"), String(host.LastCatalog()).isEmpty {
            host.SetShellState(std.string("last_catalog"), std.string(path))
        }
        if let v = d.array(forKey: "LastView") as? [Double], v.count == 3,
           String(host.ShellState(std.string("last_view"))).isEmpty {
            host.SetShellState(std.string("last_view"), std.string("\(v[0]),\(v[1]),\(v[2])"))
        }
        if d.object(forKey: "LayersPanelShown") != nil {
            host.SetShellFlag(std.string(layersShownKey), d.bool(forKey: "LayersPanelShown"))
        }
        if let viewOnly = d.object(forKey: "FindMapViewOnly") as? Bool {
            host.SetShellFlag(std.string("find.map_view_only"), viewOnly)
        }
        for key in ["LastCatalog", "LastView", "LayersPanelShown", "FindMapViewOnly"] {
            d.removeObject(forKey: key)
        }
    }

    func execute(_ command: String) {
        let error = String(host.Execute(std.string(command)))
        if !error.isEmpty { present(error: "Command failed", detail: error) }
        if host.QuitRequested() { NSApp.terminate(nil) }
    }

    /// Help ▸ Show Log: opens today's log file in the default viewer (Console).
    @objc func showLog(_ sender: Any?) {
        let path = String(host.LogFilePath())
        guard !path.isEmpty else {
            present(error: "No log file", detail: "The application log could not be started.")
            return
        }
        NSWorkspace.shared.open(URL(fileURLWithPath: path))
    }

    /// The action of every generated menu item and toolbar button: the
    /// command id is the menu item's represented object or the button's
    /// identifier.
    private static let arrowKeys: Set<String> = Set(
        [NSLeftArrowFunctionKey, NSRightArrowFunctionKey, NSUpArrowFunctionKey, NSDownArrowFunctionKey]
            .map { String(UnicodeScalar(UInt32($0))!) })

    @objc func runCommand(_ sender: Any?) {
        if let item = sender as? NSMenuItem, let id = item.representedObject as? String {
            execute(id)
        } else if let view = sender as? NSView, let id = view.identifier?.rawValue {
            execute(id)
        }
    }

    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        guard let id = item.representedObject as? String else { return true }
        // A modified arrow (Rotate's Option-Left) is also line and word motion
        // in text. A disabled item does not take its key equivalent, so the
        // key reaches the field that has focus.
        if Self.arrowKeys.contains(item.keyEquivalent),
           NSApp.keyWindow?.firstResponder is NSTextView {
            return false
        }
        item.state = host.IsChecked(std.string(id)) ? .on : .off
        return host.IsEnabled(std.string(id))
    }

    func present(notice: String) {
        let alert = NSAlert()
        alert.alertStyle = .informational
        alert.messageText = notice
        if let window { alert.beginSheetModal(for: window) } else { alert.runModal() }
    }

    func present(error message: String, detail: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.informativeText = detail
        if let window { alert.beginSheetModal(for: window) } else { alert.runModal() }
    }

    /// Writes the window's content (map and status bar) as a PNG, rendered
    /// from its layer tree as the window server composites it.
    func writeSnapshot(to url: URL) throws {
        canvas.renderNow()
        refreshStatus()
        guard let view = window?.contentView else { throw CocoaError(.fileWriteUnknown) }
        view.displayIfNeeded()
        let scale = window?.backingScaleFactor ?? 1
        let size = view.bounds.size
        guard let layer = view.layer,
              let rep = NSBitmapImageRep(bitmapDataPlanes: nil,
                                         pixelsWide: Int(size.width * scale),
                                         pixelsHigh: Int(size.height * scale),
                                         bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                                         isPlanar: false, colorSpaceName: .deviceRGB,
                                         bytesPerRow: 0, bitsPerPixel: 0),
              let ctx = NSGraphicsContext(bitmapImageRep: rep) else {
            throw CocoaError(.fileWriteUnknown)
        }
        ctx.cgContext.scaleBy(x: scale, y: scale)
        layer.render(in: ctx.cgContext)
        guard let png = rep.representation(using: .png, properties: [:]) else {
            throw CocoaError(.fileWriteUnknown)
        }
        try png.write(to: url)
        let status = [host.StatusScale(), host.StatusProduct(), host.StatusMessage()].map { String($0) }
        FileHandle.standardError.write(Data("\(url.lastPathComponent): \(status.joined(separator: " | "))\n".utf8))
    }
}

/// The status bar row; paints the window background so a snapshot of the
/// content view shows it as the window does.
final class StatusBarView: NSStackView {
    // Fills its bounds, not dirtyRect: views do not clip to bounds by default
    // (macOS 14 SDK), and dirtyRect can reach over the map.
    override func draw(_ dirtyRect: NSRect) {
        NSColor.windowBackgroundColor.setFill()
        bounds.fill()
        NSColor.separatorColor.setFill()
        NSRect(x: bounds.minX, y: bounds.maxY - 1, width: bounds.width, height: 1).fill()
    }
}
