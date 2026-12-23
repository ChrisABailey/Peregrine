# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Chris Bailey
# Part of Peregrine, a cross-platform port of FalconView(tm).
# See COPYING.LESSER and NOTICE.md for the full licensing picture.

"""The peregrine.coverage package against a catalog of the CADRG and GeoTIFF test data."""

import os

import numpy as np
import pytest

import pyfvw
import pycoverage

GeoPoint = pyfvw.geo.GeoPoint
ATLANTA = GeoPoint(33.75, -84.39)


def _testdata(sub):
    d = os.environ.get("FVW_TESTDATA_DIR")
    path = os.path.join(d, sub) if d else None
    return path if path and os.path.isdir(path) else None


@pytest.fixture
def bound():
    """A Coverage overlay bound to a host whose catalog holds the rpf and geotiff test data."""
    rpf, gtif = _testdata("rpf"), _testdata("geotiff")
    if rpf is None or gtif is None:
        pytest.skip("no TestData")
    pyfvw.catalog.register_builtin_formats()
    cat = pyfvw.catalog.Catalog()
    cat.scan(cat.add_data_source(rpf, "cadrg"))
    cat.scan(cat.add_data_source(gtif, "geotiff"))
    mgr = pyfvw.overlay.OverlayManager()
    cov = pycoverage.Coverage()
    mgr.add(cov)
    host = pyfvw.overlay.ManagerHost(mgr)
    host.set_catalog(cat)
    host.bind(cov)
    yield cov, cat
    host.unbind(cov)


def _projection(center, scale):
    proj = pyfvw.engine.MapProjection()
    proj.set_surface_size(800, 600)
    proj.set_center(center)
    proj.set_scale(scale)
    return proj


def _leaves(node):
    return [node] if not node.children else [l for c in node.children for l in _leaves(c)]


def test_tree_is_map_type_then_product_then_series(bound):
    cov, cat = bound
    tree = cov.sublayers()
    assert [n.label for n in tree] == ["Raster"]
    products = [p.label for p in tree[0].children]
    assert products == ["CADRG", "GeoTIFF"]
    names = {s.display_name for s in cat.series()}
    leaves = _leaves(tree[0])
    assert {l.label for l in leaves} == names
    assert all(l.shown and l.detail.endswith(("file", "files")) for l in leaves)
    cadrg = [l.label for l in tree[0].children[0].children]
    # Coarse scales first: GNC 1:5 M before JNC 1:2 M before LFC 1:500 K.
    assert cadrg.index("GNC 1:5 M") < cadrg.index("JNC 1:2 M") < cadrg.index("LFC 1:500 K")


def test_hiding_a_series_takes_its_tiles_out_of_hits_and_the_tree(bound):
    cov, _ = bound
    proj = _projection(ATLANTA, 500000)
    x, y = proj.geo_to_surface(ATLANTA)
    hits = cov.tiles_at(proj, x, y)
    assert hits, "Atlanta is under the CADRG test data"
    finest = hits[0][0]
    cov.set_sublayers_shown([finest.key], False)
    assert all(e.key != finest.key for e, _ in cov.tiles_at(proj, x, y))
    leaf = next(l for l in _leaves(cov.sublayers()[0]) if l.id == finest.key)
    assert not leaf.shown
    cov.set_sublayers_shown([finest.key], True)
    assert cov.tiles_at(proj, x, y)[0][0].key == finest.key


def test_hover_names_the_file_and_get_info_lists_every_file(bound):
    cov, _ = bound
    proj = _projection(ATLANTA, 500000)
    x, y = proj.geo_to_surface(ATLANTA)
    hits = cov.hit_test_point(proj, x, y, 4)
    assert len(hits) == 1
    tip = hits[0].hint.tool_tip
    path = tip.split("\n")[0]
    assert os.path.isfile(path)
    sheet = cov.item_info(proj, x, y, 4)
    files = [r.value for r in sheet.rows if r.key == "File"]
    assert files[0] == path and len(files) == len(cov.tiles_at(proj, x, y))


def test_draws_outlines_where_the_coverage_is(bound):
    cov, _ = bound
    proj = _projection(ATLANTA, 2000000)
    canvas = pyfvw.canvas.CpuCanvas(800, 600)
    canvas.clear((0, 0, 0, 0))
    cov.on_draw(proj, canvas)
    pixels = np.asarray(canvas.buffer)
    assert (pixels[..., 3] > 0).sum() > 1000
    cov.set_sublayers_shown([e.key for e in cov.series.values()], False)
    canvas.clear((0, 0, 0, 0))
    cov.on_draw(proj, canvas)
    assert (np.asarray(canvas.buffer)[..., 3] > 0).sum() == 0


def test_a_removed_source_leaves_no_rows_in_the_tree():
    """A removed source's series are gone from the catalog and from the tree."""
    rpf, gtif = _testdata("rpf"), _testdata("geotiff")
    if rpf is None or gtif is None:
        pytest.skip("no TestData")
    pyfvw.catalog.register_builtin_formats()
    cat = pyfvw.catalog.Catalog()
    cat.scan(cat.add_data_source(rpf, "cadrg"))
    gone = cat.add_data_source(gtif, "geotiff")
    cat.scan(gone)
    cat.remove_data_source(gone)
    assert all(s.format == "cadrg" for s in cat.series())
    mgr = pyfvw.overlay.OverlayManager()
    cov = pycoverage.Coverage()
    mgr.add(cov)
    host = pyfvw.overlay.ManagerHost(mgr)
    host.set_catalog(cat)
    host.bind(cov)
    try:
        assert [p.label for p in cov.sublayers()[0].children][0] == "GNC 1:5 M"
        assert all(e.format == "cadrg" and e.files > 0 for e in cov.series.values())
    finally:
        host.unbind(cov)
