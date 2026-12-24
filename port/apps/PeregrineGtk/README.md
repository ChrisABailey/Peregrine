<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Peregrine for Linux

The desktop map application on GTK4 (gtkmm-4), the Linux counterpart of
`port/apps/Peregrine` (`port/linux-plan.md`). A C++ shell over DeskKit's
`fv::desk::DeskHost`, the same object the macOS app drives. Every decision
lives in C++ under `port/`; this directory holds only the window, event
translation, the frame blit, the menus and toolbar generated from
DeskKit's model, and the windows that show DeskKit's dialog models: the
questions the core asks, the options, Map Data Sources, Go To / Find, the
layers panel, the feature-layer dialogs, Get Info, the route profile and the
ownship.

| This app | macOS app |
|---|---|
| `application.{h,cpp}` | `AppDelegate.swift` |
| `map_window.{h,cpp}` | `MapWindowController.swift` |
| `map_canvas.{h,cpp}` | `MapCanvasView.swift` |
| `main_menu.{h,cpp}` | `MainMenu.swift`, `Toolbar.swift` |
| `package_icon.{h,cpp}` | `Toolbar.swift` (`fileImage`) |
| `app_paths.{h,cpp}` | the bundle's resource paths |
| `dialogs.{h,cpp}` | `Dialogs.swift` |
| `data_sources_window.{h,cpp}` | `DataSourcesWindow.swift` |
| `options_window.{h,cpp}` | `OptionsWindow.swift` |
| `layers_panel.{h,cpp}` | `LayersPanel.swift` |
| `properties_window.{h,cpp}` | `PropertiesWindow.swift` |
| `query_builder_panel.{h,cpp}` | `QueryBuilderPanel.swift` |
| `find_window.{h,cpp}` | `FindWindow.swift` |
| `add_web_layer_window.{h,cpp}` | `AddWebLayerWindow.swift` |
| `feature_form_window.{h,cpp}` | `FeatureFormWindow.swift` |
| `attribute_table_window.{h,cpp}` | `AttributeTableWindow.swift` |
| `layer_style_window.{h,cpp}` | `LayerStyleWindow.swift` |
| `layer_fields_panel.{h,cpp}` | `LayerFieldsWindow.swift` |
| `new_layer_window.{h,cpp}` | `NewLayerWindow.swift` |
| `profile_window.{h,cpp}` | `ProfileWindow.swift` |
| `ownship_window.{h,cpp}` | `OwnshipWindow.swift` |
| `item_info_window.{h,cpp}` | `ItemInfoWindow.swift` |

## Build and run

Ubuntu 24.04 or later, from the repository root. The packages and the
whole-tree build are in the root `README.md` (*Build ▸ Linux*); the app needs
`libgtkmm-4.0-dev` (gtkmm 4.10 or later), and its screenshot tests `xvfb`.

```sh
cmake -B build -G Ninja && cmake --build build -j
build/port/apps/PeregrineGtk/peregrine-gtk
xvfb-run -a build/port/apps/PeregrineGtk/peregrine-gtk --shot /tmp/shot.png
```

The target is skipped, with a configure message, when gtkmm-4.0 is not
installed. Under a Wayland session GTK prefers the desktop to Xvfb, so a
`--shot` run there needs `GDK_BACKEND=x11` (the tests set it).

### First launch

With no `--catalog` the app opens the last catalog at the last view. The first
time there is none, so it makes one, `$XDG_DATA_HOME/peregrine/catalog.sqlite`
(`~/.local/share/peregrine/` by default), over the whole-world TIROS base map:
`testdata/tiros3` from the build tree, `share/peregrine/basemap` when installed.
It is an ordinary catalog: Map ▸ Map Data Sources… adds folders to it. The base
map is added once, so taking it off the list is final; it is catalogued again
only if the copy it came from is gone. Deleting the file starts afresh. When the
last catalog is missing the app says so and opens this one.

### On the sample data

In Map ▸ Map Data Sources…, Add… the `testdata` directory and Generate Coverage.
The test helper `peregrine-gtk-build-catalog` builds a separate catalog from the
command line:

