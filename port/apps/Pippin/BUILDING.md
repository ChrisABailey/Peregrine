<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Building Pippin, start to finish

Every command in this file is run **from the repository root**, and the order is the order:
each step's inputs are the step above it. `README.md` explains *why* each piece is the shape it
is and is the place to go when something behaves oddly; this file is the procedure, with no
detours.

There are **four products** and they are made by four different tools, which is the one fact
that makes the rest of it make sense:

| # | Product | Made by | Where it lands |
|---|---|---|---|
| 1 | the core — fvkit and everything under it, one static archive | CMake + clang | `build-ios/…/libpippin_core.a` (device), `build-ios-sim/…` (simulator) |
| 2 | the offline data pack | `stage_data.py` | `port/apps/Pippin/Data/` |
| 3 | the app — Swift, PippinKit, the share extension, assembled around 1 and 2 | Xcode / `xcodebuild` | `Pippin.app` |
| 4 | the installable `.ipa` | `xcodebuild archive` + `-exportArchive` | `build-xcode/ipa/Pippin.ipa` |

**Xcode never builds the core and never stages the pack.** A "Check the Peregrine core" script
phase verifies both exist, is not stale, and fails with the exact command to type. So steps 1
and 2 are yours to run, and running them is cheap when nothing changed.

---

## Step 0 — once per machine

* **Xcode 15.3 or newer**, and `xcode-select -p` pointing at it. Xcode 16+ is what the
  `Pippin.debug.dylib` beside the Debug binary comes from; it is normal.
* **CMake 3.24+** and Ninja or make. `cmake --version`.
* **Python 3.9+** for `stage_data.py`. Nothing outside the standard library.
* **The source data**, in git-ignored `testdata/`: `testdata/OSM/kiawah.mbtiles`,
  `testdata/OSM/kiawah.fvroad`, `testdata/kiawah_cycle.gpx`, and `testdata/GeoSymbol/makiPng`.
  `stage_data.py` names each missing one; `README.md`'s "The data pack" says which tool cuts
  each from what.
* **A signing team.** Automatic signing, bundle ids `org.peregrine.Pippin` and
  `org.peregrine.Pippin.Share`. The tracked project names no team — it takes one from
  `PP_DEVELOPMENT_TEAM` in the git-ignored `local/Local.xcconfig` (step 0b), and Signing &
  Capabilities or `DEVELOPMENT_TEAM=` on the `xcodebuild` line are the other two ways to give
  it one. The bundle ids have to change too, because a bundle id is unique to the account that
  signs it. A free Apple ID is enough for everything up to Step 4; the store export needs a
  paid Developer Program membership for its distribution certificate.
* **Enrolling a team that was already signing.** Individual enrolment upgrades the personal team
  rather than creating a second one, so `PP_DEVELOPMENT_TEAM` does not change. Xcode → Settings
  → Accounts → Manage Certificates issues the `Apple Distribution` certificate, and the next
  archive replaces the week-long profiles with year-long ones.
* **Once per clone: the version hook.** `git config core.hooksPath port/tools/git-hooks`. Every
  commit then increments the third number of `MARKETING_VERSION` for Pippin, Osprey and Peregrine
  (`port/tools/bump_build.py`), so the version in About tells which build is installed. A release
  bumps the first or second number by hand; the hook continues from there. `FV_NO_BUMP=1 git
  commit …` skips it once. Two branches that each commit will conflict on that line when merged;
  take the higher number.
* **For a device:** plug the phone in, unlock it, answer **Trust This Computer**, and turn on
  **Settings → Privacy & Security → Developer Mode** (the phone restarts). iOS 16+ will not
  launch a sideloaded build without it and says nothing useful when it refuses.

## Step 0b — once per tree that ships: the name, the address and the team

The repository is Pippin. The app on the store is called something else, its Report a Problem
sheet mails to an address that must never appear in a commit, and it signs against a personal
Apple Developer team. All three are **build settings**, defaulted in the tracked
`Pippin.xcconfig` and overridden by a git-ignored `local/Local.xcconfig`:

```sh
./port/apps/Pippin/local/set-branding.sh "Your App Name" alias@icloud.com ABCDE12345
```

```sh
./port/apps/Pippin/local/set-branding.sh --show
```

`PP_DISPLAY_NAME` reaches the home screen, the row in Apple Maps' share sheet, the location
permission alert and every sentence `AppName.display` puts the name in. `PP_REPORT_ADDRESS`
reaches `PPReportAddress` in the app's Info.plist. `PP_DEVELOPMENT_TEAM` reaches every
target's `DEVELOPMENT_TEAM`. A clone with no local file builds an app called **Pippin** with no
report address and no team, which is a working state for the simulator and for the C++ tests:
the report sheet says so and offers the share button instead, and nothing needs signing until a
build goes to a phone.

**Xcode caches build settings.** After running the script, close and reopen the project (or
clean) before the new name appears. A fresh `xcodebuild` picks it up with no help.
`--clear` goes back to the open-source defaults.

**The script lives in `local/` and `local/` is git-ignored**, so a fresh clone has neither the
script nor the values — which is the intent, and which is why the defaults are a *working*
answer rather than a placeholder. To ship under your own name from a clone, write the file it
would have written:

