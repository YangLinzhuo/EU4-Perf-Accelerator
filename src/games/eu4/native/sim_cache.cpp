#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <emmintrin.h>
#include <xmmintrin.h>
#include "sim_cache.h"
#include "ai_fm_action_index.h"
#include "seqlock_ring.h"
#include "interval_bound_pruner.h"
#include "msvc_umap_mirror.h"
#include "attr_bitset_cache.h"
#include "clausewitz_rng.h"
#include "fpu_guard.h"
#include "var_simd_avx2.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "async_log.h"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

namespace eu4_simcache {

namespace {

using FnGetRelStrength = int32_t*(__fastcall*)(
    void* this_ctry, int32_t* out_fixed, uint64_t other_tag, uint8_t a4,
    uint8_t s0, uint8_t s1, uint8_t s2, uint8_t s3,
    uint8_t s4, uint8_t s5, uint8_t s6, uint8_t s7);
using FnProvGetDev     = int32_t*(__fastcall*)(void* prov, int32_t* out_fixed, uint8_t include_mods, void* out_tooltip);
using FnProvGetTotDev  = int32_t*(__fastcall*)(void* prov, int32_t* out_fixed, uint8_t base_only, uint8_t include_mods, void* out_tooltip);
using FnDailyTbb1      = void(__fastcall*)(void* ctry);
using FnDailyTbb1Dlc   = bool(__fastcall*)();
using FnDailyProvTbb2  = void(__fastcall*)(void* a1, void* a2, void** prov_pp);
using FnMsvcStrAssign  = void*(__fastcall*)(void* dst_str, const char* src_ptr, size_t src_len);
using FnProvCalcMod    = void(__fastcall*)(void* prov);
using FnProvUpdTradePw = void(__fastcall*)(void* prov);
using FnHasMilAccess   = bool(__fastcall*)(const void* taker, uint64_t giver_tag, uint8_t chk_cond, uint8_t chk_alt, void* desc);
using FnGetMaxGarrison = int32_t*(__fastcall*)(const void* prov, int32_t* out_fixed, void* desc);
using FnClimateWinter  = uint8_t(__fastcall*)(const void* climate, const int32_t* date_ptr);
using FnProvPruneMods  = void(__fastcall*)(void* prov);
using FnProvAddTempMod = void(__fastcall*)(void* prov, const void* mod, int32_t days, uint8_t a4, uint8_t a5);
using FnProvReadMember = void(__fastcall*)(void* prov, void* reader, int32_t a3);
using FnTradeRouteClr  = void(__fastcall*)(void* ctry);
using FnUpdateBorder   = void(__fastcall*)(void* ctry, uint8_t flag_dl);
using FnMonthRebelFac  = void(__fastcall*)(void* prov, uint8_t bKeepType, uint8_t bResetFaction);
using FnBorderPreSync  = void(__fastcall*)(void* ctry);
using FnSetBorderDist  = void(__fastcall*)(void* ctry, uint64_t other_tag, uint16_t non_ovs, uint16_t all_dist);
using FnIsOverseas     = uint8_t(__fastcall*)(const void* prov, const void* cap_prov, uint8_t flag);
using FnGetSubjectType = const uint8_t*(__fastcall*)(const void* ctry);
using FnResolveRebel   = const void*(__fastcall*)(const void* handle_ptr);
using FnProvGetUnrest  = int32_t*(__fastcall*)(void* prov, int32_t* out_fixed, const int32_t* param_ptr);
using FnCalcStrMaxFL   = int64_t*(__fastcall*)(void* cached_data, int64_t* out_q15, uint8_t flag);
using FnCalcStrCur     = int64_t*(__fastcall*)(void* cached_data, int64_t* out_q15, uint8_t flag);
using FnVoidPtr1       = void(__fastcall*)(void* obj);
using FnVoidPtr2       = void(__fastcall*)(void* dst, const void* src);
using FnVoidPtr3       = void(__fastcall*)(void* dst, const void* src, const void* arg3);
using FnOpNew          = void*(__fastcall*)(size_t sz);
using FnGetPtr0        = void*(__fastcall*)();
using FnBoolPtr1       = bool(__fastcall*)(void* obj);
using FnGeneric4       = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
using FnGetLoyaltyEq   = int32_t*(__fastcall*)(void* est, int32_t* out_val, uint64_t country_tag, void* out_tooltip);

SimCacheConfig g_cfg{};
uintptr_t      g_eu4_base = 0;
bool           g_rel_installed    = false;
bool           g_dev_installed    = false;
bool           g_mil_installed    = false;
bool           g_fort_installed   = false;
bool           g_winter_installed = false;
bool           g_prune_installed  = false;
bool           g_trdclr_installed = false;
bool           g_bdist_installed  = false;
bool           g_rebel_installed  = false;
bool           g_loyeq_installed  = false;
bool           g_mon_postloop_installed = false;
bool           g_totdev_installed       = false;
bool           g_unrest_installed       = false;
bool           g_daily_tbb1_installed   = false;
bool           g_daily_prov2_installed  = false;
bool           g_prov_tp_installed      = false;

FnGetRelStrength g_orig_rel_str     = nullptr;
FnProvGetDev     g_orig_get_tax     = nullptr;
FnProvGetDev     g_orig_get_prod    = nullptr;
FnProvGetDev     g_orig_get_manp    = nullptr;
FnProvGetTotDev  g_orig_prov_totdev = nullptr;
FnProvGetUnrest  g_orig_prov_unrest = nullptr;
FnDailyTbb1      g_orig_daily_tbb1  = nullptr;
FnDailyProvTbb2  g_orig_daily_prov2 = nullptr;
FnProvCalcMod    g_orig_prov_cm     = nullptr;
FnProvUpdTradePw g_orig_prov_upd_tp = nullptr;
FnHasMilAccess   g_orig_mil_access  = nullptr;
FnGetMaxGarrison g_orig_max_garr    = nullptr;
FnClimateWinter  g_orig_winter      = nullptr;
FnProvPruneMods  g_orig_prune_mods  = nullptr;
FnTradeRouteClr  g_orig_trd_clr     = nullptr;
FnUpdateBorder   g_orig_border_dist = nullptr;
FnMonthRebelFac  g_orig_rebel_fac   = nullptr;
FnGetLoyaltyEq   g_orig_loy_equil   = nullptr;

thread_local int32_t tl_suppress_prov_cm = 0;

FnBorderPreSync  fn_border_presync  = nullptr;
FnSetBorderDist  fn_set_border_dist = nullptr;
FnIsOverseas     fn_is_overseas     = nullptr;
FnGetSubjectType fn_get_subj_type   = nullptr;
FnResolveRebel   fn_resolve_rebel   = nullptr;
FnProvGetUnrest  fn_prov_get_unrest = nullptr;
FnCalcStrMaxFL   fn_calc_str_maxfl  = nullptr;
FnCalcStrCur     fn_calc_str_cur    = nullptr;
FnGetPtr0        fn_dbg_logger_inst = nullptr;
FnGetPtr0        fn_get_static_mods = nullptr;
FnVoidPtr1       fn_vec_094300      = nullptr;
FnOpNew          fn_op_new          = nullptr;
FnVoidPtr2       fn_copy_static_mod = nullptr;
FnVoidPtr3       fn_cmod_add_scaled = nullptr;
FnVoidPtr2       fn_cmod_add_ref    = nullptr;
FnVoidPtr2       fn_cmod_add_owned  = nullptr;
FnVoidPtr2       fn_cmod_scale      = nullptr;
FnVoidPtr3       fn_smallarr_insert = nullptr;
FnVoidPtr1       fn_vec_str_clear   = nullptr;
using FnVecStrAssign = void(__fastcall*)(void*, const void*, const void*);
FnVecStrAssign   fn_vec_str_assign  = nullptr;
using FnVecU32Reserve = void(__fastcall*)(void*, size_t);
FnVecU32Reserve  fn_vec_u32_reserve = nullptr;
FnMsvcStrAssign  fn_msvc_str_assign = nullptr;
FnDailyTbb1Dlc   fn_daily_tbb1_dlc  = nullptr;
using FnCopyStaticModAssign = void*(__fastcall*)(void*, const void*);
FnCopyStaticModAssign g_orig_copy_static_mod_assign = nullptr;
using FnCtryGetTolCore      = int32_t*(__fastcall*)(const void* ctry, int32_t* out_val, const void* prov_cmod, const void* relig);
using FnCtryGetCachedMods   = uint8_t*(__fastcall*)(void* cached_mods_subobj);
using FnProvDevScale        = void*(__fastcall*)(void* prov, int32_t* out_val, const int32_t* arg3);
using FnProvSepYears        = int32_t(__fastcall*)(void* prov, const int32_t* mod_c3, uint8_t flag);
FnCtryGetTolCore    fn_s32_get_tol_core    = nullptr;
FnCtryGetCachedMods fn_s32_get_cached_mods = nullptr;
FnProvGetDev        fn_s15_get_manp_raw    = nullptr;
FnProvGetTotDev     fn_s15_get_dev_raw     = nullptr;
FnProvDevScale      fn_s15_get_dev_scale   = nullptr;
FnBoolPtr1          fn_s15_has_no_sailors  = nullptr;
FnProvSepYears      fn_s34_get_sep_years   = nullptr;

FnGeneric4 g_orig_diplo_set      = nullptr;
FnGeneric4 g_orig_diplo_clear    = nullptr;
FnGeneric4 g_orig_rebuild_war    = nullptr;
FnGeneric4 g_orig_update_war     = nullptr;
FnGeneric4 g_orig_set_overlord   = nullptr;
FnGeneric4 g_orig_ctry_init      = nullptr;
FnGeneric4 g_orig_monthly_serial = nullptr;
FnGeneric4 g_orig_init_save      = nullptr;
FnGeneric4 g_orig_set_fort_maint = nullptr;

alignas(64) std::atomic<uint32_t>  g_global_epoch{1};
alignas(64) std::atomic<uint32_t>  g_country_mod_epoch[4096]{};
alignas(64) std::atomic<uint32_t>  g_country_mod_global_bump{1};
alignas(64) std::atomic<int32_t>   g_mil_mut_depth{0};
            std::atomic<uint32_t>  g_mil_epoch{2};
alignas(64) std::atomic<uint64_t>  g_ai_fm_epoch{1};
alignas(64) std::atomic<uint64_t>  g_session_epoch{1};
alignas(64) std::atomic<uint64_t>  g_prov_owner_strict_epoch{1};
            std::atomic<uintptr_t> g_observed_world_ptr{0};
alignas(64) std::atomic<uint32_t>  g_trade_power_epoch{1};

constexpr size_t kMaxSessionResetCbs = 16;
alignas(64) void (*g_session_reset_cbs[kMaxSessionResetCbs])() = {};
std::atomic<size_t> g_session_reset_cnt{0};

alignas(64) std::atomic<uint64_t> g_rel_calls{0};
std::atomic<uint64_t> g_rel_hits{0};
std::atomic<uint64_t> g_rel_mismatches{0};
std::atomic<uint64_t> g_loyeq_calls{0};
std::atomic<uint64_t> g_loyeq_hits{0};
std::atomic<uint64_t> g_loyeq_mismatches{0};
std::atomic<uint64_t> g_mon_postloop_calls{0};
std::atomic<uint64_t> g_mon_postloop_mismatches{0};
std::atomic<uint64_t> g_prov_totdev_calls{0};
std::atomic<uint64_t> g_prov_totdev_hits{0};
std::atomic<uint64_t> g_prov_totdev_mismatches{0};
std::atomic<uint64_t> g_prov_unrest_calls{0};
std::atomic<uint64_t> g_prov_unrest_hits{0};
std::atomic<uint64_t> g_prov_unrest_mismatches{0};
std::atomic<uint64_t> g_daily_tbb1_calls{0};
std::atomic<uint64_t> g_daily_tbb1_mismatches{0};
std::atomic<uint64_t> g_daily_prov2_calls{0};
std::atomic<uint64_t> g_daily_prov2_inland{0};
std::atomic<uint64_t> g_daily_prov2_mismatches{0};
std::atomic<uint64_t> g_prov_tp_calls{0};
std::atomic<uint64_t> g_prov_tp_hits{0};
std::atomic<uint64_t> g_prov_tp_mismatches{0};
std::atomic<uint64_t> g_dev_calls{0};
std::atomic<uint64_t> g_dev_hits{0};
std::atomic<uint64_t> g_dev_mismatches{0};
std::atomic<uint64_t> g_mil_calls{0};
std::atomic<uint64_t> g_mil_hits{0};
std::atomic<uint64_t> g_mil_mismatches{0};
std::atomic<uint64_t> g_fort_calls{0};
std::atomic<uint64_t> g_fort_hits{0};
std::atomic<uint64_t> g_fort_mismatches{0};
std::atomic<uint64_t> g_winter_calls{0};
std::atomic<uint64_t> g_winter_hits{0};
std::atomic<uint64_t> g_prune_calls{0};
std::atomic<uint64_t> g_prune_hits{0};
std::atomic<uint64_t> g_trdclr_calls{0};
std::atomic<uint64_t> g_trdclr_hits{0};
std::atomic<uint64_t> g_bdist_calls{0};
std::atomic<uint64_t> g_bdist_fast{0};
std::atomic<uint64_t> g_bdist_mismatches{0};
std::atomic<uint64_t> g_rebel_calls{0};
std::atomic<uint64_t> g_rebel_hits{0};
std::atomic<uint64_t> g_rel_miss_navy{0};
std::atomic<uint64_t> g_rel_miss_allies{0};
std::atomic<uint64_t> g_rel_miss_war{0};
std::atomic<uint64_t> g_rel_miss_other{0};
std::atomic<uint64_t> g_mon_cser_calls{0};
std::atomic<int64_t>  g_mon_cser_qpc{0};
std::atomic<uint64_t> g_mon_cser_dead_calls{0};
std::atomic<int64_t>  g_mon_cser_dead_qpc{0};
alignas(64) std::atomic<uint64_t> g_prov_cm_calls{0};
std::atomic<int64_t>  g_prov_cm_qpc{0};
std::atomic<int64_t>  g_prov_cm_rst_qpc{0};
std::atomic<int64_t>  g_prov_cm_c36_qpc{0};
std::atomic<uint64_t> g_csm_fast{0};
std::atomic<uint64_t> g_csm_fbk{0};
std::atomic<uint64_t> g_csm_m_dflat{0};
std::atomic<uint64_t> g_csm_m_vec{0};
std::atomic<uint64_t> g_csm_m_c8{0};
std::atomic<uint64_t> g_csm_m_cap{0};
std::atomic<uint64_t> g_csm_m_str{0};
std::atomic<int64_t>  g_mon_rk_qpc{0};
std::atomic<int64_t>  g_mon_cm_qpc{0};
std::atomic<int64_t>  g_mon_prog_qpc{0};
thread_local int      tl_in_mon_cser = 0;
std::atomic<int32_t>  g_in_daily_tbb1{0};
std::atomic<uint64_t> g_pcm_slot_cyc[36]{};
std::atomic<uint64_t> g_updest_calls{0};
std::atomic<int64_t>  g_updest_qpc{0};
std::atomic<uint64_t> g_aifm_calls{0};
std::atomic<int64_t>  g_aifm_qpc{0};
FnGeneric4 g_orig_aifm       = nullptr;
double                g_sc_qpc_to_ms = 0.0;
std::atomic<uint32_t> g_mismatch_logged{0};

__declspec(noinline) void LogSimVerifyMismatch(std::atomic<uint64_t>& counter, uint64_t delta, const char* fmt, ...) {
    counter.fetch_add(delta, std::memory_order_relaxed);
    const uint32_t n = g_mismatch_logged.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > 16u || !g_cfg.log_path[0]) return;
    char detail[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    char msg[260];
    sprintf_s(msg, "[SimCache VERIFY MISMATCH #%u] %s", n, detail);
    eng::log::AppendLinePath(g_cfg.log_path, msg);
}

#define SC_HOT_INC(atom_var) do { \
    if (g_cfg.log_bench) { \
        thread_local uint32_t tl_sc_ = 0; \
        if ((++tl_sc_ & 255u) == 0u) (atom_var).fetch_add(256u, std::memory_order_relaxed); \
    } \
} while (0)

__forceinline uint32_t GetCountryModEpoch(int16_t cid) {
    return g_country_mod_epoch[static_cast<uint16_t>(cid) & 0xFFFu].load(std::memory_order_acquire);
}

constexpr uint32_t kRelCacheBits = 17;
constexpr uint32_t kRelCacheSize = 1u << kRelCacheBits;

struct RelCacheVal {
    uint32_t state_fp = 0;
    int32_t  val      = 0;
};

struct RelCacheHasher {
    static uint32_t Hash(uint64_t key) noexcept {
        return static_cast<uint32_t>(((key ^ (key >> 23)) * 0x9E3779B97F4A7C15ULL) >> (64 - kRelCacheBits));
    }
};

using RelCacheRing = eng::algo::SeqlockRing<uint64_t, RelCacheVal, kRelCacheSize, 32, RelCacheHasher>;
static_assert(sizeof(RelCacheRing::Slot) == 32, "RelCacheRing::Slot must be 32 bytes");

RelCacheRing* g_rel_shared_slots = nullptr;

__forceinline uint32_t ComputeCountryPairFingerprint(const uint8_t* ctry_a, int16_t cid_a, uint64_t other_tag) {
    uint32_t fp = static_cast<uint32_t>(ctry_a[0x289B]);
    uint64_t ov_a = *reinterpret_cast<const uint64_t*>(ctry_a + 0x18F0);
    fp ^= static_cast<uint32_t>(ov_a >> 32) * 0x9E3779B1u;
    fp ^= GetCountryModEpoch(cid_a) * 0x517CC1B7u;
    if ((other_tag >> 56) != 0) {
        int16_t cid_b = static_cast<int16_t>(other_tag >> 32);
        fp ^= GetCountryModEpoch(cid_b) * 0x2545F491u;
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (cm) {
            int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            if (cid_b >= 0 && cid_b < cnt) {
                const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
                if (carr && carr[cid_b]) {
                    const auto* cb = reinterpret_cast<const uint8_t*>(carr[cid_b]);
                    fp ^= (static_cast<uint32_t>(cb[0x289B]) << 16);
                    uint64_t ov_b = *reinterpret_cast<const uint64_t*>(cb + 0x18F0);
                    fp ^= static_cast<uint32_t>(ov_b >> 32) * 0x85EBCA77u;
                }
            }
        }
    }
    return fp;
}

__forceinline int64_t ReadCountryBaseLandQ15(const uint8_t* c, bool max_fl) {
    int64_t v = *reinterpret_cast<const int64_t*>(c + (max_fl ? 0x96C8u : 0x96C0u));
    if (v < 0) {
        if (max_fl) fn_calc_str_maxfl(const_cast<uint8_t*>(c + 0x28C0u), &v, 0);
        else        fn_calc_str_cur(const_cast<uint8_t*>(c + 0x28C0u), &v, 0);
    }
    return v;
}

bool TryFastGetRelativeStrength(
    const uint8_t* ca, int16_t cid_a, int16_t cid_b, uint8_t val_b,
    uint8_t a4, uint8_t s0, uint8_t s1, uint8_t s2, uint8_t s3,
    uint8_t s4, uint8_t s5, uint8_t s6, uint8_t s7, int32_t& out_val) {
    if (val_b == 0) {
        out_val = s6 ? 1000 : 100000000;
        return true;
    }
    if (a4 != 0 || s0 != 0 || s5 != 0 || s7 != 0) {
        if (a4 != 0)      SC_HOT_INC(g_rel_miss_navy);
        else if (s0 != 0) SC_HOT_INC(g_rel_miss_allies);
        else              SC_HOT_INC(g_rel_miss_other);
        return false;
    }
    if (cid_a == cid_b && (s1 != 0 || s2 != 0)) { SC_HOT_INC(g_rel_miss_other); return false; }
    if (!fn_calc_str_maxfl || !fn_calc_str_cur || !fn_is_overseas || !fn_get_subj_type) return false;

    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return false;
    int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (cid_b < 0 || cid_b >= ccnt) return false;
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr || !carr[cid_b]) return false;
    const auto* cb = reinterpret_cast<const uint8_t*>(carr[cid_b]);

    auto in_league = [](const uint8_t* c) -> bool {
        void* lg = *reinterpret_cast<void* const*>(c + 0x1948);
        if (!lg) return false;
        auto* vt = *reinterpret_cast<void* const* const*>(lg);
        auto vfn40 = reinterpret_cast<FnBoolPtr1>(vt[0x40 / 8]);
        return vfn40(lg);
    };

    const int64_t base_q15 = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_Const_RelStrBase);
    const int64_t subj_wt  = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_Const_RelStrSubjWt);
    const int64_t ally_wt  = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_Const_RelStrAllyWt);
    const bool max_fl = (s3 != 0);

    int64_t land_a = base_q15 + ReadCountryBaseLandQ15(ca, max_fl);
    int64_t land_b = base_q15 + ReadCountryBaseLandQ15(cb, max_fl);
    int32_t mp_a = *reinterpret_cast<const int32_t*>(ca + 0xE28) + 1000;
    int32_t mp_b = *reinterpret_cast<const int32_t*>(cb + 0xE28) + 1000;

    int16_t seen[64];
    int nseen = 0;
    auto mark_seen = [&](int16_t id) -> int {
        if (id == cid_a || id == cid_b) return 0;
        for (int j = 0; j < nseen; ++j) {
            if (seen[j] == id) return 0;
        }
        if (nseen >= 64) return -1;
        seen[nseen++] = id;
        return 1;
    };

    if (s1 != 0) {
        auto add_subjects = [&](const uint8_t* owner, int64_t& land_acc) -> bool {
            const auto* sbeg = *reinterpret_cast<const uint64_t* const*>(owner + 0x1A18);
            const auto* send = *reinterpret_cast<const uint64_t* const*>(owner + 0x1A20);
            if (!sbeg || send <= sbeg) return true;
            const ptrdiff_t nsub = send - sbeg;
            if (nsub > 32) return false;
            void* owner_cap = *reinterpret_cast<void* const*>(owner + 0x14B0);
            if (!owner_cap) return false;
            for (ptrdiff_t i = 0; i < nsub; ++i) {
                int16_t scid = static_cast<int16_t>(sbeg[i] >> 32);
                if (scid < 0 || scid >= ccnt || !carr[scid]) return false;
                const auto* sc = reinterpret_cast<const uint8_t*>(carr[scid]);
                void* scap = *reinterpret_cast<void* const*>(sc + 0x14B0);
                if (!scap) return false;
                if (fn_is_overseas(scap, owner_cap, 1) != 0) continue;
                const uint8_t* stype = fn_get_subj_type(sc);
                if (stype && stype[0x121] == 0) continue;
                int ms = mark_seen(scid);
                if (ms < 0) return false;
                if (ms == 0) continue;
                int64_t sv = ReadCountryBaseLandQ15(sc, max_fl);
                land_acc += (sv * subj_wt) >> 15;
            }
            return true;
        };
        if (!add_subjects(cb, land_b)) { SC_HOT_INC(g_rel_miss_other); return false; }
        if (!add_subjects(ca, land_a)) { SC_HOT_INC(g_rel_miss_other); return false; }
    }

    if (s2 != 0) {
        auto add_ally_one = [&](int16_t acid, int64_t& land_acc, int32_t& mp_acc) -> bool {
            int ms = mark_seen(acid);
            if (ms < 0) return false;
            if (ms > 0) {
                if (acid < 0 || acid >= ccnt || !carr[acid]) return false;
                const auto* ac = reinterpret_cast<const uint8_t*>(carr[acid]);
                int64_t av = ReadCountryBaseLandQ15(ac, max_fl);
                land_acc += (av * ally_wt) >> 15;
                mp_acc += static_cast<int32_t>((static_cast<int64_t>(*reinterpret_cast<const int32_t*>(ac + 0xE28)) * 500LL) / 1000LL);
            }
            return true;
        };
        auto add_ally_list = [&](const void* head, int64_t& land_acc, int32_t& mp_acc) -> bool {
            const uint8_t* node = reinterpret_cast<const uint8_t*>(head);
            int guard = 0;
            while (node) {
                if (++guard > 32) return false;
                uint64_t tag = *reinterpret_cast<const uint64_t*>(node);
                if (!add_ally_one(static_cast<int16_t>(tag >> 32), land_acc, mp_acc)) return false;
                node = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
            }
            return true;
        };
        auto add_league_rev = [&](const uint8_t* c, int64_t& land_acc, int32_t& mp_acc) -> bool {
            if (!in_league(c)) return true;
            const auto* lg = *reinterpret_cast<const uint8_t* const*>(c + 0x1948);
            const auto* beg = *reinterpret_cast<const uint64_t* const*>(lg + 0x20);
            const auto* end = *reinterpret_cast<const uint64_t* const*>(lg + 0x28);
            if (!beg || end <= beg) return true;
            const ptrdiff_t n = end - beg;
            if (n > 64) return false;
            for (ptrdiff_t i = n - 1; i >= 0; --i) {
                if (!add_ally_one(static_cast<int16_t>(beg[i] >> 32), land_acc, mp_acc)) return false;
            }
            return true;
        };
        if (!add_ally_list(*reinterpret_cast<void* const*>(cb + 0x19B8), land_b, mp_b)) { SC_HOT_INC(g_rel_miss_war); return false; }
        if (!add_league_rev(cb, land_b, mp_b)) { SC_HOT_INC(g_rel_miss_war); return false; }
        if (cb[0x18F7] != 0) {
            uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(cb + 0x18F0);
            int16_t ov_cid = static_cast<int16_t>(ov_tag >> 32);
            const uint8_t* rel_tbl = *reinterpret_cast<const uint8_t* const*>(cb + 0x1510);
            if (rel_tbl && ov_cid >= 0 && ov_cid < ccnt) {
                const uint8_t* rel_entry = rel_tbl + static_cast<size_t>(ov_cid) * 0x48u;
                const uint8_t* rel_obj = *reinterpret_cast<const uint8_t* const*>(rel_entry + 0x00);
                int16_t target_id = static_cast<int16_t>(*reinterpret_cast<const uint64_t*>(rel_entry + 0x10) >> 32);
                const uint8_t* sub_rel = nullptr;
                if (rel_obj) {
                    const uint8_t* sarr = *reinterpret_cast<const uint8_t* const*>(rel_obj + 0x128);
                    int32_t scnt = *reinterpret_cast<const int32_t*>(rel_obj + 0x134);
                    if (sarr && scnt > 0) {
                        for (int32_t i = 0; i < scnt; ++i) {
                            if (*reinterpret_cast<const int32_t*>(sarr + static_cast<size_t>(i) * 16u) == static_cast<int32_t>(target_id)) {
                                sub_rel = *reinterpret_cast<const uint8_t* const*>(sarr + static_cast<size_t>(i) * 16u + 8u);
                                break;
                            }
                        }
                    }
                }
                const uint8_t* stype = sub_rel ? *reinterpret_cast<const uint8_t* const*>(sub_rel + 0x40) : nullptr;
                const uint64_t ca_ov_raw = *reinterpret_cast<const uint64_t*>(ca + 0x18F0);
                const bool ca_has_ov = ((ca_ov_raw >> 56) != 0ULL);
                const int16_t ca_ov_cid = static_cast<int16_t>(ca_ov_raw >> 32);
                if (stype && stype[0x150] != 0 && (ov_tag >> 56) != 0 && (!ca_has_ov || ov_cid != ca_ov_cid)) {
                    if (!add_ally_one(ov_cid, land_b, mp_b)) { SC_HOT_INC(g_rel_miss_war); return false; }
                }
            }
        }
        if (!add_ally_list(*reinterpret_cast<void* const*>(cb + 0x1A00), land_b, mp_b)) { SC_HOT_INC(g_rel_miss_war); return false; }
        if (s4 == 0) {
            if (!add_ally_list(*reinterpret_cast<void* const*>(ca + 0x19B8), land_a, mp_a)) { SC_HOT_INC(g_rel_miss_war); return false; }
            if (!add_league_rev(ca, land_a, mp_a)) { SC_HOT_INC(g_rel_miss_war); return false; }
        }
    }

    const int64_t denom_l = s6 ? (land_b + land_a) : land_b;
    if (denom_l == 0) return false;
    const int64_t q_l = (land_a << 15) / denom_l;
    const float fl = static_cast<float>(q_l) * (1.0f / 32768.0f);
    const float fl1 = fl * 1000.0f + 0.5f;
    const int32_t edi = (fl < 0.0f) ? static_cast<int32_t>(std::floor(fl1)) : static_cast<int32_t>(fl1);

    const int32_t denom_m = s6 ? (mp_b + mp_a) : mp_b;
    const int32_t mp_r = (denom_m == 0)
        ? -1
        : static_cast<int32_t>((static_cast<int64_t>(mp_a) * 1000LL) / static_cast<int64_t>(denom_m));

    const int32_t sum = edi + mp_r;
    const int32_t res = static_cast<int32_t>((static_cast<int64_t>(sum) * 1000LL) / 2000LL);
    if (res == 0) return false;
    out_val = res;
    return true;
}

