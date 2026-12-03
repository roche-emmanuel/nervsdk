#ifndef NV_VG_RASTERIZER_H_
#define NV_VG_RASTERIZER_H_

#include <nvk/vg/vg_common.h>

namespace nv::vg {

/** Coverage values for a rectangular area of the device. */
struct CoverageMask {
    /** Device area covered by this mask. */
    IRect rect;

    /** Coverage values in [0,1], row major (rect.width * rect.height). */
    Vector<F32> values;

    /** Coverage at a device pixel (0 outside of the mask rect). */
    [[nodiscard]] auto at(I32 x, I32 y) const -> F32 {
        if (x < rect.x || y < rect.y || x >= rect.right() ||
            y >= rect.bottom()) {
            return 0.0F;
        }
        return values[(size_t)(y - rect.y) * rect.width + (x - rect.x)];
    }

    /** Sum of all the coverage values (ie. covered area in pixels). */
    [[nodiscard]] auto total() const -> F64;

    [[nodiscard]] auto empty() const -> bool { return rect.empty(); }
};

/**
 * CPU scanline rasterizer computing the exact area coverage of polygons
 * (signed area accumulation, see font-rs by Raph Levien).
 *
 * This is the reference implementation used by the SoftwareRenderer and to
 * validate the GPU backends.
 */
class Rasterizer {
  public:
    /** Convert polygons into directed edges. Each polyline is considered as
     * closed (fill semantic), whatever its 'closed' flag. */
    static void add_polygons(const Polylines& polys, EdgeVector& edges);

    /** Add the edges of a single closed polygon */
    static void add_polygon(const Vector<Vec2f>& pts, EdgeVector& edges);

    /** Bounds of a set of edges */
    static auto edge_bounds(const Edge* edges, size_t count) -> Rect;
    static auto edge_bounds(const EdgeVector& edges) -> Rect {
        return edge_bounds(edges.data(), edges.size());
    }

    /** Compute the signed area accumulation (ie. the area weighted winding
     * number) for each pixel of 'rect'. Output: rect.width * rect.height
     * values, row major. */
    static void accumulate(const Edge* edges, size_t count, const IRect& rect,
                           Vector<F32>& acc);
    static void accumulate(const EdgeVector& edges, const IRect& rect,
                           Vector<F32>& acc) {
        accumulate(edges.data(), edges.size(), rect, acc);
    }

    /** Convert an accumulated winding value into a coverage value. */
    static auto apply_fill_rule(F32 winding, FillRule rule) -> F32 {
        F32 w = std::abs(winding);
        if (rule == FillRule::NonZero) {
            return std::min(1.0F, w);
        }
        // Even-odd: triangle wave of period 2.
        F32 m = std::fmod(w, 2.0F);
        return m > 1.0F ? 2.0F - m : m;
    }

    /** Rasterize edges with a fill rule, restricted to the clip rect.
     * The resulting mask rect is the intersection of the edge bounds and the
     * clip rect. */
    static void rasterize(const Edge* edges, size_t count, FillRule rule,
                          const IRect& clip, CoverageMask& out);
    static void rasterize(const EdgeVector& edges, FillRule rule,
                          const IRect& clip, CoverageMask& out) {
        rasterize(edges.data(), edges.size(), rule, clip, out);
    }
};

} // namespace nv::vg

#endif
