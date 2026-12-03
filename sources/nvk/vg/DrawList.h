#ifndef NV_VG_DRAWLIST_H_
#define NV_VG_DRAWLIST_H_

#include <nvk/vg/GlyphCache.h>
#include <nvk/vg/Image.h>
#include <nvk/vg/Transform.h>

namespace nv::vg {

enum class PaintType : U8 {
    Solid = 0,
    LinearGradient = 1,
    RadialGradient = 2,
};

/** Paint definition (in user space). */
struct Paint {
    PaintType type{PaintType::Solid};
    /** Solid color, or first gradient color */
    Color color{Color::white()};
    /** Second gradient color */
    Color color2{Color::black()};
    /** Linear gradient: start/end points. Radial gradient: center in p0. */
    Vec2f p0;
    Vec2f p1;
    /** Radial gradient: inner and outer radii */
    F32 r0{0.0F};
    F32 r1{1.0F};

    static auto solid(const Color& c) -> Paint {
        Paint p;
        p.color = c;
        return p;
    }

    static auto linear_gradient(const Vec2f& start, const Vec2f& end,
                                const Color& c0, const Color& c1) -> Paint {
        Paint p;
        p.type = PaintType::LinearGradient;
        p.p0 = start;
        p.p1 = end;
        p.color = c0;
        p.color2 = c1;
        return p;
    }

    static auto radial_gradient(const Vec2f& center, F32 innerRadius,
                                F32 outerRadius, const Color& c0,
                                const Color& c1) -> Paint {
        Paint p;
        p.type = PaintType::RadialGradient;
        p.p0 = center;
        p.r0 = innerRadius;
        p.r1 = outerRadius;
        p.color = c0;
        p.color2 = c1;
        return p;
    }
};

/** How the colors of an image are used when drawing it. */
enum class ImageMode : U8 {
    /** Normal (premultiplied) image colors, modulated by the tint color */
    Normal = 0,
    /** The image alpha is used as a mask for the tint color (equivalent of
     * the "overlay_colorize_img_filter" used by the mxview overlays) */
    AlphaMask = 1,
    /** The image luminance multiplied by its alpha is used as a mask for
     * the tint color */
    LuminanceMask = 2,
};

/** Drop shadow definition used by layer effects. */
struct Shadow {
    Vec2f offset{1.0F, 1.0F};
    /** Gaussian standard deviation in pixels (0: no blur) */
    F32 sigma{1.0F};
    Color color{Color::black()};
};

/** Effect applied when a layer is composited onto its parent. */
struct LayerEffect {
    /** Shadows drawn below the layer content (all shadows must share the
     * same sigma value, the sigma of the first shadow is used). */
    Vector<Shadow> shadows;
    /** Global opacity of the layer */
    F32 opacity{1.0F};

    /** SVG drop shadow as used by the overlay widgets (feGaussianBlur
     * stdDeviation=1, offset (1,1), black). */
    static auto drop_shadow(F32 dx = 1.0F, F32 dy = 1.0F, F32 sigma = 1.0F,
                            const Color& col = Color::black()) -> LayerEffect;

    /** CSS like text outline: 4 diagonal shadows (-1,-1) (-1,1) (1,-1)
     * (1,1) with a 1px blur radius (sigma=0.5), as used by the overlay text
     * slots. */
    static auto text_outline(F32 dist = 1.0F, F32 sigma = 0.5F,
                             const Color& col = Color::black()) -> LayerEffect;

    [[nodiscard]] auto empty() const -> bool {
        return shadows.empty() && opacity >= 1.0F;
    }
};

// ----------------------------------------------------------------------------
// Draw list content (everything is resolved in device space)
// ----------------------------------------------------------------------------

/** Paint resolved in device space, colors premultiplied (global alpha
 * included) */
struct DLPaint {
    PaintType type{PaintType::Solid};
    Vec4f color0;
    Vec4f color1;
    Vec2f p0;
    Vec2f p1;
    F32 r0{0.0F};
    F32 r1{1.0F};

