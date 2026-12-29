#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12FormatAlias.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <bit>
#include <cmath>
#include <cstdio>
using Microsoft::WRL::ComPtr;
int main()
{
 try {
  ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  d3d12::alias_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  d3d12::alias_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  d3d12::alias_check(commands->Close());
  const CD3DX12_HEAP_PROPERTIES readback_heap(D3D12_HEAP_TYPE_READBACK);
  const auto staging_desc=CD3DX12_RESOURCE_DESC::Buffer(4096);
  const auto tiny_desc=CD3DX12_RESOURCE_DESC::Buffer(128);
  ComPtr<ID3D12Resource> staging,tiny_staging;
  d3d12::alias_check(device->CreateCommittedResource(&readback_heap,D3D12_HEAP_FLAG_NONE,&staging_desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&staging)));
  d3d12::alias_check(device->CreateCommittedResource(&readback_heap,D3D12_HEAP_FLAG_NONE,&tiny_desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&tiny_staging)));
  D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1};ComPtr<ID3D12DescriptorHeap> dsv;
  d3d12::alias_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&dsv)));
  CD3DX12_ROOT_PARAMETER parameter;parameter.InitAsConstants(1,0);
  D3D12_ROOT_SIGNATURE_DESC rd{1,&parameter};ComPtr<ID3DBlob> serialized,errors,vs;ComPtr<ID3D12RootSignature> root;
  d3d12::alias_check(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,&errors));
  d3d12::alias_check(device->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)));
  const char* shader="cbuffer Depth:register(b0){float z;}float4 main(uint id:SV_VertexID):SV_POSITION{float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),z,1);}";
  d3d12::alias_check(D3DCompile(shader,std::strlen(shader),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&vs,&errors));
  d3d12::alias_pipelines cache;d3d12::sample_pipeline_cache sample_cache;unsigned cases=0;
  for(bool floating:{false,true})for(UINT samples:{2u,4u})
  {
   const auto format=floating?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_D24_UNORM_S8_UINT;
   auto desc=CD3DX12_RESOURCE_DESC::Tex2D(floating?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS,3,2,1,1,samples,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
   const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> source;
   d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&source)));
   D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=format;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2DMS;
   device->CreateDepthStencilView(source.Get(),&view,dsv->GetCPUDescriptorHandleForHeapStart());
   std::vector<ComPtr<ID3D12PipelineState>> pipelines(samples);
   for(UINT lane=0;lane<samples;++lane)
   {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
    pd.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    pd.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);pd.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
    pd.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;pd.DepthStencilState.StencilEnable=TRUE;
    pd.DepthStencilState.FrontFace=pd.DepthStencilState.BackFace={D3D12_STENCIL_OP_REPLACE,D3D12_STENCIL_OP_REPLACE,D3D12_STENCIL_OP_REPLACE,D3D12_COMPARISON_FUNC_ALWAYS};
    pd.SampleMask=1u<<lane;pd.SampleDesc.Count=samples;pd.DSVFormat=format;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d3d12::alias_check(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&pipelines[lane])));
   }
   std::shared_ptr<d3d12::aliased_image> previous;
   ComPtr<ID3D12PipelineState> previous_restore, previous_expand;
   ID3D12Resource* previous_readback_image=nullptr;
   ID3D12Resource* previous_exact_image=nullptr;
   for(UINT iteration=0;iteration<3;++iteration)
   {
    d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    const auto handle=dsv->GetCPUDescriptorHandleForHeapStart();commands->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,0,0,0,nullptr);
    commands->OMSetRenderTargets(0,nullptr,FALSE,&handle);commands->SetGraphicsRootSignature(root.Get());
    const D3D12_VIEWPORT viewport{0,0,3,2,0,1};const D3D12_RECT scissor{0,0,3,2};commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&scissor);commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float edge_depths[]{.03181f,.5f,.9999f,1.f};
    for(UINT lane=0;lane<samples;++lane){const float z=iteration==2?edge_depths[lane]:(lane+1)*.125f+iteration*.25f;commands->SetPipelineState(pipelines[lane].Get());commands->SetGraphicsRoot32BitConstants(0,1,&z,0);commands->OMSetStencilRef(37+lane+iteration*8);commands->DrawInstanced(3,1,0,0);}
    auto converted=d3d12::make_msaa_depth_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,cache,d3d12::sample_pattern::center,previous);
    if(previous&&(previous->image!=converted->image||previous->descriptors!=converted->descriptors))throw std::runtime_error("MSAA alias allocation not recycled");
    const auto bytes=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),converted->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
    for(UINT y=0;y<2*(samples/2);++y)for(UINT x=0;x<6;++x)
    {
     const UINT lane=x%2+(y%(samples/2))*2;const float z=iteration==2?edge_depths[lane]:(lane+1)*.125f+iteration*.25f;
     const UINT packed=floating?((std::bit_cast<UINT>(z)>>7)&0xffffff):UINT(std::llround(double(z)*16777215.));
     const UINT expected[]{(packed>>8)&255,packed&255,37+lane+iteration*8,(packed>>16)&255};
     for(UINT channel=0;channel<4;++channel)if(std::to_integer<UINT>(bytes.bytes[(y*6+x)*4+channel])!=expected[channel])throw std::runtime_error("MSAA depth/stencil lane mismatch");
    }
    // Round-trip changed per-sample depth/stencil through the renderer's
    // restore path. Reusing PSOs must still produce the new pixels.
    std::vector<float> guest_depth(6*2*(samples/2));
    std::vector<std::byte> guest_stencil(guest_depth.size());
    for(UINT y=0;y<2*(samples/2);++y)for(UINT x=0;x<6;++x)
    {
     const UINT lane=x%2+(y%(samples/2))*2;
     guest_depth[y*6+x]=iteration==2?edge_depths[lane]:(lane+1)*.125f+iteration*.25f;
     guest_stencil[y*6+x]=std::byte(37+lane+iteration*8);
    }
    d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    auto restored=d3d12::restore_surface(device.Get(),commands.Get(),source.Get(),format,
        std::as_bytes(std::span(guest_depth)),guest_stencil,&sample_cache);
    auto expanded=d3d12::expand_samples(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,true,0,&sample_cache,d3d12::sample_pattern::center,false,false,true);
    if(previous_readback_image && previous_readback_image!=expanded->image.Get())throw std::runtime_error("Completed MSAA readback allocation was not reused");
    previous_readback_image=expanded->image.Get();
    std::shared_ptr<d3d12::expanded_samples> in_flight;
    if(iteration==0)
    {
     in_flight=d3d12::expand_samples(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,true,0,&sample_cache,d3d12::sample_pattern::center,false,false,true);
     if(in_flight->image==expanded->image)throw std::runtime_error("Unfenced MSAA scratch was reused");
    }
    if(previous_restore&&previous_restore!=restored->pipeline)throw std::runtime_error("Surface restore PSO was recompiled");
    if(previous_expand&&previous_expand!=expanded->pipeline)throw std::runtime_error("Surface expand PSO was recompiled");
    const auto depth_bytes=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),expanded->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0,{},iteration==2?tiny_staging.Get():staging.Get());
    expanded->readback_retired=true;
    if(in_flight)in_flight->readback_retired=true;
    if(iteration!=2)
    {
     const D3D12_RANGE range{0,4},no_write{0,0};void* mapped=nullptr;
     d3d12::alias_check(staging->Map(0,&range,&mapped));
     const bool same=std::memcmp(mapped,depth_bytes.bytes.data(),4)==0;
     staging->Unmap(0,&no_write);
     if(!same)throw std::runtime_error("Borrowed staging buffer was not updated");
    }
    for(std::size_t pixel=0;pixel<guest_depth.size();++pixel)
    {
     float actual;std::memcpy(&actual,depth_bytes.bytes.data()+pixel*4,4);
     if(std::abs(actual-guest_depth[pixel])>1.f/16777215.f)throw std::runtime_error("Restored sample depth changed");
    }
    // Exercise the exact readback modes used by native D24 and float Z24
    // preservation, including their distinct cached image states/keys.
    d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    auto exact=d3d12::expand_samples(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,true,0,&sample_cache,d3d12::sample_pattern::center,floating,!floating,true);
    if(previous_exact_image && previous_exact_image!=exact->image.Get())throw std::runtime_error("Exact MSAA readback allocation was not reused");
    previous_exact_image=exact->image.Get();
    std::shared_ptr<d3d12::aliased_image> exact_alias;
    if(!floating)exact_alias=d3d12::make_format_alias(device.Get(),commands.Get(),exact->image.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,d3d12::format_alias::depth24_to_rgba8,cache);
    const auto exact_bytes=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),floating?exact->image.Get():exact_alias->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
    exact->readback_retired=true;
    for(size_t pixel=0;pixel<guest_depth.size();++pixel)
    {
     if(floating)
     {
      UINT actual;std::memcpy(&actual,exact_bytes.bytes.data()+pixel*4,4);
      if(actual!=std::bit_cast<UINT>(guest_depth[pixel]))throw std::runtime_error("Reused D32 expansion changed exact bits");
     }
     else
     {
      const UINT packed=UINT(std::llround(double(guest_depth[pixel])*16777215.));
      if(std::to_integer<UINT>(exact_bytes.bytes[pixel*4])!=((packed>>8)&255) ||
         std::to_integer<UINT>(exact_bytes.bytes[pixel*4+1])!=(packed&255) ||
         std::to_integer<UINT>(exact_bytes.bytes[pixel*4+3])!=((packed>>16)&255))throw std::runtime_error("Reused native D24 expansion changed exact bits");
     }
    }
    d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    auto roundtrip=d3d12::make_msaa_depth_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,cache,d3d12::sample_pattern::center,converted);
    const auto restored_bytes=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),roundtrip->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
    if(restored_bytes.bytes!=bytes.bytes)throw std::runtime_error("Cached restore lost depth or stencil lanes");
    previous_restore=restored->pipeline;previous_expand=expanded->pipeline;
    previous=converted;++cases;
   }
  }
  // Exercise every stencil value, changing the input after caching all eight
  // masked PSOs. Read back each individual MSAA lane, not a resolved image.
  for(bool floating:{false,true})for(UINT samples:{1u,2u,4u})
  {
   const auto format=floating?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_D24_UNORM_S8_UINT;
   const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(floating?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_R24G8_TYPELESS,16,16,1,1,samples,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
   const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> source;
   d3d12::alias_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&source)));
   std::shared_ptr<d3d12::restored_surface> previous;
   for(UINT iteration=0;iteration<2;++iteration)
   {
    std::vector<float> depths(256*samples);std::vector<std::byte> stencil(depths.size());
    for(UINT i=0;i<depths.size();++i){depths[i]=float((i+iteration*31)%251)/256.f;stencil[i]=std::byte((i*17+iteration*97)&255);}
    d3d12::alias_check(allocator->Reset());d3d12::alias_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    auto restored=d3d12::restore_surface(device.Get(),commands.Get(),source.Get(),format,std::as_bytes(std::span(depths)),stencil,&sample_cache);
    if(restored->draw_count!=9)throw std::runtime_error("Dense stencil restore exceeded nine draws");
    for(UINT bit=0;bit<8;++bit)if(!restored->stencil_planes[bit]||(previous&&previous->stencil_planes[bit]!=restored->stencil_planes[bit]))throw std::runtime_error("Stencil PSO cache mismatch");
    auto alias=samples==1
     ?d3d12::make_format_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,d3d12::format_alias::depth24_to_rgba8,cache)
     :d3d12::make_msaa_depth_alias(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,cache,d3d12::sample_pattern::center);
    const auto bytes=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),alias->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
    for(UINT i=0;i<depths.size();++i)
    {
     const UINT packed=floating?((std::bit_cast<UINT>(depths[i])>>7)&0xffffff):UINT(std::llround(double(depths[i])*16777215.));
     const UINT expected[]{(packed>>8)&255,packed&255,std::to_integer<UINT>(stencil[i]),(packed>>16)&255};
     for(UINT channel=0;channel<4;++channel)if(std::to_integer<UINT>(bytes.bytes[i*4+channel])!=expected[channel])throw std::runtime_error("Bit-plane restore changed depth or stencil");
    }
    previous=restored;++cases;
   }
  }
  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());d3d12::alias_check(messages->GetMessage(i,m,&size));if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
  std::printf("D3D12_MSAA_DEPTH_ALIAS_PASS cases=%u samples=1,2,4 formats=D24S8,D32S8 lane_order=pass changed_pixels=pass dense_stencil=pass SDK_errors=0\n",cases);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
