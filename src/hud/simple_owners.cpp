#include "skeet/hud/simple_owners.hpp"
#include "skeet/hud/window_settings.hpp"
#include "skeet/hud/notifications.hpp"
#include "skeet/hud/extra_indicators.hpp"
#include "skeet/text_metrics.hpp"
#include "skeet/engine/interface_call.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <cstdio>
#include "skeet/misc/reveal_ranks.hpp"
#include <array>
#include <cstddef>
#include <cstring>
#include <new>
#include <stdexcept>

namespace skeet::hud {
namespace {
#if defined(_M_IX86) || defined(__i386__)
#define SIMPLE_MEMBER __thiscall
#define SIMPLE_HUD __fastcall
#else
#define SIMPLE_MEMBER
#define SIMPLE_HUD
#endif
using OwnerEntry = void(SIMPLE_MEMBER*)(void*);
const SimpleHudOwnersContext* process_context = nullptr;
void SIMPLE_MEMBER destroy(void* storage) {
    destroy_simple_hud_owner(storage);
}
void SIMPLE_MEMBER unchanged(void*) {} //433CCE8E is exactly RET
void SIMPLE_MEMBER reset_ping(void* storage) {
    reset_ping_hud_history(storage);
}
void SIMPLE_MEMBER bind_crosshair(void* storage) {
    bind_crosshair_hud_variables(storage);
}
void SIMPLE_HUD draw_ping(void*, ui::RenderQueue*, void*, std::int32_t*);
void SIMPLE_HUD draw_crosshair_owner(void*, ui::RenderQueue*, void*, std::int32_t*);
const std::array<OwnerEntry, 9> ping_primary{
    destroy,   unchanged, unchanged,  unchanged, unchanged,
    unchanged, unchanged, reset_ping, unchanged}; //43472364
const std::array<HudFrameEntry, 1> ping_render{draw_ping}; //434727D0
const std::array<OwnerEntry, 9> crosshair_primary{destroy,   bind_crosshair, unchanged,
                                                  unchanged, unchanged,      unchanged,
                                                  unchanged, unchanged,      unchanged}; //43470660
const std::array<HudFrameEntry, 1> crosshair_render{draw_crosshair_owner}; //4346F878

// No member initializer may touch the HUD cell before its native registrar.
// These are the actual first-slot ABI cells, not portable binding wrappers.
struct NativeHudEndpoint {
    const HudFrameEntry* vtable;
};
struct PingOwner {
    const OwnerEntry* vtable;
    std::uint32_t retained_4;
    NativeHudEndpoint render;
};
struct CrosshairOwner {
    const OwnerEntry* vtable;
    std::uint32_t retained_4;
    NativeHudEndpoint render;
    const void* style_c;
    const void* weapon_mode_10;
};
static_assert(sizeof(void*) == 4, "The native simple HUD owners require Windows x86");
static_assert(sizeof(PingOwner) == ping_hud_native_owner_size && offsetof(PingOwner, render) == 8);
static_assert(sizeof(CrosshairOwner) == crosshair_hud_native_owner_size &&
              offsetof(CrosshairOwner, render) == 8 && offsetof(CrosshairOwner, style_c) == 0xc &&
              offsetof(CrosshairOwner, weapon_mode_10) == 0x10);
static_assert(sizeof(misc::PingSpikeNetworkHistory) == 0x1830);

template <class T> T field(const void* object, std::ptrdiff_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof value);
    return value;
}
std::uint32_t offset(std::uint32_t pointer, std::uint32_t key, std::uint32_t mask) {
    const auto& globals = process_context->offsets.globals;
    return *globals.pointers.at(pointer) ^ globals.keys.at(key) ^ mask;
}
void* allocate(std::size_t size) { //complete43387448, exact native size
    const auto memory = process_context->lifecycle.memory;
    auto* raw = memory.allocate(memory.process_heap, 8, size + 0x20);
    if (!raw)
        return nullptr;
    const auto address = reinterpret_cast<std::uintptr_t>(raw);
    const auto header = (address + 15) & ~std::uintptr_t(15);
    const auto displacement = std::uint32_t(header - address), total = std::uint32_t(size + 0x20);
    std::memcpy(reinterpret_cast<void*>(header + 8), &displacement, 4);
    std::memcpy(reinterpret_cast<void*>(header + 12), &total, 4);
    return reinterpret_cast<void*>(header + 16);
}

std::u16string utf16(const char* value) {
    if (!value) return {};
    wchar_t out[256]{};
    if (!MultiByteToWideChar(CP_UTF8,0,value,-1,out,256)) return {};
    return {reinterpret_cast<const char16_t*>(out)};
}
void draw_faded_background(ui::RenderQueue& q, int x, int y, int w, int h, std::uint32_t bg) {
    const int fade = std::min(30, std::max(0, w / 2));
    const int lh = 1;
    const auto with_alpha = [&](std::uint32_t a) { return (a << 24) | (bg & 0x00FFFFFFu); };
    q.rectangle({x + fade, y, w - fade * 2, h - lh, bg});
    q.horizontal_gradient({x, y, fade, h - lh, with_alpha(0), bg});
    q.horizontal_gradient({x + w - fade, y, fade, h - lh, bg, with_alpha(0)});
    const auto line = with_alpha(150);
    q.rectangle({x + fade, y - lh, w - fade * 2, lh, line});
    q.horizontal_gradient({x, y - lh, fade, lh, with_alpha(0), line});
    q.horizontal_gradient({x + w - fade, y - lh, fade, lh, line, with_alpha(0)});
    q.rectangle({x + fade, y + h - lh, w - fade * 2, lh, line});
    q.horizontal_gradient({x, y + h - lh, fade, lh, with_alpha(0), line});
    q.horizontal_gradient({x + w - fade, y + h - lh, fade, lh, line, with_alpha(0)});
}
float sine_in_out(float t, float from, float to, float duration) {
    if (duration <= 0)
        return to;
    const float progress = std::clamp(t / duration, 0.f, 1.f);
    return from + (to - from) * (1.f - std::cos(3.14159265f * progress)) * 0.5f;
}
void draw_extra_windows(ui::RenderQueue& q, const SimpleHudOwnersContext& c) {
    const auto size=q.screen();
    if (size.x<160 || size.y<80) return;
    void* engine=c.ping_channel.bindings.engine_client;
    const auto& w=window_settings;
    if (c.watermark.value && !c.suspended) {
        const unsigned options=w.watermark_options ? std::uint32_t(*w.watermark_options) : 0;
        const std::uint32_t accent=w.watermark_color ? *w.watermark_color : 0xff2bca9fu;
        constexpr std::uint32_t k_white=0xDCFFFFFFu, k_bg=0x5A050505u;
        constexpr std::uint32_t k_warning=0xFF3DD5FFu, k_danger=0xFF5050FFu;
        struct WmAnim { float value=1, from=1, target=1; std::chrono::steady_clock::time_point started{}; };
        struct WmState {
            unsigned fps_accum=0; int fps_value=0, fps_previous=0;
            float ping_value=0, ping_previous=0, var_value=0, var_previous=0;
            ULONGLONG fps_clock=0, ping_clock=0, var_clock=0;
            std::array<float,64> frames{}; int var_index=0;
            WmAnim var_anim, speed_anim;
            std::chrono::steady_clock::time_point last_frame{};
            bool last_frame_valid=false;
        };
        static WmState wm;
        const auto now_ms=GetTickCount64();
        if (!wm.fps_clock) wm.fps_clock=wm.ping_clock=wm.var_clock=now_ms;
        ++wm.fps_accum;
        const auto frame_now=std::chrono::steady_clock::now();
        if (wm.last_frame_valid) {
            const float ft=std::chrono::duration<float>(frame_now-wm.last_frame).count();
            if (ft>0 && ft<1) { wm.frames[wm.var_index]=ft; wm.var_index=(wm.var_index+1)%64; }
        }
        wm.last_frame=frame_now; wm.last_frame_valid=true;
        const auto status_color=[&](bool inverse,float value,float previous,float warn,float danger,float spike_warn,float spike_danger)->std::uint32_t{
            if (inverse) {
                if (value<=danger) return k_danger;
                if (value<=warn) return k_warning;
                if (previous>0) { const float drop=previous-value; if (drop>=spike_danger) return k_danger; if (drop>=spike_warn) return k_warning; }
            } else {
                if (value>=danger) return k_danger;
                if (value>=warn) return k_warning;
                if (previous>0) { const float spike=value-previous; if (spike>=spike_danger) return k_danger; if (spike>=spike_warn) return k_warning; }
            }
            return accent;
        };
        const auto animate=[&](WmAnim& state,bool visible){
            const float target=visible?1.f:0.f;
            if (state.target!=target) { state.from=state.value; state.target=target; state.started=frame_now; }
            state.value=sine_in_out(std::chrono::duration<float>(frame_now-state.started).count(),state.from,state.target,0.15f);
            return state.value;
        };
        void* channel=engine ? engine::invoke<void*>(engine,78) : nullptr;
        std::string server; bool connected=false, local_server=false;
        if (channel) {
            const char* address=engine::invoke<const char*>(channel,1);
            if (address && *address) {
                connected=true;
                if (!std::strcmp(address,"loopback")) { local_server=true; server="Local Server"; }
                else server=address;
            }
        }
        struct Seg { std::u16string text; std::uint32_t color=0; bool small=false; int pos_x=0; int clip=0; bool pad=false; int pad_width=0; };
        std::vector<Seg> segs; int groups=0; const bool logo=(options&1)!=0;
        const auto separator=[&](float progress=1.f){
            if (segs.empty()) return;
            Seg seg; seg.pad=true; seg.pad_width=int(((logo && groups==0)?20:15)*progress);
            segs.push_back(seg);
            ++groups;
        };
        const auto push=[&](const std::string& text,std::uint32_t color,bool small=false,int pos_x=0,int clip=0){
            Seg seg; seg.text=utf16(text.c_str()); seg.color=color; seg.small=small; seg.pos_x=pos_x; seg.clip=clip;
            segs.push_back(std::move(seg));
        };
        if (logo) { push("game",k_white); push("sense",accent); }
        if (options&2) {
            std::string name;
            if (engine) {
                std::array<std::byte,0x158> info{};
                const auto index=engine::invoke<int>(engine,12);
                if (engine::invoke<bool>(engine,8,index,info.data())) { char buf[129]{}; std::memcpy(buf,info.data()+0x10,128); name=buf; }
            }
            if (!name.empty()) { separator(); push(name,k_white); }
        }
        if (options&4) {
            if (now_ms>=wm.fps_clock+1000) { wm.fps_previous=wm.fps_value; wm.fps_value=int(wm.fps_accum); wm.fps_accum=0; wm.fps_clock=now_ms; }
            separator();
            push(std::to_string(wm.fps_value),status_color(true,float(wm.fps_value),float(wm.fps_previous),64,45,20,40));
            push("FPS",k_white,true,1);
        }
        if (options&8) {
            float current_var=0;
            {
                std::array<float,64> vals{}; int n=0; float acc=0;
                for (int i=0;i<64;++i) {
                    int idx=wm.var_index-1-i; if (idx<0) idx+=64;
                    const float v=wm.frames[idx]; if (!v) break;
                    vals[n++]=v; acc+=v; if (acc>=0.5f) break;
                }
                if (n>=2) {
                    float mean=0; for (int i=0;i<n;++i) mean+=vals[i]; mean/=float(n);
                    float var=0; for (int i=0;i<n;++i) { const float d=vals[i]-mean; var+=d*d; } var/=float(n);
                    const float dev_ms=std::sqrt(var)*1000.f;
                    if (dev_ms>=0.5f) current_var=std::floor(dev_ms+0.5f);
                }
            }
            if (now_ms>=wm.var_clock+1000) { wm.var_previous=wm.var_value; wm.var_value=current_var; wm.var_clock=now_ms; }
            const float progress=animate(wm.var_anim,wm.var_value>0);
            const auto value_text=std::to_string(int(wm.var_value+0.5f));
            const int value_w=ui::measure_text(q,utf16(value_text.c_str()),0).x;
            const int label_w=ui::measure_text(q,utf16("VAR"),0).x;
            const float width=float(value_w+1+label_w)*progress;
            if (width>1) {
                separator(progress);
                const int value_visible=std::min(value_w,int(width));
                const int label_visible=std::min(label_w,std::max(int(width)-value_w-1,0));
                push(value_text,status_color(false,wm.var_value,wm.var_previous,3,6,2,4),false,0,progress>=0.99f?0:value_visible+2);
                if (label_visible>0.5) push("VAR",k_white,true,1,progress>=0.99f?0:label_visible+2);
            }
        }
        if ((options&16) && connected && !local_server) {
            if (now_ms>=wm.ping_clock+1000) {
                wm.ping_previous=wm.ping_value;
                float lat=0;
                if (channel) { const float t=engine::invoke<float>(channel,9,0); if (std::isfinite(t)&&t>=0&&t<10) lat=std::floor(t*1000.f+0.5f); }
                wm.ping_value=lat; wm.ping_clock=now_ms;
            }
            separator();
            push(std::to_string(int(wm.ping_value+0.5f)),status_color(false,wm.ping_value,wm.ping_previous,70,120,25,50));
            push("PING",k_white,true,1);
        }
        if ((options&32) && connected) { separator(); push(server,k_white); }
        if ((options&64) && connected) {
            int speed=0; bool have_speed=false;
            if (engine && c.entity_list) {
                const auto local_index=engine::invoke<int>(engine,12);
                if (auto* lp=engine::invoke<void*>(c.entity_list,3,local_index)) {
                    const auto vel=field<std::array<float,3>>(lp,offset(0x4346A8E4u,0x434688CCu,0x36375C23u));
                    if (std::isfinite(vel[0])&&std::isfinite(vel[1])&&std::isfinite(vel[2])) {
                        float s=std::sqrt(vel[0]*vel[0]+vel[1]*vel[1]);
                        if (s<1.2f) s=0;
                        speed=int(s); have_speed=true;
                    }
                }
            }
            const auto value_text=std::to_string(speed);
            const float progress=animate(wm.speed_anim,have_speed&&value_text!="0");
            const int value_w=ui::measure_text(q,utf16(value_text.c_str()),0).x;
            const int label_w=ui::measure_text(q,utf16("SPEED"),0).x;
            const float width=float(value_w+1+label_w)*progress;
            if (width>1) {
                separator(progress);
                const int value_visible=std::min(value_w,int(width));
                const int label_visible=std::min(label_w,std::max(int(width)-value_w-1,0));
                push(value_text,k_white,false,0,progress>=0.99f?0:value_visible+2);
                if (label_visible>0.5) push("SPEED",k_white,true,1,progress>=0.99f?0:label_visible+2);
            }
        }
        if (options&256) {
            separator();
            SYSTEMTIME t{}; GetLocalTime(&t);
            char b[32]; const int h=t.wHour%12==0?12:t.wHour%12;
            std::snprintf(b,sizeof b,"%d:%02u:%02u %s",h,t.wMinute,t.wSecond,t.wHour>=12?"PM":"AM");
            push(b,k_white);
        } else if (options&512) {
            separator();
            SYSTEMTIME t{}; GetLocalTime(&t);
            char b[32]; std::snprintf(b,sizeof b,"%02u:%02u:%02u",t.wHour,t.wMinute,t.wSecond);
            push(b,k_white);
        }
        if (!segs.empty()) {
            const auto seg_width=[&](const Seg& s){
                if (s.pad) return s.pad_width;
                const int fw=ui::measure_text(q,s.text,0).x;
                return s.pos_x+(s.clip?std::min(s.clip,fw):fw);
            };
            int content=0; for (const auto& s: segs) content+=seg_width(s);
            const int width=content+40, height=20;
            const int x=size.x-10-width, y=10;
            const int text_h=ui::measure_text(q,utf16("0"),0).y;
            const int text_y=y+int(float(height-text_h)*0.4f);
            draw_faded_background(q,x,y,width,height,k_bg);
            int cx=x+20;
            for (const auto& s: segs) {
                if (s.pad) { cx+=s.pad_width; continue; }
                q.text(cx+s.pos_x,text_y+(s.small?2:0),s.color,0,s.clip,s.text);
                cx+=seg_width(s);
            }
        }
    }
    if (w.logs && *w.logs && !c.suspended) {
        const auto now=std::chrono::steady_clock::now();
        constexpr float lifetime=7.f, fade_time=0.15f, reveal_time=0.18f;
        int offset_y=0;
        for (std::size_t idx=notifications.size(); idx>0; --idx) {
            auto& entry=notifications[idx-1];
            const float age=std::chrono::duration<float>(now-entry.time).count();
            if (age>lifetime+fade_time) { notifications.erase(notifications.begin()+std::ptrdiff_t(idx-1)); continue; }
            std::vector<std::u16string> texts; texts.reserve(entry.parts.size());
            float text_width=0;
            for (const auto& part: entry.parts) { texts.push_back(utf16(part.text.c_str())); text_width+=float(ui::measure_text(q,texts.back(),0).x); }
            entry.last_width=text_width;
            const float reveal_age=std::chrono::duration<float>(now-entry.reveal_started).count();
            const float visible_width=reveal_age>=reveal_time?text_width:sine_in_out(reveal_age,entry.reveal_from,text_width,reveal_time);
            const float alpha_frac=age<=lifetime?1.f:sine_in_out(age-lifetime,1.f,0.f,fade_time);
            const auto alpha=std::uint32_t(std::floor(alpha_frac*255.f));
            const std::uint32_t tint_rgb=entry.kind==NotificationKind::miss?(w.miss_color?*w.miss_color&0x00FFFFFFu:0x005050FFu):entry.kind==NotificationKind::hit?(w.hit_color?*w.hit_color&0x00FFFFFFu:0x002BCA9Fu):(w.purchase_color?*w.purchase_color&0x00FFFFFFu:0x002BCA9Fu);
            const int width=int(std::ceil(text_width))+32;
            const int x=10, y=10+offset_y, height=20;
            const int text_h=ui::measure_text(q,utf16("0"),0).y;
            const int text_y=y+int(float(height-text_h)*0.4f);
            draw_faded_background(q,x,y,width,height,0x5A050505u);
            float cx=float(x+16), remaining=visible_width;
            for (std::size_t pi=0; pi<entry.parts.size() && remaining>0; ++pi) {
                const int pw=ui::measure_text(q,texts[pi],0).x;
                const std::uint32_t color=(alpha<<24)|(entry.parts[pi].colored?tint_rgb:0x00FFFFFFu);
                q.text(int(cx),text_y,color,0,int(remaining),texts[pi]);
                cx+=float(pw); remaining-=float(pw);
            }
            offset_y+=height+6;
        }
    }
}
void draw_extra_indicators(ui::RenderQueue& queue, void* local, std::int32_t& cursor,
                           const SimpleHudOwnersContext& context) {
    auto& sample=extra_indicator_state;
    if (field<std::uint8_t>(local, offset(0x43468e78,0x434684e4,0x9d920e35))) {
        sample.reset(); return;
    }
    auto* registry=window_settings.descriptors;
    if (!registry || !sample.valid) return;
    const auto config=[&](std::uint32_t hash, ConfigType type) -> ConfigDescriptor* {
        auto* link=find_config(*registry,hash);
        if (!link) return nullptr;
        auto* result=static_cast<ConfigDescriptor*>(link);
        return result->type==type ? result : nullptr;
    };
    const auto enabled=[&](std::uint32_t hash) {
        auto* d=config(hash,ConfigType::boolean);
        return d && static_cast<BooleanConfig*>(d)->value;
    };
    const auto integer=[&](std::uint32_t hash) {
        auto* d=config(hash,ConfigType::integer);
        return d ? static_cast<IntegerConfig*>(d)->value : 0;
    };
    const auto& input=context.ping_channel.feature.keys;
    const auto active=[&](std::uint32_t hash) {
        auto* d=config(hash,ConfigType::hotkey);
        if (!d) return false;
        const auto& b=static_cast<HotkeyConfig*>(d)->value.binding;
        if (b.mode!=HotkeyMode::always && b.mode!=HotkeyMode::toggle &&
            b.mode!=HotkeyMode::hold && b.mode!=HotkeyMode::inverse_hold) return false;
        if ((b.mode==HotkeyMode::hold || b.mode==HotkeyMode::inverse_hold) &&
            (b.packed>>2)/32>=input.words.size()) return false;
        return hotkey_active(b,input);
    };
    const auto high=0xff3cc896u;
    const auto low=0xff0000ffu;
    const auto mask=std::uint32_t(context.feature_indicators.value);
    if ((mask&1024u) && enabled(0x96C0EF29u) && integer(0x4D6D88C6u)!=0) {
        const auto fraction=std::clamp(sample.desync/57.f,0.f,1.f);
        esp::draw_indicator(context.scripts,queue,cursor,"FAKE",indicator_gradient(low,high,fraction),
                            context.indicator_layout,-1,(mask&4096u) ? fraction : -1.f);
    }
    if ((mask&2048u) && enabled(0xF9BBEC7Bu) && active(0x27D21BD4u)) {
        const auto limit=std::clamp(integer(0xF17FEF11u),1,15);
        const auto fraction=std::clamp(float(sample.choked[0])/float(limit),0.f,1.f);
        char text[80]{};
        std::snprintf(text,sizeof text,"FL %d - %d - %d - %d - %d",sample.choked[0],sample.choked[1],sample.choked[2],sample.choked[3],sample.choked[4]);
        esp::draw_indicator(context.scripts,queue,cursor,text,indicator_gradient(low,high,fraction),
                            context.indicator_layout,-1,-1.f);
    }
    if (mask&32768u) {
        const auto* interval_ptr=context.ping_channel.feature.interval_per_tick;
        const float interval=interval_ptr && std::isfinite(*interval_ptr) && *interval_ptr>0.001f && *interval_ptr<1.f ? *interval_ptr : 0.015625f;
        const auto origin=field<std::array<float,3>>(local,offset(0x43468d30u,0x43468ed4u,0x2a671b42u));
        const auto simtime=field<float>(local,offset(0x43469198u,0x4346A538u,0xD5FD2E2Cu));
        if (std::isfinite(simtime) && std::isfinite(origin[0]) && std::isfinite(origin[1]) && std::isfinite(origin[2])) {
            if (sample.lc_simtime_valid) {
                const float delta_ticks=(simtime-sample.lc_simtime)/interval;
                if (delta_ticks<0.f || (delta_ticks>0.f && delta_ticks<=64.f)) {
                    const float dx=origin[0]-sample.lc_origin[0], dy=origin[1]-sample.lc_origin[1], dz=origin[2]-sample.lc_origin[2];
                    sample.lc_teleport=dx*dx+dy*dy+dz*dz>64.f*64.f;
                }
            }
            sample.lc_origin=origin;
            sample.lc_simtime=simtime;
            sample.lc_simtime_valid=true;
        }
        const auto tickbase=field<std::int32_t>(local,offset(0x43468BC4u,0x434693D8u,0x3D10B94Cu));
        if (std::abs(tickbase-sample.lc_max_tickbase)>64) sample.lc_max_tickbase=0;
        if (tickbase>sample.lc_max_tickbase) sample.lc_max_tickbase=tickbase;
        else if (tickbase<sample.lc_max_tickbase)
            sample.lc_defensive=std::min(14,std::max(0,sample.lc_max_tickbase-tickbase-1))>0;
        const auto velocity=field<std::array<float,3>>(local,offset(0x4346A8E4u,0x434688CCu,0x36375C23u));
        const auto flags=field<std::uint32_t>(local,offset(0x43468C24u,0x434688D0u,0xE2FBE695u));
        float speed_sqr=0.f;
        if (std::isfinite(velocity[0]) && std::isfinite(velocity[1]) && std::isfinite(velocity[2]))
            speed_sqr=velocity[0]*velocity[0]+velocity[1]*velocity[1]+velocity[2]*velocity[2];
        const bool on_ground=(flags&1u)!=0;
        const bool breaking=sample.lc_teleport||sample.lc_defensive;
        const bool can_break=speed_sqr>280.f*280.f && (!on_ground || !enabled(0x8494FC0Du));
        if (breaking || can_break)
            esp::draw_indicator(context.scripts,queue,cursor,"LC",breaking ? 0xFF15C27Bu : 0xFF0000FFu,
                                context.indicator_layout,-1,-1.f);
    }
}
void SIMPLE_HUD draw_ping(void*, ui::RenderQueue* queue, void* local, std::int32_t* cursor) {
    const auto& context = *process_context;
    draw_extra_windows(*queue, context);
    draw_extra_indicators(*queue, local, *cursor, context);
    if ((std::uint32_t(context.feature_indicators.value) & 128u) && window_settings.descriptors &&
        !field<std::uint8_t>(local, offset(0x43468e78, 0x434684e4, 0x9d920e35))) {
        auto* enabled=find_config(*window_settings.descriptors,0x8494FC0Du);
        auto* key=find_config(*window_settings.descriptors,0xAE772257u);
        if (enabled && key && static_cast<ConfigDescriptor*>(enabled)->type==ConfigType::boolean &&
            static_cast<ConfigDescriptor*>(key)->type==ConfigType::hotkey && static_cast<BooleanConfig*>(enabled)->value) {
            const auto& binding=static_cast<HotkeyConfig*>(key)->value.binding;
            if ((binding.mode==HotkeyMode::always || binding.mode==HotkeyMode::toggle ||
                ((binding.mode==HotkeyMode::hold || binding.mode==HotkeyMode::inverse_hold) &&
                 (binding.packed>>2)/32<context.ping_channel.feature.keys.words.size())) &&
                hotkey_active(binding,context.ping_channel.feature.keys))
                esp::draw_indicator(context.scripts,*queue,*cursor,"FAKE PEEK",0xC8FFFFFFu,context.indicator_layout,-1,-1.0f);
        }
    }

    if (!(std::uint32_t(context.feature_indicators.value) & 4u))
        return;
    if (field<std::uint8_t>(local, offset(0x43468e78, 0x434684e4, 0x9d920e35)))
        return;
    if (!context.ping_channel.feature.active())
        return;
    draw_ping_latency_indicator(*queue, context.scripts, context.ping_channel.feature, *cursor,
                                context.indicator_layout);
}
void SIMPLE_HUD draw_crosshair_owner(void* callback, ui::RenderQueue* queue, void* local,
                                     std::int32_t*) {
    const auto& context = *process_context;
    const auto* owner = reinterpret_cast<const CrosshairOwner*>(
        static_cast<const std::byte*>(callback) - offsetof(CrosshairOwner, render));
    const NativeCrosshairBindings bindings{context.entity_list, owner->style_c,
                                           owner->weapon_mode_10, context.offsets};
    draw_live_crosshair(*queue, context.overlays, bindings, local, context.suspended);
}
#undef SIMPLE_MEMBER
#undef SIMPLE_HUD
} //namespace

