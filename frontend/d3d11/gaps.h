// The Direct3D 11 device on top of Direct3D 12: everything that it cannot do.
//
// It can make nothing, so nothing is ever set in its context. Functions that make or change something say that they are missing
// when somebody calls them. Those that ask what is set have a right answer: nothing, or what Direct3D begins with.
#pragma once
#include <algorithm>

#include "../common/log.h"

namespace ironveil {

template <typename T>
HRESULT Nothing(const char* what, T** result) {  // leaves no garbage where the program expects an object
    if (result) *result = nullptr;
    return NotImplemented(what);
}
template <typename T>
void Empty(T* values, UINT count = 1) {
    if (values) std::fill_n(values, count, T{});
}

template <typename Base>
class On12DeviceGaps : public Base {
public:
    HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer** result) override { return Nothing("ID3D11Device::CreateBuffer", result); }
    HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D11_TEXTURE1D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture1D** result) override { return Nothing("ID3D11Device::CreateTexture1D", result); }
    HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D** result) override { return Nothing("ID3D11Device::CreateTexture2D", result); }
    HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture3D** result) override { return Nothing("ID3D11Device::CreateTexture3D", result); }
    HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D11Resource*, const D3D11_SHADER_RESOURCE_VIEW_DESC*, ID3D11ShaderResourceView** result) override { return Nothing("ID3D11Device::CreateShaderResourceView", result); }
    HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D11Resource*, const D3D11_UNORDERED_ACCESS_VIEW_DESC*, ID3D11UnorderedAccessView** result) override { return Nothing("ID3D11Device::CreateUnorderedAccessView", result); }
    HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource*, const D3D11_RENDER_TARGET_VIEW_DESC*, ID3D11RenderTargetView** result) override { return Nothing("ID3D11Device::CreateRenderTargetView", result); }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource*, const D3D11_DEPTH_STENCIL_VIEW_DESC*, ID3D11DepthStencilView** result) override { return Nothing("ID3D11Device::CreateDepthStencilView", result); }
    HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC*, UINT, const void*, SIZE_T, ID3D11InputLayout** result) override { return Nothing("ID3D11Device::CreateInputLayout", result); }
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader** result) override { return Nothing("ID3D11Device::CreateVertexShader", result); }
    HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11GeometryShader** result) override { return Nothing("ID3D11Device::CreateGeometryShader", result); }
    HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(const void*, SIZE_T, const D3D11_SO_DECLARATION_ENTRY*, UINT, const UINT*, UINT, UINT,
                                                                   ID3D11ClassLinkage*, ID3D11GeometryShader** result) override { return Nothing("ID3D11Device::CreateGeometryShaderWithStreamOutput", result); }
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader** result) override { return Nothing("ID3D11Device::CreatePixelShader", result); }
    HRESULT STDMETHODCALLTYPE CreateHullShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11HullShader** result) override { return Nothing("ID3D11Device::CreateHullShader", result); }
    HRESULT STDMETHODCALLTYPE CreateDomainShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11DomainShader** result) override { return Nothing("ID3D11Device::CreateDomainShader", result); }
    HRESULT STDMETHODCALLTYPE CreateComputeShader(const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11ComputeShader** result) override { return Nothing("ID3D11Device::CreateComputeShader", result); }
    HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage** result) override { return Nothing("ID3D11Device::CreateClassLinkage", result); }
    HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC*, ID3D11BlendState** result) override { return Nothing("ID3D11Device::CreateBlendState", result); }
    HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC*, ID3D11DepthStencilState** result) override { return Nothing("ID3D11Device::CreateDepthStencilState", result); }
    HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC*, ID3D11RasterizerState** result) override { return Nothing("ID3D11Device::CreateRasterizerState", result); }
    HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC*, ID3D11SamplerState** result) override { return Nothing("ID3D11Device::CreateSamplerState", result); }
    HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC*, ID3D11Query** result) override { return Nothing("ID3D11Device::CreateQuery", result); }
    HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D11_QUERY_DESC*, ID3D11Predicate** result) override { return Nothing("ID3D11Device::CreatePredicate", result); }
    HRESULT STDMETHODCALLTYPE CreateCounter(const D3D11_COUNTER_DESC*, ID3D11Counter** result) override { return Nothing("ID3D11Device::CreateCounter", result); }
    HRESULT STDMETHODCALLTYPE CreateDeferredContext(UINT, ID3D11DeviceContext** result) override { return Nothing("ID3D11Device::CreateDeferredContext", result); }
    HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE, REFIID, void** result) override { return Nothing("ID3D11Device::OpenSharedResource", result); }
    HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT, UINT* support) override { Empty(support); return NotImplemented("ID3D11Device::CheckFormatSupport"); }
    HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT, UINT, UINT* levels) override { Empty(levels); return NotImplemented("ID3D11Device::CheckMultisampleQualityLevels"); }
    void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO* info) override { Empty(info); }  // there are none
    HRESULT STDMETHODCALLTYPE CheckCounter(const D3D11_COUNTER_DESC*, D3D11_COUNTER_TYPE*, UINT*, LPSTR, UINT*, LPSTR, UINT*, LPSTR, UINT*) override { return NotImplemented("ID3D11Device::CheckCounter"); }
};

