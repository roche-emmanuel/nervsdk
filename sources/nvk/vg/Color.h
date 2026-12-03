#ifndef NV_VG_COLOR_H_
#define NV_VG_COLOR_H_

#include <nvk/vg/vg_common.h>

namespace nv::vg {

/** RGBA color with straight (non premultiplied) float components in [0,1].
 */
struct Color {
    F32 r{0.0F};
    F32 g{0.0F};
    F32 b{0.0F};
    F32 a{1.0F};

    constexpr Color() = default;
    constexpr Color(F32 rr, F32 gg, F32 bb, F32 aa = 1.0F)
        : r(rr), g(gg), b(bb), a(aa) {}

    /** Build from 8 bit components */
    static constexpr auto rgba8(U8 rr, U8 gg, U8 bb, U8 aa = 255) -> Color {
        return {F32(rr) / 255.0F, F32(gg) / 255.0F, F32(bb) / 255.0F,
                F32(aa) / 255.0F};
    }

    /** Build from a packed 0xRRGGBB value */
    static constexpr auto hex(U32 rgb, F32 alpha = 1.0F) -> Color {
        return {F32((rgb >> 16) & 0xFF) / 255.0F,
                F32((rgb >> 8) & 0xFF) / 255.0F, F32(rgb & 0xFF) / 255.0F,
                alpha};
    }

    static constexpr auto black(F32 alpha = 1.0F) -> Color {
        return {0.0F, 0.0F, 0.0F, alpha};
    }
    static constexpr auto white(F32 alpha = 1.0F) -> Color {
        return {1.0F, 1.0F, 1.0F, alpha};
    }
    static constexpr auto transparent() -> Color {
        return {0.0F, 0.0F, 0.0F, 0.0F};
    }

    /** Return a copy of this color with a different alpha */
    [[nodiscard]] constexpr auto with_alpha(F32 alpha) const -> Color {
        return {r, g, b, alpha};
    }

    /** Return a copy with the alpha multiplied by the given factor */
    [[nodiscard]] constexpr auto faded(F32 factor) const -> Color {
        return {r, g, b, a * factor};
    }

    /** Premultiplied components (r*a, g*a, b*a, a) */
    [[nodiscard]] auto premultiplied() const -> Vec4f {
        return {r * a, g * a, b * a, a};
    }

    /** Packed RGBA8 bytes (straight alpha). */
    [[nodiscard]] auto to_rgba8() const -> std::array<U8, 4>;

    /** Parse a color string.
     * Supported formats:
     *  - "r,g,b" or "r g b" (0-255 components, as used by the mxview
     * overlays)
     *  - "r,g,b,a" (0-255 components + alpha in [0,1])
     *  - "rgb(r,g,b)", "rgba(r,g,b,a)"
     *  - "#rgb", "#rgba", "#rrggbb", "#rrggbbaa"
     *  - a few named colors: black, white, red, green, blue, yellow, cyan,
     *    magenta, gray/grey, orange, transparent
     * Returns false (and leaves 'out' untouched) if the string cannot be
     * parsed.
     */
    static auto parse(const String& str, Color& out) -> bool;

    /** Parse a color string, throwing an exception on error. */
    static auto from_string(const String& str) -> Color;

    auto operator==(const Color& rhs) const -> bool {
        return r == rhs.r && g == rhs.g && b == rhs.b && a == rhs.a;
    }
    auto operator!=(const Color& rhs) const -> bool { return !(*this == rhs); }
};

} // namespace nv::vg

template <> struct fmt::formatter<nv::vg::Color> {
    constexpr auto parse(format_parse_context& ctx) { return ctx.begin(); }
    template <typename FormatContext>
    auto format(const nv::vg::Color& c, FormatContext& ctx) const {
        return fmt::format_to(ctx.out(), "Color({:.3f}, {:.3f}, {:.3f}, {:.3f})",
                              c.r, c.g, c.b, c.a);
    }
};

#endif
