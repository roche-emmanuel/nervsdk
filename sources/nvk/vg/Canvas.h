#ifndef NV_VG_CANVAS_H_
#define NV_VG_CANVAS_H_

#include <nvk/vg/DrawList.h>
#include <nvk/vg/Stroker.h>
#include <nvk/vg/TextLayout.h>

namespace nv::vg {

/**
 * Immediate mode 2D drawing API, close to the HTML5 canvas API.
 *
 * The canvas records the drawing operations into a backend independent
 * DrawList (in device space), which can then be executed by a renderer:
 *
 *   vg::Canvas canvas(1920, 1080);
 *   canvas.begin_frame();
 *   canvas.set_stroke_color(vg::Color::white());
 *   canvas.set_line_width(3.0F);
 *   canvas.stroke(vg::Path().M(10, 10).L(100, 100));
 *   canvas.set_font(font, 22.0F);
 *   canvas.fill_text("HELLO", 50, 50);
 *
 *   vg::SoftwareRenderer().render(canvas.draw_list(), *image);
 *   // or: dx11Renderer.render(canvas.draw_list(), renderTargetView);
 *
 * Layers (begin_layer()/end_layer()) are rendered in a separate buffer and
 * composited with an effect (drop shadows / outlines, opacity).
 */
class Canvas {
  public:
    struct State {
        Transform xform;
        Paint fillPaint{Paint::solid(Color::black())};
        Paint strokePaint{Paint::solid(Color::black())};
        StrokeStyle stroke;
        F32 globalAlpha{1.0F};
        TextStyle text;
        DLClip clip;
        ImageMode imageMode{ImageMode::Normal};
        Color imageTint{Color::white()};
        bool imageSmoothing{true};
    };

    Canvas(I32 width, I32 height, GlyphCachePtr glyphCache = nullptr);

    [[nodiscard]] auto width() const -> I32 { return _width; }
    [[nodiscard]] auto height() const -> I32 { return _height; }

    /** Change the canvas size (takes effect at the next begin_frame()) */
    void resize(I32 width, I32 height);

    /** Start recording a new frame: clears the draw list and resets the
     * state stack. */
    void begin_frame();

    /** Access the recorded draw list */
    [[nodiscard]] auto draw_list() const -> const DrawList& { return _dl; }

    [[nodiscard]] auto glyph_cache() const -> const GlyphCachePtr& {
        return _glyphCache;
    }

    // State stack:
    void save();
    void restore();
    [[nodiscard]] auto state() const -> const State& { return _state; }

    // Transformations:
    void translate(F32 x, F32 y);
    void rotate(F32 angle);
    void rotate_deg(F32 degrees) { rotate(degrees * (F32)nv::PI / 180.0F); }
    void scale(F32 sx, F32 sy);
    void scale(F32 s) { scale(s, s); }
    void transform(const Transform& xf);
    void set_transform(const Transform& xf);
    void reset_transform() { set_transform(Transform()); }
    [[nodiscard]] auto get_transform() const -> const Transform& {
        return _state.xform;
    }

    // Paints & styles:
    void set_fill_color(const Color& c) { _state.fillPaint = Paint::solid(c); }
    void set_stroke_color(const Color& c) {
        _state.strokePaint = Paint::solid(c);
    }
    void set_fill_paint(const Paint& p) { _state.fillPaint = p; }
    void set_stroke_paint(const Paint& p) { _state.strokePaint = p; }
    void set_line_width(F32 w) { _state.stroke.width = w; }
    void set_line_cap(LineCap cap) { _state.stroke.cap = cap; }
    void set_line_join(LineJoin join) { _state.stroke.join = join; }
    void set_miter_limit(F32 limit) { _state.stroke.miterLimit = limit; }
    void set_line_dash(const Vector<F32>& dashes, F32 offset = 0.0F) {
        _state.stroke.dashes = dashes;
        _state.stroke.dashOffset = offset;
    }
    void set_stroke_style(const StrokeStyle& st) { _state.stroke = st; }
    void set_global_alpha(F32 alpha) {
        _state.globalAlpha = std::clamp(alpha, 0.0F, 1.0F);
    }

