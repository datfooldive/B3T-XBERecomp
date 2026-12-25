#pragma once
#include <cstdint>
#include <string>

#include "gpu/smaa_shader.h"

namespace gpu {

enum PostAaMode : uint32_t {
    kPostAaNone = 0,
    kPostAaFxaa = 1,
    kPostAaSmaa = 2,
};

enum ScalingFilter : uint32_t {
    kFilterBilinear = 0,
    kFilterNearest = 1,
    kFilterCas = 2,
    kFilterFsr1 = 3,
};

inline uint32_t AaMsaaSamples(uint32_t aa) {
    switch (aa) {
        case 3: return 2;
        case 4: return 4;
        case 5: return 8;
        case 6: return 2;
        case 7: return 4;
        default: return 0;
    }
}

inline uint32_t AaPostMode(uint32_t aa) {
    switch (aa) {
        case 1:
        case 6: return kPostAaFxaa;
        case 2:
        case 7: return kPostAaSmaa;
        default: return kPostAaNone;
    }
}

inline constexpr char kPostProcessHlsl[] = R"hlsl(
cbuffer PostCB : register(b0) {
    float4 metrics;
    float2 dst_size;
    float param0;
    float param1;
};

Texture2D uTex0 : register(t0);
SamplerState sLinear : register(s0);
SamplerState sPoint : register(s1);

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float4 PSCopyPoint(VSOut i) : SV_Target {
    return uTex0.SampleLevel(sPoint, i.uv, 0);
}

float fxaaLuma(float3 rgb) {
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

float4 PSFxaa(VSOut inp) : SV_Target {
    float2 rcp = metrics.xy;
    float2 vUV = inp.uv;
    float4 center = uTex0.SampleLevel(sLinear, vUV, 0);
    float lumaM = fxaaLuma(center.rgb);
    float lumaN = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2(0.0, -rcp.y), 0).rgb);
    float lumaS = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2(0.0,  rcp.y), 0).rgb);
    float lumaW = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x, 0.0), 0).rgb);
    float lumaE = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2( rcp.x, 0.0), 0).rgb);

    float rangeMin = min(lumaM, min(min(lumaN, lumaS), min(lumaW, lumaE)));
    float rangeMax = max(lumaM, max(max(lumaN, lumaS), max(lumaW, lumaE)));
    float range = rangeMax - rangeMin;
    if (range < max(0.0312, rangeMax * 0.125)) {
        return center;
    }

    float lumaNW = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x, -rcp.y), 0).rgb);
    float lumaNE = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2( rcp.x, -rcp.y), 0).rgb);
    float lumaSW = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x,  rcp.y), 0).rgb);
    float lumaSE = fxaaLuma(uTex0.SampleLevel(sLinear, vUV + float2( rcp.x,  rcp.y), 0).rgb);

    float lumaNS = lumaN + lumaS;
    float lumaWE = lumaW + lumaE;
    float subpixRcpRange = 1.0 / range;
    float subpixNSWE = lumaNS + lumaWE;
    float edgeHorz = abs(-2.0 * lumaW + lumaNW + lumaSW) +
                     abs(-2.0 * lumaM + lumaN  + lumaS) * 2.0 +
                     abs(-2.0 * lumaE + lumaNE + lumaSE);
    float edgeVert = abs(-2.0 * lumaN + lumaNW + lumaNE) +
                     abs(-2.0 * lumaM + lumaW  + lumaE) * 2.0 +
                     abs(-2.0 * lumaS + lumaSW + lumaSE);
    bool horzSpan = edgeHorz >= edgeVert;

    float lumaN_or_W = horzSpan ? lumaN : lumaW;
    float lumaS_or_E = horzSpan ? lumaS : lumaE;
    float grad1 = lumaN_or_W - lumaM;
    float grad2 = lumaS_or_E - lumaM;
    bool pairN = abs(grad1) >= abs(grad2);
    float gradScaled = 0.25 * max(abs(grad1), abs(grad2));
    float stepLength = horzSpan ? rcp.y : rcp.x;
    float lumaLocalAvg = 0.5 * ((pairN ? lumaN_or_W : lumaS_or_E) + lumaM);
    if (pairN) stepLength = -stepLength;

    float2 currentUv = vUV;
    if (horzSpan) currentUv.y += stepLength * 0.5;
    else          currentUv.x += stepLength * 0.5;

    float2 offset = horzSpan ? float2(rcp.x, 0.0) : float2(0.0, rcp.y);
    float2 uv1 = currentUv - offset;
    float2 uv2 = currentUv + offset;
    float lumaEnd1 = fxaaLuma(uTex0.SampleLevel(sLinear, uv1, 0).rgb) - lumaLocalAvg;
    float lumaEnd2 = fxaaLuma(uTex0.SampleLevel(sLinear, uv2, 0).rgb) - lumaLocalAvg;
    bool reached1 = abs(lumaEnd1) >= gradScaled;
    bool reached2 = abs(lumaEnd2) >= gradScaled;
    bool reachedBoth = reached1 && reached2;

    static const float steps[10] = {1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0};
    if (!reachedBoth) {
        [unroll]
        for (int k = 0; k < 10; ++k) {
            if (!reached1) {
                uv1 -= offset * steps[k];
                lumaEnd1 = fxaaLuma(uTex0.SampleLevel(sLinear, uv1, 0).rgb) - lumaLocalAvg;
                reached1 = abs(lumaEnd1) >= gradScaled;
            }
            if (!reached2) {
                uv2 += offset * steps[k];
                lumaEnd2 = fxaaLuma(uTex0.SampleLevel(sLinear, uv2, 0).rgb) - lumaLocalAvg;
                reached2 = abs(lumaEnd2) >= gradScaled;
            }
            if (reached1 && reached2) break;
        }
    }

    float dst1 = horzSpan ? (vUV.x - uv1.x) : (vUV.y - uv1.y);
    float dst2 = horzSpan ? (uv2.x - vUV.x) : (uv2.y - vUV.y);
    bool dir1 = dst1 < dst2;
    float dstFinal = min(dst1, dst2);
    float spanLen = dst1 + dst2;
    float pixelOffset = -dstFinal / spanLen + 0.5;
    bool isLumaMSmaller = lumaM < lumaLocalAvg;
    bool goodSpan = ((dir1 ? lumaEnd1 : lumaEnd2) < 0.0) != isLumaMSmaller;
    float finalOffset = goodSpan ? pixelOffset : 0.0;

    float lumaAvg = (1.0 / 12.0) * (2.0 * subpixNSWE + lumaNW + lumaNE + lumaSW + lumaSE);
    float subpixA = saturate(abs(lumaAvg - lumaM) * subpixRcpRange);
    float subpixB = (-2.0 * subpixA + 3.0) * subpixA * subpixA;
    float subpixOff = subpixB * subpixB * 0.75;
    finalOffset = max(finalOffset, subpixOff);

    float2 finalUv = vUV;
    if (horzSpan) finalUv.y += finalOffset * stepLength;
    else          finalUv.x += finalOffset * stepLength;
    return float4(uTex0.SampleLevel(sLinear, finalUv, 0).rgb, center.a);
}

float4 PSCas(VSOut inp) : SV_Target {
    float2 rcp = metrics.xy;
    float2 vUV = inp.uv;
    float3 a = uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x, -rcp.y), 0).rgb;
    float3 b = uTex0.SampleLevel(sLinear, vUV + float2(   0.0, -rcp.y), 0).rgb;
    float3 c = uTex0.SampleLevel(sLinear, vUV + float2( rcp.x, -rcp.y), 0).rgb;
    float3 d = uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x,    0.0), 0).rgb;
    float3 e = uTex0.SampleLevel(sLinear, vUV, 0).rgb;
    float3 f = uTex0.SampleLevel(sLinear, vUV + float2( rcp.x,    0.0), 0).rgb;
    float3 g = uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x,  rcp.y), 0).rgb;
    float3 h = uTex0.SampleLevel(sLinear, vUV + float2(   0.0,  rcp.y), 0).rgb;
    float3 i = uTex0.SampleLevel(sLinear, vUV + float2( rcp.x,  rcp.y), 0).rgb;

    float3 mnRGB = min(min(min(d, e), min(f, b)), h);
    float3 mnRGB2 = min(mnRGB, min(min(a, c), min(g, i)));
    mnRGB += mnRGB2;

    float3 mxRGB = max(max(max(d, e), max(f, b)), h);
    float3 mxRGB2 = max(mxRGB, max(max(a, c), max(g, i)));
    mxRGB += mxRGB2;

    float3 rcpMRGB = 1.0 / max(mxRGB, 1e-5);
    float3 ampRGB = saturate(min(mnRGB, 2.0 - mxRGB) * rcpMRGB);
    ampRGB = sqrt(ampRGB);

    float sharpness = saturate(param0);
    float peak = -1.0 / lerp(8.0, 5.0, sharpness);
    float3 wRGB = ampRGB * peak;
    float3 rcpWeight = 1.0 / (1.0 + 4.0 * wRGB);
    float3 col = saturate(((b + d + f + h) * wRGB + e) * rcpWeight);
    return float4(col, 1.0);
}