```sh
build/port/apps/PeregrineGtk/peregrine-gtk-build-catalog $PWD/testdata /tmp/sample.sqlite
build/port/apps/PeregrineGtk/peregrine-gtk --catalog /tmp/sample.sqlite \
    --center 32.5814,-80.1416,6714
```

That opens on the Charleston orthophoto (`geotiff Color`). Give the data
directory as an absolute path: the catalog stores it as given.

A feature layer to try the layer windows on is
`port/fvkit/test/data/charleston-rivers.geojson` (copy it first; saving
writes it): `--open rivers.geojson --run overlay.layers`. Overlay ▸ Edit ▸ Feature
Layer puts its palette on the toolbar (Attribute Table, Layer Style,
Layer Fields) and adds the Feature Layer menu.

### Tests

| Test | What it proves |
|---|---|
| `peregrine_gtk_test` (gtest) | every command in DeskKit's menu bar has one menu item and one action; shortcuts map to GTK accelerators, and a bare key (an arrow) is not one; actions follow the commands' enabled and checked state; a context menu follows its entries' depth, separators, enabled and checked state; the menus rebuild when a catalog with data opens; every icon the macOS toolbar draws has a symbolic icon; GDK keys map to the core's key codes; the frame placement is a transform every GSK renderer draws |
| `peregrine_gtk.dialogs` (gtest under its own Xvfb) | a choice dialog returns its button from a nested main loop, and closing it is the cancel; the save prompt's buttons map to the host's answers; a file request's filters reach the file dialog; Map Data Sources on `testdata/` creates the catalog, lists the folder, generates coverage behind the progress dialog and draws. On the rivers sample: the title names the file; the layers panel lists the stack and hides a layer; the Sources view groups a layer under its file, collapses, hides a source and opens the layer's Properties from its menu; the table filters, selects and opens the form, which refuses a bad value and applies a good one; Properties opens at Symbology for Layer Style…, classifies graduated, sets a label on the Labels tab and applies; at Fields for Layer Fields…, adds a field and asks before dropping one; the General tab refuses a scale range that never draws, then renames the layer and sets its range; the Display tab sets opacity and a hyperlink field and the Selection tab refuses a bad width, then applies its own colour; the Definition Query tab builds a clause, verifies it, and splits a typed expression into clauses; Style This Feature… takes the style tabs away and Layer Style… takes them back; Go To / Find lists results under group headings, steps the selection over a heading and goes to a coordinate on Enter; New Layer creates and opens a GeoPackage; the options window marks its model dirty and discards it on close; the profile window shows its message without a route; every mapped icon is in the icon theme |
| `peregrine_gtk.dialogs`, `PackagesTest` | the shipped packages load; the C example's SVG art is on its toolbar buttons and layer row; Return finishes and Escape cancels a path in the Python example (skipped without the Python bridge); art that does not read falls back to the label |
| `peregrine_gtk.dialogs`, `CoverageTreeTest` | the map coverage package over a catalog of the sample GeoTIFF and DTED: its tree is listed, a series off makes its map type mixed and a click shows both, a hidden series no longer answers the hover tool tip, and folding, selection and scrolling survive a reload; skips without the Python bridge |
| `peregrine_gtk.dialogs`, `WebLayersWindowTest` | over a fake service, without the network: Add Web Layer lists the layers, adds the ticked one and remembers the service; errors show in the status line; closing stops a listing |
| `peregrine_gtk.dialogs`, `OwnshipWindowTest` | over a GPX replay: the Ownship window's time row seeks, plays at 10× and pauses, filling it neither seeks nor sets the speed, and it is off without a replay; the Moving Map Feed dialog switches a map to NMEA over UDP and a sentence sent to its port moves the ship |
| `peregrine_gtk.dialogs`, `MapInfoWindowTest` | a right click on the empty map opens no menu; on the Kiawah tiles it offers OpenStreetMap Info…, whose sheet starts with the location, names the tile set and scrolls, and a second one reloads the same window from the top; over the C example's range rings Get Info is a submenu with one entry per source; a DTED frame shows its section |
| `peregrine_gtk.shot_empty_catalog` | `--shot` writes a PNG and the status line reports the empty catalog |
| `peregrine_gtk.dialogs`, `OsmTilesWindowTest` | with a script standing in for tilemaker: a tile build shows in the status bar without a dialog or a taller bar, the map still moves, and Cancel leaves no file; Default empties the tile profile; applying another profile asks, Later builds nothing and Yes starts the build |
| `peregrine_gtk.first_launch` | with empty user directories and no options, the app makes the default catalog and draws the world, and opens it again on the second launch; `installed_shot` repeats it on the installed copy |
| `peregrine_gtk.shot_testdata` | a catalog built from `testdata/` opens at `--center` on the orthophoto, the status line names it, GEOTRANS finds its datum tables, and the PNG holds the picture; `--run overlay.toggle.peregrine.osm.overlay` draws over it |
| `peregrine_gtk.installed_shot` | the same, from a copy installed into a scratch prefix with `MSPCCS_DATA` unset: the installed app finds the datum tables installed beside it |

