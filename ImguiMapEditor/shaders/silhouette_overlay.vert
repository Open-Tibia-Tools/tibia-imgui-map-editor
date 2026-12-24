#version 330 core

// Static unit quad vertices: (0,0), (1,0), (1,1), (0,1)
layout (location = 0) in vec2 aPos;

uniform vec4 uQuadScreenPx;   // x0, y0, x1, y1 in ImGui top-left screen px
uniform vec2 uViewportSizePx; // logical viewport size (or display size)
uniform vec2 uDisplayPosPx;   // ImGui DisplayPos top-left
uniform vec2 uMaskOriginPx;   // mask top-left in screen px (anchor + min * zoom)
uniform float uCellScreenPx;  // mask cell size in screen px (step * zoom)
uniform float uStepWorldPx;   // integer mask step in world px

out vec2 vMaskCell;
out vec2 vWorldPx;

void main() {
    vec2 screenPos = mix(uQuadScreenPx.xy, uQuadScreenPx.zw, aPos);
    vMaskCell = (screenPos - uMaskOriginPx) / uCellScreenPx;
    vWorldPx = vMaskCell * uStepWorldPx;

    vec2 rel = screenPos - uDisplayPosPx;
    float ndcX = (rel.x / uViewportSizePx.x) * 2.0 - 1.0;
    float ndcY = 1.0 - (rel.y / uViewportSizePx.y) * 2.0;
    gl_Position = vec4(ndcX, ndcY, 0.0, 1.0);
}
