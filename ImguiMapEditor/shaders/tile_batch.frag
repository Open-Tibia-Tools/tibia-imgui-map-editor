#version 330 core

in vec2 TexCoord;
in vec4 Tint;
flat in vec4 vUVBounds;
flat in float Layer;
flat in float Valid;

out vec4 FragColor;

uniform sampler2DArray uTextureArray;
uniform vec4 uGlobalTint;
uniform vec4 uPlaceholderColor;  // Color for not-yet-loaded sprites

vec3 clampToSprite(vec3 uv, vec4 bounds) {
    vec2 halfTexel = 0.5 / vec2(textureSize(uTextureArray, 0).xy);
    vec2 lo = min(bounds.xy, bounds.zw) + halfTexel;
    vec2 hi = max(bounds.xy, bounds.zw) - halfTexel;
    return vec3(clamp(uv.xy, min(lo, hi), max(lo, hi)), uv.z);
}

void main() {
    // Transparent sentinel (e.g., blank frame of an animated item/creature)
    if (Valid < -0.5)
        discard;

    // Check if sprite is loaded (Valid = 1.0) or placeholder (Valid = 0.0)
    if (Valid < 0.5) {
        // Placeholder: render semi-transparent magenta
        FragColor = uPlaceholderColor * Tint * uGlobalTint;
        if (FragColor.a < 0.01)
            discard;
        return;
    }
    
    // Sample from texture array using clamped UV bounds and layer index
    vec4 texColor = texture(uTextureArray, clampToSprite(vec3(TexCoord, Layer), vUVBounds));
    
    // Apply tint and global tint
    FragColor = texColor * Tint * uGlobalTint;
    
    // Discard fully transparent pixels
    if (FragColor.a < 0.01)
        discard;
}