```sh
printf 'PP_DISPLAY_NAME = Your Name\nPP_REPORT_ADDRESS = you@example.com\n' > port/apps/Pippin/local/Local.xcconfig
```

`Pippin.xcconfig` picks it up through a trailing `#include?` — the optional spelling, so a
checkout without the file builds silently instead of warning at everyone who clones this.

---

## Step 1 — the core

One CMake build per architecture, and **the architecture must match what you are about to
assemble**. `FVW_IOS` is *set* by the toolchain rather than asked for, so an iOS configure
cannot forget it: tests, the CLI tools and pyfvw all switch off, and this directory switches on.

```sh
cmake --preset ios-sim && cmake --build build-ios-sim -j
```

```sh
cmake --preset ios && cmake --build build-ios -j
```

The product is one archive — `build-ios[-sim]/port/apps/Pippin/libpippin_core.a`, ~66–83 MB,
22 static libraries merged by `xcrun libtool -static` — plus `pippin_core_link_flags.txt`
beside it with the arguments that are not in the archive.

**Only needed when the C++ changed**, and needed *whenever* it changed: the script phase
asks ninja (`ninja -n pippin_core`) whether the archive is up to date, so a stale core is an
error and not a mystery, while Mac-only modules such as DeskKit and test sources do not trip it.
Without ninja it falls back to comparing the archive against the `.cpp` and `.h` files under
`port/`, skipping `port/apps` and `test/` directories. A mac `cmake --build build` does **not** touch these.

Optional, and still the fastest way to test the core on the phone's SDK without the app:

```sh
xcrun simctl spawn booted build-ios-sim/port/apps/Pippin/pippin_link_check "$PWD/port/apps/Pippin/Data" /tmp/kiawah.png
```

## Step 2 — the data pack

Pippin is offline by construction, so everything it reads is in the bundle. `pippin.ini` names
every piece by a bundle-relative path and the script checks that each one exists after staging —
a settings key pointing at nothing is the failure mode a phone reports as a blank map at 3 pm
on a bike.

**For development:**

```sh
python3 port/apps/Pippin/stage_data.py
```

**For anything that ships** — the store build, or any Release archive:

```sh
python3 port/apps/Pippin/stage_data.py --release
```

`--release` leaves out (and removes from an already-staged pack) the rows that measure the app
rather than ride with it. Today that is the 407 KB `kiawah_cycle.gpx` demo ride, which is
reachable only from `-PPDemoFeed`, which a Release build does not read: the flag and the probe
screens are `#if DEBUG`. The release pack is ~3.6 MB against the development pack's ~4.0 MB.

To verify a pack without copying anything:

```sh
python3 port/apps/Pippin/stage_data.py --check
```

**`kiawah.fvpoints` is not overwritten if the pack already has one.** The shipping starter
points are hand-authored — the real telephone numbers, the real links, the island's own
spellings — and `Data/` is git-ignored, so that file lives nowhere else. Staging keeps it and
says `kept`. `POINTS` in the script is the generated stand-in (reserved 555 numbers and
`.invalid` hosts) and this is how to go back to it, discarding the edited set:

```sh
python3 port/apps/Pippin/stage_data.py --regen-points
```

Keep a copy of the hand-edited `.fvpoints` somewhere outside `Data/`. Nothing else does.

### Fresh OSM data: `build_region.py`

The map tiles and road graph for a region are built from a Geofabrik extract (the US South
`.osm.pbf`) by one script, before staging. It does not stage; run `stage_data.py` afterwards.

```sh
python3 port/tools/build_region.py kiawah us-south-261021.osm.pbf
```

```sh
python3 port/tools/build_region.py atlanta us-south-261021.osm.pbf
```

It runs three steps and writes `<region>.osm.pbf`, `<region>.fvroad` and `<region>.mbtiles`
into `testdata/OSM/`, copying any existing one to `.bak` first:

1. **extract** — `osmium extract` of the region's box. Kiawah uses `--strategy=complete_ways`,
   so roads crossing the box edge are kept whole.
2. **graph** — builds `fvgraph`, then `fvgraph build` (Kiawah with `--beach`, Atlanta with
   `--dem testdata/lidar`), then `fvgraph info`. It stops if the graph has no barred or private
   arcs, which means access tags were dropped. Kiawah being gated, many components with the
   largest around three-quarters of the nodes is normal.
3. **tiles** — `./tilemaker` from `~/Documents/Source/tilemaker` with the profile tracked in
   `port/Osm/`. Kiawah tiles from the full extract with `--store /tmp/tilemaker-store` (an SSD
   with tens of GB free, or a 4 GB pbf exhausts RAM); Atlanta tiles from its own cut.

A bare file name is looked for in the current directory, `~/Downloads` and `testdata/OSM/`.
Options:

| Option | Effect |
|---|---|
| `--only extract\|graph\|tiles` | run just that step; repeat for several |
| `-o DIR` | write somewhere other than `testdata/OSM/` (`stage_data.py` reads only that) |
| `--store DIR` | tilemaker's on-disk store (default `/tmp/tilemaker-store`) |
| `-n` | print the commands without running them |

`landcover/` has only `ne_10m_urban_areas`, so the `ice_shelf` and `glacier` layers silently
produce nothing. Neither matters in either region.

### Another region: Atlanta

