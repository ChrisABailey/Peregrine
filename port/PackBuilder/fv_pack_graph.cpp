// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_graph.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>

#include "fvkit/formats/dted.h"
#include "fvkit/formats/geotiff_dem.h"

namespace fv {
namespace pack {

namespace {

// Ground-filter windows in posts, as `fvgraph build --dem` uses them: lidar is
// bare earth; DTED from SRTM is a surface model that carries buildings.
constexpr int kDtedOpen = 11;
constexpr int kDtedClose = 5;
// Coverage is measured on this many points a side over the area.
constexpr int kCoverageGrid = 64;

bool Overlaps(const GeoRect& a, const GeoRect& b) {
  return a.ll.lat < b.ur.lat && b.ll.lat < a.ur.lat && a.ll.lon < b.ur.lon && b.ll.lon < a.ur.lon;
}

GeoRect Intersect(const GeoRect& a, const GeoRect& b) {
  return GeoRect{{std::max(a.ll.lat, b.ll.lat), std::max(a.ll.lon, b.ll.lon)},
                 {std::min(a.ur.lat, b.ur.lat), std::min(a.ur.lon, b.ur.lon)}};
}

/** One opened elevation source and the sampler the graph reads it through. */
struct Layer {
  std::unique_ptr<IElevationSource> source;
  routing::ElevationSampler raw;
  routing::ElevationSampler ground;
  double lat_step = 0.0;  ///< post spacing in degrees at the overlap's centre
  size_t report = 0;      ///< index into PackGraphReport::sources
};

/** Opens `dir` as a lidar folder if it holds GeoTIFF DEMs, else as a DTED tree. */
std::unique_ptr<IElevationSource> OpenDem(const std::string& dir, bool* lidar) {
  auto tiffs = std::make_unique<GeoTiffDemSource>(dir);
  if (tiffs->FileCount() > 0) {
    *lidar = true;
    // Graph order jumps around a file; hold each file's decoded tiles.
    tiffs->SetCacheLimitPerFile(size_t{2} << 30);
    return tiffs;
  }
  *lidar = false;
  return std::make_unique<DtedElevationSource>(dir);
}

}  // namespace

Status BuildPackGraph(const PackGraphSpec& spec, const std::string& out_path,
                      PackGraphReport* report, const GraphProgress& progress) {
  const auto t0 = std::chrono::steady_clock::now();
  PackGraphReport rep;
  auto step = [&](const std::string& what) { return !progress || progress(what); };
  auto interrupted = [] { return Status::Error(kInterrupted, "cancelled"); };

  if (spec.osm.empty()) return Status::Error(kInvalidArg, "no OSM input for the road graph");
  if (!spec.bounds.Valid()) return Status::Error(kInvalidArg, "invalid area " + spec.bounds.ToString());
  const GeoRect aoi = spec.bounds.ToGeoRect();

  if (!step("Reading roads")) return interrupted();
  routing::RoadGraphBuildOptions options;
  options.beaches = spec.beach;
  options.honor_access = spec.honor_access;
  options.clip = true;
  options.clip_box = aoi;
  if (progress) options.keep_going = [&] { return progress("Reading roads"); };
  routing::RoadGraph graph;
  Status st = routing::BuildRoadGraph(spec.osm, options, &graph, &rep.build);
  if (!st.ok()) return st;

  // Lidar first so it answers wherever it has data; job order within a kind.
  std::vector<Layer> layers;
  for (int pass = 0; pass < 2; ++pass) {
    for (const std::string& dir : spec.elevation) {
      bool lidar = false;
      std::unique_ptr<IElevationSource> src = OpenDem(dir, &lidar);
      if (lidar != (pass == 0)) continue;
      ElevationSourceReport sr;
      sr.dir = dir;
      sr.lidar = lidar;
      const GeoRect b = src->Bounds();
      sr.used = b.ur.lat > b.ll.lat && Overlaps(b, aoi);
      rep.sources.push_back(sr);
      if (!sr.used) continue;

      Layer layer;
      layer.report = rep.sources.size() - 1;
      IElevationSource* raw = src.get();
      layer.raw = [raw](double lat, double lon, float* m) {
        return raw->GetElevation(GeoPoint{lat, lon}, m).ok() && std::isfinite(*m);
      };
      layer.ground = layer.raw;
      const GeoRect over = Intersect(b, aoi);
      const GeoPoint centre{(over.ll.lat + over.ur.lat) / 2, (over.ll.lon + over.ur.lon) / 2};
      double lat_deg = 0.0, lon_deg = 0.0;
      if (src->PostSpacing(centre, &lat_deg, &lon_deg)) {
        layer.lat_step = lat_deg;
        if (!lidar && lon_deg > 0.0) {
          const GeoRect g = graph.bounds();
          const double margin = std::max(kDtedOpen, kDtedClose) * lat_deg;
          const GeoRect box{{g.ll.lat - margin, g.ll.lon - margin},
                            {g.ur.lat + margin, g.ur.lon + margin}};
          layer.ground = routing::GroundSampler(layer.raw, box, lat_deg, lon_deg, kDtedOpen,
                                                kDtedClose);
        }
      }
      layer.source = std::move(src);
      layers.push_back(std::move(layer));
    }
  }

  if (!layers.empty()) {
    if (!step("Measuring elevation coverage")) return interrupted();
    int64_t any = 0;
    std::vector<int64_t> hits(layers.size(), 0);
    for (int r = 0; r < kCoverageGrid; ++r) {
      const double lat = aoi.ll.lat + (r + 0.5) * (aoi.ur.lat - aoi.ll.lat) / kCoverageGrid;
      for (int c = 0; c < kCoverageGrid; ++c) {
        const double lon = aoi.ll.lon + (c + 0.5) * (aoi.ur.lon - aoi.ll.lon) / kCoverageGrid;
        bool covered = false;
        for (size_t i = 0; i < layers.size(); ++i) {
          float m = 0.0f;
          if (layers[i].raw(lat, lon, &m)) {
            ++hits[i];
            covered = true;
          }
        }
        if (covered) ++any;
      }
    }
    const double n = static_cast<double>(kCoverageGrid) * kCoverageGrid;
    rep.aoi_covered = static_cast<double>(any) / n;
    for (size_t i = 0; i < layers.size(); ++i) {
      rep.sources[layers[i].report].aoi_covered = static_cast<double>(hits[i]) / n;
    }
  }

  if (rep.aoi_covered > 0.0) {
    if (!step("Adding elevation")) return interrupted();
    routing::ElevationOptions elev;
    double finest = 0.0;
    for (const Layer& l : layers) {
      if (l.lat_step > 0.0 && (finest == 0.0 || l.lat_step < finest)) finest = l.lat_step;
    }
    if (finest > 0.0) elev.sample_step_m = finest * 111195.0;
    std::vector<int64_t> answered(layers.size(), 0);
    routing::ElevationSampler sampler = [&layers, &answered](double lat, double lon, float* m) {
      for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].ground(lat, lon, m)) {
          ++answered[i];
          return true;
        }
      }
      return false;
    };
    st = routing::AddElevation(sampler, elev, &graph, &rep.elevation);
    if (!st.ok()) return st;
    for (size_t i = 0; i < layers.size(); ++i) rep.sources[layers[i].report].samples = answered[i];
    rep.has_elevation = graph.has_elevation();
  }

  if (!step("Writing the road graph")) return interrupted();
  st = graph.Save(out_path);
  if (!st.ok()) return st;
  rep.nodes = graph.node_count();
  rep.arcs = graph.arc_count();
  rep.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  if (report) *report = std::move(rep);
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv
