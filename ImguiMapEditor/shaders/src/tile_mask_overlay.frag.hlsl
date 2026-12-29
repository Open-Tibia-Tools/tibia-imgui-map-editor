StructuredBuffer<uint> uChunkPool : register(t0, space2);
StructuredBuffer<uint> uPageTable : register(t1, space2);

cbuffer Uniforms : register(b0, space3) {
    float4 uWashColor;          // straight alpha wash over filled tiles
    float4 uHatchColor;         // straight alpha 45-degree world-locked hatch
    float4 uHaloColor;          // dark contrast halo under outline core (a=0 in Classic)
    float4 uCoreColor;          // bright silhouette/perimeter outline core
    int4 uMapBoundsTiles;       // min_x, min_y, max_x_excl, max_y_excl (disabled if z<=x || w<=y)
    int2 uPageGridSize;         // page table dimensions in chunks (w, h)
    int2 uPageMinChunk;         // top-left chunk of page table in mask coords
    int2 uMaskOriginTile;       // world tile offset ({0,0} world-space; anchor.xy rigid hover)
    uint uPageTableOffset;      // start uint offset in uPageTable for this floor
    uint uPoolSlotCount;        // total allocated 32-uint slots in uChunkPool
    float uTileScreenPx;        // TILE_SIZE * zoom
    float uZoom;                // camera zoom
    float uHatchPeriodWorldPx;  // hatch spacing in world px
    float uHatchWidthPx;        // hatch line width in screen px
    float uHatchPhaseWorldPx;   // pre-reduced world-locked hatch phase at localTile (0,0)
    float uHaloWidthPx;         // halo width in screen px
    float uCoreWidthPx;         // core width in screen px
    float uOutsetPx;            // screen-space outward offset (0 = centered on tile edge)
    int uSearchRadius;          // R clamped in [1..8]
    int _pad0;
    int _pad1;
    int _pad2;
};

struct PSInput {
    float2 vLocalTile : TEXCOORD0;
};

int floorDiv32(int v) {
    return (v >= 0) ? (v >> 5) : -((-v + 31) >> 5);
}

uint fetchPageEntry(int pcx, int pcy) {
    if (pcx < 0 || pcy < 0 || pcx >= uPageGridSize.x || pcy >= uPageGridSize.y) {
        return 0u;
    }
    return uPageTable[uPageTableOffset + uint(pcy * uPageGridSize.x + pcx)];
}

uint fetchChunkRow(int pcx, int pcy, int ly) {
    uint entry = fetchPageEntry(pcx, pcy);
    if (entry == 0u) {
        return 0u;
    }
    if (entry == 0xFFFFFFFFu) {
        return 0xFFFFFFFFu;
    }
    uint slot = entry - 1u;
    if (slot >= uPoolSlotCount) {
        return 0u;
    }
    return uChunkPool[slot * 32u + uint(ly)];
}

uint fetchWindowRow(int ty, int pcx, int localX, int R, int W, uint winMask,
                    int worldTileX, bool boundsActive) {
    int wy = ty + uPageMinChunk.y * 32 + uMaskOriginTile.y;
    if (boundsActive && (wy < uMapBoundsTiles.y || wy >= uMapBoundsTiles.w)) {
        return 0u;
    }

    int pcy = floorDiv32(ty);
    int ly = ty - pcy * 32;
    int startBit = localX - R;

    uint bits = 0u;
    if (startBit >= 0 && startBit + W <= 32) {
        uint rc = fetchChunkRow(pcx, pcy, ly);
        bits = (startBit == 0) ? rc : (rc >> uint(startBit));
    } else if (startBit < 0) {
        uint s = uint(-startBit); // strictly 1..8
        uint rw = fetchChunkRow(pcx - 1, pcy, ly);
        uint rc = fetchChunkRow(pcx, pcy, ly);
        bits = (rw >> (32u - s)) | (rc << s);
    } else {
        uint s = uint(startBit); // strictly 16..30 (W <= 17, startBit + W > 32)
        uint rc = fetchChunkRow(pcx, pcy, ly);
        uint re = fetchChunkRow(pcx + 1, pcy, ly);
        bits = (rc >> s) | (re << (32u - s));
    }
    bits &= winMask;

    if (boundsActive) {
        int wx0 = worldTileX - R;
        int clipLo = clamp(uMapBoundsTiles.x - wx0, 0, W);
        int clipHi = clamp(uMapBoundsTiles.z - wx0, 0, W);
        if (clipHi <= clipLo) {
            return 0u;
        }
        uint span = uint(clipHi - clipLo); // strictly 1..17
        uint bMask = ((1u << span) - 1u) << uint(clipLo);
        bits &= bMask;
    }
    return bits;
}

