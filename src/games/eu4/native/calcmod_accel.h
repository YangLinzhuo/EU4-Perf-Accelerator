#pragma once
#include <cstdint>

namespace eu4_calcmod {

struct CalcModAccelConfig {
    bool enabled         = true;
    bool fast_slot4_ai   = true;
    bool fast_slot7_ai   = true;
    bool fast_slot17     = true;
    bool fast_slot18_ai  = true;
    bool fast_slot28_ai  = true;
    bool fast_slot38     = true;
    bool fast_slot48_ai  = true;
    bool fast_slot80     = true;
    bool fast_slot82_ai  = true;
    bool fast_slot111      = true;
    bool v4_daily_monthly  = true;
    bool verify_mode     = false;
    bool log_bench       = false;
    char log_path[512]   = {};
};

struct CalcModAccelStats {
    uint64_t pass2_calls           = 0;
    uint64_t slot4_fast_calls      = 0;
    uint64_t slot7_fast_calls      = 0;
    uint64_t slot17_fast_calls     = 0;
    uint64_t slot18_fast_calls     = 0;
    uint64_t slot28_fast_calls     = 0;
    uint64_t slot38_fast_calls     = 0;
    uint64_t slot38_atwar_calls    = 0;
    uint64_t slot48_fast_calls     = 0;
    uint64_t slot80_fast_calls     = 0;
    uint64_t slot82_fast_calls     = 0;
    uint64_t slot111_fast_calls    = 0;
    uint64_t slot18_hidden_hits    = 0;
    uint64_t wn_s27_skips          = 0;
    uint64_t verify_mismatches     = 0;
};

bool InitCalcModAccel(uintptr_t eu4_base, const CalcModAccelConfig& cfg);
void ShutdownCalcModAccel(bool process_terminating = false);
void NotifyCalcModDayTick();
CalcModAccelStats GetCalcModAccelStats();

}
