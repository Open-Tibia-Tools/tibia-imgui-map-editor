cbuffer Uniforms : register(b0, space1) {
    float4x4 uMVP;
};

struct VSInput {
    // Per-vertex attributes (unit quad)
    float2 aPos : TEXCOORD0;
    float2 aTexCoord : TEXCOORD1;

    // Per-instance attributes (SpriteInstance format, 64B)
    float4 aRect : TEXCOORD2;
    float4 aUV : TEXCOORD3;
    float4 aTint : TEXCOORD4;
    float aLayer : TEXCOORD5;
    uint aFlags : TEXCOORD6;
    uint aHouseId : TEXCOORD7;
};

struct VSOutput {
    float2 TexCoord : TEXCOORD0;
    float2 LocalUV : TEXCOORD1;
    float4 Tint : TEXCOORD2;
    nointerpolation float4 vUVBounds : TEXCOORD3;
    nointerpolation float Layer : TEXCOORD4;
    nointerpolation uint vFlags : TEXCOORD5;
    nointerpolation uint vHouseId : TEXCOORD6;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    float2 pos = input.aRect.xy + input.aPos * input.aRect.zw;
    output.Position = mul(uMVP, float4(pos, 0.0, 1.0));

    output.LocalUV = input.aTexCoord;
    output.TexCoord = lerp(input.aUV.xy, input.aUV.zw, input.aTexCoord);
    output.vUVBounds = input.aUV;
    output.Tint = input.aTint;
    output.Layer = input.aLayer;
    output.vFlags = input.aFlags;
    output.vHouseId = input.aHouseId;
    return output;
}
