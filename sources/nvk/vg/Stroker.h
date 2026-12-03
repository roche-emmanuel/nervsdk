#ifndef NV_VG_STROKER_H_
#define NV_VG_STROKER_H_

#include <nvk/vg/Path.h>

namespace nv::vg {

/** Stroke parameters (same semantic as SVG/HTML canvas). */
struct StrokeStyle {
    F32 width{1.0F};
    LineCap cap{LineCap::Butt};
    LineJoin join{LineJoin::Miter};
    F32 miterLimit{4.0F};

    /** Dash pattern (lengths in user units). Empty: solid line. An odd number
     * of values is repeated to yield an even number (SVG rule). */
    Vector<F32> dashes;
    F32 dashOffset{0.0F};

    [[nodiscard]] auto has_dashes() const -> bool;
};

/**
 * Conversion of polylines into stroke outlines.
 *
 * The generated outline polygons must be filled with the NonZero fill rule:
 * they may overlap themselves (inner joins are generated through the join
 * pivot point, like in Skia) but the winding number is never zero inside the
 * stroked area. The outlines of each input polyline are oriented so that
 * they always produce a positive winding number: overlapping sub-paths or
 * dashes are thus correctly merged.
 */
class Stroker {
  public:
    /** Generate the stroke outlines of the input polylines.
     * 'tolerance' is the maximum deviation allowed when approximating round
     * joins and caps (in the same unit as the input points). */
    static void stroke(const Polylines& input, const StrokeStyle& style,
                       F32 tolerance, Polylines& output);

    /** Reverse all the given polygons if their total signed area is
     * negative, so that they produce a positive winding number (used to
     * merge filled shapes with stroke outlines). */
    static void normalize_fill_orientation(Polylines& polys);

    /** Split the input polylines according to a dash pattern. The result only
     * contains open polylines (the "on" parts of the pattern). */
    static void dash(const Polylines& input, const Vector<F32>& pattern,
                     F32 offset, Polylines& output);

    /** Complete stroke pipeline for a path: flatten in user space, apply the
     * dash pattern, generate the outlines and transform the resulting
     * polygons with xf. 'tolerance' is given in device units. */
    static void stroke_path(const Path& path, const StrokeStyle& style,
                            const Transform& xf, F32 tolerance,
                            Polylines& output);
};

} // namespace nv::vg

#endif
