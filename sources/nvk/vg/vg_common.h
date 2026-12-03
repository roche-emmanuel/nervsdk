#ifndef NV_VG_COMMON_H_
#define NV_VG_COMMON_H_

// Common definitions for the NervSDK "vg" (vector graphics) module.
//
// The vg module provides a backend independent 2D drawing toolkit:
//  - Path: SVG like path construction (M/L/H/V/C/S/Q/T/A/Z + canvas helpers)
//  - Stroker: conversion of stroked paths into fillable outlines (caps,
//    joins, miter limit, dash patterns)
//  - Rasterizer: exact area coverage rasterization (CPU reference)
//  - Font / GlyphCache / TextLayout: TrueType text rendering support
//  - Canvas: HTML5-canvas like immediate mode API recording a DrawList
//  - SoftwareRenderer: CPU backend executing a DrawList
// The DX11 backend lives in nvk/dx/DX11VGRenderer.h.
//
// Everything lives in the nv::vg namespace to avoid any clash with the
// NervLand nvGPU classes (nv::Path2d, nv::Canvas, nv::Paint...).
//
// Coordinate system: device pixels, origin at the top left corner, Y axis
// pointing down (same convention as SVG/HTML canvas). Pixel (i,j) covers the
// area [i,i+1]x[j,j+1], its center is at (i+0.5, j+0.5).

#include <nvk_common.h>

namespace nv::vg {

/** Fill rule used to resolve the winding number into a coverage value */
enum class FillRule : U8 {
    NonZero = 0,
    EvenOdd = 1,
};

/** Shape used at the ends of open stroked sub-paths */
enum class LineCap : U8 {
    Butt = 0,
    Round = 1,
    Square = 2,
};

/** Shape used at the corners of stroked paths */
enum class LineJoin : U8 {
    Miter = 0,
    Round = 1,
    Bevel = 2,
};

/** Horizontal text alignment relative to the text position */
enum class TextAlign : U8 {
    Left = 0,
    Center = 1,
    Right = 2,
};

/** Vertical text alignment relative to the text position */
enum class TextBaseline : U8 {
    Alphabetic = 0, // y is the baseline
    Top = 1,        // y is the top of the em box (ascent)
    Middle = 2,     // y is the middle of the em box
    Bottom = 3,     // y is the bottom of the em box (descent)
};

/** Default flattening tolerance in device pixels. */
constexpr F32 DEFAULT_TOLERANCE = 0.25F;

/** Simple integer rectangle (x, y, width, height) */
struct IRect {
    I32 x{0};
    I32 y{0};
    I32 width{0};
    I32 height{0};

    [[nodiscard]] auto empty() const -> bool {
        return width <= 0 || height <= 0;
    }
    [[nodiscard]] auto right() const -> I32 { return x + width; }
    [[nodiscard]] auto bottom() const -> I32 { return y + height; }

    [[nodiscard]] auto intersected(const IRect& r) const -> IRect {
        I32 x0 = std::max(x, r.x);
        I32 y0 = std::max(y, r.y);
        I32 x1 = std::min(right(), r.right());
        I32 y1 = std::min(bottom(), r.bottom());
        if (x1 <= x0 || y1 <= y0) {
            return {x0, y0, 0, 0};
        }
        return {x0, y0, x1 - x0, y1 - y0};
    }

    auto operator==(const IRect& r) const -> bool {
        return x == r.x && y == r.y && width == r.width && height == r.height;
    }
};

/** Simple float rectangle defined by its min/max corners. */
struct Rect {
    F32 x0{0.0F};
    F32 y0{0.0F};
    F32 x1{0.0F};
    F32 y1{0.0F};

    static auto from_xywh(F32 x, F32 y, F32 w, F32 h) -> Rect {
        return {x, y, x + w, y + h};
    }

    /** An "empty" rect that can be extended. */
    static auto invalid() -> Rect {
        return {std::numeric_limits<F32>::max(),
                std::numeric_limits<F32>::max(),
                std::numeric_limits<F32>::lowest(),
                std::numeric_limits<F32>::lowest()};
    }

    [[nodiscard]] auto valid() const -> bool { return x1 >= x0 && y1 >= y0; }
    [[nodiscard]] auto empty() const -> bool { return x1 <= x0 || y1 <= y0; }
    [[nodiscard]] auto width() const -> F32 { return x1 - x0; }
    [[nodiscard]] auto height() const -> F32 { return y1 - y0; }

    void extend(F32 x, F32 y) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }

    void extend(const Rect& r) {
        if (!r.valid()) {
            return;
        }
        extend(r.x0, r.y0);
        extend(r.x1, r.y1);
    }

    [[nodiscard]] auto intersected(const Rect& r) const -> Rect {
        Rect res{std::max(x0, r.x0), std::max(y0, r.y0), std::min(x1, r.x1),
                 std::min(y1, r.y1)};
        if (res.x1 < res.x0) {
            res.x1 = res.x0;
        }
        if (res.y1 < res.y0) {
            res.y1 = res.y0;
        }
        return res;
    }

    [[nodiscard]] auto contains(F32 x, F32 y) const -> bool {
        return x >= x0 && x <= x1 && y >= y0 && y <= y1;
    }

    /** Smallest integer rect containing this rect. */
    [[nodiscard]] auto to_irect() const -> IRect {
        if (!valid()) {
            return {};
        }
        I32 ix0 = (I32)std::floor(x0);
        I32 iy0 = (I32)std::floor(y0);
        I32 ix1 = (I32)std::ceil(x1);
        I32 iy1 = (I32)std::ceil(y1);
        return {ix0, iy0, ix1 - ix0, iy1 - iy0};
    }

    auto operator==(const Rect& r) const -> bool {
        return x0 == r.x0 && y0 == r.y0 && x1 == r.x1 && y1 == r.y1;
    }
};

/** A flattened sub-path: list of points + closed flag. */
struct Polyline {
    Vector<Vec2f> points;
    bool closed{false};
};

using Polylines = Vector<Polyline>;

/** Directed line segment in device space, used for coverage computation. */
struct Edge {
    F32 x0{0.0F};
    F32 y0{0.0F};
    F32 x1{0.0F};
    F32 y1{0.0F};
};

using EdgeVector = Vector<Edge>;

/** Decode an UTF-8 string into unicode code points (invalid sequences are
 * replaced with U+FFFD). */
auto utf8_decode(const String& str) -> Vector<U32>;

/** Encode a single code point to UTF-8. */
auto utf8_encode(U32 codepoint) -> String;

} // namespace nv::vg

#endif
