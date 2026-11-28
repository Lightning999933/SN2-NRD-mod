#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <share.h>
#include <unordered_map>
#include <vector>
#include "MinHook.h"
#include "ViewHistory.h"
#include "ConsoleControls.h"

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
uintptr_t image;
HMODULE module;
fs::path shaders;
FILE* logFile;
enum class ReflectionLayer : size_t { Opaque, FrontLayer, ShortRangeAO, MegaDiffuse, MegaSpecular, Count };

bool isMegaLights(ReflectionLayer layer) { return layer == ReflectionLayer::MegaDiffuse || layer == ReflectionLayer::MegaSpecular; }

struct LayerStatus {
    std::atomic<bool> failed{false};
    unsigned recorded = 0;
    uint32_t loggedGeneration = 0;
    uint32_t loggedDebugMode = 0;
    DXGI_FORMAT loggedFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT unsupportedBlendFormat = DXGI_FORMAT_UNKNOWN;
    float loggedWeight = -1;
};

std::array<LayerStatus,static_cast<size_t>(ReflectionLayer::Count)> layerStatus;

LayerStatus& statusFor(ReflectionLayer layer) { return layerStatus[static_cast<size_t>(layer)]; }
const char* layerName(ReflectionLayer layer) {
    if (layer == ReflectionLayer::ShortRangeAO) return "short-range AO";
    if (layer == ReflectionLayer::MegaDiffuse) return "MegaLights diffuse";
    if (layer == ReflectionLayer::MegaSpecular) return "MegaLights specular";
    return layer == ReflectionLayer::FrontLayer ? "front-layer translucent" : "opaque";
}

template<class T> T field(const void* object, size_t offset) {
    T value{};
    if (object) std::memcpy(&value, static_cast<const char*>(object) + offset, sizeof(value));
    return value;
}

template<class T> T engine(uintptr_t rva) { return reinterpret_cast<T>(image + rva); }

// RVAs and layouts from CL 138154's matching PDB. The NRD loader verifies the executable SHA-256.
constexpr uintptr_t Render = 0x02e13090, SetupPass = 0x038ecec0, ExecutePass = 0x02df8ad0;
constexpr uintptr_t EngineTick = 0x052fa9c0;
constexpr uintptr_t TemporalMetadata = 0x0db05b40, TemporalVtable = 0x0a687740;
constexpr uintptr_t TextureVtable = 0x0a849d38, DynamicRhi = 0x0dba6a30, D3D12Vtable = 0x0a7dc710;
constexpr uintptr_t ComputeAO = 0x02ec0600, ExecuteAO = 0x02ecf7c0;
constexpr uintptr_t AOMetadata = 0x0db13150, AOVtable = 0x0a6a7eb0;
constexpr uintptr_t BuildMegaLighting = 0x02f5b640, ExecuteMegaLighting = 0x02f62cb0;
constexpr uintptr_t MegaMetadata = 0x0db1a6c0, MegaVtable = 0x0a6c07f0, UsesMegaHWRT = 0x02f81650;
constexpr uint16_t ComputeFlags = 2, AsyncComputeFlags = 4;

using RenderFn = void*(*)(void*,void*,void*,void*,void*,void*,void*,int,void*,uint16_t);
using SetupFn = void*(*)(void*,void*);
using AddFn = void*(*)(void*,void*,uint16_t,void*,void*,void*,unsigned,void*);
using ExecuteFn = void(*)(void*,void*);
// MSVC returns FLumenScreenSpaceBentNormalParameters through the caller's first argument.
using ComputeAOFn = void*(*)(void*,void*,void*,void*,void*,void*,void*,void*,uint64_t,float,uint16_t);
RenderFn nativeRender;
SetupFn nativeSetup;
AddFn nativeAdd;
ExecuteFn nativeExecute;
ExecuteFn nativeExecuteAO;
ExecuteFn nativeBuildMegaLighting;
ExecuteFn nativeExecuteMegaLighting;
ComputeAOFn nativeComputeAO;
void (*nativeTick)(void*);
decltype(&NrdGpuCreate) createGpu;
decltype(&NrdGpuCreate) createAO;
void* (*createMegaLighting)(ID3D12Device*,ID3D12CommandQueue*,uint16_t,uint16_t,const wchar_t*,bool);
decltype(&NrdGpuExecutePreserveOutput) executeGpu;
decltype(&NrdGpuLastError) gpuError;

struct PassSettings {
    bool enabled = true;
    float weight = 1;
    NrdGpuFrame frame{};
};

constexpr size_t PassCount = static_cast<size_t>(ReflectionLayer::Count);
constexpr size_t WeightSlot = nrdConsole::DebugSplit + 1;
constexpr size_t PassControlCount = WeightSlot + 1;

struct ReflectionSettings {
    std::array<PassSettings,PassCount> passes{};
    const PassSettings& For(ReflectionLayer layer) const { return passes[static_cast<size_t>(layer)]; }
};

std::mutex settingsMutex;
ReflectionSettings settings;

struct PassConsoleSpec {
    const wchar_t* prefix;
    nrdConsole::Control legacyEnable;
    nrdConsole::Control legacyWeight;
};