The screenshot tests run under `xvfb-run` with GSK's cairo renderer, the
fallback GTK uses without GL.

## Install and package

`cmake --install build --component peregrine --prefix <prefix>` installs the
app and what it reads at run time:

| Path under the prefix | Contents |
|---|---|
| `bin/peregrine-gtk` | the app |
| `lib/peregrine/libperegrine_core.so.0` | the shared core the app and native packages link (the platform's library directory) |
| `share/peregrine/packages/` | the shipped overlay packages that were built |
| `share/applications/`, `share/icons/hicolor/scalable/apps/`, `share/metainfo/` | the launcher entry, icon and AppStream metadata (`data/`) |
| `share/peregrine/geotrans/` | the GEOTRANS datum tables (`fvw_core/PdfLib/sdk/lib`) |
| `share/peregrine/basemap/` | the whole-world TIROS levels (`testdata/tiros3`, 16 km and 8 km), for the default catalog |
| `share/peregrine/osm-styles/` | the OpenStreetMap style sheets (`port/Osm/styles`), for the `osm.style` option |
| `share/peregrine/pack-builder/` | the tilemaker config and Lua profile (`port/Osm`) OpenStreetMap tiles are built with |
| `share/doc/peregrine/` | the licence files |

The app finds this data relative to its own executable, so an install under any
prefix needs no environment. A build-tree binary uses `build/app-data`, links
into the source tree with the same layout. `MSPCCS_DATA`, when set, still wins
over the shipped datum tables.

`cd build && cpack --config CPackConfig.cmake` builds
`peregrine_<version>_<arch>.deb` from that component; the version is the
`PEREGRINE_VERSION` cache variable (default `0.0.0`). CI builds the package on
every run and attaches it to a GitHub Release for a tag `v<version>`; see the
root `README.md`.

## Options

The same options as the macOS app, parsed by DeskKit (`fv_desk_launch.h`):

| Option | Effect |
|---|---|
| `--catalog <path>` | Opens a catalog; without it, the last one or the default (*First launch*). |
| `--center lat,lon[,scale]` | Moves the camera there and chooses the map at that scale. |
| `--open <file>` | Opens an overlay file (repeatable), after the camera is placed. |
| `--run <command-id>` | Executes a command (repeatable): `map.group.*` before the camera is placed, so `--center`'s scale settles on that group's ladder; the rest after `--open`. |
| `--shot <png>` | Writes the window's content (map and status bar) once the first frame is drawn, prints the status line to stderr, and quits. |

The macOS app's Edit ▸ Cut/Copy/Paste and Window menu
have no counterpart.

## Menus, toolbar and shortcuts

The menu bar (File, Map, Overlay and the active editor's menu) is a
`Gtk::PopoverMenuBar` over a `Gio::Menu` generated from DeskKit's menu model;
the model's separators become sections. Each command is one action in the
window's `cmd` group, so a menu item, a toolbar button and a shortcut all run
`DeskHost::Execute` with the same id. A toggle or radio command's action has a
boolean state that shows as a check mark. Enabled and checked state is copied
from the host whenever a frame, the status, the catalog or a job changes, and
after every command. The menus are regenerated when the host reports
`menus_changed`.

The toolbar sits in the header bar: one icon button per toolbar command
(a toggle button for a checkable one), with the label as tooltip and the label
as text when the icon theme has no matching symbolic icon. DeskKit's icon
names map to the nearest freedesktop/Adwaita symbolic icon (`IconNameFor` in
`main_menu.cpp`, the counterpart of `Toolbar.swift`'s SF Symbols table); the
layers panel uses the same map.

Shortcuts are DeskKit's, with Primary as Ctrl (`<Primary>` in GTK accelerator
syntax). A shortcut without a modifier (the arrows of Map ▸ Pan) is not
installed as an accelerator, so text fields keep their keys; the map widget
handles it instead, as on macOS. The Edit menu is DeskKit's (Undo and Redo of
the workspace history); unlike the macOS app there is no Window menu, and Quit
stays in the File menu, as in GNOME applications with a menu bar. Help ▸ Show Log,
which the macOS shell also adds itself, opens the application log in the
default viewer.

## Packages

At launch the app loads overlay packages (`port/sdk/PACKAGING.md`): the shipped
ones from `share/peregrine/packages`, or `build/packages` in the tree, then the
user's from `$XDG_DATA_HOME/peregrine/packages` (`~/.local/share` by default),
then the user's `tools.json`. `peregrine.osm` is always built; `peregrine.ais`
and `peregrine.web` need libcurl's headers. There is no Overlay Manager window
yet, so a package is installed by unpacking its `.pgpkg` (a zip) into the user
directory. Python packages need `libperegrine_python.so`, which the build tree
has when Python was found; it is not installed or in the `.deb`, where they are
listed as unavailable.

A package's icon is an absolute path rather than a name. `PackageIcon` draws
SVG as a mask in the widget's text colour, so it follows light and dark, and
PNG in its own colours. A PDF, or a file that does not read, leaves the button
with its label.

## Dialogs

The host asks its questions (save changes, choose files, a folder or a list
row, revert) from inside the call that raised them, through
`SetRequestHandler`, and expects the answer before that call returns. GTK's
dialogs are asynchronous, so the handler shows a modal dialog and runs a
nested main loop until it is answered. Meanwhile the map widget makes no host
calls (`MapCanvas::SetHeld`) and keeps painting the last frame.

- Files and folders use `Gtk::FileDialog` (the portal where there is one),
  with the request's filters. It does not report the filter chosen for a
  save, so the answer is always the first, as on macOS.
- Save, revert and list questions use `ChoiceDialog`, a modal window with the
  macOS app's wording. Escape and the close button are Cancel.
- A catalog build shows `JobDialog`, a modal progress dialog with Cancel,
  while `JobActive()`. An OpenStreetMap tile build (`JobIsOsmTiles()`), which
  follows Generate Coverage when an `.osm.pbf` has no current tiles, shows in
  the status bar instead, with its own Cancel, and leaves the map usable. It
  needs [tilemaker](https://github.com/systemed/tilemaker): on `PATH`, in
  `$FV_TILEMAKER`, or chosen in Map ▸ Options ▸ OpenStreetMap.
- Map ▸ Map Data Sources… opens `DataSourcesWindow`: the folders Generate
  Coverage scans, with Add…, Remove and Generate Coverage. It closes when the
  build starts and the progress dialog takes over.

## Windows over DeskKit's models

Each window is shown when the host's tick asks for it (`options_requested`,
`layers_requested`, `form_requested`, `table_requested`, `style_requested`,
`fields_requested`, `new_layer_requested`, `profile_requested`, `web_requested`,
`properties_requested`, `find_requested`, `ownship_requested`, `info_requested`), is created
the first time and reloaded after, and hides rather than closes. Closing one
closes its model in the host (`CloseFeatureForm`, `CloseOptions`…), so the
next request starts afresh; `features_changed` hides a dialog whose model the
core closed and reloads the table. The windows hold no values of their own:
a control re-reads the model after each edit.

- **Map ▸ Options, Overlay ▸ Options, a moving map's Feed…** (`OptionsWindow`,
  one window per `HostOptionsKind`): pages in a sidebar,
  fields generated by type (check box, colour button, drop-down, path with
  Choose…, and Default where a file ships with the app, spin button for a
  bounded integer, entry otherwise); Restore Defaults, Cancel, Apply, OK.
  Closing discards what was not applied. Applying another tile profile or
  config asks whether to rebuild the OpenStreetMap tile sets now.
