#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "frame_governor.h"
#include "frame_governor_core.h"
#include "sim_cache.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "async_log.h"

#include <atomic>
#include <cstdio>

namespace eu4_frame {

namespace {

using FnAppUpdate       = void(__fastcall*)(void* app, uint8_t unfocused);
using FnYieldRender     = void(__fastcall*)(void* game_state, uint8_t force_flag, void* arg3, int32_t arg4);
using FnInGameRend      = void(__fastcall*)(void* idler);
using FnInGameIdle      = uint64_t(__fastcall*)(void* idler, uint8_t bUpdateSession);
using FnAlertMgrUpdate  = void(__fastcall*)(void* alert_mgr);
using FnTopBarUpdate    = void(__fastcall*)(void* top_bar);
using FnHREStripUpdate  = void(__fastcall*)(void* idler);
using FnUpdateSession   = uint8_t(__fastcall*)(void* app);
using FnGameStateUpdate = void(__fastcall*)(void* game_state, float dt);

FrameGovernorConfig     g_cfg{};
uintptr_t               g_eu4_base = 0;
ckit::frame::GovernorCore g_gov;

bool g_app_hooked      = false;
bool g_yield_hooked    = false;
bool g_render_hooked   = false;
bool g_idle_hooked     = false;
bool g_alert_hooked    = false;
bool g_topbar_hooked   = false;
bool g_hrestrip_hooked = false;
bool g_session_hooked  = false;

FnAppUpdate      g_orig_app_update      = nullptr;
FnYieldRender    g_orig_yield           = nullptr;
FnInGameRend     g_orig_render          = nullptr;
FnInGameIdle     g_orig_idle            = nullptr;
FnAlertMgrUpdate g_orig_alert_update    = nullptr;
FnTopBarUpdate   g_orig_topbar_update   = nullptr;
FnHREStripUpdate g_orig_hrestrip_update = nullptr;
FnUpdateSession  g_orig_update_session  = nullptr;

std::atomic<uint64_t> g_yield_calls{0};
std::atomic<uint64_t> g_yield_skipped{0};
std::atomic<uint64_t> g_render_calls{0};
std::atomic<uint64_t> g_render_bg_skipped{0};
std::atomic<uint64_t> g_bg_unthrottled_frames{0};

std::atomic<uint64_t> g_fg_render_skipped{0};
std::atomic<uint64_t> g_fg_alert_skipped{0};
std::atomic<uint64_t> g_fg_topbar_skipped{0};
std::atomic<uint64_t> g_fg_hrestrip_skipped{0};
std::atomic<uint64_t> g_fg_outliner_skipped{0};
std::atomic<uint64_t> g_multi_tick_batched{0};
std::atomic<uint64_t> g_last_render_done_us{0};

thread_local void*   tl_active_idler   = nullptr;
thread_local int32_t tl_fg_skip_cached = -1;
thread_local bool    tl_in_yield       = false;
thread_local bool    tl_in_multi_tick  = false;

struct ScopedIdleContext {
    void*   prev_idler;
    int32_t prev_skip;
    explicit ScopedIdleContext(void* idler)
        : prev_idler(tl_active_idler), prev_skip(tl_fg_skip_cached) {
        tl_active_idler   = idler;
        tl_fg_skip_cached = -1;
    }
    ~ScopedIdleContext() {
        tl_active_idler   = prev_idler;
        tl_fg_skip_cached = -1;
    }
    ScopedIdleContext(const ScopedIdleContext&) = delete;
    ScopedIdleContext& operator=(const ScopedIdleContext&) = delete;
};

inline bool CheckIronmanAndDeviceReadySafe(void* idler) {
    if (!idler) return false;
    const uintptr_t idler_u = reinterpret_cast<uintptr_t>(idler);

    uintptr_t gfx_u = 0;
    uint8_t dev_ready = 0;
    if (!eu4::SafeReadPod(idler_u + eu4::OFF_Idler_GfxContext, gfx_u) || !gfx_u ||
        !eu4::SafeReadPod(gfx_u + eu4::OFF_Gfx_DeviceReady, dev_ready) || dev_ready == 0) {
        return false;
    }

    uint8_t pending_auto = 0;
    uint8_t pending_sync = 0;
    if (!eu4::SafeReadPod(idler_u + eu4::OFF_Idler_PendingAutoSave, pending_auto) ||
        !eu4::SafeReadPod(idler_u + eu4::OFF_Idler_PendingSaveSync, pending_sync) ||
        pending_auto != 0 || pending_sync != 0) {
        return false;
    }
    return true;
}

inline bool CheckForegroundVisualSafetyInvariants(void* idler) {
    if (!g_cfg.fg_speed5_decouple || !idler || !g_eu4_base) return false;
    if (g_gov.IsBackground()) return false;

    uintptr_t gs = 0;
    if (!eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_GameState, gs) || !gs) return false;

