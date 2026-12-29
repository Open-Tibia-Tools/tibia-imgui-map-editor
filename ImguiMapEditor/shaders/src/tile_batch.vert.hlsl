struct SpriteLUTEntry {
    float4 uv;   // u_min, v_min, u_max, v_max
    float4 meta; // layer, valid, pad, pad
};

StructuredBuffer<SpriteLUTEntry> entries : register(t0, space0);

cbuffer Uniforms : register(b0, space1) {
    float4x4 uMVP;
    float2 uFloorOffset;
    uint uMaxSprites;
    uint _pad0;
};

struct VSInput {
    // Per-vertex attributes (unit quad)
    float2 aPos : TEXCOORD0;
    float2 aTexCoord : TEXCOORD1;

    // Per-instance attributes (TileInstance format, 32B; aTint unpacked from UBYTE4_NORM)
    float4 aRect : TEXCOORD2;
    uint aSpriteId : TEXCOORD3;
    float4 aTint : TEXCOORD4;
    uint aFlags : TEXCOORD5;
    uint aHouseId : TEXCOORD6;
};

struct VSOutput {
    float2 TexCoord : TEXCOORD0;
    float2 LocalUV : TEXCOORD1;
    float4 Tint : TEXCOORD2;
    nointerpolation float4 vUVBounds : TEXCOORD3;
    nointerpolation float Layer : TEXCOORD4;
    nointerpolation float Valid : TEXCOORD5;
    nointerpolation uint vFlags : TEXCOORD6;
    nointerpolation uint vHouseId : TEXCOORD7;
    float4 Position : SV_Position;
};

VSOutput main(VSInput input) {
    VSOutput output;
    float2 pos = (input.aRect.xy - uFloorOffset) + input.aPos * input.aRect.zw;
    output.Position = mul(uMVP, float4(pos, 0.0, 1.0));

    output.LocalUV = input.aTexCoord;
    output.Tint = input.aTint;
    output.vFlags = input.aFlags;
    output.vHouseId = input.aHouseId;

    if ((input.aFlags & 0xFu) != 0u) {
        output.TexCoord = input.aTexCoord;
        output.vUVBounds = float4(0.0, 0.0, 1.0, 1.0);
        output.Layer = 0.0;
        output.Valid = 1.0;
        return output;
    }

    uint safeId = min(input.aSpriteId, max(uMaxSprites, 1u) - 1u);
    SpriteLUTEntry entry = entries[safeId];

    output.TexCoord = lerp(entry.uv.xy, entry.uv.zw, input.aTexCoord);
    output.vUVBounds = entry.uv;
    output.Layer = entry.meta.x;
    output.Valid = entry.meta.y;
    return output;
}
