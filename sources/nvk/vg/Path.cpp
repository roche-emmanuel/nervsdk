#include <nvk/vg/Path.h>

namespace nv::vg {

// Length proportional to radius of a cubic bezier handle for 90deg arcs.
constexpr F32 KAPPA90 = 0.5522847493F;
constexpr F32 TWO_PI = (F32)(2.0 * nv::PI);

void Path::clear() {
    _verbs.clear();
    _points.clear();
    _current = {};
    _subpathStart = {};
    _hasCurrent = false;
    _needsMove = false;
    _lastCurve = LastCurve::None;
    _lastCtrl = {};
}

void Path::ensure_subpath(F32 x, F32 y) {
    if (!_hasCurrent) {
        move_to(x, y);
        return;
    }

    if (_needsMove) {
        // Start a new sub-path at the start point of the previous one:
        Vec2f st = _subpathStart;
        move_to(st.x(), st.y());
    }
}

auto Path::move_to(F32 x, F32 y) -> Path& {
    // Successive move commands: only keep the last one.
    if (!_verbs.empty() && _verbs.back() == Verb::Move) {
        _points.back().set(x, y);
    } else {
        _verbs.push_back(Verb::Move);
        _points.emplace_back(x, y);
    }
    _current.set(x, y);
    _subpathStart.set(x, y);
    _hasCurrent = true;
    _needsMove = false;
    _lastCurve = LastCurve::None;
    return *this;
}

auto Path::line_to(F32 x, F32 y) -> Path& {
    if (!_hasCurrent) {
        // canvas semantic: lineTo without current point is a moveTo
        return move_to(x, y);
    }
    ensure_subpath(x, y);
    _verbs.push_back(Verb::Line);
    _points.emplace_back(x, y);
    _current.set(x, y);
    _lastCurve = LastCurve::None;
    return *this;
}

auto Path::quad_to(F32 cx, F32 cy, F32 x, F32 y) -> Path& {
    ensure_subpath(cx, cy);
    _verbs.push_back(Verb::Quad);
    _points.emplace_back(cx, cy);
    _points.emplace_back(x, y);
    _current.set(x, y);
    _lastCurve = LastCurve::Quad;
    _lastCtrl.set(cx, cy);
    return *this;
}

auto Path::cubic_to(F32 c1x, F32 c1y, F32 c2x, F32 c2y, F32 x, F32 y)
    -> Path& {
    ensure_subpath(c1x, c1y);
    _verbs.push_back(Verb::Cubic);
    _points.emplace_back(c1x, c1y);
    _points.emplace_back(c2x, c2y);
    _points.emplace_back(x, y);
    _current.set(x, y);
    _lastCurve = LastCurve::Cubic;
    _lastCtrl.set(c2x, c2y);
    return *this;
}

auto Path::close() -> Path& {
    if (!_hasCurrent || _needsMove) {
        // Nothing to close.
        return *this;
    }
    _verbs.push_back(Verb::Close);
    _current = _subpathStart;
    _needsMove = true;
    _lastCurve = LastCurve::None;
    return *this;
}

auto Path::H(F32 x) -> Path& { return line_to(x, _current.y()); }
auto Path::V(F32 y) -> Path& { return line_to(_current.x(), y); }

auto Path::S(F32 c2x, F32 c2y, F32 x, F32 y) -> Path& {
    Vec2f c1 = _current;
    if (_lastCurve == LastCurve::Cubic) {
        c1 = _current * 2.0F - _lastCtrl;
    }
    return cubic_to(c1.x(), c1.y(), c2x, c2y, x, y);
}

auto Path::T(F32 x, F32 y) -> Path& {
    Vec2f c1 = _current;
    if (_lastCurve == LastCurve::Quad) {
        c1 = _current * 2.0F - _lastCtrl;
    }
    return quad_to(c1.x(), c1.y(), x, y);
}

auto Path::m(F32 dx, F32 dy) -> Path& {
    return move_to(_current.x() + dx, _current.y() + dy);
}
auto Path::l(F32 dx, F32 dy) -> Path& {
    return line_to(_current.x() + dx, _current.y() + dy);
}
auto Path::h(F32 dx) -> Path& {
    return line_to(_current.x() + dx, _current.y());
}
auto Path::v(F32 dy) -> Path& {
    return line_to(_current.x(), _current.y() + dy);
}
auto Path::c(F32 c1x, F32 c1y, F32 c2x, F32 c2y, F32 dx, F32 dy) -> Path& {
    F32 px = _current.x();
    F32 py = _current.y();
    return cubic_to(px + c1x, py + c1y, px + c2x, py + c2y, px + dx, py + dy);
}
auto Path::s(F32 c2x, F32 c2y, F32 dx, F32 dy) -> Path& {
    F32 px = _current.x();
    F32 py = _current.y();
    return S(px + c2x, py + c2y, px + dx, py + dy);
}
auto Path::q(F32 cx, F32 cy, F32 dx, F32 dy) -> Path& {
    F32 px = _current.x();
    F32 py = _current.y();
    return quad_to(px + cx, py + cy, px + dx, py + dy);
}
auto Path::t(F32 dx, F32 dy) -> Path& {
    return T(_current.x() + dx, _current.y() + dy);
}
auto Path::a(F32 rx, F32 ry, F32 xAxisRotationDeg, bool largeArc, bool sweep,
             F32 dx, F32 dy) -> Path& {
    return A(rx, ry, xAxisRotationDeg, largeArc, sweep, _current.x() + dx,
             _current.y() + dy);
}

void Path::add_arc_segments(F32 cx, F32 cy, F32 rx, F32 ry, F32 phi,
                            F32 theta0, F32 dtheta, const Vec2f* endPoint) {
    if (dtheta == 0.0F) {
        return;
    }

    // Split into segments of at most 90 degrees:
    U32 nsegs = std::max(
        1U, (U32)std::ceil(std::abs(dtheta) / (F32)(nv::PI * 0.5) - 1e-4F));
    F32 delta = dtheta / F32(nsegs);
    F32 alpha = 4.0F / 3.0F * std::tan(delta / 4.0F);

    F32 cphi = std::cos(phi);
    F32 sphi = std::sin(phi);

    auto map = [&](F32 ux, F32 uy) -> Vec2f {
        F32 x = rx * ux;
        F32 y = ry * uy;
        return {cx + cphi * x - sphi * y, cy + sphi * x + cphi * y};
    };

    F32 th = theta0;
    F32 c0 = std::cos(th);
    F32 s0 = std::sin(th);
    for (U32 i = 0; i < nsegs; ++i) {
        F32 th1 = theta0 + delta * F32(i + 1);
        F32 c1 = std::cos(th1);
        F32 s1 = std::sin(th1);

        Vec2f p1 = map(c0 - alpha * s0, s0 + alpha * c0);
        Vec2f p2 = map(c1 + alpha * s1, s1 - alpha * c1);
        Vec2f p3 = map(c1, s1);
        if (i == nsegs - 1 && endPoint != nullptr) {
            p3 = *endPoint;
        }
        cubic_to(p1.x(), p1.y(), p2.x(), p2.y(), p3.x(), p3.y());

        c0 = c1;
        s0 = s1;
        th = th1;
    }
}

auto Path::A(F32 rx, F32 ry, F32 xAxisRotationDeg, bool largeArc, bool sweep,
             F32 x, F32 y) -> Path& {
    // Implementation of the SVG "endpoint to center parameterization"
    // conversion (SVG 1.1, appendix F.6.5 & F.6.6).
    if (!_hasCurrent) {
        return move_to(x, y);
    }
    ensure_subpath(x, y);

    F32 x1 = _current.x();
    F32 y1 = _current.y();

    if (x1 == x && y1 == y) {
        // The arc is omitted entirely.
        return *this;
    }

    rx = std::abs(rx);
    ry = std::abs(ry);
    if (rx == 0.0F || ry == 0.0F) {
        return line_to(x, y);
    }

    F32 phi = xAxisRotationDeg * (F32)nv::PI / 180.0F;
    F32 cphi = std::cos(phi);
    F32 sphi = std::sin(phi);

    F32 dx2 = (x1 - x) * 0.5F;
    F32 dy2 = (y1 - y) * 0.5F;
    F32 x1p = cphi * dx2 + sphi * dy2;
    F32 y1p = -sphi * dx2 + cphi * dy2;

    // Correct out of range radii:
    F32 lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1.0F) {
        F32 sl = std::sqrt(lambda);
        rx *= sl;
        ry *= sl;
    }

