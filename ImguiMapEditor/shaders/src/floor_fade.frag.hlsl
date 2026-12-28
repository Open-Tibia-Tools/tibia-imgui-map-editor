Texture2D<float4> uFloorTex : register(t0, space2);
SamplerState uFloorSampler : register(s0, space2);

cbuffer Uniforms : register(b0, space3) {
    float uAlpha;
    float3 _pad0;
};

struct PSInput {
    float2 vUV : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0 {
    float4 c = uFloorTex.Sample(uFloorSampler, input.vUV);
    return float4(c.rgb * uAlpha, c.a * uAlpha);
}
