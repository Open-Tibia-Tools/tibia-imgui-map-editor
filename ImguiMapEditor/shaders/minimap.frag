#version 330 core

in vec2 vTexCoord;

uniform usampler2D uIndexTex;
uniform sampler1D uPaletteTex;
uniform int uMode;
uniform vec4 uSolidColor;

out vec4 FragColor;

void main() {
    if (uMode == 1) {
        FragColor = uSolidColor;
        return;
    }

    uint idx = texture(uIndexTex, vTexCoord).r;
    if (idx == 0u || idx >= 216u) {
        discard;
    }

    float u = (float(idx) + 0.5) / 256.0;
    FragColor = texture(uPaletteTex, u);
}
