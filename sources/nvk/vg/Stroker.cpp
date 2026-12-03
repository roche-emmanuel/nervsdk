#include <nvk/vg/Stroker.h>

namespace nv::vg {

namespace {

constexpr F32 POINT_EPS = 1e-5F;

auto normal_of(const Vec2f& d) -> Vec2f { return {-d.y(), d.x()}; }

/** Number of segments needed to approximate an arc of the given angle and
 * radius with the given tolerance. */
auto arc_segments(F32 angle, F32 radius, F32 tolerance) -> U32 {
    angle = std::abs(angle);
    if (radius <= tolerance) {
        return std::max(1U, (U32)std::ceil(angle / (F32)(nv::PI * 0.5)));
    }
    F32 step = 2.0F * std::acos(1.0F - tolerance / radius);
    step = std::max(step, 0.01F);
    return std::clamp((U32)std::ceil(angle / step), 1U, 256U);
}

/** Shoelace signed area of a polygon */
auto signed_area(const Vector<Vec2f>& pts) -> F64 {
    F64 area = 0.0;
    size_t n = pts.size();
    for (size_t i = 0; i < n; ++i) {
        const auto& p = pts[i];
        const auto& q = pts[(i + 1) % n];
        area += (F64)p.x() * q.y() - (F64)q.x() * p.y();
    }
    return area * 0.5;
}

/** Make sure that the polygons in [first, end) contribute a positive
 * winding: this allows several stroke outlines (eg. overlapping sub-paths or
 * dashes going in opposite directions) to be merged with the NonZero rule
 * without cancelling each other. */
void normalize_orientation(Polylines& polys, size_t first) {
    F64 total = 0.0;
    for (size_t i = first; i < polys.size(); ++i) {
        total += signed_area(polys[i].points);
    }
    if (total < 0.0) {
        for (size_t i = first; i < polys.size(); ++i) {
            std::reverse(polys[i].points.begin(), polys[i].points.end());
        }
    }
}

struct StrokeContext {
    F32 hw{0.5F}; // half width
    LineCap cap{LineCap::Butt};
    LineJoin join{LineJoin::Miter};
    F32 miterLimit{4.0F};
    F32 tolerance{0.25F};

    /** Add the points of an arc centered on c, starting at c + hw*u0 and
     * rotating by 'angle' radians. The start point is NOT added, the end
     * point is added. */
    void add_arc(Vector<Vec2f>& out, const Vec2f& ctr, const Vec2f& u0,
                 F32 angle) const {
        U32 n = arc_segments(angle, hw, tolerance);
        F32 a0 = std::atan2(u0.y(), u0.x());
        for (U32 i = 1; i <= n; ++i) {
            F32 a = a0 + angle * F32(i) / F32(n);
            out.emplace_back(ctr.x() + hw * std::cos(a),
                             ctr.y() + hw * std::sin(a));
        }
    }

    /** Signed angle between two unit vectors. If they are opposite, the sign
     * is selected so that the rotation goes through the 'through' direction.
     */
    static auto rotation_angle(const Vec2f& u0, const Vec2f& u1,
                               const Vec2f& through) -> F32 {
        F32 crs = u0.cross(u1);
        F32 dot = u0.dot(u1);
        if (std::abs(crs) < 1e-6F && dot < 0.0F) {
            // U-turn: rotate towards 'through':
            Vec2f r90(-u0.y(), u0.x());
            return r90.dot(through) >= 0.0F ? (F32)nv::PI : -(F32)nv::PI;
        }
        return std::atan2(crs, dot);
    }

