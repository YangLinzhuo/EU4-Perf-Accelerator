#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <emmintrin.h>
#include "var_accel.h"
#include "deep_xray.h"
#include "rk_accel.h"
#include "parser_accel.h"
#include "slab_alloc.h"
#include "jit_x64.h"
#include "mt_custom.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "async_log.h"
#include "os_tune.h"
#include "par_pool.h"
#include "thread_pool_accel.h"
#include "frame_governor.h"
#include "sim_cache.h"
#include "path_range_accel.h"
#include "calcmod_accel.h"
#include "geo_semijoin_index.h"
#include "seqlock_ring.h"
#include "vertical_bitset_index.h"
#include "var_simd_avx2.h"
#include "par_ctry_collector.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace eu4_accel {

namespace {

constexpr uint32_t kAstCacheSize     = 262144;
constexpr uint32_t kAstCacheMask     = kAstCacheSize - 1;
constexpr uint32_t kCountryMapSize   = 16384;
constexpr uint32_t kCountryMapMask   = kCountryMapSize - 1;
constexpr uint32_t kBlockCacheSize   = 131072;
constexpr uint32_t kBlockCacheMask   = kBlockCacheSize - 1;
constexpr uint32_t kTrigCacheSize    = 262144;
constexpr uint32_t kTrigCacheMask    = kTrigCacheSize - 1;
constexpr uint32_t kEventCacheSize   = 32768;
constexpr uint32_t kEventCacheMask   = kEventCacheSize - 1;
constexpr uint32_t kVarArithCacheSz  = 65536;
constexpr uint32_t kVarArithCacheMsk = kVarArithCacheSz - 1;

struct GenericSlabPool {
    SRWLOCK lock = SRWLOCK_INIT;
    uint8_t* cur_slab = nullptr;
    size_t cur_off = 0;
    static constexpr size_t kSlabBytes = 4 * 1024 * 1024;

    void* Alloc(size_t bytes, size_t align = 16) {
        AcquireSRWLockExclusive(&lock);
        size_t mask = align - 1;
        size_t aligned = (cur_off + mask) & ~mask;
        if (!cur_slab || aligned + bytes > kSlabBytes) {
            size_t alloc_sz = (bytes > kSlabBytes) ? ((bytes + 4095) & ~size_t(4095)) : kSlabBytes;
            cur_slab = reinterpret_cast<uint8_t*>(
                VirtualAlloc(nullptr, alloc_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            cur_off = 0;
            aligned = 0;
        }
        void* out = nullptr;
        if (cur_slab) {
            out = cur_slab + aligned;
            cur_off = aligned + bytes;
        }
        ReleaseSRWLockExclusive(&lock);
        return out;
    }
};

struct AstSlot {
    std::atomic<uintptr_t> key{0};
    uint32_t var_id = 0;
};

struct CountryPtrSlot {
    std::atomic<uintptr_t> cv_ptr{0};
    std::atomic<uint32_t>  country_id{0};
};

struct InternedString {
    std::string storage;
    eu4::MsvcString msvc{};
};

struct BlockCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledBlock*   block = nullptr;
    CompiledTrigger* if_limit_trig = nullptr;
    void*            if_else_obj = nullptr;
    uint8_t          kind = 0;
    uint8_t          has_else = 0;
};

struct TrigCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger* trig = nullptr;
};

enum EventCacheState : uint8_t {
    EV_FALLBACK = 0,
    EV_FALSE    = 1,
    EV_TRUE     = 2,
    EV_COMPILED = 3,
};
struct alignas(64) EventCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger*       trig = nullptr;
    std::atomic<uint64_t>  cached_gflag_packed{0};
    int32_t                min_year = -1000000;
    std::atomic<uint32_t>  witness_packed{0};
    std::atomic<uint32_t>  witness2_packed{0};
    uint16_t               dlc_mask = 0;
    uint16_t               req_gflag_id = 0xFFFFu;
    uint16_t               req_cflag_id = 0xFFFFu;
    uint16_t               req_pflag_id = 0xFFFFu;
    uint8_t                state = EV_FALLBACK;
    uint8_t                req_ai = 0;
    uint8_t                req_war = 0;
    uint8_t                req_subj = 0;
    uint8_t                has_tier0_guards = 0;
    std::atomic<uint8_t>   witness_misses{0};
    int16_t                req_tag_cid = -1;
    int32_t                max_year = 1000000;
    int16_t                forb_tag_cid = -1;
    uint16_t               forb_gflag_id = 0xFFFFu;
    uint16_t               forb_cflag_id = 0xFFFFu;
    uint8_t                tier0_fixed_mask = 0;
    uint8_t                pad_[1]{};
};
static_assert(sizeof(EventCacheSlot) == 64, "EventCacheSlot must fit in 1 cache line");

alignas(64) std::atomic<uint32_t> g_global_flag_epoch{1};
alignas(64) std::atomic<uint32_t> g_ctry_flag_mut_epoch{1};
alignas(64) std::atomic<uint64_t> g_pure_any_ctry_epoch{1};
alignas(64) std::atomic<uint32_t> g_ctry_var_global_epoch{1};
alignas(64) std::atomic<uint32_t> g_ctry_var_epoch[kMaxCountries]{};
alignas(64) bool                  g_flag_hooks_installed = false;
alignas(64) std::atomic<uint64_t> g_kswi_tier0_skips{0};
alignas(64) std::atomic<uint64_t> g_event_witness_skips{0};

struct LocalArithStep {
    uint8_t  eff_op;
    uint8_t  trig_op;
    uint16_t eff_lhs;
    uint16_t eff_rhs;
    uint16_t trig_lhs;
    uint16_t trig_rhs;
    int32_t  eff_imm;
    int32_t  trig_imm;
};

struct CompiledVarArith {
    uint32_t step_count;
    bool     pure_local;
    LocalArithStep steps[1];
};

struct VarArithSlot {
    std::atomic<uintptr_t> key{0};
    CompiledVarArith* va = nullptr;
};

AccelConfig g_cfg{};
uintptr_t g_eu4_base = 0;
double g_qpc_to_ms = 0.0;

uintptr_t g_vtbl_set = 0;
uintptr_t g_vtbl_chg = 0;
uintptr_t g_vtbl_sub = 0;
uintptr_t g_vtbl_mul = 0;
uintptr_t g_vtbl_div = 0;
uintptr_t g_vtbl_round = 0;
uintptr_t g_vtbl_mod = 0;
uintptr_t g_vtbl_sqrt = 0;
uintptr_t g_vtbl_while = 0;
uintptr_t g_vtbl_if  = 0;
uintptr_t g_vtbl_chk = 0;
uintptr_t g_vtbl_iseq = 0;
uintptr_t g_vtbl_prov_flag = 0;
uintptr_t g_vtbl_ctry_flag = 0;
uintptr_t g_vtbl_or        = 0;
uintptr_t g_vtbl_not       = 0;
uintptr_t g_vtbl_estate1   = 0;
uintptr_t g_vtbl_estate2   = 0;
uintptr_t g_vtbl_custom_tooltip = 0;
uintptr_t g_vtbl_add_prov_mod   = 0;
uintptr_t g_vtbl_rem_prov_mod   = 0;
uintptr_t g_vtbl_add_ctry_mod   = 0;
uintptr_t g_vtbl_rem_ctry_mod   = 0;
uintptr_t g_vtbl_has_prov_mod   = 0;
uintptr_t g_vtbl_has_ctry_mod   = 0;
uintptr_t g_vtbl_and_bool_wrap  = 0;
uintptr_t g_vtbl_scope_switch   = 0;
uintptr_t g_vtbl_has_dlc        = 0;
uintptr_t g_vtbl_trig_gov_ref   = 0;
uintptr_t g_vtbl_trig_gov_attr  = 0;
uintptr_t g_vtbl_trig_gov_attr_bool = 0; // 0x1CF7490 (100% pure read-only CGovAttrBoolTrigger)
uintptr_t g_vtbl_trig_gov_flag  = 0;
uintptr_t g_vtbl_trig_government = 0;
uintptr_t g_vtbl_trig_subj_of_type = 0;
uintptr_t g_vtbl_trig_subj_of_type1 = 0;
uintptr_t g_vtbl_trig_overlord  = 0;
uintptr_t g_vtbl_trig_ctry_int  = 0;
uintptr_t g_vtbl_trig_prov_ptr  = 0;
uintptr_t g_vtbl_trig_is_year   = 0;
uintptr_t g_vtbl_trig_ai        = 0;
uintptr_t g_vtbl_trig_is_at_war = 0;
uintptr_t g_vtbl_trig_is_subj   = 0;
uintptr_t g_vtbl_has_glob_flag  = 0;
uintptr_t g_vtbl_trig_relig_tol = 0;
uintptr_t g_vtbl_trig_is_capital = 0;
uintptr_t g_vtbl_trig_always = 0;
uintptr_t g_vtbl_trig_owned_by = 0;
uintptr_t g_vtbl_trig_is_city = 0;
uintptr_t g_vtbl_trig_is_city_raw = 0;
uintptr_t g_vtbl_trig_is_colony = 0;
uintptr_t g_vtbl_trig_prov958_bit6 = 0;
uintptr_t g_vtbl_trig_prov_bit3 = 0;
uintptr_t g_vtbl_trig_prov_ptr550 = 0;
uintptr_t g_vtbl_trig_prov_ptr388 = 0;
uintptr_t g_vtbl_trig_has_building = 0;
uintptr_t g_vtbl_trig_prov_id = 0;
uintptr_t g_vtbl_trig_exists_tag = 0;
uintptr_t g_vtbl_set_prov_flag = 0;
uintptr_t g_vtbl_clr_prov_flag = 0;
uintptr_t g_vtbl_set_glob_flag = 0;
uintptr_t g_vtbl_clr_glob_flag = 0;
uintptr_t g_vtbl_scope_switch_eff = 0;
uintptr_t g_vtbl_trig_switch = 0;
uintptr_t g_vtbl_trig_inst_prog = 0;
uintptr_t g_vtbl_trig_had_pflag = 0;
uintptr_t g_vtbl_trig_area = 0;
uintptr_t g_vtbl_trig_num_of_cities = 0;
uintptr_t g_vtbl_trig_has_any_dis = 0;
uintptr_t g_vtbl_trig_is_eoc = 0;
uintptr_t g_vtbl_trig_current_age = 0;
uintptr_t g_vtbl_trig_continent = 0;
uintptr_t g_vtbl_trig_is_month = 0;
uintptr_t g_vtbl_trig_superregion = 0;
uintptr_t g_vtbl_trig_region = 0;
uintptr_t g_vtbl_trig_prov_estate = 0;
uintptr_t g_vtbl_trig_culture = 0;
uintptr_t g_vtbl_trig_cult_grp = 0;
uintptr_t g_vtbl_trig_is_emperor = 0;
uintptr_t g_vtbl_trig_absolutism = 0;
uintptr_t g_vtbl_trig_light_ship = 0;
uintptr_t g_vtbl_trig_heavy_ship = 0;
uintptr_t g_vtbl_set_ctry_flag = 0;
uintptr_t g_vtbl_clr_ctry_flag = 0;
uintptr_t g_vtbl_trig_former_colonial = 0;
uintptr_t g_vtbl_trig_is_island = 0;
uintptr_t g_vtbl_trig_num_of_loans = 0;
uintptr_t g_vtbl_trig_gov_rank = 0;
uintptr_t g_vtbl_trig_normal_hist = 0;
uintptr_t g_vtbl_trig_is_relig_enabled = 0;
uintptr_t g_vtbl_trig_uses_doom = 0;
uintptr_t g_vtbl_trig_ctry_e1c = 0;
uintptr_t g_vtbl_trig_same_trade_node = 0;
uintptr_t g_vtbl_trig_owner_acc_cult = 0;
uintptr_t g_vtbl_trig_is_part_hre = 0;
uintptr_t g_vtbl_trig_owner_culture = 0;
uintptr_t g_vtbl_trig_prov_group = 0;
uintptr_t g_vtbl_trig_is_revolutionary = 0;
uintptr_t g_vtbl_trig_non_sov_subj_holds = 0;
uintptr_t g_vtbl_trig_is_home_owner_area = 0;
uintptr_t g_vtbl_trig_is_core = 0;
uintptr_t g_vtbl_trig_development = 0;
uintptr_t g_vtbl_trig_has_opinion = 0;
uintptr_t g_vtbl_trig_controlled_by = 0;
uintptr_t g_vtbl_trig_culture_real = 0;
uintptr_t g_vtbl_trig_is_neighbor = 0;
uintptr_t g_vtbl_trig_dynasty = 0;
uintptr_t g_vtbl_save_event_tgt = 0;
uintptr_t g_vtbl_rem_bldg = 0;
uintptr_t g_et_names_ptr = 0;
uintptr_t g_et_empty_str_ptr = 0;
uintptr_t g_vtbl_prov_list_6783e0 = 0;
uintptr_t g_vtbl_region_eff = 0;
uintptr_t g_vtbl_export_var = 0;
uintptr_t g_fn_and_eval    = 0;

std::atomic<uint64_t> g_wm_xscope_inline_hits{0};
std::atomic<uint64_t> g_wm_xscope_cache_hits{0};
std::atomic<uint64_t> g_wm_rem_bldg_noop{0};
std::atomic<uint64_t> g_wm_ctry_mod_noop{0};
std::atomic<uint64_t> g_wm_ctry_mod_netdiff{0};
std::atomic<uint64_t> g_wm_ctry_mod_skip_34dea0{0};
std::atomic<uint64_t> g_wm_ctry_mod_skip_2e1670{0};
std::atomic<uint64_t> g_wm_every_ctry_lim_skip{0};
std::atomic<uint64_t> g_wn_dynasty_fast{0};
std::atomic<uint64_t> g_wn_is_neighbor_fast{0};
std::atomic<uint64_t> g_wn_cb_calls{0};
std::atomic<uint64_t> g_wn_cb_nb_skips{0};
std::atomic<uint64_t> g_wn_cb_evals{0};
std::atomic<uint64_t> g_wn_cb_mismatches{0};

GenericSlabPool g_chunk_pool{};
GenericSlabPool g_jit_pool{};
FlatTable* g_prov_tables = nullptr;
FlatTable* g_country_tables = nullptr;
AstSlot* g_ast_cache = nullptr;
CountryPtrSlot* g_country_ptr_map = nullptr;
BlockCacheSlot* g_block_cache = nullptr;
TrigCacheSlot* g_trig_cache = nullptr;
EventCacheSlot* g_event_cache = nullptr;
VarArithSlot* g_var_arith_cache = nullptr;

constexpr uint32_t kInternHashSize = 65536u;
constexpr uint32_t kInternHashMask = kInternHashSize - 1u;

struct InternHashSlot {
    uint64_t              hash;
    char                  prefix[12];
    uint16_t              len;
    uint16_t              pad_;
    std::atomic<uint32_t> var_id;
};
static_assert(sizeof(InternHashSlot) == 32, "InternHashSlot must be 32 bytes");

SRWLOCK g_intern_lock = SRWLOCK_INIT;
InternHashSlot* g_intern_table = nullptr;
InternedString* g_id_to_str = nullptr;
uint16_t* g_var_sort_rank = nullptr;
std::atomic<uint32_t> g_next_var_id{1};

std::atomic<uint64_t> g_verify_ops{0};
std::atomic<uint64_t> g_verify_mismatches{0};
uint64_t g_fallback_localvar = 0;
uint64_t g_overlay_localvar_hits = 0;
uint64_t g_overlay_localvar_misses = 0;
std::atomic<uint64_t> g_fast_localvar_exec{0};
std::atomic<uint64_t> g_flush_count{0};
std::atomic<uint64_t> g_import_count{0};
uint64_t g_fast_readmember_cnt = 0;
uint64_t g_fast_savewrite_calls = 0;
uint64_t g_fast_savewrite_vars = 0;
uint64_t g_fast_savewrite_flushes_avoided = 0;
int64_t  g_fast_savewrite_qpc = 0;
SRWLOCK  g_sorted_var_lock = SRWLOCK_INIT;
std::vector<uint16_t> g_sorted_var_ids;
std::atomic<uint32_t> g_sorted_var_gen{0};
std::atomic<uint64_t> g_bytecode_blocks_compiled{0};
std::atomic<uint64_t> g_bytecode_ops_executed{0};
std::atomic<uint64_t> g_jit_exec_calls{0};
std::atomic<uint64_t> g_vm_tier0_calls{0};
std::atomic<uint64_t> g_if_branches_compiled{0};
std::atomic<uint64_t> g_logic_flattened_ops{0};
std::atomic<uint64_t> g_trigs_compiled{0};
std::atomic<uint64_t> g_trigs_fused_executed{0};
std::atomic<uint64_t> g_trig_jit_calls{0};
std::atomic<uint64_t> g_simd_flag_checks{0};
std::atomic<uint64_t> g_div0_fast_cnt{0};
std::atomic<uint64_t> g_round_fast_cnt{0};
std::atomic<uint64_t> g_mod_fast_cnt{0};
std::atomic<uint64_t> g_export_var_fast_cnt{0};
uint64_t g_loc_var_syncs = 0;
uint64_t g_estate_coalesced = 0;
uint64_t g_estate_startup_coalesced = 0;
uint64_t g_estate_executed = 0;
uint64_t g_prov_mod_noop_skips = 0;
uint64_t g_par_rem_mod_committed = 0;
uint64_t g_par_add_mod_committed = 0;
uint64_t g_par_ctry_mut_committed = 0;
std::atomic<uint64_t> g_upd_estates_dead_skips{0};
std::atomic<uint64_t> g_upd_estates_live_noest_skips{0};
std::atomic<uint64_t> g_upd_estates_daily_fast{0};
std::atomic<uint64_t> g_upd_est_memo{0};
std::atomic<uint64_t> g_upd_est_memo_full{0};
std::atomic<uint64_t> g_upd_est_memo_split{0};
std::atomic<uint64_t> g_mut_targeted{0};
uint64_t g_prov_mod_coalesced = 0;
uint64_t g_prov_mod_flushed = 0;
uint64_t g_ctry_mod_coalesced = 0;
uint64_t g_ctry_mod_flushed = 0;
uint64_t g_while_fast_calls = 0;
uint64_t g_while_fast_iters = 0;
std::atomic<uint64_t> g_fast_has_prov_mod{0};
std::atomic<uint64_t> g_fast_has_ctry_mod{0};
std::atomic<uint64_t> g_bitset_flag_hits{0};
std::atomic<uint64_t> g_fast_event_can_trig{0};
std::atomic<uint64_t> g_fast_event_dlc_skips{0};
std::atomic<uint64_t> g_estate_isvalid_fast{0};
std::atomic<uint64_t> g_estate_isvalid_const{0};
std::atomic<uint64_t> g_estate_kswi_rejects{0};
std::atomic<uint64_t> g_pmtth_pulse_calls{0};
std::atomic<uint64_t> g_pmtth_cands_eval{0};
std::atomic<uint64_t> g_pmtth_queued{0};
std::atomic<uint64_t> g_cmtth_pulse_calls{0};
std::atomic<uint64_t> g_cmtth_cands_eval{0};
std::atomic<uint64_t> g_cmtth_queued{0};
std::atomic<uint64_t> g_cmtth_mismatches{0};
std::atomic<uint64_t> g_estpriv_empty{0};
std::atomic<uint64_t> g_estpriv_fast{0};
std::atomic<uint64_t> g_estpriv_fbk{0};
std::atomic<uint64_t> g_govref_fast{0};
std::atomic<uint64_t> g_govref_const{0};
std::atomic<uint64_t> g_valref_fast{0};
std::atomic<uint64_t> g_valref_fbk{0};
std::atomic<uint64_t> g_tsw_fast{0};
std::atomic<uint64_t> g_tsw_fbk{0};
std::atomic<uint64_t> g_tsw_coll{0};
std::atomic<uint64_t> g_diplo_cond_fast{0};
std::atomic<uint64_t> g_diplo_cond_memo{0};
std::atomic<uint64_t> g_diplo_cond_fbk{0};
std::atomic<uint64_t> g_newdiplo_fast{0};
std::atomic<uint64_t> g_newdiplo_memo{0};
std::atomic<uint64_t> g_newdiplo_fbk{0};
struct TswFbkSlot {
    uintptr_t vtbl_rva = 0;
    uint64_t  calls    = 0;
};
TswFbkSlot g_tsw_fbk_slots[16]{};
std::atomic<uint64_t> g_govname_calls{0};
std::atomic<uint64_t> g_govname_cands{0};
std::atomic<int64_t>  g_govname_qpc{0};
uint32_t g_govname_total_entries = 0;
bool g_govname_hook_installed = false;
std::atomic<uint64_t> g_disaster_calls{0};
std::atomic<uint64_t> g_disaster_cands{0};
std::atomic<int64_t>  g_disaster_qpc{0};
std::atomic<int64_t>  g_disaster_on_end_qpc{0};
std::atomic<int64_t>  g_disaster_on_monthly_qpc{0};
uint32_t g_disaster_total_entries = 0;
bool g_disaster_hook_installed = false;
std::atomic<uint64_t> g_tm_kswi_calls{0};
std::atomic<uint64_t> g_tm_kswi_cands{0};
std::atomic<uint64_t> g_tm_kswi_changes{0};
std::atomic<int64_t>  g_tm_kswi_qpc{0};
uint32_t g_tm_total_entries = 0;
std::atomic<uint64_t> g_merc_kswi_calls{0};
std::atomic<uint64_t> g_merc_kswi_cands{0};
std::atomic<uint64_t> g_merc_kswi_added{0};
std::atomic<uint64_t> g_merc_canhire_jit{0};
std::atomic<int64_t>  g_merc_kswi_qpc{0};
uint32_t g_merc_total_entries = 0;
std::atomic<uint64_t> g_semijoin_prov_hits{0};
std::atomic<uint64_t> g_semijoin_prov_geo_hits{0};
std::atomic<uint64_t> g_semijoin_allprov_hits{0};
std::atomic<uint64_t> g_semijoin_ctry_skips{0};
std::atomic<uint64_t> g_fast_if_early_false{0};
std::atomic<uint64_t> g_fast_native_trig_hits{0};
std::atomic<uint64_t> g_has_dlc_folded{0};
std::atomic<uint64_t> g_and_wrap_flattened{0};
std::atomic<uint64_t> g_scope_switch_fast{0};
std::atomic<uint64_t> g_scope_switch_eff_fast{0};
std::atomic<uint64_t> g_trig_verified{0};
std::atomic<uint64_t> g_trig_mismatches{0};
std::atomic<uint32_t> g_trig_mismatch_logged{0};

thread_local int32_t t_in_trig_verify = 0;
thread_local bool    t_force_native_trig = false;

#define HOT_INC(atom_var) do { \
    if (g_cfg.log_bench) { \
        thread_local uint32_t tl_b_ = 0; \
        if ((++tl_b_ & 255u) == 0u) (atom_var).fetch_add(256u, std::memory_order_relaxed); \
    } \
} while (0)

#define HOT_ADD(atom_var, delta) do { \
    if (g_cfg.log_bench) { \
        thread_local uint64_t tl_acc_ = 0; \
        thread_local uint32_t tl_cnt_ = 0; \
        tl_acc_ += static_cast<uint64_t>(delta); \
        if ((++tl_cnt_ & 255u) == 0u) { (atom_var).fetch_add(tl_acc_, std::memory_order_relaxed); tl_acc_ = 0; } \
    } \
} while (0)

constexpr uint32_t kMaxDirtyEstates = 256;
constexpr uint32_t kMaxDirtyCtryMods = 256;
struct DirtyProvModEntry {
    void* prov;
    bool  needs_revolt;
};
struct DirtyProvQueue {
    uint64_t dirty_bits[kMaxProvinces / 64]{};
    uint64_t revolt_bits[kMaxProvinces / 64]{};
    uint64_t snap_valid_bits[kMaxProvinces / 64]{};
    uint64_t snap_h1[kMaxProvinces]{};
    uint64_t snap_h2[kMaxProvinces]{};
    uint32_t snap_cnt[kMaxProvinces]{};
    void*    provs[kMaxProvinces]{};
    uint16_t pids[kMaxProvinces]{};
};
struct DirtyCtryModEntry {
    uint64_t country;
    uint64_t src_file;
    uint64_t snap_h1;
    uint64_t snap_h2;
    uint32_t snap_cnt;
    uint8_t  flag_r8;
    uint8_t  mask;
    uint8_t  mod_eff_flags;
    uint8_t  snap_valid;
};
thread_local int32_t  t_estate_batch_depth = 0;
thread_local bool     t_flushing_estates = false;
thread_local uint64_t t_dirty_estates[kMaxDirtyEstates]{};
thread_local uint32_t t_dirty_estate_cnt = 0;
thread_local DirtyProvQueue* t_dirty_prov_q = nullptr;
thread_local uint32_t t_dirty_prov_mod_cnt = 0;
thread_local DirtyCtryModEntry t_dirty_ctry_mods[kMaxDirtyCtryMods]{};
thread_local uint32_t t_dirty_ctry_mod_cnt = 0;
thread_local int32_t  t_in_ctry_mod_eff = 0;
thread_local uint8_t  t_cur_ctry_mod_bits = 0x3u;
thread_local int32_t  t_bypass_flat_vars = 0;
thread_local int16_t  t_bypass_cids[64] = {};
thread_local uint32_t t_bypass_cid_cnt = 0;
__forceinline bool AnyFlatBypass() noexcept {
    return (t_bypass_flat_vars > 0) || (t_bypass_cid_cnt > 0u);
}
thread_local int32_t  t_in_isolated_scope = 0;
thread_local bool     t_in_jan2_day = false;
thread_local bool     t_in_parallel_worker = false;

__forceinline DirtyProvQueue* GetDirtyProvQueue() {
    if (!t_dirty_prov_q) t_dirty_prov_q = new DirtyProvQueue();
    return t_dirty_prov_q;
}

struct ParallelTierStat {
    uint64_t calls = 0;
    uint64_t iters = 0;
    uint64_t ops   = 0;
    int64_t  qpc   = 0;
    uint64_t jan2_calls = 0;
    uint64_t jan2_iters = 0;
    uint64_t jan2_ops   = 0;
    int64_t  jan2_qpc   = 0;
};
struct BlockerSlot {
    uintptr_t key = 0;
    uint64_t  calls = 0;
    uint64_t  iters = 0;
    int64_t   qpc   = 0;
    int64_t   jan2_qpc = 0;
};
ParallelTierStat g_par_census[5]{};
constexpr uint32_t kMaxBlockerSlots = 64;
BlockerSlot g_par_blockers[kMaxBlockerSlots]{};

struct OuterRegionStat {
    uint64_t calls = 0;
    uint64_t disjoint_calls = 0;
    uint64_t iters = 0;
    int64_t  qpc   = 0;
    uint64_t jan2_calls = 0;
    uint64_t jan2_disjoint = 0;
    uint64_t jan2_iters = 0;
    int64_t  jan2_qpc   = 0;
};
OuterRegionStat g_oreg_stats[3]{};
BlockerSlot g_oreg_blockers[kMaxBlockerSlots]{};

__forceinline bool HasAnyDirtyBatch() {
    return (t_dirty_estate_cnt | t_dirty_prov_mod_cnt | t_dirty_ctry_mod_cnt) != 0;
}

std::atomic<int64_t> g_xray_daily_sub_qpc{0};
std::atomic<int64_t> g_xray_monthly_sub_qpc{0};
std::atomic<int64_t> g_xray_calc_mod_qpc{0};
std::atomic<int64_t> g_xray_calc_mod_startup_qpc{0};
std::atomic<uint64_t> g_xray_calc_mod_calls{0};
std::atomic<uint64_t> g_xray_calc_mod_startup_calls{0};

constexpr uint32_t kMaxCalcModCallers = 128;
struct CalcModCallerSlot {
    std::atomic<uintptr_t> key{0};
    uintptr_t src_ptr = 0;
    uint8_t   flag_r8 = 0;
    uint64_t  calls = 0;
    int64_t   qpc = 0;
    uint64_t  startup_calls = 0;
    int64_t   startup_qpc = 0;
};
CalcModCallerSlot g_calcmod_callers[kMaxCalcModCallers]{};

struct BenchCum {
    uint64_t days = 0;
    double total_ms = 0.0;
    double jan1_ms = 0.0; uint64_t jan1_n = 0;
    double jan2_ms = 0.0; uint64_t jan2_n = 0;
    double feb1_ms = 0.0; uint64_t feb1_n = 0;
    double month1_ms = 0.0; uint64_t month1_n = 0;
    double other_ms = 0.0; uint64_t other_n = 0;
};
BenchCum g_bench{};
bool g_csv_hdr = false;

using Fn4 = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
using FnGetVar = int32_t*(__fastcall*)(void* cv, int32_t* out, const eu4::MsvcString* name);
using FnSetVar = void(__fastcall*)(void* cv, const eu4::MsvcString* name, const int32_t* val);
using FnHasVar = bool(__fastcall*)(void* cv, const eu4::MsvcString* name);
using FnGetFromScope = int32_t*(__fastcall*)(int32_t* out, void* scope, const eu4::MsvcString* name);
using FnEffExec = void(__fastcall*)(void* eff, void* scope, uint64_t a3, uint64_t a4);
using FnTrigEval = bool(__fastcall*)(void* trig, void* scope, uint64_t a3, uint64_t a4);
using FnGetSrcProv = int32_t(__fastcall*)(void* obj, void* scope);
using FnGetSrcCountry = uint64_t*(__fastcall*)(void* obj, uint64_t* out_tag, void* scope);
using FnEffResolveET = const uint8_t*(__fastcall*)(void* eff, void* scope);
using FnReadFixed = bool(__fastcall*)(void* token, int32_t* out_val);
using FnReadError = void(__fastcall*)(void* reader);
using FnProvAddTempMod = void(__fastcall*)(void* prov, void* mod_def, int32_t dur, uint64_t zero, uint8_t hidden);
using FnProvRemTempMod = void(__fastcall*)(void* prov, void* mod_def);
using FnProvCalcRevolt = void(__fastcall*)(void* prov, uint64_t zero, uint8_t flag1);
using FnProvCalcMod = void(__fastcall*)(void* prov);
using FnModIsValid = bool(__fastcall*)(void* mod_def);
using FnCheckDlcFlag = bool(__fastcall*)(const uint8_t* global_dlc_byte);
using FnResolveTargetScope = void(__fastcall*)(void* out_scope, void* src_scope, void* target_desc);
using FnScopeCtor3 = void(__fastcall*)(void* dst_scope, void* zero, void* parent_scope);
using FnScopeDtor = void(__fastcall*)(void* scope);
using FnGetPtr0 = void*(__fastcall*)();
using FnGetPtr1 = void*(__fastcall*)(void* obj);
using FnGetI32Ptr1 = int32_t(__fastcall*)(void* obj);
using FnGetPtr2 = void*(__fastcall*)(void* a, void* b);
using FnGovNoEstates = bool(__fastcall*)(void* obj, uint64_t zero);
using FnEstateIsValid = bool(__fastcall*)(void* estate, uint64_t tag);
using FnEstateUpdatePriv = void(__fastcall*)(void* estate_inst, uint64_t tag, uint8_t flag_r8);
using FnBool1 = bool(__fastcall*)(void* obj);
using FnBool2Ptr = bool(__fastcall*)(void* a, void* b);
using FnBool2I32 = bool(__fastcall*)(void* a, int32_t b);
using FnGetDateYear = int32_t(__fastcall*)(const void* date_ptr);
using FnCtryGetTolCore = int32_t*(__fastcall*)(void* ctry, int32_t* out, void* cmod, void* relig);
using FnExportEval = bool(__fastcall*)(void* eff, void* scope, int32_t* out_val);

Fn4 g_orig_daily_update = nullptr;
Fn4 g_orig_daily_sub = nullptr;
Fn4 g_orig_monthly_sub = nullptr;
Fn4 g_orig_country_calc_mod = nullptr;
Fn4 g_orig_recalc_estate = nullptr;
Fn4 g_orig_ctry_34d160 = nullptr;
Fn4 g_orig_ctry_34dea0 = nullptr;
Fn4 g_orig_ctry_2e1670 = nullptr;
Fn4 g_orig_loc_resolve = nullptr;
Fn4 g_orig_flags_set = nullptr;
Fn4 g_orig_flags_clear = nullptr;
Fn4 g_orig_flags_clear_all = nullptr;
Fn4 g_orig_flags_read_member = nullptr;
FnGetVar g_orig_get_var = nullptr;
FnSetVar g_orig_set_var = nullptr;
FnHasVar g_orig_has_var = nullptr;
FnGetFromScope g_orig_get_from_scope = nullptr;
FnEffExec g_orig_set_var_eff = nullptr;
FnEffExec g_orig_change_var_eff = nullptr;
FnEffExec g_orig_sub_var_eff = nullptr;
FnEffExec g_orig_mul_var_eff = nullptr;
FnEffExec g_orig_div_var_eff = nullptr;
FnEffExec g_orig_round_var_eff = nullptr;
FnEffExec g_orig_sqrt_var_eff = nullptr;
FnEffExec g_orig_mod_var_eff = nullptr;
FnEffExec g_orig_export_var_eff = nullptr;
FnTrigEval g_orig_check_trig = nullptr;
FnTrigEval g_orig_iseq_trig = nullptr;
FnTrigEval g_orig_var_arith_trig = nullptr;
FnTrigEval g_orig_has_prov_flag = nullptr;
FnTrigEval g_orig_has_ctry_flag = nullptr;
Fn4 g_orig_write_members = nullptr;
Fn4 g_orig_prov_write_members = nullptr;
Fn4 g_orig_country_write_members = nullptr;
Fn4 g_orig_read_member = nullptr;
Fn4 g_orig_prov_reset = nullptr;
Fn4 g_orig_country_reset = nullptr;
Fn4 g_orig_map_clear = nullptr;
Fn4 g_orig_mut1 = nullptr;
Fn4 g_orig_mut2 = nullptr;
Fn4 g_orig_mut3 = nullptr;
Fn4 g_orig_mut4 = nullptr;
Fn4 g_orig_change_tags = nullptr;
FnEffExec g_orig_compound_eff = nullptr;
FnEffExec g_orig_if_eff = nullptr;
FnEffExec g_orig_while_eff = nullptr;
FnEffExec g_orig_add_prov_mod = nullptr;
FnEffExec g_orig_rem_prov_mod = nullptr;
FnEffExec g_orig_change_base_dev = nullptr;
FnEffExec g_orig_every_country = nullptr;
FnEffExec g_orig_add_ctry_mod = nullptr;
FnEffExec g_orig_rem_ctry_mod = nullptr;
FnEffExec g_orig_set_ctry_flag = nullptr;
FnEffExec g_orig_clr_ctry_flag = nullptr;
FnTrigEval g_orig_and_trig = nullptr;
FnTrigEval g_orig_or_trig = nullptr;
FnTrigEval g_orig_not_trig = nullptr;
FnTrigEval g_orig_has_prov_mod = nullptr;
FnTrigEval g_orig_has_ctry_mod = nullptr;
FnTrigEval g_orig_and_bool_wrap = nullptr;
FnTrigEval g_orig_scope_switch_trig = nullptr;
FnEffExec  g_orig_scope_switch_eff  = nullptr;
FnEffExec  g_orig_trig_switch       = nullptr;
FnTrigEval g_orig_event_can_trigger = nullptr;
using FnDailyProvTbb1 = void(__fastcall*)(void* prov, const int32_t* rand_table);
using FnCalcMtthChance = int32_t(__fastcall*)(void* ev, void* scope, uint8_t pulse);
using FnOpNewArr = void*(__fastcall*)(size_t bytes);
using FnCArrayRealloc = void(__fastcall*)(void* arr, void* new_mem, int32_t new_cap);
FnDailyProvTbb1  g_orig_daily_prov_tbb1 = nullptr;
FnDailyProvTbb1  g_orig_ctry_check_rand_ev = nullptr;
FnGetDateYear    g_fn_get_date_doy      = nullptr;
const uint8_t*   g_pmtth_pulse_ptr      = nullptr;
FnGetPtr0        g_fn_get_event_mgr     = nullptr;
FnCalcMtthChance g_fn_calc_mtth_chance  = nullptr;
FnOpNewArr       g_fn_op_new_arr        = nullptr;
FnCArrayRealloc  g_fn_carray_realloc    = nullptr;
bool             g_pmtth_hook_installed = false;
bool             g_cmtth_hook_installed = false;
using FnCtryAddModList = void(__fastcall*)(void* ctry, void* active_mod, uint8_t flag);
FnCtryAddModList g_orig_ctry_add_mod_list = nullptr;
bool             g_ctry_mod_bloom_hook_installed = false;
bool             g_upd_trig_mods_installed = false;
using FnTokenToStr = const eu4::MsvcString*(__fastcall*)(int32_t);
FnTokenToStr     g_fn_token_to_str = nullptr;
FnEstateIsValid g_orig_estate_is_valid = nullptr;
FnEstateUpdatePriv g_orig_estate_update_priv = nullptr;
using FnCtryUpdEstates = void(__fastcall*)(void* ctry, uint8_t a2, uint8_t a3);
FnCtryUpdEstates g_orig_ctry_upd_estates = nullptr;
FnEstateIsValid g_orig_govref_is_pot = nullptr;
FnEstateIsValid g_orig_govref_is_valid = nullptr;
using FnValidateReforms = void(__fastcall*)(void*, uint64_t, uint8_t, uint8_t);
using FnUpdateTrigMods = void(__fastcall*)(void* ctry, uint8_t flag);
FnUpdateTrigMods g_orig_upd_trig_mods = nullptr;
using FnMercCanHire = bool(__fastcall*)(void* tmpl, uint64_t tag, void* tooltip_out);
FnMercCanHire g_orig_merc_can_hire = nullptr;
using FnAddAvailMercs = void(__fastcall*)(void* ctx, void* arr);
FnAddAvailMercs g_orig_add_avail_mercs = nullptr;
FnTrigEval g_orig_any_province_trig = nullptr;
using FnAllProvCount = void(__fastcall*)(void* trig, void* parent_scope, int32_t* out_matched, int32_t* out_total);
FnAllProvCount g_orig_all_prov_count = nullptr;
FnTrigEval g_orig_any_country_trig = nullptr;
FnTrigEval g_orig_any_known_ctry_trig = nullptr;
FnEstateIsValid g_orig_trigmod_eval = nullptr;
std::atomic<uint64_t> g_trigmod_fast{0};
std::atomic<uint64_t> g_trigmod_memo{0};
std::atomic<uint64_t> g_trigmod_fbk{0};
FnValidateReforms g_orig_validate_reforms = nullptr;
using FnUpdateDisasters = void(__fastcall*)(void*);
FnUpdateDisasters g_orig_update_disasters = nullptr;
using FnDiploCond = bool(__fastcall*)(void*, void*);
FnDiploCond g_orig_diplo_cond = nullptr;
using FnNewDiplo3 = bool(__fastcall*)(void*, uint64_t, uint64_t);
using FnNewDiplo4 = bool(__fastcall*)(void*, uint64_t, uint64_t, void*);
FnNewDiplo3 g_orig_newdiplo_vis = nullptr;
FnNewDiplo4 g_orig_newdiplo_all = nullptr;
FnNewDiplo3 g_orig_newdiplo_ai  = nullptr;
FnGetPtr0 g_fn_get_def_gov = nullptr;
FnGetPtr0 g_fn_get_fb_gov = nullptr;
FnGovNoEstates g_fn_gov_no_estates = nullptr;
FnGetPtr0 g_fn_get_all_gov_names = nullptr;
FnGetI32Ptr1 g_fn_get_gov_cat = nullptr;
FnGetPtr2 g_fn_resolve_relig = nullptr;
FnGetPtr2 g_fn_resolve_relig_grp = nullptr;
FnGetPtr2 g_fn_resolve_cult = nullptr;
FnGetPtr2 g_fn_resolve_cult_grp = nullptr;

