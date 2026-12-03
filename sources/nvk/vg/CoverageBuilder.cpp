#include <nvk/vg/CoverageBuilder.h>

namespace nv::vg {

namespace {

/** Backdrop events: sorted list of (x, delta) values. */
struct Backdrop {
    Vector<std::pair<F32, F32>> events;
    Vector<std::pair<F32, F32>> pending;

    void add_interval(F32 xa, F32 xb, F32 sign) {
        if (xa > xb) {
            std::swap(xa, xb);
        }
        if (xb - xa <= 0.0F) {
            return;
        }
        pending.emplace_back(xa, sign);
        pending.emplace_back(xb, -sign);
    }

    void merge() {
        if (pending.empty()) {
            return;
        }
        events.insert(events.end(), pending.begin(), pending.end());
        pending.clear();
        std::sort(events.begin(), events.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        // Merge the events with (almost) the same x position and remove the
        // zero deltas:
        constexpr F32 MERGE_EPS = 1e-5F;
        size_t outIdx = 0;
        for (size_t i = 0; i < events.size();) {
            F32 x = events[i].first;
            F32 delta = 0.0F;
            size_t j = i;
            while (j < events.size() && events[j].first - x <= MERGE_EPS) {
                delta += events[j].second;
                ++j;
            }
            if (delta != 0.0F) {
                events[outIdx++] = {x, delta};
            }
            i = j;
        }
        events.resize(outIdx);
    }

    /** Emit the horizontal backdrop segments at y = ytop */
    void emit(F32 ytop, F32 yRef, CoverageSegmentVector& out) const {
        F32 sum = 0.0F;
        for (size_t i = 0; i + 1 < events.size(); ++i) {
            sum += events[i].second;
            F32 xa = events[i].first;
            F32 xb = events[i + 1].first;
            if (sum != 0.0F && xb > xa) {
                out.push_back({xa, ytop, xb, ytop, yRef, sum});
            }
        }
    }
};

/** Clip a segment to the y range [ya, yb]; returns false if empty. */
auto clip_y(const Edge& e, F32 ya, F32 yb, Edge& res) -> bool {
    F32 ymin = std::min(e.y0, e.y1);
    F32 ymax = std::max(e.y0, e.y1);
    if (ymax < ya || ymin > yb) {
        return false;
    }
    if (e.y0 == e.y1) {
        res = e;
        return true;
    }
    F32 dy = e.y1 - e.y0;
    F32 ta = (ya - e.y0) / dy;
    F32 tb = (yb - e.y0) / dy;
    F32 tlo = std::max(0.0F, std::min(ta, tb));
    F32 thi = std::min(1.0F, std::max(ta, tb));
    if (thi < tlo) {
        return false;
    }
    F32 dx = e.x1 - e.x0;
    res.x0 = e.x0 + dx * tlo;
    res.y0 = e.y0 + dy * tlo;
    res.x1 = e.x0 + dx * thi;
    res.y1 = e.y0 + dy * thi;
    // Snap the y values exactly on the clipping bounds:
    if (tlo == ta) {
        res.y0 = ya;
    } else if (tlo == tb) {
        res.y0 = yb;
    }
    if (thi == ta) {
        res.y1 = ya;
    } else if (thi == tb) {
        res.y1 = yb;
    }
    return true;
}

auto clamped_piece(F32 ua, F32 du, F32 sa, F32 sb) -> F32 {
    F32 len = sb - sa;
    if (len <= 0.0F) {
        return 0.0F;
    }
    F32 um = ua + du * 0.5F * (sa + sb);
    if (um >= 1.0F) {
        return len;
    }
    if (um <= 0.0F) {
        return 0.0F;
    }
    F32 va = std::clamp(ua + du * sa, 0.0F, 1.0F);
    F32 vb = std::clamp(ua + du * sb, 0.0F, 1.0F);
    return 0.5F * (va + vb) * len;
}

/** Integral of clamp(u, 0, 1) for u varying linearly from ua to ub over a
 * unit interval (numerically stable, same formulation as the HLSL shader).
 */
auto clamped_integral(F32 ua, F32 ub) -> F32 {
    F32 du = ub - ua;
    if (std::abs(du) < 1e-7F) {
        return std::clamp(ua, 0.0F, 1.0F);
    }
    F32 s0 = std::clamp((0.0F - ua) / du, 0.0F, 1.0F);
    F32 s1 = std::clamp((1.0F - ua) / du, 0.0F, 1.0F);
    F32 sa = std::min(s0, s1);
    F32 sb = std::max(s0, s1);
    return clamped_piece(ua, du, 0.0F, sa) + clamped_piece(ua, du, sa, sb) +
           clamped_piece(ua, du, sb, 1.0F);
}

} // namespace

auto CoverageBuilder::pixel_contribution(const CoverageSegment& seg, F32 px,
                                         F32 py) -> F32 {
    F32 xa = seg.x0;
    F32 ya = seg.y0;
    F32 xb = seg.x1;
    F32 yb = seg.y1;
    F32 sign = seg.weight;
    if (xa == xb) {
        return 0.0F;
    }
    if (xa > xb) {
        std::swap(xa, xb);
        std::swap(ya, yb);
        sign = -sign;
    }
    F32 l = std::max(px, xa);
    F32 r = std::min(px + 1.0F, xb);
    if (r <= l) {
        return 0.0F;
    }
    F32 slope = (yb - ya) / (xb - xa);
    F32 ul = ya + (l - xa) * slope - py;
    F32 ur = ya + (r - xa) * slope - py;
    F32 w = r - l;
    F32 covered = w * (1.0F - clamped_integral(ul, ur));
    // Note: negated so that the result uses the same winding sign convention
    // as the scanline accumulation of the Rasterizer (where an edge going
    // down contributes positively to the pixels on its right).
    return -covered * sign;
}

auto CoverageBuilder::segment_pixel_rect(const CoverageSegment& seg)
    -> IRect {
    I32 x0 = (I32)std::floor(std::min(seg.x0, seg.x1));
    I32 x1 = (I32)std::ceil(std::max(seg.x0, seg.x1));
    I32 y0 = (I32)std::floor(std::min(seg.y0, seg.y1));
    I32 y1 = (I32)std::ceil(seg.yRef);
    return {x0, y0, x1 - x0, y1 - y0};
}

void CoverageBuilder::emulate(const CoverageSegmentVector& segs, I32 w, I32 h,
                              Vector<F32>& acc) {
    acc.assign((size_t)w * h, 0.0F);
    for (const auto& seg : segs) {
        IRect r = segment_pixel_rect(seg).intersected({0, 0, w, h});
        for (I32 y = r.y; y < r.bottom(); ++y) {
            for (I32 x = r.x; x < r.right(); ++x) {
                acc[(size_t)y * w + x] +=
                    pixel_contribution(seg, (F32)x, (F32)y);
            }
        }
    }
}

void CoverageBuilder::split_tiles(const IRect& rect, I32 maxSize,
                                  Vector<IRect>& tiles) {
    if (rect.empty()) {
        return;
    }
    maxSize = std::max(1, maxSize);
    for (I32 y = rect.y; y < rect.bottom(); y += maxSize) {
        I32 h = std::min(maxSize, rect.bottom() - y);
        for (I32 x = rect.x; x < rect.right(); x += maxSize) {
            I32 w = std::min(maxSize, rect.right() - x);
            tiles.push_back({x, y, w, h});
        }
    }
}

auto CoverageBuilder::build_tile(const Edge* edges, size_t count,
                                 const IRect& tile, I32 bandHeight,
                                 CoverageSegmentVector& out) -> U32 {
    if (tile.empty()) {
        return 0;
    }

    size_t startCount = out.size();
    bandHeight = std::max(1, bandHeight);
    F32 W = (F32)tile.width;
    F32 H = (F32)tile.height;
    F32 ox = (F32)tile.x;
    F32 oy = (F32)tile.y;
    I32 nbands = (tile.height + bandHeight - 1) / bandHeight;

    Vector<Vector<Edge>> bandEdges(nbands);
    Backdrop backdrop;

    for (size_t ei = 0; ei < count; ++ei) {
        const Edge& eDev = edges[ei];
        Edge e{eDev.x0 - ox, eDev.y0 - oy, eDev.x1 - ox, eDev.y1 - oy};
        F32 dx = e.x1 - e.x0;
        if (dx == 0.0F) {
            // Vertical edges have no contribution in this formulation.
            continue;
        }

        // Clip to the x range [0, W]: the edges (or parts of edges) outside
        // of this range are never crossed by the vertical rays of the tile
        // pixels.
        F32 ta = (0.0F - e.x0) / dx;
        F32 tb = (W - e.x0) / dx;
        F32 tlo = std::max(0.0F, std::min(ta, tb));
        F32 thi = std::min(1.0F, std::max(ta, tb));
        if (thi <= tlo) {
            continue;
        }
        F32 dy = e.y1 - e.y0;
        Edge c{e.x0 + dx * tlo, e.y0 + dy * tlo, e.x0 + dx * thi,
               e.y0 + dy * thi};
        if (tlo == ta) {
            c.x0 = 0.0F;
        } else if (tlo == tb) {
            c.x0 = W;
        }
        if (thi == ta) {
            c.x1 = 0.0F;
        } else if (thi == tb) {
            c.x1 = W;
        }
        if (c.x0 == c.x1) {
            continue;
        }

        F32 sign = c.x1 > c.x0 ? 1.0F : -1.0F;
        F32 ymin = std::min(c.y0, c.y1);
        F32 ymax = std::max(c.y0, c.y1);

        if (ymin >= H) {
            // Entirely below the tile: no contribution.
            continue;
        }

        // Part above the tile: initial backdrop.
        if (ymin < 0.0F) {
            Edge above;
            if (clip_y(c, ymin, std::min(ymax, 0.0F), above)) {
                backdrop.add_interval(above.x0, above.x1, sign);
            }
        }

        if (ymax < 0.0F) {
            continue;
        }

        // Parts inside the bands:
        I32 b0 = std::max(0, (I32)std::floor(std::max(ymin, 0.0F) /
                                             (F32)bandHeight));
        I32 b1 = std::min(nbands - 1,
                          (I32)std::floor(std::min(ymax, H) / (F32)bandHeight));
        if (c.y0 == c.y1) {
            // Horizontal edge: belongs to a single band (if y == H it has no
            // contribution).
            if (c.y0 >= H) {
                continue;
            }
            I32 b = std::clamp((I32)std::floor(c.y0 / (F32)bandHeight), 0,
                               nbands - 1);
            if (c.y0 >= 0.0F) {
                bandEdges[b].push_back(c);
            }
            continue;
        }

        for (I32 b = b0; b <= b1; ++b) {
            F32 bt = F32(b * bandHeight);
            F32 bb = std::min(F32((b + 1) * bandHeight), H);
            Edge piece;
            if (!clip_y(c, bt, bb, piece)) {
                continue;
            }
            if (piece.x0 == piece.x1) {
                continue;
            }
            if (piece.y0 == piece.y1 && piece.y0 >= bb) {
                // Touches the band bottom only.
                continue;
            }
            bandEdges[b].push_back(piece);
        }
    }

    backdrop.merge();

    for (I32 b = 0; b < nbands; ++b) {
        F32 bt = F32(b * bandHeight);
        F32 bb = std::min(F32((b + 1) * bandHeight), H);

        // Backdrop segments from all the edges above this band:
        backdrop.emit(bt, bb, out);

        // Edges inside this band:
        for (const auto& e : bandEdges[b]) {
            out.push_back({e.x0, e.y0, e.x1, e.y1, bb, 1.0F});
            F32 sign = e.x1 > e.x0 ? 1.0F : -1.0F;
            backdrop.add_interval(e.x0, e.x1, sign);
        }
        backdrop.merge();
    }

    return U32(out.size() - startCount);
}

} // namespace nv::vg