    F32 rx2 = rx * rx;
    F32 ry2 = ry * ry;
    F32 num = rx2 * ry2 - rx2 * y1p * y1p - ry2 * x1p * x1p;
    F32 den = rx2 * y1p * y1p + ry2 * x1p * x1p;
    F32 coef = 0.0F;
    if (den > 0.0F) {
        coef = std::sqrt(std::max(0.0F, num / den));
    }
    if (largeArc == sweep) {
        coef = -coef;
    }

    F32 cxp = coef * (rx * y1p / ry);
    F32 cyp = coef * (-ry * x1p / rx);

    F32 cx = cphi * cxp - sphi * cyp + (x1 + x) * 0.5F;
    F32 cy = sphi * cxp + cphi * cyp + (y1 + y) * 0.5F;

    auto angle = [](F32 ux, F32 uy, F32 vx, F32 vy) -> F32 {
        F32 dot = ux * vx + uy * vy;
        F32 crs = ux * vy - uy * vx;
        return std::atan2(crs, dot);
    };

    F32 ux = (x1p - cxp) / rx;
    F32 uy = (y1p - cyp) / ry;
    F32 vx = (-x1p - cxp) / rx;
    F32 vy = (-y1p - cyp) / ry;

    F32 theta1 = angle(1.0F, 0.0F, ux, uy);
    F32 dtheta = angle(ux, uy, vx, vy);

