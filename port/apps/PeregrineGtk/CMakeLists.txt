# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# peregrine-gtk — the Linux desktop app, a GTK4 (gtkmm-4) shell over
# DeskKit's DeskHost (port/linux-plan.md). Skipped with a message when
# gtkmm-4.0 is not installed, so the core still builds and tests without it.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(GTKMM4 QUIET IMPORTED_TARGET gtkmm-4.0>=4.10)
endif()
if(NOT GTKMM4_FOUND)
  message(STATUS "peregrine-gtk: gtkmm-4.0 >= 4.10 not found; the Linux app is not built")
  return()
endif()

set(PEREGRINE_GTK_WINDOWS
  add_web_layer_window.cpp
  app_paths.cpp
  attribute_table_window.cpp
  data_sources_window.cpp
  dialogs.cpp
  feature_form_window.cpp
  find_window.cpp
  item_info_window.cpp
  layer_fields_panel.cpp
  layer_style_window.cpp
  layers_panel.cpp
  properties_window.cpp
  query_builder_panel.cpp
  main_menu.cpp
  map_canvas.cpp
  map_window.cpp
  new_layer_window.cpp
  options_window.cpp
  ownship_window.cpp
  package_icon.cpp
  profile_window.cpp
)
add_executable(peregrine-gtk application.cpp main.cpp ${PEREGRINE_GTK_WINDOWS})
# The shared core, not the static DeskKit: a native package links it too, and the
# app and its packages must share one copy of every process-wide table.
target_link_libraries(peregrine-gtk PRIVATE peregrine_core PkgConfig::GTKMM4)

# Installation, as the `peregrine` component the root CPack configuration packages:
# the app, the shared core, the shipped packages, the launcher entry and icon, the
# GEOTRANS datum tables (MSPCCS_DATA) and the OpenStreetMap style sheets.
# app_paths.cpp finds the data directory relative to the executable, and the
# executable its core the same way, so the layout works under any prefix.
include(GNUInstallDirs)
# The architecture in a package's platform key (`lib/linux-x86_64`).
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  set(_peregrine_arch aarch64)
else()
  set(_peregrine_arch x86_64)
endif()
set(PEREGRINE_GTK_DATADIR ${CMAKE_INSTALL_DATADIR}/peregrine)
file(RELATIVE_PATH _peregrine_data_from_bin
  /${CMAKE_INSTALL_BINDIR} /${PEREGRINE_GTK_DATADIR})
file(RELATIVE_PATH _peregrine_lib_from_bin
  /${CMAKE_INSTALL_BINDIR} /${CMAKE_INSTALL_LIBDIR}/peregrine)
file(RELATIVE_PATH _peregrine_packages_from_build
  ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_BINARY_DIR}/packages)
file(RELATIVE_PATH _peregrine_bridge_from_build
  ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_BINARY_DIR}/port/sdk/python/libperegrine_python.so)