int32_t* __fastcall Hook_GetRelativeStrength(
    void* this_ctry, int32_t* out_fixed, uint64_t other_tag, uint8_t a4,
    uint8_t s0, uint8_t s1, uint8_t s2, uint8_t s3,
    uint8_t s4, uint8_t s5, uint8_t s6, uint8_t s7) {

    if (!this_ctry || !out_fixed) {
        return g_orig_rel_str(this_ctry, out_fixed, other_tag, a4, s0, s1, s2, s3, s4, s5, s6, s7);
    }

    SC_HOT_INC(g_rel_calls);

    const auto* ca = reinterpret_cast<const uint8_t*>(this_ctry);
    uint64_t tag_a = *reinterpret_cast<const uint64_t*>(ca + 0x20);
    int16_t cid_a  = static_cast<int16_t>(tag_a >> 32);
    int16_t cid_b  = static_cast<int16_t>(other_tag >> 32);
    uint8_t val_b  = static_cast<uint8_t>(other_tag >> 56);

    int32_t fast_val = 0;
    if (TryFastGetRelativeStrength(ca, cid_a, cid_b, val_b, a4, s0, s1, s2, s3, s4, s5, s6, s7, fast_val)) {
        SC_HOT_INC(g_rel_hits);
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            int32_t* ret = g_orig_rel_str(this_ctry, &orig_v, other_tag, a4, s0, s1, s2, s3, s4, s5, s6, s7);
            if (orig_v != fast_val) {
                LogSimVerifyMismatch(g_rel_mismatches, 1u,
                    "RelStrFast cid=%d/%d a4=%u s=%u%u%u%u%u%u%u%u fast=%d orig=%d",
                    cid_a, cid_b, a4, s0, s1, s2, s3, s4, s5, s6, s7, fast_val, orig_v);
            }
            *out_fixed = orig_v;
            return (ret == &orig_v) ? out_fixed : ret;
        }
        *out_fixed = fast_val;
        return out_fixed;
    }

    return g_orig_rel_str(this_ctry, out_fixed, other_tag, a4, s0, s1, s2, s3, s4, s5, s6, s7);
}

constexpr uint32_t kMaxCachedProvs = 8192;

struct alignas(64) ProvDevSlot {
    std::atomic<uint32_t> local_epoch{2};
    std::atomic<uint32_t> seq{0};
    uint32_t tag_tax  = 0;
    uint32_t lep_tax  = 0;
    int32_t  val_tax  = 0;
    uint32_t tag_prod = 0;
    uint32_t lep_prod = 0;
    int32_t  val_prod = 0;
    uint32_t tag_manp = 0;
    uint32_t lep_manp = 0;
    int32_t  val_manp = 0;
    uint32_t own_tax  = 0xFFFFFFFFu;
    uint32_t own_prod = 0xFFFFFFFFu;
    uint32_t own_manp = 0xFFFFFFFFu;
    uint32_t pad_[2]{};
};
static_assert(sizeof(ProvDevSlot) == 64, "ProvDevSlot must fit in 1 cache line");

struct alignas(64) ProvFortSlot {
    std::atomic<uint32_t> local_epoch{2};
    std::atomic<uint32_t> seq{0};
    uint32_t global_ep   = 0;
    uint32_t local_ep    = 0;
    uint32_t ctrl_mod_ep = 0;
    uint32_t ctrl_state  = 0xFFFFFFFFu;
    int32_t  val         = 0;
    uint32_t pad[9]{};
};
static_assert(sizeof(ProvFortSlot) == 64, "ProvFortSlot must fit in 1 dedicated cache line");

struct alignas(64) ProvPruneSlot {
    std::atomic<uint32_t> local_epoch{2};
    std::atomic<uint32_t> seq{0};
    uint32_t cached_local  = 0;
    uint32_t cached_global = 0;
    uint64_t cached_ses    = 0;
    uintptr_t beg   = 0;
    uintptr_t end   = 0;
    int32_t min_expiry = INT32_MIN;
    uint8_t valid      = 0;
    uint8_t pad_[19]{};
};
static_assert(sizeof(ProvPruneSlot) == 64, "ProvPruneSlot must fit in 1 dedicated cache line");

struct ProvPruneSnap {
    uintptr_t beg        = 0;
    uintptr_t end        = 0;
    uint64_t  cached_ses = 0;
    uint32_t  cached_local  = 0;
    uint32_t  cached_global = 0;
    int32_t   min_expiry = INT32_MIN;
    uint8_t   valid      = 0;
};

__forceinline bool TryReadProvPruneSlot(const ProvPruneSlot& sl, ProvPruneSnap& out) noexcept {
    const uint32_t s1 = sl.seq.load(std::memory_order_acquire);
    if ((s1 & 1u) != 0u || s1 == 0u) return false;
    out.valid         = sl.valid;
    out.cached_local  = sl.cached_local;
    out.cached_global = sl.cached_global;
    out.cached_ses    = sl.cached_ses;
    out.beg           = sl.beg;
    out.end           = sl.end;
    out.min_expiry    = sl.min_expiry;
    std::atomic_thread_fence(std::memory_order_acquire);
    return sl.seq.load(std::memory_order_relaxed) == s1;
}

__forceinline void WriteProvPruneSlot(ProvPruneSlot& sl, uintptr_t beg, uintptr_t end,
                                      int32_t min_exp, uint32_t lep, uint32_t rgen,
                                      uint64_t ses, uint8_t valid, bool must_commit) noexcept {
    uint32_t exp = sl.seq.load(std::memory_order_relaxed) & ~1u;
    for (;;) {
        if (sl.seq.compare_exchange_strong(exp, exp + 1u, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            sl.beg           = beg;
            sl.end           = end;
            sl.min_expiry    = min_exp;
            sl.cached_local  = lep;
            sl.cached_global = rgen;
            sl.cached_ses    = ses;
            sl.valid         = valid;
            sl.seq.store(exp + 2u, std::memory_order_release);
            return;
        }
        if (!must_commit) return;
        _mm_pause();
        exp &= ~1u;
    }
}

__forceinline void InvalidateProvPruneSlot(ProvPruneSlot& sl) noexcept {
    WriteProvPruneSlot(sl, 0u, 0u, INT32_MIN, 0u, 0u, 0ULL, 0u, true);
}

alignas(64) std::atomic<uint32_t> g_prov_read_gen{2};
FnProvAddTempMod      g_orig_prov_add_temp = nullptr;
FnProvReadMember      g_orig_prov_read_mem = nullptr;
bool                  g_prune_barriers_ok  = false;

struct alignas(64) ProvTradePowerSlot {
    std::atomic<uint32_t> local_epoch{2};
    std::atomic<uint32_t> seq{0};
    uint64_t  ses_tp_ep   = 0;
    uintptr_t tn_ptr      = 0;
    uint64_t  exact_ids   = 0;
    uint64_t  dev_aut_fp  = 0;
    uint32_t  lep         = 0;
    uint32_t  ctrl_mod_ep = 0;
    int32_t   val         = 0;
    uint32_t  ym_key      = 0;
    uint64_t  pad         = 0;
};
static_assert(sizeof(ProvTradePowerSlot) == 64, "ProvTradePowerSlot must be 64 bytes");

ProvDevSlot*        g_prov_dev_slots   = nullptr;
ProvFortSlot*       g_prov_fort_slots  = nullptr;
ProvPruneSlot*      g_prov_prune_slots = nullptr;
ProvTradePowerSlot* g_prov_tp_slots    = nullptr;

__forceinline int32_t ResolveProvIdFast(const void* prov) {
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return -1;
    uintptr_t base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    uintptr_t p = reinterpret_cast<uintptr_t>(prov);
    if (!base || p < base) return -1;
    uintptr_t diff = p - base;
    if (diff >= static_cast<uintptr_t>(kMaxCachedProvs) * eu4::OFF_Province_Stride) return -1;
    if ((diff % eu4::OFF_Province_Stride) != 0) return -1;
    return static_cast<int32_t>(diff / eu4::OFF_Province_Stride);
}

__forceinline void BumpProvLocalEpochsByPid(int32_t pid, uint32_t delta) {
    if (pid >= 0 && static_cast<uint32_t>(pid) < kMaxCachedProvs) {
        if (g_prov_dev_slots)   g_prov_dev_slots[pid].local_epoch.fetch_add(delta, std::memory_order_release);
        if (g_prov_fort_slots)  g_prov_fort_slots[pid].local_epoch.fetch_add(delta, std::memory_order_release);
        if (g_prov_prune_slots) g_prov_prune_slots[pid].local_epoch.fetch_add(delta, std::memory_order_release);
        if (g_prov_tp_slots)    g_prov_tp_slots[pid].local_epoch.fetch_add(delta, std::memory_order_release);
    }
}

__forceinline void ResetStdStringInPlace(uint8_t* s) {
    const uint64_t cap = *reinterpret_cast<const uint64_t*>(s + 0x18);
    if (cap >= 0x10ULL) {
        char* buf = *reinterpret_cast<char* const*>(s);
        if (buf) buf[0] = '\0';
    } else {
        s[0] = '\0';
    }
    *reinterpret_cast<uint64_t*>(s + 0x10) = 0;
}

__forceinline void ResetStdVecInPlace(uint8_t* v, FnVoidPtr1 dtor_fn) {
    void* const beg = *reinterpret_cast<void* const*>(v + 0x00);
    void* const end = *reinterpret_cast<void* const*>(v + 0x08);
    if (beg != end) {
        dtor_fn(v);
        *reinterpret_cast<uint64_t*>(v + 0x00) = 0;
        *reinterpret_cast<uint64_t*>(v + 0x08) = 0;
        *reinterpret_cast<uint64_t*>(v + 0x10) = 0;
    }
}

__forceinline void FastAssignStdString(uint8_t* dst_s, const uint8_t* src_s) {
    const uint64_t slen = *reinterpret_cast<const uint64_t*>(src_s + 0x10);
    const uint64_t dcap = *reinterpret_cast<const uint64_t*>(dst_s + 0x18);
    const uint64_t scap = *reinterpret_cast<const uint64_t*>(src_s + 0x18);
    const char* sbuf = (scap >= 0x10ULL) ? *reinterpret_cast<const char* const*>(src_s) : reinterpret_cast<const char*>(src_s);
    if (slen <= dcap) {
        char* dbuf = (dcap >= 0x10ULL) ? *reinterpret_cast<char* const*>(dst_s) : reinterpret_cast<char*>(dst_s);
        if (slen > 0) {
            std::memcpy(dbuf, sbuf, static_cast<size_t>(slen));
        }
        dbuf[slen] = '\0';
        *reinterpret_cast<uint64_t*>(dst_s + 0x10) = slen;
    } else {
        fn_msvc_str_assign(dst_s, sbuf, static_cast<size_t>(slen));
    }
}

__forceinline void FastAssignStrVec(uint8_t* dv, const uint8_t* sv) {
    const uint8_t* sb = *reinterpret_cast<const uint8_t* const*>(sv + 0x00);
    const uint8_t* se = *reinterpret_cast<const uint8_t* const*>(sv + 0x08);
    uint8_t* db       = *reinterpret_cast<uint8_t* const*>(dv + 0x00);
    uint8_t* de       = *reinterpret_cast<uint8_t* const*>(dv + 0x08);
    if (sb == se && db == de) return;
    if (sb == se) {
        fn_vec_str_clear(dv);
        return;
    }
    const size_t sn   = static_cast<size_t>(se - sb) >> 5;
    const size_t dn   = static_cast<size_t>(de - db) >> 5;
    uint8_t* dc       = *reinterpret_cast<uint8_t* const*>(dv + 0x10);
    const size_t dcap = static_cast<size_t>(dc - db) >> 5;
    if (dn == 0 && sn <= dcap) {
        bool all_sso = true;
        for (size_t i = 0; i < sn; ++i) {
            if (*reinterpret_cast<const uint64_t*>(sb + i * 0x20 + 0x10) >= 0x10ULL) {
                all_sso = false;
                break;
            }
        }
        if (all_sso) {
            for (size_t i = 0; i < sn; ++i) {
                uint8_t* ds = db + i * 0x20;
                const uint8_t* ss = sb + i * 0x20;
                const uint64_t slen = *reinterpret_cast<const uint64_t*>(ss + 0x10);
                const uint64_t scap = *reinterpret_cast<const uint64_t*>(ss + 0x18);
                const char* sbuf = (scap >= 0x10ULL) ? *reinterpret_cast<const char* const*>(ss) : reinterpret_cast<const char*>(ss);
                if (slen > 0) std::memcpy(ds, sbuf, static_cast<size_t>(slen));
                ds[slen] = '\0';
                *reinterpret_cast<uint64_t*>(ds + 0x10) = slen;
                *reinterpret_cast<uint64_t*>(ds + 0x18) = 0xFULL;
            }
            *reinterpret_cast<uint8_t**>(dv + 0x08) = db + sn * 0x20;
            return;
        }
    }
    fn_vec_str_assign(dv, sb, se);
}

void* __fastcall Hook_CopyStaticModAssign(void* dst_v, const void* src_v) {
    if (!g_cfg.verify_mode && dst_v && src_v && dst_v != src_v && fn_vec_str_clear && fn_vec_str_assign && fn_vec_u32_reserve) {
        auto* d = static_cast<uint8_t*>(dst_v);
        const auto* s = static_cast<const uint8_t*>(src_v);
        if (d[0x10] != 0) {
            SC_HOT_INC(g_csm_m_dflat);
        } else if (*reinterpret_cast<void* const*>(s + 0xA8) != *reinterpret_cast<void* const*>(s + 0xB0) ||
                   *reinterpret_cast<void* const*>(d + 0xA8) != *reinterpret_cast<void* const*>(d + 0xB0) ||
                   *reinterpret_cast<void* const*>(s + 0x38) != *reinterpret_cast<void* const*>(s + 0x40) ||
                   *reinterpret_cast<void* const*>(d + 0x38) != *reinterpret_cast<void* const*>(d + 0x40)) {
            SC_HOT_INC(g_csm_m_vec);
        } else {
            const uintptr_t sc8_b = *reinterpret_cast<const uintptr_t*>(s + 0xC8);
            const uintptr_t sc8_e = *reinterpret_cast<const uintptr_t*>(s + 0xD0);
            const size_t sc8_bytes = sc8_e - sc8_b;
            uintptr_t dc8_b = *reinterpret_cast<const uintptr_t*>(d + 0xC8);
            uintptr_t dc8_cap = *reinterpret_cast<const uintptr_t*>(d + 0xD8);
            if (sc8_bytes > (dc8_cap - dc8_b)) {
                fn_vec_u32_reserve(d + 0xC8, sc8_bytes >> 2);
                dc8_b   = *reinterpret_cast<const uintptr_t*>(d + 0xC8);
                dc8_cap = *reinterpret_cast<const uintptr_t*>(d + 0xD8);
            }
            if (sc8_bytes > (dc8_cap - dc8_b)) {
                SC_HOT_INC(g_csm_m_c8);
            } else {
                const int32_t s_cnt = *reinterpret_cast<const int32_t*>(s + 0x64);
                const int32_t d_cap = *reinterpret_cast<const int32_t*>(d + 0x60);
                const auto* s_arr = *reinterpret_cast<const int32_t* const*>(s + 0x58);
                auto* d_arr = *reinterpret_cast<int32_t* const*>(d + 0x58);

                int32_t tmp_kv[64 * 2];
                int32_t out_cnt = 0;
                if (s_cnt > 0) {
                    if (!s_arr) {
                        out_cnt = -1;
                    } else if (s[0x10] != 0 && s_cnt >= 4) {
                        const __m128i v286 = _mm_set1_epi32(0x286);
                        int32_t i = 0;
                        const int32_t lim4 = s_cnt & ~3;
                        for (; i < lim4; i += 4) {
                            const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s_arr + i * 2));
                            const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s_arr + i * 2 + 4));
                            const __m128i keys = _mm_castps_si128(
                                _mm_shuffle_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), _MM_SHUFFLE(2, 0, 2, 0)));
                            if (_mm_movemask_epi8(_mm_cmpeq_epi32(keys, v286)) != 0xFFFF) {
                                for (int j = 0; j < 4; ++j) {
                                    const int32_t k = s_arr[(i + j) * 2];
                                    if (k != 0x286) {
                                        if (out_cnt >= 64) { out_cnt = -1; break; }
                                        tmp_kv[out_cnt * 2]     = k;
                                        tmp_kv[out_cnt * 2 + 1] = s_arr[(i + j) * 2 + 1];
                                        ++out_cnt;
                                    }
                                }
                                if (out_cnt < 0) break;
                            }
                        }
                        if (out_cnt >= 0) {
                            for (; i < s_cnt; ++i) {
                                const int32_t k = s_arr[i * 2];
                                if (k != 0x286) {
                                    if (out_cnt >= 64) { out_cnt = -1; break; }
                                    tmp_kv[out_cnt * 2]     = k;
                                    tmp_kv[out_cnt * 2 + 1] = s_arr[i * 2 + 1];
                                    ++out_cnt;
                                }
                            }
                        }
                    } else {
                        for (int32_t i = 0; i < s_cnt; ++i) {
                            const int32_t k = s_arr[i * 2];
                            if (k != 0x286) {
                                if (out_cnt >= 64) { out_cnt = -1; break; }
                                tmp_kv[out_cnt * 2]     = k;
                                tmp_kv[out_cnt * 2 + 1] = s_arr[i * 2 + 1];
                                ++out_cnt;
                            }
                        }
                    }
                }

                if (out_cnt < 0 || out_cnt > d_cap || (out_cnt > 0 && d_arr == nullptr)) {
                    SC_HOT_INC(g_csm_m_cap);
                } else {
                    using FnGetNameStr = const uint8_t*(__fastcall*)(const void*);
                    const auto* svt = *reinterpret_cast<void* const* const*>(s);
                    const uint8_t* s_name = reinterpret_cast<FnGetNameStr>(svt[0x40 / 8])(s);
                    if (!s_name || !fn_msvc_str_assign) {
                        SC_HOT_INC(g_csm_m_str);
                    } else {
                        d[0x11] = s[0x11];
                        d[0x12] = s[0x12];
                        FastAssignStdString(d + 0x18, s_name);
                        if (out_cnt > 0) {
                            std::memcpy(d_arr, tmp_kv, static_cast<size_t>(out_cnt) * 8u);
                        }
                        *reinterpret_cast<int32_t*>(d + 0x64) = out_cnt;
                        d[0xC0] = s[0xC0];
                        if (sc8_bytes > 0) {
                            std::memcpy(reinterpret_cast<void*>(dc8_b), reinterpret_cast<const void*>(sc8_b), sc8_bytes);
                        }
                        *reinterpret_cast<uintptr_t*>(d + 0xD0) = dc8_b + sc8_bytes;
                        FastAssignStrVec(d + 0xE0, s + 0xE0);
                        FastAssignStrVec(d + 0xF8, s + 0xF8);
                        FastAssignStdString(d + 0x110, s + 0x110);
                        FastAssignStdString(d + 0x130, s + 0x130);
                        d[0x150] = s[0x150];
                        d[0x151] = s[0x151];
                        d[0x152] = s[0x152];
                        *reinterpret_cast<int32_t*>(d + 0x154) = *reinterpret_cast<const int32_t*>(s + 0x154);
                        FastAssignStdString(d + 0x158, s + 0x158);
                        SC_HOT_INC(g_csm_fast);
                        return dst_v;
                    }
                }
            }
        }
    }
    SC_HOT_INC(g_csm_fbk);
    return g_orig_copy_static_mod_assign(dst_v, src_v);
}

__forceinline void ResetCModifierInPlace(uint8_t* m) {
    *reinterpret_cast<int32_t*>(m + 0x08) = 0x165;
    m[0x10] = 0;
    m[0x11] = 0;
    m[0x12] = 0;
    ResetStdStringInPlace(m + 0x18);
    *reinterpret_cast<void**>(m + 0x40) = *reinterpret_cast<void* const*>(m + 0x38);
    *reinterpret_cast<int32_t*>(m + 0x64) = 0;
    ResetStdVecInPlace(m + 0xA8, fn_vec_094300);
}

__forceinline void ResetCNamedModifierInPlace(uint8_t* nm) {
    ResetCModifierInPlace(nm);
    nm[0xC0] = 0;
    *reinterpret_cast<void**>(nm + 0xD0) = *reinterpret_cast<void* const*>(nm + 0xC8);
    if (*reinterpret_cast<void* const*>(nm + 0xE0) != *reinterpret_cast<void* const*>(nm + 0xE8)) {
        fn_vec_str_clear(nm + 0xE0);
    }
    if (*reinterpret_cast<void* const*>(nm + 0xF8) != *reinterpret_cast<void* const*>(nm + 0x100)) {
        fn_vec_str_clear(nm + 0xF8);
    }
    ResetStdStringInPlace(nm + 0x110);
    ResetStdStringInPlace(nm + 0x130);
    nm[0x150] = 0;
    nm[0x151] = 0;
    nm[0x152] = 0;
    *reinterpret_cast<int32_t*>(nm + 0x154) = -1;
    ResetStdStringInPlace(nm + 0x158);
}

void ResetProvinceModifierInPlace(uint8_t* pm, void* prov) {
    *reinterpret_cast<int32_t*>(pm + 0x00) = 0;
    *reinterpret_cast<void**>(pm + 0x08)   = prov;
    ResetCModifierInPlace(pm + 0x10);
    *reinterpret_cast<void**>(pm + 0xD0)   = prov;
    ResetCModifierInPlace(pm + 0xD8);
    ResetStdStringInPlace(pm + 0x198);
    for (int i = 0; i < 21; ++i) {
        ResetCNamedModifierInPlace(pm + 0x1B8 + i * 0x178);
    }
    ResetCModifierInPlace(pm + 0x2090);
    ResetCNamedModifierInPlace(pm + 0x2150);
    ResetCNamedModifierInPlace(pm + 0x22C8);
    *reinterpret_cast<uint64_t*>(pm + 0x2440) = 0;
    *reinterpret_cast<uint64_t*>(pm + 0x2448) = 0;
    pm[0x2450] = 0;
    *reinterpret_cast<uint32_t*>(pm + 0x2454) = 0;
    *reinterpret_cast<uint32_t*>(pm + 0x2458) = 0;
    *reinterpret_cast<uint32_t*>(pm + 0x245C) = 0;
    *reinterpret_cast<uint32_t*>(pm + 0x2460) = 0;
}

struct ProvCalcCtx {
    void*   pm;
    void*   owner_c;
    void*   ctrl_c;
    void*   eff_c;
    void*   prov;
    void*   static_mods;
    int32_t out_2460;
    int32_t pad;
};

__forceinline int32_t ClampModValue(void* cmod, uintptr_t mgr_off, int32_t val) {
    const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
    if (mgr) {
        void* hobj = *reinterpret_cast<void* const*>(mgr + mgr_off);
        if (hobj) {
            using FnModHook = void(__fastcall*)(void*, int32_t*, void*, int32_t*);
            auto* vt = *reinterpret_cast<void* const* const*>(hobj);
            int32_t tmp_in = val, tmp_out = val;
            reinterpret_cast<FnModHook>(vt[0x08 / 8])(hobj, &tmp_out, cmod, &tmp_in);
            val = tmp_out;
        }
    }
    return val;
}

__forceinline int32_t ReadModKey0x66(uint8_t* cmod) {
    int32_t val = 0;
    if (cmod[0x10] != 0) {
        const auto* flat = *reinterpret_cast<const uint8_t* const*>(cmod + 0x58);
        val = *reinterpret_cast<const int32_t*>(flat + 0x334);
    } else {
        const int32_t cnt = *reinterpret_cast<const int32_t*>(cmod + 0x64);
        const auto* arr = *reinterpret_cast<const int32_t* const*>(cmod + 0x58);
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] == 0x66) { val = arr[i * 2 + 1]; break; }
        }
    }
    return ClampModValue(cmod, 0x2680, val);
}

__forceinline void FastAddRefToFlat(uint8_t* d, const void* src_v) {
    const auto* s = static_cast<const uint8_t*>(src_v);
    auto* d_arr       = *reinterpret_cast<int32_t* const*>(d + 0x58);
    void** ref_end    = *reinterpret_cast<void** const*>(d + 0x40);
    void** ref_cap    = *reinterpret_cast<void** const*>(d + 0x48);
    const int32_t scnt = *reinterpret_cast<const int32_t*>(s + 0x64);
    if (d[0x10] != 0 && s[0x10] == 0 && d_arr && ref_end < ref_cap) {
        if (scnt <= 0) {
            *ref_end = const_cast<void*>(src_v);
            *reinterpret_cast<void***>(d + 0x40) = ref_end + 1;
            return;
        }
        const auto* s_arr = *reinterpret_cast<const int32_t* const*>(s + 0x58);
        if (s_arr) {
            bool ok = true;
            for (int32_t i = 0; i < scnt; ++i) {
                if (static_cast<uint32_t>(s_arr[i * 2]) > 0x286u) { ok = false; break; }
            }
            if (ok) {
                for (int32_t i = 0; i < scnt; ++i) {
                    const int32_t k = s_arr[i * 2];
                    if (k != 0x286) {
                        d_arr[k * 2]      = k;
                        d_arr[k * 2 + 1] += s_arr[i * 2 + 1];
                    }
                }
                *ref_end = const_cast<void*>(src_v);
                *reinterpret_cast<void***>(d + 0x40) = ref_end + 1;
                return;
            }
        }
    }
    fn_cmod_add_ref(d, src_v);
}

void FastProvSlot01_TempMods(ProvCalcCtx* ctx) {
    auto* pm_cmod = reinterpret_cast<uint8_t*>(ctx->pm) + 0x10;
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    const auto* p    = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F0);
    const auto* pend = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F8);
    for (; p < pend; ++p) {
        if (p + 2 < pend && p[2]) {
            _mm_prefetch(reinterpret_cast<const char*>(p[2]), _MM_HINT_T0);
        }
        if (!*p) continue;
        const void* mdef = *reinterpret_cast<const void* const*>(*p + 0x30);
        if (!mdef) continue;
        FastAddRefToFlat(pm_cmod, mdef);
    }
}

void FastProvSlot17_DevAndLocal(ProvCalcCtx* ctx) {
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    if ((*reinterpret_cast<const uint64_t*>(prov + 0x468) >> 56) == 0) return;

    auto* pm = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* sm = reinterpret_cast<const uint8_t*>(ctx->static_mods);

    const int32_t ebx = *reinterpret_cast<const int32_t*>(prov + 0x2E8);
    if (*reinterpret_cast<const int32_t*>(prov + 0x590) <= 0 && ebx > 0) {
        void* r14 = *reinterpret_cast<void* const*>(sm + 0x430);
        auto* vt = *reinterpret_cast<void* const* const*>(r14);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(r14)) {
            uint8_t* dst_a = pm + 0x1648;
            Hook_CopyStaticModAssign(dst_a, r14);
            int32_t scale_a = ebx;
            fn_cmod_scale(dst_a, &scale_a);
            FastAddRefToFlat(pm + 0x10, dst_a);
        }
    }

    uint8_t* dst = pm + 0x14D0;
    const void* src500 = *reinterpret_cast<const void* const*>(sm + 0x500);
    Hook_CopyStaticModAssign(dst, src500);

    if (dst[0x10] != 0) {
        auto* flat = *reinterpret_cast<int32_t* const*>(dst + 0x58);
        flat[0x50 / 4] = 0x0A;
        flat[0x54 / 4] = 1000;
    } else {
        const int32_t cnt = *reinterpret_cast<const int32_t*>(dst + 0x64);
        auto* arr = *reinterpret_cast<int32_t* const*>(dst + 0x58);
        bool found = false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] == 0x0A) {
                arr[i * 2 + 1] = 1000;
                found = true;
                break;
            }
        }
        if (!found) {
            int32_t key_a = 0x0A;
            int32_t val_1000 = 1000;
            fn_smallarr_insert(dst + 0x50, &key_a, &val_1000);
        }
    }

    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const auto* arr2640 = *reinterpret_cast<const int32_t* const*>(gs + 0x2640);
    int32_t scale_b = arr2640[pid];
    fn_cmod_scale(dst, &scale_b);

    int32_t out_a = 0;
    if (dst[0x10] != 0) {
        const auto* flat = *reinterpret_cast<const int32_t* const*>(dst + 0x58);
        out_a = flat[0x54 / 4];
    } else {
        const int32_t cnt = *reinterpret_cast<const int32_t*>(dst + 0x64);
        const auto* arr = *reinterpret_cast<const int32_t* const*>(dst + 0x58);
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] == 0x0A) { out_a = arr[i * 2 + 1]; break; }
        }
    }

    ctx->out_2460 = ClampModValue(dst, 0x400, out_a);
    FastAddRefToFlat(pm + 0x10, dst);
}

__forceinline bool IsPureAiCountrySimCache(const void* country_void) noexcept {
    if (!country_void || !g_eu4_base) return false;
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    const auto* country = reinterpret_cast<const uint8_t*>(country_void);
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(country + 0x20u);
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    if (cid < 0) return false;

    const uint64_t ptag = *reinterpret_cast<const uint64_t*>(gs + 0x1E60u);
    if (static_cast<int16_t>(ptag >> 32) == cid) return false;
    if (*reinterpret_cast<const uint8_t*>(gs + 0x1E66u) == 7u &&
        *reinterpret_cast<const uint8_t*>(gs + 0x1E6Fu) != 0u) {
        const uint64_t otag = *reinterpret_cast<const uint64_t*>(gs + 0x1E68u);
        if (static_cast<int16_t>(otag >> 32) == cid) return false;
    }

    const int32_t* beg = *reinterpret_cast<const int32_t* const*>(gs + 0x1D48u);
    const int32_t* end = *reinterpret_cast<const int32_t* const*>(gs + 0x1D50u);
    if (!beg || beg >= end) return false;
    if (cid >= (end - beg)) return false;
    return (beg[cid] == 0);
}

