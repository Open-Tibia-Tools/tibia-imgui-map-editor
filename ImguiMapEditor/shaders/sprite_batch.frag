#version 330 core

in vec2 TexCoord;
in vec4 Tint;
flat in vec4 vUVBounds;
flat in float Layer;
out vec4 FragColor;

uniform sampler2DArray uTextureArray;
uniform vec4 uGlobalTint;

vec3 clampToSprite(vec3 uv, vec4 bounds) {
    vec2 halfTexel = 0.5 / vec2(textureSize(uTextureArray, 0).xy);
    vec2 lo = min(bounds.xy, bounds.zw) + halfTexel;
    vec2 hi = max(bounds.xy, bounds.zw) - halfTexel;
    return vec3(clamp(uv.xy, min(lo, hi), max(lo, hi)), uv.z);
}

void main() {
    // Sample from texture array using clamped UV bounds and layer index
    vec4 texColor = texture(uTextureArray, clampToSprite(vec3(TexCoord, Layer), vUVBounds));
    
    // Apply tint and global tint
    FragColor = texColor * Tint * uGlobalTint;
    
    // Discard fully transparent pixels
    if (FragColor.a < 0.01)
        discard;
}
