#pragma once

#include "NrdGpuApi.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace nrdConsole {

// Keep the ARK names, types and defaults alongside Subnautica 2's layer control.
enum Control {
    Enable,
    ResetHistory,
    MaxFrames,
    FastFrames,
    HistoryFixFrames,
    HistoryFixStride,
    HistoryClampSigma,
    PrepassRadius,
    AtrousIterations,
    PhiLuminance,
    LobeAngleFraction,
    RoughnessFraction,
    DepthThreshold,
    MinHitDistanceWeight,
    VarianceBoost,
    AntiFirefly,
    RoughnessEdgeStopping,
    AntilagAcceleration,
    AntilagReset,
    AntilagSpatialSigma,
    AntilagTemporalSigma,
    DisocclusionThreshold,
    Confidence,
    ConfidenceDepthThreshold,
    ConfidenceNormalPower,
    ConfidenceRoughnessThreshold,
    ConfidenceMaterialThreshold,
    ConfidenceStrength,
    ConfidenceMin,
    MaterialIDs,
    MaterialMetalThreshold,
    FirstPersonMaterialID,
    MaterialStrandTweaks,
    StrandThickness,
    Debug,
    DebugScale,
    DebugExposure,
    DebugSplit,
    Translucency,
    AO,
    MegaLights,
    OpaqueWeight,
    TranslucencyWeight,
    AOWeight,
    MegaDiffuseWeight,
    MegaSpecularWeight,
    Count
};

struct ControlSpec {
    const wchar_t* name;
    bool floating;
    double initial;
    const wchar_t* help;
};