float4 blendOver(float4 dst, float4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    if (outA <= 1e-5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    float3 outRgb = (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA;
    return float4(outRgb, outA);
}

float4 evaluateInteriorFill(float2 localTile) {
    float4 col = float4(0.0, 0.0, 0.0, 0.0);
    if (uWashColor.a > 0.0) {
        col = blendOver(col, uWashColor);
    }
    float hatchStepScreen = uHatchPeriodWorldPx * uZoom;
    if (uHatchColor.a > 0.0 && hatchStepScreen >= 2.0) {
        float d = (uHatchPhaseWorldPx + (localTile.x + localTile.y) * 32.0) * uZoom;
        float m = d - hatchStepScreen * floor(d / hatchStepScreen);
        if (m < 0.0) {
            m += hatchStepScreen;
        }
        float perpDist = min(m, hatchStepScreen - m) * 0.70710678;
        float halfW = uHatchWidthPx * 0.5;
        float aa = 0.75;
        float cov = 1.0 - smoothstep(max(0.0, halfW - aa), halfW + aa, perpDist);
        if (cov > 0.001) {
            col = blendOver(col, float4(uHatchColor.rgb, uHatchColor.a * cov));
        }
    }
    return col;
}

float4 main(PSInput input) : SV_Target0 {
    float2 pos = input.vLocalTile;
    int2 tile = int2(floor(pos));
    float2 fracPos = pos - float2(tile);

    int pcx = floorDiv32(tile.x);
    int pcy = floorDiv32(tile.y);
    int localX = tile.x - pcx * 32;
    int localY = tile.y - pcy * 32;

    int R = clamp(uSearchRadius, 1, 8);
    int W = 2 * R + 1;
    uint winMask = (1u << uint(W)) - 1u;
    bool boundsActive =
        (uMapBoundsTiles.z > uMapBoundsTiles.x) &&
        (uMapBoundsTiles.w > uMapBoundsTiles.y);

    int2 worldTile = tile + uPageMinChunk * 32 + uMaskOriginTile;

    // Chunk-seam & map-bounds guarded O(1) fast-path: never clips halos across
    // 32-tile chunk borders or map boundaries.
    bool safeChunkInterior =
        (localX >= R) && (localX < (32 - R)) &&
        (localY >= R) && (localY < (32 - R));
    if (safeChunkInterior) {
        uint centerEntry = fetchPageEntry(pcx, pcy);
        if (centerEntry == 0u) {
            discard;
        }
        bool safeMapInterior =
            !boundsActive ||
            (worldTile.x - R >= uMapBoundsTiles.x &&
             worldTile.x + R < uMapBoundsTiles.z &&
             worldTile.y - R >= uMapBoundsTiles.y &&
             worldTile.y + R < uMapBoundsTiles.w);
        if (centerEntry == 0xFFFFFFFFu && safeMapInterior) {
            float4 solidCol = evaluateInteriorFill(pos);
            if (solidCol.a <= 0.002) {
                discard;
            }
            return solidCol;
        }
    }

    uint centerRow = fetchWindowRow(tile.y, pcx, localX, R, W, winMask,
                                    worldTile.x, boundsActive);
    bool inside = ((centerRow >> uint(R)) & 1u) != 0u;

    uint leftMask = (1u << uint(R)) - 1u;
    uint rightMask = winMask & ~((1u << uint(R + 1)) - 1u);
    uint centerBitMask = 1u << uint(R);

    uint orAll = 0u;
    uint andAll = winMask;
    float minDistSq = 1e12;

    for (int dy = -R; dy <= R; ++dy) {
        uint row = (dy == 0)
                       ? centerRow
                       : fetchWindowRow(tile.y + dy, pcx, localX, R, W, winMask,
                                        worldTile.x, boundsActive);
        orAll |= row;
        andAll &= row;

        uint targetBits = inside ? ((~row) & winMask) : row;
        if (targetBits == 0u) {
            continue;
        }

        float distY = max(max(float(dy) - fracPos.y, fracPos.y - float(dy + 1)), 0.0);
        float distX = 1e6;
        if ((targetBits & centerBitMask) != 0u) {
            distX = 0.0;
        } else {
            uint leftBits = targetBits & leftMask;
            if (leftBits != 0u) {
                int b = int(firstbithigh(leftBits));
                int dx = b - R;
                distX = min(distX, fracPos.x - float(dx + 1));
            }
            uint rightBits = targetBits & rightMask;
            if (rightBits != 0u) {
                int b = int(firstbitlow(rightBits));
                int dx = b - R;
                distX = min(distX, float(dx) - fracPos.x);
            }
        }
        minDistSq = min(minDistSq, distX * distX + distY * distY);
    }

    if (orAll == 0u) {
        discard;
    }

    float4 col = inside ? evaluateInteriorFill(pos) : float4(0.0, 0.0, 0.0, 0.0);

    if (andAll != winMask && minDistSq < 1e11) {
        float distTiles = sqrt(minDistSq);
        float sdPx = (inside ? -distTiles : distTiles) * uTileScreenPx;
        float strokeDistPx = abs(sdPx - uOutsetPx);

        float halfHalo = uHaloWidthPx * 0.5;
        float halfCore = uCoreWidthPx * 0.5;
        if (uHaloWidthPx > 0.0 && uHaloColor.a > 0.0) {
            float haloCov =
                1.0 - smoothstep(max(0.0, halfHalo - 0.5), halfHalo + 0.5, strokeDistPx);
            if (haloCov > 0.001) {
                col = blendOver(col, float4(uHaloColor.rgb, uHaloColor.a * haloCov));
            }
        }
        if (uCoreWidthPx > 0.0 && uCoreColor.a > 0.0) {
            float coreCov =
                1.0 - smoothstep(max(0.0, halfCore - 0.5), halfCore + 0.5, strokeDistPx);
            if (coreCov > 0.001) {
                col = blendOver(col, float4(uCoreColor.rgb, uCoreColor.a * coreCov));
            }
        }
    }

    if (col.a <= 0.002) {
        discard;
    }
    return col;
}
