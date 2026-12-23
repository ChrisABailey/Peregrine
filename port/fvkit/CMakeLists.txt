# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# FvKit — the new cross-platform API layers (L0 primitives, L1 format
# adapters, ...) over the ported readers. Interface contracts:
# port/fvkit-contracts.md. Headers live in port/include/fvkit/.

# GeoTIFF pixel adapter: its TU includes ImageLib's geotiff.h, which still
# uses std::auto_ptr, so this one library is pinned to C++14 (same reason as
# fv_imagelib_geotiff). Everything it exposes through fvkit headers is
# C++14/17-agnostic. Fold back into fv_fvkit after an auto_ptr->unique_ptr
# sweep of ImageLib.
# All C++17 as of the 2026-07-15 auto_ptr sweep — the decoder-including source
# adapters no longer need a separate C++14 sub-library (folded back in here).
# System SQLite (macOS ships it with R-tree enabled) for the L2 catalog.
find_package(SQLite3 REQUIRED)
# CMake 4.4 renamed FindSQLite3's imported target to SQLite3::SQLite3 and
# deprecated SQLite::SQLite3; CMake 4.2 and older define only the old name.
# Ask for whichever this CMake actually provides.
if(TARGET SQLite3::SQLite3)
  set(FV_SQLITE3 SQLite3::SQLite3)
else()
  set(FV_SQLITE3 SQLite::SQLite3)
endif()

add_library(fv_fvkit STATIC
  formats/dted.cpp
  formats/dted_shaded_source.cpp
  formats/lidar_shaded_source.cpp
  formats/elevation_stack.cpp
  formats/geotiff_dem.cpp
  formats/geotiff_enum.cpp
  formats/geotiff_source.cpp
  formats/cadrg_enum.cpp
  formats/cadrg_source.cpp
  formats/tiros_enum.cpp
  formats/tiros_source.cpp
  formats/vpf_enum.cpp
  formats/registry.cpp
  catalog/catalog.cpp
  hash/xxhash64.cpp
  canvas/cpu_canvas.cpp
  canvas/geo_draw.cpp
  canvas/label_placer.cpp
  canvas/path_shaping.cpp
  analysis/measure.cpp
  analysis/path.cpp
  analysis/profile.cpp
  analysis/viewshed.cpp
  geo/contour.cpp
  geo/elevation_tiling.cpp
  geo/terrain_contour.cpp
  proj/map_projection.cpp
  settings.cpp
  scale_table.cpp
  engine/map_engine.cpp
  engine/raster_warp.cpp
  nav/position.cpp
  nav/heading.cpp
  nav/scripted_source.cpp
  nav/camera.cpp
  nav/camera_slew.cpp
  nav/road_snap.cpp
  nav/line_transport.cpp
  nav/nmea.cpp
  nav/nmea_receiver.cpp
  nav/track_replay.cpp
  nav/gpx.cpp
  nav/gpx_recorder.cpp
  nav/trip.cpp
  nav/maneuver.cpp
  nav/guidance.cpp
  nav/course_deviation.cpp
  nav/tide.cpp
  nav/sun.cpp
  nav/wind.cpp
  nav/beach.cpp
  ais/decoder.cpp
  ais/vessel_table.cpp
  ais/presentation.cpp
  ais/openwaters.cpp
  overlay/ais_overlay.cpp
  overlay/manager.cpp
  draw_interrupt.cpp
  formats/scan_interrupt.cpp
  overlay/contour_overlay.cpp
  overlay/grid_overlay.cpp
  overlay/grid_spacing.cpp
  overlay/point_edit.cpp
  overlay/point_overlay.cpp
  overlay/scale_bar.cpp
  overlay/ta_mask_overlay.cpp
  overlay/vector_map_overlay.cpp
  overlay/moving_map_overlay.cpp
  app/type_registry.cpp
  app/properties.cpp
  app/session.cpp
  app/editor.cpp
  app/undo.cpp
  app/manager_host.cpp
  app/pick.cpp
  app/search.cpp
  app/vector_hit_test.cpp
  app/source_spec.cpp
  store/tile_pack.cpp
  vector/mariner.cpp
  vector/renderer.cpp
  vector/symbol_draw.cpp
  vector/text_draw.cpp
  symbol/library_composite.cpp
  symbol/builtin.cpp
  symbol/png_library.cpp
  symbol/builtin_icons.cpp
  vector/pick.cpp
  vector/feature_rows.cpp
  vector/rules.cpp
  vector/families.cpp
  vector/scene.cpp
  vector/lookup_engine.cpp
  feature/geometry.cpp
  feature/schema.cpp
  feature/schema_change.cpp
  feature/memory_layer.cpp
  feature/geojson.cpp
  feature/geopackage.cpp
  feature/style.cpp
  feature/style_json.cpp
  feature/templates.cpp
  style/expression.cpp
  style/maplibre_style.cpp
  style/legend.cpp
  feature/value_text.cpp
  feature/points_layer.cpp
  feature/vector_source.cpp
  feature/feature_filter.cpp
  feature/web/tiles.cpp
  feature/web/remote_layer.cpp
  feature/web/ogc_api.cpp
  feature/web/esri.cpp
  feature/web/esri_style.cpp
  feature/web/web_source.cpp
  feature/feature_source.cpp
  overlay/feature_edit.cpp
  overlay/feature_overlay.cpp
)
target_include_directories(fv_fvkit PUBLIC ${CMAKE_SOURCE_DIR}/port/include)
# stb_truetype (vendored single header, public domain) for CpuCanvas text
target_include_directories(fv_fvkit PRIVATE ${CMAKE_SOURCE_DIR}/port/vendor)
# nlohmann/json (header-only) for vector/families.cpp. PRIVATE: no fvkit
# header exposes a json type, so this dependency stops at the .cpp.
target_link_libraries(fv_fvkit PRIVATE fv_json)
# expat (header-only from fvkit's point of view: PRIVATE, no fvkit header
# names an XML type) for nav/gpx.cpp. A GPX file comes off the open internet,
# so it is parsed by the modern vendored expat and never by hand — same rule
# as §2e's gate on network-facing input.
target_link_libraries(fv_fvkit PRIVATE expat)
# libtiff 4 for formats/geotiff_dem.cpp; no fvkit header names a TIFF type.
target_link_libraries(fv_fvkit PRIVATE fv_libtiff)
target_link_libraries(fv_fvkit
  PUBLIC fv_dted fv_dted_shaded fv_imagelib_geotiff fv_geotiff_frame
         fv_cadrg fv_cadrg_frame
         fv_imagelib_jpeg_wrapper fv_tiros_frame fv_vpf fv_map_scale_util
         fv_map_series_string_converter
         fv_png fv_geo_tool ${FV_SQLITE3})