float fsrLuma(float3 c) {
    return c.g * 0.5 + (c.r + c.b) * 0.25;
}

void fsrEasuSet(inout float2 dir, inout float len, float2 pp, bool biS, bool biT, bool biU, bool biV,
                float lA, float lB, float lC, float lD, float lE) {
    float w = 0.0;
    if (biS) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT) w = pp.x * (1.0 - pp.y);
    if (biU) w = (1.0 - pp.x) * pp.y;
    if (biV) w = pp.x * pp.y;

    float dc = lD - lC;
    float cb = lC - lB;
    float lenX = max(abs(dc), abs(cb));
    lenX = lenX > 1e-5 ? (1.0 / lenX) : 0.0;
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = saturate(abs(dirX) * lenX);
    lenX *= lenX;
    len += lenX * w;

    float ec = lE - lC;
    float ca = lC - lA;
    float lenY = max(abs(ec), abs(ca));
    lenY = lenY > 1e-5 ? (1.0 / lenY) : 0.0;
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = saturate(abs(dirY) * lenY);
    lenY *= lenY;
    len += lenY * w;
}

void fsrEasuTap(inout float3 aC, inout float aW, float2 off, float2 dir, float2 len, float lob, float clp, float3 c) {
    float2 v;
    v.x = (off.x * dir.x) + (off.y * dir.y);
    v.y = (off.x * (-dir.y)) + (off.y * dir.x);
    v *= len;
    float d2 = min(dot(v, v), clp);
    float wB = (2.0 / 5.0) * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB;
    wA *= wA;
    wB = (25.0 / 16.0) * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w;
    aW += w;
}