void FastProvSlot31_Buildings(ProvCalcCtx* ctx) {
    auto* pm   = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* prov = reinterpret_cast<uint8_t*>(ctx->prov);
    const auto* p    = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B0);
    const auto* pend = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B8);
    const void* trade_good = *reinterpret_cast<const void* const*>(prov + 0x458);
    int32_t ebp = 0;

    for (; p < pend; p += 0x10) {
        auto* bldg = *reinterpret_cast<uint8_t* const*>(p);
        if (!bldg) continue;
        if (*reinterpret_cast<const int32_t*>(bldg + 0x14) == 0) continue;
        if (ctx->ctrl_c != ctx->owner_c && bldg[0x69] != 0) continue;

        if (bldg[0x778] != 0) {
            pm[0x2450] = 1;
            ebp += ReadModKey0x66(bldg + 0x70) / 1000;
        }

        void* src_mod = bldg + 0x70;
        if (bldg[0x6B] != 0) {
            const int32_t gcnt = *reinterpret_cast<const int32_t*>(bldg + 0x75C);
            if (gcnt > 0) {
                const auto* garr = *reinterpret_cast<const void* const* const*>(bldg + 0x750);
                if (garr) {
                    for (int32_t i = 0; i < gcnt; ++i) {
                        if (garr[i] == trade_good) { src_mod = bldg + 0x1E0; break; }
                    }
                }
            }
        }

        bool has_mfg = false;
        const int32_t mcnt = *reinterpret_cast<const int32_t*>(bldg + 0x774);
        if (mcnt > 0) {
            const auto* marr = *reinterpret_cast<const void* const* const*>(bldg + 0x768);
            if (marr) {
                for (int32_t i = 0; i < mcnt; ++i) {
                    if (marr[i] == trade_good) { has_mfg = true; break; }
                }
            }
        }

        if (!has_mfg) {
            FastAddRefToFlat(pm + 0x10, src_mod);
        } else {
            const auto* mfg_mod = bldg + 0x350;
            const uintptr_t m_eb = *reinterpret_cast<const uintptr_t*>(mfg_mod + 0xA8u);
            const uintptr_t m_ee = *reinterpret_cast<const uintptr_t*>(mfg_mod + 0xB0u);
            const uintptr_t s_eb = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(src_mod) + 0xA8u);
            const uintptr_t s_ee = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(src_mod) + 0xB0u);
            if (m_eb == m_ee && s_eb == s_ee && !g_cfg.verify_mode && IsPureAiCountrySimCache(ctx->owner_c)) {
                FastAddRefToFlat(pm + 0x10, src_mod);
                FastAddRefToFlat(pm + 0x10, mfg_mod);
            } else {
                void* copy = fn_op_new(0x150);
                fn_copy_static_mod(copy, src_mod);
                int32_t scale1000 = 1000;
                fn_cmod_add_scaled(copy, bldg + 0x350, &scale1000);
                void* owned = copy;
                fn_cmod_add_owned(pm + 0x10, &owned);
                if (owned) {
                    auto* vt = *reinterpret_cast<void* const* const*>(owned);
                    reinterpret_cast<void(__fastcall*)(void*, int)>(vt[0])(owned, 1);
                }
            }
        }
    }

    const int32_t total_fort = ReadModKey0x66(pm + 0x10) / 1000;
    *reinterpret_cast<int32_t*>(pm + 0x2458) = total_fort;
    *reinterpret_cast<int32_t*>(pm + 0x2454) = total_fort - ebp;

    const auto* owner_c = reinterpret_cast<const uint8_t*>(ctx->owner_c);
    if (owner_c && *reinterpret_cast<const int32_t*>(owner_c + 0x14B8) == *reinterpret_cast<const int32_t*>(prov + 0x20) && ebp < 1) {
        *reinterpret_cast<int32_t*>(pm + 0x2458) = *reinterpret_cast<const int32_t*>(pm + 0x2454);
    }
}

__forceinline void DirectScaleCModInPlace(uint8_t* m, int32_t scale) {
    const int32_t cnt = *reinterpret_cast<const int32_t*>(m + 0x64);
    if (cnt <= 0) return;
    auto* arr = *reinterpret_cast<int32_t* const*>(m + 0x58);
    if (!arr) return;
    const int64_t sc = static_cast<int64_t>(scale);
    if (m[0x10] != 0) {
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] != 0x286) {
                arr[i * 2 + 1] = static_cast<int32_t>((static_cast<int64_t>(arr[i * 2 + 1]) * sc) / 1000LL);
            }
        }
    } else {
        for (int32_t i = 0; i < cnt; ++i) {
            arr[i * 2 + 1] = static_cast<int32_t>((static_cast<int64_t>(arr[i * 2 + 1]) * sc) / 1000LL);
        }
    }
}

__forceinline void DirectSetCModKey(uint8_t* m, int32_t key, int32_t val) {
    if (key == 0x286) return;
    if (m[0x10] != 0 && key >= 0 && key < 0x286) {
        auto* flat = *reinterpret_cast<int32_t* const*>(m + 0x58);
        if (flat) {
            flat[static_cast<size_t>(key) * 2u]      = key;
            flat[static_cast<size_t>(key) * 2u + 1u] = val;
            return;
        }
    }
    const int32_t cnt = *reinterpret_cast<const int32_t*>(m + 0x64);
    auto* arr = *reinterpret_cast<int32_t* const*>(m + 0x58);
    if (arr) {
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] == key) {
                arr[i * 2 + 1] = val;
                return;
            }
        }
    }
    int32_t k_tmp = key;
    int32_t v_tmp = val;
    fn_smallarr_insert(m + 0x50, &k_tmp, &v_tmp);
}

__forceinline int32_t DirectCModGetVal(const void* mod_void, int32_t mod_id) {
    const auto* mb = reinterpret_cast<const uint8_t*>(mod_void);
    const auto* pairs = *reinterpret_cast<const int32_t* const*>(mb + 0x58);
    int32_t raw = 0;
    if (mb[0x10] != 0 && mod_id >= 0 && mod_id <= 0x286) {
        if (pairs) raw = pairs[static_cast<int64_t>(mod_id) * 2 + 1];
    } else {
        const int32_t sz = *reinterpret_cast<const int32_t*>(mb + 0x64);
        if (sz > 0 && pairs) {
            for (int32_t i = 0; i < sz; ++i) {
                if (pairs[static_cast<int64_t>(i) * 2] == mod_id) {
                    raw = pairs[static_cast<int64_t>(i) * 2 + 1];
                    break;
                }
            }
        }
    }
    const uintptr_t def_tbl = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
    void* clamp_obj = (def_tbl && mod_id >= 0)
        ? *reinterpret_cast<void* const*>(def_tbl + static_cast<uint64_t>(static_cast<uint32_t>(mod_id)) * 96ULL + 0x40ULL)
        : nullptr;
    if (clamp_obj) {
        using FnClamp = void(__fastcall*)(void*, int32_t*, const void*, const int32_t*);
        auto* vt = *reinterpret_cast<void* const* const*>(clamp_obj);
        int32_t out_v = raw;
        reinterpret_cast<FnClamp>(vt[1])(clamp_obj, &out_v, mod_void, &raw);
        return out_v;
    }
    return raw;
}

__forceinline bool DirectCModHasBoolKey(const void* mod_void, int32_t key) {
    uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
    if (!mgr) return false;
    const uint64_t entry_off = static_cast<uint64_t>(static_cast<uint32_t>(key)) * 96ULL;
    void* hobj = *reinterpret_cast<void* const*>(mgr + entry_off + 0x40ULL);
    int32_t mapped = *reinterpret_cast<const int32_t*>(mgr + entry_off + 0x54ULL);
    if (hobj) {
        using FnMapKey = int32_t(__fastcall*)(void*, int32_t);
        auto* vt = *reinterpret_cast<void* const* const*>(hobj);
        mapped = reinterpret_cast<FnMapKey>(vt[2])(hobj, mapped);
        mgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
    }
    const uint64_t mapped_off = static_cast<uint64_t>(static_cast<uint32_t>(mapped)) * 96ULL;
    if ((*reinterpret_cast<const uint8_t*>(mgr + mapped_off + 0x5CULL) & 0x40u) == 0u) {
        return false;
    }
    return DirectCModGetVal(mod_void, key) != 0;
}

__forceinline void DirectCopyScaleAddRef(uint8_t* pm_cmod, uint8_t* dst, const void* src, int32_t scale) {
    Hook_CopyStaticModAssign(dst, src);
    DirectScaleCModInPlace(dst, scale);
    FastAddRefToFlat(pm_cmod, dst);
}

void FastProvSlot15_BaseDev(ProvCalcCtx* ctx) {
    auto* pm       = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* pm_cmod  = pm + 0x10;
    auto* prov     = reinterpret_cast<uint8_t*>(ctx->prov);
    const auto* sm = reinterpret_cast<const uint8_t*>(ctx->static_mods);
    const auto* owner_c = reinterpret_cast<const uint8_t*>(ctx->owner_c);
    const auto* cap_bonus_obj = (owner_c && *reinterpret_cast<const int32_t*>(owner_c + 0x14B8) == *reinterpret_cast<const int32_t*>(prov + 0x20))
        ? *reinterpret_cast<const uint8_t* const*>(owner_c + 0x9A78)
        : nullptr;

    const int32_t prod_bonus = cap_bonus_obj ? ((*reinterpret_cast<const int32_t*>(cap_bonus_obj + 0x20) / 1000) * 1000) : 0;
    const int32_t prod = *reinterpret_cast<const int32_t*>(prov + 0x3E8) + prod_bonus;
    if (prod > 0) {
        void* sm_prod = *reinterpret_cast<void* const*>(sm + 0x400);
        auto* vt = *reinterpret_cast<void* const* const*>(sm_prod);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_prod)) {
            DirectCopyScaleAddRef(pm_cmod, pm + 0xC00, sm_prod, prod);
        }
    }

    const int32_t tax_bonus = cap_bonus_obj ? ((*reinterpret_cast<const int32_t*>(cap_bonus_obj + 0x1C) / 1000) * 1000) : 0;
    const int32_t tax = *reinterpret_cast<const int32_t*>(prov + 0x3E4) + tax_bonus;
    if (tax > 0) {
        void* sm_tax = *reinterpret_cast<void* const*>(sm + 0x3F0);
        auto* vt = *reinterpret_cast<void* const* const*>(sm_tax);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_tax)) {
            DirectCopyScaleAddRef(pm_cmod, pm + 0xA88, sm_tax, tax);
        }
    }

    FnProvGetDev fn_manp = g_orig_get_manp ? g_orig_get_manp : fn_s15_get_manp_raw;
    int32_t manp = 0;
    fn_manp(prov, &manp, 1, nullptr);
    if (manp > 0) {
        void* sm_manp = *reinterpret_cast<void* const*>(sm + 0x380);
        auto* vt = *reinterpret_cast<void* const* const*>(sm_manp);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_manp)) {
            DirectCopyScaleAddRef(pm_cmod, pm + 0xD78, sm_manp, manp);
        }
    }

    FnProvGetTotDev fn_dev = g_orig_prov_totdev ? g_orig_prov_totdev : fn_s15_get_dev_raw;
    int32_t dev = 0;
    fn_dev(prov, &dev, 0, 1, nullptr);
    if (dev > 0) {
        void* sm_dev = *reinterpret_cast<void* const*>(sm + 0x3A0);
        auto* vt = *reinterpret_cast<void* const* const*>(sm_dev);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_dev)) {
            uint8_t* dst = pm + 0xEF0;
            Hook_CopyStaticModAssign(dst, sm_dev);
            DirectScaleCModInPlace(dst, dev);

            void* sm_dev2 = *reinterpret_cast<void* const*>(sm + 0x3B0);
            auto* vt2 = *reinterpret_cast<void* const* const*>(sm_dev2);
            if (reinterpret_cast<FnBoolPtr1>(vt2[0x90 / 8])(sm_dev2)) {
                int32_t zero_arg = 0;
                int32_t dev_sc = 0;
                fn_s15_get_dev_scale(prov, &dev_sc, &zero_arg);
                uint8_t* dst2 = pm + 0x1068;
                Hook_CopyStaticModAssign(dst2, sm_dev2);
                DirectScaleCModInPlace(dst2, dev_sc);
                const int32_t k0d = DirectCModGetVal(dst2, 0x0D);
                DirectSetCModKey(dst, 0x0D, k0d);
            }

            const uint64_t own_tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
            if ((own_tag >> 56) == 0 || *reinterpret_cast<void* const*>(prov + 0x550) == nullptr) {
                DirectSetCModKey(dst, 0x37, 0);
                DirectSetCModKey(dst, 0x31, 0);
            }
            if ((own_tag >> 56) == 0 || (ctx->owner_c && fn_s15_has_no_sailors(ctx->owner_c))) {
                DirectSetCModKey(dst, 0x31, 0);
            }
            FastAddRefToFlat(pm_cmod, dst);
        }
    }
}

void FastProvSlot21_Autonomy(ProvCalcCtx* ctx) {
    auto* pm       = reinterpret_cast<uint8_t*>(ctx->pm);
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    const auto* sm = reinterpret_cast<const uint8_t*>(ctx->static_mods);

    int32_t aut = *reinterpret_cast<const int32_t*>(prov + 0x428);
    const int32_t min_aut = *reinterpret_cast<const int32_t*>(prov + 0x2DF0);
    const int32_t max_aut = *reinterpret_cast<const int32_t*>(prov + 0x2DF4);
    if (aut < min_aut) aut = min_aut;
    if (aut > max_aut) aut = max_aut;
    const int32_t scale = aut / 100;
    const bool is_terr = (prov[0x958] & 4u) != 0u;

    void* sm_a = *reinterpret_cast<void* const*>(sm + (is_terr ? 0x530 : 0x510));
    uint8_t* dst_a = pm + 0x4A8;
    {
        auto* vt = *reinterpret_cast<void* const* const*>(sm_a);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_a)) {
            Hook_CopyStaticModAssign(dst_a, sm_a);
            DirectScaleCModInPlace(dst_a, scale);
        }
    }

    void* sm_b = *reinterpret_cast<void* const*>(sm + (is_terr ? 0x540 : 0x520));
    {
        auto* vt = *reinterpret_cast<void* const* const*>(sm_b);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_b)) {
            uint8_t* dst_b = pm + 0x1AB0;
            Hook_CopyStaticModAssign(dst_b, sm_b);
            DirectScaleCModInPlace(dst_b, scale);
        }
    }
    FastAddRefToFlat(pm + 0x10, dst_a);
}

void FastProvSlot32_ReligionTol(ProvCalcCtx* ctx) {
    auto* pm       = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* pm_cmod  = pm + 0x10;
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    auto* relig    = *reinterpret_cast<uint8_t* const*>(prov + 0x448);
    FastAddRefToFlat(pm_cmod, relig + 0x120);

    {
        auto* vt = *reinterpret_cast<void* const* const*>(relig);
        if (!reinterpret_cast<FnBoolPtr1>(vt[0x40 / 8])(relig)) return;
    }

    auto* ctrl_c = reinterpret_cast<uint8_t*>(ctx->ctrl_c);
    if (!ctrl_c) return;
    const auto* sm = reinterpret_cast<const uint8_t*>(ctx->static_mods);

    if (relig[0x113] != 0 && relig == *reinterpret_cast<void* const*>(ctrl_c + 0xF30)) {
        void* sm_rel = *reinterpret_cast<void* const*>(sm + 0x9B0);
        auto* vt = *reinterpret_cast<void* const* const*>(sm_rel);
        if (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_rel)) {
            DirectCopyScaleAddRef(pm_cmod, pm + 0x1358, sm_rel, *reinterpret_cast<const int32_t*>(ctrl_c + 0xF88));
        }
    }

    const uint64_t ctag = *reinterpret_cast<const uint64_t*>(ctrl_c + 0x20);
    if ((ctag >> 56) == 0 || static_cast<uint8_t>(ctag >> 48) == 7) return;
    const int32_t cid = static_cast<int16_t>(ctag >> 32);
    if (cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagReb) ||
        cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagPir) ||
        cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagNat)) {
        return;
    }

    void* sm_pos = *reinterpret_cast<void* const*>(sm + 0x360);
    void* sm_neg = *reinterpret_cast<void* const*>(sm + 0x370);
    {
        auto* vt_p = *reinterpret_cast<void* const* const*>(sm_pos);
        if (!reinterpret_cast<FnBoolPtr1>(vt_p[0x90 / 8])(sm_pos)) return;
        auto* vt_n = *reinterpret_cast<void* const* const*>(sm_neg);
        if (!reinterpret_cast<FnBoolPtr1>(vt_n[0x90 / 8])(sm_neg)) return;
    }

    int32_t tol = 0;
    fn_s32_get_tol_core(ctrl_c, &tol, pm_cmod, relig);
    void* chosen = sm_pos;
    if (tol < 0) {
        chosen = sm_neg;
        uint8_t* cmods = fn_s32_get_cached_mods(ctrl_c + 0x28C0);
        if ((cmods && DirectCModHasBoolKey(cmods + 8, 0xE7)) || (prov[0x958] & 4u) != 0u) {
            tol = 0;
        }
    }
    DirectCopyScaleAddRef(pm_cmod, pm + 0x11E0, chosen, tol);
}

void FastProvSlot34_Separatism(ProvCalcCtx* ctx) {
    auto* pm       = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* pm_cmod  = pm + 0x10;
    const auto* sm = reinterpret_cast<const uint8_t*>(ctx->static_mods);
    void* sm_sep   = *reinterpret_cast<void* const*>(sm + 0x3D0);
    {
        auto* vt = *reinterpret_cast<void* const* const*>(sm_sep);
        if (!reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm_sep)) return;
    }
    int32_t c3 = DirectCModGetVal(pm_cmod, 0xC3);
    const int32_t years = fn_s34_get_sep_years(ctx->prov, &c3, 1);
    if (years > 0) {
        DirectCopyScaleAddRef(pm_cmod, pm + 0x17C0, sm_sep, years * 1000);
    }
}

void RunProvCalcMod36Fast(uint8_t* pm, bool sample_slots) {
    *reinterpret_cast<int32_t*>(pm + 0x00) = 1;
    pm[0x20] = 1;
    {
        auto* vt = *reinterpret_cast<void* const* const*>(pm + 0x10);
        auto vfn48 = reinterpret_cast<FnVoidPtr1>(vt[0x48 / 8]);
        vfn48(pm + 0x10);
    }
    auto* prov = *reinterpret_cast<uint8_t* const*>(pm + 0x08);
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const auto* carr  = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ccnt = (cm && carr) ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    const uint64_t own_tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
    const uint64_t ctl_tag = *reinterpret_cast<const uint64_t*>(prov + 0x470);
    const int16_t own_cid = static_cast<int16_t>(own_tag >> 32);
    const int16_t ctl_cid = static_cast<int16_t>(ctl_tag >> 32);
    void* owner_c = (own_cid >= 0 && static_cast<int32_t>(own_cid) < ccnt) ? reinterpret_cast<void*>(carr[own_cid]) : nullptr;
    void* ctrl_c  = (ctl_cid >= 0 && static_cast<int32_t>(ctl_cid) < ccnt) ? reinterpret_cast<void*>(carr[ctl_cid]) : nullptr;
    void* eff_c   = owner_c;
    if ((ctl_tag >> 56) != 0 && static_cast<uint8_t>(ctl_tag >> 48) != 7) {
        const int32_t reb = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagReb);
        const int32_t pir = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagPir);
        const int32_t nat = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagNat);
        if (ctl_cid != reb && ctl_cid != pir && ctl_cid != nat) eff_c = ctrl_c;
    }

    ProvCalcCtx ctx{ pm, owner_c, ctrl_c, eff_c, prov, fn_get_static_mods(), 0, 0 };
    const auto* tbl = reinterpret_cast<const FnVoidPtr1*>(g_eu4_base + eu4::RVA_Tbl_ProvCalc36);
    const bool s15_ok = (fn_s15_get_manp_raw && fn_s15_get_dev_raw && fn_s15_get_dev_scale && fn_s15_has_no_sailors);
    const bool s32_ok = (fn_s32_get_tol_core && fn_s32_get_cached_mods);
    const bool s34_ok = (fn_s34_get_sep_years != nullptr);
    if (sample_slots) {
        for (int s = 0; s < 36; ++s) {
            uint64_t t0 = __rdtsc();
            if (s == 1)                 FastProvSlot01_TempMods(&ctx);
            else if (s == 15 && s15_ok) FastProvSlot15_BaseDev(&ctx);
            else if (s == 17)           FastProvSlot17_DevAndLocal(&ctx);
            else if (s == 21)           FastProvSlot21_Autonomy(&ctx);
            else if (s == 31)           FastProvSlot31_Buildings(&ctx);
            else if (s == 32 && s32_ok) FastProvSlot32_ReligionTol(&ctx);
            else if (s == 34 && s34_ok) FastProvSlot34_Separatism(&ctx);
            else                        tbl[s](&ctx);
            uint64_t t1 = __rdtsc();
            g_pcm_slot_cyc[s].fetch_add(t1 - t0, std::memory_order_relaxed);
        }
    } else {
        tbl[0](&ctx);
        FastProvSlot01_TempMods(&ctx);
        for (int s = 2; s < 15; ++s) tbl[s](&ctx);
        if (s15_ok) FastProvSlot15_BaseDev(&ctx); else tbl[15](&ctx);
        tbl[16](&ctx);
        FastProvSlot17_DevAndLocal(&ctx);
        for (int s = 18; s < 21; ++s) tbl[s](&ctx);
        FastProvSlot21_Autonomy(&ctx);
        for (int s = 22; s < 31; ++s) tbl[s](&ctx);
        FastProvSlot31_Buildings(&ctx);
        if (s32_ok) FastProvSlot32_ReligionTol(&ctx); else tbl[32](&ctx);
        tbl[33](&ctx);
        if (s34_ok) FastProvSlot34_Separatism(&ctx); else tbl[34](&ctx);
        tbl[35](&ctx);
    }

    int32_t edi = 0;
    if (pm[0x20] != 0) {
        const auto* flat = *reinterpret_cast<const uint8_t* const*>(pm + 0x68);
        edi = *reinterpret_cast<const int32_t*>(flat + 0x54);
    } else {
        const int32_t cnt = *reinterpret_cast<const int32_t*>(pm + 0x74);
        const auto* arr = *reinterpret_cast<const int32_t* const*>(pm + 0x68);
        for (int32_t i = 0; i < cnt; ++i) {
            if (arr[i * 2] == 0x0A) { edi = arr[i * 2 + 1]; break; }
        }
    }
    *reinterpret_cast<int32_t*>(pm + 0x245C) = ClampModValue(pm + 0x10, 0x400, edi);
    *reinterpret_cast<int32_t*>(pm + 0x2460) = ctx.out_2460;
    *reinterpret_cast<int32_t*>(pm + 0x00)   = 2;
}

void __fastcall Hook_ProvCalcMod(void* prov) {
    if (tl_suppress_prov_cm > 0) {
        const int32_t pid = prov ? ResolveProvIdFast(prov) : -1;
        BumpProvLocalEpochsByPid(pid, 2u);
        return;
    }
    bool sample_qpc = false;
    bool sample_slots = false;
    LARGE_INTEGER q0{}, q1{}, q2{};
    if (g_cfg.log_bench) {
        thread_local uint32_t tl_pcm_calls = 0u;
        const uint32_t call_n = tl_pcm_calls++;
        if ((call_n & 15u) == 0u) {
            g_prov_cm_calls.fetch_add(16u, std::memory_order_relaxed);
            sample_qpc   = true;
            sample_slots = ((call_n & 63u) == 0u);
            QueryPerformanceCounter(&q0);
        }
    }

    const int32_t pid = prov ? ResolveProvIdFast(prov) : -1;
    BumpProvLocalEpochsByPid(pid, 1u);
    struct ProvEpochGuard {
        int32_t pid;
        ~ProvEpochGuard() { BumpProvLocalEpochsByPid(pid, 1u); }
    } ep_guard{pid};

    bool use_fast = !g_cfg.verify_mode && prov && fn_dbg_logger_inst && fn_get_static_mods &&
                    fn_vec_094300 && fn_vec_str_clear && fn_cmod_add_ref && fn_op_new && fn_copy_static_mod &&
                    fn_cmod_add_scaled && fn_cmod_add_owned && fn_cmod_scale &&
                    fn_smallarr_insert && g_orig_copy_static_mod_assign;
    if (use_fast) {
        const auto* dbg = reinterpret_cast<const uint8_t*>(fn_dbg_logger_inst());
        if (dbg && (dbg[0x38] & 1u) != 0) use_fast = false;
    }
    auto* pb = reinterpret_cast<uint8_t*>(prov);
    if (use_fast && *reinterpret_cast<const int32_t*>(pb + 0x988 + 0x18) != 0x165) {
        use_fast = false;
    }

    if (!use_fast) {
        g_orig_prov_cm(prov);
        if (sample_qpc) {
            QueryPerformanceCounter(&q2);
            g_prov_cm_qpc.fetch_add((q2.QuadPart - q0.QuadPart) * 16LL, std::memory_order_relaxed);
        }
        return;
    }

    ResetProvinceModifierInPlace(pb + 0x988, prov);
    if (sample_qpc) QueryPerformanceCounter(&q1);

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs && *reinterpret_cast<const uint8_t*>(gs + 0x7485) == 0 &&
        *reinterpret_cast<const uint8_t*>(gs + 0x2520) != 0 &&
        *reinterpret_cast<const int32_t*>(pb + 0x20) != 0) {
        RunProvCalcMod36Fast(pb + 0x988, sample_slots);
    }

    if (sample_qpc) {
        QueryPerformanceCounter(&q2);
        g_prov_cm_rst_qpc.fetch_add((q1.QuadPart - q0.QuadPart) * 16LL, std::memory_order_relaxed);
        g_prov_cm_c36_qpc.fetch_add((q2.QuadPart - q1.QuadPart) * 16LL, std::memory_order_relaxed);
        g_prov_cm_qpc.fetch_add((q2.QuadPart - q0.QuadPart) * 16LL, std::memory_order_relaxed);
    }
}

uint64_t __fastcall Hook_ProvSetFortMaint(uint64_t prov, uint64_t a2, uint64_t a3, uint64_t a4) {
    const int32_t pid = prov ? ResolveProvIdFast(reinterpret_cast<const void*>(prov)) : -1;
    BumpProvLocalEpochsByPid(pid, 1u);
    uint64_t r = g_orig_set_fort_maint(prov, a2, a3, a4);
    BumpProvLocalEpochsByPid(pid, 1u);
    return r;
}

__forceinline bool ComputeProvCapTag(uint64_t own_raw, int32_t pid, uint32_t& out_cap_tag) {
    out_cap_tag = 0u;
    if ((own_raw >> 56) == 0) return true;
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return false;
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    const auto* carr   = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int16_t ocid = static_cast<int16_t>(own_raw >> 32);
    if (!carr || ocid < 0 || static_cast<int32_t>(ocid) >= ccnt || !carr[ocid]) return true;
    const auto* owner_c = reinterpret_cast<const uint8_t*>(carr[ocid]);
    const bool is_cap = (*reinterpret_cast<const int32_t*>(owner_c + 0x14B8) == pid);
    if (!is_cap) return true;
    if (*reinterpret_cast<const void* const*>(owner_c + 0x9A78) != nullptr) return false;
    out_cap_tag = 0x55AA55AAu;
    return true;
}

template <int Kind>
__declspec(noinline) int32_t* Hook_ProvGetDev_Verify(void* prov, int32_t* out_fixed, uint8_t include_mods, int32_t fast_val) {
    FnProvGetDev orig_fn = (Kind == 0) ? g_orig_get_tax : ((Kind == 1) ? g_orig_get_prod : g_orig_get_manp);
    int32_t orig_v = 0;
    int32_t* ret = orig_fn(prov, &orig_v, include_mods, nullptr);
    if (orig_v != fast_val) {
        const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(prov) + 0x20u);
        LogSimVerifyMismatch(g_dev_mismatches, 1u,
            "ProvDev(kind=%d) pid=%d fast=%d orig=%d", Kind, pid, fast_val, orig_v);
    }
    *out_fixed = orig_v;
    return (ret == &orig_v) ? out_fixed : ret;
}

template <int Kind>
int32_t* __fastcall Hook_ProvGetDev(void* prov, int32_t* out_fixed, uint8_t include_mods, void* out_tooltip) {
    FnProvGetDev orig_fn = (Kind == 0) ? g_orig_get_tax : ((Kind == 1) ? g_orig_get_prod : g_orig_get_manp);
    if (!prov || !out_fixed || out_tooltip != nullptr) {
        return orig_fn(prov, out_fixed, include_mods, out_tooltip);
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    constexpr size_t kBaseOff   = (Kind == 0) ? 0x3E4u : ((Kind == 1) ? 0x3E8u : 0x3E0u);
    constexpr size_t kTribalOff = (Kind == 0) ? 0x1Cu  : ((Kind == 1) ? 0x20u  : 0x24u);
    int32_t val = *reinterpret_cast<const int32_t*>(pb + kBaseOff);

    if (include_mods != 0u) {
        const uint64_t own_raw = *reinterpret_cast<const uint64_t*>(pb + 0x468u);
        const int16_t cid = static_cast<int16_t>(own_raw >> 32);
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (cm && cid >= 0) {
            const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu);
            const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
            if (carr && cid < ccnt && carr[cid]) {
                const auto* owner = reinterpret_cast<const uint8_t*>(carr[cid]);
                const auto* tribal = *reinterpret_cast<const uint8_t* const*>(owner + 0x9A78u);
                if (tribal && *reinterpret_cast<const int32_t*>(owner + 0x14B8u) == *reinterpret_cast<const int32_t*>(pb + 0x20u)) {
                    val += (*reinterpret_cast<const int32_t*>(tribal + kTribalOff) / 1000) * 1000;
                }
            }
        }
    }

    if (g_cfg.log_bench) {
        SC_HOT_INC(g_dev_calls);
        SC_HOT_INC(g_dev_hits);
    }
    if (g_cfg.verify_mode) {
        return Hook_ProvGetDev_Verify<Kind>(prov, out_fixed, include_mods, val);
    }
    *out_fixed = val;
    return out_fixed;
}