- **Overlay ▸ Layers…** (`LayersPanel`): docked at the right of the map
  window behind a draggable divider; Overlay ▸ Layers… shows it, the toolbar's
  Layers toggle shows or hides it, and whether it shows is remembered in
  `$XDG_CONFIG_HOME/peregrine/shell.ini`. Two views. *Sources* lists each
  data source (a file; a built-in overlay is its own source) with its layers
  under it, a source's check box mixed while only some layers show. Under a
  layer come its style rules, top-drawn first, then its overlay's sublayer tree
  (`SublayerCount`…): Overlay ▸ Map Coverage lists the catalog by map type,
  product and scale, each row with a check box that is mixed while only some
  rows under it show. Rows fold, and stay folded across reloads. Move Up/Down
  and dragging move a source, a layer within its source or a rule within its
  layer; sublayers do not move. *Layers*
  is the stack top first, any layer moving anywhere. Rows have visibility,
  icon, name and opacity; selecting one makes it current. A right click in
  Sources selects the row and shows DeskKit's layer, source or rule menu
  (`LayerMenuEntryAt`, `SourceMenuEntryAt`, `RuleMenuEntryAt`) as a popover
  whose actions run the commands; a sublayer shows its layer's menu. The rule
  windows (add, rename, type, filter, style) are not on Linux yet, and those
  commands say so.
