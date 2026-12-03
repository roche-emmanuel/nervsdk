#ifdef _WIN32

#include <nvk/dx/DX11VGRenderer.h>
#include <nvk/dx/DX11VGShaders.h>
#include <nvk/vg/GlyphCache.h>
#include <nvk/vg/SoftwareRenderer.h>

namespace nv {

using namespace nv::vg;

namespace {

constexpr F32 TYPE_COVERAGE = 0.0F;
constexpr F32 TYPE_RECT = 1.0F;
constexpr F32 TYPE_GLYPH = 2.0F;
constexpr F32 TYPE_IMAGE = 3.0F;

constexpr I32 MAX_KERNEL = 33;
constexpr I32 MAX_SHADOWS = 4;

/** Segment instance for the coverage pass (atlas coordinates) */
struct SegmentGPU {
    F32 x0, y0, x1, y1;
    F32 yRef, weight;
};
static_assert(sizeof(SegmentGPU) == 24, "Invalid SegmentGPU size");

/** Instance of the cover pass. Must match the VSIn struct of
 * COVER_SHADER. */
struct CoverInstanceGPU {
    F32 quad[4];
    F32 quad2[4];
    F32 tex[4];
    F32 params[4];
    F32 color0[4];
    F32 color1[4];
    F32 paint[4];
    F32 scissor[4];
    F32 clip0Rect[4];
    F32 clip0Info[4];
    F32 clip1Rect[4];
    F32 clip1Info[4];
};
static_assert(sizeof(CoverInstanceGPU) == 192, "Invalid instance size");

struct CoverageCB {
    F32 atlasSize[2];
    F32 pad[2];
};

struct CoverCB {
    F32 targetSize[2];
    F32 glyphPageSize[2];
};

struct EffectCB {
    F32 targetSize[2];
    F32 blurDir[2];
    F32 kernelInfo[4];
    F32 weights[MAX_KERNEL][4];
    F32 scissor[4];
    F32 shadowOffsets[MAX_SHADOWS][4];
    F32 shadowColors[MAX_SHADOWS][4];
    F32 layerInfo[4];
    F32 clip0Rect[4];
    F32 clip0Info[4];
    F32 clip1Rect[4];
    F32 clip1Info[4];
};
static_assert(sizeof(EffectCB) % 16 == 0, "Invalid EffectCB size");

void set4(F32* dst, F32 a, F32 b, F32 c, F32 d) {
    dst[0] = a;
    dst[1] = b;
    dst[2] = c;
    dst[3] = d;
}

/** Simple shelf packer for the coverage atlas */
class ShelfPacker {
  public:
    void reset(I32 w, I32 h) {
        _w = w;
        _h = h;
        _shelves.clear();
        _nextY = 0;
    }

    auto allocate(I32 w, I32 h, I32& x, I32& y) -> bool {
        if (w <= 0 || h <= 0 || w > _w || h > _h) {
            return false;
        }
        Shelf* best = nullptr;
        for (auto& sh : _shelves) {
            if (sh.height >= h && sh.x + w <= _w &&
                (best == nullptr || sh.height < best->height)) {
                best = &sh;
            }
        }
        if (best != nullptr && best->height > 2 * h + 8 && _nextY + h <= _h) {
            best = nullptr;
        }
        if (best == nullptr) {
            if (_nextY + h > _h) {
                return false;
            }
            _shelves.push_back({_nextY, h, 0});
            _nextY += h;
            best = &_shelves.back();
        }
        x = best->x;
        y = best->y;
        best->x += w;
        return true;
    }

    [[nodiscard]] auto empty() const -> bool { return _shelves.empty(); }

  private:
    struct Shelf {
        I32 y;
        I32 height;
        I32 x;
    };
    I32 _w{0};
    I32 _h{0};
    I32 _nextY{0};
    Vector<Shelf> _shelves;
};

/** Location of a clip mask in the coverage atlas */
struct MaskPlacement {
    F32 rect[4]{0, 0, 0, 0};
    F32 info[4]{0, 0, 0, 0};
};

struct CompositeOp {
    ID3D11ShaderResourceView* layerSrv{nullptr};
    const LayerEffect* effect{nullptr};
    F32 scissor[4]{};
    MaskPlacement m0;
    MaskPlacement m1;
};

struct Group {
    enum Kind { Cover, Composite } kind{Cover};
    U32 first{0};
    U32 count{0};
    ID3D11ShaderResourceView* glyphSrv{nullptr};
    ID3D11ShaderResourceView* imageSrv{nullptr};
    I32 composite{-1};
};

struct Target {
    ID3D11RenderTargetView* rtv{nullptr};
    I32 w{0};
    I32 h{0};
};

struct Batch {
    Target target;
    Vector<SegmentGPU> segs;
    Vector<CoverInstanceGPU> instances;
    Vector<Group> groups;
    Vector<CompositeOp> composites;
    ShelfPacker packer;
    std::unordered_map<I32, MaskPlacement> masks;

    [[nodiscard]] auto empty() const -> bool {
        return segs.empty() && instances.empty() && composites.empty();
    }
};

/** Capture/restore of the pipeline state modified by the renderer. */
struct StateBackup {
    ID3D11DeviceContext* ctx{nullptr};
    ID3D11RenderTargetView* rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* dsv{nullptr};
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    UINT numViewports{D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE};
    ID3D11RasterizerState* raster{nullptr};
    ID3D11BlendState* blend{nullptr};
    F32 blendFactor[4]{};
    UINT sampleMask{0};
    ID3D11DepthStencilState* depth{nullptr};
    UINT stencilRef{0};
    ID3D11InputLayout* layout{nullptr};
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    ID3D11Buffer* vb{nullptr};
    UINT vbStride{0};
    UINT vbOffset{0};
    ID3D11VertexShader* vs{nullptr};
    ID3D11PixelShader* ps{nullptr};
    ID3D11Buffer* vsCB{nullptr};
    ID3D11Buffer* psCB{nullptr};
    ID3D11ShaderResourceView* srvs[3]{};
    ID3D11SamplerState* samplers[2]{};

