#include <nvk/vg/Font.h>
#include <nvk/vg/Rasterizer.h>
#include <nvk/vg/Stroker.h>

// We use a private (static) copy of the stb_truetype implementation to
// avoid any symbol clash with other libraries embedding it (eg. ImGui).
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <external/stb/stb_truetype.h>

namespace nv::vg {

struct Font::Impl {
    Vector<U8> data;
    stbtt_fontinfo info{};
    I32 ascent{0};
    I32 descent{0};
    I32 lineGap{0};
    // Glyph index cache for the most common code points:
    mutable std::unordered_map<U32, I32> glyphCache;
    mutable std::mutex glyphMutex;
};

static auto next_font_id() -> U32 {
    static std::atomic<U32> counter{1};
    return counter.fetch_add(1);
}

Font::Font() : _impl(std::make_unique<Impl>()), _id(next_font_id()) {}

Font::~Font() = default;

auto Font::init(const U8* data, size_t size, I32 faceIndex) -> bool {
    _impl->data.assign(data, data + size);
    int offset = stbtt_GetFontOffsetForIndex(_impl->data.data(), faceIndex);
    if (offset < 0) {
        logERROR("Font: invalid face index {}", faceIndex);
        return false;
    }
    if (stbtt_InitFont(&_impl->info, _impl->data.data(), offset) == 0) {
        logERROR("Font: cannot initialize font data.");
        return false;
    }
    stbtt_GetFontVMetrics(&_impl->info, &_impl->ascent, &_impl->descent,
                          &_impl->lineGap);
    return true;
}

auto Font::load_memory(const U8* data, size_t size, I32 faceIndex)
    -> RefPtr<Font> {
    auto font = nv::create<Font>();
    if (!font->init(data, size, faceIndex)) {
        return nullptr;
    }
    return font;
}

auto Font::load_file(const String& filename, I32 faceIndex) -> RefPtr<Font> {
    if (!virtual_file_exists(filename, true)) {
        logERROR("Font::load_file(): cannot find font file {}", filename);
        return nullptr;
    }
    String content = read_virtual_file(filename, true);
    auto font =
        load_memory((const U8*)content.data(), content.size(), faceIndex);
    if (font != nullptr) {
        font->set_name(filename);
    }
    return font;
}

auto Font::scale_for_size(F32 size) const -> F32 {
    return stbtt_ScaleForMappingEmToPixels(&_impl->info, size);
}

auto Font::metrics(F32 size) const -> FontMetrics {
    F32 s = scale_for_size(size);
    return {F32(_impl->ascent) * s, -F32(_impl->descent) * s,
            F32(_impl->lineGap) * s};
}

auto Font::glyph_index(U32 codepoint) const -> I32 {
    std::lock_guard<std::mutex> lock(_impl->glyphMutex);
    auto it = _impl->glyphCache.find(codepoint);
    if (it != _impl->glyphCache.end()) {
        return it->second;
    }
    I32 idx = stbtt_FindGlyphIndex(&_impl->info, (int)codepoint);
    _impl->glyphCache[codepoint] = idx;
    return idx;
}

auto Font::advance(I32 glyph, F32 size) const -> F32 {
    int adv = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(&_impl->info, glyph, &adv, &lsb);
    return F32(adv) * scale_for_size(size);
}

auto Font::kerning(I32 glyph1, I32 glyph2, F32 size) const -> F32 {
    if (glyph1 == 0 || glyph2 == 0) {
        return 0.0F;
    }
    int k = stbtt_GetGlyphKernAdvance(&_impl->info, glyph1, glyph2);
    return F32(k) * scale_for_size(size);
}

auto Font::glyph_path(I32 glyph, F32 size, F32 x, F32 y, Path& out) const
    -> bool {
    stbtt_vertex* verts = nullptr;
    int num = stbtt_GetGlyphShape(&_impl->info, glyph, &verts);
    if (num <= 0 || verts == nullptr) {
        if (verts != nullptr) {
            stbtt_FreeShape(&_impl->info, verts);
        }
        return false;
    }

    F32 s = scale_for_size(size);
    // Font units have the Y axis pointing up:
    auto px = [&](F32 vx) { return x + vx * s; };
    auto py = [&](F32 vy) { return y - vy * s; };

    bool open = false;
    for (int i = 0; i < num; ++i) {
        const auto& v = verts[i];
        switch (v.type) {
        case STBTT_vmove:
            if (open) {
                out.close();
            }
            out.move_to(px(v.x), py(v.y));
            open = true;
            break;
        case STBTT_vline:
            out.line_to(px(v.x), py(v.y));
            break;
        case STBTT_vcurve:
            out.quad_to(px(v.cx), py(v.cy), px(v.x), py(v.y));
            break;
        case STBTT_vcubic:
            out.cubic_to(px(v.cx), py(v.cy), px(v.cx1), py(v.cy1), px(v.x),
                         py(v.y));
            break;
        default:
            break;
        }
    }
    if (open) {
        out.close();
    }

    stbtt_FreeShape(&_impl->info, verts);
    return true;
}

auto Font::rasterize_glyph(I32 glyph, F32 size, F32 subX, F32 subY,
                           GlyphBitmap& out, F32 embolden) const -> bool {
    out = GlyphBitmap();

    Path path;
    if (!glyph_path(glyph, size, subX, subY, path)) {
        // No outline (eg. space): empty bitmap but still a valid glyph
        return true;
    }

    Polylines polys;
    path.flatten(polys, 0.05F);
    if (embolden > 0.0F) {
        // Orient the glyph contours so that they produce a positive winding
        // like the stroke outlines:
        Stroker::normalize_fill_orientation(polys);
        StrokeStyle st;
        st.width = embolden;
        st.join = LineJoin::Round;
        Polylines closed = polys;
        for (auto& pl : closed) {
            pl.closed = true;
        }
        Stroker::stroke(closed, st, 0.05F, polys);
    }

    EdgeVector edges;
    Rasterizer::add_polygons(polys, edges);
    if (edges.empty()) {
        return true;
    }

    Rect bounds = Rasterizer::edge_bounds(edges);
    IRect rect = bounds.to_irect();
    if (rect.empty()) {
        return true;
    }

    Vector<F32> acc;
    Rasterizer::accumulate(edges, rect, acc);

    out.left = rect.x;
    out.top = rect.y;
    out.width = rect.width;
    out.height = rect.height;
    out.data.resize(acc.size());
    for (size_t i = 0; i < acc.size(); ++i) {
        F32 c = Rasterizer::apply_fill_rule(acc[i], FillRule::NonZero);
        out.data[i] = (U8)std::lround(c * 255.0F);
    }
    return true;
}

} // namespace nv::vg