constexpr std::array<PassConsoleSpec,PassCount> passSpecs{{
    {L"r.NRD.RTR",nrdConsole::Enable,nrdConsole::OpaqueWeight},
    {L"r.NRD.RTR.T",nrdConsole::Translucency,nrdConsole::TranslucencyWeight},
    {L"r.NRD.RTAO",nrdConsole::AO,nrdConsole::AOWeight},
    {L"r.NRD.MegaLights",nrdConsole::MegaLights,nrdConsole::MegaDiffuseWeight},
    {L"r.NRD.MegaLights.Specular",nrdConsole::MegaLights,nrdConsole::MegaSpecularWeight},
}};

std::array<void*,nrdConsole::Count> consoleVariables{};
std::array<std::array<void*,PassControlCount>,PassCount> passVariables{};
using PassValues = std::array<std::array<double,PassControlCount>,PassCount>;

bool hasPassControl(ReflectionLayer layer, size_t index) {
    using namespace nrdConsole;
    if (index <= DisocclusionThreshold || index == WeightSlot) return true;
    if (layer == ReflectionLayer::Opaque) return true;
    if (layer != ReflectionLayer::FrontLayer) return false;
    return (index >= Confidence && index <= ConfidenceMin && index != ConfidenceMaterialThreshold) ||
           index >= Debug;
}

bool registerConsoleControls(void* manager) {
    // FConsoleManager and its integer/float variable types in the supported executable.
    if (field<uintptr_t>(manager,0) != image + 0x0a1412e0) return false;
    const auto find = engine<void*(*)(void*,const wchar_t*,bool)>(0x01378580);
    const auto registerInt = engine<void*(*)(void*,const wchar_t*,int,const wchar_t*,unsigned)>(0x013875c0);
    const auto registerFloat = engine<void*(*)(void*,const wchar_t*,float,const wchar_t*,unsigned)>(0x013876f0);
    const auto registerVariable = [&](const wchar_t* name, bool floating, double initial, const wchar_t* help) -> void* {
        auto variable = find(manager,name,false);
        if (!variable) {
            variable = floating ? registerFloat(manager,name,static_cast<float>(initial),help,0)
                                : registerInt(manager,name,static_cast<int>(initial),help,0);
        }
        const auto expectedVtable = image + (floating ? 0x0a1448f8 : 0x0a1446b8);
        if (field<uintptr_t>(variable,0) == expectedVtable) return variable;
        std::fprintf(logFile,"Incompatible console variable: %ls\n",name);
        return nullptr;
    };
    for (size_t i=0; i<consoleVariables.size(); ++i) {
        const auto& spec = nrdConsole::controls[i];
        consoleVariables[i] = registerVariable(spec.name,spec.floating,spec.initial,spec.help);
        if (!consoleVariables[i]) return false;
    }
    size_t overrides = 0;
    for (size_t i=0; i<passSpecs.size(); ++i) {
        const auto layer = static_cast<ReflectionLayer>(i);
        for (size_t index=0; index<PassControlCount; ++index) {
            if (!hasPassControl(layer,index) || (layer == ReflectionLayer::MegaSpecular && index == WeightSlot)) continue;
            const auto& spec = nrdConsole::controls[index == WeightSlot ? passSpecs[i].legacyWeight : index];
            const wchar_t* suffix = index == WeightSlot ? L"Weight" : spec.name + 6; // Strip "r.NRD.".
            const auto name = std::wstring(passSpecs[i].prefix) + L"." + suffix;
            const wchar_t* help = index == nrdConsole::ResetHistory
                ? L"Change the integer to reset only this pass's NRD history."
                : L"Override this pass only. Use -1 to inherit its shared value.";
            const int initial = index == nrdConsole::ResetHistory ? 0 : -1;
            passVariables[i][index] = registerVariable(name.c_str(),spec.floating,initial,help);
            if (!passVariables[i][index]) return false;
            ++overrides;
        }
    }
    std::fprintf(logFile,"Registered %zu NRD console variables and %zu pass overrides\n",consoleVariables.size(),overrides);
    return true;
}