inline constexpr std::array<ControlSpec,Count> controls{{
    {L"r.NRD.Enable",false,1,L"Use NRD for supported Lumen signals [0/1]."},
    {L"r.NRD.ResetHistory",false,0,L"History reset generation. Change this integer (1, then 2, etc.) to discard all NRD histories."},
    {L"r.NRD.MaxFrames",false,30,L"Specular main history limit [0..255]. Lower values reduce temporal persistence. Default 30."},
    {L"r.NRD.FastFrames",false,6,L"Fast history limit [0..MaxFrames]. Default 6."},
    {L"r.NRD.HistoryFixFrames",false,3,L"Reconstructed frames after reset [0..3], constrained below FastFrames. Default 3."},
    {L"r.NRD.HistoryFixStride",false,14,L"History reconstruction pixel stride [1..64]. Default 14."},
    {L"r.NRD.HistoryClampSigma",true,2,L"Fast-to-main history clamp sigma [1..3]. Default 2."},
    {L"r.NRD.PrepassRadius",true,50,L"Specular prepass blur radius in pixels [0..100]. Default 50."},
    {L"r.NRD.AtrousIterations",false,5,L"Wavelet spatial-filter iterations [2..8]. Default 5."},
    {L"r.NRD.PhiLuminance",true,1,L"Specular luminance edge-stopping sensitivity [0.01..100]. Default 1."},
    {L"r.NRD.LobeAngleFraction",true,0.5,L"Normal rejection lobe fraction [0.001..1]. Default 0.5."},
    {L"r.NRD.RoughnessFraction",true,0.15,L"Roughness rejection fraction [0.001..1]. Default 0.15."},
    {L"r.NRD.DepthThreshold",true,0.003,L"Spatial depth rejection threshold [0.00001..1]. Default 0.003."},
    {L"r.NRD.MinHitDistanceWeight",true,0.1,L"Minimum ray-hit-distance weight [0.001..0.2]. Default 0.1."},
    {L"r.NRD.VarianceBoost",true,0,L"Extra specular variance on uncertain reprojection [0..10]. Default 0."},
    {L"r.NRD.AntiFirefly",false,0,L"RELAX firefly suppression [0/1]. Default 0."},
    {L"r.NRD.RoughnessEdgeStopping",false,1,L"Roughness edge rejection [0/1]. Default 1."},
    {L"r.NRD.AntilagAcceleration",true,0.3,L"History acceleration on clamping [0..1]. Default 0.3."},
    {L"r.NRD.AntilagReset",true,0.5,L"History reset strength [0..1]. Default 0.5."},
    {L"r.NRD.AntilagSpatialSigma",true,4.5,L"Antilag spatial sigma [0.01..100]. Default 4.5."},
    {L"r.NRD.AntilagTemporalSigma",true,0.5,L"Antilag temporal sigma [0.01..100]. Default 0.5."},
    {L"r.NRD.DisocclusionThreshold",true,0.01,L"Relative depth threshold for disocclusion [0.00001..1]. Default 0.01."},
    {L"r.NRD.Confidence",false,1,L"Supply generated specular history confidence [0/1]. Changing this resets NRD history. Default 1."},
    {L"r.NRD.ConfidenceDepthThreshold",true,0.02,L"Relative previous-depth tolerance [0.001..1]. Default 0.02."},
    {L"r.NRD.ConfidenceNormalPower",true,8,L"World-normal agreement exponent [0.1..64]. Higher rejects normal changes more strongly. Default 8."},
    {L"r.NRD.ConfidenceRoughnessThreshold",true,0.2,L"Absolute roughness-change tolerance [0.001..1]. Default 0.2."},
    {L"r.NRD.ConfidenceMaterialThreshold",true,0.25,L"Metallic/specular change tolerance [0.001..1]. Shading model changes always reject. Default 0.25."},
    {L"r.NRD.ConfidenceStrength",true,1,L"Confidence modulation strength [0..1]. 0 leaves valid continuing pixels at full confidence. Default 1."},
    {L"r.NRD.ConfidenceMin",true,0,L"Confidence floor for valid continuing pixels [0..1], before Strength. Default 0."},
    {L"r.NRD.MaterialIDs",false,1,L"Classify NRD materials: 0 dielectric, 1 metal, 2 foliage/hair, 3 engine-tagged first person. 0 disables classification and material rejection. Default 1."},
    {L"r.NRD.MaterialMetalThreshold",true,0.5,L"Metallic cutoff for NRD material ID 1 [0.01..0.99]. Default 0.5."},
    {L"r.NRD.FirstPersonMaterialID",false,1,L"Use engine first-person material flags only when static lighting is disabled [0/1]. Untagged weapons cannot be identified."},
    {L"r.NRD.MaterialStrandTweaks",false,0,L"Apply NRD's specialized strand handling to foliage/hair ID 2 [0/1]. Experimental for broad leaves. Default 0."},
    {L"r.NRD.StrandThickness",true,0.001,L"Thickness in metres for optional strand handling [0.000001..0.1]. Default 0.001."},
    {L"r.NRD.Debug",false,0,L"NRD reflection-contribution debug: 0 off, 1 raw, 2 denoised, 3 absolute difference, 4 normals, 5 roughness, 6 view depth, 7 hit distance, 8 motion, 9 valid-input mask, 10 raw/denoised split, 11 NRD validation, 12 history confidence, 13 packed material IDs (grey dielectric, gold metal, green foliage/hair, magenta first-person). Requires r.NRD.Enable 1."},
    {L"r.NRD.DebugScale",true,100,L"Distance display maximum in metres (modes 6/7), or motion amplification (8). [0.001..100000]. Default 100."},
    {L"r.NRD.DebugExposure",true,1,L"Display exposure for radiance/difference views [0.0001..10000]. Does not change denoising. Default 1."},
    {L"r.NRD.DebugSplit",true,0.5,L"Split-view boundary [0..1]. Raw on the left, denoised on the right. Default 0.5."},
    {L"r.NRD.Translucency",false,1,L"Use NRD for Lumen front-layer translucent reflections when r.NRD.Enable is on [0/1]."},
    {L"r.NRD.AO",false,1,L"Use NRD for Lumen screen-space short-range AO when r.NRD.Enable is on [0/1]."},
    {L"r.NRD.MegaLights",false,1,L"Use NRD for opaque HWRT MegaLights when r.NRD.Enable is on [0/1]."},
    {L"r.NRD.Opaque.Weight",true,1,L"NRD blend for opaque Lumen reflections [0 native, 1 NRD]."},
    {L"r.NRD.Translucency.Weight",true,1,L"NRD blend for front-layer translucent reflections [0 native, 1 NRD]."},
    {L"r.NRD.AO.Weight",true,1,L"NRD blend for short-range AO [0 native, 1 NRD]."},
    {L"r.NRD.MegaLights.Diffuse.Weight",true,1,L"NRD blend for HWRT MegaLights diffuse lighting [0 native, 1 NRD]."},
    {L"r.NRD.MegaLights.Specular.Weight",true,1,L"NRD blend for HWRT MegaLights specular lighting [0 native, 1 NRD]."},
}};

using Values = std::array<double,Count>;