- **Properties…** (`PropertiesWindow`): one page per tab DeskKit lists. A
  source has the read-only *Source* sheet alone (a heading per section,
  values selectable). A layer adds *General* (name, description, credits and
  the scale range it draws in, Current filling a scale from the map) and, for
  a feature layer, *Display* (opacity, the map tip and hyperlink fields),
  *Symbology*, *Labels*, *Fields*, *Selection* (the default halo or a colour
  and width of the layer's own) and *Definition Query*. Layer Style… and
  Layer Fields… open it at their tab (`SetPropertiesTabs`). One Apply writes
  every tab, asking first when a change of fields loses values.
- **Attribute Table, Edit Feature** (`AttributeTableWindow`,
  `FeatureFormWindow`): the table sorts by its headers through the host,
  filters, selects on the map and opens the form on a double-click; the form
  has one control per field kind with the model's errors under each.
- **Style panel, Style This Feature** (`LayerStylePanel`,
  `LayerStyleWindow`): renderer and field, the legend with swatches the host
  draws and the selected class's symbol (the Symbology tab), and the labels
  (the Labels tab); the Style This Feature… dialog shows both over one
  feature's symbol. An edit rebuilds the panel once its signal has returned,
  since the rebuild replaces the control that sent it.
- **Query builder** (`QueryBuilderPanel`): clauses of field, comparison and
  value joined by all or any, the query as a sentence, the filter expression
  (editable by hand) and Verify, over one of the host's query models. The
  value's menu button lists the field's sample values (GTK 4.10 deprecates
  the entry-with-list widgets).
- **Fields panel, New Feature Layer** (`LayerFieldsPanel`, `NewLayerWindow`):
  the field list and editor of the Fields tab; New Layer's template, geometry
  and file.
- **Map ▸ Go To / Find…** (`FindWindow`): one field for a coordinate or a
  name, results under a heading per group (Location, Overlays, Roads, Map)
  with the distance DeskKit formats, and "Search the map in this view only"
  (on by default, kept for the session). Typing searches after 200 ms; Enter
  searches and goes to a single answer; Down moves into the list; activating
  a row or Go To moves the map there.
- **Overlay ▸ Add Web Layer…** (`AddWebLayerWindow`): an OGC API – Features or
  Esri FeatureServer/MapServer URL, with the services added before in the
  field's menu; Connect lists the layers (the core's worker, picked up in the
  tick) and Add opens the ticked ones. A double-click adds one layer. Hiding
  the window stops a listing. The command is enabled only when the
  `peregrine.web` package is loaded, which needs libcurl at build time.
