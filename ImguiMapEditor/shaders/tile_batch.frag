#version 330 core

in vec2 TexCoord;
in vec2 LocalUV;
in vec4 Tint;
flat in vec4 vUVBounds;
flat in float Layer;
flat in float Valid;
flat in uint vFlags;
flat in uint vHouseId;

out vec4 FragColor;

uniform sampler2DArray uTextureArray;
uniform vec4 uGlobalTint;
uniform vec4 uPlaceholderColor;

uniform int uShowTechnicalItems;
uniform int uShowInvalidTiles;
uniform int uShowInvalidZones;
uniform int uShowHouses;
uniform int uExtHouseShader;
uniform uint uCurrentHouseId;
uniform int uShowBlocking;
uniform int uExtPathingShader;
uniform int uShowTowns;

vec3 clampToSprite(vec3 uv, vec4 bounds) {
    vec2 halfTexel = 0.5 / vec2(textureSize(uTextureArray, 0).xy);
    vec2 lo = min(bounds.xy, bounds.zw) + halfTexel;
    vec2 hi = max(bounds.xy, bounds.zw) - halfTexel;
    return vec3(clamp(uv.xy, min(lo, hi), max(lo, hi)), uv.z);
}

bool evaluateTileIndicator(vec2 quadCoord, uint indicatorType, out vec4 outColor) {
    int lx = clamp(int(floor(quadCoord.x * 32.0)), 0, 31);
    int ly = clamp(int(floor(quadCoord.y * 32.0)), 0, 31);
    vec4 zBlack = vec4(0.05, 0.05, 0.07, 0.98);
    vec4 zWash;
    uint inMask[7];

    if (indicatorType == 1u) {
        if (uShowHouses == 0) discard;
        zWash  = vec4(0.00, 1.00, 0.00, 0.50);
        inMask = uint[7](0x00008000u, 0x0001C000u, 0x014C8C80u, 0x01549540u, 0x014495C0u, 0x01849440u, 0x01051580u);
    } else if (indicatorType == 2u) {
        zWash  = vec4(1.00, 0.00, 1.00, 0.50);
        inMask = uint[7](0x00000000u, 0x00000000u, 0x01A266C0u, 0x02A28A20u, 0x02AACA40u, 0x02AAA680u, 0x0294C260u);
    } else if (indicatorType == 3u) {
        if (uShowTowns == 0) discard;
        zWash  = vec4(1.00, 0.85, 0.00, 0.50);
        inMask = uint[7](0x00000100u, 0x00000380u, 0x00689100u, 0x00A8A900u, 0x00AAA900u, 0x00AAA900u, 0x00A51200u);
    } else if (indicatorType == 4u) {
        zWash  = vec4(0.00, 0.65, 1.00, 0.50);
        inMask = uint[7](0x01000000u, 0x03800000u, 0x011A9A20u, 0x012AA220u, 0x012AB2A0u, 0x011B2AA0u, 0x020A3140u);
    } else if (indicatorType == 5u) {
        if (uShowTechnicalItems == 0) discard;
        zWash  = vec4(1.00, 1.00, 0.00, 0.50);
        inMask = uint[7](0x00081000u, 0x00003800u, 0x00699300u, 0x00AA1080u, 0x002B1100u, 0x002A9200u, 0x002B2180u);
    } else if (indicatorType == 6u) {
        if (uShowTechnicalItems == 0) discard;
        zWash  = vec4(0.00, 1.00, 1.00, 0.50);
        inMask = uint[7](0x00140000u, 0x00140000u, 0x0054D100u, 0x00351100u, 0x00359500u, 0x00555500u, 0x00558A00u);
    } else if (indicatorType == 7u) {
        if (uShowTechnicalItems == 0) discard;
        zWash  = vec4(1.00, 0.00, 0.00, 0.50);
        inMask = uint[7](0x00200880u, 0x00200880u, 0x00AC4980u, 0x0062AA80u, 0x0062AA80u, 0x00A2AA80u, 0x00AC4980u);
    } else if (indicatorType == 8u) {
        if (uShowTechnicalItems == 0) discard;
        zWash  = vec4(0.00, 0.85, 1.00, 0.50);
        inMask = uint[7](0x00210500u, 0x00710100u, 0x00236500u, 0x00255500u, 0x00255500u, 0x00256500u, 0x00454500u);
    } else if (indicatorType == 9u) {
        if (uShowInvalidTiles == 0) discard;
        zWash  = vec4(1.00, 0.00, 0.00, 0.50);
        inMask = uint[7](0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u);
    } else if (indicatorType == 10u) {
        if (uShowInvalidTiles == 0) discard;
        zWash  = vec4(1.00, 0.50, 0.00, 0.50);
        inMask = uint[7](0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u);
    } else if (indicatorType == 11u) {
        if (uShowInvalidZones == 0) discard;
        zWash  = vec4(1.00, 0.00, 1.00, 0.50);
        inMask = uint[7](0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u);
    } else if (indicatorType == 12u) {
        zWash  = vec4(1.00, 0.60, 0.00, 0.50);
        inMask = uint[7](0x00000000u, 0x00000000u, 0x0018CC00u, 0x00055400u, 0x00055400u, 0x0004D400u, 0x00185400u);
    } else {
        return false;
    }

    if (lx == 0 || lx == 31 || ly == 0 || ly == 31) {
        outColor = zBlack;
    } else if (lx == 1 || lx == 30 || ly == 1 || ly == 30) {
        float hi = (ly == 1 || lx == 1) ? 0.65 : 0.30;
        float a = (ly == 1 || lx == 1) ? 0.85 : 0.75;
        outColor = vec4(mix(zWash.rgb, vec3(1.0), hi), a);
    } else if (ly >= 11 && ly <= 19 && lx >= 2 && lx <= 29) {
        int row = ly - 12;
        bool isText = (row >= 0 && row < 7) && (((inMask[row] >> lx) & 1u) != 0u);
        if (isText) {
            outColor = vec4(1.0, 1.0, 1.0, 1.0);
        } else {
            bool isOutline = false;
            for (int dy = -1; dy <= 1; ++dy) {
                int r = row + dy;
                if (r >= 0 && r < 7 && (((inMask[r] >> (lx - 1)) & 7u) != 0u)) {
                    isOutline = true;
                    break;
                }
            }
            outColor = isOutline ? zBlack : zWash;
        }
    } else {
        outColor = zWash;
    }
    return true;
}