The pack is one region at a time, and `--region` picks it (default `kiawah`). Atlanta is a
20-mile square, `-84.61,33.67,-84.25,33.97` (west,south,east,north), and its three sources are
built once into `testdata/OSM/` before staging. About 30 seconds in all.
`build_region.py atlanta` (above) runs the three commands below; they are kept here for reference.

The cut, from the Geofabrik US South extract (swap in a fresher `georgia-latest.osm.pbf` for newer
streets):

```sh
osmium extract --set-bounds -b -84.61,33.67,-84.25,33.97 testdata/OSM/us-south-260728.osm.pbf -o testdata/OSM/atlanta.osm.pbf --overwrite
```

The road graph, honouring access and with no `--beach`, with bare-earth elevation from the USGS
3DEP 1/3" GeoTIFF in `testdata/lidar` (`--dem`). Given `testdata/dted` instead, it uses the DTED
level 2 cells, a surface model with buildings filtered out by `GroundSampler`. Needs a mac
`cmake --build build` for `fvgraph`:

```sh
build/port/Routing/fvgraph build -o testdata/OSM/atlanta.fvroad --dem testdata/lidar testdata/OSM/atlanta.osm.pbf
```

A route to check it, the box centre to Piedmont Park:

```sh
build/port/Routing/fvgraph route testdata/OSM/atlanta.fvroad 33.82 -84.43 33.7851 -84.3738 --rules port/Routing/rules/bike-weights-city.json --profile bicycle
```

The tiles: tilemaker with the peregrine profile, which writes the tags the
`osm-beach-style.json` and `osm-bike-style.json` styles read (a `mbtiles_cut.py` cut of
`us-south.mbtiles` lacks them). The
profile and its config are tracked in `port/Osm/` (`process-peregrine.lua`,
`config-peregrine.json`); pass them by path. The config names the coastline and landcover shapefiles
by relative path, so run from the tilemaker checkout, which holds that data:

```sh
cd ~/Documents/Source/tilemaker && ./tilemaker --input ~/Documents/Claude/FVW/testdata/OSM/atlanta.osm.pbf --output ~/Documents/Claude/FVW/testdata/OSM/atlanta.mbtiles --config ~/Documents/Claude/FVW/port/Osm/config-peregrine.json --process ~/Documents/Claude/FVW/port/Osm/process-peregrine.lua --bbox -84.61,33.67,-84.25,33.97
```

A rebuild is not byte-identical run to run (feature order inside a tile varies); the layers and
attributes match. Edit the profile in `port/Osm/`, not in the tilemaker checkout.

Use `./tilemaker` from that checkout. The copy in `/usr/local/bin` fails at load with
`Symbol not found: __ZN5boost15program_options3argE` after a Homebrew boost upgrade; rebuild it
or ignore it.

Expect `atlanta.osm.pbf` ~31 MB, `atlanta.fvroad` ~38 MB, `atlanta.mbtiles` ~23 MB (424 tiles,
z0–z14). Then stage:

```sh
python3 port/apps/Pippin/stage_data.py --region atlanta --release
```

The pack is ~52 MB against Kiawah's 4. Its `pippin.ini` is the tracked one with the map, graph,
home view, point seed and search seed pointed at Atlanta, and the tide, beach and demo-ride
entries removed — so no tide card and no beach routing. `ATLANTA_INI` and `ATLANTA_DROP` in
`stage_data.py` are the whole difference. Switching regions deletes the other region's map and
graph from `Data/` but never a `.fvpoints` seed.

**Restage with `--region kiawah --release` before the next store archive**, or Bike Kiawah
ships Atlanta.

