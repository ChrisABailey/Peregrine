// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * fvpackbuild — builds, checks and zips Pippin data packs.
 *
 *   fvpackbuild build [JOB.ppjob] --out DIR [--zip] [--tilemaker PATH] [--tilemaker-dir DIR]
 *                     [--tilemaker-config JSON] [--tilemaker-process LUA]
 *                     [--catalog CATALOG.db] [--name NAME] [--bounds W,S,E,N]
 *                     [--tiles PATH] [--roads PATH] [--style-light JSON] [--style-dark JSON]
 *                     [--noaa-tides [STATION]] [--tide-cache DIR]
 *   fvpackbuild validate DIR [--no-hash]
 *   fvpackbuild zip DIR OUT.pippinpack
 *
 * Files a job leaves unnamed (pippin.ini template, route weights, the light
 * and dark map styles, font, palette icons, the tilemaker config and profile)
 * default to their places in the repo. A job whose tiles source is an .osm.pbf runs tilemaker: --tilemaker,
 * else $FV_TILEMAKER, else PATH; it runs in --tilemaker-dir, else
 * $FV_TILEMAKER_DIR, else the binary's directory.
 *
 * --catalog takes the tiles and roads from that map catalog's .osm.pbf
 * extracts (PB-D21): the job becomes a catalog-mode job, and its saved paths
 * are kept only when they were resolved for its area and still exist. --tiles
 * and --roads name a source by hand and win over the catalog. Without a job
 * file, --name and --bounds make one; --bounds also replaces a job's area.
 *
 * --noaa-tides fetches the tide table from NOAA (PB-D23): from STATION, else
 * the nearest tide-prediction station within 25 km of the area's centre, for
 * this UTC year and the next four. --tide-cache keeps the station list and
 * fetched tables there, so a rebuild needs no network.
 */
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "fv_pack_build.h"
#ifdef FV_PACK_HAVE_CURL
#include "fv_pack_http_curl.h"
#endif
#include "fv_pack_manifest.h"
#include "fv_pack_sources.h"
#include "fvkit/catalog/catalog.h"

using namespace fv;
using namespace fv::pack;

namespace {

int Usage() {
  std::fprintf(stderr,
               "usage: fvpackbuild build [JOB.ppjob] --out DIR [--zip] [--tilemaker PATH]\n"
               "                         [--tilemaker-dir DIR] [--tilemaker-config JSON]\n"
               "                         [--tilemaker-process LUA] [--catalog CATALOG.db]\n"
               "                         [--name NAME] [--bounds W,S,E,N] [--tiles PATH]\n"
               "                         [--roads PATH] [--style-light JSON] [--style-dark JSON]\n"
               "                         [--noaa-tides [STATION]] [--tide-cache DIR]\n"
               "       fvpackbuild validate DIR [--no-hash]\n"
               "       fvpackbuild zip DIR OUT.pippinpack\n");
  return 2;
}

int Fail(const Status& st) {
  std::fprintf(stderr, "fvpackbuild: %s\n", st.message.c_str());
  return 1;
}

/** True for text that can only be a NOAA station id (letters and digits), not a job path. */
bool LooksLikeStation(const char* s) {
  if (*s == '\0') return false;
  for (; *s; ++s)
    if (!std::isalnum(static_cast<unsigned char>(*s))) return false;
  return true;
}

/**
 * Fills `job`'s tiles and roads from the catalog at `path`. Fails with the
 * resolver's words when no extract contains the area, or when its tiles are
 * not current and `tiles_by_hand` is false.
 */
Status ResolveFromCatalog(const std::string& path, bool tiles_by_hand, PackJob* job) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) return Status::Error(kNotFound, "no catalog at " + path);
  Catalog catalog;
  Status st = catalog.Open(path);
  if (!st.ok()) return st;
  if (catalog.NeedsRescan()) {
    return Status::Error(kInvalidArg, path + " is from an older Peregrine; generate its coverage again");
  }
  std::vector<OsmExtract> extracts;
  st = CatalogOsmExtracts(catalog, &extracts);
  if (!st.ok()) return st;
  const SourceResolution r = ApplyCatalogSources(extracts, job);
  if (r.result == SourceResult::kNoArea) return Status::Error(kInvalidArg, "the job has no valid area");
  if (r.pbf.empty()) return Status::Error(kNotFound, r.message);
  if (r.NeedsTileBuild() && !tiles_by_hand) {
    return Status::Error(kInvalidArg, r.message +
                                          " Build them in Peregrine first: Build Tiles in the pack "
                                          "builder, or Generate Coverage.");
  }
  if (!r.warning.empty()) std::fprintf(stderr, "warning: %s\n", r.warning.c_str());
  std::printf("sources %s (%s)\n", r.pbf.c_str(), r.kept ? "kept from the job" : "from the catalog");
  return Status::Ok();
}