inline void Apply(const Values& values, bool allowStaticLighting, NrdGpuFrame& frame) {
    const auto integer = [&](Control control) { return static_cast<int>(values[control]); };
    const auto decimal = [&](Control control) { return static_cast<float>(values[control]); };
    auto& relax=frame.relax;
    relax.specularMaxAccumulatedFrameNum=std::clamp(integer(MaxFrames),0,255);
    relax.specularMaxFastAccumulatedFrameNum=std::clamp(integer(FastFrames),0,static_cast<int>(relax.specularMaxAccumulatedFrameNum));
    relax.historyFixFrameNum=std::clamp(integer(HistoryFixFrames),0,std::min(3,std::max(0,static_cast<int>(relax.specularMaxFastAccumulatedFrameNum)-1)));
    relax.historyFixBasePixelStride=relax.historyFixAlternatePixelStride=std::clamp(integer(HistoryFixStride),1,64);
    relax.fastHistoryClampingSigmaScale=std::clamp(decimal(HistoryClampSigma),1.0f,3.0f);
    relax.specularPrepassBlurRadius=std::clamp(decimal(PrepassRadius),0.0f,100.0f);
    relax.atrousIterationNum=std::clamp(integer(AtrousIterations),2,8);
    relax.specularPhiLuminance=std::clamp(decimal(PhiLuminance),0.01f,100.0f);
    relax.lobeAngleFraction=std::clamp(decimal(LobeAngleFraction),0.001f,1.0f);
    relax.roughnessFraction=std::clamp(decimal(RoughnessFraction),0.001f,1.0f);
    relax.depthThreshold=std::clamp(decimal(DepthThreshold),0.00001f,1.0f);
    relax.minHitDistanceWeight=std::clamp(decimal(MinHitDistanceWeight),0.001f,0.2f);
    relax.specularVarianceBoost=std::clamp(decimal(VarianceBoost),0.0f,10.0f);
    relax.enableAntiFirefly=integer(AntiFirefly)!=0;
    relax.enableRoughnessEdgeStopping=integer(RoughnessEdgeStopping)!=0;
    relax.antilagSettings.accelerationAmount=std::clamp(decimal(AntilagAcceleration),0.0f,1.0f);
    relax.antilagSettings.resetAmount=std::clamp(decimal(AntilagReset),0.0f,1.0f);
    relax.antilagSettings.spatialSigmaScale=std::clamp(decimal(AntilagSpatialSigma),0.01f,100.0f);
    relax.antilagSettings.temporalSigmaScale=std::clamp(decimal(AntilagTemporalSigma),0.01f,100.0f);
    frame.common.disocclusionThreshold=std::clamp(decimal(DisocclusionThreshold),0.00001f,1.0f);
    frame.confidenceEnabled=integer(Confidence)!=0;
    frame.confidenceDepthThreshold=std::clamp(decimal(ConfidenceDepthThreshold),0.001f,1.0f);
    frame.confidenceNormalPower=std::clamp(decimal(ConfidenceNormalPower),0.1f,64.0f);
    frame.confidenceRoughnessThreshold=std::clamp(decimal(ConfidenceRoughnessThreshold),0.001f,1.0f);
    frame.confidenceMaterialThreshold=std::clamp(decimal(ConfidenceMaterialThreshold),0.001f,1.0f);
    frame.confidenceStrength=std::clamp(decimal(ConfidenceStrength),0.0f,1.0f);
    frame.confidenceMin=std::clamp(decimal(ConfidenceMin),0.0f,1.0f);
    frame.materialIDsEnabled=integer(MaterialIDs)!=0;
    frame.materialMetalThreshold=std::clamp(decimal(MaterialMetalThreshold),0.01f,0.99f);
    frame.firstPersonMaskEnabled=integer(FirstPersonMaterialID)!=0 && !allowStaticLighting;
    frame.materialStrandTweaks=integer(MaterialStrandTweaks)!=0;
    frame.strandThickness=std::clamp(decimal(StrandThickness),0.000001f,0.1f);
    frame.debugMode=std::clamp(integer(Debug),0,13);
    frame.debugScale=std::clamp(decimal(DebugScale),0.001f,100000.0f);
    frame.debugExposure=std::clamp(decimal(DebugExposure),0.0001f,10000.0f);
    frame.debugSplit=std::clamp(decimal(DebugSplit),0.0f,1.0f);
    frame.common.enableValidation=frame.debugMode==11;
}

}
