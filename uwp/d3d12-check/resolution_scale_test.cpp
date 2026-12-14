#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12ResolutionScale.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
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
   ++cases;
  }
  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
  std::printf("RESOLUTION_SCALE_GPU_PASS cases=%u color_depth_stencil_MSAA=pass guest_geometry=pass scissor=pass SDK_errors=0\n",cases);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
