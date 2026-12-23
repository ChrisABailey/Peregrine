# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# pippin_core — the one library the iOS app links (Pippin plan, P1).
#
# THE PORT IS FIFTEEN STATIC LIBRARIES WITH A DEPENDENCY ORDER, and an Xcode
# target that has to name them all in the right order is a maintenance
# hazard living outside CMake, where nothing checks it. So this directory
# produces exactly two things:
#
#   * `pippin_core_deps`, an INTERFACE target — the dependency, for anything
#     inside this build that wants to link the core the CMake way.
#   * `libpippin_core.a`, ONE archive with every object in it, merged by
#     Apple's own `libtool -static`. That is what PippinKit's Xcode target
#     links in P2, and it is why P1 can claim "the libraries link" as its
#     acceptance: producing this file requires every one of them to have
#     compiled for the phone's architecture.
#
# AND THIS DIRECTORY IS ALSO ADDED ON THE MAC, for one target: the gtest over
# the pure-C++ half of PippinKit (P4's CoreLocation sentinel table). The plan's
# standing rule is that the mac is the test bed for every line of this C++, so
# a piece of Pippin that can be tested has to be reachable from the mac build;
# everything iOS is under `if(FVW_IOS)` and the mac build configures none of it.
if(NOT FVW_IOS)
  if(FVW_BUILD_TESTS)
    # PippinKit's public headers are Objective-C and its private ones are not.
    # `PPLocationFix.h`, `PPCameraFit.h` and `PPRouteStore.{h,cpp}` are the
    # private, `std::`-only kind — no CoreLocation and no Foundation in them —
    # which is exactly what makes this target possible. P6 put the route
    # document's whole lifecycle in that half deliberately, so "relaunch and the
    # route is still there" is a gtest rather than something to remember to try
    # in the simulator, and P7 put the zoom-out rule there for the same reason.
    # P9's `PPPointStore.{h,cpp}` is the same kind again — the seed, the write
    # per edit and the nearest-wins hit test, none of which needs a screen.
    # P18's `PPBaseCoverage.h` is the newest: whether the cached base map still
    # covers the live camera is two projections and some arithmetic, and a
    # cache that says yes once too often draws the WRONG MAP — a failure that
    # is a feeling in the simulator and an equality here.
    add_executable(fv_pippin_test
      test/base_coverage_test.cpp
      test/camera_fit_test.cpp
      test/detour_trigger_test.cpp
      test/chart_store_test.cpp
      test/enc_chart_test.cpp
      test/follow_cadence_test.cpp
      test/location_fix_test.cpp
      test/pack_layers_test.cpp
      test/pack_store_test.cpp
      test/perspective_test.cpp
      test/point_store_test.cpp
      test/route_store_test.cpp
      test/search_rules_test.cpp
      test/sprite_test.cpp
      PippinKit/PPChartStore.cpp
      PippinKit/PPEncChart.cpp
      PippinKit/PPPackLayers.cpp
      PippinKit/PPPackStore.cpp
      PippinKit/PPPointStore.cpp
      PippinKit/PPRouteStore.cpp)
    target_include_directories(fv_pippin_test PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/PippinKit
      ${CMAKE_SOURCE_DIR}/port/Enc/test
      ${CMAKE_SOURCE_DIR}/port/PackBuilder/test)
    # RouteKit is linked BESIDE fvkit for the invariant this directory's iOS
    # half already states: fvkit does not link port/Routing, and a route needs
    # both.
    # fv_fvkit comes PUBLIC through fv_enc; naming it again makes ld warn.
    target_link_libraries(fv_pippin_test PRIVATE fv_enc fv_routekit fv_pack
      fv_zlib GTest::gtest_main)
    # The shipped cost rules, as a fixture — the same file the pack stages, kept
    # where its own module keeps it rather than copied here.
    target_compile_definitions(fv_pippin_test PRIVATE
      FV_ROUTE_RULES_FILE="${CMAKE_SOURCE_DIR}/port/Routing/rules/bike-weights-beach.json"
      FV_ROUTE_CITY_RULES_FILE="${CMAKE_SOURCE_DIR}/port/Routing/rules/bike-weights-city.json"
      # What the layer tests build their packs with, as fv_pack_test does.
      FV_PIPPIN_INI_TEMPLATE="${CMAKE_CURRENT_SOURCE_DIR}/pippin.ini"
      FV_PACK_FONT="${CMAKE_CURRENT_SOURCE_DIR}/fonts/DejaVuSans.ttf"
      FV_PACK_FONT_LICENCE="${CMAKE_CURRENT_SOURCE_DIR}/fonts/LICENSE_DEJAVU"
      # The staged pack, so the test reads every `.fvpoints` stage_data.py
      # WROTE rather than one it built itself. That is the only check anywhere
      # that the Python schema in the staging script and the C++ reader still
      # agree — see the note over `POINTS_SCHEMA`. Any region's seeds serve;
      # the pack is git-ignored, so a tree that has never staged skips.
      FV_PIPPIN_PACK_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Data")
    gtest_discover_tests(fv_pippin_test
      PROPERTIES ENVIRONMENT "FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata")

    # P14's share parser is Swift, so it cannot be a case in the gtest above
    # — but it is the same KIND of thing (a pure function over strings, with
    # no screen anywhere near it) and the plan's rule is that those are tested
    # off the phone. The script compiles `PlaceLink.swift` against its table
    # of real share URLs and runs it. Only on a mac, and only when there is a
    # Swift compiler to do it with; a Linux tree simply has one test fewer.
    #
    # P16's render gate is the second one: also Swift, also a pure function
    # with one bit of state, and its two real failure modes (a ship that never
    # wakes the loop again, a chevron left pinned to the edge of a stale frame)
    # are both invisible in a screenshot. They are cases in the table instead.
    #
    # P17's accuracy policy is the third and has the strongest claim of the
    # three: the hazard it exists to avoid IS its state machine (a receiver
    # flapping between tiers at the viewport edge costs more than no policy at
    # all), and neither that nor a receiver left coarse can be seen on a screen.
    if(APPLE)
      find_program(FVW_XCRUN xcrun)
      if(FVW_XCRUN)
        add_test(NAME pippin_alert_tone
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_alert_tone_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_app_flavor
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_app_flavor_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_chart_settings
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_chart_settings_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_chart_regions
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_chart_regions_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_course
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_course_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_guidance_format
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_guidance_format_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_replan_notice
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_replan_notice_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_route_session
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_route_session_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_route_start
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_route_start_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_top_slot
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_top_slot_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_start_ring
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_start_ring_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_arrival
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_arrival_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_detour_text
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_detour_text_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_place_link
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_place_link_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_tide_text
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_tide_text_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_wind_text
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_wind_text_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_render_gate
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_render_gate_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_scene_policy
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_scene_policy_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_guidance_notice
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_guidance_notice_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_ride_activity
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_ride_activity_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_recording_marker
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_recording_marker_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_location_policy
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_location_policy_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_frame_policy
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_frame_policy_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_energy_log
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_energy_log_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
        add_test(NAME pippin_momentum
          COMMAND /bin/sh ${CMAKE_CURRENT_SOURCE_DIR}/test/run_momentum_test.sh
                  ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
      endif()
    endif()
  endif()
  return()
endif()

# ROUTING IS LINKED BESIDE FVKIT, NOT UNDER IT. The ledger's invariant is
# that fvkit does not link port/Routing (stated twice; it is what keeps the
# map engine out of fvgraph). The app layer is exactly the one allowed to
# have both — and P5's RouteKit is exactly that: it links fvkit AND Routing,
# which is why it is a module of its own and why it belongs on this line.
add_library(pippin_core_deps INTERFACE)
target_link_libraries(pippin_core_deps INTERFACE fv_fvkit fv_enc fv_osm fv_routing fv_routekit
  fv_pack)

include(${CMAKE_SOURCE_DIR}/port/cmake/FvwStaticClosure.cmake)

fvw_collect_static_libs(pippin_core_deps PIPPIN_STATIC_LIBS)
list(LENGTH PIPPIN_STATIC_LIBS _n)
message(STATUS "pippin_core: merging ${_n} static libraries")

set(PIPPIN_CORE_ARCHIVE "${CMAKE_CURRENT_BINARY_DIR}/libpippin_core.a")
set(_lib_files "")
foreach(_l IN LISTS PIPPIN_STATIC_LIBS)
  list(APPEND _lib_files "$<TARGET_FILE:${_l}>")
endforeach()

# `libtool -static` is the Apple-supported way to merge archives; `ar` would
# drop duplicate member names silently (several modules have a `util.cpp`).
# Through `xcrun` so it is the toolchain's own, and with no extra flags:
# Xcode 26's libtool no longer takes -no_warning_for_no_symbol_table.
add_custom_command(
  OUTPUT ${PIPPIN_CORE_ARCHIVE}
  COMMAND ${CMAKE_COMMAND} -E rm -f ${PIPPIN_CORE_ARCHIVE}
  COMMAND xcrun libtool -static -o ${PIPPIN_CORE_ARCHIVE} ${_lib_files}
  DEPENDS ${PIPPIN_STATIC_LIBS}
  COMMENT "Merging the Peregrine core into libpippin_core.a"
  COMMAND_EXPAND_LISTS
  VERBATIM)
add_custom_target(pippin_core ALL DEPENDS ${PIPPIN_CORE_ARCHIVE})

# The link-line arguments that are NOT in the archive, written where the
# Xcode target can read them rather than rediscovered by a link failure.
# SQLite is the SDK's (fv_fvkit's find_package resolves to libsqlite3.tbd on
# iOS), and CoreFoundation is what that build of SQLite calls into. There is
# no UIKit and no Foundation here — nothing below PippinKit knows iOS exists,
# which is the plan's boundary rule.
file(GENERATE
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/pippin_core_link_flags.txt"
  CONTENT "-lsqlite3 -lz -framework CoreFoundation\n")

# The link check. Built for iOS only — on the mac every one of these calls is
# already under ctest, and it is the CROSS link this exists to prove.
if(FVW_IOS)
  add_executable(pippin_link_check link_check.cpp)
  target_link_libraries(pippin_link_check PRIVATE pippin_core_deps)
  # No bundle, no Info.plist, no signing: a plain Mach-O the simulator can
  # spawn. A .app is P2's business.
  set_target_properties(pippin_link_check PROPERTIES MACOSX_BUNDLE OFF)
endif()
