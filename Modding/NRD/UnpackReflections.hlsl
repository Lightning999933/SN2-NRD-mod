cbuffer Frame : register(b0) {
    uint2 RectOrigin : packoffset(c0.z);
    uint2 RectSize : packoffset(c1.x);
    float Exposure : packoffset(c1.z);
    float RangeCentimetres : packoffset(c1.w);
    float4 InvDeviceZ : packoffset(c2);
    uint DebugMode : packoffset(c8.x);
    float DebugScale : packoffset(c8.y);
    float DebugExposure : packoffset(c8.z);
    float DebugSplit : packoffset(c8.w);
    float InverseTonemapRange : packoffset(c13.y);
    float IsTranslucentLayer : packoffset(c13.z);
    float NrdWeight : packoffset(c13.w);
};

Texture2DArray<float3> RawRadiance : register(t0);
Texture2DArray<float> RawHitDistance : register(t1);
Texture2D<float> DeviceDepth : register(t2);
Texture2D<float4> Normal : register(t3);
Texture2D<float4> Material : register(t4);
Texture2D<float4> Denoised : register(t6);
Texture2D<float4> Validation : register(t7);
Texture2D<float4> PreparedMotion : register(t8);
Texture2D<float> Confidence : register(t12);
Texture2D<float4> PreparedNormal : register(t13);
Texture2D<float> PreparedDepth : register(t14);
RWTexture2DArray<float4> SpecularAndSecondMoment : register(u4);

float4 PackReflection(float3 radiance) {
    float3 color = min(max(radiance,0),65000);
    float luminance = dot(color,float3(0.2126,0.7152,0.0722));
    float tonemapped = luminance / (1 + luminance * InverseTonemapRange);
    return float4(color,min(tonemapped * tonemapped,65504));
}

[numthreads(8,8,1)]
void UnpackCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    uint3 target = uint3(pixel,0);
    if (PreparedDepth.Load(int3(pixel,0)) >= RangeCentimetres * 0.01) {
#if BLEND_NATIVE
        // Preserve valid native history when NRD has no signal for this pixel.
#else
        SpecularAndSecondMoment[target] = float4(65024,65024,64512,0);
#endif
        return;
    }

    float4 filtered = PackReflection(Denoised.Load(int3(pixel,0)).xyz * Exposure);
#if BLEND_NATIVE
    float4 native = SpecularAndSecondMoment[target];
    if (all(isfinite(native)) && !all(native.rgb == float3(65024,65024,64512)))
        filtered = lerp(native,filtered,NrdWeight);
#endif
    SpecularAndSecondMoment[target] = filtered;
}

float3 DisplayRadiance(float3 radiance) {
    return 1 - exp(-max(radiance,0) * DebugExposure);
}

float DisplayDistance(float metres) {
    return saturate(log2(1 + max(metres,0)) / log2(1 + DebugScale));
}

[numthreads(8,8,1)]
void DebugUnpackCS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= RectSize)) return;
    uint2 pixel = id.xy + RectOrigin;
    int3 texel = int3(pixel,0);
    int4 arrayTexel = int4(pixel,0,0);
    bool valid = PreparedDepth.Load(texel) < RangeCentimetres * 0.01;
    float3 raw = valid ? RawRadiance.Load(arrayTexel) / max(Exposure,1e-6) : 0;
    float3 filtered = valid ? Denoised.Load(texel).xyz : 0;
    float3 color = 0;
    switch (DebugMode) {
        case 1: color = DisplayRadiance(raw); break;
        case 2: color = DisplayRadiance(filtered); break;
        case 3: color = DisplayRadiance(abs(raw-filtered)); break;
        case 4: color = Normal.Load(texel).xyz; break;
        case 5: color = IsTranslucentLayer != 0 ? saturate((Normal.Load(texel).w*65535-1)/65534) : Material.Load(texel).zzz; break;
        case 6: {
            float z = DeviceDepth.Load(texel);
            float depth = z*InvDeviceZ.x + InvDeviceZ.y + rcp(z*InvDeviceZ.z-InvDeviceZ.w);
            color = z > 0 ? DisplayDistance(depth*0.01) : 0;
            break;
        }
        case 7: color = valid ? DisplayDistance(RawHitDistance.Load(arrayTexel)*0.01) : 0; break;
        case 8: color = valid ? float3(saturate(PreparedMotion.Load(texel).xy*DebugScale+0.5),0.5) : 0.5; break;
        case 9: color = valid ? float3(0,1,0) : float3(1,0,0); break;
        case 10: color = DisplayRadiance((id.x+0.5)/RectSize.x < DebugSplit ? raw : filtered); break;
        case 11: color = Validation.Load(texel).xyz; break;
        case 12: {
            float confidence = Confidence.Load(texel);
            color = float3(1-confidence,confidence,0);
            break;
        }
        case 13: {
            // The ARK backend packs the material ID in R10G10B10A2_UNORM alpha.
            uint materialID = uint(round(PreparedNormal.Load(texel).w*3));
            const float3 materialColors[] = {float3(0.35,0.35,0.35),float3(1,0.65,0.05),float3(0.1,0.8,0.1),float3(1,0.1,1)};
            color = DeviceDepth.Load(texel) > 0 ? materialColors[materialID] : 0;
            break;
        }
    }
    SpecularAndSecondMoment[uint3(pixel,0)] = PackReflection(color);
}

// Native temporal work has already populated the target if NRD rejects a frame.
[numthreads(8,8,1)]
void KeepNativeOutputCS(uint3 id : SV_DispatchThreadID) {
}
