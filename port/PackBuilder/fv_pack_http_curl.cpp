// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_http_curl.h"

#include <curl/curl.h>

#include <mutex>

namespace fv {
namespace pack {

namespace {

constexpr size_t kMaxBody = 64u << 20;

/// curl_global_init is not thread safe; the first request does it once.
void GlobalInitOnce() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

struct Sink {
  std::string* body = nullptr;
  bool too_big = false;
};

size_t OnBody(char* data, size_t size, size_t count, void* user) {
  auto* s = static_cast<Sink*>(user);
  const size_t n = size * count;
  if (s->body->size() + n > kMaxBody) {
    s->too_big = true;
    return 0;
  }
  s->body->append(data, n);
  return n;
}

Status Get(const std::string& user_agent, const std::string& url, std::string* body) {
  GlobalInitOnce();
  body->clear();
  CURL* curl = curl_easy_init();
  if (curl == nullptr) return Status::Error(kIoError, "libcurl did not start");
  Sink sink{body};
  char error[CURL_ERROR_SIZE] = {0};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
  // No Accept-Encoding: NOAA's gzip replies fail libcurl's decoder after the last byte.
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
#if LIBCURL_VERSION_NUM >= 0x075500
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#else
  // Older distro libcurl (Ubuntu 22.04 ships 7.81) has only the bitmask form.
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, OnBody);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
  const CURLcode rc = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(curl);
  if (sink.too_big) return Status::Error(kIoError, "reply larger than 64 MB");
  if (rc != CURLE_OK) return Status::Error(kIoError, error[0] ? error : curl_easy_strerror(rc));
  if (status < 200 || status > 299) return Status::Error(kIoError, "HTTP " + std::to_string(status));
  return Status::Ok();
}

}  // namespace

HttpGet CurlHttpGet(const std::string& user_agent) {
  return [user_agent](const std::string& url, std::string* body) { return Get(user_agent, url, body); };
}

}  // namespace pack
}  // namespace fv
