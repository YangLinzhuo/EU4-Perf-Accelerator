#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include "rk_accel.h"
#include "parser_accel.h"
#include "eu4_rvas.h"
#include "eu4_version.h"
#include "hook_util.h"
#include "async_log.h"
#include "sim_cache.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace eu4_rk {

namespace {

constexpr uint32_t kMaxCids = 8192;
constexpr uint32_t kMaxReligGroups = 256;
constexpr uint32_t kMaxHarmReligs = 256;

struct ReligMask {
    uint64_t w[4];
    inline void Clear() { w[0] = w[1] = w[2] = w[3] = 0; }
    inline void Set(uint32_t idx) { w[idx >> 6] |= (1ULL << (idx & 63)); }
    inline bool Test(uint32_t idx) const { return (w[idx >> 6] & (1ULL << (idx & 63))) != 0; }
    inline bool Empty() const { return (w[0] | w[1] | w[2] | w[3]) == 0; }
};

RkConfig g_cfg{};
uintptr_t g_eu4_base = 0;
bool g_rk_installed = false;
bool g_rk_outer_installed = false;
bool g_truce_installed = false;
bool g_rel_noop_installed = false;
bool g_n3_loop2_installed = false;
bool g_n4_cm_clear_installed = false;
bool g_n5_loop1_installed = false;
bool g_n6_warrep_installed = false;
bool g_n7_loopc_installed = false;
bool g_ai_pv_installed = false;
bool g_harm_stub_installed = false;
bool g_wm_rk_sparse_installed = false;
bool g_wm_addborder_installed = false;
bool g_wn_bstamp_installed    = false;

using FnAddBorderProv = void(__fastcall*)(void* ctry, void* prov, int32_t* border_total);
using FnBorderStampRebuild = void(__fastcall*)(void* bs, void* ctry);
FnAddBorderProv      g_orig_add_border_prov      = nullptr;
FnBorderStampRebuild g_orig_border_stamp_rebuild = nullptr;

uint64_t g_wm_rk_border_div_sparse = 0;
uint64_t g_wm_rk_zero_sparse = 0;
uint64_t g_wm_rk_addborder_skip = 0;
uint64_t g_wn_evopt_rk_elided = 0;
std::atomic<uint64_t> g_wn_border_stamp_fast{0};
std::atomic<uint64_t> g_wn_border_stamp_mm{0};

struct RkDaySnap {
    uint64_t ses           = 0;
    int32_t  date          = static_cast<int32_t>(0x80000000u);
    uint32_t pad           = 0;
    uint64_t glob_ep       = 0;
    uint64_t mil_ep        = 0;
    uint64_t relig_gen     = 0;
    uint64_t prov_cc_seq   = 0;
    uint64_t prov_owner_ep = 0;
};
RkDaySnap g_rk_day_snap[kMaxCids]{};
thread_local void*       tl_evopt_rk_ctry    = nullptr;
thread_local const void* tl_evopt_rk_reason  = nullptr;
thread_local uint64_t    tl_evopt_prov_ep    = 0;
thread_local uint32_t    tl_evopt_mil_ep     = 0;
thread_local uint32_t    tl_evopt_cmod_ep    = 0;

constexpr uint32_t kWmPriorNbMax = 256u;
uintptr_t g_rk_prior_ctry = 0;
uint32_t  g_rk_prior_nb_cnt = 0;
int16_t   g_rk_prior_nbs[kWmPriorNbMax]{};
uint64_t  g_rk_sparse_ses[kMaxCids]{};
uintptr_t g_rk_last_1c38_ptr[kMaxCids]{};
size_t    g_rk_last_1c38_bytes[kMaxCids]{};
uintptr_t g_rk_last_1c50_ptr[kMaxCids]{};
size_t    g_rk_last_1c50_bytes[kMaxCids]{};

using FnRefreshKnowledge = void(__fastcall*)(void* ctry, void* a2, uint64_t a3, uint64_t a4);
using FnGetTopOverlord   = uint64_t*(__fastcall*)(void* ctry, uint64_t* out_tag, uint8_t flag);
using FnSameContOrDist   = bool(__fastcall*)(void* prov, void* cap_prov, uint8_t flag);
using FnGetTordesillas   = void*(__fastcall*)(void* relig_opt);
using FnBoolPtr1         = bool(__fastcall*)(void* obj);
using FnPtr1             = void*(__fastcall*)(void* obj);
using FnVoidPtr1         = void(__fastcall*)(void* obj);
using FnVoidPtr1U8       = void(__fastcall*)(void* obj, uint8_t flag);
using FnVoidPtr2         = void(__fastcall*)(void* obj, void* arg2);
using FnCheck35A470      = bool(__fastcall*)(void* self_c, void* other_c, uint64_t other_tag, void* a4);
using FnCheckDlc         = bool(__fastcall*)(const uint8_t* dlc_byte);
using FnAiCalcProvVal    = void(__fastcall*)(void* ai);
using FnAiCalcOne        = int32_t(__fastcall*)(void* ai, void* prov);
using FnAiCommit         = void(__fastcall*)(void* ai, int32_t idx, int32_t val);

struct PvPair {
    int32_t idx;
    int32_t val;
};
struct PvVec {
    void** beg;
    void** end;
    void** cap;
};
struct PvFunctor {
    void*     ai;
    int32_t** p_counter;
    PvPair**  p_out;
};
using FnAiParFor = void(__fastcall*)(PvVec* vec, PvFunctor* functor);

FnRefreshKnowledge g_orig_rk = nullptr;
FnGetTopOverlord   g_fn_top_overlord = nullptr;
FnSameContOrDist   g_fn_same_cont_dist = nullptr;
FnGetTordesillas   g_fn_get_tordesillas = nullptr;
FnBoolPtr1         g_fn_rk_2c6370 = nullptr;
FnAiCalcProvVal    g_orig_ai_pv = nullptr;
FnAiCalcOne        g_fn_ai_calc_one = nullptr;
FnAiParFor         g_fn_ai_par_for = nullptr;
FnAiCommit         g_fn_ai_commit = nullptr;
FnPtr1             g_fn_get_gov = nullptr;
FnPtr1             g_fn_harm_7b30d0 = nullptr;
FnBoolPtr1         g_fn_ctry_40a790 = nullptr;
FnBoolPtr1         g_fn_ai_099e40 = nullptr;
FnCheckDlc         g_fn_check_dlc = nullptr;
FnVoidPtr1         g_fn_rel_update_truce = nullptr;
using FnCListPushTag = void(__fastcall*)(void* list_hdr, const uint64_t* tag_ptr);
FnCListPushTag     g_fn_clist_push_tag = nullptr;
FnVoidPtr1         g_fn_rel_a67550 = nullptr;
FnPtr1             g_fn_rel_a70000 = nullptr;
FnVoidPtr1         g_fn_cm_dtor = nullptr;
FnVoidPtr2         g_fn_cm_ctor = nullptr;
FnVoidPtr1         g_fn_rel_a6bcf0 = nullptr;
FnVoidPtr1U8       g_fn_rel_a6bee0 = nullptr;
FnCheck35A470      g_fn_check_35a470 = nullptr;

uint64_t g_n5_calls = 0;
uint64_t g_n5_skip_dead = 0;
uint64_t g_n5_skip_undisc = 0;
uint64_t g_n5_exec = 0;
uint64_t g_n5_verified = 0;
uint64_t g_n5_mismatches = 0;
uint32_t g_n5_mismatch_logged = 0;
int64_t  g_n5_total_qpc = 0;
uint32_t g_n5_epoch_a[kMaxCids] = {};
uint32_t g_n5_epoch_b[kMaxCids] = {};
uint32_t g_n5_cur_epoch_a = 0;
uint32_t g_n5_cur_epoch_b = 0;

uint64_t g_rk_calls = 0;
uint64_t g_rk_fast_prepared = 0;
uint64_t g_rk_outer_prepared = 0;
uint64_t g_rk_fallbacks = 0;
uint64_t g_relig_rebuilds = 0;
uint64_t g_verified_pairs = 0;
uint64_t g_verify_mismatches = 0;
uint32_t g_mismatch_logged = 0;
uint64_t g_n3_verified = 0;
uint64_t g_n3_mismatches = 0;
uint32_t g_n3_mismatch_logged = 0;
std::atomic<uint64_t> g_n4_verified{0};
std::atomic<uint64_t> g_n4_mismatches{0};
std::atomic<uint32_t> g_n4_mismatch_logged{0};
int64_t  g_rk_total_qpc = 0;
int64_t  g_rk_prep_qpc = 0;
int64_t  g_rk_pre_outer_qpc = 0;
int64_t  g_rk_sweep_qpc = 0;
int64_t  g_rk_cur_q1 = 0;
bool     g_rk_saw_outer_this_call = false;
uint64_t g_rk_sweep_fast = 0;
uint64_t g_rk_sweep_fbk = 0;
uint64_t g_rk_fbk_r[10] = {};
double   g_rk_qpc_to_ms = 0.0;

uint64_t g_pv_calls = 0;
uint64_t g_pv_early_ctry_skips = 0;
uint64_t g_pv_total_provs = 0;
uint64_t g_pv_after_static = 0;
uint64_t g_pv_after_disc = 0;
uint64_t g_pv_nonzero = 0;
uint64_t g_pv_harm_calls = 0;
uint64_t g_pv_verified = 0;
uint64_t g_pv_mismatches = 0;
uint32_t g_pv_mismatch_logged = 0;
int64_t  g_pv_total_qpc = 0;
int64_t  g_rk_init_qpc = 0;

alignas(64) uint8_t g_rk_bits[kMaxCids]{};
alignas(8) uint8_t* volatile g_rk_bits_ptr = nullptr;
alignas(4) uint32_t volatile g_rk_active_tid = 0;
alignas(1) uint8_t  volatile g_rk_outer_ok = 0;
alignas(8) uintptr_t volatile g_rk_expected_mpdata = 0;
alignas(4) int32_t  volatile g_rk_start_date = 0;
alignas(4) int32_t  volatile g_rk_cur_date = 0;
alignas(4) int32_t  volatile g_rk_cur_ctry_cnt = 0;
const uintptr_t* g_rk_cur_active_beg = nullptr;
const uintptr_t* g_rk_cur_active_end = nullptr;
const uintptr_t* g_rk_cur_countries  = nullptr;
int32_t g_rk_depth = 0;

struct RkActiveSlot {
    uintptr_t ctry;
    uintptr_t rel_base;
    int32_t   ocid;
    uint32_t  skip_flag;
};
static_assert(sizeof(RkActiveSlot) == 24, "RkActiveSlot must be 24 bytes");

std::vector<RkActiveSlot> g_rk_slots;
int32_t          g_rk_slots_date = static_cast<int32_t>(0x80000000u);
const uintptr_t* g_rk_slots_beg  = nullptr;
const uintptr_t* g_rk_slots_end  = nullptr;
int32_t          g_rk_slots_ctry_cnt = 0;
uint64_t         g_rk_slots_relig_gen = ~0ULL;
int32_t          g_rk_last_owned_check_date = static_cast<int32_t>(0x80000000u);
int32_t          g_rk_excl0 = -1, g_rk_excl1 = -1, g_rk_excl2 = -1;

std::vector<int16_t>  g_rg_cids[kMaxReligGroups];
std::vector<int16_t>  g_prov_relig_owner;
bool                  g_relig_built = false;

struct DirtyProvRing {
    static constexpr uint32_t kCap = 512;
    std::atomic<uint32_t> full_rebuild{1};
    std::atomic<uint32_t> count{0};
    uintptr_t provs[kCap]{};
};
static_assert(offsetof(DirtyProvRing, full_rebuild) == 0, "DirtyProvRing::full_rebuild must be at +0");
static_assert(offsetof(DirtyProvRing, count) == 4, "DirtyProvRing::count must be at +4");
static_assert(offsetof(DirtyProvRing, provs) == 8, "DirtyProvRing::provs must be at +8");

DirtyProvRing g_relig_ring;
DirtyProvRing g_cc_ring;

struct TargetRef {
    int16_t  ocid;
    uint16_t cnt;
};
bool g_cc_built = false;
std::vector<int16_t>              g_cc_prov_owner;
std::vector<std::vector<int16_t>> g_cc_prov_cores;
std::vector<std::vector<int16_t>> g_cc_prov_claims;
std::vector<TargetRef>            g_core_targets[kMaxCids];
std::vector<TargetRef>            g_claim_targets[kMaxCids];

alignas(1) uint8_t   volatile g_harm_active = 0;
alignas(8) uintptr_t volatile g_harm_ctry   = 0;
alignas(4) uint32_t  volatile g_harm_n      = 0;
alignas(64) uintptr_t g_harm_religs[kMaxHarmReligs]{};
alignas(64) int32_t   g_harm_cnts[kMaxHarmReligs]{};
std::atomic<bool> g_pv_in_use{false};

bool      g_harm_world_valid = false;
bool      g_harm_world_overflow = false;
uint32_t  g_harm_world_n = 0;
uintptr_t g_harm_world_religs[kMaxHarmReligs]{};
int32_t   g_harm_world_cnts[kMaxHarmReligs]{};

uint32_t g_ov_epoch = 1;
uint32_t g_ov_seen_epoch[kMaxCids]{};
int16_t  g_ov_top_cid[kMaxCids]{};

std::atomic<bool> g_relig_dirty{true};
std::atomic<uint64_t> g_relig_gen{1};
std::atomic<uint64_t> g_prov_owner_seq{1};
std::atomic<uint64_t> g_prov_cc_seq{1};
std::atomic<bool> g_cc_dirty{true};
uint64_t g_cc_last_relig_gen = ~0ULL;
int32_t  g_cc_last_ctry_cnt = 0;
ReligMask g_ctry_relig_mask[kMaxCids]{};
int32_t   g_ctry_owned_cnt[kMaxCids]{};
uintptr_t g_relig_groups[kMaxReligGroups]{};
uint32_t  g_num_relig_groups = 0;
bool      g_relig_overflow = false;
int32_t   g_last_max_cid = 0;
uint32_t  g_rk_fbk_logged = 0;

struct StaticAdjSnap {
    uintptr_t             prov_base    = 0;
    int32_t               all_prov_cnt = 0;
    int32_t               max_pid      = 0;
    std::vector<uint32_t> fwd_adj_off;
    std::vector<int32_t>  fwd_adj_dst;
};
bool      g_static_built = false;
std::atomic<const StaticAdjSnap*> g_static_adj_snap{nullptr};
std::vector<std::unique_ptr<StaticAdjSnap>> g_static_adj_pool;
uintptr_t g_static_prov_base = 0;
int32_t   g_static_all_prov_cnt = 0;
uintptr_t g_static_pv_beg = 0;
int32_t   g_static_pv_cnt = 0;
int32_t   g_max_pid = 0;
std::vector<uint32_t> g_rev_adj_off;
std::vector<int32_t>  g_rev_adj_dst;

std::vector<int32_t> g_valid_land_idx;
std::vector<void*>   g_valid_land_prov;
std::vector<int32_t> g_pv_filt_idx;
std::vector<void*>   g_pv_filt_prov;
std::vector<PvPair>  g_pv_out_buf;

struct ColonialRegionBucket {
    int32_t cr_idx = -1;
    std::vector<int32_t> pids;
};
std::vector<ColonialRegionBucket> g_col_buckets;
uint32_t g_total_col_provs = 0;

void AppendLog(const char* line) {
    eng::log::AppendLinePath(g_cfg.log_path, line);
}

int32_t GetReligGroupIdx(uintptr_t rg_ptr) {
    if (!rg_ptr) return -1;
    for (uint32_t i = 0; i < g_num_relig_groups; ++i) {
        if (g_relig_groups[i] == rg_ptr) return static_cast<int32_t>(i);
    }
    if (g_num_relig_groups < kMaxReligGroups) {
        uint32_t idx = g_num_relig_groups++;
        g_relig_groups[idx] = rg_ptr;
        return static_cast<int32_t>(idx);
    }
    g_relig_overflow = true;
    return -1;
}

void LogRkFallbackOnce(const char* reason, int32_t ctry_cnt, int32_t active_cnt,
                       int32_t this_cid, uint32_t src_cnt) {
    if (g_rk_fbk_logged >= 5) return;
    ++g_rk_fbk_logged;
    char buf[220];
    sprintf_s(buf, "[RK fallback #%u] reason=%s ctry_cnt=%d active_cnt=%d this_cid=%d relig_grps=%u src_cnt=%u",
              g_rk_fbk_logged, reason, ctry_cnt, active_cnt, this_cid, g_num_relig_groups, src_cnt);
    AppendLog(buf);
}

bool EnsureStaticMap(uintptr_t gs) {
    uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    uintptr_t all_provs_ptr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_AllProvs);
    int32_t   all_prov_cnt  = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_AllProvCnt);
    uintptr_t pv_beg = *reinterpret_cast<const uintptr_t*>(gs + 0x1C90);
    uintptr_t pv_end = *reinterpret_cast<const uintptr_t*>(gs + 0x1C98);
    int32_t   pv_cnt = (pv_beg && pv_end >= pv_beg) ? static_cast<int32_t>((pv_end - pv_beg) / 8ULL) : 0;
    if (!prov_base || !all_provs_ptr || all_prov_cnt <= 0 || all_prov_cnt > 32768 || pv_cnt <= 0 || pv_cnt > 32768) {
        return false;
    }

    if (g_static_built &&
        g_static_prov_base == prov_base &&
        g_static_all_prov_cnt == all_prov_cnt &&
        g_static_pv_beg == pv_beg &&
        g_static_pv_cnt == pv_cnt) {
        return true;
    }

    auto* all_provs = reinterpret_cast<const uintptr_t*>(all_provs_ptr);
    int32_t max_pid = 0;
    for (int32_t i = 0; i < all_prov_cnt; ++i) {
        uintptr_t p = all_provs[i];
        if (!p) continue;
        int32_t pid = *reinterpret_cast<const int32_t*>(p + 0x20);
        if (pid > max_pid && pid < 65536) max_pid = pid;
    }
    if (max_pid <= 0) return false;
    g_max_pid = max_pid + 1;

    std::vector<uint32_t> deg(static_cast<size_t>(g_max_pid), 0);
    std::vector<uint32_t> fdeg(static_cast<size_t>(g_max_pid), 0);
    g_col_buckets.clear();
    g_total_col_provs = 0;

    for (int32_t i = 0; i < all_prov_cnt; ++i) {
        uintptr_t p = all_provs[i];
        if (!p) continue;
        int32_t pid = *reinterpret_cast<const int32_t*>(p + 0x20);
        if (pid <= 0 || pid >= g_max_pid) continue;

        uintptr_t map_data = *reinterpret_cast<const uintptr_t*>(p + 0x28);
        if (map_data) {
            uintptr_t beg = *reinterpret_cast<const uintptr_t*>(map_data + 0x168);
            uintptr_t end = *reinterpret_cast<const uintptr_t*>(map_data + 0x170);
            if (beg && end > beg) {
                size_t cnt = (end - beg) / 36ULL;
                for (size_t k = 0; k < cnt; ++k) {
                    uintptr_t rec = beg + k * 36ULL;
                    int32_t nb_pid = *reinterpret_cast<const int32_t*>(rec + 0x00);
                    if (nb_pid > 0 && nb_pid < g_max_pid) {
                        ++fdeg[static_cast<size_t>(pid)];
                        if (*reinterpret_cast<const int32_t*>(rec + 0x1C) != 3) {
                            ++deg[static_cast<size_t>(nb_pid)];
                        }
                    }
                }
            }
        }

        uintptr_t cr = *reinterpret_cast<const uintptr_t*>(p + 0x8A0);
        if (cr) {
            uintptr_t cr_info = *reinterpret_cast<const uintptr_t*>(cr + 0x10);
            if (cr_info) {
                int32_t cr_idx = *reinterpret_cast<const int32_t*>(cr_info + 0x10);
                if (cr_idx >= 0 && cr_idx < 4096) {
                    ColonialRegionBucket* b = nullptr;
                    for (auto& existing : g_col_buckets) {
                        if (existing.cr_idx == cr_idx) { b = &existing; break; }
                    }
                    if (!b) {
                        g_col_buckets.push_back({cr_idx, {}});
                        b = &g_col_buckets.back();
                    }
                    b->pids.push_back(pid);
                    ++g_total_col_provs;
                }
            }
        }
    }

    auto snap = std::make_unique<StaticAdjSnap>();
    snap->prov_base    = prov_base;
    snap->all_prov_cnt = all_prov_cnt;
    snap->max_pid      = g_max_pid;

    g_rev_adj_off.assign(static_cast<size_t>(g_max_pid) + 1, 0);
    snap->fwd_adj_off.assign(static_cast<size_t>(g_max_pid) + 1, 0);
    for (int32_t id = 0; id < g_max_pid; ++id) {
        g_rev_adj_off[static_cast<size_t>(id) + 1] = g_rev_adj_off[static_cast<size_t>(id)] + deg[static_cast<size_t>(id)];
        snap->fwd_adj_off[static_cast<size_t>(id) + 1] = snap->fwd_adj_off[static_cast<size_t>(id)] + fdeg[static_cast<size_t>(id)];
    }
    g_rev_adj_dst.assign(g_rev_adj_off[static_cast<size_t>(g_max_pid)], 0);
    snap->fwd_adj_dst.assign(snap->fwd_adj_off[static_cast<size_t>(g_max_pid)], 0);
    std::vector<uint32_t> cur = g_rev_adj_off;
    std::vector<uint32_t> fcur = snap->fwd_adj_off;

    for (int32_t i = 0; i < all_prov_cnt; ++i) {
        uintptr_t p = all_provs[i];
        if (!p) continue;
        int32_t pid = *reinterpret_cast<const int32_t*>(p + 0x20);
        if (pid <= 0 || pid >= g_max_pid) continue;
        uintptr_t map_data = *reinterpret_cast<const uintptr_t*>(p + 0x28);
        if (!map_data) continue;
        uintptr_t beg = *reinterpret_cast<const uintptr_t*>(map_data + 0x168);
        uintptr_t end = *reinterpret_cast<const uintptr_t*>(map_data + 0x170);
        if (!beg || end <= beg) continue;
        size_t cnt = (end - beg) / 36ULL;
        for (size_t k = 0; k < cnt; ++k) {
            uintptr_t rec = beg + k * 36ULL;
            int32_t nb_pid = *reinterpret_cast<const int32_t*>(rec + 0x00);
            if (nb_pid > 0 && nb_pid < g_max_pid) {
                snap->fwd_adj_dst[fcur[static_cast<size_t>(pid)]++] = nb_pid;
                if (*reinterpret_cast<const int32_t*>(rec + 0x1C) != 3) {
                    g_rev_adj_dst[cur[static_cast<size_t>(nb_pid)]++] = pid;
                }
            }
        }
    }

    for (int32_t id = 0; id < g_max_pid; ++id) {
        uint32_t b = g_rev_adj_off[static_cast<size_t>(id)];
        uint32_t e = g_rev_adj_off[static_cast<size_t>(id) + 1];
        if (e - b > 1) {
            std::sort(g_rev_adj_dst.begin() + b, g_rev_adj_dst.begin() + e);
        }
    }

    g_valid_land_idx.clear();
    g_valid_land_prov.clear();
    g_valid_land_idx.reserve(static_cast<size_t>(pv_cnt));
    g_valid_land_prov.reserve(static_cast<size_t>(pv_cnt));
    auto* pv_arr = reinterpret_cast<const uintptr_t*>(pv_beg);
    for (int32_t i = 0; i < pv_cnt; ++i) {
        uintptr_t p = pv_arr[i];
        if (!p) continue;
        g_valid_land_idx.push_back(i);
        g_valid_land_prov.push_back(reinterpret_cast<void*>(p));
    }
    g_pv_filt_idx.reserve(g_valid_land_idx.size());
    g_pv_filt_prov.reserve(g_valid_land_prov.size());
    g_pv_out_buf.resize(g_valid_land_idx.size() + 16);

    g_static_prov_base = prov_base;
    g_static_all_prov_cnt = all_prov_cnt;
    g_static_pv_beg = pv_beg;
    g_static_pv_cnt = pv_cnt;
    g_harm_world_valid = false;
    g_static_built = true;
    const StaticAdjSnap* pub_snap = snap.get();
    g_static_adj_pool.push_back(std::move(snap));
    g_static_adj_snap.store(pub_snap, std::memory_order_release);

    LARGE_INTEGER qnow{};
    QueryPerformanceCounter(&qnow);
    double elapsed_s = (g_rk_init_qpc > 0) ? (static_cast<double>(qnow.QuadPart - g_rk_init_qpc) * g_rk_qpc_to_ms * 0.001) : 0.0;
    char buf[260];
    sprintf_s(buf, EU4_PERF_LOG_PREFIX " [NativeAlgo] Static map built (+%.2fs): %d provs (%zu valid land, max_pid=%d), %zu rev-edges, %u colonial provs",
              elapsed_s, pv_cnt, g_valid_land_idx.size(), g_max_pid - 1, g_rev_adj_dst.size(), g_total_col_provs);
    AppendLog(buf);
    eu4_parser::OnStartupPhaseDone();
    return true;
}

