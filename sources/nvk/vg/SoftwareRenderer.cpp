#include <nvk/vg/SoftwareRenderer.h>

namespace nv::vg {

namespace {

auto canvas_rect(const DrawList& dl) -> IRect {
    return {0, 0, dl.width, dl.height};
}

/** Bilinear (or nearest) sampling of a premultiplied RGBA8 image, texels
 * outside of the image are transparent. */
auto sample_image(const Image& img, F32 u, F32 v, bool smooth) -> Vec4f {
    auto texel = [&](I32 x, I32 y) -> Vec4f {
        if (x < 0 || y < 0 || x >= img.width() || y >= img.height()) {
            return {0.0F, 0.0F, 0.0F, 0.0F};
        }
        const U8* p = img.pixel(x, y);
        return {F32(p[0]) / 255.0F, F32(p[1]) / 255.0F, F32(p[2]) / 255.0F,
                F32(p[3]) / 255.0F};
    };

    if (!smooth) {
        return texel((I32)std::floor(u), (I32)std::floor(v));
    }

    F32 fx = u - 0.5F;
    F32 fy = v - 0.5F;
    I32 x0 = (I32)std::floor(fx);
    I32 y0 = (I32)std::floor(fy);
    F32 tx = fx - F32(x0);
    F32 ty = fy - F32(y0);
    Vec4f a = texel(x0, y0);
    Vec4f b = texel(x0 + 1, y0);
    Vec4f c = texel(x0, y0 + 1);
    Vec4f d = texel(x0 + 1, y0 + 1);
    Vec4f top = a * (1.0F - tx) + b * tx;
    Vec4f bot = c * (1.0F - tx) + d * tx;
    return top * (1.0F - ty) + bot * ty;
}

} // namespace

auto SoftwareRenderer::gaussian_kernel(F32 sigma) -> Vector<F32> {
    if (sigma <= 0.0F) {
        return {1.0F};
    }
    I32 r = std::max(1, (I32)std::ceil(sigma * 3.0F));
    Vector<F32> k((size_t)(2 * r + 1));
    F32 sum = 0.0F;
    for (I32 i = -r; i <= r; ++i) {
        F32 v = std::exp(-F32(i * i) / (2.0F * sigma * sigma));
        k[(size_t)(i + r)] = v;
        sum += v;
    }
    for (auto& v : k) {
        v /= sum;
    }
    return k;
}

void SoftwareRenderer::gaussian_blur(Vector<F32>& values, I32 w, I32 h,
                                     F32 sigma) {
    if (sigma <= 0.0F || w <= 0 || h <= 0) {
        return;
    }
    Vector<F32> k = gaussian_kernel(sigma);
    I32 r = (I32)(k.size() / 2);
    Vector<F32> tmp((size_t)w * h, 0.0F);

    // Horizontal pass
    for (I32 y = 0; y < h; ++y) {
        const F32* src = values.data() + (size_t)y * w;
        F32* dst = tmp.data() + (size_t)y * w;
        for (I32 x = 0; x < w; ++x) {
            F32 sum = 0.0F;
            for (I32 i = -r; i <= r; ++i) {
                I32 xx = x + i;
                if (xx >= 0 && xx < w) {
                    sum += src[xx] * k[(size_t)(i + r)];
                }
            }
            dst[x] = sum;
        }
    }

    // Vertical pass
    for (I32 y = 0; y < h; ++y) {
        for (I32 x = 0; x < w; ++x) {
            F32 sum = 0.0F;
            for (I32 i = -r; i <= r; ++i) {
                I32 yy = y + i;
                if (yy >= 0 && yy < h) {
                    sum += tmp[(size_t)yy * w + x] * k[(size_t)(i + r)];
                }
            }
            values[(size_t)y * w + x] = sum;
        }
    }
}

auto SoftwareRenderer::get_clip_mask(const DrawList& dl, I32 idx)
    -> const CoverageMask& {
    auto it = _clipMasks.find(idx);
    if (it != _clipMasks.end()) {
        return it->second;
    }
    const auto& cm = dl.clipMasks[idx];
    CoverageMask mask;
    Rasterizer::rasterize(dl.edges.data() + cm.edgeOffset, cm.edgeCount,
                          cm.rule, canvas_rect(dl), mask);
    auto res = _clipMasks.emplace(idx, std::move(mask));
    return res.first->second;
}

auto SoftwareRenderer::clip_factor(const DrawList& dl, const DLClip& clip,
                                   I32 x, I32 y) -> F32 {
    F32 f = 1.0F;
    for (I32 idx : {clip.mask0, clip.mask1}) {
        if (idx < 0) {
            continue;
        }
        const auto& mask = get_clip_mask(dl, idx);
        F32 c = mask.at(x, y);
        if (dl.clipMasks[idx].invert) {
            c = 1.0F - c;
        }
        f *= c;
    }
    return f;
}

void SoftwareRenderer::draw_fill(const DrawList& dl, const DLCommand& cmd,
                                 Buffer& buf) {
    const DLFill& f = dl.fills[cmd.index];
    const DLClip& clip = dl.clips[cmd.clip];
    const DLPaint& paint = dl.paints[cmd.paint];

    IRect sc = clip.scissor.intersected(canvas_rect(dl));
    CoverageMask mask;
    Rasterizer::rasterize(dl.edges.data() + f.edgeOffset, f.edgeCount, f.rule,
                          sc, mask);
    const IRect& r = mask.rect;
    for (I32 y = r.y; y < r.bottom(); ++y) {
        for (I32 x = r.x; x < r.right(); ++x) {
            F32 cov = mask.values[(size_t)(y - r.y) * r.width + (x - r.x)];
            if (cov <= 0.0F) {
                continue;
            }
            cov *= clip_factor(dl, clip, x, y);
            if (cov <= 0.0F) {
                continue;
            }
            Vec4f col = paint.eval((F32)x + 0.5F, (F32)y + 0.5F) * cov;
            buf.blend(x, y, col);
        }
    }
    _stats.fills++;
}

void SoftwareRenderer::draw_rect(const DrawList& dl, const DLCommand& cmd,
                                 Buffer& buf) {
    const Rect& rr = dl.rects[cmd.index].rect;
    const DLClip& clip = dl.clips[cmd.clip];
    const DLPaint& paint = dl.paints[cmd.paint];

    IRect r = rr.to_irect().intersected(clip.scissor).intersected(
        canvas_rect(dl));
    for (I32 y = r.y; y < r.bottom(); ++y) {
        F32 cy = std::min(F32(y + 1), rr.y1) - std::max(F32(y), rr.y0);
        if (cy <= 0.0F) {
            continue;
        }
        for (I32 x = r.x; x < r.right(); ++x) {
            F32 cx = std::min(F32(x + 1), rr.x1) - std::max(F32(x), rr.x0);
            if (cx <= 0.0F) {
                continue;
            }
            F32 cov = std::min(1.0F, cx) * std::min(1.0F, cy) *
                      clip_factor(dl, clip, x, y);
            if (cov <= 0.0F) {
                continue;
            }
            buf.blend(x, y, paint.eval((F32)x + 0.5F, (F32)y + 0.5F) * cov);
        }
    }
    _stats.rects++;
}

void SoftwareRenderer::draw_glyphs(const DrawList& dl, const DLCommand& cmd,
                                   Buffer& buf) {
    const DLClip& clip = dl.clips[cmd.clip];
    const DLPaint& paint = dl.paints[cmd.paint];
    NVCHK(dl.glyphCache != nullptr, "Draw list without glyph cache.");
    IRect sc = clip.scissor.intersected(canvas_rect(dl));

    for (U32 i = 0; i < cmd.count; ++i) {
        const DLGlyph& g = dl.glyphs[cmd.index + i];
        const Image& page = *dl.glyphCache->page(g.page);
        IRect dr = IRect{g.x, g.y, g.atlas.width, g.atlas.height}.intersected(
            sc);
        for (I32 y = dr.y; y < dr.bottom(); ++y) {
            for (I32 x = dr.x; x < dr.right(); ++x) {
                U8 v = *page.pixel(g.atlas.x + (x - g.x),
                                   g.atlas.y + (y - g.y));
                if (v == 0) {
                    continue;
                }
                F32 cov = F32(v) / 255.0F * clip_factor(dl, clip, x, y);
                if (cov <= 0.0F) {
                    continue;
                }
                buf.blend(x, y,
                          paint.eval((F32)x + 0.5F, (F32)y + 0.5F) * cov);
            }
        }
        _stats.glyphs++;
    }
}

void SoftwareRenderer::draw_image(const DrawList& dl, const DLCommand& cmd,
                                  Buffer& buf) {
    const DLImage& di = dl.images[cmd.index];
    const DLClip& clip = dl.clips[cmd.clip];
    const DLPaint& paint = dl.paints[cmd.paint];
    const Image& img = *di.image;

    Rect b = dl.command_bounds(cmd);
    // Margin for the bilinear filtering at the image borders:
    b.x0 -= 1.0F;
    b.y0 -= 1.0F;
    b.x1 += 1.0F;
    b.y1 += 1.0F;
    IRect r = b.to_irect().intersected(clip.scissor).intersected(
        canvas_rect(dl));

    // Inverse of the 2x2 matrix [axisX axisY]:
    F32 a = di.axisX.x();
    F32 c = di.axisY.x();
    F32 bb = di.axisX.y();
    F32 d = di.axisY.y();
    F32 det = a * d - bb * c;
    if (std::abs(det) < 1e-12F) {
        return;
    }
    F32 ia = d / det;
    F32 ib = -bb / det;
    F32 ic = -c / det;
    F32 id = a / det;

    F32 sw = di.src.width();
    F32 sh = di.src.height();
    Vec4f tint = paint.color0;

    for (I32 y = r.y; y < r.bottom(); ++y) {
        for (I32 x = r.x; x < r.right(); ++x) {
            F32 px = (F32)x + 0.5F - di.origin.x();
            F32 py = (F32)y + 0.5F - di.origin.y();
            F32 s = ia * px + ic * py;
            F32 t = ib * px + id * py;
            F32 u = di.src.x0 + s * sw;
            F32 v = di.src.y0 + t * sh;
            // Outside of the source rect (with half a texel margin for the
            // filtering):
            if (u < di.src.x0 - 1.0F || v < di.src.y0 - 1.0F ||
                u > di.src.x1 + 1.0F || v > di.src.y1 + 1.0F) {
                continue;
            }
            Vec4f texel = sample_image(img, u, v, di.smooth);
            Vec4f col;
            switch (di.mode) {
            case ImageMode::AlphaMask:
                col = tint * texel.w();
                break;
            case ImageMode::LuminanceMask: {
                F32 lum = 0.299F * texel.x() + 0.587F * texel.y() +
                          0.114F * texel.z();
                col = tint * lum;
                break;
            }
            case ImageMode::Normal:
            default:
                col = Vec4f(texel.x() * tint.x(), texel.y() * tint.y(),
                            texel.z() * tint.z(), texel.w() * tint.w());
                break;
            }
            F32 cf = clip_factor(dl, clip, x, y);
            if (cf <= 0.0F || col.w() <= 0.0F) {
                continue;
            }
            buf.blend(x, y, col * cf);
        }
    }
    _stats.images++;
}

void SoftwareRenderer::composite_layer(const DrawList& dl,
                                       const DLLayer& layer,
                                       const DLClip& clip, const Buffer& src,
                                       Buffer& dst) {
    const LayerEffect& fx = layer.effect;
    I32 w = src.w;
    I32 h = src.h;

    Vector<F32> blurred;
    if (!fx.shadows.empty()) {
        blurred.resize((size_t)w * h);
        for (size_t i = 0; i < blurred.size(); ++i) {
            blurred[i] = src.px[i * 4 + 3];
        }
        gaussian_blur(blurred, w, h, fx.shadows[0].sigma);
    }

    auto sampleBlur = [&](F32 x, F32 y) -> F32 {
        // bilinear sampling of the blurred alpha at pixel center coords:
        F32 fx = x - 0.5F;
        F32 fy = y - 0.5F;
        I32 x0 = (I32)std::floor(fx);
        I32 y0 = (I32)std::floor(fy);
        F32 tx = fx - F32(x0);
        F32 ty = fy - F32(y0);
        auto at = [&](I32 xx, I32 yy) -> F32 {
            if (xx < 0 || yy < 0 || xx >= w || yy >= h) {
                return 0.0F;
            }
            return blurred[(size_t)yy * w + xx];
        };
        F32 top = at(x0, y0) * (1.0F - tx) + at(x0 + 1, y0) * tx;
        F32 bot = at(x0, y0 + 1) * (1.0F - tx) + at(x0 + 1, y0 + 1) * tx;
        return top * (1.0F - ty) + bot * ty;
    };

    IRect r = clip.scissor.intersected(canvas_rect(dl));
    for (I32 y = r.y; y < r.bottom(); ++y) {
        for (I32 x = r.x; x < r.right(); ++x) {
            const F32* s = &src.px[((size_t)y * w + x) * 4];
            Vec4f content(s[0], s[1], s[2], s[3]);

            Vec4f result = content;
            if (!fx.shadows.empty()) {
                Vec4f shadow(0.0F, 0.0F, 0.0F, 0.0F);
                for (I32 i = (I32)fx.shadows.size() - 1; i >= 0; --i) {
                    const auto& sh = fx.shadows[(size_t)i];
                    F32 a = sampleBlur((F32)x + 0.5F - sh.offset.x(),
                                       (F32)y + 0.5F - sh.offset.y());
                    Vec4f sc = sh.color.premultiplied() * a;
                    shadow = sc + shadow * (1.0F - sc.w());
                }
                result = content + shadow * (1.0F - content.w());
            }

            result = result * fx.opacity;
            if (result.w() <= 0.0F) {
                continue;
            }
            F32 cf = clip_factor(dl, clip, x, y);
            if (cf <= 0.0F) {
                continue;
            }
            dst.blend(x, y, result * cf);
        }
    }
    _stats.layers++;
}

void SoftwareRenderer::render(const DrawList& dl, Image& target, bool clear,
                              const Color& clearColor) {
    NVCHK(target.format() == PixelFormat::RGBA8,
          "SoftwareRenderer: RGBA8 target expected.");
    NVCHK(target.width() == dl.width && target.height() == dl.height,
          "SoftwareRenderer: target size mismatch ({}x{} != {}x{})",
          target.width(), target.height(), dl.width, dl.height);

    _stats = Stats();
    _clipMasks.clear();
    _buffers.clear();

    I32 w = dl.width;
    I32 h = dl.height;

    _buffers.emplace_back();
    Buffer& root = _buffers.back();
    root.init(w, h);
    if (clear) {
        Vec4f cc = clearColor.premultiplied();
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            root.px[i * 4 + 0] = cc.x();
            root.px[i * 4 + 1] = cc.y();
            root.px[i * 4 + 2] = cc.z();
            root.px[i * 4 + 3] = cc.w();
        }
    } else {
        for (size_t i = 0; i < (size_t)w * h * 4; ++i) {
            root.px[i] = F32(target.data()[i]) / 255.0F;
        }
    }