struct alignas(32) ProvTotDevSlot {
    std::atomic<uint32_t> seq{0};
    uint32_t tag   = 0;
    uint32_t lep   = 0;
    uint32_t own   = 0xFFFFFFFFu;
    int32_t  val   = 0;
    uint32_t flags = 0;
    uint64_t pad   = 0;
};
static_assert(sizeof(ProvTotDevSlot) == 32, "ProvTotDevSlot must be 32 bytes");
ProvTotDevSlot* g_prov_totdev_slots = nullptr;

int32_t* __fastcall Hook_ProvGetTotalDev(void* prov, int32_t* out_fixed, uint8_t base_only, uint8_t include_mods, void* out_tooltip) {
    if (!prov || !out_fixed || out_tooltip != nullptr || !g_prov_dev_slots || !g_prov_totdev_slots) {
        return g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, out_tooltip);
    }
    const int32_t pid = ResolveProvIdFast(prov);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxCachedProvs) {
        return g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, out_tooltip);
    }

    SC_HOT_INC(g_prov_totdev_calls);

    ProvDevSlot& s = g_prov_dev_slots[pid];
    const uint32_t lep = s.local_epoch.load(std::memory_order_acquire);
    if ((lep & 1u) != 0u) {
        return g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, nullptr);
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    const uint64_t own_raw = *reinterpret_cast<const uint64_t*>(pb + 0x468);
    uint32_t cap_tag = 0u;
    if (!ComputeProvCapTag(own_raw, pid, cap_tag)) {
        return g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, nullptr);
    }

    if (base_only != 0) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        if (gs) {
            const auto* gs_b = reinterpret_cast<const uint8_t*>(gs);
            if (gs_b[0x7484] == 0 && gs_b[0x7480] == 0) {
                return g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, nullptr);
            }
        }
    }

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t own_cid = static_cast<uint32_t>(own_raw >> 32);
    const uint32_t cme = ((own_raw >> 56) != 0) ? GetCountryModEpoch(static_cast<int16_t>(own_cid)) : 0u;
    const uint32_t raw_manp = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x3E0));
    const uint32_t raw_tax  = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x3E4));
    const uint32_t raw_prod = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x3E8));
    const uint32_t raw_aut  = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x428));

    if (base_only == 0 && include_mods != 0) {
        const uint32_t base_h = (gep * 0x9E3779B1u) ^ (cme * 0x85EBCA77u) ^ (raw_aut * 0x27D4EB2Fu) ^ cap_tag ^ 1u;
        const uint32_t tag_t  = base_h ^ (raw_tax  * 0xC2B2AE35u);
        const uint32_t tag_p  = base_h ^ (raw_prod * 0xC2B2AE35u);
        const uint32_t tag_m  = base_h ^ (raw_manp * 0xC2B2AE35u);

        const uint32_t sq1 = s.seq.load(std::memory_order_acquire);
        if ((sq1 & 1u) == 0u) {
            const uint32_t ct = s.tag_tax,  clt = s.lep_tax,  cot = s.own_tax;
            const uint32_t cp = s.tag_prod, clp = s.lep_prod, cop = s.own_prod;
            const uint32_t cm = s.tag_manp, clm = s.lep_manp, com = s.own_manp;
            const int32_t  vt = s.val_tax,  vp  = s.val_prod, vm  = s.val_manp;
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t sq2 = s.seq.load(std::memory_order_relaxed);
            if (sq1 == sq2 &&
                ct == tag_t && clt == lep && cot == own_cid &&
                cp == tag_p && clp == lep && cop == own_cid &&
                cm == tag_m && clm == lep && com == own_cid) {
                const int32_t sum = vt + vp + vm;
                SC_HOT_INC(g_prov_totdev_hits);
                if (g_cfg.verify_mode) {
                    int32_t orig_v = 0;
                    int32_t* ret = g_orig_prov_totdev(prov, &orig_v, base_only, include_mods, nullptr);
                    if (orig_v != sum) {
                        LogSimVerifyMismatch(g_prov_totdev_mismatches, 1u,
                            "ProvTotDev(fused) pid=%d cached=%d orig=%d", pid, sum, orig_v);
                    }
                    *out_fixed = orig_v;
                    return (ret == &orig_v) ? out_fixed : ret;
                }
                *out_fixed = sum;
                return out_fixed;
            }
        }

        int32_t vt = 0, vp = 0, vm = 0;
        Hook_ProvGetDev<0>(prov, &vt, 1, nullptr);
        Hook_ProvGetDev<1>(prov, &vp, 1, nullptr);
        Hook_ProvGetDev<2>(prov, &vm, 1, nullptr);
        const int32_t sum = vt + vp + vm;
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            int32_t* ret = g_orig_prov_totdev(prov, &orig_v, base_only, include_mods, nullptr);
            if (orig_v != sum) {
                LogSimVerifyMismatch(g_prov_totdev_mismatches, 1u,
                    "ProvTotDev(pop) pid=%d fast=%d orig=%d", pid, sum, orig_v);
            }
            *out_fixed = orig_v;
            return (ret == &orig_v) ? out_fixed : ret;
        }
        *out_fixed = sum;
        return out_fixed;
    }

    const uint32_t raw_3ec = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x3EC));
    const uint32_t raw_3f0 = static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(pb + 0x3F0));
    const uint32_t flg = (base_only ? 2u : 0u) | (include_mods ? 1u : 0u);
    const uint32_t tag = (gep * 0x9E3779B1u) ^ (cme * 0x85EBCA77u) ^
                         (raw_tax * 0xC2B2AE35u) ^ (raw_prod * 0x27D4EB2Fu) ^
                         (raw_manp * 0x165667B1u) ^ (raw_aut * 0xD3A2646Cu) ^
                         (raw_3ec * 0xFD7046C5u) ^ (raw_3f0 * 0xB55A4F09u) ^ cap_tag ^ 1u;

    ProvTotDevSlot& ts = g_prov_totdev_slots[pid];
    const uint32_t sq1 = ts.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u) {
        const uint32_t c_tag = ts.tag, c_lep = ts.lep, c_own = ts.own, c_flg = ts.flags;
        const int32_t  c_val = ts.val;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t sq2 = ts.seq.load(std::memory_order_relaxed);
        if (sq1 == sq2 && c_tag == tag && c_lep == lep && c_own == own_cid && c_flg == flg) {
            SC_HOT_INC(g_prov_totdev_hits);
            if (g_cfg.verify_mode) {
                int32_t orig_v = 0;
                int32_t* ret = g_orig_prov_totdev(prov, &orig_v, base_only, include_mods, nullptr);
                if (orig_v != c_val) {
                    LogSimVerifyMismatch(g_prov_totdev_mismatches, 1u,
                        "ProvTotDev(base=%u,mod=%u) pid=%d cached=%d orig=%d",
                        base_only, include_mods, pid, c_val, orig_v);
                }
                *out_fixed = orig_v;
                return (ret == &orig_v) ? out_fixed : ret;
            }
            *out_fixed = c_val;
            return out_fixed;
        }
    }

    int32_t* ret = g_orig_prov_totdev(prov, out_fixed, base_only, include_mods, nullptr);
    const int32_t computed = *out_fixed;
    const uint32_t post_cme = ((own_raw >> 56) != 0) ? GetCountryModEpoch(static_cast<int16_t>(own_cid)) : 0u;
    if (s.local_epoch.load(std::memory_order_acquire) == lep &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        post_cme == cme) {
        uint32_t expected_sq = ts.seq.load(std::memory_order_relaxed);
        if ((expected_sq & 1u) == 0u &&
            ts.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
            ts.val   = computed;
            ts.own   = own_cid;
            ts.lep   = lep;
            ts.flags = flg;
            ts.tag   = tag;
            ts.seq.store(expected_sq + 2u, std::memory_order_release);
        }
    }
    return ret;
}

struct alignas(32) OwnerUnrestSlot {
    std::atomic<uint32_t> seq{0};
    uint32_t global_ep = 0;
    uint32_t mod_ep    = 0;
    int32_t  contrib   = 0;
    uint64_t pad[2]{};
};
static_assert(sizeof(OwnerUnrestSlot) == 32, "OwnerUnrestSlot must be 32 bytes");
constexpr uint32_t kOwnerUnrestSlots = 8192;
OwnerUnrestSlot* g_owner_unrest_slots = nullptr;

int32_t* __fastcall Hook_ProvGetUnrest(void* prov, int32_t* out_fixed, const int32_t* in_base) {
    if (!prov || !out_fixed || !in_base || !g_owner_unrest_slots) {
        return g_orig_prov_unrest(prov, out_fixed, in_base);
    }
    SC_HOT_INC(g_prov_unrest_calls);

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    if (pb[0x46F] == 0) {
        SC_HOT_INC(g_prov_unrest_hits);
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            int32_t* ret = g_orig_prov_unrest(prov, &orig_v, in_base);
            if (orig_v != 0) g_prov_unrest_mismatches.fetch_add(1u, std::memory_order_relaxed);
            *out_fixed = orig_v;
            return (ret == &orig_v) ? out_fixed : ret;
        }
        *out_fixed = 0;
        return out_fixed;
    }

    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return g_orig_prov_unrest(prov, out_fixed, in_base);
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    const auto* carr   = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int16_t owner_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(pb + 0x468)) >> 32);
    if (!carr || owner_cid < 0 || static_cast<int32_t>(owner_cid) >= ccnt || owner_cid >= 4096) {
        return g_orig_prov_unrest(prov, out_fixed, in_base);
    }
    const auto* owner = reinterpret_cast<const uint8_t*>(carr[owner_cid]);
    if (!owner) return g_orig_prov_unrest(prov, out_fixed, in_base);

    if (owner[0x2883] != 0 ||
        (*reinterpret_cast<const int32_t*>(pb + 0x3F8) > 0 && (pb[0x958] & 0x10u) == 0)) {
        SC_HOT_INC(g_prov_unrest_hits);
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            int32_t* ret = g_orig_prov_unrest(prov, &orig_v, in_base);
            if (orig_v != 0) g_prov_unrest_mismatches.fetch_add(1u, std::memory_order_relaxed);
            *out_fixed = orig_v;
            return (ret == &orig_v) ? out_fixed : ret;
        }
        *out_fixed = 0;
        return out_fixed;
    }

    if (*reinterpret_cast<const int32_t*>(owner + 0x28C8) != 2) {
        return g_orig_prov_unrest(prov, out_fixed, in_base);
    }

    int32_t local_u = *reinterpret_cast<const int32_t*>(pb + 0x408);
    const int32_t u_cnt = *reinterpret_cast<const int32_t*>(pb + 0x424);
    if (u_cnt > 0) {
        const auto* u_arr = *reinterpret_cast<const uint8_t* const*>(pb + 0x418);
        if (!u_arr) return g_orig_prov_unrest(prov, out_fixed, in_base);
        for (int32_t i = 0; i < u_cnt; ++i) {
            local_u += *reinterpret_cast<const int32_t*>(u_arr + static_cast<size_t>(i) * 0x28u + 0x20u);
        }
    }

    const auto* p448 = *reinterpret_cast<const uint8_t* const*>(pb + 0x448);
    if (!p448) return g_orig_prov_unrest(prov, out_fixed, in_base);
    const uint32_t has_578 = (*reinterpret_cast<void* const*>(p448 + 0x578) != nullptr) ? 1u : 0u;

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t cme = GetCountryModEpoch(owner_cid);
    OwnerUnrestSlot& sl = g_owner_unrest_slots[(static_cast<uint32_t>(owner_cid) << 1) | has_578];

    const uint32_t sq1 = sl.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u) {
        const uint32_t cg = sl.global_ep;
        const uint32_t cm_e = sl.mod_ep;
        const int32_t  cc = sl.contrib;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t sq2 = sl.seq.load(std::memory_order_relaxed);
        if (sq1 == sq2 && cg == gep && cm_e == cme) {
            const int32_t fast_val = *in_base + local_u + cc;
            SC_HOT_INC(g_prov_unrest_hits);
            if (g_cfg.verify_mode) {
                int32_t orig_v = 0;
                int32_t* ret = g_orig_prov_unrest(prov, &orig_v, in_base);
                if (orig_v != fast_val) {
                    LogSimVerifyMismatch(g_prov_unrest_mismatches, 1u,
                        "ProvUnrest cid=%d has578=%u cached=%d orig=%d",
                        static_cast<int>(owner_cid), has_578, fast_val, orig_v);
                }
                *out_fixed = orig_v;
                return (ret == &orig_v) ? out_fixed : ret;
            }
            *out_fixed = fast_val;
            return out_fixed;
        }
    }

    const int32_t base_snap = *in_base;
    int32_t* ret = g_orig_prov_unrest(prov, out_fixed, in_base);
    const int32_t computed = *out_fixed;
    if (*reinterpret_cast<const int32_t*>(owner + 0x28C8) == 2 &&
        GetCountryModEpoch(owner_cid) == cme &&
        g_global_epoch.load(std::memory_order_acquire) == gep) {
        const int32_t contrib = computed - base_snap - local_u;
        uint32_t expected_sq = sl.seq.load(std::memory_order_relaxed);
        if ((expected_sq & 1u) == 0u &&
            sl.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
            sl.contrib   = contrib;
            sl.mod_ep    = cme;
            sl.global_ep = gep;
            sl.seq.store(expected_sq + 2u, std::memory_order_release);
        }
    }
    return ret;
}

void __fastcall MonSubPostLoopFast(void* gs_void) {
    if (!gs_void) return;
    g_mon_postloop_calls.fetch_add(1u, std::memory_order_relaxed);

    const auto* gsb = reinterpret_cast<const uint8_t*>(gs_void);
    const auto* beg = *reinterpret_cast<const uint8_t* const* const*>(gsb + 0x1CE8);
    const auto* end = *reinterpret_cast<const uint8_t* const* const*>(gsb + 0x1CF0);
    if (!beg || beg >= end) return;

    uint64_t stack_bits[64]{};
    std::vector<uint64_t> dyn_bits;
    int32_t max_cid = -1;
    for (const uint8_t* const* p = beg; p < end; ++p) {
        const uint8_t* c = *p;
        if (!c) continue;
        const int32_t cid = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(c + 0x20)) >> 32));
        if (cid < 0) continue;
        if (cid > max_cid) max_cid = cid;
        if (cid < 4096) {
            stack_bits[static_cast<uint32_t>(cid) >> 6] |= (1ULL << (static_cast<uint32_t>(cid) & 63u));
        } else {
            const size_t w = static_cast<size_t>(cid) >> 6;
            if (dyn_bits.size() <= w) dyn_bits.resize(w + 1, 0ULL);
            dyn_bits[w] |= (1ULL << (static_cast<uint32_t>(cid) & 63u));
        }
    }
    if (max_cid < 0) return;

    const int32_t lim_cid = max_cid + 1;
    const bool has_dyn = !dyn_bits.empty();

    for (const uint8_t* const* p = beg; p < end; ++p) {
        const uint8_t* r10 = *p;
        if (!r10) continue;
        int32_t cnt_180c = *reinterpret_cast<const int32_t*>(r10 + 0x180C);
        if (cnt_180c <= 0) continue;
        const auto* arr_1800 = *reinterpret_cast<const uint8_t* const*>(r10 + 0x1800);
        if (!arr_1800) continue;
        if (cnt_180c > lim_cid) cnt_180c = lim_cid;

        const uint8_t* slot = arr_1800;
        for (int32_t cid = 0; cid < cnt_180c; ++cid, slot += 24) {
            const int32_t scnt = *reinterpret_cast<const int32_t*>(slot + 0x14);
            if (scnt == 0) continue;
            const bool valid = (cid < 4096)
                ? (((stack_bits[static_cast<uint32_t>(cid) >> 6] >> (static_cast<uint32_t>(cid) & 63u)) & 1ULL) != 0ULL)
                : (has_dyn && (static_cast<size_t>(cid) >> 6) < dyn_bits.size() &&
                   (((dyn_bits[static_cast<size_t>(cid) >> 6] >> (static_cast<uint32_t>(cid) & 63u)) & 1ULL) != 0ULL));
            if (!valid) continue;
            auto* const* obj_arr = *reinterpret_cast<uint8_t* const* const*>(slot + 0x08);
            if (!obj_arr) continue;
            for (int32_t k = 0; k < scnt; ++k) {
                uint8_t* obj = obj_arr[k];
                const uint8_t v = obj[0x24];
                if (obj[0x25] != v) obj[0x25] = v;
            }
        }
    }

    if (g_cfg.verify_mode) {
        uint64_t missed = 0;
        for (const uint8_t* const* p = beg; p < end; ++p) {
            const uint8_t* r10 = *p;
            if (!r10) continue;
            const int32_t cnt_180c = *reinterpret_cast<const int32_t*>(r10 + 0x180C);
            const auto* arr_1800 = *reinterpret_cast<const uint8_t* const*>(r10 + 0x1800);
            if (cnt_180c <= 0 || !arr_1800) continue;
            for (const uint8_t* const* q = beg; q < end; ++q) {
                const uint8_t* r9 = *q;
                if (!r9) continue;
                const int32_t cid = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(r9 + 0x20)) >> 32));
                if (cid < 0 || cid >= cnt_180c) continue;
                const uint8_t* slot = arr_1800 + static_cast<size_t>(cid) * 24u;
                const int32_t scnt = *reinterpret_cast<const int32_t*>(slot + 0x14);
                if (scnt == 0) continue;
                auto* const* obj_arr = *reinterpret_cast<uint8_t* const* const*>(slot + 0x08);
                if (!obj_arr) continue;
                for (int32_t k = 0; k < scnt; ++k) {
                    uint8_t* obj = obj_arr[k];
                    if (obj[0x25] != obj[0x24]) {
                        obj[0x25] = obj[0x24];
                        ++missed;
                    }
                }
            }
        }
        if (missed > 0) {
            LogSimVerifyMismatch(g_mon_postloop_mismatches, missed,
                "MonSubPostLoop missed=%llu", static_cast<unsigned long long>(missed));
        }
    }
}

struct DailyTbb1Entry {
    uintptr_t ctry;
    uintptr_t rel_base;
    int32_t   ocid;
    int32_t   pad;
};

struct DailyTbb1Snap {
    uint32_t  epoch  = 0;
    uintptr_t gs_arr = 0;
    int32_t   gs_cnt = 0;
    std::vector<DailyTbb1Entry> entries;
};

constexpr size_t                    kMaxRetiredSnaps = 64;
SRWLOCK                             g_tbb1_build_lock = SRWLOCK_INIT;
std::atomic<const DailyTbb1Snap*>   g_tbb1_pub_snap{nullptr};
std::vector<DailyTbb1Snap*>         g_tbb1_retired;

void __fastcall Hook_DailyTbb1(void* ctry_void) {
    struct DailyTbb1Guard {
        DailyTbb1Guard() noexcept { g_in_daily_tbb1.fetch_add(1, std::memory_order_relaxed); }
        ~DailyTbb1Guard() noexcept { g_in_daily_tbb1.fetch_sub(1, std::memory_order_relaxed); }
    } tbb1_guard;
    if (!ctry_void || !fn_daily_tbb1_dlc) {
        if (g_orig_daily_tbb1) g_orig_daily_tbb1(ctry_void);
        return;
    }
    if (!fn_daily_tbb1_dlc()) return;

    const auto* self = reinterpret_cast<const uint8_t*>(ctry_void);
    if (self[0x27] == 0 || self[0x26] == 7) return;
    const int32_t self_cid = static_cast<int32_t>(*reinterpret_cast<const int16_t*>(self + 0x24));
    const int32_t excl0 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0);
    const int32_t excl1 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1);
    const int32_t excl2 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);
    if (self_cid == excl0 || self_cid == excl1 || self_cid == excl2) return;
    if (*reinterpret_cast<const int32_t*>(self + 0x1344) == 0) return;

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return;
    const uintptr_t gs_arr = *reinterpret_cast<const uintptr_t*>(gs + 0x1D08);
    const int32_t   gs_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
    if (!gs_arr || gs_cnt <= 0) return;

    const auto* arr_9980 = *reinterpret_cast<const int32_t* const*>(self + 0x9980);
    if (!arr_9980 || self_cid < 0) {
        g_orig_daily_tbb1(ctry_void);
        return;
    }

    SC_HOT_INC(g_daily_tbb1_calls);

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const DailyTbb1Snap* snap = g_tbb1_pub_snap.load(std::memory_order_acquire);
    if (!snap || snap->epoch != gep || snap->gs_arr != gs_arr || snap->gs_cnt != gs_cnt) {
        AcquireSRWLockExclusive(&g_tbb1_build_lock);
        snap = g_tbb1_pub_snap.load(std::memory_order_relaxed);
        if (!snap || snap->epoch != gep || snap->gs_arr != gs_arr || snap->gs_cnt != gs_cnt) {
            auto* fresh = new DailyTbb1Snap();
            fresh->epoch  = gep;
            fresh->gs_arr = gs_arr;
            fresh->gs_cnt = gs_cnt;
            fresh->entries.reserve(static_cast<size_t>(gs_cnt));
            const auto* raw_arr = reinterpret_cast<const uintptr_t*>(gs_arr);
            for (int32_t i = 0; i < gs_cnt; ++i) {
                const uintptr_t o = raw_arr[i];
                if (!o) continue;
                const uint64_t otag = *reinterpret_cast<const uint64_t*>(o + 0x20);
                if ((otag >> 56) == 0) continue;
                if (((otag >> 48) & 0xFFu) == 7u) continue;
                const int32_t ocid = static_cast<int32_t>(static_cast<int16_t>(otag >> 32));
                if (ocid < 0) continue;
                if (ocid == excl0 || ocid == excl1 || ocid == excl2) continue;
                if (*reinterpret_cast<const int32_t*>(o + 0x1344) == 0) continue;
                const uintptr_t rb = *reinterpret_cast<const uintptr_t*>(o + 0x1510);
                if (!rb) continue;
                fresh->entries.push_back({o, rb, ocid, 0});
            }
            const DailyTbb1Snap* prev = g_tbb1_pub_snap.exchange(fresh, std::memory_order_release);
            if (prev) {
                g_tbb1_retired.push_back(const_cast<DailyTbb1Snap*>(prev));
                if (g_tbb1_retired.size() > kMaxRetiredSnaps) {
                    delete g_tbb1_retired.front();
                    g_tbb1_retired.erase(g_tbb1_retired.begin());
                }
            }
            snap = fresh;
        }
        ReleaseSRWLockExclusive(&g_tbb1_build_lock);
    }

    const DailyTbb1Entry* ents = snap ? snap->entries.data() : nullptr;
    const size_t ent_cnt = snap ? snap->entries.size() : 0u;
    if (ent_cnt == 0 || !ents) return;

    const size_t self_off = static_cast<size_t>(self_cid) * 72ULL + 0x20ULL;
    const uintptr_t self_u = reinterpret_cast<uintptr_t>(ctry_void);

    std::vector<int32_t> snap_before;
    std::vector<int32_t> snap_fast;
    if (g_cfg.verify_mode) {
        snap_before.resize(ent_cnt);
        for (size_t i = 0; i < ent_cnt; ++i) {
            snap_before[i] = *reinterpret_cast<const int32_t*>(ents[i].rel_base + self_off);
        }
    }

    constexpr size_t kMarkSz = 4096;
    thread_local uint32_t tl_mark[kMarkSz]{};
    thread_local uint32_t tl_gen = 0;
    if (++tl_gen == 0) {
        std::memset(tl_mark, 0, sizeof(tl_mark));
        tl_gen = 1;
    }
    const uint32_t gen = tl_gen;
    bool overflow_mark = false;

    const auto* arr_1548 = *reinterpret_cast<const uint8_t* const*>(self + 0x1548);
    const int32_t cnt_1554 = *reinterpret_cast<const int32_t*>(self + 0x1554);
    if (arr_1548 && cnt_1554 > 0) {
        for (int32_t i = 0; i < cnt_1554; ++i) {
            const int32_t c = *reinterpret_cast<const int32_t*>(arr_1548 + static_cast<size_t>(i) * 16u);
            if (c == self_cid) continue;
            if (c >= 0 && static_cast<size_t>(c) < kMarkSz) tl_mark[c] = gen;
            else overflow_mark = true;
        }
    }
    const auto* node = *reinterpret_cast<const uint8_t* const*>(self + 0x2248);
    while (node) {
        const int32_t c = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(node + 0x10)) >> 32));
        if (c >= 0 && static_cast<size_t>(c) < kMarkSz) tl_mark[c] = gen;
        else overflow_mark = true;
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x28);
    }

    if (overflow_mark) {
        g_orig_daily_tbb1(ctry_void);
        return;
    }

    constexpr size_t kPf = 8;
    for (size_t i = 0; i < ent_cnt; ++i) {
        if (i + kPf < ent_cnt) {
            _mm_prefetch(reinterpret_cast<const char*>(ents[i + kPf].rel_base + self_off), _MM_HINT_T0);
        }
        const DailyTbb1Entry& e = ents[i];
        int32_t* p = reinterpret_cast<int32_t*>(e.rel_base + self_off);
        const bool is_zero = (e.ctry == self_u) ||
                             (e.ocid >= 0 && static_cast<size_t>(e.ocid) < kMarkSz && tl_mark[e.ocid] == gen);
        if (is_zero) {
            if (*p != 0) *p = 0;
        } else {
            const int32_t old_v = *p;
            int32_t nv = old_v + arr_9980[e.ocid];
            if (nv < 0) nv = 0;
            else if (nv > 100000) nv = 100000;
            if (old_v != nv) *p = nv;
        }
    }

    if (g_cfg.verify_mode) {
        snap_fast.resize(ent_cnt);
        for (size_t i = 0; i < ent_cnt; ++i) {
            int32_t* p = reinterpret_cast<int32_t*>(ents[i].rel_base + self_off);
            snap_fast[i] = *p;
            *p = snap_before[i];
        }
        g_orig_daily_tbb1(ctry_void);
        uint64_t bad = 0;
        for (size_t i = 0; i < ent_cnt; ++i) {
            const int32_t orig_v = *reinterpret_cast<const int32_t*>(ents[i].rel_base + self_off);
            if (orig_v != snap_fast[i]) ++bad;
        }
        if (bad > 0) {
            LogSimVerifyMismatch(g_daily_tbb1_mismatches, bad,
                "DailyTbb1 cid=%d diffs=%llu", self_cid, static_cast<unsigned long long>(bad));
        }
    }
}

struct DailyProv2Fleet {
    int32_t  f_idx;
    int32_t  range;
    uint64_t unit_tag;
};

struct DailyProv2Snap {
    uint32_t  epoch = 0;
    uintptr_t f_beg = 0;
    uintptr_t f_end = 0;
    std::vector<DailyProv2Fleet> fleets;
    std::vector<uint64_t>        pos_range_tags;
};

const uintptr_t* g_prov2_map_ptr_addr   = nullptr;
const uintptr_t* g_prov2_fleet_beg_addr = nullptr;
const uintptr_t* g_prov2_fleet_end_addr = nullptr;

SRWLOCK                            g_prov2_build_lock = SRWLOCK_INIT;
std::atomic<const DailyProv2Snap*> g_prov2_pub_snap{nullptr};
std::vector<DailyProv2Snap*>       g_prov2_retired;