__forceinline void SwapPopCid(std::vector<int16_t>& vec, int16_t cid) {
    for (size_t i = 0; i < vec.size(); ++i) {
        if (vec[i] == cid) {
            vec[i] = vec.back();
            vec.pop_back();
            return;
        }
    }
}

__forceinline void IncTargetRef(std::vector<TargetRef>& vec, int16_t ocid) {
    for (auto& e : vec) {
        if (e.ocid == ocid) {
            ++e.cnt;
            return;
        }
    }
    vec.push_back({ocid, 1u});
}

__forceinline void DecTargetRef(std::vector<TargetRef>& vec, int16_t ocid) {
    for (size_t i = 0; i < vec.size(); ++i) {
        if (vec[i].ocid == ocid) {
            if (--vec[i].cnt == 0u) {
                vec[i] = vec.back();
                vec.pop_back();
            }
            return;
        }
    }
}

bool EnsureReligIndex(uintptr_t gs, uintptr_t ctry_arr, int32_t ctry_cnt) {
    const bool dirty_flag = g_relig_dirty.load(std::memory_order_acquire);
    const uint32_t full_req = g_relig_ring.full_rebuild.load(std::memory_order_acquire);
    const uint32_t ring_cnt = g_relig_ring.count.load(std::memory_order_acquire);
    if (!dirty_flag && full_req == 0u && ring_cnt == 0u && g_relig_built && ctry_cnt <= g_last_max_cid) {
        return !g_relig_overflow;
    }

    uintptr_t prov_base  = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    uintptr_t active_ptr = *reinterpret_cast<const uintptr_t*>(gs + 0x1D08);
    int32_t   active_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
    if (!prov_base || !active_ptr || !ctry_arr || active_cnt < 0 || ctry_cnt <= 0 ||
        ctry_cnt > static_cast<int32_t>(kMaxCids) || g_max_pid <= 0) {
        return false;
    }

    bool need_full = !g_relig_built || g_relig_overflow || full_req != 0u ||
                     ctry_cnt > g_last_max_cid ||
                     g_prov_relig_owner.size() != static_cast<size_t>(g_max_pid) ||
                     ring_cnt == 0u || ring_cnt > DirtyProvRing::kCap;

    if (!need_full) {
        uintptr_t local_provs[DirtyProvRing::kCap];
        for (uint32_t i = 0; i < ring_cnt; ++i) {
            local_provs[i] = g_relig_ring.provs[i];
            g_relig_ring.provs[i] = 0;
        }
        const uint32_t drained = g_relig_ring.count.exchange(0u, std::memory_order_acq_rel);
        if (drained != ring_cnt || g_relig_ring.full_rebuild.load(std::memory_order_acquire) != 0u) {
            need_full = true;
        } else {
            int16_t affected[DirtyProvRing::kCap * 2];
            uint32_t naff = 0;
            auto push_aff = [&](int16_t cid) {
                if (cid < 0 || cid >= ctry_cnt) return;
                for (uint32_t k = 0; k < naff; ++k) {
                    if (affected[k] == cid) return;
                }
                affected[naff++] = cid;
            };

            const uintptr_t max_bytes = static_cast<uintptr_t>(g_max_pid) * eu4::OFF_Province_Stride;
            for (uint32_t i = 0; i < ring_cnt; ++i) {
                const uintptr_t p = local_provs[i];
                if (p < prov_base || (p - prov_base) >= max_bytes || ((p - prov_base) % eu4::OFF_Province_Stride) != 0) {
                    need_full = true;
                    break;
                }
                const int32_t pid = static_cast<int32_t>((p - prov_base) / eu4::OFF_Province_Stride);
                if (pid <= 0 || pid >= g_max_pid) continue;
                const int16_t old_cid = g_prov_relig_owner[static_cast<size_t>(pid)];
                const uint64_t otag = *reinterpret_cast<const uint64_t*>(p + 0x468);
                int16_t new_cid = ((otag >> 56) != 0u) ? static_cast<int16_t>(otag >> 32) : static_cast<int16_t>(-1);
                if (new_cid < 0 || new_cid >= ctry_cnt) new_cid = -1;
                g_prov_relig_owner[static_cast<size_t>(pid)] = new_cid;
                push_aff(old_cid);
                push_aff(new_cid);
            }

            if (!need_full) {
                auto* countries = reinterpret_cast<const uintptr_t*>(ctry_arr);
                for (uint32_t ai = 0; ai < naff; ++ai) {
                    const int16_t cid = affected[ai];
                    const uintptr_t c = countries[cid];
                    const ReligMask old_mask = g_ctry_relig_mask[cid];
                    ReligMask new_mask{};
                    int32_t new_n = 0;
                    if (c) {
                        auto* pids = *reinterpret_cast<const int32_t* const*>(c + 0x1338);
                        const int32_t n = *reinterpret_cast<const int32_t*>(c + 0x1344);
                        if (pids && n > 0) {
                            new_n = n;
                            for (int32_t k = 0; k < n; ++k) {
                                const int32_t opid = pids[k];
                                if (opid <= 0 || opid >= g_max_pid) continue;
                                g_prov_relig_owner[static_cast<size_t>(opid)] = cid;
                                const uintptr_t prov = prov_base + static_cast<size_t>(opid) * eu4::OFF_Province_Stride;
                                const uintptr_t relig = *reinterpret_cast<const uintptr_t*>(prov + 0x440);
                                if (!relig) continue;
                                const uintptr_t rg = *reinterpret_cast<const uintptr_t*>(relig + 0x88);
                                const int32_t ridx = GetReligGroupIdx(rg);
                                if (ridx >= 0) new_mask.Set(static_cast<uint32_t>(ridx));
                            }
                        }
                    }
                    if (g_relig_overflow) {
                        need_full = true;
                        break;
                    }
                    g_ctry_relig_mask[cid] = new_mask;
                    g_ctry_owned_cnt[cid]  = new_n;

                    for (uint32_t w = 0; w < 4; ++w) {
                        uint64_t added = new_mask.w[w] & ~old_mask.w[w];
                        while (added) {
                            unsigned long b = 0;
                            _BitScanForward64(&b, added);
                            const uint32_t g = (w << 6) | static_cast<uint32_t>(b);
                            if (g < kMaxReligGroups) g_rg_cids[g].push_back(cid);
                            added &= (added - 1);
                        }
                        uint64_t removed = old_mask.w[w] & ~new_mask.w[w];
                        while (removed) {
                            unsigned long b = 0;
                            _BitScanForward64(&b, removed);
                            const uint32_t g = (w << 6) | static_cast<uint32_t>(b);
                            if (g < kMaxReligGroups) SwapPopCid(g_rg_cids[g], cid);
                            removed &= (removed - 1);
                        }
                    }
                }
                if (!need_full) {
                    g_harm_world_valid = false;
                    g_harm_world_overflow = false;
                    g_relig_dirty.store(false, std::memory_order_release);
                    g_relig_gen.fetch_add(1u, std::memory_order_release);
                    return !g_relig_overflow;
                }
            }
        }
    }

    g_relig_ring.full_rebuild.store(0u, std::memory_order_relaxed);
    g_relig_ring.count.store(0u, std::memory_order_relaxed);

    memset(g_ctry_relig_mask, 0, static_cast<size_t>(ctry_cnt) * sizeof(ReligMask));
    memset(g_ctry_owned_cnt, 0, static_cast<size_t>(ctry_cnt) * sizeof(int32_t));
    for (uint32_t g = 0; g < kMaxReligGroups; ++g) g_rg_cids[g].clear();
    g_prov_relig_owner.assign(static_cast<size_t>(g_max_pid), -1);

    g_num_relig_groups = 0;
    g_relig_overflow = false;
    g_harm_world_valid = false;
    g_harm_world_overflow = false;

    auto* active = reinterpret_cast<const uintptr_t*>(active_ptr);
    for (int32_t i = 0; i < active_cnt; ++i) {
        uintptr_t c = active[i];
        if (!c) continue;
        uint64_t tag = *reinterpret_cast<const uint64_t*>(c + 0x20);
        int16_t cid = static_cast<int16_t>(tag >> 32);
        if (cid < 0 || cid >= ctry_cnt) continue;
        auto* pids = *reinterpret_cast<const int32_t* const*>(c + 0x1338);
        int32_t n = *reinterpret_cast<const int32_t*>(c + 0x1344);
        if (!pids || n <= 0) continue;

        ReligMask mask{};
        for (int32_t k = 0; k < n; ++k) {
            int32_t pid = pids[k];
            if (pid <= 0 || pid >= g_max_pid) continue;
            g_prov_relig_owner[static_cast<size_t>(pid)] = cid;
            uintptr_t prov = prov_base + static_cast<size_t>(pid) * eu4::OFF_Province_Stride;
            uintptr_t relig = *reinterpret_cast<const uintptr_t*>(prov + 0x440);
            if (!relig) continue;
            uintptr_t rg = *reinterpret_cast<const uintptr_t*>(relig + 0x88);
            int32_t ridx = GetReligGroupIdx(rg);
            if (ridx >= 0) mask.Set(static_cast<uint32_t>(ridx));
        }
        g_ctry_relig_mask[cid] = mask;
        g_ctry_owned_cnt[cid]  = n;
        for (uint32_t w = 0; w < 4; ++w) {
            uint64_t bits = mask.w[w];
            while (bits) {
                unsigned long b = 0;
                _BitScanForward64(&b, bits);
                uint32_t g = (w << 6) | static_cast<uint32_t>(b);
                if (g < kMaxReligGroups) g_rg_cids[g].push_back(cid);
                bits &= (bits - 1);
            }
        }
    }

    g_relig_built  = true;
    g_last_max_cid = ctry_cnt;
    g_relig_dirty.store(false, std::memory_order_release);
    ++g_relig_rebuilds;
    g_relig_gen.fetch_add(1u, std::memory_order_release);
    return !g_relig_overflow;
}

__forceinline void IndexProvinceCoresAndClaims(uintptr_t prov, size_t uid, int16_t ocid, int32_t ctry_cnt) {
    auto* cbeg = *reinterpret_cast<const uint64_t* const*>(prov + 0x490);
    auto* cend = *reinterpret_cast<const uint64_t* const*>(prov + 0x498);
    for (auto* p = cbeg; p < cend; ++p) {
        const int16_t ccid = static_cast<int16_t>(*p >> 32);
        if (ccid >= 0 && ccid < ctry_cnt && ccid != ocid) {
            g_cc_prov_cores[uid].push_back(ccid);
            IncTargetRef(g_core_targets[ccid], ocid);
        }
    }
    for (uintptr_t cl = *reinterpret_cast<const uintptr_t*>(prov + 0x4C0);
         cl != 0;
         cl = *reinterpret_cast<const uintptr_t*>(cl + 0x10)) {
        const int16_t cl_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cl)) >> 32);
        if (cl_cid >= 0 && cl_cid < ctry_cnt && cl_cid != ocid) {
            g_cc_prov_claims[uid].push_back(cl_cid);
            IncTargetRef(g_claim_targets[cl_cid], ocid);
        }
    }
}

void EnsureCoreClaimIndex(uintptr_t gs, uintptr_t ctry_arr, int32_t ctry_cnt) {
    const bool dirty_flag = g_cc_dirty.load(std::memory_order_acquire);
    const uint32_t full_req = g_cc_ring.full_rebuild.load(std::memory_order_acquire);
    const uint32_t ring_cnt = g_cc_ring.count.load(std::memory_order_acquire);
    if (!dirty_flag && full_req == 0u && ring_cnt == 0u &&
        g_cc_built && g_cc_last_relig_gen == g_relig_rebuilds &&
        ctry_cnt <= g_cc_last_ctry_cnt) {
        return;
    }

    uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_base || !ctry_arr || ctry_cnt <= 0 || ctry_cnt > static_cast<int32_t>(kMaxCids) || g_max_pid <= 0) return;

    auto* countries = reinterpret_cast<const uintptr_t*>(ctry_arr);

    bool need_full = !g_cc_built || full_req != 0u ||
                     g_cc_last_relig_gen != g_relig_rebuilds ||
                     ctry_cnt > g_cc_last_ctry_cnt ||
                     g_cc_prov_owner.size() != static_cast<size_t>(g_max_pid) ||
                     ring_cnt == 0u || ring_cnt > DirtyProvRing::kCap;

    if (!need_full) {
        uintptr_t local_provs[DirtyProvRing::kCap];
        for (uint32_t i = 0; i < ring_cnt; ++i) {
            local_provs[i] = g_cc_ring.provs[i];
            g_cc_ring.provs[i] = 0;
        }
        const uint32_t drained = g_cc_ring.count.exchange(0u, std::memory_order_acq_rel);
        if (drained != ring_cnt || g_cc_ring.full_rebuild.load(std::memory_order_acquire) != 0u) {
            need_full = true;
        } else {
            int32_t uniq_pids[DirtyProvRing::kCap];
            uint32_t nuniq = 0;
            const uintptr_t max_bytes = static_cast<uintptr_t>(g_max_pid) * eu4::OFF_Province_Stride;
            for (uint32_t i = 0; i < ring_cnt; ++i) {
                const uintptr_t p = local_provs[i];
                if (p < prov_base || (p - prov_base) >= max_bytes || ((p - prov_base) % eu4::OFF_Province_Stride) != 0) {
                    need_full = true;
                    break;
                }
                const int32_t pid = static_cast<int32_t>((p - prov_base) / eu4::OFF_Province_Stride);
                if (pid <= 0 || pid >= g_max_pid) continue;
                bool dup = false;
                for (uint32_t k = 0; k < nuniq; ++k) {
                    if (uniq_pids[k] == pid) { dup = true; break; }
                }
                if (!dup) uniq_pids[nuniq++] = pid;
            }

            if (!need_full) {
                for (uint32_t ui = 0; ui < nuniq; ++ui) {
                    const int32_t pid = uniq_pids[ui];
                    const size_t  uid = static_cast<size_t>(pid);
                    const int16_t old_ocid = g_cc_prov_owner[uid];
                    if (old_ocid >= 0) {
                        for (int16_t ccid : g_cc_prov_cores[uid])  DecTargetRef(g_core_targets[ccid],  old_ocid);
                        for (int16_t clid : g_cc_prov_claims[uid]) DecTargetRef(g_claim_targets[clid], old_ocid);
                    }
                    g_cc_prov_cores[uid].clear();
                    g_cc_prov_claims[uid].clear();

                    const uintptr_t prov = prov_base + uid * eu4::OFF_Province_Stride;
                    const uint64_t otag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
                    int16_t new_ocid = ((otag >> 56) != 0u) ? static_cast<int16_t>(otag >> 32) : static_cast<int16_t>(-1);
                    if (new_ocid < 0 || new_ocid >= ctry_cnt || !countries[new_ocid] ||
                        *reinterpret_cast<const int32_t*>(countries[new_ocid] + 0x1344) <= 0) {
                        new_ocid = -1;
                    }
                    g_cc_prov_owner[uid] = new_ocid;

                    if (new_ocid >= 0) {
                        IndexProvinceCoresAndClaims(prov, uid, new_ocid, ctry_cnt);
                    }
                }
                g_cc_dirty.store(false, std::memory_order_release);
                return;
            }
        }
    }

    g_cc_ring.full_rebuild.store(0u, std::memory_order_relaxed);
    g_cc_ring.count.store(0u, std::memory_order_relaxed);

    for (int32_t id = 0; id < ctry_cnt; ++id) {
        g_core_targets[id].clear();
        g_claim_targets[id].clear();
    }
    g_cc_prov_owner.assign(static_cast<size_t>(g_max_pid), -1);
    if (g_cc_prov_cores.size() != static_cast<size_t>(g_max_pid)) {
        g_cc_prov_cores.resize(static_cast<size_t>(g_max_pid));
        g_cc_prov_claims.resize(static_cast<size_t>(g_max_pid));
    }
    for (int32_t pid = 0; pid < g_max_pid; ++pid) {
        g_cc_prov_cores[static_cast<size_t>(pid)].clear();
        g_cc_prov_claims[static_cast<size_t>(pid)].clear();
    }

    for (int32_t ocid = 0; ocid < ctry_cnt; ++ocid) {
        uintptr_t c = countries[ocid];
        if (!c) continue;
        auto* pids = *reinterpret_cast<const int32_t* const*>(c + 0x1338);
        int32_t n = *reinterpret_cast<const int32_t*>(c + 0x1344);
        if (!pids || n <= 0) continue;

        for (int32_t k = 0; k < n; ++k) {
            int32_t pid = pids[k];
            if (pid <= 0 || pid >= g_max_pid) continue;
            const size_t uid = static_cast<size_t>(pid);
            g_cc_prov_owner[uid] = static_cast<int16_t>(ocid);
            uintptr_t prov = prov_base + uid * eu4::OFF_Province_Stride;
            IndexProvinceCoresAndClaims(prov, uid, static_cast<int16_t>(ocid), ctry_cnt);
        }
    }

    g_cc_built = true;
    g_cc_last_relig_gen = g_relig_rebuilds;
    g_cc_last_ctry_cnt = ctry_cnt;
    g_cc_dirty.store(false, std::memory_order_release);
}

inline bool SubjectTypeHasFlag121(uintptr_t subj) {
    uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(subj + 0x18F0);
    int32_t ov_cid = static_cast<int16_t>(ov_tag >> 32);
    uintptr_t rel_arr = *reinterpret_cast<const uintptr_t*>(subj + 0x1510);
    if (!rel_arr || ov_cid < 0) return false;
    uintptr_t rel = rel_arr + static_cast<size_t>(ov_cid) * 72ULL;
    uintptr_t m_pData = *reinterpret_cast<const uintptr_t*>(rel + 0x00);
    uint64_t rel_tag = *reinterpret_cast<const uint64_t*>(rel + 0x10);
    int32_t rel_cid = static_cast<int16_t>(rel_tag >> 32);
    if (!m_pData) return false;
    uintptr_t arr = *reinterpret_cast<const uintptr_t*>(m_pData + 0x128);
    int32_t cnt = *reinterpret_cast<const int32_t*>(m_pData + 0x134);
    if (!arr || cnt <= 0) return false;
    for (int32_t i = 0; i < cnt; ++i) {
        uintptr_t entry = arr + static_cast<size_t>(i) * 16ULL;
        if (*reinterpret_cast<const int32_t*>(entry) == rel_cid) {
            uintptr_t subj_obj = *reinterpret_cast<const uintptr_t*>(entry + 0x08);
            if (!subj_obj) return false;
            uintptr_t subj_type = *reinterpret_cast<const uintptr_t*>(subj_obj + 0x40);
            return subj_type && (*reinterpret_cast<const uint8_t*>(subj_type + 0x121) != 0);
        }
    }
    return false;
}

inline int16_t GetTopOverlordCidMemo(uintptr_t other, int16_t ocid) {
    if (g_ov_seen_epoch[ocid] == g_ov_epoch) {
        return g_ov_top_cid[ocid];
    }
    uint64_t out_tag = 0;
    g_fn_top_overlord(reinterpret_cast<void*>(other), &out_tag, 1);
    int16_t tcid = static_cast<int16_t>(out_tag >> 32);
    g_ov_seen_epoch[ocid] = g_ov_epoch;
    g_ov_top_cid[ocid] = tcid;
    return tcid;
}

inline void TryMarkBit6ForProv(uintptr_t prov, int16_t this_cid, void* this_cap,
                               const uintptr_t* countries, int32_t ctry_cnt) {
    uint64_t owner_tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
    int16_t ocid = static_cast<int16_t>(owner_tag >> 32);
    if (ocid <= 0 || ocid >= ctry_cnt || ocid == this_cid) return;
    if ((g_rk_bits[ocid] & 0x40) != 0) return;

    uintptr_t other = countries[ocid];
    if (!other) return;
    if (*reinterpret_cast<const int32_t*>(other + 0x1344) <= 0) return;

    if (GetTopOverlordCidMemo(other, ocid) == this_cid) return;

    uint64_t other_tag = *reinterpret_cast<const uint64_t*>(other + 0x20);
    uint8_t other_type = static_cast<uint8_t>((other_tag >> 48) & 0xFF);
    if (other_type != 1) {
        void* other_cap = *reinterpret_cast<void* const*>(other + 0x14B0);
        if (!other_cap || !g_fn_same_cont_dist(reinterpret_cast<void*>(prov), other_cap, 1)) {
            return;
        }
    }
    if (!this_cap || !g_fn_same_cont_dist(reinterpret_cast<void*>(prov), this_cap, 1)) {
        return;
    }

    g_rk_bits[ocid] |= 0x40;
}

inline bool MarkDipArrayBit7(uintptr_t arr_ptr, int32_t cnt, int32_t ctry_cnt) {
    if (!arr_ptr || cnt <= 0) return true;
    if (cnt > 4096) return false;
    for (int32_t i = 0; i < cnt; ++i) {
        int32_t cid = *reinterpret_cast<const int32_t*>(arr_ptr + static_cast<size_t>(i) * 16ULL);
        if (cid >= 0 && cid < ctry_cnt) {
            g_rk_bits[cid] |= 0x80;
        }
    }
    return true;
}

__forceinline void FillRkActiveSlot(RkActiveSlot& sl, uintptr_t c, int32_t ctry_cnt) {
    sl.ctry = c;
    if (!c) {
        sl.ocid = -1;
        sl.rel_base = 0;
        sl.skip_flag = 1u;
        return;
    }
    const uint64_t otag = *reinterpret_cast<const uint64_t*>(c + 0x20);
    const int32_t ocid  = static_cast<int32_t>(static_cast<int16_t>(otag >> 32));
    const uint8_t otype = static_cast<uint8_t>((otag >> 48) & 0xFF);
    const bool skip = (((otag >> 56) & 0xFF) == 0) || (otype == 7) ||
                      (ocid == g_rk_excl0) || (ocid == g_rk_excl1) || (ocid == g_rk_excl2) ||
                      (ocid < 0) || (ocid >= ctry_cnt);
    sl.ocid      = ocid;
    sl.rel_base  = *reinterpret_cast<const uintptr_t*>(c + 0x1510);
    sl.skip_flag = skip ? 1u : 0u;
}

