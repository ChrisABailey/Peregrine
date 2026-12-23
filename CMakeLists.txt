cmake_minimum_required(VERSION 3.21)
project(Peregrine LANGUAGES C CXX)

# Peregrine: a cross-platform (macOS/Linux) port of FalconView, built as
# headless core libraries. Modules opt in one at a time as they are ported
# (see port/PORTING.md). The upstream Windows product build is separate and
# is never modified by this tree.

# DEFAULT BUILD TYPE. `cmake -B build` names no configuration, and a
# single-config generator with an empty CMAKE_BUILD_TYPE passes NO optimizer
# flag at all — so the default build would be -O0. That is not a small
# difference for a renderer: re-measuring the port's own profile at -O2 more
# than halves it (a DNC harbour frame 90 -> 49 ms, a retained pan 21 -> 3.4).
#
# RelWithDebInfo rather than Release: the port is debugged as often as it is
# profiled, and -O2 -g costs nothing but disk. Any explicit
# -DCMAKE_BUILD_TYPE=<name> wins (Debug for an unoptimized build), and
# multi-config generators (Visual Studio, Ninja Multi-Config) choose per
# build and are left alone.
get_property(_peregrine_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _peregrine_multi_config AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
  message(STATUS "peregrine: no CMAKE_BUILD_TYPE given, defaulting to RelWithDebInfo")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Every module is a static library, and pyfvw (a shared Python extension) links
# them. macOS code is always position-independent; on Linux/ELF that has to be
# asked for or the final link fails with R_X86_64_TPOFF32 / recompile with -fPIC.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(FVW_BUILD_TESTS "Build unit tests" ON)

# --- iOS cross-build ---------------------------------------------------------
#
# `FVW_IOS` is what every module asks. It is SET rather than asked for when the
# toolchain already says iOS, so an iOS build cannot be configured with the flag
# forgotten. It buys three things and no more:
#
#   * NOTHING WITH A HOST IN IT gets built — no test binaries (a device runs no
#     ctest, and gtest would come down as a fourth FetchContent), no CLI tools
#     (fvrender/fvpack/fvgraph are mac tools that MAKE the data a phone reads),
#     no pyfvw (there is no Python in the bundle).
#   * `pippin_core`, the umbrella static library the app links (see
#     port/apps/Pippin/CMakeLists.txt).
#   * static libraries throughout, which is already how this tree builds.
#
# The mac build sees none of it: every guard is `if(FVW_IOS)`, and with the
# option off this file is what it was.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(FVW_IOS ON CACHE BOOL "Cross-build the Pippin core for iOS" FORCE)
else()
  option(FVW_IOS "Cross-build the Pippin core for iOS" OFF)
endif()

if(FVW_IOS)
  # A cross-built test binary cannot be run by the machine that built it, so
  # there is nothing to gain by building one. The mac build is the test bed for
  # every line of C++ in the pack.
  set(FVW_BUILD_TESTS OFF CACHE BOOL "Build unit tests" FORCE)
  message(STATUS "peregrine: iOS cross-build — tests, CLI tools and pyfvw are off")
endif()

if(FVW_BUILD_TESTS)
  include(FetchContent)
  set(FVW_GTEST_VERSION "1.17.0" CACHE STRING "googletest release to build against")
  FetchContent_Declare(
    googletest
    URL https://github.com/google/googletest/archive/refs/tags/v${FVW_GTEST_VERSION}.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
  include(GoogleTest)
  enable_testing()
endif()

# Current upstream releases of the third-party libraries the port builds
# against (expat, zlib, ...). See port/third_party/CMakeLists.txt for the
# policy; the 2010-era forks under third_party/ and fvw_core/ImageLib stay
# untouched for the Windows product build.
add_subdirectory(port/third_party)

# Shared portability shim, and the application log every library writes to
# (fvkit/log.h; fv_compat.h's POSIX stubs log through it).
add_subdirectory(port/log)
add_library(fv_compat INTERFACE)
target_include_directories(fv_compat INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/port/include)
target_link_libraries(fv_compat INTERFACE fv_log)

# --- Ported modules, in porting order. Uncomment as each lands. ---
add_subdirectory(port/geoid)
add_subdirectory(port/geotrans)
add_subdirectory(port/geo3)
add_subdirectory(port/geo_tool)
add_subdirectory(port/MapScaleUtil)
add_subdirectory(port/MapSeriesStringConverter)
add_subdirectory(port/NetNMEA)
add_subdirectory(port/ImageLib)
add_subdirectory(port/DtedMapServer)
add_subdirectory(port/DtedShadedRenderer)
add_subdirectory(port/GeoTIFFMapServer)
add_subdirectory(port/CadrgDecoder)
add_subdirectory(port/ImageLibCore)
add_subdirectory(port/CadrgMapServer)
add_subdirectory(port/TirosMapServer)
add_subdirectory(port/VpfMapServer)
add_subdirectory(port/GeoSymServer)
add_subdirectory(port/Enc)
add_subdirectory(port/Osm)
add_subdirectory(port/Routing)
add_subdirectory(port/fvkit)
# RouteKit links BOTH fvkit and Routing, which is the one thing fvkit may not
# do — hence a module of its own, and hence after both of them.
add_subdirectory(port/RouteKit)
# Pippin data packs; the Peregrine tool and Pippin link it.
add_subdirectory(port/PackBuilder)
# The interactive map view shared by the desktop shells.
add_subdirectory(port/ViewKit)
# The native plugin build id (extensions plan §2b), which DeskKit compiles in.
include(port/cmake/PeregrineBuildId.cmake)
# The desktop application model over ViewKit and fv::app.
add_subdirectory(port/DeskKit)
# pyfvw embeds CPython; there is none on a phone.
if(NOT FVW_IOS)
  add_subdirectory(port/bindings/pyfvw)
  # libperegrine_core, the shared core the desktop apps and native plugins link.
  add_subdirectory(port/sdk)
  # The C plugin example; DeskKit's tests install the .pgpkg it packs.
  add_subdirectory(port/sdk/examples/rangerings-c)
  # The native C++ plugin example, against the shared core.
  add_subdirectory(port/sdk/examples/rangerings-cpp)
  # The Python package example; packed only, nothing compiled.
  add_subdirectory(port/sdk/examples/rangerings-py)
  # A larger Python package: Range & Bearing, terrain profile, viewshed.
  add_subdirectory(port/sdk/examples/analysis-py)
  # Packages shipped with Peregrine, staged under build/packages.
  add_subdirectory(port/packages/osm-overlay)
  add_subdirectory(port/packages/ais-overlay)
  add_subdirectory(port/packages/web-features)
  add_subdirectory(port/packages/coverage-overlay)
endif()

# Pippin, the iOS app. On iOS this builds the umbrella library the app links
# (`cmake --preset ios`); on the mac it builds one thing — the gtest over the
# pure-C++ half of PippinKit — and returns.
add_subdirectory(port/apps/Pippin)
# The Linux desktop app (GTK4), port/linux-plan.md.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS ${CMAKE_SOURCE_DIR}/port/apps/PeregrineGtk/CMakeLists.txt)
  add_subdirectory(port/apps/PeregrineGtk)
endif()

# --- Debian package of the Linux app -----------------------------------------
#
# `cpack --config build/CPackConfig.cmake` builds peregrine_<version>_<arch>.deb
# from the `peregrine` install component only; the install rules of the
# FetchContent dependencies (gtest, zlib, expat, ...) are left out. The version
# is PEREGRINE_VERSION, which CI sets from the release tag (v1.2.0 -> 1.2.0).
# Library dependencies are read from the binary by dpkg-shlibdeps.
if(TARGET peregrine-gtk)
  set(PEREGRINE_VERSION "0.0.0" CACHE STRING "Version written into the Linux package")
  set(CPACK_GENERATOR DEB)
  set(CPACK_PACKAGE_NAME peregrine)
  set(CPACK_PACKAGE_VERSION ${PEREGRINE_VERSION})
  set(CPACK_PACKAGE_VENDOR "Chris Bailey")
  set(CPACK_PACKAGE_CONTACT "Chris Bailey")
  set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Map viewer for raster and vector map data")
  set(CPACK_PACKAGE_DESCRIPTION
    "Peregrine is a cross-platform port of the FalconView mapping application. It reads GeoTIFF, DTED, CADRG, VPF/DNC, ENC and OpenStreetMap data from a local catalog and draws overlays, feature layers and routes over it.")
  set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/ChrisABailey/Peregrine")
  set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
  set(CPACK_STRIP_FILES ON)
  set(CPACK_COMPONENTS_ALL peregrine)
  set(CPACK_DEB_COMPONENT_INSTALL ON)
  set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_SECTION science)
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  # The shipped packages find the shared core in the running app, without an
  # rpath; dpkg-shlibdeps needs to be told where it is.
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS ${CMAKE_BINARY_DIR}/port/sdk)
  # The label font DeskKit looks for; the symbolic icons the toolbar names and the
  # SVG reader for them and for package icons.
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "fonts-dejavu-core")
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "adwaita-icon-theme, librsvg2-common")
  include(CPack)
endif()
