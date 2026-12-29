ByteAddressBuffer uPatches : register(t0, space0);
RWByteAddressBuffer uSlabBytes : register(u0, space1);

cbuffer Uniforms : register(b0, space2) {
    uint uPatchOffset;
    uint uPatchCount;
    uint uMaxSlabBytes;
    uint _pad0;
};

[numthreads(64, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID) {
    uint idx = dispatchThreadId.x;
    if (idx >= uPatchCount) {
        return;
    }

    uint2 patchData = uPatches.Load2((uPatchOffset + idx) * 8u);
    uint byteOffset = patchData.x;
    uint spriteId = patchData.y;
    if (byteOffset + 4u <= uMaxSlabBytes) {
        uSlabBytes.Store(byteOffset, spriteId);
    }
}
