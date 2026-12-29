#pragma once
#include "Emu/RSX/D3D12/D3D12DeferredBlit.h"
#include "Emu/RSX/D3D12/D3D12CpuAccess.h"
#include <thread>
#include <atomic>
#include <cstdio>
namespace d3d12::test
{
 inline void deferred_require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
 struct fault_bridge{std::byte* guest;size_t size;uint32_t base;cpu_access_queue* queue;std::atomic<unsigned> faults{},queued{};};
 inline fault_bridge* active_bridge=nullptr;
 inline LONG CALLBACK deferred_fault(PEXCEPTION_POINTERS exception)
 {
  const auto* e=exception->ExceptionRecord;auto* bridge=active_bridge;
  if(!bridge||e->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION||e->NumberParameters<2)return EXCEPTION_CONTINUE_SEARCH;
  const auto at=e->ExceptionInformation[1],begin=reinterpret_cast<uintptr_t>(bridge->guest);
  if(at<begin||at>=begin+bridge->size)return EXCEPTION_CONTINUE_SEARCH;
  try{++bridge->faults;bridge->queue->submit(bridge->base+uint32_t(at-begin),1,e->ExceptionInformation[0]==1,false,[&]{++bridge->queued;});return EXCEPTION_CONTINUE_EXECUTION;}
  catch(...){return EXCEPTION_CONTINUE_SEARCH;}
 }
 struct deferred_probe_result{unsigned checks=0,faults=0;uint64_t downloads=0;};
 inline deferred_probe_result run_deferred_probe(ID3D12Device* device,ID3D12CommandQueue* queue)
 {
  constexpr uint32_t base=0x10000,size=16*4096;
  struct mapped_arena{
   HANDLE section=nullptr;std::byte* guest=nullptr;std::byte* sudo=nullptr;
   mapped_arena(){section=CreateFileMappingFromApp(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,size,nullptr);deferred_require(section,"Create shared arena failed");
    guest=static_cast<std::byte*>(MapViewOfFileFromApp(section,FILE_MAP_ALL_ACCESS,0,size));sudo=static_cast<std::byte*>(MapViewOfFileFromApp(section,FILE_MAP_ALL_ACCESS,0,size));deferred_require(guest&&sudo,"Map shared arena failed");}
   ~mapped_arena(){if(guest)UnmapViewOfFile(guest);if(sudo)UnmapViewOfFile(sudo);if(section)CloseHandle(section);}
  } arena;
  guest_pages protection([&](uint32_t address,uint64_t length,guest_protection mode){DWORD old=0;
   deferred_require(address>=base&&uint64_t(address)+length<=base+size,"Watch outside arena");
   deferred_require(!!VirtualProtectFromApp(arena.guest+address-base,size_t(length),mode==guest_protection::inaccessible?PAGE_NOACCESS:mode==guest_protection::readonly?PAGE_READONLY:PAGE_READWRITE,&old),"Protect arena failed");});
  deferred_blit_store pending(protection);cpu_access_queue broker;
  std::vector<uint64_t> revisions(size/4096,1);memory_blit_cache cache;deferred_probe_result result;
  fault_bridge bridge{arena.guest,size,base,&broker};
  struct handler_owner{PVOID handle=nullptr;~handler_owner(){if(handle)RemoveVectoredExceptionHandler(handle);active_bridge=nullptr;}} handler;
  active_bridge=&bridge;handler.handle=AddVectoredExceptionHandler(1,deferred_fault);deferred_require(handler.handle,"Install scoped fault handler failed");
  std::memset(arena.sudo,0x95,size);
  const auto commit=[&](const deferred_blit_page& page,std::span<const std::byte> bytes){
   deferred_require(revisions[(page.address-base)/4096]==page.revision,"Backing generation mismatch");std::memcpy(arena.sudo+page.address-base,bytes.data(),bytes.size());};
  const auto config=[](uint32_t bytes){memory_blit_config c{};c.sw=c.dw=c.cw=32;c.sh=c.dh=c.ch=bytes/128;c.spitch=c.dpitch=128;c.sbpp=c.dbpp=4;c.source_bytes=c.output_bytes=bytes;return c;};
  const auto reserve=[&](uint32_t offset,uint32_t length){const uint32_t first=offset/4096,count=(offset+length-1)/4096-first+1;
   auto key=pending.reserve(base+offset,length,std::span<const uint64_t>(revisions).subspan(first,count));deferred_require(key.has_value(),"Deferred admission failed");return *key;};
  const auto enqueue=[&](uint32_t offset,uint32_t length,std::byte value){std::vector<std::byte> source(length,value);auto key=reserve(offset,length);
   const auto reads=memory_blit_readback_bytes.load(),waits=memory_blit_wait_calls.load();
   auto job=submit_memory_blit(device,queue,cache,config(length),source,{});pending.finish(key,job);
   deferred_require(memory_blit_readback_bytes.load()==reads&&memory_blit_wait_calls.load()==waits,"Submission read back or waited");++result.checks;return job;};
  const auto faulting=[&](uint32_t offset,bool write,std::byte expected){const auto queued=bridge.queued.load();std::atomic<bool> done{};std::exception_ptr failure;
   std::thread cpu([&]{try{volatile auto* pointer=reinterpret_cast<volatile unsigned char*>(arena.guest+offset);
      if(write)*pointer=0x77;else deferred_require(*pointer==std::to_integer<unsigned>(expected),"CPU observed stale guest bytes");}catch(...){failure=std::current_exception();}done=true;});
   while(bridge.queued.load()==queued&&!done.load())std::this_thread::yield();
   broker.pump([&](uint32_t address,uint32_t length,bool){pending.materialize(address,length,commit);});cpu.join();if(failure)std::rethrow_exception(failure);++result.checks;};
  // Actual protected reads and read-modify-write faults must publish before retry.
  {auto job=enqueue(0,4096,std::byte{0x21});deferred_require(arena.sudo[0]==std::byte{0x95},"RAM changed before CPU access");
   deferred_require(!pending.reserve(base+8,16,std::span<const uint64_t>(revisions).first(1)),"Overlapping page admitted");
   faulting(0,false,std::byte{0x21});deferred_require(pending.empty(),"Read did not retire ownership");}
  {auto job=enqueue(4096,4096,std::byte{0x32});faulting(4096,true,std::byte{});
   deferred_require(arena.sudo[4096]==std::byte{0x77}&&arena.sudo[4097]==std::byte{0x32},"CPU write lost GPU neighbors");}
  // The second blit consumes GPU bytes, without publishing or uploading the first.
  {auto first=enqueue(0,4096,std::byte{0x43});auto resident=pending.exact(base,4096);deferred_require(resident==first,"Resident exact lookup failed");
   const auto reads=memory_blit_readback_bytes.load(),uploaded=memory_blit_upload_bytes.load(),waits=memory_blit_wait_calls.load();auto key=reserve(8192,4096);
   auto second=submit_memory_blit(device,queue,cache,config(4096),{},{},nullptr,nullptr,resident->result());pending.finish(key,second);
   deferred_require(memory_blit_readback_bytes.load()==reads&&memory_blit_wait_calls.load()==waits&&memory_blit_upload_bytes.load()==uploaded,"GPU chain crossed CPU boundary");
   faulting(8192,false,std::byte{0x43});deferred_require(pending.exact(base,4096)!=nullptr,"Reading successor retired independent predecessor");pending.materialize_all(commit);++result.checks;}
  // Revoked/remapped pages must not receive bytes from their old allocation.
  {auto job=enqueue(0,12288,std::byte{0x54});const auto reads=memory_blit_readback_bytes.load(),waits=memory_blit_wait_calls.load();
   pending.discard_unmapped(base+4096,4096);++revisions[1];DWORD old;VirtualProtectFromApp(arena.guest+4096,4096,PAGE_READWRITE,&old);std::memset(arena.sudo+4096,0x66,4096);
   deferred_require(!pending.exact(base,12288),"Holed owner reused as a dense source");
   deferred_require(memory_blit_readback_bytes.load()==reads&&memory_blit_wait_calls.load()==waits,"Unmap waited or read GPU bytes");
   faulting(0,false,std::byte{0x54});deferred_require(arena.sudo[8192]==std::byte{0x54}&&arena.sudo[4096]==std::byte{0x66},"Unmap overwrote remapped page or lost survivor");++result.checks;}
  // An identity failure retains ownership/protection and refuses stale publication.
  {auto job=enqueue(0,4096,std::byte{0x65});++revisions[0];bool refused=false;
   deferred_require(!pending.validate_exact(base,4096,[&](const auto& page){return revisions[(page.address-base)/4096]==page.revision;}),"Stale backing accepted as GPU source");++result.checks;

   try{pending.materialize(base,1,commit);}catch(const std::runtime_error&){refused=true;}
   deferred_require(refused&&!pending.empty()&&arena.sudo[0]==std::byte{0x54},"Stale backing published or ownership discarded");
   --revisions[0];pending.materialize_all(commit);deferred_require(arena.sudo[0]==std::byte{0x65},"Safe publication retry failed");++result.checks;}
  // No GPU wait under VM unmap; retired resources survive until their fence.
  {auto job=enqueue(0,4096,std::byte{0x76});const auto reads=memory_blit_readback_bytes.load(),waits=memory_blit_wait_calls.load();
   pending.discard_unmapped(base,4096);DWORD old;VirtualProtectFromApp(arena.guest,4096,PAGE_READWRITE,&old);
   deferred_require(pending.empty()&&memory_blit_readback_bytes.load()==reads&&memory_blit_wait_calls.load()==waits,"Full unmap materialized GPU output");job->wait();pending.collect();++result.checks;}
  // Explicit CPU leases hold renderer execution until release; overlapping writers
  // share the same arbiter rather than changing native page protection directly.
  {auto job=enqueue(0,4096,std::byte{0x18});std::atomic<bool> queued{},leased{};
   std::thread cpu([&]{const bool lease=broker.submit(base,1,true,true,[&]{queued=true;});deferred_require(lease,"CPU lease not granted");
    deferred_require(arena.guest[0]==std::byte{0x18},"CPU lease observed old data");arena.guest[1]=std::byte{0x29};leased=true;broker.release();});
   while(!queued)std::this_thread::yield();broker.pump([&](uint32_t address,uint32_t length,bool){pending.materialize(address,length,commit);});cpu.join();
   deferred_require(leased&&arena.sudo[1]==std::byte{0x29},"CPU lease completion lost");++result.checks;}

  // A fault outside an unaligned owner still publishes that owner's bytes,
  // without replacing the untouched bytes elsewhere on the same protected page.
  {auto job=enqueue(64,384,std::byte{0x2a});faulting(16,true,std::byte{});
   deferred_require(arena.sudo[16]==std::byte{0x77}&&arena.sudo[64]==std::byte{0x2a}&&arena.sudo[512]==std::byte{0x18},"Partial-page publication changed unrelated bytes");++result.checks;}
  // Two CPUs fault before publication. The broker must materialize only once.
  {auto job=enqueue(4096,4096,std::byte{0x2b});const auto queued=bridge.queued.load();const auto reads=memory_blit_readback_bytes.load();std::atomic<bool> correct=true;
   auto read=[&](uint32_t at){volatile auto* p=reinterpret_cast<volatile unsigned char*>(arena.guest+at);if(*p!=0x2b)correct=false;};
   std::thread first(read,4096),second(read,4097);while(bridge.queued.load()<queued+2)std::this_thread::yield();
   broker.pump([&](uint32_t address,uint32_t length,bool){pending.materialize(address,length,commit);});first.join();second.join();
   deferred_require(correct&&memory_blit_readback_bytes.load()-reads==4096,"Concurrent faults duplicated or lost publication");++result.checks;}
  pending.materialize_all(commit);pending.collect();deferred_require(pending.empty(),"Pending owners leaked");
  result.faults=bridge.faults.load();result.downloads=memory_blit_readback_bytes.load();broker.close();return result;
 }
}
