#include "Emu/RSX/D3D12/D3D12VertexRange.h"
#include "Emu/RSX/D3D12/D3D12Primitives.h"
#include "Emu/RSX/D3D12/D3D12VertexFetch.h"
#include "Emu/RSX/D3D12/D3D12ShaderSplat.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include "Emu/RSX/D3D12/d3dx12.h"
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <sstream>
#include <array>
#include <bit>
#include <cstdio>
using Microsoft::WRL::ComPtr;
int main()
{
 try {
  auto require=[](bool ok){if(!ok)throw std::runtime_error("Vertex upload window mismatch");};
  const uint8_t indices[]{0xff,0xff,0xea,0x60,0xea,0x62,0xea,0x64};
  auto assembled=d3d12::assemble_big_endian(d3d12::primitive::triangles,indices,sizeof(indices),2,true,65535);
  require(assembled.minimum==60000 && assembled.maximum==60004 && assembled.values==std::vector<uint32_t>{60000,60002,60004});
  const auto compact=d3d12::plan_vertex_window(60000,60005,true),fallback=d3d12::plan_vertex_window(60000,60005,false);
  require(compact.first==60000&&compact.count==5&&fallback.first==0&&fallback.count==60005);
  ComPtr<ID3D12Debug> debug;if(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))debug->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  d3d12::readback_check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  d3d12::readback_check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  d3d12::readback_check(commands->Close());
  std::ostringstream shader;shader<<"cbuffer Config:register(b0){uint4 input_attributes_blob[8];uint vertex_index_offset;uint vertex_base_index;uint index0;uint index1;uint index2;int constant_bias;uint constant_mode;}\n";
  shader<<"cbuffer Bank:register(b1){float4 vc[468];uint transform_branch_bits;}\n"<<d3d12::vertex_constant_fetch;
  d3d12::insert_vertex_fetch(shader);
  shader<<"RWTexture2D<float4> target:register(u0);[numthreads(3,1,1)]void main(uint3 p:SV_DispatchThreadID){uint i=p.x==0?index0:p.x==1?index1:index2;target[uint2(p.x,0)]=constant_mode?_fetch_indexed_constant((int(i)+constant_bias)&511):read_location(0,i);}";
  auto text=shader.str();ComPtr<ID3DBlob> code,errors,serialized;
  HRESULT hr=D3DCompile(text.data(),text.size(),nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&errors);
  if(FAILED(hr))throw std::runtime_error(errors?static_cast<const char*>(errors->GetBufferPointer()):"Vertex test shader failed");
  CD3DX12_DESCRIPTOR_RANGE range;range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0);
  CD3DX12_ROOT_PARAMETER parameters[4];parameters[0].InitAsShaderResourceView(0);parameters[1].InitAsDescriptorTable(1,&range);parameters[2].InitAsConstants(39,0);parameters[3].InitAsConstantBufferView(1);
  D3D12_ROOT_SIGNATURE_DESC rd{4,parameters};ComPtr<ID3D12RootSignature> root;
  d3d12::readback_check(D3D12SerializeRootSignature(&rd,D3D_ROOT_SIGNATURE_VERSION_1,&serialized,&errors));
  d3d12::readback_check(device->CreateRootSignature(0,serialized->GetBufferPointer(),serialized->GetBufferSize(),IID_PPV_ARGS(&root)));
  D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.CS={code->GetBufferPointer(),code->GetBufferSize()};ComPtr<ID3D12PipelineState> pipeline;
  d3d12::readback_check(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pipeline)));
  const CD3DX12_HEAP_PROPERTIES gpu(D3D12_HEAP_TYPE_DEFAULT),host(D3D12_HEAP_TYPE_UPLOAD);
  const auto bank_desc=CD3DX12_RESOURCE_DESC::Buffer(8192);ComPtr<ID3D12Resource> bank;
  d3d12::readback_check(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&bank_desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&bank)));
  void* bank_pointer=nullptr;d3d12::readback_check(bank->Map(0,nullptr,&bank_pointer));std::memset(bank_pointer,0xff,8192);
  for(unsigned index=0;index<468;++index)for(unsigned component=0;component<4;++component)
      static_cast<float*>(bank_pointer)[index*4+component]=float(index*4+component+1);
  bank->Unmap(0,nullptr);
  const auto output_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R32G32B32A32_FLOAT,3,1,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  ComPtr<ID3D12Resource> output;d3d12::readback_check(device->CreateCommittedResource(&gpu,D3D12_HEAP_FLAG_NONE,&output_desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&output)));
  D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,1,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};ComPtr<ID3D12DescriptorHeap> descriptors;
  d3d12::readback_check(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&descriptors)));
  D3D12_UNORDERED_ACCESS_VIEW_DESC view{};view.Format=output_desc.Format;view.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;device->CreateUnorderedAccessView(output.Get(),nullptr,&view,descriptors->GetCPUDescriptorHandleForHeapStart());
  unsigned cases=0;
  for(bool indexed:{false,true})for(unsigned frequency:{0u,1u,2u})for(bool modulo:{false,true})for(bool shrink:{false,true})
  {
   // Divided/modulo arrays conservatively keep the full input range.
   const auto window=d3d12::plan_vertex_window(60000,60005,shrink&&frequency<=1);
   const UINT bytes=256+window.count*16;auto desc=CD3DX12_RESOURCE_DESC::Buffer(bytes);ComPtr<ID3D12Resource> upload;
   d3d12::readback_check(device->CreateCommittedResource(&host,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload)));
   void* pointer=nullptr;d3d12::readback_check(upload->Map(0,nullptr,&pointer));std::memset(pointer,0,bytes);
   for(UINT vertex=0;vertex<window.count;++vertex)for(UINT component=0;component<4;++component)
   {
    // Zero-frequency inputs address element zero regardless of the base.
    const UINT global=frequency?window.first+vertex:vertex;
    const UINT bits=std::bit_cast<UINT>(float(global*4+component));auto* dst=static_cast<uint8_t*>(pointer)+256+vertex*16+component*4;
    for(UINT b=0;b<4;++b)dst[b]=uint8_t(bits>>(24-b*8));
   }
   upload->Unmap(0,nullptr);
   std::array<UINT,39> config{};config[0]=16|(frequency<<8)|(2u<<24)|(4u<<27);config[1]=(1u<<29)|((modulo&&frequency>1)?(1u<<31):0);
   config[32]=indexed?0:60000;config[33]=window.first;config[34]=indexed?60000:0;config[35]=indexed?60001:1;config[36]=indexed?60004:4;
   d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),pipeline.Get()));d3d12::barriers::reset(commands.Get());
   commands->SetComputeRootSignature(root.Get());commands->SetComputeRootShaderResourceView(0,upload->GetGPUVirtualAddress()+256);auto* heap=descriptors.Get();commands->SetDescriptorHeaps(1,&heap);commands->SetComputeRootDescriptorTable(1,descriptors->GetGPUDescriptorHandleForHeapStart());commands->SetComputeRoot32BitConstants(2,39,config.data(),0);commands->SetComputeRootConstantBufferView(3,bank->GetGPUVirtualAddress());commands->Dispatch(1,1,1);
   auto image=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,0);
   for(UINT pixel=0;pixel<3;++pixel)for(UINT component=0;component<4;++component)
   {
    const UINT id=60000+(pixel==1?1:pixel*2);const UINT element=frequency==0?0:(modulo&&frequency>1)?id%frequency:id/frequency;
    float value;std::memcpy(&value,image.bytes.data()+pixel*16+component*4,4);require(value==float(element*4+component));
   }
   ++cases;
  }
  unsigned constant_cases=0;
  const std::array<std::array<int,3>,4> indices_to_test{{{467,468,511},{512,513,0},{-1,-44,-45},{-512,-513,1024}}};
  for(int bias:{0,511,-1,512})for(const auto& indices:indices_to_test)
  {
   std::array<UINT,39> config{};
   for(unsigned i=0;i<3;++i)config[34+i]=static_cast<UINT>(indices[i]);
   config[37]=static_cast<UINT>(bias);config[38]=1;
   d3d12::readback_check(allocator->Reset());d3d12::readback_check(commands->Reset(allocator.Get(),pipeline.Get()));d3d12::barriers::reset(commands.Get());
   commands->SetComputeRootSignature(root.Get());commands->SetComputeRootShaderResourceView(0,bank->GetGPUVirtualAddress());auto* heap=descriptors.Get();commands->SetDescriptorHeaps(1,&heap);commands->SetComputeRootDescriptorTable(1,descriptors->GetGPUDescriptorHandleForHeapStart());commands->SetComputeRoot32BitConstants(2,39,config.data(),0);commands->SetComputeRootConstantBufferView(3,bank->GetGPUVirtualAddress());commands->Dispatch(1,1,1);
   auto image=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,0);
   for(unsigned pixel=0;pixel<3;++pixel)for(unsigned component=0;component<4;++component)
   {
    const unsigned index=static_cast<unsigned>(indices[pixel]+bias)&511;
    const float expected=index<468?float(index*4+component+1):0.f;
    float value;std::memcpy(&value,image.bytes.data()+pixel*16+component*4,4);require(value==expected);
   }
   ++constant_cases;
  }
  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages)))for(UINT64 i=0;i<messages->GetNumStoredMessages();++i)
  {SIZE_T bytes=0;messages->GetMessage(i,nullptr,&bytes);std::vector<std::byte> data(bytes);auto* message=reinterpret_cast<D3D12_MESSAGE*>(data.data());d3d12::readback_check(messages->GetMessage(i,message,&bytes));if(message->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(message->pDescription);}
  std::printf("D3D12_VERTEX_WINDOW_PASS cases=%u original_indices=preserved big_endian=pass nonzero_upload_offset=pass frequency_fallback=pass SDK_errors=0\n",cases);
  std::printf("D3D12_INDEXED_CONSTANT_PASS cases=%u wrap_512=pass last_constant_467=pass branch_bits_guard=pass SDK_errors=0\n",constant_cases);
  return 0;
 }catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