float4 PSFsrEasu(VSOut inp) : SV_Target {
    float2 srcSize = metrics.zw;
    float2 rcp = metrics.xy;
    float2 pp = inp.uv * srcSize - 0.5;
    float2 fp = floor(pp);
    pp -= fp;

    float2 p0 = (fp + 0.5) * rcp;
    float3 b = uTex0.SampleLevel(sLinear, p0 + float2( 0.0, -rcp.y), 0).rgb;
    float3 c = uTex0.SampleLevel(sLinear, p0 + float2( rcp.x, -rcp.y), 0).rgb;
    float3 e = uTex0.SampleLevel(sLinear, p0 + float2(-rcp.x,  0.0), 0).rgb;
    float3 f = uTex0.SampleLevel(sLinear, p0, 0).rgb;
    float3 g = uTex0.SampleLevel(sLinear, p0 + float2( rcp.x,  0.0), 0).rgb;
    float3 h = uTex0.SampleLevel(sLinear, p0 + float2( 2.0 * rcp.x,  0.0), 0).rgb;
    float3 i = uTex0.SampleLevel(sLinear, p0 + float2(-rcp.x,  rcp.y), 0).rgb;
    float3 j = uTex0.SampleLevel(sLinear, p0 + float2( 0.0,  rcp.y), 0).rgb;
    float3 k = uTex0.SampleLevel(sLinear, p0 + float2( rcp.x,  rcp.y), 0).rgb;
    float3 l = uTex0.SampleLevel(sLinear, p0 + float2( 2.0 * rcp.x,  rcp.y), 0).rgb;
    float3 n = uTex0.SampleLevel(sLinear, p0 + float2( 0.0,  2.0 * rcp.y), 0).rgb;
    float3 o = uTex0.SampleLevel(sLinear, p0 + float2( rcp.x,  2.0 * rcp.y), 0).rgb;

    float bL = fsrLuma(b), cL = fsrLuma(c);
    float eL = fsrLuma(e), fL = fsrLuma(f), gL = fsrLuma(g), hL = fsrLuma(h);
    float iL = fsrLuma(i), jL = fsrLuma(j), kL = fsrLuma(k), lL = fsrLuma(l);
    float nL = fsrLuma(n), oL = fsrLuma(o);

    float2 dir = float2(0.0, 0.0);
    float len = 0.0;
    fsrEasuSet(dir, len, pp, true,  false, false, false, bL, eL, fL, gL, jL);
    fsrEasuSet(dir, len, pp, false, true,  false, false, cL, fL, gL, hL, kL);
    fsrEasuSet(dir, len, pp, false, false, true,  false, fL, iL, jL, kL, nL);
    fsrEasuSet(dir, len, pp, false, false, false, true,  gL, jL, kL, lL, oL);

    float dirR = dot(dir, dir);
    bool zro = dirR < (1.0 / 32768.0);
    dir = zro ? float2(1.0, 0.0) : (dir * rsqrt(dirR));
    len *= 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;

    float3 min4 = min(min(f, g), min(j, k));
    float3 max4 = max(max(f, g), max(j, k));

    float3 aC = float3(0.0, 0.0, 0.0);
    float aW = 0.0;
    fsrEasuTap(aC, aW, float2( 0.0, -1.0) - pp, dir, len2, lob, clp, b);
    fsrEasuTap(aC, aW, float2( 1.0, -1.0) - pp, dir, len2, lob, clp, c);
    fsrEasuTap(aC, aW, float2(-1.0,  1.0) - pp, dir, len2, lob, clp, i);
    fsrEasuTap(aC, aW, float2( 0.0,  1.0) - pp, dir, len2, lob, clp, j);
    fsrEasuTap(aC, aW, float2( 0.0,  0.0) - pp, dir, len2, lob, clp, f);
    fsrEasuTap(aC, aW, float2(-1.0,  0.0) - pp, dir, len2, lob, clp, e);
    fsrEasuTap(aC, aW, float2( 1.0,  1.0) - pp, dir, len2, lob, clp, k);
    fsrEasuTap(aC, aW, float2( 2.0,  1.0) - pp, dir, len2, lob, clp, l);
    fsrEasuTap(aC, aW, float2( 2.0,  0.0) - pp, dir, len2, lob, clp, h);
    fsrEasuTap(aC, aW, float2( 1.0,  0.0) - pp, dir, len2, lob, clp, g);
    fsrEasuTap(aC, aW, float2( 1.0,  2.0) - pp, dir, len2, lob, clp, o);
    fsrEasuTap(aC, aW, float2( 0.0,  2.0) - pp, dir, len2, lob, clp, n);

    float3 col = clamp(aC / max(aW, 1e-5), min4, max4);
    return float4(col, 1.0);
}