void pollConsoleControls(void* loop) {
    // Read only on the game thread and publish one consistent snapshot for the renderer.
    auto manager = *engine<void**>(0x0d93b478);
    static bool attempted = false, registered = false;
    if (!attempted && manager) {
        attempted = true;
        registered = registerConsoleControls(manager);
        if (!registered) std::fputs("Could not register NRD console variables\n",logFile);
    }
    if (registered) {
        const auto getInt = engine<int(*)(const void*)>(0x0137c010);
        const auto getFloat = engine<float(*)(const void*)>(0x0137bc20);
        const auto read = [&](void* variable, bool floating, double fallback) {
            if (!variable) return fallback;
            const double value = floating ? double(getFloat(variable)) : double(getInt(variable));
            return std::isfinite(value) ? value : fallback;
        };
        nrdConsole::Values values{};
        for (size_t i=0; i<consoleVariables.size(); ++i) {
            const auto& spec = nrdConsole::controls[i];
            values[i] = read(consoleVariables[i],spec.floating,spec.initial);
        }
        PassValues overrides{};
        for (size_t i=0; i<passSpecs.size(); ++i) {
            for (size_t index=0; index<PassControlCount; ++index) {
                const bool floating = index == WeightSlot || nrdConsole::controls[index].floating;
                const int fallback = index == nrdConsole::ResetHistory ? 0 : -1;
                overrides[i][index] = read(passVariables[i][index],floating,fallback);
            }
        }
        // FReadOnlyCVARCache::bAllowStaticLighting controls the meaning of the first-person bit.
        const bool allowStaticLighting = *engine<const bool*>(0x0d6b2fc4);
        static nrdConsole::Values previous{};
        static PassValues previousOverrides{};
        static ReflectionSettings previousSettings;
        static bool configured = false, previousStaticLighting = false;
        if (!configured || values != previous || overrides != previousOverrides || allowStaticLighting != previousStaticLighting) {
            const bool resetAll = !configured || values[nrdConsole::ResetHistory] != previous[nrdConsole::ResetHistory];
            ReflectionSettings next;
            for (size_t i=0; i<next.passes.size(); ++i) {
                const auto layer = static_cast<ReflectionLayer>(i);
                auto& pass = next.passes[i];
                auto effective = values;
                for (size_t index=nrdConsole::MaxFrames; index<=nrdConsole::DebugSplit; ++index) {
                    if (overrides[i][index] >= 0) effective[index] = overrides[i][index];
                }
                const auto toggle = overrides[i][nrdConsole::Enable];
                pass.enabled = values[nrdConsole::Enable] != 0 && (toggle < 0 ? values[passSpecs[i].legacyEnable] != 0 : toggle != 0);
                const double weight = overrides[i][WeightSlot] < 0 ? values[passSpecs[i].legacyWeight] : overrides[i][WeightSlot];
                pass.weight = static_cast<float>(std::clamp(weight,0.0,1.0));
                const auto& prior = previousSettings.passes[i];
                const bool reset = resetAll || pass.enabled != prior.enabled || (pass.weight > 0) != (prior.weight > 0) ||
                    overrides[i][nrdConsole::ResetHistory] != previousOverrides[i][nrdConsole::ResetHistory];
                pass.frame.resetGeneration = prior.frame.resetGeneration + (reset ? 1 : 0);
                nrdConsole::Apply(effective,allowStaticLighting,pass.frame);
                if (layer != ReflectionLayer::Opaque) {
                    pass.frame.materialIDsEnabled = 0;
                    pass.frame.firstPersonMaskEnabled = 0;
                    pass.frame.materialStrandTweaks = 0;
                }
                const bool diffuse = layer == ReflectionLayer::ShortRangeAO || layer == ReflectionLayer::MegaDiffuse;
                auto& relax = pass.frame.relax;
                if (diffuse) {
                    relax.diffuseMaxAccumulatedFrameNum = relax.specularMaxAccumulatedFrameNum;
                    relax.diffuseMaxFastAccumulatedFrameNum = relax.specularMaxFastAccumulatedFrameNum;
                    if (overrides[i][nrdConsole::PrepassRadius] >= 0 ||
                        values[nrdConsole::PrepassRadius] != nrdConsole::controls[nrdConsole::PrepassRadius].initial)
                        relax.diffusePrepassBlurRadius = relax.specularPrepassBlurRadius;
                    else if (layer == ReflectionLayer::ShortRangeAO)
                        relax.diffusePrepassBlurRadius = 12;
                    if (overrides[i][nrdConsole::PhiLuminance] >= 0 ||
                        values[nrdConsole::PhiLuminance] != nrdConsole::controls[nrdConsole::PhiLuminance].initial)
                        relax.diffusePhiLuminance = relax.specularPhiLuminance;
                }
                if (diffuse || layer == ReflectionLayer::MegaSpecular) {
                    pass.frame.confidenceEnabled = 0;
                    pass.frame.debugMode = 0;
                    pass.frame.common.enableValidation = false;
                }
                std::fprintf(logFile,"NRD %s enabled=%d weight=%g maxFrames=%u fastFrames=%u prepass=%g debug=%u history=%u\n",
                             layerName(layer),pass.enabled,pass.weight,relax.specularMaxAccumulatedFrameNum,
                             relax.specularMaxFastAccumulatedFrameNum,diffuse ? relax.diffusePrepassBlurRadius : relax.specularPrepassBlurRadius,
                             pass.frame.debugMode,pass.frame.resetGeneration);
            }
            previous = values;
            previousOverrides = overrides;
            previousSettings = next;
            previousStaticLighting = allowStaticLighting;
            configured = true;
            std::lock_guard lock(settingsMutex);
            settings = next;
        }
    }
    nativeTick(loop);
}

struct PassInput {
    ViewSnapshot view;
    float inverseTonemapRange;
    ReflectionSettings settings;
    ReflectionLayer layer;
};

struct View {
    ViewSnapshot snapshot;
    std::array<void*,4> guides{};
    ReflectionSettings settings;
    ReflectionLayer layer = ReflectionLayer::Opaque;
};
thread_local const View* activeView;
thread_local const View* activeAOView;
thread_local const View* activeMegaView;
thread_local void* activeHitDistance;
std::mutex passMutex, gpuMutex;
std::unordered_map<void*,PassInput> snapshots;