int Build(int argc, char** argv) {
  std::string job_path, out, catalog, name, bounds, tiles, roads, style_light, style_dark;
  std::string tide_station;
  bool noaa_tides = false;
  PackBuildOptions options;
#ifdef FV_PACK_HAVE_CURL
  options.tides.http = CurlHttpGet();
#endif
  PackDefaults defaults;
  defaults.ini_template = FV_PIPPIN_INI_TEMPLATE;
  defaults.rules = FV_ROUTE_RULES_FILE;
  defaults.style_light = FV_PACK_STYLE_LIGHT;
  defaults.style_dark = FV_PACK_STYLE_DARK;
  defaults.font = FV_PACK_FONT;
  defaults.font_licence = FV_PACK_FONT_LICENCE;
  defaults.palette_dir = FV_PACK_PALETTE_DIR;
  defaults.tilemaker_config = FV_TILEMAKER_CONFIG;
  defaults.tilemaker_process = FV_TILEMAKER_PROCESS;
  for (int i = 2; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) {
      out = argv[++i];
    } else if (a == "--tilemaker" && i + 1 < argc) {
      options.tilemaker = argv[++i];
    } else if (a == "--tilemaker-dir" && i + 1 < argc) {
      options.tilemaker_dir = argv[++i];
    } else if (a == "--tilemaker-config" && i + 1 < argc) {
      defaults.tilemaker_config = argv[++i];
    } else if (a == "--tilemaker-process" && i + 1 < argc) {
      defaults.tilemaker_process = argv[++i];
    } else if (a == "--catalog" && i + 1 < argc) {
      catalog = argv[++i];
    } else if (a == "--name" && i + 1 < argc) {
      name = argv[++i];
    } else if (a == "--bounds" && i + 1 < argc) {
      bounds = argv[++i];
    } else if (a == "--tiles" && i + 1 < argc) {
      tiles = argv[++i];
    } else if (a == "--roads" && i + 1 < argc) {
      roads = argv[++i];
    } else if (a == "--style-light" && i + 1 < argc) {
      style_light = argv[++i];
    } else if (a == "--style-dark" && i + 1 < argc) {
      style_dark = argv[++i];
    } else if (a == "--noaa-tides") {
      noaa_tides = true;
      if (i + 1 < argc && LooksLikeStation(argv[i + 1])) tide_station = argv[++i];
    } else if (a == "--tide-cache" && i + 1 < argc) {
      options.tides.cache_dir = argv[++i];
    } else if (a == "--zip") {
      options.zip = true;
    } else if (job_path.empty() && a[0] != '-') {
      job_path = a;
    } else {
      return Usage();
    }
  }
  if (out.empty() || (job_path.empty() && (name.empty() || bounds.empty()))) return Usage();
  PackJob job;
  Status st;
  if (!job_path.empty()) {
    st = ReadPackJob(job_path, &job);
    if (!st.ok()) return Fail(st);
  }
  if (!name.empty()) job.name = name;
  if (!bounds.empty()) {
    st = ParseBounds(bounds, &job.bounds);
    if (!st.ok()) return Fail(st);
  }
  const auto absolute = [](const std::string& p) {
    return std::filesystem::absolute(p).lexically_normal().string();
  };
  if (!style_light.empty()) job.style_light = absolute(style_light);
  if (!style_dark.empty()) job.style_dark = absolute(style_dark);
  if (noaa_tides) {
    job.tides_noaa = true;
    if (!tide_station.empty()) job.tides_station = tide_station;
  }
  if (!catalog.empty()) {
    st = ResolveFromCatalog(catalog, !tiles.empty(), &job);
    if (!st.ok()) return Fail(st);
  }
  // A source named by hand wins; the pair no longer comes from one extract.
  if (!tiles.empty()) {
    job.tiles_source = absolute(tiles);
    job.sources_mode = SourcesMode::kManual;
  }
  if (!roads.empty()) {
    job.graph_sources = {absolute(roads)};
    job.sources_mode = SourcesMode::kManual;
  }

  std::string last;
  PackReport rep;
  st = BuildPack(job, defaults, out, options, &rep, [&](double f, const std::string& what) {
    if (what != last) {
      std::printf("  %3.0f%%  %s\n", f * 100.0, what.c_str());
      last = what;
    }
    return true;
  });
  for (const auto& p : rep.problems) std::fprintf(stderr, "  INVALID  %s\n", p.c_str());
  if (!st.ok()) return Fail(st);
  std::printf("tiles   %lld, z%d..%d\n", static_cast<long long>(rep.tiles.tiles), rep.tiles.min_zoom,
              rep.tiles.max_zoom);
  const PackGraphReport& g = rep.graph;
  std::printf("graph   %u nodes, %u arcs", g.nodes, g.arcs);
  if (g.build.ways_seen > 0) {
    std::printf(", %lld ways outside the area, %.1f s", static_cast<long long>(g.build.ways_clipped),
                g.seconds);
  }
  std::printf("\n");
  for (const auto& src : g.sources) {
    std::printf("        %s %s: %s", src.lidar ? "lidar" : "DTED ", src.dir.c_str(),
                src.used ? "" : "does not reach the area\n");
    if (src.used) {
      std::printf("covers %.0f%% of the area, %lld samples\n", src.aoi_covered * 100.0,
                  static_cast<long long>(src.samples));
    }
  }
  if (g.has_elevation) {
    std::printf("        elevation over %.0f%% of the area: %lld nodes sampled, %lld interpolated, "
                "%lld without data\n",
                g.aoi_covered * 100.0, static_cast<long long>(g.elevation.nodes_sampled),
                static_cast<long long>(g.elevation.nodes_interpolated),
                static_cast<long long>(g.elevation.nodes_no_data));
  } else {
    std::printf("        no elevation\n");
  }
  std::printf("points  %lld (%lld palette symbols)\n", static_cast<long long>(rep.points.points),
              static_cast<long long>(rep.points.symbols));
  for (const auto& s : rep.points.sources) {
    std::printf("        %s: %lld in, %lld outside, %lld lines/areas skipped\n", s.path.c_str(),
                static_cast<long long>(s.written), static_cast<long long>(s.outside),
                static_cast<long long>(s.not_point));
  }
  if (!rep.points.missing_icons.empty()) {
    std::printf("        %zu palette icon(s) not found\n", rep.points.missing_icons.size());
  }
  for (const auto& l : rep.layers) {
    std::printf("layer   %s -> %s: %lld kept, %lld dropped, %s style%s\n", l.name.c_str(),
                l.file.c_str(), static_cast<long long>(l.kept), static_cast<long long>(l.dropped),
                l.style_carried ? "own" : "default", l.visible ? "" : ", off at first");
  }
  if (!rep.tide_station.empty()) std::printf("tides   NOAA station %s\n", rep.tide_station.c_str());
  std::printf("pack   %s (%zu files)\n", rep.pack_dir.c_str(), rep.files.size());
  if (!rep.zip_path.empty()) std::printf("zip     %s\n", rep.zip_path.c_str());
  return 0;
}

int Validate(int argc, char** argv) {
  if (argc < 3) return Usage();
  ValidateOptions options;
  for (int i = 3; i < argc; ++i) {
    if (std::strcmp(argv[i], "--no-hash") == 0) {
      options.check_hashes = false;
    } else {
      return Usage();
    }
  }
  std::vector<std::string> problems;
  Status st = ValidatePack(argv[2], options, &problems);
  for (const auto& p : problems) std::fprintf(stderr, "  INVALID  %s\n", p.c_str());
  if (!st.ok()) return Fail(st);
  std::printf("%s: valid\n", argv[2]);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return Usage();
  const std::string cmd = argv[1];
  if (cmd == "build") return Build(argc, argv);
  if (cmd == "validate") return Validate(argc, argv);
  if (cmd == "zip" && argc == 4) {
    Status st = WritePackZip(argv[2], argv[3]);
    return st.ok() ? 0 : Fail(st);
  }
  return Usage();
}
