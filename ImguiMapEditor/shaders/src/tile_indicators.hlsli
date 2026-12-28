#ifndef TILE_INDICATORS_HLSLI
#define TILE_INDICATORS_HLSLI

static const uint INDICATOR_OK = 1u;
static const uint INDICATOR_NONE = 0u;
static const uint INDICATOR_DISCARD = 2u;

static const uint kIndicatorMasks[12][7] = {
    // 1: House
    {0x00008000u, 0x0001C000u, 0x014C8C80u, 0x01549540u, 0x014495C0u, 0x01849440u, 0x01051580u},
    // 2: Reserved / Zone
    {0x00000000u, 0x00000000u, 0x01A266C0u, 0x02A28A20u, 0x02AACA40u, 0x02AAA680u, 0x0294C260u},
    // 3: Town
    {0x00000100u, 0x00000380u, 0x00689100u, 0x00A8A900u, 0x00AAA900u, 0x00AAA900u, 0x00A51200u},
    // 4: Waypoint
    {0x01000000u, 0x03800000u, 0x011A9A20u, 0x012AA220u, 0x012AB2A0u, 0x011B2AA0u, 0x020A3140u},
    // 5: Technical 1
    {0x00081000u, 0x00003800u, 0x00699300u, 0x00AA1080u, 0x002B1100u, 0x002A9200u, 0x002B2180u},
    // 6: Technical 2
    {0x00140000u, 0x00140000u, 0x0054D100u, 0x00351100u, 0x00359500u, 0x00555500u, 0x00558A00u},
    // 7: Technical 3
    {0x00200880u, 0x00200880u, 0x00AC4980u, 0x0062AA80u, 0x0062AA80u, 0x00A2AA80u, 0x00AC4980u},
    // 8: Technical 4
    {0x00210500u, 0x00710100u, 0x00236500u, 0x00255500u, 0x00255500u, 0x00256500u, 0x00454500u},
    // 9: Invalid Tile 1
    {0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u},
    // 10: Invalid Tile 2
    {0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u},
    // 11: Invalid Zone
    {0x02280020u, 0x02080000u, 0x0329A9A0u, 0x02AA2AA0u, 0x02AB2AA0u, 0x02AAAAA0u, 0x032B12A0u},
    // 12: NPC Spawn / Special
    {0x00000000u, 0x00000000u, 0x0018CC00u, 0x00055400u, 0x00055400u, 0x0004D400u, 0x00185400u}
};

static const float4 kIndicatorWashes[12] = {
    float4(0.00, 1.00, 0.00, 0.50), // 1
    float4(1.00, 0.00, 1.00, 0.50), // 2
    float4(1.00, 0.85, 0.00, 0.50), // 3
    float4(0.00, 0.65, 1.00, 0.50), // 4
    float4(1.00, 1.00, 0.00, 0.50), // 5
    float4(0.00, 1.00, 1.00, 0.50), // 6
    float4(1.00, 0.00, 0.00, 0.50), // 7
    float4(0.00, 0.85, 1.00, 0.50), // 8
    float4(1.00, 0.00, 0.00, 0.50), // 9
    float4(1.00, 0.50, 0.00, 0.50), // 10
    float4(1.00, 0.00, 1.00, 0.50), // 11
    float4(1.00, 0.60, 0.00, 0.50)  // 12
};

float3 clampToSprite(Texture2DArray<float4> texArray, float3 uv, float4 bounds) {
    uint width = 1u;
    uint height = 1u;
    uint layers = 1u;
    texArray.GetDimensions(width, height, layers);
    float2 halfTexel = 0.5 / float2(float(width), float(height));
    float2 lo = min(bounds.xy, bounds.zw) + halfTexel;
    float2 hi = max(bounds.xy, bounds.zw) - halfTexel;
    return float3(clamp(uv.xy, min(lo, hi), max(lo, hi)), uv.z);
}