target_compile_features(fv_fvkit PUBLIC cxx_std_17)

# The CLI tools are HOST tools: they make the data a phone reads (fvrender
# proves a cut, fvpack builds a pyramid), so an iOS cross-build skips them.
if(NOT FVW_IOS)
  # fvrender — headless map renderer CLI (the L3b milestone demo)
  add_executable(fvrender tools/fvrender.cpp)
  target_link_libraries(fvrender PRIVATE fv_fvkit fv_png fv_geo_tool)
  # fvpack — offline GeoPackage tile-pyramid builder (L5 milestone)
  add_executable(fvpack tools/fvpack.cpp)
  target_link_libraries(fvpack PRIVATE fv_fvkit)
endif()

if(FVW_BUILD_TESTS)
  add_executable(fv_fvkit_test
    test/geo_test.cpp
    test/feature_geometry_test.cpp
    test/feature_geojson_test.cpp
    test/feature_geopackage_test.cpp
    test/feature_remote_layer_test.cpp
    test/feature_ogc_api_test.cpp
    test/feature_esri_test.cpp
    test/feature_esri_style_test.cpp
    test/feature_web_source_test.cpp
    test/feature_overlay_test.cpp
    test/feature_edit_test.cpp
    test/feature_geometry_edit_test.cpp
    test/feature_style_test.cpp
    test/feature_schema_change_test.cpp
    test/style_expression_test.cpp
    test/style_legend_test.cpp
    test/geo_contour_test.cpp
    test/terrain_contour_test.cpp
    test/geo_draw_test.cpp
    test/dted_adapter_test.cpp
    test/dted_shaded_adapter_test.cpp
    test/geotiff_adapter_test.cpp
    test/geotiff_dem_test.cpp
    test/frame_metadata_test.cpp
    test/cadrg_adapter_test.cpp
    test/tiros_adapter_test.cpp
    test/catalog_test.cpp
    test/xxhash64_test.cpp
    test/canvas_test.cpp
    test/proj_engine_test.cpp
    test/proj_identity_test.cpp
    test/proj_mercator_test.cpp
    test/proj_lambert_test.cpp
    test/proj_azimuthal_test.cpp
    test/proj_linearity_test.cpp
    test/engine_world_test.cpp
    test/raster_warp_test.cpp
    test/overlay_test.cpp
    test/overlay_toolkit_test.cpp
    test/path_shaping_test.cpp
    test/grid_overlay_test.cpp
    test/contour_overlay_test.cpp
    test/ta_mask_overlay_test.cpp
    test/scale_bar_test.cpp
    test/elevation_tiling_test.cpp
    analysis/test/analysis_measure_test.cpp
    analysis/test/analysis_path_test.cpp
    analysis/test/analysis_profile_test.cpp
    analysis/test/analysis_viewshed_test.cpp
    nav/test/nav_position_test.cpp
    nav/test/nav_heading_test.cpp
    nav/test/nav_scripted_source_test.cpp
    nav/test/nav_camera_test.cpp
    nav/test/nav_camera_slew_test.cpp
    nav/test/nav_road_snap_test.cpp
    nav/test/nav_line_transport_test.cpp
    nav/test/nav_nmea_receiver_test.cpp
    nav/test/nav_track_replay_test.cpp
    nav/test/nav_nmea_test.cpp
    nav/test/nav_gpx_test.cpp
    nav/test/nav_gpx_writer_test.cpp
    nav/test/nav_trip_test.cpp
    nav/test/nav_maneuver_test.cpp
    nav/test/nav_guidance_test.cpp
    nav/test/nav_course_deviation_test.cpp
    nav/test/nav_tide_test.cpp
    nav/test/nav_sun_test.cpp
    nav/test/nav_wind_test.cpp
    nav/test/nav_beach_test.cpp
    ais/test/ais_decoder_test.cpp
    ais/test/ais_vessel_table_test.cpp
    ais/test/ais_overlay_test.cpp
    ais/test/ais_openwaters_test.cpp
    app/test/app_type_registry_test.cpp
    app/test/app_stack_test.cpp
    app/test/app_session_test.cpp
    app/test/app_editor_test.cpp
    app/test/app_pick_test.cpp
    app/test/app_search_test.cpp
    test/manager_host_test.cpp
    test/point_edit_test.cpp
    test/point_overlay_test.cpp
    test/vector_map_overlay_test.cpp
    test/feature_rows_test.cpp
    test/moving_map_overlay_test.cpp
    test/tile_pack_test.cpp
    test/vpf_adapter_test.cpp
    test/vector_renderer_test.cpp
    symbol/test/symbol_library_test.cpp
    test/vector_pick_test.cpp
    test/vector_rules_test.cpp
    test/vector_families_test.cpp
    test/vector_lookup_engine_test.cpp
    test/vector_scene_test.cpp
    test/mariner_test.cpp
    test/settings_test.cpp
  )
  # fv_png: golden-PNG side channel in canvas_test (ported libpng)
  target_link_libraries(fv_fvkit_test PRIVATE fv_fvkit fv_png fv_json fv_libtiff GTest::gtest_main)
  # The shipped data-family starter files, read at RUN time by the test that
  # checks they parse. Same pattern as FV_ROUTE_RULES_FILE in port/Routing.
  target_compile_definitions(fv_fvkit_test PRIVATE
    FV_FEATURE_RIVERS="${CMAKE_CURRENT_SOURCE_DIR}/test/data/charleston-rivers.geojson"
    FV_WEB_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/test/data/web"
    FV_FEATURE_SAMPLE_GPKG="${CMAKE_BINARY_DIR}/feature-samples.gpkg"
    FV_FAMILIES_DNC="${CMAKE_SOURCE_DIR}/port/families/dnc-families.json"
    FV_FAMILIES_ENC="${CMAKE_SOURCE_DIR}/port/families/enc-families.json"
    FV_FAMILIES_OSM="${CMAKE_SOURCE_DIR}/port/families/osm-families.json"
    FV_TIDE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/nav/test/data/charleston-2026-03.json"
    FV_WIND_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/nav/test/data/nws-chs-82-68-2026-09-26.json"
    FV_AIS_SAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/ais/test/data/charleston-synthetic.nmea")
  # MSPCCS_DATA: GEOTRANS data for the GeoTIFF datum shift. Each variable is
  # its own single-valued property: CMake 3.28-3.30 split an escaped '\;'
  # list into separate arguments, which dropped every entry after the first.
  gtest_discover_tests(fv_fvkit_test
    PROPERTIES
    ENVIRONMENT "FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata"
    ENVIRONMENT_MODIFICATION "MSPCCS_DATA=set:${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib")
endif()