    if (!sweep && dtheta > 0.0F) {
        dtheta -= TWO_PI;
    } else if (sweep && dtheta < 0.0F) {
        dtheta += TWO_PI;
    }

    Vec2f endPoint(x, y);
    add_arc_segments(cx, cy, rx, ry, phi, theta1, dtheta, &endPoint);
    return *this;
}

auto Path::arc(F32 cx, F32 cy, F32 r, F32 a0, F32 a1, bool counterClockwise)
    -> Path& {
    if (r < 0.0F) {
        logWARN("Path::arc(): negative radius ignored.");
        return *this;
    }

    Vec2f start(cx + r * std::cos(a0), cy + r * std::sin(a0));
    if (_hasCurrent && !_needsMove) {
        line_to(start.x(), start.y());
    } else {
        move_to(start.x(), start.y());
    }

    if (r == 0.0F) {
        return *this;
    }

    F32 sweep = 0.0F;
    if (!counterClockwise) {
        if (a1 - a0 >= TWO_PI) {
            sweep = TWO_PI;
        } else {
            sweep = std::fmod(a1 - a0, TWO_PI);
            if (sweep < 0.0F) {
                sweep += TWO_PI;
            }
        }
    } else {
        if (a0 - a1 >= TWO_PI) {
            sweep = -TWO_PI;
        } else {
            sweep = std::fmod(a1 - a0, TWO_PI);
            if (sweep > 0.0F) {
                sweep -= TWO_PI;
            }
        }
    }

    if (sweep != 0.0F) {
        add_arc_segments(cx, cy, r, r, 0.0F, a0, sweep, nullptr);
    }
    return *this;
}