bool PrepareRkBits(uintptr_t self_c) {
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!gs || !cmgr) return false;
    if (*reinterpret_cast<const uint8_t*>(gs + 0x7485) != 0) return false;

    uintptr_t ctry_arr_ptr = *reinterpret_cast<const uintptr_t*>(cmgr + eu4::OFF_CountryMgr_Array);
    int32_t   ctry_cnt     = *reinterpret_cast<const int32_t*>(cmgr + eu4::OFF_CountryMgr_Array + 0x0C);
    if (!ctry_arr_ptr || ctry_cnt <= 0 || ctry_cnt > static_cast<int32_t>(kMaxCids)) {
        LogRkFallbackOnce("ctry_cnt", ctry_cnt, 0, -1, 0);
        return false;
    }

    if (!EnsureStaticMap(gs)) {
        LogRkFallbackOnce("static_map", ctry_cnt, 0, -1, 0);
        return false;
    }
    if (!EnsureReligIndex(gs, ctry_arr_ptr, ctry_cnt)) {
        if (g_relig_overflow) LogRkFallbackOnce("relig_ovf", ctry_cnt, 0, -1, 0);
        return false;
    }

    uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    uintptr_t active_ptr = *reinterpret_cast<const uintptr_t*>(gs + 0x1D08);
    int32_t   active_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
    if (!prov_base || !active_ptr || active_cnt <= 0) {
        return false;
    }

    auto* countries = reinterpret_cast<const uintptr_t*>(ctry_arr_ptr);
    auto* active    = reinterpret_cast<const uintptr_t*>(active_ptr);

    uint64_t this_tag = *reinterpret_cast<const uint64_t*>(self_c + 0x20);
    int16_t  this_cid = static_cast<int16_t>(this_tag >> 32);
    if (this_cid <= 0 || this_cid >= ctry_cnt) {
        if (this_cid != 0) LogRkFallbackOnce("this_cid", ctry_cnt, active_cnt, this_cid, 0);
        return false;
    }

    uintptr_t this_relig = *reinterpret_cast<const uintptr_t*>(self_c + 0x1228);
    uintptr_t this_rg    = this_relig ? *reinterpret_cast<const uintptr_t*>(this_relig + 0x88) : 0;
    int32_t   this_rg_idx = GetReligGroupIdx(this_rg);
    if (g_relig_overflow) {
        LogRkFallbackOnce("this_relig_ovf", ctry_cnt, active_cnt, this_cid, 0);
        return false;
    }
    const int32_t cur_date   = *reinterpret_cast<const int32_t*>(gs + 0x1DD0);
    const int32_t start_date = *reinterpret_cast<const int32_t*>(gs + 0x1DD4);

    if (cur_date != g_rk_last_owned_check_date || g_cfg.verify_rk) {
        bool any_changed = false;
        for (int32_t i = 0; i < active_cnt; ++i) {
            uintptr_t c = active[i];
            if (!c) continue;
            uint64_t tag = *reinterpret_cast<const uint64_t*>(c + 0x20);
            int16_t cid = static_cast<int16_t>(tag >> 32);
            if (cid >= 0 && cid < ctry_cnt) {
                int32_t owned_n = *reinterpret_cast<const int32_t*>(c + 0x1344);
                if (owned_n != g_ctry_owned_cnt[cid]) {
                    any_changed = true;
                    break;
                }
            }
        }
        g_rk_last_owned_check_date = cur_date;
        if (any_changed) {
            g_relig_ring.full_rebuild.store(1u, std::memory_order_release);
            g_cc_ring.full_rebuild.store(1u, std::memory_order_release);
            g_relig_dirty.store(true, std::memory_order_relaxed);
            g_cc_dirty.store(true, std::memory_order_relaxed);
            if (!EnsureReligIndex(gs, ctry_arr_ptr, ctry_cnt)) {
                if (g_relig_overflow) LogRkFallbackOnce("loop_relig_ovf", ctry_cnt, active_cnt, this_cid, 1);
                return false;
            }
            this_rg_idx = GetReligGroupIdx(this_rg);
            if (g_relig_overflow) {
                LogRkFallbackOnce("this_relig_ovf2", ctry_cnt, active_cnt, this_cid, 1);
                return false;
            }
        }
    }

    memset(g_rk_bits, 0, static_cast<size_t>(ctry_cnt));

    if (this_rg_idx >= 0 && static_cast<uint32_t>(this_rg_idx) < kMaxReligGroups) {
        const auto& rg_vec = g_rg_cids[static_cast<uint32_t>(this_rg_idx)];
        for (int16_t c : rg_vec) {
            g_rk_bits[c] = 0x10;
        }
    }

    constexpr uint32_t kMaxSrcCountries = 1024;
    uintptr_t src_countries[kMaxSrcCountries];
    uint32_t  src_cnt = 0;
    src_countries[src_cnt++] = self_c;

    uintptr_t rel_arr_self = *reinterpret_cast<const uintptr_t*>(self_c + 0x1510);
    uintptr_t mpdata_self  = rel_arr_self ? *reinterpret_cast<const uintptr_t*>(rel_arr_self) : 0;
    bool subj_fast_ok = false;
    if (mpdata_self) {
        int32_t scnt = *reinterpret_cast<const int32_t*>(mpdata_self + 0x134);
        uintptr_t sarr = *reinterpret_cast<const uintptr_t*>(mpdata_self + 0x128);
        if (scnt == 0) {
            subj_fast_ok = true;
        } else if (scnt > 0 && scnt <= 4096 && sarr) {
            subj_fast_ok = true;
            for (int32_t i = 0; i < scnt; ++i) {
                int32_t cid = *reinterpret_cast<const int32_t*>(sarr + static_cast<size_t>(i) * 16ULL);
                if (cid < 0 || cid >= ctry_cnt) continue;
                uintptr_t c = countries[cid];
                if (!c || *reinterpret_cast<const uint8_t*>(c + 0x18F7) == 0) continue;
                uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(c + 0x18F0);
                if (static_cast<int16_t>(ov_tag >> 32) == this_cid && SubjectTypeHasFlag121(c)) {
                    if (src_cnt < kMaxSrcCountries) {
                        src_countries[src_cnt++] = c;
                    } else {
                        LogRkFallbackOnce("src_cnt", ctry_cnt, active_cnt, this_cid, src_cnt);
                        return false;
                    }
                }
            }
        }
    }
    if (!subj_fast_ok) {
        for (int32_t i = 0; i < active_cnt; ++i) {
            uintptr_t c = active[i];
            if (!c) continue;
            if (*reinterpret_cast<const uint8_t*>(c + 0x18F7) != 0) {
                uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(c + 0x18F0);
                if (static_cast<int16_t>(ov_tag >> 32) == this_cid && SubjectTypeHasFlag121(c)) {
                    if (src_cnt < kMaxSrcCountries) {
                        src_countries[src_cnt++] = c;
                    } else {
                        LogRkFallbackOnce("src_cnt", ctry_cnt, active_cnt, this_cid, src_cnt);
                        return false;
                    }
                }
            }
        }
    }

    EnsureCoreClaimIndex(gs, ctry_arr_ptr, ctry_cnt);
    for (const auto& t : g_core_targets[this_cid]) {
        g_rk_bits[t.ocid] |= 0x08;
    }
    for (const auto& t : g_claim_targets[this_cid]) {
        g_rk_bits[t.ocid] |= 0x04;
    }

    if (++g_ov_epoch == 0) {
        memset(g_ov_seen_epoch, 0, sizeof(g_ov_seen_epoch));
        g_ov_epoch = 1;
    }
    void* this_cap = *reinterpret_cast<void* const*>(self_c + 0x14B0);

    for (uint32_t si = 0; si < src_cnt; ++si) {
        uintptr_t sc = src_countries[si];
        auto* pids = *reinterpret_cast<const int32_t* const*>(sc + 0x1338);
        int32_t n = *reinterpret_cast<const int32_t*>(sc + 0x1344);
        if (!pids || n <= 0) continue;

        for (int32_t k = 0; k < n; ++k) {
            int32_t nb_pid = pids[k];
            if (nb_pid <= 0 || nb_pid >= g_max_pid) continue;
            uint32_t rb = g_rev_adj_off[static_cast<size_t>(nb_pid)];
            uint32_t re = g_rev_adj_off[static_cast<size_t>(nb_pid) + 1];
            int32_t prev_p = -1;
            for (uint32_t ei = rb; ei < re; ++ei) {
                int32_t pid = g_rev_adj_dst[ei];
                if (pid == prev_p) continue;
                prev_p = pid;
                uintptr_t prov = prov_base + static_cast<size_t>(pid) * eu4::OFF_Province_Stride;
                TryMarkBit6ForProv(prov, this_cid, this_cap, countries, ctry_cnt);
            }
        }
    }

    uintptr_t f30 = *reinterpret_cast<const uintptr_t*>(self_c + 0xF30);
    uintptr_t relig_opt = f30 ? *reinterpret_cast<const uintptr_t*>(f30 + 0x578) : 0;
    if (relig_opt && !g_col_buckets.empty()) {
        void* tord_obj = g_fn_get_tordesillas(reinterpret_cast<void*>(relig_opt));
        if (tord_obj) {
            auto* tord_arr = *reinterpret_cast<const uint64_t* const*>(reinterpret_cast<uintptr_t>(tord_obj) + 0x78);
            if (tord_arr) {
                for (const auto& bucket : g_col_buckets) {
                    const uint64_t ttag = tord_arr[bucket.cr_idx];
                    if ((ttag >> 56) != 0ULL && static_cast<int16_t>(ttag >> 32) == this_cid) {
                        for (int32_t pid : bucket.pids) {
                            uintptr_t prov = prov_base + static_cast<size_t>(pid) * eu4::OFF_Province_Stride;
                            TryMarkBit6ForProv(prov, this_cid, this_cap, countries, ctry_cnt);
                        }
                    }
                }
            }
        }
    }

    g_rk_outer_ok = 0;
    if (g_rk_outer_installed && !g_cfg.verify_rk) {
        uintptr_t mpdata  = mpdata_self;
        uintptr_t obj1948 = *reinterpret_cast<const uintptr_t*>(self_c + 0x1948);
        bool f_2c6370 = g_fn_rk_2c6370(reinterpret_cast<void*>(self_c));
        bool f_1948 = true;
        if (obj1948) {
            auto* vtbl = *reinterpret_cast<void* const* const*>(obj1948);
            auto vfn40 = reinterpret_cast<FnBoolPtr1>(vtbl[0x40 / 8]);
            f_1948 = vfn40(reinterpret_cast<void*>(obj1948));
        }
        if (mpdata && !f_2c6370 && !f_1948) {
            bool dip_ok = true;
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x15C0), *reinterpret_cast<const int32_t*>(self_c + 0x15CC), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1608), *reinterpret_cast<const int32_t*>(self_c + 0x1614), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1590), *reinterpret_cast<const int32_t*>(self_c + 0x159C), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1578), *reinterpret_cast<const int32_t*>(self_c + 0x1584), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x17A0), *reinterpret_cast<const int32_t*>(self_c + 0x17AC), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1668), *reinterpret_cast<const int32_t*>(self_c + 0x1674), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1560), *reinterpret_cast<const int32_t*>(self_c + 0x156C), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1728), *reinterpret_cast<const int32_t*>(self_c + 0x1734), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(self_c + 0x1740), *reinterpret_cast<const int32_t*>(self_c + 0x174C), ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(mpdata + 0x1A0),  *reinterpret_cast<const int32_t*>(mpdata + 0x1AC),  ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(mpdata + 0x1B8),  *reinterpret_cast<const int32_t*>(mpdata + 0x1C4),  ctry_cnt);
            dip_ok &= MarkDipArrayBit7(*reinterpret_cast<const uintptr_t*>(mpdata + 0x128),  *reinterpret_cast<const int32_t*>(mpdata + 0x134),  ctry_cnt);
            if (dip_ok) {
                const uintptr_t* act_beg = active;
                const uintptr_t* act_end = active + static_cast<size_t>(active_cnt);
                const uint64_t cur_rgen = g_relig_gen.load(std::memory_order_acquire);
                if (cur_date != g_rk_slots_date ||
                    act_beg != g_rk_slots_beg ||
                    act_end != g_rk_slots_end ||
                    ctry_cnt != g_rk_slots_ctry_cnt ||
                    cur_rgen != g_rk_slots_relig_gen) {
                    g_rk_excl0 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0);
                    g_rk_excl1 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1);
                    g_rk_excl2 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);
                    g_rk_slots.resize(static_cast<size_t>(active_cnt));
                    for (int32_t i = 0; i < active_cnt; ++i) {
                        FillRkActiveSlot(g_rk_slots[static_cast<size_t>(i)], active[i], ctry_cnt);
                    }
                    g_rk_slots_date      = cur_date;
                    g_rk_slots_beg       = act_beg;
                    g_rk_slots_end       = act_end;
                    g_rk_slots_ctry_cnt  = ctry_cnt;
                    g_rk_slots_relig_gen = cur_rgen;
                }
                g_rk_cur_active_beg  = act_beg;
                g_rk_cur_active_end  = act_end;
                g_rk_cur_countries   = countries;
                g_rk_cur_ctry_cnt    = ctry_cnt;
                g_rk_expected_mpdata = mpdata;
                g_rk_start_date      = start_date;
                g_rk_cur_date        = cur_date;
                g_rk_outer_ok = 1;
                ++g_rk_outer_prepared;
            }
        }
    }

    return true;
}

const uintptr_t* __fastcall RkOuterFastSweep(uintptr_t self_c, const uintptr_t* cur, const uintptr_t* end) {
    if (!g_rk_saw_outer_this_call) {
        g_rk_saw_outer_this_call = true;
        if (g_rk_cur_q1 != 0) {
            LARGE_INTEGER qs0{};
            QueryPerformanceCounter(&qs0);
            g_rk_pre_outer_qpc += (qs0.QuadPart - g_rk_cur_q1);
        }
    }

    const uintptr_t* act_beg = g_rk_cur_active_beg;
    if (!self_c || !act_beg || cur < act_beg || cur >= end || end != g_rk_cur_active_end) {
        ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
        return cur;
    }

    const size_t total = static_cast<size_t>(end - act_beg);
    if (total != g_rk_slots.size()) {
        ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
        return cur;
    }

    const uintptr_t self_rel_base = *reinterpret_cast<const uintptr_t*>(self_c + 0x1510);
    auto* bitvec = *reinterpret_cast<uint32_t* const*>(self_c + 0x1B50);
    const uint8_t* rk_bits = g_rk_bits_ptr;
    if (!self_rel_base || !bitvec || !rk_bits) {
        ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
        return cur;
    }

    const uint64_t self_tag  = *reinterpret_cast<const uint64_t*>(self_c + 0x20);
    const int32_t  this_cid  = static_cast<int32_t>(static_cast<int16_t>(self_tag >> 32));
    const int32_t  ctry_cnt  = g_rk_cur_ctry_cnt;
    if (this_cid < 0 || this_cid >= ctry_cnt) {
        ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
        return cur;
    }

    const size_t    this_off        = static_cast<size_t>(this_cid) * 72ULL;
    const uintptr_t expected_mpdata = g_rk_expected_mpdata;
    const int32_t   start_date      = g_rk_start_date;
    const int32_t   cur_date        = g_rk_cur_date;
    const bool      self_289b       = (*reinterpret_cast<const uint8_t*>(self_c + 0x289B) != 0);
    const int32_t   self_mp_134     = *reinterpret_cast<const int32_t*>(expected_mpdata + 0x134);
    const int16_t   self_ov_cid     = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(self_c + 0x18F0)) >> 32);

    bool self_is_ai = false;
    if (const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState)) {
        const auto* d_beg = *reinterpret_cast<const int32_t* const*>(gs + 0x1D48);
        const auto* d_end = *reinterpret_cast<const int32_t* const*>(gs + 0x1D50);
        const int32_t d_cnt = (d_beg && d_end >= d_beg) ? static_cast<int32_t>(d_end - d_beg) : 0;
        if (d_cnt > 0 && this_cid >= 0 && this_cid < d_cnt && d_beg[this_cid] == 0) {
            self_is_ai = true;
        }
    }

    RkActiveSlot* slots = g_rk_slots.data();
    size_t idx = static_cast<size_t>(cur - act_beg);
    constexpr size_t kPfDist = 16;

    uint64_t fast_done = 0;
    for (; idx < total; ++idx) {
        const uintptr_t other = act_beg[idx];
        RkActiveSlot& sl = slots[idx];
        if (sl.ctry != other) {
            FillRkActiveSlot(sl, other, ctry_cnt);
        }

        const int32_t ocid = sl.ocid;
        if (sl.skip_flag || ocid == this_cid) {
            if (!other || ocid < 0 || ocid >= ctry_cnt) {
                ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
                break;
            }
            const uint64_t otag = *reinterpret_cast<const uint64_t*>(other + 0x20);
            const bool bit_val = g_fn_check_35a470(reinterpret_cast<void*>(self_c), reinterpret_cast<void*>(other), otag, nullptr);
            const uint32_t bw_idx = static_cast<uint32_t>(ocid) >> 5;
            const uint32_t bmask  = 1u << (static_cast<uint32_t>(ocid) & 31u);
            if (bit_val) {
                if ((bitvec[bw_idx] & bmask) == 0) bitvec[bw_idx] |= bmask;
            } else {
                if ((bitvec[bw_idx] & bmask) != 0) bitvec[bw_idx] &= ~bmask;
            }
            ++fast_done;
            continue;
        }
        if (!sl.rel_base) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[0];
            break;
        }

        const uint8_t bits = rk_bits[ocid];
        if (bits & 0x80u) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[1];
            break;
        }

        const uintptr_t r13 = self_rel_base + static_cast<size_t>(ocid) * 72ULL;
        if (*reinterpret_cast<const uintptr_t*>(r13 + 0x00) != expected_mpdata) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[2];
            break;
        }
        if ((*reinterpret_cast<const uint8_t*>(r13 + 0x46) & 0x02u) != 0) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[3];
            break;
        }
        const bool r13_push1950 = (*reinterpret_cast<const int16_t*>(r13 + 0x18) >= 100);
        if ((r13_push1950 && !g_fn_clist_push_tag) ||
            (!self_is_ai && *reinterpret_cast<const uint8_t*>(r13 + 0x25) != 0)) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[4];
            break;
        }
        const bool set_2883 = (*reinterpret_cast<const int32_t*>(r13 + 0x38) >= 43817520);
        const uint8_t old45 = *reinterpret_cast<const uint8_t*>(r13 + 0x45);
        const int32_t tdate = *reinterpret_cast<const int32_t*>(r13 + 0x34);
        const bool need_truce = ((old45 & 0x01u) != 0u) || (tdate > start_date && tdate <= cur_date);
        if (need_truce && !g_fn_rel_update_truce) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[4];
            break;
        }

        if (((old45 ^ bits) & 0x04u) != 0u) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[5];
            break;
        }

        const size_t pf_i = idx + kPfDist;
        if (pf_i < total) {
            const RkActiveSlot& ps = slots[pf_i];
            if (!ps.skip_flag && ps.rel_base) {
                _mm_prefetch(reinterpret_cast<const char*>(ps.rel_base + this_off), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(ps.ctry + 0x17A0), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(ps.ctry + 0x18F0), _MM_HINT_T0);
            }
        }

        const uintptr_t other_rel = sl.rel_base + this_off;
        const bool or_push1968 = (*reinterpret_cast<const int16_t*>(other_rel + 0x18) >= 100);
        if ((or_push1968 && !g_fn_clist_push_tag) ||
            (*reinterpret_cast<const uint8_t*>(other_rel + 0x46) & 0x02u) != 0) {
            ++g_rk_sweep_fbk; ++g_rk_fbk_r[6];
            break;
        }

        const int32_t cnt_17ac = *reinterpret_cast<const int32_t*>(other + 0x17AC);
        if (cnt_17ac != 0) {
            const uintptr_t arr_17a0 = *reinterpret_cast<const uintptr_t*>(other + 0x17A0);
            if (!arr_17a0 || cnt_17ac < 0 || cnt_17ac > 64) {
                ++g_rk_sweep_fbk; ++g_rk_fbk_r[7];
                break;
            }
            bool found_self = false;
            for (int32_t k = 0; k < cnt_17ac; ++k) {
                if (*reinterpret_cast<const int32_t*>(arr_17a0 + static_cast<size_t>(k) * 16ULL) == this_cid) {
                    found_self = true;
                    break;
                }
            }
            if (found_self) {
                ++g_rk_sweep_fbk; ++g_rk_fbk_r[7];
                break;
            }
        }

        if (r13_push1950 || or_push1968) {
            const uint64_t otag = *reinterpret_cast<const uint64_t*>(other + 0x20);
            if (r13_push1950) g_fn_clist_push_tag(reinterpret_cast<void*>(self_c + 0x1950), &otag);
            if (or_push1968)  g_fn_clist_push_tag(reinterpret_cast<void*>(self_c + 0x1968), &otag);
        }
        if (set_2883 && *reinterpret_cast<const uint8_t*>(self_c + 0x2883) == 0u) {
            *reinterpret_cast<uint8_t*>(self_c + 0x2883) = 1u;
        }
        if (*reinterpret_cast<const int16_t*>(r13 + 0x1C) != 0) {
            *reinterpret_cast<int16_t*>(r13 + 0x1C) = 0;
        }
        if (need_truce) {
            const uint8_t masked45 = static_cast<uint8_t>(old45 & 0x5Fu);
            if (masked45 != old45) {
                *reinterpret_cast<uint8_t*>(r13 + 0x45) = masked45;
            }
            g_fn_rel_update_truce(reinterpret_cast<void*>(r13));
            const uint8_t post45  = *reinterpret_cast<const uint8_t*>(r13 + 0x45);
            const uint8_t final45 = static_cast<uint8_t>((post45 & 0x03u) | (bits & 0x5Cu));
            if (final45 != post45) {
                *reinterpret_cast<uint8_t*>(r13 + 0x45) = final45;
            }
        } else {
            const uint8_t new45 = static_cast<uint8_t>((old45 & 0x03u) | (bits & 0x5Cu));
            if (new45 != old45) {
                *reinterpret_cast<uint8_t*>(r13 + 0x45) = new45;
            }
        }

        bool bit_val = false;
        if (self_289b || self_mp_134 != 0) {
            const uint64_t otag = *reinterpret_cast<const uint64_t*>(other + 0x20);
            bit_val = g_fn_check_35a470(reinterpret_cast<void*>(self_c), reinterpret_cast<void*>(other), otag, nullptr);
        } else {
            const uint64_t other_ov_tag = *reinterpret_cast<const uint64_t*>(other + 0x18F0);
            if ((other_ov_tag >> 56) != 0) {
                const int16_t other_ov_cid = static_cast<int16_t>(other_ov_tag >> 32);
                bool provably_zero = false;
                if (other_ov_cid != self_ov_cid) {
                    const uint8_t self_has_ov = *reinterpret_cast<const uint8_t*>(self_c + 0x18F7);
                    if (self_mp_134 == 0 && self_has_ov == 0u) {
                        provably_zero = true;
                    } else if (other_ov_cid >= 0 && other_ov_cid < ctry_cnt &&
                               (rk_bits[other_ov_cid] & 0x80u) == 0 && g_rk_cur_countries) {
                        uintptr_t ov_c = g_rk_cur_countries[other_ov_cid];
                        if (ov_c && *reinterpret_cast<const uint8_t*>(ov_c + 0x18F7) == 0) {
                            provably_zero = true;
                        }
                    }
                }
                if (!provably_zero) {
                    const uint64_t otag = *reinterpret_cast<const uint64_t*>(other + 0x20);
                    bit_val = g_fn_check_35a470(reinterpret_cast<void*>(self_c), reinterpret_cast<void*>(other), otag, nullptr);
                }
            }
        }

        const uint32_t bw_idx = static_cast<uint32_t>(ocid) >> 5;
        const uint32_t bmask  = 1u << (static_cast<uint32_t>(ocid) & 31u);
        if (bit_val) {
            if ((bitvec[bw_idx] & bmask) == 0) bitvec[bw_idx] |= bmask;
        } else {
            if ((bitvec[bw_idx] & bmask) != 0) bitvec[bw_idx] &= ~bmask;
        }
        ++fast_done;
    }

    g_rk_sweep_fast += fast_done;
    return act_beg + idx;
}