To install the Atlanta build **beside** the store app, give it its own bundle id, name and icon
on the archive line (Step 4's archive, with three settings added). The icon is the path-"A" in
`AppIconAtlanta`, generated by `art/make_atlanta_icon.py`. `PP_BUNDLE_ID` defaults to
`org.peregrine.Pippin` in `Pippin.xcconfig`; the share extension follows it as `….Share`, and
command-line settings beat `local/Local.xcconfig`, so the Kiawah branding is not touched:

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphoneos -destination 'generic/platform=iOS' -configuration Release -allowProvisioningUpdates PP_DISPLAY_NAME=Pippin PP_BUNDLE_ID=org.peregrine.Pippin.Atlanta PP_APP_ICON=AppIconAtlanta -archivePath build-xcode/PippinATL.xcarchive archive
```

```sh
xcodebuild -exportArchive -archivePath build-xcode/PippinATL.xcarchive -exportOptionsPlist port/apps/Pippin/ExportOptions.plist -exportPath build-xcode/ipa-atl -allowProvisioningUpdates
```

```sh
xcrun devicectl device install app --device "$IPHONE" build-xcode/ipa-atl/Pippin.ipa
```

```sh
xcrun devicectl device process launch --device "$IPHONE" org.peregrine.Pippin.Atlanta
```

Both apps claim the `pippin://` scheme, so with both installed a place shared from Apple Maps
reaches whichever iOS picks.

## Step 3 — assembling the app

### The simulator, one button

Open `port/apps/Pippin/Pippin.xcodeproj`, pick an iPhone simulator, press Run.

### The simulator, from the terminal

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphonesimulator -destination 'platform=iOS Simulator,name=iPhone 18 Pro Max' -derivedDataPath build-xcode-sim build
```

```sh
xcrun simctl install booted build-xcode-sim/Build/Products/Debug-iphonesimulator/Pippin.app && xcrun simctl launch booted org.peregrine.Pippin
```

**Pass `-derivedDataPath` and mean it.** With no such flag `xcodebuild` writes to
`~/Library/Developer/Xcode/DerivedData/Pippin-*`, and a `build-xcode*/` left over from a session
that *did* pass one still holds a stale `Pippin.app` that `simctl install` will happily install
and run. BUILD SUCCEEDED followed by last week's behaviour. One derived-data path, and `ls -la`
on the binary when in doubt.

The Debug-only launch arguments, each one a screen (none of them exist in a Release build):

```sh
xcrun simctl launch booted org.peregrine.Pippin --args -PPShowStats YES
```

`-PPShowStats YES` frame cost, plus the ownship's position, stamped angle and speed ·
`-PPViewportProbe YES` P3's nine gesture checks · `-PPPixelProbe YES` P2's alpha measurement ·
`-PPGestureDemo YES` drags and pinches on a timer · `-PPDemoFeed YES` replays the bundled ride
(development pack only — see Step 2). To drive the live CoreLocation path instead, see
[Simulated GPS](#simulated-gps) below.

### A device, without an .ipa

For day-to-day device work. `-allowProvisioningUpdates` is what lets automatic signing mint or
refresh a profile without the Xcode UI; `generic/platform=iOS` builds arm64 without the phone
attached.

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphoneos -destination 'generic/platform=iOS' -derivedDataPath build-xcode -allowProvisioningUpdates build
```

```sh
xcrun devicectl list devices
```

```sh
export IPHONE=<the Identifier column from that listing>
```

```sh
xcrun devicectl device install app --device "$IPHONE" build-xcode/Build/Products/Debug-iphoneos/Pippin.app
```

```sh
xcrun devicectl device process launch --console --device "$IPHONE" org.peregrine.Pippin -PPShowStats YES
```

Launch arguments go **after** the bundle id. `--console` keeps the process attached and prints
its stdout, which is the device equivalent of the Xcode console.

A build signed with a free Apple ID is refused on first launch until the profile is approved:
**Settings → General → VPN & Device Management → Developer App → Trust**. A paid team profile
skips this, so it does not apply to this tree.

### Mac (Catalyst)

The Pippin target also builds for Mac Catalyst (Apple silicon only), for viewing and testing
packs on the desktop. Its core is its own CMake build:

```sh
cmake --preset catalyst && cmake --build build-catalyst -j --target pippin_core
```

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -destination 'platform=macOS,variant=Mac Catalyst' -derivedDataPath build-xcode-catalyst build
open build-xcode-catalyst/Build/Products/Debug-maccatalyst/Pippin.app
```

The window has the packs in a sidebar and the map beside it. A pack opens from File ▸ Open
Pack… (⌘O), by dropping a `.pippinpack` on the window, or by double-clicking it in Finder.
The map tools' cards draw their own title and buttons on the Mac (`toolBar` in
`MapScreen.swift`), since Catalyst moves a navigation bar to the top of the map pane; anything
floating over the map starts below the window's 52-point title bar, which takes its clicks.
The Mac build is for developers testing packs and ships as a GitHub download, not through
the Mac App Store, so it is not sandboxed: it opens files anywhere the user can. Its only
entitlement is location (`Pippin/PippinMac.entitlements`), and the hardened runtime is on for
the Mac (Xcode leaves it off when signing to run locally). Each folder the app uses gets its own
`Pippin` subfolder (`DocumentFolder` in `Sharing.swift`):

| What | Where |
|---|---|
| Route, points, rides and reports (iOS `Documents/`) | `~/Documents/Pippin/` |
| Installed packs and charts | `~/Library/Application Support/Pippin/` |
| Wind and chart catalog caches | `~/Library/Caches/Pippin/` |

`-PPPack <id>` works as on the simulator:

```sh
build-xcode-catalyst/Build/Products/Debug-maccatalyst/Pippin.app/Contents/MacOS/Pippin -PPPack org.peregrine.pack.atlanta
```

The share extension and the Live Activity are not built for the Mac, and the iOS-only
time-sensitive notification entitlement is left off.

#### A GitHub release of the Mac app

A download from GitHub must be signed with a Developer ID and notarized by Apple; otherwise
macOS refuses to open it ("cannot be opened" or "damaged"). Notarization is an automated scan,
not a review, and takes a few minutes. These steps use the account holder's certificate and
Apple ID, so they are run by hand.

Once per machine:

- Xcode → Settings → Accounts → the team → Manage Certificates → + → **Developer ID
  Application**. Only the team's Account Holder can create it.
- An app-specific password from appleid.apple.com, stored for `notarytool`:

```sh
xcrun notarytool store-credentials pippin-notary --apple-id <apple id> --team-id <team id>
```

Each release, from the repository root, with `TEAM` set to the team id. Use the core from
`cmake --preset catalyst` above.

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -configuration Release -destination 'generic/platform=macOS,variant=Mac Catalyst' -archivePath build-xcode-catalyst/Pippin.xcarchive archive CODE_SIGN_STYLE=Manual CODE_SIGN_IDENTITY="Developer ID Application" DEVELOPMENT_TEAM="$TEAM" ENABLE_HARDENED_RUNTIME=YES
```

```sh
APP=build-xcode-catalyst/Pippin.xcarchive/Products/Applications/Pippin.app
codesign --verify --deep --strict --verbose=2 "$APP" && codesign -dv "$APP" 2>&1 | grep flags
```

The flags line must include `runtime`. Then zip, notarize, staple the ticket to the app and zip
again, since a ticket cannot be stapled to a zip:

```sh
ditto -c -k --keepParent "$APP" build-xcode-catalyst/Pippin-mac.zip
xcrun notarytool submit build-xcode-catalyst/Pippin-mac.zip --keychain-profile pippin-notary --wait
xcrun stapler staple "$APP"
spctl -a -vv "$APP"
ditto -c -k --keepParent "$APP" "build-xcode-catalyst/Pippin-mac-$(defaults read "$PWD/$APP/Contents/Info" CFBundleShortVersionString).zip"
```

`spctl` must say `source=Notarized Developer ID`. If `notarytool` reports `Invalid`,
`xcrun notarytool log <submission id> --keychain-profile pippin-notary` lists each problem.
Attach the versioned zip to a GitHub release. The download carries the bundled pack staged by
`stage_data.py` (Step 2), so stage the pack before archiving.

### Simulated GPS

Four ways to move the ownship without riding. Three feed CoreLocation, so the app runs its
real receiver path (permission prompt, accuracy, distance filter, background updates); the
demo feed bypasses CoreLocation entirely.

| Feed | Simulator | Phone | Path exercised |
|---|---|---|---|
| `simctl location` | yes | — | CoreLocation |
| `devicectl simulate location` | — | yes, USB or Wi-Fi | CoreLocation |
| Xcode GPX (Debug ▸ Simulate Location) | yes | yes, tethered under the debugger | CoreLocation |
| `-PPDemoFeed YES` | yes | yes | the pack's `demo_track`, read in the render tick; Debug builds only |

**The tracks.** `testdata/kiawah_cycle.gpx` is the recorded 28-minute ride;
`testdata/sim/kiawah_{demo_1x,demo_2x,full_1x}.gpx` are cuts of it with a 15-second hold at the
trailhead, made by `port/tools/make_sim_gpx.py` (see `docs/demo-video.md`). `testdata/` is
git-ignored; the tracked copy of the 2x cut is `port/apps/Pippin/kiawah_demo_2x.gpx`.

`simctl` and `devicectl` take waypoints and one constant speed, not a GPX, and ignore
timestamps. `port/tools/gpx_route.py` converts: it drops repeated fixes (so the hold is lost),
sets the speed to the track's own average unless `--speed` is given, and `--out-and-back`
appends the reverse for runs longer than one pass.

#### Simulator: `simctl location`

A route from a GPX, at the track's speed (the tool prints it on stderr — pass the same value
to `--speed`; `kiawah_full_1x` is 3.55 m/s):