FnGetSrcProv g_fn_eff_src_prov = nullptr;
FnGetSrcCountry g_fn_eff_src_country = nullptr;
FnEffResolveET g_fn_eff_resolve_et = nullptr;
FnTrigEval g_fn_orig_trig_culture = nullptr;
FnEffExec g_orig_rem_bldg_eff = nullptr;
FnGetSrcProv g_fn_trig_src_prov = nullptr;
FnGetSrcCountry g_fn_trig_src_country = nullptr;
FnReadFixed g_fn_read_fixed = nullptr;
FnReadError g_fn_read_error = nullptr;
FnProvAddTempMod g_fn_prov_add_mod = nullptr;
FnProvRemTempMod g_fn_prov_rem_mod = nullptr;
FnProvCalcRevolt g_fn_prov_calc_revolt = nullptr;
FnProvCalcMod g_fn_prov_calc_mod = nullptr;
FnCheckDlcFlag g_fn_check_dlc = nullptr;
FnResolveTargetScope g_fn_resolve_target_scope = nullptr;
FnScopeCtor3 g_fn_cscope_ctor = nullptr;
FnScopeDtor g_fn_cscope_dtor = nullptr;
FnGetPtr1 g_fn_get_country_gov = nullptr;
FnBool1 g_fn_ctry_uses_doom = nullptr;
FnBool1 g_fn_gov_check_7ac920 = nullptr;
FnGetPtr1 g_fn_get_overlord = nullptr;
FnBool2Ptr g_fn_gov_attr_7b1a80 = nullptr;
FnBool2I32 g_fn_gov_ref_7a6020 = nullptr;
FnBool2I32 g_fn_gov_ref_7a6650 = nullptr;
FnTrigEval g_fn_has_dlc_eval = nullptr;
FnTrigEval g_fn_orig_gov_ref = nullptr;
FnTrigEval g_fn_orig_gov_attr = nullptr;
FnTrigEval g_fn_orig_gov_flag = nullptr;
FnTrigEval g_fn_orig_government = nullptr;
FnTrigEval g_fn_orig_subj_of_type = nullptr;
FnTrigEval g_fn_orig_subj_of_type1 = nullptr;
FnTrigEval g_fn_orig_overlord_b = nullptr;
FnTrigEval g_fn_orig_ctry_int = nullptr;
FnTrigEval g_fn_orig_prov_ptr = nullptr;
FnGetDateYear g_fn_get_date_year = nullptr;
FnTrigEval g_fn_orig_is_year = nullptr;
FnTrigEval g_fn_orig_ai = nullptr;
FnTrigEval g_fn_orig_is_at_war = nullptr;
FnTrigEval g_fn_orig_is_subj = nullptr;
FnTrigEval g_fn_orig_has_glob_flag = nullptr;
FnCtryGetTolCore g_fn_ctry_get_tol_3003b0 = nullptr;
FnTrigEval g_fn_orig_relig_tol = nullptr;
FnTrigEval g_fn_orig_is_capital = nullptr;
FnTrigEval g_fn_orig_is_city_raw = nullptr;
FnTrigEval g_fn_orig_is_colony = nullptr;
FnTrigEval g_fn_orig_prov958_bit6 = nullptr;
FnTrigEval g_fn_orig_prov_bit3 = nullptr;
FnTrigEval g_fn_orig_prov_ptr550 = nullptr;
FnTrigEval g_fn_orig_prov_ptr388 = nullptr;
FnTrigEval g_fn_orig_has_building = nullptr;
FnTrigEval g_fn_orig_prov_id = nullptr;
FnTrigEval g_fn_orig_exists_tag = nullptr;
FnTrigEval g_fn_orig_inst_prog = nullptr;
FnTrigEval g_fn_orig_had_pflag = nullptr;
FnTrigEval g_fn_orig_area = nullptr;
FnTrigEval g_fn_orig_num_of_cities = nullptr;
FnTrigEval g_fn_orig_has_any_dis = nullptr;
FnTrigEval g_fn_orig_is_eoc = nullptr;
FnTrigEval g_fn_orig_current_age = nullptr;
FnTrigEval g_fn_orig_continent = nullptr;
FnGetPtr2  g_fn_lookup_continent = nullptr;
FnGetPtr2  g_fn_lookup_region    = nullptr;
FnGetPtr2  g_fn_find_region      = nullptr;
using FnProvGetFlagDate = int32_t*(__fastcall*)(const void* prov, int32_t* out_date, uint16_t fid);
FnProvGetFlagDate g_fn_prov_get_flag_date = nullptr;
FnGetPtr2         g_fn_lookup_area        = nullptr;
using FnGetProvData9AA80 = const uint8_t*(__fastcall*)(void* mgr, int64_t pid);
FnGetProvData9AA80 g_fn_get_prov_data_9aa80 = nullptr;
using FnCtryD18Query = void(__fastcall*)(const void* d18_list, int32_t* out_val, int32_t kind, uint64_t tag_filter);
FnCtryD18Query g_fn_ctry_d18_query = nullptr;
FnExportEval g_fn_export_eval1 = nullptr;
FnExportEval g_fn_export_eval2 = nullptr;
alignas(64) uint8_t g_empty_cmod[0xD0]{};

void LogLine(const char* path, const char* line) {
    eng::log::AppendLinePath(path, line);
}

void ReportMismatch(const char* where, const char* var_name, int32_t flat_v, int32_t native_v, uintptr_t cv) {
    uint64_t n = g_verify_mismatches.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 100) {
        char buf[320];
        sprintf_s(buf, "[MISMATCH #%llu] %s var='%s' flat=%d native=%d cv=0x%llX",
                  static_cast<unsigned long long>(n), where, var_name ? var_name : "?",
                  flat_v, native_v, static_cast<unsigned long long>(cv));
        LogLine(g_cfg.verify_log_path, buf);
    }
}

__forceinline int32_t FastGetLocalVarDepth() {
    const auto* tbl = *reinterpret_cast<const uint64_t* const*>(g_eu4_base + eu4::RVA_g_LocalVarDepth + 8);
    if (!tbl) return 0;
    thread_local const uint64_t* tl_tbl = nullptr;
    thread_local const int32_t*  tl_ptr = nullptr;
    if (tbl == tl_tbl && tl_ptr) return *tl_ptr;

    uint32_t tid = __readgsdword(0x48);
    uint64_t hash = static_cast<uint64_t>(tid) * 0x9e3779b97f4a7c15ULL;
    const uint64_t* cur = tbl;
    while (cur) {
        uint64_t log2_sz = cur[1];
        uint64_t mask = (1ULL << log2_sz) - 1ULL;
        uint64_t idx = hash >> (64 - log2_sz);
        for (;;) {
            const auto* ent = reinterpret_cast<const uint8_t*>(cur) + ((idx + 1) << 4);
            uint32_t key = *reinterpret_cast<const uint32_t*>(ent);
            if (key == 0) break;
            if (key == tid) {
                const int32_t* val_ptr = *reinterpret_cast<const int32_t* const*>(ent + 8);
                if (val_ptr) {
                    tl_tbl = tbl;
                    tl_ptr = val_ptr;
                    return *val_ptr;
                }
                return 0;
            }
            idx = (idx + 1) & mask;
        }
        cur = reinterpret_cast<const uint64_t*>(cur[0]);
    }
    return 0;
}

__forceinline const uint8_t* FastGetLocalVarMap() {
    const auto* tbl = *reinterpret_cast<const uint64_t* const*>(g_eu4_base + eu4::RVA_g_LocalVarMap + 8);
    if (!tbl) return nullptr;
    thread_local const uint64_t* tl_tbl = nullptr;
    thread_local const uint8_t*  tl_map = nullptr;
    if (tbl == tl_tbl && tl_map) return tl_map;

    uint32_t tid = __readgsdword(0x48);
    uint64_t hash = static_cast<uint64_t>(tid) * 0x9e3779b97f4a7c15ULL;
    const uint64_t* cur = tbl;
    while (cur) {
        uint64_t log2_sz = cur[1];
        uint64_t mask = (1ULL << log2_sz) - 1ULL;
        uint64_t idx = hash >> (64 - log2_sz);
        for (;;) {
            const auto* ent = reinterpret_cast<const uint8_t*>(cur) + ((idx + 1) << 4);
            uint32_t key = *reinterpret_cast<const uint32_t*>(ent);
            if (key == 0) break;
            if (key == tid) {
                const uint8_t* mp = *reinterpret_cast<const uint8_t* const*>(ent + 8);
                if (mp) {
                    tl_tbl = tbl;
                    tl_map = mp;
                }
                return mp;
            }
            idx = (idx + 1) & mask;
        }
        cur = reinterpret_cast<const uint64_t*>(cur[0]);
    }
    return nullptr;
}

thread_local uint64_t t_isolated_lmap_entry_sz = 0;

__forceinline bool HasActiveLocalVars() {
    if (t_in_isolated_scope > 0) {
        const uint8_t* lmap = FastGetLocalVarMap();
        return (lmap != nullptr && *reinterpret_cast<const uint64_t*>(lmap + 0x10) > t_isolated_lmap_entry_sz);
    }
    if (FastGetLocalVarDepth() <= 0) return false;
    const uint8_t* lmap = FastGetLocalVarMap();
    return (lmap != nullptr && *reinterpret_cast<const uint64_t*>(lmap + 0x10) != 0);
}

struct IsolatedScopeGuard {
    uint64_t prev_sz;
    IsolatedScopeGuard() : prev_sz(t_isolated_lmap_entry_sz) {
        if (t_in_isolated_scope == 0) {
            const uint8_t* lm = FastGetLocalVarMap();
            t_isolated_lmap_entry_sz = lm ? *reinterpret_cast<const uint64_t*>(lm + 0x10) : 0ULL;
        }
        ++t_in_isolated_scope;
    }
    ~IsolatedScopeGuard() {
        --t_in_isolated_scope;
        t_isolated_lmap_entry_sz = prev_sz;
    }
};

std::atomic<uint32_t> g_parallel_active_cnt{0};

__forceinline bool SimdScanU16Array(const uint16_t* beg, const uint16_t* end, uint16_t flag_id) {
    if (!beg || beg >= end) return false;
    ptrdiff_t n = end - beg;
    if (n >= 16 && algo::bitset_simd::HasVarSimdAvx2()) {
        return algo::bitset_simd::ScanU16ArrayAvx2(beg, end, flag_id);
    }
    if (n >= 8) {
        __m128i needle = _mm_set1_epi16(static_cast<short>(flag_id));
        const uint16_t* p = beg;
        const uint16_t* vec_end = beg + (n & ~ptrdiff_t(7));
        for (; p < vec_end; p += 8) {
            __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            if (_mm_movemask_epi8(_mm_cmpeq_epi16(v, needle)) != 0) return true;
        }
        for (; p < end; ++p) {
            if (*p == flag_id) return true;
        }
        return false;
    }
    for (const uint16_t* p = beg; p < end; ++p) {
        if (*p == flag_id) return true;
    }
    return false;
}

__forceinline bool CheckProvFlagSimd(int32_t pid, uint16_t flag_id) {
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return false;
    const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
    const auto* b1 = *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags1);
    const auto* e1 = *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags1 + 8);
    if (SimdScanU16Array(b1, e1, flag_id)) return true;
    const auto* b2 = *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags2);
    const auto* e2 = *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags2 + 8);
    return SimdScanU16Array(b2, e2, flag_id);
}

__forceinline bool CheckCountryFlagSimd(int16_t cid, uint16_t flag_id) {
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) return false;
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return false;
    int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (cnt <= 0 || cid >= cnt) return false;
    const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!arr || !arr[cid]) return false;
    const auto* country = reinterpret_cast<const uint8_t*>(arr[cid]);
    const auto* b1 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags1);
    const auto* e1 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags1 + 8);
    if (SimdScanU16Array(b1, e1, flag_id)) return true;
    const auto* b2 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags2);
    const auto* e2 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags2 + 8);
    return SimdScanU16Array(b2, e2, flag_id);
}

std::atomic<uint32_t>        g_prov_flag_idx_gen{1};
std::atomic<ProvFlagBitset*> g_prov_flag_bitsets[65536]{};
std::atomic<uint16_t>        g_prov_flag_hot_cnt[65536]{};
std::atomic<uint64_t>        g_prov_flag_index_builds{0};
std::atomic<uint64_t>        g_prov_flag_index_self_heals{0};
SRWLOCK                      g_prov_flag_build_lock = SRWLOCK_INIT;
std::vector<ProvFlagBitset*> g_retired_prov_bitsets;

SRWLOCK                      g_prov_pid_map_lock = SRWLOCK_INIT;
std::atomic<uint32_t>        g_prov_pid_map_gen{0};
int16_t                      g_prov_pid_to_allprov_idx[kMaxAllProvBits];
int32_t                      g_prov_cached_allprov_cnt = 0;

void EnsureProvPidMapBuilt(uint8_t* const* all_provs, int32_t prov_cnt, uint32_t gen) {
    if (g_prov_pid_map_gen.load(std::memory_order_acquire) == gen) return;
    AcquireSRWLockExclusive(&g_prov_pid_map_lock);
    if (g_prov_pid_map_gen.load(std::memory_order_relaxed) != gen) {
        memset(g_prov_pid_to_allprov_idx, 0xFF, sizeof(g_prov_pid_to_allprov_idx));
        const int32_t lim = (prov_cnt > static_cast<int32_t>(kMaxAllProvBits))
                                ? static_cast<int32_t>(kMaxAllProvBits) : prov_cnt;
        for (int32_t i = 0; i < lim; ++i) {
            uint8_t* p = all_provs[i];
            if (!p) continue;
            int32_t pid = *reinterpret_cast<const int32_t*>(p + 0x20);
            if (pid > 0 && pid < static_cast<int32_t>(kMaxAllProvBits)) {
                g_prov_pid_to_allprov_idx[pid] = static_cast<int16_t>(i);
            }
        }
        g_prov_cached_allprov_cnt = lim;
        g_prov_pid_map_gen.store(gen, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_prov_pid_map_lock);
}

ProvFlagBitset* GetOrBuildProvFlagBitsetImpl(uint16_t flag_id, uint8_t* const* all_provs, int32_t prov_cnt) {
    uint32_t gen = g_prov_flag_idx_gen.load(std::memory_order_acquire);
    EnsureProvPidMapBuilt(all_provs, prov_cnt, gen);

    ProvFlagBitset* bs = g_prov_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (bs && bs->valid_gen.load(std::memory_order_acquire) == gen) {
        return bs;
    }

    AcquireSRWLockExclusive(&g_prov_flag_build_lock);
    gen = g_prov_flag_idx_gen.load(std::memory_order_acquire);
    EnsureProvPidMapBuilt(all_provs, prov_cnt, gen);
    bs = g_prov_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (bs && bs->valid_gen.load(std::memory_order_acquire) == gen) {
        ReleaseSRWLockExclusive(&g_prov_flag_build_lock);
        return bs;
    }

    // Never mutate an existing ProvFlagBitset in-place while readers might exist — publish fresh atomically!
    auto* fresh = new ProvFlagBitset();
    const int32_t lim = (prov_cnt > static_cast<int32_t>(kMaxAllProvBits))
                            ? static_cast<int32_t>(kMaxAllProvBits) : prov_cnt;
    const uint32_t nwords = static_cast<uint32_t>((lim + 63) >> 6);
    for (int32_t i = 0; i < lim; ++i) {
        uint8_t* p = all_provs[i];
        if (!p) continue;
        int32_t pid = *reinterpret_cast<const int32_t*>(p + 0x20);
        if (pid > 0 && CheckProvFlagSimd(pid, flag_id)) {
            fresh->words[static_cast<uint32_t>(i) >> 6].fetch_or(1ULL << (i & 63), std::memory_order_relaxed);
        }
    }
    fresh->word_cnt.store(nwords, std::memory_order_relaxed);
    fresh->valid_gen.store(gen, std::memory_order_release);
    ProvFlagBitset* old_bs = g_prov_flag_bitsets[flag_id].exchange(fresh, std::memory_order_acq_rel);
    if (old_bs) {
        g_retired_prov_bitsets.push_back(old_bs);
        if (g_retired_prov_bitsets.size() > 256u) {
            delete g_retired_prov_bitsets.front();
            g_retired_prov_bitsets.erase(g_retired_prov_bitsets.begin());
        }
    }
    g_prov_flag_index_builds.fetch_add(1u, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_prov_flag_build_lock);
    return fresh;
}

bool TryQueryProvFlagBitsetImpl(int32_t pid, uint16_t flag_id, bool& out_has_flag) {
    if (!g_flag_hooks_installed || g_cfg.verify_mode || !g_eu4_base ||
        pid <= 0 || pid >= static_cast<int32_t>(kMaxAllProvBits)) {
        return false;
    }
    const uint32_t gen = g_prov_flag_idx_gen.load(std::memory_order_acquire);
    ProvFlagBitset* bs = g_prov_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (!bs || bs->valid_gen.load(std::memory_order_acquire) != gen) {
        if (IsParallelPoolActive()) return false;
        const uint32_t hc = g_prov_flag_hot_cnt[flag_id].fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (hc >= 64u) {
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            if (gs) {
                auto* all_provs = *reinterpret_cast<uint8_t* const* const*>(gs + eu4::OFF_GameState_AllProvs);
                int32_t prov_cnt = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_AllProvCnt);
                if (all_provs && prov_cnt > 0 && prov_cnt <= static_cast<int32_t>(kMaxAllProvBits)) {
                    bs = GetOrBuildProvFlagBitsetImpl(flag_id, all_provs, prov_cnt);
                }
            }
        }
        if (!bs || bs->valid_gen.load(std::memory_order_acquire) != gen) return false;
    }
    if (g_prov_pid_map_gen.load(std::memory_order_acquire) != gen) return false;
    const int16_t idx = g_prov_pid_to_allprov_idx[pid];
    if (idx < 0 || idx >= static_cast<int32_t>(kMaxAllProvBits)) return false;
    const uint64_t bit = 1ULL << (idx & 63);
    bool res = (bs->words[static_cast<uint32_t>(idx) >> 6].load(std::memory_order_relaxed) & bit) != 0ULL;
    thread_local uint32_t tl_prov_bs_verify = 0u;
    if (!IsParallelPoolActive() && (++tl_prov_bs_verify & 16383u) == 0u) {
        const bool real = CheckProvFlagSimd(pid, flag_id);
        if (real != res) {
            if (real) bs->words[static_cast<uint32_t>(idx) >> 6].fetch_or(bit, std::memory_order_relaxed);
            else      bs->words[static_cast<uint32_t>(idx) >> 6].fetch_and(~bit, std::memory_order_relaxed);
            g_prov_flag_index_self_heals.fetch_add(1u, std::memory_order_relaxed);
            res = real;
        }
    }
    out_has_flag = res;
    return true;
}

bool __fastcall JitProvFlagCb(void* scope, uint16_t flag_id) {
    HOT_INC(g_simd_flag_checks);
    if (eu4_xray::IsDeepXRayEnabled()) eu4_xray::RecordFeb1Flag(eu4_xray::FSRC_JIT_PROV, flag_id);
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    bool bres = false;
    if (TryQueryProvFlagBitsetImpl(pid, flag_id, bres)) {
        HOT_INC(g_bitset_flag_hits);
        return bres;
    }
    return CheckProvFlagSimd(pid, flag_id);
}

struct CountryFlagBitset {
    std::atomic<uint32_t> valid_gen{0};
    std::atomic<uint64_t> words[kMaxCountries / 64]{};
};
std::atomic<CountryFlagBitset*> g_ctry_flag_bitsets[65536]{};
std::atomic<uint32_t>           g_ctry_flag_hot_cnt[65536]{};
std::atomic<uint32_t>           g_ctry_flag_idx_gen{1};
SRWLOCK                         g_ctry_flag_build_lock = SRWLOCK_INIT;
std::vector<CountryFlagBitset*> g_retired_ctry_bitsets;
alignas(64) std::atomic<uint64_t> g_wn_cflag_inc_updates{0};
alignas(64) std::atomic<uint64_t> g_wn_cflag_rebuilds{0};

// Power-of-2 open-addressed hash table mapping CCountry CFlags* (+0x270 / +0x2F0) -> cid
// 16384 slots keeps load factor <= 46% even on 3,800-country mods (2 CFlags pointers per country).
constexpr uint32_t kCtryFlagsMapSz = 16384u;
struct CtryFlagsMapEntry {
    uintptr_t ptr = 0;
    int16_t   cid = -1;
};
struct CtryFlagsPtrTable {
    uintptr_t         arr_base = 0;
    int32_t           arr_cnt  = 0;
    uint32_t          idx_gen  = 0;
    CtryFlagsMapEntry slots[kCtryFlagsMapSz]{};
};
std::atomic<CtryFlagsPtrTable*> g_ctry_flags_ptr_tbl{nullptr};
SRWLOCK                         g_ctry_flags_ptr_lock = SRWLOCK_INIT;
std::vector<CtryFlagsPtrTable*> g_retired_cflag_ptr_tbls;

CtryFlagsPtrTable* GetOrBuildCtryFlagsPtrTable() noexcept {
    if (!g_eu4_base) return nullptr;
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return nullptr;
    const int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu);
    const auto* arr   = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!arr || cnt <= 0 || cnt > 3800) return nullptr;
    const uintptr_t arr_u = reinterpret_cast<uintptr_t>(arr);
    const uint32_t  gen   = g_ctry_flag_idx_gen.load(std::memory_order_acquire);

    CtryFlagsPtrTable* cur = g_ctry_flags_ptr_tbl.load(std::memory_order_acquire);
    if (cur && cur->arr_base == arr_u && cur->arr_cnt == cnt && cur->idx_gen == gen) {
        return cur;
    }
    if (IsParallelPoolActive()) return nullptr;

    AcquireSRWLockExclusive(&g_ctry_flags_ptr_lock);
    cur = g_ctry_flags_ptr_tbl.load(std::memory_order_acquire);
    if (cur && cur->arr_base == arr_u && cur->arr_cnt == cnt && cur->idx_gen == gen) {
        ReleaseSRWLockExclusive(&g_ctry_flags_ptr_lock);
        return cur;
    }
    auto* fresh = new CtryFlagsPtrTable();
    fresh->arr_base = arr_u;
    fresh->arr_cnt  = cnt;
    fresh->idx_gen  = gen;
    auto insert_ptr = [&](uintptr_t p, int16_t cid) {
        uint32_t idx = static_cast<uint32_t>((p >> 4) * 0x9E3779B1u) & (kCtryFlagsMapSz - 1u);
        for (uint32_t pr = 0; pr < 64u; ++pr) {
            auto& e = fresh->slots[(idx + pr) & (kCtryFlagsMapSz - 1u)];
            if (e.ptr == 0u) { e.ptr = p; e.cid = cid; return; }
        }
    };
    const int32_t lim = (cnt < static_cast<int32_t>(kMaxCountries)) ? cnt : static_cast<int32_t>(kMaxCountries);
    for (int32_t cid = 0; cid < lim; ++cid) {
        const uintptr_t cp = arr[cid];
        if (!cp) continue;
        // CFlags object starts 0x10 bytes before its std::vector<uint16_t> data pointer (OFF_Country_Flags1/2).
        insert_ptr(cp + (eu4::OFF_Country_Flags1 - 0x10u), static_cast<int16_t>(cid));
        insert_ptr(cp + (eu4::OFF_Country_Flags2 - 0x10u), static_cast<int16_t>(cid));
    }
    CtryFlagsPtrTable* old_t = g_ctry_flags_ptr_tbl.exchange(fresh, std::memory_order_acq_rel);
    if (old_t) {
        g_retired_cflag_ptr_tbls.push_back(old_t);
        if (g_retired_cflag_ptr_tbls.size() > 16u) {
            delete g_retired_cflag_ptr_tbls.front();
            g_retired_cflag_ptr_tbls.erase(g_retired_cflag_ptr_tbls.begin());
        }
    }
    ReleaseSRWLockExclusive(&g_ctry_flags_ptr_lock);
    return fresh;
}

__forceinline int16_t ResolveCountryIdFromFlagsPtr(uintptr_t fptr) noexcept {
    CtryFlagsPtrTable* tbl = GetOrBuildCtryFlagsPtrTable();
    if (!tbl || !fptr) return -1;
    uint32_t idx = static_cast<uint32_t>((fptr >> 4) * 0x9E3779B1u) & (kCtryFlagsMapSz - 1u);
    for (uint32_t pr = 0; pr < 64u; ++pr) {
        const auto& e = tbl->slots[(idx + pr) & (kCtryFlagsMapSz - 1u)];
        if (e.ptr == fptr) return e.cid;
        if (e.ptr == 0u) return -1;
    }
    return -1;
}

inline void NotifyCountryFlagSet(int16_t cid, uint16_t flag_id) noexcept {
    g_ctry_flag_mut_epoch.fetch_add(1u, std::memory_order_release);
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) return;
    const uint32_t gen = g_ctry_flag_idx_gen.load(std::memory_order_acquire);
    if (CountryFlagBitset* bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire)) {
        if (bs->valid_gen.load(std::memory_order_acquire) == gen) {
            bs->words[static_cast<uint32_t>(cid) >> 6].fetch_or(
                1ULL << (static_cast<uint32_t>(cid) & 63u), std::memory_order_relaxed);
            HOT_INC(g_wn_cflag_inc_updates);
        }
    }
}

inline void NotifyCountryFlagClear(int16_t cid, uint16_t flag_id) noexcept {
    g_ctry_flag_mut_epoch.fetch_add(1u, std::memory_order_release);
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) return;
    const uint32_t gen = g_ctry_flag_idx_gen.load(std::memory_order_acquire);
    if (CountryFlagBitset* bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire)) {
        if (bs->valid_gen.load(std::memory_order_acquire) == gen) {
            // Only clear the bit if cid does NOT still hold flag_id in its other flag array!
            if (!CheckCountryFlagSimd(cid, flag_id)) {
                bs->words[static_cast<uint32_t>(cid) >> 6].fetch_and(
                    ~(1ULL << (static_cast<uint32_t>(cid) & 63u)), std::memory_order_relaxed);
            }
            HOT_INC(g_wn_cflag_inc_updates);
        }
    }
}

inline void NotifyCountryFlagMutated(uint16_t flag_id) {
    g_ctry_flag_mut_epoch.fetch_add(1u, std::memory_order_release);
    if (CountryFlagBitset* bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire)) {
        bs->valid_gen.store(0u, std::memory_order_release);
    }
    g_ctry_flag_hot_cnt[flag_id].store(0u, std::memory_order_relaxed);
}

inline void InvalidateCountryFlagIndex() {
    g_ctry_flag_mut_epoch.fetch_add(1u, std::memory_order_release);
    g_ctry_flag_idx_gen.fetch_add(1u, std::memory_order_acq_rel);
}

CountryFlagBitset* GetOrBuildCountryFlagBitset(uint16_t flag_id) {
    uint32_t gen = g_ctry_flag_idx_gen.load(std::memory_order_acquire);
    CountryFlagBitset* bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (bs && bs->valid_gen.load(std::memory_order_acquire) == gen) return bs;

    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return nullptr;
    int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!arr || cnt <= 0) return nullptr;
    if (cnt > static_cast<int32_t>(kMaxCountries)) cnt = static_cast<int32_t>(kMaxCountries);

    AcquireSRWLockExclusive(&g_ctry_flag_build_lock);
    gen = g_ctry_flag_idx_gen.load(std::memory_order_acquire);
    bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (bs && bs->valid_gen.load(std::memory_order_acquire) == gen) {
        ReleaseSRWLockExclusive(&g_ctry_flag_build_lock);
        return bs;
    }

    // Build into plain non-atomic words (ZERO lock or!) before publishing via exchange().
    uint64_t local_words[kMaxCountries / 64]{};
    for (int32_t cid = 0; cid < cnt; ++cid) {
        if (!arr[cid]) continue;
        const auto* country = reinterpret_cast<const uint8_t*>(arr[cid]);
        const auto* b1 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags1);
        const auto* e1 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags1 + 8);
        bool has = SimdScanU16Array(b1, e1, flag_id);
        if (!has) {
            const auto* b2 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags2);
            const auto* e2 = *reinterpret_cast<const uint16_t* const*>(country + eu4::OFF_Country_Flags2 + 8);
            has = SimdScanU16Array(b2, e2, flag_id);
        }
        if (has) {
            local_words[static_cast<uint32_t>(cid) >> 6] |= (1ULL << (static_cast<uint32_t>(cid) & 63u));
        }
    }
    auto* fresh = new CountryFlagBitset();
    for (size_t w = 0; w < kMaxCountries / 64; ++w) {
        fresh->words[w].store(local_words[w], std::memory_order_relaxed);
    }
    fresh->valid_gen.store(gen, std::memory_order_release);
    CountryFlagBitset* old_bs = g_ctry_flag_bitsets[flag_id].exchange(fresh, std::memory_order_acq_rel);
    if (old_bs) {
        g_retired_ctry_bitsets.push_back(old_bs);
        if (g_retired_ctry_bitsets.size() > 256u) {
            delete g_retired_ctry_bitsets.front();
            g_retired_ctry_bitsets.erase(g_retired_ctry_bitsets.begin());
        }
    }
    g_wn_cflag_rebuilds.fetch_add(1u, std::memory_order_relaxed);
    ReleaseSRWLockExclusive(&g_ctry_flag_build_lock);
    return fresh;
}

bool TryQueryCountryFlagBitset(int16_t cid, uint16_t flag_id, bool& out_has_flag) {
    if (!g_flag_hooks_installed || g_cfg.verify_mode || !g_eu4_base ||
        cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) {
        return false;
    }
    const uint32_t gen = g_ctry_flag_idx_gen.load(std::memory_order_acquire);
    CountryFlagBitset* bs = g_ctry_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (!bs || bs->valid_gen.load(std::memory_order_acquire) != gen) {
        if (IsParallelPoolActive()) return false;
        if (g_ctry_flag_hot_cnt[flag_id].fetch_add(1u, std::memory_order_relaxed) + 1u >= 64u) {
            bs = GetOrBuildCountryFlagBitset(flag_id);
        }
        if (!bs || bs->valid_gen.load(std::memory_order_acquire) != gen) return false;
    }
    const uint64_t bit = 1ULL << (static_cast<uint32_t>(cid) & 63u);
    bool res = (bs->words[static_cast<uint32_t>(cid) >> 6].load(std::memory_order_relaxed) & bit) != 0ULL;
    thread_local uint32_t tl_ctry_bs_verify = 0u;
    if (!IsParallelPoolActive() && (++tl_ctry_bs_verify & 16383u) == 0u) {
        const bool real = CheckCountryFlagSimd(cid, flag_id);
        if (real != res) {
            if (real) bs->words[static_cast<uint32_t>(cid) >> 6].fetch_or(bit, std::memory_order_relaxed);
            else      bs->words[static_cast<uint32_t>(cid) >> 6].fetch_and(~bit, std::memory_order_relaxed);
            res = real;
        }
    }
    out_has_flag = res;
    return true;
}

bool __fastcall JitCountryFlagCb(void* scope, uint16_t flag_id) {
    HOT_INC(g_simd_flag_checks);
    if (eu4_xray::IsDeepXRayEnabled()) eu4_xray::RecordFeb1Flag(eu4_xray::FSRC_JIT_CTRY, flag_id);
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) == 0) return false;
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    bool bres = false;
    if (TryQueryCountryFlagBitset(cid, flag_id, bres)) {
        HOT_INC(g_bitset_flag_hits);
        return bres;
    }
    return CheckCountryFlagSimd(cid, flag_id);
}

__forceinline uint64_t RapidMixVar(uint64_t a, uint64_t b) {
    uint64_t hi = 0;
    uint64_t lo = _umul128(a, b, &hi);
    return lo ^ hi;
}

__forceinline uint64_t HashVarSlice64(const char* s, size_t len) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(s);
    size_t rem = len;
    uint64_t h = 0x2D358DCCAA6C78A5ULL ^ (static_cast<uint64_t>(len) * 0x8BB84B93962EACC9ULL);
    while (rem >= 8u) {
        uint64_t w = 0;
        memcpy(&w, p, 8);
        h = RapidMixVar(h ^ w, 0xE7037ED1A0B428DBULL);
        p += 8;
        rem -= 8;
    }
    if (rem > 0) {
        uint64_t tail = 0;
        for (size_t i = 0; i < rem; ++i) tail |= static_cast<uint64_t>(p[i]) << (i * 8);
        h = RapidMixVar(h ^ tail, 0xA0761D6478BD642FULL);
    }
    h = RapidMixVar(h ^ len, 0x8BB84B93962EACC9ULL);
    return h ? h : 1ULL;
}

__forceinline uint16_t FindExistingVarId(const char* s, size_t len) {
    if (!s || len == 0 || len > 512 || !g_intern_table) return 0;
    uint64_t h = HashVarSlice64(s, len);
    uint32_t idx = static_cast<uint32_t>(h ^ (h >> 32)) & kInternHashMask;
    size_t plen = (len < 12u) ? len : 12u;
    for (;;) {
        const InternHashSlot& sl = g_intern_table[idx];
        uint32_t id = sl.var_id.load(std::memory_order_acquire);
        if (id == 0) return 0;
        if (sl.hash == h && sl.len == len && memcmp(sl.prefix, s, plen) == 0) {
            if (len <= 12u || memcmp(g_id_to_str[id].storage.data(), s, len) == 0) {
                return static_cast<uint16_t>(id);
            }
        }
        idx = (idx + 1u) & kInternHashMask;
    }
}