# The app data as installed under share/peregrine, as links into the source tree, so a
# build-tree binary finds its datum tables, style sheets and base map too.
set(PEREGRINE_APP_DATA ${CMAKE_BINARY_DIR}/app-data)
file(MAKE_DIRECTORY ${PEREGRINE_APP_DATA}/basemap ${PEREGRINE_APP_DATA}/pack-builder)
file(CREATE_LINK ${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib ${PEREGRINE_APP_DATA}/geotrans SYMBOLIC)
file(CREATE_LINK ${CMAKE_SOURCE_DIR}/port/Osm/styles ${PEREGRINE_APP_DATA}/osm-styles SYMBOLIC)
# What an OpenStreetMap tile build gives tilemaker.
set(PEREGRINE_TILE_FILES ${CMAKE_SOURCE_DIR}/port/Osm/config-peregrine.json
  ${CMAKE_SOURCE_DIR}/port/Osm/process-peregrine.lua)
foreach(_file ${PEREGRINE_TILE_FILES})
  get_filename_component(_name ${_file} NAME)
  file(CREATE_LINK ${_file} ${PEREGRINE_APP_DATA}/pack-builder/${_name} SYMBOLIC)
endforeach()
set(PEREGRINE_BASEMAP ${CMAKE_SOURCE_DIR}/testdata/tiros3)
if(EXISTS ${PEREGRINE_BASEMAP})
  file(CREATE_LINK ${PEREGRINE_BASEMAP} ${PEREGRINE_APP_DATA}/basemap/tiros3 SYMBOLIC)
endif()
file(RELATIVE_PATH _peregrine_data_from_build ${CMAKE_CURRENT_BINARY_DIR} ${PEREGRINE_APP_DATA})
set_source_files_properties(app_paths.cpp PROPERTIES COMPILE_DEFINITIONS
  "PEREGRINE_DATA_FROM_BIN=\"${_peregrine_data_from_bin}\";PEREGRINE_DATA_FROM_BUILD=\"${_peregrine_data_from_build}\";PEREGRINE_PACKAGES_FROM_BUILD=\"${_peregrine_packages_from_build}\";PEREGRINE_BRIDGE_FROM_BUILD=\"${_peregrine_bridge_from_build}\"")
set_target_properties(peregrine-gtk PROPERTIES
  INSTALL_RPATH "$ORIGIN/${_peregrine_lib_from_bin}")

install(TARGETS peregrine-gtk RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  COMPONENT peregrine)
install(TARGETS peregrine_core LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/peregrine
  COMPONENT peregrine NAMELINK_SKIP)
# Each shipped package that was built: its files as staged, then the plugin
# library as a target, which `--strip` and CPack strip.
foreach(_package "peregrine.osm|osmoverlay|osm_overlay_package"
                 "peregrine.ais|aistraffic|ais_overlay_package"
                 "peregrine.web|webfeatures|web_features_package")
  string(REPLACE "|" ";" _package "${_package}")
  list(GET _package 0 _id)
  list(GET _package 1 _library)
  list(GET _package 2 _staged)
  if(TARGET ${_library})
    add_dependencies(peregrine-gtk ${_staged})
    install(DIRECTORY ${CMAKE_BINARY_DIR}/packages/${_id}
      DESTINATION ${PEREGRINE_GTK_DATADIR}/packages COMPONENT peregrine
      PATTERN "*.so" EXCLUDE)
    install(TARGETS ${_library} LIBRARY COMPONENT peregrine
      DESTINATION ${PEREGRINE_GTK_DATADIR}/packages/${_id}/lib/linux-${_peregrine_arch})
  endif()
endforeach()
install(FILES data/org.peregrine.Peregrine.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications COMPONENT peregrine)
install(FILES data/org.peregrine.Peregrine.svg
  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps COMPONENT peregrine)
install(FILES data/org.peregrine.Peregrine.metainfo.xml
  DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo COMPONENT peregrine)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib/
  DESTINATION ${PEREGRINE_GTK_DATADIR}/geotrans COMPONENT peregrine)
install(DIRECTORY ${CMAKE_SOURCE_DIR}/port/Osm/styles/
  DESTINATION ${PEREGRINE_GTK_DATADIR}/osm-styles COMPONENT peregrine)
install(FILES ${PEREGRINE_TILE_FILES}
  DESTINATION ${PEREGRINE_GTK_DATADIR}/pack-builder COMPONENT peregrine)
# The base map of the catalog the first launch makes: the whole-world levels alone.
foreach(_level 16km 8km)
  if(EXISTS ${PEREGRINE_BASEMAP}/topobath/${_level})
    install(DIRECTORY ${PEREGRINE_BASEMAP}/topobath/${_level}
      DESTINATION ${PEREGRINE_GTK_DATADIR}/basemap/tiros3/topobath COMPONENT peregrine)
  endif()
endforeach()
install(FILES ${CMAKE_SOURCE_DIR}/COPYING ${CMAKE_SOURCE_DIR}/COPYING.LESSER
  ${CMAKE_SOURCE_DIR}/NOTICE.md
  DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/peregrine COMPONENT peregrine)