```sh
python3 port/tools/gpx_route.py testdata/sim/kiawah_full_1x.gpx --format simctl | xcrun simctl location booted start --speed=3.55 -
```

A few waypoints by hand, or a fixed point:

```sh
xcrun simctl location booted start --speed=8 32.6045,-80.0790 32.6055,-80.0740 32.6062,-80.0690
```

```sh
xcrun simctl location booted set 32.6045,-80.0790
```

Stop it (the last fix otherwise stays put):

```sh
xcrun simctl location booted clear
```

`booted` means the one booted simulator; with several, pass the UDID from
`xcrun simctl list devices booted`. The Simulator app's own **Features ▸ Location** menu
(City Run, Freeway Drive, Custom Location…) does the same from the UI.

#### Phone: `devicectl simulate location`, over Wi-Fi

Works with no debugger and no cable once the phone has been paired: unplug it and
`xcrun devicectl device info details --device "$IPHONE"` shows `Transport Type: localNetwork`.
The phone must be unlocked, on the same network, and have Developer Mode on. `$IPHONE` is set
as in [A device, without an .ipa](#a-device-without-an-ipa).

```sh
python3 port/tools/gpx_route.py testdata/sim/kiawah_full_1x.gpx > "$TMPDIR/route.json"
```

```sh
xcrun devicectl device simulate location route --device "$IPHONE" --route-file "$TMPDIR/route.json"
```

One fixed point:

```sh
xcrun devicectl device simulate location coordinate --device "$IPHONE" --latitude 32.6045 --longitude -80.0790
```

Stop it — the simulation outlives Pippin and keeps the phone's real GPS overridden for every app
until cleared:

```sh
xcrun devicectl device simulate location clear --device "$IPHONE"
```

`--out-and-back` gives a ~57-minute run from `kiawah_full_1x` (BT1 and BT2 ran it that way).

Afterwards, to pull the ride's logs back to the Mac (this copies files; it does not play
anything):

```sh
xcrun devicectl device copy from --device "$IPHONE" --domain-type appDataContainer --domain-identifier org.peregrine.Pippin --source Documents/trips --destination "$TMPDIR/trips"
```

#### Either: Xcode GPX

