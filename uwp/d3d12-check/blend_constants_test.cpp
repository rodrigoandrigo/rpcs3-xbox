#include "Emu/RSX/D3D12/D3D12BlendConstants.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdio>
using Microsoft::WRL::ComPtr;
int main()
{
 try
 {
  ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  D3D12_FEATURE_DATA_D3D12_OPTIONS13 options{};
  const bool native=SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13,&options,sizeof(options)))&&options.AlphaBlendFactorSupported;
  ComPtr<ID3D12InfoQueue> info;device.As(&info);
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  d3d12::readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  d3d12::readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  d3d12::readback_check(commands->Close());
  D3D12_ROOT_SIGNATURE_DESC root{};ComPtr<ID3DBlob> signature,error,vs,ps;ComPtr<ID3D12RootSignature> roots;
  d3d12::readback_check(D3D12SerializeRootSignature(&root,D3D_ROOT_SIGNATURE_VERSION_1,&signature,&error));
  d3d12::readback_check(device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),IID_PPV_ARGS(&roots)));
  const char shader[]= "float4 v(uint i:SV_VertexID):SV_Position{return float4(i==2?3:-1,i==1?3:-1,0,1);}float4 p():SV_Target{return float4(.2,.4,.6,.8);}";
  d3d12::readback_check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"v","vs_5_0",0,0,&vs,&error));
  d3d12::readback_check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"p","ps_5_0",0,0,&ps,&error));
  const auto heap=CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
  const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,8,8,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  ComPtr<ID3D12Resource> image;d3d12::readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&image)));
  D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,1};ComPtr<ID3D12DescriptorHeap> rtv;
  d3d12::readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&rtv)));auto view=rtv->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(image.Get(),nullptr,view);
  using K=d3d12::blend_constant;
  const std::array<K,5> kinds{K::none,K::color,K::inverse_color,K::alpha,K::inverse_alpha};
  const auto factor=[](K k,bool source){return k==K::none?(source?D3D12_BLEND_SRC_ALPHA:D3D12_BLEND_INV_SRC_ALPHA):(k==K::inverse_color||k==K::inverse_alpha?D3D12_BLEND_INV_BLEND_FACTOR:D3D12_BLEND_BLEND_FACTOR);};
  const auto coefficient=[](K k,unsigned c,const std::array<float,4>& b,bool source){switch(k){case K::color:return b[c];case K::inverse_color:return 1-b[c];case K::alpha:return b[3];case K::inverse_alpha:return 1-b[3];default:return source?.8f:.2f;}};
  unsigned cases=0,unsupported=0;bool sampled=false;
  for(bool modern:{false,true})for(auto color:{std::array<float,4>{.1f,.3f,.5f,.7f},std::array<float,4>{0,0,0,.7f},std::array<float,4>{1,1,1,0},std::array<float,4>{.7f,.7f,.7f,.7f}})
  for(auto source:kinds)for(auto destination:kinds)
  {
   const auto plan=d3d12::plan_blend_constants(factor(source,true),factor(destination,false),source,destination,color,modern&&native);
   if(!plan.exact){++unsupported;continue;}
   D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};pd.pRootSignature=roots.Get();pd.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pd.PS={ps->GetBufferPointer(),ps->GetBufferSize()};pd.SampleMask=UINT_MAX;
   pd.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
   pd.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);pd.DepthStencilState.DepthEnable=FALSE;pd.DepthStencilState.StencilEnable=FALSE;
   pd.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);auto& blend=pd.BlendState.RenderTarget[0];blend.BlendEnable=TRUE;blend.SrcBlend=plan.source;blend.DestBlend=plan.destination;blend.SrcBlendAlpha=D3D12_BLEND_BLEND_FACTOR;blend.DestBlendAlpha=D3D12_BLEND_INV_BLEND_FACTOR;
   pd.NumRenderTargets=1;pd.RTVFormats[0]=desc.Format;pd.SampleDesc.Count=1;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   ComPtr<ID3D12PipelineState> pso;d3d12::readback_check(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&pso)));
   d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),pso.Get()));
   if(sampled){auto b=CD3DX12_RESOURCE_BARRIER::Transition(image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);commands->ResourceBarrier(1,&b);}
   const std::array<float,4> clear{.15f,.25f,.35f,.45f};commands->ClearRenderTargetView(view,clear.data(),0,nullptr);
   commands->OMSetRenderTargets(1,&view,FALSE,nullptr);commands->SetGraphicsRootSignature(roots.Get());commands->OMSetBlendFactor(plan.value.data());
   D3D12_VIEWPORT vp{0,0,8,8,0,1};D3D12_RECT rect{0,0,8,8};commands->RSSetViewports(1,&vp);commands->RSSetScissorRects(1,&rect);commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);commands->DrawInstanced(3,1,0,0);
   auto b=CD3DX12_RESOURCE_BARRIER::Transition(image.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);commands->ResourceBarrier(1,&b);d3d12::readback_check(commands->Close());ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
   auto frame=d3d12::readback_uwp_frame(device.Get(),queue.Get(),image.Get());sampled=true;
   for(unsigned c=0;c<4;++c){const auto component=c==0?2:c==2?0:c;const float dst=std::round(clear[component]*255.f)/255.f;const float expected=component==3?.8f*color[3]+dst*(1-color[3]):(.2f+.2f*component)*coefficient(source,component,color,true)+dst*coefficient(destination,component,color,false);const int value=int(std::lround(std::clamp(expected,0.f,1.f)*255.f));if(std::abs(int(frame.pixels[c])-value)>2)throw std::runtime_error("Constant blend pixel differs from independent reference");}
   ++cases;
  }
  unsigned errors=0;if(info)for(UINT64 i=0;i<info->GetNumStoredMessages();++i){SIZE_T n=0;info->GetMessage(i,nullptr,&n);std::vector<char> bytes(n);auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());info->GetMessage(i,message,&n);if(message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)++errors;}
  if(errors)throw std::runtime_error("D3D12 validation error");
  std::printf("D3D12_BLEND_CONSTANTS_PASS cases=%u unsupported_legacy=%u native_alpha=%u SDK_errors=%u\n",cases,unsupported,native,errors);return 0;
 }
 catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());}
 return 1;
}