void __fastcall DetourRefreshKnowledge(void* ctry, void* a2, uint64_t a3, uint64_t a4) {
    if (tl_evopt_rk_ctry != nullptr && ctry == tl_evopt_rk_ctry && a2 == tl_evopt_rk_reason) {
        tl_evopt_rk_ctry = nullptr;
        const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
        const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20)) >> 32);
        const uintptr_t gs = g_eu4_base ? *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState) : 0u;
        const int32_t cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : static_cast<int32_t>(0x80000000u);
        const uint64_t cur_ses   = eu4_simcache::GetSessionEpoch();
        const uint64_t cur_glob  = eu4_simcache::GetGlobalEpoch();
        const uint64_t cur_mil   = eu4_simcache::GetMilEpoch();
        const uint64_t cur_relig = g_relig_gen.load(std::memory_order_acquire);
        const uint64_t cur_cc    = g_prov_cc_seq.load(std::memory_order_acquire);
        const uint64_t cur_own   = eu4_simcache::GetProvOwnerEpoch();
        if (eu4::OFF_Ctry_RKDirty != 0u && cb[eu4::OFF_Ctry_RKDirty] == 0u &&
            gs != 0u && cid >= 0 && cid < static_cast<int16_t>(kMaxCids) &&
            g_rk_day_snap[cid].ses           == cur_ses &&
            g_rk_day_snap[cid].date          == cur_date &&
            g_rk_day_snap[cid].glob_ep       == cur_glob &&
            g_rk_day_snap[cid].mil_ep        == cur_mil &&
            g_rk_day_snap[cid].relig_gen     == cur_relig &&
            g_rk_day_snap[cid].prov_cc_seq   == cur_cc &&
            g_rk_day_snap[cid].prov_owner_ep == cur_own &&
            cur_own == tl_evopt_prov_ep &&
            static_cast<uint32_t>(cur_mil) == tl_evopt_mil_ep &&
            eu4_simcache::GetCountryModEpochForCid(cid) == tl_evopt_cmod_ep) {
            if (!g_cfg.verify_rk) {
                ++g_wn_evopt_rk_elided;
                return;
            }
        }
    }
    ++g_rk_calls;
    eu4_simcache::BeginMilAccessMutation();
    if (g_rk_depth > 0 || !ctry) {
        uint8_t* prev_ptr = g_rk_bits_ptr;
        uint8_t  prev_out = g_rk_outer_ok;
        g_rk_bits_ptr = nullptr;
        g_rk_outer_ok = 0;
        ++g_rk_depth;
        g_orig_rk(ctry, a2, a3, a4);
        --g_rk_depth;
        g_rk_bits_ptr = prev_ptr;
        g_rk_outer_ok = prev_out;
        eu4_simcache::EndMilAccessMutation();
        return;
    }

    ++g_rk_depth;
    {
        const uintptr_t cu = reinterpret_cast<uintptr_t>(ctry);
        g_rk_prior_ctry = cu;
        const auto* nb_beg = *reinterpret_cast<const uint64_t* const*>(cu + 0x1A90);
        const auto* nb_end = *reinterpret_cast<const uint64_t* const*>(cu + 0x1A98);
        const size_t nbc = (nb_beg && nb_end >= nb_beg) ? static_cast<size_t>(nb_end - nb_beg) : 0u;
        if (nbc <= kWmPriorNbMax) {
            g_rk_prior_nb_cnt = static_cast<uint32_t>(nbc);
            for (size_t k = 0; k < nbc; ++k) {
                g_rk_prior_nbs[k] = static_cast<int16_t>(nb_beg[k] >> 32);
            }
        } else {
            g_rk_prior_nb_cnt = kWmPriorNbMax + 1u;
        }
    }
    LARGE_INTEGER q0{}, q1{}, q2{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);
    bool ready = PrepareRkBits(reinterpret_cast<uintptr_t>(ctry));
    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_rk_prep_qpc += (q1.QuadPart - q0.QuadPart);
        g_rk_cur_q1 = q1.QuadPart;
    }
    g_rk_saw_outer_this_call = false;
    if (ready) {
        ++g_rk_fast_prepared;
        g_rk_active_tid = __readgsdword(0x48);
        g_rk_bits_ptr = g_rk_bits;
    } else {
        ++g_rk_fallbacks;
        g_rk_bits_ptr = nullptr;
        g_rk_outer_ok = 0;
    }

    g_orig_rk(ctry, a2, a3, a4);
    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q2);
        const int64_t rk_dt = q2.QuadPart - q0.QuadPart;
        g_rk_total_qpc += rk_dt;
        if (eu4_simcache::IsInMonCtrySer()) eu4_simcache::RecordMonCtryRkQpc(rk_dt);
    }

    g_rk_bits_ptr = nullptr;
    g_rk_outer_ok = 0;
    --g_rk_depth;
    eu4_simcache::EndMilAccessMutation();

    // Record same-day RK snapshot AFTER EndMilAccessMutation() so mil_ep matches settled post-RK state.
    if (ctry && g_eu4_base) {
        const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
        const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20)) >> 32);
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        if (gs && cid >= 0 && cid < static_cast<int16_t>(kMaxCids)) {
            RkDaySnap& sn   = g_rk_day_snap[cid];
            sn.ses           = eu4_simcache::GetSessionEpoch();
            sn.date          = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
            sn.glob_ep       = eu4_simcache::GetGlobalEpoch();
            sn.mil_ep        = eu4_simcache::GetMilEpoch();
            sn.relig_gen     = g_relig_gen.load(std::memory_order_acquire);
            sn.prov_cc_seq   = g_prov_cc_seq.load(std::memory_order_acquire);
            sn.prov_owner_ep = eu4_simcache::GetProvOwnerEpoch();
        }
    }
}

void __fastcall VerifyRkBitsCb(uintptr_t self_c, int16_t other_cid, uint8_t native_mask) {
    if (!g_rk_bits_ptr || other_cid < 0 || other_cid >= static_cast<int16_t>(kMaxCids)) return;
    ++g_verified_pairs;
    uint8_t pred_mask = g_rk_bits[other_cid] & 0x7F;
    if (pred_mask != native_mask) {
        ++g_verify_mismatches;
        if (g_mismatch_logged < 32) {
            ++g_mismatch_logged;
            int16_t this_cid = self_c ? static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(self_c + 0x20)) >> 32) : -1;
            char buf[220];
            sprintf_s(buf, "[RK_VERIFY MISMATCH #%u] this_cid=%d other_cid=%d pred=0x%02X native=0x%02X (diff=0x%02X: b4=%d/%d b3=%d/%d b2=%d/%d b6=%d/%d)",
                      g_mismatch_logged, static_cast<int>(this_cid), static_cast<int>(other_cid),
                      static_cast<unsigned>(pred_mask), static_cast<unsigned>(native_mask),
                      static_cast<unsigned>(pred_mask ^ native_mask),
                      (pred_mask >> 4) & 1, (native_mask >> 4) & 1,
                      (pred_mask >> 3) & 1, (native_mask >> 3) & 1,
                      (pred_mask >> 2) & 1, (native_mask >> 2) & 1,
                      (pred_mask >> 6) & 1, (native_mask >> 6) & 1);
            AppendLog(buf);
        }
    }
}

bool PrepareHarmTable(uintptr_t gs, uintptr_t this_ctry, int16_t this_cid) {
    uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    int32_t pv_cnt = g_static_pv_cnt;
    if (!prov_base || pv_cnt <= 1) return false;

    if (!g_harm_world_valid || g_relig_dirty.load(std::memory_order_acquire)) {
        g_harm_world_n = 0;
        g_harm_world_overflow = false;
        for (int32_t i = 1; i < pv_cnt; ++i) {
            uintptr_t p = prov_base + static_cast<size_t>(i) * eu4::OFF_Province_Stride;
            uintptr_t relig = *reinterpret_cast<const uintptr_t*>(p + 0x440);
            if (!relig) continue;
            uint32_t idx = 0;
            for (; idx < g_harm_world_n; ++idx) {
                if (g_harm_world_religs[idx] == relig) {
                    ++g_harm_world_cnts[idx];
                    break;
                }
            }
            if (idx == g_harm_world_n) {
                if (g_harm_world_n >= kMaxHarmReligs) {
                    g_harm_world_overflow = true;
                    g_harm_world_valid = true;
                    return false;
                }
                g_harm_world_religs[g_harm_world_n] = relig;
                g_harm_world_cnts[g_harm_world_n] = 1;
                ++g_harm_world_n;
            }
        }
        g_harm_world_valid = true;
    }
    if (g_harm_world_overflow) return false;

    uint32_t n = g_harm_world_n;
    for (uint32_t i = 0; i < n; ++i) {
        g_harm_religs[i] = g_harm_world_religs[i];
        g_harm_cnts[i] = g_harm_world_cnts[i];
    }
    auto* pids = *reinterpret_cast<const int32_t* const*>(this_ctry + 0x1338);
    int32_t owned_n = *reinterpret_cast<const int32_t*>(this_ctry + 0x1344);
    if (pids && owned_n > 0) {
        for (int32_t k = 0; k < owned_n; ++k) {
            int32_t pid = pids[k];
            if (pid < 1 || pid >= pv_cnt) continue;
            uintptr_t p = prov_base + static_cast<size_t>(pid) * eu4::OFF_Province_Stride;

            if (static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(p + 0x468)) >> 32) != this_cid) continue;
            uintptr_t relig = *reinterpret_cast<const uintptr_t*>(p + 0x440);
            if (!relig) continue;
            for (uint32_t i = 0; i < n; ++i) {
                if (g_harm_religs[i] == relig) {
                    --g_harm_cnts[i];
                    break;
                }
            }
        }
    }
    for (uint32_t i = 0; i < n; ++i) {
        g_harm_cnts[i] *= 1000;
    }
    g_harm_n = n;
    return true;
}

void __fastcall DetourAiCalcProvVal(void* ai_void) {
    if (!ai_void || g_pv_in_use.exchange(true, std::memory_order_acq_rel)) {
        g_orig_ai_pv(ai_void);
        eu4_simcache::NotifyAiProvDesireMutated();
        return;
    }
    struct PvReleaseGuard {
        ~PvReleaseGuard() {
            g_harm_active = 0;
            g_harm_ctry = 0;
            eu4_simcache::NotifyAiProvDesireMutated();
            g_pv_in_use.store(false, std::memory_order_release);
        }
    } pv_guard;
    ++g_pv_calls;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!gs || !cmgr || !EnsureStaticMap(gs)) {
        g_orig_ai_pv(ai_void);
        return;
    }

    uintptr_t ctry_arr_ptr = *reinterpret_cast<const uintptr_t*>(cmgr + eu4::OFF_CountryMgr_Array);
    int32_t   ctry_cnt     = *reinterpret_cast<const int32_t*>(cmgr + eu4::OFF_CountryMgr_Array + 0x0C);
    uintptr_t ai = reinterpret_cast<uintptr_t>(ai_void);
    uint64_t this_tag = *reinterpret_cast<const uint64_t*>(ai + 0x1C);
    int16_t  this_cid = static_cast<int16_t>(this_tag >> 32);
    if (!ctry_arr_ptr || this_cid < 0 || this_cid >= ctry_cnt) {
        g_orig_ai_pv(ai_void);
        return;
    }
    auto* countries = reinterpret_cast<const uintptr_t*>(ctry_arr_ptr);
    uintptr_t this_ctry = countries[this_cid];
    if (!this_ctry) {
        g_orig_ai_pv(ai_void);
        return;
    }

    LARGE_INTEGER q0{}, q1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    g_pv_total_provs += static_cast<uint64_t>(g_static_pv_cnt);
    g_pv_after_static += static_cast<uint64_t>(g_valid_land_prov.size());

    auto* d_beg = *reinterpret_cast<const int32_t* const*>(gs + 0x1D48);
    auto* d_end = *reinterpret_cast<const int32_t* const*>(gs + 0x1D50);
    int32_t d_cnt = (d_beg && d_end >= d_beg) ? static_cast<int32_t>(d_end - d_beg) : 0;
    bool special_187ce4 = (d_cnt == 0 || (this_cid < d_cnt && d_beg[this_cid] != 0)) &&
                          g_fn_check_dlc(reinterpret_cast<const uint8_t*>(g_eu4_base + eu4::RVA_g_DlcFlag_187CE4));
    bool ctry_all_zero = !special_187ce4 &&
                         g_fn_ctry_40a790(reinterpret_cast<void*>(this_ctry)) &&
                         !g_fn_ai_099e40(ai_void);

    auto verify_skipped_provs = [&](const uint8_t* kept_mask, const char* reason_lbl) {
        auto* all_vec = reinterpret_cast<void* const*>(g_static_pv_beg);
        for (int32_t i = 0; i < g_static_pv_cnt; ++i) {
            if ((kept_mask && kept_mask[static_cast<size_t>(i)]) || !all_vec[i]) continue;
            ++g_pv_verified;
            int32_t v = g_fn_ai_calc_one(ai_void, all_vec[i]);
            if (v > 0) {
                ++g_pv_mismatches;
                if (g_pv_mismatch_logged < 16) {
                    ++g_pv_mismatch_logged;
                    char buf[180];
                    sprintf_s(buf, "[AI_PV_VERIFY MISMATCH #%u] %s: cid=%d idx=%d val=%d",
                              g_pv_mismatch_logged, reason_lbl, static_cast<int>(this_cid), i, v);
                    AppendLog(buf);
                }
            }
        }
    };

    if (ctry_all_zero) {
        ++g_pv_early_ctry_skips;
        if (g_cfg.verify_rk && (g_pv_calls & 15ULL) == 0) {
            verify_skipped_provs(nullptr, "ctry_all_zero failed");
        }
        if (g_cfg.log_bench) {
            QueryPerformanceCounter(&q1);
            g_pv_total_qpc += (q1.QuadPart - q0.QuadPart);
        }
        return;
    }

    bool harm_ready = false;
    void* gov = g_fn_get_gov(reinterpret_cast<void*>(this_ctry));
    void* hobj = gov ? g_fn_harm_7b30d0(gov) : nullptr;
    if (hobj && *reinterpret_cast<const int32_t*>(reinterpret_cast<uintptr_t>(hobj) + 0x14) != 0) {
        ++g_pv_harm_calls;
        if (g_harm_stub_installed && PrepareHarmTable(gs, this_ctry, this_cid)) {
            if (g_cfg.verify_rk) {

                uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
                for (uint32_t hi = 0; hi < g_harm_n; ++hi) {
                    int32_t expected = 0;
                    for (int32_t pi = 1; pi < g_static_pv_cnt; ++pi) {
                        uintptr_t pp = prov_base + static_cast<size_t>(pi) * eu4::OFF_Province_Stride;
                        if (static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(pp + 0x468)) >> 32) == this_cid) continue;
                        if (*reinterpret_cast<const uintptr_t*>(pp + 0x440) == g_harm_religs[hi]) expected += 1000;
                    }
                    ++g_pv_verified;
                    if (expected != g_harm_cnts[hi]) {
                        ++g_pv_mismatches;
                        if (g_pv_mismatch_logged < 16) {
                            ++g_pv_mismatch_logged;
                            char buf[180];
                            sprintf_s(buf, "[AI_PV_HARM MISMATCH #%u] cid=%d pred=%d native=%d",
                                      g_pv_mismatch_logged, static_cast<int>(this_cid), g_harm_cnts[hi], expected);
                            AppendLog(buf);
                        }
                    }
                }
            }
            harm_ready = true;
        }
    }

    bool check_disc = (((this_tag >> 56) & 0xFF) != 0) && (((this_tag >> 48) & 0xFF) != 7);
    uint32_t disc_word = static_cast<uint32_t>(static_cast<int32_t>(this_cid)) >> 5;
    uint32_t disc_mask = 1u << (static_cast<uint32_t>(static_cast<int32_t>(this_cid)) & 31u);

    g_pv_filt_idx.clear();
    g_pv_filt_prov.clear();
    const size_t V = g_valid_land_prov.size();
    const int32_t* v_idx = g_valid_land_idx.data();
    void* const* v_prov = g_valid_land_prov.data();

    for (size_t k = 0; k < V; ++k) {
        uintptr_t p = reinterpret_cast<uintptr_t>(v_prov[k]);
        if (*reinterpret_cast<const uintptr_t*>(p + 0x338) == 0) {
            continue;
        }
        if (static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(p + 0x468)) >> 32) == this_cid) {
            continue;
        }
        if (check_disc && ((*reinterpret_cast<const uint8_t*>(p + 0x959)) & 0x10) != 0) {
            auto* bits = *reinterpret_cast<const uint32_t* const*>(p + 0x5E0);
            if (!bits || (bits[disc_word] & disc_mask) == 0) {
                continue;
            }
        }

        uintptr_t md = *reinterpret_cast<const uintptr_t*>(p + 0x28);
        if (!md || ((*reinterpret_cast<const uint8_t*>(md + 0x228)) & 0x08) == 0) {
            continue;
        }
        g_pv_filt_idx.push_back(v_idx[k]);
        g_pv_filt_prov.push_back(v_prov[k]);
    }

    const uint32_t M = static_cast<uint32_t>(g_pv_filt_prov.size());
    g_pv_after_disc += M;

    if (g_cfg.verify_rk && (g_pv_calls & 15ULL) == 0) {
        std::vector<uint8_t> kept(static_cast<size_t>(g_static_pv_cnt), 0);
        for (uint32_t j = 0; j < M; ++j) kept[static_cast<size_t>(g_pv_filt_idx[j])] = 1;
        verify_skipped_provs(kept.data(), "skipped prov returned >0");
    }

    if (harm_ready) {
        g_harm_ctry = this_ctry;
        MemoryBarrier();
        g_harm_active = 1;
    }

    if (M > 0) {
        if (M < 128) {

            for (uint32_t j = 0; j < M; ++j) {
                int32_t val = g_fn_ai_calc_one(ai_void, g_pv_filt_prov[j]);
                if (val > 0) {
                    ++g_pv_nonzero;
                    g_fn_ai_commit(ai_void, g_pv_filt_idx[j], val);
                }
            }
        } else {

            int32_t counter = 0;
            int32_t* p_counter = &counter;
            PvPair* out_ptr = g_pv_out_buf.data();
            PvVec fvec{g_pv_filt_prov.data(), g_pv_filt_prov.data() + M, g_pv_filt_prov.data() + M};
            PvFunctor func{ai_void, &p_counter, &out_ptr};
            g_fn_ai_par_for(&fvec, &func);
            if (counter > 0) {
                for (int32_t j = 0; j < counter; ++j) {
                    out_ptr[j].idx = g_pv_filt_idx[static_cast<size_t>(out_ptr[j].idx)];
                }
                if (counter > 1) {
                    std::sort(out_ptr, out_ptr + counter, [](const PvPair& a, const PvPair& b) {
                        return a.idx < b.idx;
                    });
                }
                g_pv_nonzero += static_cast<uint64_t>(counter);
                for (int32_t j = 0; j < counter; ++j) {
                    g_fn_ai_commit(ai_void, out_ptr[j].idx, out_ptr[j].val);
                }
            }
        }
    }

    g_harm_active = 0;
    g_harm_ctry = 0;
    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_pv_total_qpc += (q1.QuadPart - q0.QuadPart);
    }
}

struct StubEmit {
    unsigned char* p;
    size_t n = 0;

    void b(uint8_t v) { p[n++] = v; }
    void u32(uint32_t v) { memcpy(p + n, &v, 4); n += 4; }
    void i32(int32_t v) { memcpy(p + n, &v, 4); n += 4; }
    void u64(uint64_t v) { memcpy(p + n, &v, 8); n += 8; }
    uintptr_t pc() const { return reinterpret_cast<uintptr_t>(p + n); }

    void jmp_rel32(uintptr_t dst) {
        int64_t d = static_cast<int64_t>(dst) - static_cast<int64_t>(pc() + 5);
        b(0xE9);
        i32(static_cast<int32_t>(d));
    }

    size_t jcc_rel32_placeholder(uint8_t op2) {
        b(0x0F); b(op2);
        size_t pos = n;
        i32(0);
        return pos;
    }

    void patch_rel32(size_t disp_pos, size_t target_off) {
        int32_t d = static_cast<int32_t>(target_off) - static_cast<int32_t>(disp_pos + 4);
        memcpy(p + disp_pos, &d, 4);
    }
};

__forceinline void PushDirtyProvRing(DirtyProvRing* ring, std::atomic<bool>* dirty_flag, uintptr_t prov) noexcept {
    if (ring) {
        const uint32_t idx = ring->count.fetch_add(1u, std::memory_order_acq_rel);
        if (idx < DirtyProvRing::kCap) {
            ring->provs[idx] = prov;
        } else {
            ring->full_rebuild.store(1u, std::memory_order_release);
        }
    }
    if (dirty_flag) {
        dirty_flag->store(true, std::memory_order_release);
    }
}

using FnDirtyMut4 = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
using FnDirtyMut5 = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);

enum DirtyMutSlot : int {
    kMutSetOwner = 0,
    kMutSetOwner2,
    kMutSetOwner3,
    kMutSetReligion,
    kMutAddCore,
    kMutRemCore,
    kMutXferClaim,
    kMutAddClaim,
    kMutRemClaim,
    kMutCount
};

struct DirtyMutBinding {
    void*                  orig     = nullptr;
    DirtyProvRing*         ring1    = nullptr;
    std::atomic<bool>*     dirty1   = nullptr;
    DirtyProvRing*         ring2    = nullptr;
    std::atomic<bool>*     dirty2   = nullptr;
    std::atomic<uint64_t>* seq_bump = nullptr;
};

DirtyMutBinding g_dirty_mut_bind[kMutCount]{};

__forceinline void NotifyDirtyMut(const DirtyMutBinding& b, uintptr_t prov) noexcept {
    PushDirtyProvRing(b.ring1, b.dirty1, prov);
    if (b.ring2 || b.dirty2) {
        PushDirtyProvRing(b.ring2, b.dirty2, prov);
    }
    if (b.seq_bump) {
        b.seq_bump->fetch_add(1u, std::memory_order_acq_rel);
    }
}

template <int Slot>
uint64_t __fastcall DetourDirtyMut4(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    const auto& b = g_dirty_mut_bind[Slot];
    NotifyDirtyMut(b, static_cast<uintptr_t>(a1));
    const uint64_t ret = reinterpret_cast<FnDirtyMut4>(b.orig)(a1, a2, a3, a4);
    NotifyDirtyMut(b, static_cast<uintptr_t>(a1));
    return ret;
}

template <int Slot>
uint64_t __fastcall DetourDirtyMut5(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5) {
    const auto& b = g_dirty_mut_bind[Slot];
    NotifyDirtyMut(b, static_cast<uintptr_t>(a1));
    const uint64_t ret = reinterpret_cast<FnDirtyMut5>(b.orig)(a1, a2, a3, a4, a5);
    NotifyDirtyMut(b, static_cast<uintptr_t>(a1));
    return ret;
}

template <int Slot, bool Is5Arg>
bool InstallDirtyMutatorHook(uintptr_t eu4_base, const eu4::HookSpec& spec,
                             DirtyProvRing* ring1, std::atomic<bool>* dirty1,
                             DirtyProvRing* ring2 = nullptr, std::atomic<bool>* dirty2 = nullptr,
                             std::atomic<uint64_t>* seq_bump = nullptr) {
    if (spec.rva == 0 || spec.near_len < 5u) return false;
    auto& b = g_dirty_mut_bind[Slot];
    b.orig     = nullptr;
    b.ring1    = ring1;
    b.dirty1   = dirty1;
    b.ring2    = ring2;
    b.dirty2   = dirty2;
    b.seq_bump = seq_bump;
    void* detour = Is5Arg ? reinterpret_cast<void*>(&DetourDirtyMut5<Slot>)
                          : reinterpret_cast<void*>(&DetourDirtyMut4<Slot>);
    return perf_hook::InstallHookNear5(spec.name, eu4_base + spec.rva, spec.prologue,
                                       spec.len, spec.near_len, detour, &b.orig);
}

void* EmitRkFastMidStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(128));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x65); e.b(0x8B); e.b(0x04); e.b(0x25); e.u32(0x48);
    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_active_tid));
    e.b(0x3B); e.b(0x02);
    size_t jne_pos = e.n; e.b(0x75); e.b(0x00);

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_bits_ptr));
    e.b(0x48); e.b(0x8B); e.b(0x02);
    e.b(0x48); e.b(0x85); e.b(0xC0);
    size_t jz_pos = e.n; e.b(0x74); e.b(0x00);

    e.b(0x48); e.b(0x0F); e.b(0xBF); e.b(0x54); e.b(0x24); e.b(0x34);
    e.b(0x0F); e.b(0xB6); e.b(0x04); e.b(0x10);

    e.b(0x41); e.b(0x89); e.b(0xC7); e.b(0x41); e.b(0xC1); e.b(0xEF); e.b(0x04); e.b(0x41); e.b(0x83); e.b(0xE7); e.b(0x01);
    e.b(0x89); e.b(0xC1);            e.b(0xC1); e.b(0xE9); e.b(0x03);            e.b(0x83); e.b(0xE1); e.b(0x01);
    e.b(0x41); e.b(0x89); e.b(0xC1); e.b(0x41); e.b(0xC1); e.b(0xE9); e.b(0x02); e.b(0x41); e.b(0x83); e.b(0xE1); e.b(0x01);
    e.b(0x41); e.b(0x89); e.b(0xC0); e.b(0x41); e.b(0xC1); e.b(0xE8); e.b(0x06); e.b(0x41); e.b(0x83); e.b(0xE0); e.b(0x01);

    e.jmp_rel32(eu4_base + eu4::RVA_RK_InnerLoopEnd);

    size_t fb_off = e.n;
    buf[jne_pos + 1] = static_cast<uint8_t>(fb_off - (jne_pos + 2));
    buf[jz_pos + 1]  = static_cast<uint8_t>(fb_off - (jz_pos + 2));

    e.b(0x45); e.b(0x32); e.b(0xFF);
    e.b(0x32); e.b(0xC9);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_InnerLoopResume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitRkOuterLoopSweepStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(128));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_outer_ok));
    e.b(0x80); e.b(0x3A); e.b(0x00);
    size_t jz_slow = e.n; e.b(0x74); e.b(0x00);

    e.b(0x65); e.b(0x8B); e.b(0x04); e.b(0x25); e.u32(0x48);
    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_active_tid));
    e.b(0x3B); e.b(0x02);
    size_t jne_tid = e.n; e.b(0x75); e.b(0x00);

    e.b(0x48); e.b(0x89); e.b(0xF9);
    e.b(0x48); e.b(0x89); e.b(0xF2);
    e.b(0x4D); e.b(0x89); e.b(0xF0);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&RkOuterFastSweep));
    e.b(0xFF); e.b(0xD0);
    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x20);

    e.b(0x48); e.b(0x89); e.b(0xC6);
    e.b(0x48); e.b(0x89); e.b(0x44); e.b(0x24); e.b(0x60);
    e.b(0x4C); e.b(0x39); e.b(0xF0);
    size_t jne_slow = e.n; e.b(0x75); e.b(0x00);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_OuterLoopDone);

    size_t slow_off = e.n;
    buf[jz_slow  + 1] = static_cast<uint8_t>(slow_off - (jz_slow  + 2));
    buf[jne_tid  + 1] = static_cast<uint8_t>(slow_off - (jne_tid  + 2));
    buf[jne_slow + 1] = static_cast<uint8_t>(slow_off - (jne_slow + 2));

    e.b(0x4C); e.b(0x8B); e.b(0x26);
    e.b(0x4C); e.b(0x89); e.b(0x64); e.b(0x24); e.b(0x40);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_OuterLoopResume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitRkOuterFastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(384));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};
    std::vector<size_t> fb_patches;

    e.b(0x41); e.b(0xF6); e.b(0x45); e.b(0x46); e.b(0x02);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x65); e.b(0x8B); e.b(0x04); e.b(0x25); e.u32(0x48);
    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_active_tid));
    e.b(0x3B); e.b(0x02);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_outer_ok));
    e.b(0x80); e.b(0x3A); e.b(0x00);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x84));

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_expected_mpdata));
    e.b(0x48); e.b(0x8B); e.b(0x02);
    e.b(0x49); e.b(0x39); e.b(0x45); e.b(0x00);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_bits_ptr));
    e.b(0x48); e.b(0x8B); e.b(0x02);
    e.b(0x48); e.b(0x85); e.b(0xC0);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x84));
    e.b(0x48); e.b(0x0F); e.b(0xBF); e.b(0x54); e.b(0x24); e.b(0x34);
    e.b(0x0F); e.b(0xB6); e.b(0x04); e.b(0x10);
    e.b(0xA8); e.b(0x80);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x66); e.b(0x41); e.b(0x83); e.b(0x7D); e.b(0x18); e.b(0x64);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x8D));

    e.b(0x49); e.b(0x8D); e.b(0x14); e.b(0xF7);
    e.b(0x66); e.b(0x83); e.b(0x7A); e.b(0x18); e.b(0x64);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x8D));
    e.b(0xF6); e.b(0x42); e.b(0x46); e.b(0x02);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x41); e.b(0x81); e.b(0x7D); e.b(0x38); e.i32(43817520);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x8D));

    e.b(0x41); e.b(0x83); e.b(0xBC); e.b(0x24); e.u32(0x17AC); e.b(0x00);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x41); e.b(0x80); e.b(0x7D); e.b(0x25); e.b(0x00);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));

    e.b(0x41); e.b(0xF6); e.b(0x45); e.b(0x45); e.b(0x01);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x85));
    e.b(0x41); e.b(0x8B); e.b(0x4D); e.b(0x34);
    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_start_date));
    e.b(0x3B); e.b(0x0A);
    size_t jle_commit = e.n; e.b(0x7E); e.b(0x00);
    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_rk_cur_date));
    e.b(0x3B); e.b(0x0A);
    fb_patches.push_back(e.jcc_rel32_placeholder(0x8E));

    size_t commit_off = e.n;
    buf[jle_commit + 1] = static_cast<uint8_t>(commit_off - (jle_commit + 2));

    e.b(0x66); e.b(0x41); e.b(0xC7); e.b(0x45); e.b(0x1C); e.b(0x00); e.b(0x00);
    e.b(0x41); e.b(0x80); e.b(0x65); e.b(0x45); e.b(0x5F);

    e.b(0x41); e.b(0x89); e.b(0xC7); e.b(0x41); e.b(0xC1); e.b(0xEF); e.b(0x04); e.b(0x41); e.b(0x83); e.b(0xE7); e.b(0x01);
    e.b(0x89); e.b(0xC1);            e.b(0xC1); e.b(0xE9); e.b(0x03);            e.b(0x83); e.b(0xE1); e.b(0x01);
    e.b(0x41); e.b(0x89); e.b(0xC1); e.b(0x41); e.b(0xC1); e.b(0xE9); e.b(0x02); e.b(0x41); e.b(0x83); e.b(0xE1); e.b(0x01);
    e.b(0x41); e.b(0x89); e.b(0xC0); e.b(0x41); e.b(0xC1); e.b(0xE8); e.b(0x06); e.b(0x41); e.b(0x83); e.b(0xE0); e.b(0x01);

    e.jmp_rel32(eu4_base + eu4::RVA_RK_InnerLoopEnd);

    size_t fb_off = e.n;
    for (size_t pos : fb_patches) e.patch_rel32(pos, fb_off);

    e.b(0x41); e.b(0xF6); e.b(0x45); e.b(0x46); e.b(0x02);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_OuterFallback);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitRkVerifyMidStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(256));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x41); e.b(0x0F); e.b(0xB6); e.b(0xC7); e.b(0x83); e.b(0xE0); e.b(0x01); e.b(0xC1); e.b(0xE0); e.b(0x04);
    e.b(0x0F); e.b(0xB6); e.b(0xD1); e.b(0x83); e.b(0xE2); e.b(0x01); e.b(0xC1); e.b(0xE2); e.b(0x03); e.b(0x09); e.b(0xD0);
    e.b(0x41); e.b(0x0F); e.b(0xB6); e.b(0xD1); e.b(0x83); e.b(0xE2); e.b(0x01); e.b(0xC1); e.b(0xE2); e.b(0x02); e.b(0x09); e.b(0xD0);
    e.b(0x41); e.b(0x0F); e.b(0xB6); e.b(0xD0); e.b(0x83); e.b(0xE2); e.b(0x01); e.b(0xC1); e.b(0xE2); e.b(0x06); e.b(0x09); e.b(0xD0);
    e.b(0x0F); e.b(0xBF); e.b(0x54); e.b(0x24); e.b(0x34);

    e.b(0x51); e.b(0x41); e.b(0x50); e.b(0x41); e.b(0x51); e.b(0x41); e.b(0x52); e.b(0x41); e.b(0x53); e.b(0x41); e.b(0x57);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x30);

    e.b(0x48); e.b(0x89); e.b(0xF9);
    e.b(0x41); e.b(0x89); e.b(0xC0);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&VerifyRkBitsCb));
    e.b(0xFF); e.b(0xD0);

    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x30);
    e.b(0x41); e.b(0x5F); e.b(0x41); e.b(0x5B); e.b(0x41); e.b(0x5A); e.b(0x41); e.b(0x59); e.b(0x41); e.b(0x58); e.b(0x59);

    e.b(0x41); e.b(0xF6); e.b(0xDF);
    e.b(0x1A); e.b(0xD2);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_InnerLoopEndNext);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitFastUpdateTruceStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(96));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0xF6); e.b(0x41); e.b(0x45); e.b(0x01);
    size_t jnz_pos = e.n; e.b(0x75); e.b(0x00);

    e.b(0x48); e.b(0xBA); e.u64(eu4_base + eu4::RVA_g_GameState);
    e.b(0x48); e.b(0x8B); e.b(0x12);
    e.b(0x48); e.b(0x85); e.b(0xD2);
    size_t jz_pos = e.n; e.b(0x74); e.b(0x00);

    e.b(0x8B); e.b(0x41); e.b(0x34);
    e.b(0x3B); e.b(0x82); e.u32(0x1DD4);
    size_t jle_pos = e.n; e.b(0x7E); e.b(0x00);
    e.b(0x3B); e.b(0x82); e.u32(0x1DD0);
    size_t jg_pos = e.n; e.b(0x7F); e.b(0x00);

    size_t slow_off = e.n;
    buf[jnz_pos + 1] = static_cast<uint8_t>(slow_off - (jnz_pos + 2));
    buf[jz_pos + 1]  = static_cast<uint8_t>(slow_off - (jz_pos + 2));

    e.b(0x48); e.b(0x89); e.b(0x5C); e.b(0x24); e.b(0x18);
    e.jmp_rel32(eu4_base + eu4::kHookUpdateTruce.rva + 5);

    size_t ret_off = e.n;
    buf[jle_pos + 1] = static_cast<uint8_t>(ret_off - (jle_pos + 2));
    buf[jg_pos + 1]  = static_cast<uint8_t>(ret_off - (jg_pos + 2));
    e.b(0xC3);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitFastA758C0Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(48));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x80); e.b(0x79); e.b(0x25); e.b(0x00);
    e.b(0x75); e.b(0x03);
    e.b(0x30); e.b(0xC0);
    e.b(0xC3);

    e.b(0x40); e.b(0x57);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.jmp_rel32(eu4_base + eu4::kHookRelCheckA758C0.rva + 6);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitFastA6BCF0Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(48));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x48); e.b(0x8B); e.b(0x01);
    e.b(0x48); e.b(0x85); e.b(0xC0);
    size_t jz_slow = e.n; e.b(0x74); e.b(0x00);
    e.b(0x48); e.b(0x83); e.b(0xB8); e.u32(0x340); e.b(0x00);
    size_t jne_slow = e.n; e.b(0x75); e.b(0x00);
    e.b(0xC3);

    size_t slow_off = e.n;
    buf[jz_slow  + 1] = static_cast<uint8_t>(slow_off - (jz_slow  + 2));
    buf[jne_slow + 1] = static_cast<uint8_t>(slow_off - (jne_slow + 2));
    e.b(0x40); e.b(0x53);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x40);
    e.jmp_rel32(eu4_base + eu4::kHookRelUndA6BCF0.rva + 6);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitFast35A470Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(128));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x0F); e.b(0xB7); e.b(0x41); e.b(0x24);
    e.b(0x4D); e.b(0x89); e.b(0xC2);
    e.b(0x49); e.b(0xC1); e.b(0xEA); e.b(0x20);
    e.b(0x66); e.b(0x44); e.b(0x39); e.b(0xD0);
    size_t p_eq = e.n; e.b(0x74); e.b(0x00);

    e.b(0x80); e.b(0xB9); e.u32(0x289B); e.b(0x00);
    size_t p_289b = e.n; e.b(0x75); e.b(0x00);

    e.b(0x80); e.b(0xBA); e.u32(0x18F7); e.b(0x00);
    size_t p_ov = e.n; e.b(0x75); e.b(0x00);

    e.b(0x80); e.b(0x7A); e.b(0x27); e.b(0x00);
    size_t p_inv = e.n; e.b(0x74); e.b(0x00);

    e.b(0x48); e.b(0x0F); e.b(0xBF); e.b(0x42); e.b(0x24);
    e.b(0x48); e.b(0x8D); e.b(0x04); e.b(0xC0);
    e.b(0x4C); e.b(0x8B); e.b(0x91); e.u32(0x1510);
    e.b(0x4D); e.b(0x8B); e.b(0x14); e.b(0xC2);
    e.b(0x41); e.b(0x83); e.b(0xBA); e.u32(0x134); e.b(0x00);
    size_t p_subj = e.n; e.b(0x75); e.b(0x00);

    size_t ret0_off = e.n;
    buf[p_inv + 1] = static_cast<uint8_t>(ret0_off - (p_inv + 2));
    e.b(0x30); e.b(0xC0);
    e.b(0xC3);

    size_t slow_off = e.n;
    buf[p_eq   + 1] = static_cast<uint8_t>(slow_off - (p_eq   + 2));
    buf[p_289b + 1] = static_cast<uint8_t>(slow_off - (p_289b + 2));
    buf[p_ov   + 1] = static_cast<uint8_t>(slow_off - (p_ov   + 2));
    buf[p_subj + 1] = static_cast<uint8_t>(slow_off - (p_subj + 2));

    e.b(0x48); e.b(0x89); e.b(0x5C); e.b(0x24); e.b(0x08);
    e.jmp_rel32(eu4_base + eu4::kHookCtryCheck35A470.rva + 5);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitHarmReligStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(144));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_harm_active));
    e.b(0x80); e.b(0x3A); e.b(0x00);
    size_t jz_fb = e.n; e.b(0x74); e.b(0x00);

    e.b(0x48); e.b(0xBA); e.u64(reinterpret_cast<uint64_t>(&g_harm_ctry));
    e.b(0x48); e.b(0x39); e.b(0x32);
    size_t jne_fb = e.n; e.b(0x75); e.b(0x00);

    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&g_harm_n));
    e.b(0x44); e.b(0x8B); e.b(0x00);
    e.b(0x49); e.b(0xB9); e.u64(reinterpret_cast<uint64_t>(g_harm_religs));
    e.b(0x31); e.b(0xC9);
    e.b(0x31); e.b(0xD2);
    e.b(0x45); e.b(0x85); e.b(0xC0);
    size_t jz_done = e.n; e.b(0x74); e.b(0x00);

    size_t loop_off = e.n;
    e.b(0x49); e.b(0x39); e.b(0x1C); e.b(0xD1);
    size_t je_hit = e.n; e.b(0x74); e.b(0x00);
    e.b(0xFF); e.b(0xC2);
    e.b(0x44); e.b(0x39); e.b(0xC2);
    e.b(0x72); e.b(static_cast<uint8_t>(static_cast<int8_t>(loop_off) - static_cast<int8_t>(e.n + 1)));
    size_t jmp_done = e.n; e.b(0xEB); e.b(0x00);

    size_t hit_off = e.n;
    buf[je_hit + 1] = static_cast<uint8_t>(hit_off - (je_hit + 2));
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(g_harm_cnts));
    e.b(0x8B); e.b(0x0C); e.b(0x90);

    size_t done_off = e.n;
    buf[jz_done  + 1] = static_cast<uint8_t>(done_off - (jz_done  + 2));
    buf[jmp_done + 1] = static_cast<uint8_t>(done_off - (jmp_done + 2));
    e.jmp_rel32(eu4_base + eu4::RVA_AI_HarmLoopEnd);

    size_t fb_off = e.n;
    buf[jz_fb  + 1] = static_cast<uint8_t>(fb_off - (jz_fb  + 2));
    buf[jne_fb + 1] = static_cast<uint8_t>(fb_off - (jne_fb + 2));
    static const unsigned char kOrig11[11] = {0x33,0xC0,0x8B,0xC8,0x4C,0x8B,0x87,0x98,0x1C,0x00,0x00};
    for (int i = 0; i < 11; ++i) e.b(kOrig11[i]);
    e.jmp_rel32(eu4_base + eu4::RVA_AI_HarmLoopStart + 11);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall VerifyRelLoop2Cb(uintptr_t ctry, int32_t idx, uintptr_t gs) {
    if (!ctry || !gs || idx < 0) return;
    uintptr_t rel_arr = *reinterpret_cast<const uintptr_t*>(ctry + 0x1510);
    uintptr_t rel_end = *reinterpret_cast<const uintptr_t*>(ctry + 0x1518);
    if (!rel_arr || rel_end <= rel_arr) return;
    uintptr_t rel = rel_arr + static_cast<size_t>(idx) * 72ULL;
    if (rel >= rel_end) return;

    int32_t start_date = *reinterpret_cast<const int32_t*>(gs + 0x1DD4);
    int32_t cur_date   = *reinterpret_cast<const int32_t*>(gs + 0x1DD0);

    bool c1_noop = ((*reinterpret_cast<const uint8_t*>(rel + 0x45) & 0x01u) == 0);
    if (c1_noop) {
        int32_t td = *reinterpret_cast<const int32_t*>(rel + 0x34);
        c1_noop = (td <= start_date || td > cur_date);
    }
    bool c2_noop = ((*reinterpret_cast<const uint8_t*>(rel + 0x46) & 0x08u) != 0) ||
                   (*reinterpret_cast<const int16_t*>(rel + 0x18) <= 0);
    bool c3_noop = false;
    uintptr_t mp = *reinterpret_cast<const uintptr_t*>(rel + 0x00);
    if (mp) {
        int16_t ocid = *reinterpret_cast<const int16_t*>(rel + 0x14);
        bool arr_ok = true;
        if (ocid >= 0 && ocid < *reinterpret_cast<const int32_t*>(mp + 0x314)) {
            uintptr_t arr = *reinterpret_cast<const uintptr_t*>(mp + 0x308);
            if (!arr || *reinterpret_cast<const int32_t*>(arr + static_cast<size_t>(ocid) * 24ULL + 0x14) > 0) {
                arr_ok = false;
            }
        }
        if (arr_ok && *reinterpret_cast<const int32_t*>(mp + 0x32C) <= 0) {
            c3_noop = true;
        }
    }

    if (!(c1_noop && c2_noop && c3_noop)) return;

    uint8_t snap[72];
    memcpy(snap, reinterpret_cast<const void*>(rel), 72);
    if (g_fn_rel_update_truce) g_fn_rel_update_truce(reinterpret_cast<void*>(rel));
    if (g_fn_rel_a67550) g_fn_rel_a67550(reinterpret_cast<void*>(rel));
    void* lst = g_fn_rel_a70000 ? g_fn_rel_a70000(reinterpret_cast<void*>(rel)) : nullptr;
    int32_t lsz = lst ? *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(lst) + 0x14) : 1;

    ++g_n3_verified;
    if (memcmp(snap, reinterpret_cast<const void*>(rel), 72) != 0 || lsz > 0) {
        ++g_n3_mismatches;
        if (g_n3_mismatch_logged < 16) {
            ++g_n3_mismatch_logged;
            char buf[200];
            sprintf_s(buf, "[N3_VERIFY MISMATCH #%u] idx=%d lsz=%d mem_changed=%d",
                      g_n3_mismatch_logged, idx, lsz,
                      memcmp(snap, reinterpret_cast<const void*>(rel), 72) != 0 ? 1 : 0);
            AppendLog(buf);
        }
    }
}