uint16_t InternSlice(const char* s, size_t len) {
    if (!s || len == 0 || len > 512 || !g_intern_table) return 0;
    uint16_t fast = FindExistingVarId(s, len);
    if (fast != 0) return fast;

    AcquireSRWLockExclusive(&g_intern_lock);
    uint64_t h = HashVarSlice64(s, len);
    uint32_t idx = static_cast<uint32_t>(h ^ (h >> 32)) & kInternHashMask;
    size_t plen = (len < 12u) ? len : 12u;
    for (;;) {
        InternHashSlot& sl = g_intern_table[idx];
        uint32_t cur = sl.var_id.load(std::memory_order_relaxed);
        if (cur == 0) break;
        if (sl.hash == h && sl.len == len && memcmp(sl.prefix, s, plen) == 0) {
            if (len <= 12u || memcmp(g_id_to_str[cur].storage.data(), s, len) == 0) {
                ReleaseSRWLockExclusive(&g_intern_lock);
                return static_cast<uint16_t>(cur);
            }
        }
        idx = (idx + 1u) & kInternHashMask;
    }

    uint32_t nid = g_next_var_id.load(std::memory_order_relaxed);
    if (nid >= kMaxVarIds || nid >= (kInternHashSize * 3u) / 4u) {
        ReleaseSRWLockExclusive(&g_intern_lock);
        return 0;
    }
    uint16_t id = static_cast<uint16_t>(nid);
    InternedString& slot = g_id_to_str[id];
    slot.storage.assign(s, len);
    if (slot.storage.capacity() < 16) slot.storage.reserve(32);
    slot.msvc.ptr  = slot.storage.data();
    slot.msvc.size = slot.storage.size();
    slot.msvc.cap  = slot.storage.capacity();

    InternHashSlot& hsl = g_intern_table[idx];
    hsl.hash = h;
    memset(hsl.prefix, 0, sizeof(hsl.prefix));
    memcpy(hsl.prefix, s, plen);
    hsl.len  = static_cast<uint16_t>(len);
    hsl.var_id.store(id, std::memory_order_release);

    g_next_var_id.store(nid + 1, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_intern_lock);
    return id;
}

__forceinline uint16_t InternByContent(const eu4::MsvcString* ms) {
    if (!ms) return 0;
    return InternSlice(ms->c_str(), ms->size);
}

__forceinline uint16_t InternAstString(const eu4::MsvcString* ast_str) {
    uintptr_t k = reinterpret_cast<uintptr_t>(ast_str);
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 18)) & kAstCacheMask;
    for (uint32_t probe = 0; probe < 16; ++probe) {
        AstSlot& slot = g_ast_cache[(idx + probe) & kAstCacheMask];
        uintptr_t cur = slot.key.load(std::memory_order_acquire);
        if (cur == k) return static_cast<uint16_t>(slot.var_id);
        if (cur == 0) {
            uint16_t id = InternByContent(ast_str);
            if (id == 0) return 0;
            uintptr_t expected = 0;
            if (slot.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                slot.var_id = id;
                slot.key.store(k, std::memory_order_release);
                return id;
            }
            if (expected == k) return static_cast<uint16_t>(slot.var_id);
            if (expected == 1) {
                while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
                if (slot.key.load(std::memory_order_acquire) == k) return static_cast<uint16_t>(slot.var_id);
            }
        } else if (cur == 1) {
            while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            if (slot.key.load(std::memory_order_acquire) == k) return static_cast<uint16_t>(slot.var_id);
        }
    }
    return InternByContent(ast_str);
}

__forceinline bool VerifyCountryPtrCid(uintptr_t cv, uint32_t cid) {
    if (cid >= kMaxCountries) return false;
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return false;
    int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (cnt <= 0 || cid >= static_cast<uint32_t>(cnt)) return false;
    const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!arr) return false;
    uintptr_t cptr = arr[cid];
    return cptr != 0 && (cptr + eu4::OFF_Country_Variables) == cv;
}

void RegisterCountryPtr(uintptr_t cv, uint32_t cid) {
    uint32_t idx = static_cast<uint32_t>((cv * 0x9e3779b97f4a7c15ULL) >> (64 - 14)) & kCountryMapMask;
    uint32_t first_stale = UINT32_MAX;
    uint32_t first_empty = UINT32_MAX;
    for (uint32_t probe = 0; probe < 64; ++probe) {
        uint32_t sidx = (idx + probe) & kCountryMapMask;
        CountryPtrSlot& slot = g_country_ptr_map[sidx];
        uintptr_t cur = slot.cv_ptr.load(std::memory_order_acquire);
        while (cur == 1) {
            _mm_pause();
            cur = slot.cv_ptr.load(std::memory_order_acquire);
        }
        if (cur == cv) {
            slot.country_id.store(cid, std::memory_order_release);
            return;
        }
        if (cur == 0) {
            if (first_empty == UINT32_MAX) first_empty = sidx;
            break;
        }
        if (first_stale == UINT32_MAX && !VerifyCountryPtrCid(cur, slot.country_id.load(std::memory_order_acquire))) {
            first_stale = sidx;
        }
    }

    uint32_t start = (first_stale != UINT32_MAX) ? first_stale
                   : ((first_empty != UINT32_MAX) ? first_empty : idx);
    for (uint32_t step = 0; step < 64; ++step) {
        CountryPtrSlot& slot = g_country_ptr_map[(start + step) & kCountryMapMask];
        for (;;) {
            uintptr_t cur = slot.cv_ptr.load(std::memory_order_acquire);
            if (cur == 1) {
                _mm_pause();
                continue;
            }
            if (cur == cv) {
                slot.country_id.store(cid, std::memory_order_release);
                return;
            }
            if (cur == 0 || !VerifyCountryPtrCid(cur, slot.country_id.load(std::memory_order_acquire))) {
                uintptr_t expected = cur;
                if (slot.cv_ptr.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                    slot.country_id.store(cid, std::memory_order_relaxed);
                    slot.cv_ptr.store(cv, std::memory_order_release);
                    return;
                }
                continue;
            }
            break;
        }
    }
}

__forceinline FlatTable* LookupTableForCVariables(void* cv_void) {
    uintptr_t cv = reinterpret_cast<uintptr_t>(cv_void);
    if (!cv) return nullptr;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs) {
        uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
        if (prov_arr) {
            uintptr_t base_cv = prov_arr + eu4::OFF_Province_Variables;
            if (cv >= base_cv) {
                uintptr_t diff = cv - base_cv;
                if (diff < static_cast<uintptr_t>(kMaxProvinces) * eu4::OFF_Province_Stride) {
                    uintptr_t pid = diff / eu4::OFF_Province_Stride;
                    if (pid * eu4::OFF_Province_Stride == diff) {
                        return &g_prov_tables[pid];
                    }
                }
            }
        }
    }

    uint32_t idx = static_cast<uint32_t>((cv * 0x9e3779b97f4a7c15ULL) >> (64 - 14)) & kCountryMapMask;
    for (uint32_t probe = 0; probe < 64; ++probe) {
        CountryPtrSlot& slot = g_country_ptr_map[(idx + probe) & kCountryMapMask];
        uintptr_t cur = slot.cv_ptr.load(std::memory_order_acquire);
        while (cur == 1) {
            _mm_pause();
            cur = slot.cv_ptr.load(std::memory_order_acquire);
        }
        if (cur == cv) {
            uint32_t cid = slot.country_id.load(std::memory_order_acquire);
            if (VerifyCountryPtrCid(cv, cid)) {
                return &g_country_tables[cid];
            }
            uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
            if (cm) {
                const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
                int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
                if (arr && cnt > 0) {
                    uint32_t lim = static_cast<uint32_t>(cnt);
                    if (lim > kMaxCountries) lim = kMaxCountries;
                    for (uint32_t i = 0; i < lim; ++i) {
                        if (arr[i] && (arr[i] + eu4::OFF_Country_Variables) == cv) {
                            slot.country_id.store(i, std::memory_order_release);
                            return &g_country_tables[i];
                        }
                    }
                }
            }
            return nullptr;
        }
        if (cur == 0) break;
    }

    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (cm) {
        const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
        int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
        if (arr && cnt > 0) {
            uint32_t lim = static_cast<uint32_t>(cnt);
            if (lim > kMaxCountries) lim = kMaxCountries;
            for (uint32_t i = 0; i < lim; ++i) {
                if (arr[i] && (arr[i] + eu4::OFF_Country_Variables) == cv) {
                    RegisterCountryPtr(cv, i);
                    return &g_country_tables[i];
                }
            }
        }
    }

    return nullptr;
}

__forceinline FlatTable* ResolveProvTable(int32_t pid, void*& out_cv) {
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return nullptr;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return nullptr;
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return nullptr;
    out_cv = reinterpret_cast<void*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables);
    return &g_prov_tables[pid];
}

__forceinline FlatTable* ResolveCountryTable(int16_t cid, void*& out_cv) {
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) return nullptr;
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return nullptr;
    int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (cnt <= 0 || cid >= cnt) return nullptr;
    const auto* arr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!arr) return nullptr;
    uintptr_t cptr = arr[cid];
    if (!cptr) return nullptr;
    uintptr_t cv = cptr + eu4::OFF_Country_Variables;
    out_cv = reinterpret_cast<void*>(cv);
    FlatTable* tbl = &g_country_tables[cid];
    if (tbl->bound_cv.load(std::memory_order_relaxed) != cv) {
        RegisterCountryPtr(cv, static_cast<uint32_t>(cid));
    }
    return tbl;
}

__forceinline FlatTable* ResolveReadScope(void* scope, void*& out_cv) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid > 0) return ResolveProvTable(pid, out_cv);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) != 0) {
        return ResolveCountryTable(static_cast<int16_t>(tag >> 32), out_cv);
    }
    out_cv = nullptr;
    return nullptr;
}

__forceinline FlatTable* ResolveTargetScope(void* scope, void*& out_cv) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) != 0) {
        return ResolveCountryTable(static_cast<int16_t>(tag >> 32), out_cv);
    }
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid >= 0) return ResolveProvTable(pid, out_cv);
    out_cv = nullptr;
    return nullptr;
}

VarChunk* __fastcall GetOrAllocChunk(FlatTable* tbl, uint32_t ci) {
    VarChunk* c = tbl->chunks[ci].load(std::memory_order_acquire);
    if (c) return c;
    VarChunk* fresh = reinterpret_cast<VarChunk*>(g_chunk_pool.Alloc(sizeof(VarChunk), 64));
    if (!fresh) return nullptr;
    VarChunk* expected = nullptr;
    if (!tbl->chunks[ci].compare_exchange_strong(expected, fresh, std::memory_order_acq_rel)) {
        return expected;
    }
    uint16_t cur_max = tbl->max_chunk.load(std::memory_order_relaxed);
    while (cur_max <= ci && !tbl->max_chunk.compare_exchange_weak(cur_max, static_cast<uint16_t>(ci + 1), std::memory_order_relaxed)) {}
    return fresh;
}

void ClearTableChunks(FlatTable* tbl) {
    uint16_t mc = tbl->max_chunk.load(std::memory_order_acquire);
    for (uint32_t ci = 0; ci < mc; ++ci) {
        VarChunk* c = tbl->chunks[ci].load(std::memory_order_acquire);
        if (c) {
            memset(c->val, 0, sizeof(c->val));
            for (uint32_t w = 0; w < kChunkWords; ++w) {
                c->present[w] = 0;
                c->dirty[w]   = 0;
            }
        }
    }
    tbl->has_dirty.store(0, std::memory_order_relaxed);
}

void EnsureImported(FlatTable* tbl, void* cv) {
    uintptr_t cv_addr = reinterpret_cast<uintptr_t>(cv);
    uint64_t native_head = *reinterpret_cast<const uint64_t*>(cv_addr + 0x18);

    uint8_t st = tbl->state.load(std::memory_order_acquire);
    if (st == 2 &&
        tbl->bound_cv.load(std::memory_order_relaxed) == cv_addr &&
        tbl->bound_head.load(std::memory_order_relaxed) == native_head) {
        return;
    }

    AcquireSRWLockExclusive(&tbl->flush_lock);
    st = tbl->state.load(std::memory_order_acquire);
    if (st == 2 &&
        tbl->bound_cv.load(std::memory_order_relaxed) == cv_addr &&
        tbl->bound_head.load(std::memory_order_relaxed) == native_head) {
        ReleaseSRWLockExclusive(&tbl->flush_lock);
        return;
    }

    tbl->state.store(1, std::memory_order_release);
    ClearTableChunks(tbl);
    g_import_count.fetch_add(1, std::memory_order_relaxed);

    uintptr_t head = static_cast<uintptr_t>(native_head);
    if (head) {
        uintptr_t node = *reinterpret_cast<const uintptr_t*>(head);
        size_t guard = 0;
        while (node && node != head && guard < 100000) {
            const auto* key_str = reinterpret_cast<const eu4::MsvcString*>(node + 0x10);
            int32_t val = *reinterpret_cast<const int32_t*>(node + 0x30);
            uint16_t id = InternByContent(key_str);
            if (id != 0) {
                uint32_t ci = id >> kChunkShift;
                uint32_t slot = id & kChunkMask;
                VarChunk* c = GetOrAllocChunk(tbl, ci);
                if (c) {
                    c->val[slot] = val;
                    c->present[slot >> 6] |= (1ULL << (slot & 63));
                }
            }
            node = *reinterpret_cast<const uintptr_t*>(node);
            ++guard;
        }
    }

    tbl->bound_cv.store(cv_addr, std::memory_order_relaxed);
    tbl->bound_head.store(native_head, std::memory_order_relaxed);
    tbl->state.store(2, std::memory_order_release);
    ReleaseSRWLockExclusive(&tbl->flush_lock);
}

__forceinline int32_t FlatGetNoImport(FlatTable* tbl, uint16_t var_id) {
    VarChunk* c = tbl->chunks[var_id >> kChunkShift].load(std::memory_order_acquire);
    return c ? c->val[var_id & kChunkMask] : 0;
}

__forceinline bool IsProvinceFlatTable(const FlatTable* tbl) noexcept {
    if (!tbl || !g_prov_tables) return false;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(tbl);
    const uintptr_t base = reinterpret_cast<uintptr_t>(g_prov_tables);
    return (addr >= base) && ((addr - base) < static_cast<uintptr_t>(kMaxProvinces) * sizeof(FlatTable));
}

__forceinline bool IsTableBypassed(const FlatTable* tbl) noexcept {
    const uint32_t n = t_bypass_cid_cnt;
    if (n == 0u || !tbl || !g_country_tables) return false;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(tbl);
    const uintptr_t base = reinterpret_cast<uintptr_t>(g_country_tables);
    if (addr < base || (addr - base) >= static_cast<uintptr_t>(kMaxCountries) * sizeof(FlatTable)) return false;
    const int16_t cid = static_cast<int16_t>((addr - base) / sizeof(FlatTable));
    for (uint32_t i = 0u; i < n; ++i) {
        if (t_bypass_cids[i] == cid) return true;
    }
    return false;
}

__forceinline void NoteCountryVarMutated(const FlatTable* tbl) noexcept {
    if (!tbl || !g_country_tables) {
        g_ctry_var_global_epoch.fetch_add(1u, std::memory_order_release);
        return;
    }
    const uintptr_t addr = reinterpret_cast<uintptr_t>(tbl);
    const uintptr_t base = reinterpret_cast<uintptr_t>(g_country_tables);
    if (addr >= base && (addr - base) < static_cast<uintptr_t>(kMaxCountries) * sizeof(FlatTable)) {
        const uint32_t cid = static_cast<uint32_t>((addr - base) / sizeof(FlatTable));
        g_ctry_var_epoch[cid].fetch_add(1u, std::memory_order_release);
    } else {
        g_ctry_var_global_epoch.fetch_add(1u, std::memory_order_release);
    }
}

__forceinline void FlatSetNoImport(FlatTable* tbl, uint16_t var_id, int32_t val) {
    uint32_t ci = var_id >> kChunkShift;
    uint32_t slot = var_id & kChunkMask;
    VarChunk* c = GetOrAllocChunk(tbl, ci);
    if (!c) return;
    c->val[slot] = val;
    uint64_t bit = 1ULL << (slot & 63);
    // Single-writer (sim thread / disjoint worker province): zero LOCK OR overhead!
    c->present[slot >> 6] |= bit;
    if (!g_cfg.verify_mode) {
        c->dirty[slot >> 6] |= bit;
        if (tbl->has_dirty.load(std::memory_order_relaxed) == 0) {
            tbl->has_dirty.store(1, std::memory_order_release);
        }
    }
    // Proven by IsPureSelfOnlyCountryTrig: g_pure_any_ctry_epoch only guards country-scope
    // any_country variable reads. Province variable mutations never affect country scopes,
    // eliminating the global LOCK XADD storm during parallel province/region loops.
    if (!IsProvinceFlatTable(tbl)) {
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        NoteCountryVarMutated(tbl);
    }
    if (eu4_simcache::IsInAiForeignMinister()) {
        eu4_simcache::BumpDiploMemoEpoch();
    }
}

__forceinline int32_t FlatGet(FlatTable* tbl, void* cv, uint16_t var_id) {
    EnsureImported(tbl, cv);
    return FlatGetNoImport(tbl, var_id);
}

__forceinline bool FlatHas(FlatTable* tbl, void* cv, uint16_t var_id) {
    EnsureImported(tbl, cv);
    VarChunk* c = tbl->chunks[var_id >> kChunkShift].load(std::memory_order_acquire);
    if (!c) return false;
    uint32_t slot = var_id & kChunkMask;
    return (c->present[slot >> 6] & (1ULL << (slot & 63))) != 0;
}

__forceinline void FlatSet(FlatTable* tbl, void* cv, uint16_t var_id, int32_t val) {
    EnsureImported(tbl, cv);
    FlatSetNoImport(tbl, var_id, val);
}

__forceinline bool IsFlatTableBoundToCv(const FlatTable* tbl, const void* cv) {
    uintptr_t cv_addr = reinterpret_cast<uintptr_t>(cv);
    return tbl->state.load(std::memory_order_acquire) == 2 &&
           tbl->bound_cv.load(std::memory_order_relaxed) == cv_addr &&
           tbl->bound_head.load(std::memory_order_relaxed) == *reinterpret_cast<const uint64_t*>(cv_addr + 0x18);
}

void SyncSingleVarIfDirty(FlatTable* tbl, void* cv, uint16_t var_id) {
    if (!tbl || !cv || var_id == 0) return;
    if (!IsFlatTableBoundToCv(tbl, cv)) return;
    uint32_t ci = var_id >> kChunkShift;
    uint32_t slot = var_id & kChunkMask;
    VarChunk* c = tbl->chunks[ci].load(std::memory_order_acquire);
    if (!c) return;
    uint64_t bit = 1ULL << (slot & 63);
    if ((static_cast<const volatile uint64_t*>(c->dirty)[slot >> 6] & bit) == 0) return;

    // Single-writer invariant: UI thread reads dirty & syncs value under flush_lock WITHOUT clearing dirty[]!
    // Sim thread remains the sole writer to present[]/dirty[], eliminating all LOCK OR prefixes in JIT & VM.
    AcquireSRWLockExclusive(&tbl->flush_lock);
    if (IsFlatTableBoundToCv(tbl, cv)) {
        if ((static_cast<const volatile uint64_t*>(c->dirty)[slot >> 6] & bit) != 0) {
            int32_t v = static_cast<const volatile int32_t*>(c->val)[slot];
            g_orig_set_var(cv, &g_id_to_str[var_id].msvc, &v);
            ++g_loc_var_syncs;
        }
    }
    ReleaseSRWLockExclusive(&tbl->flush_lock);
}

void FlushTableToNative(FlatTable* tbl, void* cv) {
    if (!tbl || !cv) return;
    if (!IsFlatTableBoundToCv(tbl, cv)) return;
    if (!tbl->has_dirty.load(std::memory_order_acquire)) return;

    AcquireSRWLockExclusive(&tbl->flush_lock);
    if (IsFlatTableBoundToCv(tbl, cv) &&
        tbl->has_dirty.load(std::memory_order_acquire)) {
        g_flush_count.fetch_add(1, std::memory_order_relaxed);
        tbl->has_dirty.store(0, std::memory_order_release);
        uint16_t mc = tbl->max_chunk.load(std::memory_order_acquire);
        for (uint32_t ci = 0; ci < mc; ++ci) {
            VarChunk* c = tbl->chunks[ci].load(std::memory_order_acquire);
            if (!c) continue;
            for (uint32_t w = 0; w < kChunkWords; ++w) {
                uint64_t mask = c->dirty[w];
                if (!mask) continue;
                c->dirty[w] = 0;
                while (mask) {
                    unsigned long bit = 0;
                    _BitScanForward64(&bit, mask);
                    mask &= (mask - 1);
                    uint32_t slot = (w << 6) | static_cast<uint32_t>(bit);
                    uint32_t var_id = (ci << kChunkShift) | slot;
                    int32_t v = c->val[slot];
                    g_orig_set_var(cv, &g_id_to_str[var_id].msvc, &v);
                }
            }
        }
    }
    ReleaseSRWLockExclusive(&tbl->flush_lock);
}

void InvalidateTable(FlatTable* tbl) {
    if (!tbl) return;
    if (!IsProvinceFlatTable(tbl)) NoteCountryVarMutated(tbl);
    AcquireSRWLockExclusive(&tbl->flush_lock);
    tbl->state.store(0, std::memory_order_release);
    tbl->has_dirty.store(0, std::memory_order_release);
    ReleaseSRWLockExclusive(&tbl->flush_lock);
}

void FlushAllDirtyTables() {
    for (uint32_t i = 0; i < kMaxProvinces; ++i) {
        FlatTable* t = &g_prov_tables[i];
        if (t->has_dirty.load(std::memory_order_acquire)) {
            void* cv = reinterpret_cast<void*>(t->bound_cv.load(std::memory_order_relaxed));
            if (cv) FlushTableToNative(t, cv);
        }
    }
    for (uint32_t i = 0; i < kMaxCountries; ++i) {
        FlatTable* t = &g_country_tables[i];
        if (t->has_dirty.load(std::memory_order_acquire)) {
            void* cv = reinterpret_cast<void*>(t->bound_cv.load(std::memory_order_relaxed));
            if (cv) FlushTableToNative(t, cv);
        }
    }
}

void InvalidateAllCountryTables() {
    if (!g_country_tables) return;
    for (uint32_t i = 0; i < kMaxCountries; ++i) {
        if (g_country_tables[i].state.load(std::memory_order_relaxed) != 0) {
            InvalidateTable(&g_country_tables[i]);
        }
    }
}

void InvalidateAllProvinceTables() {
    if (!g_prov_tables) return;
    for (uint32_t i = 0; i < kMaxProvinces; ++i) {
        if (g_prov_tables[i].state.load(std::memory_order_relaxed) != 0) {
            InvalidateTable(&g_prov_tables[i]);
        }
    }
}

void __fastcall JitDivZeroCb(void* eff, void* scope, uint64_t arg3, FlatTable* dst_tbl, FlatTable* rd_tbl) {
    void* dst_cv = reinterpret_cast<void*>(dst_tbl->bound_cv.load(std::memory_order_relaxed));
    if (dst_cv) FlushTableToNative(dst_tbl, dst_cv);
    g_orig_div_var_eff(eff, scope, arg3, 0);
    if (dst_cv) EnsureImported(dst_tbl, dst_cv);
    if (rd_tbl && rd_tbl != dst_tbl) {
        void* rd_cv = reinterpret_cast<void*>(rd_tbl->bound_cv.load(std::memory_order_relaxed));
        if (rd_cv) EnsureImported(rd_tbl, rd_cv);
    }
}

__forceinline void ComputeProvTempModSig(const uint8_t* prov, uint64_t& out_h1, uint64_t& out_h2, uint32_t& out_cnt) {
    auto* beg = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F0);
    auto* end = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F8);
    uint64_t h1 = 0, h2 = 0;
    uint32_t cnt = 0;
    for (auto* p = beg; p < end; ++p) {
        const uint8_t* e = *p;
        if (!e) continue;
        uint64_t x = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(e + 0x30));
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        x ^= (x >> 31);
        h1 ^= x;
        h2 += x;
        ++cnt;
    }
    out_h1 = h1;
    out_h2 = h2;
    out_cnt = cnt;
}

__forceinline void ComputeCtryTempModSig(const uint8_t* ctry, uint64_t& out_h1, uint64_t& out_h2, uint32_t& out_cnt) noexcept {
    uint64_t h1 = 0u, h2 = 0u;
    uint32_t cnt = 0u;
    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0u);
    for (uint32_t guard = 0u; node && guard < 4096u; ++guard) {
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(node);
        if (entry) {
            const uint64_t p1 = reinterpret_cast<uint64_t>(*reinterpret_cast<void* const*>(entry + 0x30u));
            const uint64_t p2 = reinterpret_cast<uint64_t>(*reinterpret_cast<void* const*>(entry + 0x38u));
            uint64_t x = p1 ^ (p2 * 0x9E3779B97F4A7C15ULL);
            x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL;
            x ^= x >> 27; x *= 0x94d049bb133111ebULL;
            x ^= x >> 31;
            h1 += x;
            h2 ^= (x * 0x9E3779B97F4A7C15ULL + 0x517cc1b727220a95ULL);
            ++cnt;
        }
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x10u);
    }
    out_h1 = h1;
    out_h2 = h2;
    out_cnt = cnt;
}

void FlushDirtyEstatesInternal(const char* reason = "unspecified", uintptr_t vtbl_rva = 0) {
    if (t_flushing_estates || !HasAnyDirtyBatch()) return;
    t_flushing_estates = true;

    uint64_t estate_snap[kMaxDirtyEstates];
    uint32_t estate_cnt = 0;
    if (t_dirty_estate_cnt > 0) {
        estate_cnt = t_dirty_estate_cnt;
        t_dirty_estate_cnt = 0;
        memcpy(estate_snap, t_dirty_estates, estate_cnt * sizeof(uint64_t));
        uint64_t t0 = eu4_xray::IsDeepXRayEnabled() ? __rdtsc() : 0;
        for (uint32_t i = 0; i < estate_cnt; ++i) {
            g_orig_recalc_estate(estate_snap[i], 0, 0, 0);
            eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(estate_snap[i]));
            ++g_estate_executed;
        }
        if (t0) eu4_xray::RecordEstateFlush(reason, vtbl_rva, estate_cnt, __rdtsc() - t0);
    }

    DirtyCtryModEntry csnap[kMaxDirtyCtryMods];
    uint32_t ccnt = 0;
    if (t_dirty_ctry_mod_cnt > 0) {
        ccnt = t_dirty_ctry_mod_cnt;
        t_dirty_ctry_mod_cnt = 0;
        memcpy(csnap, t_dirty_ctry_mods, ccnt * sizeof(DirtyCtryModEntry));
        for (uint32_t i = 0; i < ccnt; ++i) {
            if (csnap[i].mask == 0u) continue;
            if (csnap[i].snap_valid != 0u && csnap[i].flag_r8 == 0u && csnap[i].country != 0u) {
                uint64_t ch1 = 0u, ch2 = 0u;
                uint32_t ccnt2 = 0u;
                ComputeCtryTempModSig(reinterpret_cast<const uint8_t*>(csnap[i].country), ch1, ch2, ccnt2);
                if (ccnt2 == csnap[i].snap_cnt && ch1 == csnap[i].snap_h1 && ch2 == csnap[i].snap_h2) {
                    csnap[i].mask = 0u;
                    HOT_INC(g_wm_ctry_mod_netdiff);
                    continue;
                }
            }
            if (csnap[i].mask & 1u) {
                bool already_calc = false;
                if (csnap[i].flag_r8 == 0) {
                    for (uint32_t j = 0; j < estate_cnt; ++j) {
                        if (estate_snap[j] == csnap[i].country) { already_calc = true; break; }
                    }
                }
                if (!already_calc) {
                    eu4_simcache::NotifyCountryCalcModRan(reinterpret_cast<const void*>(csnap[i].country));
                    g_orig_country_calc_mod(csnap[i].country, csnap[i].src_file, csnap[i].flag_r8, 0);
                    eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(csnap[i].country));
                }
            }
        }
    }

    if (t_dirty_prov_mod_cnt > 0 && t_dirty_prov_q) {
        DirtyProvQueue* q = t_dirty_prov_q;
        uint32_t pcnt = t_dirty_prov_mod_cnt;
        t_dirty_prov_mod_cnt = 0;
        thread_local std::vector<DirtyProvModEntry> tl_psnap;
        tl_psnap.resize(pcnt);
        for (uint32_t i = 0; i < pcnt; ++i) {
            uint16_t pid = q->pids[i];
            uint32_t w = pid >> 6;
            uint64_t b = 1ULL << (pid & 63u);
            bool nr = (q->revolt_bits[w] & b) != 0;
            bool sv = (q->snap_valid_bits[w] & b) != 0;
            q->dirty_bits[w]      &= ~b;
            q->revolt_bits[w]     &= ~b;
            q->snap_valid_bits[w] &= ~b;
            bool elided = false;
            if (sv && q->provs[i]) {
                uint64_t ch1 = 0, ch2 = 0;
                uint32_t ccnt2 = 0;
                ComputeProvTempModSig(reinterpret_cast<const uint8_t*>(q->provs[i]), ch1, ch2, ccnt2);
                if (ccnt2 == q->snap_cnt[pid] && ch1 == q->snap_h1[pid] && ch2 == q->snap_h2[pid]) {
                    elided = true;
                    ++g_prov_mod_noop_skips;
                }
            }
            tl_psnap[i] = {elided ? nullptr : q->provs[i], nr};
        }
        for (uint32_t i = 0; i < pcnt; ++i) {
            if (!tl_psnap[i].prov) continue;
            if (tl_psnap[i].needs_revolt) {
                g_fn_prov_calc_revolt(tl_psnap[i].prov, 0, 1);
            }
            g_fn_prov_calc_mod(tl_psnap[i].prov);
            ++g_prov_mod_flushed;
        }
    }

    if (ccnt > 0) {
        for (uint32_t i = 0; i < ccnt; ++i) {
            uint64_t c = csnap[i].country;
            uint8_t m = csnap[i].mask;
            if (m == 0u) continue;
            if (m & 2u) g_orig_ctry_34d160(c, 0, 0, 0);
            if (m & 4u) {
                if ((csnap[i].mod_eff_flags & 1u) != 0u) {
                    g_orig_ctry_34dea0(c, 0, 0, 0);
                } else {
                    HOT_INC(g_wm_ctry_mod_skip_34dea0);
                }
            }
            if (m & 8u) {
                if ((csnap[i].mod_eff_flags & 2u) != 0u) {
                    g_orig_ctry_2e1670(c, 0, 0, 0);
                } else {
                    HOT_INC(g_wm_ctry_mod_skip_2e1670);
                }
            }
            ++g_ctry_mod_flushed;
        }
    }

    t_flushing_estates = false;
}

struct EstateBatchGuard {
    bool active = false;
    EstateBatchGuard() {
        if (!g_cfg.verify_mode && !t_flushing_estates) {
            ++t_estate_batch_depth;
            active = true;
        }
    }
    ~EstateBatchGuard() {
        if (active) {
            if (--t_estate_batch_depth == 0 && HasAnyDirtyBatch()) {
                FlushDirtyEstatesInternal("guard_exit", 0);
            }
        }
    }
};

bool IsPureCompoundVtbl(uintptr_t vtbl);
bool __fastcall FastTrig2_IsNeighborOf(void* trig, void* scope);
bool __fastcall FastTrig_IsNeighborOf_Wrapper(void* trig, void* scope, uint64_t, uint64_t);
bool __fastcall FastTrig2_Dynasty(void* trig, void* scope);
bool __fastcall DetourTrigDynasty(void* trig, void* scope, uint64_t, uint64_t);

__forceinline bool IsBatchSafeTriggerVtbl(uintptr_t vt) {
    return vt == g_vtbl_trig_is_year || vt == g_vtbl_has_glob_flag ||
           vt == g_vtbl_prov_flag || vt == g_vtbl_ctry_flag ||
           vt == g_vtbl_has_prov_mod || vt == g_vtbl_has_ctry_mod ||
           vt == g_vtbl_trig_is_capital || vt == g_vtbl_trig_always ||
           vt == g_vtbl_trig_is_city_raw || vt == g_vtbl_trig_is_colony ||
           vt == g_vtbl_trig_prov958_bit6 || vt == g_vtbl_trig_prov_bit3 ||
           vt == g_vtbl_trig_prov_ptr550 || vt == g_vtbl_trig_prov_ptr388 ||
           vt == g_vtbl_trig_has_building || vt == g_vtbl_trig_prov_id ||
           vt == g_vtbl_trig_inst_prog || vt == g_vtbl_trig_had_pflag || vt == g_vtbl_trig_area ||
           vt == g_vtbl_trig_continent || vt == g_vtbl_trig_num_of_cities || vt == g_vtbl_trig_has_any_dis ||
           vt == g_vtbl_trig_is_eoc || vt == g_vtbl_trig_current_age || vt == g_vtbl_trig_is_month ||
           vt == g_vtbl_trig_prov_ptr || vt == g_vtbl_trig_exists_tag ||
           vt == g_vtbl_trig_ai || vt == g_vtbl_trig_is_at_war ||
           vt == g_vtbl_trig_is_subj || vt == g_vtbl_trig_ctry_int ||
           vt == g_vtbl_trig_gov_ref || vt == g_vtbl_trig_government ||
           vt == g_vtbl_trig_subj_of_type || vt == g_vtbl_trig_subj_of_type1 ||
           vt == g_vtbl_trig_owned_by || vt == g_vtbl_chk || vt == g_vtbl_iseq ||
           (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) ||
           (g_vtbl_trig_is_home_owner_area != 0u && vt == g_vtbl_trig_is_home_owner_area) ||
           (g_vtbl_trig_is_core != 0u && vt == g_vtbl_trig_is_core) ||
           (g_vtbl_trig_development != 0u && vt == g_vtbl_trig_development) ||
           (g_vtbl_trig_has_opinion != 0u && vt == g_vtbl_trig_has_opinion) ||
           (g_vtbl_trig_controlled_by != 0u && vt == g_vtbl_trig_controlled_by) ||
           (g_vtbl_trig_is_neighbor != 0u && vt == g_vtbl_trig_is_neighbor) ||
           (g_vtbl_trig_dynasty != 0u && vt == g_vtbl_trig_dynasty) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigTag) ||
           (g_vtbl_trig_gov_attr_bool != 0 && vt == g_vtbl_trig_gov_attr_bool);
}

// Recursive trigger tree batch-safety check (recursing AND/OR/NOT/AndBoolWrap/ScopeSwitchTrig)
// so compound limit triggers (e.g. NOT={...}, OR={...}, owner={...}) do not spuriously flush batches!
static bool IsBatchSafeTriggerTree(const void* trig, int depth = 0) noexcept {
    if (!trig) return true;
    if (depth > 8) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    if (IsBatchSafeTriggerVtbl(vt)) return true;
    if (vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap ||
        vt == g_vtbl_scope_switch ||
        (g_fn_and_eval != 0u && *reinterpret_cast<const uintptr_t*>(vt + 0x30u) == g_fn_and_eval)) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08u);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14u);
        if (cnt <= 0) return true;
        if (!arr || cnt > 64) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsBatchSafeTriggerTree(arr[i], depth + 1)) return false;
        }
        return true;
    }
    return false;
}

__forceinline bool IsEstateBatchSafeEffect(void* child_void) {
    if (!child_void) return true;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(child_void);
    if (vt == g_vtbl_estate1) {
        return (t_dirty_prov_mod_cnt == 0 && t_dirty_ctry_mod_cnt == 0);
    }
    return vt == g_vtbl_custom_tooltip ||
           vt == g_vtbl_add_prov_mod || vt == g_vtbl_rem_prov_mod ||
           vt == g_vtbl_add_ctry_mod || vt == g_vtbl_rem_ctry_mod ||
           vt == g_vtbl_set_prov_flag || vt == g_vtbl_clr_prov_flag ||
           vt == g_vtbl_set_glob_flag || vt == g_vtbl_clr_glob_flag ||
           vt == g_vtbl_if || vt == g_vtbl_while || vt == g_vtbl_region_eff ||
           IsPureCompoundVtbl(vt) ||
           (vt == g_vtbl_scope_switch_eff && g_orig_scope_switch_eff != nullptr) ||
           vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub ||
           vt == g_vtbl_mul || vt == g_vtbl_div ||
           vt == g_vtbl_round || vt == g_vtbl_mod || vt == g_vtbl_sqrt;
}