    /** Add the join points on the left side of the vertex p, between the
     * incoming segment (direction d0, normal n0) and the outgoing segment
     * (direction d1, normal n1). */
    void add_join(Vector<Vec2f>& out, const Vec2f& p, const Vec2f& d0,
                  const Vec2f& n0, const Vec2f& d1, const Vec2f& n1) const {
        Vec2f a = p + n0 * hw;
        Vec2f b = p + n1 * hw;

        F32 crs = d0.cross(d1);
        F32 dot = d0.dot(d1);

        if (std::abs(crs) < 1e-6F && dot > 0.0F) {
            // Straight continuation:
            out.push_back(a);
            return;
        }

        bool uturn = std::abs(crs) < 1e-6F && dot <= 0.0F;

        // With n = rot90(d), the path turns towards +n when cross > 0, which
        // means the left (+n) side is the inner side of the turn.
        bool inner = !uturn && crs > 0.0F;

        if (inner) {
            // Go through the pivot point to avoid any "show through"
            // artefact when the segments are shorter than the stroke width.
            out.push_back(a);
            out.push_back(p);
            out.push_back(b);
            return;
        }

        // Outer join:
        switch (join) {
        case LineJoin::Round: {
            out.push_back(a);
            F32 angle = rotation_angle(n0, n1, d0);
            add_arc(out, p, n0, angle);
            out.back() = b; // ensure exact end point
            return;
        }
        case LineJoin::Miter: {
            F32 denom = 1.0F + n0.dot(n1);
            if (!uturn && denom > 1e-6F) {
                Vec2f m = (n0 + n1) / denom;
                if (m.length() <= miterLimit) {
                    out.push_back(p + m * hw);
                    return;
                }
            }
            // Fallback to bevel:
            out.push_back(a);
            out.push_back(b);
            return;
        }
        case LineJoin::Bevel:
        default:
            out.push_back(a);
            out.push_back(b);
            return;
        }
    }

    /** Add the cap points at the end point p of a polyline arriving with
     * direction d (left normal n). The point p + hw*n is assumed to be
     * already added, and the point p - hw*n is added at the end. */
    void add_cap(Vector<Vec2f>& out, const Vec2f& p, const Vec2f& d,
                 const Vec2f& n) const {
        switch (cap) {
        case LineCap::Square: {
            Vec2f ext = d * hw;
            out.push_back(p + n * hw + ext);
            out.push_back(p - n * hw + ext);
            out.push_back(p - n * hw);
            break;
        }
        case LineCap::Round: {
            F32 angle = rotation_angle(n, n * -1.0F, d);
            add_arc(out, p, n, angle);
            out.back() = p - n * hw;
            break;
        }
        case LineCap::Butt:
        default:
            out.push_back(p - n * hw);
            break;
        }
    }

    /** Add the left side of an open polyline (first point, interior joins,
     * last point). */
    void add_side(Vector<Vec2f>& out, const Vector<Vec2f>& pts,
                  const Vector<Vec2f>& dirs, const Vector<Vec2f>& nrms,
                  bool reversed) const {
        size_t nseg = dirs.size();
        auto dir = [&](size_t i) -> Vec2f {
            return reversed ? dirs[nseg - 1 - i] * -1.0F : dirs[i];
        };
        auto nrm = [&](size_t i) -> Vec2f {
            return reversed ? nrms[nseg - 1 - i] * -1.0F : nrms[i];
        };
        auto pt = [&](size_t i) -> const Vec2f& {
            return reversed ? pts[pts.size() - 1 - i] : pts[i];
        };

        out.push_back(pt(0) + nrm(0) * hw);
        for (size_t i = 1; i < nseg; ++i) {
            add_join(out, pt(i), dir(i - 1), nrm(i - 1), dir(i), nrm(i));
        }
        // last point of the side:
        out.push_back(pt(nseg) + nrm(nseg - 1) * hw);
    }

    void add_dot(Polylines& output, const Vec2f& p) const {
        Polyline poly;
        poly.closed = true;
        if (cap == LineCap::Round) {
            U32 n = std::max(8U, arc_segments(2.0F * (F32)nv::PI, hw,
                                              tolerance));
            for (U32 i = 0; i < n; ++i) {
                F32 a = 2.0F * (F32)nv::PI * F32(i) / F32(n);
                poly.points.emplace_back(p.x() + hw * std::cos(a),
                                         p.y() + hw * std::sin(a));
            }
        } else if (cap == LineCap::Square) {
            poly.points.emplace_back(p.x() - hw, p.y() - hw);
            poly.points.emplace_back(p.x() + hw, p.y() - hw);
            poly.points.emplace_back(p.x() + hw, p.y() + hw);
            poly.points.emplace_back(p.x() - hw, p.y() + hw);
        } else {
            return;
        }
        output.push_back(std::move(poly));
    }

