#ifndef NV_VG_PATH_H_
#define NV_VG_PATH_H_

#include <nvk/vg/Transform.h>

namespace nv::vg {

/**
 * Vector path made of sub-paths composed of straight lines and quadratic /
 * cubic Bezier curves.
 *
 * The path can be built either with the SVG path commands (single letter
 * methods, upper case = absolute coordinates, lower case = relative
 * coordinates):
 *
 *   M/m : move to             L/l : line to
 *   H/h : horizontal line     V/v : vertical line
 *   C/c : cubic Bezier        S/s : smooth cubic Bezier
 *   Q/q : quadratic Bezier    T/t : smooth quadratic Bezier
 *   A/a : elliptical arc (SVG semantic: rx, ry, x-axis-rotation in degrees,
 *         large-arc flag, sweep flag, end point)
 *   Z/z : close the current sub-path
 *
 * or with the HTML canvas like methods (move_to(), line_to(), quad_to(),
 * cubic_to(), arc(), arc_to(), close()), or by parsing an SVG path data
 * string (from_svg() / append_svg()).
 *
 * Arcs are converted to cubic Bezier curves at construction time. Curves are
 * kept as curves until the path is flattened (flatten()) so that the
 * flattening tolerance can be adapted to the final device transform.
 *
 * Note: the 'A' command follows the SVG elliptical arc semantic. The tangent
 * arc (HTML canvas arcTo(), named 'A' in the NervLand Path2d class) is
 * provided by arc_to().
 */
class Path {
  public:
    enum class Verb : U8 {
        Move = 0,  // 1 point
        Line = 1,  // 1 point
        Quad = 2,  // 2 points (control, end)
        Cubic = 3, // 3 points (control1, control2, end)
        Close = 4, // 0 point
    };

    Path() = default;

    // SVG absolute commands:
    auto M(F32 x, F32 y) -> Path& { return move_to(x, y); }
    auto L(F32 x, F32 y) -> Path& { return line_to(x, y); }
    auto H(F32 x) -> Path&;
    auto V(F32 y) -> Path&;
    auto C(F32 c1x, F32 c1y, F32 c2x, F32 c2y, F32 x, F32 y) -> Path& {
        return cubic_to(c1x, c1y, c2x, c2y, x, y);
    }
    auto S(F32 c2x, F32 c2y, F32 x, F32 y) -> Path&;
    auto Q(F32 cx, F32 cy, F32 x, F32 y) -> Path& {
        return quad_to(cx, cy, x, y);
    }
    auto T(F32 x, F32 y) -> Path&;
    auto A(F32 rx, F32 ry, F32 xAxisRotationDeg, bool largeArc, bool sweep,
           F32 x, F32 y) -> Path&;
    auto Z() -> Path& { return close(); }

    // SVG relative commands:
    auto m(F32 dx, F32 dy) -> Path&;
    auto l(F32 dx, F32 dy) -> Path&;
    auto h(F32 dx) -> Path&;
    auto v(F32 dy) -> Path&;
    auto c(F32 c1x, F32 c1y, F32 c2x, F32 c2y, F32 dx, F32 dy) -> Path&;
    auto s(F32 c2x, F32 c2y, F32 dx, F32 dy) -> Path&;
    auto q(F32 cx, F32 cy, F32 dx, F32 dy) -> Path&;
    auto t(F32 dx, F32 dy) -> Path&;
    auto a(F32 rx, F32 ry, F32 xAxisRotationDeg, bool largeArc, bool sweep,
           F32 dx, F32 dy) -> Path&;
    auto z() -> Path& { return close(); }

    // Vec2f overloads for the most common commands:
    auto M(const Vec2f& p) -> Path& { return move_to(p.x(), p.y()); }
    auto L(const Vec2f& p) -> Path& { return line_to(p.x(), p.y()); }
    auto C(const Vec2f& c1, const Vec2f& c2, const Vec2f& p) -> Path& {
        return cubic_to(c1.x(), c1.y(), c2.x(), c2.y(), p.x(), p.y());
    }
    auto Q(const Vec2f& cp, const Vec2f& p) -> Path& {
        return quad_to(cp.x(), cp.y(), p.x(), p.y());
    }

    // HTML canvas like API:
    auto move_to(F32 x, F32 y) -> Path&;
    auto line_to(F32 x, F32 y) -> Path&;
    auto quad_to(F32 cx, F32 cy, F32 x, F32 y) -> Path&;
    auto cubic_to(F32 c1x, F32 c1y, F32 c2x, F32 c2y, F32 x, F32 y) -> Path&;
    auto close() -> Path&;

    /** Circular arc centered on (cx,cy), from angle a0 to angle a1 (radians).
     * With the Y axis pointing down, increasing angles go clockwise on
     * screen. If counterClockwise is true the arc is drawn with decreasing
     * angles. A line is added from the current point to the arc start (or a
     * new sub-path is started if there is no current point), exactly like
     * the HTML canvas arc() method. */
    auto arc(F32 cx, F32 cy, F32 r, F32 a0, F32 a1,
             bool counterClockwise = false) -> Path&;