void* EmitRelLoop2FastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(256));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};
    std::vector<size_t> slow_patches;

    e.b(0x4D); e.b(0x8B); e.b(0x84); e.b(0x24); e.u32(0x1510);
    e.b(0x4D); e.b(0x85); e.b(0xC0);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x84));
    e.b(0x49); e.b(0x8B); e.b(0x84); e.b(0x24); e.u32(0x1518);
    e.b(0x4C); e.b(0x39); e.b(0xC0);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x86));

    e.b(0x4C); e.b(0x8B); e.b(0x4D); e.b(0x90);
    e.b(0x4D); e.b(0x85); e.b(0xC9);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x84));
    e.b(0x45); e.b(0x8B); e.b(0x91); e.u32(0x1DD4);
    e.b(0x45); e.b(0x8B); e.b(0x99); e.u32(0x1DD0);

    e.b(0x89); e.b(0xF2);
    e.b(0x48); e.b(0x8D); e.b(0x14); e.b(0xD2);
    e.b(0x49); e.b(0x8D); e.b(0x0C); e.b(0xD0);
    e.b(0x48); e.b(0x39); e.b(0xC1);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x83));

    size_t loop_top = e.n;

    e.b(0x0F); e.b(0x18); e.b(0x89); e.u32(0x120);

    e.b(0xF6); e.b(0x41); e.b(0x45); e.b(0x01);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x85));
    e.b(0x8B); e.b(0x51); e.b(0x34);
    e.b(0x44); e.b(0x39); e.b(0xD2);
    size_t jle_c2 = e.n; e.b(0x7E); e.b(0x00);
    e.b(0x44); e.b(0x39); e.b(0xDA);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x8E));

    size_t c2_off = e.n;
    buf[jle_c2 + 1] = static_cast<uint8_t>(c2_off - (jle_c2 + 2));
    e.b(0xF6); e.b(0x41); e.b(0x46); e.b(0x08);
    size_t jnz_c3 = e.n; e.b(0x75); e.b(0x00);
    e.b(0x66); e.b(0x83); e.b(0x79); e.b(0x18); e.b(0x00);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x8F));

    size_t c3_off = e.n;
    buf[jnz_c3 + 1] = static_cast<uint8_t>(c3_off - (jnz_c3 + 2));
    e.b(0x48); e.b(0x8B); e.b(0x11);
    e.b(0x48); e.b(0x85); e.b(0xD2);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x84));
    e.b(0x4C); e.b(0x0F); e.b(0xBF); e.b(0x69); e.b(0x14);
    e.b(0x45); e.b(0x85); e.b(0xED);
    size_t js_emp = e.n; e.b(0x78); e.b(0x00);
    e.b(0x44); e.b(0x3B); e.b(0xAA); e.u32(0x314);
    size_t jge_emp = e.n; e.b(0x7D); e.b(0x00);
    e.b(0x4C); e.b(0x8B); e.b(0xBA); e.u32(0x308);
    e.b(0x4D); e.b(0x85); e.b(0xFF);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x84));
    e.b(0x4F); e.b(0x8D); e.b(0x6C); e.b(0x6D); e.b(0x00);
    e.b(0x43); e.b(0x83); e.b(0x7C); e.b(0xEF); e.b(0x14); e.b(0x00);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x8F));

    size_t emp_off = e.n;
    buf[js_emp  + 1] = static_cast<uint8_t>(emp_off - (js_emp  + 2));
    buf[jge_emp + 1] = static_cast<uint8_t>(emp_off - (jge_emp + 2));
    e.b(0x83); e.b(0xBA); e.u32(0x32C); e.b(0x00);
    slow_patches.push_back(e.jcc_rel32_placeholder(0x8F));

    e.b(0x48); e.b(0x83); e.b(0xC1); e.b(0x48);
    e.b(0xFF); e.b(0xC6);
    e.b(0x48); e.b(0x39); e.b(0xC1);
    e.b(0x0F); e.b(0x82);
    int32_t back_rel = static_cast<int32_t>(static_cast<intptr_t>(loop_top) - static_cast<intptr_t>(e.n + 4));
    e.i32(back_rel);

    e.b(0x89); e.b(0xB5); e.u32(0x278);
    e.jmp_rel32(eu4_base + eu4::RVA_RelLoop2_Exit);

    size_t slow_off = e.n;
    for (size_t pos : slow_patches) e.patch_rel32(pos, slow_off);
    e.b(0x89); e.b(0xB5); e.u32(0x278);
    e.b(0x44); e.b(0x8B); e.b(0xEE);
    e.b(0x8B); e.b(0xD6);
    e.jmp_rel32(eu4_base + eu4::RVA_RelLoop2_Resume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitRelLoop2VerifyStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(128));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x50); e.b(0x51); e.b(0x52);
    e.b(0x41); e.b(0x50); e.b(0x41); e.b(0x51); e.b(0x41); e.b(0x52); e.b(0x41); e.b(0x53);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x28);

    e.b(0x4C); e.b(0x89); e.b(0xE1);
    e.b(0x89); e.b(0xF2);
    e.b(0x4C); e.b(0x8B); e.b(0x45); e.b(0x90);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&VerifyRelLoop2Cb));
    e.b(0xFF); e.b(0xD0);

    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x28);
    e.b(0x41); e.b(0x5B); e.b(0x41); e.b(0x5A); e.b(0x41); e.b(0x59); e.b(0x41); e.b(0x58);
    e.b(0x5A); e.b(0x59); e.b(0x58);

    e.b(0x44); e.b(0x8B); e.b(0xEE);
    e.b(0x8B); e.b(0xD6);
    e.jmp_rel32(eu4_base + eu4::RVA_RelLoop2_Resume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitWarRepLoopFastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x41); e.b(0x83); e.b(0xBC); e.b(0x24); e.u32(0x159C); e.b(0x00);
    size_t je_skip = e.jcc_rel32_placeholder(0x84);

    e.b(0x48); e.b(0x8D); e.b(0x95); e.u32(0x278);
    e.jmp_rel32(eu4_base + eu4::RVA_WarRepLoop_Resume);

    e.patch_rel32(je_skip, e.n);
    e.jmp_rel32(eu4_base + eu4::RVA_WarRepLoop_Exit);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitLoopC2C6FFastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x41); e.b(0x83); e.b(0xBC); e.b(0x24); e.u32(0x17AC); e.b(0x00);
    size_t je_skip = e.jcc_rel32_placeholder(0x84);

    e.b(0x48); e.b(0x8B); e.b(0x18);
    e.jmp_rel32(eu4_base + eu4::RVA_LoopC2C6F_Resume);

    e.patch_rel32(je_skip, e.n);
    e.jmp_rel32(eu4_base + eu4::RVA_LoopC2C6F_Exit);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall VerifyCalcModN4Cb(uintptr_t cache, int32_t site_id) {
    if (!cache || !g_fn_cm_dtor || !g_fn_cm_ctor) return;
    uintptr_t obj = cache + 8;
    uintptr_t m_pCountry = *reinterpret_cast<const uintptr_t*>(cache);

    bool can_skip = (*reinterpret_cast<const uint32_t*>(obj) == 0) &&
                    (*reinterpret_cast<const uintptr_t*>(obj + 0x6DF0) == m_pCountry) &&
                    (*reinterpret_cast<const uintptr_t*>(obj + 0x40) == 0);
    if (!can_skip) {
        g_fn_cm_dtor(reinterpret_cast<void*>(obj));
        g_fn_cm_ctor(reinterpret_cast<void*>(obj), reinterpret_cast<void*>(m_pCountry));
        return;
    }

    constexpr size_t kObjSize = 0x6DF8;
    constexpr size_t kArrPtrOff = 0x60;
    constexpr size_t kArrCntOff = 0x6C;
    constexpr uint32_t kExpectedArrCnt = 0x287;

    static constexpr size_t kStrOffs[] = {
        0x0908 + 0x18, 0x0908 + 0x158,
        0x0A80 + 0x18, 0x0A80 + 0x158,
        0x0BF8 + 0x18, 0x0BF8 + 0x158,
        0x0D70 + 0x18, 0x0D70 + 0x158,
        0x0EE8 + 0x18, 0x0EE8 + 0x158,
        0x1298 + 0x18, 0x1298 + 0x158,
        0x1E90 + 0x18, 0x1E90 + 0x158,
        0x3508 + 0x18, 0x3508 + 0x158,
        0x3680 + 0x18, 0x3680 + 0x158,
        0x49D0 + 0x18, 0x49D0 + 0x158,
        0x2488 + 0x000 + 0x18, 0x2488 + 0x0C0 + 0x18, 0x2488 + 0x180 + 0x18,
        0x2848 + 0x000 + 0x18, 0x2848 + 0x0C0 + 0x18, 0x2848 + 0x180 + 0x18,
        0x2848 + 0x240 + 0x18, 0x2848 + 0x300 + 0x18, 0x2848 + 0x3C0 + 0x18,
        0x2848 + 0x480 + 0x18, 0x2848 + 0x540 + 0x18, 0x2848 + 0x600 + 0x18,
    };
    constexpr size_t kNumStrs = sizeof(kStrOffs) / sizeof(kStrOffs[0]);

    thread_local std::vector<uint8_t> snap(kObjSize);
    thread_local std::vector<uint64_t> pre_arr(kExpectedArrCnt);
    thread_local std::vector<std::string> pre_strs(kNumStrs);
    thread_local std::vector<uint8_t> pre_is_heap(kNumStrs);

    memcpy(snap.data(), reinterpret_cast<const void*>(obj), kObjSize);
    uintptr_t pre_ptr = *reinterpret_cast<const uintptr_t*>(obj + kArrPtrOff);
    uint32_t  pre_cnt = *reinterpret_cast<const uint32_t*>(obj + kArrCntOff);
    bool has_pre_arr = (pre_ptr != 0 && pre_cnt == kExpectedArrCnt);
    if (has_pre_arr) {
        memcpy(pre_arr.data(), reinterpret_cast<const void*>(pre_ptr), kExpectedArrCnt * sizeof(uint64_t));
    }

    for (size_t i = 0; i < kNumStrs; ++i) {
        size_t off = kStrOffs[i];
        uint64_t len = *reinterpret_cast<const uint64_t*>(obj + off + 0x10);
        uint64_t cap = *reinterpret_cast<const uint64_t*>(obj + off + 0x18);
        if (cap >= 16 && len <= cap && len <= 4096) {
            const char* sptr = *reinterpret_cast<const char* const*>(obj + off);
            if (sptr) {
                pre_strs[i].assign(sptr, static_cast<size_t>(len));
                pre_is_heap[i] = 1;
                continue;
            }
        }
        pre_is_heap[i] = 0;
    }

    g_fn_cm_dtor(reinterpret_cast<void*>(obj));
    g_fn_cm_ctor(reinterpret_cast<void*>(obj), reinterpret_cast<void*>(m_pCountry));

    uintptr_t post_ptr = *reinterpret_cast<const uintptr_t*>(obj + kArrPtrOff);
    uint32_t  post_cnt = *reinterpret_cast<const uint32_t*>(obj + kArrCntOff);

    bool arr_ok = has_pre_arr && (post_ptr != 0) && (post_cnt == kExpectedArrCnt) &&
                  (memcmp(pre_arr.data(), reinterpret_cast<const void*>(post_ptr),
                          kExpectedArrCnt * sizeof(uint64_t)) == 0);
    memcpy(snap.data() + kArrPtrOff, &post_ptr, sizeof(uintptr_t));

    bool strs_ok = true;
    for (size_t i = 0; i < kNumStrs; ++i) {
        size_t off = kStrOffs[i];
        uint64_t post_len = *reinterpret_cast<const uint64_t*>(obj + off + 0x10);
        uint64_t post_cap = *reinterpret_cast<const uint64_t*>(obj + off + 0x18);
        if (pre_is_heap[i]) {
            const char* sptr = *reinterpret_cast<const char* const*>(obj + off);
            if (post_cap < 16 || !sptr || post_len != pre_strs[i].size() ||
                memcmp(pre_strs[i].data(), sptr, static_cast<size_t>(post_len)) != 0) {
                strs_ok = false;
            } else {
                memcpy(snap.data() + off, reinterpret_cast<const void*>(obj + off), 16);
            }
        } else if (post_cap >= 16) {
            strs_ok = false;
        } else if (post_len <= 15) {
            if (memcmp(snap.data() + off, reinterpret_cast<const void*>(obj + off), static_cast<size_t>(post_len) + 1) == 0) {
                memcpy(snap.data() + off, reinterpret_cast<const void*>(obj + off), 16);
            }
        }
    }

    bool obj_ok = (memcmp(snap.data(), reinterpret_cast<const void*>(obj), kObjSize) == 0);
    g_n4_verified.fetch_add(1, std::memory_order_relaxed);
    if (!arr_ok || !strs_ok || !obj_ok) {
        g_n4_mismatches.fetch_add(1, std::memory_order_relaxed);
        uint32_t logged = g_n4_mismatch_logged.fetch_add(1, std::memory_order_relaxed);
        if (logged < 16) {
            size_t first_off = kObjSize;
            const auto* cur = reinterpret_cast<const uint8_t*>(obj);
            for (size_t i = 0; i < kObjSize; ++i) {
                if (snap[i] != cur[i]) { first_off = i; break; }
            }
            char buf[240];
            sprintf_s(buf, "[N4_VERIFY MISMATCH #%u] site=%d arr_ok=%d strs_ok=%d obj_ok=%d first_off=0x%zX pre_cnt=0x%X post_cnt=0x%X",
                      logged + 1, site_id, arr_ok ? 1 : 0, strs_ok ? 1 : 0, obj_ok ? 1 : 0,
                      first_off, pre_cnt, post_cnt);
            AppendLog(buf);
        }
    }
}

void* EmitCalcModClear1FastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x4C); e.b(0x8D); e.b(0xBE); e.u32(0x28C0);
    e.b(0x41); e.b(0x83); e.b(0x7F); e.b(0x08); e.b(0x00);
    size_t jne1 = e.n; e.b(0x75); e.b(0x00);
    e.b(0x49); e.b(0x83); e.b(0x7F); e.b(0x48); e.b(0x00);
    size_t jne2 = e.n; e.b(0x75); e.b(0x00);
    e.b(0x49); e.b(0x8B); e.b(0x07);
    e.b(0x49); e.b(0x39); e.b(0x87); e.u32(0x6DF8);
    size_t jne3 = e.n; e.b(0x75); e.b(0x00);
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear1_Skip);

    size_t slow_off = e.n;
    buf[jne1 + 1] = static_cast<uint8_t>(slow_off - (jne1 + 2));
    buf[jne2 + 1] = static_cast<uint8_t>(slow_off - (jne2 + 2));
    buf[jne3 + 1] = static_cast<uint8_t>(slow_off - (jne3 + 2));
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear1_Resume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitCalcModClear1VerifyStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(96));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x4C); e.b(0x8D); e.b(0xBE); e.u32(0x28C0);
    e.b(0x50); e.b(0x51); e.b(0x52);
    e.b(0x41); e.b(0x50); e.b(0x41); e.b(0x51); e.b(0x41); e.b(0x52); e.b(0x41); e.b(0x53);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x28);

    e.b(0x4C); e.b(0x89); e.b(0xF9);
    e.b(0xBA); e.u32(1);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&VerifyCalcModN4Cb));
    e.b(0xFF); e.b(0xD0);

    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x28);
    e.b(0x41); e.b(0x5B); e.b(0x41); e.b(0x5A); e.b(0x41); e.b(0x59); e.b(0x41); e.b(0x58);
    e.b(0x5A); e.b(0x59); e.b(0x58);
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear1_Skip);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitCalcModClear2FastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x4C); e.b(0x8D); e.b(0x79); e.b(0x08);
    e.b(0x48); e.b(0x8B); e.b(0xF1);
    e.b(0x41); e.b(0x83); e.b(0x3F); e.b(0x00);
    size_t jne1 = e.n; e.b(0x75); e.b(0x00);
    e.b(0x49); e.b(0x83); e.b(0x7F); e.b(0x40); e.b(0x00);
    size_t jne2 = e.n; e.b(0x75); e.b(0x00);
    e.b(0x48); e.b(0x8B); e.b(0x06);
    e.b(0x49); e.b(0x39); e.b(0x87); e.u32(0x6DF0);
    size_t jne3 = e.n; e.b(0x75); e.b(0x00);
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear2_Skip);

    size_t slow_off = e.n;
    buf[jne1 + 1] = static_cast<uint8_t>(slow_off - (jne1 + 2));
    buf[jne2 + 1] = static_cast<uint8_t>(slow_off - (jne2 + 2));
    buf[jne3 + 1] = static_cast<uint8_t>(slow_off - (jne3 + 2));
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear2_Resume);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void* EmitCalcModClear2VerifyStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(96));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x4C); e.b(0x8D); e.b(0x79); e.b(0x08);
    e.b(0x48); e.b(0x8B); e.b(0xF1);
    e.b(0x50); e.b(0x51); e.b(0x52);
    e.b(0x41); e.b(0x50); e.b(0x41); e.b(0x51); e.b(0x41); e.b(0x52); e.b(0x41); e.b(0x53);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x28);

    e.b(0x48); e.b(0x89); e.b(0xF1);
    e.b(0xBA); e.u32(2);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&VerifyCalcModN4Cb));
    e.b(0xFF); e.b(0xD0);

    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x28);
    e.b(0x41); e.b(0x5B); e.b(0x41); e.b(0x5A); e.b(0x41); e.b(0x59); e.b(0x41); e.b(0x58);
    e.b(0x5A); e.b(0x59); e.b(0x58);
    e.jmp_rel32(eu4_base + eu4::RVA_CalcMod_Clear2_Skip);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

bool RefreshN5Marks(uintptr_t r8, int32_t& out_cnt_a, uint64_t& out_cnt_b) {
    if (!r8) return false;
    int32_t cnt_a = *reinterpret_cast<const int32_t*>(r8 + 0xA4);
    uint64_t cnt_b = *reinterpret_cast<const uint64_t*>(r8 + 0x340);
    out_cnt_a = cnt_a;
    out_cnt_b = cnt_b;
    if (cnt_a < 0 || cnt_a > 4096 || cnt_b > 4096) return false;

    if (++g_n5_cur_epoch_a == 0) {
        memset(g_n5_epoch_a, 0, sizeof(g_n5_epoch_a));
        g_n5_cur_epoch_a = 1;
    }
    if (cnt_a > 0) {
        uintptr_t arr = *reinterpret_cast<const uintptr_t*>(r8 + 0x98);
        if (!arr) return false;
        for (int32_t i = 0; i < cnt_a; ++i) {
            int32_t cid = *reinterpret_cast<const int32_t*>(arr + static_cast<size_t>(i) * 16ULL);
            if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCids) return false;
            g_n5_epoch_a[cid] = g_n5_cur_epoch_a;
        }
    }

    if (++g_n5_cur_epoch_b == 0) {
        memset(g_n5_epoch_b, 0, sizeof(g_n5_epoch_b));
        g_n5_cur_epoch_b = 1;
    }
    if (cnt_b > 0) {
        uintptr_t head = *reinterpret_cast<const uintptr_t*>(r8 + 0x338);
        if (!head) return false;
        uintptr_t cur = *reinterpret_cast<const uintptr_t*>(head);
        uint64_t steps = 0;
        while (cur && cur != head && steps < cnt_b) {
            int32_t cid = *reinterpret_cast<const int32_t*>(cur + 0x10);
            int32_t val = *reinterpret_cast<const int32_t*>(cur + 0x28);
            if (val > 0) {
                if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCids) return false;
                g_n5_epoch_b[cid] = g_n5_cur_epoch_b;
            }
            cur = *reinterpret_cast<const uintptr_t*>(cur);
            ++steps;
        }
        if (cur != head) return false;
    }
    return true;
}

struct N5CompactEntry {
    int32_t         ocid;
    uint32_t        flags;
    const uint32_t* disc_bits;
};
static_assert(sizeof(N5CompactEntry) == 16, "N5CompactEntry must be 16 bytes");

std::vector<N5CompactEntry> g_n5_compact;
int32_t                     g_n5_compact_date      = static_cast<int32_t>(0x80000000u);
const uintptr_t*            g_n5_compact_beg       = nullptr;
const uintptr_t*            g_n5_compact_end       = nullptr;
uint64_t                    g_n5_compact_relig_gen = ~0ULL;
uint64_t                    g_n5_compact_session   = 0;
uint64_t                    g_n5_compact_own_ep    = ~0ULL;
uint32_t                    g_n5_compact_mil_ep    = ~0u;
uint32_t                    g_n5_compact_glob_ep   = ~0u;

void __fastcall RelLoop1FastCb(uintptr_t self_c, const uintptr_t* active_beg, const uintptr_t* active_end) {
    if (!self_c || !active_beg || active_end <= active_beg) return;
    ++g_n5_calls;
    LARGE_INTEGER q0{}, q1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    const uint64_t self_tag = *reinterpret_cast<const uint64_t*>(self_c + 0x20);
    const int32_t  self_cid = static_cast<int32_t>(static_cast<int16_t>(self_tag >> 32));
    const bool check_disc = (((self_tag >> 56) & 0xFF) != 0) && (((self_tag >> 48) & 0xFF) != 7);
    const uint32_t disc_word = static_cast<uint32_t>(self_cid) >> 5;
    const uint32_t disc_mask = 1u << (static_cast<uint32_t>(self_cid) & 31u);

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    int32_t cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : 0;
    const uint64_t rgen    = g_relig_gen.load(std::memory_order_acquire) ^ (g_relig_rebuilds * 0x9E3779B97F4A7C15ULL);
    const uint64_t ses     = eu4_simcache::GetSessionEpoch();
    const uint64_t own_ep  = eu4_simcache::GetProvOwnerEpoch();
    const uint32_t mil_ep  = eu4_simcache::GetMilEpoch();
    const uint32_t glob_ep = eu4_simcache::GetGlobalEpoch();
    const bool rdirty      = g_relig_dirty.load(std::memory_order_acquire);

    if (rdirty || cur_date != g_n5_compact_date || active_beg != g_n5_compact_beg ||
        active_end != g_n5_compact_end || rgen != g_n5_compact_relig_gen ||
        ses != g_n5_compact_session || own_ep != g_n5_compact_own_ep ||
        mil_ep != g_n5_compact_mil_ep || glob_ep != g_n5_compact_glob_ep) {
        const int32_t excl0 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0);
        const int32_t excl1 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1);
        const int32_t excl2 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);

        g_n5_compact.clear();
        size_t total = static_cast<size_t>(active_end - active_beg);
        if (g_n5_compact.capacity() < total) g_n5_compact.reserve(total);

        for (const uintptr_t* it = active_beg; it < active_end; ++it) {
            uintptr_t other = *it;
            if (!other) continue;
            uint64_t otag = *reinterpret_cast<const uint64_t*>(other + 0x20);
            if (((otag >> 56) & 0xFF) == 0) continue;
            uint8_t otype = static_cast<uint8_t>((otag >> 48) & 0xFF);
            if (otype == 7) continue;
            int32_t ocid = static_cast<int32_t>(static_cast<int16_t>(otag >> 32));
            if (ocid == excl0 || ocid == excl1 || ocid == excl2) continue;

            uint32_t fl = (*reinterpret_cast<const int32_t*>(other + 0x1344) == 0) ? 1u : 0u;
            const uint32_t* bits = nullptr;
            uintptr_t ocap = *reinterpret_cast<const uintptr_t*>(other + 0x14B0);
            if (ocap && ((*reinterpret_cast<const uint8_t*>(ocap + 0x959)) & 0x10) != 0) {
                fl |= 2u;
                bits = *reinterpret_cast<const uint32_t* const*>(ocap + 0x5E0);
            }
            g_n5_compact.push_back({ocid, fl, bits});
        }
        g_n5_compact_date      = cur_date;
        g_n5_compact_beg       = active_beg;
        g_n5_compact_end       = active_end;
        g_n5_compact_relig_gen = rgen;
        g_n5_compact_session   = ses;
        g_n5_compact_own_ep    = own_ep;
        g_n5_compact_mil_ep    = mil_ep;
        g_n5_compact_glob_ep   = glob_ep;
    }

    const uintptr_t rel_base = *reinterpret_cast<const uintptr_t*>(self_c + 0x1510);
    const uintptr_t r8_exp   = self_c + 0x14F8;
    int32_t  cnt_a = 0;
    uint64_t cnt_b = 0;
    bool marks_ok = RefreshN5Marks(r8_exp, cnt_a, cnt_b);
    uint32_t my_ep_a = g_n5_cur_epoch_a;
    uint32_t my_ep_b = g_n5_cur_epoch_b;

    const size_t n_comp = g_n5_compact.size();
    const N5CompactEntry* comp = g_n5_compact.data();

    for (size_t idx = 0; idx < n_comp; ++idx) {
        const N5CompactEntry& ce = comp[idx];
        const int32_t ocid = ce.ocid;
        if (ocid == self_cid) continue;

        uintptr_t rel = rel_base ? (rel_base + static_cast<int64_t>(ocid) * 72LL) : 0;
        if (!rel) continue;

        const bool r8_match = marks_ok && ocid >= 0 && static_cast<uint32_t>(ocid) < kMaxCids &&
                              (*reinterpret_cast<const uintptr_t*>(rel) == r8_exp) &&
                              (*reinterpret_cast<const int16_t*>(rel + 0x14) == ocid);
        const bool has_a = !r8_match || (g_n5_epoch_a[ocid] == my_ep_a);
        const bool has_b = !r8_match || (g_n5_epoch_b[ocid] == my_ep_b);
        const bool other_dead = (ce.flags & 1u) != 0;

        auto verify_n5_skip = [&](const char* kind_lbl, bool call_undisc) {
            uint8_t snap[72];
            memcpy(snap, reinterpret_cast<const void*>(rel), 72);
            const int32_t  pre_a = *reinterpret_cast<const int32_t*>(r8_exp + 0xA4);
            const uint64_t pre_b = *reinterpret_cast<const uint64_t*>(r8_exp + 0x340);
            if (call_undisc) g_fn_rel_a6bcf0(reinterpret_cast<void*>(rel));
            else             g_fn_rel_a6bee0(reinterpret_cast<void*>(rel), 0);
            ++g_n5_verified;
            const int32_t  post_a = *reinterpret_cast<const int32_t*>(r8_exp + 0xA4);
            const uint64_t post_b = *reinterpret_cast<const uint64_t*>(r8_exp + 0x340);
            if (memcmp(snap, reinterpret_cast<const void*>(rel), 72) != 0 || post_a != pre_a || post_b != pre_b) {
                ++g_n5_mismatches;
                if (g_n5_mismatch_logged < 16) {
                    ++g_n5_mismatch_logged;
                    char buf[200];
                    sprintf_s(buf, "[N5_VERIFY MISMATCH #%u] %s self=%d other=%d undisc=%d cntA=%d->%d cntB=%llu->%llu",
                              g_n5_mismatch_logged, kind_lbl, self_cid, ocid, call_undisc ? 1 : 0, pre_a, post_a,
                              static_cast<unsigned long long>(pre_b), static_cast<unsigned long long>(post_b));
                    AppendLog(buf);
                }
            }
        };

        if (other_dead && !has_a && !has_b) {
            if (!g_cfg.verify_rk) {
                ++g_n5_skip_dead;
                continue;
            }
            bool undisc_v = false;
            if (check_disc && (ce.flags & 2u) != 0) {
                if (!ce.disc_bits || (ce.disc_bits[disc_word] & disc_mask) == 0) undisc_v = true;
            }
            verify_n5_skip("dead_skip", undisc_v);
            continue;
        }

        bool undisc = false;
        if (check_disc && (ce.flags & 2u) != 0) {
            if (!ce.disc_bits || (ce.disc_bits[disc_word] & disc_mask) == 0) undisc = true;
        }

        if (undisc) {
            if (!has_b) {
                if (!g_cfg.verify_rk) {
                    ++g_n5_skip_undisc;
                    continue;
                }
                verify_n5_skip("undisc_skip", true);
                continue;
            }
            ++g_n5_exec;
            g_fn_rel_a6bcf0(reinterpret_cast<void*>(rel));
        } else {
            if (other_dead && !has_a) {
                if (!g_cfg.verify_rk) {
                    ++g_n5_skip_dead;
                    continue;
                }
                verify_n5_skip("dead_disc_skip", false);
                continue;
            }
            ++g_n5_exec;
            g_fn_rel_a6bee0(reinterpret_cast<void*>(rel), other_dead ? 0 : 1);
        }

        if (marks_ok) {
            int32_t cur_a = *reinterpret_cast<const int32_t*>(r8_exp + 0xA4);
            uint64_t cur_b = *reinterpret_cast<const uint64_t*>(r8_exp + 0x340);
            if (g_n5_cur_epoch_a != my_ep_a || g_n5_cur_epoch_b != my_ep_b ||
                cur_a != cnt_a || cur_b != cnt_b) {
                marks_ok = RefreshN5Marks(r8_exp, cnt_a, cnt_b);
                my_ep_a = g_n5_cur_epoch_a;
                my_ep_b = g_n5_cur_epoch_b;
            }
        }
    }

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_n5_total_qpc += (q1.QuadPart - q0.QuadPart);
    }
}