bool isTexture(const void* rdg) { return field<uintptr_t>(rdg,0) == image + TextureVtable; }

void captureSnapshot(ViewSnapshot& snapshot, const void* view, const void* uniform, uintptr_t state) {
    snapshot.state = state;
    std::memcpy(snapshot.uniform.data(),uniform,snapshot.uniform.size());
    std::memcpy(snapshot.rect,static_cast<const char*>(view)+7184,sizeof(snapshot.rect));
}

std::array<void*,4> sceneGuides(const void* sceneTextures) {
    return {field<void*>(sceneTextures,416),field<void*>(sceneTextures,576),
            field<void*>(sceneTextures,584),field<void*>(sceneTextures,648)};
}

void* captureView(void* renderer, void* graph, void* view, void* scene, void* temporaries,
                  void* mesh, void* cache, int reflectionPass, void* config, uint16_t flags) {
    View current;
    const auto uniform = field<const void*>(view,7208);
    const auto state = field<uintptr_t>(view,7200);
    const bool frontLayer = reflectionPass == 2;
    const bool supported = reflectionPass == 0 || frontLayer;
    if (supported) {
        std::lock_guard lock(settingsMutex);
        current.settings = settings;
    }
    current.layer = frontLayer ? ReflectionLayer::FrontLayer : ReflectionLayer::Opaque;
    const auto& pass = current.settings.For(current.layer);
    const bool eligible = supported && uniform && state && !statusFor(current.layer).failed && pass.enabled && pass.weight > 0;
    if (eligible) {
        captureSnapshot(current.snapshot,view,uniform,state);
        if (frontLayer) {
            // FLumenReflectionsConfig::FrontLayerReflectionGBuffer (CL 138154).
            auto normalRoughness = field<void*>(config,32);
            current.guides = {field<void*>(config,40),normalRoughness,normalRoughness,normalRoughness};
        } else {
            current.guides = sceneGuides(scene);
        }
    }
    const auto previous = activeView;
    activeView = eligible ? &current : nullptr;
    auto result = nativeRender(renderer,graph,view,scene,temporaries,mesh,cache,reflectionPass,config,flags);
    activeView = previous;
    return result;
}

void* captureAO(void* result, void* graph, void* scene, void* view, void* temporaries, void* sceneTextures,
                void* lightingChannels, void* noise, uint64_t screenTraceFraction, float thickness, uint16_t flags) {
    View current;
    current.layer = ReflectionLayer::ShortRangeAO;
    {
        std::lock_guard lock(settingsMutex);
        current.settings = settings;
    }
    const auto uniform = field<const void*>(view,7208);
    const auto state = field<uintptr_t>(view,7200);
    const auto& pass = current.settings.For(current.layer);
    const bool eligible = pass.enabled && pass.weight > 0 && !statusFor(current.layer).failed &&
        uniform && state && engine<unsigned(*)()>(0x02ed57a0)() == 1;
    if (eligible) {
        captureSnapshot(current.snapshot,view,uniform,state);
        current.guides = sceneGuides(sceneTextures);
        // Only the AO producer moves to the graphics queue when NRD is active. RDG synchronizes its consumers.
        flags = (flags & ~AsyncComputeFlags) | ComputeFlags;
    }
    const auto previous = activeAOView;
    activeAOView = eligible ? &current : nullptr;
    auto value = nativeComputeAO(result,graph,scene,view,temporaries,sceneTextures,lightingChannels,noise,screenTraceFraction,thickness,flags);
    activeAOView = previous;
    return value;
}

void prepareAOPass(void* pass) {
    std::lock_guard lock(passMutex);
    snapshots.erase(pass);
    if (!activeAOView || (field<uint16_t>(pass,40)&(ComputeFlags|AsyncComputeFlags)) != ComputeFlags) return;
    auto params = field<char*>(pass,16);
    if (!field<void*>(params,0) || !std::all_of(activeAOView->guides.begin(),activeAOView->guides.end(),isTexture)) return;
    constexpr size_t offsets[] = {336,352,360,400};
    if (snapshots.size() >= 64) snapshots.clear();
    try {
        snapshots.emplace(pass,PassInput{activeAOView->snapshot,0,activeAOView->settings,activeAOView->layer});
        for (size_t i=0; i<activeAOView->guides.size(); ++i) {
            if (!field<void*>(params,offsets[i]))
                std::memcpy(params+offsets[i],&activeAOView->guides[i],sizeof(void*));
        }
    } catch (const std::bad_alloc&) {
        statusFor(activeAOView->layer).failed = true;
    }
}

