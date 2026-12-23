// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// fvkit/formats/frame_metadata.h — a map frame's own format metadata, as
/// key/value rows for display (the Map Info sheet). Each format that can read
/// its headers fills `FormatFactories::describe_frame`; the readers live
/// beside the format adapters and are declared here.
#pragma once

#include <string>
#include <vector>

#include "fvkit/geo.h"  // Status

namespace fv {

/// One metadata field of a frame file, labelled for a person to read.
struct FrameMetadataRow {
  std::string key;
  std::string value;
};

/// RPF/NITF header fields of a CADRG frame file: producer, file date, RPF
/// specification, security, series, scale, zone, frame number, edition.
Status DescribeCadrgFrame(const std::string& path, std::vector<FrameMetadataRow>* out);

/// TIFF tags and GeoKeys of a GeoTIFF: image layout, text tags, model and
/// raster type, coordinate system codes, units, citations, pixel scale, tiepoint.
Status DescribeGeoTiffFrame(const std::string& path, std::vector<FrameMetadataRow>* out);

/// UHL, DSI and ACC records of a DTED cell file (MIL-PRF-89020B layout).
Status DescribeDtedFrame(const std::string& path, std::vector<FrameMetadataRow>* out);

/// gpkg_contents, spatial reference and tile matrix range of a GeoPackage
/// tile pack. `path` may carry the catalog's "#z=<k>" level suffix.
Status DescribeTilePackFrame(const std::string& path, std::vector<FrameMetadataRow>* out);

}  // namespace fv
