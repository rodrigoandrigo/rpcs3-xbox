#include "Emu/RSX/D3D12/D3D12MemoryBlit.h"
#include "Emu/RSX/D3D12/D3D12UwpPresentation.h"
#include <d3d12sdklayers.h>
#include <array>
#include <cmath>
#include <cstdio>
using namespace d3d12;using Microsoft::WRL::ComPtr;
void require(bool p,const char* m){if(!p)throw std::runtime_error(m);}
int main(){try{
 ComPtr<ID3D12Debug> debug;transfer_check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));debug->EnableDebugLayer();auto [device,queue]=create_uwp_device();memory_blit_cache cache;unsigned cases=0;uint64_t bytes=0;
 auto run=[&](memory_blit_config c,const tile_dma_layout* source_dma=nullptr,const tile_dma_layout* destination_dma=nullptr){
  validate_memory_blit(c);std::vector<std::byte> source(c.source_bytes),previous(c.output_bytes,std::byte(0x95));for(size_t i=0;i<source.size();i++)source[i]=std::byte((i*37+i/5+11)&255);
  auto expected=previous;
  auto load=[&](UINT x,UINT y){if(c.flags&blit_flip_x)x=c.sw-1-x;if(c.flags&blit_flip_y)y=c.sh-1-y;const auto at=memory_blit_address(c,true,x,y);std::array<float,4> value{};
   if(c.sbpp==4){value={float(std::to_integer<unsigned>(source[at+1]))/255,float(std::to_integer<unsigned>(source[at+2]))/255,float(std::to_integer<unsigned>(source[at+3]))/255,float(std::to_integer<unsigned>(source[at]))/255};}
   else{const auto word=(std::to_integer<unsigned>(source[at])<<8)|std::to_integer<unsigned>(source[at+1]);value={float(word>>11)/31,float((word>>5)&63)/63,float(word&31)/31,1};}return value;
  };
  for(UINT y=0;y<c.ch;y++)for(UINT x=0;x<c.cw;x++){
   const auto output=memory_blit_address(c,false,x,y);
   if(!(c.flags&blit_resample)&&c.sbpp==c.dbpp){UINT xx=x+c.cx,yy=y+c.cy;if(c.flags&blit_flip_x)xx=c.sw-1-xx;if(c.flags&blit_flip_y)yy=c.sh-1-yy;const auto at=memory_blit_address(c,true,xx,yy);memcpy(expected.data()+output,source.data()+at,c.dbpp);continue;}
   std::array<float,4> value;
   if(!(c.flags&blit_resample))value=load(x+c.cx,y+c.cy);
   else if(!(c.flags&blit_linear))value=load(std::min(c.sw-1,UINT((uint64_t(2*(x+c.cx)+1)*c.sw)/(2*c.dw))),std::min(c.sh-1,UINT((uint64_t(2*(y+c.cy)+1)*c.sh)/(2*c.dh))));
   else{float px=std::clamp((float(x+c.cx)+.5f)*float(c.sw)/float(c.dw)-.5f,0.f,float(c.sw-1)),py=std::clamp((float(y+c.cy)+.5f)*float(c.sh)/float(c.dh)-.5f,0.f,float(c.sh-1));UINT ax=UINT(px),ay=UINT(py),bx=std::min(ax+1,c.sw-1),by=std::min(ay+1,c.sh-1);const auto a=load(ax,ay),b=load(bx,ay),d=load(ax,by),e=load(bx,by);float fx=px-ax,fy=py-ay;for(unsigned k=0;k<4;k++){float top=a[k]*(1-fx)+b[k]*fx,bottom=d[k]*(1-fx)+e[k]*fx;value[k]=top*(1-fy)+bottom*fy;}}
   if(c.dbpp==4){const unsigned channels[]{3,0,1,2};for(unsigned k=0;k<4;k++)expected[output+k]=std::byte(unsigned(std::floor(std::clamp(value[channels[k]],0.f,1.f)*255+.5f)));}
   else{const auto v=(unsigned(std::floor(value[0]*31+.5f))<<11)|(unsigned(std::floor(value[1]*63+.5f))<<5)|unsigned(std::floor(value[2]*31+.5f));expected[output]=std::byte(v>>8);expected[output+1]=std::byte(v);}
  }
  auto physical_source=source,physical_previous=previous;
  if(source_dma){physical_source.assign(source_dma->physical_bytes,std::byte{0xa7});for(const auto& r:source_dma->runs)for(UINT k=0;k<r.length;k++)physical_source[r.physical+k]=source[r.packed+k];}
  if(destination_dma){physical_previous.assign(destination_dma->physical_bytes,std::byte{0x95});auto physical_expected=physical_previous;
   for(const auto& r:destination_dma->runs)for(UINT k=0;k<r.length;k++)physical_expected[r.physical+k]=expected[r.packed+k];expected=std::move(physical_expected);}
  const auto uploaded=memory_blit_upload_bytes.load();
  const bool omit=!destination_dma&&memory_blit_overwrites_output(c);
  const auto actual=gpu_memory_blit(device.Get(),queue.Get(),cache,c,physical_source,omit?std::span<const std::byte>{}:std::span<const std::byte>(physical_previous),source_dma,destination_dma);
  require(memory_blit_upload_bytes.load()-uploaded==physical_source.size()+(omit?0:physical_previous.size()),"Unexpected destination upload");
  if(actual!=expected){size_t mismatch=0;while(actual[mismatch]==expected[mismatch])mismatch++;printf("MISMATCH flags=%u src=%ux%u dst=%ux%u bpp=%u/%u byte=%zu gpu=%u cpu=%u\n",c.flags,c.sw,c.sh,c.dw,c.dh,c.sbpp,c.dbpp,mismatch,std::to_integer<unsigned>(actual[mismatch]),std::to_integer<unsigned>(expected[mismatch]));throw std::runtime_error("GPU memory blit differs from scalar oracle");}
  bytes+=actual.size();cases++;
 };
 for(UINT sbpp:{2u,4u})for(UINT dbpp:{2u,4u})for(UINT filter:{0u,1u})for(UINT flip:{0u,4u,8u,12u})for(bool scale:{false,true})for(bool swizzle:{false,true}){
  memory_blit_config c{};c.sw=9;c.sh=7;c.spitch=11*sbpp;c.sbpp=sbpp;c.dw=scale?13:9;c.dh=scale?5:7;c.dbpp=dbpp;c.cx=1;c.cy=1;c.cw=c.dw-2;c.ch=c.dh-2;c.dpitch=(c.cw+3)*dbpp;c.flags=(scale||sbpp!=dbpp?blit_resample:0)|(filter?blit_linear:0)|flip;c.source_bytes=c.spitch*(c.sh-1)+c.sw*sbpp;c.output_bytes=c.dpitch*(c.ch-1)+c.cw*dbpp;
  if(swizzle){c.flags|=blit_swizzled;c.swizzle_w=std::bit_ceil(c.dw);c.swizzle_h=std::bit_ceil(c.dh);c.output_bytes=c.swizzle_w*c.swizzle_h*dbpp;}run(c);
 }
 // Odd origins and row pitches exercise byte-granular atomic stores.
 for(UINT bpp:{2u,4u})for(UINT filter:{0u,1u})for(UINT origin:{0u,1u,2u,3u}){
  memory_blit_config c{};c.sw=11;c.sh=9;c.spitch=11*bpp+1;c.sbpp=bpp;c.dw=7;c.dh=5;c.dbpp=bpp;c.cw=7;c.ch=5;c.dbase=origin;c.dpitch=7*bpp+1;c.flags=blit_resample|(filter?blit_linear:0);c.source_bytes=c.spitch*9;c.output_bytes=origin+c.dpitch*5;run(c);
 }
 for(UINT bpp:{2u,4u}){memory_blit_config c{};c.sw=c.dw=c.cw=5;c.sh=c.dh=c.ch=3;c.sbpp=c.dbpp=bpp;c.spitch=c.dpitch=5*bpp;c.source_bytes=c.output_bytes=15*bpp;run(c);}
 // Physical tile permutations use the shared address contract for all banks and pitch factors.
 for(UINT sbpp:{2u,4u})for(UINT dbpp:{2u,4u})for(UINT bank:{0u,1u,2u,3u})for(UINT pitch:{256u,512u,768u,1024u})for(UINT direction:{32u,64u,96u}){
  memory_blit_config c{};c.sw=7;c.sh=5;c.spitch=pitch;c.sbpp=sbpp;c.dw=9;c.dh=7;c.dbpp=dbpp;c.cw=9;c.ch=7;c.dpitch=pitch;c.flags=blit_resample|direction;c.source_bytes=c.output_bytes=256*1024;
  const UINT factor=pitch==768?1:pitch/256,prime=pitch==768?3:1;c.source_tile={prime,factor,pitch/256,0x200000,256*1024,256,0,pitch,bank,c.sw,c.sh,c.spitch,sbpp};c.destination_tile={prime,factor,pitch/256,0x300000,256*1024,512,0,pitch,bank,c.cw,c.ch,c.dpitch,dbpp};run(c);
 }
 // Adjacent descriptor gathers/scatters: permuted physical tiles, distinct banks,
 // complete-image filtering across seams, and untouched physical padding.
 for(UINT parts:{2u,3u,4u})for(UINT bank:{0u,1u,2u,3u})for(UINT sbpp:{2u,4u})for(UINT dbpp:{2u,4u})for(UINT filter:{0u,1u})for(UINT direction:{1u,2u,3u}){
  memory_blit_config c{};c.sw=9;c.sh=13;c.spitch=9*sbpp;c.sbpp=sbpp;c.dw=11;c.dh=17;c.dbpp=dbpp;c.cw=11;c.ch=17;c.dpitch=11*dbpp;c.flags=blit_resample|blit_flip_y|(filter?blit_linear:0);c.source_bytes=c.spitch*c.sh;c.output_bytes=c.dpitch*c.ch;
  auto layout=[&](UINT width,UINT rows,UINT bpp){tile_dma_layout dma;dma.physical_bytes=parts*65536;dma.packed_bytes=width*rows*bpp;
   for(UINT y=0;y<rows;y++){UINT part=std::min(parts-1,y*parts/rows),first=(part*rows+parts-1)/parts;
    const UINT pitch=256*(1+part%2),factor=pitch/256;rsx::detiler_config tile{1,factor,factor,0x400000+part*0x20000,65536,256,0,pitch,(bank+part)%4,width,rows,width*bpp,bpp};
    for(UINT x=0;x<width;x++)dma.runs.push_back({part*65536+rsx::tiled_dma_address(y-first,x,tile)-tile.tile_base_address,(y*width+x)*bpp,bpp});}
   validate_tile_dma(dma);return dma;};
  auto src=layout(c.sw,c.sh,sbpp),dst=layout(c.cw,c.ch,dbpp);run(c,(direction&1)?&src:nullptr,(direction&2)?&dst:nullptr);
 }
 unsigned dma_rejected=0;
 for(unsigned test=0;test<6;test++){tile_dma_layout dma{32,8,{{2,0,4},{16,4,4}}};
  if(test==0)dma.runs[0].physical=31;if(test==1)dma.runs[1].physical=4;if(test==2)dma.runs[1].packed=3;if(test==3)dma.runs[1].packed=5;if(test==4)dma.runs[1].length=0;if(test==5)dma.runs.clear();
  try{validate_tile_dma(dma);}catch(const std::invalid_argument&){dma_rejected++;}}
 require(dma_rejected==6,"Invalid GPU DMA accepted");
 // Rejections occur before GPU submission, including aliased/out-of-bounds tiles and clips.
 unsigned rejected=0;for(unsigned test=0;test<5;test++){memory_blit_config c{};c.sw=c.sh=c.dw=c.dh=c.cw=c.ch=2;c.spitch=c.dpitch=8;c.sbpp=c.dbpp=4;c.source_bytes=c.output_bytes=16;if(test==0)c.cw=3;if(test==1)c.source_bytes=1;if(test==2)c.flags=128;if(test==3){c.flags=blit_swizzled;c.swizzle_w=3;c.swizzle_h=2;}if(test==4){c.flags=blit_source_tile;c.source_tile.tile_pitch=256;}try{validate_memory_blit(c);}catch(const std::invalid_argument&){rejected++;}}require(rejected==5,"Invalid blit accepted");
 ComPtr<ID3D12InfoQueue> info;transfer_check(device.As(&info));for(UINT64 i=0;i<info->GetNumStoredMessages();i++){SIZE_T size=0;info->GetMessage(i,nullptr,&size);std::vector<char> data(size);auto* m=reinterpret_cast<D3D12_MESSAGE*>(data.data());info->GetMessage(i,m,&size);if(m->Severity<=D3D12_MESSAGE_SEVERITY_ERROR)throw std::runtime_error(m->pDescription);}
 printf("MEMORY_BLIT_GPU_PASS cases=%u bytes=%llu negative=%u dma_negative=%u SDK_errors=0\n",cases,bytes,rejected,dma_rejected);return 0;
}catch(const std::exception& e){fprintf(stderr,"MEMORY_BLIT_GPU_FAIL: %s\n",e.what());return 1;}}
