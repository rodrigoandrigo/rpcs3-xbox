#include "Emu/RSX/D3D12/D3D12GpuPresenter.h"
#include "Emu/RSX/D3D12/D3D12SurfaceRestore.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <cstdio>
using Microsoft::WRL::ComPtr;
std::vector<std::byte> capture(ID3D11Device* device,ID3D11DeviceContext* context,ID3D11Texture2D* image)
{
 D3D11_TEXTURE2D_DESC desc{};image->GetDesc(&desc);desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
 ComPtr<ID3D11Texture2D> staging;d3d12::host::check(device->CreateTexture2D(&desc,nullptr,&staging));context->CopyResource(staging.Get(),image);
 D3D11_MAPPED_SUBRESOURCE map{};d3d12::host::check(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));std::vector<std::byte> bytes(size_t(desc.Width)*desc.Height*4);
 for(UINT y=0;y<desc.Height;++y)std::memcpy(bytes.data()+size_t(y)*desc.Width*4,static_cast<const std::byte*>(map.pData)+size_t(y)*map.RowPitch,size_t(desc.Width)*4);context->Unmap(staging.Get(),0);return bytes;
}
int main()
{
 std::setvbuf(stderr,nullptr,_IONBF,0);std::fprintf(stderr,"GPU_TEST_BEGIN\n");
 try{
 ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
 auto [device,queue]=d3d12::create_uwp_device();ComPtr<ID3D11Device> host;ComPtr<ID3D11DeviceContext> context;
 std::fprintf(stderr,"GPU_TEST_DEVICE12\n");
 d3d12::host::check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&host,nullptr,&context));
 std::fprintf(stderr,"GPU_TEST_DEVICE11\n");
 d3d12::presentation_context publication;publication.attach(device.Get(),queue.Get());d3d12::host::gpu_presenter presenter;
 ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
 d3d12::host::check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));d3d12::host::check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));d3d12::host::check(commands->Close());
 unsigned checked=0;
 for(UINT frame=0;frame<32;++frame)
 {
  std::fprintf(stderr,"GPU_TEST_FRAME %u\n",frame);
  const UINT w=frame<16?17:31,h=frame<16?13:19;
  const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM,w,h,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);ComPtr<ID3D12Resource> source;
  d3d12::host::check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&source)));
  std::vector<std::byte> pixels(size_t(w)*h*4);for(UINT i=0;i<w*h;++i){pixels[i*4]=std::byte((i*7+frame*3)%256);pixels[i*4+1]=std::byte((i*13+frame)%256);pixels[i*4+2]=std::byte((i*31+frame*17)%256);pixels[i*4+3]=std::byte{255};}
  d3d12::host::check(allocator->Reset());d3d12::host::check(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
  auto upload=d3d12::restore_surface(device.Get(),commands.Get(),source.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,pixels);
  std::fprintf(stderr,"GPU_TEST_RESTORED %u\n",frame);
  auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);d3d12::barriers::record(commands.Get(),1,&barrier);d3d12::host::check(commands->Close());ID3D12CommandList* lists[]{commands.Get()};queue->ExecuteCommandLists(1,lists);
  publication.publish(source.Get());std::fprintf(stderr,"GPU_TEST_PUBLISHED %u\n",frame);auto result=presenter.update(publication,host.Get(),context.Get());if(!result.fresh||!result.texture)throw std::runtime_error("No GPU host frame");
  std::fprintf(stderr,"GPU_TEST_COPY %u\n",frame);
  auto bytes=capture(host.Get(),context.Get(),result.texture);
  for(UINT i=0;i<w*h;++i)for(UINT c=0;c<4;++c)if(bytes[i*4+c]!=pixels[i*4+(c<3?2-c:c)])throw std::runtime_error("GPU interop changed RGB/alpha");
  auto repeat=presenter.update(publication,host.Get(),context.Get());if(repeat.fresh)throw std::runtime_error("Stale frame copied twice");++checked;
 }
 ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());messages->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
 auto initial=presenter.update(publication,host.Get(),context.Get());auto base=capture(host.Get(),context.Get(),initial.texture);
 D3D11_TEXTURE2D_DESC shape{};initial.texture->GetDesc(&shape);
 std::vector<d3d12::host::vertex> quad{{0,0,0,0},{float(shape.Width),0,1,0},{0,float(shape.Height),0,1},{0,float(shape.Height),0,1},{float(shape.Width),0,1,0},{float(shape.Width),float(shape.Height),1,1}};
 publication.refresh_overlay({});
 auto over=presenter.update(publication,host.Get(),context.Get(),[&](auto& renderer,auto* c,auto*,auto)
 {
  renderer.begin_ui(c,quad);d3d12::host::draw_constants data{};data.screen[0]=float(shape.Width);data.screen[1]=float(shape.Height);data.screen[3]=1;data.color[0]=data.color[2]=0;data.color[1]=1;data.color[3]=.5f;data.clip[0]=data.clip[1]=2;data.clip[2]=float(shape.Width)-2;data.clip[3]=float(shape.Height)-2;
  renderer.draw(c,data,nullptr,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,6,0);
 });
 auto blended=capture(host.Get(),context.Get(),over.texture);
 for(UINT y=0;y<shape.Height;++y)for(UINT x=0;x<shape.Width;++x)for(UINT c=0;c<4;++c)
 {
  const size_t i=(size_t(y)*shape.Width+x)*4+c;int expected=int(base[i]);
  if(c<3&&x>=2&&x<shape.Width-2&&y>=2&&y<shape.Height-2)expected=int(std::lround(expected*.5+(c==1?127.5:0)));
  if(std::abs(int(blended[i])-expected)>1)throw std::runtime_error("GPU UI alpha/clip mismatch");
 }
 auto font=std::make_shared<std::array<unsigned char,8>>(std::array<unsigned char,8>{0,0,0,0,255,255,255,255});
 for(auto& v:quad)v.v=1.5f;
 publication.refresh_overlay({});auto glyph=presenter.update(publication,host.Get(),context.Get(),[&](auto& renderer,auto* c,auto*,auto)
 {
  renderer.begin_ui(c,quad);d3d12::host::draw_constants data{};data.screen[0]=float(shape.Width);data.screen[1]=float(shape.Height);data.screen[2]=2;data.color[0]=1;data.color[1]=data.color[2]=0;
  auto* texture=renderer.texture(font,2,2,2,true,font->data());renderer.draw(c,data,texture,D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,6,0);
 });
 auto text=capture(host.Get(),context.Get(),glyph.texture);for(size_t i=0;i<text.size();i+=4)if(text[i]!=std::byte{0}||text[i+1]!=std::byte{0}||text[i+2]!=std::byte{255}||text[i+3]!=std::byte{255})throw std::runtime_error("GPU font layer mismatch");
 auto old=publication.acquire_color_frame();ComPtr<ID3D12CommandQueue> second_queue;D3D12_COMMAND_QUEUE_DESC qd{};qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;d3d12::host::check(device->CreateCommandQueue(&qd,IID_PPV_ARGS(&second_queue)));
 publication.detach();publication.attach(device.Get(),second_queue.Get());publication.publish(old.image.Get());
 auto rebound=presenter.update(publication,host.Get(),context.Get());if(!rebound.fresh||capture(host.Get(),context.Get(),rebound.texture)!=base)throw std::runtime_error("Queue rebind lost frame pixels");
 std::printf("GPU_PRESENTER_PASS frames=%u shared_fences=pass RGB_alpha=exact resize=pass stale_serial=pass UI_alpha_clip=pass font_layers=pass queue_rebind=pass SDK_errors=0\n",checked);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
