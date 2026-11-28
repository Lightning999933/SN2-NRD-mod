#define NRD_NORMAL_ENCODING 2
#define NRD_ROUGHNESS_ENCODING 1
#include "NRD.hlsli"

// Same descriptor and constant-buffer layout as the ARK NRD backend.
cbuffer Frame : register(b0) {
    uint2 RectOrigin : packoffset(c0.z);
    uint2 RectSize : packoffset(c1.x);
    float Exposure : packoffset(c1.z);
    float RangeCentimetres : packoffset(c1.w);
    float4 InvDeviceZ : packoffset(c2);
    row_major float4x4 ClipToPrevClip : packoffset(c3);
    float2 CurrentJitterNdc : packoffset(c7.x);
    float2 PreviousJitterNdc : packoffset(c7.z);
    uint DebugMode : packoffset(c8.x);
    uint HistoryValid : packoffset(c9.x);
    float ConfidenceDepthThreshold : packoffset(c9.z);
    float ConfidenceNormalPower : packoffset(c9.w);
    float ConfidenceRoughnessThreshold : packoffset(c10.x);
    float ConfidenceStrength : packoffset(c10.z);
    float ConfidenceMin : packoffset(c10.w);
    uint2 PreviousRectOrigin : packoffset(c11.x);
    uint2 PreviousRectSize : packoffset(c11.z);
};

Texture2DArray<float3> RawRadiance : register(t0);
Texture2DArray<float> RawHitDistance : register(t1);
Texture2D<float> LayerDepth : register(t2);
Texture2D<float4> LayerNormalRoughness : register(t3);
Texture2D<float> PreviousDepth : register(t9);
Texture2D<float4> PreviousNormal : register(t10);
RWTexture2D<float4> NrdRadiance : register(u0);
RWTexture2D<float4> NrdNormal : register(u1);
RWTexture2D<float> NrdDepth : register(u2);
RWTexture2D<float4> NrdMotion : register(u3);
RWTexture2D<float> NrdConfidence : register(u6);
RWTexture2D<float4> CurrentMaterial : register(u7);

void Prepare(uint3 id, bool useConfidence) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    int3 texel = int3(pixel,0);
    int4 arrayTexel = int4(pixel,0,0);
    float4 surface = LayerNormalRoughness.Load(texel);
    float deviceZ = LayerDepth.Load(texel);
    float viewZ = deviceZ*InvDeviceZ.x + InvDeviceZ.y + rcp(deviceZ*InvDeviceZ.z-InvDeviceZ.w);
    float3 raw = RawRadiance.Load(arrayTexel);
    bool valid = surface.w > 0 && deviceZ > 0 && viewZ > 0 && viewZ < RangeCentimetres &&
                 all(isfinite(raw)) && !all(raw == float3(65024,65024,64512));
    if (!valid) {
        NrdDepth[pixel] = 1e8;
        if (useConfidence || DebugMode == 12) NrdConfidence[pixel] = 0;
        if (useConfidence) CurrentMaterial[pixel] = 0;
        return;
    }

    float roughness = saturate((surface.w*65535 - 1)/65534);
    float3 normal = normalize(surface.xyz*2 - 1);
    // Unreal's front layer supplies no object velocity. Reproject this layer's depth using camera motion.
    float2 uv = (id.xy+0.5) / RectSize;
    float2 ndcToUv = float2(0.5,-0.5);
    float2 currentUv = uv - CurrentJitterNdc*ndcToUv;
    float4 previousClip = mul(float4((currentUv-0.5)/ndcToUv,deviceZ,1),ClipToPrevClip);
    bool projects = previousClip.w > 1e-8 && all(isfinite(previousClip));
    float2 previousUv = projects ? previousClip.xy/previousClip.w*ndcToUv + 0.5 : currentUv;
    float2 motion = previousUv - currentUv;
    float2 previousSample = previousUv + PreviousJitterNdc*ndcToUv;
    float depthMetres = viewZ*0.01;
    float confidence = 0;
    if (useConfidence && HistoryValid && projects && all(previousSample >= 0) && all(previousSample < 1)) {
        uint2 q = PreviousRectOrigin + min(uint2(previousSample*PreviousRectSize),PreviousRectSize-1);
        float priorDepth = PreviousDepth.Load(int3(q,0));
        float ignoredMaterial;
        float4 priorNormal = NRD_FrontEnd_UnpackNormalAndRoughness(PreviousNormal.Load(int3(q,0)),ignoredMaterial);
        float expectedDepth = depthMetres*previousClip.w;
        float relativeError = abs(priorDepth-expectedDepth)/max(expectedDepth,0.01);
        float match = saturate(1-relativeError/ConfidenceDepthThreshold) *
                      pow(saturate(dot(normal,priorNormal.xyz)),ConfidenceNormalPower) *
                      saturate(1-abs(roughness-priorNormal.w)/ConfidenceRoughnessThreshold);
        if (priorDepth > 0 && priorDepth < RangeCentimetres*0.01)
            confidence = lerp(1,max(match,ConfidenceMin),ConfidenceStrength);
    }
    if (useConfidence || DebugMode == 12) NrdConfidence[pixel] = useConfidence ? confidence : 1;
    if (useConfidence) CurrentMaterial[pixel] = 0;

    float hitMetres = RawHitDistance.Load(arrayTexel)*0.01;
    hitMetres = isfinite(hitMetres) ? clamp(hitMetres,0,NRD_FP16_MAX) : NRD_FP16_MAX;
    NrdRadiance[pixel] = RELAX_FrontEnd_PackRadianceAndHitDist(raw/max(Exposure,1e-6),hitMetres,true);
    NrdNormal[pixel] = NRD_FrontEnd_PackNormalAndRoughness(normal,roughness,0);
    NrdDepth[pixel] = depthMetres;
    NrdMotion[pixel] = float4(motion,0,0);
}

[numthreads(8,8,1)]
void PrepareCS(uint3 id : SV_DispatchThreadID) { Prepare(id,true); }

[numthreads(8,8,1)]
void PrepareNoConfidenceCS(uint3 id : SV_DispatchThreadID) { Prepare(id,false); }