template <typename Base>
class On12ContextGaps : public Base {
public:
    void STDMETHODCALLTYPE VSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::VSSetConstantBuffers"); }
    void STDMETHODCALLTYPE PSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::PSSetShaderResources"); }
    void STDMETHODCALLTYPE PSSetShader(ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::PSSetShader"); }
    void STDMETHODCALLTYPE PSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::PSSetSamplers"); }
    void STDMETHODCALLTYPE VSSetShader(ID3D11VertexShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::VSSetShader"); }
    void STDMETHODCALLTYPE DrawIndexed(UINT, UINT, INT) override { NotImplemented("ID3D11DeviceContext::DrawIndexed"); }
    void STDMETHODCALLTYPE Draw(UINT, UINT) override { NotImplemented("ID3D11DeviceContext::Draw"); }
    HRESULT STDMETHODCALLTYPE Map(ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE* result) override { Empty(result); return NotImplemented("ID3D11DeviceContext::Map"); }
    void STDMETHODCALLTYPE Unmap(ID3D11Resource*, UINT) override { NotImplemented("ID3D11DeviceContext::Unmap"); }
    void STDMETHODCALLTYPE PSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::PSSetConstantBuffers"); }
    void STDMETHODCALLTYPE IASetInputLayout(ID3D11InputLayout*) override { NotImplemented("ID3D11DeviceContext::IASetInputLayout"); }
    void STDMETHODCALLTYPE IASetVertexBuffers(UINT, UINT, ID3D11Buffer* const*, const UINT*, const UINT*) override { NotImplemented("ID3D11DeviceContext::IASetVertexBuffers"); }
    void STDMETHODCALLTYPE IASetIndexBuffer(ID3D11Buffer*, DXGI_FORMAT, UINT) override { NotImplemented("ID3D11DeviceContext::IASetIndexBuffer"); }
    void STDMETHODCALLTYPE DrawIndexedInstanced(UINT, UINT, UINT, INT, UINT) override { NotImplemented("ID3D11DeviceContext::DrawIndexedInstanced"); }
    void STDMETHODCALLTYPE DrawInstanced(UINT, UINT, UINT, UINT) override { NotImplemented("ID3D11DeviceContext::DrawInstanced"); }
    void STDMETHODCALLTYPE GSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::GSSetConstantBuffers"); }
    void STDMETHODCALLTYPE GSSetShader(ID3D11GeometryShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::GSSetShader"); }
    void STDMETHODCALLTYPE IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY) override { NotImplemented("ID3D11DeviceContext::IASetPrimitiveTopology"); }
    void STDMETHODCALLTYPE VSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::VSSetShaderResources"); }
    void STDMETHODCALLTYPE VSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::VSSetSamplers"); }
    void STDMETHODCALLTYPE Begin(ID3D11Asynchronous*) override { NotImplemented("ID3D11DeviceContext::Begin"); }
    void STDMETHODCALLTYPE End(ID3D11Asynchronous*) override { NotImplemented("ID3D11DeviceContext::End"); }
    HRESULT STDMETHODCALLTYPE GetData(ID3D11Asynchronous*, void*, UINT, UINT) override { return NotImplemented("ID3D11DeviceContext::GetData"); }
    void STDMETHODCALLTYPE SetPredication(ID3D11Predicate*, BOOL) override { NotImplemented("ID3D11DeviceContext::SetPredication"); }
    void STDMETHODCALLTYPE GSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::GSSetShaderResources"); }
    void STDMETHODCALLTYPE GSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::GSSetSamplers"); }
    void STDMETHODCALLTYPE OMSetRenderTargets(UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*) override { NotImplemented("ID3D11DeviceContext::OMSetRenderTargets"); }
    void STDMETHODCALLTYPE OMSetRenderTargetsAndUnorderedAccessViews(UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                                                     ID3D11UnorderedAccessView* const*, const UINT*) override { NotImplemented("ID3D11DeviceContext::OMSetRenderTargetsAndUnorderedAccessViews"); }
    void STDMETHODCALLTYPE OMSetBlendState(ID3D11BlendState*, const FLOAT [4], UINT) override { NotImplemented("ID3D11DeviceContext::OMSetBlendState"); }
    void STDMETHODCALLTYPE OMSetDepthStencilState(ID3D11DepthStencilState*, UINT) override { NotImplemented("ID3D11DeviceContext::OMSetDepthStencilState"); }
    void STDMETHODCALLTYPE SOSetTargets(UINT, ID3D11Buffer* const*, const UINT*) override { NotImplemented("ID3D11DeviceContext::SOSetTargets"); }
    void STDMETHODCALLTYPE DrawAuto() override { NotImplemented("ID3D11DeviceContext::DrawAuto"); }
    void STDMETHODCALLTYPE DrawIndexedInstancedIndirect(ID3D11Buffer*, UINT) override { NotImplemented("ID3D11DeviceContext::DrawIndexedInstancedIndirect"); }
    void STDMETHODCALLTYPE DrawInstancedIndirect(ID3D11Buffer*, UINT) override { NotImplemented("ID3D11DeviceContext::DrawInstancedIndirect"); }
    void STDMETHODCALLTYPE Dispatch(UINT, UINT, UINT) override { NotImplemented("ID3D11DeviceContext::Dispatch"); }
    void STDMETHODCALLTYPE DispatchIndirect(ID3D11Buffer*, UINT) override { NotImplemented("ID3D11DeviceContext::DispatchIndirect"); }
    void STDMETHODCALLTYPE RSSetState(ID3D11RasterizerState*) override { NotImplemented("ID3D11DeviceContext::RSSetState"); }
    void STDMETHODCALLTYPE RSSetViewports(UINT, const D3D11_VIEWPORT*) override { NotImplemented("ID3D11DeviceContext::RSSetViewports"); }
    void STDMETHODCALLTYPE RSSetScissorRects(UINT, const D3D11_RECT*) override { NotImplemented("ID3D11DeviceContext::RSSetScissorRects"); }
    void STDMETHODCALLTYPE CopySubresourceRegion(ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*) override { NotImplemented("ID3D11DeviceContext::CopySubresourceRegion"); }
    void STDMETHODCALLTYPE CopyResource(ID3D11Resource*, ID3D11Resource*) override { NotImplemented("ID3D11DeviceContext::CopyResource"); }
    void STDMETHODCALLTYPE UpdateSubresource(ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT) override { NotImplemented("ID3D11DeviceContext::UpdateSubresource"); }
    void STDMETHODCALLTYPE CopyStructureCount(ID3D11Buffer*, UINT, ID3D11UnorderedAccessView*) override { NotImplemented("ID3D11DeviceContext::CopyStructureCount"); }
    void STDMETHODCALLTYPE ClearRenderTargetView(ID3D11RenderTargetView*, const FLOAT [4]) override { NotImplemented("ID3D11DeviceContext::ClearRenderTargetView"); }
    void STDMETHODCALLTYPE ClearUnorderedAccessViewUint(ID3D11UnorderedAccessView*, const UINT [4]) override { NotImplemented("ID3D11DeviceContext::ClearUnorderedAccessViewUint"); }
    void STDMETHODCALLTYPE ClearUnorderedAccessViewFloat(ID3D11UnorderedAccessView*, const FLOAT [4]) override { NotImplemented("ID3D11DeviceContext::ClearUnorderedAccessViewFloat"); }
    void STDMETHODCALLTYPE ClearDepthStencilView(ID3D11DepthStencilView*, UINT, FLOAT, UINT8) override { NotImplemented("ID3D11DeviceContext::ClearDepthStencilView"); }
    void STDMETHODCALLTYPE GenerateMips(ID3D11ShaderResourceView*) override { NotImplemented("ID3D11DeviceContext::GenerateMips"); }
    void STDMETHODCALLTYPE SetResourceMinLOD(ID3D11Resource*, FLOAT) override { NotImplemented("ID3D11DeviceContext::SetResourceMinLOD"); }
    FLOAT STDMETHODCALLTYPE GetResourceMinLOD(ID3D11Resource*) override { NotImplemented("ID3D11DeviceContext::GetResourceMinLOD"); return 0; }
    void STDMETHODCALLTYPE ResolveSubresource(ID3D11Resource*, UINT, ID3D11Resource*, UINT, DXGI_FORMAT) override { NotImplemented("ID3D11DeviceContext::ResolveSubresource"); }
    void STDMETHODCALLTYPE ExecuteCommandList(ID3D11CommandList*, BOOL) override { NotImplemented("ID3D11DeviceContext::ExecuteCommandList"); }
    void STDMETHODCALLTYPE HSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::HSSetShaderResources"); }
    void STDMETHODCALLTYPE HSSetShader(ID3D11HullShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::HSSetShader"); }
    void STDMETHODCALLTYPE HSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::HSSetSamplers"); }
    void STDMETHODCALLTYPE HSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::HSSetConstantBuffers"); }
    void STDMETHODCALLTYPE DSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::DSSetShaderResources"); }
    void STDMETHODCALLTYPE DSSetShader(ID3D11DomainShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::DSSetShader"); }
    void STDMETHODCALLTYPE DSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::DSSetSamplers"); }
    void STDMETHODCALLTYPE DSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::DSSetConstantBuffers"); }
    void STDMETHODCALLTYPE CSSetShaderResources(UINT, UINT, ID3D11ShaderResourceView* const*) override { NotImplemented("ID3D11DeviceContext::CSSetShaderResources"); }
    void STDMETHODCALLTYPE CSSetUnorderedAccessViews(UINT, UINT, ID3D11UnorderedAccessView* const*, const UINT*) override { NotImplemented("ID3D11DeviceContext::CSSetUnorderedAccessViews"); }
    void STDMETHODCALLTYPE CSSetShader(ID3D11ComputeShader*, ID3D11ClassInstance* const*, UINT) override { NotImplemented("ID3D11DeviceContext::CSSetShader"); }
    void STDMETHODCALLTYPE CSSetSamplers(UINT, UINT, ID3D11SamplerState* const*) override { NotImplemented("ID3D11DeviceContext::CSSetSamplers"); }
    void STDMETHODCALLTYPE CSSetConstantBuffers(UINT, UINT, ID3D11Buffer* const*) override { NotImplemented("ID3D11DeviceContext::CSSetConstantBuffers"); }
    void STDMETHODCALLTYPE VSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE PSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE PSGetShader(ID3D11PixelShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE PSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE VSGetShader(ID3D11VertexShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE PSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE IAGetInputLayout(ID3D11InputLayout** result) override { Empty(result); }
    void STDMETHODCALLTYPE IAGetVertexBuffers(UINT, UINT count, ID3D11Buffer** buffers, UINT* strides, UINT* offsets) override { Empty(buffers, count); Empty(strides, count); Empty(offsets, count); }
    void STDMETHODCALLTYPE IAGetIndexBuffer(ID3D11Buffer** buffer, DXGI_FORMAT* format, UINT* offset) override { Empty(buffer); Empty(format); Empty(offset); }
    void STDMETHODCALLTYPE GSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE GSGetShader(ID3D11GeometryShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE IAGetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY* topology) override { Empty(topology); }
    void STDMETHODCALLTYPE VSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE VSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE GetPredication(ID3D11Predicate** predicate, BOOL* value) override { Empty(predicate); Empty(value); }
    void STDMETHODCALLTYPE GSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE GSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE OMGetRenderTargets(UINT count, ID3D11RenderTargetView** targets, ID3D11DepthStencilView** depth) override { Empty(targets, count); Empty(depth); }
    void STDMETHODCALLTYPE OMGetRenderTargetsAndUnorderedAccessViews(UINT count, ID3D11RenderTargetView** targets, ID3D11DepthStencilView** depth, UINT,
                                                                     UINT view_count, ID3D11UnorderedAccessView** views) override { Empty(targets, count); Empty(depth); Empty(views, view_count); }
    void STDMETHODCALLTYPE OMGetBlendState(ID3D11BlendState** state, FLOAT factor[4], UINT* mask) override { Empty(state); if (factor) std::fill_n(factor, 4, 1.0f); if (mask) *mask = D3D11_DEFAULT_SAMPLE_MASK; }
    void STDMETHODCALLTYPE OMGetDepthStencilState(ID3D11DepthStencilState** state, UINT* reference) override { Empty(state); Empty(reference); }
    void STDMETHODCALLTYPE SOGetTargets(UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE RSGetState(ID3D11RasterizerState** result) override { Empty(result); }
    void STDMETHODCALLTYPE RSGetViewports(UINT* count, D3D11_VIEWPORT*) override { Empty(count); }
    void STDMETHODCALLTYPE RSGetScissorRects(UINT* count, D3D11_RECT*) override { Empty(count); }
    void STDMETHODCALLTYPE HSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE HSGetShader(ID3D11HullShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE HSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE HSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE DSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE DSGetShader(ID3D11DomainShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE DSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE DSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE CSGetShaderResources(UINT, UINT count, ID3D11ShaderResourceView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE CSGetUnorderedAccessViews(UINT, UINT count, ID3D11UnorderedAccessView** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE CSGetShader(ID3D11ComputeShader** shader, ID3D11ClassInstance**, UINT* classes) override { Empty(shader); Empty(classes); }
    void STDMETHODCALLTYPE CSGetSamplers(UINT, UINT count, ID3D11SamplerState** result) override { Empty(result, count); }
    void STDMETHODCALLTYPE CSGetConstantBuffers(UINT, UINT count, ID3D11Buffer** result) override { Empty(result, count); }
    HRESULT STDMETHODCALLTYPE FinishCommandList(BOOL, ID3D11CommandList** result) override { Empty(result); return DXGI_ERROR_INVALID_CALL; }  // only for another kind of context
};

}  // namespace ironveil
