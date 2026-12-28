Texture2D<float> uIndexTex : register(t0, space2);
SamplerState uIndexSampler : register(s0, space2);
Texture2D<float4> uPaletteTex : register(t1, space2);
SamplerState uPaletteSampler : register(s1, space2);

cbuffer Uniforms : register(b0, space3) {
    float4 uSolidColor;
    int uMode;
    int3 _pad0;
};

struct PSInput {
    float2 vTexCoord : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0 {
    if (uMode == 1) {
        return uSolidColor;
    }

    uint idx = uint(round(uIndexTex.Sample(uIndexSampler, input.vTexCoord).r * 255.0));
    if (idx == 0u || idx >= 216u) {
        discard;
    }

    float u = (float(idx) + 0.5) / 256.0;
    return uPaletteTex.Sample(uPaletteSampler, float2(u, 0.5));
}
