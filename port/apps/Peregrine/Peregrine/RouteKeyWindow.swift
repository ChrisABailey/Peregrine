// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import AppKit
import CxxStdlib
import PeregrineCore

/// The Route Key window: how the current route's profile prices each kind of
/// way, a slider per row to adjust it, and the route's colour-by. Everything
/// comes from the `DeskHost` `RouteKey*` accessors; `refresh` rebuilds the
/// window only when `RouteKeyGeneration` moves.
@MainActor
final class RouteKeyWindowController: NSWindowController, NSWindowDelegate {
    let host: fv.desk.DeskHost
    /// Called once the window has closed.
    var onClose: (() -> Void)?

    private let coloring = NSSegmentedControl(labels: ["Plain", "Slope", "Path type"],
                                              trackingMode: .selectOne, target: nil, action: nil)
    private let slopeCaption = NSTextField(wrappingLabelWithString: "")
    private let slopeLegend = NSStackView()
    private let profile = NSTextField(labelWithString: "")
    private let empty = NSTextField(labelWithString: "Select or edit a route to see its key.")
    private let groups = NSStackView()
    private let scroll = NSScrollView()
    private let error = NSTextField(wrappingLabelWithString: "")
    private let reset = NSButton(title: "Reset all", target: nil, action: nil)

    private var generation: UInt64?
    /// Sections the user closed, by title; the rest are open.
    private var collapsed: Set<String> = []

