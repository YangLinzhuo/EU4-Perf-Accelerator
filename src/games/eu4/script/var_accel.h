#pragma once
#include <atomic>
#include <cstdint>
#include "eu4_rvas.h"
#include "micro_ir.h"

namespace eu4_accel {
using namespace ckit::ir;

struct AccelConfig {
    bool verify_mode = false;
    bool log_bench = true;

    bool fast_variables = true;
    bool fast_save_load = true;
    bool bytecode_effects = true;
    bool x64_jit = true;
    bool bytecode_triggers = true;
    bool fast_localvar = true;
    bool simd_flags = true;
    bool fast_slab_alloc = true;
    bool estate_batch = true;
    bool prov_mod_opt = true;
    bool country_mod_opt = true;
    bool fast_while_loop = true;
    bool fast_mod_triggers = true;
    bool fast_event_triggers = true;
    bool fast_ctry_mtth = true;
    bool fast_native_triggers = true;
    bool fast_refresh_knowledge = true;
    bool fast_truce_check = true;
    bool fast_rel_noop = true;
    bool fast_ai_prov_val = true;
    bool fast_parser = true;
    bool fast_trade_route_clear = true;
    bool allow_mt_custom_hooks = true;
    bool allow_v4_daily_monthly = true;
    bool verify_rk = false;
    bool deep_xray = false;
    uint32_t auto_exit_days = 0;
    double log_min_day_ms = 2.0;
    char log_path[512] = {};
    char verify_log_path[512] = {};
    char summary_path[512] = {};
    char csv_path[512] = {};
    char xray_path[512] = {};
};

bool InitVarAccel(uintptr_t eu4_base, const AccelConfig& cfg);
void FlushAccelSummary();
double GetQpcToMs();
void ShutdownVarAccel(bool process_terminating = false);

uintptr_t GetEu4Base();
int32_t GetLocalVarDepthFast();
uint16_t InternAstStr(const eu4::MsvcString* ast_str);
FlatTable* GetProvTable(int32_t pid, void*& out_cv);
FlatTable* GetCountryTable(int16_t cid, void*& out_cv);
int32_t ReadFlatVar(FlatTable* tbl, void* cv, uint16_t var_id);
void WriteFlatVar(FlatTable* tbl, void* cv, uint16_t var_id, int32_t val);
void FlushFlatTable(FlatTable* tbl, void* cv);
bool HasProvinceFlagFast(int32_t pid, uint16_t flag_id);
bool HasCountryFlagFast(int16_t cid, uint16_t flag_id);

constexpr uint32_t kMaxAllProvBits  = 16384u;
constexpr uint32_t kProvBitsetWords = kMaxAllProvBits / 64u;
struct ProvFlagBitset {
    std::atomic<uint32_t> valid_gen{0};
    std::atomic<uint32_t> word_cnt{0};
    std::atomic<uint64_t> words[kProvBitsetWords]{};
};
ProvFlagBitset* GetOrBuildProvFlagBitset(uint16_t flag_id, uint8_t* const* all_provs, int32_t prov_cnt);
bool TryQueryProvFlagBitset(int32_t pid, uint16_t flag_id, bool& out_has_flag);
void NotifyProvFlagSet(int32_t pid, uint16_t flag_id);
void NotifyProvFlagClear(int32_t pid, uint16_t flag_id);
void InvalidateProvFlagIndex();
void GetProvFlagBitsetStats(uint64_t& out_builds, uint64_t& out_self_heals);
void RecordProvFlagSelfHeals(uint64_t delta);
void ExecuteCompoundFast(void* compound_eff, void* scope, uint64_t arg3);
CompiledBlock* PrepareCompoundBlock(void* compound_eff);
void ExecutePreparedBlock(CompiledBlock* blk, void* compound_eff, void* scope, uint64_t arg3);
struct OuterRegionInfo {
    bool      has_region            = false;
    bool      has_region_loop       = false;
    bool      has_trade_node_loop   = false;
    bool      static_prov_overflow  = false;
    bool      reads_root_from       = false;
    bool      reads_prev            = false;
    uint8_t   tier                  = 2;
    uint8_t   blocker_cnt           = 0;
    uint8_t   static_prov_read_cnt  = 0;
    uint8_t   et_var_read_cnt       = 0;
    int32_t   static_prov_reads[8]  = {};
    void*     et_var_reads[8]       = {};
    uintptr_t blocker_keys[4]       = {};
};

uint8_t ClassifyLoopBlockPurity(void* eff_void, CompiledBlock* blk, uintptr_t& out_blocker_vtbl, uint32_t& out_pure_ops);
void RecordLoopParallelCensus(uint8_t tier, uint64_t iters, uint64_t ops, int64_t qpc, uintptr_t blocker_vtbl);
void AnalyzeOuterRegionLoop(void* eff_void, OuterRegionInfo& out);
void RecordOuterRegionAudit(const OuterRegionInfo& info, uint64_t outer_iters, bool disjoint, int64_t qpc);
bool TryExecuteParallelPureProvLoop(CompiledBlock* blk, const int32_t* pids, uint32_t cnt,
                                    const uint8_t* template_child_scope, uint64_t arg3);
bool TryExecuteParallelDisjointRegions(void* eff_void, CompiledBlock* prep_blk, const int32_t* outer_pids, uint32_t cnt,
                                       const uint8_t* template_child_scope, uint64_t arg3,
                                       const OuterRegionInfo& oreg, bool& out_was_disjoint);
bool EnterBatchScope();
void LeaveBatchScope(bool active);
void FlushPendingBatchesIfAny();
bool IsVerifyMode();
bool IsInParallelWorker();
bool IsParallelPoolActive();
void NoteParInnerProvStep() noexcept;
bool IsLogBenchEnabled();
void* ResolveFastTrigFn(void* trig);
bool IsBatchSafeTrigger(void* trig);
void AppendAccelLog(const char* line);

}