    int32_t speed = 0;
    uint8_t paused = 1;
    uint8_t started = 0;
    if (!eu4::SafeReadPod(gs + eu4::OFF_GameState_Speed, speed) || speed != 4) return false;
    if (!eu4::SafeReadPod(gs + 0x1ED1u, paused) || paused != 0) return false;
    if (!eu4::SafeReadPod(gs + 0x7484u, started) || started == 0) return false;

    if (!CheckIronmanAndDeviceReadySafe(idler)) return false;

    const uintptr_t idler_u = reinterpret_cast<uintptr_t>(idler);

    uintptr_t popup_u = 0;
    if (eu4::SafeReadPod(idler_u + eu4::OFF_Idler_PopupMgr, popup_u) && popup_u) {
        uint8_t has_modal = 0;
        uintptr_t p_beg = 0, p_end = 0;
        if (!eu4::SafeReadPod(popup_u + 0x48u, has_modal) || has_modal != 0 ||
            !eu4::SafeReadPod(popup_u, p_beg) || !eu4::SafeReadPod(popup_u + 8u, p_end) || p_beg != p_end) {
            return false;
        }
    }

    uintptr_t lobby_u = 0;
    if (eu4::SafeReadPod(idler_u + eu4::OFF_Idler_LobbyChat, lobby_u) && lobby_u) {
        uint8_t chat_open = 0;
        if (!eu4::SafeReadPod(lobby_u + 0xBDu, chat_open) || chat_open != 0) return false;
    }

    uintptr_t console_u = 0;
    if (eu4::SafeReadPod(idler_u + eu4::OFF_Idler_MenuConsole, console_u) && console_u) {
        uint8_t cons_open = 0;
        if (!eu4::SafeReadPod(console_u + 0xF5u, cons_open) || cons_open != 0) return false;
    }

    if (g_gov.HasPendingUserInputMessage()) return false;

