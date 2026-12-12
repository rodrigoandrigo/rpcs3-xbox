#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <sstream>
#include <string>
namespace d3d12::runtime
{
inline std::uint64_t now_ms(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
enum class stage : unsigned { fxc, pipeline, draw, submit, readback, count };
inline constexpr const char* names[]{"shader_compile","pipeline_create","draw","submit","readback"};
struct counter {std::atomic<std::uint64_t> started{},completed{},active{},oldest{},maximum_ms{};};
inline std::array<counter,5> operations;
inline std::atomic<bool> initialized{};
inline std::atomic<int> pso_cache_support{-1};
inline std::atomic<std::uint64_t> presented{},last_presented{};
inline std::atomic<std::uint64_t> produced{},received{},shown{},rejected{},last_produced{},last_received{},last_shown{},shader_hits{},shader_misses{},pso_hits{},pso_misses{};
inline std::atomic<unsigned> guest_width{},guest_height{},output_width{},output_height{},received_width{},received_height{},last_error{};
class operation
{
 counter& c;std::uint64_t start=now_ms();
public:
 explicit operation(stage s):c(operations[unsigned(s)]) {++c.started;if(c.active.fetch_add(1)==0)c.oldest=start;}
 ~operation(){const auto elapsed=now_ms()-start;auto old=c.maximum_ms.load();while(old<elapsed&&!c.maximum_ms.compare_exchange_weak(old,elapsed)){};++c.completed;--c.active;}
 operation(const operation&)=delete;
};
inline void begin_session(){initialized=true;produced=0;received=0;shown=0;presented=0;rejected=0;last_error=0;guest_width=0;output_width=0;}
inline void published(unsigned gw,unsigned gh,unsigned ow,unsigned oh){guest_width=gw;guest_height=gh;output_width=ow;output_height=oh;++produced;last_produced=now_ms();}
inline void delivered(unsigned w,unsigned h){received_width=w;received_height=h;++received;last_received=now_ms();}
inline const char* diagnosis()
{
 if(last_error)return "graphics_error";
 if(operations[0].active)return "compiling_shaders";
 if(operations[1].active)return "creating_pipeline";
 if(rejected)return "host_rejected_frame_dimensions";
 if(operations[4].active&&now_ms()-operations[4].oldest>5000)return "gpu_readback_stalled";
 if(operations[2].active&&now_ms()-operations[2].oldest>5000)return "draw_stalled";
 if(!produced)return operations[2].active?"processing_draw_before_first_flip":"waiting_for_first_guest_flip";
 if(!received)return "waiting_for_gpu_readback";
 if(!shown)return "waiting_for_host_upload";
 if(!presented)return "waiting_for_host_presentation";
 if(now_ms()-last_produced>10000)return "waiting_for_next_guest_flip";
 return "presenting";
}
inline std::string json()
{
 std::ostringstream o;o<<"{\"pso_cache_support\":"<<pso_cache_support<<",\"diagnosis\":\""<<diagnosis()<<"\",\"produced\":"<<produced<<",\"received\":"<<received<<",\"shown\":"<<shown<<",\"presented\":"<<presented<<",\"rejected\":"<<rejected<<",\"guest_width\":"<<guest_width<<",\"guest_height\":"<<guest_height<<",\"output_width\":"<<output_width<<",\"output_height\":"<<output_height<<",\"received_width\":"<<received_width<<",\"received_height\":"<<received_height<<",\"last_hresult\":"<<last_error<<",\"shader_hits\":"<<shader_hits<<",\"shader_misses\":"<<shader_misses<<",\"pso_hits\":"<<pso_hits<<",\"pso_misses\":"<<pso_misses<<",\"operations\":{";
 for(unsigned i=0;i<5;++i){auto& c=operations[i];if(i)o<<',';o<<'"'<<names[i]<<"\":{\"started\":"<<c.started<<",\"completed\":"<<c.completed<<",\"active\":"<<c.active<<",\"active_ms\":"<<(c.active?now_ms()-c.oldest:0)<<",\"maximum_ms\":"<<c.maximum_ms<<'}';}o<<"}}";return o.str();
}
}