uint evaluateTileIndicator(
    float2 quadCoord,
    uint indicatorType,
    int showHouses,
    int showTowns,
    int showTechnicalItems,
    int showInvalidTiles,
    int showInvalidZones,
    out float4 outColor) {
    outColor = float4(0.0, 0.0, 0.0, 0.0);

    if (indicatorType < 1u || indicatorType > 12u) {
        return INDICATOR_NONE;
    }

    if (indicatorType == 1u && showHouses == 0) {
        return INDICATOR_DISCARD;
    }
    if (indicatorType == 3u && showTowns == 0) {
        return INDICATOR_DISCARD;
    }
    if (indicatorType >= 5u && indicatorType <= 8u && showTechnicalItems == 0) {
        return INDICATOR_DISCARD;
    }
    if ((indicatorType == 9u || indicatorType == 10u) && showInvalidTiles == 0) {
        return INDICATOR_DISCARD;
    }
    if (indicatorType == 11u && showInvalidZones == 0) {
        return INDICATOR_DISCARD;
    }

    uint idx = indicatorType - 1u;
    float4 zBlack = float4(0.05, 0.05, 0.07, 0.98);
    float4 zWash = kIndicatorWashes[idx];

    int lx = clamp(int(floor(quadCoord.x * 32.0)), 0, 31);
    int ly = clamp(int(floor(quadCoord.y * 32.0)), 0, 31);

    if (lx == 0 || lx == 31 || ly == 0 || ly == 31) {
        outColor = zBlack;
    } else if (lx == 1 || lx == 30 || ly == 1 || ly == 30) {
        float hi = (ly == 1 || lx == 1) ? 0.65 : 0.30;
        float a = (ly == 1 || lx == 1) ? 0.85 : 0.75;
        outColor = float4(lerp(zWash.rgb, float3(1.0, 1.0, 1.0), hi), a);
    } else if (ly >= 11 && ly <= 19 && lx >= 2 && lx <= 29) {
        int row = ly - 12;
        bool isText = (row >= 0 && row < 7) && (((kIndicatorMasks[idx][row] >> uint(lx)) & 1u) != 0u);
        if (isText) {
            outColor = float4(1.0, 1.0, 1.0, 1.0);
        } else {
            bool isOutline = false;
            for (int dy = -1; dy <= 1; ++dy) {
                int r = row + dy;
                if (r >= 0 && r < 7 && (((kIndicatorMasks[idx][r] >> uint(lx - 1)) & 7u) != 0u)) {
                    isOutline = true;
                    break;
                }
            }
            outColor = isOutline ? zBlack : zWash;
        }
    } else {
        outColor = zWash;
    }

    return INDICATOR_OK;
}

float4 applyHouseAndBlockingWash(
    float4 color,
    uint flags,
    uint houseId,
    int showHouses,
    int extHouseShader,
    uint currentHouseId,
    int showBlocking,
    int extPathingShader) {
    bool isGround = (flags & 0x10u) != 0u;
    bool isBorder = (flags & 0x20u) != 0u;
    bool isBlocking = (flags & 0x40u) != 0u;
    bool isHouse = (flags & 0x80u) != 0u;
    bool isSurface = isGround || isBorder;

    if (showHouses != 0 && isHouse && houseId != 0u && (isSurface || extHouseShader != 0)) {
        bool isActive = (currentHouseId != 0u && houseId == currentHouseId);
        float4 zWash = isActive ? float4(0.22, 0.90, 0.32, 0.38) : float4(0.20, 0.65, 0.95, 0.34);
        if (isSurface) {
            color.rgb = lerp(color.rgb, zWash.rgb, zWash.a);
        } else {
            color.rgb = lerp(color.rgb, zWash.rgb * 0.55, min(0.95, zWash.a * 1.40));
        }
    }

    if (showBlocking != 0 && isBlocking && (isSurface || extPathingShader != 0)) {
        float4 bWash = float4(1.00, 0.16, 0.16, 0.36);
        if (isSurface) {
            color.rgb = lerp(color.rgb, bWash.rgb, bWash.a);
        } else {
            color.rgb = lerp(color.rgb, bWash.rgb * 0.55, min(0.95, bWash.a * 1.40));
        }
    }

    return color;
}

#endif
