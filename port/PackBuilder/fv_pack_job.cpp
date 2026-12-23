// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_job.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using nlohmann::json;

namespace fv {
namespace pack {

bool PackBounds::Valid() const {
  return west < east && south < north && west >= -180.0 && east <= 180.0 && south >= -90.0 &&
         north <= 90.0;
}

std::string PackBounds::ToString() const {
  char buf[128];
  std::snprintf(buf, sizeof buf, "%.6f,%.6f,%.6f,%.6f", west, south, east, north);
  return buf;
}

Status ParseBounds(const std::string& text, PackBounds* out) {
  PackBounds b;
  char tail = 0;
  if (std::sscanf(text.c_str(), " %lf , %lf , %lf , %lf %c", &b.west, &b.south, &b.east, &b.north,
                  &tail) != 4) {
    return Status::Error(kInvalidArg, "bounds want west,south,east,north: " + text);
  }
  if (!b.Valid()) {
    return Status::Error(kInvalidArg, "bounds must have west<east and south<north: " + text);
  }
  *out = b;
  return Status::Ok();
}

bool PackJob::BuildsGraph() const {
  for (const std::string& src : graph_sources) {
    std::string ext = std::filesystem::path(src).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext != ".fvroad") return true;
  }
  return false;
}

bool PackJob::TilesFromOsm() const {
  std::string ext = std::filesystem::path(tiles_source).extension().string();
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return ext == ".pbf" || ext == ".osm";
}

std::string SafeFileStem(const std::string& name, const std::string& fallback) {
  std::string stem;
  for (char c : name) {
    unsigned char u = static_cast<unsigned char>(c);
    if (std::isalnum(u)) {
      stem += static_cast<char>(std::tolower(u));
    } else if (!stem.empty() && stem.back() != '-') {
      stem += '-';
    }
  }
  while (!stem.empty() && stem.back() == '-') stem.pop_back();
  return stem.empty() ? fallback : stem;
}

std::string PackJob::FileStem() const { return SafeFileStem(name, "pack"); }

std::string PackJob::PackId() const {
  return id.empty() ? "org.peregrine.pack." + FileStem() : id;
}

namespace {

std::string Resolve(const std::string& base, const std::string& p) {
  if (p.empty()) return p;
  fs::path path(p);
  if (path.is_absolute() || base.empty()) return path.lexically_normal().string();
  return (fs::path(base) / path).lexically_normal().string();
}

std::string Str(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

}  // namespace

Status ParsePackJob(const std::string& text, const std::string& base_dir, PackJob* out) {
  json j = json::parse(text, nullptr, false);
  if (j.is_discarded() || !j.is_object()) {
    return Status::Error(kInvalidArg, "job is not a JSON object");
  }
  PackJob job;
  job.format = j.value("format", 1);
  if (job.format != 1) {
    return Status::Error(kUnsupported, "job format " + std::to_string(job.format));
  }
  job.name = Str(j, "name");
  job.id = Str(j, "id");
  if (job.name.empty()) return Status::Error(kInvalidArg, "job has no name");

  auto b = j.find("bounds");
  if (b == j.end() || !b->is_array() || b->size() != 4) {
    return Status::Error(kInvalidArg, "job bounds want [west, south, east, north]");
  }
  job.bounds = PackBounds{(*b)[0].get<double>(), (*b)[1].get<double>(), (*b)[2].get<double>(),
                          (*b)[3].get<double>()};
  if (!job.bounds.Valid()) return Status::Error(kInvalidArg, "job bounds are not a valid box");

  if (auto src = j.find("sources"); src != j.end() && src->is_object()) {
    const std::string mode = Str(*src, "mode");
    if (mode == "catalog") {
      job.sources_mode = SourcesMode::kCatalog;
    } else if (!mode.empty() && mode != "manual") {
      return Status::Error(kInvalidArg, "job sources mode must be catalog or manual: " + mode);
    }
    if (auto rb = src->find("bounds"); rb != src->end() && rb->is_array() && rb->size() == 4) {
      job.sources_bounds = PackBounds{(*rb)[0].get<double>(), (*rb)[1].get<double>(),
                                      (*rb)[2].get<double>(), (*rb)[3].get<double>()};
    }
  }
  if (auto t = j.find("tiles"); t != j.end() && t->is_object()) {
    job.tiles_source = Resolve(base_dir, Str(*t, "source"));
    job.tiles_min_zoom = t->value("minzoom", -1);
    job.tiles_max_zoom = t->value("maxzoom", -1);
  }
  if (auto g = j.find("graph"); g != j.end() && g->is_object()) {
    if (auto src = g->find("source"); src != g->end()) {
      if (src->is_string()) job.graph_sources.push_back(Resolve(base_dir, src->get<std::string>()));
      if (src->is_array()) {
        for (const auto& e : *src) {
          if (e.is_string()) job.graph_sources.push_back(Resolve(base_dir, e.get<std::string>()));
        }
      }
    }
    job.graph_beach = g->value("beach", false);
    if (auto el = g->find("elevation"); el != g->end() && el->is_array()) {
      for (const auto& e : *el) {
        if (e.is_string()) job.elevation.push_back(Resolve(base_dir, e.get<std::string>()));
      }
    }
  }
  if (auto p = j.find("points"); p != j.end() && p->is_array()) {
    for (const auto& s : *p) {
      PointSource src;
      src.path = Resolve(base_dir, Str(s, "source"));
      src.layer = Str(s, "layer");
      if (auto f = s.find("fields"); f != s.end() && f->is_object()) {
        for (auto it = f->begin(); it != f->end(); ++it) {
          if (it->is_string()) src.fields[it.key()] = it->get<std::string>();
        }
      }
      if (src.path.empty()) return Status::Error(kInvalidArg, "a points entry has no source");
      job.points.push_back(std::move(src));
    }
  }
  if (auto pal = j.find("palette"); pal != j.end() && pal->is_object()) {
    job.palette_dir = Resolve(base_dir, Str(*pal, "dir"));
    if (auto icons = pal->find("icons"); icons != pal->end() && icons->is_array()) {
      for (const auto& i : *icons) {
        if (i.is_string()) job.palette_icons.push_back(i.get<std::string>());
      }
    }
  }
  if (auto s = j.find("styles"); s != j.end() && s->is_object()) {
    job.style_light = Resolve(base_dir, Str(*s, "light"));
    job.style_dark = Resolve(base_dir, Str(*s, "dark"));
  }
  job.rules = Resolve(base_dir, Str(j, "rules"));
  job.tides = Resolve(base_dir, Str(j, "tides"));
  if (auto t = j.find("tides_noaa"); t != j.end() && t->is_boolean()) job.tides_noaa = t->get<bool>();
  if (auto e = j.find("include_elevation"); e != j.end() && e->is_boolean())
    job.include_elevation = e->get<bool>();
  job.tides_station = Str(j, "tides_station");
  if (auto f = j.find("font"); f != j.end() && f->is_object()) {
    job.font = Resolve(base_dir, Str(*f, "file"));
    job.font_licence = Resolve(base_dir, Str(*f, "licence"));
  }
  if (auto ini = j.find("ini"); ini != j.end() && ini->is_object()) {
    job.ini_template = Resolve(base_dir, Str(*ini, "template"));
    if (auto set = ini->find("set"); set != ini->end() && set->is_object()) {
      for (auto it = set->begin(); it != set->end(); ++it) {
        // A JSON string is written quoted; numbers and booleans as they are.
        if (it->is_string()) {
          job.ini_set[it.key()] = "\"" + it->get<std::string>() + "\"";
        } else {
          job.ini_set[it.key()] = it->dump();
        }
      }
    }
    if (auto drop = ini->find("drop"); drop != ini->end() && drop->is_array()) {
      for (const auto& d : *drop) {
        if (d.is_string()) job.ini_drop.push_back(d.get<std::string>());
      }
    }
  }
  if (auto ex = j.find("extras"); ex != j.end() && ex->is_array()) {
    for (const auto& e : *ex) {
      ExtraFile f{Resolve(base_dir, Str(e, "source")), Str(e, "dest")};
      if (f.src.empty() || f.dst.empty()) {
        return Status::Error(kInvalidArg, "an extras entry wants source and dest");
      }
      job.extras.push_back(std::move(f));
    }
  }
  if (auto ls = j.find("layers"); ls != j.end() && ls->is_array()) {
    for (const auto& e : *ls) {
      LayerSource src;
      src.path = Resolve(base_dir, Str(e, "path"));
      src.table = Str(e, "table");
      src.name = Str(e, "name");
      src.visible = e.value("visible", true);
      if (src.path.empty()) return Status::Error(kInvalidArg, "a layers entry has no path");
      job.layers.push_back(std::move(src));
    }
  }
  *out = std::move(job);
  return Status::Ok();
}

Status ReadPackJob(const std::string& path, PackJob* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return Status::Error(kNotFound, "cannot open job " + path);
  std::stringstream ss;
  ss << in.rdbuf();
  Status st = ParsePackJob(ss.str(), fs::path(path).parent_path().string(), out);
  if (!st.ok()) st.message = path + ": " + st.message;
  return st;
}

std::string PackJobToJson(const PackJob& job) {
  json j;
  j["format"] = job.format;
  j["name"] = job.name;
  if (!job.id.empty()) j["id"] = job.id;
  j["bounds"] = {job.bounds.west, job.bounds.south, job.bounds.east, job.bounds.north};
  if (job.sources_mode == SourcesMode::kCatalog) {
    json src{{"mode", "catalog"}};
    const PackBounds& rb = job.sources_bounds;
    if (rb.Valid()) src["bounds"] = {rb.west, rb.south, rb.east, rb.north};
    j["sources"] = src;
  }
  if (!job.tiles_source.empty()) {
    json t{{"source", job.tiles_source}};
    if (job.tiles_min_zoom >= 0) t["minzoom"] = job.tiles_min_zoom;
    if (job.tiles_max_zoom >= 0) t["maxzoom"] = job.tiles_max_zoom;
    j["tiles"] = t;
  }
  if (!job.graph_sources.empty()) {
    json g{{"beach", job.graph_beach}};
    if (job.graph_sources.size() == 1) {
      g["source"] = job.graph_sources.front();
    } else {
      g["source"] = job.graph_sources;
    }
    if (!job.elevation.empty()) g["elevation"] = job.elevation;
    j["graph"] = g;
  }
  // Written only when off, so a job that keeps the default is unchanged.
  if (!job.include_elevation) j["include_elevation"] = false;
  if (!job.points.empty()) {
    json pts = json::array();
    for (const auto& p : job.points) {
      json e{{"source", p.path}};
      if (!p.layer.empty()) e["layer"] = p.layer;
      if (!p.fields.empty()) e["fields"] = p.fields;
      pts.push_back(e);
    }
    j["points"] = pts;
  }
  if (!job.palette_dir.empty() || !job.palette_icons.empty()) {
    json pal;
    if (!job.palette_dir.empty()) pal["dir"] = job.palette_dir;
    if (!job.palette_icons.empty()) pal["icons"] = job.palette_icons;
    j["palette"] = pal;
  }
  if (!job.style_light.empty() || !job.style_dark.empty()) {
    json s;
    if (!job.style_light.empty()) s["light"] = job.style_light;
    if (!job.style_dark.empty()) s["dark"] = job.style_dark;
    j["styles"] = s;
  }
  if (!job.rules.empty()) j["rules"] = job.rules;
  if (!job.tides.empty()) j["tides"] = job.tides;
  if (job.tides_noaa) j["tides_noaa"] = true;
  if (!job.tides_station.empty()) j["tides_station"] = job.tides_station;
  if (!job.font.empty()) {
    json f{{"file", job.font}};
    if (!job.font_licence.empty()) f["licence"] = job.font_licence;
    j["font"] = f;
  }
  if (!job.ini_template.empty() || !job.ini_set.empty() || !job.ini_drop.empty()) {
    json ini;
    if (!job.ini_template.empty()) ini["template"] = job.ini_template;
    if (!job.ini_set.empty()) {
      json set;
      for (const auto& [k, v] : job.ini_set) {
        // Quoted text goes back as a JSON string; anything else as parsed JSON.
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
          set[k] = v.substr(1, v.size() - 2);
        } else {
          json parsed = json::parse(v, nullptr, false);
          set[k] = parsed.is_discarded() ? json(v) : parsed;
        }
      }
      ini["set"] = set;
    }
    if (!job.ini_drop.empty()) ini["drop"] = job.ini_drop;
    j["ini"] = ini;
  }
  if (!job.extras.empty()) {
    json ex = json::array();
    for (const auto& e : job.extras) ex.push_back({{"source", e.src}, {"dest", e.dst}});
    j["extras"] = ex;
  }
  if (!job.layers.empty()) {
    json ls = json::array();
    for (const auto& l : job.layers) {
      json e{{"path", l.path}};
      if (!l.table.empty()) e["table"] = l.table;
      if (!l.name.empty()) e["name"] = l.name;
      if (!l.visible) e["visible"] = false;
      ls.push_back(e);
    }
    j["layers"] = ls;
  }
  return j.dump(2) + "\n";
}

Status WritePackJob(const PackJob& job, const std::string& path) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return Status::Error(kIoError, "cannot write job " + path);
  out << PackJobToJson(job);
  return out ? Status::Ok() : Status::Error(kIoError, "write failed: " + path);
}

}  // namespace pack
}  // namespace fv