    return true;
}

bool ShouldSkipForegroundVisuals(void* idler, double now_ms) {
    if (!CheckForegroundVisualSafetyInvariants(idler)) {
        return false;
    }
    const uint64_t now_us = (now_ms > 0.0) ? static_cast<uint64_t>(now_ms * 1000.0) : 0ULL;
    if (g_gov.GetInputIdleMs() < 60u) {
        g_gov.notify_camera_input(now_us);
    }
    if (g_gov.is_camera_interactive(now_us)) {
        (void)g_gov.recommended_present_interval_ms(
            now_us, static_cast<uint32_t>(g_cfg.fg_speed5_render_ms), 16u);
        return false;
    }
    if (!g_gov.ShouldSkipForegroundVisuals(now_ms)) {
        return false;
    }
    const uint32_t idle_ms = static_cast<uint32_t>(g_cfg.fg_speed5_render_ms);
    const uint32_t max_ms  = idle_ms;
    const uint32_t target_ms = g_gov.ComputeAdaptiveIntervalMs(
        now_us, idle_ms, max_ms, 16u);
    const uint64_t last_us = g_last_render_done_us.load(std::memory_order_relaxed);
    if (last_us > 0ULL && now_us >= last_us) {
        return (now_us - last_us) < (static_cast<uint64_t>(target_ms) * 1000ULL);
    }
    return true;
}

bool EvalFgSkipCached() {
    if (tl_in_yield || !g_cfg.fg_speed5_decouple || !tl_active_idler) {
        return false;
    }
    if (tl_fg_skip_cached == 0) {
        return false;
    }
    if (tl_fg_skip_cached == 1) {
        if (!CheckForegroundVisualSafetyInvariants(tl_active_idler)) {
            tl_fg_skip_cached = 0;
            return false;
        }
        return true;
    }
    const bool skip = ShouldSkipForegroundVisuals(tl_active_idler, g_gov.NowMs());
    tl_fg_skip_cached = skip ? 1 : 0;
    return skip;
}

// SEH-guarded verification that no newly fired player event is waiting to be shown by CInGameIdler::Idle.
bool HasNoUnshownPlayerEvents(uintptr_t gs, void* idler) {
    if (!gs || !idler || !g_eu4_base) return false;

    uint8_t obs_flag1 = 0;
    uint8_t obs_flag2 = 0;
    if (!eu4::SafeReadPod(gs + 0x1E66u, obs_flag1) || !eu4::SafeReadPod(gs + 0x1E6Fu, obs_flag2)) {
        return false;
    }
    uint64_t tag = 0;
    const uintptr_t tag_addr = (obs_flag1 == 7u && obs_flag2 != 0u) ? (gs + 0x1E68u) : (gs + 0x1E60u);
    if (!eu4::SafeReadPod(tag_addr, tag)) return false;

    uintptr_t beg = 0;
    uintptr_t end = 0;
    const uintptr_t ib = reinterpret_cast<uintptr_t>(idler);
    if (!eu4::SafeReadPod(ib + eu4::OFF_Idler_ShownEventsBeg, beg) ||
        !eu4::SafeReadPod(ib + eu4::OFF_Idler_ShownEventsBeg + 8u, end)) {
        return false;
    }
    if (end < beg || ((end - beg) & 7u) != 0u) return false;
    const size_t shown_cnt = static_cast<size_t>((end - beg) >> 3);

    const int16_t cid = static_cast<int16_t>(tag >> 32);
    uintptr_t cm = 0;
    uintptr_t c_arr = 0;
    int32_t c_cnt = 0;
    if (!eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_CountryMgr, cm) || !cm) return false;
    if (!eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array, c_arr) || !c_arr) return false;
    if (!eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array + 0x0Cu, c_cnt)) return false;

    if (cid < 0 || cid >= c_cnt) {
        return shown_cnt == 0u;
    }

    uintptr_t player_ctry = 0;
    if (!eu4::SafeReadPod(c_arr + static_cast<size_t>(cid) * 8u, player_ctry) || !player_ctry) {
        return false;
    }

    uintptr_t node = 0;
    if (!eu4::SafeReadPod(player_ctry + 0x18D8u, node)) return false;
    if (!node) {
        return shown_cnt == 0u;
    }

    size_t pending_cnt = 0u;
    while (node) {
        if (pending_cnt >= 256u) return false;
        uintptr_t ev_ptr = 0;
        if (!eu4::SafeReadPod(node, ev_ptr)) return false;
        bool found = false;
        for (size_t i = 0; i < shown_cnt; ++i) {
            uintptr_t shown_ptr = 0;
            if (!eu4::SafeReadPod(beg + i * 8u, shown_ptr)) return false;
            if (shown_ptr == ev_ptr) {
                found = true;
                break;
            }
        }
        if (!found) return false;
        ++pending_cnt;
        uintptr_t next_node = 0;
        if (!eu4::SafeReadPod(node + 0x10u, next_node)) return false;
        node = next_node;
    }
    return pending_cnt == shown_cnt;
}

bool IsStrictSinglePlayerSession(const uint8_t* session, uintptr_t gs) {
    if (!session || !gs) return false;
    const uintptr_t s = reinterpret_cast<uintptr_t>(session);
    int32_t s48 = 0, s4c = 0;
    uint8_t s55 = 0, s7d4 = 0, s841 = 0;
    if (!eu4::SafeReadPod(s + 0x48u, s48) || s48 != 6) return false;
    if (!eu4::SafeReadPod(s + 0x4Cu, s4c) || s4c != 2) return false;
    if (!eu4::SafeReadPod(s + 0x55u, s55) || s55 != 1u) return false;
    if (!eu4::SafeReadPod(s + 0x7D4u, s7d4) || s7d4 != 0u) return false;
    if (!eu4::SafeReadPod(s + 0x841u, s841) || s841 != 0u) return false;

    int32_t human_cnt = 0, speed = 0;
    uint8_t blocked = 0, paused = 0;
    if (!eu4::SafeReadPod(gs + 0xA60u, human_cnt) || human_cnt > 1) return false;
    if (!eu4::SafeReadPod(gs + 0x1E10u, blocked) || blocked != 0u) return false;
    if (!eu4::SafeReadPod(gs + 0x1ED1u, paused) || paused != 0u) return false;
    if (!eu4::SafeReadPod(gs + eu4::OFF_GameState_Speed, speed) || speed != 4) return false;
    return true;
}

