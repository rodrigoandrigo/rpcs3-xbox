#pragma once
#include <cstdint>
namespace uwp_present_policy
{
// vsync_mode: off=0, adaptive=1, full=2. Xbox's composition surface is 60 Hz.
inline unsigned sync_interval(unsigned mode,std::uint64_t frame_microseconds)
{
    return mode==2||(mode==1&&frame_microseconds<=18500)?1u:0u;
}
}