    void capture(ID3D11DeviceContext* c) {
        ctx = c;
        ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs,
                                &dsv);
        ctx->RSGetViewports(&numViewports, viewports);
        ctx->RSGetState(&raster);
        ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
        ctx->OMGetDepthStencilState(&depth, &stencilRef);
        ctx->IAGetInputLayout(&layout);
        ctx->IAGetPrimitiveTopology(&topology);
        ctx->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->VSGetConstantBuffers(0, 1, &vsCB);
        ctx->PSGetConstantBuffers(0, 1, &psCB);
        ctx->PSGetShaderResources(0, 3, srvs);
        ctx->PSGetSamplers(0, 2, samplers);
    }

    void restore() {
        if (ctx == nullptr) {
            return;
        }
        ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs,
                                dsv);
        if (numViewports > 0) {
            ctx->RSSetViewports(numViewports, viewports);
        }
        ctx->RSSetState(raster);
        ctx->OMSetBlendState(blend, blendFactor, sampleMask);
        ctx->OMSetDepthStencilState(depth, stencilRef);
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(topology);
        ctx->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &vsCB);
        ctx->PSSetConstantBuffers(0, 1, &psCB);
        ctx->PSSetShaderResources(0, 3, srvs);
        ctx->PSSetSamplers(0, 2, samplers);

        // Release the references taken by the Get* calls:
        for (auto*& r : rtvs) {
            SAFERELEASE(r);
        }
        SAFERELEASE(dsv);
        SAFERELEASE(raster);
        SAFERELEASE(blend);
        SAFERELEASE(depth);
        SAFERELEASE(layout);
        SAFERELEASE(vb);
        SAFERELEASE(vs);
        SAFERELEASE(ps);
        SAFERELEASE(vsCB);
        SAFERELEASE(psCB);
        for (auto*& s : srvs) {
            SAFERELEASE(s);
        }
        for (auto*& s : samplers) {
            SAFERELEASE(s);
        }
        ctx = nullptr;
    }
};

} // namespace

// ----------------------------------------------------------------------------
// Implementation data
// ----------------------------------------------------------------------------

struct DX11VGRenderer::Impl {
    // Shaders & layouts:
    ComPtr<ID3D11VertexShader> coverageVS;
    ComPtr<ID3D11PixelShader> coveragePS;
    ComPtr<ID3D11InputLayout> coverageLayout;
    ComPtr<ID3D11VertexShader> coverVS;
    ComPtr<ID3D11PixelShader> coverPS;
    ComPtr<ID3D11InputLayout> coverLayout;
    ComPtr<ID3D11VertexShader> fullscreenVS;
    ComPtr<ID3D11PixelShader> blurPS;
    ComPtr<ID3D11PixelShader> compositePS;

    // States:
    ComPtr<ID3D11BlendState> additiveBlend;
    ComPtr<ID3D11BlendState> premulBlend;
    ComPtr<ID3D11BlendState> noBlend;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> noDepth;
    ComPtr<ID3D11SamplerState> linearBorder;
    ComPtr<ID3D11SamplerState> pointBorder;

    // Constant buffers:
    ComPtr<ID3D11Buffer> coverageCB;
    ComPtr<ID3D11Buffer> coverCB;
    ComPtr<ID3D11Buffer> effectCB;

    // Dynamic instance buffers:
    ComPtr<ID3D11Buffer> segBuffer;
    U32 segBufferSize{0};
    ComPtr<ID3D11Buffer> instBuffer;
    U32 instBufferSize{0};

    // Coverage atlas:
    ComPtr<ID3D11Texture2D> atlasTex;
    ComPtr<ID3D11RenderTargetView> atlasRTV;
    ComPtr<ID3D11ShaderResourceView> atlasSRV;

    // Layers:
    struct LayerTarget {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11ShaderResourceView> srv;
        I32 w{0};
        I32 h{0};
    };
    Vector<LayerTarget> layers;
    LayerTarget blurA;
    LayerTarget blurB;

    // Glyph pages:
    struct PageEntry {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        U64 version{0};
        U64 imageUid{0};
    };
    Vector<PageEntry> pages;
    F32 glyphPageSize{1.0F};

    // Images:
    struct ImageEntry {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        U64 version{0};
        U64 lastUsed{0};
    };
    std::unordered_map<U64, ImageEntry> images;

    // Readback target for render_to_image():
    LayerTarget readback;

    U64 frame{0};

    // Tmp storage:
    CoverageSegmentVector tmpSegs;
    Vector<IRect> tmpTiles;
};

// ----------------------------------------------------------------------------
// Construction
// ----------------------------------------------------------------------------

DX11VGRenderer::DX11VGRenderer(DX11Engine& engine)
    : DX11VGRenderer(engine, Config()) {}

