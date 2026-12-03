#ifndef NV_VG_IMAGE_H_
#define NV_VG_IMAGE_H_

#include <nvk/vg/Color.h>

namespace nv::vg {

enum class PixelFormat : U8 {
    R8 = 0,    // single channel (coverage / alpha masks, glyph atlas)
    RGBA8 = 1, // 4 channels, 8 bits each
};

/**
 * CPU image used by the vg module (image sources, glyph atlas pages, render
 * targets of the software renderer, read back of GPU render targets).
 *
 * RGBA8 images used as drawing sources or targets are expected to use
 * premultiplied alpha (see premultiply()).
 */
class Image : public RefObject {
    NV_DECLARE_CLASS(Image)
    NV_DECLARE_NO_COPY(Image)
    NV_DECLARE_NO_MOVE(Image)

  public:
    Image(I32 width, I32 height, PixelFormat fmt = PixelFormat::RGBA8);
    ~Image() override = default;

    static auto create(I32 width, I32 height,
                       PixelFormat fmt = PixelFormat::RGBA8) -> RefPtr<Image>;

    /** Load an image file (png, jpg, bmp, tga...) using stb_image. The image
     * is converted to RGBA8. If premultiply is true (default), the color
     * components are premultiplied by the alpha channel. */
    static auto load_file(const String& filename, bool premultiply = true)
        -> RefPtr<Image>;

    /** Load an image from an encoded memory buffer (png, jpg...). */
    static auto load_memory(const U8* data, size_t size,
                            bool premultiply = true) -> RefPtr<Image>;

    /** Create an RGBA8 image from raw pixels (straight alpha by default). */
    static auto from_rgba8(I32 width, I32 height, const U8* pixels,
                           bool premultiply = true) -> RefPtr<Image>;

    /** Save as PNG (requires the stb_image_write implementation to be
     * compiled in the application). RGBA8 images are un-premultiplied if
     * 'unpremultiply' is true. */
    auto save_png(const String& filename, bool unpremultiply = true) const
        -> bool;

    [[nodiscard]] auto width() const -> I32 { return _width; }
    [[nodiscard]] auto height() const -> I32 { return _height; }
    [[nodiscard]] auto format() const -> PixelFormat { return _format; }
    [[nodiscard]] auto channels() const -> I32 {
        return _format == PixelFormat::R8 ? 1 : 4;
    }
    [[nodiscard]] auto stride() const -> I32 { return _width * channels(); }

    [[nodiscard]] auto data() -> U8* { return _data.data(); }
    [[nodiscard]] auto data() const -> const U8* { return _data.data(); }
    [[nodiscard]] auto size_bytes() const -> size_t { return _data.size(); }

    /** Pointer to the first byte of a pixel */
    [[nodiscard]] auto pixel(I32 x, I32 y) -> U8* {
        return _data.data() + ((size_t)y * _width + x) * channels();
    }
    [[nodiscard]] auto pixel(I32 x, I32 y) const -> const U8* {
        return _data.data() + ((size_t)y * _width + x) * channels();
    }

    /** Fill the whole image with a value (all channels) */
    void fill(U8 value);

    /** Fill an RGBA8 image with a color (stored premultiplied). */
    void fill(const Color& color);

    /** Premultiply the color components of an RGBA8 image */
    void premultiply();

    /** Un-premultiply the color components of an RGBA8 image */
    void unpremultiply();

    /** Copy a block of pixels from another image with the same format. */
    void blit(const Image& src, I32 dstX, I32 dstY);

    /** Unique id of this image (used by the renderers to cache GPU
     * resources). */
    [[nodiscard]] auto uid() const -> U64 { return _uid; }

    /** Version number, incremented by mark_dirty(). The GPU renderers
     * upload the image content again when the version changes. */
    [[nodiscard]] auto version() const -> U64 { return _version; }

    /** Notify that the image content was modified. If a rect is provided only
     * that part is marked as dirty (accumulated until clear_dirty_rect()). */
    void mark_dirty();
    void mark_dirty(const IRect& rect);

    /** Dirty area since the last call to clear_dirty_rect() */
    [[nodiscard]] auto dirty_rect() const -> const IRect& { return _dirty; }
    void clear_dirty_rect() { _dirty = {}; }

    /** Max absolute difference between the channels of two images of the
     * same size and format, and number of pixels with a difference greater
     * than 'threshold'. */
    static auto compare(const Image& a, const Image& b, I32 threshold,
                        I32* maxDiff = nullptr) -> I64;

  protected:
    I32 _width{0};
    I32 _height{0};
    PixelFormat _format{PixelFormat::RGBA8};
    Vector<U8> _data;
    U64 _uid{0};
    U64 _version{1};
    IRect _dirty;
};

using ImagePtr = RefPtr<Image>;

} // namespace nv::vg

#endif
