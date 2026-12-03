#ifndef NV_VG_TEXTLAYOUT_H_
#define NV_VG_TEXTLAYOUT_H_

#include <nvk/vg/Font.h>

namespace nv::vg {

/** Text rendering parameters. */
struct TextStyle {
    FontPtr font;

    /** Font size in pixels (CSS semantic: em box height) */
    F32 size{16.0F};

    /** Additional space added after each character (CSS letter-spacing) */
    F32 letterSpacing{0.0F};

    /** If > 0, each character occupies exactly this horizontal space and the
     * glyphs are centered in their cell (monospace grid layout, as used by
     * the overlay text slots). letterSpacing is ignored in that case. */
    F32 cellAdvance{0.0F};

    TextAlign align{TextAlign::Left};
    TextBaseline baseline{TextBaseline::Alphabetic};

    /** Synthetic bold: stroke width added around the glyph outlines (in
     * pixels, 0 to disable). */
    F32 embolden{0.0F};

    /** Use the font kerning table (ignored in cell mode). */
    bool kerning{true};
};

/** A glyph with its pen position (on the baseline). */
struct PositionedGlyph {
    I32 glyph{0};
    U32 codepoint{0};
    /** Index of the character in the input code point array */
    I32 index{0};
    /** Pen position used to render the glyph */
    F32 x{0.0F};
    F32 y{0.0F};
    /** Logical horizontal extent of the character: [cellX, cellX+advance]
     * (includes the letter spacing, or the full cell in cell mode) */
    F32 cellX{0.0F};
    F32 advance{0.0F};
};

/** Result of a text layout operation. */
struct TextRun {
    Vector<PositionedGlyph> glyphs;

    /** Logical width of the text (advances + letter spacing) */
    F32 width{0.0F};

    /** Logical bounds: [x, x+width] x [baseline - ascent, baseline +
     * descent] */
    Rect bounds;

    /** Baseline position after alignment */
    F32 baselineY{0.0F};

    /** Start x position after alignment */
    F32 startX{0.0F};

    /** Horizontal extent [x0, x1] of the character cell 'index'
     * (characters [index, index+count) ). */
    [[nodiscard]] auto char_range(I32 index, I32 count = 1) const -> Rect;
};

/** Single line text layout. */
class TextLayout {
  public:
    /** Layout a list of code points, with the text anchored at (x,y)
     * according to the alignment and baseline settings of the style. */
    static auto layout(const Vector<U32>& codepoints, const TextStyle& style,
                       F32 x, F32 y) -> TextRun;

    /** Layout an UTF-8 string */
    static auto layout(const String& text, const TextStyle& style, F32 x,
                       F32 y) -> TextRun {
        return layout(utf8_decode(text), style, x, y);
    }

    /** Width of a text */
    static auto measure(const String& text, const TextStyle& style) -> F32;

    /** Vertical offset to apply to the anchor y to get the baseline. */
    static auto baseline_offset(const TextStyle& style) -> F32;
};

} // namespace nv::vg

#endif