DX11VGRenderer::DX11VGRenderer(DX11Engine& engine, const Config& config)
    : _impl(std::make_unique<Impl>()), _engine(engine), _config(config) {
    auto& im = *_impl;
    auto* device = _engine.device();

    // Coverage pass:
    {
        DX11InputLayoutDesc desc;
        desc.add_per_instance("SEGMENT", DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0);
        desc.add_per_instance("SEGPARAMS", DXGI_FORMAT_R32G32_FLOAT, 0, 0);
        ID3D11InputLayout* layout = nullptr;
        auto* vs = _engine.createVertexShader(
            dx11vg::COVERAGE_SHADER, "vg_coverage", desc.data(), desc.size(),
            &layout, "vs_coverage", "vs_5_0");
        auto* ps = _engine.createPixelShader(dx11vg::COVERAGE_SHADER,
                                             "vg_coverage", "ps_coverage",
                                             "ps_5_0");
        NVCHK(vs != nullptr && ps != nullptr && layout != nullptr,
              "DX11VGRenderer: cannot create the coverage shaders.");
        im.coverageVS.Attach(vs);
        im.coveragePS.Attach(ps);
        im.coverageLayout.Attach(layout);
    }

    // Cover pass:
    {
        DX11InputLayoutDesc desc;
        for (const char* name :
             {"QUAD", "QUADB", "TEXINFO", "PARAMS", "COLORA", "COLORB",
              "PAINT", "SCISSOR", "CLIPRECTA", "CLIPINFOA", "CLIPRECTB",
              "CLIPINFOB"}) {
            desc.add_per_instance(name, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0);
        }
        ID3D11InputLayout* layout = nullptr;
        auto* vs = _engine.createVertexShader(
            dx11vg::COVER_SHADER, "vg_cover", desc.data(), desc.size(),
            &layout, "vs_cover", "vs_5_0");
        auto* ps = _engine.createPixelShader(dx11vg::COVER_SHADER, "vg_cover",
                                             "ps_cover", "ps_5_0");
        NVCHK(vs != nullptr && ps != nullptr && layout != nullptr,
              "DX11VGRenderer: cannot create the cover shaders.");
        im.coverVS.Attach(vs);
        im.coverPS.Attach(ps);
        im.coverLayout.Attach(layout);
    }

    // Effects:
    {
        auto* vs = _engine.createVertexShader(dx11vg::EFFECT_SHADER,
                                              "vg_effect", nullptr, 0, nullptr,
                                              "vs_fullscreen", "vs_5_0");
        auto* blur = _engine.createPixelShader(dx11vg::EFFECT_SHADER,
                                               "vg_effect", "ps_blur",
                                               "ps_5_0");
        auto* comp = _engine.createPixelShader(dx11vg::EFFECT_SHADER,
                                               "vg_effect", "ps_composite",
                                               "ps_5_0");
        NVCHK(vs != nullptr && blur != nullptr && comp != nullptr,
              "DX11VGRenderer: cannot create the effect shaders.");
        im.fullscreenVS.Attach(vs);
        im.blurPS.Attach(blur);
        im.compositePS.Attach(comp);
    }

    im.additiveBlend = _engine.createAdditiveBlendState();
    im.premulBlend = _engine.createPremultipliedBlendState();
    im.noBlend = _engine.createBlendState(D3D11_BLEND_ONE, D3D11_BLEND_ZERO,
                                          D3D11_BLEND_ONE, D3D11_BLEND_ZERO,
                                          false);

    {
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.FrontCounterClockwise = FALSE;
        rd.DepthClipEnable = FALSE;
        rd.ScissorEnable = FALSE;
        rd.MultisampleEnable = FALSE;
        rd.AntialiasedLineEnable = FALSE;
        CHECK_RESULT(device->CreateRasterizerState(&rd, &im.raster),
                     "Cannot create rasterizer state");
    }
    {
        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = FALSE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dd.StencilEnable = FALSE;
        CHECK_RESULT(device->CreateDepthStencilState(&dd, &im.noDepth),
                     "Cannot create depth stencil state");
    }

    im.linearBorder = _engine.createSamplerState(
        D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_BORDER);
    im.pointBorder = _engine.createSamplerState(
        D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_BORDER);

    im.coverageCB.Attach(_engine.createConstantBuffer<CoverageCB>());
    im.coverCB.Attach(_engine.createConstantBuffer<CoverCB>());
    im.effectCB.Attach(_engine.createConstantBuffer<EffectCB>());

    // Coverage atlas:
    im.atlasTex = _engine.createTexture2DWithData(
        _config.atlasWidth, _config.atlasHeight, DXGI_FORMAT_R32_FLOAT,
        nullptr, 0, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    CHECK_RESULT(device->CreateRenderTargetView(im.atlasTex.Get(), nullptr,
                                                &im.atlasRTV),
                 "Cannot create coverage atlas RTV");
    CHECK_RESULT(device->CreateShaderResourceView(im.atlasTex.Get(), nullptr,
                                                  &im.atlasSRV),
                 "Cannot create coverage atlas SRV");

    logDEBUG("DX11VGRenderer created (atlas {}x{}, band height {}).",
             _config.atlasWidth, _config.atlasHeight, _config.bandHeight);
}

DX11VGRenderer::~DX11VGRenderer() = default;

void DX11VGRenderer::purge_image_cache(U32 maxAge) {
    auto& im = *_impl;
    for (auto it = im.images.begin(); it != im.images.end();) {
        if (im.frame - it->second.lastUsed > maxAge) {
            it = im.images.erase(it);
        } else {
            ++it;
        }
    }
}

// ----------------------------------------------------------------------------
// Rendering
// ----------------------------------------------------------------------------

namespace {

/** Helper class performing a single render() call. */
class FrameRenderer {
  public:
    FrameRenderer(DX11Engine& engine, DX11VGRenderer::Impl& im,
                  const DX11VGRenderer::Config& cfg,
                  DX11VGRenderer::Stats& stats, const DrawList& dl)
        : _engine(engine), _ctx(engine.context()), _im(im), _cfg(cfg),
          _stats(stats), _dl(dl) {}

    void run(ID3D11RenderTargetView* rtv, bool clear, const Color& clearCol);

  private:
    DX11Engine& _engine;
    ID3D11DeviceContext* _ctx;
    DX11VGRenderer::Impl& _im;
    const DX11VGRenderer::Config& _cfg;
    DX11VGRenderer::Stats& _stats;
    const DrawList& _dl;

    Batch _batch;
    Vector<Target> _targets;
    Vector<U32> _layerStack;

    void upload_glyph_pages();
    auto image_srv(const ImagePtr& img) -> ID3D11ShaderResourceView*;
    auto layer_target(size_t depth) -> DX11VGRenderer::Impl::LayerTarget&;
    void ensure_blur_targets();

    void begin_batch(const Target& target);
    void flush();

    auto reserve_mask(I32 idx) -> bool;
    auto reserve_masks(const DLClip& clip) -> bool;
    void fill_clip(CoverInstanceGPU& inst, const DLClip& clip);
    void fill_paint(CoverInstanceGPU& inst, const DLPaint& paint);
    void add_instance(const CoverInstanceGPU& inst,
                      ID3D11ShaderResourceView* glyphSrv,
                      ID3D11ShaderResourceView* imageSrv);

    void add_fill(const DLCommand& cmd);
    void add_rect(const DLCommand& cmd);
    void add_glyphs(const DLCommand& cmd);
    void add_image(const DLCommand& cmd);
    void add_composite(U32 layerIdx, const DLClip& clip,
                       ID3D11ShaderResourceView* layerSrv);

    void draw_composite(const CompositeOp& op, const Target& target);
    void bind_cover_pipeline(const Target& target);
};

void FrameRenderer::upload_glyph_pages() {
    if (_dl.glyphCache == nullptr) {
        return;
    }
    auto& cache = *_dl.glyphCache;
    I32 num = cache.num_pages();
    if ((I32)_im.pages.size() < num) {
        _im.pages.resize(num);
    }
    _im.glyphPageSize = (F32)cache.page_size();

    for (I32 i = 0; i < num; ++i) {
        auto& img = *cache.page(i);
        auto& entry = _im.pages[i];
        if (entry.tex == nullptr || entry.imageUid != img.uid()) {
            entry.tex = _engine.createTexture2DWithData(
                img.width(), img.height(), DXGI_FORMAT_R8_UNORM, img.data(),
                img.stride(), D3D11_BIND_SHADER_RESOURCE);
            entry.srv = _engine.createShaderResourceView(entry.tex.Get());
            entry.version = img.version();
            entry.imageUid = img.uid();
            img.clear_dirty_rect();
            continue;
        }
        if (entry.version != img.version()) {
            IRect r = img.dirty_rect().intersected(
                {0, 0, img.width(), img.height()});
            if (r.empty()) {
                r = {0, 0, img.width(), img.height()};
            }
            _engine.updateTexture2D(entry.tex.Get(), img.pixel(r.x, r.y),
                                    img.stride(), r.x, r.y, r.width,
                                    r.height);
            entry.version = img.version();
            img.clear_dirty_rect();
        }
    }
}

auto FrameRenderer::image_srv(const ImagePtr& img)
    -> ID3D11ShaderResourceView* {
    auto& entry = _im.images[img->uid()];
    if (entry.tex == nullptr || entry.version != img->version()) {
        entry.tex = _engine.createTexture2DWithData(
            img->width(), img->height(), DXGI_FORMAT_R8G8B8A8_UNORM,
            img->data(), img->stride(), D3D11_BIND_SHADER_RESOURCE);
        entry.srv = _engine.createShaderResourceView(entry.tex.Get());
        entry.version = img->version();
    }
    entry.lastUsed = _im.frame;
    return entry.srv.Get();
}

auto FrameRenderer::layer_target(size_t depth)
    -> DX11VGRenderer::Impl::LayerTarget& {
    if (_im.layers.size() <= depth) {
        _im.layers.resize(depth + 1);
    }
    auto& lt = _im.layers[depth];
    if (lt.tex == nullptr || lt.w != _dl.width || lt.h != _dl.height) {
        lt.tex = _engine.createTexture2DWithData(
            _dl.width, _dl.height, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0,
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        lt.rtv.Attach(_engine.createRenderTargetView(lt.tex.Get()));
        lt.srv = _engine.createShaderResourceView(lt.tex.Get());
        lt.w = _dl.width;
        lt.h = _dl.height;
    }
    return lt;
}

void FrameRenderer::ensure_blur_targets() {
    for (auto* lt : {&_im.blurA, &_im.blurB}) {
        if (lt->tex == nullptr || lt->w != _dl.width || lt->h != _dl.height) {
            lt->tex = _engine.createTexture2DWithData(
                _dl.width, _dl.height, DXGI_FORMAT_R16_FLOAT, nullptr, 0,
                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
            lt->rtv.Attach(_engine.createRenderTargetView(lt->tex.Get()));
            lt->srv = _engine.createShaderResourceView(lt->tex.Get());
            lt->w = _dl.width;
            lt->h = _dl.height;
        }
    }
}

void FrameRenderer::begin_batch(const Target& target) {
    _batch.target = target;
    _batch.segs.clear();
    _batch.instances.clear();
    _batch.groups.clear();
    _batch.composites.clear();
    _batch.masks.clear();
    _batch.packer.reset(_cfg.atlasWidth, _cfg.atlasHeight);
}

auto FrameRenderer::reserve_mask(I32 idx) -> bool {
    if (idx < 0 || _batch.masks.count(idx) > 0) {
        return true;
    }
    const DLClipMask& cm = _dl.clipMasks[idx];
    IRect patch = cm.bounds.to_irect().intersected(
        {0, 0, _dl.width, _dl.height});

    MaskPlacement mp;
    if (patch.empty()) {
        // No coverage at all on the canvas: for an inverted mask this is
        // equivalent to no mask (rect left invalid = disabled).
        if (!cm.invert) {
            // Empty rect but enabled: use a 1x1 rect outside of the canvas.
            set4(mp.rect, -2.0F, -2.0F, -1.0F, -1.0F);
            set4(mp.info, 0.0F, 0.0F, (F32)cm.rule, 0.0F);
        }
        _batch.masks[idx] = mp;
        return true;
    }

    I32 ax = 0;
    I32 ay = 0;
    if (!_batch.packer.allocate(patch.width, patch.height, ax, ay)) {
        return false;
    }

    _im.tmpSegs.clear();
    CoverageBuilder::build_tile(_dl.edges.data() + cm.edgeOffset,
                                cm.edgeCount, patch, _cfg.bandHeight,
                                _im.tmpSegs);
    for (const auto& s : _im.tmpSegs) {
        _batch.segs.push_back({s.x0 + (F32)ax, s.y0 + (F32)ay, s.x1 + (F32)ax,
                               s.y1 + (F32)ay, s.yRef + (F32)ay, s.weight});
    }

    set4(mp.rect, (F32)patch.x, (F32)patch.y, (F32)patch.right(),
         (F32)patch.bottom());
    set4(mp.info, F32(ax - patch.x), F32(ay - patch.y), (F32)cm.rule,
         cm.invert ? 1.0F : 0.0F);
    _batch.masks[idx] = mp;
    return true;
}

auto FrameRenderer::reserve_masks(const DLClip& clip) -> bool {
    return reserve_mask(clip.mask0) && reserve_mask(clip.mask1);
}

void FrameRenderer::fill_clip(CoverInstanceGPU& inst, const DLClip& clip) {
    const IRect& sc = clip.scissor;
    set4(inst.scissor, (F32)sc.x, (F32)sc.y, (F32)sc.right(),
         (F32)sc.bottom());
    std::fill(std::begin(inst.clip0Rect), std::end(inst.clip0Rect), 0.0F);
    std::fill(std::begin(inst.clip0Info), std::end(inst.clip0Info), 0.0F);
    std::fill(std::begin(inst.clip1Rect), std::end(inst.clip1Rect), 0.0F);
    std::fill(std::begin(inst.clip1Info), std::end(inst.clip1Info), 0.0F);
    if (clip.mask0 >= 0) {
        auto it = _batch.masks.find(clip.mask0);
        if (it != _batch.masks.end()) {
            std::copy(std::begin(it->second.rect), std::end(it->second.rect),
                      inst.clip0Rect);
            std::copy(std::begin(it->second.info), std::end(it->second.info),
                      inst.clip0Info);
        }
    }
    if (clip.mask1 >= 0) {
        auto it = _batch.masks.find(clip.mask1);
        if (it != _batch.masks.end()) {
            std::copy(std::begin(it->second.rect), std::end(it->second.rect),
                      inst.clip1Rect);
            std::copy(std::begin(it->second.info), std::end(it->second.info),
                      inst.clip1Info);
        }
    }
}

void FrameRenderer::fill_paint(CoverInstanceGPU& inst, const DLPaint& paint) {
    inst.params[1] = (F32)paint.type;
    set4(inst.color0, paint.color0.x(), paint.color0.y(), paint.color0.z(),
         paint.color0.w());
    set4(inst.color1, paint.color1.x(), paint.color1.y(), paint.color1.z(),
         paint.color1.w());
    if (paint.type == PaintType::RadialGradient) {
        set4(inst.paint, paint.p0.x(), paint.p0.y(), paint.r0, paint.r1);
    } else {
        set4(inst.paint, paint.p0.x(), paint.p0.y(), paint.p1.x(),
             paint.p1.y());
    }
}

void FrameRenderer::add_instance(const CoverInstanceGPU& inst,
                                 ID3D11ShaderResourceView* glyphSrv,
                                 ID3D11ShaderResourceView* imageSrv) {
    bool newGroup = _batch.groups.empty() ||
                    _batch.groups.back().kind != Group::Cover;
    if (!newGroup) {
        auto& g = _batch.groups.back();
        if ((glyphSrv != nullptr && g.glyphSrv != nullptr &&
             g.glyphSrv != glyphSrv) ||
            (imageSrv != nullptr && g.imageSrv != nullptr &&
             g.imageSrv != imageSrv)) {
            newGroup = true;
        }
    }
    if (newGroup) {
        Group g;
        g.kind = Group::Cover;
        g.first = (U32)_batch.instances.size();
        _batch.groups.push_back(g);
    }
    auto& g = _batch.groups.back();
    if (glyphSrv != nullptr) {
        g.glyphSrv = glyphSrv;
    }
    if (imageSrv != nullptr) {
        g.imageSrv = imageSrv;
    }
    g.count++;
    _batch.instances.push_back(inst);
}

void FrameRenderer::add_fill(const DLCommand& cmd) {
    const DLFill& f = _dl.fills[cmd.index];
    const DLClip& clip = _dl.clips[cmd.clip];
    const DLPaint& paint = _dl.paints[cmd.paint];

    IRect patch = f.bounds.to_irect().intersected(clip.scissor).intersected(
        {0, 0, _dl.width, _dl.height});
    if (patch.empty()) {
        return;
    }

    if (!reserve_masks(clip)) {
        flush();
        if (!reserve_masks(clip)) {
            logWARN("DX11VGRenderer: clip masks too large for the atlas.");
        }
    }

    _im.tmpTiles.clear();
    CoverageBuilder::split_tiles(patch, _cfg.maxTileSize, _im.tmpTiles);
    Vector<IRect> tiles = _im.tmpTiles;

    for (const auto& tile : tiles) {
        I32 ax = 0;
        I32 ay = 0;
        if (!_batch.packer.allocate(tile.width, tile.height, ax, ay)) {
            flush();
            reserve_masks(clip);
            if (!_batch.packer.allocate(tile.width, tile.height, ax, ay)) {
                logWARN("DX11VGRenderer: cannot allocate a {}x{} tile in the "
                        "coverage atlas.",
                        tile.width, tile.height);
                continue;
            }
        }

        _im.tmpSegs.clear();
        CoverageBuilder::build_tile(_dl.edges.data() + f.edgeOffset,
                                    f.edgeCount, tile, _cfg.bandHeight,
                                    _im.tmpSegs);
        for (const auto& s : _im.tmpSegs) {
            _batch.segs.push_back({s.x0 + (F32)ax, s.y0 + (F32)ay,
                                   s.x1 + (F32)ax, s.y1 + (F32)ay,
                                   s.yRef + (F32)ay, s.weight});
        }

        CoverInstanceGPU inst{};
        set4(inst.quad, (F32)tile.x, (F32)tile.y, (F32)tile.right(),
             (F32)tile.bottom());
        set4(inst.tex, F32(ax - tile.x), F32(ay - tile.y), (F32)f.rule, 0.0F);
        inst.params[0] = TYPE_COVERAGE;
        fill_paint(inst, paint);
        fill_clip(inst, clip);
        add_instance(inst, nullptr, nullptr);
    }
}

void FrameRenderer::add_rect(const DLCommand& cmd) {
    const DLRect& r = _dl.rects[cmd.index];
    const DLClip& clip = _dl.clips[cmd.clip];
    if (!reserve_masks(clip)) {
        flush();
        reserve_masks(clip);
    }
    CoverInstanceGPU inst{};
    set4(inst.quad, r.rect.x0, r.rect.y0, r.rect.x1, r.rect.y1);
    inst.params[0] = TYPE_RECT;
    fill_paint(inst, _dl.paints[cmd.paint]);
    fill_clip(inst, clip);
    add_instance(inst, nullptr, nullptr);
}

void FrameRenderer::add_glyphs(const DLCommand& cmd) {
    const DLClip& clip = _dl.clips[cmd.clip];
    if (!reserve_masks(clip)) {
        flush();
        reserve_masks(clip);
    }
    CoverInstanceGPU base{};
    base.params[0] = TYPE_GLYPH;
    fill_paint(base, _dl.paints[cmd.paint]);
    fill_clip(base, clip);

    for (U32 i = 0; i < cmd.count; ++i) {
        const DLGlyph& g = _dl.glyphs[cmd.index + i];
        if (g.page < 0 || g.page >= (I32)_im.pages.size()) {
            continue;
        }
        CoverInstanceGPU inst = base;
        set4(inst.quad, (F32)g.x, (F32)g.y, F32(g.x + g.atlas.width),
             F32(g.y + g.atlas.height));
        set4(inst.tex, (F32)g.atlas.x, (F32)g.atlas.y, 0.0F, 0.0F);
        add_instance(inst, _im.pages[g.page].srv.Get(), nullptr);
    }
}

void FrameRenderer::add_image(const DLCommand& cmd) {
    const DLImage& di = _dl.images[cmd.index];
    const DLClip& clip = _dl.clips[cmd.clip];
    if (di.image == nullptr) {
        return;
    }
    if (!reserve_masks(clip)) {
        flush();
        reserve_masks(clip);
    }
    auto* srv = image_srv(di.image);
    F32 iw = (F32)di.image->width();
    F32 ih = (F32)di.image->height();

    CoverInstanceGPU inst{};
    set4(inst.quad, di.origin.x(), di.origin.y(), di.axisX.x(), di.axisX.y());
    set4(inst.quad2, di.axisY.x(), di.axisY.y(), 0.0F, 0.0F);
    set4(inst.tex, di.src.x0 / iw, di.src.y0 / ih, di.src.x1 / iw,
         di.src.y1 / ih);
    fill_paint(inst, _dl.paints[cmd.paint]);
    inst.params[0] = TYPE_IMAGE;
    inst.params[2] = (F32)di.mode;
    inst.params[3] = di.smooth ? 1.0F : 0.0F;
    fill_clip(inst, clip);
    add_instance(inst, nullptr, srv);
}

void FrameRenderer::add_composite(U32 layerIdx, const DLClip& clip,
                                  ID3D11ShaderResourceView* layerSrv) {
    if (!reserve_masks(clip)) {
        flush();
        reserve_masks(clip);
    }
    CompositeOp op;
    op.layerSrv = layerSrv;
    op.effect = &_dl.layers[layerIdx].effect;
    const IRect& sc = clip.scissor;
    set4(op.scissor, (F32)sc.x, (F32)sc.y, (F32)sc.right(), (F32)sc.bottom());
    if (clip.mask0 >= 0) {
        op.m0 = _batch.masks[clip.mask0];
    }
    if (clip.mask1 >= 0) {
        op.m1 = _batch.masks[clip.mask1];
    }
    _batch.composites.push_back(op);
    Group g;
    g.kind = Group::Composite;
    g.composite = (I32)_batch.composites.size() - 1;
    _batch.groups.push_back(g);
}

void FrameRenderer::bind_cover_pipeline(const Target& target) {
    D3D11_VIEWPORT vp{0.0F, 0.0F, (F32)target.w, (F32)target.h, 0.0F, 1.0F};
    _ctx->RSSetViewports(1, &vp);
    _ctx->OMSetRenderTargets(1, &target.rtv, nullptr);
    _ctx->OMSetBlendState(_im.premulBlend.Get(), nullptr, 0xFFFFFFFF);
    _ctx->IASetInputLayout(_im.coverLayout.Get());
    _ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride = sizeof(CoverInstanceGPU);
    UINT offset = 0;
    ID3D11Buffer* vb = _im.instBuffer.Get();
    _ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    _ctx->VSSetShader(_im.coverVS.Get(), nullptr, 0);
    _ctx->PSSetShader(_im.coverPS.Get(), nullptr, 0);

    CoverCB cb{{(F32)target.w, (F32)target.h},
               {_im.glyphPageSize, _im.glyphPageSize}};
    _engine.updateConstantBuffer(_im.coverCB.Get(), &cb);
    ID3D11Buffer* cbs[] = {_im.coverCB.Get()};
    _ctx->VSSetConstantBuffers(0, 1, cbs);
    _ctx->PSSetConstantBuffers(0, 1, cbs);
    ID3D11SamplerState* samplers[] = {_im.linearBorder.Get(),
                                      _im.pointBorder.Get()};
    _ctx->PSSetSamplers(0, 2, samplers);
}

void FrameRenderer::draw_composite(const CompositeOp& op,
                                   const Target& target) {
    const LayerEffect& fx = *op.effect;
    bool withShadows = !fx.shadows.empty();

    EffectCB cb{};
    cb.targetSize[0] = (F32)_dl.width;
    cb.targetSize[1] = (F32)_dl.height;

    ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
    D3D11_VIEWPORT vp{0.0F, 0.0F, (F32)_dl.width, (F32)_dl.height, 0.0F,
                      1.0F};
    _ctx->RSSetViewports(1, &vp);
    _ctx->IASetInputLayout(nullptr);
    _ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    _ctx->VSSetShader(_im.fullscreenVS.Get(), nullptr, 0);
    ID3D11Buffer* cbs[] = {_im.effectCB.Get()};
    _ctx->PSSetConstantBuffers(0, 1, cbs);
    ID3D11SamplerState* samplers[] = {_im.linearBorder.Get()};
    _ctx->PSSetSamplers(0, 1, samplers);

    if (withShadows) {
        ensure_blur_targets();
        F32 sigma = std::max(0.0F, fx.shadows[0].sigma);
        Vector<F32> kernel = SoftwareRenderer::gaussian_kernel(sigma);
        I32 radius = (I32)kernel.size() / 2;
        if (radius > MAX_KERNEL / 2) {
            logWARN("DX11VGRenderer: shadow sigma {} too large, clamping.",
                    sigma);
            kernel = SoftwareRenderer::gaussian_kernel((F32)(MAX_KERNEL / 2) /
                                                       3.0F);
            radius = (I32)kernel.size() / 2;
        }
        cb.kernelInfo[0] = (F32)radius;
        for (size_t i = 0; i < kernel.size(); ++i) {
            cb.weights[i][0] = kernel[i];
        }
        _ctx->OMSetBlendState(_im.noBlend.Get(), nullptr, 0xFFFFFFFF);
        _ctx->PSSetShader(_im.blurPS.Get(), nullptr, 0);

        // Horizontal pass: layer alpha -> blurA
        cb.blurDir[0] = 1.0F;
        cb.blurDir[1] = 0.0F;
        cb.kernelInfo[1] = 1.0F; // source is the layer
        _engine.updateConstantBuffer(_im.effectCB.Get(), &cb);
        _ctx->PSSetShaderResources(0, 3, nullSrvs);
        ID3D11RenderTargetView* rtvA = _im.blurA.rtv.Get();
        _ctx->OMSetRenderTargets(1, &rtvA, nullptr);
        ID3D11ShaderResourceView* srvs1[] = {op.layerSrv};
        _ctx->PSSetShaderResources(0, 1, srvs1);
        _ctx->Draw(3, 0);
        _stats.drawCalls++;

        // Vertical pass: blurA -> blurB
        cb.blurDir[0] = 0.0F;
        cb.blurDir[1] = 1.0F;
        cb.kernelInfo[1] = 0.0F;
        _engine.updateConstantBuffer(_im.effectCB.Get(), &cb);
        _ctx->PSSetShaderResources(0, 3, nullSrvs);
        ID3D11RenderTargetView* rtvB = _im.blurB.rtv.Get();
        _ctx->OMSetRenderTargets(1, &rtvB, nullptr);
        ID3D11ShaderResourceView* srvs2[] = {nullptr, _im.blurA.srv.Get()};
        _ctx->PSSetShaderResources(0, 2, srvs2);
        _ctx->Draw(3, 0);
        _stats.drawCalls++;
        _ctx->PSSetShaderResources(0, 3, nullSrvs);
    }

    // Composition:
    std::copy(std::begin(op.scissor), std::end(op.scissor), cb.scissor);
    I32 nshadows = std::min((I32)fx.shadows.size(), MAX_SHADOWS);
    if ((I32)fx.shadows.size() > MAX_SHADOWS) {
        logWARN("DX11VGRenderer: only {} shadows supported per layer.",
                MAX_SHADOWS);
    }
    for (I32 i = 0; i < nshadows; ++i) {
        const auto& sh = fx.shadows[i];
        set4(cb.shadowOffsets[i], sh.offset.x(), sh.offset.y(), 1.0F, 0.0F);
        auto c = sh.color.premultiplied();
        set4(cb.shadowColors[i], c.x(), c.y(), c.z(), c.w());
    }
    set4(cb.layerInfo, fx.opacity, (F32)nshadows, 0.0F, 0.0F);
    std::copy(std::begin(op.m0.rect), std::end(op.m0.rect), cb.clip0Rect);
    std::copy(std::begin(op.m0.info), std::end(op.m0.info), cb.clip0Info);
    std::copy(std::begin(op.m1.rect), std::end(op.m1.rect), cb.clip1Rect);
    std::copy(std::begin(op.m1.info), std::end(op.m1.info), cb.clip1Info);
    _engine.updateConstantBuffer(_im.effectCB.Get(), &cb);

    D3D11_VIEWPORT tvp{0.0F, 0.0F, (F32)target.w, (F32)target.h, 0.0F, 1.0F};
    _ctx->RSSetViewports(1, &tvp);
    _ctx->OMSetRenderTargets(1, &target.rtv, nullptr);
    _ctx->OMSetBlendState(_im.premulBlend.Get(), nullptr, 0xFFFFFFFF);
    _ctx->PSSetShader(_im.compositePS.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srvs[] = {
        op.layerSrv, withShadows ? _im.blurB.srv.Get() : nullptr,
        _im.atlasSRV.Get()};
    _ctx->PSSetShaderResources(0, 3, srvs);
    _ctx->Draw(3, 0);
    _stats.drawCalls++;
    _ctx->PSSetShaderResources(0, 3, nullSrvs);
    _stats.layers++;
}

void FrameRenderer::flush() {
    if (_batch.empty()) {
        return;
    }
    _stats.batches++;

    ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
    _ctx->PSSetShaderResources(0, 3, nullSrvs);
    _ctx->RSSetState(_im.raster.Get());
    _ctx->OMSetDepthStencilState(_im.noDepth.Get(), 0);

    // 1. Coverage pass:
    if (!_batch.segs.empty()) {
        U32 bytes = (U32)(_batch.segs.size() * sizeof(SegmentGPU));
        if (_im.segBufferSize < bytes) {
            U32 size = std::max(bytes, _im.segBufferSize * 2);
            _im.segBuffer =
                _engine.createDynamicBuffer(size, D3D11_BIND_VERTEX_BUFFER);
            _im.segBufferSize = size;
        }
        _engine.updateDynamicBuffer(_im.segBuffer.Get(), _batch.segs.data(),
                                    bytes);

        F32 zero[4] = {0.0F, 0.0F, 0.0F, 0.0F};
        _ctx->ClearRenderTargetView(_im.atlasRTV.Get(), zero);
        ID3D11RenderTargetView* rtv = _im.atlasRTV.Get();
        _ctx->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{0.0F, 0.0F, (F32)_cfg.atlasWidth,
                          (F32)_cfg.atlasHeight, 0.0F, 1.0F};
        _ctx->RSSetViewports(1, &vp);
        _ctx->OMSetBlendState(_im.additiveBlend.Get(), nullptr, 0xFFFFFFFF);
        _ctx->IASetInputLayout(_im.coverageLayout.Get());
        _ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT stride = sizeof(SegmentGPU);
        UINT offset = 0;
        ID3D11Buffer* vb = _im.segBuffer.Get();
        _ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        _ctx->VSSetShader(_im.coverageVS.Get(), nullptr, 0);
        _ctx->PSSetShader(_im.coveragePS.Get(), nullptr, 0);
        CoverageCB cb{{(F32)_cfg.atlasWidth, (F32)_cfg.atlasHeight},
                      {0.0F, 0.0F}};
        _engine.updateConstantBuffer(_im.coverageCB.Get(), &cb);
        ID3D11Buffer* cbs[] = {_im.coverageCB.Get()};
        _ctx->VSSetConstantBuffers(0, 1, cbs);
        _ctx->DrawInstanced(6, (UINT)_batch.segs.size(), 0, 0);
        _stats.drawCalls++;
        _stats.segments += (U32)_batch.segs.size();
    }

    // 2. Cover pass:
    if (!_batch.instances.empty()) {
        U32 bytes = (U32)(_batch.instances.size() * sizeof(CoverInstanceGPU));
        if (_im.instBufferSize < bytes) {
            U32 size = std::max(bytes, _im.instBufferSize * 2);
            _im.instBuffer =
                _engine.createDynamicBuffer(size, D3D11_BIND_VERTEX_BUFFER);
            _im.instBufferSize = size;
        }
        _engine.updateDynamicBuffer(_im.instBuffer.Get(),
                                    _batch.instances.data(), bytes);
        _stats.instances += (U32)_batch.instances.size();
    }

    bool coverBound = false;
    for (const auto& g : _batch.groups) {
        if (g.kind == Group::Composite) {
            draw_composite(_batch.composites[g.composite], _batch.target);
            coverBound = false;
            continue;
        }
        if (g.count == 0) {
            continue;
        }
        if (!coverBound) {
            bind_cover_pipeline(_batch.target);
            coverBound = true;
        }
        ID3D11ShaderResourceView* srvs[] = {_im.atlasSRV.Get(), g.glyphSrv,
                                            g.imageSrv};
        _ctx->PSSetShaderResources(0, 3, srvs);
        _ctx->DrawInstanced(6, g.count, 0, g.first);
        _stats.drawCalls++;
    }

    _ctx->PSSetShaderResources(0, 3, nullSrvs);
    begin_batch(_batch.target);
}

void FrameRenderer::run(ID3D11RenderTargetView* rtv, bool clear,
                        const Color& clearCol) {
    U32 tw = 0;
    U32 th = 0;
    NVCHK(DX11Engine::getRenderTargetSize(rtv, tw, th),
          "DX11VGRenderer: invalid render target.");
    NVCHK((I32)tw == _dl.width && (I32)th == _dl.height,
          "DX11VGRenderer: render target size {}x{} does not match the draw "
          "list size {}x{}",
          tw, th, _dl.width, _dl.height);

    upload_glyph_pages();

    if (clear) {
        auto c = clearCol.premultiplied();
        F32 col[4] = {c.x(), c.y(), c.z(), c.w()};
        _ctx->ClearRenderTargetView(rtv, col);
    }

    Target root{rtv, _dl.width, _dl.height};
    _targets.push_back(root);
    begin_batch(root);

    for (const auto& cmd : _dl.commands) {
        switch (cmd.type) {
        case DLCmdType::Fill:
            add_fill(cmd);
            break;
        case DLCmdType::Rect:
            add_rect(cmd);
            break;
        case DLCmdType::Glyphs:
            add_glyphs(cmd);
            break;
        case DLCmdType::Image:
            add_image(cmd);
            break;
        case DLCmdType::BeginLayer: {
            flush();
            auto& lt = layer_target(_layerStack.size());
            F32 zero[4] = {0.0F, 0.0F, 0.0F, 0.0F};
            _ctx->ClearRenderTargetView(lt.rtv.Get(), zero);
            _layerStack.push_back(cmd.index);
            Target t{lt.rtv.Get(), lt.w, lt.h};
            _targets.push_back(t);
            begin_batch(t);
            break;
        }
        case DLCmdType::EndLayer: {
            if (_layerStack.empty()) {
                logWARN("DX11VGRenderer: unbalanced EndLayer command.");
                break;
            }
            flush();
            U32 layerIdx = _layerStack.back();
            auto& lt = layer_target(_layerStack.size() - 1);
            _layerStack.pop_back();
            _targets.pop_back();
            begin_batch(_targets.back());
            add_composite(layerIdx, _dl.clips[cmd.clip], lt.srv.Get());
            break;
        }
        }
    }

    // Close the layers left open:
    while (!_layerStack.empty()) {
        flush();
        U32 layerIdx = _layerStack.back();
        auto& lt = layer_target(_layerStack.size() - 1);
        _layerStack.pop_back();
        _targets.pop_back();
        begin_batch(_targets.back());
        DLClip full;
        full.scissor = {0, 0, _dl.width, _dl.height};
        add_composite(layerIdx, full, lt.srv.Get());
    }

    flush();
}

} // namespace

void DX11VGRenderer::render(const DrawList& dl, ID3D11RenderTargetView* target,
                            bool clear, const Color& clearColor) {
    _stats = Stats();
    _impl->frame++;

    StateBackup backup;
    if (_config.preserveState) {
        backup.capture(_engine.context());
    }

    {
        FrameRenderer fr(_engine, *_impl, _config, _stats, dl);
        fr.run(target, clear, clearColor);
    }

    if (_config.preserveState) {
        backup.restore();
    }
}

auto DX11VGRenderer::render_to_image(const DrawList& dl,
                                     const Color& clearColor) -> ImagePtr {
    auto& rb = _impl->readback;
    if (rb.tex == nullptr || rb.w != dl.width || rb.h != dl.height) {
        rb.tex = _engine.createTexture2DWithData(
            dl.width, dl.height, DXGI_FORMAT_R8G8B8A8_UNORM, nullptr, 0,
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        rb.rtv.Attach(_engine.createRenderTargetView(rb.tex.Get()));
        rb.w = dl.width;
        rb.h = dl.height;
    }

    render(dl, rb.rtv.Get(), true, clearColor);

    Vector<U8> data;
    U32 w = 0;
    U32 h = 0;
    U32 bpp = 0;
    if (!_engine.readTexturePixels(rb.tex.Get(), data, w, h, bpp) ||
        bpp != 4) {
        return nullptr;
    }
    auto img = Image::create((I32)w, (I32)h, PixelFormat::RGBA8);
    memcpy(img->data(), data.data(), data.size());
    return img;
}

} // namespace nv

#endif
