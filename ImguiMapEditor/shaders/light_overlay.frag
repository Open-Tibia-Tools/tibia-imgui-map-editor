#version 330 core
in vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D uLightTexture;
uniform vec2 uUvScale;
uniform vec2 uUvMin;
uniform vec2 uUvMax;

void main() {
    vec2 uv = clamp(TexCoord * uUvScale, uUvMin, uUvMax);
    FragColor = texture(uLightTexture, uv);
}