    init(host: fv.desk.DeskHost) {
        self.host = host
        let window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 380, height: 560),
                             styleMask: [.titled, .closable, .resizable, .utilityWindow,
                                         .nonactivatingPanel],
                             backing: .buffered, defer: true)
        window.title = "Route Key"
        window.isFloatingPanel = true
        window.hidesOnDeactivate = false
        window.becomesKeyOnlyIfNeeded = true
        window.minSize = NSSize(width: 320, height: 240)
        super.init(window: window)
        window.delegate = self

        coloring.target = self
        coloring.action = #selector(chooseColoring)
        let colorBy = NSStackView(views: [NSTextField(labelWithString: "Color by:"), coloring])
        colorBy.spacing = 8
        for label in [slopeCaption, profile, error] {
            label.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            label.textColor = .secondaryLabelColor
        }
        error.textColor = .systemRed
        slopeLegend.spacing = 6
        empty.textColor = .secondaryLabelColor

        groups.orientation = .vertical
        groups.alignment = .leading
        groups.spacing = 10
        groups.translatesAutoresizingMaskIntoConstraints = false
        let document = FlippedView()
        document.translatesAutoresizingMaskIntoConstraints = false
        document.addSubview(groups)
        scroll.documentView = document
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.borderType = .noBorder
        NSLayoutConstraint.activate([
            groups.leadingAnchor.constraint(equalTo: document.leadingAnchor),
            groups.trailingAnchor.constraint(equalTo: document.trailingAnchor),
            groups.topAnchor.constraint(equalTo: document.topAnchor),
            groups.bottomAnchor.constraint(equalTo: document.bottomAnchor),
            document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor),
        ])

        reset.target = self
        reset.action = #selector(resetAll)
        reset.bezelStyle = .rounded

        let stack = NSStackView(views: [colorBy, slopeCaption, slopeLegend, profile, empty,
                                        scroll, error, reset])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 8
        stack.edgeInsets = NSEdgeInsets(top: 12, left: 12, bottom: 12, right: 12)
        for view in [scroll, slopeCaption, error] as [NSView] {
            view.leadingAnchor.constraint(equalTo: stack.leadingAnchor, constant: 12).isActive = true
            view.trailingAnchor.constraint(equalTo: stack.trailingAnchor, constant: -12).isActive = true
        }
        scroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 120).isActive = true
        stack.setCustomSpacing(12, after: slopeLegend)
        window.contentView = stack
        refresh()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    /// Rebuilds the window when the key changed since the last call.
    func refresh() {
        let next = host.RouteKeyGeneration()
        guard next != generation else { return }
        generation = next
        rebuild()
    }

    // MARK: Building

    private func rebuild() {
        let hasRoute = host.RouteKeyHasRoute()
        let mode = Int(host.RouteKeyColoring())
        coloring.isEnabled = hasRoute
        coloring.selectedSegment = hasRoute ? mode : -1
        let slopeOK = host.RouteKeySlopeEnabled()
        let reason = String(host.RouteKeySlopeReason())
        coloring.setEnabled(slopeOK, forSegment: 1)
        coloring.setToolTip(slopeOK ? nil : reason, forSegment: 1)
        slopeCaption.stringValue = hasRoute && !slopeOK ? "Slope: \(reason)" : ""
        slopeCaption.isHidden = slopeCaption.stringValue.isEmpty
        buildSlopeLegend(shown: hasRoute && mode == 1)

        empty.isHidden = hasRoute
        scroll.isHidden = !hasRoute
        reset.isHidden = !hasRoute
        reset.isEnabled = host.RouteKeyAdjusted()
        let name = String(host.RouteKeyProfile())
        profile.stringValue = hasRoute && !name.isEmpty ? "Profile: \(name)" : ""
        profile.isHidden = profile.stringValue.isEmpty

        for view in groups.arrangedSubviews { view.removeFromSuperview() }
        guard hasRoute else { return }
        let swatches = mode == 2
        for g in 0..<host.RouteKeyGroupCount() {
            groups.addArrangedSubview(section(g, swatches: swatches))
        }
    }

    /// The slope ramp the route is drawn with, one chip per legend stop.
    private func buildSlopeLegend(shown: Bool) {
        for view in slopeLegend.arrangedSubviews { view.removeFromSuperview() }
        slopeLegend.isHidden = !shown
        guard shown else { return }
        for i in 0..<host.RouteKeySlopeStopCount() {
            let grade = host.RouteKeySlopeStopGrade(i)
            let rgba = host.RouteKeySlopeStopColor(i)
            // Level ground has no halo: the route keeps its own colour.
            let chip = Swatch(color: rgba & 0xFF == 0 ? .clear : Self.color(rgba))
            chip.layer?.borderWidth = rgba & 0xFF == 0 ? 1 : 0
            chip.layer?.borderColor = NSColor.tertiaryLabelColor.cgColor
            let text = grade == 0 ? "Level" : String(format: "%+g%%", grade)
            let label = NSTextField(labelWithString: text)
            label.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            let item = NSStackView(views: [chip, label])
            item.spacing = 3
            item.toolTip = grade > 0 ? "Climb" : grade < 0 ? "Descent" : "Level"
            slopeLegend.addArrangedSubview(item)
        }
    }

    /// One accordion section: a disclosure title, its subtitle and its rows.
    private func section(_ g: Int32, swatches: Bool) -> NSView {
        let title = String(host.RouteKeyGroupTitle(g))
        let open = !collapsed.contains(title)
        let header = NSButton(title: title, target: self, action: #selector(toggleSection(_:)))
        header.setButtonType(.pushOnPushOff)
        header.bezelStyle = .disclosure
        header.title = ""
        header.state = open ? .on : .off
        header.identifier = NSUserInterfaceItemIdentifier(title)
        let heading = NSTextField(labelWithString: title)
        heading.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        let headerRow = NSStackView(views: [header, heading])
        headerRow.spacing = 4

        let box = NSStackView(views: [headerRow])
        box.orientation = .vertical
        box.alignment = .leading
        box.spacing = 6
        let subtitle = String(host.RouteKeyGroupSubtitle(g))
        if !subtitle.isEmpty {
            let caption = NSTextField(wrappingLabelWithString: subtitle)
            caption.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            caption.textColor = .secondaryLabelColor
            box.addArrangedSubview(caption)
            caption.widthAnchor.constraint(equalTo: box.widthAnchor).isActive = true
        }
        guard open else { return box }
        for r in 0..<host.RouteKeyRowCount(g) {
            let row = self.row(g, r, swatch: swatches)
            box.addArrangedSubview(row)
            row.widthAnchor.constraint(equalTo: box.widthAnchor).isActive = true
        }
        return box
    }

    /// One way of the key: its swatch and name, what the profile makes of it,
    /// and its slider with the current stop's word.
    private func row(_ g: Int32, _ r: Int32, swatch: Bool) -> NSView {
        var top: [NSView] = []
        if host.RouteKeyRowAdjusted(g, r) {
            let dot = Swatch(color: .controlAccentColor, side: 6)
            dot.toolTip = "Adjusted"
            top.append(dot)
        }
        if swatch && host.RouteKeyRowHasSwatch(g, r) {
            top.append(Swatch(color: Self.color(host.RouteKeyRowSwatch(g, r))))
        }
        let label = NSTextField(labelWithString: String(host.RouteKeyRowLabel(g, r)))
        label.font = .systemFont(ofSize: NSFont.systemFontSize, weight: .medium)
        top.append(label)
        let detail = String(host.RouteKeyRowDetail(g, r))
        if !detail.isEmpty {
            let d = NSTextField(labelWithString: detail)
            d.textColor = .secondaryLabelColor
            d.lineBreakMode = .byTruncatingTail
            d.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            top.append(d)
        }
        let locked = host.RouteKeyRowLocked(g, r)
        if locked {
            let lock = NSImageView(image: NSImage(systemSymbolName: "lock.fill",
                                                  accessibilityDescription: "Locked") ?? NSImage())
            lock.contentTintColor = .secondaryLabelColor
            top.append(lock)
        }
        let topRow = NSStackView(views: top)
        topRow.spacing = 5

        let box = NSStackView(views: [topRow])
        box.orientation = .vertical
        box.alignment = .leading
        box.spacing = 3
        box.edgeInsets = NSEdgeInsets(top: 0, left: 20, bottom: 0, right: 0)

        let sentence = String(host.RouteKeyRowSentence(g, r))
        if !sentence.isEmpty { box.addArrangedSubview(caption(sentence, in: box)) }

        let stops = Int(host.RouteKeyRowStopCount(g, r))
        if stops > 1 {
            let stop = Int(host.RouteKeyRowStop(g, r))
            let slider = KeySlider(defaultStop: Int(host.RouteKeyRowDefaultStop(g, r)))
            slider.minValue = 0
            slider.maxValue = Double(stops - 1)
            slider.numberOfTickMarks = stops
            slider.allowsTickMarkValuesOnly = true
            slider.tickMarkPosition = .below
            slider.integerValue = max(stop, 0)
            slider.isContinuous = false
            slider.isEnabled = !locked
            slider.tag = Int(g) << 16 | Int(r)
            slider.target = self
            slider.action = #selector(moveSlider(_:))
            slider.setContentHuggingPriority(.defaultLow, for: .horizontal)
            let defaultWord = String(host.RouteKeyRowStopWord(g, r, host.RouteKeyRowDefaultStop(g, r)))
            slider.toolTip = defaultWord.isEmpty ? nil : "Default: \(defaultWord)"
            let word = NSTextField(labelWithString: String(host.RouteKeyRowStopWord(g, r, Int32(max(stop, 0)))))
            word.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            word.widthAnchor.constraint(equalToConstant: 92).isActive = true
            let sliderRow = NSStackView(views: [slider, word])
            sliderRow.spacing = 8
            box.addArrangedSubview(sliderRow)
            sliderRow.widthAnchor.constraint(equalTo: box.widthAnchor, constant: -20).isActive = true
        }
        if locked {
            let reason = String(host.RouteKeyRowLockReason(g, r))
            if !reason.isEmpty { box.addArrangedSubview(caption(reason, in: box)) }
        }
        return box
    }

    /// A small secondary wrapping label as wide as `box`'s content.
    private func caption(_ text: String, in box: NSStackView) -> NSTextField {
        let c = NSTextField(wrappingLabelWithString: text)
        c.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        c.textColor = .secondaryLabelColor
        c.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        c.preferredMaxLayoutWidth = 300
        return c
    }

    /// An `NSColor` from 0xRRGGBBAA.
    private static func color(_ rgba: UInt32) -> NSColor {
        NSColor(srgbRed: CGFloat(rgba >> 24 & 0xFF) / 255, green: CGFloat(rgba >> 16 & 0xFF) / 255,
                blue: CGFloat(rgba >> 8 & 0xFF) / 255, alpha: CGFloat(rgba & 0xFF) / 255)
    }

    // MARK: Actions

    /// Shows the core's refusal, or clears the last one.
    private func report(_ message: std.string) {
        error.stringValue = String(message)
        error.isHidden = error.stringValue.isEmpty
        refresh()
    }

    @objc private func chooseColoring() {
        report(host.SetRouteKeyColoring(Int32(coloring.selectedSegment)))
    }

    @objc private func moveSlider(_ sender: NSSlider) {
        report(host.SetRouteKeyStop(Int32(sender.tag >> 16), Int32(sender.tag & 0xFFFF),
                                    Int32(sender.integerValue)))
    }

    @objc private func resetAll() { report(host.ResetRouteKey()) }

    @objc private func toggleSection(_ sender: NSButton) {
        guard let title = sender.identifier?.rawValue else { return }
        if sender.state == .on { collapsed.remove(title) } else { collapsed.insert(title) }
        rebuild()
    }

    func windowWillClose(_ notification: Notification) {
        onClose?()
    }
}