void* EmitRelLoop1Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};

    e.b(0x4C); e.b(0x89); e.b(0xE1);
    e.b(0x48); e.b(0x8B); e.b(0x55); e.b(0x18);
    e.b(0x4C); e.b(0x8B); e.b(0x00);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&RelLoop1FastCb));
    e.b(0xFF); e.b(0xD0);
    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x20);
    e.jmp_rel32(eu4_base + eu4::RVA_RelLoop1_Exit);

    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall RkSparseBorderDivCb(uintptr_t ctry, int32_t border_total) {
    if (!ctry || border_total <= 0) return;
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cmgr) return;
    const int32_t ctry_cnt = *reinterpret_cast<const int32_t*>(cmgr + 0x100);
    if (ctry_cnt <= 0) return;

    auto* arr_beg = *reinterpret_cast<int32_t* const*>(ctry + 0x1C38);
    auto* arr_end = *reinterpret_cast<int32_t* const*>(ctry + 0x1C40);
    if (!arr_beg || arr_end <= arr_beg) return;
    const int32_t arr_n = static_cast<int32_t>(arr_end - arr_beg);
    const int32_t lim   = (ctry_cnt < arr_n) ? ctry_cnt : arr_n;

    const auto* nb_beg = *reinterpret_cast<const uint64_t* const*>(ctry + 0x1A90);
    const auto* nb_end = *reinterpret_cast<const uint64_t* const*>(ctry + 0x1A98);
    const size_t nbc = (nb_beg && nb_end >= nb_beg) ? static_cast<size_t>(nb_end - nb_beg) : 0u;

    if (nbc <= 256u) {
        int32_t seen[256];
        uint32_t seen_cnt = 0u;
        const int64_t denom = static_cast<int64_t>(border_total);
        for (size_t i = 0; i < nbc; ++i) {
            const int32_t cid = static_cast<int32_t>(static_cast<int16_t>(nb_beg[i] >> 32));
            if (cid < 0 || cid >= lim) continue;
            bool dup = false;
            for (uint32_t j = 0; j < seen_cnt; ++j) {
                if (seen[j] == cid) { dup = true; break; }
            }
            if (dup) continue;
            seen[seen_cnt++] = cid;
            const int32_t cur = arr_beg[cid];
            if (cur != 0) {
                arr_beg[cid] = static_cast<int32_t>((static_cast<int64_t>(cur) * 1000LL) / denom);
            }
        }
        ++g_wm_rk_border_div_sparse;
        if (g_cfg.verify_rk) {
            for (int32_t k = 0; k < lim; ++k) {
                if (arr_beg[k] == 0) continue;
                bool in_nb = false;
                for (uint32_t j = 0; j < seen_cnt; ++j) {
                    if (seen[j] == k) { in_nb = true; break; }
                }
                if (!in_nb) {
                    ++g_verify_mismatches;
                    arr_beg[k] = static_cast<int32_t>((static_cast<int64_t>(arr_beg[k]) * 1000LL) / denom);
                }
            }
        }
        return;
    }

    const int64_t denom = static_cast<int64_t>(border_total);
    for (int32_t k = 0; k < lim; ++k) {
        const int32_t cur = arr_beg[k];
        if (cur != 0) {
            arr_beg[k] = static_cast<int32_t>((static_cast<int64_t>(cur) * 1000LL) / denom);
        }
    }
}

void* EmitRkBorderDivStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};
    e.b(0x8B); e.b(0xD1);
    e.b(0x48); e.b(0x8B); e.b(0xCF);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&RkSparseBorderDivCb));
    e.b(0xFF); e.b(0xD0);
    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x20);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_BorderDivExit);
    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall RkSparseZero1C38Cb(uintptr_t ctry) {
    if (!ctry) return;
    auto* b1 = *reinterpret_cast<int32_t* const*>(ctry + 0x1C38);
    auto* e1 = *reinterpret_cast<int32_t* const*>(ctry + 0x1C40);
    auto* b2 = *reinterpret_cast<int32_t* const*>(ctry + 0x1C50);
    auto* e2 = *reinterpret_cast<int32_t* const*>(ctry + 0x1C58);
    const size_t sz1 = (b1 && e1 > b1) ? static_cast<size_t>(reinterpret_cast<uintptr_t>(e1) - reinterpret_cast<uintptr_t>(b1)) : 0u;
    const size_t sz2 = (b2 && e2 > b2) ? static_cast<size_t>(reinterpret_cast<uintptr_t>(e2) - reinterpret_cast<uintptr_t>(b2)) : 0u;
    const int32_t cid = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(ctry + 0x20)) >> 32));
    const uint64_t ses = eu4_simcache::GetSessionEpoch();

    if (cid >= 0 && static_cast<uint32_t>(cid) < kMaxCids &&
        ctry == g_rk_prior_ctry && g_rk_prior_nb_cnt <= kWmPriorNbMax &&
        g_rk_sparse_ses[cid] == ses &&
        g_rk_last_1c38_ptr[cid] == reinterpret_cast<uintptr_t>(b1) && g_rk_last_1c38_bytes[cid] == sz1 &&
        g_rk_last_1c50_ptr[cid] == reinterpret_cast<uintptr_t>(b2) && g_rk_last_1c50_bytes[cid] == sz2) {
        const int32_t n1 = static_cast<int32_t>(sz1 >> 2);
        const int32_t n2 = static_cast<int32_t>(sz2 >> 2);
        for (uint32_t i = 0; i < g_rk_prior_nb_cnt; ++i) {
            const int32_t nb = static_cast<int32_t>(g_rk_prior_nbs[i]);
            if (nb >= 0 && nb < n1) b1[nb] = 0;
            if (nb >= 0 && nb < n2) b2[nb] = 0;
        }
        ++g_wm_rk_zero_sparse;
        if (g_cfg.verify_rk) {
            for (int32_t k = 0; k < n1; ++k) { if (b1[k] != 0) { ++g_verify_mismatches; b1[k] = 0; } }
            for (int32_t k = 0; k < n2; ++k) { if (b2[k] != 0) { ++g_verify_mismatches; b2[k] = 0; } }
        }
        return;
    }

    if (sz1 > 0u) std::memset(b1, 0, sz1);
    if (sz2 > 0u) std::memset(b2, 0, sz2);
    if (cid >= 0 && static_cast<uint32_t>(cid) < kMaxCids) {
        g_rk_sparse_ses[cid]      = ses;
        g_rk_last_1c38_ptr[cid]   = reinterpret_cast<uintptr_t>(b1);
        g_rk_last_1c38_bytes[cid] = sz1;
        g_rk_last_1c50_ptr[cid]   = reinterpret_cast<uintptr_t>(b2);
        g_rk_last_1c50_bytes[cid] = sz2;
    }
}

void* EmitRkZero1C38Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};
    e.b(0x48); e.b(0x8B); e.b(0xCF);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&RkSparseZero1C38Cb));
    e.b(0xFF); e.b(0xD0);
    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x20);
    e.b(0x45); e.b(0x33); e.b(0xF6);        // xor r14d, r14d (required by 0x94038E+)
    e.jmp_rel32(eu4_base + eu4::RVA_RK_Zero1C38Exit);
    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall RkFastZero2060Cb(uintptr_t ctry) {
    if (!ctry) return;
    static constexpr uint32_t kVecOffs[5] = { 0x2060u, 0x2078u, 0x20C0u, 0x20D8u, 0x2090u };
    for (uint32_t off : kVecOffs) {
        auto* b = *reinterpret_cast<uint8_t* const*>(ctry + off);
        auto* e = *reinterpret_cast<uint8_t* const*>(ctry + off + 8u);
        if (b && e > b) {
            std::memset(b, 0, static_cast<size_t>(e - b));
        }
    }
}

void* EmitRkZero2060Stub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    StubEmit e{buf, 0};
    e.b(0x48); e.b(0x8B); e.b(0xCF);
    e.b(0x48); e.b(0x83); e.b(0xEC); e.b(0x20);
    e.b(0x48); e.b(0xB8); e.u64(reinterpret_cast<uint64_t>(&RkFastZero2060Cb));
    e.b(0xFF); e.b(0xD0);
    e.b(0x48); e.b(0x83); e.b(0xC4); e.b(0x20);
    e.b(0x45); e.b(0x33); e.b(0xF6);
    e.jmp_rel32(eu4_base + eu4::RVA_RK_Zero2060Exit);
    FlushInstructionCache(GetCurrentProcess(), buf, e.n);
    return buf;
}

void __fastcall Hook_AddBorderProvince(void* ctry_void, void* prov_void, int32_t* border_total) {
    const StaticAdjSnap* snap = g_static_adj_snap.load(std::memory_order_acquire);
    if (!snap || !ctry_void || !prov_void || !border_total || snap->fwd_adj_off.empty()) {
        g_orig_add_border_prov(ctry_void, prov_void, border_total);
        return;
    }
    const auto* prov = reinterpret_cast<const uint8_t*>(prov_void);
    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
    if (pid <= 0 || pid >= snap->max_pid) {
        g_orig_add_border_prov(ctry_void, prov_void, border_total);
        return;
    }
    const uint32_t e0 = snap->fwd_adj_off[static_cast<size_t>(pid)];
    const uint32_t e1 = snap->fwd_adj_off[static_cast<size_t>(pid) + 1u];
    if (e0 == e1) {
        ++g_wm_rk_addborder_skip;
        return;
    }

    const int16_t my_cid = static_cast<int16_t>(
        (*reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(ctry_void) + 0x20)) >> 32);
    const uintptr_t prov_base = snap->prov_base;
    const int32_t* dst = snap->fwd_adj_dst.data();

    bool has_foreign = false;
    for (uint32_t e = e0; e < e1; ++e) {
        if (e + 2u < e1) {
            const uintptr_t pf_p = prov_base + static_cast<size_t>(dst[e + 2u]) * eu4::OFF_Province_Stride;
            _mm_prefetch(reinterpret_cast<const char*>(pf_p + 0x468), _MM_HINT_T0);
        }
        const uintptr_t nb = prov_base + static_cast<size_t>(dst[e]) * eu4::OFF_Province_Stride;
        uint64_t tag = *reinterpret_cast<const uint64_t*>(nb + 0x468);
        if ((tag >> 56) == 0ULL) {
            tag = *reinterpret_cast<const uint64_t*>(nb + 0x488);
        }
        if ((tag >> 56) != 0ULL && static_cast<int16_t>(tag >> 32) != my_cid) {
            has_foreign = true;
            break;
        }
    }

    if (!has_foreign) {
        ++g_wm_rk_addborder_skip;
        if (g_cfg.verify_rk) {
            const int32_t bt_before = *border_total;
            const uintptr_t end_before = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(ctry_void) + 0x1A98);
            g_orig_add_border_prov(ctry_void, prov_void, border_total);
            const uintptr_t end_after = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(ctry_void) + 0x1A98);
            if (*border_total != bt_before || end_after != end_before) {
                ++g_verify_mismatches;
            }
        }
        return;
    }

    g_orig_add_border_prov(ctry_void, prov_void, border_total);
}

void __fastcall Hook_BorderStampRebuild(void* bs_void, void* ctry_void) {
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!bs_void || !ctry_void || !gs) {
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        return;
    }
    const StaticAdjSnap* snap = g_static_adj_snap.load(std::memory_order_acquire);
    const uintptr_t cur_prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    const int32_t   cur_all_prov_cnt = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_AllProvCnt);
    if (!snap || snap->prov_base != cur_prov_base || snap->all_prov_cnt != cur_all_prov_cnt) {
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        return;
    }
    auto* bs   = reinterpret_cast<uint8_t*>(bs_void);
    auto* ctry = reinterpret_cast<const uint8_t*>(ctry_void);
    int32_t* arr = *reinterpret_cast<int32_t* const*>(bs + 0x00u);
    if (!arr) {
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        return;
    }

    const int32_t max_pid = snap->max_pid;
    const uint32_t* adj_off = snap->fwd_adj_off.data();
    const int32_t*  adj_dst = snap->fwd_adj_dst.data();
    if (max_pid <= 1 || snap->fwd_adj_off.size() < static_cast<size_t>(max_pid) + 1u) {
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        return;
    }

    std::vector<int32_t> snap_before;
    std::vector<int32_t> snap_fast;
    const int32_t prev_stamp = *reinterpret_cast<const int32_t*>(bs + 0x08u);
    if (g_cfg.verify_rk) {
        snap_before.assign(arr, arr + max_pid);
    }

    const int32_t stamp = prev_stamp + 1;
    *reinterpret_cast<int32_t*>(bs + 0x08u) = stamp;

    const int32_t owned_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344u);
    if (owned_cnt == 0 && ctry[0x26u] != 7u) {
        g_wn_border_stamp_fast.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    auto stamp_pid = [&](int32_t pid) noexcept -> bool {
        if (pid <= 0 || pid >= max_pid) return false;
        arr[pid] = stamp;
        const uint32_t e0 = adj_off[static_cast<size_t>(pid)];
        const uint32_t e1 = adj_off[static_cast<size_t>(pid) + 1u];
        for (uint32_t e = e0; e < e1; ++e) {
            arr[adj_dst[e]] = stamp;
        }
        return true;
    };

    bool ok = true;
    for (const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1348u);
         node != nullptr;
         node = *reinterpret_cast<const uint8_t* const*>(node + 0x10u)) {
        if (!stamp_pid(*reinterpret_cast<const int32_t*>(node))) { ok = false; break; }
    }
    if (ok) {
        const int32_t n_own = *reinterpret_cast<const int32_t*>(ctry + 0x1344u);
        const int32_t* pids = *reinterpret_cast<const int32_t* const*>(ctry + 0x1338u);
        if (pids && n_own > 0) {
            for (int32_t i = 0; i < n_own; ++i) {
                if (!stamp_pid(pids[i])) { ok = false; break; }
            }
        }
    }
    if (ok) {
        for (const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(ctry + 0xD18u);
             node != nullptr;
             node = *reinterpret_cast<const uint8_t* const*>(node + 0x10u)) {
            const uint8_t* unit = *reinterpret_cast<const uint8_t* const*>(node);
            if (!unit) continue;
            const uint8_t* prov = *reinterpret_cast<const uint8_t* const*>(unit + 0xE8u);
            if (!prov) continue;
            if (!stamp_pid(*reinterpret_cast<const int32_t*>(prov + 0x20u))) { ok = false; break; }
        }
    }

    if (!ok) {
        *reinterpret_cast<int32_t*>(bs + 0x08u) = prev_stamp;
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        return;
    }

    g_wn_border_stamp_fast.fetch_add(1u, std::memory_order_relaxed);
    if (g_cfg.verify_rk) {
        snap_fast.assign(arr, arr + max_pid);
        std::memcpy(arr, snap_before.data(), static_cast<size_t>(max_pid) * sizeof(int32_t));
        *reinterpret_cast<int32_t*>(bs + 0x08u) = prev_stamp;
        g_orig_border_stamp_rebuild(bs_void, ctry_void);
        if (std::memcmp(arr, snap_fast.data(), static_cast<size_t>(max_pid) * sizeof(int32_t)) != 0) {
            g_wn_border_stamp_mm.fetch_add(1u, std::memory_order_relaxed);
        }
    }
}

}

