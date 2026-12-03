#ifndef NV_VG_FONT_H_
#define NV_VG_FONT_H_

#include <nvk/vg/Path.h>

namespace nv::vg {

/** Glyph coverage bitmap (8 bits per pixel). */
struct GlyphBitmap {
    /** Position of the top left corner of the bitmap relative to the pen
     * position (on the baseline), in pixels. */
    I32 left{0};
    I32 top{0};
    I32 width{0};
    I32 height{0};
    Vector<U8> data;

    [[nodiscard]] auto empty() const -> bool {
        return width <= 0 || height <= 0;
    }
};

/** Vertical metrics in pixels for a given font size. */
struct FontMetrics {
    F32 ascent{0.0F};  // distance from the baseline to the top (> 0)
    F32 descent{0.0F}; // distance from the baseline to the bottom (> 0)
    F32 lineGap{0.0F};

    [[nodiscard]] auto line_height() const -> F32 {
        return ascent + descent + lineGap;
    }
};

/**
 * TrueType / OpenType (glyf outlines) font based on stb_truetype.
 *
 * Font sizes follow the CSS semantic: the size is the height of the em box
 * in pixels.
 *
 * The glyphs are rasterized with the vg Rasterizer (exact area coverage), so
 * that bitmap glyphs and glyphs rendered as paths are identical.
 */
class Font : public RefObject {
    NV_DECLARE_CLASS(Font)
    NV_DECLARE_NO_COPY(Font)
    NV_DECLARE_NO_MOVE(Font)

  public:
    Font();
    ~Font() override;

    /** Load a font file (using the NervSDK virtual file system, so files
     * from resource packs are supported). Returns nullptr on error. */
    static auto load_file(const String& filename, I32 faceIndex = 0)
        -> RefPtr<Font>;

    /** Load a font from memory (the data is copied). */
    static auto load_memory(const U8* data, size_t size, I32 faceIndex = 0)
        -> RefPtr<Font>;

    /** Unique id of this font instance */
    [[nodiscard]] auto id() const -> U32 { return _id; }

    /** Name of this font (file name or user provided name) */
    [[nodiscard]] auto name() const -> const String& { return _name; }
    void set_name(const String& name) { _name = name; }

    /** Scale factor from font units to pixels for a given size */
    [[nodiscard]] auto scale_for_size(F32 size) const -> F32;

    /** Vertical metrics for a given size */
    [[nodiscard]] auto metrics(F32 size) const -> FontMetrics;

    /** Get the glyph index of a code point (0 if not available). */
    [[nodiscard]] auto glyph_index(U32 codepoint) const -> I32;

    /** Check if a code point is available in this font */
    [[nodiscard]] auto has_codepoint(U32 codepoint) const -> bool {
        return glyph_index(codepoint) != 0;
    }

    /** Horizontal advance of a glyph in pixels. */
    [[nodiscard]] auto advance(I32 glyph, F32 size) const -> F32;

    /** Kerning adjustment between 2 glyphs in pixels. */
    [[nodiscard]] auto kerning(I32 glyph1, I32 glyph2, F32 size) const -> F32;

    /** Get the outline of a glyph as a path, in pixels, with the pen
     * position (on the baseline) at (x,y) and the Y axis pointing down.
     * Returns false if the glyph has no outline (eg. space). */
    auto glyph_path(I32 glyph, F32 size, F32 x, F32 y, Path& out) const
        -> bool;

    /** Rasterize a glyph. (subX, subY) is a sub pixel offset of the pen
     * position in [0,1). If embolden > 0, the glyph outline is also stroked
     * with that width (synthetic bold). */
    auto rasterize_glyph(I32 glyph, F32 size, F32 subX, F32 subY,
                         GlyphBitmap& out, F32 embolden = 0.0F) const -> bool;

  protected:
    struct Impl;
    std::unique_ptr<Impl> _impl;
    U32 _id{0};
    String _name;

    auto init(const U8* data, size_t size, I32 faceIndex) -> bool;
};

using FontPtr = RefPtr<Font>;

} // namespace nv::vg

#endif