void __fastcall JitNativeChildCb(void* child, void* scope, uint64_t arg3, FlatTable* dst_tbl, FlatTable* rd_tbl) {
    auto* vtbl = *reinterpret_cast<void* const* const*>(child);
    uintptr_t vtbl_rva = reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base;
    if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(child)) {
        FlushDirtyEstatesInternal("jit_native_child", vtbl_rva);
    }
    uint64_t t0 = eu4_xray::IsDeepXRayEnabled() ? __rdtsc() : 0;
    auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
    fn(child, scope, arg3, 0);
    uint64_t t1 = t0 ? __rdtsc() : 0;
    void* dst_cv = reinterpret_cast<void*>(dst_tbl->bound_cv.load(std::memory_order_relaxed));
    if (dst_cv) EnsureImported(dst_tbl, dst_cv);
    if (rd_tbl && rd_tbl != dst_tbl) {
        void* rd_cv = reinterpret_cast<void*>(rd_tbl->bound_cv.load(std::memory_order_relaxed));
        if (rd_cv) EnsureImported(rd_tbl, rd_cv);
    }
    if (t0) {
        uint64_t t2 = __rdtsc();
        eu4_xray::RecordNativeChild(vtbl_rva, t2 - t0, t2 - t1);
    }
}

bool __fastcall JitNativeTrigCb(void* trig, void* scope, void* direct_fn) {
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    uintptr_t vt = reinterpret_cast<uintptr_t>(vtbl);
    uintptr_t vtbl_rva = vt - g_eu4_base;
    if (HasAnyDirtyBatch() && !IsBatchSafeTriggerTree(trig, 0)) {
        FlushDirtyEstatesInternal("jit_native_trig", vtbl_rva);
    }
    uint64_t t0 = eu4_xray::IsDeepXRayEnabled() ? __rdtsc() : 0;
    auto fn = direct_fn ? reinterpret_cast<FnTrigEval>(direct_fn)
                        : reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8]);
    bool r = fn(trig, scope, 0, 0);
    if (t0) eu4_xray::RecordNativeTrig(vtbl_rva, __rdtsc() - t0);
    return r;
}

int32_t __fastcall JitFixedSqrtCb(int32_t x) {
    return eu4::FixedSqrt(x);
}

const JitRuntime g_jit_runtime = {
    &GetOrAllocChunk,
    &JitDivZeroCb,
    &JitNativeChildCb,
    &JitNativeTrigCb,
    &JitProvFlagCb,
    &JitCountryFlagCb,
    &JitFixedSqrtCb
};

// Strictly executes statically proven L1_PURE_PROV CompiledBlocks & disjoint outer-region loops
// on the shared P-Core eng::par::DeterministicPool (WaitOnAddress + 150us spin + MXCSR determinism).
enum class ParallelProvModOp : uint8_t {
    RemoveUnlinked = 0, // unlinked entry in worker; main thread destroys entry + dirties prov
    AddDeferred    = 1, // main thread runs CProvince::AddTempMod + dirties prov (needs_revolt=true)
    RemoveDeferred = 2, // removed modifier that was AddDeferred earlier in same worker task
};

struct ParallelProvModItem {
    uint32_t          iter_idx = 0u;
    uint32_t          sub_seq  = 0u;
    int32_t           pid      = 0;
    void*             prov     = nullptr;
    void*             ptr      = nullptr; // entry (RemoveUnlinked) or mod_def (AddDeferred / RemoveDeferred)
    int32_t           dur      = 0;
    uint8_t           hidden   = 0u;
    ParallelProvModOp op       = ParallelProvModOp::RemoveUnlinked;
};

struct ParallelProvModCollector {
    static constexpr uint32_t kMaxShards = eng::par::DeterministicPool::kMaxWorkers + 1u;
    struct alignas(64) Shard {
        std::vector<ParallelProvModItem> items;
        uint64_t                         noop_skips = 0u;
    };

    Shard shards[kMaxShards]{};

    // Safe fallback only if called outside pool shards (worker_idx >= kMaxShards).
    alignas(64) SRWLOCK                      overflow_lock = SRWLOCK_INIT;
    std::vector<ParallelProvModItem>         overflow_items;
    alignas(64) std::atomic<uint64_t>        overflow_noop_skips{0u};

    __forceinline void AddNoopSkip() noexcept {
        const uint32_t w = eng::par::DeterministicPool::CurrentWorkerIndex();
        if (w < kMaxShards) {
            ++shards[w].noop_skips;
        } else {
            overflow_noop_skips.fetch_add(1u, std::memory_order_relaxed);
        }
    }

    void Push(const ParallelProvModItem& item) {
        const uint32_t w = eng::par::DeterministicPool::CurrentWorkerIndex();
        if (w < kMaxShards) {
            shards[w].items.push_back(item);
            return;
        }
        AcquireSRWLockExclusive(&overflow_lock);
        overflow_items.push_back(item);
        ReleaseSRWLockExclusive(&overflow_lock);
    }

    void PushRemoveUnlinked(uint32_t iter_idx, uint32_t sub_seq, int32_t pid, void* prov, void* entry) {
        ParallelProvModItem it{};
        it.iter_idx = iter_idx;
        it.sub_seq  = sub_seq;
        it.pid      = pid;
        it.prov     = prov;
        it.ptr      = entry;
        it.op       = ParallelProvModOp::RemoveUnlinked;
        Push(it);
    }

    void PushAddDeferred(uint32_t iter_idx, uint32_t sub_seq, int32_t pid, void* prov, void* mod_def, int32_t dur, uint8_t hidden) {
        ParallelProvModItem it{};
        it.iter_idx = iter_idx;
        it.sub_seq  = sub_seq;
        it.pid      = pid;
        it.prov     = prov;
        it.ptr      = mod_def;
        it.dur      = dur;
        it.hidden   = hidden;
        it.op       = ParallelProvModOp::AddDeferred;
        Push(it);
    }

    void PushRemoveDeferred(uint32_t iter_idx, uint32_t sub_seq, int32_t pid, void* prov, void* mod_def) {
        ParallelProvModItem it{};
        it.iter_idx = iter_idx;
        it.sub_seq  = sub_seq;
        it.pid      = pid;
        it.prov     = prov;
        it.ptr      = mod_def;
        it.op       = ParallelProvModOp::RemoveDeferred;
        Push(it);
    }
};

struct ParAddedModEntry {
    int32_t pid     = 0;
    void*   mod_def = nullptr;
};

using ParallelCtryMutCollector = ParallelCtryMutCollectorT<eng::par::DeterministicPool::kMaxWorkers + 1u>;

thread_local ParallelProvModCollector*    t_par_mod_collector  = nullptr;
thread_local ParallelCtryMutCollector*    t_par_ctry_collector = nullptr;
thread_local uint32_t                     t_par_iter_order     = 0u;
thread_local uint32_t                     t_par_inner_prov_idx = 0u;
thread_local uint32_t                     t_par_mod_sub_seq    = 0u;
thread_local uint32_t                     t_par_ctry_sub_seq   = 0u;
thread_local std::vector<ParAddedModEntry> t_par_added_mods;

__forceinline bool ParHasDeferredAddedMod(int32_t pid, void* mod_def) noexcept {
    if (t_par_added_mods.empty()) return false;
    for (const auto& e : t_par_added_mods) {
        if (e.pid == pid && e.mod_def == mod_def) return true;
    }
    return false;
}

__forceinline bool ParEraseDeferredAddedMod(int32_t pid, void* mod_def) noexcept {
    bool erased = false;
    for (size_t i = t_par_added_mods.size(); i > 0; --i) {
        if (t_par_added_mods[i - 1].pid == pid && t_par_added_mods[i - 1].mod_def == mod_def) {
            t_par_added_mods.erase(t_par_added_mods.begin() + static_cast<ptrdiff_t>(i - 1));
            erased = true;
        }
    }
    return erased;
}

void SnapshotProvModIfClean(int32_t pid, const uint8_t* prov);
void QueueDirtyProvMod(int32_t pid, void* prov, bool needs_revolt, bool invalidate_netdiff);
bool ProvHasModDef(const uint8_t* prov, void* mod_def);

static void CommitParallelProvModCollector(ParallelProvModCollector& col) {
    uint64_t noops = col.overflow_noop_skips.load(std::memory_order_relaxed);
    size_t total_items = col.overflow_items.size();
    for (uint32_t s = 0u; s < ParallelProvModCollector::kMaxShards; ++s) {
        noops += col.shards[s].noop_skips;
        total_items += col.shards[s].items.size();
    }
    if (noops > 0u) g_prov_mod_noop_skips += noops;
    if (total_items == 0u) return;

    std::vector<ParallelProvModItem> merged;
    merged.reserve(total_items);
    for (uint32_t s = 0u; s < ParallelProvModCollector::kMaxShards; ++s) {
        const auto& v = col.shards[s].items;
        if (!v.empty()) merged.insert(merged.end(), v.begin(), v.end());
    }
    if (!col.overflow_items.empty()) {
        merged.insert(merged.end(), col.overflow_items.begin(), col.overflow_items.end());
    }

    std::sort(merged.begin(), merged.end(),
              [](const ParallelProvModItem& a, const ParallelProvModItem& b) {
                  return (a.iter_idx != b.iter_idx) ? (a.iter_idx < b.iter_idx) : (a.sub_seq < b.sub_seq);
              });

    using FnVirtDtor = void(__fastcall*)(void* obj, uint32_t flags);
    const bool batch = (t_estate_batch_depth > 0 && !t_flushing_estates);

    struct DirtyProvRec {
        int32_t pid = 0;
        void*   prov = nullptr;
        bool    needs_revolt = false;
        bool    inv_netdiff = false;
    };
    uint64_t dirty_seen[kMaxProvinces / 64]{};
    uint64_t unlinked_seen[kMaxProvinces / 64]{};
    std::vector<DirtyProvRec> dirty_provs;
    dirty_provs.reserve(merged.size());

    auto mark_dirty = [&](int32_t pid, void* prov, bool needs_revolt, bool inv_netdiff) {
        if (!prov || pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return;
        const uint32_t w = static_cast<uint32_t>(pid) >> 6;
        const uint64_t b = 1ULL << (static_cast<uint32_t>(pid) & 63u);
        if ((dirty_seen[w] & b) == 0ULL) {
            dirty_seen[w] |= b;
            dirty_provs.push_back({pid, prov, needs_revolt, inv_netdiff});
        } else {
            for (auto& dp : dirty_provs) {
                if (dp.pid == pid) {
                    if (needs_revolt) dp.needs_revolt = true;
                    if (inv_netdiff)  dp.inv_netdiff  = true;
                    break;
                }
            }
        }
    };

    uint64_t rem_cnt = 0u;
    uint64_t add_cnt = 0u;
    for (const auto& it : merged) {
        const uint32_t pw = (it.pid > 0 && static_cast<uint32_t>(it.pid) < kMaxProvinces) ? (static_cast<uint32_t>(it.pid) >> 6) : 0u;
        const uint64_t pb = (it.pid > 0 && static_cast<uint32_t>(it.pid) < kMaxProvinces) ? (1ULL << (static_cast<uint32_t>(it.pid) & 63u)) : 0ULL;
        if (it.op == ParallelProvModOp::RemoveUnlinked) {
            if (it.ptr) {
                auto* vt = *reinterpret_cast<void* const* const*>(it.ptr);
                reinterpret_cast<FnVirtDtor>(vt[0])(it.ptr, 1u);
            }
            if (pb) unlinked_seen[pw] |= pb;
            mark_dirty(it.pid, it.prov, false, true);
            ++rem_cnt;
        } else if (it.op == ParallelProvModOp::AddDeferred) {
            if (it.prov && it.ptr && g_fn_prov_add_mod) {
                auto* prov_b = reinterpret_cast<const uint8_t*>(it.prov);
                if (!ProvHasModDef(prov_b, it.ptr)) {
                    if (batch && (unlinked_seen[pw] & pb) == 0ULL) {
                        SnapshotProvModIfClean(it.pid, prov_b);
                    }
                    eu4_simcache::PushSuppressProvCalcMod();
                    g_fn_prov_add_mod(it.prov, it.ptr, it.dur, 0, it.hidden);
                    eu4_simcache::PopSuppressProvCalcMod();
                    mark_dirty(it.pid, it.prov, true, (unlinked_seen[pw] & pb) != 0ULL);
                    ++add_cnt;
                }
            }
        } else if (it.op == ParallelProvModOp::RemoveDeferred) {
            if (it.prov && it.ptr && g_fn_prov_rem_mod) {
                auto* prov_b = reinterpret_cast<const uint8_t*>(it.prov);
                if (ProvHasModDef(prov_b, it.ptr)) {
                    eu4_simcache::PushSuppressProvCalcMod();
                    g_fn_prov_rem_mod(it.prov, it.ptr);
                    eu4_simcache::PopSuppressProvCalcMod();
                    mark_dirty(it.pid, it.prov, false, (unlinked_seen[pw] & pb) != 0ULL);
                    ++rem_cnt;
                }
            }
        }
    }

    for (const auto& dp : dirty_provs) {
        if (batch) {
            QueueDirtyProvMod(dp.pid, dp.prov, dp.needs_revolt, dp.inv_netdiff);
        } else {
            if (dp.needs_revolt && g_fn_prov_calc_revolt) {
                g_fn_prov_calc_revolt(dp.prov, 0, 1);
            }
            if (g_fn_prov_calc_mod) {
                g_fn_prov_calc_mod(dp.prov);
            }
        }
    }
    g_par_rem_mod_committed += rem_cnt;
    g_par_add_mod_committed += add_cnt;
}

struct ParallelJitState {
    uint64_t dispatch_gen = 0;
    struct LptRegItem { uint32_t provs; int32_t pid; uint32_t orig_idx; };
    std::vector<LptRegItem> lpt_buf;
    std::vector<int32_t>    lpt_pids;
    std::vector<uint32_t>   lpt_orig_idxs;
    uint16_t                seen_owner[kMaxProvinces]{};

    uint64_t par_loops       = 0;
    uint64_t par_provs       = 0;
    int64_t  par_qpc         = 0;
    uint64_t par_reg_loops   = 0;
    uint64_t par_reg_regions = 0;
    int64_t  par_reg_qpc     = 0;
};

struct alignas(64) ParallelJitJobCtx {
    uint64_t                  dispatch_gen  = 0;
    JitBlockFn                jfn           = nullptr;
    void*                     eff_void      = nullptr;
    CompiledBlock*            prep_blk      = nullptr;
    const int32_t*            pids          = nullptr;
    const uint32_t*           orig_idxs     = nullptr;
    ParallelProvModCollector* mod_collector  = nullptr;
    ParallelCtryMutCollector* ctry_collector = nullptr;
    uintptr_t                 prov_arr       = 0;
    uint64_t                  arg3           = 0;
    alignas(16) uint8_t template_scope[0xD0]{};
};

void ExecuteBlockVmDirect(const CompiledBlock* blk, FlatTable* dst_tbl, FlatTable* rd_tbl, void* scope, uint64_t arg3);

void ParPureProvTask(void* ctx_v, int32_t idx, std::atomic<int32_t>* ) {
    const auto* ctx = reinterpret_cast<const ParallelJitJobCtx*>(ctx_v);
    thread_local alignas(16) uint8_t tl_wscope[0x100];
    thread_local uint64_t            tl_wscope_gen = 0;
    if (tl_wscope_gen != ctx->dispatch_gen) {
        memcpy(tl_wscope, ctx->template_scope, 0xD0);
        *reinterpret_cast<uint16_t*>(tl_wscope + 0x2C) = 0x2D2D;
        *reinterpret_cast<uint32_t*>(tl_wscope + 0x2E) = 0x2D;
        *reinterpret_cast<uint16_t*>(tl_wscope + 0x32) = 0;
        tl_wscope_gen = ctx->dispatch_gen;
    }
    const bool prev_w = t_in_parallel_worker;
    ParallelProvModCollector* prev_mc = t_par_mod_collector;
    ParallelCtryMutCollector* prev_cc = t_par_ctry_collector;
    const uint32_t prev_io = t_par_iter_order;
    const uint32_t prev_ii = t_par_inner_prov_idx;
    const uint32_t prev_sq = t_par_mod_sub_seq;
    const uint32_t prev_cq = t_par_ctry_sub_seq;
    const size_t   prev_am = t_par_added_mods.size();
    t_in_parallel_worker = true;
    t_par_mod_collector  = ctx->mod_collector;
    t_par_ctry_collector = ctx->ctry_collector;
    t_par_iter_order     = static_cast<uint32_t>(idx);
    t_par_inner_prov_idx = 0u;
    t_par_mod_sub_seq    = 0u;
    t_par_ctry_sub_seq   = 0u;
    const int32_t pid = ctx->pids[idx];
    FlatTable* ptbl = &g_prov_tables[pid];
    void* pcv = reinterpret_cast<void*>(ctx->prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables);
    EnsureImported(ptbl, pcv);
    *reinterpret_cast<int32_t*>(tl_wscope + 0x28) = pid;
    if (ctx->jfn) {
        ctx->jfn(ptbl, ptbl, tl_wscope, ctx->arg3, &g_jit_runtime);
    } else if (ctx->prep_blk) {
        ExecuteBlockVmDirect(ctx->prep_blk, ptbl, ptbl, tl_wscope, ctx->arg3);
    }
    t_par_added_mods.resize(prev_am);
    t_par_ctry_sub_seq   = prev_cq;
    t_par_mod_sub_seq    = prev_sq;
    t_par_inner_prov_idx = prev_ii;
    t_par_iter_order     = prev_io;
    t_par_ctry_collector = prev_cc;
    t_par_mod_collector  = prev_mc;
    t_in_parallel_worker = prev_w;
}

void ParOuterRegionTask(void* ctx_v, int32_t idx, std::atomic<int32_t>* ) {
    const auto* ctx = reinterpret_cast<const ParallelJitJobCtx*>(ctx_v);
    thread_local alignas(16) uint8_t tl_wscope[0x100];
    thread_local uint64_t            tl_wscope_gen = 0;
    if (tl_wscope_gen != ctx->dispatch_gen) {
        memcpy(tl_wscope, ctx->template_scope, 0xD0);
        tl_wscope_gen = ctx->dispatch_gen;
    }
    const bool prev_w = t_in_parallel_worker;
    ParallelProvModCollector* prev_mc = t_par_mod_collector;
    ParallelCtryMutCollector* prev_cc = t_par_ctry_collector;
    const uint32_t prev_io = t_par_iter_order;
    const uint32_t prev_ii = t_par_inner_prov_idx;
    const uint32_t prev_sq = t_par_mod_sub_seq;
    const uint32_t prev_cq = t_par_ctry_sub_seq;
    const size_t   prev_am = t_par_added_mods.size();
    t_in_parallel_worker = true;
    t_par_mod_collector  = ctx->mod_collector;
    t_par_ctry_collector = ctx->ctry_collector;
    t_par_iter_order     = ctx->orig_idxs ? ctx->orig_idxs[idx] : static_cast<uint32_t>(idx);
    t_par_inner_prov_idx = 0u;
    t_par_mod_sub_seq    = 0u;
    t_par_ctry_sub_seq   = 0u;
    *reinterpret_cast<int32_t*>(tl_wscope + 0x28)  = ctx->pids[idx];
    *reinterpret_cast<uint16_t*>(tl_wscope + 0x2C) = 0x2D2D;
    *reinterpret_cast<uint32_t*>(tl_wscope + 0x2E) = 0x2D;
    *reinterpret_cast<uint16_t*>(tl_wscope + 0x32) = 0;
    ExecutePreparedBlock(ctx->prep_blk, ctx->eff_void, tl_wscope, ctx->arg3);
    t_par_added_mods.resize(prev_am);
    t_par_ctry_sub_seq   = prev_cq;
    t_par_mod_sub_seq    = prev_sq;
    t_par_inner_prov_idx = prev_ii;
    t_par_iter_order     = prev_io;
    t_par_ctry_collector = prev_cc;
    t_par_mod_collector  = prev_mc;
    t_in_parallel_worker = prev_w;
}

alignas(64) ParallelJitState g_par_pool{};

void __fastcall DetourCompoundEffect(void* eff, void* scope, uint64_t a3, uint64_t a4);
bool __fastcall DetourHasProvModTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4);
bool __fastcall DetourHasCtryModTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4);
bool __fastcall DetourScopeSwitchTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4);
void __fastcall DetourScopeSwitchEffect(void* eff, void* scope, uint64_t a3, uint64_t a4);
bool __fastcall DetourHasProvFlag(void* trig_void, void* scope, uint64_t a3, uint64_t a4);
bool __fastcall DetourHasCountryFlag(void* trig_void, void* scope, uint64_t a3, uint64_t a4);
bool ProvHasModDef(const uint8_t* prov, void* mod_def);
bool EmitEffectIR(void* child_void, std::vector<MicroOp>& out_ops,
                  uint32_t& pure_cnt, uint32_t& if_cnt, int depth);

__forceinline int32_t GetCurrentYearCached(uintptr_t gs) {
    if (!gs) return 0;
    const int32_t raw_date = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
    thread_local int32_t t_raw = static_cast<int32_t>(0x80000000u);
    thread_local int32_t t_yr  = 0;
    if (raw_date != t_raw) {
        t_yr  = g_fn_get_date_year(reinterpret_cast<const void*>(gs + eu4::OFF_GameState_Date));
        t_raw = raw_date;
    }
    return t_yr;
}

#include "var_accel_ir.inl"
#include "var_accel_events.inl"
#include "var_accel_disasters_gov.inl"
#include "var_accel_tsw_diplo.inl"
#include "var_accel_vars.inl"
#include "var_accel_save.inl"
#include "var_accel_modbatch.inl"
#include "var_accel_events_cb.inl"

static void CommitParallelCtryMutCollector(ParallelCtryMutCollector& col) {
    if (col.TotalCount() == 0u) return;
    std::vector<ParallelCtryMutItem> merged;
    col.MergeSorted(merged);

    bool any_var_written = false;
    uint64_t committed = 0u;
    for (const auto& it : merged) {
        switch (it.op) {
            case ParallelCtryMutOp::VarSet:
            case ParallelCtryMutOp::VarAdd:
            case ParallelCtryMutOp::VarSub:
            case ParallelCtryMutOp::VarMul:
            case ParallelCtryMutOp::VarDiv:
            case ParallelCtryMutOp::VarSetFromCtryVar:
            case ParallelCtryMutOp::VarAddFromCtryVar:
            case ParallelCtryMutOp::VarSubFromCtryVar:
            case ParallelCtryMutOp::VarMulFromCtryVar:
            case ParallelCtryMutOp::VarDivFromCtryVar: {
                if (it.cid < 0 || static_cast<uint32_t>(it.cid) >= kMaxCountries || it.var_id == 0u) break;
                void* cv = nullptr;
                FlatTable* tbl = ResolveCountryTable(it.cid, cv);
                if (!tbl || !cv) break;
                EnsureImported(tbl, cv);
                const bool from_var = (static_cast<uint8_t>(it.op) >= static_cast<uint8_t>(ParallelCtryMutOp::VarSetFromCtryVar));
                const int32_t rhs = from_var ? FlatGetNoImport(tbl, it.rhs_var_id) : it.val;
                int32_t res = rhs;
                if (it.op != ParallelCtryMutOp::VarSet && it.op != ParallelCtryMutOp::VarSetFromCtryVar) {
                    const int32_t lhs = FlatGetNoImport(tbl, it.var_id);
                    if (it.op == ParallelCtryMutOp::VarAdd || it.op == ParallelCtryMutOp::VarAddFromCtryVar) {
                        res = eu4::FixedAdd(lhs, rhs);
                    } else if (it.op == ParallelCtryMutOp::VarSub || it.op == ParallelCtryMutOp::VarSubFromCtryVar) {
                        res = eu4::FixedSub(lhs, rhs);
                    } else if (it.op == ParallelCtryMutOp::VarMul || it.op == ParallelCtryMutOp::VarMulFromCtryVar) {
                        res = eu4::FixedMul(lhs, rhs);
                    } else {
                        int32_t d = rhs;
                        if (d == 0) {
                            d = 1;
                            g_div0_fast_cnt.fetch_add(1u, std::memory_order_relaxed);
                        }
                        res = eu4::FixedDiv(lhs, d);
                    }
                }
                FlatSetNoImport(tbl, it.var_id, res);
                any_var_written = true;
                ++committed;
                break;
            }
            case ParallelCtryMutOp::FlagSet: {
                if (it.eff_ptr && g_orig_set_ctry_flag && (it.ctry_tag >> 56) != 0ULL) {
                    alignas(16) uint8_t csc[0xD0];
                    InitCountryEventScope(csc, it.ctry_tag);
                    g_orig_set_ctry_flag(it.eff_ptr, csc, it.arg3, 0);
                    if (ScopeNeedsDtor(csc)) g_fn_cscope_dtor(csc);
                    ++committed;
                }
                break;
            }
            case ParallelCtryMutOp::FlagClr: {
                if (it.eff_ptr && g_orig_clr_ctry_flag && (it.ctry_tag >> 56) != 0ULL) {
                    alignas(16) uint8_t csc[0xD0];
                    InitCountryEventScope(csc, it.ctry_tag);
                    g_orig_clr_ctry_flag(it.eff_ptr, csc, it.arg3, 0);
                    if (ScopeNeedsDtor(csc)) g_fn_cscope_dtor(csc);
                    ++committed;
                }
                break;
            }
            case ParallelCtryMutOp::ModAdd: {
                if (it.eff_ptr && g_orig_add_ctry_mod && (it.ctry_tag >> 56) != 0ULL) {
                    alignas(16) uint8_t csc[0xD0];
                    InitCountryEventScope(csc, it.ctry_tag);
                    DetourAddCtryModEff(it.eff_ptr, csc, it.arg3, 0);
                    if (ScopeNeedsDtor(csc)) g_fn_cscope_dtor(csc);
                    ++committed;
                }
                break;
            }
        }
    }
    if (any_var_written) {
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        if (eu4_simcache::IsInAiForeignMinister()) {
            eu4_simcache::BumpDiploMemoEpoch();
        }
    }
    g_par_ctry_mut_committed += committed;
}

}

int32_t GetLocalVarDepthFast() { return FastGetLocalVarDepth(); }
uint16_t InternAstStr(const eu4::MsvcString* ast_str) { return InternAstString(ast_str); }
FlatTable* GetProvTable(int32_t pid, void*& out_cv) { return ResolveProvTable(pid, out_cv); }
FlatTable* GetCountryTable(int16_t cid, void*& out_cv) { return ResolveCountryTable(cid, out_cv); }
int32_t ReadFlatVar(FlatTable* tbl, void* cv, uint16_t var_id) { return FlatGet(tbl, cv, var_id); }
bool HasProvinceFlagFast(int32_t pid, uint16_t flag_id) {
    HOT_INC(g_simd_flag_checks);
    if (eu4_xray::IsDeepXRayEnabled()) eu4_xray::RecordFeb1Flag(eu4_xray::FSRC_MT_LOOP, flag_id);
    return CheckProvFlagSimd(pid, flag_id);
}
bool IsVerifyMode() { return g_cfg.verify_mode; }
bool IsAnyFlatBypass() { return AnyFlatBypass(); }
bool IsInParallelWorker() { return t_in_parallel_worker; }
bool IsParallelPoolActive() { return g_parallel_active_cnt.load(std::memory_order_acquire) > 0u; }
uint32_t GetProvFlagIndexGen() { return g_prov_flag_idx_gen.load(std::memory_order_acquire); }
void NoteParInnerProvStep() noexcept {
    if (t_in_parallel_worker) {
        ++t_par_inner_prov_idx;
        t_par_ctry_sub_seq = 0u;
    }
}
bool IsLogBenchEnabled() { return g_cfg.log_bench; }
void* ResolveFastTrigFn(void* trig) {
    if (!trig) return nullptr;
    return ResolveDirectTrigFn(*reinterpret_cast<const uintptr_t*>(trig), false);
}
bool IsBatchSafeTrigger(void* trig) {
    if (!trig) return true;
    return IsBatchSafeTriggerTree(trig, 0);
}
void AppendAccelLog(const char* line) { LogLine(g_cfg.log_path, line); }

void ExecuteCompoundFast(void* compound_eff, void* scope, uint64_t arg3) {
    if (g_cfg.bytecode_effects && !g_cfg.verify_mode && FastGetLocalVarDepth() == 0) {
        CompiledBlock* blk = GetOrCompileBlock(compound_eff, false);
        if (blk && RunCompiledBlock(blk, scope, arg3)) return;
    }
    auto* ce = reinterpret_cast<const uint8_t*>(compound_eff);
    auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
    for (auto* p = beg; p < end; ++p) {
        void* ch = *p;
        if (!ch) continue;
        if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
            auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
            FlushDirtyEstatesInternal("compound_fast_fb", reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base);
        }
        auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
        auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
        fn(ch, scope, arg3, 0);
    }
}

CompiledBlock* PrepareCompoundBlock(void* compound_eff) {
    if (g_cfg.bytecode_effects && !g_cfg.verify_mode && !AnyFlatBypass() && FastGetLocalVarDepth() == 0) {
        return GetOrCompileBlock(compound_eff, false, true);
    }
    return nullptr;
}

void ExecutePreparedBlock(CompiledBlock* blk, void* compound_eff, void* scope, uint64_t arg3) {
    if (blk && blk->pure_var_ops >= 2u && !AnyFlatBypass() && RunCompiledBlock(blk, scope, arg3)) return;
    auto* ce = reinterpret_cast<const uint8_t*>(compound_eff);
    auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
    for (auto* p = beg; p < end; ++p) {
        void* ch = *p;
        if (!ch) continue;
        if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
            auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
            FlushDirtyEstatesInternal("compound_prep_fb", reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base);
        }
        auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
        auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
        fn(ch, scope, arg3, 0);
    }
}

static bool IsReadOnlyOwnedByFlags(uint32_t flags) noexcept {
    if ((flags & 0x4000u) == 0u) return true;
    const uint32_t sb = flags & ~0x4000u;
    // Verified from eu4.exe +0xB979B0 (TrigGetSrcCountry): pure read-only scope/owner/event_target resolvers.
    return sb == 0x0001u || sb == 0x0002u || sb == 0x0004u || sb == 0x0008u ||
           sb == 0x0010u || sb == 0x0020u || sb == 0x0080u || sb == 0x0100u ||
           sb == 0x0400u || sb == 0x0800u || sb == 0x1000u;
}

static bool IsReadOnlyParallelTrig(const void* trig, uintptr_t vt) {
    if (g_vtbl_trig_num_of_loans != 0u && vt == g_vtbl_trig_num_of_loans) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(tr + 0x60u);
        return (flags & 0x4000u) == 0u || tr[0x4Fu] != 0u;
    }
    if (vt == g_vtbl_trig_ctry_e1c) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(tr + 0x60u);
        return (flags & 0x4000u) == 0u || tr[0x4Fu] != 0u;
    }
    if (vt == g_vtbl_trig_government) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        return (*reinterpret_cast<void* const*>(tr + 0x70u) != nullptr) ||
               ((*reinterpret_cast<const uint32_t*>(tr + 0x60u) & 0x4000u) == 0u);
    }
    if (g_vtbl_trig_same_trade_node != 0u && vt == g_vtbl_trig_same_trade_node) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        if (*reinterpret_cast<const int32_t*>(tr + 0x68u) > 0) return true;
        const uint32_t sb = *reinterpret_cast<const uint32_t*>(tr + 0x60u) & ~0x4000u;
        return sb == 0x0002u || sb == 0x0004u || sb == 0x0008u || sb == 0x0010u;
    }
    if (g_vtbl_trig_prov_group != 0u && vt == g_vtbl_trig_prov_group) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (vt == g_vtbl_trig_owned_by ||
        (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) ||
        (g_vtbl_trig_is_core != 0u && vt == g_vtbl_trig_is_core)) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_controlled_by != 0u && vt == g_vtbl_trig_controlled_by) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x2000u) == 0u && IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_development != 0u && vt == g_vtbl_trig_development) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigTag)) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        return ((*reinterpret_cast<const uint64_t*>(tr + 0x48u)) >> 56) != 0ULL;
    }
    return vt == g_vtbl_trig_is_year || vt == g_vtbl_has_glob_flag ||
           vt == g_vtbl_trig_prov_ptr || vt == g_vtbl_has_prov_mod ||
           vt == g_vtbl_has_ctry_mod || vt == g_vtbl_trig_ai ||
           vt == g_vtbl_trig_is_at_war || vt == g_vtbl_trig_is_subj ||
           vt == g_vtbl_trig_subj_of_type1 ||
           vt == g_vtbl_trig_ctry_int || vt == g_vtbl_trig_relig_tol ||
           vt == g_vtbl_prov_flag || vt == g_vtbl_ctry_flag ||
           vt == g_vtbl_trig_is_capital || vt == g_vtbl_trig_always ||
           vt == g_vtbl_trig_is_city ||
           vt == g_vtbl_trig_is_city_raw || vt == g_vtbl_trig_is_colony ||
           vt == g_vtbl_trig_prov958_bit6 || vt == g_vtbl_trig_prov_bit3 ||
           vt == g_vtbl_trig_prov_ptr550 || vt == g_vtbl_trig_prov_ptr388 ||
           vt == g_vtbl_trig_has_building || vt == g_vtbl_trig_exists_tag ||
           vt == g_vtbl_trig_inst_prog || vt == g_vtbl_trig_had_pflag || vt == g_vtbl_trig_area ||
           vt == g_vtbl_trig_continent || vt == g_vtbl_trig_num_of_cities || vt == g_vtbl_trig_has_any_dis ||
           vt == g_vtbl_trig_is_eoc || vt == g_vtbl_trig_is_emperor ||
           vt == g_vtbl_trig_current_age || vt == g_vtbl_trig_is_month ||
           vt == g_vtbl_trig_prov_estate ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCtryIdea) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigHasInstitution) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_HasDlcTrig) ||
           (g_vtbl_trig_former_colonial != 0u && vt == g_vtbl_trig_former_colonial) ||
           (g_vtbl_trig_is_island != 0u && vt == g_vtbl_trig_is_island) ||
           (g_vtbl_trig_owner_acc_cult != 0u && vt == g_vtbl_trig_owner_acc_cult) ||
           (g_vtbl_trig_is_part_hre != 0u && vt == g_vtbl_trig_is_part_hre) ||
           (g_vtbl_trig_owner_culture != 0u && vt == g_vtbl_trig_owner_culture) ||
           (g_vtbl_trig_is_revolutionary != 0u && vt == g_vtbl_trig_is_revolutionary) ||
           (g_vtbl_trig_gov_attr_bool != 0 && vt == g_vtbl_trig_gov_attr_bool);
}

static bool IsStrictlyWorkerSafeProvTrig(const void* trig, uintptr_t vt) {
    if (vt == g_vtbl_trig_owned_by ||
        (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) ||
        (g_vtbl_trig_is_core != 0u && vt == g_vtbl_trig_is_core)) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_controlled_by != 0u && vt == g_vtbl_trig_controlled_by) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x2000u) == 0u && IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_development != 0u && vt == g_vtbl_trig_development) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (g_vtbl_trig_prov_group != 0u && vt == g_vtbl_trig_prov_group) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (g_vtbl_trig_same_trade_node != 0u && vt == g_vtbl_trig_same_trade_node) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        if (*reinterpret_cast<const int32_t*>(tr + 0x68u) > 0) return true;
        const uint32_t sb = *reinterpret_cast<const uint32_t*>(tr + 0x60u) & ~0x4000u;
        return sb == 0x0002u || sb == 0x0004u || sb == 0x0008u || sb == 0x0010u;
    }
    return vt == g_vtbl_trig_is_year || vt == g_vtbl_has_glob_flag ||
           vt == g_vtbl_trig_current_age || vt == g_vtbl_trig_is_month ||
           vt == g_vtbl_trig_is_capital || vt == g_vtbl_has_prov_mod ||
           vt == g_vtbl_prov_flag || vt == g_vtbl_trig_always ||
           vt == g_vtbl_trig_is_city || vt == g_vtbl_trig_is_city_raw ||
           vt == g_vtbl_trig_is_colony ||
           vt == g_vtbl_trig_prov958_bit6 || vt == g_vtbl_trig_prov_bit3 ||
           vt == g_vtbl_trig_prov_ptr550 || vt == g_vtbl_trig_prov_ptr388 ||
           vt == g_vtbl_trig_has_building || vt == g_vtbl_trig_inst_prog ||
           vt == g_vtbl_trig_had_pflag || vt == g_vtbl_trig_prov_estate ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCtryIdea) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_HasDlcTrig) ||
           (g_vtbl_trig_is_island != 0u && vt == g_vtbl_trig_is_island) ||
           (g_vtbl_trig_owner_acc_cult != 0u && vt == g_vtbl_trig_owner_acc_cult) ||
           (g_vtbl_trig_is_part_hre != 0u && vt == g_vtbl_trig_is_part_hre) ||
           (g_vtbl_trig_is_home_owner_area != 0u && vt == g_vtbl_trig_is_home_owner_area) ||
           (g_vtbl_trig_owner_culture != 0u && vt == g_vtbl_trig_owner_culture);
}