bool InitRkAccel(uintptr_t eu4_base, const RkConfig& cfg) {
    g_eu4_base = eu4_base;
    g_cfg = cfg;
    LARGE_INTEGER freq{}, q0{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&q0);
    g_rk_qpc_to_ms = freq.QuadPart ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;
    g_rk_init_qpc = q0.QuadPart;
    perf_hook::InitNearPool(eu4_base);

    g_fn_top_overlord    = reinterpret_cast<FnGetTopOverlord>(eu4_base + eu4::RVA_Fn_GetTopOverlord);
    g_fn_same_cont_dist  = reinterpret_cast<FnSameContOrDist>(eu4_base + eu4::RVA_Fn_SameContOrDist);
    g_fn_get_tordesillas = reinterpret_cast<FnGetTordesillas>(eu4_base + eu4::RVA_Fn_GetTordesillas);
    g_fn_rk_2c6370       = reinterpret_cast<FnBoolPtr1>(eu4_base + eu4::RVA_Fn_RkCheck2C6370);
    g_fn_ai_calc_one     = reinterpret_cast<FnAiCalcOne>(eu4_base + eu4::RVA_Fn_AiCalcProvValOne);
    g_fn_ai_par_for      = reinterpret_cast<FnAiParFor>(eu4_base + eu4::RVA_Fn_AiParFor191F30);
    g_fn_ai_commit       = reinterpret_cast<FnAiCommit>(eu4_base + eu4::RVA_Fn_AiCommitProvVal);
    g_fn_get_gov         = reinterpret_cast<FnPtr1>(eu4_base + eu4::RVA_GetCountryGov);
    g_fn_harm_7b30d0     = reinterpret_cast<FnPtr1>(eu4_base + eu4::RVA_Fn_GovHarmCheck7B30D0);
    g_fn_ctry_40a790     = reinterpret_cast<FnBoolPtr1>(eu4_base + eu4::RVA_Fn_CtryCheck40A790);
    g_fn_ai_099e40       = reinterpret_cast<FnBoolPtr1>(eu4_base + eu4::RVA_Fn_AiCheck099E40);
    g_fn_check_dlc       = reinterpret_cast<FnCheckDlc>(eu4_base + eu4::RVA_CheckDlcFlag);
    g_fn_rel_update_truce = eu4::kHookUpdateTruce.rva
        ? reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::kHookUpdateTruce.rva)
        : nullptr;
    g_fn_clist_push_tag   = eu4::RVA_Fn_CListPushTag
        ? reinterpret_cast<FnCListPushTag>(eu4_base + eu4::RVA_Fn_CListPushTag)
        : nullptr;
    g_fn_rel_a67550       = reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::RVA_Fn_RelLoop2_A67550);
    g_fn_rel_a70000       = reinterpret_cast<FnPtr1>(eu4_base + eu4::RVA_Fn_RelLoop2_A70000);
    g_fn_cm_dtor          = reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::RVA_Fn_CalcMod_Dtor93AE10);
    g_fn_cm_ctor          = reinterpret_cast<FnVoidPtr2>(eu4_base + eu4::RVA_Fn_CalcMod_Ctor939EF0);
    g_fn_rel_a6bcf0       = reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::RVA_Fn_RelLoop1_A6BCF0);
    g_fn_rel_a6bee0       = reinterpret_cast<FnVoidPtr1U8>(eu4_base + eu4::RVA_Fn_RelLoop1_A6BEE0);
    g_fn_check_35a470     = eu4::kHookCtryCheck35A470.rva
        ? reinterpret_cast<FnCheck35A470>(eu4_base + eu4::kHookCtryCheck35A470.rva)
        : nullptr;

    bool ok = true;
    bool need_dirty_hooks = (cfg.fast_refresh_knowledge || cfg.fast_ai_prov_val);
    bool dirty_hooks_ok = true;

    if (need_dirty_hooks) {
        bool dpre = perf_hook::CheckPrologue(eu4_base + eu4::kHookProvSetOwner.rva,
                                             eu4::kHookProvSetOwner.prologue, eu4::kHookProvSetOwner.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvSetOwner2.rva,
                                             eu4::kHookProvSetOwner2.prologue, eu4::kHookProvSetOwner2.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvSetOwner3.rva,
                                             eu4::kHookProvSetOwner3.prologue, eu4::kHookProvSetOwner3.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvSetReligion.rva,
                                             eu4::kHookProvSetReligion.prologue, eu4::kHookProvSetReligion.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvAddCore.rva,
                                             eu4::kHookProvAddCore.prologue, eu4::kHookProvAddCore.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvRemCore.rva,
                                             eu4::kHookProvRemCore.prologue, eu4::kHookProvRemCore.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvXferClaim.rva,
                                             eu4::kHookProvXferClaim.prologue, eu4::kHookProvXferClaim.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvAddClaim.rva,
                                             eu4::kHookProvAddClaim.prologue, eu4::kHookProvAddClaim.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookProvRemClaim.rva,
                                             eu4::kHookProvRemClaim.prologue, eu4::kHookProvRemClaim.len);
        if (dpre) {
            perf_hook::PatchTransaction txn(false);
            dirty_hooks_ok = InstallDirtyMutatorHook<kMutSetOwner,    false>(eu4_base, eu4::kHookProvSetOwner,   &g_relig_ring, &g_relig_dirty, &g_cc_ring, &g_cc_dirty, &g_prov_owner_seq) &&
                             InstallDirtyMutatorHook<kMutSetOwner2,   false>(eu4_base, eu4::kHookProvSetOwner2,  &g_relig_ring, &g_relig_dirty, &g_cc_ring, &g_cc_dirty, &g_prov_owner_seq) &&
                             InstallDirtyMutatorHook<kMutSetOwner3,   false>(eu4_base, eu4::kHookProvSetOwner3,  &g_relig_ring, &g_relig_dirty, &g_cc_ring, &g_cc_dirty, &g_prov_owner_seq) &&
                             InstallDirtyMutatorHook<kMutSetReligion, false>(eu4_base, eu4::kHookProvSetReligion,&g_relig_ring, &g_relig_dirty) &&
                             InstallDirtyMutatorHook<kMutAddCore,     true >(eu4_base, eu4::kHookProvAddCore,    &g_cc_ring,    &g_cc_dirty,    nullptr,    nullptr,     &g_prov_cc_seq) &&
                             InstallDirtyMutatorHook<kMutRemCore,     false>(eu4_base, eu4::kHookProvRemCore,    &g_cc_ring,    &g_cc_dirty,    nullptr,    nullptr,     &g_prov_cc_seq) &&
                             InstallDirtyMutatorHook<kMutXferClaim,   false>(eu4_base, eu4::kHookProvXferClaim,  &g_cc_ring,    &g_cc_dirty,    nullptr,    nullptr,     &g_prov_cc_seq) &&
                             InstallDirtyMutatorHook<kMutAddClaim,    true >(eu4_base, eu4::kHookProvAddClaim,   &g_cc_ring,    &g_cc_dirty,    nullptr,    nullptr,     &g_prov_cc_seq) &&
                             InstallDirtyMutatorHook<kMutRemClaim,    false>(eu4_base, eu4::kHookProvRemClaim,   &g_cc_ring,    &g_cc_dirty,    nullptr,    nullptr,     &g_prov_cc_seq);
            if (dirty_hooks_ok) {
                txn.Commit();
                eu4_simcache::RegisterProvOwnerCounter(&g_prov_owner_seq);
                eu4_simcache::RegisterProvCoreClaimCounter(&g_prov_cc_seq);
            }
        } else {
            dirty_hooks_ok = false;
        }
    }

    if (cfg.fast_refresh_knowledge) {
        static const unsigned char kOuterLoopBytes[8] = {0x4C, 0x8B, 0x26, 0x4C, 0x89, 0x64, 0x24, 0x40};
        static const unsigned char kOuterBytes[5]     = {0x41, 0xF6, 0x45, 0x46, 0x02};
        static const unsigned char kMidStartBytes[8]  = {0x45, 0x32, 0xFF, 0x32, 0xC9, 0x45, 0x32, 0xC0};
        static const unsigned char kMidEndBytes[8]    = {0x41, 0xF6, 0xDF, 0x1A, 0xD2, 0x80, 0xE2, 0x10};

        bool outer_loop_ok = perf_hook::CheckPrologue(eu4_base + eu4::RVA_RK_OuterLoopTop, kOuterLoopBytes, 8);
        bool pre_ok = dirty_hooks_ok &&
                      perf_hook::CheckPrologue(eu4_base + eu4::kHookRefreshKnowledge.rva,
                                               eu4::kHookRefreshKnowledge.prologue, eu4::kHookRefreshKnowledge.len) &&
                      perf_hook::CheckPrologue(eu4_base + eu4::RVA_RK_OuterFastSite, kOuterBytes, 5) &&
                      perf_hook::CheckPrologue(eu4_base + eu4::RVA_RK_InnerLoopStart, kMidStartBytes, 8) &&
                      perf_hook::CheckPrologue(eu4_base + eu4::RVA_RK_InnerLoopEnd, kMidEndBytes, 8);

        if (pre_ok) {
            void* mid_stub = cfg.verify_rk ? EmitRkVerifyMidStub(eu4_base) : EmitRkFastMidStub(eu4_base);
            perf_hook::PatchTransaction txn(false);
            bool h1 = perf_hook::InstallHookNear5(eu4::kHookRefreshKnowledge.name,
                                                  eu4_base + eu4::kHookRefreshKnowledge.rva,
                                                  eu4::kHookRefreshKnowledge.prologue,
                                                  eu4::kHookRefreshKnowledge.len,
                                                  eu4::kHookRefreshKnowledge.near_len,
                                                  reinterpret_cast<void*>(&DetourRefreshKnowledge),
                                                  reinterpret_cast<void**>(&g_orig_rk));
            bool h4 = false;
            if (h1 && mid_stub) {
                if (cfg.verify_rk) {
                    h4 = perf_hook::InstallRawNear5Jump("RK_VerifyEnd",
                                                        eu4_base + eu4::RVA_RK_InnerLoopEnd,
                                                        kMidEndBytes, 5, mid_stub);
                } else {
                    h4 = perf_hook::InstallRawNear5Jump("RK_FastMid",
                                                        eu4_base + eu4::RVA_RK_InnerLoopStart,
                                                        kMidStartBytes, 5, mid_stub);
                    if (h4 && outer_loop_ok && g_fn_check_35a470 != nullptr) {
                        void* sweep_stub = EmitRkOuterLoopSweepStub(eu4_base);
                        if (sweep_stub) {
                            g_rk_outer_installed = perf_hook::InstallRawNear5Jump("RK_OuterSweep",
                                                                                  eu4_base + eu4::RVA_RK_OuterLoopTop,
                                                                                  kOuterLoopBytes, 8, sweep_stub);
                        }
                    }
                    if (h4 && !g_rk_outer_installed) {
                        void* outer_stub = EmitRkOuterFastStub(eu4_base);
                        if (outer_stub) {
                            g_rk_outer_installed = perf_hook::InstallRawNear5Jump("RK_OuterFast",
                                                                                  eu4_base + eu4::RVA_RK_OuterFastSite,
                                                                                  kOuterBytes, 5, outer_stub);
                        }
                    }
                }
            }
            g_rk_installed = (h1 && h4);
            if (g_rk_installed) {
                txn.Commit();
            } else {
                g_rk_outer_installed = false;
            }
            ok &= g_rk_installed;

            if (g_rk_installed) {
                bool m2_div_ok = false, m2_z1_ok = false, m2_z2_ok = false;
                if (eu4::RVA_RK_BorderDivStart && eu4::RVA_RK_BorderDivExit) {
                    const uint8_t* pdiv = reinterpret_cast<const uint8_t*>(eu4_base + eu4::RVA_RK_BorderDivStart);
                    if (pdiv[0] == 0x45u && pdiv[1] == 0x8Bu && pdiv[2] == 0xDCu && pdiv[3] == 0x48u && pdiv[4] == 0x8Bu) {
                        void* s_div = EmitRkBorderDivStub(eu4_base);
                        if (s_div) {
                            m2_div_ok = perf_hook::InstallRawNear5Jump(
                                "RK_M2_BorderDiv", eu4_base + eu4::RVA_RK_BorderDivStart, pdiv, 10u, s_div);
                        }
                    }
                }
                if (eu4::RVA_RK_Zero1C38Start && eu4::RVA_RK_Zero1C38Exit) {
                    const uint8_t* pz1 = reinterpret_cast<const uint8_t*>(eu4_base + eu4::RVA_RK_Zero1C38Start);
                    if (pz1[0] == 0x48u && pz1[1] == 0x8Du && pz1[2] == 0x97u) {
                        void* s_z1 = EmitRkZero1C38Stub(eu4_base);
                        if (s_z1) {
                            m2_z1_ok = perf_hook::InstallRawNear5Jump(
                                "RK_M2_Zero1C38", eu4_base + eu4::RVA_RK_Zero1C38Start, pz1, 7u, s_z1);
                        }
                    }
                }
                if (eu4::RVA_RK_Zero2060Start && eu4::RVA_RK_Zero2060Exit) {
                    const uint8_t* pz2 = reinterpret_cast<const uint8_t*>(eu4_base + eu4::RVA_RK_Zero2060Start);
                    if (pz2[0] == 0x48u && pz2[1] == 0x8Bu && pz2[2] == 0x87u) {
                        void* s_z2 = EmitRkZero2060Stub(eu4_base);
                        if (s_z2) {
                            m2_z2_ok = perf_hook::InstallRawNear5Jump(
                                "RK_M2_Zero2060", eu4_base + eu4::RVA_RK_Zero2060Start, pz2, 7u, s_z2);
                        }
                    }
                }
                g_wm_rk_sparse_installed = (m2_div_ok && m2_z1_ok && m2_z2_ok);

                if (eu4::kHookAddBorderProv.rva && eu4::kHookAddBorderProv.near_len >= 5u &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookAddBorderProv.rva,
                                             eu4::kHookAddBorderProv.prologue, eu4::kHookAddBorderProv.len)) {
                    g_wm_addborder_installed = perf_hook::InstallHookNear5(
                        eu4::kHookAddBorderProv.name,
                        eu4_base + eu4::kHookAddBorderProv.rva,
                        eu4::kHookAddBorderProv.prologue,
                        eu4::kHookAddBorderProv.len,
                        eu4::kHookAddBorderProv.near_len,
                        reinterpret_cast<void*>(&Hook_AddBorderProvince),
                        reinterpret_cast<void**>(&g_orig_add_border_prov));
                }
                if (eu4::kHookBorderStampRebuild.rva && eu4::kHookBorderStampRebuild.near_len >= 5u &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookBorderStampRebuild.rva,
                                             eu4::kHookBorderStampRebuild.prologue, eu4::kHookBorderStampRebuild.len)) {
                    g_wn_bstamp_installed = perf_hook::InstallHookNear5(
                        eu4::kHookBorderStampRebuild.name,
                        eu4_base + eu4::kHookBorderStampRebuild.rva,
                        eu4::kHookBorderStampRebuild.prologue,
                        eu4::kHookBorderStampRebuild.len,
                        eu4::kHookBorderStampRebuild.near_len,
                        reinterpret_cast<void*>(&Hook_BorderStampRebuild),
                        reinterpret_cast<void**>(&g_orig_border_stamp_rebuild));
                }
            }

            char buf[280];
            sprintf_s(buf, "  [A1] RefreshKnowledge O(P_own) (%s, outer_sweep=%d, M2_sparse=%d, M2_addb=%d, N86_bstamp=%d): %s",
                      cfg.verify_rk ? "SHADOW_VERIFY" : "FAST_ACCEL", g_rk_outer_installed ? 1 : 0,
                      g_wm_rk_sparse_installed ? 1 : 0, g_wm_addborder_installed ? 1 : 0,
                      g_wn_bstamp_installed ? 1 : 0,
                      g_rk_installed ? "OK" : "FAILED");
            AppendLog(buf);
        } else {
            AppendLog("  [A1] RefreshKnowledge prologue/mid-site mismatch — skipped!");
            ok = false;
        }
    }

    if (cfg.fast_truce_check && !cfg.verify_rk) {
        bool pre_ok = perf_hook::CheckPrologue(eu4_base + eu4::kHookUpdateTruce.rva,
                                               eu4::kHookUpdateTruce.prologue, eu4::kHookUpdateTruce.len);
        if (pre_ok) {
            void* stub = EmitFastUpdateTruceStub(eu4_base);
            if (stub) {
                g_truce_installed = perf_hook::InstallRawNear5Jump(eu4::kHookUpdateTruce.name,
                                                                   eu4_base + eu4::kHookUpdateTruce.rva,
                                                                   eu4::kHookUpdateTruce.prologue, 5, stub);
            }
            ok &= g_truce_installed;
            char buf[180];
            sprintf_s(buf, "  [A2] CRelation::UpdateTruce 40B Leaf Fast-Path: %s",
                      g_truce_installed ? "OK" : "FAILED");
            AppendLog(buf);
        } else {
            AppendLog("  [A2] CRelation::UpdateTruce prologue mismatch — skipped!");
            ok = false;
        }
    }

    if (cfg.fast_rel_noop) {
        bool p1 = perf_hook::CheckPrologue(eu4_base + eu4::kHookRelCheckA758C0.rva,
                                           eu4::kHookRelCheckA758C0.prologue, eu4::kHookRelCheckA758C0.len);
        bool p2 = perf_hook::CheckPrologue(eu4_base + eu4::kHookRelUndA6BCF0.rva,
                                           eu4::kHookRelUndA6BCF0.prologue, eu4::kHookRelUndA6BCF0.len);
        bool p3 = perf_hook::CheckPrologue(eu4_base + eu4::kHookCtryCheck35A470.rva,
                                           eu4::kHookCtryCheck35A470.prologue, eu4::kHookCtryCheck35A470.len);
        static const unsigned char kRelLoop1Bytes[8] = {0x48, 0x8B, 0x18, 0x0F, 0x1F, 0x44, 0x00, 0x00};
        static const unsigned char kRelLoop2Bytes[5] = {0x44, 0x8B, 0xEE, 0x8B, 0xD6};
        static const unsigned char kCmClear1Bytes[7] = {0x4C, 0x8D, 0xBE, 0xC0, 0x28, 0x00, 0x00};
        static const unsigned char kCmClear2Bytes[7] = {0x4C, 0x8D, 0x79, 0x08, 0x48, 0x8B, 0xF1};
        static const unsigned char kWarRepBytes[7]   = {0x48, 0x8D, 0x95, 0x78, 0x02, 0x00, 0x00};
        static const unsigned char kLoopCBytes[15]   = {0x48, 0x8B, 0x18, 0x0F, 0x1F, 0x40, 0x00, 0x0F, 0x1F, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00};
        bool p4 = perf_hook::CheckPrologue(eu4_base + eu4::RVA_RelLoop2_Start, kRelLoop2Bytes, 5);
        bool p5 = perf_hook::CheckPrologue(eu4_base + eu4::RVA_CalcMod_Clear1_Start, kCmClear1Bytes, 7) &&
                  perf_hook::CheckPrologue(eu4_base + eu4::RVA_CalcMod_Clear2_Start, kCmClear2Bytes, 7);
        bool p6 = perf_hook::CheckPrologue(eu4_base + eu4::RVA_RelLoop1_Start, kRelLoop1Bytes, 8);
        bool p8 = perf_hook::CheckPrologue(eu4_base + eu4::RVA_WarRepLoop_Start, kWarRepBytes, 7);
        bool p9 = perf_hook::CheckPrologue(eu4_base + eu4::RVA_LoopC2C6F_Start, kLoopCBytes, 15);
        bool ok1 = false, ok2 = false, ok3 = false, ok4 = false, ok5a = false, ok5b = false, ok6 = false, ok8 = false, ok9 = false;
        if (p1) {
            void* s = EmitFastA758C0Stub(eu4_base);
            if (s) ok1 = perf_hook::InstallRawNear5Jump(eu4::kHookRelCheckA758C0.name,
                                                        eu4_base + eu4::kHookRelCheckA758C0.rva,
                                                        eu4::kHookRelCheckA758C0.prologue, 6, s);
        }
        if (p2) {
            void* s = EmitFastA6BCF0Stub(eu4_base);
            if (s) ok2 = perf_hook::InstallRawNear5Jump(eu4::kHookRelUndA6BCF0.name,
                                                        eu4_base + eu4::kHookRelUndA6BCF0.rva,
                                                        eu4::kHookRelUndA6BCF0.prologue, 6, s);
        }
        if (p3) {
            void* s = EmitFast35A470Stub(eu4_base);
            if (s) ok3 = perf_hook::InstallRawNear5Jump(eu4::kHookCtryCheck35A470.name,
                                                        eu4_base + eu4::kHookCtryCheck35A470.rva,
                                                        eu4::kHookCtryCheck35A470.prologue, 5, s);
        }
        if (p4) {
            void* s = cfg.verify_rk ? EmitRelLoop2VerifyStub(eu4_base) : EmitRelLoop2FastStub(eu4_base);
            if (s) ok4 = perf_hook::InstallRawNear5Jump("RelLoop2_N3",
                                                        eu4_base + eu4::RVA_RelLoop2_Start,
                                                        kRelLoop2Bytes, 5, s);
        }
        if (p5) {
            void* s1 = cfg.verify_rk ? EmitCalcModClear1VerifyStub(eu4_base) : EmitCalcModClear1FastStub(eu4_base);
            void* s2 = cfg.verify_rk ? EmitCalcModClear2VerifyStub(eu4_base) : EmitCalcModClear2FastStub(eu4_base);
            if (s1 && s2) {
                ok5a = perf_hook::InstallRawNear5Jump("CalcMod_Clear1_N4",
                                                      eu4_base + eu4::RVA_CalcMod_Clear1_Start,
                                                      kCmClear1Bytes, 7, s1);
                ok5b = perf_hook::InstallRawNear5Jump("CalcMod_Clear2_N4",
                                                      eu4_base + eu4::RVA_CalcMod_Clear2_Start,
                                                      kCmClear2Bytes, 7, s2);
            }
        }
        if (p6) {
            void* s = EmitRelLoop1Stub(eu4_base);
            if (s) ok6 = perf_hook::InstallRawNear5Jump("RelLoop1_N5",
                                                        eu4_base + eu4::RVA_RelLoop1_Start,
                                                        kRelLoop1Bytes, 8, s);
        }
        if (p8 && !cfg.verify_rk) {
            void* s = EmitWarRepLoopFastStub(eu4_base);
            if (s) ok8 = perf_hook::InstallRawNear5Jump("WarRepLoop_N6",
                                                        eu4_base + eu4::RVA_WarRepLoop_Start,
                                                        kWarRepBytes, 7, s);
        } else if (cfg.verify_rk) {
            ok8 = p8;
        }
        if (p9 && !cfg.verify_rk) {
            void* s = EmitLoopC2C6FFastStub(eu4_base);
            if (s) ok9 = perf_hook::InstallRawNear5Jump("LoopC2C6F_N7",
                                                        eu4_base + eu4::RVA_LoopC2C6F_Start,
                                                        kLoopCBytes, 15, s);
        } else if (cfg.verify_rk) {
            ok9 = p9;
        }
        g_rel_noop_installed = (ok1 && ok2 && ok3);
        g_n3_loop2_installed = ok4;
        g_n4_cm_clear_installed = (ok5a && ok5b);
        g_n5_loop1_installed = ok6;
        g_n6_warrep_installed = ok8;
        g_n7_loopc_installed = ok9;
        ok &= (g_rel_noop_installed && g_n3_loop2_installed && g_n4_cm_clear_installed && g_n5_loop1_installed && g_n6_warrep_installed && g_n7_loopc_installed);
        char buf[380];
        sprintf_s(buf, "  [N2..N7] Leaf No-Op (A758C0=%d A6BCF0=%d 35A470=%d) + RelLoop2 N3 (%s=%d) + CalcMod N4 (%s=%d) + RelLoop1 N5 (%s=%d) + WarRep N6 (%d) + LoopC N7 (%d): %s",
                  ok1 ? 1 : 0, ok2 ? 1 : 0, ok3 ? 1 : 0,
                  cfg.verify_rk ? "VERIFY" : "FAST", ok4 ? 1 : 0,
                  cfg.verify_rk ? "VERIFY" : "FAST", g_n4_cm_clear_installed ? 1 : 0,
                  cfg.verify_rk ? "VERIFY" : "FAST", ok6 ? 1 : 0,
                  ok8 ? 1 : 0, ok9 ? 1 : 0,
                  (g_rel_noop_installed && g_n3_loop2_installed && g_n4_cm_clear_installed && g_n5_loop1_installed && g_n6_warrep_installed && g_n7_loopc_installed) ? "OK" : "FAILED");
        AppendLog(buf);
    }

    if (cfg.fast_ai_prov_val) {
        static const unsigned char kHarmBytes[11] = {0x33,0xC0,0x8B,0xC8,0x4C,0x8B,0x87,0x98,0x1C,0x00,0x00};
        bool pre_ok = dirty_hooks_ok &&
                      perf_hook::CheckPrologue(eu4_base + eu4::kHookAiCalcProvVal.rva,
                                               eu4::kHookAiCalcProvVal.prologue, eu4::kHookAiCalcProvVal.len) &&
                      perf_hook::CheckPrologue(eu4_base + eu4::RVA_AI_HarmLoopStart, kHarmBytes, 11);
        if (pre_ok) {
            perf_hook::PatchTransaction txn(false);
            bool hpv = perf_hook::InstallHookNear5(eu4::kHookAiCalcProvVal.name,
                                                   eu4_base + eu4::kHookAiCalcProvVal.rva,
                                                   eu4::kHookAiCalcProvVal.prologue,
                                                   eu4::kHookAiCalcProvVal.len,
                                                   eu4::kHookAiCalcProvVal.near_len,
                                                   reinterpret_cast<void*>(&DetourAiCalcProvVal),
                                                   reinterpret_cast<void**>(&g_orig_ai_pv));
            void* hstub = EmitHarmReligStub(eu4_base);
            if (hpv && hstub) {
                g_harm_stub_installed = perf_hook::InstallRawNear5Jump("AI_HarmO1",
                                                                       eu4_base + eu4::RVA_AI_HarmLoopStart,
                                                                       kHarmBytes, 11, hstub);
            }
            g_ai_pv_installed = (hpv && g_harm_stub_installed);
            if (g_ai_pv_installed) {
                txn.Commit();
            } else {
                g_harm_stub_installed = false;
            }
            ok &= g_ai_pv_installed;
            char buf[220];
            sprintf_s(buf, "  [N1] AI CalcProvinceValue Prefilter + O(1) Harmonize (%s): %s",
                      cfg.verify_rk ? "SHADOW_VERIFY" : "FAST_ACCEL", g_ai_pv_installed ? "OK" : "FAILED");
            AppendLog(buf);
        } else {
            AppendLog("  [N1] AI CalcProvinceValue prologue/harm-site mismatch — skipped!");
            ok = false;
        }
    }

    eu4_simcache::RegisterSessionResetCallback(&InvalidateStaticMap);
    return ok;
}

void ShutdownRkAccel() {
    g_rk_bits_ptr = nullptr;
    g_rk_outer_ok = 0;
    g_harm_active = 0;
    g_rk_installed = false;
    g_rk_outer_installed = false;
    g_truce_installed = false;
    g_rel_noop_installed = false;
    g_n3_loop2_installed = false;
    g_n4_cm_clear_installed = false;
    g_n5_loop1_installed = false;
    g_n6_warrep_installed = false;
    g_n7_loopc_installed = false;
    g_ai_pv_installed = false;
    g_harm_stub_installed = false;
    g_wm_rk_sparse_installed = false;
    g_wm_addborder_installed = false;
    g_wn_bstamp_installed    = false;
}

void SetEvOptRkElideGuard(void* ctry, const void* reason_str, uint64_t prov_ep, uint32_t mil_ep, uint32_t cmod_ep) {
    tl_evopt_rk_ctry   = ctry;
    tl_evopt_rk_reason = reason_str;
    tl_evopt_prov_ep   = prov_ep;
    tl_evopt_mil_ep    = mil_ep;
    tl_evopt_cmod_ep   = cmod_ep;
}

void ClearEvOptRkElideGuard() {
    tl_evopt_rk_ctry   = nullptr;
    tl_evopt_rk_reason = nullptr;
}

void MarkWorldReligDirty() {
    g_relig_ring.full_rebuild.store(1u, std::memory_order_release);
    g_cc_ring.full_rebuild.store(1u, std::memory_order_release);
    g_relig_dirty.store(true, std::memory_order_release);
    g_relig_gen.fetch_add(1u, std::memory_order_release);
    g_cc_dirty.store(true, std::memory_order_release);
}

void InvalidateStaticMap() {
    g_static_adj_snap.store(nullptr, std::memory_order_release);
    g_static_built = false;
    std::memset(g_rk_day_snap, 0, sizeof(g_rk_day_snap));
    g_relig_built = false;
    g_cc_built = false;
    g_harm_world_valid = false;
    g_harm_world_overflow = false;
    g_num_relig_groups = 0;
    g_relig_overflow = false;
    g_n5_compact_date = static_cast<int32_t>(0x80000000u);
    g_n5_compact_relig_gen = ~0ULL;
    g_n5_compact_session = 0;
    g_n5_compact_own_ep = ~0ULL;
    g_n5_compact_mil_ep = ~0u;
    g_n5_compact_glob_ep = ~0u;
    g_rk_slots_date = static_cast<int32_t>(0x80000000u);
    g_rk_slots_beg = nullptr;
    g_rk_slots_end = nullptr;
    g_rk_slots_ctry_cnt = 0;
    g_rk_slots_relig_gen = ~0ULL;
    g_rk_last_owned_check_date = static_cast<int32_t>(0x80000000u);
    g_rk_prior_ctry = 0;
    g_rk_prior_nb_cnt = 0;
    std::memset(g_rk_sparse_ses, 0, sizeof(g_rk_sparse_ses));
    g_relig_ring.full_rebuild.store(1u, std::memory_order_release);
    g_relig_ring.count.store(0u, std::memory_order_release);
    g_cc_ring.full_rebuild.store(1u, std::memory_order_release);
    g_cc_ring.count.store(0u, std::memory_order_release);
    g_relig_dirty.store(true, std::memory_order_release);
    g_cc_dirty.store(true, std::memory_order_release);
}

RkStats GetRkStats() {
    RkStats s{};
    s.rk_active = g_rk_installed;
    s.rk_outer_active = g_rk_outer_installed;
    s.truce_active = g_truce_installed;
    s.rel_noop_active = g_rel_noop_installed;
    s.n3_loop2_active = g_n3_loop2_installed;
    s.n4_cm_clear_active = g_n4_cm_clear_installed;
    s.n5_loop1_active = g_n5_loop1_installed;
    s.ai_pv_active = g_ai_pv_installed;
    s.verify_mode = g_cfg.verify_rk;
    s.rk_calls = g_rk_calls;
    s.rk_fast_prepared = g_rk_fast_prepared;
    s.rk_outer_prepared = g_rk_outer_prepared;
    s.rk_fallbacks = g_rk_fallbacks;
    s.relig_rebuilds = g_relig_rebuilds;
    s.verified_pairs = g_verified_pairs;
    s.verify_mismatches = g_verify_mismatches;
    s.n3_verified = g_n3_verified;
    s.n3_mismatches = g_n3_mismatches;
    s.n4_verified = g_n4_verified.load(std::memory_order_relaxed);
    s.n4_mismatches = g_n4_mismatches.load(std::memory_order_relaxed);
    s.n5_calls = g_n5_calls;
    s.n5_skip_dead = g_n5_skip_dead;
    s.n5_skip_undisc = g_n5_skip_undisc;
    s.n5_exec = g_n5_exec;
    s.n5_verified = g_n5_verified;
    s.n5_mismatches = g_n5_mismatches;
    s.n5_total_ms = static_cast<double>(g_n5_total_qpc) * g_rk_qpc_to_ms;
    s.static_provs = static_cast<uint32_t>(g_static_pv_cnt);
    s.static_valid_land = static_cast<uint32_t>(g_valid_land_prov.size());
    s.static_rev_edges = static_cast<uint32_t>(g_rev_adj_dst.size());
    s.static_col_provs = g_total_col_provs;
    s.rk_total_ms     = static_cast<double>(g_rk_total_qpc)     * g_rk_qpc_to_ms;
    s.rk_prep_ms      = static_cast<double>(g_rk_prep_qpc)      * g_rk_qpc_to_ms;
    s.rk_pre_outer_ms = static_cast<double>(g_rk_pre_outer_qpc) * g_rk_qpc_to_ms;
    s.rk_sweep_ms     = static_cast<double>(g_rk_sweep_qpc)     * g_rk_qpc_to_ms;
    s.rk_sweep_fast   = g_rk_sweep_fast;
    s.rk_sweep_fbk    = g_rk_sweep_fbk;
    for (int i = 0; i < 10; ++i) s.rk_fbk_r[i] = g_rk_fbk_r[i];
    s.pv_calls = g_pv_calls;
    s.pv_early_ctry_skips = g_pv_early_ctry_skips;
    s.pv_total_provs = g_pv_total_provs;
    s.pv_after_static = g_pv_after_static;
    s.pv_after_disc = g_pv_after_disc;
    s.pv_nonzero = g_pv_nonzero;
    s.pv_harm_calls = g_pv_harm_calls;
    s.pv_verified = g_pv_verified;
    s.pv_mismatches = g_pv_mismatches;
    s.pv_total_ms = static_cast<double>(g_pv_total_qpc) * g_rk_qpc_to_ms;
    s.wm_rk_border_div_sparse = g_wm_rk_border_div_sparse;
    s.wm_rk_zero_sparse = g_wm_rk_zero_sparse;
    s.wm_rk_addborder_skip = g_wm_rk_addborder_skip;
    s.wn_evopt_rk_elided = g_wn_evopt_rk_elided;
    s.wn_border_stamp_fast = g_wn_border_stamp_fast.load(std::memory_order_relaxed);
    s.wn_border_stamp_mm = g_wn_border_stamp_mm.load(std::memory_order_relaxed);
    return s;
}

}
