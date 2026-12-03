#ifndef NV_VG_GLYPHCACHE_H_
#define NV_VG_GLYPHCACHE_H_

#include <nvk/vg/Font.h>
#include <nvk/vg/Image.h>

namespace nv::vg {

/** Location of a cached glyph bitmap in the glyph atlas. */
struct CachedGlyph {
    /** Atlas page index (-1 for empty glyphs such as spaces) */
    I32 page{-1};
    /** Glyph pixels in the atlas page (padding excluded) */
    IRect atlas;
    /** Offset of the bitmap top left corner from the integer pen position */
    I32 left{0};
    I32 top{0};
};

/**
 * Cache of rasterized glyphs packed in R8 atlas pages.
 *
 * Glyphs are keyed by (font, size, glyph index, sub pixel offset,
 * embolden). Horizontal pen positions are quantized to 1/SUBPIXEL_STEPS of a
 * pixel.
 *
 * When all the pages are full, get_glyph() returns nullptr (the caller can
 * then render the glyph as a path) and the cache requests a reset, which is
 * performed by begin_frame() so that the glyphs referenced by a frame being
 * built are never overwritten.
 */
class GlyphCache : public RefObject {
    NV_DECLARE_CLASS(GlyphCache)
    NV_DECLARE_NO_COPY(GlyphCache)
    NV_DECLARE_NO_MOVE(GlyphCache)

  public:
    static constexpr I32 SUBPIXEL_STEPS = 4;
    static constexpr I32 PADDING = 1;

    explicit GlyphCache(I32 pageSize = 1024, I32 maxPages = 4);
    ~GlyphCache() override = default;

    static auto create(I32 pageSize = 1024, I32 maxPages = 4)
        -> RefPtr<GlyphCache> {
        return nv::create<GlyphCache>(pageSize, maxPages);
    }

    /** Get (rasterizing it if needed) a glyph. subX is the fractional part of
     * the pen position in [0,1). Returns nullptr if the glyph cannot be
     * cached (atlas full). */
    auto get_glyph(const Font& font, I32 glyph, F32 size, F32 subX,
                   F32 embolden = 0.0F) -> const CachedGlyph*;

    /** Quantize a sub pixel offset in [0,1) */
    static auto quantize_subpixel(F32 sub) -> I32 {
        I32 q = (I32)std::floor(sub * SUBPIXEL_STEPS + 0.5F);
        return std::clamp(q, 0, SUBPIXEL_STEPS - 1);
    }

    /** Must be called at the beginning of a frame: resets the cache if it
     * was full during the previous frame. */
    void begin_frame();

    /** Remove all the cached glyphs. */
    void clear();

    [[nodiscard]] auto num_pages() const -> I32 { return (I32)_pages.size(); }
    [[nodiscard]] auto page(I32 idx) const -> const RefPtr<Image>& {
        return _pages[idx].image;
    }
    [[nodiscard]] auto page_size() const -> I32 { return _pageSize; }
    [[nodiscard]] auto num_glyphs() const -> size_t { return _glyphs.size(); }

    /** Incremented each time the cache is cleared (the GPU renderers use this
     * to know when the atlas textures must be fully uploaded again). */
    [[nodiscard]] auto generation() const -> U32 { return _generation; }

  protected:
    struct Shelf {
        I32 y{0};
        I32 height{0};
        I32 x{0};
    };

    struct Page {
        RefPtr<Image> image;
        Vector<Shelf> shelves;
        I32 nextY{0};
    };

    struct Key {
        U32 fontId;
        U32 sizeQ;
        I32 glyph;
        I32 sub;
        U32 boldQ;
        auto operator==(const Key& rhs) const -> bool {
            return fontId == rhs.fontId && sizeQ == rhs.sizeQ &&
                   glyph == rhs.glyph && sub == rhs.sub && boldQ == rhs.boldQ;
        }
    };

    struct KeyHash {
        auto operator()(const Key& k) const -> size_t {
            U64 h = hash_64_fnv1a(&k, sizeof(Key));
            return (size_t)h;
        }
    };

    I32 _pageSize;
    I32 _maxPages;
    Vector<Page> _pages;
    std::unordered_map<Key, CachedGlyph, KeyHash> _glyphs;
    bool _resetRequested{false};
    U32 _generation{0};

    /** Allocate an area in the pages. */
    auto allocate(I32 w, I32 h, I32& page, I32& x, I32& y) -> bool;
};

using GlyphCachePtr = RefPtr<GlyphCache>;

} // namespace nv::vg

#endif
