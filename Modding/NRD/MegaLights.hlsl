#define NRD_NORMAL_ENCODING 2
#define NRD_ROUGHNESS_ENCODING 1
#include "NRD.hlsli"
#include "ScreenSpaceMotion.hlsli"

cbuffer Frame : register(b0) {
    uint2 RectOrigin : packoffset(c0.z);
    uint2 RectSize : packoffset(c1.x);
    float Exposure : packoffset(c1.z);
    float RangeCentimetres : packoffset(c1.w);
    float4 InvDeviceZ : packoffset(c2);
    row_major float4x4 ClipToPrevClip : packoffset(c3);
    float2 CurrentJitterNdc : packoffset(c7.x);
    float IsSpecular : packoffset(c13.z);
    float NrdWeight : packoffset(c13.w);
};

Texture2D<float3> ResolvedLighting : register(t0);
Texture2D<float> DeviceDepth : register(t2);
Texture2D<float4> SceneNormal : register(t3);
Texture2D<float4> SceneMaterial : register(t4);
Texture2D<float4> SceneVelocity : register(t5);
Texture2D<float4> Denoised : register(t6);
Texture2D<float> PreparedDepth : register(t14);
RWTexture2D<float4> NrdRadiance : register(u0);
RWTexture2D<float4> NrdNormal : register(u1);
RWTexture2D<float> NrdDepth : register(u2);
RWTexture2D<float4> NrdMotion : register(u3);
RWTexture2D<float3> NativeLighting : register(u4);
RWTexture2D<float4> NativeMoments : register(u5);

[numthreads(8,8,1)]
void PrepareCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    int3 texel = int3(pixel,0);
    float3 raw = ResolvedLighting.Load(texel);
    float z = DeviceDepth.Load(texel);
    float viewZ = z*InvDeviceZ.x + InvDeviceZ.y + rcp(z*InvDeviceZ.z-InvDeviceZ.w);
    if (z <= 0 || !isfinite(viewZ) || viewZ <= 0 || viewZ >= RangeCentimetres ||
        !all(isfinite(raw)) || all(raw == float3(65024,65024,64512))) {
        NrdDepth[pixel] = 1e8;
        return;
    }

    float3 normal = SceneNormal.Load(texel).xyz*2 - 1;
    normal = dot(normal,normal) > 1e-8 ? normalize(normal) : float3(0,0,1);
    float roughness = saturate(SceneMaterial.Load(texel).z);
    float2 motion = DecodeScreenMotion(SceneVelocity.Load(texel).xy,id.xy,RectSize,z,CurrentJitterNdc,ClipToPrevClip);
    // MegaLights resolves many visibility samples into one radiance value. This buffer has no ray hit distance.
    NrdRadiance[pixel] = RELAX_FrontEnd_PackRadianceAndHitDist(raw/max(Exposure,1e-6),0,true);
    NrdNormal[pixel] = NRD_FrontEnd_PackNormalAndRoughness(normal,roughness,0);
    NrdDepth[pixel] = viewZ*0.01;
    NrdMotion[pixel] = float4(motion,0,0);
}

[numthreads(8,8,1)]
void UnpackCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    if (PreparedDepth.Load(int3(pixel,0)) >= RangeCentimetres*0.01) return;
    float3 filtered = Denoised.Load(int3(pixel,0)).xyz * Exposure;
    if (!all(isfinite(filtered))) return;
    float3 color = min(max(filtered,0),64000);
    float luminance = dot(color,float3(0.2126,0.7152,0.0722));
    float2 moments = float2(luminance,min(luminance*luminance,65504));
    float4 prior = NativeMoments[pixel];
#if BLEND_NATIVE
    float3 native = NativeLighting[pixel];
    if (all(isfinite(native)) && !all(native == float3(65024,65024,64512))) {
        color = lerp(native,color,NrdWeight);
        float2 nativeMoments = IsSpecular != 0 ? prior.zw : prior.xy;
        if (all(isfinite(nativeMoments))) moments = lerp(nativeMoments,moments,NrdWeight);
    }
#endif
    NativeLighting[pixel] = color;
    NativeMoments[pixel] = IsSpecular != 0 ? float4(prior.xy,moments) : float4(moments,prior.zw);
}