- **Route elevation profile** (`ProfileWindow`): the chart the host lays out,
  drawn with cairo, with a cursor readout and the summary line.
- **View ▸ Ownship…** (`OwnshipWindow`): the topmost moving map's mode, source,
  time, position, altitude, heading (marked when derived) and speed, and the
  replay clock's row: start, play or pause, end, a slider and the speed. The row
  is off unless a replay is open. A speed set in a settings file that the list
  does not offer shows as an extra row.

- **Get Info** (`ItemInfoWindow`): the sheet the map menu's Get Info entry asked
  for (`ItemInfoSection`, `ItemInfoKey`, `ItemInfoValue`), a heading per section
  over dim keys and selectable values. The window scrolls and keeps its size,
  since a sheet over a dense spot has hundreds of rows; the next Get Info
  reloads it. The Properties *Source* sheet uses the same layout (`FillSheet`).

The application log starts after the settings load, in
`$XDG_STATE_HOME/peregrine` (`~/.local/state/peregrine` by default, from
`fv::DefaultLogDirectory`).

## Input

Drag pans; a touchpad two-finger scroll pans; a mouse wheel notch, Page Up and
Page Down step the map group's ladder about the cursor; the arrow keys pan
half a screen (`map.pan.*`); a pinch zooms live and settles on the nearest
step when it ends.

While an overlay is edited, a press goes to its editor with Shift (extend the
selection) and the click count (2 for the second press of a double-click,
within the desktop's double-click time and distance); a key goes to the
editor first, as a Win32 virtual-key code (`KeyCode`). Holding the space bar
makes a press pan the map whatever is edited, with a grab cursor.

A right click, or a long press on a touch screen, opens the core's menu for what
is there (`DeskHost::OpenMapMenu`): the commands of each overlay under the point,
then Get Info for each source with something there, as one item or a submenu.
With nothing there no menu opens. The menu is built at the click, when the core
captures every sheet.

The status bar is in three thirds: feedback from the map and the edited
overlay on the left, scale and series in the centre, position and terrain
height under the cursor on the right. The map's tooltip is
`DeskHost::HoverToolTip()`. The window title is the open overlay file's name
(`DocumentName`), else "Peregrine — <catalog>".

## Settings

At launch the app reads peregrine.ini (`fv::Settings::LoadDefault`) and lays
the user settings over it: `$XDG_CONFIG_HOME/peregrine/user-settings.json` (`~/.config/peregrine/` by default,
from `fv::desk::DefaultUserSettingsPath()`).

## GTK notes

- The frame is premultiplied RGBA8 and goes to the GPU as a
  `GdkMemoryTexture` in `GDK_MEMORY_R8G8B8A8_PREMULTIPLIED`; no swizzle.
- The shared core holds a static libpng 1.2 (`fv_png`), zlib, expat and
  libtiff. It is linked with `--exclude-libs` for those four, so their symbols
  are not exported and do not interpose the system copies GTK uses.
- The frame is placed with a `GskTransform` built as translate · rotate ·
  skew · scale. GSK's cairo renderer draws a transform made from a general
  `graphene_matrix_t` as a pink fill.
- Events over a popover bubble to the widget it is parented to, in the popover's
  coordinates. The map's context menu is therefore parented to the window's
  content rather than to the map, which would take them for hovers and presses.
- A `GAction` has one enabled and one checked state, so each entry of a context
  menu has an action of its own (`BuildContextMenu`).
- `--shot` draws the content through the window (`gtk_widget_snapshot_child`)
  and renders it with the window's renderer. A `GtkWidgetPaintable` would hold
  only the last painted frame, which is empty on the first one.