# The menu, action, shortcut, key and frame-placement tests run without a display. The
# window tests and the --shot tests need an X server, so they run under xvfb-run when that
# is present: the dialogs and feature-layer windows, the window with an empty catalog, and
# with a catalog built from testdata/.
if(FVW_BUILD_TESTS)
  add_executable(peregrine_gtk_test test/main_menu_test.cpp main_menu.cpp map_canvas.cpp)
  target_include_directories(peregrine_gtk_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(peregrine_gtk_test PRIVATE peregrine_core PkgConfig::GTKMM4 GTest::gtest_main)
  gtest_discover_tests(peregrine_gtk_test
    PROPERTIES ENVIRONMENT "FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata")

  add_executable(peregrine-gtk-build-catalog test/build_catalog.cpp)
  target_link_libraries(peregrine-gtk-build-catalog PRIVATE fv_deskkit fv_enc fv_osm)

  find_program(XVFB_RUN xvfb-run)
  if(XVFB_RUN)
    # The dialog tests show windows, so the whole binary runs under its own Xvfb.
    add_executable(peregrine_gtk_dialogs_test test/dialogs_test.cpp test/feature_windows_test.cpp
      test/packages_test.cpp test/web_layers_test.cpp test/ownship_test.cpp test/osm_tiles_test.cpp
      test/map_info_test.cpp ${PEREGRINE_GTK_WINDOWS})
    target_include_directories(peregrine_gtk_dialogs_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(peregrine_gtk_dialogs_test PRIVATE
      FV_FEATURE_RIVERS="${CMAKE_SOURCE_DIR}/port/fvkit/test/data/charleston-rivers.geojson"
      FV_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
      FV_RANGERINGS_PGPKG="${CMAKE_BINARY_DIR}/port/sdk/examples/rangerings-c/com.example.rangerings.pgpkg"
      FV_ANALYSIS_PGPKG="${CMAKE_BINARY_DIR}/port/sdk/examples/analysis-py/com.example.analysis.pgpkg")
    target_link_libraries(peregrine_gtk_dialogs_test PRIVATE
      peregrine_core PkgConfig::GTKMM4 GTest::gtest_main)
    add_dependencies(peregrine_gtk_dialogs_test osm_overlay_package coverage_overlay_package rangerings_pgpkg analysis_pgpkg)
    if(TARGET peregrine_python)
      add_dependencies(peregrine_gtk_dialogs_test peregrine_python)
    endif()
    add_test(NAME peregrine_gtk.dialogs
      COMMAND ${XVFB_RUN} -a $<TARGET_FILE:peregrine_gtk_dialogs_test>)
    set_property(TEST peregrine_gtk.dialogs APPEND PROPERTY
      ENVIRONMENT "FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata")
    set_property(TEST peregrine_gtk.dialogs APPEND PROPERTY
      ENVIRONMENT "MSPCCS_DATA=${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib")
    # Under a Wayland session GTK would open on the desktop rather than on Xvfb.
    set_property(TEST peregrine_gtk.dialogs APPEND PROPERTY ENVIRONMENT "GDK_BACKEND=x11")

    add_test(NAME peregrine_gtk.shot_empty_catalog
      COMMAND ${CMAKE_COMMAND}
        -DAPP=$<TARGET_FILE:peregrine-gtk>
        -DXVFB_RUN=${XVFB_RUN}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/shot_test
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test/shot_test.cmake)
    add_test(NAME peregrine_gtk.first_launch
      COMMAND ${CMAKE_COMMAND}
        -DAPP=$<TARGET_FILE:peregrine-gtk>
        -DBASEMAP=${PEREGRINE_BASEMAP}
        -DXVFB_RUN=${XVFB_RUN}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/first_launch
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test/first_launch_test.cmake)
    set_tests_properties(peregrine_gtk.first_launch PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED:")
    add_test(NAME peregrine_gtk.shot_testdata
      COMMAND ${CMAKE_COMMAND}
        -DAPP=$<TARGET_FILE:peregrine-gtk>
        -DBUILD_CATALOG=$<TARGET_FILE:peregrine-gtk-build-catalog>
        -DDATA=${CMAKE_SOURCE_DIR}/testdata
        -DGEOTRANS=${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib
        -DXVFB_RUN=${XVFB_RUN}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/shot_testdata
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test/shot_testdata.cmake)
    set_tests_properties(peregrine_gtk.shot_testdata PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED:")

    # The same picture from an installed copy with MSPCCS_DATA unset: the app has to
    # find the datum tables the install put beside it.
    add_test(NAME peregrine_gtk.installed_shot
      COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DBUILD_CATALOG=$<TARGET_FILE:peregrine-gtk-build-catalog>
        -DDATA=${CMAKE_SOURCE_DIR}/testdata
        -DXVFB_RUN=${XVFB_RUN}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/installed_shot
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test/installed_shot_test.cmake)
    set_tests_properties(peregrine_gtk.installed_shot PROPERTIES SKIP_REGULAR_EXPRESSION "SKIPPED:")
  endif()
endif()
