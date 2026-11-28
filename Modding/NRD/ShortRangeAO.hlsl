#define NRD_NORMAL_ENCODING 2
#define NRD_ROUGHNESS_ENCODING 1
#include "NRD.hlsli"
#include "ScreenSpaceMotion.hlsli"

// Uses the same descriptor and constant layout as the reflection backend.
cbuffer Frame : register(b0) {
    uint2 RectOrigin : packoffset(c0.z);
    uint2 RectSize : packoffset(c1.x);
    float RangeCentimetres : packoffset(c1.w);
    float4 InvDeviceZ : packoffset(c2);
    row_major float4x4 ClipToPrevClip : packoffset(c3);
    float2 CurrentJitterNdc : packoffset(c7.x);
    float NrdWeight : packoffset(c13.w);
};

Texture2D<float> DeviceDepth : register(t2);
Texture2D<float4> SceneNormal : register(t3);
Texture2D<float4> SceneVelocity : register(t5);
Texture2D<float4> Denoised : register(t6);
Texture2D<float> PreparedDepth : register(t14);
RWTexture2D<float4> NrdRadiance : register(u0);
RWTexture2D<float4> NrdNormal : register(u1);
RWTexture2D<float> NrdDepth : register(u2);
RWTexture2D<float4> NrdMotion : register(u3);

#if BENT_NORMAL
RWTexture2DArray<uint> NativeAO : register(u4);

float3 DecodeBentNormal(uint packed) {
    return float3(packed >> 21,(packed >> 10) & 2047,packed & 1023) / float3(2047,2047,1023) * 2 - 1;
}

uint EncodeBentNormal(float3 normal) {
    uint3 quantized = uint3(round(saturate(normal*0.5+0.5)*float3(2047,2047,1023)));
    return (quantized.x << 21) | (quantized.y << 10) | quantized.z;
}
#else
RWTexture2DArray<float> NativeAO : register(u4);
#endif

float3 SurfaceNormal(uint2 pixel) {
    float3 normal = SceneNormal.Load(int3(pixel,0)).xyz * 2 - 1;
    return dot(normal,normal) > 1e-8 ? normalize(normal) : float3(0,0,1);
}

[numthreads(8,8,1)]
void PrepareCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    float z = DeviceDepth.Load(int3(pixel,0));
    float viewZ = z*InvDeviceZ.x + InvDeviceZ.y + rcp(z*InvDeviceZ.z-InvDeviceZ.w);
    if (z <= 0 || !isfinite(viewZ) || viewZ <= 0 || viewZ >= RangeCentimetres) {
        NrdDepth[pixel] = 1e8;
        return;
    }

#if BENT_NORMAL
    float visibility = saturate(length(DecodeBentNormal(NativeAO[uint3(pixel,0)])));
#else
    float visibility = saturate(NativeAO[uint3(pixel,0)]);
#endif
    float2 motion = DecodeScreenMotion(SceneVelocity.Load(int3(pixel,0)).xy,id.xy,RectSize,z,CurrentJitterNdc,ClipToPrevClip);
    // Lumen's resolved visibility has no per-pixel ray distance. Filter it as diffuse radiance.
    NrdRadiance[pixel] = RELAX_FrontEnd_PackRadianceAndHitDist(visibility.xxx,0,true);
    NrdNormal[pixel] = NRD_FrontEnd_PackNormalAndRoughness(SurfaceNormal(pixel),1,0);
    NrdDepth[pixel] = viewZ*0.01;
    NrdMotion[pixel] = float4(motion,0,0);
}

[numthreads(8,8,1)]
void UnpackCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    if (PreparedDepth.Load(int3(pixel,0)) >= RangeCentimetres*0.01) return;
    float visibility = Denoised.Load(int3(pixel,0)).x;
    if (!isfinite(visibility)) return;
    visibility = saturate(visibility);
#if BENT_NORMAL
    float3 original = DecodeBentNormal(NativeAO[uint3(pixel,0)]);
    float lengthSquared = dot(original,original);
    float3 direction = lengthSquared > 0.00001 ? original*rsqrt(lengthSquared) : SurfaceNormal(pixel);
#if BLEND_NATIVE
    visibility = lerp(saturate(sqrt(lengthSquared)),visibility,NrdWeight);
#endif
    NativeAO[uint3(pixel,0)] = EncodeBentNormal(direction*visibility);
#else
#if BLEND_NATIVE
    visibility = lerp(NativeAO[uint3(pixel,0)],visibility,NrdWeight);
#endif
    NativeAO[uint3(pixel,0)] = visibility;
#endif
}