void main() {
    uint indType = vFlags & 0xFu;
    if (indType != 0u) {
        vec4 indColor;
        if (evaluateTileIndicator(LocalUV, indType, indColor)) {
            FragColor = indColor * Tint * uGlobalTint;
            if (FragColor.a < 0.01) discard;
            return;
        }
    }

    if (Valid < -0.5)
        discard;

    vec4 color;
    if (Valid < 0.5) {
        color = uPlaceholderColor * Tint * uGlobalTint;
        if (color.a < 0.01)
            discard;
        FragColor = color;
        return;
    }

    vec4 texColor = texture(uTextureArray, clampToSprite(vec3(TexCoord, Layer), vUVBounds));
    color = texColor * Tint * uGlobalTint;
    if (color.a < 0.01)
        discard;

    bool isGround = (vFlags & 0x10u) != 0u;
    bool isBorder = (vFlags & 0x20u) != 0u;
    bool isBlocking = (vFlags & 0x40u) != 0u;
    bool isHouse = (vFlags & 0x80u) != 0u;
    bool isSurface = isGround || isBorder;

    if (uShowHouses != 0 && isHouse && vHouseId != 0u && (isSurface || uExtHouseShader != 0)) {
        bool isActive = (uCurrentHouseId != 0u && vHouseId == uCurrentHouseId);
        vec4 zWash = isActive ? vec4(0.22, 0.90, 0.32, 0.38) : vec4(0.20, 0.65, 0.95, 0.34);
        if (isSurface) {
            color.rgb = mix(color.rgb, zWash.rgb, zWash.a);
        } else {
            color.rgb = mix(color.rgb, zWash.rgb * 0.55, min(0.95, zWash.a * 1.40));
        }
    }

    if (uShowBlocking != 0 && isBlocking && (isSurface || uExtPathingShader != 0)) {
        vec4 bWash = vec4(1.00, 0.16, 0.16, 0.36);
        if (isSurface) {
            color.rgb = mix(color.rgb, bWash.rgb, bWash.a);
        } else {
            color.rgb = mix(color.rgb, bWash.rgb * 0.55, min(0.95, bWash.a * 1.40));
        }
    }

    FragColor = color;
}
