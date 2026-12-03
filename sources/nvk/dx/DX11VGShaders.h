#ifndef NV_DX11VGSHADERS_H_
#define NV_DX11VGSHADERS_H_

// HLSL sources used by the DX11VGRenderer (embedded so that the renderer has
// no file dependency). The shaders only use Shader Model 4/5 features
// supported by every D3D11 feature level 11_0 implementation.

namespace nv::dx11vg {

// ----------------------------------------------------------------------------
// Coverage pass: accumulation of the signed area contributions of the path
// segments into the R32_FLOAT coverage atlas (additive blending).
// Must match vg::CoverageBuilder::pixel_contribution().
// ----------------------------------------------------------------------------
constexpr const char* COVERAGE_SHADER = R"(
cbuffer CoverageParams : register(b0) {
    float2 atlasSize;
    float2 coveragePad;
};

struct VSIn {
    uint vid : SV_VertexID;
    float4 seg : SEGMENT;      // x0, y0, x1, y1 (atlas pixels)
    float2 refw : SEGPARAMS;   // yRef, weight
};

struct VSOut {
    float4 pos : SV_Position;
    nointerpolation float4 seg : SEGMENT;
    nointerpolation float2 refw : SEGPARAMS;
};

float2 quad_corner(uint vid) {
    // 2 triangles: (0,0) (1,0) (0,1) / (1,0) (1,1) (0,1)
    float u = (vid == 1 || vid == 3 || vid == 4) ? 1.0 : 0.0;
    float v = (vid == 2 || vid == 4 || vid == 5) ? 1.0 : 0.0;
    return float2(u, v);
}

VSOut vs_coverage(VSIn input) {
    VSOut o;
    float x0 = floor(min(input.seg.x, input.seg.z));
    float x1 = ceil(max(input.seg.x, input.seg.z));
    float y0 = floor(min(input.seg.y, input.seg.w));
    float y1 = ceil(input.refw.x);
    float2 uv = quad_corner(input.vid);
    float2 p = float2(lerp(x0, x1, uv.x), lerp(y0, y1, uv.y));
    o.pos = float4(p.x / atlasSize.x * 2.0 - 1.0, 1.0 - p.y / atlasSize.y * 2.0, 0.0, 1.0);
    o.seg = input.seg;
    o.refw = input.refw;
    return o;
}

float clamped_piece(float ua, float du, float sa, float sb) {
    float len = sb - sa;
    if (len <= 0.0) {
        return 0.0;
    }
    float um = ua + du * 0.5 * (sa + sb);
    if (um >= 1.0) {
        return len;
    }
    if (um <= 0.0) {
        return 0.0;
    }
    float va = saturate(ua + du * sa);
    float vb = saturate(ua + du * sb);
    return 0.5 * (va + vb) * len;
}

// Integral over s in [0,1] of clamp(ua + (ub - ua) * s, 0, 1)
float clamped_integral(float ua, float ub) {
    float du = ub - ua;
    if (abs(du) < 1e-7) {
        return saturate(ua);
    }
    float s0 = saturate((0.0 - ua) / du);
    float s1 = saturate((1.0 - ua) / du);
    float sa = min(s0, s1);
    float sb = max(s0, s1);
    return clamped_piece(ua, du, 0.0, sa) + clamped_piece(ua, du, sa, sb) +
           clamped_piece(ua, du, sb, 1.0);
}

float pixel_contribution(float4 seg, float weight, float px, float py) {
    float xa = seg.x;
    float ya = seg.y;
    float xb = seg.z;
    float yb = seg.w;
    float sgn = weight;
    if (xa == xb) {
        return 0.0;
    }
    if (xa > xb) {
        float tx = xa; xa = xb; xb = tx;
        float ty = ya; ya = yb; yb = ty;
        sgn = -sgn;
    }
    float l = max(px, xa);
    float r = min(px + 1.0, xb);
    if (r <= l) {
        return 0.0;
    }
    float slope = (yb - ya) / (xb - xa);
    float ul = ya + (l - xa) * slope - py;
    float ur = ya + (r - xa) * slope - py;
    float w = r - l;
    float covered = w * (1.0 - clamped_integral(ul, ur));
    return -covered * sgn;
}

float4 ps_coverage(VSOut input) : SV_Target {
    float2 pix = floor(input.pos.xy);
    float c = pixel_contribution(input.seg, input.refw.y, pix.x, pix.y);
    return float4(c, 0.0, 0.0, 0.0);
}
)";

