#pragma once
#include <cstdint>

namespace eu4_frame {

struct FrameGovernorConfig {
    bool     enabled = true;
    bool     speed5_governor = true;
    bool     unthrottle_background = true;
    double   speed5_yield_ms = 25.0;
    double   bg_render_interval_ms = 350.0;
    uint32_t idle_input_grace_ms = 1200u;
    char     log_path[512] = {};

    bool     fg_speed5_decouple = true;
    double   fg_speed5_render_ms = 33.0;
    uint32_t fg_idle_grace_ms = 400u;

    bool     speed5_multi_tick = false;
    int32_t  speed5_max_batch = 3;
};

struct FrameGovernorStats {
    uint64_t yield_calls = 0;
    uint64_t yield_skipped = 0;
    uint64_t render_calls = 0;
    uint64_t render_coalesced = 0;
    uint64_t render_bg_skipped = 0;
    uint64_t bg_unthrottled_frames = 0;
    uint64_t fg_render_skipped = 0;
    uint64_t fg_alert_skipped = 0;
    uint64_t fg_topbar_skipped = 0;
    uint64_t fg_hrestrip_skipped = 0;
    uint64_t fg_outliner_skipped = 0;
    uint64_t multi_tick_batched = 0;
};

void NotifySimulationActive();
bool IsSkippingForegroundVisuals();
void NotifyFgOutlinerSkipped();
void DumpFrameGovernorStats();

bool InitFrameGovernor(uintptr_t eu4_base, const FrameGovernorConfig& cfg);
void ShutdownFrameGovernor(bool process_terminating = false);
FrameGovernorStats GetFrameGovernorStats();

}
