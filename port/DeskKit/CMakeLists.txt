# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# DeskKit (fv::desk) — the desktop application model: commands, the menu
# model, map groups, overlay manifests, the options model, workspaces, user
# settings, the Desk that composes them and FakeDesk, the headless driver.
# port/desktop-plan.md §2b, §3a.

# map-groups.json is compiled in as the built-in table.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/map-groups.json FV_DESK_MAP_GROUPS_JSON)
set(FV_DESK_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(WRITE ${FV_DESK_GEN_DIR}/fv_desk_map_groups_builtin.inc.tmp
  "constexpr char kBuiltinMapGroupsJson[] = R\"fvjson(${FV_DESK_MAP_GROUPS_JSON})fvjson\";\n")
configure_file(${FV_DESK_GEN_DIR}/fv_desk_map_groups_builtin.inc.tmp
  ${FV_DESK_GEN_DIR}/fv_desk_map_groups_builtin.inc COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/map-groups.json)

add_library(fv_deskkit STATIC
  fv_desk_base_map.cpp
  fv_desk_catalog_build.cpp
  fv_desk_osm_tiles.cpp
  fv_desk_commands.cpp
  fv_desk_desk.cpp
  fv_desk_layers.cpp
  fv_desk_sources.cpp
  fv_desk_style_rules.cpp
  fv_desk_rule_style.cpp
  fv_desk_rules.cpp
  fv_desk_feature_form.cpp
  fv_desk_layer_fields.cpp
  fv_desk_layer_properties.cpp
  fv_desk_query.cpp
  fv_desk_route_key.cpp
  fv_desk_layer_style.cpp
  fv_desk_attribute_table.cpp
  fv_desk_fake.cpp
  fv_desk_feature_editor.cpp
  fv_desk_host.cpp
  fv_desk_launch.cpp
  fv_desk_library_plugin.cpp
  fv_desk_map_groups.cpp
  fv_desk_map_info.cpp
  fv_desk_map_options.cpp
  fv_desk_menu_model.cpp
  fv_desk_format.cpp
  fv_desk_feeds.cpp
  fv_desk_moving_map.cpp
  fv_desk_moving_map_editor.cpp
  fv_desk_ownship.cpp
  fv_desk_native_plugin.cpp
  fv_desk_options.cpp
  fv_desk_overlay_manifest.cpp
  fv_desk_packages.cpp
  fv_desk_point_editor.cpp
  fv_desk_python_plugin.cpp
  fv_desk_profile.cpp
  fv_desk_search.cpp
  fv_desk_tools.cpp
  fv_desk_enc_import.cpp
  fv_desk_pack_builder.cpp
  fv_desk_pack_session.cpp
  fv_desk_user_settings.cpp
  fv_desk_web_layers.cpp
  fv_desk_vector_map.cpp
  fv_desk_workspace.cpp
)
# The C plugin API (fv_plugin.h) is the SDK's own header, shared with plugins.
target_include_directories(fv_deskkit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/port/sdk/include
  PRIVATE ${FV_DESK_GEN_DIR} ${FVW_SDK_GEN_DIR})
target_link_libraries(fv_deskkit PUBLIC fv_viewkit fv_fvkit fv_routekit fv_pack
  PRIVATE fv_vpf fv_geosym fv_enc fv_osm fv_json fv_png fv_geo_tool ${CMAKE_DL_LIBS})
target_compile_features(fv_deskkit PUBLIC cxx_std_17)
# NOAA tides in the pack builder; without libcurl the dialog reports no transport.
if(TARGET fv_pack_curl)
  target_link_libraries(fv_deskkit PRIVATE fv_pack_curl)
endif()

if(FVW_BUILD_TESTS)
  add_executable(fv_deskkit_test
    test/catalog_build_test.cpp
    test/commands_test.cpp
    test/desk_test.cpp
    test/layers_test.cpp
    test/sources_test.cpp
    test/style_rules_test.cpp
    test/rule_style_test.cpp
    test/feature_form_test.cpp
    test/feature_editor_test.cpp
    test/layer_style_test.cpp
    test/layer_fields_test.cpp
    test/export_selection_test.cpp
    test/layer_properties_test.cpp
    test/map_info_test.cpp
    test/map_menu_test.cpp
    test/query_test.cpp
    test/recent_overlays_test.cpp
    test/route_key_model_test.cpp
    test/host_test.cpp
    test/host_packages_test.cpp
    test/enc_import_test.cpp
    test/pack_builder_test.cpp
    test/pack_catalog_sources_test.cpp
    test/host_pack_builder_test.cpp
    test/pack_session_test.cpp
    test/launch_test.cpp
    test/library_plugin_test.cpp
    test/map_groups_test.cpp
    test/map_options_test.cpp
    test/menu_model_test.cpp
    test/feeds_test.cpp
    test/moving_map_editor_test.cpp
    test/moving_map_test.cpp
    test/moving_map_trail_test.cpp
    test/osm_tiles_test.cpp
    test/ownship_test.cpp
    test/options_test.cpp
    test/overlay_host_test.cpp
    test/overlay_manifest_test.cpp
    test/packages_test.cpp
    test/profile_test.cpp
    test/search_test.cpp
    test/user_settings_test.cpp
    test/vector_map_test.cpp
    test/web_layers_test.cpp
    test/workspace_test.cpp
  )
  target_link_libraries(fv_deskkit_test PRIVATE fv_deskkit fv_routekit fv_enc fv_osm fv_json fv_libtiff GTest::gtest_main)
  # dem_fixture.h: the libtiff DEM writer shared with the fvkit tests;
  # zip_test_writer.h: builds the .pgpkg archives in packages_test.
  target_include_directories(fv_deskkit_test PRIVATE ${CMAKE_SOURCE_DIR}/port/fvkit/test
    ${CMAKE_SOURCE_DIR}/port/Enc/test ${CMAKE_SOURCE_DIR}/port/PackBuilder/test)
  target_compile_definitions(fv_deskkit_test PRIVATE
    FV_FEATURE_RIVERS="${CMAKE_SOURCE_DIR}/port/fvkit/test/data/charleston-rivers.geojson"
    FV_MAP_GROUPS_JSON="${CMAKE_CURRENT_SOURCE_DIR}/map-groups.json"
    FV_OSM_STYLE_JSON="${CMAKE_SOURCE_DIR}/port/Osm/styles/osm-bike-style.json"
    FV_ROUTE_RULES_FILE="${CMAKE_SOURCE_DIR}/port/Routing/rules/bike-weights-city.json"
    FV_ROUTE_BEACH_RULES_FILE="${CMAKE_SOURCE_DIR}/port/Routing/rules/bike-weights-beach.json"
    FV_NOAA_FIXTURES="${CMAKE_SOURCE_DIR}/port/PackBuilder/test/noaa"
    ${FV_PACK_REPO_DEFAULTS})
  # A plugin built for API 1, which the loader must refuse.
  add_library(fv_test_api1_plugin SHARED test/plugins/api1_plugin.c)
  target_include_directories(fv_test_api1_plugin PRIVATE ${CMAKE_SOURCE_DIR}/port/sdk/include)
  set_target_properties(fv_test_api1_plugin PROPERTIES C_VISIBILITY_PRESET hidden)
  # A plugin that calls the host services and every optional overlay function.
  add_library(fv_test_host_plugin SHARED test/plugins/host_plugin.cpp)
  target_include_directories(fv_test_host_plugin PRIVATE ${CMAKE_SOURCE_DIR}/port/sdk/include)
  target_compile_features(fv_test_host_plugin PRIVATE cxx_std_17)
  set_target_properties(fv_test_host_plugin PROPERTIES CXX_VISIBILITY_PRESET hidden)
  find_package(Threads REQUIRED)
  target_link_libraries(fv_test_host_plugin PRIVATE Threads::Threads)
  add_dependencies(fv_deskkit_test fv_test_api1_plugin fv_test_host_plugin rangerings_pgpkg)
  target_compile_definitions(fv_deskkit_test PRIVATE
    FV_RANGERINGS_PGPKG="${CMAKE_BINARY_DIR}/port/sdk/examples/rangerings-c/com.example.rangerings.pgpkg"
    FV_API1_PLUGIN="$<TARGET_FILE:fv_test_api1_plugin>"
    FV_HOST_PLUGIN="$<TARGET_FILE:fv_test_host_plugin>")
  gtest_discover_tests(fv_deskkit_test
    PROPERTIES
    ENVIRONMENT "FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata"
    # GeoTrans data, for MGRS in the Find dialog's location parser.
    ENVIRONMENT_MODIFICATION "MSPCCS_DATA=set:${CMAKE_SOURCE_DIR}/fvw_core/PdfLib/sdk/lib")
endif()