// ----------------------------------------------------------------------------
// Cover pass: one instance per draw element (coverage tile, rect, glyph,
// image). Computes the coverage, the clip masks and the paint color, and
// blends the result into the render target (premultiplied alpha).
// ----------------------------------------------------------------------------
constexpr const char* COVER_SHADER = R"(
#define TYPE_COVERAGE 0
#define TYPE_RECT 1
#define TYPE_GLYPH 2
#define TYPE_IMAGE 3

cbuffer CoverParams : register(b0) {
    float2 targetSize;
    float2 glyphPageSize;
};

Texture2D<float> coverageAtlas : register(t0);
Texture2D<float> glyphAtlas : register(t1);
Texture2D<float4> imageTex : register(t2);
SamplerState linearSampler : register(s0);
SamplerState pointSampler : register(s1);

struct VSIn {
    uint vid : SV_VertexID;
    float4 quad : QUAD;        // rect x0,y0,x1,y1 | image: origin.xy, axisX.xy
    float4 quad2 : QUADB;      // image: axisY.xy
    float4 tex : TEXINFO;      // coverage: atlas offset, rule | glyph: atlas x,y | image: u0,v0,u1,v1
    float4 params : PARAMS;    // type, paint type, image mode, smooth
    float4 color0 : COLORA;
    float4 color1 : COLORB;
    float4 paint : PAINT;      // gradient points (p0.xy, p1.xy) or (center.xy, r0, r1)
    float4 scissor : SCISSOR;  // x0,y0,x1,y1
    float4 clip0Rect : CLIPRECTA;
    float4 clip0Info : CLIPINFOA; // atlas offset xy, rule, invert (enabled if rect valid)
    float4 clip1Rect : CLIPRECTB;
    float4 clip1Info : CLIPINFOB;
};

struct VSOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float4 quad : QUAD;
    nointerpolation float4 tex : TEXINFO;
    nointerpolation float4 params : PARAMS;
    nointerpolation float4 color0 : COLORA;
    nointerpolation float4 color1 : COLORB;
    nointerpolation float4 paint : PAINT;
    nointerpolation float4 scissor : SCISSOR;
    nointerpolation float4 clip0Rect : CLIPRECTA;
    nointerpolation float4 clip0Info : CLIPINFOA;
    nointerpolation float4 clip1Rect : CLIPRECTB;
    nointerpolation float4 clip1Info : CLIPINFOB;
};

float2 quad_corner(uint vid) {
    float u = (vid == 1 || vid == 3 || vid == 4) ? 1.0 : 0.0;
    float v = (vid == 2 || vid == 4 || vid == 5) ? 1.0 : 0.0;
    return float2(u, v);
}

VSOut vs_cover(VSIn input) {
    VSOut o;
    float2 uv = quad_corner(input.vid);
    int type = (int)(input.params.x + 0.5);
    float2 p;
    if (type == TYPE_IMAGE) {
        p = input.quad.xy + input.quad.zw * uv.x + input.quad2.xy * uv.y;
        o.uv = float2(lerp(input.tex.x, input.tex.z, uv.x), lerp(input.tex.y, input.tex.w, uv.y));
    } else {
        float4 r = input.quad;
        if (type == TYPE_RECT) {
            r = float4(floor(r.xy), ceil(r.zw));
        }
        p = float2(lerp(r.x, r.z, uv.x), lerp(r.y, r.w, uv.y));
        o.uv = uv;
    }
    o.pos = float4(p.x / targetSize.x * 2.0 - 1.0, 1.0 - p.y / targetSize.y * 2.0, 0.0, 1.0);
    o.quad = input.quad;
    o.tex = input.tex;
    o.params = input.params;
    o.color0 = input.color0;
    o.color1 = input.color1;
    o.paint = input.paint;
    o.scissor = input.scissor;
    o.clip0Rect = input.clip0Rect;
    o.clip0Info = input.clip0Info;
    o.clip1Rect = input.clip1Rect;
    o.clip1Info = input.clip1Info;
    return o;
}