float4 PSFsrRcas(VSOut inp) : SV_Target {
    float2 rcp = metrics.xy;
    float2 vUV = inp.uv;
    float3 b = uTex0.SampleLevel(sLinear, vUV + float2( 0.0, -rcp.y), 0).rgb;
    float3 d = uTex0.SampleLevel(sLinear, vUV + float2(-rcp.x,  0.0), 0).rgb;
    float3 e = uTex0.SampleLevel(sLinear, vUV, 0).rgb;
    float3 f = uTex0.SampleLevel(sLinear, vUV + float2( rcp.x,  0.0), 0).rgb;
    float3 h = uTex0.SampleLevel(sLinear, vUV + float2( 0.0,  rcp.y), 0).rgb;

    float bL = fsrLuma(b), dL = fsrLuma(d), eL = fsrLuma(e), fL = fsrLuma(f), hL = fsrLuma(h);
    float nz = 0.25 * (bL + dL + fL + hL) - eL;
    float mxL = max(max(max(bL, dL), max(fL, hL)), eL);
    float mnL = min(min(min(bL, dL), min(fL, hL)), eL);
    nz = saturate(abs(nz) / max(mxL - mnL, 1e-5));
    nz = -0.5 * nz + 1.0;

    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));
    float3 hitMin = min(mn4, e) / max(4.0 * mx4, 1e-5);
    float3 hitMax = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, -1e-5);
    float3 lobeRGB = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0));
    float sharp = exp2(-clamp(param0, 0.0, 2.0));
    lobe *= sharp * nz;

    float3 col = saturate(((b + d + f + h) * lobe + e) / (4.0 * lobe + 1.0));
    return float4(col, 1.0);
}
)hlsl";

inline constexpr char kSmaaConfig[] = R"hlsl(
cbuffer PostCB : register(b0) {
    float4 metrics;
    float2 dst_size;
    float param0;
    float param1;
};
#define SMAA_RT_METRICS metrics
#define SMAA_CUSTOM_SL
#define SMAA_THRESHOLD 0.05
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
SamplerState LinearSampler : register(s0);
SamplerState PointSampler : register(s1);
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)
#define SMAAGather(tex, coord) tex.Gather(LinearSampler, coord, 0)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
)hlsl";

inline constexpr char kSmaaPasses[] = R"hlsl(
Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
struct SmaaEdgeV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o[3] : TEXCOORD1; };
struct SmaaWeightV { float4 p : SV_Position; float2 uv : TEXCOORD0; float2 pix : TEXCOORD1; float4 o[3] : TEXCOORD2; };
struct SmaaBlendV { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 o : TEXCOORD1; };
float4 smaa_corner(uint id, out float2 uv) {
    uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}
SmaaEdgeV vs_edges(uint id : SV_VertexID) {
    SmaaEdgeV o;
    o.p = smaa_corner(id, o.uv);
    SMAAEdgeDetectionVS(o.uv, o.o);
    return o;
}
SmaaWeightV vs_weights(uint id : SV_VertexID) {
    SmaaWeightV o;
    o.p = smaa_corner(id, o.uv);
    SMAABlendingWeightCalculationVS(o.uv, o.pix, o.o);
    return o;
}
SmaaBlendV vs_blend(uint id : SV_VertexID) {
    SmaaBlendV o;
    o.p = smaa_corner(id, o.uv);
    SMAANeighborhoodBlendingVS(o.uv, o.o);
    return o;
}
float4 smaa_edges(SmaaEdgeV i) : SV_Target { return float4(SMAALumaEdgeDetectionPS(i.uv, i.o, tex0), 0.0, 0.0); }
float4 smaa_weights(SmaaWeightV i) : SV_Target { return SMAABlendingWeightCalculationPS(i.uv, i.pix, i.o, tex0, tex1, tex2, 0); }
float4 smaa_blend(SmaaBlendV i) : SV_Target { return SMAANeighborhoodBlendingPS(i.uv, i.o, tex0, tex1); }
)hlsl";

inline const std::string& SmaaHlslSource() {
    static const std::string src = std::string(kSmaaConfig) + kSmaaHlsl + kSmaaPasses;
    return src;
}

}