auto Path::arc_to(F32 x1, F32 y1, F32 x2, F32 y2, F32 r) -> Path& {
    if (!_hasCurrent) {
        move_to(x1, y1);
    }
    ensure_subpath(x1, y1);

    Vec2f p0 = _current;
    Vec2f p1(x1, y1);
    Vec2f p2(x2, y2);

    constexpr F32 eps = 1e-6F;
    if ((p0 - p1).length2() < eps || (p1 - p2).length2() < eps || r <= 0.0F) {
        return line_to(x1, y1);
    }

    Vec2f d0 = (p0 - p1).normalized();
    Vec2f d1 = (p2 - p1).normalized();
    F32 crs = d0.cross(d1);
    if (std::abs(crs) < 1e-6F) {
        // Collinear points:
        return line_to(x1, y1);
    }

    F32 cosT = std::clamp(d0.dot(d1), -1.0F, 1.0F);
    F32 theta = std::acos(cosT);
    F32 dist = r / std::tan(theta * 0.5F);

    Vec2f t0 = p1 + d0 * dist;
    Vec2f t1 = p1 + d1 * dist;
    Vec2f bis = (d0 + d1).normalized();
    Vec2f center = p1 + bis * (r / std::sin(theta * 0.5F));

    line_to(t0.x(), t0.y());

    F32 a0 = std::atan2(t0.y() - center.y(), t0.x() - center.x());
    F32 a1 = std::atan2(t1.y() - center.y(), t1.x() - center.x());
    F32 delta = a1 - a0;
    while (delta > (F32)nv::PI) {
        delta -= TWO_PI;
    }
    while (delta < -(F32)nv::PI) {
        delta += TWO_PI;
    }
    add_arc_segments(center.x(), center.y(), r, r, 0.0F, a0, delta, &t1);
    return *this;
}

auto Path::add_rect(F32 x, F32 y, F32 w, F32 h) -> Path& {
    move_to(x, y);
    line_to(x + w, y);
    line_to(x + w, y + h);
    line_to(x, y + h);
    return close();
}

auto Path::add_rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 r) -> Path& {
    return add_rounded_rect(x, y, w, h, r, r, r, r);
}

auto Path::add_rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 rtl, F32 rtr,
                            F32 rbr, F32 rbl) -> Path& {
    if (w < 0.0F) {
        x += w;
        w = -w;
    }
    if (h < 0.0F) {
        y += h;
        h = -h;
    }

    rtl = std::max(0.0F, rtl);
    rtr = std::max(0.0F, rtr);
    rbr = std::max(0.0F, rbr);
    rbl = std::max(0.0F, rbl);

    // CSS like radii scaling so that adjacent radii fit in the sides:
    F32 f = 1.0F;
    auto fit = [&f](F32 side, F32 sum) {
        if (sum > side && sum > 0.0F) {
            f = std::min(f, side / sum);
        }
    };
    fit(w, rtl + rtr);
    fit(w, rbl + rbr);
    fit(h, rtl + rbl);
    fit(h, rtr + rbr);
    rtl *= f;
    rtr *= f;
    rbr *= f;
    rbl *= f;

    if (rtl < 1e-4F && rtr < 1e-4F && rbr < 1e-4F && rbl < 1e-4F) {
        return add_rect(x, y, w, h);
    }

    F32 k = 1.0F - KAPPA90;
    move_to(x + rtl, y);
    line_to(x + w - rtr, y);
    if (rtr > 0.0F) {
        cubic_to(x + w - rtr * k, y, x + w, y + rtr * k, x + w, y + rtr);
    }
    line_to(x + w, y + h - rbr);
    if (rbr > 0.0F) {
        cubic_to(x + w, y + h - rbr * k, x + w - rbr * k, y + h, x + w - rbr,
                 y + h);
    }
    line_to(x + rbl, y + h);
    if (rbl > 0.0F) {
        cubic_to(x + rbl * k, y + h, x, y + h - rbl * k, x, y + h - rbl);
    }
    line_to(x, y + rtl);
    if (rtl > 0.0F) {
        cubic_to(x, y + rtl * k, x + rtl * k, y, x + rtl, y);
    }
    return close();
}

