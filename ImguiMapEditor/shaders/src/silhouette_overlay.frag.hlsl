Texture2D<float> uMaskTex : register(t0, space2);
SamplerState uMaskSampler : register(s0, space2);

cbuffer Uniforms : register(b0, space3) {
    float4 uWashColor;          // straight alpha wash over visible region
    float4 uHatchColor;         // straight alpha 45-degree hatch lines
    float4 uHaloColor;          // dark contrast halo under outline core
    float4 uCoreColor;          // bright silhouette outline core
    int2 uMaskSize;
    float2 uMaskWorldMinPx;     // absolute world px offset (for world-locked hatch)
    float uZoom;
    float uCellScreenPx;
    float uHatchPeriodWorldPx;
    float uHatchWidthPx;
    float uHaloWidthPx;
    float uCoreWidthPx;
    int uSearchRadius;          // effective radius clamped [1..uMaxSearchRadius]
    int uMaxSearchRadius;       // clamped [1..8] (default 4 for full-screen masks)
};

struct PSInput {
    float2 vMaskCell : TEXCOORD0;
    float2 vWorldPx : TEXCOORD1;
};

int fetchBits(int2 cell) {
    if (cell.x < 0 || cell.y < 0 || cell.x >= uMaskSize.x || cell.y >= uMaskSize.y) {
        return 0;
    }
    float2 uv = (float2(cell) + 0.5) / float2(uMaskSize);
    return int(round(uMaskTex.Sample(uMaskSampler, uv).r * 255.0));
}

float distToSegment(float2 p, float2 a, float2 b) {
    float2 ab = b - a;
    float2 ap = p - a;
    float t = clamp(dot(ap, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    return length(ap - ab * t);
}

float4 blendOver(float4 dst, float4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    if (outA <= 1e-5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float3 outRgb = (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA;
    return float4(outRgb, outA);
}

float4 main(PSInput input) : SV_Target0 {
    int2 cell = int2(floor(input.vMaskCell));
    int center = fetchBits(cell);
    // Bit 1 (0x02): foreground occluder -> zero wash, hatch, or halo bleed!
    if ((center & 2) != 0) {
        discard;
    }

    float4 col = float4(0.0, 0.0, 0.0, 0.0);

    // Bit 0 (0x01): visible target pixel -> soft wash + analytic world-locked 45-deg hatch.
    if ((center & 1) != 0) {
        if (uWashColor.a > 0.0) {
            col = blendOver(col, uWashColor);
        }
        float hatchStepScreen = uHatchPeriodWorldPx * uZoom;
        if (uHatchColor.a > 0.0 && hatchStepScreen >= 2.0) {
            float2 wp = uMaskWorldMinPx + input.vWorldPx;
            float d = (wp.x + wp.y) * uZoom;
            float m = d - hatchStepScreen * floor(d / hatchStepScreen);
            if (m < 0.0) {
                m += hatchStepScreen;
            }
            float perpDist = min(m, hatchStepScreen - m) * 0.70710678;
            float halfW = uHatchWidthPx * 0.5;
            float aa = 0.75;
            float cov = 1.0 - smoothstep(max(0.0, halfW - aa), halfW + aa, perpDist);
            if (cov > 0.001) {
                col = blendOver(col, float4(uHatchColor.rgb, uHatchColor.a * cov));
            }
        }
    }

    // Distance to nearest precomputed perimeter edge bit (bits 2..5: T/B/L/R).
    float minEdgeCells = 1e6;
    int maxRadius = (uMaxSearchRadius > 0) ? clamp(uMaxSearchRadius, 1, 8) : 4;
    int searchRadius = clamp(uSearchRadius, 1, maxRadius);
    for (int dy = -searchRadius; dy <= searchRadius; ++dy) {
        for (int dx = -searchRadius; dx <= searchRadius; ++dx) {
            int2 nc = cell + int2(dx, dy);
            int b = fetchBits(nc);
            if ((b & 60) == 0) {
                continue; // fast skip: no edge bits (0x3C)
            }
            float2 fnc = float2(nc);
            if ((b & 4) != 0) { // EDGE_TOP
                minEdgeCells = min(minEdgeCells, distToSegment(input.vMaskCell, fnc, fnc + float2(1.0, 0.0)));
            }
            if ((b & 8) != 0) { // EDGE_BOT
                minEdgeCells = min(minEdgeCells, distToSegment(input.vMaskCell, fnc + float2(0.0, 1.0), fnc + float2(1.0, 1.0)));
            }
            if ((b & 16) != 0) { // EDGE_LEFT
                minEdgeCells = min(minEdgeCells, distToSegment(input.vMaskCell, fnc, fnc + float2(0.0, 1.0)));
            }
            if ((b & 32) != 0) { // EDGE_RIGHT
                minEdgeCells = min(minEdgeCells, distToSegment(input.vMaskCell, fnc + float2(1.0, 0.0), fnc + float2(1.0, 1.0)));
            }
        }
    }

    float distPx = minEdgeCells * uCellScreenPx;
    float halfHalo = uHaloWidthPx * 0.5;
    float halfCore = uCoreWidthPx * 0.5;
    float haloCov = 1.0 - smoothstep(max(0.0, halfHalo - 0.5), halfHalo + 0.5, distPx);
    float coreCov = 1.0 - smoothstep(max(0.0, halfCore - 0.5), halfCore + 0.5, distPx);

    if (haloCov > 0.001 && uHaloColor.a > 0.0) {
        col = blendOver(col, float4(uHaloColor.rgb, uHaloColor.a * haloCov));
    }
    if (coreCov > 0.001 && uCoreColor.a > 0.0) {
        col = blendOver(col, float4(uCoreColor.rgb, uCoreColor.a * coreCov));
    }
    if (col.a <= 0.002) {
        discard;
    }
    return col;
}
