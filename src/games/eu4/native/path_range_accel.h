#pragma once
#include <cstdint>

namespace eu4_pathrange {

struct PathRangeConfig {
    bool enabled              = true;
    bool range_witness        = true;
    bool port_table_hoist     = true;
    bool army_search_memo     = true;
    bool rough_travel_isqrt   = true;
    bool ets_teb_fastpath     = true;
    bool verify_mode          = false;
    bool log_bench            = false;
    char log_path[512]        = {};
};

struct PathRangeStats {
    uint64_t range_calls          = 0;
    uint64_t range_witness_hits   = 0;
    uint64_t range_fast_outs      = 0;
    uint64_t range_mismatches     = 0;

    uint64_t port_calls           = 0;
    uint64_t port_fast            = 0;
    uint64_t port_mismatches      = 0;

    uint64_t army_mod_calls       = 0;
    uint64_t army_mod_hits        = 0;
    uint64_t army_mod_mismatches  = 0;

    uint64_t rough_calls          = 0;
    uint64_t rough_mismatches     = 0;

    uint64_t ets_calls            = 0;
    uint64_t ets_fast             = 0;
    uint64_t ets_mismatches       = 0;

    uint64_t ctry_mods_calls      = 0;
    uint64_t ctry_mods_fast       = 0;
    uint64_t ctry_mods_mismatches = 0;

    uint64_t coring_calls         = 0;
    uint64_t coring_hits          = 0;
    uint64_t coring_mismatches    = 0;
};

bool InitPathRangeAccel(uintptr_t eu4_base, const PathRangeConfig& cfg);
void ShutdownPathRangeAccel(bool process_terminating);
PathRangeStats GetPathRangeStats();

}