auto Path::add_ellipse(F32 cx, F32 cy, F32 rx, F32 ry) -> Path& {
    rx = std::abs(rx);
    ry = std::abs(ry);
    F32 kx = rx * KAPPA90;
    F32 ky = ry * KAPPA90;
    // Clockwise on screen (Y axis pointing down):
    move_to(cx + rx, cy);
    cubic_to(cx + rx, cy + ky, cx + kx, cy + ry, cx, cy + ry);
    cubic_to(cx - kx, cy + ry, cx - rx, cy + ky, cx - rx, cy);
    cubic_to(cx - rx, cy - ky, cx - kx, cy - ry, cx, cy - ry);
    cubic_to(cx + kx, cy - ry, cx + rx, cy - ky, cx + rx, cy);
    return close();
}

auto Path::add_polyline(const Vector<Vec2f>& pts, bool closed) -> Path& {
    if (pts.empty()) {
        return *this;
    }
    move_to(pts[0].x(), pts[0].y());
    for (size_t i = 1; i < pts.size(); ++i) {
        line_to(pts[i].x(), pts[i].y());
    }
    if (closed) {
        close();
    }
    return *this;
}

auto Path::add_path(const Path& other) -> Path& {
    return add_path(other, Transform());
}

auto Path::add_path(const Path& other, const Transform& xf) -> Path& {
    const Vec2f* pts = other._points.data();
    for (auto verb : other._verbs) {
        switch (verb) {
        case Verb::Move: {
            auto p = xf.apply(pts[0]);
            move_to(p.x(), p.y());
            pts += 1;
            break;
        }
        case Verb::Line: {
            auto p = xf.apply(pts[0]);
            line_to(p.x(), p.y());
            pts += 1;
            break;
        }
        case Verb::Quad: {
            auto p1 = xf.apply(pts[0]);
            auto p2 = xf.apply(pts[1]);
            quad_to(p1.x(), p1.y(), p2.x(), p2.y());
            pts += 2;
            break;
        }
        case Verb::Cubic: {
            auto p1 = xf.apply(pts[0]);
            auto p2 = xf.apply(pts[1]);
            auto p3 = xf.apply(pts[2]);
            cubic_to(p1.x(), p1.y(), p2.x(), p2.y(), p3.x(), p3.y());
            pts += 3;
            break;
        }
        case Verb::Close:
            close();
            break;
        }
    }
    return *this;
}

auto Path::from_svg(const String& data) -> Path {
    Path p;
    if (!p.append_svg(data)) {
        logWARN("Path::from_svg(): error while parsing path data '{}'", data);
    }
    return p;
}

auto Path::rect(F32 x, F32 y, F32 w, F32 h) -> Path {
    Path p;
    p.add_rect(x, y, w, h);
    return p;
}

auto Path::rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 r) -> Path {
    Path p;
    p.add_rounded_rect(x, y, w, h, r);
    return p;
}

auto Path::circle(F32 cx, F32 cy, F32 r) -> Path {
    Path p;
    p.add_circle(cx, cy, r);
    return p;
}

auto Path::ellipse(F32 cx, F32 cy, F32 rx, F32 ry) -> Path {
    Path p;
    p.add_ellipse(cx, cy, rx, ry);
    return p;
}

auto Path::line(F32 x0, F32 y0, F32 x1, F32 y1) -> Path {
    Path p;
    p.add_line(x0, y0, x1, y1);
    return p;
}

auto Path::polyline(const Vector<Vec2f>& pts, bool closed) -> Path {
    Path p;
    p.add_polyline(pts, closed);
    return p;
}

auto Path::num_subpaths() const -> U32 {
    U32 count = 0;
    for (auto verb : _verbs) {
        if (verb == Verb::Move) {
            ++count;
        }
    }
    return count;
}

auto Path::control_bounds() const -> Rect {
    Rect r = Rect::invalid();
    for (const auto& p : _points) {
        r.extend(p.x(), p.y());
    }
    return r;
}

