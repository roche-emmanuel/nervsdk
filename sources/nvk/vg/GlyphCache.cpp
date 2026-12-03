#include <nvk/vg/GlyphCache.h>

namespace nv::vg {

GlyphCache::GlyphCache(I32 pageSize, I32 maxPages)
    : _pageSize(std::max(64, pageSize)), _maxPages(std::max(1, maxPages)) {}

void GlyphCache::begin_frame() {
    if (_resetRequested) {
        logDEBUG("GlyphCache: atlas full, resetting the glyph cache.");
        clear();
    }
}

void GlyphCache::clear() {
    _glyphs.clear();
    for (auto& page : _pages) {
        page.shelves.clear();
        page.nextY = 0;
        page.image->fill((U8)0);
    }
    _resetRequested = false;
    _generation++;
}

auto GlyphCache::allocate(I32 w, I32 h, I32& pageIdx, I32& x, I32& y)
    -> bool {
    if (w > _pageSize || h > _pageSize) {
        return false;
    }

    auto tryPage = [&](Page& page) -> bool {
        // Find the best shelf (smallest height that fits):
        Shelf* best = nullptr;
        for (auto& shelf : page.shelves) {
            if (shelf.height >= h && shelf.x + w <= _pageSize) {
                if (best == nullptr || shelf.height < best->height) {
                    best = &shelf;
                }
            }
        }
        // Don't waste too much space in a shelf much taller than needed:
        if (best != nullptr && best->height > h * 2 + 4 &&
            page.nextY + h <= _pageSize) {
            best = nullptr;
        }
        if (best == nullptr) {
            if (page.nextY + h > _pageSize) {
                return false;
            }
            page.shelves.push_back({page.nextY, h, 0});
            page.nextY += h;
            best = &page.shelves.back();
        }
        x = best->x;
        y = best->y;
        best->x += w;
        return true;
    };

    for (size_t i = 0; i < _pages.size(); ++i) {
        if (tryPage(_pages[i])) {
            pageIdx = (I32)i;
            return true;
        }
    }

    if ((I32)_pages.size() >= _maxPages) {
        return false;
    }

    Page page;
    page.image = Image::create(_pageSize, _pageSize, PixelFormat::R8);
    _pages.push_back(page);
    if (tryPage(_pages.back())) {
        pageIdx = (I32)_pages.size() - 1;
        return true;
    }
    return false;
}

auto GlyphCache::get_glyph(const Font& font, I32 glyph, F32 size, F32 subX,
                           F32 embolden) -> const CachedGlyph* {
    I32 sub = quantize_subpixel(subX);
    Key key{font.id(), (U32)std::lround(size * 64.0F), glyph, sub,
            (U32)std::lround(embolden * 64.0F)};

    auto it = _glyphs.find(key);
    if (it != _glyphs.end()) {
        return &it->second;
    }

    GlyphBitmap bmp;
    font.rasterize_glyph(glyph, size, F32(sub) / F32(SUBPIXEL_STEPS), 0.0F,
                         bmp, embolden);

    CachedGlyph entry;
    if (!bmp.empty()) {
        I32 pw = bmp.width + 2 * PADDING;
        I32 ph = bmp.height + 2 * PADDING;
        I32 pageIdx = -1;
        I32 px = 0;
        I32 py = 0;
        if (!allocate(pw, ph, pageIdx, px, py)) {
            _resetRequested = true;
            return nullptr;
        }

        auto& img = *_pages[pageIdx].image;
        for (I32 row = 0; row < bmp.height; ++row) {
            std::memcpy(img.pixel(px + PADDING, py + PADDING + row),
                        bmp.data.data() + (size_t)row * bmp.width,
                        bmp.width);
        }
        img.mark_dirty({px, py, pw, ph});

        entry.page = pageIdx;
        entry.atlas = {px + PADDING, py + PADDING, bmp.width, bmp.height};
        entry.left = bmp.left;
        entry.top = bmp.top;
    }

    auto res = _glyphs.emplace(key, entry);
    return &res.first->second;
}

} // namespace nv::vg
