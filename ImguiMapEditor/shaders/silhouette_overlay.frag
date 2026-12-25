#version 330 core

in vec2 vMaskCell;
in vec2 vWorldPx;

out vec4 FragColor;

uniform sampler2D uMaskTex;
uniform ivec2 uMaskSize;
uniform float uZoom;
uniform float uCellScreenPx;
uniform vec2 uMaskWorldMinPx;     // absolute world px offset (for world-locked hatch)
uniform vec4 uWashColor;          // straight alpha wash over visible region
uniform vec4 uHatchColor;         // straight alpha 45-degree hatch lines
uniform float uHatchPeriodWorldPx;
uniform float uHatchWidthPx;
uniform vec4 uHaloColor;          // dark contrast halo under outline core
uniform vec4 uCoreColor;          // bright silhouette outline core
uniform float uHaloWidthPx;
uniform float uCoreWidthPx;
uniform int uSearchRadius;        // effective radius clamped [1..uMaxSearchRadius]
uniform int uMaxSearchRadius;     // clamped [1..8] (default 4 for full-screen masks)

int fetchBits(ivec2 cell) {
    if (cell.x < 0 || cell.y < 0 || cell.x >= uMaskSize.x || cell.y >= uMaskSize.y) {
        return 0;
    }
    return int(round(texelFetch(uMaskTex, cell, 0).r * 255.0));
}

float distToSegment(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    vec2 ap = p - a;
    float t = clamp(dot(ap, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    return length(ap - ab * t);
}

vec4 blendOver(vec4 dst, vec4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    if (outA <= 1e-5) return vec4(0.0);
    vec3 outRgb = (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA;
    return vec4(outRgb, outA);
}

void main() {
    ivec2 cell = ivec2(floor(vMaskCell));
    int center = fetchBits(cell);
    // Bit 1 (0x02): foreground occluder -> zero wash, hatch, or halo bleed!
    if ((center & 2) != 0) {
        discard;
    }

    vec4 col = vec4(0.0);

    // Bit 0 (0x01): visible target pixel -> soft wash + analytic world-locked 45-deg hatch.
    if ((center & 1) != 0) {
        if (uWashColor.a > 0.0) {
            col = blendOver(col, uWashColor);
        }
        float hatchStepScreen = uHatchPeriodWorldPx * uZoom;
        if (uHatchColor.a > 0.0 && hatchStepScreen >= 2.0) {
            vec2 wp = uMaskWorldMinPx + vWorldPx;
            float d = (wp.x + wp.y) * uZoom;
            float m = mod(d, hatchStepScreen);
            if (m < 0.0) m += hatchStepScreen;
            float perpDist = min(m, hatchStepScreen - m) * 0.70710678;
            float halfW = uHatchWidthPx * 0.5;
            float aa = 0.75;
            float cov = 1.0 - smoothstep(max(0.0, halfW - aa), halfW + aa, perpDist);
            if (cov > 0.001) {
                col = blendOver(col, vec4(uHatchColor.rgb, uHatchColor.a * cov));
            }
        }
    }

    // Distance to nearest precomputed perimeter edge bit (bits 2..5: T/B/L/R).
    float minEdgeCells = 1e6;
    int maxRadius = (uMaxSearchRadius > 0) ? clamp(uMaxSearchRadius, 1, 8) : 4;
    int searchRadius = clamp(uSearchRadius, 1, maxRadius);
    for (int dy = -searchRadius; dy <= searchRadius; ++dy) {
        for (int dx = -searchRadius; dx <= searchRadius; ++dx) {
            ivec2 nc = cell + ivec2(dx, dy);
            int b = fetchBits(nc);
            if ((b & 60) == 0) continue; // fast skip: no edge bits (0x3C)
            vec2 fnc = vec2(nc);
            if ((b & 4) != 0) { // EDGE_TOP
                minEdgeCells = min(minEdgeCells, distToSegment(vMaskCell, fnc, fnc + vec2(1.0, 0.0)));
            }
            if ((b & 8) != 0) { // EDGE_BOT
                minEdgeCells = min(minEdgeCells, distToSegment(vMaskCell, fnc + vec2(0.0, 1.0), fnc + vec2(1.0, 1.0)));
            }
            if ((b & 16) != 0) { // EDGE_LEFT
                minEdgeCells = min(minEdgeCells, distToSegment(vMaskCell, fnc, fnc + vec2(0.0, 1.0)));
            }
            if ((b & 32) != 0) { // EDGE_RIGHT
                minEdgeCells = min(minEdgeCells, distToSegment(vMaskCell, fnc + vec2(1.0, 0.0), fnc + vec2(1.0, 1.0)));
            }
        }
    }

    float distPx = minEdgeCells * uCellScreenPx;
    float halfHalo = uHaloWidthPx * 0.5;
    float halfCore = uCoreWidthPx * 0.5;
    float haloCov = 1.0 - smoothstep(max(0.0, halfHalo - 0.5), halfHalo + 0.5, distPx);
    float coreCov = 1.0 - smoothstep(max(0.0, halfCore - 0.5), halfCore + 0.5, distPx);

    if (haloCov > 0.001 && uHaloColor.a > 0.0) {
        col = blendOver(col, vec4(uHaloColor.rgb, uHaloColor.a * haloCov));
    }
    if (coreCov > 0.001 && uCoreColor.a > 0.0) {
        col = blendOver(col, vec4(uCoreColor.rgb, uCoreColor.a * coreCov));
    }
    if (col.a <= 0.002) {
        discard;
    }
    FragColor = col;
}
