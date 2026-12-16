#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace eu4_sigs {

struct SubsystemCaps {
    bool core_engine       = false;
    bool var_accel         = false;
    bool flag_accel        = false;
    bool bytecode_effects  = false;
    bool bytecode_triggers = false;
    bool parser_accel      = false;
    bool slab_alloc        = false;
    bool zip_accel         = false;
    bool mp_transfer       = false;
    bool frame_governor    = false;
    bool speed5_decouple   = false;
    bool sim_cache         = false;
    bool path_range        = false;
    bool calcmod_accel     = false;
    bool render_accel      = false;
    bool rk_accel          = false;
    bool mt_custom         = false;
    bool v4_daily_monthly  = false;
    bool v4_parallel_pool  = false;
    bool gov_mech_guard    = false;
    bool all_resolved      = false;
};

struct SigResolveReport {
    bool     valid_pe           = false;
    bool     from_cache         = false;
    uint32_t pe_timestamp       = 0;
    uint32_t pe_size_of_image   = 0;
    uint32_t total_symbols      = 0;
    uint32_t resolved_symbols   = 0;
    uint32_t unresolved_symbols = 0;
    uint32_t total_offsets      = 0;
    uint32_t resolved_offsets   = 0;
    uint32_t total_hooks        = 0;
    uint32_t safe_near_hooks    = 0;
    uint32_t tier0_count        = 0;
    uint32_t tier1_count        = 0;
    uint32_t tier2_count        = 0;
    uint32_t tier3_count        = 0;
    uint32_t lazy_fallback_used = 0;
    uint32_t auto_wildcard_rescued = 0;
    uint32_t body_contracts_checked = 0;
    uint32_t body_contracts_slept   = 0;
    uint32_t overrides_applied      = 0;
    uint32_t force_disabled_count   = 0;
    double   elapsed_ms         = 0.0;
    double   t0_ms              = 0.0;
    double   t1_ctfi_ms         = 0.0;
    double   t2_aob_ms          = 0.0;
    double   t3_graph_ms        = 0.0;
    SubsystemCaps caps          = {};
    std::vector<const char*> missing_names;
    char     body_contract_slept_names[256] = {};
    char     override_summary[256]          = {};
    char     summary[384]       = {};
};

bool ResolveAllEu4Symbols(uintptr_t module_base,
                          const wchar_t* cache_dir,
                          SigResolveReport& out,
                          bool is_live_relocated = true,
                          uint8_t body_contract_mode = 1u);

bool ResolveAllEu4SymbolsWithOverrides(uintptr_t module_base,
                                       const wchar_t* cache_dir,
                                       SigResolveReport& out,
                                       bool is_live_relocated,
                                       const char* override_json_text,
                                       size_t override_json_len,
                                       uint8_t body_contract_mode = 1u);

bool DumpEu4BodyContractsHeader(uintptr_t module_base,
                                bool is_live_relocated,
                                const char* out_header_path);

// Fault-injection entry point for offline unit tests: forces specified symbol names to be treated
// as unresolved AFTER scanning (never touching disk cache) to verify granular SubsystemCaps degradation.
bool ResolveAllEu4SymbolsWithFaults(uintptr_t module_base,
                                    SigResolveReport& out,
                                    bool is_live_relocated,
                                    const char* const* fail_sym_names,
                                    size_t fail_sym_count);

bool IsSubsystemForceDisabled(const char* name);

const SubsystemCaps& GetActiveCaps();

}