static bool RecordStaticProvRead(OuterRegionInfo& info, int32_t spid) noexcept {
    if (spid <= 0 || static_cast<uint32_t>(spid) >= kMaxProvinces) {
        info.static_prov_overflow = true;
        return false;
    }
    for (uint8_t i = 0; i < info.static_prov_read_cnt; ++i) {
        if (info.static_prov_reads[i] == spid) return true;
    }
    if (info.static_prov_read_cnt < 8u) {
        info.static_prov_reads[info.static_prov_read_cnt++] = spid;
        return true;
    }
    info.static_prov_overflow = true;
    return false;
}

static bool ExportVarDependsOnProvMod(const void* eff_void) noexcept {
    if (!eff_void) return true;
    const auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
    if (*reinterpret_cast<void* const*>(ce + 0x4B0u) != nullptr) return true; // trigger_value: arbitrary
    const int32_t who_tok = *reinterpret_cast<const int32_t*>(ce + 0x78u);
    const bool who_is_ctry = (ce[0x78u + 0x213u] != 0u) ||
                             who_tok == 0x2841 || who_tok == 0x2842 || who_tok == 0x2CB6;
    const int32_t mod_id = *reinterpret_cast<const int32_t*>(ce + 0x4A8u);
    if (mod_id != 0x286) {
        // modifier_value: country modifier (ctry+0x28C0) is independent of deferred prov mod muts;
        // province modifier (prov+0x998) depends on seen_prov_mod_mut!
        return !who_is_ctry;
    }
    const auto* vs = reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u);
    if (!vs || vs->size == 0u || vs->size > 48u) return true;
    const char* s = vs->c_str();
    if (!s) return true;
    // Numeric literal string (e.g. "0", "1.5", "-2") never depends on province modifiers.
    if ((s[0] >= '0' && s[0] <= '9') || s[0] == '-' || s[0] == '+') return false;
    const size_t n = vs->size;
    auto eq = [&](const char* lit) noexcept -> bool {
        return std::strlen(lit) == n && std::memcmp(s, lit, n) == 0;
    };
    // Verified pure province export fields from eu4.exe +0x6A87D0 (independent of prov+0x998):
    if (eq("base_tax") || eq("base_production") || eq("base_manpower") ||
        eq("development") || eq("nationalism") || eq("culture") || eq("religion") ||
        eq("province_id") || eq("trade_goods") || eq("devastation") || eq("prosperity") ||
        eq("local_autonomy") || eq("is_city") || eq("is_capital") || eq("has_port")) {
        return false;
    }
    if (who_is_ctry) {
        // Verified pure country export fields from eu4.exe +0x6A7AF0 (independent of prov mods):
        if (eq("corruption") || eq("stability") || eq("treasury") || eq("num_of_cities") ||
            eq("army_tradition") || eq("navy_tradition") || eq("mercantilism") ||
            eq("overextension_percentage") || eq("inflation") || eq("num_of_ports") ||
            eq("num_of_total_ports") || eq("patriarch_authority") || eq("piety") ||
            eq("religious_unity") || eq("monarch_age") || eq("heir_age") || eq("consort_age") ||
            eq("ADM") || eq("DIP") || eq("MIL") || eq("prestige") || eq("legitimacy") ||
            eq("horde_unity") || eq("devotion") || eq("republican_tradition") ||
            eq("total_development") || eq("primary_culture") || eq("absolutism") ||
            eq("is_year") || eq("is_month") ||
            eq("adm_power") || eq("dip_power") || eq("mil_power") ||
            eq("adm_tech") || eq("dip_tech") || eq("mil_tech") ||
            eq("war_exhaustion") || eq("num_of_loans") || eq("num_of_allies") ||
            eq("num_of_subjects") || eq("num_of_vassals") || eq("government_rank") ||
            eq("manpower") || eq("sailors") || eq("army_size") || eq("navy_size") ||
            eq("splendor") || eq("reform_desire") || eq("karma") || eq("fervor") ||
            eq("church_power") || eq("doom") || eq("authority") || eq("imperial_authority") ||
            eq("mandate") || eq("harmony") || eq("isolationism") || eq("innovativeness")) {
            return false;
        }
    }
    return true;
}

// + N8.5: Exact check whether export_to_variable reads country modifiers (ctry+0x28C0).
// Eliminates false-positive seen_ctry_mod_read when exporting non-modifier scalar/province fields.
static bool ExportVarReadsCtryMod(const void* eff_void) noexcept {
    if (!eff_void) return true;
    const auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
    if (*reinterpret_cast<void* const*>(ce + 0x4B0u) != nullptr) return true;
    const int32_t who_tok = *reinterpret_cast<const int32_t*>(ce + 0x78u);
    const bool who_unset = (ce[0x78u + 0x213u] == 0u && ce[0x78u + 0x216u] == 0u && (who_tok == 0 || who_tok == 0xF));
    const bool who_is_ctry = (ce[0x78u + 0x213u] != 0u) ||
                             who_tok == 0x2841 || who_tok == 0x2842 || who_tok == 0x2CB6 ||
                             who_tok == 0x2CAC || who_tok == 0x35B4 || who_tok == 0x2939;
    const int32_t mod_id = *reinterpret_cast<const int32_t*>(ce + 0x4A8u);
    if (mod_id != 0x286) {
        // Province-scoped modifier_value (who unset, non-country) reads prov+0x998, not ctry+0x28C0.
        return who_is_ctry || !who_unset;
    }
    const auto* vs = reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u);
    if (!vs || vs->size == 0u || vs->size > 48u) return true;
    const char* s = vs->c_str();
    if (!s) return true;
    if ((s[0] >= '0' && s[0] <= '9') || s[0] == '-' || s[0] == '+') return false;
    const size_t n = vs->size;
    auto eq = [&](const char* lit) noexcept -> bool {
        return std::strlen(lit) == n && std::memcmp(s, lit, n) == 0;
    };
    if (eq("base_tax") || eq("base_production") || eq("base_manpower") ||
        eq("development") || eq("nationalism") || eq("culture") || eq("religion") ||
        eq("province_id") || eq("trade_goods") || eq("devastation") || eq("prosperity") ||
        eq("local_autonomy") || eq("is_city") || eq("is_capital") || eq("has_port") ||
        eq("corruption") || eq("stability") || eq("treasury") || eq("num_of_cities") ||
        eq("army_tradition") || eq("navy_tradition") || eq("mercantilism") ||
        eq("overextension_percentage") || eq("inflation") || eq("num_of_ports") ||
        eq("num_of_total_ports") || eq("patriarch_authority") || eq("piety") ||
        eq("religious_unity") || eq("monarch_age") || eq("heir_age") || eq("consort_age") ||
        eq("ADM") || eq("DIP") || eq("MIL") || eq("prestige") || eq("legitimacy") ||
        eq("horde_unity") || eq("devotion") || eq("republican_tradition") ||
        eq("total_development") || eq("primary_culture") || eq("absolutism") ||
        eq("is_year") || eq("is_month") ||
        eq("adm_power") || eq("dip_power") || eq("mil_power") ||
        eq("adm_tech") || eq("dip_tech") || eq("mil_tech") ||
        eq("war_exhaustion") || eq("num_of_loans") || eq("num_of_allies") ||
        eq("num_of_subjects") || eq("num_of_vassals") || eq("government_rank") ||
        eq("manpower") || eq("sailors") || eq("army_size") || eq("navy_size") ||
        eq("splendor") || eq("reform_desire") || eq("karma") || eq("fervor") ||
        eq("church_power") || eq("doom") || eq("authority") || eq("imperial_authority") ||
        eq("mandate") || eq("harmony") || eq("isolationism") || eq("innovativeness")) {
        return false;
    }
    return true;
}

__forceinline bool IsParallelSafeExportVar(const void* eff_void, int region_depth, uint8_t scope_sp = 1u,
                                           OuterRegionInfo* info = nullptr) noexcept {
    if (!eff_void) return false;
    const auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
    const int32_t who_tok  = *reinterpret_cast<const int32_t*>(ce + 0x78);
    const int32_t with_tok = *reinterpret_cast<const int32_t*>(ce + 0x290);
    // Proven from 0x6FDD20 (CScopeToken::IsSet): tok==0xF with byte[+0x213]==0 && byte[+0x216]==0
    // is UNSET (uses current scope identically to tok==0)!
    const bool who_no_et  = (ce[0x78u + 0x216u] == 0u);
    const bool with_no_et = (ce[0x290u + 0x216u] == 0u);
    bool who_ok = (ce[0x78 + 0x213] != 0) ||
                  (who_no_et &&
                   (who_tok == 0 || who_tok == 0xF || who_tok == 0x29C6 ||
                    who_tok == 0x2841 || who_tok == 0x2842 ||
                    who_tok == 0x2CB6 ||
                    who_tok == 0x2CAC || who_tok == 0x35B4 || who_tok == 0x2939 ||
                    (who_tok == 0x2A01 && !ExportVarDependsOnProvMod(eff_void)) ||
                    ((region_depth >= 1 || scope_sp >= 2u) && who_tok == 0x2D99)));
    if (!who_ok && who_no_et && (who_tok == 0x2D98 || who_tok == 0x2992) && info != nullptr) {
        info->reads_root_from = true;
        who_ok = true;
    }
    if (!who_ok && who_no_et && who_tok == 0xC && info != nullptr) {
        const int32_t spid = *reinterpret_cast<const int32_t*>(ce + 0x78u + 0x208u);
        who_ok = RecordStaticProvRead(*info, spid);
    }
    const bool with_ok = (ce[0x290 + 0x213] == 0 && with_no_et && (with_tok == 0 || with_tok == 0xF));
    return (*reinterpret_cast<void* const*>(ce + 0x4B0) == nullptr) && who_ok && with_ok;
}

static void PreWarmParallelCountryReadState() {
    // Pre-warm lazy default/fallback government singletons once on Main thread so TRIG +0x1CF7490 is 100% read-only in workers.
    if (g_fn_get_fb_gov)  (void)g_fn_get_fb_gov();
    if (g_fn_get_def_gov) (void)g_fn_get_def_gov();

    // Pre-import all active or variable-bearing country FlatTables (including dead global-holder tags like AAA)
    // on Main thread so read-only country triggers/vars inside parallel workers never race on lazy import.
    if (g_country_tables) {
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
        const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
        if (carr && ccnt > 0) {
            const int32_t lim = (ccnt < static_cast<int32_t>(kMaxCountries)) ? ccnt : static_cast<int32_t>(kMaxCountries);
            for (int32_t cid = 0; cid < lim; ++cid) {
                const uintptr_t cptr = carr[cid];
                if (!cptr) continue;
                void* cv = reinterpret_cast<void*>(cptr + eu4::OFF_Country_Variables);
                const bool live = (*reinterpret_cast<const int32_t*>(cptr + 0x1344) > 0);
                const uint64_t var_sz = *reinterpret_cast<const uint64_t*>(cptr + eu4::OFF_Country_Variables + 0x20);
                if (live || var_sz > 0ULL) {
                    EnsureImported(&g_country_tables[cid], cv);
                }
            }
        }
    }
}

// Scope kind stack for sound parallel AST analysis:
// 0 = exclusive province owned by current worker, 1 = shared read-only country,
// 2 = shared read-only province (e.g. capital_scope), 3 = shared read-only unknown (ROOT/FROM).
enum ParScopeKind : uint8_t {
    PSK_EXCL_PROV    = 0,
    PSK_SHARED_CTRY  = 1,
    PSK_SHARED_PROV  = 2,
    PSK_SHARED_UNK   = 3,
    PSK_SHARED_IMMUT = 4, // event_target: scope (may alias another worker's prov -> ONLY immutable reads!)
};

struct ParWalkState {
    ParScopeKind  stack[24]{ PSK_EXCL_PROV };
    uint8_t       sp                   = 1u;
    bool          seen_prov_mod_mut    = false;
    bool          seen_export_var      = false;
    bool          in_loop              = false;
    bool          used_deferred_mut    = false;
    // + I2 + J3c: exact per-var_id and per-flag_id country R/W disjointness proof.
    bool          allow_ctry_mut       = false;
    SmallVarIdSet ctry_var_reads{};
    SmallVarIdSet ctry_var_writes{};
    SmallVarIdSet ctry_flag_reads{};
    SmallVarIdSet ctry_flag_writes{};
    bool          seen_ctry_mod_read   = false;
    bool          seen_ctry_mod_mut    = false;
    bool          outer_limit_other_prov_read = false;
    SmallVarIdSet outer_prov_var_reads{};
    SmallVarIdSet outer_prov_flag_reads{};
    bool          outer_seen_prov_mod_read = false;
    SmallVarIdSet inner_prov_var_writes{};
    SmallVarIdSet inner_prov_flag_writes{};
    bool          inner_seen_prov_mod_mut = false;

    __forceinline ParScopeKind Top() const noexcept { return stack[sp - 1u]; }
    __forceinline bool Push(ParScopeKind k) noexcept {
        if (sp >= 24u) return false;
        stack[sp++] = k;
        return true;
    }
    __forceinline void Pop() noexcept { if (sp > 1u) --sp; }
};

static bool IsParallelSafeCultOrGroupTrig(const void* trig, int region_depth, const ParWalkState& st,
                                          size_t field_off = 0x68u) noexcept {
    // Verified on eu4.exe +0x6FCFB0 (ResolveRelig / primary_culture), +0x6FD230 (ResolveReligGrp / culture_group),
    // +0x6FD2C0 (ResolveCult / religion), +0x6FD520 (ResolveCultGrp / religion_group):
    // Require s[0x18]==0 (no var-indexed lookup), s[0x1B]==0, s[0x1C]==0, s[0x1D]==0 (no export), s[0x1E]==0 (no rebel),
    // and if s[0x1A]!=0 (scope ref), allow only ROOT(0x2D98), FROM(0x2992), current(0x29C6), or inner PREV(0x2D99).
    const uint8_t* s = reinterpret_cast<const uint8_t*>(trig) + field_off;
    if (s[0x18] != 0u || s[0x1B] != 0u || s[0x1C] != 0u || s[0x1D] != 0u || s[0x1E] != 0u) return false;
    if (s[0x1A] != 0u) {
        const int32_t tok = *reinterpret_cast<const int32_t*>(s + 0x14u);
        if (tok == 0x2D98 || tok == 0x2992 || tok == 0x29C6) return true;
        if (tok == 0x2D99 && (st.sp >= 2u || region_depth >= 1)) return true;
        return false;
    }
    return true;
}

static bool IsImmutableParallelTrig(const void* trig, uintptr_t vt) noexcept {
    // Strictly excludes mutable per-province/per-country vars, flags, and modifiers.
    if (vt == g_vtbl_trig_owned_by ||
        (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) ||
        (g_vtbl_trig_is_core != 0u && vt == g_vtbl_trig_is_core)) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_controlled_by != 0u && vt == g_vtbl_trig_controlled_by) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x2000u) == 0u && IsReadOnlyOwnedByFlags(flags);
    }
    if (g_vtbl_trig_development != 0u && vt == g_vtbl_trig_development) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (g_vtbl_trig_prov_group != 0u && vt == g_vtbl_trig_prov_group) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
        return (flags & 0x4000u) == 0u;
    }
    if (vt == g_vtbl_trig_government) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        return (*reinterpret_cast<void* const*>(tr + 0x70u) != nullptr) ||
               ((*reinterpret_cast<const uint32_t*>(tr + 0x60u) & 0x4000u) == 0u);
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigTag)) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        return ((*reinterpret_cast<const uint64_t*>(tr + 0x48u)) >> 56) != 0ULL;
    }
    return vt == g_vtbl_trig_always || vt == g_vtbl_trig_is_year || vt == g_vtbl_trig_is_month ||
           vt == g_vtbl_trig_current_age || vt == g_vtbl_has_glob_flag ||
           vt == g_vtbl_trig_is_capital || vt == g_vtbl_trig_is_city || vt == g_vtbl_trig_is_city_raw ||
           vt == g_vtbl_trig_is_colony || vt == g_vtbl_trig_area || vt == g_vtbl_trig_continent ||
           vt == g_vtbl_trig_ai || vt == g_vtbl_trig_is_at_war || vt == g_vtbl_trig_is_subj ||
           vt == g_vtbl_trig_subj_of_type1 ||
           vt == g_vtbl_trig_is_eoc || vt == g_vtbl_trig_is_emperor || vt == g_vtbl_trig_num_of_cities ||
           vt == g_vtbl_trig_exists_tag || vt == g_vtbl_trig_has_building ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_HasDlcTrig) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCtryIdea) ||
           vt == (g_eu4_base + eu4::RVA_Vtbl_TrigHasInstitution) ||
           (g_vtbl_trig_is_island != 0u && vt == g_vtbl_trig_is_island) ||
           (g_vtbl_trig_owner_acc_cult != 0u && vt == g_vtbl_trig_owner_acc_cult) ||
           (g_vtbl_trig_owner_culture != 0u && vt == g_vtbl_trig_owner_culture) ||
           (g_vtbl_trig_is_part_hre != 0u && vt == g_vtbl_trig_is_part_hre) ||
           (g_vtbl_trig_is_revolutionary != 0u && vt == g_vtbl_trig_is_revolutionary);
}

static void NoteTswCountryReads(const TrigSwitchCompiled* comp, ParWalkState& st) noexcept {
    if (!comp) return;
    const TswKind k = comp->kind;
    if (k == TSW_CTRY_FLAG) {
        if (comp->keys.empty()) {
            st.ctry_flag_reads.any = true;
        } else {
            for (uint64_t kv : comp->keys) {
                st.ctry_flag_reads.InsertFlagId(static_cast<uint16_t>(kv));
            }
        }
    } else if (k == TSW_CTRY_MOD || k == TSW_CTRY_E1C || k == TSW_CTRY_1C7C ||
               k == TSW_CTRY_D18_6 || k == TSW_CTRY_D18_5 || k == TSW_CTRY_D18_4 || k == TSW_CTRY_D18_3) {
        st.seen_ctry_mod_read = true;
    }
}

static bool ClassifyStaticCrossScopeVarEff(void* eff, int32_t& out_spid, bool& out_is_static_ctry) {
    out_spid = 0;
    out_is_static_ctry = false;
    if (!eff || !g_fn_token_to_str || !g_fn_eff_src_country || !g_fn_eff_src_prov) return false;
    const auto* ce = reinterpret_cast<const uint8_t*>(eff);
    const int32_t tok = *reinterpret_cast<const int32_t*>(ce + 0x30u);
    if (tok == 0x165 || tok <= 0) return false;
    const eu4::MsvcString* ms = g_fn_token_to_str(tok);
    if (!ms || ms->size == 0u || ms->size > 16u) return false;
    const char* s = ms->c_str();
    if (!s) return false;

    bool all_digits = true;
    int32_t val = 0;
    for (size_t i = 0; i < ms->size; ++i) {
        if (s[i] < '0' || s[i] > '9') { all_digits = false; break; }
        val = val * 10 + (s[i] - '0');
        if (val >= static_cast<int32_t>(kMaxProvinces)) { all_digits = false; break; }
    }
    if (all_digits && val > 0 && val < static_cast<int32_t>(kMaxProvinces)) {
        out_spid = val;
        return true;
    }
    if (ms->size == 3u) {
        bool valid_tag_chars = true;
        bool has_alpha = false;
        for (size_t i = 0; i < 3u; ++i) {
            const char c = s[i];
            if (c >= 'A' && c <= 'Z') has_alpha = true;
            else if (c < '0' || c > '9') { valid_tag_chars = false; break; }
        }
        if (valid_tag_chars && has_alpha) {
            alignas(16) uint8_t dummy_sc[0xD0];
            InitCountryEventScope(dummy_sc, 0ULL);
            uint64_t tag_out = 0ULL;
            g_fn_eff_src_country(eff, &tag_out, dummy_sc);
            const int32_t pid_out = g_fn_eff_src_prov(eff, dummy_sc);
            if (ScopeNeedsDtor(dummy_sc)) g_fn_cscope_dtor(dummy_sc);
            if ((tag_out >> 56) != 0ULL && pid_out == 0) {
                out_is_static_ctry = true;
                return true;
            }
        }
    }
    return false;
}

static bool WalkParallelTrigSafe(void* trig, int region_depth, int depth, OuterRegionInfo& info, ParWalkState& st);
static void WalkParallelEffAst(void* eff, int region_depth, int depth, OuterRegionInfo& info, ParWalkState& st);

static void RecordOuterLimitTriggerReads(const void* trig_void, ParWalkState& st, int d) {
    if (!trig_void || d > 8) {
        st.ctry_var_reads.any  = true;
        st.ctry_flag_reads.any = true;
        st.seen_ctry_mod_read  = true;
        st.outer_prov_var_reads.any  = true;
        st.outer_prov_flag_reads.any = true;
        st.outer_seen_prov_mod_read  = true;
        st.outer_limit_other_prov_read = true;
        return;
    }
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig_void);
    if (vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap ||
        (g_fn_and_eval != 0u && *reinterpret_cast<const uintptr_t*>(vt + 0x30u) == g_fn_and_eval)) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08u);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14u);
        if (!arr || cnt < 0 || cnt > 64) {
            st.ctry_var_reads.any  = true;
            st.ctry_flag_reads.any = true;
            st.seen_ctry_mod_read  = true;
            st.outer_prov_var_reads.any  = true;
            st.outer_prov_flag_reads.any = true;
            st.outer_seen_prov_mod_read  = true;
            st.outer_limit_other_prov_read = true;
            return;
        }
        for (int32_t k = 0; k < cnt; ++k) RecordOuterLimitTriggerReads(arr[k], st, d + 1);
        return;
    }
    if (vt == g_vtbl_chk || vt == g_vtbl_iseq) {
        const auto* tb = reinterpret_cast<const uint8_t*>(trig_void);
        const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x68u));
        if (lhs_id != 0u) st.outer_prov_var_reads.Insert(lhs_id);
        else st.outer_prov_var_reads.any = true;
        if (*reinterpret_cast<const uint64_t*>(tb + 0x98u) != 0ULL) {
            const uint16_t rhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x88u));
            if (rhs_id != 0u) st.outer_prov_var_reads.Insert(rhs_id);
            else st.outer_prov_var_reads.any = true;
        }
    } else if (vt == g_vtbl_prov_flag) {
        const auto* tb = reinterpret_cast<const uint8_t*>(trig_void);
        if (*reinterpret_cast<const uint64_t*>(tb + 0x80u) == 0ULL) {
            st.outer_prov_flag_reads.InsertFlagId(*reinterpret_cast<const uint16_t*>(tb + 0x68u));
        } else {
            st.outer_prov_flag_reads.any = true;
        }
    } else if (vt == g_vtbl_trig_had_pflag) {
        st.outer_prov_flag_reads.any = true;
    } else if (vt == g_vtbl_has_prov_mod) {
        st.outer_seen_prov_mod_read = true;
    }
    OuterRegionInfo lim_dummy{};
    if (WalkParallelTrigSafe(const_cast<void*>(trig_void), 0, d, lim_dummy, st)) {
        if (lim_dummy.static_prov_read_cnt > 0u || lim_dummy.reads_root_from ||
            lim_dummy.reads_prev || lim_dummy.has_region) {
            st.outer_limit_other_prov_read = true;
        }
        return;
    }
    if (IsBatchSafeTriggerVtbl(vt)) {
        if (vt == g_vtbl_chk || vt == g_vtbl_iseq) {
            const auto* tb = reinterpret_cast<const uint8_t*>(trig_void);
            const uint32_t flags = *reinterpret_cast<const uint32_t*>(tb + 0x60u);
            const uint32_t sb = flags & ~0x4000u;
            const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x68u));
            if (lhs_id != 0u) st.ctry_var_reads.Insert(lhs_id);
            else st.ctry_var_reads.any = true;
            if (*reinterpret_cast<const uint64_t*>(tb + 0x98u) != 0ULL) {
                const uint16_t rhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x88u));
                if (rhs_id != 0u) st.ctry_var_reads.Insert(rhs_id);
                else st.ctry_var_reads.any = true;
            }
            if ((flags & 0x4000u) != 0u && sb != 0x0020u &&
                (d > 0 || !(sb == 0x0002u || sb == 0x0004u || sb == 0x0008u || sb == 0x0010u))) {
                st.outer_limit_other_prov_read = true;
            }
        } else if (vt == g_vtbl_ctry_flag) {
            const auto* tb = reinterpret_cast<const uint8_t*>(trig_void);
            if (*reinterpret_cast<const uint64_t*>(tb + 0x80u) == 0ULL) {
                st.ctry_flag_reads.InsertFlagId(*reinterpret_cast<const uint16_t*>(tb + 0x68u));
            } else {
                st.ctry_flag_reads.any = true;
            }
        } else if (vt == g_vtbl_has_ctry_mod) {
            st.seen_ctry_mod_read = true;
        }
        return;
    }
    st.ctry_var_reads.any  = true;
    st.ctry_flag_reads.any = true;
    st.seen_ctry_mod_read  = true;
    st.outer_prov_var_reads.any  = true;
    st.outer_prov_flag_reads.any = true;
    st.outer_seen_prov_mod_read  = true;
    st.outer_limit_other_prov_read = true;
}

static void RecordOuterLimitReadsForEffect(const void* eff_void, ParWalkState& st) {
    if (!eff_void) return;
    const auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
    auto* larr = *reinterpret_cast<void* const* const*>(ce + 0x40u);
    const int32_t lcnt = *reinterpret_cast<const int32_t*>(ce + 0x4Cu);
    if (lcnt <= 0) return;
    if (!larr || lcnt > 64) {
        st.ctry_var_reads.any  = true;
        st.ctry_flag_reads.any = true;
        st.seen_ctry_mod_read  = true;
        st.outer_prov_var_reads.any  = true;
        st.outer_prov_flag_reads.any = true;
        st.outer_seen_prov_mod_read  = true;
        st.outer_limit_other_prov_read = true;
        return;
    }
    for (int32_t i = 0; i < lcnt; ++i) {
        RecordOuterLimitTriggerReads(larr[i], st, 0);
    }
}

static bool IsWorkerSafeCompiledBlock(void* eff_void, CompiledBlock* blk, uintptr_t* out_blocker_vtbl = nullptr,
                                      uint8_t* out_tier = nullptr, OuterRegionInfo* out_req = nullptr) {
    if (!blk) return false;
    ParWalkState blk_pst{};
    blk_pst.allow_ctry_mut = true;
    RecordOuterLimitReadsForEffect(eff_void, blk_pst);
    OuterRegionInfo req_info{};
    req_info.tier = 0u;
    bool seen_loop_back = false;
    uint8_t tier = 0u;
    uintptr_t first_blk = 0u;

    for (uint32_t i = 0; i < blk->count; ++i) {
        const MicroOp& m = blk->ops[i];
        if (m.op == MOP_LOOP_DEC_JNZ) {
            seen_loop_back = true;
            blk_pst.in_loop = true;
            continue;
        }
        if (m.op == MOP_NATIVE_CHILD) {
            if (!m.native_ptr) {
                if (out_tier) *out_tier = 3u;
                return false;
            }
            uintptr_t vt = *reinterpret_cast<const uintptr_t*>(m.native_ptr);
            // + M3.2 + N8.5: Cross-scope read-only var ops (THIS, owner, controller, emperor, rev_target,
            // FROM, ROOT, PREV, event_target:, static country/province tag — validated at dispatch time!).
            if (vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub || vt == g_vtbl_mul ||
                vt == g_vtbl_div || vt == g_vtbl_round || vt == g_vtbl_mod) {
                const auto* ce = reinterpret_cast<const uint8_t*>(m.native_ptr);
                const uint32_t flags = *reinterpret_cast<const uint32_t*>(ce + 0x2Cu);
                const uint32_t sb = flags & ~0x400u;
                if ((flags & 0x400u) == 0u || sb == 0x0001u) {
                    continue;
                }
                if (sb == 0x0010u || sb == 0x0020u || sb == 0x0040u || sb == 0x0100u) {
                    const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                    blk_pst.ctry_var_reads.Insert(lhs_id);
                    continue;
                }
                if (sb == 0x0002u || sb == 0x0008u) {
                    const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                    blk_pst.ctry_var_reads.Insert(lhs_id);
                    req_info.reads_root_from = true;
                    continue;
                }
                if (sb == 0x0004u) {
                    const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                    blk_pst.ctry_var_reads.Insert(lhs_id);
                    req_info.reads_prev = true;
                    continue;
                }
                if (sb == 0u && !t_in_parallel_worker) {
                    const int32_t tok = *reinterpret_cast<const int32_t*>(ce + 0x30u);
                    if (tok == 0x165 && g_fn_eff_resolve_et != nullptr) {
                        bool recorded = false;
                        for (uint8_t k = 0; k < req_info.et_var_read_cnt; ++k) {
                            if (req_info.et_var_reads[k] == m.native_ptr) { recorded = true; break; }
                        }
                        if (!recorded) {
                            if (req_info.et_var_read_cnt < 8u) {
                                req_info.et_var_reads[req_info.et_var_read_cnt++] = m.native_ptr;
                                recorded = true;
                            } else {
                                req_info.static_prov_overflow = true;
                            }
                        }
                        if (recorded && !req_info.static_prov_overflow) {
                            const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                            blk_pst.ctry_var_reads.Insert(lhs_id);
                            continue;
                        }
                    }
                    int32_t spid = 0;
                    bool is_static_ctry = false;
                    if (ClassifyStaticCrossScopeVarEff(m.native_ptr, spid, is_static_ctry)) {
                        if (spid > 0) {
                            if (RecordStaticProvRead(req_info, spid)) continue;
                        } else if (is_static_ctry) {
                            const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                            blk_pst.ctry_var_reads.Insert(lhs_id);
                            continue;
                        }
                    }
                }
            }
            if ((vt == g_vtbl_set_prov_flag || vt == g_vtbl_clr_prov_flag) &&
                *reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(m.native_ptr) + 0x50) == 0) {
                continue;
            }
            if (vt == g_vtbl_rem_prov_mod && g_cfg.prov_mod_opt && g_fn_prov_rem_mod && g_fn_prov_calc_mod && !g_cfg.verify_mode) {
                blk_pst.seen_prov_mod_mut = true;
                continue;
            }
            if (vt == g_vtbl_add_prov_mod && g_cfg.prov_mod_opt && g_fn_prov_add_mod && g_fn_prov_calc_mod && g_fn_prov_calc_revolt && !g_cfg.verify_mode) {
                blk_pst.seen_prov_mod_mut = true;
                continue;
            }
            if (vt == g_vtbl_export_var && IsParallelSafeExportVar(m.native_ptr, 0, 1u, &req_info) &&
                (!blk_pst.seen_prov_mod_mut || !ExportVarDependsOnProvMod(m.native_ptr))) {
                if (ExportVarDependsOnProvMod(m.native_ptr)) blk_pst.seen_export_var = true;
                if (ExportVarReadsCtryMod(m.native_ptr)) blk_pst.seen_ctry_mod_read = true;
                continue;
            }
            if ((vt == g_vtbl_scope_switch_eff && g_orig_scope_switch_eff != nullptr) ||
                (vt == g_vtbl_trig_switch && g_orig_trig_switch != nullptr)) {
                OuterRegionInfo sub_info{};
                sub_info.tier = 0u;
                WalkParallelEffAst(m.native_ptr, 0, 0, sub_info, blk_pst);
                if (sub_info.tier == 0u && !sub_info.static_prov_overflow && !sub_info.has_region) {
                    bool merged_ok = true;
                    if (sub_info.reads_root_from) req_info.reads_root_from = true;
                    if (sub_info.reads_prev) req_info.reads_prev = true;
                    for (uint8_t s = 0; s < sub_info.static_prov_read_cnt && merged_ok; ++s) {
                        merged_ok = RecordStaticProvRead(req_info, sub_info.static_prov_reads[s]);
                    }
                    for (uint8_t e = 0; e < sub_info.et_var_read_cnt && merged_ok; ++e) {
                        bool dup = false;
                        for (uint8_t k = 0; k < req_info.et_var_read_cnt; ++k) {
                            if (req_info.et_var_reads[k] == sub_info.et_var_reads[e]) { dup = true; break; }
                        }
                        if (!dup) {
                            if (req_info.et_var_read_cnt < 8u) req_info.et_var_reads[req_info.et_var_read_cnt++] = sub_info.et_var_reads[e];
                            else merged_ok = false;
                        }
                    }
                    if (merged_ok) {
                        if (blk_pst.in_loop) seen_loop_back = true;
                        continue;
                    }
                }
                if (tier < 3u) tier = 3u;
                if (!first_blk) first_blk = (vt - g_eu4_base);
                if (!out_tier) return false;
                continue;
            }
            if (vt == g_vtbl_add_prov_mod || vt == g_vtbl_rem_prov_mod || vt == g_vtbl_export_var) {
                if (tier < 2u) tier = 2u;
            } else {
                if (tier < 3u) tier = 3u;
            }
            if (!first_blk) first_blk = (vt - g_eu4_base);
            if (!out_tier) return false;
        } else if (m.op == MOP_JZ_NATIVE_TRIG || m.op == MOP_JZ_DIRECT_BOOL2) {
            if (!m.native_ptr) {
                if (out_tier) *out_tier = 3u;
                return false;
            }
            uintptr_t vt = *reinterpret_cast<const uintptr_t*>(m.native_ptr);
            if (vt == g_vtbl_has_prov_mod &&
                *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(m.native_ptr) + 0x70) != nullptr) {
                if (tier < 3u) tier = 3u;
                if (!first_blk) first_blk = (vt - g_eu4_base) | (1ULL << 63);
                if (!out_tier) return false;
                continue;
            }
            if (IsStrictlyWorkerSafeProvTrig(m.native_ptr, vt)) continue;
            {
                OuterRegionInfo sub_info{};
                sub_info.tier = 0u;
                if (WalkParallelTrigSafe(m.native_ptr, 0, 0, sub_info, blk_pst) &&
                    sub_info.tier == 0u && !sub_info.static_prov_overflow) {
                    bool merged_ok = true;
                    if (sub_info.reads_root_from) req_info.reads_root_from = true;
                    if (sub_info.reads_prev) req_info.reads_prev = true;
                    for (uint8_t s = 0; s < sub_info.static_prov_read_cnt && merged_ok; ++s) {
                        merged_ok = RecordStaticProvRead(req_info, sub_info.static_prov_reads[s]);
                    }
                    if (merged_ok) continue;
                }
            }
            if (tier < 3u) tier = 3u;
            if (!first_blk) first_blk = (vt - g_eu4_base) | (1ULL << 63);
            if (!out_tier) return false;
        }
    }
    if (seen_loop_back && blk_pst.seen_prov_mod_mut && blk_pst.seen_export_var) {
        if (tier < 2u) tier = 2u;
        if (!first_blk) first_blk = (g_vtbl_export_var - g_eu4_base);
    }
    if (req_info.static_prov_overflow) {
        if (tier < 3u) tier = 3u;
    }
    if (blk_pst.outer_limit_other_prov_read ||
        blk_pst.ctry_var_writes.Intersects(blk_pst.ctry_var_reads) ||
        blk_pst.ctry_flag_writes.Intersects(blk_pst.ctry_flag_reads) ||
        (blk_pst.seen_ctry_mod_mut && blk_pst.seen_ctry_mod_read)) {
        if (tier < 3u) tier = 3u;
        if (!first_blk) first_blk = (g_vtbl_scope_switch_eff - g_eu4_base);
    }
    if (out_blocker_vtbl) *out_blocker_vtbl = first_blk;
    if (out_tier) *out_tier = tier;
    if (out_req) *out_req = req_info;
    return (tier == 0u);
}

