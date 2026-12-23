// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import AppKit
import CxxStdlib
import PeregrineCore
import UniformTypeIdentifiers

/// Tools ▸ Build Pippin Pack…: the area, the source files, the pack's
/// pippin.ini settings and the build of a Pippin data pack. The job lives in
/// DeskKit's `PackBuilderModel`; the window writes each edit through `DeskHost`
/// and re-reads everything on `HostTick.pack_builder_changed`. The Sources tab
/// lists the feature overlays open in Peregrine, each with its role in the
/// pack, the map styles in use and whether routes carry elevation. The settings tabs
/// are generated from pippin-ini.schema.json. Plan: port/pack-builder-plan.md.
@MainActor
final class PackBuilderWindowController: NSWindowController, NSWindowDelegate,
    NSTextFieldDelegate, NSTableViewDataSource, NSTableViewDelegate {
    let host: fv.desk.DeskHost
    /// Called once the window has closed.
    var onClose: (() -> Void)?

    private let nameField = NSTextField()
    private let boundFields = (0..<4).map { _ in NSTextField() }
    private let drawButton = NSButton(title: "Draw on Map", target: nil, action: nil)
    private let estimateLabel = NSTextField(labelWithString: "")
    private var pathRows: [Int32: PathRow] = [:]
    private let beachBox = NSButton(checkboxWithTitle: "Beach arcs", target: nil, action: nil)
    /// Catalog mode (PB-D21): one read-only line naming the chosen .osm.pbf and
    /// its tile status, in place of the Tiles and Roads rows.
    private let sourcesLabel = NSTextField(wrappingLabelWithString: "")
    private let buildTilesButton = NSButton(title: "Build Tiles", target: nil, action: nil)
    private var sourcesRow = NSStackView()
    private var tilesRow = NSStackView()
    private var roadsRow = NSStackView()
    /// Tides from NOAA (PB-D23): checked, the station line replaces the Tide table row.
    private let noaaTidesBox = NSButton(checkboxWithTitle: "Tides from NOAA", target: nil, action: nil)
    private let tideStationLabel = NSTextField(wrappingLabelWithString: "")
    private let tideStationField = NSTextField()
    private var tideStationRow = NSStackView()
    private var tidesRow = NSStackView()
    private let minZoomField = NSTextField()
    private let maxZoomField = NSTextField()
    /// Include elevation in routes, with the catalog's cover of the area beneath it.
    private let elevationBox = NSButton(checkboxWithTitle: "Include elevation in routes", target: nil, action: nil)
    private let elevationLabel = NSTextField(wrappingLabelWithString: "")
    /// The feature overlays open over the area, then job entries not open; a role pop-up per row.
    private let overlaysTable = NSTableView()
    /// Why the overlay list is empty, or nothing.
    private let overlaysNote = NSTextField(labelWithString: "")
    /// The light and dark OSM styles the pack takes, read-only.
    private let stylesLabel = NSTextField(wrappingLabelWithString: "")
    /// Which profiles the route key's adjustments change in the pack's route weights, read-only.
    private let rulesAdjustmentLabel = NSTextField(wrappingLabelWithString: "")
    private let problemsLabel = NSTextField(wrappingLabelWithString: "")
    /// What the user should know before a build; never disables Build.
    private let warningsLabel = NSTextField(wrappingLabelWithString: "")
    private var warningsRow = NSStackView()
    private let progress = NSProgressIndicator()
    private let stepLabel = NSTextField(labelWithString: "")
    private let zipBox = NSButton(checkboxWithTitle: "Also make a .pippinpack", target: nil, action: nil)
    private let buildButton = NSButton(title: "Build…", target: nil, action: nil)
    private let buildOpenButton = NSButton(title: "Build and Open…", target: nil, action: nil)
    private let cancelButton = NSButton(title: "Cancel Build", target: nil, action: nil)
    private let revealButton = NSButton(title: "Show in Finder", target: nil, action: nil)
    private let tabs = NSTabView()
    /// The settings controls by dotted key.
    private var settingRows: [String: SettingRow] = [:]
    /// Each settings page's note label and its controls' container, by page id.
    private var pageViews: [String: (note: NSTextField, body: NSView)] = [:]
    private var wasBuilding = false
    /// Open the pack as a session when the running build succeeds.
    private var openWhenBuilt = false
    /// Opens a built pack in the map window (Build and Open).
    var onOpenPack: ((String) -> Void)?

    private static let jobType = UTType(filenameExtension: "ppjob") ?? .json

    /// A path field with Choose… (and Clear for an optional file).
    private struct PathRow {
        let label: NSTextField
        let choose: NSButton
        let clear: NSButton?
        let types: [UTType]
    }

    /// One generated setting: its control, where the host lists it, and its Reset button.
    private struct SettingRow {
        let page: String
        let index: Int32
        let kind: String
        let control: NSControl
        let reset: NSButton
    }

    init(host: fv.desk.DeskHost) {
        self.host = host
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 720, height: 760),
                              styleMask: [.titled, .closable, .resizable, .miniaturizable],
                              backing: .buffered, defer: true)
        window.title = "Build Pippin Pack"
        window.minSize = NSSize(width: 620, height: 640)
        window.tabbingMode = .disallowed
        super.init(window: window)
        window.delegate = self
        buildLayout(in: window)
        reload()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    // MARK: Reading the model

    /// Re-reads every field, list and the build's progress from the host. A
    /// field being edited keeps what the user is typing.
    func reload() {
        set(nameField, field(fv.desk.kPackName))
        let editing = window?.firstResponder as? NSTextView
        for (i, f) in boundFields.enumerated() where editing?.delegate as? NSTextField !== f {
            f.stringValue = host.PackBoundsValid() ? String(format: "%.6f", host.PackBound(Int32(i))) : ""
        }
        for (field, row) in pathRows {
            let path = String(host.PackField(field))
            // An empty style or rules field builds with the file Peregrine ships.
            let fallback = String(host.PackFieldDefault(field))
            row.label.stringValue = path.isEmpty ? (fallback.isEmpty ? "—" : fallback)
                                                 : (path as NSString).lastPathComponent
            row.label.toolTip = path.isEmpty ? nil : path
            row.clear?.isEnabled = !path.isEmpty
        }
        beachBox.state = host.PackBeach() ? .on : .off
        let noaa = host.PackTidesNoaa()
        noaaTidesBox.state = noaa ? .on : .off
        tidesRow.isHidden = noaa
        tideStationRow.isHidden = !noaa
        let stationText = String(host.PackTideStationText())
        let resolved = String(host.PackTideStationId())
        let stationProblem = !stationText.isEmpty && String(host.PackProblems()).contains(stationText)
        tideStationLabel.stringValue = stationText
        tideStationLabel.textColor = stationProblem ? .systemOrange
            : (resolved.isEmpty ? .secondaryLabelColor : .labelColor)
        set(tideStationField, String(host.PackTideStation()))
        tideStationField.placeholderString = resolved.isEmpty ? "nearest" : resolved
        set(minZoomField, field(fv.desk.kPackMinZoom))
        set(maxZoomField, field(fv.desk.kPackMaxZoom))
        drawButton.state = host.EditingPackArea() ? .on : .off
        estimateLabel.stringValue = String(host.PackEstimateText())
        let fromCatalog = host.PackSourcesFromCatalog()
        let canBuildTiles = host.PackCanBuildTiles()
        let sourcesText = String(host.PackSourcesText())
        sourcesLabel.stringValue = sourcesText.isEmpty
            ? "Draw the area to choose an OpenStreetMap extract." : sourcesText
        // A shortfall is also one of the problems; the chosen extract reads as plain text.
        let shortfall = !sourcesText.isEmpty && String(host.PackProblems()).contains(sourcesText)
        sourcesLabel.textColor = sourcesText.isEmpty ? .secondaryLabelColor
            : (shortfall || canBuildTiles ? .systemOrange : .labelColor)
        buildTilesButton.isHidden = !canBuildTiles
        sourcesRow.isHidden = !fromCatalog
        tilesRow.isHidden = fromCatalog
        roadsRow.isHidden = fromCatalog
        // The beach box sits on whichever of the two rows is shown.
        let beachRow = fromCatalog ? sourcesRow : roadsRow
        if beachBox.superview !== beachRow { beachRow.addArrangedSubview(beachBox) }
        let styles = String(host.PackStylesText())
        stylesLabel.stringValue = styles
        stylesLabel.textColor = styles.contains("(not found)") ? .systemOrange : .labelColor
        rulesAdjustmentLabel.stringValue = String(host.PackRulesAdjustmentText())
        elevationBox.state = host.PackIncludeElevation() ? .on : .off
        elevationLabel.stringValue = String(host.PackElevationText())
        overlaysTable.reloadData()
        overlaysNote.stringValue = !host.PackBoundsValid() ? "Draw the area to list the overlays open over it."
            : (host.PackOverlayCount() == 0 ? "No feature overlay open in Peregrine lies over the area." : "")
        reloadSettings()
        updateTitle()
        updateBuildState()
    }

    private func field(_ f: fv.desk.HostPackField) -> String { String(host.PackField(Int32(f.rawValue))) }

    private func set(_ textField: NSTextField, _ value: String) {
        let editing = (window?.firstResponder as? NSTextView)?.delegate as? NSTextField
        if editing !== textField, textField.stringValue != value { textField.stringValue = value }
    }

    private func updateTitle() {
        let path = String(host.PackJobPath())
        window?.title = path.isEmpty ? "Build Pippin Pack"
            : "Build Pippin Pack — " + ((path as NSString).lastPathComponent)
        window?.representedURL = path.isEmpty ? nil : URL(fileURLWithPath: path)
        window?.isDocumentEdited = host.PackJobDirty()
    }

    private func updateBuildState() {
        let building = host.PackBuildActive()
        let problems = String(host.PackProblems())
        if building {
            progress.isHidden = false
            progress.doubleValue = host.PackBuildFraction()
            stepLabel.stringValue = String(host.PackBuildStep())
            problemsLabel.stringValue = ""
        } else {
            progress.isHidden = true
            let summary = String(host.PackBuildSummary())
            stepLabel.stringValue = ""
            problemsLabel.stringValue = problems.isEmpty ? summary : problems
            problemsLabel.textColor = problems.isEmpty ? .secondaryLabelColor : .systemOrange
            if wasBuilding && !summary.isEmpty && !host.PackBuildSucceeded() {
                alert("The pack was not built", summary)
            }
            if wasBuilding && openWhenBuilt && host.PackBuildSucceeded() {
                onOpenPack?(String(host.PackBuildOutput()))
            }
            if wasBuilding { openWhenBuilt = false }
        }
        let warnings = (0..<host.PackWarningCount()).map { String(host.PackWarningAt($0)) }
        warningsLabel.stringValue = warnings.joined(separator: "\n")
        warningsRow.isHidden = building || warnings.isEmpty
        wasBuilding = building
        buildButton.isEnabled = !building && problems.isEmpty
        buildOpenButton.isEnabled = buildButton.isEnabled
        cancelButton.isHidden = !building
        revealButton.isEnabled = !building && !String(host.PackBuildOutput()).isEmpty
    }

    // MARK: Layout

    private func buildLayout(in window: NSWindow) {
        nameField.placeholderString = "Kiawah Island"
        nameField.delegate = self
        let nameRow = row("Name", [nameField])

        let sides = ["W", "S", "E", "N"]
        var boundViews: [NSView] = []
        for (i, f) in boundFields.enumerated() {
            f.placeholderString = sides[i]
            f.delegate = self
            f.widthAnchor.constraint(equalToConstant: 96).isActive = true
            boundViews.append(NSTextField(labelWithString: sides[i]))
            boundViews.append(f)
        }
        drawButton.setButtonType(.pushOnPushOff)
        drawButton.bezelStyle = .rounded
        drawButton.target = self
        drawButton.action = #selector(toggleDraw)
        drawButton.toolTip = "Drag on the map to draw the area; drag a handle to resize it, inside to move it."
        let areaRow = row("Area", boundViews + [drawButton])
        estimateLabel.textColor = .secondaryLabelColor
        let estimateRow = row("", [estimateLabel])

        sourcesLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        sourcesLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        sourcesLabel.toolTip = "The smallest catalogued .osm.pbf that covers the whole area: "
            + "its tiles are cut for the map and the same extract is clipped for the roads."
        buildTilesButton.target = self
        buildTilesButton.action = #selector(buildTiles)
        buildTilesButton.toolTip = "Build the map tiles of the catalogued .osm.pbf files with tilemaker."
        sourcesRow = row("Map data", [sourcesLabel, buildTilesButton])
        tilesRow = pathRow("Tiles", fv.desk.kPackTiles, types: ["mbtiles", "pbf", "osm"], optional: false)
        pathRows[Int32(fv.desk.kPackTiles.rawValue)]?.choose.toolTip =
            "An .mbtiles to cut, or an .osm.pbf that tilemaker builds the tiles from."
        roadsRow = pathRow("Roads", fv.desk.kPackGraph, types: ["pbf", "osm", "fvroad"],
                           optional: false, extra: [beachBox])
        beachBox.target = self
        beachBox.action = #selector(toggleBeach)
        beachBox.toolTip = "Keep beach riding (the [beach] settings); the graph must carry beach arcs."
        stylesLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        stylesLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        stylesLabel.toolTip = "The OpenStreetMap styles Peregrine draws with (Map Options > OpenStreetMap): "
            + "Style sheet for light mode, Dark mode style for dark mode."
        let stylesRow = row("Map styles", [stylesLabel])
        let rulesRow = pathRow("Route rules", fv.desk.kPackRules, types: ["json"], optional: true)
        rulesAdjustmentLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        rulesAdjustmentLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        rulesAdjustmentLabel.toolTip = "The pack's route weights are the rules file with the Route Key's "
            + "adjustments applied; the saved job names only the rules file."
        let rulesAdjustmentRow = row("Route key", [rulesAdjustmentLabel])
        tidesRow = pathRow("Tide table", fv.desk.kPackTides, types: ["json"], optional: true)
        noaaTidesBox.target = self
        noaaTidesBox.action = #selector(toggleNoaaTides)
        noaaTidesBox.toolTip = "Fetch NOAA's high and low tide predictions for this year and the next four "
            + "from the nearest station, or the station id given."
        tideStationLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        tideStationLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        tideStationField.delegate = self
        tideStationField.placeholderString = "nearest"
        tideStationField.toolTip = "A NOAA tide-prediction station id; empty uses the nearest within 25 km."
        tideStationField.widthAnchor.constraint(equalToConstant: 84).isActive = true
        tideStationRow = row("Station", [tideStationLabel, NSTextField(labelWithString: "ID"), tideStationField])
        let noaaRow = row("Tides", [noaaTidesBox])
        for f in [minZoomField, maxZoomField] {
            f.delegate = self
            f.placeholderString = "auto"
            f.widthAnchor.constraint(equalToConstant: 48).isActive = true
        }
        let zoomRow = row("Zooms", [minZoomField, NSTextField(labelWithString: "to"), maxZoomField,
                                    NSTextField(labelWithString: "(empty: the source's range)")])

        elevationBox.target = self
        elevationBox.action = #selector(toggleElevation)
        elevationBox.toolTip = "Give the route graph heights from every DTED and lidar source in the catalog "
            + "over the area, lidar first, so routes can avoid hills."
        elevationLabel.textColor = .secondaryLabelColor
        elevationLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        elevationLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let elevationRow = row("Elevation", [elevationBox])
        let elevationTextRow = row("", [elevationLabel])

        problemsLabel.textColor = .systemOrange
        warningsLabel.textColor = .systemOrange
        warningsLabel.setContentHuggingPriority(.defaultLow, for: .horizontal)
        warningsLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let warningIcon = NSImageView(image: NSImage(systemSymbolName: "exclamationmark.triangle",
                                                     accessibilityDescription: "Warning") ?? NSImage())
        warningIcon.contentTintColor = .systemOrange
        warningIcon.setContentHuggingPriority(.required, for: .horizontal)
        warningsRow = NSStackView(views: [warningIcon, warningsLabel])
        warningsRow.orientation = .horizontal
        warningsRow.alignment = .top
        warningsRow.spacing = 6
        progress.isIndeterminate = false
        progress.minValue = 0
        progress.maxValue = 1
        progress.isHidden = true
        progress.widthAnchor.constraint(equalToConstant: 160).isActive = true
        stepLabel.textColor = .secondaryLabelColor
        stepLabel.lineBreakMode = .byTruncatingTail

        let open = NSButton(title: "Open Job…", target: self, action: #selector(openJob))
        let save = NSButton(title: "Save Job…", target: self, action: #selector(saveJob))
        zipBox.state = .on
        cancelButton.target = self
        cancelButton.action = #selector(cancelBuild)
        revealButton.target = self
        revealButton.action = #selector(reveal)
        buildButton.target = self
        buildButton.action = #selector(build)
        buildButton.keyEquivalent = "\r"
        buildOpenButton.target = self
        buildOpenButton.action = #selector(buildAndOpen)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let buttons = NSStackView(views: [open, save, spacer, progress, stepLabel, cancelButton,
                                          revealButton, zipBox, buildOpenButton, buildButton])
        buttons.orientation = .horizontal

        let overlays = overlaysSection()
        let sourceRows: [NSView] = [nameRow, areaRow, estimateRow, separator(), sourcesRow, tilesRow,
                                    roadsRow, stylesRow, rulesRow, rulesAdjustmentRow, noaaRow, tidesRow, tideStationRow,
                                    zoomRow, elevationRow, elevationTextRow, separator(), overlays]
        let sources = NSStackView(views: sourceRows)
        sources.orientation = .vertical
        sources.alignment = .leading
        sources.spacing = 10
        sources.edgeInsets = NSEdgeInsets(top: 12, left: 8, bottom: 8, right: 8)
        for v in sources.arrangedSubviews {
            v.widthAnchor.constraint(equalTo: sources.widthAnchor, constant: -16).isActive = true
        }
        overlays.setContentHuggingPriority(.defaultLow, for: .vertical)
        let sourcesTab = NSTabViewItem(identifier: "sources")
        sourcesTab.label = "Sources"
        sourcesTab.view = sources
        tabs.addTabViewItem(sourcesTab)
        buildSettingsTabs()

        let stack = NSStackView(views: [tabs, problemsLabel, warningsRow, buttons])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.edgeInsets = NSEdgeInsets(top: 12, left: 20, bottom: 16, right: 20)
        stack.translatesAutoresizingMaskIntoConstraints = false
        let content = NSView()
        content.addSubview(stack)
        window.contentView = content
        var constraints = [
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            stack.topAnchor.constraint(equalTo: content.topAnchor),
            stack.bottomAnchor.constraint(equalTo: content.bottomAnchor),
        ]
        for v in stack.arrangedSubviews {
            constraints.append(v.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -40))
        }
        NSLayoutConstraint.activate(constraints)
        tabs.setContentHuggingPriority(.defaultLow, for: .vertical)
    }

    // MARK: Settings tabs

    /// One tab per settings page. The pages and their keys are fixed by the
    /// schema; what each control holds and offers is re-read in `reloadSettings`.
    private func buildSettingsTabs() {
        for p in 0..<host.PackSettingsPageCount() {
            let page = host.PackSettingsPageAt(p)
            let id = String(page.id)
            let note = NSTextField(wrappingLabelWithString: "")
            note.textColor = .systemOrange
            var rows: [NSView] = []
            for i in 0..<host.PackSettingCount(std.string(id)) {
                rows.append(settingRow(page: id, index: i))
            }
            let body = NSStackView(views: rows)
            body.orientation = .vertical
            body.alignment = .leading
            body.spacing = 14
            let v = NSStackView(views: [note, body])
            v.orientation = .vertical
            v.alignment = .leading
            v.spacing = 10
            v.edgeInsets = NSEdgeInsets(top: 16, left: 8, bottom: 8, right: 8)
            let spacer = NSView()
            spacer.setContentHuggingPriority(.init(1), for: .vertical)
            v.addArrangedSubview(spacer)
            for sub in [note, body] {
                sub.widthAnchor.constraint(equalTo: v.widthAnchor, constant: -16).isActive = true
            }
            pageViews[id] = (note, body)
            let item = NSTabViewItem(identifier: id)
            item.label = String(page.title)
            item.view = v
            tabs.addTabViewItem(item)
        }
    }

    /// A setting's row: label, control, unit and Reset, with the help text beneath.
    private func settingRow(page: String, index: Int32) -> NSView {
        let s = host.PackSettingAt(std.string(page), index)
        let key = String(s.key)
        let kind = String(s.kind)
        let control: NSControl
        switch kind {
        case "bool":
            control = NSButton(checkboxWithTitle: "", target: self, action: #selector(settingToggled(_:)))
        case "choice":
            let popup = NSPopUpButton(frame: .zero, pullsDown: false)
            popup.target = self
            popup.action = #selector(settingChosen(_:))
            control = popup
        default:
            let field = NSTextField()
            field.delegate = self
            field.widthAnchor.constraint(equalToConstant: kind == "string" ? 240 : 90).isActive = true
            if s.optional {
                field.placeholderString = "not set"
                field.toolTip = "For example \(String(s.placeholder))"
            } else if s.has_min && s.has_max {
                field.placeholderString = "\(Self.number(s.min))–\(Self.number(s.max))"
            }
            control = field
        }
        control.identifier = .init(key)
        let reset = NSButton(title: "Reset", target: self, action: #selector(resetSetting(_:)))
        reset.identifier = .init(key)
        reset.controlSize = .small
        reset.toolTip = "Use the pack's own value"
        var views: [NSView] = [control]
        if !String(s.unit).isEmpty, kind != "choice" {
            let unit = NSTextField(labelWithString: String(s.unit))
            unit.textColor = .secondaryLabelColor
            views.append(unit)
        }
        if s.has_min && s.has_max && kind != "choice" {
            let range = NSTextField(labelWithString: "(\(Self.number(s.min))–\(Self.number(s.max)))")
            range.textColor = .tertiaryLabelColor
            views.append(range)
        }
        views.append(reset)
        let line = row(String(s.label), views, labelWidth: 180)
        control.toolTip = String(s.help).isEmpty ? nil : String(s.help)
        settingRows[key] = SettingRow(page: page, index: index, kind: kind, control: control, reset: reset)
        guard !String(s.help).isEmpty else { return line }
        let help = NSTextField(wrappingLabelWithString: String(s.help))
        help.textColor = .secondaryLabelColor
        help.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        let indented = NSStackView(views: [help])
        indented.edgeInsets = NSEdgeInsets(top: 0, left: 190, bottom: 0, right: 0)
        let v = NSStackView(views: [line, indented])
        v.orientation = .vertical
        v.alignment = .leading
        v.spacing = 2
        return v
    }

    /// Re-reads every setting's value, choices and override state, and whether
    /// its page is available for this job.
    private func reloadSettings() {
        for p in 0..<host.PackSettingsPageCount() {
            let page = host.PackSettingsPageAt(p)
            guard let views = pageViews[String(page.id)] else { continue }
            views.note.stringValue = String(page.note)
            views.note.isHidden = page.available
            for r in settingRows.values where r.page == String(page.id) {
                r.control.isEnabled = page.available
                r.reset.isHidden = !page.available
            }
        }
        let editing = (window?.firstResponder as? NSTextView)?.delegate as? NSTextField
        for r in settingRows.values {
            let s = host.PackSettingAt(std.string(r.page), r.index)
            r.reset.isEnabled = s.overridden && r.control.isEnabled
            switch r.kind {
            case "bool":
                (r.control as? NSButton)?.state = String(s.text) == "true" ? .on : .off
            case "choice":
                guard let popup = r.control as? NSPopUpButton else { break }
                let values = String(s.choice_values).split(separator: "\n").map(String.init)
                let labels = String(s.choice_labels).split(separator: "\n").map(String.init)
                popup.removeAllItems()
                for (value, label) in zip(values, labels) {
                    popup.addItem(withTitle: label)
                    popup.lastItem?.representedObject = value
                }
                if let i = values.firstIndex(of: String(s.text)) {
                    popup.selectItem(at: i)
                } else {
                    // The job holds a value this pack no longer offers; show it, unselectable.
                    popup.addItem(withTitle: String(s.text))
                    popup.lastItem?.isEnabled = false
                    popup.select(popup.lastItem)
                }
            default:
                if let f = r.control as? NSTextField, f !== editing, f.stringValue != String(s.text) {
                    f.stringValue = String(s.text)
                }
            }
        }
    }

    private static func number(_ v: Double) -> String {
        v == v.rounded() ? String(Int(v)) : String(v)
    }

    @objc private func settingToggled(_ sender: NSButton) {
        guard let key = sender.identifier?.rawValue else { return }
        applySetting(key, sender.state == .on ? "true" : "false")
    }

    @objc private func settingChosen(_ sender: NSPopUpButton) {
        guard let key = sender.identifier?.rawValue,
              let value = sender.selectedItem?.representedObject as? String else { return }
        applySetting(key, value)
    }

    @objc private func resetSetting(_ sender: NSButton) {
        guard let key = sender.identifier?.rawValue else { return }
        window?.makeFirstResponder(nil)
        host.ResetPackSetting(std.string(key))
        reload()
    }

    private func applySetting(_ key: String, _ text: String) {
        let error = String(host.SetPackSetting(std.string(key), std.string(text)))
        if !error.isEmpty { alert("That value was not accepted", error) }
        reload()
    }

    /// A labelled row; the label column is a fixed width so the rows line up.
    private func row(_ title: String, _ views: [NSView], labelWidth: CGFloat = 84) -> NSStackView {
        let label = NSTextField(labelWithString: title)
        label.alignment = .right
        label.widthAnchor.constraint(equalToConstant: labelWidth).isActive = true
        let r = NSStackView(views: [label] + views)
        r.orientation = .horizontal
        r.spacing = 6
        return r
    }

    private func pathRow(_ title: String, _ field: fv.desk.HostPackField, types: [String],
                         optional: Bool, extra: [NSView] = []) -> NSStackView {
        let key = Int32(field.rawValue)
        let label = NSTextField(labelWithString: "—")
        label.lineBreakMode = .byTruncatingMiddle
        label.setContentHuggingPriority(.defaultLow, for: .horizontal)
        label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let choose = NSButton(title: "Choose…", target: self, action: #selector(choosePath(_:)))
        choose.tag = Int(key)
        var views: [NSView] = [label, choose]
        var clear: NSButton?
        if optional {
            let c = NSButton(title: "Clear", target: self, action: #selector(clearPath(_:)))
            c.tag = Int(key)
            views.append(c)
            clear = c
        }
        pathRows[key] = PathRow(label: label, choose: choose, clear: clear,
                                types: types.compactMap { UTType(filenameExtension: $0) })
        return row(title, views + extra)
    }

    /// Feature overlays: what Peregrine has open over the area, each with its role in the pack.
    private func overlaysSection() -> NSView {
        let column = NSTableColumn(identifier: .init("overlay"))
        column.resizingMask = .autoresizingMask
        overlaysTable.addTableColumn(column)
        overlaysTable.headerView = nil
        overlaysTable.rowHeight = 26
        overlaysTable.usesAlternatingRowBackgroundColors = true
        overlaysTable.selectionHighlightStyle = .none
        overlaysTable.dataSource = self
        overlaysTable.delegate = self
        let scroll = NSScrollView()
        scroll.documentView = overlaysTable
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 130).isActive = true
        let heading = NSTextField(labelWithString: "Feature overlays")
        heading.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        let note = NSTextField(labelWithString: "Layers keep their current style and the map's order; "
                               + "Points fill the pack's points file.")
        note.textColor = .secondaryLabelColor
        note.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        overlaysNote.textColor = .secondaryLabelColor
        let header = NSStackView(views: [heading, note])
        header.orientation = .horizontal
        let section = NSStackView(views: [header, scroll, overlaysNote])
        section.orientation = .vertical
        section.alignment = .leading
        for sub in section.arrangedSubviews {
            sub.widthAnchor.constraint(equalTo: section.widthAnchor).isActive = true
        }
        return section
    }

    /// The role pop-up's items, in `HostPackRole` order.
    private static let roleTitles = ["Not in pack", "Layer, on at first", "Layer, off at first", "Points"]

    /// One overlay row: name, file (and table), role pop-up. Roles the overlay does not
    /// allow are disabled, and Points while another row has it.
    private func overlayRow(_ row: Int) -> NSView {
        let o = host.PackOverlayAt(Int32(row))
        let name = NSTextField(labelWithString: String(o.label) + (o.open ? "" : " (not open)"))
        name.lineBreakMode = .byTruncatingTail
        name.widthAnchor.constraint(equalToConstant: 200).isActive = true
        if !o.open { name.textColor = .secondaryLabelColor }
        let path = String(o.path)
        let table = String(o.table)
        var fileText = (path as NSString).lastPathComponent
        if !table.isEmpty { fileText += " (\(table))" }
        let file = NSTextField(labelWithString: fileText)
        file.lineBreakMode = .byTruncatingMiddle
        file.toolTip = path
        file.textColor = .secondaryLabelColor
        file.setContentHuggingPriority(.defaultLow, for: .horizontal)
        file.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let pointsElsewhere = (0..<host.PackOverlayCount()).contains {
            Int($0) != row && host.PackOverlayAt($0).role == Int32(fv.desk.kPackPoints.rawValue)
        }
        let popup = NSPopUpButton(frame: .zero, pullsDown: false)
        popup.autoenablesItems = false
        popup.addItems(withTitles: Self.roleTitles)
        let role = Int(o.role)
        for (i, item) in popup.itemArray.enumerated() {
            switch Int32(i) {
            case Int32(fv.desk.kPackLayerOn.rawValue), Int32(fv.desk.kPackLayerOff.rawValue):
                item.isEnabled = o.can_layer || i == role
            case Int32(fv.desk.kPackPoints.rawValue):
                item.isEnabled = (o.can_points && !pointsElsewhere) || i == role
            default:
                item.isEnabled = true
            }
        }
        popup.selectItem(at: role)
        popup.tag = row
        popup.target = self
        popup.action = #selector(overlayRoleChosen(_:))
        if pointsElsewhere && o.can_points && role != Int(fv.desk.kPackPoints.rawValue) {
            popup.toolTip = "Another overlay already supplies the pack's points."
        }
        let v = NSStackView(views: [name, file, popup])
        v.orientation = .horizontal
        v.spacing = 6
        return v
    }

    private func separator() -> NSBox {
        let box = NSBox()
        box.boxType = .separator
        return box
    }

    // MARK: Editing

    func controlTextDidEndEditing(_ obj: Notification) {
        guard let f = obj.object as? NSTextField else { return }
        if let key = f.identifier?.rawValue, settingRows[key] != nil {
            applySetting(key, f.stringValue)
            return
        }
        var error = ""
        if f === nameField {
            error = String(host.SetPackField(Int32(fv.desk.kPackName.rawValue), std.string(f.stringValue)))
        } else if f === tideStationField {
            host.SetPackTideStation(std.string(f.stringValue))
        } else if f === minZoomField || f === maxZoomField {
            let key = f === minZoomField ? fv.desk.kPackMinZoom : fv.desk.kPackMaxZoom
            error = String(host.SetPackField(Int32(key.rawValue),
                                             std.string(f.stringValue.trimmingCharacters(in: .whitespaces))))
        } else if boundFields.contains(where: { $0 === f }) {
            let values = boundFields.map { Double($0.stringValue.trimmingCharacters(in: .whitespaces)) }
            // The box is applied once all four sides hold numbers.
            if values.allSatisfy({ $0 != nil }) {
                error = String(host.SetPackBounds(values[0]!, values[1]!, values[2]!, values[3]!))
            }
        }
        if !error.isEmpty { alert("That value was not accepted", error) }
        reload()
    }

    @objc private func toggleDraw() {
        // The W/S/E/N fields follow the map from here on.
        window?.makeFirstResponder(nil)
        let error = String(host.EditPackArea(drawButton.state == .on))
        if !error.isEmpty { alert("Cannot edit the area", error) }
        reload()
    }

    @objc private func buildTiles() {
        let error = String(host.BuildPackTiles())
        if !error.isEmpty { alert("The tiles were not built", error) }
        reload()
    }

    @objc private func toggleNoaaTides() {
        host.SetPackTidesNoaa(noaaTidesBox.state == .on)
        reload()
    }

    @objc private func toggleBeach() {
        host.SetPackBeach(beachBox.state == .on)
        reload()
    }

    @objc private func choosePath(_ sender: NSButton) {
        guard let window, let row = pathRows[Int32(sender.tag)] else { return }
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        if !row.types.isEmpty { panel.allowedContentTypes = row.types }
        let current = String(host.PackField(Int32(sender.tag)))
        if !current.isEmpty { panel.directoryURL = URL(fileURLWithPath: current).deletingLastPathComponent() }
        panel.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .OK, let url = panel.url else { return }
            let error = String(self.host.SetPackField(Int32(sender.tag), std.string(url.path)))
            if !error.isEmpty { self.alert("That file was not accepted", error) }
            self.reload()
        }
    }

    @objc private func clearPath(_ sender: NSButton) {
        _ = host.SetPackField(Int32(sender.tag), std.string(""))
        reload()
    }

    @objc private func toggleElevation() {
        host.SetPackIncludeElevation(elevationBox.state == .on)
        reload()
    }

    @objc private func overlayRoleChosen(_ sender: NSPopUpButton) {
        if !host.SetPackOverlayRole(Int32(sender.tag), Int32(sender.indexOfSelectedItem)) {
            alert("That role is not available", "An overlay is Points only when it holds nothing but points, "
                  + "and only one overlay may be Points.")
        }
        reload()
    }

    // MARK: Job files and building

    @objc private func openJob() {
        guard let window else { return }
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [Self.jobType]
        panel.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .OK, let url = panel.url else { return }
            // A field that only holds focus would otherwise keep the old job's text.
            self.window?.makeFirstResponder(nil)
            let error = String(self.host.OpenPackJob(std.string(url.path)))
            if !error.isEmpty { self.alert("Could not open the job", error) }
            self.reload()
        }
    }

    @objc private func saveJob() {
        guard let window else { return }
        let panel = NSSavePanel()
        panel.allowedContentTypes = [Self.jobType]
        let current = String(host.PackJobPath())
        if current.isEmpty {
            let name = String(host.PackField(Int32(fv.desk.kPackName.rawValue)))
            panel.nameFieldStringValue = (name.isEmpty ? "pack" : name) + ".ppjob"
        } else {
            panel.directoryURL = URL(fileURLWithPath: current).deletingLastPathComponent()
            panel.nameFieldStringValue = (current as NSString).lastPathComponent
        }
        panel.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .OK, let url = panel.url else { return }
            let error = String(self.host.SavePackJob(std.string(url.path)))
            if !error.isEmpty { self.alert("Could not save the job", error) }
            self.reload()
        }
    }

    @objc private func build() { startBuild(open: false) }

    @objc private func buildAndOpen() { startBuild(open: true) }

    /// Asks where to write the pack and starts the build; `open` opens the
    /// result as a pack session when it succeeds.
    private func startBuild(open: Bool) {
        guard let window else { return }
        let panel = NSSavePanel()
        panel.message = "Choose the folder to write the pack to; an earlier pack there is replaced."
        panel.prompt = "Build"
        let name = String(host.PackField(Int32(fv.desk.kPackName.rawValue)))
        panel.nameFieldStringValue = name.isEmpty ? "pack" : name
        panel.canCreateDirectories = true
        panel.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .OK, let url = panel.url else { return }
            let error = String(self.host.StartPackBuild(std.string(url.path), self.zipBox.state == .on))
            if !error.isEmpty { self.alert("Could not start the build", error) }
            self.openWhenBuilt = open && error.isEmpty
            self.reload()
        }
    }

    @objc private func cancelBuild() {
        host.CancelPackBuild()
    }

    @objc private func reveal() {
        let path = String(host.PackBuildOutput())
        guard !path.isEmpty else { return }
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
    }

    private func alert(_ message: String, _ detail: String) {
        let a = NSAlert()
        a.alertStyle = .warning
        a.messageText = message
        a.informativeText = detail
        if let window { a.beginSheetModal(for: window) } else { a.runModal() }
    }

    // MARK: Tables

    func numberOfRows(in tableView: NSTableView) -> Int { Int(host.PackOverlayCount()) }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        overlayRow(row)
    }

    func windowWillClose(_ notification: Notification) {
        host.ClosePackBuilder()
        onClose?()
    }
}