auto Path::bounds(F32 tolerance) const -> Rect {
    Polylines lines;
    flatten(lines, tolerance);
    Rect r = Rect::invalid();
    for (const auto& pl : lines) {
        for (const auto& p : pl.points) {
            r.extend(p.x(), p.y());
        }
    }
    return r;
}

auto Path::transform(const Transform& xf) -> Path& {
    for (auto& p : _points) {
        p = xf.apply(p);
    }
    _current = xf.apply(_current);
    _subpathStart = xf.apply(_subpathStart);
    _lastCtrl = xf.apply(_lastCtrl);
    return *this;
}

auto Path::transformed(const Transform& xf) const -> Path {
    Path res = *this;
    res.transform(xf);
    return res;
}

auto Path::quad_segment_count(const Vec2f& p0, const Vec2f& p1,
                              const Vec2f& p2, F32 tolerance) -> U32 {
    F32 dd = (p0 - p1 * 2.0F + p2).length();
    F32 n = std::sqrt(0.25F * dd / std::max(tolerance, 1e-4F));
    return (U32)std::clamp(std::ceil(n), 1.0F, 256.0F);
}

auto Path::cubic_segment_count(const Vec2f& p0, const Vec2f& p1,
                               const Vec2f& p2, const Vec2f& p3,
                               F32 tolerance) -> U32 {
    F32 d1 = (p0 - p1 * 2.0F + p2).length();
    F32 d2 = (p1 - p2 * 2.0F + p3).length();
    F32 dd = std::max(d1, d2);
    F32 n = std::sqrt(0.75F * dd / std::max(tolerance, 1e-4F));
    return (U32)std::clamp(std::ceil(n), 1.0F, 256.0F);
}

void Path::flatten(Polylines& out, F32 tolerance, const Transform& xf) const {
    Polyline current;
    bool hasSegment = false;

    auto addPoint = [&current](const Vec2f& p) {
        if (current.points.empty() || current.points.back() != p) {
            current.points.push_back(p);
        }
    };

    auto flush = [&]() {
        if (hasSegment && !current.points.empty()) {
            if (current.points.size() == 1) {
                // Zero length sub-path: keep 2 points so that the stroker can
                // detect it and draw a dot for round/square caps.
                current.points.push_back(current.points[0]);
            }
            out.push_back(std::move(current));
        }
        current = Polyline();
        hasSegment = false;
    };

    const Vec2f* pts = _points.data();
    Vec2f last;
    for (auto verb : _verbs) {
        switch (verb) {
        case Verb::Move: {
            flush();
            last = xf.apply(pts[0]);
            current.points.push_back(last);
            pts += 1;
            break;
        }
        case Verb::Line: {
            last = xf.apply(pts[0]);
            addPoint(last);
            hasSegment = true;
            pts += 1;
            break;
        }
        case Verb::Quad: {
            Vec2f p0 = last;
            Vec2f p1 = xf.apply(pts[0]);
            Vec2f p2 = xf.apply(pts[1]);
            U32 n = quad_segment_count(p0, p1, p2, tolerance);
            for (U32 i = 1; i <= n; ++i) {
                F32 t = F32(i) / F32(n);
                F32 mt = 1.0F - t;
                Vec2f p = p0 * (mt * mt) + p1 * (2.0F * mt * t) + p2 * (t * t);
                if (i == n) {
                    p = p2;
                }
                addPoint(p);
            }
            last = p2;
            hasSegment = true;
            pts += 2;
            break;
        }
        case Verb::Cubic: {
            Vec2f p0 = last;
            Vec2f p1 = xf.apply(pts[0]);
            Vec2f p2 = xf.apply(pts[1]);
            Vec2f p3 = xf.apply(pts[2]);
            U32 n = cubic_segment_count(p0, p1, p2, p3, tolerance);
            for (U32 i = 1; i <= n; ++i) {
                F32 t = F32(i) / F32(n);
                F32 mt = 1.0F - t;
                Vec2f p = p0 * (mt * mt * mt) + p1 * (3.0F * mt * mt * t) +
                          p2 * (3.0F * mt * t * t) + p3 * (t * t * t);
                if (i == n) {
                    p = p3;
                }
                addPoint(p);
            }
            last = p3;
            hasSegment = true;
            pts += 3;
            break;
        }
        case Verb::Close: {
            if (!current.points.empty()) {
                // Remove the last point if it is equal to the first one:
                if (current.points.size() > 1 &&
                    current.points.back() == current.points.front()) {
                    current.points.pop_back();
                }
                current.closed = true;
                hasSegment = true;
            }
            Vec2f start =
                current.points.empty() ? last : current.points.front();
            flush();
            last = start;
            break;
        }
        }
    }

    flush();
}