bool TryExecuteParallelPureProvLoop(void* eff_void, CompiledBlock* blk, const int32_t* pids, uint32_t cnt,
                                    const uint8_t* template_child_scope, uint64_t arg3) {
    if (t_in_parallel_worker || !blk || !pids ||
        (cnt < 128u && !(cnt >= 32u && blk->count >= 40u) && !(cnt >= 12u && blk->count >= 250u)) ||
        !template_child_scope || !g_cfg.x64_jit ||
        g_cfg.verify_mode || eu4_xray::IsDeepXRayEnabled() ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return false;
    }
    OuterRegionInfo req{};
    if (!IsWorkerSafeCompiledBlock(eff_void, blk, nullptr, nullptr, &req)) return false;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return false;

    uint64_t seen[kMaxProvinces / 64]{};
    for (uint32_t i = 0; i < cnt; ++i) {
        int32_t pid = pids[i];
        if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return false;
        uint32_t w = static_cast<uint32_t>(pid) >> 6;
        uint64_t b = 1ULL << (static_cast<uint32_t>(pid) & 63u);
        if (seen[w] & b) return false;
        seen[w] |= b;
    }

    auto pid_in_seen = [&](int32_t spid) noexcept -> bool {
        if (spid <= 0 || static_cast<uint32_t>(spid) >= kMaxProvinces) return true;
        return (seen[static_cast<uint32_t>(spid) >> 6] & (1ULL << (static_cast<uint32_t>(spid) & 63u))) != 0ULL;
    };

    // Validate all cross-scope read targets do NOT alias any mutated province in seen[],
    // and pre-import their FlatTables on Main thread before dispatching workers!
    int32_t extra_read_pids[20]{};
    uint8_t extra_read_cnt = 0u;
    for (uint8_t s = 0; s < req.static_prov_read_cnt; ++s) {
        const int32_t spid = req.static_prov_reads[s];
        if (pid_in_seen(spid)) return false;
        if (extra_read_cnt < 20u) extra_read_pids[extra_read_cnt++] = spid;
    }
    if (req.reads_root_from) {
        const auto* root_sc = *reinterpret_cast<const uint8_t* const*>(template_child_scope + 0x10u);
        const auto* from_sc = *reinterpret_cast<const uint8_t* const*>(template_child_scope + 0x18u);
        const int32_t rpid = root_sc ? *reinterpret_cast<const int32_t*>(root_sc + 0x28u) : 0;
        const int32_t fpid = from_sc ? *reinterpret_cast<const int32_t*>(from_sc + 0x28u) : 0;
        if (rpid > 0) {
            if (pid_in_seen(rpid)) return false;
            if (extra_read_cnt < 20u) extra_read_pids[extra_read_cnt++] = rpid;
        }
        if (fpid > 0) {
            if (pid_in_seen(fpid)) return false;
            if (extra_read_cnt < 20u) extra_read_pids[extra_read_cnt++] = fpid;
        }
    }
    if (req.reads_prev) {
        const auto* prev_sc = *reinterpret_cast<const uint8_t* const*>(template_child_scope + 0x20u);
        const int32_t ppid = prev_sc ? *reinterpret_cast<const int32_t*>(prev_sc + 0x28u) : 0;
        if (ppid > 0) {
            if (pid_in_seen(ppid)) return false;
            if (extra_read_cnt < 20u) extra_read_pids[extra_read_cnt++] = ppid;
        }
    }
    if (req.et_var_read_cnt > 0u) {
        if (!g_fn_eff_resolve_et || !g_et_names_ptr || !g_et_empty_str_ptr) return false;
        for (uint8_t e = 0; e < req.et_var_read_cnt; ++e) {
            const uint8_t* et = g_fn_eff_resolve_et(req.et_var_reads[e], const_cast<uint8_t*>(template_child_scope));
            if (!et) continue;
            const bool has_val = (et[0x1Bu] != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x10u) != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x1Cu) != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x20u) != 0u);
            const int16_t nidx = *reinterpret_cast<const int16_t*>(et + 0x24u);
            const auto* nms = (nidx >= 0)
                                  ? reinterpret_cast<const eu4::MsvcString*>(g_et_names_ptr + static_cast<size_t>(nidx) * 32u)
                                  : reinterpret_cast<const eu4::MsvcString*>(g_et_empty_str_ptr);
            if (has_val && nms && nms->size != 0u) {
                const int32_t et_pid = *reinterpret_cast<const int32_t*>(et + 0x10u);
                if (et_pid > 0) {
                    if (pid_in_seen(et_pid)) return false;
                    if (extra_read_cnt < 20u) extra_read_pids[extra_read_cnt++] = et_pid;
                }
            }
        }
    }

    JitBlockFn jfn = blk->jit_fn.load(std::memory_order_acquire);
    if (!jfn && blk->count <= kBlockX64JitMaxOps) {
        uint8_t expected = 0;
        if (blk->jit_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            const auto tier = (blk->count >= 16u && blk->count <= 16384u)
                                  ? ckit::jit::BlockOptTier::SsaGvnLinearScan
                                  : ckit::jit::BlockOptTier::MiniSsa;
            jfn = ckit::jit::CompileBlockToX64Ex(blk->ops, blk->count, false, tier);
            blk->jit_fn.store(jfn, std::memory_order_release);
            blk->jit_state.store(2, std::memory_order_release);
        } else {
            jfn = blk->jit_fn.load(std::memory_order_acquire);
        }
    }

    auto& pool = eu4_parpool::GetSharedSimPool();
    pool.EnsureStarted();
    if (pool.ActiveWorkers() == 0u) return false;

    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("par_jit_pre", 0);
    PreWarmParallelCountryReadState();
    for (uint8_t s = 0; s < extra_read_cnt; ++s) {
        const int32_t spid = extra_read_pids[s];
        if (g_prov_tables && spid > 0 && static_cast<uint32_t>(spid) < kMaxProvinces) {
            void* pcv = reinterpret_cast<void*>(
                prov_arr + static_cast<uintptr_t>(spid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables);
            EnsureImported(&g_prov_tables[spid], pcv);
        }
    }

    LARGE_INTEGER pq0{}, pq1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&pq0);

    ParallelProvModCollector mod_col;
    ParallelCtryMutCollector ctry_col;
    ParallelJitJobCtx job{};
    job.dispatch_gen   = ++g_par_pool.dispatch_gen;
    job.jfn            = jfn;
    job.prep_blk       = blk;
    job.pids           = pids;
    job.mod_collector  = &mod_col;
    job.ctry_collector = &ctry_col;
    job.prov_arr       = prov_arr;
    job.arg3           = arg3;
    memcpy(job.template_scope, template_child_scope, 0xD0);

    g_parallel_active_cnt.fetch_add(1u, std::memory_order_acq_rel);
    const auto dres = pool.DispatchWithThreshold(0, static_cast<int32_t>(cnt), 1u, &job, &ParPureProvTask);
    g_parallel_active_cnt.fetch_sub(1u, std::memory_order_acq_rel);
    if (dres == eng::par::DispatchResult::Busy) return false;
    CommitParallelProvModCollector(mod_col);
    CommitParallelCtryMutCollector(ctry_col);

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&pq1);
        g_par_pool.par_qpc += (pq1.QuadPart - pq0.QuadPart);
    }
    g_par_pool.par_loops++;
    g_par_pool.par_provs += cnt;
    if (jfn) g_jit_exec_calls.fetch_add(cnt, std::memory_order_relaxed);
    else     g_vm_tier0_calls.fetch_add(cnt, std::memory_order_relaxed);
    g_bytecode_ops_executed.fetch_add(static_cast<uint64_t>(cnt) * blk->pure_var_ops, std::memory_order_relaxed);
    return true;
}

static bool IsPureCountryLocalBlock(CompiledBlock* blk) {
    if (!blk) return false;
    for (uint32_t i = 0; i < blk->count; ++i) {
        const MicroOp& m = blk->ops[i];
        if (m.op == MOP_NATIVE_CHILD) return false;
        if (m.op == MOP_JZ_NATIVE_TRIG) {
            if (!m.native_ptr) return false;
            uintptr_t vt = *reinterpret_cast<const uintptr_t*>(m.native_ptr);
            if (!IsReadOnlyParallelTrig(m.native_ptr, vt)) return false;
        }
    }
    return true;
}

uint8_t ClassifyLoopBlockPurity(void* eff_void, CompiledBlock* blk, uintptr_t& out_blocker_vtbl, uint32_t& out_pure_ops) {
    out_blocker_vtbl = 0;
    out_pure_ops = 0;
    if (!blk) {
        if (eff_void) {
            auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
            auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
            auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
            if (beg && end > beg && beg[0]) {
                out_blocker_vtbl = *reinterpret_cast<const uintptr_t*>(beg[0]) - g_eu4_base;
            }
        }
        return 4;
    }
    out_pure_ops = blk->pure_var_ops;
    uintptr_t first_blk = 0;
    uint8_t tier = 0;
    if (IsWorkerSafeCompiledBlock(eff_void, blk, &first_blk, &tier)) {
        out_blocker_vtbl = 0;
        return 0;
    }
    // Check L2_OWNER_PURE census classification for owner-mutating country-local blocks.
    if (tier >= 3u) {
        bool only_owner_pure = true;
        for (uint32_t i = 0; i < blk->count; ++i) {
            const MicroOp& m = blk->ops[i];
            if (m.op == MOP_NATIVE_CHILD && m.native_ptr) {
                uintptr_t vt = *reinterpret_cast<const uintptr_t*>(m.native_ptr);
                if (vt == g_vtbl_scope_switch_eff) {
                    auto* td = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(m.native_ptr) + 0x38);
                    if (td && td[0x213] == 0 && *reinterpret_cast<const int32_t*>(td) == 0x2841) {
                        CompiledBlock* sub = GetOrCompileBlock(m.native_ptr, false);
                        if (IsPureCountryLocalBlock(sub)) continue;
                    }
                    only_owner_pure = false;
                    break;
                }
            }
        }
        if (only_owner_pure && first_blk == (g_vtbl_scope_switch_eff - g_eu4_base)) {
            tier = 1u;
            first_blk = 0;
        }
    }
    out_blocker_vtbl = first_blk;
    return tier;
}

void RecordLoopParallelCensus(uint8_t tier, uint64_t iters, uint64_t ops, int64_t qpc, uintptr_t blocker_vtbl) {
    if (tier >= 5 || t_in_parallel_worker) return;
    ParallelTierStat& s = g_par_census[tier];
    ++s.calls;
    s.iters += iters;
    s.ops   += ops;
    s.qpc   += qpc;
    if (t_in_jan2_day) {
        ++s.jan2_calls;
        s.jan2_iters += iters;
        s.jan2_ops   += ops;
        s.jan2_qpc   += qpc;
    }
    if (tier >= 2 && blocker_vtbl != 0) {
        for (uint32_t i = 0; i < kMaxBlockerSlots; ++i) {
            if (g_par_blockers[i].key == blocker_vtbl || g_par_blockers[i].key == 0) {
                g_par_blockers[i].key = blocker_vtbl;
                ++g_par_blockers[i].calls;
                g_par_blockers[i].iters += iters;
                g_par_blockers[i].qpc   += qpc;
                if (t_in_jan2_day) g_par_blockers[i].jan2_qpc += qpc;
                break;
            }
        }
    }
}

static uintptr_t PackBlockerKey(uintptr_t vt, uint32_t sub_code, bool is_trig) {
    uintptr_t rva = (vt >= g_eu4_base) ? ((vt - g_eu4_base) & 0xFFFFFFFFULL) : (vt & 0xFFFFFFFFULL);
    uint64_t sub = static_cast<uint64_t>(sub_code & 0x7FFFFFFFu) << 32;
    return static_cast<uintptr_t>(rva | sub | (is_trig ? (1ULL << 63) : 0ULL));
}

static void AddRegionBlocker(OuterRegionInfo& info, uintptr_t key) {
    if (!key) return;
    for (uint8_t i = 0; i < info.blocker_cnt; ++i) {
        if (info.blocker_keys[i] == key) return;
    }
    if (info.blocker_cnt < 4) {
        info.blocker_keys[info.blocker_cnt++] = key;
    }
}

static bool WalkParallelTrigSafe(void* trig, int region_depth, int depth, OuterRegionInfo& info, ParWalkState& st) {
    if (!trig || depth > 12) return true;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    const ParScopeKind cur_kind = st.Top();
    const bool in_country_scope = (cur_kind == PSK_SHARED_CTRY);

    if (IsAndTriggerVtbl(vt) || vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap) {
        auto* tr = reinterpret_cast<const uint8_t*>(trig);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        bool all_ok = true;
        if (arr && cnt > 0 && cnt <= 256) {
            for (int32_t i = 0; i < cnt; ++i) {
                if (!WalkParallelTrigSafe(arr[i], region_depth, depth + 1, info, st)) all_ok = false;
            }
        }
        return all_ok;
    }
    if (vt == g_vtbl_chk || vt == g_vtbl_iseq) {
        if (cur_kind == PSK_SHARED_IMMUT) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 0xFu, true));
            return false;
        }
        const auto* tb = reinterpret_cast<const uint8_t*>(trig);
        uint32_t flags = *reinterpret_cast<const uint32_t*>(tb + 0x60);
        const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x68));
        const bool has_rhs = (*reinterpret_cast<const uint64_t*>(tb + 0x98) != 0ULL);
        const uint16_t rhs_id = has_rhs ? InternAstString(reinterpret_cast<const eu4::MsvcString*>(tb + 0x88)) : 0u;
        if (cur_kind != PSK_EXCL_PROV) {
            st.ctry_var_reads.Insert(lhs_id);
            if (has_rhs) st.ctry_var_reads.Insert(rhs_id);
        }
        if ((flags & 0x4000u) == 0) return true;
        uint32_t sb = flags & ~0x4000u;
        if (cur_kind == PSK_EXCL_PROV && sb == 0x0004u && st.sp >= 2u) {
            const ParScopeKind pk = st.stack[st.sp - 2u];
            if (pk == PSK_EXCL_PROV) return true;
            if (pk == PSK_SHARED_CTRY) {
                st.ctry_var_reads.Insert(lhs_id);
                return true;
            }
        }
        if (cur_kind == PSK_EXCL_PROV && sb == 0x0020u) {
            st.ctry_var_reads.Insert(lhs_id);
            return true;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, flags, true));
        return false;
    }
    if (vt == g_vtbl_ctry_flag) {
        const auto* tb = reinterpret_cast<const uint8_t*>(trig);
        if (*reinterpret_cast<const uint64_t*>(tb + 0x80u) == 0ULL) {
            st.ctry_flag_reads.InsertFlagId(*reinterpret_cast<const uint16_t*>(tb + 0x68u));
        } else {
            st.ctry_flag_reads.any = true;
        }
    } else if (vt == g_vtbl_has_ctry_mod || vt == g_vtbl_trig_relig_tol ||
               (g_vtbl_trig_absolutism != 0 && vt == g_vtbl_trig_absolutism)) {
        st.seen_ctry_mod_read = true;
    }
    if (vt == g_vtbl_has_prov_mod) {
        if (cur_kind == PSK_SHARED_IMMUT) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 0xFu, true));
            return false;
        }
        if (*reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x70) == nullptr) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 1u, true));
        return false;
    }
    if (vt == g_vtbl_trig_culture || vt == g_vtbl_trig_cult_grp ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_TrigReligion) ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup)) {
        if (IsParallelSafeCultOrGroupTrig(trig, region_depth, st, 0x68u)) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 1u, true));
        return false;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCulture)) {
        if (IsParallelSafeCultOrGroupTrig(trig, region_depth, st, 0x70u)) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 1u, true));
        return false;
    }
    if (g_vtbl_trig_absolutism != 0 && vt == g_vtbl_trig_absolutism) {
        const auto* tr = reinterpret_cast<const uint8_t*>(trig);
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(tr + 0x60u);
        if ((flags & 0x4000u) == 0u || tr[0x4Fu] != 0u) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, flags, true));
        return false;
    }
    if (vt == g_vtbl_scope_switch) {
        auto* tr = reinterpret_cast<const uint8_t*>(trig);
        auto* td = *reinterpret_cast<const uint8_t* const*>(tr + 0x68);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (td) {
            ParScopeKind next_kind = PSK_SHARED_UNK;
            int next_rdepth = region_depth;
            bool ok_tok = false;
            uint32_t blk_tok = 0xFFFFu;

            if (td[0x213] != 0) { // Static country tag (proven from 0x6FDE49..0x6FDE61)
                next_kind = PSK_SHARED_CTRY;
                ok_tok = true;
            } else {
                const int32_t tok = *reinterpret_cast<const int32_t*>(td);
                blk_tok = static_cast<uint32_t>(tok);
                if (tok == 0x2D99) { // PREV
                    if (st.sp >= 2u) {
                        next_kind = st.stack[st.sp - 2u];
                        if (cur_kind == PSK_EXCL_PROV && region_depth >= 1) next_rdepth = region_depth - 1;
                        ok_tok = true;
                    } else if (region_depth >= 1 && cur_kind == PSK_EXCL_PROV) {
                        next_kind = PSK_EXCL_PROV;
                        next_rdepth = region_depth - 1;
                        ok_tok = true;
                    }
                } else if ((tok == 0x2841 || tok == 0x2842) && (cur_kind == PSK_EXCL_PROV || cur_kind == PSK_SHARED_PROV)) {
                    // owner / controller
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0x2CB6 && cur_kind == PSK_SHARED_CTRY) {
                    // overlord
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0x2A01 && cur_kind == PSK_SHARED_CTRY) {
                    next_kind = PSK_SHARED_IMMUT;
                    ok_tok = true;
                } else if (tok == 0x2CAC || tok == 0x35B4 || tok == 0x2939) {
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0xC) {
                    const int32_t spid = *reinterpret_cast<const int32_t*>(td + 0x208u);
                    if (RecordStaticProvRead(info, spid)) {
                        next_kind = PSK_SHARED_PROV;
                        ok_tok = true;
                    }
                } else if (tok == 0x2D98 || tok == 0x2992) {
                    info.reads_root_from = true;
                    next_kind = PSK_SHARED_UNK;
                    ok_tok = true;
                } else if (tok == 0xF && td[0x216u] != 0u) {
                    // event_target:<name> (read-only lookup).
                    // Push PSK_SHARED_IMMUT so ONLY strictly immutable triggers (zero mutable vars/flags/mods) are allowed!
                    next_kind = PSK_SHARED_IMMUT;
                    ok_tok = true;
                }
            }
            if (ok_tok && st.Push(next_kind)) {
                bool all_ok = true;
                if (arr && cnt > 0 && cnt <= 256) {
                    for (int32_t i = 0; i < cnt; ++i) {
                        if (!WalkParallelTrigSafe(arr[i], next_rdepth, depth + 1, info, st)) all_ok = false;
                    }
                }
                st.Pop();
                if (all_ok && g_cfg.bytecode_triggers && !g_cfg.verify_mode && !t_in_parallel_worker) {
                    (void)GetOrCompileTrigger(trig, true, true);
                }
                return all_ok;
            }
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, blk_tok, true));
            return false;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0xFFFFu, true));
        return false;
    }
    if (in_country_scope) {
        if (g_vtbl_trig_has_opinion != 0u && vt == g_vtbl_trig_has_opinion) {
            const uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60u);
            if (IsReadOnlyOwnedByFlags(flags)) return true;
        }
        if (IsReadOnlyParallelTrig(trig, vt) || vt == g_vtbl_trig_gov_ref || vt == g_vtbl_trig_gov_attr ||
            vt == g_vtbl_trig_gov_flag || vt == g_vtbl_trig_overlord) {
            return true;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0x2841u, true));
        return false;
    }
    if (cur_kind == PSK_SHARED_IMMUT) {
        if (IsImmutableParallelTrig(trig, vt)) return true;
        if (vt == g_vtbl_trig_prov_id || vt == g_vtbl_trig_area || vt == g_vtbl_trig_continent ||
            vt == g_vtbl_trig_superregion || vt == g_vtbl_trig_region) {
            uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60);
            uint32_t sb = flags & ~0x4000u;
            if ((flags & 0x4000u) == 0u || sb == 0x0010u || sb == 0x0020u || sb == 0x1000u) {
                return true;
            }
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0xFu, true));
        return false;
    }
    if (cur_kind == PSK_SHARED_UNK) {
        if (IsReadOnlyParallelTrig(trig, vt)) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0x2D98u, true));
        return false;
    }
    if (IsStrictlyWorkerSafeProvTrig(trig, vt)) return true;
    if (vt == g_vtbl_trig_exists_tag) {
        auto* tr = reinterpret_cast<const uint8_t*>(trig);
        uint64_t tag = *reinterpret_cast<const uint64_t*>(tr + 0x48);
        if ((tag >> 56) != 0) return true;
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 1u, true));
        return false;
    }
    if (vt == g_vtbl_trig_prov_id || vt == g_vtbl_trig_area || vt == g_vtbl_trig_continent ||
        vt == g_vtbl_trig_superregion || vt == g_vtbl_trig_region) {
        uint32_t flags = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x60);
        uint32_t sb = flags & ~0x4000u;
        if ((flags & 0x4000u) == 0 ||
            (cur_kind == PSK_EXCL_PROV && region_depth >= 1 && sb == 0x0004u) ||
            sb == 0x0010u || sb == 0x0020u || sb == 0x1000u) {
            return true;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, flags, true));
        return false;
    }
    if (info.tier < 2) info.tier = 2;
    AddRegionBlocker(info, PackBlockerKey(vt, 0, true));
    return false;
}

static void WalkParallelEffAst(void* eff, int region_depth, int depth, OuterRegionInfo& info, ParWalkState& st) {
    if (!eff || depth > 16) return;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(eff);
    auto* ce = reinterpret_cast<const uint8_t*>(eff);
    const ParScopeKind cur_kind = st.Top();

    if (IsPureCompoundVtbl(vt)) {
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        if (beg && end > beg && (end - beg) <= 4096) {
            for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, region_depth, depth + 1, info, st);
        }
        return;
    }
    if (vt == g_vtbl_if) {
        auto* larr = *reinterpret_cast<void* const* const*>(ce + 0x40);
        int32_t lcnt = *reinterpret_cast<const int32_t*>(ce + 0x4C);
        if (larr && lcnt > 0 && lcnt <= 64) {
            for (int32_t i = 0; i < lcnt; ++i) WalkParallelTrigSafe(larr[i], region_depth, depth + 1, info, st);
        }
        const bool before_mod_mut = st.seen_prov_mod_mut;
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        if (beg && end > beg && (end - beg) <= 4096) {
            for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, region_depth, depth + 1, info, st);
        }
        const bool then_mod_mut = st.seen_prov_mod_mut;
        st.seen_prov_mod_mut = before_mod_mut;
        void* next_elif = *reinterpret_cast<void* const*>(ce + 0xF0);
        if (next_elif) {
            WalkParallelEffAst(next_elif, region_depth, depth + 1, info, st);
        } else {
            auto* ebeg = *reinterpret_cast<void* const* const*>(ce + 0xB8 + 0x10);
            auto* eend = *reinterpret_cast<void* const* const*>(ce + 0xB8 + 0x18);
            if (ebeg && eend > ebeg && (eend - ebeg) <= 4096) {
                for (auto* p = ebeg; p < eend; ++p) WalkParallelEffAst(*p, region_depth, depth + 1, info, st);
            }
        }
        st.seen_prov_mod_mut = then_mod_mut || st.seen_prov_mod_mut;
        return;
    }
    if (vt == g_vtbl_while) {
        if (cur_kind != PSK_EXCL_PROV) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 1u, false));
            return;
        }
        const bool prev_loop = st.in_loop;
        st.in_loop = true;
        auto* larr = *reinterpret_cast<void* const* const*>(ce + 0x40);
        int32_t lcnt = *reinterpret_cast<const int32_t*>(ce + 0x4C);
        if (larr && lcnt > 0 && lcnt <= 64) {
            for (int32_t i = 0; i < lcnt; ++i) WalkParallelTrigSafe(larr[i], region_depth, depth + 1, info, st);
        }
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        if (beg && end > beg && (end - beg) <= 4096) {
            for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, region_depth, depth + 1, info, st);
        }
        if (st.seen_prov_mod_mut && st.seen_export_var) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(g_vtbl_export_var, 2u, false));
        }
        st.in_loop = prev_loop;
        return;
    }
    if (vt == g_vtbl_region_eff) {
        if (cur_kind != PSK_EXCL_PROV) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 3u, false));
            return;
        }
        int32_t rand_n = *reinterpret_cast<const int32_t*>(ce + 0xB4);
        const auto* rname = reinterpret_cast<const eu4::MsvcString*>(ce + 0xB8);
        if (rand_n != 0 || (rname && rname->size > 0)) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, rand_n ? 1u : 2u, false));
            return;
        }
        info.has_region = true;
        info.has_region_loop = true;
        if (!st.Push(PSK_EXCL_PROV)) {
            if (info.tier < 2) info.tier = 2;
            return;
        }
        auto* larr = *reinterpret_cast<void* const* const*>(ce + 0x40);
        int32_t lcnt = *reinterpret_cast<const int32_t*>(ce + 0x4C);
        if (larr && lcnt > 0 && lcnt <= 64) {
            for (int32_t i = 0; i < lcnt; ++i) WalkParallelTrigSafe(larr[i], region_depth + 1, depth + 1, info, st);
        }
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        if (beg && end > beg && (end - beg) <= 4096) {
            for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, region_depth + 1, depth + 1, info, st);
        }
        st.Pop();
        return;
    }
    if (vt == g_vtbl_prov_list_6783e0) {
        // every_trade_node_member_province (+0x1C98300) inner disjoint province set.
        if (cur_kind != PSK_EXCL_PROV) {
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 3u, false));
            return;
        }
        info.has_region = true;
        info.has_trade_node_loop = true;
        if (!st.Push(PSK_EXCL_PROV)) {
            if (info.tier < 2) info.tier = 2;
            return;
        }
        auto* larr = *reinterpret_cast<void* const* const*>(ce + 0x40);
        int32_t lcnt = *reinterpret_cast<const int32_t*>(ce + 0x4C);
        if (larr && lcnt > 0 && lcnt <= 64) {
            for (int32_t i = 0; i < lcnt; ++i) WalkParallelTrigSafe(larr[i], region_depth + 1, depth + 1, info, st);
        }
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        if (beg && end > beg && (end - beg) <= 4096) {
            for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, region_depth + 1, depth + 1, info, st);
        }
        st.Pop();
        return;
    }
    if (vt == g_vtbl_scope_switch_eff) {
        auto* td = *reinterpret_cast<const uint8_t* const*>(ce + 0x38);
        if (td) {
            ParScopeKind next_kind = PSK_SHARED_UNK;
            int next_rdepth = region_depth;
            bool ok_tok = false;
            uint32_t blk_tok = 0xFFFFu;

            if (td[0x213] != 0) { // Static country tag (read-only unless PREV back to exclusive prov)
                next_kind = PSK_SHARED_CTRY;
                ok_tok = true;
            } else {
                const int32_t tok = *reinterpret_cast<const int32_t*>(td);
                blk_tok = static_cast<uint32_t>(tok);
                if (tok == 0x2D99) { // PREV
                    if (st.sp >= 2u) {
                        next_kind = st.stack[st.sp - 2u];
                        if (cur_kind == PSK_EXCL_PROV && region_depth >= 1) next_rdepth = region_depth - 1;
                        ok_tok = true;
                    } else if (region_depth >= 1 && cur_kind == PSK_EXCL_PROV) {
                        next_kind = PSK_EXCL_PROV;
                        next_rdepth = region_depth - 1;
                        ok_tok = true;
                    }
                } else if ((tok == 0x2841 || tok == 0x2842) && (cur_kind == PSK_EXCL_PROV || cur_kind == PSK_SHARED_PROV)) {
                    // owner / controller (shared read-only country; writes rejected unless PREV back)
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0x2CB6 && cur_kind == PSK_SHARED_CTRY) {
                    // overlord
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0x2A01 && cur_kind == PSK_SHARED_CTRY) {
                    next_kind = PSK_SHARED_IMMUT;
                    ok_tok = true;
                } else if (tok == 0x2CAC || tok == 0x35B4 || tok == 0x2939) {
                    next_kind = PSK_SHARED_CTRY;
                    ok_tok = true;
                } else if (tok == 0xC) {
                    const int32_t spid = *reinterpret_cast<const int32_t*>(td + 0x208u);
                    if (RecordStaticProvRead(info, spid)) {
                        next_kind = PSK_SHARED_PROV;
                        ok_tok = true;
                    }
                } else if (tok == 0x2D98 || tok == 0x2992) {
                    info.reads_root_from = true;
                    next_kind = PSK_SHARED_UNK;
                    ok_tok = true;
                } else if (tok == 0xF && td[0x216u] != 0u) {
                    // event_target:<name> scope switch effect (read-only PSK_SHARED_IMMUT;
                    // writes inside are rejected by cur_kind != PSK_EXCL_PROV unless PREV returns to excl prov).
                    next_kind = PSK_SHARED_IMMUT;
                    ok_tok = true;
                }
            }
            if (ok_tok && st.Push(next_kind)) {
                auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
                auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
                if (beg && end > beg && (end - beg) <= 4096) {
                    for (auto* p = beg; p < end; ++p) WalkParallelEffAst(*p, next_rdepth, depth + 1, info, st);
                }
                st.Pop();
                return;
            }
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, blk_tok, false));
            return;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0xFFFFu, false));
        return;
    }

    if (vt == g_vtbl_trig_switch && g_orig_trig_switch != nullptr) {
        // + I2: Pre-compile CTriggerSwitchEffect on Main thread before parallel dispatch
        // and walk every mutually-exclusive branch effect recursively with isolated seen_prov_mod_mut.
        TrigSwitchCompiled* comp = PreCompileTriggerSwitchForParallel(eff);
        const bool tsw_scope_ok = comp && IsWorkerSafeTswKind(comp->kind) &&
            !(cur_kind == PSK_SHARED_IMMUT && (comp->kind == TSW_PROV_FLAG || comp->kind == TSW_PROV_MOD));
        if (tsw_scope_ok) {
            NoteTswCountryReads(comp, st);
            const bool before_mod_mut = st.seen_prov_mod_mut;
            bool any_branch_mod_mut = before_mod_mut;
            for (uint32_t i = 0; i < comp->n; ++i) {
                st.seen_prov_mod_mut = before_mod_mut;
                WalkParallelEffAst(comp->effects[i], region_depth, depth + 1, info, st);
                if (st.seen_prov_mod_mut) any_branch_mod_mut = true;
            }
            st.seen_prov_mod_mut = any_branch_mod_mut;
            return;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, comp ? static_cast<uint32_t>(comp->kind) : 0xFFFFu, false));
        return;
    }

    // + I2: Write-only deferred country mutations inside shared country scopes (owner = { ... }).
    // Soundness enforced in AnalyzeOuterRegionLoop: rejected back to serial if ANY written country var_id
    // is read by an un-deferred trigger/op, or if country flag/mod domains are both written and read.
    if (cur_kind == PSK_SHARED_CTRY && st.allow_ctry_mut && g_cfg.fast_variables && !g_cfg.verify_mode) {
        if (vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub || vt == g_vtbl_mul || vt == g_vtbl_div) {
            const uint16_t lhs_id  = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
            const bool has_rhs_var = (*reinterpret_cast<const uint64_t*>(ce + 0x68u) != 0ULL);
            const uint32_t flags   = *reinterpret_cast<const uint32_t*>(ce + 0x2Cu);
            const bool cross       = ((flags & 0x400u) != 0u);
            const bool prev_excl   = (st.sp >= 2u && st.stack[st.sp - 2u] == PSK_EXCL_PROV);
            if (!has_rhs_var && (!cross || ((flags & ~0x400u) == 0x0004u && prev_excl))) {
                st.ctry_var_writes.Insert(lhs_id);
                st.used_deferred_mut = true;
                return;
            }
            if (has_rhs_var && !cross) {
                const uint16_t rhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x58u));
                if (lhs_id != 0u && rhs_id != 0u) {
                    st.ctry_var_writes.Insert(lhs_id);
                    st.used_deferred_mut = true;
                    return;
                }
            }
            st.ctry_var_reads.any = true;
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, has_rhs_var ? 0xE1u : (flags | 0x8000u), false));
            return;
        }
        if (vt == g_vtbl_export_var) {
            const bool dep_pmod = ExportVarDependsOnProvMod(eff);
            if (IsParallelSafeExportVar(eff, region_depth, st.sp, &info) && (!st.seen_prov_mod_mut || !dep_pmod)) {
                const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x58u));
                st.ctry_var_writes.Insert(lhs_id);
                st.used_deferred_mut   = true;
                if (dep_pmod) st.seen_export_var = true;
                if (ExportVarReadsCtryMod(eff)) st.seen_ctry_mod_read = true;
                // Verified from ExportEval1/2 (+0x6A9230/+0x6A9810): export_to_variable with ce+0x4B0==nullptr never reads country flags.
                return;
            }
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, st.seen_prov_mod_mut ? 3u : 1u, false));
            return;
        }
        if ((g_vtbl_set_ctry_flag != 0 && vt == g_vtbl_set_ctry_flag && g_orig_set_ctry_flag != nullptr) ||
            (g_vtbl_clr_ctry_flag != 0 && vt == g_vtbl_clr_ctry_flag && g_orig_clr_ctry_flag != nullptr)) {
            if (*reinterpret_cast<const uint64_t*>(ce + 0x50u) == 0ULL) {
                st.ctry_flag_writes.InsertFlagId(*reinterpret_cast<const uint16_t*>(ce + 0x38u));
                st.used_deferred_mut = true;
                return;
            }
            if (info.tier < 2) info.tier = 2;
            AddRegionBlocker(info, PackBlockerKey(vt, 1u, false));
            return;
        }
        if (vt == g_vtbl_add_ctry_mod && g_orig_add_ctry_mod != nullptr &&
            *reinterpret_cast<void* const*>(ce + 0x40u) != nullptr) {
            st.seen_ctry_mod_mut = true;
            st.used_deferred_mut = true;
            return;
        }
    }

    // All state-mutating effects below STRICTLY require exclusive ownership of the current province!
    if (cur_kind != PSK_EXCL_PROV) {
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, static_cast<uint32_t>(cur_kind), false));
        return;
    }

    if (vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub || vt == g_vtbl_mul ||
        vt == g_vtbl_div || vt == g_vtbl_round || vt == g_vtbl_mod || vt == g_vtbl_sqrt) {
        if (region_depth >= 1) {
            const uint16_t w_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
            st.inner_prov_var_writes.Insert(w_id);
        }
        uint32_t flags = (vt == g_vtbl_sqrt) ? 0u : *reinterpret_cast<const uint32_t*>(ce + 0x2C);
        if ((flags & 0x400u) == 0) return;
        uint32_t sb = flags & ~0x400u;
        if (sb == 0x0001u) return;
        if (sb == 0x0004u && st.sp >= 2u) {
            const ParScopeKind pk = st.stack[st.sp - 2u];
            if (pk == PSK_EXCL_PROV) return;
            if (pk == PSK_SHARED_CTRY) {
                const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                st.ctry_var_reads.Insert(lhs_id);
                return;
            }
        }
        if (sb == 0x0010u || sb == 0x0020u || sb == 0x0040u || sb == 0x0100u) {
            const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
            st.ctry_var_reads.Insert(lhs_id);
            return;
        }
        // Allow FROM(0x0002)/ROOT(0x0008) cross-scope var reads validated at dispatch time!
        if (sb == 0x0002u || sb == 0x0008u) {
            const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
            st.ctry_var_reads.Insert(lhs_id);
            info.reads_root_from = true;
            return;
        }
        if (sb == 0u && !t_in_parallel_worker) {
            const int32_t tok = *reinterpret_cast<const int32_t*>(ce + 0x30u);
            // Allow event_target: (tok == 0x165) cross-scope var reads validated at dispatch time!
            if (tok == 0x165 && g_fn_eff_resolve_et != nullptr) {
                bool recorded = false;
                for (uint8_t k = 0; k < info.et_var_read_cnt; ++k) {
                    if (info.et_var_reads[k] == eff) { recorded = true; break; }
                }
                if (!recorded) {
                    if (info.et_var_read_cnt < 8u) {
                        info.et_var_reads[info.et_var_read_cnt++] = eff;
                        recorded = true;
                    } else {
                        info.static_prov_overflow = true;
                    }
                }
                if (recorded) {
                    const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                    st.ctry_var_reads.Insert(lhs_id);
                    return;
                }
            }
            int32_t spid = 0;
            bool is_static_ctry = false;
            if (ClassifyStaticCrossScopeVarEff(eff, spid, is_static_ctry)) {
                if (spid > 0) {
                    if (RecordStaticProvRead(info, spid)) return;
                } else if (is_static_ctry) {
                    const uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x38u));
                    st.ctry_var_reads.Insert(lhs_id);
                    if (*reinterpret_cast<const uint64_t*>(ce + 0x68u) != 0ULL) {
                        const uint16_t rhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x58u));
                        st.ctry_var_reads.Insert(rhs_id);
                    }
                    return;
                }
            }
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, flags, false));
        return;
    }
    if (vt == g_vtbl_export_var) {
        if (region_depth >= 1) {
            const uint16_t w_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ce + 0x58u));
            st.inner_prov_var_writes.Insert(w_id);
        }
        if (ExportVarReadsCtryMod(eff)) st.seen_ctry_mod_read = true;
        const bool dep_pmod = ExportVarDependsOnProvMod(eff);
        if (IsParallelSafeExportVar(eff, region_depth, st.sp, &info) && (!st.seen_prov_mod_mut || !dep_pmod)) {
            if (dep_pmod) st.seen_export_var = true;
            return;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, st.seen_prov_mod_mut ? 3u : 0u, false));
        return;
    }
    if (vt == g_vtbl_set_prov_flag || vt == g_vtbl_clr_prov_flag) {
        if (*reinterpret_cast<const uint64_t*>(ce + 0x50) == 0) {
            if (region_depth >= 1) {
                st.inner_prov_flag_writes.InsertFlagId(*reinterpret_cast<const uint16_t*>(ce + 0x38u));
            }
            return;
        }
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 1u, false));
        return;
    }
    if (vt == g_vtbl_rem_prov_mod && g_cfg.prov_mod_opt && g_fn_prov_rem_mod && g_fn_prov_calc_mod) {
        st.seen_prov_mod_mut = true;
        if (region_depth >= 1) st.inner_seen_prov_mod_mut = true;
        st.used_deferred_mut = true;
        return;
    }
    if (vt == g_vtbl_add_prov_mod && g_cfg.prov_mod_opt && g_fn_prov_add_mod && g_fn_prov_calc_mod && g_fn_prov_calc_revolt) {
        st.seen_prov_mod_mut = true;
        if (region_depth >= 1) st.inner_seen_prov_mod_mut = true;
        st.used_deferred_mut = true;
        return;
    }
    if (vt == g_vtbl_add_prov_mod || vt == g_vtbl_rem_prov_mod || vt == g_vtbl_custom_tooltip) {
        if (info.tier < 2) info.tier = 2;
        AddRegionBlocker(info, PackBlockerKey(vt, 0, false));
        return;
    }
    if (info.tier < 2) info.tier = 2;
    AddRegionBlocker(info, PackBlockerKey(vt, 0, false));
}