    /** Flattening tolerance in device pixels (default 0.25) */
    void set_tolerance(F32 tol) { _tolerance = std::max(0.01F, tol); }

    // Path drawing:
    void fill(const Path& path, FillRule rule = FillRule::NonZero);
    void stroke(const Path& path);

    // Shape helpers:
    void fill_rect(F32 x, F32 y, F32 w, F32 h);
    void stroke_rect(F32 x, F32 y, F32 w, F32 h);
    void draw_line(F32 x0, F32 y0, F32 x1, F32 y1);
    void fill_circle(F32 cx, F32 cy, F32 r);
    void stroke_circle(F32 cx, F32 cy, F32 r);

    // Text:
    void set_font(const FontPtr& font, F32 size);
    void set_font_size(F32 size) { _state.text.size = size; }
    void set_letter_spacing(F32 ls) { _state.text.letterSpacing = ls; }
    /** Monospace grid mode: each character occupies 'advance' pixels (0 to
     * disable) */
    void set_cell_advance(F32 advance) { _state.text.cellAdvance = advance; }
    void set_text_align(TextAlign align) { _state.text.align = align; }
    void set_text_baseline(TextBaseline bl) { _state.text.baseline = bl; }
    void set_text_embolden(F32 width) { _state.text.embolden = width; }
    void set_text_style(const TextStyle& st) { _state.text = st; }
    [[nodiscard]] auto text_style() const -> const TextStyle& {
        return _state.text;
    }

    /** Draw a single line of text with the fill paint. Returns the layout
     * of the text (device independent, in user space). */
    auto fill_text(const String& text, F32 x, F32 y) -> TextRun;
    auto fill_text(const Vector<U32>& codepoints, F32 x, F32 y) -> TextRun;

    /** Width of a text with the current text style */
    [[nodiscard]] auto measure_text(const String& text) const -> F32;

    /** Layout a text with the current text style (no drawing) */
    [[nodiscard]] auto layout_text(const String& text, F32 x, F32 y) const
        -> TextRun;

    // Images:
    void set_image_mode(ImageMode mode, const Color& tint = Color::white()) {
        _state.imageMode = mode;
        _state.imageTint = tint;
    }
    void set_image_smoothing(bool enabled) {
        _state.imageSmoothing = enabled;
    }
    /** Draw a full image in the destination rect. */
    void draw_image(const ImagePtr& img, F32 dx, F32 dy, F32 dw, F32 dh);
    void draw_image(const ImagePtr& img, F32 dx, F32 dy);
    /** Draw a part (sx,sy,sw,sh) of an image in the destination rect. */
    void draw_image(const ImagePtr& img, F32 sx, F32 sy, F32 sw, F32 sh,
                    F32 dx, F32 dy, F32 dw, F32 dh);

    // Clipping (intersected with the current clip):
    void clip_rect(F32 x, F32 y, F32 w, F32 h);
    void clip(const Path& path, FillRule rule = FillRule::NonZero,
              bool invert = false);
    void reset_clip();

    // Layers:
    void begin_layer(const LayerEffect& effect = LayerEffect());
    void end_layer();

    /** Number of currently opened layers */
    [[nodiscard]] auto layer_depth() const -> I32 { return _layerDepth; }

  protected:
    I32 _width;
    I32 _height;
    DrawList _dl;
    GlyphCachePtr _glyphCache;
    State _state;
    Vector<State> _stack;
    F32 _tolerance{DEFAULT_TOLERANCE};
    I32 _layerDepth{0};

    /** Add a paint (premultiplied, global alpha applied), reusing the last
     * one if identical. */
    auto add_paint(const Paint& paint, F32 extraAlpha = 1.0F) -> U32;
    auto add_paint(const DLPaint& paint) -> U32;

    /** Current clip index (reusing the last clip if identical) */
    auto current_clip() -> U32;

    /** Check if a device rect is visible given the current clip */
    [[nodiscard]] auto is_visible(const Rect& bounds) const -> bool;

    /** Add edges + a fill command */
    void add_fill(const Polylines& polys, FillRule rule, const Paint& paint);

    /** Add the glyphs of a text run */
    void add_text_run(const TextRun& run);
};

} // namespace nv::vg

#endif
