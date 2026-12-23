// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fv_pack_http_curl.h — the pack builder's HTTP transport over libcurl, in the
 * fv_pack_curl target. Built only where CMake finds libcurl; linking the target
 * defines FV_PACK_HAVE_CURL.
 */
#ifndef FV_PACK_HTTP_CURL_H_
#define FV_PACK_HTTP_CURL_H_

#include <string>

#include "fv_pack_tides.h"

namespace fv {
namespace pack {

/**
 * A GET over libcurl: redirects followed, http and https only, a minute's
 * timeout, and an error for any reply outside 2xx. Safe to call from any thread.
 */
HttpGet CurlHttpGet(const std::string& user_agent = "Peregrine");

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_HTTP_CURL_H_
