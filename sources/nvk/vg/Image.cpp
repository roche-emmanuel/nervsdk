#include <nvk/vg/Image.h>

#include <external/stb/stb_image.h>
#include <external/stb/stb_image_write.h>

namespace nv::vg {

static auto next_image_uid() -> U64 {
    static std::atomic<U64> counter{1};
    return counter.fetch_add(1);
}

Image::Image(I32 width, I32 height, PixelFormat fmt)
    : _width(std::max(0, width)), _height(std::max(0, height)), _format(fmt),
      _uid(next_image_uid()) {
    _data.resize((size_t)_width * _height * channels(), 0);
}

auto Image::create(I32 width, I32 height, PixelFormat fmt) -> RefPtr<Image> {
    return nv::create<Image>(width, height, fmt);
}

auto Image::from_rgba8(I32 width, I32 height, const U8* pixels,
                       bool premultiply) -> RefPtr<Image> {
    auto img = create(width, height, PixelFormat::RGBA8);
    if (pixels != nullptr) {
        std::memcpy(img->data(), pixels, img->size_bytes());
    }
    if (premultiply) {
        img->premultiply();
    }
    return img;
}

auto Image::load_memory(const U8* data, size_t size, bool premultiply)
    -> RefPtr<Image> {
    int w = 0;
    int h = 0;
    int comp = 0;
    unsigned char* pixels =
        stbi_load_from_memory(data, (int)size, &w, &h, &comp, 4);
    if (pixels == nullptr) {
        logERROR("Image::load_memory(): cannot decode image ({})",
                 stbi_failure_reason() != nullptr ? stbi_failure_reason()
                                                  : "unknown error");
        return nullptr;
    }
    auto img = from_rgba8(w, h, pixels, premultiply);
    stbi_image_free(pixels);
    return img;
}

auto Image::load_file(const String& filename, bool premultiply)
    -> RefPtr<Image> {
    if (!virtual_file_exists(filename, true)) {
        logERROR("Image::load_file(): cannot find file {}", filename);
        return nullptr;
    }
    String content = read_virtual_file(filename, true);
    return load_memory((const U8*)content.data(), content.size(), premultiply);
}

auto Image::save_png(const String& filename, bool unpremultiply) const
    -> bool {
    if (_format == PixelFormat::RGBA8 && unpremultiply) {
        Vector<U8> tmp(_data);
        for (size_t i = 0; i + 3 < tmp.size(); i += 4) {
            U8 a = tmp[i + 3];
            if (a > 0 && a < 255) {
                for (int c = 0; c < 3; ++c) {
                    tmp[i + c] =
                        (U8)std::min(255, (tmp[i + c] * 255 + a / 2) / a);
                }
            }
        }
        return stbi_write_png(filename.c_str(), _width, _height, 4,
                              tmp.data(), stride()) != 0;
    }
    return stbi_write_png(filename.c_str(), _width, _height, channels(),
                          _data.data(), stride()) != 0;
}

void Image::fill(U8 value) {
    std::fill(_data.begin(), _data.end(), value);
    mark_dirty();
}

void Image::fill(const Color& color) {
    NVCHK(_format == PixelFormat::RGBA8, "fill(Color) requires an RGBA8 image");
    auto pm = color.premultiplied();
    U8 px[4] = {(U8)std::lround(std::clamp(pm.x(), 0.0F, 1.0F) * 255.0F),
                (U8)std::lround(std::clamp(pm.y(), 0.0F, 1.0F) * 255.0F),
                (U8)std::lround(std::clamp(pm.z(), 0.0F, 1.0F) * 255.0F),
                (U8)std::lround(std::clamp(pm.w(), 0.0F, 1.0F) * 255.0F)};
    for (size_t i = 0; i + 3 < _data.size(); i += 4) {
        std::memcpy(&_data[i], px, 4);
    }
    mark_dirty();
}

void Image::premultiply() {
    if (_format != PixelFormat::RGBA8) {
        return;
    }
    for (size_t i = 0; i + 3 < _data.size(); i += 4) {
        U32 a = _data[i + 3];
        for (int c = 0; c < 3; ++c) {
            _data[i + c] = (U8)((_data[i + c] * a + 127) / 255);
        }
    }
    mark_dirty();
}

void Image::unpremultiply() {
    if (_format != PixelFormat::RGBA8) {
        return;
    }
    for (size_t i = 0; i + 3 < _data.size(); i += 4) {
        U32 a = _data[i + 3];
        if (a > 0 && a < 255) {
            for (int c = 0; c < 3; ++c) {
                _data[i + c] = (U8)std::min(255U, (_data[i + c] * 255 + a / 2) / a);
            }
        }
    }
    mark_dirty();
}

void Image::blit(const Image& src, I32 dstX, I32 dstY) {
    NVCHK(src.format() == _format, "Image::blit(): format mismatch");
    IRect dst = IRect{dstX, dstY, src.width(), src.height()}.intersected(
        {0, 0, _width, _height});
    if (dst.empty()) {
        return;
    }
    I32 ch = channels();
    for (I32 y = dst.y; y < dst.bottom(); ++y) {
        const U8* s = src.pixel(dst.x - dstX, y - dstY);
        U8* d = pixel(dst.x, y);
        std::memcpy(d, s, (size_t)dst.width * ch);
    }
    mark_dirty(dst);
}

void Image::mark_dirty() { mark_dirty({0, 0, _width, _height}); }

void Image::mark_dirty(const IRect& rect) {
    _version++;
    if (_dirty.empty()) {
        _dirty = rect;
    } else {
        I32 x0 = std::min(_dirty.x, rect.x);
        I32 y0 = std::min(_dirty.y, rect.y);
        I32 x1 = std::max(_dirty.right(), rect.right());
        I32 y1 = std::max(_dirty.bottom(), rect.bottom());
        _dirty = {x0, y0, x1 - x0, y1 - y0};
    }
}

auto Image::compare(const Image& a, const Image& b, I32 threshold,
                    I32* maxDiff) -> I64 {
    NVCHK(a.width() == b.width() && a.height() == b.height() &&
              a.format() == b.format(),
          "Image::compare(): images must have the same size and format");
    I64 count = 0;
    I32 mdiff = 0;
    I32 ch = a.channels();
    size_t npix = (size_t)a.width() * a.height();
    for (size_t i = 0; i < npix; ++i) {
        I32 pdiff = 0;
        for (I32 c = 0; c < ch; ++c) {
            pdiff = std::max(pdiff, std::abs((I32)a._data[i * ch + c] -
                                             (I32)b._data[i * ch + c]));
        }
        mdiff = std::max(mdiff, pdiff);
        if (pdiff > threshold) {
            count++;
        }
    }
    if (maxDiff != nullptr) {
        *maxDiff = mdiff;
    }
    return count;
}

} // namespace nv::vg
