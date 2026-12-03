#ifndef NV_VG_SOFTWARERENDERER_H_
#define NV_VG_SOFTWARERENDERER_H_

#include <nvk/vg/DrawList.h>
#include <nvk/vg/Rasterizer.h>

namespace nv::vg {

/**
 * CPU backend executing a DrawList into an RGBA8 image (premultiplied
 * alpha).
 *
 * This renderer is the reference implementation of the DrawList semantic
 * (used to validate the GPU backends in the unit tests). It can also be used
 * as a fallback renderer (eg. to upload the result into a texture when no
 * GPU backend is available).
 */
class SoftwareRenderer {
  public:
    struct Stats {
        U32 fills{0};
        U32 rects{0};
        U32 glyphs{0};
        U32 images{0};
        U32 layers{0};
    };

    /** Render a draw list into the target image (RGBA8, same size as the
     * draw list). If clear is true, the target is first cleared with the
     * given color, otherwise the draw list is rendered on top of the
     * existing content. */
    void render(const DrawList& dl, Image& target, bool clear = true,
                const Color& clearColor = Color::transparent());

    /** Convenience: render into a newly allocated image */
    auto render(const DrawList& dl,
                const Color& clearColor = Color::transparent()) -> ImagePtr;

    [[nodiscard]] auto stats() const -> const Stats& { return _stats; }

    /** Separable gaussian blur of a single channel buffer (zero outside). */
    static void gaussian_blur(Vector<F32>& values, I32 w, I32 h, F32 sigma);

    /** Gaussian kernel used for a given sigma (normalized, size 2*r+1). */
    static auto gaussian_kernel(F32 sigma) -> Vector<F32>;

  protected:
    struct Buffer {
        I32 w{0};
        I32 h{0};
        Vector<F32> px; // premultiplied RGBA

        void init(I32 width, I32 height) {
            w = width;
            h = height;
            px.assign((size_t)w * h * 4, 0.0F);
        }

        void blend(I32 x, I32 y, const Vec4f& src) {
            F32* d = &px[((size_t)y * w + x) * 4];
            F32 ia = 1.0F - src.w();
            d[0] = src.x() + d[0] * ia;
            d[1] = src.y() + d[1] * ia;
            d[2] = src.z() + d[2] * ia;
            d[3] = src.w() + d[3] * ia;
        }
    };

    Stats _stats;
    Vector<Buffer> _buffers;
    std::unordered_map<I32, CoverageMask> _clipMasks;

    auto clip_factor(const DrawList& dl, const DLClip& clip, I32 x, I32 y)
        -> F32;
    auto get_clip_mask(const DrawList& dl, I32 idx) -> const CoverageMask&;

    void draw_fill(const DrawList& dl, const DLCommand& cmd, Buffer& buf);
    void draw_rect(const DrawList& dl, const DLCommand& cmd, Buffer& buf);
    void draw_glyphs(const DrawList& dl, const DLCommand& cmd, Buffer& buf);
    void draw_image(const DrawList& dl, const DLCommand& cmd, Buffer& buf);
    void composite_layer(const DrawList& dl, const DLLayer& layer,
                         const DLClip& clip, const Buffer& src, Buffer& dst);
};

} // namespace nv::vg

#endif