void __fastcall Hook_AppUpdateOneFrame(void* app, uint8_t unfocused) {
    if (!app) {
        g_orig_app_update(app, unfocused);
        return;
    }

    if (g_eu4_base && eu4::RVA_g_GameState) {
        uintptr_t cur_gs = 0;
        if (eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_GameState, cur_gs) && cur_gs != 0) {
            eu4_simcache::PollWorldInstanceChange(cur_gs);
            eu4_simcache::FlushDeferredTradeRouteClearAllIfPaused(cur_gs);
        }
    }

    auto* app_bytes = reinterpret_cast<uint8_t*>(app);
    const auto ws = g_gov.UpdateWindowState(app_bytes[eu4::OFF_App_Minimized] != 0);
    if (!ws.minimized && !ws.unfocused && (g_gov.HasPendingUserInputMessage() || g_gov.GetInputIdleMs() < 60u)) {
        const double now_ms = g_gov.NowMs();
        if (now_ms > 0.0) {
            g_gov.notify_camera_input(static_cast<uint64_t>(now_ms * 1000.0));
        }
    }

    uint8_t saved_bg = app_bytes[eu4::OFF_App_RunInBackground];
    bool forced_bg = false;

    if (g_cfg.unthrottle_background && saved_bg == 0 && (ws.minimized || ws.unfocused)) {
        if (g_gov.IsSimRecentlyActive(g_gov.NowMs())) {
            app_bytes[eu4::OFF_App_RunInBackground] = 1;
            forced_bg = true;
            g_bg_unthrottled_frames.fetch_add(1u, std::memory_order_relaxed);
        }
    }

    g_orig_app_update(app, unfocused);

    if (forced_bg && app_bytes[eu4::OFF_App_RunInBackground] == 1) {
        app_bytes[eu4::OFF_App_RunInBackground] = saved_bg;
    }
}

void __fastcall Hook_YieldToRender(void* game_state, uint8_t force_flag, void* arg3, int32_t arg4) {
    g_yield_calls.fetch_add(1u, std::memory_order_relaxed);
    const double now = g_gov.NowMs();
    g_gov.NotifySimActiveAt(now);

    if (tl_in_yield) {
        g_orig_yield(game_state, force_flag, arg3, arg4);
        return;
    }

    if (g_gov.ShouldSkipBackgroundYield(now, force_flag != 0)) {
        g_yield_skipped.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    if ((g_cfg.speed5_governor || g_cfg.fg_speed5_decouple) && game_state) {
        auto* gs = reinterpret_cast<uint8_t*>(game_state);
        const void* has_render = *reinterpret_cast<void* const*>(gs + eu4::OFF_GameState_HasRender);
        const int32_t speed = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Speed);

        if (speed == 4 && has_render != nullptr) {
            bool nudge_clock = false;
            if (g_gov.ShouldSkipSpeed5Yield(now, force_flag != 0, nudge_clock)) {
                g_yield_skipped.fetch_add(1u, std::memory_order_relaxed);
                return;
            }
            if (nudge_clock) {
                auto* p_last = reinterpret_cast<double*>(gs + eu4::OFF_GameState_LastRender);
                if (*p_last > 1.0) {
                    *p_last -= 1.0;
                }
            }
        }
    }

    eu4::ScopedBoolGuard yield_guard(tl_in_yield);
    g_orig_yield(game_state, force_flag, arg3, arg4);
}

uint64_t __fastcall Hook_InGameIdle(void* idler, uint8_t bUpdateSession) {
    ScopedIdleContext ctx(idler);
    return g_orig_idle(idler, bUpdateSession);
}