    Vector<U32> layerStack;
    for (const auto& cmd : dl.commands) {
        Buffer& buf = _buffers.back();
        switch (cmd.type) {
        case DLCmdType::Fill:
            draw_fill(dl, cmd, buf);
            break;
        case DLCmdType::Rect:
            draw_rect(dl, cmd, buf);
            break;
        case DLCmdType::Glyphs:
            draw_glyphs(dl, cmd, buf);
            break;
        case DLCmdType::Image:
            draw_image(dl, cmd, buf);
            break;
        case DLCmdType::BeginLayer: {
            layerStack.push_back(cmd.index);
            _buffers.emplace_back();
            _buffers.back().init(w, h);
            break;
        }
        case DLCmdType::EndLayer: {
            if (layerStack.empty() || _buffers.size() < 2) {
                logWARN("SoftwareRenderer: unbalanced EndLayer command.");
                break;
            }
            U32 layerIdx = layerStack.back();
            layerStack.pop_back();
            Buffer src = std::move(_buffers.back());
            _buffers.pop_back();
            composite_layer(dl, dl.layers[layerIdx], dl.clips[cmd.clip], src,
                            _buffers.back());
            break;
        }
        }
    }

    // Close any layer left open:
    while (!layerStack.empty() && _buffers.size() > 1) {
        U32 layerIdx = layerStack.back();
        layerStack.pop_back();
        Buffer src = std::move(_buffers.back());
        _buffers.pop_back();
        DLClip full;
        full.scissor = {0, 0, w, h};
        composite_layer(dl, dl.layers[layerIdx], full, src, _buffers.back());
    }

    U8* out = target.data();
    const Buffer& res = _buffers.front();
    for (size_t i = 0; i < (size_t)w * h * 4; ++i) {
        out[i] = (U8)std::lround(std::clamp(res.px[i], 0.0F, 1.0F) * 255.0F);
    }
    target.mark_dirty();
    _buffers.clear();
}

auto SoftwareRenderer::render(const DrawList& dl, const Color& clearColor)
    -> ImagePtr {
    auto img = Image::create(dl.width, dl.height, PixelFormat::RGBA8);
    render(dl, *img, true, clearColor);
    return img;
}

} // namespace nv::vg