Run from Xcode (simulator or tethered phone), then in the debug bar click the location arrow ▸
**Add GPX File to Workspace…** and pick a track. This is the only feed that honours the GPX
timestamps, so a make_sim_gpx.py hold and speed-up play as written. To start with a track
already playing, add the GPX to the project (no target membership) and pick it under
Product ▸ Scheme ▸ Edit Scheme ▸ Run ▸ Options ▸ Default Location. It stops when the Xcode run
stops. Details for the demo video are in `docs/demo-video.md`.

#### Either: the demo feed

```sh
xcrun simctl launch booted org.peregrine.Pippin --args -PPDemoFeed YES
```

```sh
xcrun devicectl device process launch --console --device "$IPHONE" org.peregrine.Pippin -PPDemoFeed YES
```

It replays the pack's `demo_track` (by default `kiawah_cycle.gpx` at `demo_time_scale = 4`).
Development packs only, Debug builds only. To replay a hold-then-ride cut at real time instead,
run `python3 port/tools/stage_demo_feed.py` after every `stage_data.py`.

## Step 4 — the .ipa

An `.ipa` is a signed `Payload/Pippin.app` in a zip, made in two steps: **archive**, then
**export**. Both use the **Release** configuration, which is why Step 2's `--release` comes
first and why the probes are absent from what this produces.

**The four commands, in this order.** The first two are only needed when their inputs changed,
and the last two are not optional on a re-sign:

```sh
python3 port/apps/Pippin/stage_data.py --release
```

```sh
cmake --preset ios && cmake --build build-ios -j
```

```sh
xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphoneos -destination 'generic/platform=iOS' -configuration Release -allowProvisioningUpdates -archivePath build-xcode/Pippin.xcarchive archive
```

```sh
xcodebuild -exportArchive -archivePath build-xcode/Pippin.xcarchive -exportOptionsPlist port/apps/Pippin/ExportOptions.plist -exportPath build-xcode/ipa
```

That writes `build-xcode/ipa/Pippin.ipa` — about 3.7 MB, most of it Kiawah — beside a
`Packaging.log` and a `DistributionSummary.plist` worth reading when something is signed wrong.

`-allowProvisioningUpdates` is what lets `xcodebuild` reach Apple to issue or refresh a profile
without the Xcode UI. It is not optional.

Wiping the profile cache is a **repair, not a routine step**:

```sh
rm -f ~/Library/Developer/Xcode/UserData/Provisioning\ Profiles/*.mobileprovision
```

Do it when a profile is expired or belongs to the wrong team, and the next archive will fetch
fresh ones. Under a free Apple ID it belonged in every build, because the app and the extension
carry separate profiles and a part-spent one killed the app early (2026-08-27: an app profile
issued on the 19th, an extension profile from the 21st). A year of life makes a few days'
skew irrelevant, so the cost is now a needless round trip to Apple on every archive.

Install it — `devicectl` takes the `.ipa` directly, no unzip:

```sh
xcrun devicectl device install app --device "$IPHONE" build-xcode/ipa/Pippin.ipa
```

**Install from the `.ipa` or the `.xcarchive`, NEVER from `build-xcode/Build/Products/`.** That
directory belongs to Step 3 and an archive does not rebuild it, so it keeps whatever profile it
was signed with, indefinitely — and the failure is reported against the *app*, which sends you
back to the archive you just fixed:

```
ERROR: Unable to Install "Pippin" (IXUserPresentableErrorDomain error 14)
       Failed to install embedded profile for org.peregrine.Pippin : 0xe8008011
       (This provisioning profile has expired.)
```

**And it is NOT a re-signing tool.** AltStore, Sideloadly and the rest **rewrite the bundle
identifier**, and an app under a rewritten id is a *second app*: its own `Documents/` (so the
points, route and rides are invisible to the real one) and a second claim on the `pippin` URL
scheme, which makes the share extension's handoff a coin toss. `org.peregrine.Pippin.<team-id>`
on Chris's phone is exactly that, and it cost an afternoon of P14. The answer to a dead profile
is to re-run the four commands.

### The profile clock

A provisioning profile expires and takes the app with it: it stops launching and the phone
explains nothing. Under this tree's **paid** Developer Program membership a profile lasts a
**year**; under a free Apple ID it lasts **one week**, which is what a clone signing with its own
free Apple ID gets. No date is written down here on purpose — it would go stale. Ask the bundle,
and check **both** profiles, because the extension carries its own:

```sh
security cms -D -i build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/embedded.mobileprovision | plutil -extract ExpirationDate raw -
```

```sh
security cms -D -i build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/PlugIns/PippinShare.appex/embedded.mobileprovision | plutil -extract ExpirationDate raw -
```

The **certificate** is a separate thing with a separate life (`security find-identity -v -p
codesigning`, good for a year), so an expiry a week out is always the profile, never the
identity. That listing is also where to check that `Apple Distribution` exists at all — the store
export below needs it, and only a paid membership issues one.

### The store export

Same archive, a second export. `ExportOptions.plist` says `method = debugging` and produces the
`.ipa` Step 4 installs by hand; `ExportOptions-AppStore.plist` says `app-store-connect` and
produces the one App Store Connect accepts. **Export re-signs** — the archive is built with a
development identity and the store export swaps in `Apple Distribution` on the way out — so the
archive command is unchanged and nothing needs rebuilding to go from one to the other:

```sh
xcodebuild -exportArchive -archivePath build-xcode/Pippin.xcarchive -exportOptionsPlist port/apps/Pippin/ExportOptions-AppStore.plist -exportPath build-xcode/ipa-appstore -allowProvisioningUpdates
```

