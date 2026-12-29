cbuffer Uniforms : register(b0, space1) {
    float4x4 uProjection;
};

struct VSInput {
    float2 aPos : TEXCOORD0;
    float2 aTexCoord : TEXCOORD1;
};

struct VSOutput {
    float2 vTexCoord : TEXCOORD0;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    output.vTexCoord = input.aTexCoord;
    output.Position = mul(uProjection, float4(input.aPos, 0.0, 1.0));
    return output;
}