float apply_rule(float acc, float rule) {
    float w = abs(acc);
    if (rule < 0.5) {
        return min(1.0, w);
    }
    float m = fmod(w, 2.0);
    return m > 1.0 ? 2.0 - m : m;
}

float clip_mask(float4 rect, float4 info, float2 pix) {
    if (rect.z <= rect.x) {
        return 1.0; // disabled
    }
    float c = 0.0;
    if (pix.x >= rect.x && pix.y >= rect.y && pix.x < rect.z && pix.y < rect.w) {
        int2 ap = int2(pix + info.xy);
        c = apply_rule(coverageAtlas.Load(int3(ap, 0)), info.z);
    }
    return info.w > 0.5 ? 1.0 - c : c;
}

float4 eval_paint(float ptype, float4 c0, float4 c1, float4 pp, float2 pos) {
    if (ptype < 0.5) {
        return c0;
    }
    float t = 0.0;
    if (ptype < 1.5) {
        float2 d = pp.zw - pp.xy;
        float len2 = dot(d, d);
        t = len2 > 0.0 ? dot(pos - pp.xy, d) / len2 : 0.0;
    } else {
        float den = pp.w - pp.z;
        float dist = length(pos - pp.xy);
        t = abs(den) > 1e-6 ? (dist - pp.z) / den : 0.0;
    }
    t = saturate(t);
    return c0 * (1.0 - t) + c1 * t;
}

float4 ps_cover(VSOut input) : SV_Target {
    float2 pix = floor(input.pos.xy);
    float2 center = pix + 0.5;

    // Scissor:
    if (center.x < input.scissor.x || center.y < input.scissor.y ||
        center.x > input.scissor.z || center.y > input.scissor.w) {
        discard;
    }

    int type = (int)(input.params.x + 0.5);
    float cov = 1.0;
    float4 color = float4(0.0, 0.0, 0.0, 0.0);

    if (type == TYPE_IMAGE) {
        float4 texel;
        if (input.params.w > 0.5) {
            texel = imageTex.SampleLevel(linearSampler, input.uv, 0.0);
        } else {
            texel = imageTex.SampleLevel(pointSampler, input.uv, 0.0);
        }
        float4 tint = input.color0;
        int mode = (int)(input.params.z + 0.5);
        if (mode == 1) {
            color = tint * texel.a;
        } else if (mode == 2) {
            color = tint * dot(texel.rgb, float3(0.299, 0.587, 0.114));
        } else {
            color = texel * tint;
        }
    } else {
        if (type == TYPE_COVERAGE) {
            int2 ap = int2(pix + input.tex.xy);
            cov = apply_rule(coverageAtlas.Load(int3(ap, 0)), input.tex.z);
        } else if (type == TYPE_RECT) {
            float4 r = input.quad;
            float cx = min(pix.x + 1.0, r.z) - max(pix.x, r.x);
            float cy = min(pix.y + 1.0, r.w) - max(pix.y, r.y);
            cov = saturate(cx) * saturate(cy);
        } else {
            int2 gp = int2(input.tex.xy + (pix - input.quad.xy));
            cov = glyphAtlas.Load(int3(gp, 0));
        }
        color = eval_paint(input.params.y, input.color0, input.color1, input.paint, center) * cov;
    }

    float clip = clip_mask(input.clip0Rect, input.clip0Info, pix) *
                 clip_mask(input.clip1Rect, input.clip1Info, pix);
    color *= clip;
    if (color.a <= 0.0) {
        discard;
    }
    return color;
}
)";

// ----------------------------------------------------------------------------
// Layer effects: separable gaussian blur of the layer alpha channel and
// composition of the layer (with its shadows) onto the parent target.
// ----------------------------------------------------------------------------
constexpr const char* EFFECT_SHADER = R"(
#define MAX_KERNEL 33
#define MAX_SHADOWS 4