// ----------------------------------------------------------------------------
// SVG path data parser
// ----------------------------------------------------------------------------

namespace {

struct SvgPathParser {
    const char* ptr;
    const char* end;

    void skip_ws() {
        while (ptr < end && (*ptr == ' ' || *ptr == '\t' || *ptr == '\n' ||
                             *ptr == '\r' || *ptr == '\f')) {
            ++ptr;
        }
    }

    void skip_ws_comma() {
        skip_ws();
        if (ptr < end && *ptr == ',') {
            ++ptr;
            skip_ws();
        }
    }

    [[nodiscard]] auto at_end() const -> bool { return ptr >= end; }

    [[nodiscard]] auto is_command(char ch) const -> bool {
        switch (ch) {
        case 'M':
        case 'm':
        case 'L':
        case 'l':
        case 'H':
        case 'h':
        case 'V':
        case 'v':
        case 'C':
        case 'c':
        case 'S':
        case 's':
        case 'Q':
        case 'q':
        case 'T':
        case 't':
        case 'A':
        case 'a':
        case 'Z':
        case 'z':
            return true;
        default:
            return false;
        }
    }

    [[nodiscard]] auto starts_number() const -> bool {
        if (ptr >= end) {
            return false;
        }
        char ch = *ptr;
        return (ch >= '0' && ch <= '9') || ch == '-' || ch == '+' ||
               ch == '.';
    }

    auto read_number(F32& out) -> bool {
        skip_ws_comma();
        if (!starts_number()) {
            return false;
        }

        // Manual scan of the number to be locale independent and to support
        // the compact SVG syntax (eg. "0.5.5" or "1-2"):
        const char* start = ptr;
        if (*ptr == '-' || *ptr == '+') {
            ++ptr;
        }
        bool digits = false;
        while (ptr < end && *ptr >= '0' && *ptr <= '9') {
            ++ptr;
            digits = true;
        }
        if (ptr < end && *ptr == '.') {
            ++ptr;
            while (ptr < end && *ptr >= '0' && *ptr <= '9') {
                ++ptr;
                digits = true;
            }
        }
        if (!digits) {
            ptr = start;
            return false;
        }
        if (ptr < end && (*ptr == 'e' || *ptr == 'E')) {
            const char* epos = ptr;
            ++ptr;
            if (ptr < end && (*ptr == '-' || *ptr == '+')) {
                ++ptr;
            }
            bool edigits = false;
            while (ptr < end && *ptr >= '0' && *ptr <= '9') {
                ++ptr;
                edigits = true;
            }
            if (!edigits) {
                ptr = epos;
            }
        }

        String token(start, ptr);
        std::istringstream iss(token);
        iss.imbue(std::locale::classic());
        double val = 0.0;
        iss >> val;
        if (iss.fail()) {
            return false;
        }
        out = (F32)val;
        return true;
    }

    auto read_flag(bool& out) -> bool {
        skip_ws_comma();
        if (ptr >= end) {
            return false;
        }
        if (*ptr == '0') {
            out = false;
            ++ptr;
            return true;
        }
        if (*ptr == '1') {
            out = true;
            ++ptr;
            return true;
        }
        return false;
    }
};

} // namespace

