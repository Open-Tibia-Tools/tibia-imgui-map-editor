cbuffer Uniforms : register(b0, space1) {
    float4 uQuadScreenPx;       // x0, y0, x1, y1 in ImGui top-left screen px
    float2 uViewportSizePx;     // logical display size
    float2 uDisplayPosPx;       // ImGui DisplayPos top-left
    float2 uRefTileScreenPx;    // screen px of (uPageMinChunk * 32 + uMaskOriginTile) on this floor
    float uTileScreenPx;        // TILE_SIZE * zoom
    float _pad0;
};

struct VSInput {
    float2 aPos : TEXCOORD0;
};

struct VSOutput {
    float2 vLocalTile : TEXCOORD0;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    float2 screenPos = lerp(uQuadScreenPx.xy, uQuadScreenPx.zw, input.aPos);
    output.vLocalTile = (screenPos - uRefTileScreenPx) / max(uTileScreenPx, 1e-5);

    float2 rel = screenPos - uDisplayPosPx;
    float ndcX = (rel.x / uViewportSizePx.x) * 2.0 - 1.0;
    float ndcY = 1.0 - (rel.y / uViewportSizePx.y) * 2.0;
    output.Position = float4(ndcX, ndcY, 0.0, 1.0);
    return output;
}
