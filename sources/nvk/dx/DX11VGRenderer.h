#ifndef NV_DX11VGRENDERER_H_
#define NV_DX11VGRENDERER_H_

#include <nvk/dx/DX11Engine.h>
#include <nvk/vg/CoverageBuilder.h>
#include <nvk/vg/DrawList.h>

namespace nv {

/**
 * DX11 backend for the vg module: executes a vg::DrawList on a D3D11
 * render target.
 *
 * Paths (fills and stroke outlines) are rendered with an exact area coverage
 * algorithm (same technique as the NervLand Canvas coverage passes, adapted
 * to D3D11 without UAV atomics):
 *  1. coverage pass: the path segments (split in horizontal bands with merged
 *     backdrops, see vg::CoverageBuilder) are drawn as small quads into an
 *     R32_FLOAT coverage atlas with additive blending. Each fragment adds the
 *     signed area of the pixel located below the segment.
 *  2. cover pass: one quad per path tile reads the accumulated winding
 *     values from the atlas, applies the fill rule, the clip masks and the
 *     paint, and blends the result in the target (premultiplied alpha).
 * Rectangles use an analytic coverage, glyphs are read from R8 atlas pages
 * (vg::GlyphCache) and images from RGBA8 textures. Layers are rendered in
 * offscreen textures and composited with their effects (gaussian blurred
 * shadows / outlines).
 *
 * All the draw elements recorded between two layer boundaries are batched
 * in 2 draw calls (+1 per texture change).
 *
 * The renderer only requires D3D feature level 11_0 (no compute shader, no
 * UAV).
 */
class DX11VGRenderer {
  public:
    struct Config {
        /** Size of the R32_FLOAT coverage atlas */
        I32 atlasWidth{2048};
        I32 atlasHeight{2048};
        /** Band height used for the coverage segments */
        I32 bandHeight{16};
        /** Maximum size of a path tile in the coverage atlas */
        I32 maxTileSize{512};
        /** Save and restore the D3D11 pipeline state around render() */
        bool preserveState{true};
    };

    struct Stats {
        U32 segments{0};
        U32 instances{0};
        U32 drawCalls{0};
        U32 batches{0};
        U32 layers{0};
    };

    explicit DX11VGRenderer(DX11Engine& engine);
    DX11VGRenderer(DX11Engine& engine, const Config& config);
    ~DX11VGRenderer();

    DX11VGRenderer(const DX11VGRenderer&) = delete;
    auto operator=(const DX11VGRenderer&) -> DX11VGRenderer& = delete;

    /** Render a draw list into a render target view. The render target must
     * have the size of the draw list. If clear is true the target is first
     * cleared with the given color (premultiplied). */
    void render(const vg::DrawList& dl, ID3D11RenderTargetView* target,
                bool clear = true,
                const vg::Color& clearColor = vg::Color::transparent());

    /** Render into an internal RGBA8 texture and read the result back
     * (mainly for tests and debugging). */
    auto render_to_image(const vg::DrawList& dl,
                         const vg::Color& clearColor = vg::Color::transparent())
        -> vg::ImagePtr;

    /** Statistics of the last render() call */
    [[nodiscard]] auto stats() const -> const Stats& { return _stats; }

    /** Release the cached image textures not used for 'maxAge' frames */
    void purge_image_cache(U32 maxAge = 300);

    [[nodiscard]] auto engine() -> DX11Engine& { return _engine; }

    /** Internal data (GPU resources), public only for the implementation */
    struct Impl;

  protected:
    std::unique_ptr<Impl> _impl;
    DX11Engine& _engine;
    Config _config;
    Stats _stats;
};

} // namespace nv

#endif
