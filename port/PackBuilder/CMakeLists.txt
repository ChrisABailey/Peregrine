# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# Pippin data packs: build one from an area and source files, check one,
# zip one (port/pack-builder-plan.md). Headless; the Peregrine tool and
# Pippin's importer both link it.

add_library(fv_pack STATIC
  fv_pack_build.cpp
  fv_pack_files.cpp
  fv_pack_graph.cpp
  fv_pack_ini_schema.cpp
  fv_pack_job.cpp
  fv_pack_layers.cpp
  fv_pack_manifest.cpp
  fv_pack_mbtiles_cut.cpp
  fv_pack_points.cpp
  fv_pack_process.cpp
  fv_pack_sha256.cpp
  fv_pack_sources.cpp
  fv_pack_tides.cpp
  fv_pack_tilemaker.cpp
)
target_include_directories(fv_pack PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# fv_osm: tile provenance for sources taken from the catalog; it does not link fv_pack.
target_link_libraries(fv_pack PUBLIC fv_compat fv_fvkit fv_routing PRIVATE fv_json fv_zlib fv_osm)
target_compile_features(fv_pack PUBLIC cxx_std_17)

set(FV_PIPPIN_DIR "${CMAKE_SOURCE_DIR}/port/apps/Pippin")
# The label font and its licence. The staged copies are git-ignored, so a clone takes the
# system's, under the names a pack uses.
set(FV_PACK_FONT_DIR "${FV_PIPPIN_DIR}/fonts")
if(NOT EXISTS "${FV_PACK_FONT_DIR}/DejaVuSans.ttf" OR NOT EXISTS "${FV_PACK_FONT_DIR}/LICENSE_DEJAVU")
  find_file(FV_SYSTEM_DEJAVU_FONT DejaVuSans.ttf
    PATHS /usr/share/fonts/truetype/dejavu /usr/share/fonts/dejavu-sans-fonts
      /usr/share/fonts/TTF /usr/share/fonts/dejavu
    NO_DEFAULT_PATH)
  find_file(FV_SYSTEM_DEJAVU_LICENCE NAMES copyright LICENSE
    PATHS /usr/share/doc/fonts-dejavu-core /usr/share/licenses/dejavu-sans-fonts
      /usr/share/licenses/ttf-dejavu
    NO_DEFAULT_PATH)
  if(FV_SYSTEM_DEJAVU_FONT AND FV_SYSTEM_DEJAVU_LICENCE)
    set(FV_PACK_FONT_DIR "${CMAKE_CURRENT_BINARY_DIR}/fonts")
    configure_file("${FV_SYSTEM_DEJAVU_FONT}" "${FV_PACK_FONT_DIR}/DejaVuSans.ttf" COPYONLY)
    configure_file("${FV_SYSTEM_DEJAVU_LICENCE}" "${FV_PACK_FONT_DIR}/LICENSE_DEJAVU" COPYONLY)
  else()
    message(STATUS "PackBuilder: no DejaVu Sans font; the pack build tests will fail")
  endif()
endif()
# Pippin's tests build packs with the same font.
set(FV_PACK_FONT_DIR "${FV_PACK_FONT_DIR}" PARENT_SCOPE)
set(FV_PACK_REPO_DEFAULTS
  FV_PIPPIN_INI_TEMPLATE="${FV_PIPPIN_DIR}/pippin.ini"
  FV_PIPPIN_INI_SCHEMA="${FV_PIPPIN_DIR}/pippin-ini.schema.json"
  FV_ROUTE_RULES_FILE="${CMAKE_SOURCE_DIR}/port/Routing/rules/bike-weights-city.json"
  FV_PACK_STYLE_LIGHT="${CMAKE_SOURCE_DIR}/port/Osm/styles/osm-bike-style.json"
  FV_PACK_STYLE_DARK="${CMAKE_SOURCE_DIR}/port/Osm/styles/osm-bike-style-dark.json"
  FV_PACK_FONT="${FV_PACK_FONT_DIR}/DejaVuSans.ttf"
  FV_PACK_FONT_LICENCE="${FV_PACK_FONT_DIR}/LICENSE_DEJAVU"
  FV_PACK_PALETTE_DIR="${CMAKE_SOURCE_DIR}/testdata/GeoSymbol/makiPng"
  FV_TILEMAKER_CONFIG="${CMAKE_SOURCE_DIR}/port/Osm/config-peregrine.json"
  FV_TILEMAKER_PROCESS="${CMAKE_SOURCE_DIR}/port/Osm/process-peregrine.lua")
# DeskKit's tests build packs with the same defaults.
set(FV_PACK_REPO_DEFAULTS ${FV_PACK_REPO_DEFAULTS} PARENT_SCOPE)

# NOAA tides over libcurl, where CMake finds it (as web-features does). Linking
# fv_pack_curl defines FV_PACK_HAVE_CURL; without it a NOAA job fails with
# "no network transport".
if(NOT FVW_IOS)
  find_package(CURL QUIET)
  if(CURL_FOUND)
    add_library(fv_pack_curl STATIC fv_pack_http_curl.cpp)
    target_link_libraries(fv_pack_curl PUBLIC fv_pack PRIVATE CURL::libcurl)
    target_compile_definitions(fv_pack_curl INTERFACE FV_PACK_HAVE_CURL=1)
  else()
    message(STATUS "PackBuilder: libcurl not found; NOAA tides need a transport")
  endif()
endif()

if(NOT FVW_IOS)
  add_executable(fvpackbuild tools/fvpackbuild.cpp)
  target_link_libraries(fvpackbuild PRIVATE fv_pack)
  if(TARGET fv_pack_curl)
    target_link_libraries(fvpackbuild PRIVATE fv_pack_curl)
  endif()
  target_compile_definitions(fvpackbuild PRIVATE ${FV_PACK_REPO_DEFAULTS})
endif()

if(FVW_BUILD_TESTS)
  add_executable(fv_pack_test
    test/pack_build_test.cpp
    test/pack_graph_test.cpp
    test/pack_ini_schema_test.cpp
    test/pack_job_test.cpp
    test/pack_layers_test.cpp
    test/pack_manifest_test.cpp
    test/pack_mbtiles_cut_test.cpp
    test/pack_points_test.cpp
    test/pack_sources_test.cpp
    test/pack_tides_test.cpp
    test/pack_tilemaker_test.cpp
  )
  # dem_fixture.h writes synthetic GeoTIFF DEMs through libtiff.
  target_include_directories(fv_pack_test PRIVATE ${CMAKE_SOURCE_DIR}/port/fvkit/test)
  target_link_libraries(fv_pack_test PRIVATE fv_pack fv_enc fv_json fv_libtiff fv_osm
    GTest::gtest_main)
  target_compile_definitions(fv_pack_test PRIVATE
    ${FV_PACK_REPO_DEFAULTS}
    FV_REPO_ROOT="${CMAKE_SOURCE_DIR}"
    FV_NOAA_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/test/noaa")
  include(GoogleTest)
  gtest_discover_tests(fv_pack_test)

  # Parity check (PB10): fvpackbuild vs stage_data.py, report only. The
  # comparator's own tests run everywhere; the report runs when the region
  # sources are in testdata/ and passes whenever both packs were made.
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    # fetch_tides.py over the recorded NOAA replies must still write the file
    # the C++ port is compared with.
    add_test(NAME pack_fetch_tides_fixture
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/fetch_tides_harness.py
              ${CMAKE_CURRENT_SOURCE_DIR}/test/noaa 8667062 2026
              ${CMAKE_CURRENT_BINARY_DIR}/fetch-tides-8667062-2026.json
              --expect ${CMAKE_CURRENT_SOURCE_DIR}/test/noaa/expected-8667062-2026.json)
    add_test(NAME pack_parity_compare
      COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/pack_parity_test.py)
    if(NOT FVW_IOS AND EXISTS "${CMAKE_SOURCE_DIR}/testdata/OSM/mbtiles/us-south.mbtiles"
       AND EXISTS "${CMAKE_SOURCE_DIR}/testdata/OSM/kiawah.fvroad"
       AND EXISTS "${CMAKE_SOURCE_DIR}/testdata/OSM/atlanta.fvroad")
      add_test(NAME pack_parity_report
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/port/tools/pack_parity.py
                --fvpackbuild $<TARGET_FILE:fvpackbuild>)
    endif()
  endif()
endif()
