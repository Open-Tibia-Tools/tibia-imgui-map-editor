cbuffer Uniforms : register(b0, space1) {
    float4x4 uMVP;
};

struct VSInput {
    float2 aPos : TEXCOORD0;
    float2 aTexCoord : TEXCOORD1;
};

struct VSOutput {
    float2 TexCoord : TEXCOORD0;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    output.Position = mul(uMVP, float4(input.aPos, 0.0, 1.0));
    output.TexCoord = input.aTexCoord;
    return output;
}
