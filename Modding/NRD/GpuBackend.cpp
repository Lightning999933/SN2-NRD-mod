// Adapted from the ARK NRD D3D12 backend. Subnautica 2 adds an in-place RELAX_DIFFUSE AO path.
#define NRDGPU_EXPORTS
#include "NrdGpuApi.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <fstream>
#include <vector>
#include <string>
#include <stdexcept>
#include <cstring>
#include <memory>
#include <array>
#include <unordered_map>
#include <NRI.h>
#include <Extensions/NRIHelper.h>
#include <Extensions/NRIWrapperD3D12.h>
#include <NRDIntegration.hpp>
using Microsoft::WRL::ComPtr;
static thread_local std::string Error;
static void Check(HRESULT hr) { if(FAILED(hr)) throw std::runtime_error("D3D12 operation failed: "+std::to_string((uint32_t)hr)); }
static std::vector<char> Read(const std::wstring& path) {
 std::ifstream stream(path,std::ios::binary|std::ios::ate);
 if(!stream) throw std::runtime_error("Missing input conversion shader");
 const auto size=stream.tellg(); std::vector<char> result((size_t)size); stream.seekg(0); stream.read(result.data(),size); return result;
}
static void Barrier(ID3D12GraphicsCommandList* cmd,ID3D12Resource* resource,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
 D3D12_RESOURCE_BARRIER b={}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after}; cmd->ResourceBarrier(1,&b);
}
enum class BackendSignal { Reflection, AmbientOcclusion, MegaDiffuse, MegaSpecular };

