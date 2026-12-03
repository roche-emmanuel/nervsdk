#include <nvk/vg/Canvas.h>
#include <nvk/vg/Rasterizer.h>

namespace nv::vg {

// ----------------------------------------------------------------------------
// DrawList helpers
// ----------------------------------------------------------------------------

auto LayerEffect::drop_shadow(F32 dx, F32 dy, F32 sigma, const Color& col)
    -> LayerEffect {
    LayerEffect fx;
    fx.shadows.push_back({{dx, dy}, sigma, col});
    return fx;
}

auto LayerEffect::text_outline(F32 dist, F32 sigma, const Color& col)
    -> LayerEffect {
    LayerEffect fx;
    fx.shadows.push_back({{-dist, -dist}, sigma, col});
    fx.shadows.push_back({{-dist, dist}, sigma, col});
    fx.shadows.push_back({{dist, -dist}, sigma, col});
    fx.shadows.push_back({{dist, dist}, sigma, col});
    return fx;
}

auto DLPaint::eval(F32 x, F32 y) const -> Vec4f {
    switch (type) {
    case PaintType::LinearGradient: {
        Vec2f d = p1 - p0;
        F32 len2 = d.length2();
        F32 t = len2 > 0.0F ? ((x - p0.x()) * d.x() + (y - p0.y()) * d.y()) /
                                  len2
                            : 0.0F;
        t = std::clamp(t, 0.0F, 1.0F);
        return color0 * (1.0F - t) + color1 * t;
    }
    case PaintType::RadialGradient: {
        F32 dist = std::sqrt((x - p0.x()) * (x - p0.x()) +
                             (y - p0.y()) * (y - p0.y()));
        F32 den = r1 - r0;
        F32 t = std::abs(den) > 1e-6F ? (dist - r0) / den : 0.0F;
        t = std::clamp(t, 0.0F, 1.0F);
        return color0 * (1.0F - t) + color1 * t;
    }
    case PaintType::Solid:
    default:
        return color0;
    }
}

void DrawList::clear() {
    edges.clear();
    fills.clear();
    rects.clear();
    glyphs.clear();
    images.clear();
    paints.clear();
    clips.clear();
    clipMasks.clear();
    layers.clear();
    commands.clear();
}

auto DrawList::command_bounds(const DLCommand& cmd) const -> Rect {
    switch (cmd.type) {
    case DLCmdType::Fill:
        return fills[cmd.index].bounds;
    case DLCmdType::Rect:
        return rects[cmd.index].rect;
    case DLCmdType::Glyphs: {
        Rect r = Rect::invalid();
        for (U32 i = 0; i < cmd.count; ++i) {
            const auto& g = glyphs[cmd.index + i];
            r.extend((F32)g.x, (F32)g.y);
            r.extend(F32(g.x + g.atlas.width), F32(g.y + g.atlas.height));
        }
        return r;
    }
    case DLCmdType::Image: {
        const auto& img = images[cmd.index];
        Rect r = Rect::invalid();
        Vec2f o = img.origin;
        Vec2f a = o + img.axisX;
        Vec2f b = o + img.axisY;
        Vec2f c = o + img.axisX + img.axisY;
        r.extend(o.x(), o.y());
        r.extend(a.x(), a.y());
        r.extend(b.x(), b.y());
        r.extend(c.x(), c.y());
        return r;
    }
    default:
        return Rect::from_xywh(0, 0, (F32)width, (F32)height);
    }
}

// ----------------------------------------------------------------------------
// Canvas
// ----------------------------------------------------------------------------

Canvas::Canvas(I32 width, I32 height, GlyphCachePtr glyphCache)
    : _width(width), _height(height), _glyphCache(std::move(glyphCache)) {
    if (_glyphCache == nullptr) {
        _glyphCache = GlyphCache::create();
    }
    begin_frame();
}

void Canvas::resize(I32 width, I32 height) {
    _width = width;
    _height = height;
}

void Canvas::begin_frame() {
    _dl.clear();
    _dl.width = _width;
    _dl.height = _height;
    _dl.glyphCache = _glyphCache;
    _stack.clear();
    _state = State();
    _state.clip.scissor = {0, 0, _width, _height};
    _layerDepth = 0;
    if (_glyphCache != nullptr) {
        _glyphCache->begin_frame();
    }
}

void Canvas::save() { _stack.push_back(_state); }

void Canvas::restore() {
    if (_stack.empty()) {
        logWARN("Canvas::restore(): state stack is empty.");
        return;
    }
    _state = _stack.back();
    _stack.pop_back();
}

void Canvas::translate(F32 x, F32 y) { _state.xform.translate(x, y); }
void Canvas::rotate(F32 angle) { _state.xform.rotate(angle); }
void Canvas::scale(F32 sx, F32 sy) { _state.xform.scale(sx, sy); }
void Canvas::transform(const Transform& xf) { _state.xform *= xf; }
void Canvas::set_transform(const Transform& xf) { _state.xform = xf; }

auto Canvas::add_paint(const DLPaint& dp) -> U32 {
    if (!_dl.paints.empty() && _dl.paints.back() == dp) {
        return (U32)_dl.paints.size() - 1;
    }
    _dl.paints.push_back(dp);
    return (U32)_dl.paints.size() - 1;
}

auto Canvas::add_paint(const Paint& paint, F32 extraAlpha) -> U32 {
    const Transform& xf = _state.xform;
    F32 a = _state.globalAlpha * extraAlpha;

    DLPaint dp;
    dp.type = paint.type;
    dp.color0 = paint.color.faded(a).premultiplied();
    dp.color1 = paint.color2.faded(a).premultiplied();
    switch (paint.type) {
    case PaintType::LinearGradient:
        dp.p0 = xf.apply(paint.p0);
        dp.p1 = xf.apply(paint.p1);
        break;
    case PaintType::RadialGradient: {
        dp.p0 = xf.apply(paint.p0);
        F32 s = xf.mean_scale();
        dp.r0 = paint.r0 * s;
        dp.r1 = paint.r1 * s;
        break;
    }
    case PaintType::Solid:
    default:
        dp.color1 = dp.color0;
        break;
    }
    return add_paint(dp);
}

auto Canvas::current_clip() -> U32 {
    if (!_dl.clips.empty() && _dl.clips.back() == _state.clip) {
        return (U32)_dl.clips.size() - 1;
    }
    _dl.clips.push_back(_state.clip);
    return (U32)_dl.clips.size() - 1;
}

auto Canvas::is_visible(const Rect& bounds) const -> bool {
    if (!bounds.valid()) {
        return false;
    }
    const IRect& sc = _state.clip.scissor;
    if (sc.empty()) {
        return false;
    }
    Rect s{(F32)sc.x, (F32)sc.y, (F32)sc.right(), (F32)sc.bottom()};
    return bounds.x1 > s.x0 && bounds.x0 < s.x1 && bounds.y1 > s.y0 &&
           bounds.y0 < s.y1;
}

void Canvas::add_fill(const Polylines& polys, FillRule rule,
                      const Paint& paint) {
    size_t edgeStart = _dl.edges.size();
    Rasterizer::add_polygons(polys, _dl.edges);
    size_t count = _dl.edges.size() - edgeStart;
    if (count == 0) {
        return;
    }

    Rect bounds = Rect::invalid();
    for (size_t i = edgeStart; i < _dl.edges.size(); ++i) {
        const auto& e = _dl.edges[i];
        bounds.extend(e.x0, e.y0);
        bounds.extend(e.x1, e.y1);
    }

    if (!is_visible(bounds)) {
        _dl.edges.resize(edgeStart);
        return;
    }

    DLFill fill{(U32)edgeStart, (U32)count, rule, bounds};
    _dl.fills.push_back(fill);

    DLCommand cmd;
    cmd.type = DLCmdType::Fill;
    cmd.index = (U32)_dl.fills.size() - 1;
    cmd.paint = add_paint(paint);
    cmd.clip = current_clip();
    _dl.commands.push_back(cmd);
}

void Canvas::fill(const Path& path, FillRule rule) {
    if (path.empty()) {
        return;
    }
    Polylines polys;
    path.flatten(polys, _tolerance, _state.xform);
    add_fill(polys, rule, _state.fillPaint);
}

void Canvas::stroke(const Path& path) {
    if (path.empty() || _state.stroke.width <= 0.0F) {
        return;
    }
    Polylines polys;
    Stroker::stroke_path(path, _state.stroke, _state.xform, _tolerance, polys);
    add_fill(polys, FillRule::NonZero, _state.strokePaint);
}

void Canvas::fill_rect(F32 x, F32 y, F32 w, F32 h) {
    if (w == 0.0F || h == 0.0F) {
        return;
    }
    if (!_state.xform.is_axis_aligned()) {
        fill(Path::rect(x, y, w, h));
        return;
    }
    if (w < 0.0F) {
        x += w;
        w = -w;
    }
    if (h < 0.0F) {
        y += h;
        h = -h;
    }
    Rect r = _state.xform.apply_bounds(Rect::from_xywh(x, y, w, h));
    if (!is_visible(r)) {
        return;
    }
    _dl.rects.push_back({r});
    DLCommand cmd;
    cmd.type = DLCmdType::Rect;
    cmd.index = (U32)_dl.rects.size() - 1;
    cmd.paint = add_paint(_state.fillPaint);
    cmd.clip = current_clip();
    _dl.commands.push_back(cmd);
}

void Canvas::stroke_rect(F32 x, F32 y, F32 w, F32 h) {
    stroke(Path::rect(x, y, w, h));
}

void Canvas::draw_line(F32 x0, F32 y0, F32 x1, F32 y1) {
    stroke(Path::line(x0, y0, x1, y1));
}

void Canvas::fill_circle(F32 cx, F32 cy, F32 r) {
    fill(Path::circle(cx, cy, r));
}

void Canvas::stroke_circle(F32 cx, F32 cy, F32 r) {
    stroke(Path::circle(cx, cy, r));
}

// ----------------------------------------------------------------------------
// Text
// ----------------------------------------------------------------------------

void Canvas::set_font(const FontPtr& font, F32 size) {
    _state.text.font = font;
    _state.text.size = size;
}

auto Canvas::measure_text(const String& text) const -> F32 {
    return TextLayout::measure(text, _state.text);
}

auto Canvas::layout_text(const String& text, F32 x, F32 y) const -> TextRun {
    return TextLayout::layout(text, _state.text, x, y);
}

auto Canvas::fill_text(const String& text, F32 x, F32 y) -> TextRun {
    return fill_text(utf8_decode(text), x, y);
}

auto Canvas::fill_text(const Vector<U32>& codepoints, F32 x, F32 y)
    -> TextRun {
    if (_state.text.font == nullptr) {
        logWARN("Canvas::fill_text(): no font selected.");
        return {};
    }
    TextRun run = TextLayout::layout(codepoints, _state.text, x, y);
    add_text_run(run);
    return run;
}

void Canvas::add_text_run(const TextRun& run) {
    if (run.glyphs.empty()) {
        return;
    }

    const TextStyle& ts = _state.text;
    const Font& font = *ts.font;
    const Transform& xf = _state.xform;

    // Quick visibility check on the logical bounds:
    Rect lb = run.bounds;
    lb.x0 -= ts.size;
    lb.x1 += ts.size;
    lb.y0 -= ts.size * 0.5F;
    lb.y1 += ts.size * 0.5F;
    if (!is_visible(xf.apply_bounds(lb))) {
        return;
    }

    Path fallback;
    bool hasFallback = false;

    if (xf.is_translation() && _glyphCache != nullptr) {
        // Pixel aligned bitmap glyphs:
        size_t first = _dl.glyphs.size();
        constexpr I32 steps = GlyphCache::SUBPIXEL_STEPS;
        for (const auto& g : run.glyphs) {
            Vec2f dp = xf.apply(g.x, g.y);
            F32 fx = std::floor(dp.x());
            I32 q = (I32)std::floor((dp.x() - fx) * F32(steps) + 0.5F);
            if (q >= steps) {
                fx += 1.0F;
                q = 0;
            }
            F32 by = std::floor(dp.y() + 0.5F);

            const CachedGlyph* cg = _glyphCache->get_glyph(
                font, g.glyph, ts.size, F32(q) / F32(steps), ts.embolden);
            if (cg == nullptr) {
                // Atlas full: render this glyph as a path
                hasFallback |= font.glyph_path(g.glyph, ts.size, g.x, g.y,
                                               fallback);
                continue;
            }
            if (cg->page < 0) {
                continue; // empty glyph (space)
            }
            DLGlyph dg;
            dg.x = (I32)fx + cg->left;
            dg.y = (I32)by + cg->top;
            dg.atlas = cg->atlas;
            dg.page = cg->page;
            _dl.glyphs.push_back(dg);
        }

        size_t count = _dl.glyphs.size() - first;
        if (count > 0) {
            DLCommand cmd;
            cmd.type = DLCmdType::Glyphs;
            cmd.index = (U32)first;
            cmd.count = (U32)count;
            cmd.paint = add_paint(_state.fillPaint);
            cmd.clip = current_clip();
            _dl.commands.push_back(cmd);
        }
    } else {
        // Transformed text: render the glyphs as vector paths
        for (const auto& g : run.glyphs) {
            hasFallback |=
                font.glyph_path(g.glyph, ts.size, g.x, g.y, fallback);
        }
    }

    if (hasFallback) {
        // Glyph outlines are flattened with the same tolerance as the one
        // used for the bitmap glyphs:
        F32 tol = std::min(_tolerance, 0.05F);
        Polylines polys;
        fallback.flatten(polys, tol, xf);
        if (ts.embolden > 0.0F) {
            Stroker::normalize_fill_orientation(polys);
            StrokeStyle st;
            st.width = ts.embolden;
            st.join = LineJoin::Round;
            Path closedOutline = fallback;
            Polylines outline;
            Stroker::stroke_path(closedOutline, st, xf, tol, outline);
            polys.insert(polys.end(), outline.begin(), outline.end());
        }
        add_fill(polys, FillRule::NonZero, _state.fillPaint);
    }
}

// ----------------------------------------------------------------------------
// Images
// ----------------------------------------------------------------------------

void Canvas::draw_image(const ImagePtr& img, F32 dx, F32 dy) {
    if (img == nullptr) {
        return;
    }
    draw_image(img, 0, 0, (F32)img->width(), (F32)img->height(), dx, dy,
               (F32)img->width(), (F32)img->height());
}

void Canvas::draw_image(const ImagePtr& img, F32 dx, F32 dy, F32 dw, F32 dh) {
    if (img == nullptr) {
        return;
    }
    draw_image(img, 0, 0, (F32)img->width(), (F32)img->height(), dx, dy, dw,
               dh);
}

void Canvas::draw_image(const ImagePtr& img, F32 sx, F32 sy, F32 sw, F32 sh,
                        F32 dx, F32 dy, F32 dw, F32 dh) {
    if (img == nullptr || img->format() != PixelFormat::RGBA8) {
        logWARN("Canvas::draw_image(): invalid image (RGBA8 expected).");
        return;
    }
    if (sw == 0.0F || sh == 0.0F || dw == 0.0F || dh == 0.0F) {
        return;
    }

    const Transform& xf = _state.xform;
    DLImage di;
    di.image = img;
    di.origin = xf.apply(dx, dy);
    di.axisX = xf.apply_vector({dw, 0.0F});
    di.axisY = xf.apply_vector({0.0F, dh});
    di.src = {sx, sy, sx + sw, sy + sh};
    di.mode = _state.imageMode;
    di.smooth = _state.imageSmoothing;

    _dl.images.push_back(di);
    DLCommand cmd;
    cmd.type = DLCmdType::Image;
    cmd.index = (U32)_dl.images.size() - 1;

    Rect b = _dl.command_bounds(cmd);
    if (!is_visible(b)) {
        _dl.images.pop_back();
        return;
    }

    cmd.paint = add_paint(Paint::solid(_state.imageTint));
    cmd.clip = current_clip();
    _dl.commands.push_back(cmd);
}

// ----------------------------------------------------------------------------
// Clipping
// ----------------------------------------------------------------------------

void Canvas::clip_rect(F32 x, F32 y, F32 w, F32 h) {
    if (_state.xform.is_axis_aligned()) {
        Rect r = _state.xform.apply_bounds(Rect::from_xywh(
            std::min(x, x + w), std::min(y, y + h), std::abs(w), std::abs(h)));
        auto aligned = [](F32 v) {
            return std::abs(v - std::round(v)) < 1e-3F;
        };
        if (aligned(r.x0) && aligned(r.y0) && aligned(r.x1) &&
            aligned(r.y1)) {
            IRect ir{(I32)std::lround(r.x0), (I32)std::lround(r.y0),
                     (I32)std::lround(r.x1 - r.x0),
                     (I32)std::lround(r.y1 - r.y0)};
            _state.clip.scissor = _state.clip.scissor.intersected(ir);
            return;
        }
    }
    clip(Path::rect(x, y, w, h));
}

void Canvas::clip(const Path& path, FillRule rule, bool invert) {
    Polylines polys;
    path.flatten(polys, _tolerance, _state.xform);

    size_t edgeStart = _dl.edges.size();
    Rasterizer::add_polygons(polys, _dl.edges);
    size_t count = _dl.edges.size() - edgeStart;

    Rect bounds = Rect::invalid();
    for (size_t i = edgeStart; i < _dl.edges.size(); ++i) {
        const auto& e = _dl.edges[i];
        bounds.extend(e.x0, e.y0);
        bounds.extend(e.x1, e.y1);
    }

    if (count == 0 || !bounds.valid()) {
        if (!invert) {
            // Empty clip path: nothing can be drawn anymore.
            _state.clip.scissor = {0, 0, 0, 0};
        }
        return;
    }

    DLClipMask mask{(U32)edgeStart, (U32)count, rule, invert, bounds};
    _dl.clipMasks.push_back(mask);
    I32 idx = (I32)_dl.clipMasks.size() - 1;

    if (!invert) {
        // Nothing is visible outside of the path bounds:
        _state.clip.scissor = _state.clip.scissor.intersected(bounds.to_irect());
    }

    if (_state.clip.mask0 < 0) {
        _state.clip.mask0 = idx;
    } else if (_state.clip.mask1 < 0) {
        _state.clip.mask1 = idx;
    } else {
        static bool warned = false;
        if (!warned) {
            logWARN("Canvas::clip(): only 2 nested clip paths are supported, "
                    "replacing the last one.");
            warned = true;
        }
        _state.clip.mask1 = idx;
    }
}

void Canvas::reset_clip() {
    _state.clip = DLClip();
    _state.clip.scissor = {0, 0, _width, _height};
}

// ----------------------------------------------------------------------------
// Layers
// ----------------------------------------------------------------------------

void Canvas::begin_layer(const LayerEffect& effect) {
    save();
    _dl.layers.push_back({effect});
    DLCommand cmd;
    cmd.type = DLCmdType::BeginLayer;
    cmd.index = (U32)_dl.layers.size() - 1;
    cmd.clip = current_clip();
    _dl.commands.push_back(cmd);
    _layerDepth++;
}

void Canvas::end_layer() {
    if (_layerDepth <= 0) {
        logWARN("Canvas::end_layer(): no layer to close.");
        return;
    }
    _layerDepth--;
    // The layer is composited with the state (clip) active when it was
    // opened:
    restore();
    DLCommand cmd;
    cmd.type = DLCmdType::EndLayer;
    cmd.clip = current_clip();
    _dl.commands.push_back(cmd);
}

} // namespace nv::vg