    /** Evaluate the paint at a device position (CPU implementation, the
     * GPU shaders implement the same formulas). */
    [[nodiscard]] auto eval(F32 x, F32 y) const -> Vec4f;

    auto operator==(const DLPaint& rhs) const -> bool {
        return type == rhs.type && color0 == rhs.color0 &&
               color1 == rhs.color1 && p0 == rhs.p0 && p1 == rhs.p1 &&
               r0 == rhs.r0 && r1 == rhs.r1;
    }
};

/** A clip mask defined by a filled path */
struct DLClipMask {
    U32 edgeOffset{0};
    U32 edgeCount{0};
    FillRule rule{FillRule::NonZero};
    /** If true, the mask is inverted (draw outside of the path) */
    bool invert{false};
    Rect bounds;
};

/** Clipping state of a draw command */
struct DLClip {
    /** Integer device scissor rect (always valid, the full canvas if no
     * clip rect is set). */
    IRect scissor;
    /** Clip masks (index in DrawList::clipMasks, -1 if unused) */
    I32 mask0{-1};
    I32 mask1{-1};

    auto operator==(const DLClip& rhs) const -> bool {
        return scissor == rhs.scissor && mask0 == rhs.mask0 &&
               mask1 == rhs.mask1;
    }
};

/** Filled path (also used for stroke outlines) */
struct DLFill {
    U32 edgeOffset{0};
    U32 edgeCount{0};
    FillRule rule{FillRule::NonZero};
    Rect bounds;
};

/** Axis aligned rectangle with analytic coverage */
struct DLRect {
    Rect rect;
};

/** Glyph quad (axis aligned, pixel aligned) */
struct DLGlyph {
    /** Device position of the top left corner of the glyph bitmap */
    I32 x{0};
    I32 y{0};
    /** Glyph bitmap location in the atlas page */
    IRect atlas;
    I32 page{0};
};

/** Image drawn on a device space parallelogram */
struct DLImage {
    ImagePtr image;
    /** Device position of the image source rect top-left corner */
    Vec2f origin;
    /** Device vectors along the source rect x and y axes (full width /
     * height of the source rect) */
    Vec2f axisX;
    Vec2f axisY;
    /** Source rect in image pixels */
    Rect src;
    ImageMode mode{ImageMode::Normal};
    /** Use bilinear filtering (otherwise nearest) */
    bool smooth{true};
};

enum class DLCmdType : U8 {
    Fill = 0,
    Rect = 1,
    Glyphs = 2,
    Image = 3,
    BeginLayer = 4,
    EndLayer = 5,
};

struct DLCommand {
    DLCmdType type{DLCmdType::Fill};
    /** Index in the array corresponding to the type (fills, rects, images,
     * layers) or first glyph index for Glyphs */
    U32 index{0};
    /** Number of glyphs (Glyphs commands) */
    U32 count{0};
    /** Paint index (unused for layers) */
    U32 paint{0};
    /** Clip index */
    U32 clip{0};
};

/** Layer definition */
struct DLLayer {
    LayerEffect effect;
};

/**
 * Backend independent list of drawing commands in device space, as recorded
 * by a Canvas and executed by a renderer (SoftwareRenderer or
 * DX11VGRenderer).
 */
struct DrawList {
    I32 width{0};
    I32 height{0};

    EdgeVector edges;
    Vector<DLFill> fills;
    Vector<DLRect> rects;
    Vector<DLGlyph> glyphs;
    Vector<DLImage> images;
    Vector<DLPaint> paints;
    Vector<DLClip> clips;
    Vector<DLClipMask> clipMasks;
    Vector<DLLayer> layers;
    Vector<DLCommand> commands;

    /** Glyph cache providing the atlas pages referenced by the glyphs. */
    GlyphCachePtr glyphCache;

    void clear();

    /** Device bounds of a command (used for culling / dirty regions) */
    [[nodiscard]] auto command_bounds(const DLCommand& cmd) const -> Rect;
};

} // namespace nv::vg

#endif
