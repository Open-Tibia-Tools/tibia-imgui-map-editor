struct PSInput {
    float4 vColor : TEXCOORD0;
};

float4 main(PSInput input) : SV_Target0 {
    return input.vColor;
}
