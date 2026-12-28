struct VSInput {
    float2 aPos : TEXCOORD0;
    float2 aUV : TEXCOORD1;
};

struct VSOutput {
    float2 vUV : TEXCOORD0;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    output.Position = float4(input.aPos, 0.0, 1.0);
    output.vUV = input.aUV;
    return output;
}
