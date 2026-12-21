#version 330 core

// Per-vertex attributes (unit quad)
layout (location = 0) in vec2 aPos;       // 0,0 to 1,1
layout (location = 1) in vec2 aTexCoord;  // 0,0 to 1,1

// Per-instance attributes (SpriteInstance format, 64B)
layout (location = 2) in vec4 aRect;      // x, y, w, h
layout (location = 3) in vec4 aUV;        // u_min, v_min, u_max, v_max
layout (location = 4) in vec4 aTint;      // r, g, b, a
layout (location = 5) in float aLayer;    // texture array layer
layout (location = 6) in uint aFlags;     // Core::TileRenderFlags
layout (location = 7) in uint aHouseId;   // House ID for GPU house shader

out vec2 TexCoord;
out vec2 LocalUV;
out vec4 Tint;
flat out vec4 vUVBounds;
flat out float Layer;
flat out uint vFlags;
flat out uint vHouseId;

uniform mat4 uMVP;

void main() {
    vec2 pos = aRect.xy + aPos * aRect.zw;
    gl_Position = uMVP * vec4(pos, 0.0, 1.0);

    LocalUV = aTexCoord;
    TexCoord = mix(aUV.xy, aUV.zw, aTexCoord);
    vUVBounds = aUV;
    Tint = aTint;
    Layer = aLayer;
    vFlags = aFlags;
    vHouseId = aHouseId;
}