struct GpuContext {
 static constexpr uint32_t Frames=8,Stride=23;
 ComPtr<ID3D12Device> device;
 ComPtr<ID3D12RootSignature> root;
 ComPtr<ID3D12PipelineState> prepare,prepareNoConfidence,unpack,debugUnpack,fallback,unpackMoment,debugMoment,fallbackMoment;
 ComPtr<ID3D12PipelineState> blendOutput;
 std::wstring blendShader;
 ComPtr<ID3D12DescriptorHeap> heap;
 ComPtr<ID3D12Resource> constants,textures[11];
 nri::Device* nriDevice=nullptr;
 nri::CoreInterface core={};
 nri::WrapperD3D12Interface wrapper={};
 nri::Texture* wrapped[11]={};
 D3D12_RESOURCE_STATES states[11]={};
 std::array<ComPtr<ID3D12Resource>,Frames*Stride> descriptorResources;
 std::array<bool,Frames*Stride> descriptorInitialized={};
 std::unordered_map<ID3D12GraphicsCommandList*,nri::CommandBuffer*> commandBuffers;
 D3D12_RESOURCE_BARRIER pending[16]={}; uint32_t pendingNum=0;
 nrd::RelaxSettings lastSettings={}; bool settingsValid=false;
 bool inputsInitialized=false;
 D3D12_RESOURCE_STATES readState=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
 D3D12_COMMAND_LIST_TYPE commandType=D3D12_COMMAND_LIST_TYPE_BUNDLE;
 nrd::Integration integration;
 uint32_t frame=0,increment=0,width=0,height=0;
 uint8_t* mapped=nullptr;
 bool first=true;
 BackendSignal signal=BackendSignal::Reflection;
 uint32_t lastFrame=~0u,resetGeneration=0;
 uint32_t previousOrigin[2]={},previousSize[2]={}; bool lastConfidenceEnabled=true;
 uint32_t lastMaterialIDs=1,lastFirstPerson=0,lastStrandTweaks=0;
 float lastMetalThreshold=0.5f,lastStrandThickness=0.001f;
 ~GpuContext() {
  integration.Destroy();
  if(nriDevice) { for(auto& item:commandBuffers) core.DestroyCommandBuffer(item.second); for(auto* texture:wrapped) if(texture) core.DestroyTexture(texture); nri::nriDestroyDevice(nriDevice); }
  if(constants && mapped) constants->Unmap(0,nullptr);
 }
 void Transition(uint32_t i,D3D12_RESOURCE_STATES state) {
  if(!textures[i] || states[i]==state) return;
  auto& b=pending[pendingNum++]; b={}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition={textures[i].Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,states[i],state}; states[i]=state;
 }
 void Flush(ID3D12GraphicsCommandList* cmd) { if(pendingNum) cmd->ResourceBarrier(pendingNum,pending); pendingNum=0; }
 void EnsureTexture(uint32_t i) {
  if(textures[i]) return;
  static constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R32_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM};
  D3D12_HEAP_PROPERTIES gpu={}; gpu.Type=D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC t={}; t.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; t.Width=width; t.Height=height; t.DepthOrArraySize=1; t.MipLevels=1; t.Format=formats[i]; t.SampleDesc.Count=1; t.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  states[i]=i>=8 ? readState : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  Check(device->CreateCommittedResource(&gpu,D3D12_HEAP_FLAG_NONE,&t,states[i],nullptr,IID_PPV_ARGS(&textures[i])));
  nri::TextureD3D12Desc desc={}; desc.d3d12Resource=textures[i].Get();
  if(wrapper.CreateTextureD3D12(*nriDevice,desc,wrapped[i])!=nri::Result::SUCCESS) throw std::runtime_error("Cannot wrap persistent NRD texture");
 }
 D3D12_CPU_DESCRIPTOR_HANDLE Cpu(uint32_t slot) { auto h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=slot*increment; return h; }
 D3D12_GPU_DESCRIPTOR_HANDLE Gpu(uint32_t slot) { auto h=heap->GetGPUDescriptorHandleForHeapStart(); h.ptr+=slot*increment; return h; }
 bool usesDiffuseDenoiser() const { return signal==BackendSignal::AmbientOcclusion || signal==BackendSignal::MegaDiffuse; }
 bool isMegaLights() const { return signal==BackendSignal::MegaDiffuse || signal==BackendSignal::MegaSpecular; }

 void Initialize(ID3D12Device* d,ID3D12CommandQueue* queue,uint16_t w,uint16_t h,const wchar_t* dir,BackendSignal kind=BackendSignal::Reflection) {
  device=d; width=w; height=h; signal=kind;
  blendShader=std::wstring(dir)+L"/BlendCS.dxil";
  nrd::IntegrationCreationDesc desc={}; strcpy_s(desc.name,usesDiffuseDenoiser() ? "Subnautica 2 RELAX diffuse" : "Subnautica 2 RELAX specular"); desc.resourceWidth=w; desc.resourceHeight=h; desc.queuedFrameNum=Frames; desc.enableWholeLifetimeDescriptorCaching=true; desc.autoWaitForIdle=false;
  const nrd::DenoiserDesc denoiser={1,usesDiffuseDenoiser() ? nrd::Denoiser::RELAX_DIFFUSE : nrd::Denoiser::RELAX_SPECULAR};
  nrd::InstanceCreationDesc instance={}; instance.denoisers=&denoiser; instance.denoisersNum=1;
  nri::QueueFamilyD3D12Desc queues={}; queues.d3d12Queues=&queue; queues.queueNum=1; queues.queueType=queue->GetDesc().Type==D3D12_COMMAND_LIST_TYPE_COMPUTE ? nri::QueueType::COMPUTE : nri::QueueType::GRAPHICS;
  nri::DeviceCreationD3D12Desc native={}; native.d3d12Device=d; native.queueFamilies=&queues; native.queueFamilyNum=1; native.disableD3D12EnhancedBarriers=true; native.disableNVAPIInitialization=true;
  if(nri::nriCreateDeviceFromD3D12Device(native,nriDevice)!=nri::Result::SUCCESS || nri::nriGetInterface(*nriDevice,NRI_INTERFACE(nri::CoreInterface),&core)!=nri::Result::SUCCESS || nri::nriGetInterface(*nriDevice,NRI_INTERFACE(nri::WrapperD3D12Interface),&wrapper)!=nri::Result::SUCCESS || integration.Recreate(desc,instance,nriDevice)!=nrd::Result::SUCCESS) throw std::runtime_error("NRD/NRI initialization failed");
  nrd::RelaxSettings relax={};
  if(integration.SetDenoiserSettings(1,&relax)!=nrd::Result::SUCCESS) throw std::runtime_error("RELAX settings rejected");
  D3D12_DESCRIPTOR_RANGE ranges[2]={}; ranges[0]={D3D12_DESCRIPTOR_RANGE_TYPE_SRV,15,0,0,0}; ranges[1]={D3D12_DESCRIPTOR_RANGE_TYPE_UAV,8,0,0,15};
  D3D12_ROOT_PARAMETER parameters[2]={}; parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV; parameters[0].Descriptor.ShaderRegister=0; parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; parameters[1].DescriptorTable={2,ranges};
  D3D12_ROOT_SIGNATURE_DESC rootDesc={}; rootDesc.NumParameters=2; rootDesc.pParameters=parameters;
  ComPtr<ID3DBlob> blob,errors; Check(D3D12SerializeRootSignature(&rootDesc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&errors)); Check(d->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)));
  const wchar_t* files[]={L"PrepareCS.dxil",L"UnpackCS.dxil",L"CopyFallbackCS.dxil",L"PrepareNoConfidenceCS.dxil",L"DebugUnpackCS.dxil",L"UnpackMomentCS.dxil",L"DebugMomentCS.dxil",L"FallbackMomentCS.dxil"};
  ID3D12PipelineState** unused=nullptr; (void)unused;
  ComPtr<ID3D12PipelineState>* pipelines[]={&prepare,&unpack,&fallback,&prepareNoConfidence,&debugUnpack,&unpackMoment,&debugMoment,&fallbackMoment};
  for(int i=0;i<8;++i) { auto code=Read(std::wstring(dir)+L"/"+files[i]); D3D12_COMPUTE_PIPELINE_STATE_DESC p={}; p.pRootSignature=root.Get(); p.CS={code.data(),code.size()}; Check(d->CreateComputePipelineState(&p,IID_PPV_ARGS(pipelines[i]->ReleaseAndGetAddressOf()))); }
  D3D12_DESCRIPTOR_HEAP_DESC heapDesc={}; heapDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heapDesc.NumDescriptors=Frames*Stride; heapDesc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  Check(d->CreateDescriptorHeap(&heapDesc,IID_PPV_ARGS(&heap))); increment=d->GetDescriptorHandleIncrementSize(heapDesc.Type);
  D3D12_HEAP_PROPERTIES upload={}; upload.Type=D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC buffer={}; buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Width=Frames*256; buffer.Height=1; buffer.DepthOrArraySize=1; buffer.MipLevels=1; buffer.SampleDesc.Count=1; buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  Check(d->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&constants))); Check(constants->Map(0,nullptr,(void**)&mapped));
  for(uint32_t i=0;i<5;++i) EnsureTexture(i);
 }
 void Srv(ID3D12Resource* texture,uint32_t slot,bool array=false,bool depth=false) {
  if(descriptorInitialized[slot] && descriptorResources[slot].Get()==texture) return;
  descriptorInitialized[slot]=true; descriptorResources[slot]=texture;
  if(!texture) { D3D12_SHADER_RESOURCE_VIEW_DESC v={}; v.Format=DXGI_FORMAT_R32_FLOAT; v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels=1; device->CreateShaderResourceView(nullptr,&v,Cpu(slot)); return; }
  auto desc=texture->GetDesc(); D3D12_SHADER_RESOURCE_VIEW_DESC v={}; v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Format=desc.Format;
  if(depth) { if(v.Format==DXGI_FORMAT_R32G8X24_TYPELESS || v.Format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT) v.Format=DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; else if(v.Format==DXGI_FORMAT_R24G8_TYPELESS || v.Format==DXGI_FORMAT_D24_UNORM_S8_UINT) v.Format=DXGI_FORMAT_R24_UNORM_X8_TYPELESS; else if(v.Format==DXGI_FORMAT_R32_TYPELESS || v.Format==DXGI_FORMAT_D32_FLOAT) v.Format=DXGI_FORMAT_R32_FLOAT; }
  else switch(v.Format) {
   case DXGI_FORMAT_R8G8B8A8_TYPELESS: v.Format=DXGI_FORMAT_R8G8B8A8_UNORM; break;
   case DXGI_FORMAT_B8G8R8A8_TYPELESS: v.Format=DXGI_FORMAT_B8G8R8A8_UNORM; break;
   case DXGI_FORMAT_R16G16B16A16_TYPELESS: v.Format=DXGI_FORMAT_R16G16B16A16_FLOAT; break;
   case DXGI_FORMAT_R16G16_TYPELESS: v.Format=DXGI_FORMAT_R16G16_UNORM; break;
   case DXGI_FORMAT_R16_TYPELESS: v.Format=DXGI_FORMAT_R16_FLOAT; break;
   case DXGI_FORMAT_R32_TYPELESS: v.Format=DXGI_FORMAT_R32_FLOAT; break;
   default: break;
  }
  if(array) { v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY; v.Texture2DArray.MipLevels=1; v.Texture2DArray.ArraySize=1; }
  else { v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels=1; }
  device->CreateShaderResourceView(texture,&v,Cpu(slot));
 }
 void Uav(ID3D12Resource* texture,uint32_t slot,bool array=false) { if(descriptorInitialized[slot] && descriptorResources[slot].Get()==texture) return; descriptorInitialized[slot]=true; descriptorResources[slot]=texture; D3D12_UNORDERED_ACCESS_VIEW_DESC v={}; v.Format=texture ? texture->GetDesc().Format : DXGI_FORMAT_R32_FLOAT; v.ViewDimension=array?D3D12_UAV_DIMENSION_TEXTURE2DARRAY:D3D12_UAV_DIMENSION_TEXTURE2D; if(array) v.Texture2DArray.ArraySize=1; device->CreateUnorderedAccessView(texture,nullptr,&v,Cpu(slot)); }
 void Execute(ID3D12GraphicsCommandList* cmd,const NrdGpuFrame& f,ID3D12Resource* const* inputs,ID3D12Resource* output,ID3D12Resource* debugOutput) {
  const bool ambientOcclusion = signal==BackendSignal::AmbientOcclusion;
  const bool megaLights = isMegaLights();
  const bool blend = f.reserved[2] > 0 && f.reserved[2] < 1 && !f.debugMode;
  if (blend && !blendOutput) {
   // Devices without typed UAV loads can still run the standard full-weight shader.
   auto code=Read(blendShader);
   D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
   pipeline.pRootSignature=root.Get();
   pipeline.CS={code.data(),code.size()};
   Check(device->CreateComputePipelineState(&pipeline,IID_PPV_ARGS(&blendOutput)));
  }
  if(f.resourceSize[0]!=width || f.resourceSize[1]!=height || !f.rectSize[0] || !f.rectSize[1] || f.rectOrigin[0]+f.rectSize[0]>width || f.rectOrigin[1]+f.rectSize[1]>height) throw std::runtime_error("NRD viewport mismatch");
  if(commandType!=D3D12_COMMAND_LIST_TYPE_BUNDLE && commandType!=cmd->GetType()) throw std::runtime_error("NRD queue type changed without recreating its context");
  commandType=cmd->GetType();
  // NRI's legacy barriers use both shader-read bits on DIRECT lists, even for
  // compute shaders. Match that exact state instead of guessing from stages.
  readState=commandType==D3D12_COMMAND_LIST_TYPE_DIRECT ? D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  const bool confidenceActive=f.confidenceEnabled!=0;
  if(confidenceActive || f.debugMode==12) EnsureTexture(6);
  if(confidenceActive) for(uint32_t i : {7,8,9,10}) EnsureTexture(i);
  if(f.debugMode==11) EnsureTexture(5);
  if(!inputsInitialized) {
   // Once-only initialization keeps unused FP16 samples finite. Later invalid
   // pixels only update viewZ, without rewriting all remaining input textures.
   if(!NrdGpuClear(cmd,textures[0].Get()) || !NrdGpuClear(cmd,textures[3].Get())) throw std::runtime_error("Cannot initialize NRD inputs");
   D3D12_RESOURCE_BARRIER barriers[2]={}; for(int i=0;i<2;++i) { barriers[i].Type=D3D12_RESOURCE_BARRIER_TYPE_UAV; barriers[i].UAV.pResource=textures[i==0 ? 0 : 3].Get(); }
   cmd->ResourceBarrier(2,barriers); inputsInitialized=true;
  }
  const uint32_t ring=frame%Frames,base=ring*Stride;
  for(int i=0;i<6;++i) {
   if(!inputs[i] && !(ambientOcclusion && i<2) && !(megaLights && i==1)) throw std::runtime_error("Missing NRD input");
   Srv(inputs[i],base+i,i<2 && !megaLights,i==2);
  }
  Srv(textures[4].Get(),base+6); Srv(textures[5].Get(),base+7); Srv(textures[3].Get(),base+8);
  Srv(textures[8].Get(),base+9); Srv(textures[9].Get(),base+10); Srv(textures[10].Get(),base+11); Srv(textures[6].Get(),base+12);
  Srv(textures[1].Get(),base+13);
  Srv(textures[2].Get(),base+14);
  for(int i=0;i<4;++i) Uav(textures[i].Get(),base+15+i);
  Uav(output,base+19,!megaLights); Uav(debugOutput ? debugOutput : output,base+20); Uav(textures[6].Get(),base+21); Uav(textures[7].Get(),base+22);
  const bool classificationChanged=f.materialIDsEnabled!=lastMaterialIDs || f.firstPersonMaskEnabled!=lastFirstPerson || f.materialMetalThreshold!=lastMetalThreshold || f.materialStrandTweaks!=lastStrandTweaks || f.strandThickness!=lastStrandThickness;
  const bool reset=first || classificationChanged || f.common.frameIndex!=lastFrame+1 || f.resetGeneration!=resetGeneration || f.common.accumulationMode!=nrd::AccumulationMode::CONTINUE || (f.confidenceEnabled!=0)!=lastConfidenceEnabled;
  auto upload=f; upload.historyValid=!reset;
  memcpy(upload.previousRectOrigin,previousOrigin,sizeof(previousOrigin)); memcpy(upload.previousRectSize,previousSize,sizeof(previousSize));
  static_assert(sizeof(NrdGpuFrame)-offsetof(NrdGpuFrame,resourceSize)==224,"Shader constants mismatch");
  memcpy(mapped+ring*256,&upload.resourceSize,224);
  for(uint32_t i : {0,1,2,3}) Transition(i,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  if(confidenceActive || f.debugMode==12) Transition(6,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  if(confidenceActive) { Transition(7,D3D12_RESOURCE_STATE_UNORDERED_ACCESS); for(uint32_t i : {8,9,10}) Transition(i,readState); }
  Flush(cmd);
  auto bind=[&](ID3D12PipelineState* pipeline) { ID3D12DescriptorHeap* heaps[]={heap.Get()}; cmd->SetDescriptorHeaps(1,heaps); cmd->SetComputeRootSignature(root.Get()); cmd->SetComputeRootConstantBufferView(0,constants->GetGPUVirtualAddress()+ring*256); cmd->SetComputeRootDescriptorTable(1,Gpu(base)); cmd->SetPipelineState(pipeline); };
  bind(confidenceActive ? prepare.Get() : prepareNoConfidence.Get()); cmd->Dispatch((f.rectSize[0]+7)/8,(f.rectSize[1]+7)/8,1);
  for(uint32_t i : {0,1,2,3}) Transition(i,readState);
  if(confidenceActive || f.debugMode==12) Transition(6,readState);
  Flush(cmd);
  auto common=f.common; common.isHistoryConfidenceAvailable=f.confidenceEnabled!=0; if(reset) common.accumulationMode=nrd::AccumulationMode::CLEAR_AND_RESTART;
  common.cameraAttachedReflectionMaterialID=f.materialIDsEnabled && f.firstPersonMaskEnabled ? 3.0f : 999.0f;
  common.strandMaterialID=f.materialIDsEnabled && f.materialStrandTweaks ? 2.0f : 999.0f;
  common.strandThickness=f.strandThickness;
  lastFrame=f.common.frameIndex; resetGeneration=f.resetGeneration;
  auto settings=f.relax; settings.minMaterialForSpecular=f.materialIDsEnabled ? 0.0f : 4.0f;
  if(!settingsValid || memcmp(&settings,&lastSettings,sizeof(settings))!=0) {
   if(integration.SetDenoiserSettings(1,&settings)!=nrd::Result::SUCCESS) throw std::runtime_error("RELAX settings rejected");
   memcpy(&lastSettings,&settings,sizeof(settings)); settingsValid=true;
  }
  integration.NewFrame();
  if(integration.SetCommonSettings(common)!=nrd::Result::SUCCESS) {
   if(ambientOcclusion || megaLights) throw std::runtime_error("NRD frame settings rejected");
   bind(output->GetDesc().Format==DXGI_FORMAT_R16G16B16A16_FLOAT ? fallbackMoment.Get() : fallback.Get()); cmd->Dispatch((f.rectSize[0]+7)/8,(f.rectSize[1]+7)/8,1); first=false; ++frame; throw std::runtime_error("NRD frame settings rejected; raw fallback written"); }
  nrd::ResourceSnapshot snapshot={};
  const nrd::ResourceType slots[]={
   usesDiffuseDenoiser() ? nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST : nrd::ResourceType::IN_SPEC_RADIANCE_HITDIST,
   nrd::ResourceType::IN_NORMAL_ROUGHNESS,nrd::ResourceType::IN_VIEWZ,nrd::ResourceType::IN_MV,
   usesDiffuseDenoiser() ? nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST : nrd::ResourceType::OUT_SPEC_RADIANCE_HITDIST,
   nrd::ResourceType::OUT_VALIDATION
  };
  auto setResource=[&](nrd::ResourceType slot,uint32_t i) {
   nrd::Resource r={}; r.nri.texture=wrapped[i]; const bool storage=states[i]==D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
   r.state.access=storage ? nri::AccessBits::SHADER_RESOURCE_STORAGE : nri::AccessBits::SHADER_RESOURCE;
   r.state.layout=storage ? nri::Layout::SHADER_RESOURCE_STORAGE : nri::Layout::SHADER_RESOURCE;
   r.state.stages=nri::StageBits::COMPUTE_SHADER; r.userArg=&states[i]; snapshot.SetResource(slot,r);
  };
  for(uint32_t i=0;i<5;++i) setResource(slots[i],i);
  if(f.debugMode==11) setResource(slots[5],5);
  if(confidenceActive) setResource(usesDiffuseDenoiser() ? nrd::ResourceType::IN_DIFF_CONFIDENCE : nrd::ResourceType::IN_SPEC_CONFIDENCE,6);
  auto found=commandBuffers.find(cmd);
  if(found==commandBuffers.end()) {
   if(commandBuffers.size()>=64) { for(auto& item:commandBuffers) core.DestroyCommandBuffer(item.second); commandBuffers.clear(); }
   nri::CommandBufferD3D12Desc native={}; native.d3d12CommandList=cmd; nri::CommandBuffer* wrappedCommand=nullptr;
   if(wrapper.CreateCommandBufferD3D12(*nriDevice,native,wrappedCommand)!=nri::Result::SUCCESS) throw std::runtime_error("Cannot wrap command list");
   found=commandBuffers.emplace(cmd,wrappedCommand).first;
  }
  const nrd::Identifier id=1;
  integration.Denoise(&id,1,*found->second,snapshot);
  for(size_t i=0;i<snapshot.uniqueNum;++i) {
   auto& r=snapshot.unique[i]; auto& state=*static_cast<D3D12_RESOURCE_STATES*>(r.userArg);
   state=((uint64_t)r.state.access&(uint64_t)nri::AccessBits::SHADER_RESOURCE_STORAGE) ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : readState;
  }
  Transition(4,readState);
  if(f.debugMode==11) Transition(5,readState);
  Flush(cmd);
  if (ambientOcclusion) {
   // The AO preparation pass read the native UAV in place. Finish that read before writing the filtered result.
   D3D12_RESOURCE_BARRIER barrier{};
   barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
   barrier.UAV.pResource=output;
   cmd->ResourceBarrier(1,&barrier);
  }
  if(blend) bind(blendOutput.Get());
  else if(megaLights) bind(unpack.Get());
  else bind(output->GetDesc().Format==DXGI_FORMAT_R16G16B16A16_FLOAT ? (f.debugMode ? debugMoment.Get() : unpackMoment.Get()) : (f.debugMode ? debugUnpack.Get() : unpack.Get()));
  cmd->Dispatch((f.rectSize[0]+7)/8,(f.rectSize[1]+7)/8,1);
  if(confidenceActive) {
   const uint32_t currentIndices[]={2,1,7};
   for(uint32_t i=0;i<3;++i) { std::swap(textures[currentIndices[i]],textures[8+i]); std::swap(wrapped[currentIndices[i]],wrapped[8+i]); std::swap(states[currentIndices[i]],states[8+i]); }
  }
  memcpy(previousOrigin,f.rectOrigin,sizeof(previousOrigin)); memcpy(previousSize,f.rectSize,sizeof(previousSize)); lastConfidenceEnabled=f.confidenceEnabled!=0;
  lastMaterialIDs=f.materialIDsEnabled; lastFirstPerson=f.firstPersonMaskEnabled; lastMetalThreshold=f.materialMetalThreshold; lastStrandTweaks=f.materialStrandTweaks; lastStrandThickness=f.strandThickness;
  first=false; ++frame;
 }
};
void* NrdGpuCreate(ID3D12Device* d,ID3D12CommandQueue* q,uint16_t w,uint16_t h,const wchar_t* shaders) { try { if(!d||!q||!w||!h||!shaders) throw std::runtime_error("Invalid NRD creation arguments"); auto context=std::make_unique<GpuContext>(); context->Initialize(d,q,w,h,shaders); Error.clear(); return context.release(); } catch(const std::exception& e) { Error=e.what(); return nullptr; } }
void NrdGpuDestroy(void* context) { delete static_cast<GpuContext*>(context); }
int NrdGpuExecute(void* context,ID3D12GraphicsCommandList* cmd,const NrdGpuFrame* frame,ID3D12Resource* const* inputs,ID3D12Resource* output,ID3D12Resource* debugOutput) { try { if(!context||!cmd||!frame||!inputs||!output) throw std::runtime_error("Invalid NRD execute arguments"); static_cast<GpuContext*>(context)->Execute(cmd,*frame,inputs,output,debugOutput); Error.clear(); return 1; } catch(const std::exception& e) { Error=e.what(); NrdGpuClear(cmd,output); if(debugOutput) NrdGpuClear(cmd,debugOutput); return 0; } }
const char* NrdGpuLastError() { return Error.c_str(); }






int NrdGpuExecutePreserveOutput(void* context,ID3D12GraphicsCommandList* cmd,const NrdGpuFrame* frame,ID3D12Resource* const* inputs,ID3D12Resource* output,ID3D12Resource* debugOutput) { try { if(!context||!cmd||!frame||!inputs||!output) throw std::runtime_error("Invalid NRD execute arguments"); static_cast<GpuContext*>(context)->Execute(cmd,*frame,inputs,output,debugOutput); Error.clear(); return 1; } catch(const std::exception& e) { Error=e.what(); return 0; } }

extern "C" __declspec(dllexport)
void* NrdGpuCreateDiffuseAO(ID3D12Device* device, ID3D12CommandQueue* queue,
                            uint16_t width, uint16_t height, const wchar_t* shaders) {
    try {
        if(!device || !queue || !width || !height || !shaders) throw std::runtime_error("Invalid NRD AO creation arguments");
        auto context=std::make_unique<GpuContext>();
        context->Initialize(device,queue,width,height,shaders,BackendSignal::AmbientOcclusion);
        Error.clear();
        return context.release();
    } catch(const std::exception& error) {
        Error=error.what();
        return nullptr;
    }
}

extern "C" __declspec(dllexport)
void* NrdGpuCreateMegaLights(ID3D12Device* device, ID3D12CommandQueue* queue,
                             uint16_t width, uint16_t height, const wchar_t* shaders, bool specular) {
    try {
        if(!device || !queue || !width || !height || !shaders) throw std::runtime_error("Invalid MegaLights creation arguments");
        auto context=std::make_unique<GpuContext>();
        context->Initialize(device,queue,width,height,shaders,specular ? BackendSignal::MegaSpecular : BackendSignal::MegaDiffuse);
        Error.clear();
        return context.release();
    } catch(const std::exception& error) {
        Error=error.what();
        return nullptr;
    }
}