void AnalyzeOuterRegionLoop(void* eff_void, OuterRegionInfo& out) {
    out = OuterRegionInfo{};
    out.tier = 0;
    if (!eff_void) { out.tier = 2; return; }
    auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
    auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
    if (!beg || end <= beg || (end - beg) > 4096) { out.tier = 2; return; }
    ParWalkState st{};
    st.allow_ctry_mut = true;
    RecordOuterLimitReadsForEffect(eff_void, st);

    for (auto* p = beg; p < end; ++p) {
        WalkParallelEffAst(*p, 0, 0, out, st);
    }
    // + I2 + J3c hard soundness guard: per-var_id and per-flag_id disjointness!
    if (st.ctry_var_writes.Intersects(st.ctry_var_reads)) {
        if (out.tier < 2) out.tier = 2;
        AddRegionBlocker(out, PackBlockerKey(g_vtbl_set, 0xC1u, false));
    }
    if (st.ctry_flag_writes.Intersects(st.ctry_flag_reads)) {
        if (out.tier < 2) out.tier = 2;
        AddRegionBlocker(out, PackBlockerKey(g_vtbl_set_ctry_flag ? g_vtbl_set_ctry_flag : g_vtbl_ctry_flag, 0xC2u, false));
    }
    if (st.seen_ctry_mod_mut && st.seen_ctry_mod_read) {
        if (out.tier < 2) out.tier = 2;
        AddRegionBlocker(out, PackBlockerKey(g_vtbl_add_ctry_mod, 0xC3u, false));
    }
    if (st.outer_limit_other_prov_read ||
        st.inner_prov_var_writes.Intersects(st.outer_prov_var_reads) ||
        st.inner_prov_flag_writes.Intersects(st.outer_prov_flag_reads) ||
        (st.inner_seen_prov_mod_mut && st.outer_seen_prov_mod_read)) {
        if (out.tier < 2) out.tier = 2;
        AddRegionBlocker(out, PackBlockerKey(g_vtbl_set, 0xC4u, false));
    }
    if (out.static_prov_overflow) {
        if (out.tier < 2) out.tier = 2;
        AddRegionBlocker(out, PackBlockerKey(g_vtbl_scope_switch, 0xCu, true));
    }
    if (!out.has_region) {
        out.tier = 2;
    } else if (out.tier == 0 && (st.used_deferred_mut || st.seen_prov_mod_mut ||
                                 !st.ctry_var_writes.Empty() || !st.ctry_flag_writes.Empty() || st.seen_ctry_mod_mut)) {
        out.tier = 1; // R2_REG_DEFER: parallelizable with deterministic Main-thread commit!
    }
}

void RecordOuterRegionAudit(const OuterRegionInfo& info, uint64_t outer_iters, bool disjoint, int64_t qpc) {
    if (!info.has_region || info.tier >= 3 || t_in_parallel_worker) return;
    OuterRegionStat& s = g_oreg_stats[info.tier];
    ++s.calls;
    if (disjoint) ++s.disjoint_calls;
    s.iters += outer_iters;
    s.qpc   += qpc;
    if (t_in_jan2_day) {
        ++s.jan2_calls;
        if (disjoint) ++s.jan2_disjoint;
        s.jan2_iters += outer_iters;
        s.jan2_qpc   += qpc;
    }
    if (info.tier >= 1 && info.blocker_cnt > 0) {
        for (uint8_t b = 0; b < info.blocker_cnt; ++b) {
            uintptr_t bk = info.blocker_keys[b];
            if (!bk) continue;
            for (uint32_t i = 0; i < kMaxBlockerSlots; ++i) {
                if (g_oreg_blockers[i].key == bk || g_oreg_blockers[i].key == 0) {
                    g_oreg_blockers[i].key = bk;
                    ++g_oreg_blockers[i].calls;
                    g_oreg_blockers[i].iters += outer_iters;
                    g_oreg_blockers[i].qpc   += qpc;
                    if (t_in_jan2_day) g_oreg_blockers[i].jan2_qpc += qpc;
                    break;
                }
            }
        }
    }
}

bool TryExecuteParallelDisjointRegions(void* eff_void, CompiledBlock* prep_blk, const int32_t* outer_pids, uint32_t cnt,
                                       const uint8_t* template_child_scope, uint64_t arg3,
                                       const OuterRegionInfo& oreg, bool& out_was_disjoint) {
    out_was_disjoint = false;
    if (t_in_parallel_worker || !eff_void || !outer_pids || cnt < 16u || cnt >= 0xFFFEu ||
        !template_child_scope || oreg.static_prov_overflow ||
        g_cfg.verify_mode || eu4_xray::IsDeepXRayEnabled() ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return false;
    }
    // ParOuterRegionTask shallow-copies template_scope into tl_wscope, never calls CScope_Dtor
    // on tl_wscope, and WalkParallelEffAst strictly rejects any effect mutating event_target: maps.

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return false;

    // Every outer pid's dynamic region and/or trade-node member set must partition strictly non-overlapping
    // provinces across distinct outer tasks (and not intersect any static_prov_reads!).
    g_par_pool.lpt_buf.clear();
    g_par_pool.lpt_buf.reserve(cnt);
    std::memset(g_par_pool.seen_owner, 0, sizeof(g_par_pool.seen_owner));
    const bool chk_reg = oreg.has_region_loop || !oreg.has_trade_node_loop;
    const bool chk_tn  = oreg.has_trade_node_loop;

    for (uint32_t i = 0; i < cnt; ++i) {
        int32_t opid = outer_pids[i];
        if (opid <= 0 || static_cast<uint32_t>(opid) >= kMaxProvinces) return false;
        const uint16_t owner_tag = static_cast<uint16_t>(i + 1u);
        const uint8_t* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(opid) * eu4::OFF_Province_Stride);
        uint32_t reg_provs = 0;

        auto claim_pid = [&](int32_t rpid) noexcept -> bool {
            if (rpid <= 0 || static_cast<uint32_t>(rpid) >= kMaxProvinces) return false;
            const uint16_t prev = g_par_pool.seen_owner[rpid];
            if (prev != 0u && prev != owner_tag) return false;
            if (prev == 0u) {
                g_par_pool.seen_owner[rpid] = owner_tag;
                ++reg_provs;
            }
            return true;
        };

        if (!claim_pid(opid)) return false;

        if (chk_reg) {
            const uint8_t* info = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            const uint8_t* area = info ? *reinterpret_cast<const uint8_t* const*>(info + 0x40) : nullptr;
            const uint8_t* reg  = area ? *reinterpret_cast<const uint8_t* const*>(area + 0x18) : nullptr;
            if (!reg) return false;
            auto* abeg = *reinterpret_cast<const uint8_t* const* const*>(reg + 0x80);
            auto* aend = *reinterpret_cast<const uint8_t* const* const*>(reg + 0x88);
            if (!abeg || aend <= abeg) return false;
            for (auto* ap = abeg; ap < aend; ++ap) {
                const uint8_t* a = *ap;
                if (!a) continue;
                const int32_t* pbeg = *reinterpret_cast<const int32_t* const*>(a + 0x88);
                const int32_t* pend = *reinterpret_cast<const int32_t* const*>(a + 0x90);
                for (const int32_t* pp = pbeg; pp < pend; ++pp) {
                    if (!claim_pid(*pp)) return false;
                }
            }
        }
        if (chk_tn) {
            const uint8_t* p1 = *reinterpret_cast<const uint8_t* const*>(prov + 0xE8);
            const uint8_t* p2 = p1 ? *reinterpret_cast<const uint8_t* const*>(p1 + 0xA8) : nullptr;
            if (!p2) return false;
            const int32_t* pbeg = *reinterpret_cast<const int32_t* const*>(p2 + 0x50);
            const int32_t* pend = *reinterpret_cast<const int32_t* const*>(p2 + 0x58);
            if (!pbeg || pend <= pbeg) return false;
            for (const int32_t* pp = pbeg; pp < pend; ++pp) {
                if (!claim_pid(*pp)) return false;
            }
        }
        g_par_pool.lpt_buf.push_back({reg_provs, opid, i});
    }

    // Verify NONE of static_prov_reads appear in the mutated province set,
    // and pre-import their FlatTables on Main thread so worker reads are 100% race-free!
    for (uint8_t s = 0; s < oreg.static_prov_read_cnt; ++s) {
        const int32_t spid = oreg.static_prov_reads[s];
        if (spid <= 0 || static_cast<uint32_t>(spid) >= kMaxProvinces) return false;
        if (g_par_pool.seen_owner[spid] != 0u) return false;
    }
    // Validate FROM/ROOT & event_target: cross-scope var reads at dispatch time!
    int32_t extra_read_pids[10]{};
    uint8_t extra_read_cnt = 0u;
    if (oreg.reads_root_from) {
        const auto* from_sc = *reinterpret_cast<const uint8_t* const*>(template_child_scope + 0x10u);
        const auto* root_sc = *reinterpret_cast<const uint8_t* const*>(template_child_scope + 0x18u);
        const int32_t fpid = from_sc ? *reinterpret_cast<const int32_t*>(from_sc + 0x28u) : 0;
        const int32_t rpid = root_sc ? *reinterpret_cast<const int32_t*>(root_sc + 0x28u) : 0;
        if (fpid > 0) {
            if (static_cast<uint32_t>(fpid) >= kMaxProvinces || g_par_pool.seen_owner[fpid] != 0u) return false;
            extra_read_pids[extra_read_cnt++] = fpid;
        }
        if (rpid > 0) {
            if (static_cast<uint32_t>(rpid) >= kMaxProvinces || g_par_pool.seen_owner[rpid] != 0u) return false;
            extra_read_pids[extra_read_cnt++] = rpid;
        }
    }
    if (oreg.et_var_read_cnt > 0u) {
        if (!g_fn_eff_resolve_et || !g_et_names_ptr || !g_et_empty_str_ptr) return false;
        for (uint8_t e = 0; e < oreg.et_var_read_cnt; ++e) {
            const uint8_t* et = g_fn_eff_resolve_et(oreg.et_var_reads[e], const_cast<uint8_t*>(template_child_scope));
            if (!et) continue;
            const bool has_val = (et[0x1Bu] != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x10u) != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x1Cu) != 0u) ||
                                 (*reinterpret_cast<const uint32_t*>(et + 0x20u) != 0u);
            const int16_t nidx = *reinterpret_cast<const int16_t*>(et + 0x24u);
            const auto* nms = (nidx >= 0)
                                  ? reinterpret_cast<const eu4::MsvcString*>(g_et_names_ptr + static_cast<size_t>(nidx) * 32u)
                                  : reinterpret_cast<const eu4::MsvcString*>(g_et_empty_str_ptr);
            if (has_val && nms && nms->size != 0u) {
                const int32_t et_pid = *reinterpret_cast<const int32_t*>(et + 0x10u);
                if (et_pid > 0) {
                    if (static_cast<uint32_t>(et_pid) >= kMaxProvinces || g_par_pool.seen_owner[et_pid] != 0u) return false;
                    if (extra_read_cnt < 10u) extra_read_pids[extra_read_cnt++] = et_pid;
                }
            }
        }
    }
    out_was_disjoint = true;

    auto& pool = eu4_parpool::GetSharedSimPool();
    pool.EnsureStarted();
    if (pool.ActiveWorkers() == 0u) return false;

    for (uint8_t s = 0; s < oreg.static_prov_read_cnt; ++s) {
        const int32_t spid = oreg.static_prov_reads[s];
        if (g_prov_tables) {
            void* pcv = reinterpret_cast<void*>(
                prov_arr + static_cast<uintptr_t>(spid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables);
            EnsureImported(&g_prov_tables[spid], pcv);
        }
    }
    for (uint8_t s = 0; s < extra_read_cnt; ++s) {
        const int32_t spid = extra_read_pids[s];
        if (g_prov_tables && spid > 0 && static_cast<uint32_t>(spid) < kMaxProvinces) {
            void* pcv = reinterpret_cast<void*>(
                prov_arr + static_cast<uintptr_t>(spid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables);
            EnsureImported(&g_prov_tables[spid], pcv);
        }
    }

    std::stable_sort(g_par_pool.lpt_buf.begin(), g_par_pool.lpt_buf.end(),
                     [](const ParallelJitState::LptRegItem& a, const ParallelJitState::LptRegItem& b) {
                         return a.provs > b.provs;
                     });
    g_par_pool.lpt_pids.resize(cnt);
    g_par_pool.lpt_orig_idxs.resize(cnt);
    for (uint32_t i = 0; i < cnt; ++i) {
        g_par_pool.lpt_pids[i]      = g_par_pool.lpt_buf[i].pid;
        g_par_pool.lpt_orig_idxs[i] = g_par_pool.lpt_buf[i].orig_idx;
    }

    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("par_reg_pre", 0);
    PreWarmParallelCountryReadState();

    LARGE_INTEGER pq0{}, pq1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&pq0);

    ParallelProvModCollector mod_col;
    ParallelCtryMutCollector ctry_col;
    ParallelJitJobCtx job{};
    job.dispatch_gen   = ++g_par_pool.dispatch_gen;
    job.eff_void       = eff_void;
    job.prep_blk       = prep_blk;
    job.pids           = g_par_pool.lpt_pids.data();
    job.orig_idxs      = g_par_pool.lpt_orig_idxs.data();
    job.mod_collector  = &mod_col;
    job.ctry_collector = &ctry_col;
    job.prov_arr       = prov_arr;
    job.arg3           = arg3;
    memcpy(job.template_scope, template_child_scope, 0xD0);

    g_parallel_active_cnt.fetch_add(1u, std::memory_order_acq_rel);
    const auto dres = pool.DispatchWithThreshold(0, static_cast<int32_t>(cnt), 1u, &job, &ParOuterRegionTask);
    g_parallel_active_cnt.fetch_sub(1u, std::memory_order_acq_rel);
    if (dres == eng::par::DispatchResult::Busy) return false;
    CommitParallelProvModCollector(mod_col);
    CommitParallelCtryMutCollector(ctry_col);

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&pq1);
        g_par_pool.par_reg_qpc += (pq1.QuadPart - pq0.QuadPart);
    }
    g_par_pool.par_reg_loops++;
    g_par_pool.par_reg_regions += cnt;
    return true;
}

bool EnterBatchScope() {
    if (!g_cfg.verify_mode && !t_flushing_estates) {
        ++t_estate_batch_depth;
        return true;
    }
    return false;
}

void LeaveBatchScope(bool active) {
    if (active && t_estate_batch_depth > 0) {
        if (--t_estate_batch_depth == 0 && HasAnyDirtyBatch()) {
            FlushDirtyEstatesInternal("loop_batch_exit", 0);
        }
    }
}

void FlushPendingBatchesIfAny() {
    if (HasAnyDirtyBatch()) {
        FlushDirtyEstatesInternal("mt_loop_barrier", 0);
    }
}

