#define NOMINMAX
#include "Emu/RSX/D3D12/D3D12ResourceStates.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include "Emu/RSX/D3D12/D3D12Readback.h"
#include "Emu/RSX/D3D12/D3D12ShaderSplat.h"
#include "Emu/RSX/D3D12/D3D12FragmentBuiltins.h"
#include "Emu/RSX/D3D12/D3D12TexelConversion.h"
#include "Emu/RSX/D3D12/D3D12TextureRemap.h"
#include "Emu/RSX/D3D12/D3D12Packing.h"
#include "Emu/RSX/D3D12/D3D12ByteOrder.h"
#include "Emu/RSX/D3D12/D3D12TransferCompute.h"
#include "Emu/RSX/D3D12/D3D12SamplerLod.h"
#include "Emu/RSX/D3D12/D3D12DisplayTransfer.h"
#include "Emu/RSX/D3D12/D3D12SamplerBank.h"
#include "Emu/RSX/D3D12/D3D12FormatAlias.h"
#include "Emu/RSX/Program/ShaderFunction.h"
#include "Emu/RSX/Program/ShaderFunctionExpressions.h"
#include <bit>
#include <chrono>
#include "Emu/RSX/D3D12/d3dx12.h"
#include <cmath>
#include <algorithm>
#include <winrt/base.h>
#include <d3dcompiler.h>
#include <DirectXPackedVector.h>
#include <cstdio>
#include <cstring>
using Microsoft::WRL::ComPtr;

static float gamma_decode(float v) {return v>.04045f?std::pow((v+.055f)/1.055f,2.4f):v/12.92f;}
static float gamma_encode(float v) {return std::clamp(v<.0031308f?v*12.92f:1.055f*std::pow(v,1.f/2.4f)-.055f,0.f,1.f);}
__declspec(noinline) static void reverse_reference(std::byte* data,size_t length,size_t component)
{for(size_t offset=0;offset<length;offset+=component)std::reverse(data+offset,data+offset+component);}

int main(int argc,char** argv)
{
 try {
  unsigned byte_cases=0;
  for(size_t component:{1u,2u,4u,8u})for(size_t count:{0u,1u,3u,7u,8u,9u,17u,257u,737280u})for(size_t alignment:{0u,1u,3u,15u})
  {
   const size_t length=count*component;
   std::vector<std::byte> actual(length+alignment+19),expected;
   for(size_t i=0;i<actual.size();++i)actual[i]=std::byte((i*73u+(i>>8))&255u);
   expected=actual;
   for(size_t i=0;i<length;i+=component)std::reverse(expected.begin()+alignment+i,expected.begin()+alignment+i+component);
   d3d12::reverse_components(actual.data()+alignment,length,component);
   if(actual!=expected)throw std::runtime_error("Readback byte order or guard mismatch");
   ++byte_cases;
  }
  bool invalid=false;try{d3d12::reverse_components(nullptr,3,2);}catch(const std::invalid_argument&){invalid=true;}
  if(!invalid)throw std::runtime_error("Invalid readback range accepted");
  std::printf("D3D12_READBACK_BYTE_ORDER_PASS cases=%u unaligned=pass guards=pass\n",byte_cases);
  if(argc>1&&std::string(argv[1])=="--byte-order-benchmark")
  {
   std::vector<std::byte> bytes(1024*720*4);for(size_t i=0;i<bytes.size();++i)bytes[i]=std::byte(i&255);
   for(size_t component:{2u,4u})
   {
    auto measure=[&](bool optimized){const auto start=std::chrono::steady_clock::now();for(unsigned i=0;i<64;++i){if(optimized)d3d12::reverse_components(bytes.data(),bytes.size(),component);else reverse_reference(bytes.data(),bytes.size(),component);}return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/64;};
    measure(true);measure(false);const double before=measure(false),after=measure(true);
    std::printf("READBACK_BYTE_ORDER_BENCH component=%zu bytes=%zu before_ms=%.6f after_ms=%.6f speedup=%.3f\n",component,bytes.size(),before,after,before/after);
   }
   return 0;
  }
  ComPtr<ID3D12Debug> validation;const bool debug=SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&validation)));if(debug)validation->EnableDebugLayer();
  auto [device,queue]=d3d12::create_uwp_device();
  ComPtr<ID3D12CommandAllocator> allocator;ComPtr<ID3D12GraphicsCommandList> commands;
  winrt::check_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
  winrt::check_hresult(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
  winrt::check_hresult(commands->Close());
  CD3DX12_ROOT_PARAMETER parameter[3];parameter[0].InitAsConstants(8,0,0,D3D12_SHADER_VISIBILITY_PIXEL);
  CD3DX12_DESCRIPTOR_RANGE range;range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0);
  parameter[1].InitAsDescriptorTable(1,&range,D3D12_SHADER_VISIBILITY_PIXEL);
  CD3DX12_DESCRIPTOR_RANGE sampler_range;sampler_range.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,1,0);
  parameter[2].InitAsDescriptorTable(1,&sampler_range,D3D12_SHADER_VISIBILITY_PIXEL);
  const CD3DX12_ROOT_SIGNATURE_DESC root_desc(3,parameter,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
  ComPtr<ID3DBlob> bytes,error,vs,ps;ComPtr<ID3D12RootSignature> root;
  winrt::check_hresult(D3D12SerializeRootSignature(&root_desc,D3D_ROOT_SIGNATURE_VERSION_1,&bytes,&error));
  winrt::check_hresult(device->CreateRootSignature(0,bytes->GetBufferPointer(),bytes->GetBufferSize(),IID_PPV_ARGS(&root)));
  std::string packing(d3d12::fragment_packing);
  if(argc>1&&std::string(argv[1])=="--unpatched-half") packing+=R"(
float4 legacy_half(float4 v){if(!isnan(v.x)&&!isinf(v.x))v.x=clamp(v.x,-65504.,65504.);return v;}
#define rsx_half_round legacy_half
)";
  if(argc>1&&std::string(argv[1])=="--unpatched-packing") packing+=R"(