void captureMegaLighting(void* context, void* output) {
    View current;
    current.layer = ReflectionLayer::MegaDiffuse;
    {
        std::lock_guard lock(settingsMutex);
        current.settings = settings;
    }
    const auto view = field<const void*>(context,16);
    const auto family = field<const void*>(view,8);
    const auto uniform = field<const void*>(view,7208);
    const auto state = field<uintptr_t>(view,7200);
    // FMegaLightsViewContext::InputType is GBuffer (0) or HairStrands (1).
    const auto& diffuse = current.settings.For(ReflectionLayer::MegaDiffuse);
    const auto& specular = current.settings.For(ReflectionLayer::MegaSpecular);
    const bool anyEnabled = (diffuse.enabled && diffuse.weight > 0) || (specular.enabled && specular.weight > 0);
    const bool eligible = anyEnabled && family && uniform && state &&
        field<uint8_t>(context,50) == 0 && engine<bool(*)(const void*)>(UsesMegaHWRT)(family);
    if (eligible) {
        captureSnapshot(current.snapshot,view,uniform,state);
        current.guides = sceneGuides(field<const void*>(context,40));
    }
    const auto previous = activeMegaView;
    activeMegaView = eligible ? &current : nullptr;
    nativeBuildMegaLighting(context,output);
    activeMegaView = previous;
}

void prepareMegaPass(void* pass) {
    std::lock_guard lock(passMutex);
    snapshots.erase(pass);
    if (!activeMegaView || (field<uint16_t>(pass,40)&(ComputeFlags|AsyncComputeFlags)) != ComputeFlags ||
        !std::all_of(activeMegaView->guides.begin(),activeMegaView->guides.end(),isTexture)) return;
    auto params = field<char*>(pass,16);
    if (!isTexture(field<void*>(params,944)) || !isTexture(field<void*>(params,952)) ||
        !field<void*>(params,1040) || !field<void*>(params,1048) || !field<void*>(params,1056)) return;
    constexpr size_t offsets[] = {64,80,88,128};
    if (snapshots.size() >= 64) snapshots.clear();
    try {
        snapshots.emplace(pass,PassInput{activeMegaView->snapshot,0,activeMegaView->settings,activeMegaView->layer});
        for (size_t i=0; i<activeMegaView->guides.size(); ++i) {
            if (!field<void*>(params,offsets[i]))
                std::memcpy(params+offsets[i],&activeMegaView->guides[i],sizeof(void*));
        }
    } catch (const std::bad_alloc&) {
        statusFor(ReflectionLayer::MegaDiffuse).failed = true;
        statusFor(ReflectionLayer::MegaSpecular).failed = true;
    }
}

void* preparePass(void* graph, void* pass) {
    if (field<uintptr_t>(pass,32) == image + MegaMetadata && field<uintptr_t>(pass,0) == image + MegaVtable) {
        prepareMegaPass(pass);
        return nativeSetup(graph,pass);
    }
    if (field<uintptr_t>(pass,32) == image + AOMetadata && field<uintptr_t>(pass,0) == image + AOVtable) {
        prepareAOPass(pass);
        return nativeSetup(graph,pass);
    }
    if (field<uintptr_t>(pass,32) != image + TemporalMetadata || field<uintptr_t>(pass,0) != image + TemporalVtable)
        return nativeSetup(graph,pass);

    std::unique_lock lock(passMutex);
    snapshots.erase(pass);
    if (activeView && (field<uint16_t>(pass,40)&6) == 2) {
        auto params = field<char*>(pass,16);
        auto radiance = field<void*>(params,576);
        auto hitDistance = field<void*>(params,584);
        if (!hitDistance) hitDistance = activeHitDistance;
        if (isTexture(radiance) && isTexture(hitDistance) && field<unsigned>(params,624) == 0 &&
            std::all_of(activeView->guides.begin(),activeView->guides.end(),isTexture)) {
            // Reintroduce the guide resource dependencies after ClearUnusedGraphResources.
            constexpr size_t offsets[] = {16,32,40,608};
            if (snapshots.size() >= 64) snapshots.clear();
            try {
                const auto layer = activeView->layer;
                snapshots.emplace(pass,PassInput{activeView->snapshot,field<float>(params,740),activeView->settings,layer});
                std::memcpy(params+584,&hitDistance,sizeof(hitDistance));
                if (layer == ReflectionLayer::FrontLayer) {
                    std::memcpy(params+112,&activeView->guides[1],sizeof(void*));
                    std::memcpy(params+120,&activeView->guides[0],sizeof(void*));
                } else {
                    for (size_t i=0; i<activeView->guides.size(); ++i) {
                        if (!field<void*>(params,offsets[i]))
                            std::memcpy(params+offsets[i],&activeView->guides[i],sizeof(void*));
                    }
                }
            } catch (const std::bad_alloc&) {
                statusFor(activeView->layer).failed = true;
            }
        }
    }
    // The engine may execute the pass inline in immediate mode.
    lock.unlock();
    return nativeSetup(graph,pass);
}

void* addTemporal(void* graph, void* name, uint16_t flags, void* shader,
                  void* params, void* indirectArgs, unsigned offset, void* callback) {
    const auto previous = activeHitDistance;
    activeHitDistance = field<void*>(params,584);
    auto pass = nativeAdd(graph,name,flags,shader,params,indirectArgs,offset,callback);
    activeHitDistance = previous;
    return pass;
}

void* d3d12Rhi() {
    auto rhi = *engine<void**>(DynamicRhi);
    return field<uintptr_t>(rhi,0) == image + D3D12Vtable ? rhi : nullptr;
}

