// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_process.h — runs an external tool (tilemaker) for the pack builder:
 * waits for it while polling for cancel, and keeps the last lines it printed
 * for the error message. POSIX only; Windows, iOS and Mac Catalyst get kUnsupported.
 */
#ifndef FV_PACK_PROCESS_H_
#define FV_PACK_PROCESS_H_

#include <functional>
#include <string>
#include <vector>

#include "fvkit/geo.h"

namespace fv {
namespace pack {

struct ProcessResult {
  int exit_code = -1;  ///< the tool's exit status; -1 when it did not exit normally
  int signal = 0;      ///< the signal that ended it, when one did
  /// The last lines the tool wrote to stdout or stderr, oldest first.
  std::vector<std::string> tail;
};

/**
 * Runs `argv` (argv[0] is the executable's path) with `cwd` as its working
 * directory ("" keeps ours). Stdout and stderr go to one pipe; the last
 * `tail_lines` lines are kept. `keep_going` is polled about ten times a second;
 * when it returns false the process is killed and kInterrupted returned.
 * kNotFound when the executable cannot be started; Ok otherwise, whatever the
 * exit code.
 */
Status RunProcess(const std::vector<std::string>& argv, const std::string& cwd,
                  const std::function<bool()>& keep_going, ProcessResult* result,
                  size_t tail_lines = 12);

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_PROCESS_H_