cbuffer EffectParams : register(b0) {
    float2 effTargetSize;
    float2 blurDir;           // (1,0) or (0,1)
    float4 kernelInfo;        // radius, sourceIsLayer (alpha from rgba), unused
    float4 weights[MAX_KERNEL];
    float4 scissor;           // composite area x0,y0,x1,y1
    float4 shadowOffsets[MAX_SHADOWS]; // xy offset, z enabled
    float4 shadowColors[MAX_SHADOWS];  // premultiplied
    float4 layerInfo;         // opacity, numShadows, unused
    float4 clip0Rect;
    float4 clip0Info;
    float4 clip1Rect;
    float4 clip1Info;
};

Texture2D<float4> layerTex : register(t0);
Texture2D<float> blurTex : register(t1);
Texture2D<float> coverageAtlas : register(t2);
SamplerState linearBorderSampler : register(s0);

struct VSOut {
    float4 pos : SV_Position;
};

VSOut vs_fullscreen(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1) ? 3.0 : -1.0, (vid == 2) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    return o;
}

float source_alpha(int2 p) {
    if (p.x < 0 || p.y < 0 || p.x >= (int)effTargetSize.x || p.y >= (int)effTargetSize.y) {
        return 0.0;
    }
    if (kernelInfo.y > 0.5) {
        return layerTex.Load(int3(p, 0)).a;
    }
    return blurTex.Load(int3(p, 0));
}

float4 ps_blur(VSOut input) : SV_Target {
    int2 pix = int2(floor(input.pos.xy));
    int radius = (int)(kernelInfo.x + 0.5);
    int2 dir = int2(blurDir);
    float sum = 0.0;
    for (int i = 0; i < MAX_KERNEL; ++i) {
        int k = i - radius;
        if (k > radius) {
            break;
        }
        sum += source_alpha(pix + dir * k) * weights[i].x;
    }
    return float4(sum, 0.0, 0.0, 0.0);
}

float apply_rule(float acc, float rule) {
    float w = abs(acc);
    if (rule < 0.5) {
        return min(1.0, w);
    }
    float m = fmod(w, 2.0);
    return m > 1.0 ? 2.0 - m : m;
}

float clip_mask(float4 rect, float4 info, float2 pix) {
    if (rect.z <= rect.x) {
        return 1.0;
    }
    float c = 0.0;
    if (pix.x >= rect.x && pix.y >= rect.y && pix.x < rect.z && pix.y < rect.w) {
        int2 ap = int2(pix + info.xy);
        c = apply_rule(coverageAtlas.Load(int3(ap, 0)), info.z);
    }
    return info.w > 0.5 ? 1.0 - c : c;
}

float4 ps_composite(VSOut input) : SV_Target {
    float2 pix = floor(input.pos.xy);
    float2 center = pix + 0.5;
    if (center.x < scissor.x || center.y < scissor.y || center.x > scissor.z || center.y > scissor.w) {
        discard;
    }

    float4 content = layerTex.Load(int3(int2(pix), 0));
    float4 result = content;

    int nshadows = (int)(layerInfo.y + 0.5);
    if (nshadows > 0) {
        float4 shadow = float4(0.0, 0.0, 0.0, 0.0);
        for (int i = MAX_SHADOWS - 1; i >= 0; --i) {
            if (i < nshadows) {
                float2 uv = (center - shadowOffsets[i].xy) / effTargetSize;
                float a = blurTex.SampleLevel(linearBorderSampler, uv, 0.0);
                float4 sc = shadowColors[i] * a;
                shadow = sc + shadow * (1.0 - sc.a);
            }
        }
        result = content + shadow * (1.0 - content.a);
    }

    result *= layerInfo.x;
    result *= clip_mask(clip0Rect, clip0Info, pix) * clip_mask(clip1Rect, clip1Info, pix);
    if (result.a <= 0.0) {
        discard;
    }
    return result;
}
)";

} // namespace nv::dx11vg

#endif