ID3D12Resource* resource(void* rhi, void* rdg) {
    if (!isTexture(rdg)) return nullptr;
    auto rhiTexture = field<void*>(rdg,16);
    return rhiTexture ? engine<ID3D12Resource*(*)(void*,void*)>(0x036e5e80)(rhi,rhiTexture) : nullptr;
}

struct GpuView {
    uintptr_t state;
    UINT width, height;
    ReflectionLayer layer;
    DXGI_FORMAT format;
    void* context;
    ViewHistory history;
    bool canBlend;
};
std::vector<GpuView> gpuViews;

struct ReflectionCommand {
    virtual void ExecuteAndDestruct(void* list) {
        std::unique_ptr<ReflectionCommand> self(this);
        std::lock_guard lock(gpuMutex);
        auto rhi = d3d12Rhi();
        auto& status = statusFor(input.layer);
        if (!rhi || status.failed) return;
        const bool frontLayer = input.layer == ReflectionLayer::FrontLayer;
        const bool ambientOcclusion = input.layer == ReflectionLayer::ShortRangeAO;
        const bool megaLights = isMegaLights(input.layer);
        const bool megaSpecular = input.layer == ReflectionLayer::MegaSpecular;
        const auto& pass = input.settings.For(input.layer);
        const float weight = pass.weight;
        auto output = textures.back().Get();
        const auto desc = output->GetDesc();
        const bool bentNormal = desc.Format == DXGI_FORMAT_R32_UINT;
        const bool supported = ambientOcclusion ? (bentNormal || desc.Format == DXGI_FORMAT_R8_UNORM)
                             : megaLights ? (desc.Format == DXGI_FORMAT_R11G11B10_FLOAT || desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                                             desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT)
                             : desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        if (!supported || desc.Width > 16384 || desc.Height > 16384) return;
        for (const auto& texture : textures) {
            if (!texture) continue;
            const auto info = texture->GetDesc();
            if (info.Width != desc.Width || info.Height != desc.Height || info.DepthOrArraySize != 1 ||
                info.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || info.SampleDesc.Count != 1) return;
        }
        if (megaLights) {
            if (!lightingMoments) return;
            const auto moments = lightingMoments->GetDesc();
            if (moments.Width != desc.Width || moments.Height != desc.Height || moments.DepthOrArraySize != 1 ||
                moments.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || moments.SampleDesc.Count != 1 ||
                (moments.Format != DXGI_FORMAT_R16G16B16A16_FLOAT && moments.Format != DXGI_FORMAT_R32G32B32A32_FLOAT)) return;
        }
        if (frontLayer && textures[3]->GetDesc().Format != DXGI_FORMAT_R16G16B16A16_UNORM) {
            std::fprintf(logFile,"Unsupported front-layer normal texture format: %u\n",unsigned(textures[3]->GetDesc().Format));
            status.failed = true;
            return;
        }
        auto device = engine<ID3D12Device*(*)(void*,unsigned)>(0x036e5d20)(rhi,0);
        auto queue = engine<ID3D12CommandQueue*(*)(void*)>(0x036e5cc0)(rhi);
        if (!device || device->GetNodeCount()!=1 || !queue) return;
        auto native = engine<ID3D12GraphicsCommandList*(*)(void*,void*,unsigned)>(0x036e5d70)(rhi,list,0);
        if (!native || native->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
        try {
            auto iter = std::find_if(gpuViews.begin(),gpuViews.end(),[&](const GpuView& entry) {
                return entry.state==input.view.state && entry.width==desc.Width && entry.height==desc.Height &&
                    entry.layer==input.layer && entry.format==desc.Format;
            });
            if (iter == gpuViews.end()) {
                if (std::count_if(gpuViews.begin(),gpuViews.end(),[&](const GpuView& entry) { return entry.layer == input.layer; }) >= 4) return;
                auto directory = frontLayer ? shaders / "Translucency" : shaders;
                if (ambientOcclusion || megaLights) {
                    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
                    support.Format = megaLights ? lightingMoments->GetDesc().Format : desc.Format;
                    constexpr auto needed = D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD | D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE;
                    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support))) ||
                        (support.Support2 & needed) != needed) {
                        std::fprintf(logFile,"NRD %s requires typed UAV access for DXGI format %u\n",layerName(input.layer),unsigned(support.Format));
                        status.failed = true;
                        return;
                    }
                    directory /= megaLights ? "MegaLights" : bentNormal ? "AOBentNormal" : "AOScalar";
                }
                const auto create = ambientOcclusion ? createAO : createGpu;
                const auto width = static_cast<uint16_t>(desc.Width);
                const auto height = static_cast<uint16_t>(desc.Height);
                auto context = megaLights ? createMegaLighting(device,queue,width,height,directory.c_str(),megaSpecular)
                                          : create(device,queue,width,height,directory.c_str());
                if (!context) throw std::runtime_error(gpuError());
                D3D12_FEATURE_DATA_FORMAT_SUPPORT blendSupport{};
                blendSupport.Format = desc.Format;
                const bool canBlend = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&blendSupport,sizeof(blendSupport))) &&
                    (blendSupport.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0;
                gpuViews.push_back({input.view.state,static_cast<UINT>(desc.Width),desc.Height,input.layer,desc.Format,context,{},canBlend});
                iter = std::prev(gpuViews.end());
            }
            const auto& controls = pass.frame;
            if (weight < 1 && !controls.debugMode && !iter->canBlend) {
                if (status.unsupportedBlendFormat != desc.Format) {
                    std::fprintf(logFile,"NRD %s blend requires typed UAV loads for DXGI format %u; using native filtering\n",
                                 layerName(input.layer),unsigned(desc.Format));
                    status.unsupportedBlendFormat = desc.Format;
                }
                return;
            }
            auto frame = iter->history.Build(input.view,iter->width,iter->height,controls);
            frame.reserved[0] = input.inverseTonemapRange;
            frame.reserved[1] = frontLayer || megaSpecular ? 1.0f : 0.0f;
            frame.reserved[2] = weight;
            ID3D12Resource* inputs[6];
            for(size_t i=0; i<std::size(inputs); ++i) inputs[i]=textures[i].Get();
            engine<void(*)(void*,void*,unsigned)>(0x036e5ae0)(rhi,list,0);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = output;
            native->ResourceBarrier(1,&barrier);
            if (lightingMoments) {
                barrier.UAV.pResource = lightingMoments.Get();
                native->ResourceBarrier(1,&barrier);
            }
            const bool ok = executeGpu(iter->context,native,&frame,inputs,output,lightingMoments.Get()) != 0;
            engine<void(*)(void*,void*,unsigned,ID3D12GraphicsCommandList*)>(0x036e5ab0)(rhi,list,0,native);
            auto compute = field<void*>(list,64);
            auto getContext = field<void*(*)(void*,unsigned)>(field<void*>(compute,0),0x280);
            if (auto context = getContext(compute,0))
                engine<void(*)(void*)>(0x036d8240)(static_cast<char*>(context)+928);
            if (!ok) throw std::runtime_error(gpuError());
            iter->history.Commit(frame);
            const auto count = ++status.recorded;
            if (count <= 3 || count % 300 == 0 || status.loggedGeneration != frame.resetGeneration ||
                status.loggedDebugMode != frame.debugMode || status.loggedFormat != desc.Format || status.loggedWeight != weight) {
                const bool diffuse = ambientOcclusion || input.layer == ReflectionLayer::MegaDiffuse;
                std::fprintf(logFile,"%s recorded %s frame %u at %ux%u (history generation %u, debug mode %u, format %u, weight %g, maxFrames %u, prepass %g)\n",
                             diffuse ? "RELAX_DIFFUSE" : "RELAX_SPECULAR",layerName(input.layer),count,
                             iter->width,iter->height,frame.resetGeneration,frame.debugMode,unsigned(desc.Format),weight,
                             diffuse ? frame.relax.diffuseMaxAccumulatedFrameNum : frame.relax.specularMaxAccumulatedFrameNum,
                             diffuse ? frame.relax.diffusePrepassBlurRadius : frame.relax.specularPrepassBlurRadius);
                status.loggedGeneration = frame.resetGeneration;
                status.loggedDebugMode = frame.debugMode;
                status.loggedFormat = desc.Format;
                status.loggedWeight = weight;
            }
        } catch(const std::exception& error) {
            status.failed = true;
            std::fprintf(logFile,"NRD disabled for subsequent %s passes: %s\n",layerName(input.layer),error.what());
            std::fflush(logFile);
        }
    }
    ReflectionCommand* next = nullptr;
    std::array<ComPtr<ID3D12Resource>,7> textures;
    ComPtr<ID3D12Resource> lightingMoments;
    PassInput input;
};