void __fastcall Hook_DailyProvTbb2(void* a1, void* a2, void** prov_pp) {
    if (!prov_pp || !*prov_pp || !g_prov2_map_ptr_addr || !g_prov2_fleet_beg_addr || !g_prov2_fleet_end_addr) {
        g_orig_daily_prov2(a1, a2, prov_pp);
        return;
    }

    auto* prov = reinterpret_cast<uint8_t*>(*prov_pp);
    const auto* tmpl = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
    if (!tmpl) {
        g_orig_daily_prov2(a1, a2, prov_pp);
        return;
    }
    if ((tmpl[0x228] & 8u) != 0u) return;

    SC_HOT_INC(g_daily_prov2_calls);

    const uintptr_t map_ptr = *g_prov2_map_ptr_addr;
    const uintptr_t f_beg   = *g_prov2_fleet_beg_addr;
    const uintptr_t f_end   = *g_prov2_fleet_end_addr;
    if (!map_ptr) {
        g_orig_daily_prov2(a1, a2, prov_pp);
        return;
    }

    uint64_t* const v_beg = *reinterpret_cast<uint64_t* const*>(prov + 0x118);
    uint64_t* const v_cap = *reinterpret_cast<uint64_t* const*>(prov + 0x128);
    if (f_beg == f_end) {
        *reinterpret_cast<uint64_t**>(prov + 0x120) = v_beg;
        return;
    }

    const uintptr_t prov_tmpl_arr = *reinterpret_cast<const uintptr_t*>(map_ptr + 0x6C0);
    const int32_t   dist_stride   = *reinterpret_cast<const int32_t*>(map_ptr + 0x17C0);
    const auto*     dist_mat      = *reinterpret_cast<const int32_t* const*>(map_ptr + 0x17C8);
    if (!prov_tmpl_arr) {
        g_orig_daily_prov2(a1, a2, prov_pp);
        return;
    }

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const DailyProv2Snap* snap = g_prov2_pub_snap.load(std::memory_order_acquire);
    if (!snap || snap->epoch != gep || snap->f_beg != f_beg || snap->f_end != f_end) {
        AcquireSRWLockExclusive(&g_prov2_build_lock);
        snap = g_prov2_pub_snap.load(std::memory_order_relaxed);
        if (!snap || snap->epoch != gep || snap->f_beg != f_beg || snap->f_end != f_end) {
            auto* fresh = new DailyProv2Snap();
            fresh->epoch = gep;
            fresh->f_beg = f_beg;
            fresh->f_end = f_end;
            const size_t n = (f_end > f_beg) ? ((f_end - f_beg) >> 4) : 0;
            fresh->fleets.reserve(n);
            for (uintptr_t p = f_beg; p < f_end; p += 16) {
                const uint32_t f_pid = *reinterpret_cast<const uint32_t*>(p);
                const int32_t  range = *reinterpret_cast<const int32_t*>(p + 4);
                const uint64_t utag  = *reinterpret_cast<const uint64_t*>(p + 8);
                const int32_t  f_idx = *reinterpret_cast<const int32_t*>(
                    prov_tmpl_arr + static_cast<size_t>(f_pid) * 0x230u + 0x1B0u);
                fresh->fleets.push_back({f_idx, range, utag});
                if (range > 0) fresh->pos_range_tags.push_back(utag);
            }
            const DailyProv2Snap* prev = g_prov2_pub_snap.exchange(fresh, std::memory_order_release);
            if (prev) {
                g_prov2_retired.push_back(const_cast<DailyProv2Snap*>(prev));
                if (g_prov2_retired.size() > kMaxRetiredSnaps) {
                    delete g_prov2_retired.front();
                    g_prov2_retired.erase(g_prov2_retired.begin());
                }
            }
            snap = fresh;
        }
        ReleaseSRWLockExclusive(&g_prov2_build_lock);
    }

    if (!snap) {
        g_orig_daily_prov2(a1, a2, prov_pp);
        return;
    }

    const uint32_t pid = *reinterpret_cast<const uint32_t*>(prov + 0x20);
    const int32_t p_idx = *reinterpret_cast<const int32_t*>(
        prov_tmpl_arr + static_cast<size_t>(pid) * 0x230u + 0x1B0u);
    const size_t cap_n = (v_cap >= v_beg) ? static_cast<size_t>(v_cap - v_beg) : 0;

    uint64_t* out_cur = v_beg;
    if (p_idx < 0) {
        SC_HOT_INC(g_daily_prov2_inland);
        const size_t pn = snap->pos_range_tags.size();
        if (pn == 0) {
            *reinterpret_cast<uint64_t**>(prov + 0x120) = v_beg;
        } else if (pn <= cap_n) {
            std::memcpy(v_beg, snap->pos_range_tags.data(), pn * sizeof(uint64_t));
            out_cur = v_beg + pn;
            *reinterpret_cast<uint64_t**>(prov + 0x120) = out_cur;
        } else {
            g_orig_daily_prov2(a1, a2, prov_pp);
            return;
        }
    } else {
        if (!dist_mat) {
            g_orig_daily_prov2(a1, a2, prov_pp);
            return;
        }
        const int32_t* const dist_row = dist_mat + static_cast<int64_t>(p_idx) * static_cast<int64_t>(dist_stride);
        const DailyProv2Fleet* fl = snap->fleets.data();
        const size_t fn = snap->fleets.size();
        for (size_t i = 0; i < fn; ++i) {
            const DailyProv2Fleet& f = fl[i];
            const int32_t dist = (f.f_idx >= 0) ? dist_row[f.f_idx] : 0;
            if (dist < f.range) {
                if (out_cur == v_cap) {
                    g_orig_daily_prov2(a1, a2, prov_pp);
                    return;
                }
                *out_cur++ = f.unit_tag;
            }
        }
        *reinterpret_cast<uint64_t**>(prov + 0x120) = out_cur;
    }

    if (g_cfg.verify_mode) {
        const size_t fast_n = static_cast<size_t>(out_cur - v_beg);
        std::vector<uint64_t> fast_copy(v_beg, v_beg + fast_n);
        g_orig_daily_prov2(a1, a2, prov_pp);
        const uint64_t* ob = *reinterpret_cast<const uint64_t* const*>(prov + 0x118);
        const uint64_t* oe = *reinterpret_cast<const uint64_t* const*>(prov + 0x120);
        const size_t orig_n = (oe >= ob) ? static_cast<size_t>(oe - ob) : 0;
        bool match = (orig_n == fast_n);
        if (match && fast_n > 0) {
            match = (std::memcmp(ob, fast_copy.data(), fast_n * sizeof(uint64_t)) == 0);
        }
        if (!match) {
            LogSimVerifyMismatch(g_daily_prov2_mismatches, 1u,
                "DailyProvTbb2 pid=%u p_idx=%d fast_n=%zu orig_n=%zu", pid, p_idx, fast_n, orig_n);
        }
    }
}

int32_t* __fastcall Hook_GetMaxGarrison(const void* prov, int32_t* out_fixed, void* desc) {
    if (!prov || !out_fixed || desc != nullptr || !g_prov_fort_slots) {
        return g_orig_max_garr(prov, out_fixed, desc);
    }

    int32_t pid = ResolveProvIdFast(prov);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxCachedProvs) {
        return g_orig_max_garr(prov, out_fixed, desc);
    }

    SC_HOT_INC(g_fort_calls);

    ProvFortSlot& s = g_prov_fort_slots[pid];
    const uint32_t lep = s.local_epoch.load(std::memory_order_acquire);
    if ((lep & 1u) != 0u) {
        return g_orig_max_garr(prov, out_fixed, nullptr);
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    uint64_t ctrl_raw = *reinterpret_cast<const uint64_t*>(pb + 0x470);
    uint8_t  ctrl_val = static_cast<uint8_t>(ctrl_raw >> 56);
    int16_t  ctrl_cid = ctrl_val ? static_cast<int16_t>(ctrl_raw >> 32) : static_cast<int16_t>(-1);
    uint8_t  fstate   = pb[0x8F4];
    uint32_t cstate   = (static_cast<uint32_t>(static_cast<uint16_t>(ctrl_cid)) << 8) | static_cast<uint32_t>(fstate);
    uint32_t cme      = ctrl_val ? GetCountryModEpoch(ctrl_cid) : 0u;
    uint32_t gep      = g_global_epoch.load(std::memory_order_acquire);

    uint32_t sq1 = s.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u) {
        uint32_t cg = s.global_ep;
        uint32_t cl = s.local_ep;
        uint32_t cm = s.ctrl_mod_ep;
        uint32_t cs = s.ctrl_state;
        int32_t  cv = s.val;
        std::atomic_thread_fence(std::memory_order_acquire);
        uint32_t sq2 = s.seq.load(std::memory_order_relaxed);
        if (sq1 == sq2 && cg == gep && cl == lep && cm == cme && cs == cstate) {
            SC_HOT_INC(g_fort_hits);
            if (g_cfg.verify_mode) {
                int32_t orig_v = 0;
                int32_t* ret = g_orig_max_garr(prov, &orig_v, nullptr);
                if (orig_v != cv) {
                    LogSimVerifyMismatch(g_fort_mismatches, 1u,
                        "FortLevel pid=%d cached=%d orig=%d", pid, cv, orig_v);
                }
                *out_fixed = orig_v;
                return (ret == &orig_v) ? out_fixed : ret;
            }
            *out_fixed = cv;
            return out_fixed;
        }
    }

    int32_t* ret = g_orig_max_garr(prov, out_fixed, nullptr);
    int32_t computed = *out_fixed;

    const uint32_t post_cme = ctrl_val ? GetCountryModEpoch(ctrl_cid) : 0u;
    if (s.local_epoch.load(std::memory_order_acquire) == lep &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        post_cme == cme) {
        uint32_t expected_sq = s.seq.load(std::memory_order_relaxed);
        if ((expected_sq & 1u) == 0u &&
            s.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
            s.val         = computed;
            s.ctrl_state  = cstate;
            s.ctrl_mod_ep = cme;
            s.local_ep    = lep;
            s.global_ep   = gep;
            s.seq.store(expected_sq + 2u, std::memory_order_release);
        }
    }
    return ret;
}

constexpr uint32_t kMilTableBits = 16;
constexpr uint32_t kMilTableSize = 1u << kMilTableBits;
constexpr uint32_t kMilTableMask = kMilTableSize - 1u;

std::atomic<uint64_t>* g_mil_table = nullptr;

template <FnGeneric4* OrigPtr>
uint64_t __fastcall Hook_MilMutatorWrap(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    BeginMilAccessMutation();
    uint64_t r = (*OrigPtr)(a1, a2, a3, a4);
    g_trade_power_epoch.fetch_add(1u, std::memory_order_release);
    EndMilAccessMutation();
    return r;
}

thread_local int      tl_in_ai_fm = 0;
thread_local uint64_t tl_aifm_seq = 0;

uint64_t __fastcall Hook_AiForeignMinTimed(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    ++tl_aifm_seq;
    ++tl_in_ai_fm;
    if (!g_cfg.log_bench) {
        uint64_t r = g_orig_aifm(a1, a2, a3, a4);
        --tl_in_ai_fm;
        return r;
    }
    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);
    uint64_t r = g_orig_aifm(a1, a2, a3, a4);
    --tl_in_ai_fm;
    QueryPerformanceCounter(&q1);
    g_aifm_calls.fetch_add(1u, std::memory_order_relaxed);
    g_aifm_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    return r;
}

uint64_t __fastcall Hook_CtryMonthlySerialTimed(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    g_trade_power_epoch.fetch_add(1u, std::memory_order_release);
    if (!g_cfg.log_bench) {
        BeginMilAccessMutation();
        uint64_t r = g_orig_monthly_serial(a1, a2, a3, a4);
        EndMilAccessMutation();
        return r;
    }
    const bool is_dead = (a1 != 0) && (*reinterpret_cast<const int32_t*>(a1 + 0x1344) == 0);
    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);
    ++tl_in_mon_cser;
    BeginMilAccessMutation();
    uint64_t r = g_orig_monthly_serial(a1, a2, a3, a4);
    EndMilAccessMutation();
    --tl_in_mon_cser;
    QueryPerformanceCounter(&q1);
    const int64_t dt = q1.QuadPart - q0.QuadPart;
    g_mon_cser_calls.fetch_add(1u, std::memory_order_relaxed);
    g_mon_cser_qpc.fetch_add(dt, std::memory_order_relaxed);
    if (is_dead) {
        g_mon_cser_dead_calls.fetch_add(1u, std::memory_order_relaxed);
        g_mon_cser_dead_qpc.fetch_add(dt, std::memory_order_relaxed);
    }
    return r;
}

uint64_t __fastcall Hook_InitSavegame(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    BeginMilAccessMutation();
    uint64_t r = g_orig_init_save(a1, a2, a3, a4);
    EndMilAccessMutation();
    if (g_eu4_base && eu4::RVA_g_GameState) {
        uintptr_t cur_gs = 0;
        if (eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_GameState, cur_gs) && cur_gs != 0) {
            g_observed_world_ptr.store(cur_gs, std::memory_order_release);
        }
    }
    InvalidateSimCachesGlobal();
    NotifySessionReset();
    return r;
}

bool __fastcall Hook_HasMilAccess(const void* taker, uint64_t giver_tag, uint8_t chk_cond, uint8_t chk_alt, void* desc) {
    if (!taker || desc != nullptr || !g_mil_table) {
        return g_orig_mil_access(taker, giver_tag, chk_cond, chk_alt, desc);
    }

    SC_HOT_INC(g_mil_calls);

    int16_t taker_idx = *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(taker) + 0x24);
    int16_t giver_idx = static_cast<int16_t>(giver_tag >> 32);
    if ((giver_tag >> 56) != 0ULL && taker_idx == giver_idx) {
        SC_HOT_INC(g_mil_hits);
        return true;
    }

    if (g_mil_mut_depth.load(std::memory_order_acquire) > 0) {
        return g_orig_mil_access(taker, giver_tag, chk_cond, chk_alt, nullptr);
    }
    uint32_t ep = g_mil_epoch.load(std::memory_order_acquire);
    if ((ep & 1u) != 0u || g_mil_mut_depth.load(std::memory_order_acquire) > 0) {
        return g_orig_mil_access(taker, giver_tag, chk_cond, chk_alt, nullptr);
    }

    uint64_t key35 = PackMilAccessKey(taker_idx, giver_idx, chk_cond, chk_alt, static_cast<uint8_t>(giver_tag >> 56));
    uint64_t ep28  = static_cast<uint64_t>((ep >> 1) & 0x0FFFFFFFu);
    uint64_t tag63 = (ep28 << 35) | key35;

    uint32_t idx = static_cast<uint32_t>(((key35 ^ (key35 >> 17)) * 0x9E3779B97F4A7C15ULL) >> (64 - kMilTableBits)) & kMilTableMask;
    uint64_t entry = g_mil_table[idx].load(std::memory_order_relaxed);
    if ((entry >> 1) == tag63 && g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        g_mil_epoch.load(std::memory_order_acquire) == ep) {
        bool cached_res = (entry & 1ULL) != 0ULL;
        SC_HOT_INC(g_mil_hits);
        if (g_cfg.verify_mode) {
            bool orig_res = g_orig_mil_access(taker, giver_tag, chk_cond, chk_alt, nullptr);
            if (orig_res != cached_res) {
                LogSimVerifyMismatch(g_mil_mismatches, 1u,
                    "MilAccess taker=%d giver=%d cond=%u alt=%u cached=%d orig=%d",
                    taker_idx, giver_idx, chk_cond, chk_alt, cached_res ? 1 : 0, orig_res ? 1 : 0);
            }
            return orig_res;
        }
        return cached_res;
    }

    bool res = g_orig_mil_access(taker, giver_tag, chk_cond, chk_alt, nullptr);
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        g_mil_epoch.load(std::memory_order_acquire) == ep) {
        g_mil_table[idx].store((tag63 << 1) | (res ? 1ULL : 0ULL), std::memory_order_relaxed);
    }
    return res;
}

struct WinterCacheSlot {
    const void* climate = nullptr;
    uint64_t    ses_ep  = 0;
    int32_t     date    = INT32_MIN;
    uint8_t     val     = 0;
    uint8_t     valid   = 0;
};
constexpr uint32_t kWinterCacheSize = 64;
constexpr uint32_t kWinterCacheMask = kWinterCacheSize - 1u;

uint8_t __fastcall Hook_ClimateWinter(const void* climate, const int32_t* date_ptr) {
    SC_HOT_INC(g_winter_calls);
    if (!climate || !date_ptr) {
        return g_orig_winter(climate, date_ptr);
    }
    const int32_t dt = *date_ptr;
    const uint64_t ses = g_session_epoch.load(std::memory_order_acquire);
    uintptr_t h = reinterpret_cast<uintptr_t>(climate) * 0x9E3779B97F4A7C15ULL;
    uint32_t idx = static_cast<uint32_t>(h >> 58) & kWinterCacheMask;

    thread_local WinterCacheSlot tl_wc[kWinterCacheSize]{};
    WinterCacheSlot& sl = tl_wc[idx];
    if (sl.valid && sl.ses_ep == ses && sl.climate == climate && sl.date == dt) {
        SC_HOT_INC(g_winter_hits);
        return sl.val;
    }

    uint8_t res = g_orig_winter(climate, date_ptr);
    sl.climate = climate;
    sl.ses_ep  = ses;
    sl.date    = dt;
    sl.val     = res;
    sl.valid   = 1;
    return res;
}

void __fastcall Hook_ProvAddTempMod(void* prov, const void* mod, int32_t days, uint8_t a4, uint8_t a5) {
    const int32_t pid = prov ? *reinterpret_cast<const int32_t*>(static_cast<const uint8_t*>(prov) + 0x20) : -1;
    const bool valid_pid = (g_prov_prune_slots && pid >= 0 && static_cast<uint32_t>(pid) < kMaxCachedProvs);
    if (valid_pid) {
        g_prov_prune_slots[pid].local_epoch.fetch_add(1, std::memory_order_acq_rel);
    }
    g_orig_prov_add_temp(prov, mod, days, a4, a5);
    if (valid_pid) {
        g_prov_prune_slots[pid].local_epoch.fetch_add(1, std::memory_order_release);
    }
}

void __fastcall Hook_ProvReadMember(void* prov, void* reader, int32_t a3) {
    g_prov_read_gen.fetch_add(1, std::memory_order_acq_rel);
    g_orig_prov_read_mem(prov, reader, a3);
    g_prov_read_gen.fetch_add(1, std::memory_order_release);
}

void __fastcall Hook_ProvPruneMods(void* prov) {
    SC_HOT_INC(g_prune_calls);
    if (!prov || !g_eu4_base) {
        g_orig_prune_mods(prov);
        return;
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    const uintptr_t beg = *reinterpret_cast<const uintptr_t*>(pb + 0x2F0);
    const uintptr_t end = *reinterpret_cast<const uintptr_t*>(pb + 0x2F8);
    const intptr_t  cnt = static_cast<intptr_t>(end - beg) >> 3;
    if (cnt <= 0) {
        SC_HOT_INC(g_prune_hits);
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs || !beg) {
        g_orig_prune_mods(prov);
        return;
    }

    constexpr int32_t kYear2StartRaw = 43800000 + 2 * 365 * 24;
    const int32_t cur_date = *reinterpret_cast<const int32_t*>(gs + 0x1DD0);
    const int32_t pid = *reinterpret_cast<const int32_t*>(pb + 0x20);
    const bool use_o1 = (g_prune_barriers_ok && g_prov_prune_slots && pid >= 0 &&
                         static_cast<uint32_t>(pid) < kMaxCachedProvs);

    uint32_t lep = 0, rgen = 0;
    uint64_t ses = 0;
    if (use_o1) {
        auto& sl = g_prov_prune_slots[pid];
        lep  = sl.local_epoch.load(std::memory_order_acquire);
        rgen = g_prov_read_gen.load(std::memory_order_acquire);
        ses  = g_session_epoch.load(std::memory_order_acquire);
        ProvPruneSnap snap{};
        if ((lep & 1u) == 0u && (rgen & 1u) == 0u && TryReadProvPruneSlot(sl, snap) &&
            snap.valid && snap.cached_local == lep && snap.cached_global == rgen &&
            snap.cached_ses == ses && snap.beg == beg && snap.end == end) {
            const auto dec = algo::IntervalBoundPruner::evaluate_le(
                cur_date, algo::BoundInterval::Exact(0), snap.min_expiry);
            if (dec == algo::PruneDecision::AcceptExact) {
                SC_HOT_INC(g_prune_hits);
                if (g_cfg.verify_mode) {
                    g_orig_prune_mods(prov);
                    const uintptr_t vb = *reinterpret_cast<const uintptr_t*>(pb + 0x2F0);
                    const uintptr_t ve = *reinterpret_cast<const uintptr_t*>(pb + 0x2F8);
                    if (vb != beg || ve != end) {
                        LogSimVerifyMismatch(g_prov_tp_mismatches, 1u,
                            "ProvPruneMods(O1) pid=%d date=%d min_exp=%d cnt=%lld->%lld",
                            pid, cur_date, snap.min_expiry, static_cast<long long>(cnt),
                            static_cast<long long>((ve - vb) >> 3));
                        InvalidateProvPruneSlot(sl);
                    }
                }
                return;
            }
        }
    }

    const auto* arr = reinterpret_cast<const uint8_t* const*>(beg);
    bool any_expired = false;
    int32_t min_exp = INT32_MAX;
    for (intptr_t i = 0; i < cnt; ++i) {
        const uint8_t* m = arr[i];
        if (!m) {
            any_expired = true;
            break;
        }
        const int32_t exp = *reinterpret_cast<const int32_t*>(m + 0x44);
        if (exp >= kYear2StartRaw) {
            if (exp < min_exp) min_exp = exp;
            if (cur_date > exp) {
                any_expired = true;
                break;
            }
        }
    }

    if (!any_expired) {
        SC_HOT_INC(g_prune_hits);
        if (use_o1 && (lep & 1u) == 0u && (rgen & 1u) == 0u) {
            auto& sl = g_prov_prune_slots[pid];
            if (sl.local_epoch.load(std::memory_order_acquire) == lep &&
                g_prov_read_gen.load(std::memory_order_acquire) == rgen &&
                g_session_epoch.load(std::memory_order_acquire) == ses) {
                WriteProvPruneSlot(sl, beg, end, min_exp, lep, rgen, ses, 1u, false);
            }
        }
        if (g_cfg.verify_mode) {
            g_orig_prune_mods(prov);
            const uintptr_t vb = *reinterpret_cast<const uintptr_t*>(pb + 0x2F0);
            const uintptr_t ve = *reinterpret_cast<const uintptr_t*>(pb + 0x2F8);
            if (vb != beg || ve != end) {
                LogSimVerifyMismatch(g_prov_tp_mismatches, 1u,
                    "ProvPruneMods(scan) pid=%d date=%d cnt=%lld->%lld",
                    pid, cur_date, static_cast<long long>(cnt),
                    static_cast<long long>((ve - vb) >> 3));
            }
        }
        return;
    }

    if (use_o1) {
        auto& sl = g_prov_prune_slots[pid];
        InvalidateProvPruneSlot(sl);
        sl.local_epoch.fetch_add(1u, std::memory_order_acq_rel);
        g_orig_prune_mods(prov);
        sl.local_epoch.fetch_add(1u, std::memory_order_release);

        const uint32_t post_lep  = sl.local_epoch.load(std::memory_order_acquire);
        const uint32_t post_rgen = g_prov_read_gen.load(std::memory_order_acquire);
        const uint64_t post_ses  = g_session_epoch.load(std::memory_order_acquire);
        if ((post_lep & 1u) == 0u && (post_rgen & 1u) == 0u) {
            const uintptr_t nb = *reinterpret_cast<const uintptr_t*>(pb + 0x2F0);
            const uintptr_t ne = *reinterpret_cast<const uintptr_t*>(pb + 0x2F8);
            const intptr_t  nc = static_cast<intptr_t>(ne - nb) >> 3;
            int32_t post_min = INT32_MAX;
            bool post_ok = true;
            if (nc > 0 && nb) {
                const auto* narr = reinterpret_cast<const uint8_t* const*>(nb);
                for (intptr_t i = 0; i < nc; ++i) {
                    if (!narr[i]) { post_ok = false; break; }
                    const int32_t exp = *reinterpret_cast<const int32_t*>(narr[i] + 0x44);
                    if (exp >= kYear2StartRaw && exp < post_min) post_min = exp;
                }
            }
            if (post_ok &&
                sl.local_epoch.load(std::memory_order_acquire) == post_lep &&
                g_prov_read_gen.load(std::memory_order_acquire) == post_rgen &&
                g_session_epoch.load(std::memory_order_acquire) == post_ses) {
                WriteProvPruneSlot(sl, nb, ne, post_min, post_lep, post_rgen, post_ses, 1u, false);
            }
        }
    } else {
        g_orig_prune_mods(prov);
    }
}

alignas(64) std::atomic<bool>     g_trdclr_deferred{false};
alignas(64) std::atomic<uint8_t>  g_trdclr_prev_paused{1u};
alignas(64) std::atomic<bool>     g_trdclr_write_mem_hooked{false};
alignas(64) std::atomic<bool>     g_trdclr_change_tags_hooked{false};
alignas(64) std::atomic<uint64_t> g_wn_trdclr_o1_skips{0};
alignas(64) std::atomic<uint64_t> g_wn_trdclr_flushes{0};

void ClearTradeRouteBitForCountry(void* ctry) noexcept {
    if (!ctry) return;
    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    uint8_t* beg = *reinterpret_cast<uint8_t**>(cb + 0x1510);
    uint8_t* end = *reinterpret_cast<uint8_t**>(cb + 0x1518);
    if (!beg || end <= beg) return;
    const intptr_t cnt = (end - beg) / 0x48;
    uint8_t* p = beg + 0x46;
    for (intptr_t i = 0; i < cnt; ++i, p += 0x48) {
        if (*p & 4u) *p &= 0xFBu;
    }
}

void FlushDeferredTradeRouteClearAllImpl() noexcept {
    if (!g_eu4_base) return;
    if (!g_trdclr_deferred.exchange(false, std::memory_order_acq_rel)) return;
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return;
    const int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu);
    const auto* arr   = *reinterpret_cast<void* const* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (arr && cnt > 0 && cnt <= 8192) {
        for (int32_t cid = 0; cid < cnt; ++cid) {
            if (arr[cid]) ClearTradeRouteBitForCountry(arr[cid]);
        }
        g_wn_trdclr_flushes.fetch_add(1u, std::memory_order_relaxed);
    }
}

void __fastcall Hook_UpdateTradeRouteClear(void* ctry) {
    if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_calls);
    if (!ctry) {
        g_orig_trd_clr(ctry);
        return;
    }
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const bool defer_ok = g_trdclr_write_mem_hooked.load(std::memory_order_acquire) &&
                          g_trdclr_change_tags_hooked.load(std::memory_order_acquire);
    if (defer_ok && gs != 0u && *reinterpret_cast<const uint64_t*>(gs + 0x74C8u) == 0ULL && !g_cfg.verify_mode) {
        g_trdclr_deferred.store(true, std::memory_order_relaxed);
        SC_HOT_INC(g_wn_trdclr_o1_skips);
        if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_hits);
        return;
    }
    if (g_trdclr_deferred.load(std::memory_order_acquire)) {
        FlushDeferredTradeRouteClearAllImpl();
    }
    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    uint8_t* beg = *reinterpret_cast<uint8_t**>(cb + 0x1510);
    uint8_t* end = *reinterpret_cast<uint8_t**>(cb + 0x1518);
    if (!beg || end <= beg) {
        if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_hits);
        return;
    }
    const intptr_t cnt = (end - beg) / 0x48;
    if (cnt <= 0) {
        if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_hits);
        return;
    }
    const bool clear_inline = (gs != 0u && *reinterpret_cast<const uint64_t*>(gs + 0x74C8u) == 0ULL);

    uint8_t* p = beg + 0x46;
    intptr_t i = 0;
    if (clear_inline) {
        for (; i + 8 <= cnt; i += 8, p += 0x48 * 8) {
            const char* pf = reinterpret_cast<const char*>(p + 0x48 * 8);
            _mm_prefetch(pf +   0, _MM_HINT_NTA);
            _mm_prefetch(pf +  64, _MM_HINT_NTA);
            _mm_prefetch(pf + 128, _MM_HINT_NTA);
            _mm_prefetch(pf + 192, _MM_HINT_NTA);
            _mm_prefetch(pf + 256, _MM_HINT_NTA);
            _mm_prefetch(pf + 320, _MM_HINT_NTA);
            _mm_prefetch(pf + 384, _MM_HINT_NTA);
            _mm_prefetch(pf + 448, _MM_HINT_NTA);
            _mm_prefetch(pf + 512, _MM_HINT_NTA);
            const uint8_t b = p[0 * 0x48] | p[1 * 0x48] | p[2 * 0x48] | p[3 * 0x48]
                            | p[4 * 0x48] | p[5 * 0x48] | p[6 * 0x48] | p[7 * 0x48];
            if ((b & 4u) != 0u) {
                if (p[0 * 0x48] & 4u) p[0 * 0x48] &= 0xFBu;
                if (p[1 * 0x48] & 4u) p[1 * 0x48] &= 0xFBu;
                if (p[2 * 0x48] & 4u) p[2 * 0x48] &= 0xFBu;
                if (p[3 * 0x48] & 4u) p[3 * 0x48] &= 0xFBu;
                if (p[4 * 0x48] & 4u) p[4 * 0x48] &= 0xFBu;
                if (p[5 * 0x48] & 4u) p[5 * 0x48] &= 0xFBu;
                if (p[6 * 0x48] & 4u) p[6 * 0x48] &= 0xFBu;
                if (p[7 * 0x48] & 4u) p[7 * 0x48] &= 0xFBu;
            }
        }
        for (; i < cnt; ++i, p += 0x48) {
            if (*p & 4u) *p &= 0xFBu;
        }
        if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_hits);
        return;
    }

    uint8_t acc = 0;
    for (; i + 8 <= cnt; i += 8, p += 0x48 * 8) {
        const char* pf = reinterpret_cast<const char*>(p + 0x48 * 8);
        _mm_prefetch(pf +   0, _MM_HINT_NTA);
        _mm_prefetch(pf +  64, _MM_HINT_NTA);
        _mm_prefetch(pf + 128, _MM_HINT_NTA);
        _mm_prefetch(pf + 192, _MM_HINT_NTA);
        _mm_prefetch(pf + 256, _MM_HINT_NTA);
        _mm_prefetch(pf + 320, _MM_HINT_NTA);
        _mm_prefetch(pf + 384, _MM_HINT_NTA);
        _mm_prefetch(pf + 448, _MM_HINT_NTA);
        _mm_prefetch(pf + 512, _MM_HINT_NTA);
        const uint8_t b = p[0 * 0x48] | p[1 * 0x48] | p[2 * 0x48] | p[3 * 0x48]
                        | p[4 * 0x48] | p[5 * 0x48] | p[6 * 0x48] | p[7 * 0x48];
        acc |= b;
        if ((b & 4u) != 0u) break;
    }
    if ((acc & 4u) == 0u) {
        for (; i < cnt; ++i, p += 0x48) {
            acc |= *p;
        }
        if ((acc & 4u) == 0u) {
            if (g_cfg.log_bench) SC_HOT_INC(g_trdclr_hits);
            return;
        }
    }
    g_orig_trd_clr(ctry);
}

struct BorderProvInfo {
    int32_t        pid;
    int16_t        x;
    int16_t        y;
    uint8_t        overseas;
    const int32_t* adj_tbl;
    int32_t        adj_cap;
};

__forceinline bool IsBorderProvAdjacent(const int32_t* tbl, int32_t cap, int32_t target_pid) {
    if (cap <= 0 || !tbl) return false;
    int32_t idx = (target_pid + target_pid) % cap;
    if (idx < 0) idx += cap;
    int32_t v = tbl[idx];
    if (v == target_pid) return true;
    if (v == 0) return false;
    for (int32_t probe = 1; probe < cap; ++probe) {
        ++idx;
        if (idx >= cap) idx = 0;
        v = tbl[idx];
        if (v == target_pid) return true;
        if (v == 0) return false;
    }
    return false;
}

__forceinline uint16_t D2ToBorderDistExact(int32_t d2) {
    if (d2 <= 0) return 0u;
    __m128d vd = _mm_cvtepi32_pd(_mm_cvtsi32_si128(d2));
    __m128d vs = _mm_sqrt_pd(vd);
    float f = _mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(), vs));
    int32_t fixed = static_cast<int32_t>(f * 1000.0f + 0.5f);
    int32_t d = fixed / 1000;
    return (d >= 0xFA00) ? static_cast<uint16_t>(0xFA00) : static_cast<uint16_t>(d);
}

