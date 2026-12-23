# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# coverage-overlay — the peregrine.coverage package: catalogued map coverage
# outlined on the map, listed by map type and scale in the layer manager.
# Python only; nothing is compiled. Staged in build/packages/peregrine.coverage.
set(COVERAGE_PACKAGE_ID peregrine.coverage)
set(COVERAGE_PACKAGE_DIR ${CMAKE_BINARY_DIR}/packages/${COVERAGE_PACKAGE_ID})
set(COVERAGE_PACKAGE_STAMP ${CMAKE_CURRENT_BINARY_DIR}/staged.stamp)
file(GLOB_RECURSE COVERAGE_PACKAGE_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/package/*)
list(FILTER COVERAGE_PACKAGE_FILES EXCLUDE REGEX "__pycache__")
add_custom_command(
  OUTPUT ${COVERAGE_PACKAGE_STAMP}
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${COVERAGE_PACKAGE_DIR}
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/package ${COVERAGE_PACKAGE_DIR}
  COMMAND ${CMAKE_COMMAND} -E remove_directory ${COVERAGE_PACKAGE_DIR}/python/pycoverage/__pycache__
  COMMAND ${CMAKE_COMMAND} -E touch ${COVERAGE_PACKAGE_STAMP}
  DEPENDS ${COVERAGE_PACKAGE_FILES}
  COMMENT "Staging ${COVERAGE_PACKAGE_ID}"
  VERBATIM)
add_custom_target(coverage_overlay_package ALL DEPENDS ${COVERAGE_PACKAGE_STAMP})

if(FVW_BUILD_TESTS AND TARGET pyfvw)
  add_test(NAME coverage_overlay_pytest
    COMMAND ${PYTHON_EXECUTABLE} -m pytest -q -p no:cacheprovider ${CMAKE_CURRENT_SOURCE_DIR}/test)
  set_tests_properties(coverage_overlay_pytest PROPERTIES ENVIRONMENT
    "PYTHONPATH=$<TARGET_FILE_DIR:pyfvw>:${CMAKE_CURRENT_SOURCE_DIR}/package/python;FVW_TESTDATA_DIR=${CMAKE_SOURCE_DIR}/testdata")
endif()