    void stroke_polyline(const Polyline& line, Polylines& output) const {
        // Remove the duplicated consecutive points:
        Vector<Vec2f> pts;
        pts.reserve(line.points.size());
        for (const auto& p : line.points) {
            if (pts.empty() || (p - pts.back()).length2() > POINT_EPS * POINT_EPS) {
                pts.push_back(p);
            }
        }
        bool closed = line.closed;
        if (closed && pts.size() > 1 &&
            (pts.back() - pts.front()).length2() <= POINT_EPS * POINT_EPS) {
            pts.pop_back();
        }

        if (pts.empty()) {
            return;
        }

        if (pts.size() == 1) {
            // Zero length sub-path:
            if (!closed) {
                add_dot(output, pts[0]);
            }
            return;
        }

        size_t npts = pts.size();
        size_t nseg = closed ? npts : npts - 1;
        Vector<Vec2f> dirs(nseg);
        Vector<Vec2f> nrms(nseg);
        for (size_t i = 0; i < nseg; ++i) {
            Vec2f d = pts[(i + 1) % npts] - pts[i];
            d.normalize();
            dirs[i] = d;
            nrms[i] = normal_of(d);
        }

        if (!closed) {
            Polyline poly;
            poly.closed = true;
            auto& out = poly.points;
            out.reserve(npts * 4 + 16);

            // left side forward:
            add_side(out, pts, dirs, nrms, false);
            // end cap:
            add_cap(out, pts.back(), dirs.back(), nrms.back());
            // The cap already added the first point of the reversed side, so
            // we skip it:
            size_t mark = out.size();
            add_side(out, pts, dirs, nrms, true);
            out.erase(out.begin() + (I64)mark);
            // start cap (arriving on the start point in reverse direction):
            add_cap(out, pts.front(), dirs.front() * -1.0F,
                    nrms.front() * -1.0F);
            // The last point added by the cap is the first point of the
            // polygon:
            out.pop_back();
            output.push_back(std::move(poly));
            return;
        }

        // Closed polyline: two loops (left side forward, right side
        // backward):
        for (int side = 0; side < 2; ++side) {
            Polyline poly;
            poly.closed = true;
            auto& out = poly.points;
            out.reserve(npts * 4);
            bool rev = side == 1;
            for (size_t k = 0; k < npts; ++k) {
                // vertex index and incoming/outgoing segments:
                size_t vi = rev ? (npts - k) % npts : k;
                Vec2f p = pts[vi];
                Vec2f d0;
                Vec2f n0;
                Vec2f d1;
                Vec2f n1;
                if (!rev) {
                    size_t segIn = (vi + nseg - 1) % nseg;
                    size_t segOut = vi;
                    d0 = dirs[segIn];
                    n0 = nrms[segIn];
                    d1 = dirs[segOut];
                    n1 = nrms[segOut];
                } else {
                    // Reversed traversal: we arrive on vi through segment vi
                    // (reversed) and leave through segment vi-1 (reversed).
                    size_t segIn = vi;
                    size_t segOut = (vi + nseg - 1) % nseg;
                    d0 = dirs[segIn] * -1.0F;
                    n0 = nrms[segIn] * -1.0F;
                    d1 = dirs[segOut] * -1.0F;
                    n1 = nrms[segOut] * -1.0F;
                }
                add_join(out, p, d0, n0, d1, n1);
            }
            output.push_back(std::move(poly));
        }
    }
};

} // namespace

auto StrokeStyle::has_dashes() const -> bool {
    if (dashes.empty()) {
        return false;
    }
    F32 total = 0.0F;
    for (auto v : dashes) {
        if (v < 0.0F || !std::isfinite(v)) {
            return false;
        }
        total += v;
    }
    return total > 0.0F;
}

void Stroker::stroke(const Polylines& input, const StrokeStyle& style,
                     F32 tolerance, Polylines& output) {
    if (style.width <= 0.0F) {
        return;
    }

    StrokeContext ctx;
    ctx.hw = style.width * 0.5F;
    ctx.cap = style.cap;
    ctx.join = style.join;
    ctx.miterLimit = std::max(1.0F, style.miterLimit);
    ctx.tolerance = std::max(tolerance, 1e-3F);

    for (const auto& line : input) {
        size_t first = output.size();
        ctx.stroke_polyline(line, output);
        normalize_orientation(output, first);
    }
}

void Stroker::normalize_fill_orientation(Polylines& polys) {
    normalize_orientation(polys, 0);
}

void Stroker::dash(const Polylines& input, const Vector<F32>& patternIn,
                   F32 offset, Polylines& output) {
    Vector<F32> pattern = patternIn;
    if (pattern.size() % 2 == 1) {
        pattern.insert(pattern.end(), patternIn.begin(), patternIn.end());
    }

    F32 total = 0.0F;
    for (auto v : pattern) {
        total += v;
    }
    if (pattern.empty() || total <= 0.0F) {
        output.insert(output.end(), input.begin(), input.end());
        return;
    }

    size_t plen = pattern.size();

    for (const auto& line : input) {
        if (line.points.size() < 2) {
            continue;
        }

        Vector<Vec2f> pts = line.points;
        if (line.closed) {
            pts.push_back(pts.front());
        }

        // Initial pattern state from the offset:
        F32 o = std::fmod(offset, total);
        if (o < 0.0F) {
            o += total;
        }
        size_t idx = 0;
        F32 rem = pattern[0];
        bool on = true;
        while (o > 0.0F) {
            if (o >= rem) {
                o -= rem;
                idx = (idx + 1) % plen;
                rem = pattern[idx];
                on = !on;
            } else {
                rem -= o;
                o = 0.0F;
            }
        }

        Polyline cur;
        if (on) {
            cur.points.push_back(pts[0]);
        }

        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            const Vec2f& p = pts[i];
            const Vec2f& q = pts[i + 1];
            F32 segLen = (q - p).length();
            if (segLen <= 0.0F) {
                continue;
            }
            F32 pos = 0.0F;
            while (segLen - pos > rem) {
                pos += rem;
                Vec2f pt = p + (q - p) * (pos / segLen);
                if (on) {
                    cur.points.push_back(pt);
                    output.push_back(std::move(cur));
                    cur = Polyline();
                } else {
                    cur.points.clear();
                    cur.points.push_back(pt);
                }
                on = !on;
                idx = (idx + 1) % plen;
                rem = pattern[idx];
            }
            rem -= (segLen - pos);
            if (on) {
                cur.points.push_back(q);
            }
        }

        if (on && cur.points.size() >= 2) {
            output.push_back(std::move(cur));
        }
    }
}

void Stroker::stroke_path(const Path& path, const StrokeStyle& style,
                          const Transform& xf, F32 tolerance,
                          Polylines& output) {
    F32 scale = xf.max_scale();
    if (scale <= 0.0F || style.width <= 0.0F) {
        return;
    }
    F32 userTol = tolerance / scale;

    Polylines lines;
    path.flatten(lines, userTol);

    Polylines strokeInput;
    const Polylines* src = &lines;
    if (style.has_dashes()) {
        Stroker::dash(lines, style.dashes, style.dashOffset, strokeInput);
        src = &strokeInput;
    }

    size_t first = output.size();
    Stroker::stroke(*src, style, userTol, output);

    if (!xf.is_identity()) {
        for (size_t i = first; i < output.size(); ++i) {
            for (auto& p : output[i].points) {
                p = xf.apply(p);
            }
        }
    }
}

} // namespace nv::vg