void bind_simple_hud_owners_context(const SimpleHudOwnersContext& context) {
    if (process_context && process_context != &context)
        throw std::logic_error("Simple HUD callbacks require one stable process context");
    process_context = &context;
}
void initialize_ping_hud_owner() { //whole4347DD87, including its failed-allocation RET
    if (auto* storage = allocate(ping_hud_native_owner_size))
        construct_ping_hud_owner(storage);
}
void initialize_crosshair_hud_owner() { //whole43486BF7, including its failed-allocation RET
    if (auto* storage = allocate(crosshair_hud_native_owner_size))
        construct_crosshair_hud_owner(storage);
}
void construct_ping_hud_owner(void* storage) { //4347DD96..4347DDBA
    auto* owner = ::new (storage) PingOwner;
    owner->vtable = nullptr;
    process_context->lifecycle.append(owner);
    owner->render.vtable = nullptr;
    register_hud_frame(process_context->hud, reinterpret_cast<HudFrameCallback*>(&owner->render));
    owner->render.vtable = ping_render.data();
    owner->vtable = ping_primary.data();
}
void construct_crosshair_hud_owner(void* storage) { //43486C06..43486C2A
    auto* owner = ::new (storage) CrosshairOwner;
    owner->vtable = nullptr;
    process_context->lifecycle.append(owner);
    register_hud_frame(process_context->hud, reinterpret_cast<HudFrameCallback*>(&owner->render));
    owner->style_c = nullptr;
    owner->vtable = crosshair_primary.data();
    owner->render.vtable = crosshair_render.data();
}
void destroy_simple_hud_owner(void* storage) {
    if (!storage)
        return;
    const auto memory = process_context->lifecycle.memory;
    const auto displacement = field<std::uint32_t>(storage, -8);
    memory.free(memory.process_heap, 0, static_cast<std::byte*>(storage) - 16 - displacement);
}
void reset_ping_hud_history(void*) {
    std::memset(&process_context->ping_channel.bindings.history, 0, 0x1830);
}
void bind_crosshair_hud_variables(void* storage) {
    auto& owner = *static_cast<CrosshairOwner*>(storage);
    owner.style_c = misc::find_reveal_ranks_command(process_context->cvar, 0xe95e1c63u);
    owner.weapon_mode_10 = misc::find_reveal_ranks_command(process_context->cvar, 0xb468ad35u);
}
} //namespace skeet::hud
