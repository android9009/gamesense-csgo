#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
namespace skeet::hud {
// Snapshots are captured once per accepted local command, not once per render
// frame. The pose formula matches the supplied Lua; the FL history is sampled
// once per completed choke cycle (see record()).
struct ExtraIndicatorState {
    std::array<int,5> choked{};
    int pending_choke = 0;
    std::int32_t last_command = -1;
    float desync = 0;
    bool valid = false;
    std::array<float,3> lc_origin{};
    float lc_simtime = 0;
    bool lc_simtime_valid = false;
    bool lc_teleport = false;
    std::int32_t lc_max_tickbase = 0;
    bool lc_defensive = false;
    void reset() noexcept { *this = {}; last_command=-1; }
    void record(std::int32_t command, int choke, std::uint32_t buttons, float pose) noexcept {
        if (command == last_command) return;
        last_command = command;
        const int value=std::clamp(choke,0,64);
        // The FL text does not chase the rising choke counter every tick.
        // Hold the peak of the current cycle and commit it to the history
        // only when the counter drops, i.e. the packet was actually sent:
        // every ~limit ticks with fake lag, and ~0 with double tap.
        if (value<pending_choke) {
            for (std::size_t i=choked.size()-1;i>0;--i) choked[i]=choked[i-1];
            choked[0]=pending_choke;
            pending_choke=value;
        } else if (value>pending_choke) pending_choke=value;
        valid=true;
        if (choke==0) {
            if (buttons & (1u<<5)) desync=0.f; // IN_USE
            else if (std::isfinite(pose)) desync=std::min(57.f,std::fabs(pose*120.f-60.f));
            else desync=0.f;
        }
    }
};
inline ExtraIndicatorState extra_indicator_state;
inline std::uint32_t indicator_gradient(std::uint32_t low, std::uint32_t high, float fraction) noexcept {
    if (!std::isfinite(fraction)) fraction=0;
    fraction=std::clamp(fraction,0.f,1.f);
    std::uint32_t result=0;
    for (int shift=0;shift<32;shift+=8) {
        const float a=float((low>>shift)&255), b=float((high>>shift)&255);
        result |= std::uint32_t(a+(b-a)*fraction+0.5f)<<shift;
    }
    return result;
}
}
