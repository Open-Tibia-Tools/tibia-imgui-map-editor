cbuffer Uniforms : register(b0, space1) {
    float4x4 uMVP;
};

struct VSInput {
    float2 aPos : TEXCOORD0;
    float4 aColor : TEXCOORD1;
};

struct VSOutput {
    float4 vColor : TEXCOORD0;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    output.Position = mul(uMVP, float4(input.aPos, 0.0, 1.0));
    output.vColor = input.aColor;
    return output;
}