/// A document view that lays out from the top.
private final class FlippedView: NSView {
    override var isFlipped: Bool { true }
}

/// A rounded colour chip.
private final class Swatch: NSView {
    init(color: NSColor, side: CGFloat = 12) {
        super.init(frame: NSRect(x: 0, y: 0, width: side, height: side))
        wantsLayer = true
        layer?.backgroundColor = color.cgColor
        layer?.cornerRadius = side / 4
        widthAnchor.constraint(equalToConstant: side).isActive = true
        heightAnchor.constraint(equalToConstant: side).isActive = true
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }
}

/// A discrete slider that marks its default stop with a dot under the tick.
private final class KeySlider: NSSlider {
    private let defaultStop: Int

    init(defaultStop: Int) {
        self.defaultStop = defaultStop
        super.init(frame: .zero)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard defaultStop >= 0, defaultStop < numberOfTickMarks else { return }
        let tick = rectOfTickMark(at: defaultStop)
        let side: CGFloat = 5
        let y = isFlipped ? tick.maxY + 1 : tick.minY - 1 - side
        let dot = NSRect(x: tick.midX - side / 2, y: y, width: side, height: side)
        (isEnabled ? NSColor.secondaryLabelColor : NSColor.tertiaryLabelColor).setFill()
        NSBezierPath(ovalIn: dot).fill()
    }

    override var intrinsicContentSize: NSSize {
        var size = super.intrinsicContentSize
        size.height += 6
        return size
    }
}
