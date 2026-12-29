#include "Emu/RSX/D3D12/D3D12ResidentTransfer.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/Common/tiled_dma_address.h"
#include <d3d12sdklayers.h>
#include <cstdio>
using namespace d3d12;
using Microsoft::WRL::ComPtr;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){try{
 ComPtr<ID3D12Debug> debug;transfer_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();
 auto [device,queue]=create_uwp_device();
 ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> cmd;
 transfer_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
 transfer_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&cmd)));barriers::reset(cmd.Get());
 struct sample{std::shared_ptr<resident_tile_gather> producer;std::shared_ptr<gpu_transfer> convert;ComPtr<ID3D12Resource> read;std::vector<std::byte> expected;};
 std::vector<sample> samples;uint64_t cpu_bytes=0,resident_bytes=0;unsigned rejected=0;
 const auto uploads=transfer_cpu_upload_bytes.load(),resident_inputs=transfer_resident_input_bytes.load(),records=resident_gather_records.load();
 for(UINT tiles:{1u,2u,4u})for(UINT stride:{2u,4u,8u,16u})for(transfer_codec codec:{transfer_codec::copy,transfer_codec::swap16,transfer_codec::swap32}){
  if(codec==transfer_codec::swap32&&stride==2)continue;
  constexpr UINT width=9,height=7;const UINT word=stride==2?2:4;
  tile_dma_layout dma{tiles*65536,width*height*stride,{}};
  std::vector<std::byte> physical(dma.physical_bytes,std::byte{0x95}),dense(dma.packed_bytes);
  for(UINT i=0;i<dense.size();i++)dense[i]=std::byte((i*37+i/11+19)&255);
  for(UINT y=0;y<height;y++){
   const UINT tile=std::min(tiles-1,y*tiles/height),first=(tile*height+tiles-1)/tiles;
   const UINT pitch=256*(1+tile%2),factor=pitch/256;
   rsx::detiler_config layout{1,factor,factor,0x200000+tile*0x20000,65536,256,0,pitch,tile%4,width*stride/word,height,width*stride,word};
   for(UINT x=0;x<width*stride/word;x++){
    const UINT packed=y*width*stride+x*word,at=tile*65536+rsx::tiled_dma_address(y-first,x,layout)-layout.tile_base_address;
    dma.runs.push_back({at,packed,word});std::memcpy(physical.data()+at,dense.data()+packed,word);
   }
  }
  sample test;test.producer=prepare_resident_tile_gather(device.Get(),physical,dma);cpu_bytes+=physical.size();resident_bytes+=dense.size();
  guest_surface_source source{};source.width=width;source.height=height;source.stride=stride;source.pitch=width*stride;source.rescale=false;
  const UINT pitch=(width*stride+255)&~255u;
  const auto before=transfer_cpu_upload_bytes.load();
  test.convert=prepare_gpu_upload(device.Get(),source,codec,width,height,stride,pitch,nullptr,0,nullptr,false,test.producer->packed.Get(),dma.packed_bytes);
  require(transfer_cpu_upload_bytes.load()==before,"Resident conversion performed a CPU upload");
  require(!test.producer->recorded,"Producer submitted before graphics recording");
  record_resident_tile_gather(cmd.Get(),*test.producer);record_gpu_transfer(cmd.Get(),*test.convert);
  try{record_resident_tile_gather(cmd.Get(),*test.producer);}catch(const std::invalid_argument&){rejected++;}
  try{prepare_gpu_upload(device.Get(),source,codec,width,height,stride,pitch,nullptr,0,nullptr,false,test.producer->upload.Get(),dma.packed_bytes);}catch(const std::invalid_argument&){rejected++;}
  try{prepare_gpu_upload(device.Get(),source,codec,width,height,stride,pitch,nullptr,0,nullptr,false,test.producer->packed.Get(),dma.packed_bytes+4);}catch(const std::invalid_argument&){rejected++;}
  D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;auto desc=test.convert->output->GetDesc();desc.Flags=D3D12_RESOURCE_FLAG_NONE;
  transfer_check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&test.read)));
  cmd->CopyBufferRegion(test.read.Get(),0,test.convert->output.Get(),0,test.convert->aligned_bytes);
  test.expected.resize(size_t(test.convert->bytes));
  const UINT unit=codec==transfer_codec::swap32?4:codec==transfer_codec::swap16?2:1;
  for(UINT y=0;y<height;y++)for(UINT x=0;x<width*stride;x++)test.expected[y*pitch+x]=dense[y*width*stride+(x/unit)*unit+(unit-1-x%unit)];
  samples.push_back(std::move(test));
 }
 require(transfer_cpu_upload_bytes.load()-uploads==cpu_bytes,"Unexpected host upload bytes");
 require(transfer_resident_input_bytes.load()-resident_inputs==resident_bytes,"Resident bytes not accounted");
 require(resident_gather_records.load()-records==samples.size(),"Gather recording mismatch");
 ComPtr<ID3D12Fence> fence;transfer_check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
 struct event_owner{HANDLE value=CreateEventExW(nullptr,nullptr,0,EVENT_MODIFY_STATE|SYNCHRONIZE);~event_owner(){if(value)CloseHandle(value);}} event;
 if(!event.value)transfer_check(HRESULT_FROM_WIN32(GetLastError()));transfer_check(fence->SetEventOnCompletion(1,event.value));
 transfer_check(cmd->Close());ID3D12CommandList* list=cmd.Get();queue->ExecuteCommandLists(1,&list);transfer_check(queue->Signal(fence.Get(),1));
 require(WaitForSingleObjectEx(event.value,60000,FALSE)==WAIT_OBJECT_0,"GPU completion timeout");transfer_check(device->GetDeviceRemovedReason());
 uint64_t compared=0;for(auto& test:samples){void* mapped;D3D12_RANGE range{0,test.expected.size()};transfer_check(test.read->Map(0,&range,&mapped));
  const bool equal=std::memcmp(mapped,test.expected.data(),test.expected.size())==0;test.read->Unmap(0,nullptr);require(equal,"Resident gather/conversion differs from scalar reference");compared+=test.expected.size();}
 ComPtr<ID3D12InfoQueue> info;transfer_check(device.As(&info));for(UINT64 i=0;i<info->GetNumStoredMessages();i++){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(data.data());info->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
 printf("RESIDENT_TRANSFER_GPU_PASS cases=%zu bytes=%llu host_upload=%llu resident_bytes=%llu intermediate_readbacks=0 intermediate_waits=0 submissions=1 negative=%u SDK_errors=0\n",samples.size(),compared,cpu_bytes,resident_bytes,rejected);return 0;
}catch(const std::exception& e){fprintf(stderr,"RESIDENT_TRANSFER_GPU_FAIL: %s\n",e.what());return 1;}}
