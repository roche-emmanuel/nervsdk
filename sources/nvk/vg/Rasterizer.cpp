#include <nvk/vg/Rasterizer.h>

namespace nv::vg {

auto CoverageMask::total() const -> F64 {
    F64 sum = 0.0;
    for (auto v : values) {
        sum += v;
    }
    return sum;
}

void Rasterizer::add_polygon(const Vector<Vec2f>& pts, EdgeVector& edges) {
    size_t n = pts.size();
    if (n < 2) {
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        const Vec2f& p0 = pts[i];
        const Vec2f& p1 = pts[(i + 1) % n];
        if (p0.y() == p1.y()) {
            // Horizontal edges have no contribution in the scanline
            // accumulation, but we keep them for the GPU band algorithm which
            // relies on the x extent of the edges:
            if (p0.x() == p1.x()) {
                continue;
            }
        }
        edges.push_back({p0.x(), p0.y(), p1.x(), p1.y()});
    }
}

void Rasterizer::add_polygons(const Polylines& polys, EdgeVector& edges) {
    for (const auto& pl : polys) {
        add_polygon(pl.points, edges);
    }
}

auto Rasterizer::edge_bounds(const Edge* edges, size_t count) -> Rect {
    Rect r = Rect::invalid();
    for (size_t i = 0; i < count; ++i) {
        const auto& e = edges[i];
        r.extend(e.x0, e.y0);
        r.extend(e.x1, e.y1);
    }
    return r;
}

namespace {

/** Accumulation buffer (font-rs algorithm) */
struct Accumulator {
    I32 w{0};
    I32 h{0};
    I32 stride{0};
    Vector<F32> a;

    Accumulator(I32 width, I32 height)
        : w(width), h(height), stride(width + 2),
          a((size_t)(width + 2) * height, 0.0F) {}

    // Line with x coordinates in [0, w]
    void draw_line(F32 x0, F32 y0, F32 x1, F32 y1) {
        if (y0 == y1) {
            return;
        }
        F32 dir = 1.0F;
        if (y0 > y1) {
            std::swap(x0, x1);
            std::swap(y0, y1);
            dir = -1.0F;
        }
        F32 dxdy = (x1 - x0) / (y1 - y0);
        F32 x = x0;
        if (y0 < 0.0F) {
            x -= y0 * dxdy;
        }
        I32 ystart = std::max(0, (I32)std::floor(y0));
        I32 yend = std::min(h, (I32)std::ceil(y1));
        for (I32 y = ystart; y < yend; ++y) {
            F32* row = a.data() + (size_t)y * stride;
            F32 dy = std::min(F32(y + 1), y1) - std::max(F32(y), y0);
            F32 xnext = x + dxdy * dy;
            F32 d = dy * dir;
            F32 xa = x;
            F32 xb = xnext;
            if (xa > xb) {
                std::swap(xa, xb);
            }
            // Safety clamping (input is expected in [0,w]):
            xa = std::clamp(xa, 0.0F, (F32)w);
            xb = std::clamp(xb, 0.0F, (F32)w);

            F32 x0floor = std::floor(xa);
            I32 x0i = (I32)x0floor;
            F32 x1ceil = std::ceil(xb);
            I32 x1i = (I32)x1ceil;
            if (x1i <= x0i + 1) {
                F32 xmf = 0.5F * (xa + xb) - x0floor;
                row[x0i] += d - d * xmf;
                row[x0i + 1] += d * xmf;
            } else {
                F32 s = 1.0F / (xb - xa);
                F32 x0f = xa - x0floor;
                F32 a0 = 0.5F * s * (1.0F - x0f) * (1.0F - x0f);
                F32 x1f = xb - x1ceil + 1.0F;
                F32 am = 0.5F * s * x1f * x1f;
                row[x0i] += d * a0;
                if (x1i == x0i + 2) {
                    row[x0i + 1] += d * (1.0F - a0 - am);
                } else {
                    F32 a1 = s * (1.5F - x0f);
                    row[x0i + 1] += d * (a1 - a0);
                    for (I32 xi = x0i + 2; xi < x1i - 1; ++xi) {
                        row[xi] += d * s;
                    }
                    F32 a2 = a1 + F32(x1i - x0i - 3) * s;
                    row[x1i - 1] += d * (1.0F - a2 - am);
                }
                row[x1i] += d * am;
            }
            x = xnext;
        }
    }

    // Add a line with any x coordinates: the parts outside of [0,w] are
    // projected on the left/right borders (which preserves the winding
    // number of the visible pixels).
    void add_line(F32 x0, F32 y0, F32 x1, F32 y1) {
        if (y0 == y1) {
            return;
        }
        F32 fw = (F32)w;

        // Split at x = 0 and x = w:
        F32 ts[4] = {0.0F, 1.0F, 1.0F, 1.0F};
        int nt = 1;
        F32 dx = x1 - x0;
        if (dx != 0.0F) {
            F32 t0 = (0.0F - x0) / dx;
            F32 t1 = (fw - x0) / dx;
            if (t0 > 0.0F && t0 < 1.0F) {
                ts[nt++] = t0;
            }
            if (t1 > 0.0F && t1 < 1.0F) {
                ts[nt++] = t1;
            }
        }
        ts[nt++] = 1.0F;
        std::sort(ts, ts + nt);

        for (int i = 0; i + 1 < nt; ++i) {
            F32 ta = ts[i];
            F32 tb = ts[i + 1];
            if (tb <= ta) {
                continue;
            }
            F32 xa = x0 + dx * ta;
            F32 ya = y0 + (y1 - y0) * ta;
            F32 xb = x0 + dx * tb;
            F32 yb = y0 + (y1 - y0) * tb;
            F32 xm = 0.5F * (xa + xb);
            if (xm <= 0.0F) {
                xa = 0.0F;
                xb = 0.0F;
            } else if (xm >= fw) {
                // Invisible: contributes only to the pixels after the right
                // border.
                continue;
            }
            draw_line(xa, ya, xb, yb);
        }
    }
};

} // namespace

void Rasterizer::accumulate(const Edge* edges, size_t count,
                            const IRect& rect, Vector<F32>& acc) {
    acc.assign((size_t)std::max(0, rect.width) * std::max(0, rect.height),
               0.0F);
    if (rect.empty()) {
        return;
    }

    Accumulator accu(rect.width, rect.height);
    F32 ox = (F32)rect.x;
    F32 oy = (F32)rect.y;
    for (size_t i = 0; i < count; ++i) {
        const auto& e = edges[i];
        accu.add_line(e.x0 - ox, e.y0 - oy, e.x1 - ox, e.y1 - oy);
    }

    for (I32 y = 0; y < rect.height; ++y) {
        const F32* src = accu.a.data() + (size_t)y * accu.stride;
        F32* dst = acc.data() + (size_t)y * rect.width;
        F32 sum = 0.0F;
        for (I32 x = 0; x < rect.width; ++x) {
            sum += src[x];
            dst[x] = sum;
        }
    }
}

void Rasterizer::rasterize(const Edge* edges, size_t count, FillRule rule,
                           const IRect& clip, CoverageMask& out) {
    out.rect = {};
    out.values.clear();
    if (count == 0) {
        return;
    }

    Rect bounds = edge_bounds(edges, count);
    IRect rect = bounds.to_irect().intersected(clip);
    if (rect.empty()) {
        out.rect = rect;
        return;
    }

    accumulate(edges, count, rect, out.values);
    out.rect = rect;
    for (auto& v : out.values) {
        v = apply_fill_rule(v, rule);
    }
}

} // namespace nv::vg
