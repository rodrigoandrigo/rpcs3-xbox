#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12ResolutionScale.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
#include "Emu/RSX/D3D12/D3D12DepthPacking.h"
using Microsoft::WRL::ComPtr;
int main()
{
 try {
  ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  d3d12::readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  d3d12::readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  d3d12::readback_check(commands->Close());unsigned cases=0;
  for(UINT samples:{1u,2u,4u})for(bool depth:{false,true})
  {
   const UINT sx=samples>1?2:1,sy=samples>1?samples/2:1;
   std::vector<std::byte> pixels(4*3*samples*4),stencil;
   if(depth)stencil.resize(4*3*samples);
   for(UINT i=0;i<4*3*samples;++i)
   {
    if(depth){float d=float(i+1)/(4*3*samples+1);std::memcpy(pixels.data()+i*4,&d,4);stencil[i]=std::byte((i*17+3)%256);}
    else for(UINT c=0;c<4;++c)pixels[i*4+c]=std::byte((i*17+c*51)%256);
   }
   auto large=d3d12::resize_guest_grid(pixels,4,3,8,6,4,samples);
   if(d3d12::resize_guest_grid(large,8,6,4,3,4,samples)!=pixels)throw std::runtime_error("Scale round trip lost sample bits");
   std::vector<std::byte> large_stencil;if(depth)large_stencil=d3d12::resize_guest_grid(stencil,4,3,8,6,1,samples);
   const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(depth?DXGI_FORMAT_R32G8X24_TYPELESS:DXGI_FORMAT_R8G8B8A8_UNORM,8,6,1,1,samples,0,depth?D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
   const auto state=depth?D3D12_RESOURCE_STATE_DEPTH_WRITE:D3D12_RESOURCE_STATE_RENDER_TARGET;
   const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> image;
   d3d12::readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,IID_PPV_ARGS(&image)));
   d3d12::set_guest_size(image.Get(),4,3);const auto guest=d3d12::guest_size(image.Get());
   if(guest.width!=4||guest.height!=3||image->GetDesc().Width!=8)throw std::runtime_error("Guest geometry was confused with allocation size");
   auto rect=d3d12::scaled_rect({1,1,3,3},guest,{8,6});if(rect.left!=2||rect.top!=2||rect.right!=6||rect.bottom!=6)throw std::runtime_error("Scaled scissor failed");
   d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   auto upload=d3d12::restore_surface(device.Get(),commands.Get(),image.Get(),depth?DXGI_FORMAT_D32_FLOAT_S8X24_UINT:DXGI_FORMAT_R8G8B8A8_UNORM,large,large_stencil);
   // Keep every temporary alive until the submitted GPU copy completes.
   if(samples>1)
   {
    auto pass=d3d12::expand_samples(device.Get(),commands.Get(),image.Get(),state,depth);
    const auto read=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),pass->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);
    if(d3d12::resize_guest_grid(read.bytes,8,6,4,3,4,samples)!=pixels)throw std::runtime_error("GPU scaled MSAA pixels/depth differ");
   }
   else
   {
    const auto read=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),state,0);
    if(!depth&&d3d12::resize_guest_grid(read.bytes,8,6,4,3,4)!=pixels)throw std::runtime_error("GPU scaled color differs");
    if(depth)for(UINT i=0;i<48;++i)if(std::memcmp(read.bytes.data()+i*(read.bytes.size()/48),large.data()+i*4,4))throw std::runtime_error("GPU scaled depth differs");
   }
   if(depth)
   {
    d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    auto read_stencil=[&](ID3D12Resource* source,D3D12_RESOURCE_STATES source_state,UINT plane)
    {
     const auto read=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),source,source_state,plane);
     const size_t stride=read.bytes.size()/(48*samples);
     std::vector<std::byte> bytes(48*samples);
     for(size_t i=0;i<bytes.size();++i)bytes[i]=read.bytes[i*stride];
     if(d3d12::resize_guest_grid(bytes,8,6,4,3,1,samples)!=stencil)throw std::runtime_error("GPU scaled stencil/sample bits differ");
    };
    if(samples>1){auto pass=d3d12::expand_samples(device.Get(),commands.Get(),image.Get(),state,true,1);read_stencil(pass->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0);}
    else read_stencil(image.Get(),state,1);
   }
   // Exercise the production texture -> GPU transform -> readback path.
   d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   const d3d12::transfer_transform transform{4*sx,3*sy,samples,depth?d3d12::transfer_codec::float24:d3d12::transfer_codec::swap32};
   d3d12::readback_plane converted;
   if(samples>1){auto pass=d3d12::expand_samples(device.Get(),commands.Get(),image.Get(),state,depth);converted=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),pass->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0,{},nullptr,nullptr,&transform);}
   else converted=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),state,0,{},nullptr,nullptr,&transform);
   auto expected=pixels;
   if(depth)d3d12::pack_raw24_samples(pixels.data(),expected.data(),pixels.size()/4,true);
   else for(size_t i=0;i<expected.size();i+=4)std::reverse(expected.begin()+i,expected.begin()+i+4);
   if(converted.bytes!=expected)throw std::runtime_error("Production GPU readback transform differs");
   if(depth){
    d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    const d3d12::transfer_transform st{4*sx,3*sy,samples,samples>1?d3d12::transfer_codec::copy:d3d12::transfer_codec::stencil8};
    d3d12::readback_plane converted_stencil;
    if(samples>1){auto pass=d3d12::expand_samples(device.Get(),commands.Get(),image.Get(),state,true,1);converted_stencil=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),pass->image.Get(),D3D12_RESOURCE_STATE_GENERIC_READ,0,{},nullptr,nullptr,&st);}
    else converted_stencil=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),state,1,{},nullptr,nullptr,&st);
    if(converted_stencil.bytes!=stencil)throw std::runtime_error("Production GPU stencil extraction differs");
   }
   if(!depth&&samples==1){
    d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    const D3D12_BOX box{1,1,0,7,5,1};const d3d12::transfer_transform crop{3,2,1,d3d12::transfer_codec::swap32};
    unsigned submissions=0;
    auto read=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),state,0,[&](auto* cmd){ID3D12CommandList* list=cmd;queue->ExecuteCommandLists(1,&list);++submissions;},nullptr,&box,&crop);
    std::vector<std::byte> region(6*4*4);
    for(UINT y=0;y<4;++y)memcpy(region.data()+y*24,large.data()+((y+1)*8+1)*4,24);
    auto expected_crop=d3d12::resize_guest_grid(region,6,4,3,2,4);
    for(size_t i=0;i<expected_crop.size();i+=4)std::reverse(expected_crop.begin()+i,expected_crop.begin()+i+4);
    if(submissions!=1||read.bytes!=expected_crop)throw std::runtime_error("GPU crop/submit callback differs");
   }
   ++cases;
  }
  // Native D24 uses a different plane layout from D32S8; verify both depth and stencil.
  {
   const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R24G8_TYPELESS,13,7,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
   const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> image;
   d3d12::readback_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_DEPTH_WRITE,nullptr,IID_PPV_ARGS(&image)));
   D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;hd.NumDescriptors=1;ComPtr<ID3D12DescriptorHeap> views;
   d3d12::readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)));
   D3D12_DEPTH_STENCIL_VIEW_DESC view{};view.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
   const auto handle=views->GetCPUDescriptorHandleForHeapStart();device->CreateDepthStencilView(image.Get(),&view,handle);
   for(UINT plane=0;plane<2;++plane){
    d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    if(plane==0)commands->ClearDepthStencilView(handle,D3D12_CLEAR_FLAG_DEPTH|D3D12_CLEAR_FLAG_STENCIL,0.25f,93,0,nullptr);
    const auto native=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,plane);
    const size_t stride=native.row_bytes/native.width;std::vector<std::byte> expected;
    if(plane){std::vector<std::byte> values(13*7);d3d12::unpack_stencil_samples(native.bytes.data(),values.data(),values.size(),stride);expected=d3d12::resize_guest_grid(values,13,7,7,5,1);}
    else{auto resized=d3d12::resize_guest_grid(native.bytes,13,7,7,5,UINT(stride));expected.resize(7*5*4);d3d12::pack_raw24_samples(resized.data(),expected.data(),7*5,false);}
    d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
    const d3d12::transfer_transform transform{7,5,1,plane?d3d12::transfer_codec::stencil4:d3d12::transfer_codec::raw24};
    const auto converted=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,plane,{},nullptr,nullptr,&transform);
    if(converted.bytes!=expected)throw std::runtime_error("Native D24/stencil GPU transform differs");
   }
   ++cases;
  }
  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
  std::printf("RESOLUTION_SCALE_GPU_PASS cases=%u color_depth_stencil_MSAA=pass guest_geometry=pass scissor=pass SDK_errors=0\n",cases);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
