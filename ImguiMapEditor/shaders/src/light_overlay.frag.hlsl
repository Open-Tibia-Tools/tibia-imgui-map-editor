Texture2D<float4> uLightTexture : register(t0, space2);
SamplerState uLightSampler : register(s0, space2);

cbuffer Uniforms : register(b0, space3) {
    float2 uUvScale;
    float2 uUvMin;
    float2 uUvMax;
    float2 _pad0;
};

struct PSInput {
    float2 TexCoord : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0 {
    float2 uv = clamp(input.TexCoord * uUvScale, uUvMin, uUvMax);
    return uLightTexture.Sample(uLightSampler, uv);
}