    /** Tangent arc, exactly like HTML canvas arcTo(): adds an arc of radius r
     * tangent to the lines (current point -> p1) and (p1 -> p2). */
    auto arc_to(F32 x1, F32 y1, F32 x2, F32 y2, F32 r) -> Path&;

    // Shapes (always start a new closed sub-path):
    auto add_rect(F32 x, F32 y, F32 w, F32 h) -> Path&;
    auto add_rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 r) -> Path&;
    auto add_rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 rTopLeft,
                          F32 rTopRight, F32 rBottomRight, F32 rBottomLeft)
        -> Path&;
    auto add_ellipse(F32 cx, F32 cy, F32 rx, F32 ry) -> Path&;
    auto add_circle(F32 cx, F32 cy, F32 r) -> Path& {
        return add_ellipse(cx, cy, r, r);
    }
    auto add_polyline(const Vector<Vec2f>& pts, bool closed = false) -> Path&;
    auto add_line(F32 x0, F32 y0, F32 x1, F32 y1) -> Path& {
        return move_to(x0, y0).line_to(x1, y1);
    }

    /** Append all the sub-paths of another path. */
    auto add_path(const Path& other) -> Path&;
    auto add_path(const Path& other, const Transform& xf) -> Path&;

    /** Parse and append an SVG path data string (eg. "M10 10 L 20 20 Z").
     * Returns false if a parsing error occurred (the commands parsed before
     * the error are kept, as recommended by the SVG specification). */
    auto append_svg(const char* data) -> bool;
    auto append_svg(const String& data) -> bool {
        return append_svg(data.c_str());
    }

    // Factories:
    static auto from_svg(const String& data) -> Path;
    static auto rect(F32 x, F32 y, F32 w, F32 h) -> Path;
    static auto rounded_rect(F32 x, F32 y, F32 w, F32 h, F32 r) -> Path;
    static auto circle(F32 cx, F32 cy, F32 r) -> Path;
    static auto ellipse(F32 cx, F32 cy, F32 rx, F32 ry) -> Path;
    static auto line(F32 x0, F32 y0, F32 x1, F32 y1) -> Path;
    static auto polyline(const Vector<Vec2f>& pts, bool closed = false)
        -> Path;

    /** Remove all the content of this path */
    void clear();

    /** Check if this path contains any drawing command. */
    [[nodiscard]] auto empty() const -> bool { return _verbs.empty(); }

    [[nodiscard]] auto verbs() const -> const Vector<Verb>& { return _verbs; }
    [[nodiscard]] auto points() const -> const Vector<Vec2f>& {
        return _points;
    }

    [[nodiscard]] auto has_current_point() const -> bool {
        return _hasCurrent;
    }
    [[nodiscard]] auto current_point() const -> Vec2f { return _current; }

    /** Number of sub-paths (number of move commands). */
    [[nodiscard]] auto num_subpaths() const -> U32;

    /** Bounds of all the points of this path (control points included). */
    [[nodiscard]] auto control_bounds() const -> Rect;

    /** Tight-ish bounds computed from the flattened path. */
    [[nodiscard]] auto bounds(F32 tolerance = DEFAULT_TOLERANCE) const -> Rect;

    /** Transform all the points of this path in place. */
    auto transform(const Transform& xf) -> Path&;

    /** Return a transformed copy of this path. */
    [[nodiscard]] auto transformed(const Transform& xf) const -> Path;

    /** Flatten this path into polylines.
     * The transform is applied to the control points before flattening, so
     * the tolerance is expressed in the target (device) space.
     * Sub-paths made of a single move command are discarded.
     */
    void flatten(Polylines& out, F32 tolerance = DEFAULT_TOLERANCE,
                 const Transform& xf = Transform()) const;

    /** Number of segments used to flatten a quadratic/cubic Bezier curve
     * with a given tolerance (Wang's formula). */
    static auto quad_segment_count(const Vec2f& p0, const Vec2f& p1,
                                   const Vec2f& p2, F32 tolerance) -> U32;
    static auto cubic_segment_count(const Vec2f& p0, const Vec2f& p1,
                                    const Vec2f& p2, const Vec2f& p3,
                                    F32 tolerance) -> U32;

  protected:
    Vector<Verb> _verbs;
    Vector<Vec2f> _points;

    Vec2f _current;
    Vec2f _subpathStart;
    bool _hasCurrent{false};

    // A close command was just added: the next drawing command must start a
    // new sub-path at _subpathStart.
    bool _needsMove{false};

    enum class LastCurve : U8 { None, Quad, Cubic };
    LastCurve _lastCurve{LastCurve::None};
    Vec2f _lastCtrl;

    /** Make sure we have a current sub-path to add a segment to. */
    void ensure_subpath(F32 x, F32 y);

    /** Add circular / elliptical arc made of cubic segments.
     * The arc starts at angle theta0 and sweeps dtheta radians. The current
     * point is expected to already be at the arc start point. */
    void add_arc_segments(F32 cx, F32 cy, F32 rx, F32 ry, F32 phi,
                          F32 theta0, F32 dtheta, const Vec2f* endPoint);
};

} // namespace nv::vg

#endif