__forceinline bool AppendBorderProv(
    int32_t pid, const void* cap_prov,
    const uint8_t* prov_base, int64_t prov_cnt,
    const uint8_t* map_prov_data,
    std::vector<BorderProvInfo>& out) {
    if (pid < 0 || static_cast<int64_t>(pid) >= prov_cnt) return false;
    const uint8_t* p = prov_base + static_cast<size_t>(pid) * eu4::OFF_Province_Stride;
    int32_t p_id = *reinterpret_cast<const int32_t*>(p + 0x20);
    uint8_t ovs  = cap_prov ? fn_is_overseas(p, cap_prov, 1u) : 0u;
    const uint8_t* pstatic = *reinterpret_cast<const uint8_t* const*>(p + 0x28);
    const int32_t* adj_beg = pstatic ? *reinterpret_cast<const int32_t* const*>(pstatic + 0x180) : nullptr;
    const int32_t* adj_end = pstatic ? *reinterpret_cast<const int32_t* const*>(pstatic + 0x188) : nullptr;
    int32_t adj_cap = (adj_beg && adj_end > adj_beg) ? static_cast<int32_t>(adj_end - adj_beg) : 0;
    int32_t xy = *reinterpret_cast<const int32_t*>(
        map_prov_data + static_cast<int64_t>(static_cast<int16_t>(p_id)) * 0x230 + 0x7C);
    BorderProvInfo info{};
    info.pid      = p_id;
    info.x        = static_cast<int16_t>(xy & 0xFFFF);
    info.y        = static_cast<int16_t>((xy >> 16) & 0xFFFF);
    info.overseas = ovs;
    info.adj_tbl  = adj_beg;
    info.adj_cap  = adj_cap;
    out.push_back(info);
    return true;
}

void __fastcall Hook_UpdateBorderDist(void* this_ctry, uint8_t flag_dl) {
    SC_HOT_INC(g_bdist_calls);
    if (!this_ctry || !g_eu4_base || !fn_border_presync || !fn_set_border_dist ||
        !fn_is_overseas || !fn_get_subj_type) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }

    const uintptr_t gs   = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cm   = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uintptr_t gmap = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GlobalMap);
    if (!gs || !cm || !gmap) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }
    if (*reinterpret_cast<const uint8_t*>(gs + 0x7485) != 0) {
        SC_HOT_INC(g_bdist_fast);
        return;
    }
    if (*reinterpret_cast<const uint8_t*>(gmap + 0x31) != 0) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }

    auto* my_cb = reinterpret_cast<uint8_t*>(this_ctry);
    const uintptr_t bd1_beg = *reinterpret_cast<const uintptr_t*>(my_cb + 0x2398);
    const uintptr_t bd1_end = *reinterpret_cast<const uintptr_t*>(my_cb + 0x23A0);
    const uintptr_t bd2_beg = *reinterpret_cast<const uintptr_t*>(my_cb + 0x23B0);
    const uintptr_t bd2_end = *reinterpret_cast<const uintptr_t*>(my_cb + 0x23B8);
    if ((bd1_end - bd1_beg) < 2 || (bd2_end - bd2_beg) < 2) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }

    const uint8_t* prov_base = *reinterpret_cast<const uint8_t* const*>(gmap + 0x6F0);
    const uint8_t* prov_end  = *reinterpret_cast<const uint8_t* const*>(gmap + 0x6F8);
    const uint8_t* map_pdata = *reinterpret_cast<const uint8_t* const*>(gmap + 0x6C0);
    const int32_t  map_w     = *reinterpret_cast<const int32_t*>(gmap + 0x28);
    const int32_t  half_w    = map_w / 2;
    if (!prov_base || prov_end <= prov_base || !map_pdata || map_w <= 0) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }
    const int64_t prov_cnt = static_cast<int64_t>((prov_end - prov_base) / eu4::OFF_Province_Stride);

    if (*reinterpret_cast<const uint64_t*>(gs + 0x74C8) == 0 &&
        *reinterpret_cast<const uint8_t*>(gs + 0x2521) == 0) {
        fn_border_presync(this_ctry);
    }
    my_cb[0x2888] = 0;

    const auto* const* carr = *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int32_t carr_cnt_i = carr ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    const size_t carr_cnt    = (carr_cnt_i > 0) ? static_cast<size_t>(carr_cnt_i) : 0u;
    if (!carr || carr_cnt == 0) {
        g_orig_border_dist(this_ctry, flag_dl);
        return;
    }
    const uint64_t my_tag = *reinterpret_cast<const uint64_t*>(my_cb + 0x20);
    const int16_t  my_cid = static_cast<int16_t>(my_tag >> 32);
    const void*    my_cap = *reinterpret_cast<const void* const*>(my_cb + 0x14B0);

    thread_local std::vector<BorderProvInfo> tl_my_provs;
    thread_local std::vector<BorderProvInfo> tl_other_provs;
    tl_my_provs.clear();

    {
        const auto* pbeg = *reinterpret_cast<const int32_t* const*>(my_cb + 0x2338);
        const auto* pend = *reinterpret_cast<const int32_t* const*>(my_cb + 0x2340);
        for (const int32_t* it = pbeg; it < pend; ++it) {
            if (!AppendBorderProv(*it, my_cap, prov_base, prov_cnt, map_pdata, tl_my_provs)) {
                g_orig_border_dist(this_ctry, flag_dl);
                return;
            }
        }
        const uint8_t* col = *reinterpret_cast<const uint8_t* const*>(my_cb + 0x9A78);
        if (col) {
            const auto* cbeg = *reinterpret_cast<const int32_t* const*>(col + 0x30);
            int32_t ccnt     = *reinterpret_cast<const int32_t*>(col + 0x3C);
            for (int32_t k = 0; k < ccnt; ++k) {
                if (!AppendBorderProv(cbeg[k], my_cap, prov_base, prov_cnt, map_pdata, tl_my_provs)) {
                    g_orig_border_dist(this_ctry, flag_dl);
                    return;
                }
            }
        }
        const auto* sbeg = *reinterpret_cast<const uint64_t* const*>(my_cb + 0x1A18);
        const auto* send = *reinterpret_cast<const uint64_t* const*>(my_cb + 0x1A20);
        for (const uint64_t* sit = sbeg; sit < send; ++sit) {
            int16_t scid = static_cast<int16_t>((*sit) >> 32);
            if (scid < 0 || static_cast<size_t>(scid) >= carr_cnt) continue;
            const uint8_t* subj = carr[scid];
            if (!subj || subj[0x18F7] == 0) continue;
            const uint8_t* st = fn_get_subj_type(subj);
            if (!st || st[0x151] == 0) continue;
            const auto* sp = *reinterpret_cast<const int32_t* const*>(subj + 0x1338);
            int32_t scnt   = *reinterpret_cast<const int32_t*>(subj + 0x1344);
            for (int32_t k = 0; k < scnt; ++k) {
                if (!AppendBorderProv(sp[k], my_cap, prov_base, prov_cnt, map_pdata, tl_my_provs)) {
                    g_orig_border_dist(this_ctry, flag_dl);
                    return;
                }
            }
            const uint8_t* scol = *reinterpret_cast<const uint8_t* const*>(subj + 0x9A78);
            if (scol) {
                const auto* scbeg = *reinterpret_cast<const int32_t* const*>(scol + 0x30);
                int32_t sccnt     = *reinterpret_cast<const int32_t*>(scol + 0x3C);
                for (int32_t k = 0; k < sccnt; ++k) {
                    if (!AppendBorderProv(scbeg[k], my_cap, prov_base, prov_cnt, map_pdata, tl_my_provs)) {
                        g_orig_border_dist(this_ctry, flag_dl);
                        return;
                    }
                }
            }
        }
    }

    const auto* gs_cbeg = *reinterpret_cast<uint8_t* const* const*>(gs + 0x1CE8);
    const auto* gs_cend = *reinterpret_cast<uint8_t* const* const*>(gs + 0x1CF0);
    const intptr_t n_ctries = (gs_cbeg && gs_cend > gs_cbeg) ? (gs_cend - gs_cbeg) : 0;

    const BorderProvInfo* my_data = tl_my_provs.data();
    const size_t my_cnt = tl_my_provs.size();

    for (intptr_t ci = 1; ci < n_ctries; ++ci) {
        uint8_t* other = gs_cbeg[ci];
        if (!other) continue;
        const uint64_t o_tag = *reinterpret_cast<const uint64_t*>(other + 0x20);
        const int16_t  o_cid = static_cast<int16_t>(o_tag >> 32);
        if (o_cid == my_cid) continue;

        uint16_t min_non_ovs = 0xFA00u;
        uint16_t min_all     = 0xFA00u;

        const uint8_t* o_obj = (o_cid >= 0 && static_cast<size_t>(o_cid) < carr_cnt) ? carr[o_cid] : nullptr;
        const bool o_exists = o_obj && (*reinterpret_cast<const int32_t*>(o_obj + 0x1344) != 0 || o_obj[0x26] == 7u);
        if (o_exists && my_cnt > 0) {
            tl_other_provs.clear();
            const void* o_cap = *reinterpret_cast<const void* const*>(o_obj + 0x14B0);

            const auto* opbeg = *reinterpret_cast<const int32_t* const*>(o_obj + 0x2338);
            const auto* opend = *reinterpret_cast<const int32_t* const*>(o_obj + 0x2340);
            for (const int32_t* it = opbeg; it < opend; ++it) {
                AppendBorderProv(*it, o_cap, prov_base, prov_cnt, map_pdata, tl_other_provs);
            }
            const uint8_t* ocol = *reinterpret_cast<const uint8_t* const*>(o_obj + 0x9A78);
            if (ocol) {
                const auto* ocbeg = *reinterpret_cast<const int32_t* const*>(ocol + 0x30);
                int32_t occnt     = *reinterpret_cast<const int32_t*>(ocol + 0x3C);
                for (int32_t k = 0; k < occnt; ++k) {
                    AppendBorderProv(ocbeg[k], o_cap, prov_base, prov_cnt, map_pdata, tl_other_provs);
                }
            }
            const auto* osbeg = *reinterpret_cast<const uint64_t* const*>(o_obj + 0x1A18);
            const auto* osend = *reinterpret_cast<const uint64_t* const*>(o_obj + 0x1A20);
            for (const uint64_t* sit = osbeg; sit < osend; ++sit) {
                int16_t scid = static_cast<int16_t>((*sit) >> 32);
                if (scid < 0 || static_cast<size_t>(scid) >= carr_cnt) continue;
                const uint8_t* subj = carr[scid];
                if (!subj || subj[0x18F7] == 0) continue;
                const uint8_t* st = fn_get_subj_type(subj);
                if (!st || st[0x151] == 0) continue;
                const auto* sp = *reinterpret_cast<const int32_t* const*>(subj + 0x1338);
                int32_t scnt   = *reinterpret_cast<const int32_t*>(subj + 0x1344);
                for (int32_t k = 0; k < scnt; ++k) {
                    AppendBorderProv(sp[k], o_cap, prov_base, prov_cnt, map_pdata, tl_other_provs);
                }
                const uint8_t* scol = *reinterpret_cast<const uint8_t* const*>(subj + 0x9A78);
                if (scol) {
                    const auto* scbeg = *reinterpret_cast<const int32_t* const*>(scol + 0x30);
                    int32_t sccnt     = *reinterpret_cast<const int32_t*>(scol + 0x3C);
                    for (int32_t k = 0; k < sccnt; ++k) {
                        AppendBorderProv(scbeg[k], o_cap, prov_base, prov_cnt, map_pdata, tl_other_provs);
                    }
                }
            }

            const BorderProvInfo* o_data = tl_other_provs.data();
            const size_t o_cnt = tl_other_provs.size();
            if (o_cnt > 0) {
                int32_t best_d2_non_ovs = INT32_MAX;
                int32_t best_d2_all     = INT32_MAX;
                bool    adj_non_ovs     = false;
                bool    adj_all         = false;

                for (size_t mi = 0; mi < my_cnt; ++mi) {
                    const BorderProvInfo& mp = my_data[mi];
                    const int32_t m_pid = mp.pid;
                    const int16_t mx    = mp.x;
                    const int16_t my    = mp.y;
                    const uint8_t m_ovs = mp.overseas;

                    for (size_t oi = 0; oi < o_cnt; ++oi) {
                        const BorderProvInfo& op = o_data[oi];
                        const bool pair_ovs = (m_ovs != 0u) || (op.overseas != 0u);
                        if (pair_ovs && adj_all) continue;

                        if (m_pid == op.pid || IsBorderProvAdjacent(op.adj_tbl, op.adj_cap, m_pid)) {
                            adj_all     = true;
                            best_d2_all = 0;
                            if (!pair_ovs) {
                                adj_non_ovs     = true;
                                best_d2_non_ovs = 0;
                                goto pair_done;
                            }
                            continue;
                        }

                        int16_t raw_dx = static_cast<int16_t>(mx - op.x);
                        int16_t raw_dy = static_cast<int16_t>(my - op.y);
                        int16_t abs_dx = (raw_dx < 0) ? static_cast<int16_t>(-raw_dx) : raw_dx;
                        int32_t dx = (static_cast<int32_t>(abs_dx) > half_w)
                                         ? static_cast<int32_t>(static_cast<int16_t>(map_w - abs_dx))
                                         : static_cast<int32_t>(raw_dx);
                        int32_t dy = static_cast<int32_t>(raw_dy);
                        int32_t d2 = dx * dx + dy * dy;

                        if (d2 < best_d2_all) best_d2_all = d2;
                        if (!pair_ovs && d2 < best_d2_non_ovs) best_d2_non_ovs = d2;
                    }
                }
            pair_done:
                if (adj_non_ovs) {
                    min_non_ovs = 0u;
                } else if (best_d2_non_ovs != INT32_MAX) {
                    min_non_ovs = D2ToBorderDistExact(best_d2_non_ovs);
                }
                if (adj_all) {
                    min_all = 0u;
                } else if (best_d2_all != INT32_MAX) {
                    min_all = D2ToBorderDistExact(best_d2_all);
                }
            }
        }

        fn_set_border_dist(this_ctry, o_tag, min_non_ovs, min_all);
        fn_set_border_dist(other, my_tag, min_non_ovs, min_all);
    }

    SC_HOT_INC(g_bdist_fast);

    if (g_cfg.verify_mode) {
        const auto* a1 = *reinterpret_cast<const uint16_t* const*>(my_cb + 0x2398);
        const auto* a2 = *reinterpret_cast<const uint16_t* const*>(my_cb + 0x23B0);
        size_t n1 = (*reinterpret_cast<const uintptr_t*>(my_cb + 0x23A0) - reinterpret_cast<uintptr_t>(a1)) >> 1;
        size_t n2 = (*reinterpret_cast<const uintptr_t*>(my_cb + 0x23B8) - reinterpret_cast<uintptr_t>(a2)) >> 1;
        std::vector<uint16_t> fast1(a1, a1 + n1);
        std::vector<uint16_t> fast2(a2, a2 + n2);
        g_orig_border_dist(this_ctry, flag_dl);
        const auto* o1 = *reinterpret_cast<const uint16_t* const*>(my_cb + 0x2398);
        const auto* o2 = *reinterpret_cast<const uint16_t* const*>(my_cb + 0x23B0);
        for (size_t i = 0; i < n1 && i < n2; ++i) {
            if (fast1[i] != o1[i] || fast2[i] != o2[i]) {
                LogSimVerifyMismatch(g_bdist_mismatches, 1u,
                    "BorderDist my=%d other=%zu fast=(%u,%u) orig=(%u,%u)",
                    my_cid, i, fast1[i], fast2[i], o1[i], o2[i]);
                break;
            }
        }
    }
}

void __fastcall Hook_MonthRebelFac(void* prov, uint8_t bKeepType, uint8_t bResetFaction) {
    SC_HOT_INC(g_rebel_calls);
    if (prov && bResetFaction == 0u && fn_resolve_rebel && fn_prov_get_unrest) {
        const uintptr_t g_rebel_cfg = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_RebelCfg);
        if (g_rebel_cfg && *reinterpret_cast<const uint8_t*>(g_rebel_cfg + 0x40) != 0) {
            SC_HOT_INC(g_rebel_hits);
            return;
        }
        const auto* pb = reinterpret_cast<const uint8_t*>(prov);
        if (pb[0x46F] != 0u) {
            const auto* cur_fac = reinterpret_cast<const uint8_t*>(fn_resolve_rebel(pb + 0x81C));
            if (cur_fac && *reinterpret_cast<const int32_t*>(cur_fac + 0x148) > 20000) {
                int32_t unrest = 0;
                int32_t param  = *reinterpret_cast<const int32_t*>(pb + 0x2DE4);
                fn_prov_get_unrest(prov, &unrest, &param);
                if (unrest >= 0) {
                    SC_HOT_INC(g_rebel_hits);
                    return;
                }
            }
        }
    }
    g_orig_rebel_fac(prov, bKeepType, bResetFaction);
}

struct LoyEquilMemo {
    const void* est = nullptr;
    uint64_t tag = 0;
    uint64_t ses_ep = 0;
    uint64_t est_fp = 0;
    uint64_t updest_seq = 0;
    uint32_t glob_ep = 0;
    uint32_t cmod_ep = 0;
    int32_t val = 0;
};
thread_local LoyEquilMemo tl_loyeq_memo{};
thread_local uint32_t     tl_in_upd_estates = 0;
thread_local uint64_t     tl_upd_estates_seq = 0;

int32_t* __fastcall Hook_GetLoyaltyEquil(void* est, int32_t* out_val, uint64_t country_tag, void* out_tooltip) {
    SC_HOT_INC(g_loyeq_calls);
    if (!est || !out_val || out_tooltip != nullptr || tl_in_upd_estates == 0u) {
        return g_orig_loy_equil(est, out_val, country_tag, out_tooltip);
    }
    const auto* eb = reinterpret_cast<const uint8_t*>(est);
    const int16_t cid = static_cast<int16_t>(country_tag >> 32);
    const uint32_t cmod_ep = (cid >= 0 && cid < 4096) ? g_country_mod_epoch[cid].load(std::memory_order_acquire) : 0u;
    const uint32_t glob_ep = g_global_epoch.load(std::memory_order_acquire);
    const uint64_t ses_ep  = g_session_epoch.load(std::memory_order_acquire);
    const uint64_t est_fp  =
        static_cast<uint64_t>(*reinterpret_cast<const uint32_t*>(eb + 0x18)) ^
        (static_cast<uint64_t>(*reinterpret_cast<const uint32_t*>(eb + 0x20)) << 32) ^
        (*reinterpret_cast<const uint64_t*>(eb + 0x98) * 0x9E3779B97F4A7C15ULL);

    LoyEquilMemo& m = tl_loyeq_memo;
    if (m.updest_seq == tl_upd_estates_seq && m.est == est && m.tag == country_tag &&
        m.est_fp == est_fp && m.glob_ep == glob_ep && m.cmod_ep == cmod_ep && m.ses_ep == ses_ep) {
        if (g_cfg.verify_mode) {
            int32_t orig = 0;
            g_orig_loy_equil(est, &orig, country_tag, nullptr);
            if (orig != m.val) g_loyeq_mismatches.fetch_add(1u, std::memory_order_relaxed);
            *out_val = orig;
            return out_val;
        }
        SC_HOT_INC(g_loyeq_hits);
        *out_val = m.val;
        return out_val;
    }
    int32_t* ret = g_orig_loy_equil(est, out_val, country_tag, nullptr);
    m.updest_seq = tl_upd_estates_seq;
    m.est = est; m.tag = country_tag; m.est_fp = est_fp; m.glob_ep = glob_ep; m.cmod_ep = cmod_ep; m.ses_ep = ses_ep;
    m.val = *out_val;
    return ret;
}

__forceinline uint32_t GetTradePowerYmKey(uintptr_t gs) {
    const int32_t raw_date = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
    thread_local int32_t  tl_tp_date = INT32_MIN;
    thread_local uint32_t tl_tp_ym   = 0u;
    if (raw_date != tl_tp_date) {
        const eu4::DecodedDate d = eu4::DecodeEu4Date(raw_date);
        tl_tp_date = raw_date;
        tl_tp_ym   = (static_cast<uint32_t>(d.year) << 4) | (static_cast<uint32_t>(d.month) & 0xFu);
    }
    return tl_tp_ym;
}

__forceinline void StoreOrVerifyProvTradePowerZero(void* prov, uint8_t* pb, const char* kind_lbl, int32_t pid, int32_t ctrl_cid) {
    SC_HOT_INC(g_prov_tp_hits);
    if (g_cfg.verify_mode) {
        g_orig_prov_upd_tp(prov);
        const int32_t orig_v = *reinterpret_cast<const int32_t*>(pb + 0x890);
        if (orig_v != 0) {
            LogSimVerifyMismatch(g_prov_tp_mismatches, 1u,
                "ProvTradePow(%s) pid=%d ctrl=%d orig=%d", kind_lbl, pid, ctrl_cid, orig_v);
        }
        return;
    }
    if (*reinterpret_cast<const int32_t*>(pb + 0x890) != 0) {
        *reinterpret_cast<int32_t*>(pb + 0x890) = 0;
    }
}

void __fastcall Hook_ProvUpdTradePow(void* prov) {
    if (!prov || !g_prov_tp_slots) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    SC_HOT_INC(g_prov_tp_calls);

    auto* pb = reinterpret_cast<uint8_t*>(prov);

    const uintptr_t tn = *reinterpret_cast<const uintptr_t*>(pb + 0xE8);
    if (tn == 0) {
        StoreOrVerifyProvTradePowerZero(prov, pb, "nullTN", *reinterpret_cast<const int32_t*>(pb + 0x20), -1);
        return;
    }

    const int32_t pid = ResolveProvIdFast(prov);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxCachedProvs) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!gs || !cm) {
        g_orig_prov_upd_tp(prov);
        return;
    }
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    const auto* carr   = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    const uint64_t ctrl_raw = *reinterpret_cast<const uint64_t*>(pb + 0x470);
    const int16_t  ctrl_cid = static_cast<int16_t>(ctrl_raw >> 32);
    if ((ctrl_raw >> 56) == 0ULL || !carr || ctrl_cid < 0 || static_cast<int32_t>(ctrl_cid) >= ccnt || !carr[ctrl_cid]) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    const auto* ctrl_c = reinterpret_cast<const uint8_t*>(carr[ctrl_cid]);
    const auto* tech   = *reinterpret_cast<const uint8_t* const*>(ctrl_c + 0x2440);
    if (!tech) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    const uint8_t tech_flag = tech[0x79];
    if (tech_flag == 0u) {
        StoreOrVerifyProvTradePowerZero(prov, pb, "tech0", pid, static_cast<int32_t>(ctrl_cid));
        return;
    }

    if (*reinterpret_cast<const int32_t*>(pb + 0x988) != 2 ||
        *reinterpret_cast<const int32_t*>(ctrl_c + 0x28C8) != 2) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    ProvTradePowerSlot& s = g_prov_tp_slots[pid];
    const uint32_t lep    = s.local_epoch.load(std::memory_order_acquire);
    if ((lep & 1u) != 0u) {
        g_orig_prov_upd_tp(prov);
        return;
    }

    const uint64_t own_raw   = *reinterpret_cast<const uint64_t*>(pb + 0x468);
    const uint16_t own_cid_u = static_cast<uint16_t>(own_raw >> 32);
    const uint8_t  flags_958 = pb[0x958];

    uint8_t tc_dom = 0u;
    if ((flags_958 & 4u) != 0u) {
        const auto* tcr = *reinterpret_cast<const uint8_t* const*>(pb + 0x8A8);
        if (tcr) {
            const auto* beg = *reinterpret_cast<const uint8_t* const* const*>(tcr + 0x28);
            const auto* end = *reinterpret_cast<const uint8_t* const* const*>(tcr + 0x30);
            if (beg && end > beg) {
                for (const uint8_t* const* it = beg; it < end; ++it) {
                    const uint8_t* tc = *it;
                    if (tc && static_cast<uint16_t>((*reinterpret_cast<const uint64_t*>(tc + 0x1C0)) >> 32) == own_cid_u) {
                        tc_dom = tc[0x40];
                        break;
                    }
                }
            }
        }
    }

    uint32_t cap_tag = 0u;
    if (!ComputeProvCapTag(own_raw, pid, cap_tag)) {
        g_orig_prov_upd_tp(prov);
        return;
    }
    const uint32_t raw_devast  = *reinterpret_cast<const uint32_t*>(pb + 0x2E8);
    const uint32_t raw_manp    = *reinterpret_cast<const uint32_t*>(pb + 0x3E0);
    const uint32_t raw_tax     = *reinterpret_cast<const uint32_t*>(pb + 0x3E4);
    const uint32_t raw_prod    = *reinterpret_cast<const uint32_t*>(pb + 0x3E8);
    const uint32_t raw_aut     = *reinterpret_cast<const uint32_t*>(pb + 0x428);
    const uint32_t raw_aut_min = *reinterpret_cast<const uint32_t*>(pb + 0x2DF0);
    const uint32_t raw_aut_max = *reinterpret_cast<const uint32_t*>(pb + 0x2DF4);
    const uint32_t ym_key      = GetTradePowerYmKey(gs);

    const uint64_t ses_ep = g_session_epoch.load(std::memory_order_acquire);
    const uint32_t glb_ep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t tp_ep  = g_trade_power_epoch.load(std::memory_order_acquire);
    const uint64_t ses_tp = (ses_ep << 32) | static_cast<uint64_t>(tp_ep ^ (glb_ep * 0x85EBCA77u));
    const uint32_t cme    = GetCountryModEpoch(ctrl_cid);
    const int16_t  own_cid = static_cast<int16_t>(own_raw >> 32);
    const uint32_t ome    = ((own_raw >> 56) != 0ULL && own_cid != ctrl_cid) ? GetCountryModEpoch(own_cid) : 0u;

    const uint64_t exact_ids =
        static_cast<uint64_t>(static_cast<uint16_t>(ctrl_cid)) |
        (static_cast<uint64_t>(own_cid_u) << 16) |
        (static_cast<uint64_t>(flags_958) << 32) |
        (static_cast<uint64_t>(tc_dom) << 40) |
        (static_cast<uint64_t>(tech_flag) << 48) |
        (static_cast<uint64_t>(pb[0x46F] != 0u ? 1u : 0u) << 56);
    const uint64_t dev_aut_fp =
        (static_cast<uint64_t>(raw_aut) << 32) ^
        static_cast<uint64_t>(raw_devast) ^
        (static_cast<uint64_t>(raw_tax)     * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64_t>(raw_prod)    * 0xBF58476D1CE4E5B9ULL) ^
        (static_cast<uint64_t>(raw_manp)    * 0x94D049BB133111EBULL) ^
        (static_cast<uint64_t>(raw_aut_min) * 0xD6E8FEB86659FD93ULL) ^
        (static_cast<uint64_t>(raw_aut_max) * 0xA5A3564E27F8862DULL) ^
        (static_cast<uint64_t>(cap_tag)     * 0x517CC1B727220A95ULL) ^
        (static_cast<uint64_t>(ome)         * 0x2545F4914F6CDD1DULL);

    const uint32_t sq1 = s.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u) {
        const uint64_t  c_ses_tp = s.ses_tp_ep;
        const uintptr_t c_tn     = s.tn_ptr;
        const uint64_t  c_ids    = s.exact_ids;
        const uint64_t  c_da     = s.dev_aut_fp;
        const uint32_t  c_lep    = s.lep;
        const uint32_t  c_cme    = s.ctrl_mod_ep;
        const int32_t   c_val    = s.val;
        const uint32_t  c_ym     = s.ym_key;
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t sq2 = s.seq.load(std::memory_order_relaxed);
        if (sq1 == sq2 && c_ses_tp == ses_tp && c_tn == tn && c_ids == exact_ids &&
            c_da == dev_aut_fp && c_lep == lep && c_cme == cme && c_ym == ym_key) {
            SC_HOT_INC(g_prov_tp_hits);
            if (g_cfg.verify_mode) {
                g_orig_prov_upd_tp(prov);
                const int32_t orig_v = *reinterpret_cast<const int32_t*>(pb + 0x890);
                if (orig_v != c_val) {
                    LogSimVerifyMismatch(g_prov_tp_mismatches, 1u,
                        "ProvTradePow pid=%d ctrl=%d own=%u f958=0x%02X tc=%u cached=%d orig=%d",
                        pid, static_cast<int>(ctrl_cid), static_cast<unsigned>(own_cid_u),
                        static_cast<unsigned>(flags_958), static_cast<unsigned>(tc_dom), c_val, orig_v);
                }
                return;
            }
            if (*reinterpret_cast<const int32_t*>(pb + 0x890) != c_val) {
                *reinterpret_cast<int32_t*>(pb + 0x890) = c_val;
            }
            return;
        }
    }

    g_orig_prov_upd_tp(prov);
    const int32_t computed = *reinterpret_cast<const int32_t*>(pb + 0x890);

    if (*reinterpret_cast<const int32_t*>(pb + 0x988) == 2 &&
        *reinterpret_cast<const int32_t*>(ctrl_c + 0x28C8) == 2 &&
        s.local_epoch.load(std::memory_order_acquire) == lep &&
        GetCountryModEpoch(ctrl_cid) == cme &&
        g_global_epoch.load(std::memory_order_acquire) == glb_ep &&
        g_trade_power_epoch.load(std::memory_order_acquire) == tp_ep &&
        g_session_epoch.load(std::memory_order_acquire) == ses_ep) {
        uint32_t expected_sq = s.seq.load(std::memory_order_relaxed);
        if ((expected_sq & 1u) == 0u &&
            s.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
            s.ses_tp_ep   = ses_tp;
            s.tn_ptr      = tn;
            s.exact_ids   = exact_ids;
            s.dev_aut_fp  = dev_aut_fp;
            s.lep         = lep;
            s.ctrl_mod_ep = cme;
            s.val         = computed;
            s.ym_key      = ym_key;
            s.seq.store(expected_sq + 2u, std::memory_order_release);
        }
    }
}