uint legacy_pack(float4 v){uint4 b=(uint4)round(clamp(v,-1.,1.)*255.);return (b.x<<24)|(b.y<<16)|(b.z<<8)|b.z;}
#define packUnorm4x8 legacy_pack
)";
  const std::array math_ops{FUNCTION::DP2,FUNCTION::DP2A,FUNCTION::DP3,FUNCTION::DP3_PRECISE,FUNCTION::DP4,FUNCTION::DPH,FUNCTION::SFL,FUNCTION::STR,FUNCTION::FRACT,FUNCTION::REFL};
  std::string shared_math="float4 common_math(float4 a,uint index){float4 b=float4(-.5,.25,2.,1.);float4 c=float4(.75,0.,0.,0.);switch(index){";
  for(UINT index=0;index<math_ops.size();++index){auto expression=*rsx::common_math_expression(math_ops[index],true);
   for(const auto& [from,to]:{std::pair{"$0","a"},{"$1","b"},{"$2","c"}}){size_t offset;while((offset=expression.find(from))!=std::string::npos)expression.replace(offset,2,to);}
   shared_math+="case "+std::to_string(index)+":return "+d3d12::cast_single_argument_vectors(expression)+";";
  }shared_math+="default:return 0.;}}\n";
  const std::string shader=std::string(d3d12::float_multiply_add)+shared_math+std::string(d3d12::conditional_select)+std::string(d3d12::fragment_color_conversion)+packing+
   "Texture2D<float4> sampled:register(t0); SamplerState sample_state:register(s0);\nstatic float4 texture_parameters[48];\n"+((argc>1&&std::string(argv[1])=="--unpatched")?std::string(R"(
void _enable_texture_expand(uint index) {}
void _disable_texture_expand() {}
float4 process_texel(float4 rgba,uint control) {if((control&16u)!=0u&&rgba.a<.000001)discard;return rgba;}
)"):std::string(d3d12::texel_conversion))+R"(
cbuffer Input:register(b0){float4 color;uint control;uint mode;uint remap;uint unused;}
float4 vs(uint id:SV_VertexID):SV_Position {float2 p=float2((id<<1)&2,id&2);return float4(p*float2(2,-2)+float2(-1,1),0,1);}
float4 ps():SV_Target0 {
 texture_parameters[2]=asfloat(uint4(0,0,remap,control));
 if(mode==1) _enable_texture_expand(0);
 float4 value=process_texel(mode==3?sampled.Load(int3(0,0,0)):color,control);
 if(mode==1) _disable_texture_expand();
 if(mode==2) value.rgb=linear_to_srgb(value).rgb;
 if(mode==13)value=sampled.SampleLevel(sample_state,float2(.5,.5),asfloat(remap));
 return value;
}
uint4 ps_pack():SV_Target0 {
 if(mode>=100)return asuint(common_math(color,mode-100));
 if(mode==12)return asuint(rsx_half_round(color));
 if(mode==4)return uint4(packUnorm4x8(color),0,0,0);
 if(mode==5)return uint4(packSnorm4x8(color),0,0,0);
 if(mode==6)return asuint(unpackUnorm4x8(control));
 if(mode==7)return asuint(unpackSnorm4x8(control));
 if(mode==8)return uint4(packUnorm2x16(color.xy),0,0,0);
 if(mode==9)return uint4(packSnorm2x16(color.xy),0,0,0);
 if(mode==10)return uint4(asuint(unpackUnorm2x16(control)),0,0);
 return uint4(asuint(unpackSnorm2x16(control)),0,0);
})";
  auto compile=[&](const char* entry,const char* profile,ComPtr<ID3DBlob>& out){
   auto hr=D3DCompile(shader.data(),shader.size(),nullptr,nullptr,nullptr,entry,profile,0,0,&out,error.ReleaseAndGetAddressOf());
   if(FAILED(hr)&&error) std::fprintf(stderr,"%s",(const char*)error->GetBufferPointer());winrt::check_hresult(hr);
  };
  compile("vs","vs_5_0",vs);compile("ps","ps_5_0",ps);
  D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pd.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
  pd.BlendState=CD3DX12_BLEND_DESC(D3D12_DEFAULT);pd.RasterizerState=CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
  pd.DepthStencilState=CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);pd.DepthStencilState.DepthEnable=FALSE;pd.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
  pd.SampleMask=UINT_MAX;pd.SampleDesc.Count=1;pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;pd.NumRenderTargets=1;pd.RTVFormats[0]=DXGI_FORMAT_R32G32B32A32_FLOAT;
  ComPtr<ID3D12PipelineState> pipeline;winrt::check_hresult(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&pipeline)));
  const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
  const auto desc=CD3DX12_RESOURCE_DESC::Tex2D(pd.RTVFormats[0],3,2,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  ComPtr<ID3D12Resource> image;winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&image)));
  D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV,3};ComPtr<ID3D12DescriptorHeap> views;winrt::check_hresult(device->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&views)));
  const auto view=views->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(image.Get(),nullptr,view);
  auto source_desc=CD3DX12_RESOURCE_DESC::Tex2D(desc.Format,4,4,1,2,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  ComPtr<ID3D12Resource> source;winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&source_desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&source)));
  auto source_view=view;source_view.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  device->CreateRenderTargetView(source.Get(),nullptr,source_view);
  D3D12_DESCRIPTOR_HEAP_DESC srv_hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,65536,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
  ComPtr<ID3D12DescriptorHeap> srv_heap;winrt::check_hresult(device->CreateDescriptorHeap(&srv_hd,IID_PPV_ARGS(&srv_heap)));
  auto mip_view=source_view;mip_view.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  D3D12_RENDER_TARGET_VIEW_DESC mip_rtv{};mip_rtv.Format=desc.Format;mip_rtv.ViewDimension=D3D12_RTV_DIMENSION_TEXTURE2D;mip_rtv.Texture2D.MipSlice=1;
  device->CreateRenderTargetView(source.Get(),&mip_rtv,mip_view);
  D3D12_DESCRIPTOR_HEAP_DESC sampler_hd{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,1,D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
  ComPtr<ID3D12DescriptorHeap> sampler_heap;winrt::check_hresult(device->CreateDescriptorHeap(&sampler_hd,IID_PPV_ARGS(&sampler_heap)));
  D3D12_DESCRIPTOR_HEAP_DESC cache_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,64};
  ComPtr<ID3D12DescriptorHeap> cached_views,cached_samplers;winrt::check_hresult(device->CreateDescriptorHeap(&cache_desc,IID_PPV_ARGS(&cached_views)));
  cache_desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;winrt::check_hresult(device->CreateDescriptorHeap(&cache_desc,IID_PPV_ARGS(&cached_samplers)));
  d3d12::cpu_descriptor_cache descriptor_cache;descriptor_cache.init(cached_views.Get(),cached_samplers.Get(),0);
  const bool bank_test=argc>1&&std::string(argv[1])=="--descriptor-bank";
  UINT last_mapping=UINT_MAX;size_t next_view=0;unsigned bank_resets=0;
  ComPtr<ID3D12DescriptorHeap> staging_view;D3D12_DESCRIPTOR_HEAP_DESC staging_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,1};
  winrt::check_hresult(device->CreateDescriptorHeap(&staging_desc,IID_PPV_ARGS(&staging_view)));
  struct input {float color[4];UINT control,mode,remap,unused;};unsigned cases=0;
  auto check=[&](input data,UINT mapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING){
   winrt::check_hresult(allocator->Reset());winrt::check_hresult(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   if(!cases){const float original[]{.1f,.5f,.75f,1.f};commands->ClearRenderTargetView(source_view,original,0,nullptr);const float other[]{.8f,.2f,.3f,1.f};commands->ClearRenderTargetView(mip_view,other,0,nullptr);
    auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);commands->ResourceBarrier(1,&barrier);}
   D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=desc.Format;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=2;srv.Shader4ComponentMapping=mapping;
   auto selected_view=srv_heap->GetGPUDescriptorHandleForHeapStart();
   if(bank_test){
    if(cases%71==0){d3d12::reset_texture_bank(srv_heap.Get());++bank_resets;}
    if(mapping!=last_mapping){++d3d12::texture_epoch();last_mapping=mapping;}
    auto selected=d3d12::select_texture_bank(srv_heap.Get(),next_view);
    if(selected.copy){descriptor_cache.write_view(device.Get(),source.Get(),srv,staging_view->GetCPUDescriptorHandleForHeapStart());
     auto destination=srv_heap->GetCPUDescriptorHandleForHeapStart();destination.ptr+=selected.offset*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
     device->CopyDescriptorsSimple(1,destination,staging_view->GetCPUDescriptorHandleForHeapStart(),D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
     d3d12::commit_texture_bank(srv_heap.Get(),selected.offset);next_view+=20;
    }
    selected_view.ptr+=selected.offset*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   }else descriptor_cache.write_view(device.Get(),source.Get(),srv,srv_heap->GetCPUDescriptorHandleForHeapStart());
   D3D12_SAMPLER_DESC sampler{};sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_POINT;sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;sampler.MaxAnisotropy=1;sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_ALWAYS;
   if(data.unused>>8){sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;sampler.MaxAnisotropy=data.unused>>8;d3d12::configure_sampler_anisotropy(sampler);
    if(sampler.Filter!=D3D12_FILTER_ANISOTROPIC||sampler.MaxAnisotropy!=(std::min)(data.unused>>8,16u))throw std::runtime_error("Anisotropic filter not selected");}
   d3d12::configure_sampler_lod(sampler,(data.unused&1)!=0,2,0,15,0);
   const auto regular_filter=sampler.Filter;
   sampler.Filter=d3d12::configure_sampler_comparison(sampler.Filter,true);
   if(D3D12_DECODE_FILTER_REDUCTION(sampler.Filter)!=D3D12_FILTER_REDUCTION_TYPE_COMPARISON)throw std::runtime_error("Comparison sampler enable failed");
   sampler.Filter=d3d12::configure_sampler_comparison(sampler.Filter,false);
   if(sampler.Filter!=regular_filter)throw std::runtime_error("Stale comparison filter after shader switch");
   if(argc>1&&std::string(argv[1])=="--unpatched-lod")sampler.MaxLOD=15;
   descriptor_cache.write_sampler(device.Get(),sampler,sampler_heap->GetCPUDescriptorHandleForHeapStart());
   ID3D12DescriptorHeap* descriptors[]{srv_heap.Get(),sampler_heap.Get()};commands->SetDescriptorHeaps(2,descriptors);
   const float clear[]{-.25f,-.25f,-.25f,-.25f};commands->ClearRenderTargetView(view,clear,0,nullptr);
   commands->SetGraphicsRootSignature(root.Get());commands->SetGraphicsRoot32BitConstants(0,8,&data,0);commands->SetPipelineState(pipeline.Get());
   commands->SetGraphicsRootDescriptorTable(1,selected_view);commands->SetGraphicsRootDescriptorTable(2,sampler_heap->GetGPUDescriptorHandleForHeapStart());
   const D3D12_VIEWPORT viewport{0,0,3,2,0,1};const D3D12_RECT scissor{0,0,3,2};commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&scissor);
   commands->OMSetRenderTargets(1,&view,FALSE,nullptr);commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);commands->DrawInstanced(3,1,0,0);
   const auto result=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),image.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
   UINT control=data.control;bool bx2=data.mode==1&&(control&(1u<<26));if(bx2) control=(control&~15u)|(((data.remap>>16)&15u)<<6);
   for(unsigned pixel=0;pixel<6;++pixel) for(unsigned lane=0;lane<4;++lane){
    const UINT bit=1u<<((lane+1)%4);float expected=data.color[lane];
    if((control&16)&&data.color[3]<.000001f) expected=-.25f;
    else {
     if(control&32) expected=std::floor(expected*255.f)/255.f;
     const bool wide=control&(1u<<28);float scale=wide?65535.f:255.f,half=wide?32768.f:128.f,denom=wide?32767.f:127.f;
     if((control>>10)&bit){int value=int(std::floor(expected*scale+.5f));if(value>=int(half))value-=int(scale+1);expected=value/denom;}
     else if(control&bit) expected=gamma_decode(expected);
     else if((control>>6)&bit) expected=bx2?expected*2-1:(std::floor(expected*scale+.5f)-half)/denom;
     if(data.mode==2&&lane<3)expected=gamma_encode(expected);
    }
    float actual;std::memcpy(&actual,result.bytes.data()+(pixel*4+lane)*4,4);
    if(!std::isfinite(actual)||std::abs(actual-expected)>2.e-5f){std::fprintf(stderr,"case=%u flags=%x mode=%u lane=%u actual=%g expected=%g\n",cases,data.control,data.mode,lane,actual,expected);throw std::runtime_error("RSX texel conversion mismatch");}
   }++cases;
  };
  for(UINT mask=0;mask<16;++mask) for(UINT shift:{0u,6u,10u}) for(UINT wide:{0u,1u<<28})
   check({{.1f,.5f,.75f,1.f},(mask<<shift)|wide,0,0,0});
  for(float value:{0.f,.0031308f,.04045f,.18f,.5f,1.f})check({{value,value,value,.37f},0,2,0,0});
  check({{.1f,.5f,.75f,1.f},15u|(15u<<6)|(15u<<10),0,0,0});
  check({{.1f,.5f,.75f,1.f},(1u<<26)|15u,1,15u<<16,0});
  check({{.1f,.5f,.75f,1.f},32u,0,0,0});
  check({{.1f,.5f,.75f,0.f},16u,0,0,0});
  const float original[]{.1f,.5f,.75f,1.f,0.f,1.f};
  for(const std::array<UINT,4> native:{std::array<UINT,4>{0,1,2,3},{2,1,0,3},{0,4,5,3},{0,0,0,0},{0,0,0,5},{2,1,0,5},{0,1,2,5}})
  {
   const UINT base=D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(native[0],native[1],native[2],native[3]);
   for(UINT scenario=0;scenario<337;++scenario)
   {
    std::array<std::uint8_t,4> channels{},controls{};UINT encoded=scenario<256?scenario:scenario-256;
    for(UINT lane=0;lane<4;++lane){channels[lane]=scenario<256?(encoded>>(lane*2))&3u:3-lane;controls[lane]=scenario<256?2:encoded%3;if(scenario>=256)encoded/=3;}
    input data{{},0,3,0,0};
    for(UINT lane=0;lane<4;++lane){UINT argb=(lane+1)%4;data.color[lane]=controls[argb]==0?0.f:controls[argb]==1?1.f:original[native[(channels[argb]+3)%4]];}
    const UINT mapping=(argc>1&&std::string(argv[1])=="--unpatched-remap")?base:d3d12::compose_texture_remap(base,channels,controls);
    check(data,mapping);
   }
  }
  for(UINT mipmapped:{0u,1u})for(float lod:{0.f,1.f,4.f}){
   const bool second=mipmapped&&lod>=1.f;
   check({{second?.8f:.1f,second?.2f:.5f,second?.3f:.75f,1.f},0,13,std::bit_cast<UINT>(lod),mipmapped});
  }
  std::printf("D3D12_SAMPLER_LOD_PASS cases=6\n");
  for(UINT level:{2u,4u,8u,16u,32u})check({{.1f,.5f,.75f,1.f},0,13,0,level<<8});
  for(auto filter:{D3D12_FILTER_MIN_MAG_MIP_POINT,D3D12_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR}){
   D3D12_SAMPLER_DESC sampler{};sampler.Filter=filter;sampler.MaxAnisotropy=8;d3d12::configure_sampler_anisotropy(sampler);
   const auto expected=filter==D3D12_FILTER_MIN_MAG_MIP_POINT?filter:D3D12_FILTER_COMPARISON_ANISOTROPIC;
   if(sampler.Filter!=expected)throw std::runtime_error("Point/comparison filter semantics changed");
  }
  std::printf("D3D12_ANISOTROPY_PASS gpu_cases=5\n");
  if(descriptor_cache.view_hits<100||descriptor_cache.sampler_hits<100)throw std::runtime_error("Descriptor reuse did not occur");
  std::printf("D3D12_DESCRIPTOR_CACHE_PASS views=%llu samplers=%llu\n",descriptor_cache.view_hits,descriptor_cache.sampler_hits);
  if(bank_test){if(!d3d12::texture_bank_reuses||!bank_resets)throw std::runtime_error("Descriptor bank did not reuse/reset");
   std::printf("TEXTURE_BANK_GPU_PASS copies=%llu reuses=%llu generation_resets=%u shader_pixels=verified\n",d3d12::texture_bank_copies,d3d12::texture_bank_reuses,bank_resets);}

  ComPtr<ID3DBlob> packed_ps;compile("ps_pack","ps_5_0",packed_ps);
  pd.PS={packed_ps->GetBufferPointer(),packed_ps->GetBufferSize()};pd.RTVFormats[0]=DXGI_FORMAT_R32G32B32A32_UINT;
  ComPtr<ID3D12PipelineState> packed_pipeline;winrt::check_hresult(device->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(&packed_pipeline)));
  const auto packed_desc=CD3DX12_RESOURCE_DESC::Tex2D(pd.RTVFormats[0],1,1,1,1,1,0,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
  ComPtr<ID3D12Resource> packed_image;winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&packed_desc,D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(&packed_image)));
  device->CreateRenderTargetView(packed_image.Get(),nullptr,source_view);
  UINT packing_cases=0;
  auto check_packing=[&](input data,const std::array<UINT,4>& expected,bool exact){
   winrt::check_hresult(allocator->Reset());winrt::check_hresult(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   commands->SetGraphicsRootSignature(root.Get());commands->SetGraphicsRoot32BitConstants(0,8,&data,0);commands->SetPipelineState(packed_pipeline.Get());
   const D3D12_VIEWPORT vp{0,0,1,1,0,1};const D3D12_RECT rect{0,0,1,1};commands->RSSetViewports(1,&vp);commands->RSSetScissorRects(1,&rect);
   commands->OMSetRenderTargets(1,&source_view,FALSE,nullptr);commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);commands->DrawInstanced(3,1,0,0);
   auto result=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),packed_image.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,0);
   for(UINT lane=0;lane<4;++lane){UINT actual;std::memcpy(&actual,result.bytes.data()+lane*4,4);
    const bool half_nan=data.mode==12&&std::isnan(std::bit_cast<float>(expected[lane]))&&std::isnan(std::bit_cast<float>(actual));
    if(!half_nan&&(exact?actual!=expected[lane]:(!std::isfinite(std::bit_cast<float>(actual))||std::abs(std::bit_cast<float>(actual)-std::bit_cast<float>(expected[lane]))>2.e-7f))){
     std::fprintf(stderr,"packing=%u mode=%u lane=%u actual=%08x expected=%08x\n",packing_cases,data.mode,lane,actual,expected[lane]);throw std::runtime_error("RSX packed material/depth bits mismatch");}}
   ++packing_cases;
  };
  UINT random=0x12345678;
  const std::array<std::array<float,4>,8> fixed{{{0,0,0,0},{1,.5,.25,.75},{-1,-.5,.25,.75},{.1,.2,.3,.4},{-2,2,-.99,.99},{1,0,0,1},{0,1,0,0},{.25,.5,.75,1}}};
  for(UINT trial=0;trial<136;++trial){input data{};
   for(UINT lane=0;lane<4;++lane){random=random*1664525u+1013904223u;data.color[lane]=trial<8?fixed[trial][lane]:float(int((random>>16)&255)-128)/64.f;}
   const UINT word=random;
   for(UINT mode=4;mode<12;++mode){data.mode=mode;data.control=word;std::array<UINT,4> expected{};
    const bool wide=mode>=8;const UINT bits=wide?16:8;const UINT mask=wide?65535:255;const bool signed_value=mode==5||mode==7||mode==9||mode==11;
    const float scale=signed_value?float(mask>>1):float(mask);const bool pack=mode==4||mode==5||mode==8||mode==9;
    for(UINT lane=0;lane<(wide?2u:4u);++lane){if(pack){auto value=std::int32_t(std::nearbyint(std::clamp(data.color[lane],signed_value?-1.f:0.f,1.f)*scale));expected[0]|=(UINT(value)&mask)<<(lane*bits);}
     else {UINT raw=(word>>(lane*bits))&mask;std::int32_t value=std::int32_t(raw);if(signed_value&&(raw&(1u<<(bits-1))))value-=1u<<bits;float decoded=std::max(float(value)/scale,-1.f);expected[lane]=std::bit_cast<UINT>(decoded);}}
    check_packing(data,expected,pack);
   }
  }
  const std::array<float,16> half_values{.1f,.3333333f,1.0001f,-.00001f,0.f,-0.f,65504.f,65520.f,-65520.f,1.e-7f,1.e-9f,-1.e-7f,INFINITY,-INFINITY,NAN,123.456f};
  for(UINT trial=0;trial<144;++trial){input data{{},0,12,0,0};std::array<UINT,4> expected{};
   for(UINT lane=0;lane<4;++lane){random=random*1664525u+1013904223u;data.color[lane]=trial<16?half_values[(trial+lane)%16]:float(int(random>>8)-0x800000)/113.7f;
    const auto half=DirectX::PackedVector::XMConvertFloatToHalf(data.color[lane]);expected[lane]=std::bit_cast<UINT>(DirectX::PackedVector::XMConvertHalfToFloat(half));}
   check_packing(data,expected,true);
  }
  device->CreateRenderTargetView(source.Get(),nullptr,source_view);
  unsigned display_cases=0;
  for(float alpha:{0.f,8.f/255.f,1.f})for(bool ram:{false,true}){
   winrt::check_hresult(allocator->Reset());winrt::check_hresult(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(source.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);commands->ResourceBarrier(1,&barrier);
   const float color[]{.1f,.5f,.75f,alpha};commands->ClearRenderTargetView(source_view,color,0,nullptr);
   barrier=CD3DX12_RESOURCE_BARRIER::Transition(source.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);commands->ResourceBarrier(1,&barrier);
   // Fence the clear before resetting this allocator in check().
   auto snapshot=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),source.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,0);
   const UINT mapping=argc>1&&std::string(argv[1])=="--unpatched-display"?D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING:d3d12::display_component_mapping(ram);
   check({{ram?.5f:.1f,ram?.75f:.5f,ram?alpha:.75f,1.f},0,3,0,0},mapping);
   ++display_cases;
  }
  std::printf("D3D12_OPAQUE_DISPLAY_PASS cases=%u RGB unchanged, alpha independent of guest opacity\n",display_cases);
  device->CreateRenderTargetView(packed_image.Get(),nullptr,source_view);
  const UINT packing_only_cases=packing_cases;
  for(UINT op=0;op<math_ops.size();++op)for(UINT trial=0;trial<8;++trial){
   input data{{float(int(trial)-4)*.25f,-.5f,.75f,1.f},0,100+op,0,0};const auto* a=data.color;
   const float dot2=a[0]*-.5f+a[1]*.25f,dot3=dot2+a[2]*2.f,dot4=dot3+a[3];
   std::array<UINT,4> expected{};const float n[]{-.5f,.25f,2.f,1.f};
   for(UINT lane=0;lane<4;++lane){float value=op==0?dot2:op==1?dot2+.75f:op==2||op==3?dot3:op==4?dot4:op==5?dot3+1.f:op==6?0.f:op==7?1.f:op==8?a[lane]-std::floor(a[lane]):a[lane]-2.f*dot4*n[lane];expected[lane]=std::bit_cast<UINT>(value);}
   check_packing(data,expected,false);
  }
  std::printf("D3D12_SHARED_SHADER_MATH_PASS cases=80\n");
  std::printf("D3D12_PACKING_PASS cases=%u\n",packing_only_cases);
  // Endian conversion uses the same immutable upload ring contract as textures.
  ComPtr<ID3D12Resource> scratch;
  std::vector<std::shared_ptr<d3d12::gpu_transfer>> retained;
  auto raw_desc=CD3DX12_RESOURCE_DESC::Buffer(1024);CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
  ComPtr<ID3D12Resource> raw;winrt::check_hresult(device->CreateCommittedResource(&upload_heap,D3D12_HEAP_FLAG_NONE,&raw_desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&raw)));
  std::array<UINT,256> pattern{};for(UINT i=0;i<256;++i)pattern[i]=0x12345678u+i*0x01234567u;
  const auto converted_desc=CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R32G32B32A32_UINT,2,2,1,1);
  for(UINT element:{2u,4u}){
   ComPtr<ID3D12Resource> converted;winrt::check_hresult(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&converted_desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&converted)));
   winrt::check_hresult(allocator->Reset());winrt::check_hresult(commands->Reset(allocator.Get(),nullptr));d3d12::barriers::reset(commands.Get());
   const d3d12::guest_surface_source payload{std::as_bytes(std::span(pattern)),64,element==2?2u:4u,4,1,element==2?d3d12::transfer_codec::swap16:d3d12::transfer_codec::swap32};
   auto work=d3d12::prepare_gpu_upload(device.Get(),payload,payload.codec,64,payload.height,4,256,raw.Get(),0,scratch.Get());
   retained.push_back(work);scratch=work->output;d3d12::record_gpu_transfer(commands.Get(),*work);
   D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{0,{converted_desc.Format,2,2,1,256}};
   const auto target=CD3DX12_TEXTURE_COPY_LOCATION(converted.Get(),0);const auto source=CD3DX12_TEXTURE_COPY_LOCATION(scratch.Get(),footprint);
   commands->CopyTextureRegion(&target,0,0,0,&source,nullptr);
   d3d12::alias_transition(commands.Get(),scratch.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
   const auto result=d3d12::download_plane(device.Get(),queue.Get(),commands.Get(),converted.Get(),D3D12_RESOURCE_STATE_COPY_DEST,0);
   for(UINT y=0;y<2;++y)for(UINT x=0;x<8;++x){const UINT v=pattern[y*64+x];
    const UINT expected=element==2?((v&0x00ff00ffu)<<8)|((v&0xff00ff00u)>>8):_byteswap_ulong(v);
    UINT actual;std::memcpy(&actual,result.bytes.data()+(y*8+x)*4,4);if(actual!=expected)throw std::runtime_error("GPU upload byte conversion mismatch");}
  }
  if(retained.size()!=2||retained[0]->output==retained[1]->output)throw std::runtime_error("Upload scratch growth did not retain old allocation");
  std::printf("D3D12_UPLOAD_COMPUTE_PASS cases=2 growth_retained=1\n");

  ComPtr<ID3D12InfoQueue> messages;if(SUCCEEDED(device.As(&messages))){
   for(UINT64 i=0;i<messages->GetNumStoredMessagesAllowedByRetrievalFilter();++i){SIZE_T size=0;messages->GetMessage(i,nullptr,&size);std::vector<std::byte> bytes(size);auto* message=reinterpret_cast<D3D12_MESSAGE*>(bytes.data());winrt::check_hresult(messages->GetMessage(i,message,&size));
    if(message->Severity==D3D12_MESSAGE_SEVERITY_ERROR||message->Severity==D3D12_MESSAGE_SEVERITY_CORRUPTION){std::fprintf(stderr,"%s\n",message->pDescription);throw std::runtime_error("GPU validation error");}
   }
  }
  std::printf("D3D12_TEXEL_CONVERSION_PASS cases=%u debug=%u\n",cases,debug);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}