void queueNrd(void* rhi, void* list, void* params, const PassInput& input,
              const std::array<size_t,6>& offsets, size_t targetOffset) {
    const auto& pass = input.settings.For(input.layer);
    if (statusFor(input.layer).failed || !pass.enabled || pass.weight <= 0) return;
    auto command = std::unique_ptr<ReflectionCommand>(new(std::nothrow) ReflectionCommand);
    if (!command) return;
    command->input = input;
    for(size_t i=0; i<std::size(offsets); ++i) {
        if (!offsets[i]) continue;
        command->textures[i] = resource(rhi,field<void*>(params,offsets[i]));
        if (!command->textures[i]) return;
    }
    command->textures.back() = resource(rhi,field<void*>(field<void*>(params,targetOffset),64));
    if (!command->textures.back()) return;
    if (isMegaLights(input.layer)) {
        command->lightingMoments = resource(rhi,field<void*>(field<void*>(params,1056),64));
        if (!command->lightingMoments) return;
    }
    auto link = field<ReflectionCommand**>(list,48);
    if (!link || *link || field<unsigned>(list,96)>1000000) return;
    *link = command.get();
    *reinterpret_cast<ReflectionCommand***>(static_cast<char*>(list)+48) = &command->next;
    ++*reinterpret_cast<unsigned*>(static_cast<char*>(list)+96);
    command.release();
}

