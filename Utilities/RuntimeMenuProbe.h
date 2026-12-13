#pragma once
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>

// Optional observations at real consumer sites, never a replacement for them.
// Only standalone scripted sessions create this marker in their private root.
namespace menu_probe
{
inline bool enabled()
{
    static const bool active=[] {const char* p=std::getenv("RPCS3_XBOX_TEST_ROOT");return p&&std::ifstream(std::string(p)+"/menu-effects").good();}();
    return active;
}
inline void emit(const char* topic,const std::string& json)
{
    if(!enabled())return;
    static std::mutex mutex;
    static std::unordered_map<std::string,std::pair<std::string,long long>> previous;
    std::lock_guard lock(mutex);
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto& last=previous[topic];if(now-last.second<100||(last.first==json&&now-last.second<500))return;last={json,now};
    static std::ofstream out(std::string(std::getenv("RPCS3_XBOX_TEST_ROOT"))+"/menu-consumers.tsv");
    out<<now<<'\t'<<topic<<'\t'<<json<<'\n';out.flush();
}
}