`-allowProvisioningUpdates` matters more here than anywhere else: the app and the extension each
need a *distribution* profile that has never been minted before, and without the flag the export
fails rather than creating them.

### Uploading

`altool` with an **App Store Connect API key**, not Transporter. Transporter signs in as an Apple
account and reports a failed record lookup as `No suitable application records were found`, which
names three possible causes and distinguishes none of them; `altool` says which one it is.

Make the key once: App Store Connect → Users and Access → **Integrations** → App Store Connect
API → **+**, role App Manager. The `.p8` downloads once and is never shown again. It has to be
named `AuthKey_<KeyID>.p8` and live in one of `./private_keys`, `~/private_keys`,
`~/.private_keys` or `~/.appstoreconnect/private_keys` — the tools find it by name, and it is a
credential, so it belongs in none of them inside this repository.

Validate first. It runs the same checks and the same app-record lookup as the upload, and
delivers nothing:

```sh
xcrun altool --validate-app -f build-xcode/ipa-appstore/Pippin.ipa -t ios --apiKey XXXXXXXXXX --apiIssuer <issuer-uuid>
```

```sh
xcrun altool --upload-app -f build-xcode/ipa-appstore/Pippin.ipa -t ios --apiKey XXXXXXXXXX --apiIssuer <issuer-uuid>
```

Only the upload and validate verbs take an API key. `--list-providers` and `--list-apps` are
Apple-ID-and-app-specific-password only, so they are no help in diagnosing a key-authenticated
upload — validate is the diagnostic.

After `UPLOAD SUCCEEDED` the build processes for minutes to an hour before it appears in
TestFlight and can be attached to a version.

`xcodebuild` can upload directly instead, with `destination` set to `upload` in a local copy of
the export plist and the same key passed as `-authenticationKeyPath`, `-authenticationKeyID` and
`-authenticationKeyIssuerID`. It is one command rather than two, and it reports errors less
clearly than `altool` does.

Three things App Store Connect rejects a build for, none of which the export checks:

* **No app record, or one on the wrong bundle id.** The record has to exist in App Store Connect
  *before* the first upload, on platform iOS, on the identifier the build is actually signed
  with. New App lists identifiers by their portal **name**, not their id, so
  `XC org peregrine Pippin` is the entry that means `org.peregrine.Pippin`; anything a
  sideloading tool once registered sits in the same list looking equally plausible. A record's
  bundle id stays editable in App Information until the first build is uploaded. The export
  succeeds either way — this fails at upload.
* **A build number already used.** `CURRENT_PROJECT_VERSION` must be higher than every build
  previously uploaded for that version string (the version hook changes the string on every
  commit, so a fresh commit normally makes this moot), and all three targets must carry the same one or
  the extension fails validation. `manageAppVersionAndBuildNumber` is `false` in the plist so
  that the number in the archive is the number that arrives.
* **A missing `ITSAppUsesNonExemptEncryption`.** Absent, every upload stops for a manual
  encryption questionnaire. "Before an upload" below checks it in the built Info.plist.

---

## The whole thing, in one block

Development, simulator, after a C++ change:

```sh
python3 port/apps/Pippin/stage_data.py && cmake --preset ios-sim && cmake --build build-ios-sim -j && xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphonesimulator -destination 'platform=iOS Simulator,name=iPhone 17 Pro' -derivedDataPath build-xcode-sim build && xcrun simctl install booted build-xcode-sim/Build/Products/Debug-iphonesimulator/Pippin.app && xcrun simctl launch booted org.peregrine.Pippin
```

The App Store `.ipa` from a clean tree. The file to upload is
`build-xcode/ipa-appstore/Pippin.ipa`:

```sh
python3 port/apps/Pippin/stage_data.py --release && cmake --preset ios && cmake --build build-ios -j && xcodebuild -project port/apps/Pippin/Pippin.xcodeproj -scheme Pippin -sdk iphoneos -destination 'generic/platform=iOS' -configuration Release -allowProvisioningUpdates -archivePath build-xcode/Pippin.xcarchive archive && xcodebuild -exportArchive -archivePath build-xcode/Pippin.xcarchive -exportOptionsPlist port/apps/Pippin/ExportOptions-AppStore.plist -exportPath build-xcode/ipa-appstore -allowProvisioningUpdates
```

It is about twice the size of the sideload `.ipa` because it carries a `Symbols/` folder for
crash symbolication (`uploadSymbols` in `ExportOptions-AppStore.plist`); Apple strips it, so the
download a user gets is not larger. App Store Connect rejects the sideload `.ipa`, which is
signed for development.

The sideload `.ipa` for your own phone (Step 4) comes from the same archive, with no rebuild:

```sh
xcodebuild -exportArchive -archivePath build-xcode/Pippin.xcarchive -exportOptionsPlist port/apps/Pippin/ExportOptions.plist -exportPath build-xcode/ipa
```

## Before an upload: the checks worth two minutes

Run each against the bundle inside the archive, not against the source.

```sh
./port/apps/Pippin/local/set-branding.sh --show
```

```sh
plutil -p build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/Info.plist | grep -E "CFBundleDisplayName|PPReportAddress|CFBundleShortVersionString|CFBundleVersion|ITSAppUsesNonExemptEncryption"
```