template <auto& OrigFn, auto& SkipStat>
void __fastcall Hook_ThrottledUiUpdate(void* obj) {
    if (EvalFgSkipCached()) {
        SkipStat.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    OrigFn(obj);
}

void __fastcall Hook_InGameRender(void* idler) {
    g_render_calls.fetch_add(1u, std::memory_order_relaxed);

    if (g_cfg.unthrottle_background && g_gov.IsMinimized() && !tl_in_yield) {
        if (g_gov.IsSimRecentlyActive(g_gov.NowMs()) && CheckIronmanAndDeviceReadySafe(idler)) {
            g_render_bg_skipped.fetch_add(1u, std::memory_order_relaxed);
            return;
        }
    }

    if (!tl_in_yield && EvalFgSkipCached()) {
        g_fg_render_skipped.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    const uint64_t r_t0_us = g_gov.NowUs();
    g_orig_render(idler);
    const uint64_t r_t1_us = g_gov.NowUs();
    const uint64_t render_us = (r_t1_us > r_t0_us) ? (r_t1_us - r_t0_us) : 1ULL;
    g_gov.RecordFrameRenderUs(r_t1_us, render_us);
    g_last_render_done_us.store(r_t1_us, std::memory_order_relaxed);
    g_gov.NotifyRenderCompleted();
    if (tl_active_idler != nullptr) {
        tl_fg_skip_cached = 0;
    }
}

uint8_t __fastcall Hook_UpdateSession(void* app) {
    uint8_t ret = g_orig_update_session(app);

    if (tl_in_multi_tick || !app || !g_eu4_base || !g_cfg.speed5_multi_tick || !g_cfg.fg_speed5_decouple) {
        return ret;
    }

    const uintptr_t app_u = reinterpret_cast<uintptr_t>(app);
    uintptr_t session_u = 0;
    uintptr_t idler_u = 0;
    if (!eu4::SafeReadPod(app_u + 0x370u, session_u) || !eu4::SafeReadPod(app_u + 0x40u, idler_u)) {
        return ret;
    }
    auto* session = reinterpret_cast<const uint8_t*>(session_u);
    auto* idler = reinterpret_cast<void*>(idler_u);
    if (!session || !idler || (g_idle_hooked && idler != tl_active_idler)) {
        return ret;
    }

    uintptr_t gs = 0;
    if (!eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_GameState, gs) || !gs) {
        return ret;
    }
    if (!IsStrictSinglePlayerSession(session, gs)) {
        return ret;
    }

    const auto fn_gs_update = reinterpret_cast<FnGameStateUpdate>(g_eu4_base + eu4::RVA_Fn_GameStateUpdate);
    const double batch_t0 = g_gov.NowMs();
    const int32_t max_extra = g_cfg.speed5_max_batch;

    eu4::ScopedBoolGuard multi_guard(tl_in_multi_tick);
    for (int32_t extra = 0; extra < max_extra; ++extra) {
        const double now = g_gov.NowMs();
        if ((now - batch_t0) >= 40.0) break;
        if (g_gov.HasPendingUserInputMessage()) break;

        if (!eu4::SafeReadPod(app_u + 0x370u, session_u) || !eu4::SafeReadPod(app_u + 0x40u, idler_u)) break;
        session = reinterpret_cast<const uint8_t*>(session_u);
        idler = reinterpret_cast<void*>(idler_u);
        if (!session || !idler || (g_idle_hooked && idler != tl_active_idler)) break;

        if (!eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_GameState, gs) || !gs) break;
        if (!IsStrictSinglePlayerSession(session, gs)) break;
        if (!ShouldSkipForegroundVisuals(idler, now)) break;

        int32_t raw_date = 0;
        if (!eu4::SafeReadPod(gs + eu4::OFF_GameState_Date, raw_date)) break;
        const eu4::DecodedDate cur_d  = eu4::DecodeEu4Date(raw_date);
        const eu4::DecodedDate next_d = eu4::DecodeEu4Date(raw_date + 24);
        if (cur_d.day == 1 || next_d.day == 1) break;

        if (!HasNoUnshownPlayerEvents(gs, idler)) break;

        fn_gs_update(reinterpret_cast<void*>(gs), 0.0f);
        ret |= g_orig_update_session(app);
        g_multi_tick_batched.fetch_add(1u, std::memory_order_relaxed);

        int32_t after_date = 0;
        if (!eu4::SafeReadPod(gs + eu4::OFF_GameState_Date, after_date) || after_date == raw_date) {
            break;
        }
    }
    tl_fg_skip_cached = -1;
    return ret;
}

}

