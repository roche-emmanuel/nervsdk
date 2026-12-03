#include <nvk/vg/TextLayout.h>

namespace nv::vg {

auto TextRun::char_range(I32 index, I32 count) const -> Rect {
    Rect r = Rect::invalid();
    for (const auto& g : glyphs) {
        if (g.index >= index && g.index < index + count) {
            r.extend(g.cellX, bounds.y0);
            r.extend(g.cellX + g.advance, bounds.y1);
        }
    }
    return r;
}

auto TextLayout::baseline_offset(const TextStyle& style) -> F32 {
    if (style.font == nullptr) {
        return 0.0F;
    }
    FontMetrics m = style.font->metrics(style.size);
    switch (style.baseline) {
    case TextBaseline::Top:
        return m.ascent;
    case TextBaseline::Middle:
        return (m.ascent - m.descent) * 0.5F;
    case TextBaseline::Bottom:
        return -m.descent;
    case TextBaseline::Alphabetic:
    default:
        return 0.0F;
    }
}

auto TextLayout::layout(const Vector<U32>& codepoints, const TextStyle& style,
                        F32 x, F32 y) -> TextRun {
    TextRun run;
    if (style.font == nullptr) {
        logWARN("TextLayout: no font provided.");
        return run;
    }

    const Font& font = *style.font;
    run.glyphs.reserve(codepoints.size());

    F32 pen = 0.0F;
    I32 prevGlyph = 0;
    bool cellMode = style.cellAdvance > 0.0F;
    for (size_t i = 0; i < codepoints.size(); ++i) {
        U32 cp = codepoints[i];
        I32 glyph = font.glyph_index(cp);
        F32 adv = font.advance(glyph, style.size);

        PositionedGlyph pg;
        pg.glyph = glyph;
        pg.codepoint = cp;
        pg.index = (I32)i;

        if (cellMode) {
            pg.cellX = pen;
            pg.x = pen + (style.cellAdvance - adv) * 0.5F;
            pg.advance = style.cellAdvance;
            pen += style.cellAdvance;
        } else {
            if (style.kerning && prevGlyph != 0) {
                pen += font.kerning(prevGlyph, glyph, style.size);
            }
            pg.cellX = pen;
            pg.x = pen;
            pg.advance = adv + style.letterSpacing;
            pen += adv + style.letterSpacing;
        }
        prevGlyph = glyph;
        run.glyphs.push_back(pg);
    }

    run.width = pen;

    F32 startX = x;
    switch (style.align) {
    case TextAlign::Center:
        startX = x - pen * 0.5F;
        break;
    case TextAlign::Right:
        startX = x - pen;
        break;
    case TextAlign::Left:
    default:
        break;
    }

    F32 baseY = y + baseline_offset(style);
    FontMetrics m = font.metrics(style.size);

    for (auto& g : run.glyphs) {
        g.x += startX;
        g.cellX += startX;
        g.y = baseY;
    }

    run.startX = startX;
    run.baselineY = baseY;
    run.bounds = {startX, baseY - m.ascent, startX + pen, baseY + m.descent};
    return run;
}

auto TextLayout::measure(const String& text, const TextStyle& style) -> F32 {
    return layout(text, style, 0.0F, 0.0F).width;
}

} // namespace nv::vg
