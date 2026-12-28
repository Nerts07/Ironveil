// The newer interfaces of the device and of command lists: everything in them that does not work yet.
//
// Direct3D itself always offers all of its interfaces, and a program asks with CheckFeatureSupport what really works. Some
// programs need a new interface only for its name. So each function here says that it is missing when somebody calls it.
#pragma once
#include "../common/log.h"

namespace ironveil {

template <typename Base>
class DeviceGaps : public Base {
public:
    HRESULT STDMETHODCALLTYPE SetEventOnMultipleFenceCompletion(ID3D12Fence* const*, const UINT64*, UINT, D3D12_MULTIPLE_FENCE_WAIT_FLAGS,
                                                                HANDLE) override { return NotImplemented("ID3D12Device1::SetEventOnMultipleFenceCompletion"); }
    HRESULT STDMETHODCALLTYPE SetResidencyPriority(UINT, ID3D12Pageable* const*,
                                                   const D3D12_RESIDENCY_PRIORITY*) override { return NotImplemented("ID3D12Device1::SetResidencyPriority"); }
    HRESULT STDMETHODCALLTYPE CreatePipelineState(const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID,
                                                  void**) override { return NotImplemented("ID3D12Device2::CreatePipelineState"); }
    HRESULT STDMETHODCALLTYPE OpenExistingHeapFromAddress(const void*, REFIID, void**) override { return NotImplemented("ID3D12Device3::OpenExistingHeapFromAddress"); }
    HRESULT STDMETHODCALLTYPE OpenExistingHeapFromFileMapping(HANDLE, REFIID,
                                                              void**) override { return NotImplemented("ID3D12Device3::OpenExistingHeapFromFileMapping"); }
    HRESULT STDMETHODCALLTYPE CreateProtectedResourceSession(const D3D12_PROTECTED_RESOURCE_SESSION_DESC*, REFIID,
                                                             void**) override { return NotImplemented("ID3D12Device4::CreateProtectedResourceSession"); }
    HRESULT STDMETHODCALLTYPE CreateCommittedResource1(const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES,
                                                       const D3D12_CLEAR_VALUE*, ID3D12ProtectedResourceSession*, REFIID,
                                                       void**) override { return NotImplemented("ID3D12Device4::CreateCommittedResource1"); }
    HRESULT STDMETHODCALLTYPE CreateHeap1(const D3D12_HEAP_DESC*, ID3D12ProtectedResourceSession*, REFIID,
                                          void**) override { return NotImplemented("ID3D12Device4::CreateHeap1"); }
    HRESULT STDMETHODCALLTYPE CreateReservedResource1(const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, ID3D12ProtectedResourceSession*,
                                                      REFIID, void**) override { return NotImplemented("ID3D12Device4::CreateReservedResource1"); }
    HRESULT STDMETHODCALLTYPE CreateLifetimeTracker(ID3D12LifetimeOwner*, REFIID, void**) override { return NotImplemented("ID3D12Device5::CreateLifetimeTracker"); }
    void STDMETHODCALLTYPE RemoveDevice() override { NotImplemented("ID3D12Device5::RemoveDevice"); }
    HRESULT STDMETHODCALLTYPE EnumerateMetaCommands(UINT*, D3D12_META_COMMAND_DESC*) override { return NotImplemented("ID3D12Device5::EnumerateMetaCommands"); }
    HRESULT STDMETHODCALLTYPE EnumerateMetaCommandParameters(REFGUID, D3D12_META_COMMAND_PARAMETER_STAGE, UINT*, UINT*,
                                                             D3D12_META_COMMAND_PARAMETER_DESC*) override { return NotImplemented("ID3D12Device5::EnumerateMetaCommandParameters"); }
    HRESULT STDMETHODCALLTYPE CreateMetaCommand(REFGUID, UINT, const void*, SIZE_T, REFIID,
                                                void**) override { return NotImplemented("ID3D12Device5::CreateMetaCommand"); }
    HRESULT STDMETHODCALLTYPE CreateStateObject(const D3D12_STATE_OBJECT_DESC*, REFIID, void**) override { return NotImplemented("ID3D12Device5::CreateStateObject"); }
    void STDMETHODCALLTYPE GetRaytracingAccelerationStructurePrebuildInfo(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS*,
                                                                          D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO*) override { NotImplemented("ID3D12Device5::GetRaytracingAccelerationStructurePrebuildInfo"); }
    D3D12_DRIVER_MATCHING_IDENTIFIER_STATUS STDMETHODCALLTYPE CheckDriverMatchingIdentifier(D3D12_SERIALIZED_DATA_TYPE,
                                                                                            const D3D12_SERIALIZED_DATA_DRIVER_MATCHING_IDENTIFIER*) override { NotImplemented("ID3D12Device5::CheckDriverMatchingIdentifier"); return D3D12_DRIVER_MATCHING_IDENTIFIER_UNSUPPORTED_TYPE; }
    HRESULT STDMETHODCALLTYPE SetBackgroundProcessingMode(D3D12_BACKGROUND_PROCESSING_MODE, D3D12_MEASUREMENTS_ACTION, HANDLE,
                                                          BOOL*) override { return NotImplemented("ID3D12Device6::SetBackgroundProcessingMode"); }
    HRESULT STDMETHODCALLTYPE AddToStateObject(const D3D12_STATE_OBJECT_DESC*, ID3D12StateObject*, REFIID,
                                               void**) override { return NotImplemented("ID3D12Device7::AddToStateObject"); }
    HRESULT STDMETHODCALLTYPE CreateProtectedResourceSession1(const D3D12_PROTECTED_RESOURCE_SESSION_DESC1*, REFIID,
                                                              void**) override { return NotImplemented("ID3D12Device7::CreateProtectedResourceSession1"); }
    HRESULT STDMETHODCALLTYPE CreateCommittedResource2(const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC1*, D3D12_RESOURCE_STATES,
                                                       const D3D12_CLEAR_VALUE*, ID3D12ProtectedResourceSession*, REFIID,
                                                       void**) override { return NotImplemented("ID3D12Device8::CreateCommittedResource2"); }
    HRESULT STDMETHODCALLTYPE CreatePlacedResource1(ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC1*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID,
                                                    void**) override { return NotImplemented("ID3D12Device8::CreatePlacedResource1"); }
    void STDMETHODCALLTYPE CreateSamplerFeedbackUnorderedAccessView(ID3D12Resource*, ID3D12Resource*,
                                                                    D3D12_CPU_DESCRIPTOR_HANDLE) override { NotImplemented("ID3D12Device8::CreateSamplerFeedbackUnorderedAccessView"); }
    void STDMETHODCALLTYPE GetCopyableFootprints1(const D3D12_RESOURCE_DESC1*, UINT, UINT, UINT64, D3D12_PLACED_SUBRESOURCE_FOOTPRINT*, UINT*, UINT64*,
                                                  UINT64*) override { NotImplemented("ID3D12Device8::GetCopyableFootprints1"); }
    HRESULT STDMETHODCALLTYPE CreateShaderCacheSession(const D3D12_SHADER_CACHE_SESSION_DESC*, REFIID,
                                                       void**) override { return NotImplemented("ID3D12Device9::CreateShaderCacheSession"); }
    HRESULT STDMETHODCALLTYPE ShaderCacheControl(D3D12_SHADER_CACHE_KIND_FLAGS,
                                                 D3D12_SHADER_CACHE_CONTROL_FLAGS) override { return NotImplemented("ID3D12Device9::ShaderCacheControl"); }
    HRESULT STDMETHODCALLTYPE CreateCommandQueue1(const D3D12_COMMAND_QUEUE_DESC*, REFIID, REFIID,
                                                  void**) override { return NotImplemented("ID3D12Device9::CreateCommandQueue1"); }
    HRESULT STDMETHODCALLTYPE CreateCommittedResource3(const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC1*, D3D12_BARRIER_LAYOUT,
                                                       const D3D12_CLEAR_VALUE*, ID3D12ProtectedResourceSession*, UINT32, const DXGI_FORMAT*, REFIID,
                                                       void**) override { return NotImplemented("ID3D12Device10::CreateCommittedResource3"); }
    HRESULT STDMETHODCALLTYPE CreatePlacedResource2(ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC1*, D3D12_BARRIER_LAYOUT, const D3D12_CLEAR_VALUE*, UINT32,
                                                    const DXGI_FORMAT*, REFIID, void**) override { return NotImplemented("ID3D12Device10::CreatePlacedResource2"); }
    HRESULT STDMETHODCALLTYPE CreateReservedResource2(const D3D12_RESOURCE_DESC*, D3D12_BARRIER_LAYOUT, const D3D12_CLEAR_VALUE*, ID3D12ProtectedResourceSession*,
                                                      UINT32, const DXGI_FORMAT*, REFIID,
                                                      void**) override { return NotImplemented("ID3D12Device10::CreateReservedResource2"); }
#ifdef _WIN32  // see IRONVEIL_RETURNS_STRUCT
    D3D12_RESOURCE_ALLOCATION_INFO* STDMETHODCALLTYPE GetResourceAllocationInfo1(D3D12_RESOURCE_ALLOCATION_INFO* result, UINT, UINT, const D3D12_RESOURCE_DESC*,
                                                                                 D3D12_RESOURCE_ALLOCATION_INFO1*) override { NotImplemented("ID3D12Device4::GetResourceAllocationInfo1"); *result = {UINT64_MAX, 0}; return result; }
    D3D12_RESOURCE_ALLOCATION_INFO* STDMETHODCALLTYPE GetResourceAllocationInfo2(D3D12_RESOURCE_ALLOCATION_INFO* result, UINT, UINT, const D3D12_RESOURCE_DESC1*,
                                                                                 D3D12_RESOURCE_ALLOCATION_INFO1*) override { NotImplemented("ID3D12Device8::GetResourceAllocationInfo2"); *result = {UINT64_MAX, 0}; return result; }
#else
    D3D12_RESOURCE_ALLOCATION_INFO STDMETHODCALLTYPE GetResourceAllocationInfo1(UINT, UINT, const D3D12_RESOURCE_DESC*,
                                                                                D3D12_RESOURCE_ALLOCATION_INFO1*) override { NotImplemented("ID3D12Device4::GetResourceAllocationInfo1"); return {UINT64_MAX, 0}; }
    D3D12_RESOURCE_ALLOCATION_INFO STDMETHODCALLTYPE GetResourceAllocationInfo2(UINT, UINT, const D3D12_RESOURCE_DESC1*,
                                                                                D3D12_RESOURCE_ALLOCATION_INFO1*) override { NotImplemented("ID3D12Device8::GetResourceAllocationInfo2"); return {UINT64_MAX, 0}; }
#endif
};

template <typename Base>
class CommandListGaps : public Base {
public:
    using Base::Base;
    void STDMETHODCALLTYPE AtomicCopyBufferUINT(ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT, ID3D12Resource* const*,
                                                const D3D12_SUBRESOURCE_RANGE_UINT64*) override { Missing("AtomicCopyBufferUINT"); }
    void STDMETHODCALLTYPE AtomicCopyBufferUINT64(ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT, ID3D12Resource* const*,
                                                  const D3D12_SUBRESOURCE_RANGE_UINT64*) override { Missing("AtomicCopyBufferUINT64"); }
    void STDMETHODCALLTYPE OMSetDepthBounds(FLOAT, FLOAT) override { Missing("OMSetDepthBounds"); }
    void STDMETHODCALLTYPE SetSamplePositions(UINT, UINT, D3D12_SAMPLE_POSITION*) override { Missing("SetSamplePositions"); }
    void STDMETHODCALLTYPE ResolveSubresourceRegion(ID3D12Resource*, UINT, UINT, UINT, ID3D12Resource*, UINT, D3D12_RECT*, DXGI_FORMAT,
                                                    D3D12_RESOLVE_MODE) override { Missing("ResolveSubresourceRegion"); }
    void STDMETHODCALLTYPE SetViewInstanceMask(UINT) override { Missing("SetViewInstanceMask"); }
    void STDMETHODCALLTYPE WriteBufferImmediate(UINT, const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER*,
                                                const D3D12_WRITEBUFFERIMMEDIATE_MODE*) override { Missing("WriteBufferImmediate"); }
    void STDMETHODCALLTYPE SetProtectedResourceSession(ID3D12ProtectedResourceSession*) override { Missing("SetProtectedResourceSession"); }
    void STDMETHODCALLTYPE BeginRenderPass(UINT, const D3D12_RENDER_PASS_RENDER_TARGET_DESC*, const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC*,
                                           D3D12_RENDER_PASS_FLAGS) override { Missing("BeginRenderPass"); }
    void STDMETHODCALLTYPE EndRenderPass() override { Missing("EndRenderPass"); }
    void STDMETHODCALLTYPE InitializeMetaCommand(ID3D12MetaCommand*, const void*, SIZE_T) override { Missing("InitializeMetaCommand"); }
    void STDMETHODCALLTYPE ExecuteMetaCommand(ID3D12MetaCommand*, const void*, SIZE_T) override { Missing("ExecuteMetaCommand"); }
    void STDMETHODCALLTYPE BuildRaytracingAccelerationStructure(const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC*, UINT,
                                                                const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC*) override { Missing("BuildRaytracingAccelerationStructure"); }
    void STDMETHODCALLTYPE EmitRaytracingAccelerationStructurePostbuildInfo(const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC*, UINT,
                                                                            const D3D12_GPU_VIRTUAL_ADDRESS*) override { Missing("EmitRaytracingAccelerationStructurePostbuildInfo"); }
    void STDMETHODCALLTYPE CopyRaytracingAccelerationStructure(D3D12_GPU_VIRTUAL_ADDRESS, D3D12_GPU_VIRTUAL_ADDRESS,
                                                               D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE) override { Missing("CopyRaytracingAccelerationStructure"); }
    void STDMETHODCALLTYPE SetPipelineState1(ID3D12StateObject*) override { Missing("SetPipelineState1"); }
    void STDMETHODCALLTYPE DispatchRays(const D3D12_DISPATCH_RAYS_DESC*) override { Missing("DispatchRays"); }
    void STDMETHODCALLTYPE RSSetShadingRate(D3D12_SHADING_RATE, const D3D12_SHADING_RATE_COMBINER*) override { Missing("RSSetShadingRate"); }
    void STDMETHODCALLTYPE RSSetShadingRateImage(ID3D12Resource*) override { Missing("RSSetShadingRateImage"); }
    void STDMETHODCALLTYPE DispatchMesh(UINT, UINT, UINT) override { Missing("DispatchMesh"); }
    void STDMETHODCALLTYPE Barrier(UINT32, const D3D12_BARRIER_GROUP*) override { Missing("Barrier"); }

protected:
    virtual void Missing(const char* what) = 0;  // makes sure that the list is never executed
};

}  // namespace ironveil
