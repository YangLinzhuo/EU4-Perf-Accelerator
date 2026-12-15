#pragma once
#include <cstdint>

namespace eu4_rk {

struct RkConfig {
    bool fast_refresh_knowledge = true;
    bool fast_truce_check       = true;
    bool fast_rel_noop          = true;
    bool fast_ai_prov_val       = true;
    bool verify_rk              = false;
    bool log_bench              = false;
    char log_path[512]          = {};
};

struct RkStats {
    bool     rk_active;
    bool     rk_outer_active;
    bool     truce_active;
    bool     rel_noop_active;
    bool     n3_loop2_active;
    bool     n4_cm_clear_active;
    bool     n5_loop1_active;
    bool     ai_pv_active;
    bool     verify_mode;
    uint64_t rk_calls;
    uint64_t rk_fast_prepared;
    uint64_t rk_outer_prepared;
    uint64_t rk_fallbacks;
    uint64_t relig_rebuilds;
    uint64_t verified_pairs;
    uint64_t verify_mismatches;
    uint64_t n3_verified;
    uint64_t n3_mismatches;
    uint64_t n4_verified;
    uint64_t n4_mismatches;
    uint64_t n5_calls;
    uint64_t n5_skip_dead;
    uint64_t n5_skip_undisc;
    uint64_t n5_exec;
    uint64_t n5_verified;
    uint64_t n5_mismatches;
    double   n5_total_ms;
    uint32_t static_provs;
    uint32_t static_valid_land;
    uint32_t static_rev_edges;
    uint32_t static_col_provs;
    double   rk_total_ms;
    double   rk_prep_ms;
    double   rk_pre_outer_ms;
    double   rk_sweep_ms;
    uint64_t rk_sweep_fast;
    uint64_t rk_sweep_fbk;
    uint64_t rk_fbk_r[10];

    uint64_t pv_calls;
    uint64_t pv_early_ctry_skips;
    uint64_t pv_total_provs;
    uint64_t pv_after_static;
    uint64_t pv_after_disc;
    uint64_t pv_nonzero;
    uint64_t pv_harm_calls;
    uint64_t pv_verified;
    uint64_t pv_mismatches;
    double   pv_total_ms;
    uint64_t wm_rk_border_div_sparse;
    uint64_t wm_rk_zero_sparse;
    uint64_t wm_rk_addborder_skip;
    uint64_t wn_evopt_rk_elided;
    uint64_t wn_border_stamp_fast;
    uint64_t wn_border_stamp_mm;
};

bool InitRkAccel(uintptr_t eu4_base, const RkConfig& cfg);
void ShutdownRkAccel();

void MarkWorldReligDirty();

void InvalidateStaticMap();

// Per-thread guard for empty/RK-clean CSelectEventOptionCommand::Execute RK elision.
void SetEvOptRkElideGuard(void* ctry, const void* reason_str, uint64_t prov_ep, uint32_t mil_ep, uint32_t cmod_ep);
void ClearEvOptRkElideGuard();

struct ScopedEvOptRkElideGuard {
    ScopedEvOptRkElideGuard(void* ctry, const void* reason_str,
                            uint64_t prov_ep, uint32_t mil_ep, uint32_t cmod_ep) noexcept {
        SetEvOptRkElideGuard(ctry, reason_str, prov_ep, mil_ep, cmod_ep);
    }
    ~ScopedEvOptRkElideGuard() noexcept {
        ClearEvOptRkElideGuard();
    }
    ScopedEvOptRkElideGuard(const ScopedEvOptRkElideGuard&) = delete;
    ScopedEvOptRkElideGuard& operator=(const ScopedEvOptRkElideGuard&) = delete;
};

RkStats GetRkStats();

}
