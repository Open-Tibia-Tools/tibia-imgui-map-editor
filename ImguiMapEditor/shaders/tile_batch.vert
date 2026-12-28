#version 330 core
#extension GL_ARB_shader_storage_buffer_object : enable
#extension GL_ARB_shading_language_420pack : enable

// Per-vertex attributes (unit quad)
layout (location = 0) in vec2 aPos;       // 0,0 to 1,1
layout (location = 1) in vec2 aTexCoord;  // 0,0 to 1,1

// Per-instance attributes (TileInstance format, 48B)
layout (location = 2) in vec4 aRect;      // x, y, w, h
layout (location = 3) in uint aSpriteId;  // Sprite ID for LUT lookup
layout (location = 4) in vec4 aTint;      // r, g, b, a
layout (location = 5) in uint aFlags;     // Core::TileRenderFlags
layout (location = 6) in uint aHouseId;   // House ID for GPU house shader

// Sprite LUT entry structure (matches SpriteAtlasLUT::Entry)
struct SpriteLUTEntry {
    vec4 uv;        // u_min, v_min, u_max, v_max
    vec4 meta;      // layer, valid, pad, pad
};

// SSBO path (GL 4.3+)
#if defined(GL_ARB_shader_storage_buffer_object) && defined(GL_ARB_shading_language_420pack)
layout(std430, binding = 0) buffer SpriteLUT {
    SpriteLUTEntry entries[];
};
#endif

// TBO fallback path (GL 3.3)
uniform samplerBuffer uSpriteLUT;
uniform int uUseSSBO;

out vec2 TexCoord;
out vec2 LocalUV;
out vec4 Tint;
flat out vec4 vUVBounds;
flat out float Layer;
flat out float Valid;
flat out uint vFlags;
flat out uint vHouseId;

uniform mat4 uMVP;
uniform vec2 uFloorOffset;

void main() {
    // Transform unit quad to screen position (matches dynamic CPU subtraction order)
    vec2 pos = (aRect.xy - uFloorOffset) + aPos * aRect.zw;
    gl_Position = uMVP * vec4(pos, 0.0, 1.0);

    LocalUV = aTexCoord;
    Tint = aTint;
    vFlags = aFlags;
    vHouseId = aHouseId;

    if ((aFlags & 0xFu) != 0u) {
        TexCoord = aTexCoord;
        vUVBounds = vec4(0.0, 0.0, 1.0, 1.0);
        Layer = 0.0;
        Valid = 1.0;
        return;
    }

    vec4 uvData;
    vec4 metaData;

    if (uUseSSBO == 1) {
#if defined(GL_ARB_shader_storage_buffer_object) && defined(GL_ARB_shading_language_420pack)
        SpriteLUTEntry entry = entries[aSpriteId];
        uvData = entry.uv;
        metaData = entry.meta;
#else
        uvData = vec4(0.0, 0.0, 1.0, 1.0);
        metaData = vec4(0.0, 0.0, 0.0, 0.0);
#endif
    } else {
        int baseIndex = int(aSpriteId) * 2;
        uvData = texelFetch(uSpriteLUT, baseIndex);
        metaData = texelFetch(uSpriteLUT, baseIndex + 1);
    }

    TexCoord = mix(uvData.xy, uvData.zw, aTexCoord);
    vUVBounds = uvData;
    Layer = metaData.x;
    Valid = metaData.y;
}
