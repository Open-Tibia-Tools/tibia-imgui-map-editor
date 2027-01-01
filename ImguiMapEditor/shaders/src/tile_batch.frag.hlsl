#include "tile_indicators.hlsli"

Texture2DArray<float4> uTextureArray : register(t0, space2);
SamplerState uTextureSampler : register(s0, space2);

cbuffer Uniforms : register(b0, space3) {
    float4 uGlobalTint;
    float4 uPlaceholderColor;
    int uShowTechnicalItems;
    int uShowInvalidTiles;
    int uShowInvalidZones;
    int uShowHouses;
    int uExtHouseShader;
    uint uCurrentHouseId;
    int uShowBlocking;
    int uExtPathingShader;
    int uShowTowns;
    int3 _pad0;
};

struct PSInput {
    float2 TexCoord : TEXCOORD0;
    float2 LocalUV : TEXCOORD1;
    float4 Tint : TEXCOORD2;
    nointerpolation float4 vUVBounds : TEXCOORD3;
    nointerpolation float Layer : TEXCOORD4;
    nointerpolation float Valid : TEXCOORD5;
    nointerpolation uint vFlags : TEXCOORD6;
    nointerpolation uint vHouseId : TEXCOORD7;
};

float4 main(PSInput input) : SV_Target0 {
    float2 gradX = ddx(input.TexCoord);
    float2 gradY = ddy(input.TexCoord);

    uint indType = input.vFlags & 0xFu;
    if (indType != 0u) {
        float4 indColor;
        uint indStatus = evaluateTileIndicator(
            input.LocalUV,
            indType,
            uShowHouses,
            uShowTowns,
            uShowTechnicalItems,
            uShowInvalidTiles,
            uShowInvalidZones,
            indColor);
        if (indStatus == INDICATOR_DISCARD) {
            discard;
        }
        if (indStatus == INDICATOR_OK) {
            float4 finalInd = indColor * input.Tint * uGlobalTint;
            if (finalInd.a < 0.01) {
                discard;
            }
            return finalInd;
        }
    }

    if (input.Valid < -0.5) {
        discard;
    }

    if (input.Valid < 0.5) {
        float4 placeholder = uPlaceholderColor * input.Tint * uGlobalTint;
        if (placeholder.a < 0.01) {
            discard;
        }
        return placeholder;
    }

    float3 clampedUV = clampToSprite(uTextureArray, float3(input.TexCoord, input.Layer), input.vUVBounds);
    float4 texColor = uTextureArray.SampleGrad(uTextureSampler, clampedUV, gradX, gradY);
    float4 color = texColor * input.Tint * uGlobalTint;
    if (color.a < 0.01) {
        discard;
    }

    return applyHouseAndBlockingWash(
        color,
        input.vFlags,
        input.vHouseId,
        uShowHouses,
        uExtHouseShader,
        uCurrentHouseId,
        uShowBlocking,
        uExtPathingShader);
}
