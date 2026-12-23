# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

# Runs `peregrine-gtk --shot` twice with no options and empty user directories
# under xvfb-run: the first launch makes the default catalog and draws the
# whole-world base map, the second opens it again.
# Inputs: APP, BASEMAP (testdata/tiros3), XVFB_RUN, WORK (a scratch directory).

if(NOT EXISTS ${BASEMAP}/topobath/8km)
  message("SKIPPED: no TIROS in ${BASEMAP}")
  return()
endif()

file(REMOVE_RECURSE ${WORK})
file(MAKE_DIRECTORY ${WORK})
set(ENV{XDG_CONFIG_HOME} ${WORK}/config)
set(ENV{XDG_DATA_HOME} ${WORK}/data)
unset(ENV{MSPCCS_DATA})
set(ENV{GSK_RENDERER} cairo)
# Under a Wayland session GTK would open on the desktop rather than on Xvfb.
set(ENV{GDK_BACKEND} x11)

foreach(launch first second)
  set(SHOT ${WORK}/${launch}.png)
  execute_process(
    COMMAND ${XVFB_RUN} -a ${APP} --shot ${SHOT}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    TIMEOUT 60)
  message(STATUS "${launch}: ${out}${err}")
  if(NOT result EQUAL 0 OR NOT EXISTS ${SHOT})
    message(FATAL_ERROR "the ${launch} launch failed (${result})")
  endif()
  if(NOT EXISTS ${WORK}/data/peregrine/catalog.sqlite)
    message(FATAL_ERROR "no default catalog")
  endif()
  if(NOT "${out}${err}" MATCHES "${launch}\\.png: [^\n]*tiros")
    message(FATAL_ERROR "the status line does not name the base map")
  endif()
  # A flat fill compresses to a few kilobytes; the world does not.
  file(SIZE ${SHOT} bytes)
  if(bytes LESS 100000)
    message(FATAL_ERROR "${SHOT} is ${bytes} bytes; the map was not drawn")
  endif()
endforeach()