The name is the shipping name, the address is the alias and not the literal
`$(PP_REPORT_ADDRESS)`, and all three targets moved to the same higher `CURRENT_PROJECT_VERSION`
— the extension fails validation if they disagree.

```sh
ls build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/Data/
```

No `kiawah_cycle.gpx`, and `kiawah.fvpoints` is the hand-edited one (check its size against
your copy).

```sh
strings -a build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/Pippin | grep -E "PPPixelProbe|PPViewportProbe|PPGestureDemo|PPShowStats|PPDemoFeed" | head
```

Nothing. The probe screens, the stats overlay, the gesture demo, the replay feed and the
`onOpenURL` `print` are all `#if DEBUG`; a Release build has no reference to any of them. (In a
Debug build these strings live in `Pippin.debug.dylib` beside the binary, not in the binary.)

```sh
ls build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/PrivacyInfo.xcprivacy build-xcode/Pippin.xcarchive/Products/Applications/Pippin.app/COPYING*
```

The privacy manifest is present and so are both licence texts — LGPL §4 wants them in the
bundle, and the About screen's link should point at a **tag that matches this build**.

## Measuring energy

Every battery change (the BT steps in `port/pippin-plan.md`) is judged against the same three
measurements.

**The ride log** (Debug builds only). While following or recording, Pippin appends a row a minute to
`Documents/trips/energy-<date>.csv`; it is listed and shared from the Rides sheet beside the
GPX. Each row covers the minute before it: frames drawn, base redraws, cache hits, fixes, and
process CPU seconds, with the battery level (5 % steps), charging state and thermal state at the
row's time. The first row is the starting level with zero counts. Over USB the file is also in
Finder's Files tab for the phone.

For unattended runs, `-PPEnergyLog YES` also logs a `browsing` row while neither following nor
recording, `-PPFollow YES` enters GPS mode 5 s after launch, and `-PPScale N` sets the scale to
1:N after the zoom-out rule (all Debug only). With devicectl
put `--` before them: `process launch ... org.peregrine.Osprey -- -PPFollow YES`.

**The baseline table.** Screen brightness fixed (Auto-Brightness off, ~50 %), unplugged, the same
Kiawah loop: 30 minutes following, then 30 minutes recording with GPS mode off and the ship on
screen. For each, percent per hour = (first level − last level) / hours, and CPU seconds per
minute = mean `cpu_s`. BT2–BT4 and PV5 each re-run it and compare.

**MetricKit** (Debug builds only). Payloads arrive about once a day and are saved as
`Documents/metrics/metrics-<begin>--<end>.json` (crash and hang reports as `diagnostics-…`). The
fields that matter: `cpuMetrics.cumulativeCPUTime`, `gpuMetrics.cumulativeGPUTime`,
`locationActivityMetrics` by accuracy, and `displayMetrics.averagePixelLuminance`. With the app
running on the phone under Xcode's debugger, **Debug → Simulate MetricKit Payloads** writes one
immediately, which checks the plumbing.

**Instruments.** For a single ride in detail: Xcode → Open Developer Tool → Instruments → Power
Profiler, target the phone, record the ride (up to 20 minutes), then stop and read CPU, GPU,
display and networking impact per process. For a quick look while debugging, Xcode's Debug
navigator → Energy Impact gauge.

## When something goes wrong

| What it says | What it is |
|---|---|
| `error: build-ios/…/libpippin_core.a is missing` | Step 1, with the preset the message names |
| `error: … is older than the core it is built from` | Step 1 again (`cmake --build build-ios-sim -j`, or `build-ios` for a device) |
| `error: the offline data pack is not staged` | Step 2 |
| `pippin: INCOMPLETE — …` | a source in `testdata/` is missing; the listing above it says which row |
| `DANGLING sprite …` | the style's `sprite` pair is not both staged; Step 2 explains the pair |
| `no DejaVu Sans on this machine` | put `DejaVuSans.ttf` + `LICENSE_DEJAVU` in `port/apps/Pippin/fonts/` |
| `ld: warning: ignoring file … found architecture 'arm64', required 'x86_64'` | an Intel simulator slice; add `ARCHS=arm64` or use a named `-destination` |
| `IXUserPresentableErrorDomain error 14` / `0xe8008011` | an expired profile, and probably an install from `Build/Products/`; Step 4 |
| `No profiles for 'org.peregrine.Pippin' were found` on a store export | the distribution profile has never been minted; add `-allowProvisioningUpdates` to the export line |
| `No signing certificate "iOS Distribution" found` | no `Apple Distribution` identity; Xcode → Settings → Accounts → Manage Certificates |
| `Cannot determine the Apple ID from Bundle ID … and platform 'IOS'` | the App Store Connect record is on a different bundle id or platform; App Information, editable until the first upload |
| Transporter: `No suitable application records were found` | the same thing, told less precisely; re-run it as `altool --validate-app` for the real error |
| `list-providers does not support APIKey authentication` | that verb needs an Apple ID; validate is the API-key diagnostic |
| the app builds but is still called Pippin | Xcode cached the settings; reopen the project, or `xcodebuild` fresh |
| BUILD SUCCEEDED and the old behaviour | the derived-data trap; Step 3's warning |
