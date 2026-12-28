cbuffer Uniforms : register(b0, space1) {
    float4 uQuadScreenPx;   // x0, y0, x1, y1 in ImGui top-left screen px
    float2 uViewportSizePx; // logical viewport size (or display size)
    float2 uDisplayPosPx;   // ImGui DisplayPos top-left
    float2 uMaskOriginPx;   // mask top-left in screen px (anchor + min * zoom)
    float uCellScreenPx;    // mask cell size in screen px (step * zoom)
    float uStepWorldPx;     // integer mask step in world px
};

struct VSInput {
    float2 aPos : TEXCOORD0;
};

struct VSOutput {
    float2 vMaskCell : TEXCOORD0;
    float2 vWorldPx : TEXCOORD1;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    float2 screenPos = lerp(uQuadScreenPx.xy, uQuadScreenPx.zw, input.aPos);
    output.vMaskCell = (screenPos - uMaskOriginPx) / uCellScreenPx;
    output.vWorldPx = output.vMaskCell * uStepWorldPx;

    float2 rel = screenPos - uDisplayPosPx;
    float ndcX = (rel.x / uViewportSizePx.x) * 2.0 - 1.0;
    float ndcY = 1.0 - (rel.y / uViewportSizePx.y) * 2.0;
    output.Position = float4(ndcX, ndcY, 0.0, 1.0);
    return output;
}