auto Path::append_svg(const char* data) -> bool {
    if (data == nullptr) {
        return false;
    }

    SvgPathParser parser{data, data + std::strlen(data)};
    char cmd = 0;

    parser.skip_ws();
    while (!parser.at_end()) {
        parser.skip_ws();
        if (parser.at_end()) {
            break;
        }

        char ch = *parser.ptr;
        if (parser.is_command(ch)) {
            cmd = ch;
            ++parser.ptr;
        } else if (cmd == 0 || !parser.starts_number()) {
            if (*parser.ptr == ',') {
                // stray comma
                ++parser.ptr;
                continue;
            }
            logWARN("SVG path parse error at '{}'", parser.ptr);
            return false;
        }
        // Otherwise: implicit repetition of the previous command.

        F32 v[7];
        bool f1 = false;
        bool f2 = false;
        switch (cmd) {
        case 'M':
        case 'm': {
            if (!parser.read_number(v[0]) || !parser.read_number(v[1])) {
                return false;
            }
            if (cmd == 'M') {
                M(v[0], v[1]);
                cmd = 'L'; // subsequent pairs are implicit line-to
            } else {
                // Note: first 'm' of a path is treated as absolute (the
                // current point is (0,0) then anyway).
                m(v[0], v[1]);
                cmd = 'l';
            }
            break;
        }
        case 'L':
        case 'l':
            if (!parser.read_number(v[0]) || !parser.read_number(v[1])) {
                return false;
            }
            cmd == 'L' ? L(v[0], v[1]) : l(v[0], v[1]);
            break;
        case 'H':
        case 'h':
            if (!parser.read_number(v[0])) {
                return false;
            }
            cmd == 'H' ? H(v[0]) : h(v[0]);
            break;
        case 'V':
        case 'v':
            if (!parser.read_number(v[0])) {
                return false;
            }
            cmd == 'V' ? V(v[0]) : this->v(v[0]);
            break;
        case 'C':
        case 'c':
            for (int i = 0; i < 6; ++i) {
                if (!parser.read_number(v[i])) {
                    return false;
                }
            }
            cmd == 'C' ? C(v[0], v[1], v[2], v[3], v[4], v[5])
                       : c(v[0], v[1], v[2], v[3], v[4], v[5]);
            break;
        case 'S':
        case 's':
            for (int i = 0; i < 4; ++i) {
                if (!parser.read_number(v[i])) {
                    return false;
                }
            }
            cmd == 'S' ? S(v[0], v[1], v[2], v[3]) : s(v[0], v[1], v[2], v[3]);
            break;
        case 'Q':
        case 'q':
            for (int i = 0; i < 4; ++i) {
                if (!parser.read_number(v[i])) {
                    return false;
                }
            }
            cmd == 'Q' ? Q(v[0], v[1], v[2], v[3]) : q(v[0], v[1], v[2], v[3]);
            break;
        case 'T':
        case 't':
            if (!parser.read_number(v[0]) || !parser.read_number(v[1])) {
                return false;
            }
            cmd == 'T' ? T(v[0], v[1]) : t(v[0], v[1]);
            break;
        case 'A':
        case 'a':
            if (!parser.read_number(v[0]) || !parser.read_number(v[1]) ||
                !parser.read_number(v[2]) || !parser.read_flag(f1) ||
                !parser.read_flag(f2) || !parser.read_number(v[3]) ||
                !parser.read_number(v[4])) {
                return false;
            }
            cmd == 'A' ? A(v[0], v[1], v[2], f1, f2, v[3], v[4])
                       : a(v[0], v[1], v[2], f1, f2, v[3], v[4]);
            break;
        case 'Z':
        case 'z':
            close();
            // Z takes no argument: a number right after Z is an error
            parser.skip_ws();
            if (!parser.at_end() && parser.starts_number()) {
                logWARN("SVG path parse error: unexpected number after Z");
                return false;
            }
            cmd = 0;
            break;
        default:
            return false;
        }
        parser.skip_ws_comma();
    }

    return true;
}

} // namespace nv::vg