__forceinline void AdvanceMilAccessEpoch(uint32_t delta) {
    const uint32_t next = g_mil_epoch.fetch_add(delta, std::memory_order_acq_rel) + delta;
    if (((next >> 1) & 0x0FFFFFFFu) == 0u && g_mil_table) {
        for (uint32_t i = 0; i < kMilTableSize; ++i) {
            g_mil_table[i].store(0ULL, std::memory_order_relaxed);
        }
    }
}

template <typename FnPtr>
bool InstallHookSpec(const eu4::HookSpec& sp, FnPtr detour, FnPtr* out_orig) {
    return eu4::InstallNear5Typed(g_eu4_base, sp, detour, out_orig);
}

std::atomic<uint64_t> g_ai_prov_desire_epoch{1};

constexpr size_t kMaxCtryModRmCbs = 8u;
void (*g_ctry_mod_rm_cbs[kMaxCtryModRmCbs])(const void*) = {};
std::atomic<size_t> g_ctry_mod_rm_cnt{0};

__forceinline void NotifyCtryModRemovedCallbacks(const void* ctry) noexcept {
    if (!ctry) return;
    size_t n = g_ctry_mod_rm_cnt.load(std::memory_order_acquire);
    if (n > kMaxCtryModRmCbs) n = kMaxCtryModRmCbs;
    for (size_t i = 0; i < n; ++i) {
        if (g_ctry_mod_rm_cbs[i]) g_ctry_mod_rm_cbs[i](ctry);
    }
}

#include "sim_cache_cmod_rng_trade.inl"
#include "sim_cache_tol_gov_geo.inl"
#include "sim_cache_warscore_adj_ai.inl"
#include "sim_cache_aifm_war.inl"
#include "sim_cache_country_economy.inl"
#include "sim_cache_diplo_buildings.inl"
#include "sim_cache_tradition_diplo.inl"
#include "sim_cache_combat_core_ae.inl"

}

void PushSuppressProvCalcMod() { ++tl_suppress_prov_cm; }
void PopSuppressProvCalcMod()  { --tl_suppress_prov_cm; }

uint64_t PackRelStrengthKey(int16_t cid_a, int16_t cid_b, uint8_t valid_b, uint16_t flags9) {
    return (static_cast<uint64_t>(static_cast<uint16_t>(cid_a)) << 48) |
           (static_cast<uint64_t>(static_cast<uint16_t>(cid_b)) << 32) |
           (static_cast<uint64_t>(valid_b) << 24) |
           static_cast<uint64_t>(flags9 & 0x1FFu);
}

uint64_t PackMilAccessKey(int16_t taker_idx, int16_t giver_idx, uint8_t chk_cond, uint8_t chk_alt, uint8_t giver_valid) {
    return static_cast<uint64_t>(static_cast<uint16_t>(taker_idx)) |
           (static_cast<uint64_t>(static_cast<uint16_t>(giver_idx)) << 16) |
           (static_cast<uint64_t>(chk_cond != 0 ? 1u : 0u) << 32) |
           (static_cast<uint64_t>(chk_alt != 0 ? 1u : 0u) << 33) |
           (static_cast<uint64_t>(giver_valid != 0 ? 1u : 0u) << 34);
}

uint64_t PackAdjDepthKey(uint16_t prov_id, uint8_t rem_depth, uint16_t country_idx, uint8_t inc_cores) {
    return PackAdjDepthKeyImpl(prov_id, rem_depth, country_idx, inc_cores);
}

uint64_t GetAiFmEpoch() {
    return g_ai_fm_epoch.load(std::memory_order_acquire);
}

uint64_t GetAiFmLocalSeq() noexcept {
    return (tl_in_ai_fm > 0) ? tl_aifm_seq : 0ULL;
}

uint64_t GetSessionEpoch() {
    return g_session_epoch.load(std::memory_order_acquire);
}

uint32_t GetGlobalEpoch() {
    return g_global_epoch.load(std::memory_order_acquire);
}

uint32_t GetCountryModGlobalBump() {
    return g_country_mod_global_bump.load(std::memory_order_acquire);
}

uint32_t GetCountryModEpochForCid(int16_t cid) {
    return GetCountryModEpoch(cid);
}

void BeginUpdEstatesScope() {
    if (tl_in_upd_estates++ == 0u) {
        ++tl_upd_estates_seq;
    }
}

void EndUpdEstatesScope() {
    if (tl_in_upd_estates > 0u) {
        --tl_in_upd_estates;
    }
}

void BumpDiploMemoEpoch() {
    g_ai_fm_epoch.fetch_add(1u, std::memory_order_acq_rel);
    NotifyDiploBuildingsDayOrSessionChange();
}

void RegisterSessionResetCallback(void (*cb)()) {
    if (!cb) return;
    size_t idx = g_session_reset_cnt.fetch_add(1u, std::memory_order_acq_rel);
    if (idx < kMaxSessionResetCbs) {
        g_session_reset_cbs[idx] = cb;
    }
}

void RegisterCtryModRemovedCallback(void (*cb)(const void*)) {
    if (!cb) return;
    size_t idx = g_ctry_mod_rm_cnt.fetch_add(1u, std::memory_order_acq_rel);
    if (idx < kMaxCtryModRmCbs) {
        g_ctry_mod_rm_cbs[idx] = cb;
    }
}

void NotifySessionReset() {
    g_session_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_prov_owner_strict_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_trade_power_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_ai_fm_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_trdclr_deferred.store(false, std::memory_order_release);
    g_trdclr_prev_paused.store(1u, std::memory_order_release);
    NotifyDiploBuildingsDayOrSessionChange();
    size_t n = g_session_reset_cnt.load(std::memory_order_acquire);
    if (n > kMaxSessionResetCbs) n = kMaxSessionResetCbs;
    for (size_t i = 0; i < n; ++i) {
        if (g_session_reset_cbs[i]) g_session_reset_cbs[i]();
    }
}

void PollWorldInstanceChange(uintptr_t cur_world_ptr) {
    if (cur_world_ptr == 0) return;
    uintptr_t prev = g_observed_world_ptr.load(std::memory_order_acquire);
    if (prev == cur_world_ptr) return;
    if (g_observed_world_ptr.compare_exchange_strong(prev, cur_world_ptr, std::memory_order_acq_rel)) {
        if (prev != 0) {
            InvalidateSimCachesGlobal();
            NotifySessionReset();
            if (g_cfg.log_path[0]) {
                char buf[200];
                _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [SessionReset] In-process world replaced (0x%llX -> 0x%llX); flushed all session caches.",
                    static_cast<unsigned long long>(prev),
                    static_cast<unsigned long long>(cur_world_ptr));
                eng::log::AppendLinePath(g_cfg.log_path, buf);
            }
        }
    }
}

void BeginMilAccessMutation() {
    if (g_mil_mut_depth.fetch_add(1, std::memory_order_acq_rel) == 0) {
        g_mil_epoch.fetch_add(1u, std::memory_order_acq_rel);
    }
}

void EndMilAccessMutation() {
    g_ai_fm_epoch.fetch_add(1u, std::memory_order_relaxed);
    g_prov_owner_local_epoch.fetch_add(1u, std::memory_order_release);
    if (g_mil_mut_depth.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        AdvanceMilAccessEpoch(1u);
    }
}

void RegisterProvOwnerCounter(const std::atomic<uint64_t>* counter_ptr) {
    g_ext_prov_owner_dirty.store(counter_ptr, std::memory_order_release);
}

void RegisterProvCoreClaimCounter(const std::atomic<uint64_t>* cc_counter_ptr) {
    g_ext_prov_cc_dirty.store(cc_counter_ptr, std::memory_order_release);
    const std::atomic<uint64_t>* ow_ext = g_ext_prov_owner_dirty.load(std::memory_order_acquire);
    if (g_w3_adj_cache) {
        g_w3_adj_cache->Reset(ComputeW3AdjOwnerOnlyEpoch(ow_ext));
    }
    if (g_w3_adj_cores_cache) {
        g_w3_adj_cores_cache->Reset(ComputeW3AdjWithCoresEpoch(ow_ext, cc_counter_ptr));
    }
}

void NotifyProvOwnerMutated() {
    g_prov_owner_strict_epoch.fetch_add(1u, std::memory_order_acq_rel);
}

void NotifyAiProvDesireMutated() {
    g_ai_prov_desire_epoch.fetch_add(1u, std::memory_order_release);
}

void InvalidateSimCachesGlobal() {
    eng::fpu::EnsureDeterministicMxcsr();
    g_global_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_trade_power_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_country_mod_global_bump.fetch_add(1u, std::memory_order_release);
    g_ai_fm_epoch.fetch_add(1u, std::memory_order_acq_rel);
    g_prov_owner_local_epoch.fetch_add(1u, std::memory_order_release);
    NotifyDiploBuildingsDayOrSessionChange();
    AdvanceMilAccessEpoch(2u);
}

void InvalidateCountryModCache(const void* country) {
    if (!country) return;
    int16_t cid = *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(country) + 0x24);
    g_country_mod_epoch[static_cast<uint16_t>(cid) & 0xFFFu].fetch_add(1u, std::memory_order_release);
    g_country_mod_global_bump.fetch_add(1u, std::memory_order_release);
}

bool InitSimCache(uintptr_t eu4_base, const SimCacheConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    if (!cfg.enabled || !eu4_base) return false;
    LARGE_INTEGER fq{};
    QueryPerformanceFrequency(&fq);
    g_sc_qpc_to_ms = (fq.QuadPart > 0) ? (1000.0 / static_cast<double>(fq.QuadPart)) : 0.0;

    for (uint32_t i = 0; i < 4096; ++i) {
        g_country_mod_epoch[i].store(1u, std::memory_order_relaxed);
    }

    if (cfg.rel_strength_cache) {
        fn_is_overseas     = reinterpret_cast<FnIsOverseas>(eu4_base + eu4::RVA_Fn_IsOverseas);
        fn_get_subj_type   = reinterpret_cast<FnGetSubjectType>(eu4_base + eu4::RVA_Fn_GetSubjectType);
        fn_calc_str_maxfl  = reinterpret_cast<FnCalcStrMaxFL>(eu4_base + eu4::RVA_Fn_CalcStrMaxFL);
        fn_calc_str_cur    = reinterpret_cast<FnCalcStrCur>(eu4_base + eu4::RVA_Fn_CalcStrCur);
        g_rel_shared_slots = new RelCacheRing();
        g_rel_installed = InstallHookSpec(eu4::kHookGetRelativeStrength, &Hook_GetRelativeStrength, &g_orig_rel_str);
    }

    bool need_prov_cm = cfg.prov_dev_dbsp_cache || cfg.fort_level_cache || cfg.prov_prune_cache || cfg.trade_power_cache;
    bool prov_cm_ok = false;
    if (need_prov_cm) {
        fn_dbg_logger_inst = reinterpret_cast<FnGetPtr0>(eu4_base + eu4::RVA_Fn_DbgLoggerInst);
        fn_get_static_mods = reinterpret_cast<FnGetPtr0>(eu4_base + eu4::RVA_Fn_GetStaticMods);
        fn_vec_094300      = reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::RVA_Fn_VecDtor094300);
        fn_op_new          = reinterpret_cast<FnOpNew>(eu4_base + eu4::RVA_Fn_OpNew);
        fn_copy_static_mod = reinterpret_cast<FnVoidPtr2>(eu4_base + eu4::RVA_Fn_CopyStaticMod);
        fn_cmod_add_scaled = reinterpret_cast<FnVoidPtr3>(eu4_base + eu4::RVA_Fn_CModAddScaled);
        fn_cmod_add_ref    = reinterpret_cast<FnVoidPtr2>(eu4_base + eu4::RVA_Fn_CModAddRef);
        fn_cmod_add_owned  = reinterpret_cast<FnVoidPtr2>(eu4_base + eu4::RVA_Fn_CModAddOwned);
        fn_cmod_scale      = reinterpret_cast<FnVoidPtr2>(eu4_base + eu4::RVA_Fn_CModScale);
        fn_smallarr_insert = reinterpret_cast<FnVoidPtr3>(eu4_base + eu4::RVA_Fn_SmallArrInsert);
        fn_vec_str_clear   = reinterpret_cast<FnVoidPtr1>(eu4_base + eu4::RVA_Fn_VecStrClear);
        fn_vec_str_assign  = reinterpret_cast<FnVecStrAssign>(eu4_base + eu4::RVA_Fn_VecStrAssign);
        fn_vec_u32_reserve = reinterpret_cast<FnVecU32Reserve>(eu4_base + eu4::RVA_Fn_VecU32Reserve);
        fn_msvc_str_assign = reinterpret_cast<FnMsvcStrAssign>(eu4_base + eu4::RVA_Fn_MsvcStrAssign);
        fn_s32_get_tol_core    = eu4::RVA_CtryGetTolCore ? reinterpret_cast<FnCtryGetTolCore>(eu4_base + eu4::RVA_CtryGetTolCore) : nullptr;
        fn_s32_get_cached_mods = eu4::kHookCtryGetCachedMods.rva ? reinterpret_cast<FnCtryGetCachedMods>(eu4_base + eu4::kHookCtryGetCachedMods.rva) : nullptr;
        fn_s15_get_manp_raw    = eu4::kHookProvGetManp.rva ? reinterpret_cast<FnProvGetDev>(eu4_base + eu4::kHookProvGetManp.rva) : nullptr;
        fn_s15_get_dev_raw     = eu4::kProbeProvGetDev.rva ? reinterpret_cast<FnProvGetTotDev>(eu4_base + eu4::kProbeProvGetDev.rva) : nullptr;
        fn_s15_get_dev_scale   = nullptr;
        fn_s15_has_no_sailors  = nullptr;
        fn_s34_get_sep_years   = nullptr;
        if (eu4::RVA_Tbl_ProvCalc36 != 0) {
            auto extract_call_after = [](const uint8_t* fn_ptr, size_t scan_len, const uint8_t* pat, size_t pat_len) -> uintptr_t {
                if (!fn_ptr || scan_len < pat_len + 5u) return 0;
                uintptr_t found = 0;
                for (size_t i = 0; i + pat_len + 5u <= scan_len; ++i) {
                    if (std::memcmp(fn_ptr + i, pat, pat_len) == 0 && fn_ptr[i + pat_len] == 0xE8u) {
                        if (found != 0) return 0;
                        int32_t rel = 0;
                        std::memcpy(&rel, fn_ptr + i + pat_len + 1u, 4);
                        found = reinterpret_cast<uintptr_t>(fn_ptr + i + pat_len + 5u) + static_cast<intptr_t>(rel);
                    }
                }
                return found;
            };
            const auto* tbl = reinterpret_cast<const uint8_t* const*>(eu4_base + eu4::RVA_Tbl_ProvCalc36);
            static constexpr uint8_t kPatDevScale[12]   = {0x4C, 0x8D, 0x45, 0x30, 0x48, 0x8D, 0x55, 0x38, 0x48, 0x8B, 0x4E, 0x20};
            static constexpr uint8_t kPatNoSailors[11]  = {0x48, 0x8B, 0x88, 0x18, 0x01, 0x00, 0x00, 0x4A, 0x8B, 0x0C, 0xC1};
            static constexpr uint8_t kPatSepYears[9]    = {0x41, 0xB0, 0x01, 0x48, 0x8B, 0xD0, 0x48, 0x8B, 0xCB};
            fn_s15_get_dev_scale  = reinterpret_cast<FnProvDevScale>(extract_call_after(tbl[15], 0x396u, kPatDevScale, sizeof(kPatDevScale)));
            fn_s15_has_no_sailors = reinterpret_cast<FnBoolPtr1>(extract_call_after(tbl[15], 0x396u, kPatNoSailors, sizeof(kPatNoSailors)));
            fn_s34_get_sep_years  = reinterpret_cast<FnProvSepYears>(extract_call_after(tbl[34], 0x216u, kPatSepYears, sizeof(kPatSepYears)));
        }
        prov_cm_ok = InstallHookSpec(eu4::kHookProvCalcModInvalid, &Hook_ProvCalcMod, &g_orig_prov_cm);
        InstallHookSpec(eu4::kHookCopyStaticModAssign, &Hook_CopyStaticModAssign, &g_orig_copy_static_mod_assign);
        InstallHookSpec(eu4::kProbeAiForeignMin, &Hook_AiForeignMinTimed, &g_orig_aifm);
    }

    if (cfg.prov_dev_dbsp_cache && prov_cm_ok) {
        if (eu4::kHookProvGetTax.rva && eu4::kHookProvGetProd.rva && eu4::kHookProvGetManp.rva &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvGetTax.rva, eu4::kHookProvGetTax.prologue, eu4::kHookProvGetTax.len) &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvGetProd.rva, eu4::kHookProvGetProd.prologue, eu4::kHookProvGetProd.len) &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvGetManp.rva, eu4::kHookProvGetManp.prologue, eu4::kHookProvGetManp.len)) {
            g_prov_dev_slots = new ProvDevSlot[kMaxCachedProvs]();
            perf_hook::PatchTransaction txn(false);
            bool ok = InstallHookSpec(eu4::kHookProvGetTax,  &Hook_ProvGetDev<0>, &g_orig_get_tax) &&
                      InstallHookSpec(eu4::kHookProvGetProd, &Hook_ProvGetDev<1>, &g_orig_get_prod) &&
                      InstallHookSpec(eu4::kHookProvGetManp, &Hook_ProvGetDev<2>, &g_orig_get_manp);
            if (ok) txn.Commit();
            g_dev_installed = ok;
            if (ok && eu4::kProbeProvGetDev.rva &&
                perf_hook::CheckPrologue(eu4_base + eu4::kProbeProvGetDev.rva,
                                         eu4::kProbeProvGetDev.prologue, eu4::kProbeProvGetDev.len)) {
                g_prov_totdev_slots = new ProvTotDevSlot[kMaxCachedProvs]();
                g_totdev_installed = InstallHookSpec(eu4::kProbeProvGetDev, &Hook_ProvGetTotalDev, &g_orig_prov_totdev);
            }
        }
        if (eu4::kProbeProvGetUnrest.rva &&
            perf_hook::CheckPrologue(eu4_base + eu4::kProbeProvGetUnrest.rva,
                                     eu4::kProbeProvGetUnrest.prologue, eu4::kProbeProvGetUnrest.len)) {
            g_owner_unrest_slots = new OwnerUnrestSlot[kOwnerUnrestSlots]();
            g_unrest_installed = InstallHookSpec(eu4::kProbeProvGetUnrest, &Hook_ProvGetUnrest, &g_orig_prov_unrest);
        }
    }

    if (cfg.fort_level_cache && prov_cm_ok &&
        eu4::kHookProvSetFortMaint.rva && eu4::kProbeGetFortLevel.rva) {
        g_prov_fort_slots = new ProvFortSlot[kMaxCachedProvs]();
        perf_hook::PatchTransaction txn(false);
        const bool h1 = InstallHookSpec(eu4::kHookProvSetFortMaint, &Hook_ProvSetFortMaint, &g_orig_set_fort_maint);
        const bool h2 = h1 && InstallHookSpec(eu4::kProbeGetFortLevel, &Hook_GetMaxGarrison, &g_orig_max_garr);
        if (h1 && h2) txn.Commit();
        g_fort_installed = (h1 && h2);
    }

    InstallHookSpec(eu4::kHookGSInitSavegame, &Hook_InitSavegame, &g_orig_init_save);

    bool mut_ok = false;
    if (!cfg.harmony_coexist && (cfg.mil_access_cache || cfg.trade_power_cache)) {
        {
            perf_hook::PatchTransaction txn(false);
            mut_ok = InstallHookSpec(eu4::kHookDiploSetRelEntry,   &Hook_MilMutatorWrap<&g_orig_diplo_set>,    &g_orig_diplo_set) &&
                     InstallHookSpec(eu4::kHookDiploClear,         &Hook_MilMutatorWrap<&g_orig_diplo_clear>,  &g_orig_diplo_clear) &&
                     InstallHookSpec(eu4::kHookCtryRebuildAtWar,   &Hook_MilMutatorWrap<&g_orig_rebuild_war>,  &g_orig_rebuild_war) &&
                     InstallHookSpec(eu4::kHookCtryUpdateWarLists, &Hook_MilMutatorWrap<&g_orig_update_war>,   &g_orig_update_war) &&
                     InstallHookSpec(eu4::kHookCtrySetOverlord,    &Hook_MilMutatorWrap<&g_orig_set_overlord>, &g_orig_set_overlord) &&
                     InstallHookSpec(eu4::kHookCtryInit,           &Hook_MilMutatorWrap<&g_orig_ctry_init>,    &g_orig_ctry_init) &&
                     InstallHookSpec(eu4::kHookCtryMonthlySerial,  &Hook_CtryMonthlySerialTimed,               &g_orig_monthly_serial);
            if (mut_ok) txn.Commit();
        }
        if (cfg.mil_access_cache && mut_ok) {
            g_mil_table = new std::atomic<uint64_t>[kMilTableSize]();
            g_mil_installed = InstallHookSpec(eu4::kProbeHasMilAccess, &Hook_HasMilAccess, &g_orig_mil_access);
        }
        if (!mut_ok) {
            InstallHookSpec(eu4::kHookCtrySetOverlord, &Hook_MilMutatorWrap<&g_orig_set_overlord>, &g_orig_set_overlord);
        }
    } else {
        InstallHookSpec(eu4::kHookCtrySetOverlord, &Hook_MilMutatorWrap<&g_orig_set_overlord>, &g_orig_set_overlord);
    }

    if (cfg.trade_power_cache && prov_cm_ok && mut_ok) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookProvUpdTradePow.rva,
                                     eu4::kHookProvUpdTradePow.prologue, eu4::kHookProvUpdTradePow.len)) {
            g_prov_tp_slots = new ProvTradePowerSlot[kMaxCachedProvs]();
            g_prov_tp_installed = InstallHookSpec(eu4::kHookProvUpdTradePow, &Hook_ProvUpdTradePow, &g_orig_prov_upd_tp);
        }
    }

    if (cfg.winter_cache) {
        g_winter_installed = InstallHookSpec(eu4::kHookClimateWinter, &Hook_ClimateWinter, &g_orig_winter);
    }
    if (cfg.prov_prune_cache && prov_cm_ok) {
        g_prov_prune_slots = new ProvPruneSlot[kMaxCachedProvs]();
        g_prune_installed = InstallHookSpec(eu4::kHookProvPruneMods, &Hook_ProvPruneMods, &g_orig_prune_mods);
        if (g_prune_installed && eu4::kHookProvAddTempMod.rva && eu4::kHookProvReadMember.rva) {
            perf_hook::PatchTransaction txn(false);
            const bool add_ok  = InstallHookSpec(eu4::kHookProvAddTempMod, &Hook_ProvAddTempMod, &g_orig_prov_add_temp);
            const bool read_ok = add_ok && InstallHookSpec(eu4::kHookProvReadMember, &Hook_ProvReadMember, &g_orig_prov_read_mem);
            if (add_ok && read_ok) txn.Commit();
            g_prune_barriers_ok = (add_ok && read_ok);
        }
    }
    if (!cfg.harmony_coexist && cfg.trade_route_clear) {
        g_trdclr_installed = InstallHookSpec(eu4::kProbeCtryTrdRouteClr, &Hook_UpdateTradeRouteClear, &g_orig_trd_clr);
    }
    if (!cfg.harmony_coexist && cfg.border_dist_fast) {
        fn_border_presync  = reinterpret_cast<FnBorderPreSync>(eu4_base + eu4::RVA_Fn_BorderPreSync);
        fn_set_border_dist = reinterpret_cast<FnSetBorderDist>(eu4_base + eu4::RVA_Fn_SetBorderDist);
        fn_is_overseas     = reinterpret_cast<FnIsOverseas>(eu4_base + eu4::RVA_Fn_IsOverseas);
        fn_get_subj_type   = reinterpret_cast<FnGetSubjectType>(eu4_base + eu4::RVA_Fn_GetSubjectType);
        g_bdist_installed  = InstallHookSpec(eu4::kProbeUpdateBorderDist, &Hook_UpdateBorderDist, &g_orig_border_dist);
    }
    if (cfg.rebel_fac_hoist) {
        fn_resolve_rebel   = reinterpret_cast<FnResolveRebel>(eu4_base + eu4::RVA_Fn_ResolveRebel);
        fn_prov_get_unrest = reinterpret_cast<FnProvGetUnrest>(eu4_base + eu4::RVA_Fn_ProvGetUnrest);
        g_rebel_installed  = InstallHookSpec(eu4::kProbeMonthRebelFac, &Hook_MonthRebelFac, &g_orig_rebel_fac);
    }
    if (cfg.rel_strength_cache) {
        g_loyeq_installed = InstallHookSpec(eu4::kHookGetLoyaltyEquil, &Hook_GetLoyaltyEquil, &g_orig_loy_equil);
    }

    if (cfg.v4_daily_monthly) {
        {
            static constexpr uint8_t kMonPostStartBytes[7] = {0x49, 0x8B, 0x9F, 0xE8, 0x1C, 0x00, 0x00};
            static constexpr uint8_t kMonPostExitBytes[7]  = {0x49, 0x63, 0x9F, 0x14, 0x1D, 0x00, 0x00};
            const uintptr_t start_va = eu4_base + eu4::RVA_MonSub_PostLoopN2;
            uintptr_t exit_va = 0;
            if (perf_hook::CheckPrologue(eu4_base + eu4::RVA_MonSub_PostLoopEnd, kMonPostExitBytes, 7)) {
                exit_va = eu4_base + eu4::RVA_MonSub_PostLoopEnd;
            } else if (perf_hook::CheckPrologue(start_va + 0x8Fu, kMonPostExitBytes, 7)) {
                exit_va = start_va + 0x8Fu;
            }
            if (exit_va != 0 && perf_hook::CheckPrologue(start_va, kMonPostStartBytes, 7)) {
                uint8_t relay_code[48]{};
                relay_code[0x00] = 0x48; relay_code[0x01] = 0x83; relay_code[0x02] = 0xEC; relay_code[0x03] = 0x20;
                relay_code[0x04] = 0x4C; relay_code[0x05] = 0x89; relay_code[0x06] = 0xF9;
                relay_code[0x07] = 0xFF; relay_code[0x08] = 0x15;
                relay_code[0x09] = 0x13; relay_code[0x0A] = 0x00; relay_code[0x0B] = 0x00; relay_code[0x0C] = 0x00;
                relay_code[0x0D] = 0x48; relay_code[0x0E] = 0x83; relay_code[0x0F] = 0xC4; relay_code[0x10] = 0x20;
                relay_code[0x11] = 0x4C; relay_code[0x12] = 0x89; relay_code[0x13] = 0xFF;
                relay_code[0x14] = 0x4C; relay_code[0x15] = 0x89; relay_code[0x16] = 0xF3;
                relay_code[0x17] = 0xFF; relay_code[0x18] = 0x25;
                relay_code[0x19] = 0x0B; relay_code[0x1A] = 0x00; relay_code[0x1B] = 0x00; relay_code[0x1C] = 0x00;
                relay_code[0x1D] = 0xCC; relay_code[0x1E] = 0xCC; relay_code[0x1F] = 0xCC;
                const uintptr_t fn_ptr = reinterpret_cast<uintptr_t>(&MonSubPostLoopFast);
                std::memcpy(relay_code + 0x20, &fn_ptr, 8);
                std::memcpy(relay_code + 0x28, &exit_va, 8);
                void* relay = perf_hook::AllocNearStub(sizeof(relay_code));
                if (relay) {
                    std::memcpy(relay, relay_code, sizeof(relay_code));
                    g_mon_postloop_installed = perf_hook::InstallRawNear5Jump(
                        "MonSub_PostLoopN2", start_va, kMonPostStartBytes, 7, relay);
                }
            }
        }

        if (eu4::RVA_Fn_DailyTbb1Dlc != 0) {
            fn_daily_tbb1_dlc = reinterpret_cast<FnDailyTbb1Dlc>(eu4_base + eu4::RVA_Fn_DailyTbb1Dlc);
            if (perf_hook::CheckPrologue(eu4_base + eu4::kHookDailyTbb1.rva,
                                         eu4::kHookDailyTbb1.prologue, eu4::kHookDailyTbb1.len)) {
                g_daily_tbb1_installed = InstallHookSpec(eu4::kHookDailyTbb1, &Hook_DailyTbb1, &g_orig_daily_tbb1);
            }
        }

        {
            const uintptr_t fn_va = eu4_base + eu4::kHookDailyProvTbb2.rva;
            if (perf_hook::CheckPrologue(fn_va, eu4::kHookDailyProvTbb2.prologue, eu4::kHookDailyProvTbb2.len)) {
                const auto* code = reinterpret_cast<const uint8_t*>(fn_va);
                if (code[0x2B] == 0x48 && code[0x2C] == 0x8B && code[0x2D] == 0x2D &&
                    code[0x39] == 0x48 && code[0x3A] == 0x8B && code[0x3B] == 0x1D &&
                    code[0x4A] == 0x4C && code[0x4B] == 0x8B && code[0x4C] == 0x35) {
                    int32_t d_map = 0, d_fbeg = 0, d_fend = 0;
                    std::memcpy(&d_map,  code + 0x2E, 4);
                    std::memcpy(&d_fbeg, code + 0x3C, 4);
                    std::memcpy(&d_fend, code + 0x4D, 4);
                    g_prov2_map_ptr_addr   = reinterpret_cast<const uintptr_t*>(fn_va + 0x2Bu + 7u + static_cast<intptr_t>(d_map));
                    g_prov2_fleet_beg_addr = reinterpret_cast<const uintptr_t*>(fn_va + 0x39u + 7u + static_cast<intptr_t>(d_fbeg));
                    g_prov2_fleet_end_addr = reinterpret_cast<const uintptr_t*>(fn_va + 0x4Au + 7u + static_cast<intptr_t>(d_fend));
                    g_daily_prov2_installed = InstallHookSpec(eu4::kHookDailyProvTbb2, &Hook_DailyProvTbb2, &g_orig_daily_prov2);
                }
            }
        }
    }

    InitWave1Hooks(eu4_base);
    InitWave2Hooks(eu4_base);
    InitWave3Hooks(eu4_base);
    InitWaveGHooks(eu4_base);
    InitWaveKHooks(eu4_base);
    InitDiploBuildingsHooks(eu4_base);
    InitTraditionDiploHooks(eu4_base);
    InitCombatCoreAeHooks(eu4_base);

    if (cfg.log_path[0]) {
        char buf[560];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [SimCache] RelStr=%s(131K), ProvDev=%s(Tot=%s,Unr=%s), TradePow=%s, MilAcc=%s, FortLvl=%s, Winter=%s, Prune=%s, TrdClr=%s, BorderDist=%s, RebelHoist=%s, MonPost=%s, Tbb1=%s, ProvTbb2=%s (ver=%d, bench=%d)",
            g_rel_installed          ? "OK" : "OFF",
            g_dev_installed          ? "OK" : "OFF",
            g_totdev_installed       ? "OK" : "OFF",
            g_unrest_installed       ? "OK" : "OFF",
            g_prov_tp_installed      ? "OK" : "OFF",
            g_mil_installed          ? "OK" : "OFF",
            g_fort_installed         ? "OK" : "OFF",
            g_winter_installed       ? "OK" : "OFF",
            g_prune_installed        ? "OK" : "OFF",
            g_trdclr_installed       ? "OK" : "OFF",
            g_bdist_installed        ? "OK" : "OFF",
            g_rebel_installed        ? "OK" : "OFF",
            g_mon_postloop_installed ? "OK" : "OFF",
            g_daily_tbb1_installed   ? "OK" : "OFF",
            g_daily_prov2_installed  ? "OK" : "OFF",
            cfg.verify_mode          ? 1 : 0,
            cfg.log_bench            ? 1 : 0);
        eng::log::AppendLinePath(cfg.log_path, buf);
    }

    return g_rel_installed || g_dev_installed || g_prov_tp_installed || g_mil_installed || g_fort_installed ||
           g_winter_installed || g_prune_installed || g_trdclr_installed ||
           g_bdist_installed || g_rebel_installed || g_mon_postloop_installed ||
           g_daily_tbb1_installed || g_daily_prov2_installed;
}