bool InitVarAccel(uintptr_t eu4_base, const AccelConfig& cfg_in) {
    g_eu4_base = eu4_base;
    g_cfg = cfg_in;
    if (!g_cfg.fast_variables && !g_cfg.verify_mode) {
        g_cfg.fast_save_load      = false;
        g_cfg.bytecode_effects    = false;
        g_cfg.fast_localvar       = false;
        g_cfg.fast_while_loop     = false;
    }
    const AccelConfig& cfg = g_cfg;

    perf_hook::InitNearPool(eu4_base);

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    g_qpc_to_ms = 1000.0 / static_cast<double>(freq.QuadPart);

    g_vtbl_set       = eu4_base + eu4::RVA_Vtbl_SetVarEff;
    g_vtbl_chg       = eu4_base + eu4::RVA_Vtbl_ChangeVarEff;
    g_vtbl_sub       = eu4_base + eu4::RVA_Vtbl_SubVarEff;
    g_vtbl_mul       = eu4_base + eu4::RVA_Vtbl_MulVarEff;
    g_vtbl_div       = eu4_base + eu4::RVA_Vtbl_DivVarEff;
    g_vtbl_round     = eu4_base + (eu4::kVHookRoundVarEff.slot_rva - 0x78u);
    g_vtbl_mod       = eu4_base + (eu4::kVHookModVarEff.slot_rva - 0x78u);
    g_vtbl_sqrt      = eu4_base + (eu4::kVHookSqrtVarEff.slot_rva - 0x78u);
    g_vtbl_while     = eu4_base + eu4::RVA_Vtbl_WhileEff;

    g_orig_has_prov_flag = reinterpret_cast<FnTrigEval>(eu4_base + eu4::kVHookHasProvFlag.fn_rva);
    g_orig_has_ctry_flag = reinterpret_cast<FnTrigEval>(eu4_base + eu4::kVHookHasCountryFlag.fn_rva);
    g_orig_has_prov_mod  = reinterpret_cast<FnTrigEval>(eu4_base + eu4::kVHookHasProvModTrig.fn_rva);
    g_orig_has_ctry_mod  = reinterpret_cast<FnTrigEval>(eu4_base + eu4::kVHookHasCtryModTrig.fn_rva);
    g_vtbl_if        = eu4_base + eu4::RVA_Vtbl_IfEff;
    g_vtbl_chk       = eu4_base + eu4::RVA_Vtbl_CheckVarTrig;
    g_vtbl_iseq      = eu4_base + eu4::RVA_Vtbl_IsEqVarTrig;
    g_vtbl_prov_flag = eu4_base + eu4::RVA_Vtbl_HasProvFlag;
    g_vtbl_ctry_flag = eu4_base + eu4::RVA_Vtbl_HasCountryFlag;
    g_vtbl_or        = eu4_base + eu4::RVA_Vtbl_OrTrig;
    g_vtbl_not       = eu4_base + eu4::RVA_Vtbl_NotTrig;
    g_vtbl_estate1   = eu4_base + eu4::RVA_Vtbl_EstateEff1;
    g_vtbl_estate2   = eu4_base + eu4::RVA_Vtbl_EstateEff2;
    g_vtbl_custom_tooltip = eu4_base + eu4::RVA_Vtbl_CustomTooltip;
    g_vtbl_add_prov_mod   = eu4_base + eu4::RVA_Vtbl_AddProvModEff;
    g_vtbl_rem_prov_mod   = eu4_base + eu4::RVA_Vtbl_RemProvModEff;
    g_vtbl_add_ctry_mod   = eu4_base + eu4::RVA_Vtbl_AddCtryModEff;
    g_vtbl_rem_ctry_mod   = eu4_base + eu4::RVA_Vtbl_RemCtryModEff;
    g_vtbl_has_prov_mod   = eu4_base + eu4::RVA_Vtbl_HasProvModTrig;
    g_vtbl_has_ctry_mod   = eu4_base + eu4::RVA_Vtbl_HasCtryModTrig;
    g_vtbl_and_bool_wrap  = eu4_base + eu4::RVA_Vtbl_AndBoolWrap;
    g_vtbl_scope_switch   = eu4_base + eu4::RVA_Vtbl_ScopeSwitchTrig;
    g_vtbl_has_dlc        = eu4_base + eu4::RVA_Vtbl_HasDlcTrig;
    g_vtbl_trig_gov_ref       = eu4_base + eu4::RVA_Vtbl_TrigGovReform;
    g_vtbl_trig_gov_attr      = eu4_base + eu4::RVA_Vtbl_TrigGovAttr;
    g_vtbl_trig_gov_attr_bool = eu4::RVA_Vtbl_TrigGovAttrBool ? (eu4_base + eu4::RVA_Vtbl_TrigGovAttrBool) : 0;
    g_vtbl_trig_gov_flag      = eu4_base + eu4::RVA_Vtbl_TrigGovFlag;
    g_vtbl_trig_government    = eu4_base + eu4::RVA_Vtbl_TrigGovernment;
    g_vtbl_trig_subj_of_type  = eu4_base + eu4::RVA_Vtbl_TrigSubjOfType;
    g_vtbl_trig_subj_of_type1 = eu4_base + eu4::RVA_Vtbl_TrigSubjOfType1;
    g_vtbl_trig_overlord  = eu4_base + eu4::RVA_Vtbl_TrigOverlordB;
    g_vtbl_trig_ctry_int  = eu4_base + eu4::RVA_Vtbl_TrigCtryInt;
    g_vtbl_trig_prov_ptr  = eu4_base + eu4::RVA_Vtbl_TrigProvPtr;
    g_vtbl_trig_is_year   = eu4_base + eu4::RVA_Vtbl_TrigIsYear;
    g_vtbl_trig_ai        = eu4_base + eu4::RVA_Vtbl_TrigAi;
    g_vtbl_trig_is_at_war = eu4_base + eu4::RVA_Vtbl_TrigIsAtWar;
    g_vtbl_trig_is_subj   = eu4_base + eu4::RVA_Vtbl_TrigIsSubject;
    g_vtbl_has_glob_flag  = eu4_base + eu4::RVA_Vtbl_HasGlobalFlag;
    g_vtbl_trig_relig_tol = eu4_base + eu4::RVA_Vtbl_TrigReligTol;
    g_vtbl_trig_is_capital = eu4_base + eu4::RVA_Vtbl_TrigIsCapital;
    g_vtbl_trig_always    = eu4_base + eu4::RVA_Vtbl_TrigAlways;
    g_vtbl_trig_owned_by  = eu4_base + eu4::RVA_Vtbl_TrigOwnedBy;
    g_vtbl_trig_is_city   = eu4_base + eu4::RVA_Vtbl_TrigIsCity;
    g_vtbl_trig_is_city_raw  = eu4_base + eu4::RVA_Vtbl_TrigIsCityRaw;
    g_vtbl_trig_is_colony    = eu4_base + eu4::RVA_Vtbl_TrigIsColony;
    g_vtbl_trig_prov958_bit6 = eu4_base + eu4::RVA_Vtbl_TrigProv958Bit6;
    g_vtbl_trig_prov_bit3    = eu4_base + eu4::RVA_Vtbl_TrigProvBit3;
    g_vtbl_trig_prov_ptr550  = eu4_base + eu4::RVA_Vtbl_TrigProvPtr550;
    g_vtbl_trig_prov_ptr388  = eu4_base + eu4::RVA_Vtbl_TrigProvPtr388;
    g_vtbl_trig_has_building = eu4_base + eu4::RVA_Vtbl_TrigHasBuilding;
    g_vtbl_trig_prov_id      = eu4_base + eu4::RVA_Vtbl_TrigProvId;
    g_vtbl_trig_exists_tag   = eu4_base + eu4::RVA_Vtbl_TrigExistsTag;
    g_vtbl_set_prov_flag     = eu4_base + eu4::RVA_Vtbl_SetProvFlagEff;
    g_vtbl_clr_prov_flag     = eu4_base + eu4::RVA_Vtbl_ClrProvFlagEff;
    g_vtbl_set_glob_flag     = eu4_base + eu4::RVA_Vtbl_SetGlobFlagEff;
    g_vtbl_clr_glob_flag     = eu4_base + eu4::RVA_Vtbl_ClrGlobFlagEff;
    g_vtbl_scope_switch_eff = eu4_base + eu4::RVA_Vtbl_ScopeSwitchEff;
    g_vtbl_trig_switch      = eu4_base + eu4::RVA_Vtbl_TrigSwitchEff;
    g_vtbl_trig_inst_prog   = eu4_base + eu4::RVA_Vtbl_TrigInstProg;
    g_vtbl_trig_had_pflag   = eu4_base + eu4::RVA_Vtbl_TrigHadProvFlag;
    g_vtbl_trig_area        = eu4_base + eu4::RVA_Vtbl_TrigArea;
    g_vtbl_trig_num_of_cities = eu4_base + eu4::RVA_Vtbl_TrigNumOfCities;
    g_vtbl_trig_has_any_dis   = eu4_base + eu4::RVA_Vtbl_TrigHasAnyDis;
    g_vtbl_trig_is_eoc        = eu4_base + eu4::RVA_Vtbl_TrigIsEoC;
    g_vtbl_trig_current_age   = eu4_base + eu4::RVA_Vtbl_TrigCurrentAge;
    g_vtbl_trig_continent     = eu4_base + eu4::RVA_Vtbl_TrigContinent;
    g_vtbl_trig_is_month      = eu4_base + eu4::RVA_Vtbl_TrigIsMonth;
    g_vtbl_trig_superregion   = eu4_base + eu4::RVA_Vtbl_TrigRegion;
    g_vtbl_trig_region        = eu4_base + eu4::RVA_Vtbl_TrigSuperRegion;
    g_vtbl_trig_prov_estate   = eu4_base + eu4::RVA_Vtbl_TrigProvEstate;
    g_vtbl_trig_culture       = eu4_base + eu4::RVA_Vtbl_TrigRelig2;
    g_vtbl_trig_cult_grp      = eu4_base + eu4::RVA_Vtbl_TrigReligGroup;
    g_vtbl_trig_is_emperor    = eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget;
    g_vtbl_trig_absolutism    = eu4::RVA_Vtbl_TrigAbsolutism ? (eu4_base + eu4::RVA_Vtbl_TrigAbsolutism) : 0;
    g_vtbl_trig_light_ship    = eu4::RVA_Vtbl_TrigLightShip  ? (eu4_base + eu4::RVA_Vtbl_TrigLightShip)  : 0;
    g_vtbl_trig_heavy_ship    = eu4::RVA_Vtbl_TrigHeavyShip  ? (eu4_base + eu4::RVA_Vtbl_TrigHeavyShip)  : 0;
    g_vtbl_set_ctry_flag      = eu4::RVA_Vtbl_SetCtryFlagEff ? (eu4_base + eu4::RVA_Vtbl_SetCtryFlagEff) : 0;
    g_vtbl_clr_ctry_flag      = eu4::RVA_Vtbl_ClrCtryFlagEff ? (eu4_base + eu4::RVA_Vtbl_ClrCtryFlagEff) : 0;
    g_vtbl_trig_former_colonial  = eu4::RVA_Vtbl_TrigFormerColonial ? (eu4_base + eu4::RVA_Vtbl_TrigFormerColonial) : 0;
    g_vtbl_trig_is_island        = eu4::RVA_Vtbl_TrigIsIsland       ? (eu4_base + eu4::RVA_Vtbl_TrigIsIsland)       : 0;
    g_vtbl_trig_num_of_loans     = eu4::RVA_Vtbl_TrigNumOfLoans     ? (eu4_base + eu4::RVA_Vtbl_TrigNumOfLoans)     : 0;
    g_vtbl_trig_gov_rank         = eu4::RVA_Vtbl_TrigGovRank        ? (eu4_base + eu4::RVA_Vtbl_TrigGovRank)        : 0;
    g_vtbl_trig_normal_hist      = eu4::RVA_Vtbl_TrigNormalHist     ? (eu4_base + eu4::RVA_Vtbl_TrigNormalHist)     : 0;
    g_vtbl_trig_is_relig_enabled = eu4::RVA_Vtbl_TrigIsReligEnabled ? (eu4_base + eu4::RVA_Vtbl_TrigIsReligEnabled) : 0;
    g_vtbl_trig_uses_doom        = eu4::RVA_Vtbl_TrigUsesDoom       ? (eu4_base + eu4::RVA_Vtbl_TrigUsesDoom)       : 0;
    g_vtbl_trig_ctry_e1c         = eu4_base + eu4::RVA_Vtbl_TrigCtryE1C;
    g_vtbl_trig_same_trade_node  = eu4::RVA_Vtbl_TrigSameTradeNode   ? (eu4_base + eu4::RVA_Vtbl_TrigSameTradeNode)   : 0;
    g_vtbl_trig_owner_acc_cult   = eu4::RVA_Vtbl_TrigHasOwnerAccCult ? (eu4_base + eu4::RVA_Vtbl_TrigHasOwnerAccCult) : 0;
    g_vtbl_trig_is_part_hre      = eu4::RVA_Vtbl_TrigIsPartOfHRE     ? (eu4_base + eu4::RVA_Vtbl_TrigIsPartOfHRE)     : 0;
    g_vtbl_trig_owner_culture    = eu4::RVA_Vtbl_TrigOwnerCulture    ? (eu4_base + eu4::RVA_Vtbl_TrigOwnerCulture)    : 0;
    g_vtbl_trig_prov_group       = eu4::RVA_Vtbl_TrigProvGroup       ? (eu4_base + eu4::RVA_Vtbl_TrigProvGroup)       : 0;
    g_vtbl_trig_is_revolutionary = eu4::RVA_Vtbl_TrigIsRevolutionary ? (eu4_base + eu4::RVA_Vtbl_TrigIsRevolutionary) : 0;
    g_vtbl_trig_non_sov_subj_holds = eu4::RVA_Vtbl_TrigNonSovSubjHolds ? (eu4_base + eu4::RVA_Vtbl_TrigNonSovSubjHolds) : 0;
    g_vtbl_trig_is_home_owner_area = eu4::RVA_Vtbl_TrigIsHomeOwnerArea ? (eu4_base + eu4::RVA_Vtbl_TrigIsHomeOwnerArea) : 0;
    g_vtbl_trig_is_core            = eu4::RVA_Vtbl_TrigIsCore           ? (eu4_base + eu4::RVA_Vtbl_TrigIsCore)           : 0;
    g_vtbl_trig_development        = eu4::RVA_Vtbl_TrigDevelopment      ? (eu4_base + eu4::RVA_Vtbl_TrigDevelopment)      : 0;
    g_vtbl_trig_has_opinion        = eu4::RVA_Vtbl_TrigHasOpinion       ? (eu4_base + eu4::RVA_Vtbl_TrigHasOpinion)       : 0;
    g_vtbl_trig_controlled_by      = eu4::RVA_Vtbl_TrigControlledBy     ? (eu4_base + eu4::RVA_Vtbl_TrigControlledBy)     : 0;
    g_vtbl_trig_culture_real       = eu4::RVA_Vtbl_TrigCulture          ? (eu4_base + eu4::RVA_Vtbl_TrigCulture)          : 0;
    g_vtbl_trig_is_neighbor        = eu4::RVA_Vtbl_TrigIsNeighborOf     ? (eu4_base + eu4::RVA_Vtbl_TrigIsNeighborOf)     : 0;
    g_vtbl_trig_dynasty            = eu4::RVA_Vtbl_TrigDynasty          ? (eu4_base + eu4::RVA_Vtbl_TrigDynasty)          : 0;
    g_vtbl_save_event_tgt          = eu4::RVA_Vtbl_SaveEventTgtEff      ? (eu4_base + eu4::RVA_Vtbl_SaveEventTgtEff)      : 0;
    g_vtbl_rem_bldg                = eu4::RVA_Vtbl_RemBuildingEff       ? (eu4_base + eu4::RVA_Vtbl_RemBuildingEff)       : 0;
    g_et_names_ptr                 = eu4::RVA_g_EventTgtNames           ? (eu4_base + eu4::RVA_g_EventTgtNames)           : 0;
    g_et_empty_str_ptr             = eu4::RVA_g_EventTgtEmptyStr        ? (eu4_base + eu4::RVA_g_EventTgtEmptyStr)        : 0;
    g_vtbl_prov_list_6783e0      = eu4_base + eu4::RVA_Vtbl_ProvList6783E0;
    g_vtbl_region_eff     = eu4_base + eu4::RVA_Vtbl_RegionEff;
    g_vtbl_export_var     = eu4_base + eu4::RVA_Vtbl_ExportVarEff;
    g_fn_and_eval    = eu4_base + eu4::RVA_Fn_AndTrigEval;

    g_fn_eff_src_prov     = reinterpret_cast<FnGetSrcProv>(eu4_base + eu4::RVA_EffGetSrcProvId);
    g_fn_eff_src_country  = reinterpret_cast<FnGetSrcCountry>(eu4_base + eu4::RVA_EffGetSrcCountry);
    g_fn_eff_resolve_et   = eu4::RVA_Fn_EffResolveEventTgt ? reinterpret_cast<FnEffResolveET>(eu4_base + eu4::RVA_Fn_EffResolveEventTgt) : nullptr;
    g_fn_orig_trig_culture = eu4::RVA_Fn_TrigCulture ? reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigCulture) : nullptr;
    g_fn_trig_src_prov    = reinterpret_cast<FnGetSrcProv>(eu4_base + eu4::RVA_TrigGetSrcProvId);
    g_fn_trig_src_country = reinterpret_cast<FnGetSrcCountry>(eu4_base + eu4::RVA_TrigGetSrcCountry);
    g_fn_read_fixed       = reinterpret_cast<FnReadFixed>(eu4_base + eu4::RVA_ReadFixedPoint);
    g_fn_read_error       = reinterpret_cast<FnReadError>(eu4_base + eu4::RVA_ReadError);
    g_fn_prov_add_mod     = reinterpret_cast<FnProvAddTempMod>(eu4_base + eu4::RVA_ProvAddTempMod);
    g_fn_prov_rem_mod     = reinterpret_cast<FnProvRemTempMod>(eu4_base + eu4::RVA_ProvRemTempMod);
    g_fn_prov_calc_revolt = reinterpret_cast<FnProvCalcRevolt>(eu4_base + eu4::RVA_ProvCalcRevolt);
    g_fn_prov_calc_mod    = reinterpret_cast<FnProvCalcMod>(eu4_base + eu4::RVA_ProvCalcMod);
    g_fn_check_dlc        = reinterpret_cast<FnCheckDlcFlag>(eu4_base + eu4::RVA_CheckDlcFlag);
    g_fn_resolve_target_scope = reinterpret_cast<FnResolveTargetScope>(eu4_base + eu4::RVA_ResolveTargetScope);
    g_fn_cscope_ctor      = reinterpret_cast<FnScopeCtor3>(eu4_base + eu4::RVA_CScope_Ctor);
    g_fn_cscope_dtor      = reinterpret_cast<FnScopeDtor>(eu4_base + eu4::RVA_CScope_Dtor);
    g_fn_get_country_gov  = reinterpret_cast<FnGetPtr1>(eu4_base + eu4::RVA_GetCountryGov);
    g_fn_ctry_uses_doom   = eu4::RVA_Fn_CtryUsesDoom ? reinterpret_cast<FnBool1>(eu4_base + eu4::RVA_Fn_CtryUsesDoom) : nullptr;
    g_fn_gov_check_7ac920 = reinterpret_cast<FnBool1>(eu4_base + eu4::RVA_GovCheck7AC920);
    g_fn_get_overlord     = reinterpret_cast<FnGetPtr1>(eu4_base + eu4::RVA_GetOverlord);
    g_fn_gov_attr_7b1a80  = reinterpret_cast<FnBool2Ptr>(eu4_base + eu4::RVA_GovAttr7B1A80);
    g_fn_gov_ref_7a6020   = reinterpret_cast<FnBool2I32>(eu4_base + eu4::RVA_GovRef7A6020);
    g_fn_gov_ref_7a6650   = reinterpret_cast<FnBool2I32>(eu4_base + eu4::RVA_GovRef7A6650);
    g_fn_get_def_gov      = reinterpret_cast<FnGetPtr0>(eu4_base + eu4::RVA_Fn_GetDefaultGov);
    g_fn_get_fb_gov       = reinterpret_cast<FnGetPtr0>(eu4_base + eu4::RVA_Fn_GetFallbackGov);
    g_fn_gov_no_estates   = reinterpret_cast<FnGovNoEstates>(eu4_base + eu4::RVA_Fn_GovNoEstates);
    g_fn_get_all_gov_names = reinterpret_cast<FnGetPtr0>(eu4_base + eu4::RVA_Fn_GetAllGovNames);
    g_fn_get_gov_cat       = reinterpret_cast<FnGetI32Ptr1>(eu4_base + eu4::RVA_Fn_GetGovCategory);
    g_fn_resolve_relig     = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_ResolveRelig);
    g_fn_resolve_relig_grp = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_ResolveReligGrp);
    g_fn_resolve_cult      = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_ResolveCult);
    g_fn_resolve_cult_grp  = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_ResolveCultGrp);
    g_fn_has_dlc_eval     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_HasDlcEval);
    g_fn_orig_gov_ref     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigGovRef);
    g_fn_orig_gov_attr    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigGovAttr);
    g_fn_orig_gov_flag    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigGovFlag);
    g_fn_orig_government    = reinterpret_cast<FnTrigEval>(*reinterpret_cast<void* const*>(g_vtbl_trig_government + 0x30));
    g_fn_orig_subj_of_type  = reinterpret_cast<FnTrigEval>(*reinterpret_cast<void* const*>(g_vtbl_trig_subj_of_type + 0x30));
    g_fn_orig_subj_of_type1 = reinterpret_cast<FnTrigEval>(*reinterpret_cast<void* const*>(g_vtbl_trig_subj_of_type1 + 0x30));
    g_fn_orig_overlord_b  = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigOverlordB);
    g_fn_orig_ctry_int    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigCtryInt);
    g_fn_orig_prov_ptr    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProvPtr);
    g_fn_get_date_year    = reinterpret_cast<FnGetDateYear>(eu4_base + eu4::RVA_GetDateYear);
    g_fn_get_date_doy     = eu4::RVA_Fn_DateGetDayOfYear ? reinterpret_cast<FnGetDateYear>(eu4_base + eu4::RVA_Fn_DateGetDayOfYear) : nullptr;
    g_fn_token_to_str     = eu4::RVA_Fn_TokenToStr       ? reinterpret_cast<FnTokenToStr>(eu4_base + eu4::RVA_Fn_TokenToStr)       : nullptr;
    g_fn_orig_is_year     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsYear);
    g_fn_orig_ai          = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigAi);
    g_fn_orig_is_at_war   = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsAtWar);
    g_fn_orig_is_subj     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsSubj);
    g_fn_orig_has_glob_flag = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigHasGlobFlag);
    g_fn_ctry_get_tol_3003b0 = reinterpret_cast<FnCtryGetTolCore>(eu4_base + eu4::RVA_CtryGetTolCore);
    g_fn_orig_relig_tol      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigReligTol);
    g_fn_orig_is_capital     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsCapital);
    g_fn_orig_is_city_raw    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsCityRaw);
    g_fn_orig_is_colony      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsColony);
    g_fn_orig_prov958_bit6   = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProv958Bit6);
    g_fn_orig_prov_bit3      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProvBit3);
    g_fn_orig_prov_ptr550    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProvPtr550);
    g_fn_orig_prov_ptr388    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProvPtr388);
    g_fn_orig_has_building   = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigHasBuilding);
    g_fn_orig_prov_id        = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigProvId);
    g_fn_orig_exists_tag     = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigExistsTag);
    g_fn_orig_inst_prog      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigInstProg);
    g_fn_orig_had_pflag      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigHadPFlag);
    g_fn_orig_area           = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigArea);
    g_fn_orig_num_of_cities  = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigNumOfCities);
    g_fn_orig_has_any_dis    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigHasAnyDis);
    g_fn_orig_is_eoc         = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigIsEoC);
    g_fn_orig_current_age    = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigCurrentAge);
    g_fn_orig_continent      = reinterpret_cast<FnTrigEval>(eu4_base + eu4::RVA_Fn_TrigContinent);
    g_fn_lookup_continent    = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_LookupContinent);
    g_fn_lookup_region       = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_LookupRegion);
    g_fn_find_region         = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_Fn_FindRegion);
    g_fn_prov_get_flag_date  = reinterpret_cast<FnProvGetFlagDate>(eu4_base + eu4::RVA_ProvGetFlagDate);
    g_fn_lookup_area         = reinterpret_cast<FnGetPtr2>(eu4_base + eu4::RVA_LookupArea);
    g_fn_get_prov_data_9aa80 = reinterpret_cast<FnGetProvData9AA80>(eu4_base + eu4::RVA_Fn_GetProvData9AA80);
    g_fn_ctry_d18_query      = reinterpret_cast<FnCtryD18Query>(eu4_base + eu4::RVA_Fn_CtryD18Query);
    g_fn_export_eval1        = reinterpret_cast<FnExportEval>(eu4_base + eu4::RVA_Fn_ExportEval1);
    g_fn_export_eval2        = reinterpret_cast<FnExportEval>(eu4_base + eu4::RVA_Fn_ExportEval2);

    memset(g_empty_cmod, 0, sizeof(g_empty_cmod));
    *reinterpret_cast<uintptr_t*>(g_empty_cmod + 0x00) = eu4_base + eu4::RVA_Vtbl_CModifier;
    *reinterpret_cast<uint32_t*>(g_empty_cmod + 0x08)  = 0x165u;
    *reinterpret_cast<uint64_t*>(g_empty_cmod + 0x30)  = 0x0Full;
    *reinterpret_cast<uintptr_t*>(g_empty_cmod + 0x50) = eu4_base + eu4::RVA_Vtbl_CModArr;
    *reinterpret_cast<void**>(g_empty_cmod + 0x58)     = g_empty_cmod + 0x68;
    *reinterpret_cast<uint64_t*>(g_empty_cmod + 0x60)  = 8ull;

    auto check_req_inline = [&](const eu4::HookSpec& s) -> bool {
        if (s.rva == 0 || !perf_hook::CheckPrologue(eu4_base + s.rva, s.prologue, s.len)) {
            char err[160];
            sprintf_s(err, "[ABORT] Inline prologue mismatch on %s @ +0x%06llX — safe no-op!",
                      s.name, static_cast<unsigned long long>(s.rva));
            LogLine(g_cfg.log_path, err);
            return false;
        }
        return true;
    };
    auto check_req_vtable = [&](const eu4::VTableHookSpec& v) -> bool {
        if (v.slot_rva == 0 || v.fn_rva == 0 ||
            !perf_hook::CheckVTableSlot(eu4_base + v.slot_rva, eu4_base + v.fn_rva)) {
            char err[160];
            sprintf_s(err, "[ABORT] VTable mismatch on %s @ +0x%07llX — safe no-op!",
                      v.name, static_cast<unsigned long long>(v.slot_rva));
            LogLine(g_cfg.log_path, err);
            return false;
        }
        return true;
    };

    const eu4::HookSpec* core_inline[] = {
        &eu4::kHookDailyUpdate, &eu4::kHookDailySub, &eu4::kHookMonthlySub,
        &eu4::kHookProvReset, &eu4::kHookCountryCalcMod
    };
    for (const auto* s : core_inline) {
        if (!check_req_inline(*s)) return false;
    }
    if (cfg.estate_batch || cfg.deep_xray) {
        if (!check_req_inline(eu4::kHookRecalcEstate)) return false;
    }
    if (cfg.country_mod_opt && !cfg.verify_mode) {
        if (!check_req_inline(eu4::kHookCtryMod34D160) ||
            !check_req_inline(eu4::kHookCtryMod34DEA0) ||
            !check_req_inline(eu4::kHookCtryMod2E1670)) return false;
    }
    const bool need_flag_hooks_pre = cfg.fast_variables || cfg.simd_flags;
    if (need_flag_hooks_pre) {
        if (!check_req_inline(eu4::kHookFlagsSet) ||
            !check_req_inline(eu4::kHookFlagsClear) ||
            !check_req_inline(eu4::kHookFlagsClearAll) ||
            !check_req_vtable(eu4::kVHookFlagsReadMember)) return false;
    }
    if (cfg.fast_variables) {
        const eu4::HookSpec* var_inline[] = {
            &eu4::kHookGetFromScope, &eu4::kHookGetVariable, &eu4::kHookSetVariable, &eu4::kHookHasVariable,
            &eu4::kHookCountryReset, &eu4::kHookMapClear,
            &eu4::kHookNativeMut1, &eu4::kHookNativeMut2, &eu4::kHookNativeMut3, &eu4::kHookNativeMut4
        };
        for (const auto* s : var_inline) {
            if (!check_req_inline(*s)) return false;
        }
    }
    if (cfg.fast_variables || cfg.fast_refresh_knowledge || cfg.fast_ai_prov_val) {
        if (!check_req_inline(eu4::kHookChangeTags)) return false;
    }
    if (cfg.bytecode_triggers) {
        if (!check_req_inline(eu4::kHookAndTrig)) return false;
    }
    if (cfg.fast_event_triggers && !cfg.verify_mode) {
        if (!check_req_inline(eu4::kHookEventCanTrigger)) return false;
    }

    if (cfg.fast_variables) {
        const eu4::VTableHookSpec* var_vtable[] = {
            &eu4::kVHookFlagsReadMember, &eu4::kVHookLocResolve,
            &eu4::kVHookSetVarEff, &eu4::kVHookChangeVarEff, &eu4::kVHookSubVarEff,
            &eu4::kVHookMulVarEff, &eu4::kVHookDivVarEff,
            &eu4::kVHookRoundVarEff, &eu4::kVHookSqrtVarEff, &eu4::kVHookModVarEff,
            &eu4::kVHookCheckVarTrig, &eu4::kVHookIsEqVarTrig,
            &eu4::kVHookWriteMembers, &eu4::kVHookReadMember,
            &eu4::kVHookProvWriteMem, &eu4::kVHookCountryWriteMem
        };
        for (const auto* v : var_vtable) {
            if (!check_req_vtable(*v)) return false;
        }
        if (!cfg.verify_mode && !check_req_vtable(eu4::kVHookExportVarEff)) return false;
    }
    if (cfg.fast_localvar && !check_req_vtable(eu4::kVHookVarArithTrig)) return false;
    if (cfg.simd_flags) {
        if (!check_req_vtable(eu4::kVHookHasProvFlag) ||
            !check_req_vtable(eu4::kVHookHasCountryFlag)) return false;
    }
    if (cfg.bytecode_effects) {
        if (!check_req_vtable(eu4::kVHookIfEff)) return false;
        if (!cfg.verify_mode) {
            if (!check_req_vtable(eu4::kVHookScopeSwitchEff) ||
                !check_req_vtable(eu4::kVHookTriggerSwitchEff)) return false;
        }
    }
    if (cfg.bytecode_triggers) {
        if (!check_req_vtable(eu4::kVHookOrTrig) || !check_req_vtable(eu4::kVHookNotTrig)) return false;
        if (cfg.fast_native_triggers && !cfg.verify_mode) {
            if (!check_req_vtable(eu4::kVHookAndBoolWrap) ||
                !check_req_vtable(eu4::kVHookScopeSwitchTrig)) return false;
        }
    }
    if (cfg.fast_while_loop && !cfg.verify_mode && !check_req_vtable(eu4::kVHookWhileEff)) return false;
    if (cfg.prov_mod_opt && !cfg.verify_mode) {
        if (!check_req_vtable(eu4::kVHookAddProvModEff) ||
            !check_req_vtable(eu4::kVHookRemProvModEff) ||
            !check_req_vtable(eu4::kVHookChangeBaseDevEff)) return false;
        if (cfg.fast_event_triggers && cfg.bytecode_triggers &&
            !check_req_vtable(eu4::kVHookEveryCountryEff)) return false;
    }
    if (cfg.country_mod_opt && !cfg.verify_mode) {
        if (!check_req_vtable(eu4::kVHookAddCtryModEff) ||
            !check_req_vtable(eu4::kVHookRemCtryModEff)) return false;
    }
    if (cfg.fast_mod_triggers && !cfg.verify_mode) {
        if (!check_req_vtable(eu4::kVHookHasProvModTrig) ||
            !check_req_vtable(eu4::kVHookHasCtryModTrig)) return false;
    }
    if (cfg.fast_event_triggers && !cfg.verify_mode) {
        if (!check_req_vtable(eu4::kVHookAnyProvTrig) ||
            !check_req_vtable(eu4::kVHookAnyCountryTrig) ||
            !check_req_vtable(eu4::kVHookAnyKnownCountryTrig)) return false;
    }

    if (cfg.fast_variables || cfg.bytecode_effects || cfg.fast_localvar || cfg.verify_mode) {
        g_prov_tables     = new FlatTable[kMaxProvinces]();
        g_country_tables  = new FlatTable[kMaxCountries]();
        g_ast_cache       = new AstSlot[kAstCacheSize]();
        g_country_ptr_map = new CountryPtrSlot[kCountryMapSize]();
        g_block_cache     = new BlockCacheSlot[kBlockCacheSize]();
        g_var_arith_cache = new VarArithSlot[kVarArithCacheSz]();
        g_intern_table    = new InternHashSlot[kInternHashSize]();
        g_id_to_str       = new InternedString[kMaxVarIds]();
        g_var_sort_rank   = new uint16_t[kMaxVarIds]();
    }
    if (cfg.bytecode_triggers || cfg.fast_event_triggers || cfg.bytecode_effects || cfg.verify_mode) {
        g_trig_cache      = new TrigCacheSlot[kTrigCacheSize]();
        g_event_cache     = new EventCacheSlot[kEventCacheSize]();
    }
    if (cfg.fast_mod_triggers && !cfg.verify_mode) {
        g_ctry_mod_bloom_slots = new CtryModBloomSlot[kMaxCountries]();
        for (uint32_t i = 0; i < kMaxCountries; ++i) {
            g_ctry_mod_bloom_gen[i].store(1u, std::memory_order_relaxed);
        }
    }

    char hdr[440];
    sprintf_s(hdr, "=== eu4_perf_accel " EU4_PERF_VERSION_TAG " Next-Gen Engine Accelerator (%s, vars=%d, rk=%d(v=%d), truce=%d, relnoop=%d, aipv=%d, parser=%d, mimalloc=%d, evt=%d, ir=%d, jit=%d) ===",
              cfg.verify_mode ? "VERIFY" : "ACCEL", cfg.fast_variables ? 1 : 0,
              cfg.fast_refresh_knowledge ? 1 : 0, cfg.verify_rk ? 1 : 0,
              cfg.fast_truce_check ? 1 : 0, cfg.fast_rel_noop ? 1 : 0, cfg.fast_ai_prov_val ? 1 : 0,
              cfg.fast_parser ? 1 : 0,
              cfg.fast_slab_alloc ? 1 : 0,
              cfg.fast_event_triggers ? 1 : 0,
              cfg.bytecode_effects ? 1 : 0, cfg.x64_jit ? 1 : 0);
    LogLine(g_cfg.log_path, hdr);

    bool ok = true;

    ok &= InstallNear5Typed(eu4::kHookDailyUpdate, &DetourDailyUpdateBench, &g_orig_daily_update);
    ok &= InstallNear5Typed(eu4::kHookDailySub, &DetourDailySubXRay, &g_orig_daily_sub);
    ok &= InstallNear5Typed(eu4::kHookMonthlySub, &DetourMonthlySubXRay, &g_orig_monthly_sub);
    ok &= InstallNear5Typed(eu4::kHookProvReset, &DetourProvReset, &g_orig_prov_reset);
    ok &= InstallNear5Typed(eu4::kHookCountryCalcMod, &DetourCalcModXRay, &g_orig_country_calc_mod);
    eu4_simcache::RegisterSessionResetCallback([]() {
        InvalidateProvFlagIndex();
        InvalidateCountryFlagIndex();
        NotifyCountryModBloomGlobalInvalidate();
        g_global_flag_epoch.fetch_add(1u, std::memory_order_release);
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
    });
    eu4_simcache::RegisterCtryModRemovedCallback([](const void* ctry) {
        NotifyCountryModListChanged(ctry);
    });
    if (cfg.estate_batch || cfg.deep_xray) {
        ok &= InstallNear5Typed(eu4::kHookRecalcEstate, &DetourRecalcEstate, &g_orig_recalc_estate);
    }
    if (cfg.country_mod_opt && !cfg.verify_mode) {
        ok &= InstallNear5Typed(eu4::kHookCtryMod34D160, &DetourCtryMod34D160, &g_orig_ctry_34d160);
        ok &= InstallNear5Typed(eu4::kHookCtryMod34DEA0, &DetourCtryMod34DEA0, &g_orig_ctry_34dea0);
        ok &= InstallNear5Typed(eu4::kHookCtryMod2E1670, &DetourCtryMod2E1670, &g_orig_ctry_2e1670);
    }
    const bool need_flag_hooks = cfg.fast_variables || cfg.simd_flags;
    if (cfg.fast_variables) {
        ok &= InstallNear5Typed(eu4::kHookGetFromScope, &DetourGetFromScope, &g_orig_get_from_scope);
        ok &= InstallNear5Typed(eu4::kHookGetVariable, &DetourGetVariable, &g_orig_get_var);
        ok &= InstallNear5Typed(eu4::kHookSetVariable, &DetourSetVariable, &g_orig_set_var);
        ok &= InstallNear5Typed(eu4::kHookHasVariable, &DetourHasVariable, &g_orig_has_var);
        ok &= InstallNear5Typed(eu4::kHookCountryReset, &DetourCountryReset, &g_orig_country_reset);
        ok &= InstallNear5Typed(eu4::kHookMapClear, &DetourMapClear, &g_orig_map_clear);
        ok &= InstallNear5Typed(eu4::kHookNativeMut1, &DetourMut1, &g_orig_mut1);
        ok &= InstallNear5Typed(eu4::kHookNativeMut2, &DetourMut2, &g_orig_mut2);
        ok &= InstallNear5Typed(eu4::kHookNativeMut3, &DetourMut3, &g_orig_mut3);
        ok &= InstallNear5Typed(eu4::kHookNativeMut4, &DetourMut4, &g_orig_mut4);
    }
    if (cfg.fast_variables || cfg.fast_refresh_knowledge || cfg.fast_ai_prov_val || cfg.fast_trade_route_clear) {
        ok &= InstallNear5Typed(eu4::kHookChangeTags, &DetourChangeTags, &g_orig_change_tags);
    }
    if (need_flag_hooks) {
        bool fh = true;
        fh &= InstallNear5Typed(eu4::kHookFlagsSet, &DetourFlagsSet, &g_orig_flags_set);
        fh &= InstallNear5Typed(eu4::kHookFlagsClear, &DetourFlagsClear, &g_orig_flags_clear);
        fh &= InstallNear5Typed(eu4::kHookFlagsClearAll, &DetourFlagsClearAll, &g_orig_flags_clear_all);
        g_flag_hooks_installed = fh;
        ok &= fh;
    }
    if (cfg.bytecode_triggers) {
        ok &= InstallNear5Typed(eu4::kHookAndTrig, &DetourLogicTrigger<0>, &g_orig_and_trig);
    }
    auto try_install_opt_near5 = [&](const eu4::HookSpec& spec, auto detour, auto* out_orig) -> bool {
        if (spec.rva == 0 || !perf_hook::CheckPrologue(eu4_base + spec.rva, spec.prologue, spec.len)) {
            return false;
        }
        return InstallNear5Typed(spec, detour, out_orig);
    };

    if (!cfg.verify_mode && cfg.allow_mt_custom_hooks) {
        try_install_opt_near5(eu4::kHookEstateUpdatePriv, &DetourEstateUpdatePriv, &g_orig_estate_update_priv);
        if (!cfg.deep_xray) {
            try_install_opt_near5(eu4::kProbeCtryUpdEstates, &DetourCtryUpdEstates, &g_orig_ctry_upd_estates);
        }
    }

    if (cfg.fast_event_triggers && !cfg.verify_mode) {
        ok &= InstallNear5Typed(eu4::kHookEventCanTrigger, &DetourEventCanTrigger, &g_orig_event_can_trigger);
        ok &= InstallVTableTyped(eu4::kVHookAnyProvTrig, &DetourAnyProvinceTrig, &g_orig_any_province_trig);
        if (eu4::kVHookAllProvCount.slot_rva != 0 && check_req_vtable(eu4::kVHookAllProvCount)) {
            InstallVTableTyped(eu4::kVHookAllProvCount, &DetourAllProvCount, &g_orig_all_prov_count);
        }
        ok &= InstallVTableTyped(eu4::kVHookAnyCountryTrig, &DetourAnyCountryTrig<false>, &g_orig_any_country_trig);
        ok &= InstallVTableTyped(eu4::kVHookAnyKnownCountryTrig, &DetourAnyCountryTrig<true>, &g_orig_any_known_ctry_trig);

        if (cfg.allow_mt_custom_hooks) {
            g_upd_trig_mods_installed = try_install_opt_near5(eu4::kHookUpdateTriggeredMods, &DetourUpdateTriggeredMods, &g_orig_upd_trig_mods);
            try_install_opt_near5(eu4::kHookCTrigModEval, &DetourCTrigModEval, &g_orig_trigmod_eval);
            try_install_opt_near5(eu4::kHookMercCanHire, &DetourMercCanHire, &g_orig_merc_can_hire);
            try_install_opt_near5(eu4::kHookAddAvailMercs, &DetourAddAvailMercs, &g_orig_add_avail_mercs);
            try_install_opt_near5(eu4::kHookEstateIsValid, &DetourEstateIsValid, &g_orig_estate_is_valid);
            try_install_opt_near5(eu4::kHookValidateReforms, &DetourValidateReforms, &g_orig_validate_reforms);
            if (cfg.bytecode_triggers) {
                try_install_opt_near5(eu4::kHookGovReformIsPotential, &DetourGovReformCheck<false>, &g_orig_govref_is_pot);
                try_install_opt_near5(eu4::kHookGovReformIsValid, &DetourGovReformCheck<true>, &g_orig_govref_is_valid);
                try_install_opt_near5(eu4::kHookDiploActionCond, &DetourDiploActionCond, &g_orig_diplo_cond);
                try_install_opt_near5(eu4::kHookNewDiploVisible, &DetourNewDiploIsVisible, &g_orig_newdiplo_vis);
                try_install_opt_near5(eu4::kHookNewDiploAllowed, &DetourNewDiploIsAllowed, &g_orig_newdiplo_all);
                try_install_opt_near5(eu4::kHookNewDiploAIWill,  &DetourNewDiploAIWillDo,  &g_orig_newdiplo_ai);
                g_disaster_hook_installed = try_install_opt_near5(eu4::kHookMonProg3E0C30, &DetourUpdateDisasters, &g_orig_update_disasters);
                if (eu4::RVA_UpdateGovName_LoopStart != 0 && eu4::RVA_UpdateGovName_Exit != 0 &&
                    perf_hook::CheckPrologue(eu4_base + eu4::RVA_UpdateGovName_LoopStart, eu4::kGovNameLoopBytes, 5)) {
                    void* gstub = EmitGovNameFastStub(eu4_base);
                    if (gstub) {
                        g_govname_hook_installed = perf_hook::InstallRawNear5Jump(
                            "GovName_KSWI", eu4_base + eu4::RVA_UpdateGovName_LoopStart, eu4::kGovNameLoopBytes, 5, gstub);
                    }
                }
            }
        }

        if (cfg.allow_v4_daily_monthly && eu4::kHookDailyProvTbb1.rva != 0 &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookDailyProvTbb1.rva,
                                     eu4::kHookDailyProvTbb1.prologue, eu4::kHookDailyProvTbb1.len)) {
            const uint8_t* pfn = reinterpret_cast<const uint8_t*>(eu4_base + eu4::kHookDailyProvTbb1.rva);
            if (pfn[0x2B] == 0x0Fu && pfn[0x2C] == 0xB6u && pfn[0x2D] == 0x05u &&
                pfn[0xFA] == 0xE8u && pfn[0x1B4] == 0xE8u &&
                pfn[0x3DA] == 0xE8u && pfn[0x3E8] == 0xE8u) {
                auto decode_rel32 = [](const uint8_t* ins, size_t disp_off, size_t ins_len) -> uintptr_t {
                    int32_t rel = 0;
                    std::memcpy(&rel, ins + disp_off, sizeof(rel));
                    return reinterpret_cast<uintptr_t>(ins + ins_len) + static_cast<intptr_t>(rel);
                };
                g_pmtth_pulse_ptr     = reinterpret_cast<const uint8_t*>(decode_rel32(pfn + 0x2B, 3u, 7u));
                g_fn_get_event_mgr    = reinterpret_cast<FnGetPtr0>(decode_rel32(pfn + 0xFA, 1u, 5u));
                g_fn_calc_mtth_chance = reinterpret_cast<FnCalcMtthChance>(decode_rel32(pfn + 0x1B4, 1u, 5u));
                g_fn_op_new_arr       = reinterpret_cast<FnOpNewArr>(decode_rel32(pfn + 0x3DA, 1u, 5u));
                g_fn_carray_realloc   = reinterpret_cast<FnCArrayRealloc>(decode_rel32(pfn + 0x3E8, 1u, 5u));
                g_pmtth_hook_installed = InstallNear5Typed(eu4::kHookDailyProvTbb1, &DetourDailyProvTbb1, &g_orig_daily_prov_tbb1);
            }
        }
        if (cfg.fast_ctry_mtth && g_pmtth_pulse_ptr && g_fn_get_event_mgr && g_fn_calc_mtth_chance &&
            g_fn_op_new_arr && g_fn_carray_realloc && g_fn_get_date_year && g_fn_get_date_doy) {
            g_cmtth_hook_installed = try_install_opt_near5(eu4::kHookCountryCheckRandomEvents,
                                                           &DetourCountryCheckRandomEvents,
                                                           &g_orig_ctry_check_rand_ev);
        }
    }

    if (need_flag_hooks) {
        ok &= InstallVTableTyped(eu4::kVHookFlagsReadMember, &DetourFlagsReadMember, &g_orig_flags_read_member);
    }
    if (cfg.fast_variables) {
        ok &= InstallVTableTyped(eu4::kVHookLocResolve, &DetourLocResolve, &g_orig_loc_resolve);
        ok &= InstallVTableTyped(eu4::kVHookSetVarEff, &DetourVarEffect<VarOp::Set>, &g_orig_set_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookChangeVarEff, &DetourVarEffect<VarOp::Add>, &g_orig_change_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookSubVarEff, &DetourVarEffect<VarOp::Sub>, &g_orig_sub_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookMulVarEff, &DetourVarEffect<VarOp::Mul>, &g_orig_mul_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookDivVarEff, &DetourVarEffect<VarOp::Div>, &g_orig_div_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookRoundVarEff, &DetourRoundVarEff, &g_orig_round_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookSqrtVarEff, &DetourSqrtVarEff, &g_orig_sqrt_var_eff);
        ok &= InstallVTableTyped(eu4::kVHookModVarEff, &DetourModVarEff, &g_orig_mod_var_eff);
        if (!cfg.verify_mode) {
            ok &= InstallVTableTyped(eu4::kVHookExportVarEff, &DetourExportVarEff, &g_orig_export_var_eff);
        }
        ok &= InstallVTableTyped(eu4::kVHookCheckVarTrig, &DetourVarTrigger<false>, &g_orig_check_trig);
        ok &= InstallVTableTyped(eu4::kVHookIsEqVarTrig, &DetourVarTrigger<true>, &g_orig_iseq_trig);
        ok &= InstallVTableTyped(eu4::kVHookWriteMembers, &DetourWriteMembers, &g_orig_write_members);
        ok &= InstallVTableTyped(eu4::kVHookReadMember, &DetourReadMember, &g_orig_read_member);
        ok &= InstallVTableTyped(eu4::kVHookProvWriteMem, &DetourProvWriteMembers, &g_orig_prov_write_members);
    }
    if (cfg.fast_variables || cfg.fast_trade_route_clear) {
        ok &= InstallVTableTyped(eu4::kVHookCountryWriteMem, &DetourCountryWriteMembers, &g_orig_country_write_members);
    }

    if (cfg.fast_localvar) {
        ok &= InstallVTableTyped(eu4::kVHookVarArithTrig, &DetourVarArithTrig, &g_orig_var_arith_trig);
    }
    if (cfg.simd_flags) {
        ok &= InstallVTableTyped(eu4::kVHookHasProvFlag, &DetourHasProvFlag, &g_orig_has_prov_flag);
        ok &= InstallVTableTyped(eu4::kVHookHasCountryFlag, &DetourHasCountryFlag, &g_orig_has_ctry_flag);
    }
    if (cfg.bytecode_effects) {
        uintptr_t ce_slots[8];
        for (int i = 0; i < 8; ++i) ce_slots[i] = eu4_base + eu4::kCompoundEffSlots[i];
        bool ce_ok = perf_hook::InstallVTableHookMulti("CCompoundEffect", ce_slots, 8,
                                                       eu4_base + eu4::kCompoundEffFnRva,
                                                       reinterpret_cast<void*>(&DetourCompoundEffect),
                                                       reinterpret_cast<void**>(&g_orig_compound_eff));
        char buf[160];
        sprintf_s(buf, "  [VTable 0B .text] CCompoundEffect  (8 vtable slots) : %s", ce_ok ? "OK" : "MISMATCH");
        LogLine(g_cfg.log_path, buf);
        ok &= ce_ok;
        ok &= InstallVTableTyped(eu4::kVHookIfEff, &DetourIfEffect, &g_orig_if_eff);
        if (!cfg.verify_mode) {
            ok &= InstallVTableTyped(eu4::kVHookScopeSwitchEff, &DetourScopeSwitchEffect, &g_orig_scope_switch_eff);
            ok &= InstallVTableTyped(eu4::kVHookTriggerSwitchEff, &DetourTriggerSwitchEffect, &g_orig_trig_switch);
        }
    }
    if (cfg.bytecode_triggers) {
        ok &= InstallVTableTyped(eu4::kVHookOrTrig, &DetourLogicTrigger<1>, &g_orig_or_trig);
        ok &= InstallVTableTyped(eu4::kVHookNotTrig, &DetourLogicTrigger<2>, &g_orig_not_trig);
        if (cfg.fast_native_triggers && !cfg.verify_mode) {
            ok &= InstallVTableTyped(eu4::kVHookAndBoolWrap, &DetourLogicTrigger<3>, &g_orig_and_bool_wrap);
            ok &= InstallVTableTyped(eu4::kVHookScopeSwitchTrig, &DetourScopeSwitchTrig, &g_orig_scope_switch_trig);
        }
    }
    if (cfg.fast_while_loop && !cfg.verify_mode) {
        ok &= InstallVTableTyped(eu4::kVHookWhileEff, &DetourWhileEffect, &g_orig_while_eff);
    }
    if (cfg.prov_mod_opt && !cfg.verify_mode) {
        ok &= InstallVTableTyped(eu4::kVHookAddProvModEff, &DetourAddProvModEff, &g_orig_add_prov_mod);
        ok &= InstallVTableTyped(eu4::kVHookRemProvModEff, &DetourRemProvModEff, &g_orig_rem_prov_mod);
        ok &= InstallVTableTyped(eu4::kVHookChangeBaseDevEff, &DetourChangeBaseDevEff, &g_orig_change_base_dev);
        if (cfg.fast_event_triggers && cfg.bytecode_triggers) {
            ok &= InstallVTableTyped(eu4::kVHookEveryCountryEff, &DetourEveryCountryEff, &g_orig_every_country);
        }
    }
    if (cfg.country_mod_opt && !cfg.verify_mode) {
        ok &= InstallVTableTyped(eu4::kVHookAddCtryModEff, &DetourAddCtryModEff, &g_orig_add_ctry_mod);
        ok &= InstallVTableTyped(eu4::kVHookRemCtryModEff, &DetourRemCtryModEff, &g_orig_rem_ctry_mod);
    }
    if (!cfg.verify_mode && eu4::kVHookRemBuildingEff.slot_rva != 0u && eu4::kVHookRemBuildingEff.fn_rva != 0u &&
        perf_hook::CheckVTableSlot(eu4_base + eu4::kVHookRemBuildingEff.slot_rva,
                                   eu4_base + eu4::kVHookRemBuildingEff.fn_rva)) {
        (void)InstallVTableTyped(eu4::kVHookRemBuildingEff, &DetourRemBuildingEff, &g_orig_rem_bldg_eff);
    }
    if (cfg.fast_variables && !cfg.verify_mode) {
        if (eu4::kVHookSetCtryFlagEff.slot_rva != 0u && eu4::kVHookSetCtryFlagEff.fn_rva != 0u &&
            perf_hook::CheckVTableSlot(eu4_base + eu4::kVHookSetCtryFlagEff.slot_rva,
                                       eu4_base + eu4::kVHookSetCtryFlagEff.fn_rva)) {
            (void)InstallVTableTyped(eu4::kVHookSetCtryFlagEff, &DetourSetCtryFlagEff, &g_orig_set_ctry_flag);
        }
        if (eu4::kVHookClrCtryFlagEff.slot_rva != 0u && eu4::kVHookClrCtryFlagEff.fn_rva != 0u &&
            perf_hook::CheckVTableSlot(eu4_base + eu4::kVHookClrCtryFlagEff.slot_rva,
                                       eu4_base + eu4::kVHookClrCtryFlagEff.fn_rva)) {
            (void)InstallVTableTyped(eu4::kVHookClrCtryFlagEff, &DetourClrCtryFlagEff, &g_orig_clr_ctry_flag);
        }
    }
    if (cfg.fast_mod_triggers && !cfg.verify_mode) {
        ok &= InstallVTableTyped(eu4::kVHookHasProvModTrig, &DetourHasProvModTrig, &g_orig_has_prov_mod);
        ok &= InstallVTableTyped(eu4::kVHookHasCtryModTrig, &DetourHasCtryModTrig, &g_orig_has_ctry_mod);
        if (g_ctry_mod_bloom_slots) {
            g_ctry_mod_bloom_hook_installed = try_install_opt_near5(eu4::kHookCtryAddModList1F0,
                                                                    &DetourCtryAddModList1F0,
                                                                    &g_orig_ctry_add_mod_list);
        }
    }

    InitEventsCbScriptHooks(eu4_base, cfg);

    auto hs = perf_hook::GetHookStats();
    char sbuf[256];
    sprintf_s(sbuf, "Layer 0+1 Ready (" EU4_PERF_VERSION_TAG "): %zu Pure VTable hooks (0B .text) + %zu 5B Near hooks (%zu total .text bytes, W^X_pool=%d)!",
              hs.vtable_hooks, hs.inline_near5_hooks, hs.total_text_bytes_patched, hs.pool_is_wx_sealed ? 1 : 0);
    LogLine(g_cfg.log_path, sbuf);
    return ok;
}

double GetQpcToMs() {
    return g_qpc_to_ms;
}

void FlushAccelSummary() {
    static std::atomic<bool> s_flushed{false};
    if (s_flushed.exchange(true, std::memory_order_acq_rel)) return;
    WriteAccelSummary();
}

void ShutdownVarAccel(bool process_terminating) {
    (void)process_terminating;
    FlushAccelSummary();
}

ProvFlagBitset* GetOrBuildProvFlagBitset(uint16_t flag_id, uint8_t* const* all_provs, int32_t prov_cnt) {
    return GetOrBuildProvFlagBitsetImpl(flag_id, all_provs, prov_cnt);
}

void NotifyProvFlagSet(int32_t pid, uint16_t flag_id) {
    if (pid <= 0 || pid >= static_cast<int32_t>(kMaxAllProvBits)) return;
    ProvFlagBitset* bs = g_prov_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (!bs) return;
    const uint32_t gen = g_prov_flag_idx_gen.load(std::memory_order_acquire);
    if (bs->valid_gen.load(std::memory_order_acquire) != gen) return;
    if (g_prov_pid_map_gen.load(std::memory_order_acquire) != gen) return;
    const int16_t idx = g_prov_pid_to_allprov_idx[pid];
    if (idx >= 0 && idx < static_cast<int32_t>(kMaxAllProvBits)) {
        bs->words[static_cast<uint32_t>(idx) >> 6].fetch_or(1ULL << (idx & 63), std::memory_order_release);
    }
}

void NotifyProvFlagClear(int32_t pid, uint16_t flag_id) {
    if (pid <= 0 || pid >= static_cast<int32_t>(kMaxAllProvBits)) return;
    ProvFlagBitset* bs = g_prov_flag_bitsets[flag_id].load(std::memory_order_acquire);
    if (!bs) return;
    const uint32_t gen = g_prov_flag_idx_gen.load(std::memory_order_acquire);
    if (bs->valid_gen.load(std::memory_order_acquire) != gen) return;
    if (g_prov_pid_map_gen.load(std::memory_order_acquire) != gen) return;
    const int16_t idx = g_prov_pid_to_allprov_idx[pid];
    if (idx >= 0 && idx < static_cast<int32_t>(kMaxAllProvBits)) {
        if (!CheckProvFlagSimd(pid, flag_id)) {
            bs->words[static_cast<uint32_t>(idx) >> 6].fetch_and(~(1ULL << (idx & 63)), std::memory_order_release);
        }
    }
}

void InvalidateProvFlagIndex() {
    g_prov_flag_idx_gen.fetch_add(1u, std::memory_order_acq_rel);
}

void GetProvFlagBitsetStats(uint64_t& out_builds, uint64_t& out_self_heals) {
    out_builds     = g_prov_flag_index_builds.load(std::memory_order_relaxed);
    out_self_heals = g_prov_flag_index_self_heals.load(std::memory_order_relaxed);
}

void RecordProvFlagSelfHeals(uint64_t delta) {
    if (delta) g_prov_flag_index_self_heals.fetch_add(delta, std::memory_order_relaxed);
}

}
