// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_build.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "fv_pack_files.h"
#include "fv_pack_layers.h"
#include "fv_pack_manifest.h"
#include "fv_pack_sources.h"
#include "fv_pack_tilemaker.h"

namespace fs = std::filesystem;

namespace fv {
namespace pack {

namespace {

std::string Quote(const std::string& s) { return "\"" + s + "\""; }

std::string Fixed4(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.4f", v);
  return buf;
}

std::string LowerExt(const std::string& path) {
  std::string e = fs::path(path).extension().string();
  for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return e;
}

/** True for a directory that BuildPack may replace: empty, or a pack. */
bool Replaceable(const fs::path& dir) {
  std::error_code ec;
  if (!fs::exists(dir, ec)) return true;
  if (!fs::is_directory(dir, ec)) return false;
  if (fs::is_regular_file(dir / kManifestName, ec)) return true;
  return fs::is_empty(dir, ec);
}

/** Writes `text` to `pack_dir/dst_rel`. */
Status WriteIntoPack(const std::string& text, const std::string& pack_dir, const std::string& dst_rel) {
  const fs::path path = fs::path(pack_dir) / dst_rel;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write " + path.string());
  out << text;
  return out ? Status::Ok() : Status::Error(kIoError, "write failed: " + path.string());
}

}  // namespace

std::map<std::string, std::string> JobDerivedIniValues(const PackJob& job) {
  return {
      {"search.initial_text", Quote("")},
      {"wind.lat", Fixed4(job.bounds.Center().lat)},
      {"wind.lon", Fixed4(job.bounds.Center().lon)},
  };
}

Status BuildPack(const PackJob& job, const PackDefaults& defaults, const std::string& out_dir,
                 const PackBuildOptions& options, PackReport* report, const PackProgress& progress) {
  PackReport rep;
  auto step = [&](double f, const std::string& what) {
    return !progress || progress(f, what);
  };
  auto cancelled = [] { return Status::Error(kInterrupted, "cancelled"); };

  if (!job.bounds.Valid()) return Status::Error(kInvalidArg, "invalid area " + job.bounds.ToString());
  if (job.tiles_source.empty()) return Status::Error(kInvalidArg, "job names no tiles source");
  if (job.TilesFromOsm() && (defaults.tilemaker_config.empty() || defaults.tilemaker_process.empty())) {
    return Status::Error(kInvalidArg, "tiles from .osm.pbf need the tilemaker config and profile");
  }
  if (job.graph_sources.empty()) return Status::Error(kInvalidArg, "job names no road graph source");
  if (!job.BuildsGraph() && job.graph_sources.size() > 1) {
    return Status::Error(kInvalidArg, "a built .fvroad is copied alone; name one");
  }
  for (const std::string& src : job.graph_sources) {
    const std::string ext = LowerExt(src);
    if (ext != ".fvroad" && ext != ".pbf" && ext != ".osm") {
      return Status::Error(kUnsupported, "road graph source must be .fvroad, .osm.pbf or .osm: " + src);
    }
    if (job.BuildsGraph() && ext == ".fvroad") {
      return Status::Error(kInvalidArg, "a built .fvroad cannot be merged with OSM: " + src);
    }
  }
  const std::string style_light = job.style_light.empty() ? defaults.style_light : job.style_light;
  const std::string style_dark = job.style_dark.empty() ? defaults.style_dark : job.style_dark;
  if (style_light.empty()) return Status::Error(kInvalidArg, "job names no style");
  const std::string ini_template = job.ini_template.empty() ? defaults.ini_template : job.ini_template;
  if (ini_template.empty()) return Status::Error(kInvalidArg, "no pippin.ini template");
  const std::string rules = job.rules.empty() ? defaults.rules : job.rules;
  if (rules.empty()) return Status::Error(kInvalidArg, "no routing rules file");
  // Adjusted rules are written before the long steps so a bad adjustment fails the job early.
  std::string adjusted_rules;
  if (!job.rule_adjustments.empty()) {
    std::ifstream in(rules, std::ios::binary);
    if (!in) return Status::Error(kIoError, "cannot read route rules " + rules);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const Status adjusted = routing::WriteAdjustedRules(text, job.rule_adjustments, &adjusted_rules);
    if (!adjusted.ok()) {
      return Status::Error(adjusted.code,
                           "cannot apply the route key's adjustments to " + rules + ": " + adjusted.message);
    }
  }
  if (job.sources_mode == SourcesMode::kCatalog) {
    if (!step(0.0, "Checking the tiles match the extract")) return cancelled();
    const Status same = CheckCatalogSources(job);
    if (!same.ok()) return same;
  }

  // NOAA first: a station too far away fails the job before the long steps.
  std::string noaa_tides;
  if (job.tides_noaa) {
    const std::string what = "Fetching NOAA tide predictions";
    if (!step(0.0, what)) return cancelled();
    NoaaTideOptions noaa = options.tides;
    noaa.proceed = [&] { return step(0.0, what); };
    TideStationChoice choice;
    Status found = ResolveTideStation(job.bounds, job.tides_station, noaa, &choice);
    if (!found.ok()) return found;
    int first_year = 0, last_year = 0;
    NoaaTideYears(noaa, &first_year, &last_year);
    found = FetchNoaaTides(choice.station.id, first_year, last_year, noaa, &noaa_tides);
    if (!found.ok()) return found;
    rep.tide_station = choice.station.id;
  }
  const bool has_tides = job.tides_noaa || !job.tides.empty();

  const fs::path final_dir = fs::path(out_dir).lexically_normal();
  if (!Replaceable(final_dir)) {
    return Status::Error(kInvalidArg, out_dir + " exists and is not a pack; choose another folder");
  }
  const fs::path dir = final_dir.string() + ".partial";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  if (ec) return Status::Error(kIoError, "cannot create " + dir.string() + ": " + ec.message());
  const std::string pack = dir.string();
  auto fail = [&](Status st) {
    std::error_code e;
    fs::remove_all(dir, e);
    return st;
  };

  const std::string stem = job.FileStem();
  const std::string tiles_rel = stem + ".mbtiles";
  const std::string graph_rel = stem + ".fvroad";
  const std::string points_rel = stem + ".fvpoints";

  // Tiles take 0-0.4 when the graph is built, 0-0.7 when it is copied.
  const double tiles_end = job.BuildsGraph() ? 0.4 : 0.7;
  Status st;
  std::string tiles_src = job.tiles_source;
  double cut_start = 0.0;
  const fs::path tilemaker_scratch = dir / ".tilemaker";
  if (job.TilesFromOsm()) {
    const std::string what = "Building map tiles with tilemaker";
    if (!step(0.0, what)) return fail(cancelled());
    TilemakerRun run;
    run.binary = options.tilemaker;
    run.resources_dir = options.tilemaker_dir;
    run.config = defaults.tilemaker_config;
    run.process = defaults.tilemaker_process;
    run.scratch_dir = tilemaker_scratch.string();
    tiles_src = (tilemaker_scratch / "tiles.mbtiles").string();
    st = RunTilemaker(job.tiles_source, tiles_src, job.bounds, run, [&] { return step(0.0, what); });
    if (!st.ok()) return fail(st);
    cut_start = 0.85 * tiles_end;
  }

  if (!step(cut_start, "Cutting map tiles")) return fail(cancelled());
  MbtilesCutOptions cut;
  cut.min_zoom = job.tiles_min_zoom;
  cut.max_zoom = job.tiles_max_zoom;
  cut.name = job.name;
  st = CutMbtiles(tiles_src, pack + "/" + tiles_rel, job.bounds, cut, &rep.tiles, [&](double f) {
    return step(cut_start + (tiles_end - cut_start) * f, "Cutting map tiles");
  });
  if (!st.ok()) return fail(st);
  fs::remove_all(tilemaker_scratch, ec);

  const double graph_end = job.BuildsGraph() ? 0.7 : 0.72;
  if (!step(tiles_end, "Road graph")) return fail(cancelled());
  if (job.BuildsGraph()) {
    PackGraphSpec spec;
    spec.osm = job.graph_sources;
    spec.bounds = job.bounds;
    spec.beach = job.graph_beach;
    if (job.include_elevation) spec.elevation = job.elevation;
    st = BuildPackGraph(spec, pack + "/" + graph_rel, &rep.graph,
                        [&](const std::string& what) { return step(0.4, what); });
    if (!st.ok()) return fail(st);
  } else {
    st = CopyIntoPack(job.graph_sources.front(), pack, graph_rel);
    if (!st.ok()) return fail(st);
    routing::RoadGraph copied;
    st = routing::RoadGraph::Load(pack + "/" + graph_rel, &copied);
    if (!st.ok()) return fail(st);
    rep.graph.has_elevation = copied.has_elevation();
    rep.graph.nodes = copied.node_count();
    rep.graph.arcs = copied.arc_count();
  }

  if (!step(graph_end + 0.05, "Collecting points")) return fail(cancelled());
  const std::string palette_dir = job.palette_dir.empty() ? defaults.palette_dir : job.palette_dir;
  st = BuildPoints(job.points, job.bounds, palette_dir, job.palette_icons, job.name,
                   pack + "/" + points_rel, &rep.points);
  if (!st.ok()) return fail(st);

  if (!step(0.8, "Copying styles and rules")) return fail(cancelled());
  std::vector<std::string> written;
  st = CopyStyle(style_light, pack, "style.json", &written);
  if (!st.ok()) return fail(st);
  if (!style_dark.empty()) {
    st = CopyStyle(style_dark, pack, "style-dark.json", &written);
    if (!st.ok()) return fail(st);
  }
  st = job.rule_adjustments.empty() ? CopyIntoPack(rules, pack, "bike-weights.json")
                                     : WriteIntoPack(adjusted_rules, pack, "bike-weights.json");
  if (!st.ok()) return fail(st);

  const std::string font = job.font.empty() ? defaults.font : job.font;
  const std::string licence = job.font.empty() ? defaults.font_licence : job.font_licence;
  std::string font_rel;
  if (!font.empty()) {
    font_rel = "fonts/" + fs::path(font).filename().string();
    st = CopyIntoPack(font, pack, font_rel);
    if (!st.ok()) return fail(st);
    if (!licence.empty()) {
      st = CopyIntoPack(licence, pack, "fonts/" + fs::path(licence).filename().string());
      if (!st.ok()) return fail(st);
    }
  }
  if (job.tides_noaa) {
    st = WriteIntoPack(noaa_tides, pack, "tides.json");
    if (!st.ok()) return fail(st);
  } else if (!job.tides.empty()) {
    st = CopyIntoPack(job.tides, pack, "tides.json");
    if (!st.ok()) return fail(st);
  }
  for (const auto& extra : job.extras) {
    st = CopyIntoPack(extra.src, pack, extra.dst);
    if (!st.ok()) return fail(st);
  }
  if (!job.layers.empty()) {
    if (!step(0.82, "Clipping feature layers")) return fail(cancelled());
    st = BuildLayers(job.layers, job.bounds, pack, &rep.layers);
    if (!st.ok()) return fail(st);
  }

  if (!step(0.85, "Writing pippin.ini")) return fail(cancelled());
  std::map<std::string, std::string> set = {
      {"pippin.mbtiles", Quote(tiles_rel)},
      {"pippin.home_bounds", Quote(job.bounds.ToString())},
      {"points.seed", Quote(points_rel)},
      {"osm.style", Quote("style.json")},
      {"routing.graph", Quote(graph_rel)},
      {"routing.rules", Quote("bike-weights.json")},
  };
  for (const auto& [k, v] : JobDerivedIniValues(job)) set[k] = v;
  if (!font_rel.empty()) set["pippin.font"] = Quote(font_rel);
  if (!style_dark.empty()) set["osm.style_dark"] = Quote("style-dark.json");
  if (has_tides) set["tides.file"] = Quote("tides.json");
  if (job.tides_noaa) set["tides.station"] = Quote(rep.tide_station);
  std::string layer_files, hidden_layers;
  for (const LayerReport& l : rep.layers) {
    layer_files += (layer_files.empty() ? "" : ", ") + l.file;
    if (!l.visible) hidden_layers += (hidden_layers.empty() ? "" : ", ") + l.file;
  }
  if (!layer_files.empty()) set["layers.files"] = Quote(layer_files);
  if (!hidden_layers.empty()) set["layers.hidden"] = Quote(hidden_layers);
  for (const auto& [k, v] : job.ini_set) set[k] = v;

  // Data the pack does not carry leaves its keys out; a key the job sets stays.
  std::vector<std::string> drop = job.ini_drop;
  auto drop_unless_set = [&](const std::string& key) {
    if (!job.ini_set.count(key)) drop.push_back(key);
  };
  if (style_dark.empty()) drop_unless_set("osm.style_dark");
  if (!has_tides) drop_unless_set("tides");
  if (!job.graph_beach) drop_unless_set("beach");
  if (rep.layers.empty()) drop_unless_set("layers");
  drop_unless_set("movingmap.demo_track");
  st = WritePackIni(ini_template, set, drop, pack + "/" + kIniName);
  if (!st.ok()) return fail(st);

  if (!step(0.9, "Writing the manifest")) return fail(cancelled());
  PackManifest m;
  m.id = job.PackId();
  m.name = job.name;
  m.bounds = job.bounds;
  m.builder = options.builder;
  m.elevation = rep.graph.has_elevation;
  st = WriteManifest(pack, &m);
  if (!st.ok()) return fail(st);
  for (const auto& f : m.files) rep.files.push_back(f.path);

  if (!step(0.93, "Checking the pack")) return fail(cancelled());
  st = ValidatePack(pack, ValidateOptions{}, &rep.problems);
  if (!st.ok()) {
    if (report) *report = rep;
    return fail(st);
  }

  // Replace the previous pack only now that the new one is whole.
  if (fs::exists(final_dir, ec)) {
    fs::remove_all(final_dir, ec);
    if (ec) return fail(Status::Error(kIoError, "cannot replace " + out_dir + ": " + ec.message()));
  }
  fs::rename(dir, final_dir, ec);
  if (ec) return fail(Status::Error(kIoError, "cannot move pack into " + out_dir + ": " + ec.message()));
  rep.pack_dir = final_dir.string();

  if (options.zip) {
    if (!step(0.95, "Zipping")) return cancelled();
    rep.zip_path = final_dir.string() + ".pippinpack";
    st = WritePackZip(rep.pack_dir, rep.zip_path);
    if (!st.ok()) return st;
  }
  step(1.0, "Done");
  if (report) *report = std::move(rep);
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