void recordPass(void* pass, void* list) {
    const auto vtable = field<uintptr_t>(pass,0);
    const bool ambientOcclusion = vtable == image + AOVtable;
    const bool megaLights = vtable == image + MegaVtable;
    PassInput input;
    bool captured = false;
    {
        std::lock_guard lock(passMutex);
        if (auto entry = snapshots.find(pass); entry != snapshots.end()) {
            input = entry->second;
            snapshots.erase(entry);
            captured = true;
        }
    }
    (megaLights ? nativeExecuteMegaLighting : ambientOcclusion ? nativeExecuteAO : nativeExecute)(pass,list);
    if (!captured || field<bool>(list,100) || field<uint8_t>(list,106) != 1) return;
    auto rhi = d3d12Rhi();
    if (!rhi) return;
    const auto params = field<void*>(pass,16);
    if (megaLights) {
        queueNrd(rhi,list,params,input,{944,0,64,80,88,128},1040);
        input.layer = ReflectionLayer::MegaSpecular;
        queueNrd(rhi,list,params,input,{952,0,64,80,88,128},1048);
    } else if (ambientOcclusion) {
        queueNrd(rhi,list,params,input,{0,0,336,352,360,400},0);
    } else if (input.layer == ReflectionLayer::FrontLayer) {
        // The combined normal/roughness texture also fills the unused material and velocity slots.
        queueNrd(rhi,list,params,input,{576,584,120,112,112,112},712);
    } else {
        queueNrd(rhi,list,params,input,{576,584,16,32,40,608},712);
    }
}

DWORD WINAPI initialize(void*) {
    wchar_t path[MAX_PATH*4];
    if (!GetModuleFileNameW(module,path,static_cast<DWORD>(std::size(path)))) return 1;
    const auto dir = fs::path(path).parent_path();
    shaders = dir / "Shaders";
    logFile = _wfsopen((dir / "SN2NRD.log").c_str(),L"w",_SH_DENYWR);
    if (!logFile) return 2;
    std::setvbuf(logFile,nullptr,_IONBF,0);
    image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto dos = engine<const IMAGE_DOS_HEADER*>(0);
    auto nt = engine<const IMAGE_NT_HEADERS64*>(dos->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage != 0x0ec04000) return 3;
    auto backend = LoadLibraryExW((dir/L"NrdGpuBackend-v4.dll").c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!backend) { std::fprintf(logFile,"Backend load failed: %lu\n",GetLastError()); return 4; }
    createGpu = reinterpret_cast<decltype(createGpu)>(GetProcAddress(backend,"NrdGpuCreate"));
    createAO = reinterpret_cast<decltype(createAO)>(GetProcAddress(backend,"NrdGpuCreateDiffuseAO"));
    createMegaLighting = reinterpret_cast<decltype(createMegaLighting)>(GetProcAddress(backend,"NrdGpuCreateMegaLights"));
    executeGpu = reinterpret_cast<decltype(executeGpu)>(GetProcAddress(backend,"NrdGpuExecutePreserveOutput"));
    gpuError = reinterpret_cast<decltype(gpuError)>(GetProcAddress(backend,"NrdGpuLastError"));
    if (!createGpu || !createAO || !createMegaLighting || !executeGpu || !gpuError) return 5;
    if (MH_Initialize() != MH_OK ||
        MH_CreateHook(engine<void*>(Render),captureView,reinterpret_cast<void**>(&nativeRender)) != MH_OK ||
        MH_CreateHook(engine<void*>(0x02de2f50),addTemporal,reinterpret_cast<void**>(&nativeAdd)) != MH_OK ||
        MH_CreateHook(engine<void*>(SetupPass),preparePass,reinterpret_cast<void**>(&nativeSetup)) != MH_OK ||
        MH_CreateHook(engine<void*>(ExecutePass),recordPass,reinterpret_cast<void**>(&nativeExecute)) != MH_OK ||
        MH_CreateHook(engine<void*>(ComputeAO),captureAO,reinterpret_cast<void**>(&nativeComputeAO)) != MH_OK ||
        MH_CreateHook(engine<void*>(ExecuteAO),recordPass,reinterpret_cast<void**>(&nativeExecuteAO)) != MH_OK ||
        MH_CreateHook(engine<void*>(BuildMegaLighting),captureMegaLighting,reinterpret_cast<void**>(&nativeBuildMegaLighting)) != MH_OK ||
        MH_CreateHook(engine<void*>(ExecuteMegaLighting),recordPass,reinterpret_cast<void**>(&nativeExecuteMegaLighting)) != MH_OK ||
        MH_CreateHook(engine<void*>(EngineTick),pollConsoleControls,reinterpret_cast<void**>(&nativeTick)) != MH_OK ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        std::fputs("Reflection bridge could not install hooks\n",logFile);
        MH_DisableHook(MH_ALL_HOOKS);
        return 6;
    }
    std::fputs("NRD bridge enabled for Lumen reflections, short-range AO and HWRT MegaLights\n",logFile);
    return 0;
}
}

BOOL WINAPI DllMain(HINSTANCE self,DWORD reason,void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        module = self;
        DisableThreadLibraryCalls(self);
        if (auto thread = CreateThread(nullptr,0,initialize,nullptr,0,nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