void NotifySimulationActive() {
    g_gov.NotifySimActive();
    tl_fg_skip_cached = -1;
}

bool IsSkippingForegroundVisuals() {
    return EvalFgSkipCached();
}

void NotifyFgOutlinerSkipped() {
    g_fg_outliner_skipped.fetch_add(1u, std::memory_order_relaxed);
}

void DumpFrameGovernorStats() {
    if (!g_cfg.log_path[0]) return;
    const FrameGovernorStats s = GetFrameGovernorStats();
    const auto p = g_gov.pacing_telemetry();
    char buf[448];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE,
        EU4_PERF_LOG_PREFIX " [FrameGovernor] Stats: yield=%llu (skip=%llu) | render=%llu (fgSkip=%llu, bgSkip=%llu) | fgHudSkip(Alert=%llu, TopBar=%llu, HRE=%llu, Outliner=%llu) | multiTick=%llu | bgUnthrottled=%llu | pacingV2(camEv=%llu, interFr=%llu)",
        static_cast<unsigned long long>(s.yield_calls),
        static_cast<unsigned long long>(s.yield_skipped),
        static_cast<unsigned long long>(s.render_calls),
        static_cast<unsigned long long>(s.fg_render_skipped),
        static_cast<unsigned long long>(s.render_bg_skipped),
        static_cast<unsigned long long>(s.fg_alert_skipped),
        static_cast<unsigned long long>(s.fg_topbar_skipped),
        static_cast<unsigned long long>(s.fg_hrestrip_skipped),
        static_cast<unsigned long long>(s.fg_outliner_skipped),
        static_cast<unsigned long long>(s.multi_tick_batched),
        static_cast<unsigned long long>(s.bg_unthrottled_frames),
        static_cast<unsigned long long>(p.camera_events),
        static_cast<unsigned long long>(p.interactive_frames));
    eng::log::AppendLinePath(g_cfg.log_path, buf);
}

