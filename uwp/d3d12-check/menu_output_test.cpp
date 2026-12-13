#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12PostProcess.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
#include "../app/uwp_present_policy.h"
using Microsoft::WRL::ComPtr;
int main()
{
 try {
  if(uwp_present_policy::sync_interval(0,16667)!=0||uwp_present_policy::sync_interval(1,16667)!=1||uwp_present_policy::sync_interval(1,33333)!=0||uwp_present_policy::sync_interval(2,33333)!=1)throw std::runtime_error("Presentation policy failed");
  ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  d3d12::spatial_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  d3d12::spatial_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  d3d12::spatial_check(commands->Close());d3d12::spatial_pipelines cache;
  auto begin=[&]{d3d12::spatial_check(allocator->Reset());d3d12::spatial_check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());};
  unsigned cases=0;
  for(bool constant:{true,false})
  {
   const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,7,5,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
   const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> source;
   d3d12::spatial_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&source)));
   std::vector<std::byte> pixels(7*5*4);
   for(unsigned i=0;i<35;++i){pixels[i*4]=std::byte(constant?51:(i*61)%220);pixels[i*4+1]=std::byte(constant?102:(i*37)%220);pixels[i*4+2]=std::byte(constant?153:(i*17)%220);pixels[i*4+3]=std::byte{0};}
   begin();auto upload=d3d12::restore_surface(device.Get(),commands.Get(),source.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,pixels);
   auto easu=d3d12::run_spatial_pass(device.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,21,15,d3d12::spatial_pass::fsr1,cache);
   const auto up=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),easu->image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,0);
   for(unsigned i=0;i<315;++i)
   {
    if(up.bytes[i*4+3]!=std::byte{255})throw std::runtime_error("FSR lost display opacity");
    if(constant)for(unsigned c=0;c<3;++c)if(std::abs(int(up.bytes[i*4+c])-int(pixels[c]))>1)throw std::runtime_error("FSR changed a constant color");
   }
   std::vector<std::byte> soft;
   for(float strength:{0.f,1.f})
   {
    begin();auto rcas=d3d12::run_spatial_pass(device.Get(),commands.Get(),easu->image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,21,15,d3d12::spatial_pass::rcas,cache,D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,strength);
    const auto out=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),rcas->image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,0);
    if(constant)for(unsigned i=0;i<315;++i)for(unsigned c=0;c<3;++c)if(std::abs(int(out.bytes[i*4+c])-int(pixels[c]))>1)throw std::runtime_error("RCAS changed a constant color");
    if(strength==0)soft=out.bytes;else if(!constant&&soft==out.bytes)throw std::runtime_error("RCAS control has no pixel effect");
    ++cases;
   }
   begin();auto boxed=d3d12::run_spatial_pass(device.Get(),commands.Get(),easu->image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,26,22,d3d12::spatial_pass::letterbox,cache);
   const auto out=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),boxed->image.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,0);
   for(unsigned y=0;y<22;++y)for(unsigned x=0;x<26;++x)for(unsigned c=0;c<4;++c)
   {
    const auto expected=x>=2&&x<23&&y>=3&&y<18?up.bytes[((y-3)*21+x-2)*4+c]:std::byte(c==3?255:0);
    if(out.bytes[(y*26+x)*4+c]!=expected)throw std::runtime_error("Letterbox changed pixels or bars");
   }
   ++cases;
  }
  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
  std::printf("MENU_OUTPUT_GPU_PASS cases=%u FSR1=pass RCAS_pixels=pass letterbox_pixels=pass opacity=pass SDK_errors=0\n",cases);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