bool TryLookupAreaFast(const void* map_db, const void* std_str_key, void*& out_val) {
    if (!map_db || !std_str_key) return false;
    return g_w2_area_mirror.TryFind(reinterpret_cast<const uint8_t*>(map_db) + 0x5D0u, std_str_key, out_val);
}

bool TryLookupContinentFast(const void* map_db, const void* std_str_key, void*& out_val) {
    if (!map_db || !std_str_key) return false;
    return g_w2_cont_mirror.TryFind(reinterpret_cast<const uint8_t*>(map_db) + 0x550u, std_str_key, out_val);
}

void ShutdownSimCache(bool process_terminating) {
    g_rel_installed          = false;
    g_dev_installed          = false;
    g_prov_tp_installed      = false;
    g_mil_installed          = false;
    g_fort_installed         = false;
    g_winter_installed       = false;
    g_prune_installed        = false;
    g_prune_barriers_ok      = false;
    g_trdclr_installed       = false;
    g_bdist_installed        = false;
    g_rebel_installed        = false;
    g_loyeq_installed        = false;
    g_mon_postloop_installed = false;
    g_totdev_installed       = false;
    g_unrest_installed       = false;
    g_daily_tbb1_installed   = false;
    g_daily_prov2_installed  = false;
    g_w1_cmod_add_installed   = false;
    g_w1_cmod_get_installed   = false;
    g_w1_mt19937_installed    = false;
    g_w1_trade_dag_installed  = false;
    g_w1_ctry_prune_installed = false;
    g_w1_trust_installed      = false;
    g_w1_opinion_installed    = false;
    g_observed_world_ptr.store(0u, std::memory_order_release);
    ShutdownWave2Hooks(process_terminating);
    ShutdownWave3Hooks(process_terminating);
    ShutdownWaveGHooks(process_terminating);
    ShutdownWaveKHooks(process_terminating);
    ShutdownDiploBuildingsHooks(process_terminating);
    ShutdownTraditionDiploHooks(process_terminating);
    ShutdownCombatCoreAeHooks(process_terminating);
    if (!process_terminating) {
        AcquireSRWLockExclusive(&g_tbb1_build_lock);
        const DailyTbb1Snap* t1 = g_tbb1_pub_snap.exchange(nullptr, std::memory_order_acq_rel);
        delete t1;
        for (DailyTbb1Snap* p : g_tbb1_retired) delete p;
        g_tbb1_retired.clear();
        ReleaseSRWLockExclusive(&g_tbb1_build_lock);

        AcquireSRWLockExclusive(&g_prov2_build_lock);
        const DailyProv2Snap* p2 = g_prov2_pub_snap.exchange(nullptr, std::memory_order_acq_rel);
        delete p2;
        for (DailyProv2Snap* p : g_prov2_retired) delete p;
        g_prov2_retired.clear();
        ReleaseSRWLockExclusive(&g_prov2_build_lock);

        delete g_rel_shared_slots;       g_rel_shared_slots   = nullptr;
        delete[] g_prov_dev_slots;       g_prov_dev_slots     = nullptr;
        delete[] g_prov_totdev_slots;    g_prov_totdev_slots  = nullptr;
        delete[] g_owner_unrest_slots;   g_owner_unrest_slots = nullptr;
        delete[] g_prov_fort_slots;      g_prov_fort_slots    = nullptr;
        delete[] g_mil_table;            g_mil_table          = nullptr;
        delete[] g_prov_tp_slots;        g_prov_tp_slots      = nullptr;
        delete[] g_prov_prune_slots;     g_prov_prune_slots   = nullptr;
    }
}

SimCacheStats GetSimCacheStats() {
    SimCacheStats s{};
    s.rel_calls        = g_rel_calls.load(std::memory_order_relaxed);
    s.rel_hits         = g_rel_hits.load(std::memory_order_relaxed);
    s.rel_mismatches   = g_rel_mismatches.load(std::memory_order_relaxed);
    s.dev_calls        = g_dev_calls.load(std::memory_order_relaxed);
    s.dev_hits         = g_dev_hits.load(std::memory_order_relaxed);
    s.dev_mismatches   = g_dev_mismatches.load(std::memory_order_relaxed);
    s.mil_calls        = g_mil_calls.load(std::memory_order_relaxed);
    s.mil_hits         = g_mil_hits.load(std::memory_order_relaxed);
    s.mil_mismatches   = g_mil_mismatches.load(std::memory_order_relaxed);
    s.fort_calls       = g_fort_calls.load(std::memory_order_relaxed);
    s.fort_hits        = g_fort_hits.load(std::memory_order_relaxed);
    s.fort_mismatches  = g_fort_mismatches.load(std::memory_order_relaxed);
    s.winter_calls     = g_winter_calls.load(std::memory_order_relaxed);
    s.winter_hits      = g_winter_hits.load(std::memory_order_relaxed);
    s.prune_calls      = g_prune_calls.load(std::memory_order_relaxed);
    s.prune_hits       = g_prune_hits.load(std::memory_order_relaxed);
    s.trdclr_calls     = g_trdclr_calls.load(std::memory_order_relaxed);
    s.trdclr_hits      = g_trdclr_hits.load(std::memory_order_relaxed);
    s.bdist_calls      = g_bdist_calls.load(std::memory_order_relaxed);
    s.bdist_fast       = g_bdist_fast.load(std::memory_order_relaxed);
    s.bdist_mismatches = g_bdist_mismatches.load(std::memory_order_relaxed);
    s.rebel_calls      = g_rebel_calls.load(std::memory_order_relaxed);
    s.rebel_hits       = g_rebel_hits.load(std::memory_order_relaxed);
    s.rel_miss_navy    = g_rel_miss_navy.load(std::memory_order_relaxed);
    s.rel_miss_allies  = g_rel_miss_allies.load(std::memory_order_relaxed);
    s.rel_miss_war     = g_rel_miss_war.load(std::memory_order_relaxed);
    s.rel_miss_other   = g_rel_miss_other.load(std::memory_order_relaxed);
    s.mon_cser_calls      = g_mon_cser_calls.load(std::memory_order_relaxed);
    s.mon_cser_ms         = static_cast<double>(g_mon_cser_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.mon_cser_dead_calls = g_mon_cser_dead_calls.load(std::memory_order_relaxed);
    s.mon_cser_dead_ms    = static_cast<double>(g_mon_cser_dead_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.prov_cm_calls       = g_prov_cm_calls.load(std::memory_order_relaxed);
    s.prov_cm_ms          = static_cast<double>(g_prov_cm_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.prov_cm_rst_ms      = static_cast<double>(g_prov_cm_rst_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.prov_cm_c36_ms      = static_cast<double>(g_prov_cm_c36_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.csm_fast            = g_csm_fast.load(std::memory_order_relaxed);
    s.csm_fbk             = g_csm_fbk.load(std::memory_order_relaxed);
    s.csm_m_dflat         = g_csm_m_dflat.load(std::memory_order_relaxed);
    s.csm_m_vec           = g_csm_m_vec.load(std::memory_order_relaxed);
    s.csm_m_c8            = g_csm_m_c8.load(std::memory_order_relaxed);
    s.csm_m_cap           = g_csm_m_cap.load(std::memory_order_relaxed);
    s.csm_m_str           = g_csm_m_str.load(std::memory_order_relaxed);
    s.mon_rk_ms           = static_cast<double>(g_mon_rk_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.mon_cm_ms           = static_cast<double>(g_mon_cm_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.mon_prog_ms         = static_cast<double>(g_mon_prog_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    for (int i = 0; i < 36; ++i) s.pcm_slot_cyc[i] = g_pcm_slot_cyc[i].load(std::memory_order_relaxed);
    s.updest_calls = g_updest_calls.load(std::memory_order_relaxed);
    s.updest_ms    = static_cast<double>(g_updest_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.aifm_calls   = g_aifm_calls.load(std::memory_order_relaxed);
    s.aifm_ms      = static_cast<double>(g_aifm_qpc.load(std::memory_order_relaxed)) * g_sc_qpc_to_ms;
    s.loyeq_calls      = g_loyeq_calls.load(std::memory_order_relaxed);
    s.loyeq_hits       = g_loyeq_hits.load(std::memory_order_relaxed);
    s.loyeq_mismatches = g_loyeq_mismatches.load(std::memory_order_relaxed);
    s.mon_postloop_calls         = g_mon_postloop_calls.load(std::memory_order_relaxed);
    s.mon_postloop_mismatches    = g_mon_postloop_mismatches.load(std::memory_order_relaxed);
    s.prov_totdev_calls          = g_prov_totdev_calls.load(std::memory_order_relaxed);
    s.prov_totdev_hits           = g_prov_totdev_hits.load(std::memory_order_relaxed);
    s.prov_totdev_mismatches     = g_prov_totdev_mismatches.load(std::memory_order_relaxed);
    s.prov_unrest_calls          = g_prov_unrest_calls.load(std::memory_order_relaxed);
    s.prov_unrest_hits           = g_prov_unrest_hits.load(std::memory_order_relaxed);
    s.prov_unrest_mismatches     = g_prov_unrest_mismatches.load(std::memory_order_relaxed);
    s.daily_tbb1_calls           = g_daily_tbb1_calls.load(std::memory_order_relaxed);
    s.daily_tbb1_mismatches      = g_daily_tbb1_mismatches.load(std::memory_order_relaxed);
    s.daily_prov_tbb2_calls      = g_daily_prov2_calls.load(std::memory_order_relaxed);
    s.daily_prov_tbb2_inland     = g_daily_prov2_inland.load(std::memory_order_relaxed);
    s.daily_prov_tbb2_mismatches = g_daily_prov2_mismatches.load(std::memory_order_relaxed);
    s.prov_tp_calls              = g_prov_tp_calls.load(std::memory_order_relaxed);
    s.prov_tp_hits               = g_prov_tp_hits.load(std::memory_order_relaxed);
    s.prov_tp_mismatches         = g_prov_tp_mismatches.load(std::memory_order_relaxed);
    s.w1_cmod_add_fast           = g_w1_cmod_add_fast.load(std::memory_order_relaxed);
    s.w1_cmod_add_fbk            = g_w1_cmod_add_fbk.load(std::memory_order_relaxed);
    s.w1_cmod_get_calls          = g_w1_cmod_get_calls.load(std::memory_order_relaxed);
    s.w1_mt19937_calls           = g_w1_mt19937_calls.load(std::memory_order_relaxed);
    s.w1_trade_dag_hits          = g_w1_trade_dag_hits.load(std::memory_order_relaxed);
    s.w1_ctry_prune_calls        = g_w1_ctry_prune_calls.load(std::memory_order_relaxed);
    s.w1_ctry_prune_skips        = g_w1_ctry_prune_skips.load(std::memory_order_relaxed);
    s.w1_trust_calls             = g_w1_trust_calls.load(std::memory_order_relaxed);
    s.w1_trust_skips             = g_w1_trust_skips.load(std::memory_order_relaxed);
    s.w1_opinion_calls           = g_w1_opinion_calls.load(std::memory_order_relaxed);
    s.w1_opinion_hits            = g_w1_opinion_hits.load(std::memory_order_relaxed);
    s.w1_mismatches              = g_w1_mismatches.load(std::memory_order_relaxed);
    s.w2_tol_calls               = g_w2_tol_calls.load(std::memory_order_relaxed);
    s.w2_gov_calls               = g_w2_gov_calls.load(std::memory_order_relaxed);
    s.w2_gov_fast                = g_w2_gov_fast.load(std::memory_order_relaxed);
    s.w2_smod_calls              = g_w2_smod_calls.load(std::memory_order_relaxed);
    s.w2_smod_hits               = g_w2_smod_hits.load(std::memory_order_relaxed);
    s.w2_sreg_calls              = g_w2_sreg_calls.load(std::memory_order_relaxed);
    s.w2_sreg_hits               = g_w2_sreg_hits.load(std::memory_order_relaxed);
    s.w2_fed_calls               = g_w2_fed_calls.load(std::memory_order_relaxed);
    s.w2_geo_trig_calls          = g_w2_geo_trig_calls.load(std::memory_order_relaxed);
    s.w2_geo_trig_hits           = g_w2_geo_trig_hits.load(std::memory_order_relaxed);
    s.w2_mismatches              = g_w2_mismatches.load(std::memory_order_relaxed);
    s.w3_ws_calls                = g_w3_ws_calls.load(std::memory_order_relaxed);
    s.w3_ws_hits                 = g_w3_ws_hits.load(std::memory_order_relaxed);
    s.w3_adj_calls               = g_w3_adj_calls.load(std::memory_order_relaxed);
    s.w3_adj_hits                = g_w3_adj_hits.load(std::memory_order_relaxed);
    s.w3_aiw_calls               = g_w3_aiw_calls.load(std::memory_order_relaxed);
    s.w3_aiw_hits                = g_w3_aiw_hits.load(std::memory_order_relaxed);
    s.w3_mismatches              = g_w3_mismatches.load(std::memory_order_relaxed);
    s.wg_ld_calls                = g_wg_ld_calls.load(std::memory_order_relaxed);
    s.wg_ld_nonsubj              = g_wg_ld_nonsubj.load(std::memory_order_relaxed);
    s.wg_ld_hits                 = g_wg_ld_hits.load(std::memory_order_relaxed);
    s.wg_act_calls               = g_wg_act_calls.load(std::memory_order_relaxed);
    s.wg_act_o1                  = g_wg_act_o1.load(std::memory_order_relaxed);
    s.wg_ws_calls                = g_wg_ws_calls.load(std::memory_order_relaxed);
    s.wg_ws_hits                 = g_wg_ws_hits.load(std::memory_order_relaxed);
    s.wg_mismatches              = g_wg_mismatches.load(std::memory_order_relaxed);
    s.wk_upkeep_skip             = g_wk_upkeep_skip.load(std::memory_order_relaxed);
    s.wk_pp_skip                 = g_wk_pp_skip.load(std::memory_order_relaxed);
    s.wk_rk_fused                = g_wk_rk_fused.load(std::memory_order_relaxed);
    s.wk_mismatches              = g_wk_mismatches.load(std::memory_order_relaxed);
    s.wl_coal_fast               = g_wl_coal_fast.load(std::memory_order_relaxed);
    s.wl_diplo_fast              = g_wl_diplo_fast.load(std::memory_order_relaxed);
    s.wl_bldg_hits               = g_wl_bldg_hits.load(std::memory_order_relaxed);
    s.wl_mismatches              = g_wl_mismatches.load(std::memory_order_relaxed);
    s.wm_trad_rk_elided_mon      = g_wm_trad_rk_elided_mon.load(std::memory_order_relaxed);
    s.wm_trad_rk_elided_daily    = g_wm_trad_rk_elided_daily.load(std::memory_order_relaxed);
    s.wm_trad_cm_flushed         = g_wm_trad_cm_flushed.load(std::memory_order_relaxed);
    s.wm_alliance_fast           = g_wm_alliance_fast.load(std::memory_order_relaxed);
    s.wm_diplo_mon_fast          = g_wm_diplo_mon_fast.load(std::memory_order_relaxed);
    s.wm_gov_attr_fast           = g_wm_gov_attr_fast.load(std::memory_order_relaxed);
    s.wm_mismatches              = g_wm_mismatches.load(std::memory_order_relaxed);
    s.wn_trdclr_o1_skips         = g_wn_trdclr_o1_skips.load(std::memory_order_relaxed);
    s.wn_trdclr_flushes          = g_wn_trdclr_flushes.load(std::memory_order_relaxed);
    s.wn_rebel_sc_skips          = g_wn_rebel_sc_skips.load(std::memory_order_relaxed);
    s.wn_hre_memo_hits           = g_wn_hre_memo_hits.load(std::memory_order_relaxed);
    s.wn_unit_str_hits           = g_wn_unit_str_hits.load(std::memory_order_relaxed);
    s.wn_core_act_hits           = g_wn_core_act_hits.load(std::memory_order_relaxed);
    s.wn_calc_ae_hits            = g_wn_calc_ae_hits.load(std::memory_order_relaxed);
    s.wn_mismatches              = g_wn_mismatches.load(std::memory_order_relaxed);
    return s;
}

void InvalidateCountryPruneSlot(const void* ctry) noexcept {
    if (!ctry) return;
    const int16_t cid = static_cast<int16_t>(
        (*reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(ctry) + 0x20u)) >> 32);
    InvalidateCtryPruneSlotByCid(cid);
}

void InvalidateProvLocalEpochs(int32_t pid) noexcept {
    BumpProvLocalEpochsByPid(pid, 2u);
}

void NotifyTradeRouteClearFlushHooks(bool country_write_mem_ok, bool change_tags_ok) noexcept {
    g_trdclr_write_mem_hooked.store(country_write_mem_ok, std::memory_order_release);
    g_trdclr_change_tags_hooked.store(change_tags_ok, std::memory_order_release);
}

bool IsTradeRouteClearDeferAllowedForTest() noexcept {
    return g_trdclr_write_mem_hooked.load(std::memory_order_acquire) &&
           g_trdclr_change_tags_hooked.load(std::memory_order_acquire);
}

bool RunProvPruneSeqLockStressTest() noexcept {
    ProvPruneSlot sl{};
    ProvPruneSnap snap{};
    if (TryReadProvPruneSlot(sl, snap)) return false;

    sl.seq.store(1u, std::memory_order_release);
    if (TryReadProvPruneSlot(sl, snap)) return false;
    sl.seq.store(0u, std::memory_order_release);

    WriteProvPruneSlot(sl, 0x1000u, 0x1040u, 55000000, 4u, 6u, 9ULL, 1u, true);
    if (!TryReadProvPruneSlot(sl, snap) || !snap.valid ||
        snap.beg != 0x1000u || snap.end != 0x1040u || snap.min_expiry != 55000000 ||
        snap.cached_local != 4u || snap.cached_global != 6u || snap.cached_ses != 9ULL) {
        return false;
    }

    InvalidateProvPruneSlot(sl);
    if (!TryReadProvPruneSlot(sl, snap) || snap.valid != 0u) {
        return false;
    }

    std::atomic<bool> stop{false};
    std::atomic<bool> torn{false};
    std::atomic<uint64_t> good_reads{0};

    std::thread w1([&]() {
        for (uint32_t i = 1u; i <= 50000u; ++i) {
            const uintptr_t b = static_cast<uintptr_t>(i) * 0x100u;
            const uintptr_t e = b + 0x80u;
            WriteProvPruneSlot(sl, b, e, static_cast<int32_t>(i * 10u), i * 2u, i * 2u + 2u,
                               static_cast<uint64_t>(i), 1u, false);
            if ((i & 31u) == 0u) InvalidateProvPruneSlot(sl);
        }
        stop.store(true, std::memory_order_release);
    });
    std::thread w2([&]() {
        uint32_t i = 100000u;
        while (!stop.load(std::memory_order_acquire)) {
            ++i;
            const uintptr_t b = static_cast<uintptr_t>(i) * 0x100u;
            const uintptr_t e = b + 0x80u;
            WriteProvPruneSlot(sl, b, e, static_cast<int32_t>(i * 10u), i * 2u, i * 2u + 2u,
                               static_cast<uint64_t>(i), 1u, false);
        }
    });
    std::thread r1([&]() {
        while (!stop.load(std::memory_order_acquire)) {
            ProvPruneSnap s{};
            if (TryReadProvPruneSlot(sl, s)) {
                if (s.valid != 0u) {
                    const uint64_t k = s.cached_ses;
                    if (s.beg != static_cast<uintptr_t>(k) * 0x100u ||
                        s.end != s.beg + 0x80u ||
                        s.min_expiry != static_cast<int32_t>(static_cast<uint32_t>(k) * 10u) ||
                        s.cached_local != static_cast<uint32_t>(k) * 2u ||
                        s.cached_global != static_cast<uint32_t>(k) * 2u + 2u) {
                        torn.store(true, std::memory_order_release);
                        return;
                    }
                    good_reads.fetch_add(1u, std::memory_order_relaxed);
                }
            }
        }
    });
    w1.join();
    w2.join();
    r1.join();
    return !torn.load(std::memory_order_acquire) && good_reads.load(std::memory_order_relaxed) > 0u;
}

bool RunCtryPruneInvalidateTest() noexcept {
    constexpr int16_t kTestCid = 77;
    CtryPruneSlot& sl = g_ctry_prune_slots[kTestCid];
    uint32_t exp = sl.seq.load(std::memory_order_relaxed) & ~1u;
    if (!sl.seq.compare_exchange_strong(exp, exp + 1u, std::memory_order_acq_rel)) return false;
    sl.cached_ses = 12345ULL;
    sl.min_expiry = 99999999;
    sl.seq.store(exp + 2u, std::memory_order_release);

    uint8_t fake_ctry[0x30]{};
    const uint64_t tag = (static_cast<uint64_t>(static_cast<uint16_t>(kTestCid)) << 32) | (1ULL << 56);
    std::memcpy(fake_ctry + 0x20u, &tag, sizeof(tag));
    InvalidateCountryPruneSlot(fake_ctry);

    const uint32_t s1 = sl.seq.load(std::memory_order_acquire);
    return ((s1 & 1u) == 0u) && (s1 > exp + 2u) && (sl.cached_ses == 0ULL);
}

bool RunSuppressProvCalcModEpochTest() noexcept {
    ProvDevSlot   dev_arr[4]{};
    ProvFortSlot  fort_arr[4]{};
    ProvPruneSlot prune_arr[4]{};
    ProvTradePowerSlot tp_arr[4]{};

    ProvDevSlot*   prev_dev   = g_prov_dev_slots;
    ProvFortSlot*  prev_fort  = g_prov_fort_slots;
    ProvPruneSlot* prev_prune = g_prov_prune_slots;
    ProvTradePowerSlot* prev_tp = g_prov_tp_slots;
    uintptr_t prev_base = g_eu4_base;
    const uintptr_t prev_rva_gs = eu4::RVA_g_GameState;

    std::vector<uint8_t> fake_provs(4u * eu4::OFF_Province_Stride, 0u);
    std::vector<uint8_t> fake_gs(eu4::OFF_GameState_Provinces + 0x100u, 0u);
    uintptr_t gs_ptr = reinterpret_cast<uintptr_t>(fake_gs.data());
    *reinterpret_cast<uintptr_t*>(fake_gs.data() + eu4::OFF_GameState_Provinces) = reinterpret_cast<uintptr_t>(fake_provs.data());

    g_prov_dev_slots   = dev_arr;
    g_prov_fort_slots  = fort_arr;
    g_prov_prune_slots = prune_arr;
    g_prov_tp_slots    = tp_arr;
    g_eu4_base         = reinterpret_cast<uintptr_t>(&gs_ptr);
    eu4::RVA_g_GameState = 0u;

    const uint32_t d0 = dev_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t f0 = fort_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t p0 = prune_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t t0 = tp_arr[2].local_epoch.load(std::memory_order_acquire);

    PushSuppressProvCalcMod();
    Hook_ProvCalcMod(fake_provs.data() + 2u * eu4::OFF_Province_Stride);
    PopSuppressProvCalcMod();

    const uint32_t d1 = dev_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t f1 = fort_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t p1 = prune_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t t1 = tp_arr[2].local_epoch.load(std::memory_order_acquire);

    InvalidateProvLocalEpochs(2);
    const uint32_t d2 = dev_arr[2].local_epoch.load(std::memory_order_acquire);
    const uint32_t p2 = prune_arr[2].local_epoch.load(std::memory_order_acquire);

    eu4::RVA_g_GameState = prev_rva_gs;
    g_eu4_base         = prev_base;
    g_prov_dev_slots   = prev_dev;
    g_prov_fort_slots  = prev_fort;
    g_prov_prune_slots = prev_prune;
    g_prov_tp_slots    = prev_tp;

    return (d1 == d0 + 2u) && (f1 == f0 + 2u) && (p1 == p0 + 2u) && (t1 == t0 + 2u) &&
           ((d1 & 1u) == 0u) && (d2 == d1 + 2u) && (p2 == p1 + 2u);
}

void FlushDeferredTradeRouteClearForCountry(void* ctry) noexcept {
    if (!ctry || !g_trdclr_deferred.load(std::memory_order_relaxed) || !g_eu4_base) return;
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs != 0u && *reinterpret_cast<const uint64_t*>(gs + 0x74C8u) == 0ULL) {
        ClearTradeRouteBitForCountry(ctry);
        g_wn_trdclr_flushes.fetch_add(1u, std::memory_order_relaxed);
    }
}

void FlushDeferredTradeRouteClearAll() noexcept {
    FlushDeferredTradeRouteClearAllImpl();
}

void FlushDeferredTradeRouteClearAllIfPaused(uintptr_t gs) noexcept {
    if (!gs || !g_eu4_base) return;
    uint8_t paused = 1u;
    if (!eu4::SafeReadPod(gs + 0x1ED1u, paused)) return;
    const uint8_t prev = g_trdclr_prev_paused.exchange(paused, std::memory_order_acq_rel);
    if (paused != 0u && prev == 0u && g_trdclr_deferred.load(std::memory_order_acquire)) {
        uint64_t r74c8 = 1ULL;
        if (eu4::SafeReadPod(gs + 0x74C8u, r74c8) && r74c8 == 0ULL) {
            FlushDeferredTradeRouteClearAllImpl();
        }
    }
}

void* BuildCountProvBuildingsLtcgStubForTest() {
    void* stub = EmitCountProvBuildingsStub();
    perf_hook::SealNearPool();
    return stub;
}

void* BuildMt19937NextLtcgStubForTest(bool force_avx2) {
    g_w1_has_avx2 = force_avx2 && algo::bitset_simd::HasVarSimdAvx2();
    void* stub = EmitMt19937NextStub();
    perf_hook::SealNearPool();
    return stub;
}

bool IsInMonCtrySer() { return tl_in_mon_cser > 0; }
bool IsInDailyTbb1() { return g_in_daily_tbb1.load(std::memory_order_relaxed) > 0; }
bool IsInAiForeignMinister() { return tl_in_ai_fm > 0; }
bool IsMilMutIdle() { return g_mil_mut_depth.load(std::memory_order_acquire) == 0; }
uint32_t GetMilEpoch() { return g_mil_epoch.load(std::memory_order_acquire); }
uint64_t GetProvOwnerEpoch() { return GetCombinedProvOwnerEpoch(); }
void RecordMonCtryRkQpc(int64_t dt_qpc) { g_mon_rk_qpc.fetch_add(dt_qpc, std::memory_order_relaxed); }
void RecordMonCtryCmQpc(int64_t dt_qpc) { g_mon_cm_qpc.fetch_add(dt_qpc, std::memory_order_relaxed); }
void RecordMonCtryProgQpc(int64_t dt_qpc) { g_mon_prog_qpc.fetch_add(dt_qpc, std::memory_order_relaxed); }
void RecordUpdEstatesQpc(int64_t dt_qpc, bool sampled) {
    SC_HOT_INC(g_updest_calls);
    if (sampled) g_updest_qpc.fetch_add(dt_qpc << 4, std::memory_order_relaxed);
}

}