bool InitFrameGovernor(uintptr_t eu4_base, const FrameGovernorConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    if (!cfg.enabled || !eu4_base) return false;

    if (g_cfg.speed5_max_batch < 1) g_cfg.speed5_max_batch = 1;
    else if (g_cfg.speed5_max_batch > 4) g_cfg.speed5_max_batch = 4;

    ckit::frame::GovernorPolicy pol{};
    pol.unthrottle_background = g_cfg.unthrottle_background;
    pol.speed5_governor       = g_cfg.speed5_governor;
    pol.fg_speed5_decouple    = g_cfg.fg_speed5_decouple;
    pol.speed5_yield_ms       = g_cfg.speed5_yield_ms;
    pol.fg_speed5_render_ms   = g_cfg.fg_speed5_render_ms;
    pol.bg_render_interval_ms = g_cfg.bg_render_interval_ms;
    pol.idle_input_grace_ms   = g_cfg.idle_input_grace_ms;
    pol.fg_idle_grace_ms      = g_cfg.fg_idle_grace_ms;
    g_gov.Init(pol);
    g_last_render_done_us.store(0ULL, std::memory_order_relaxed);

    g_cfg.fg_speed5_render_ms   = g_gov.Policy().fg_speed5_render_ms;
    g_cfg.bg_render_interval_ms = g_gov.Policy().bg_render_interval_ms;
    g_cfg.speed5_yield_ms       = g_gov.Policy().speed5_yield_ms;

    if (g_cfg.unthrottle_background || g_cfg.fg_speed5_decouple) {
        g_app_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookAppUpdateOneFrame, &Hook_AppUpdateOneFrame, &g_orig_app_update);
    }

    if (g_cfg.speed5_governor || g_cfg.unthrottle_background || g_cfg.fg_speed5_decouple) {
        g_yield_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookYieldToRender, &Hook_YieldToRender, &g_orig_yield);
        g_render_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookInGameRender, &Hook_InGameRender, &g_orig_render);
    }

    if (g_cfg.fg_speed5_decouple) {
        g_idle_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookInGameIdle, &Hook_InGameIdle, &g_orig_idle);
        if (g_idle_hooked) {
            g_alert_hooked = eu4::InstallNear5Typed(
                eu4_base, eu4::kHookAlertMgrUpdate,
                &Hook_ThrottledUiUpdate<g_orig_alert_update, g_fg_alert_skipped>, &g_orig_alert_update);
            g_topbar_hooked = eu4::InstallNear5Typed(
                eu4_base, eu4::kHookTopBarUpdate,
                &Hook_ThrottledUiUpdate<g_orig_topbar_update, g_fg_topbar_skipped>, &g_orig_topbar_update);
            g_hrestrip_hooked = eu4::InstallNear5Typed(
                eu4_base, eu4::kHookHREStripUpdate,
                &Hook_ThrottledUiUpdate<g_orig_hrestrip_update, g_fg_hrestrip_skipped>, &g_orig_hrestrip_update);
        }
    }

    if (g_cfg.speed5_multi_tick && g_cfg.fg_speed5_decouple && g_idle_hooked) {
        g_session_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookUpdateSession, &Hook_UpdateSession, &g_orig_update_session);
    }

    if (g_cfg.log_path[0]) {
        char buf[448];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            EU4_PERF_LOG_PREFIX " [FrameGovernor] Speed5=%s (yield=%.0fms), FgDecouple=%s (%.0fms, grace=%ums | Idle=%s Alert=%s TopBar=%s HRE=%s), MultiTick=%s (max=%d, Sess=%s), BgUnthrottle=%s (App=%s Yield=%s Render=%s)",
            g_cfg.speed5_governor ? "ON" : "OFF",
            g_cfg.speed5_yield_ms,
            g_cfg.fg_speed5_decouple ? "ON" : "OFF",
            g_cfg.fg_speed5_render_ms,
            g_cfg.fg_idle_grace_ms,
            g_idle_hooked ? "OK" : "OFF",
            g_alert_hooked ? "OK" : "OFF",
            g_topbar_hooked ? "OK" : "OFF",
            g_hrestrip_hooked ? "OK" : "OFF",
            g_cfg.speed5_multi_tick ? "ON" : "OFF",
            g_cfg.speed5_max_batch,
            g_session_hooked ? "OK" : "OFF",
            g_cfg.unthrottle_background ? "ON" : "OFF",
            g_app_hooked ? "OK" : "OFF",
            g_yield_hooked ? "OK" : "OFF",
            g_render_hooked ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }

    return g_app_hooked || g_yield_hooked || g_render_hooked ||
           g_idle_hooked || g_alert_hooked || g_topbar_hooked ||
           g_hrestrip_hooked || g_session_hooked;
}

void ShutdownFrameGovernor(bool process_terminating) {
    (void)process_terminating;
    if (g_render_calls.load(std::memory_order_relaxed) > 0 ||
        g_yield_calls.load(std::memory_order_relaxed) > 0) {
        DumpFrameGovernorStats();
    }
    g_app_hooked      = false;
    g_yield_hooked    = false;
    g_render_hooked   = false;
    g_idle_hooked     = false;
    g_alert_hooked    = false;
    g_topbar_hooked   = false;
    g_hrestrip_hooked = false;
    g_session_hooked  = false;
}

FrameGovernorStats GetFrameGovernorStats() {
    FrameGovernorStats s{};
    s.yield_calls           = g_yield_calls.load(std::memory_order_relaxed);
    s.yield_skipped         = g_yield_skipped.load(std::memory_order_relaxed);
    s.render_calls          = g_render_calls.load(std::memory_order_relaxed);
    s.fg_render_skipped     = g_fg_render_skipped.load(std::memory_order_relaxed);
    s.render_coalesced      = s.fg_render_skipped;
    s.render_bg_skipped     = g_render_bg_skipped.load(std::memory_order_relaxed);
    s.bg_unthrottled_frames = g_bg_unthrottled_frames.load(std::memory_order_relaxed);
    s.fg_alert_skipped      = g_fg_alert_skipped.load(std::memory_order_relaxed);
    s.fg_topbar_skipped     = g_fg_topbar_skipped.load(std::memory_order_relaxed);
    s.fg_hrestrip_skipped   = g_fg_hrestrip_skipped.load(std::memory_order_relaxed);
    s.fg_outliner_skipped   = g_fg_outliner_skipped.load(std::memory_order_relaxed);
    s.multi_tick_batched    = g_multi_tick_batched.load(std::memory_order_relaxed);
    return s;
}

}
