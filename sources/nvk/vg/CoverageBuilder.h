#ifndef NV_VG_COVERAGEBUILDER_H_
#define NV_VG_COVERAGEBUILDER_H_

#include <nvk/vg/vg_common.h>

namespace nv::vg {

/**
 * Segment used by the GPU coverage computation.
 *
 * Each segment contributes, to every pixel located below it (down to the
 * reference line yRef), the signed area of the pixel part located below the
 * segment, multiplied by 'weight' and by -sign(x1 - x0). Summing all
 * the contributions of the segments of a closed path gives the area weighted
 * winding number of each pixel (same result as the scanline accumulation of
 * the Rasterizer class).
 *
 * The coordinates are expressed in the local frame of a coverage tile (the
 * DX11 backend offsets them to their location in the coverage atlas).
 */
struct CoverageSegment {
    F32 x0{0.0F};
    F32 y0{0.0F};
    F32 x1{0.0F};
    F32 y1{0.0F};
    F32 yRef{0.0F};
    F32 weight{1.0F};
};

using CoverageSegmentVector = Vector<CoverageSegment>;

/**
 * Builds the GPU coverage segments of a path for a given tile.
 *
 * To avoid the overdraw of the naive approach (each edge contributing down
 * to the bottom of the path bounds), the tile is split into horizontal bands:
 *  - each edge is clipped to the bands it crosses, with the bottom of the band
 *    as reference line,
 *  - the contribution of the edges located above a band is merged into a
 *    small set of horizontal "backdrop" segments at the top of the band (like
 *    the backdrop computation of Pathfinder/Vello).
 * The amount of pixels touched by the GPU is thus proportional to the area
 * of the bands crossed by the edges plus the actually covered area.
 */
class CoverageBuilder {
  public:
    /** Build the coverage segments for the device tile 'tile'.
     * Output coordinates are relative to (tile.x, tile.y). Segments are
     * appended to 'out'. Returns the number of segments added. */
    static auto build_tile(const Edge* edges, size_t count, const IRect& tile,
                           I32 bandHeight, CoverageSegmentVector& out) -> U32;
    static auto build_tile(const EdgeVector& edges, const IRect& tile,
                           I32 bandHeight, CoverageSegmentVector& out) -> U32 {
        return build_tile(edges.data(), edges.size(), tile, bandHeight, out);
    }

    /** Split a device rect into tiles of at most maxSize x maxSize pixels. */
    static void split_tiles(const IRect& rect, I32 maxSize,
                            Vector<IRect>& tiles);

    /** Exact area of the part of pixel [px,px+1]x[py,py+1] located below the
     * segment, multiplied by the segment weight and by -sign(x1-x0) (the
     * sign is chosen to match the convention of Rasterizer::accumulate()).
     * This is the same computation as the one done by the GPU shaders. */
    static auto pixel_contribution(const CoverageSegment& seg, F32 px, F32 py)
        -> F32;

    /** Pixel range [x0,x1)x[y0,y1) touched by a segment (same as the quad
     * rasterized on the GPU). */
    static auto segment_pixel_rect(const CoverageSegment& seg) -> IRect;

    /** CPU emulation of the GPU coverage pass for a tile of size w x h (used
     * for testing). Output: w*h accumulated values. */
    static void emulate(const CoverageSegmentVector& segs, I32 w, I32 h,
                        Vector<F32>& acc);
};

} // namespace nv::vg

#endif
