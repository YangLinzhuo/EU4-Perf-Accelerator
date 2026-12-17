#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include "deep_xray.h"
#include "slab_alloc.h"
#include "eu4_rvas.h"
#include "hook_util.h"
#include "async_log.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>
#include <algorithm>

namespace eu4_xray {

bool g_xray_active = false;

namespace {

bool g_enabled = false;
uintptr_t g_eu4_base = 0;
double g_qpc_to_ms = 0.0;
char g_report_path[512] = {};
char g_log_path[512] = {};

std::atomic<uint32_t> g_sim_tid{0};
std::atomic<uint8_t>  g_cur_phase{PHASE_STARTUP};

int64_t  g_calib_qpc = 0;
uint64_t g_calib_tsc = 0;
int64_t  g_startup_qpc0 = 0;
uint64_t g_startup_tsc0 = 0;
bool     g_startup_done = false;
double   g_startup_wall_ms = 0.0;

double TscToMs(uint64_t tsc) {
    if (g_calib_tsc > 1000000ULL && g_calib_qpc > 0) {
        double ms_per_tsc = (static_cast<double>(g_calib_qpc) * g_qpc_to_ms) / static_cast<double>(g_calib_tsc);
        return static_cast<double>(tsc) * ms_per_tsc;
    }
    LARGE_INTEGER q1{};
    QueryPerformanceCounter(&q1);
    uint64_t t1 = __rdtsc();
    int64_t dq = q1.QuadPart - g_startup_qpc0;
    uint64_t dt = t1 - g_startup_tsc0;
    if (dq > 0 && dt > 1000000ULL) {
        return static_cast<double>(tsc) * ((static_cast<double>(dq) * g_qpc_to_ms) / static_cast<double>(dt));
    }
    return static_cast<double>(tsc) / 3000000.0;
}

const char* kPhaseNames[PHASE_COUNT] = {
    "Startup", "Jan2", "Feb1", "Month1", "Month2", "Normal"
};

const char* kCmkNames[CMK_COUNT] = {
    "Other", "estates:1278", "addMod:20214", "remMod:20135"
};

struct PhaseTotals {
    uint64_t days = 0;
    int64_t  daily_qpc = 0;
    uint64_t jit_block_calls = 0;
    uint64_t jit_block_incl_tsc = 0;
    uint64_t jit_block_self_tsc = 0;
    uint64_t vm_block_calls = 0;
    uint64_t vm_block_self_tsc = 0;
    uint64_t native_child_calls = 0;
    uint64_t native_child_tsc = 0;
    uint64_t native_child_ensure_tsc = 0;
    uint64_t native_trig_calls = 0;
    uint64_t native_trig_tsc = 0;
    uint64_t fallback_child_calls = 0;
    uint64_t fallback_child_tsc = 0;
    uint64_t logic_trig_jit_calls = 0;
    uint64_t logic_trig_jit_tsc = 0;
    uint64_t logic_trig_vm_calls = 0;
    uint64_t logic_trig_vm_tsc = 0;
};
PhaseTotals g_phase[PHASE_COUNT]{};

constexpr int kMaxBlockDepth = 64;
thread_local int      t_block_depth = 0;
thread_local uint64_t t_child_tsc_stack[kMaxBlockDepth]{};

constexpr uint32_t kVtblTableSz = 512;
constexpr uint32_t kVtblMask = kVtblTableSz - 1;
struct VtblEntry {
    std::atomic<uintptr_t> key{0};
    uintptr_t vtbl_rva = 0;
    uint64_t  calls = 0;
    uint64_t  total_tsc = 0;
    uint64_t  phase_tsc[PHASE_COUNT]{};
    uint64_t  phase_calls[PHASE_COUNT]{};
};
VtblEntry g_native_child_tbl[kVtblTableSz]{};
VtblEntry g_native_trig_tbl[kVtblTableSz]{};
VtblEntry g_fallback_child_tbl[kVtblTableSz]{};

void RecordVtblStat(VtblEntry* tbl, uintptr_t vtbl_rva, uint64_t dt_tsc, SimPhase ph) {
    uintptr_t k = vtbl_rva + 2;
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 9)) & kVtblMask;
    for (uint32_t p = 0; p < 32; ++p) {
        VtblEntry& e = tbl[(idx + p) & kVtblMask];
        uintptr_t cur = e.key.load(std::memory_order_acquire);
        if (cur == k) {
            ++e.calls;
            e.total_tsc += dt_tsc;
            e.phase_tsc[ph] += dt_tsc;
            ++e.phase_calls[ph];
            return;
        }
        if (cur == 0) {
            uintptr_t exp = 0;
            if (e.key.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
                e.vtbl_rva = vtbl_rva;
                e.calls = 1;
                e.total_tsc = dt_tsc;
                e.phase_tsc[ph] = dt_tsc;
                e.phase_calls[ph] = 1;
                e.key.store(k, std::memory_order_release);
                return;
            }
            if (exp == k) {
                ++e.calls;
                e.total_tsc += dt_tsc;
                e.phase_tsc[ph] += dt_tsc;
                ++e.phase_calls[ph];
                return;
            }
        }
    }
}

constexpr uint32_t kFlushTblSz = 128;
struct EstateFlushEntry {
    std::atomic<uintptr_t> key{0};
    const char* reason = "";
    uintptr_t vtbl_rva = 0;
    uint64_t flushes = 0;
    uint64_t recalcs = 0;
    uint64_t startup_recalcs = 0;
    uint64_t total_tsc = 0;
};
EstateFlushEntry g_estate_flush_tbl[kFlushTblSz]{};

constexpr uint32_t kRetTblSz = 64;
struct EstateRetEntry {
    std::atomic<uintptr_t> key{0};
    uintptr_t ret_rva = 0;
    uint64_t calls = 0;
    uint64_t coalesced = 0;
    uint64_t startup_calls = 0;
};
EstateRetEntry g_estate_ret_tbl[kRetTblSz]{};

struct CalcModDiag {
    std::atomic<uint64_t> total_calls{0};
    std::atomic<uint64_t> early_exit_calls{0};
    std::atomic<uint64_t> full_exec_calls{0};
    std::atomic<uint64_t> sum_owned_provs{0};
};
CalcModDiag g_cm_diag[CMK_COUNT]{};
thread_local CalcModKind t_cm_kind = CMK_OTHER;

uint64_t g_feb1_flag_src[FSRC_COUNT]{};
uint64_t g_feb1_prov_flag_cnt[8192]{};

enum EngineProbeId : uint32_t {
    EP_Daily_759640_WarPeace = 0,
    EP_Daily_760250_GameState,
    EP_Daily_77F340_TBB1,
    EP_Daily_77F7F0_TBB2,
    EP_Daily_75B4B0_Loop,
    EP_Daily_1D0E20_UnitMove,
    EP_Daily_ACFAE0_Sub,
    EP_Daily_93CA70_CachedMod,
    EP_Monthly_771000_Start,
    EP_Monthly_780880_TBB1,
    EP_Monthly_9F35C0_ProvMo,
    EP_Monthly_77E9E0_TBB2,
    EP_Monthly_77EE90_TBB3,
    EP_Monthly_780D30_TBB4,
    EP_Monthly_7CDF50_GP,
    EP_Monthly_2F36C0_CtrySer,
    EP_Monthly_707AA0_HRE,
    EP_Monthly_D359A0_TradeG,
    EP_CalcMod_93AE10_Clear,
    EP_CalcMod_939EF0_Collect,
    EP_CalcMod_93D130_Pass2,
    EP_CalcMod_93DA40_TrigMod,
    EP_Estate_2F2B00_Post,
    EP_Daily_75AB30_Prep,
    EP_Daily_75AE70_Stage0,
    EP_Daily_75B0D0_Stage2,
    EP_Daily_2EE280_CtryDay,
    EP_Daily_75B2D0_Stage3,
    EP_Daily_9F52E0_ProvDay,
    EP_Daily_2485B0_Combat,
    EP_Daily_D91A10_War,
    EP_Daily_77FE10_ProvTBB1,
    EP_Daily_7802C0_ProvTBB2,
    EP_SUB_START,
    EP_Sub_0B0FA0_AIDaily = EP_SUB_START,
    EP_Strat_184360_Obj,
    EP_Obj_1855C0_Access,
    EP_Obj_186AC0_ColSub,
    EP_Obj_18AA50_Subj,
    EP_Obj_189E70_Threat,
    EP_Obj_18B370_Enemy,
    EP_Obj_18C8F0_Friend,
    EP_Obj_18DD00_Prot,
    EP_Obj_1829B0_Dec,
    EP_Obj_183420_Sub,
    EP_King_0E4890_V58,
    EP_King_13D4C0_FM,
    EP_King_14ACC0_Tick,
    EP_King_0D16F0_Adm,
    EP_King_1B4180_Col,
    EP_King_11DC00_Gen,
    EP_King_152F20_Expl,
    EP_King_14B6B0_Unit,
    EP_King_162260_Sub,
    EP_King_146EE0_Sub,
    EP_King_150740_Sub,
    EP_King_104680_Sub,
    EP_King_15C2F0_Sub,
    EP_P2_92ECE0_18,
    EP_P2_932EA0_38,
    EP_COUNT
};

const eu4::HookSpec kEngineSpecs[EP_COUNT] = {
    {"Daily_759640_WarPeace",  0x759640, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Daily_760250_GameState", 0x760250, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Daily_77F340_TBB1",      0x77F340, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Daily_77F7F0_TBB2",      0x77F7F0, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Daily_75B4B0_Loop",      0x75B4B0, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Daily_1D0E20_UnitMove",  0x1D0E20, 21, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0x78,0xFF,0xFF,0xFF}},
    {"Daily_ACFAE0_Sub",       0xACFAE0, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Daily_93CA70_CachedMod", 0x93CA70, 14, 5, {0x48,0x89,0x54,0x24,0x10,0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57}},
    {"Monthly_771000_Start",   0x771000, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Monthly_780880_TBB1",    0x780880, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Monthly_9F35C0_ProvMo",  0x9F35C0, 21, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0x58,0xFF,0xFF,0xFF}},
    {"Monthly_77E9E0_TBB2",    0x77E9E0, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Monthly_77EE90_TBB3",    0x77EE90, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Monthly_780D30_TBB4",    0x780D30, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Monthly_7CDF50_GP",      0x7CDF50, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Monthly_2F36C0_CtrySer", 0x2F36C0, 15, 7, {0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x44,0x88,0x40,0x18,0x48,0x89,0x48,0x08}},
    {"Monthly_707AA0_HRE",     0x707AA0, 15, 5, {0x48,0x89,0x5C,0x24,0x08,0x44,0x88,0x4C,0x24,0x20,0x55,0x56,0x57,0x41,0x54}},
    {"Monthly_D359A0_TradeG",  0xD359A0, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"CalcMod_93AE10_Clear",   0x93AE10, 16, 6, {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x81,0xC1,0x78,0x6C,0x00,0x00}},
    {"CalcMod_939EF0_Collect", 0x939EF0, 15, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x4C,0x24,0x08,0x55,0x56,0x57,0x41,0x54}},
    {"CalcMod_93D130_Pass2",   0x93D130, 14, 5, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x56,0x57,0x41,0x54}},
    {"CalcMod_93DA40_TrigMod", 0x93DA40, 21, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0x18,0xFF,0xFF,0xFF}},
    {"Estate_2F2B00_Post",     0x2F2B00, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x56}},
    {"Daily_75AB30_Prep",      0x75AB30, 14, 5, {0x48,0x89,0x5C,0x24,0x18,0x88,0x54,0x24,0x10,0x55,0x56,0x57,0x41,0x54}},
    {"Daily_75AE70_Stage0",    0x75AE70, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x56}},
    {"Daily_75B0D0_Stage2",    0x75B0D0, 14, 5, {0x40,0x53,0x55,0x56,0x57,0x48,0x83,0xEC,0x68,0x0F,0x29,0x74,0x24,0x50}},
    {"Daily_2EE280_CtryDay",   0x2EE280, 21, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0xAC,0x24,0xE8,0xF9,0xFF,0xFF}},
    {"Daily_75B2D0_Stage3",    0x75B2D0, 15, 7, {0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x68,0x18,0x48,0x89,0x70,0x20}},
    {"Daily_9F52E0_ProvDay",   0x9F52E0, 18, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0x88}},
    {"Daily_2485B0_Combat",    0x2485B0, 15, 5, {0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x4C,0x24,0x08,0x55,0x56,0x57,0x41,0x54}},
    {"Daily_D91A10_War",       0xD91A10, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x56}},
    {"Daily_77FE10_ProvTBB1",  0x77FE10, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Daily_7802C0_ProvTBB2",  0x7802C0, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54}},
    {"Sub_0B0FA0_AIDaily",     0x00B0FA0, 18, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xF8}},
    {"Strat_184360_Obj",       0x0184360, 14, 5, {0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Obj_1855C0_Access",      0x01855C0, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Obj_186AC0_ColSub",      0x0186AC0, 15, 7, {0x48,0x8B,0xC4,0x48,0x89,0x48,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55}},
    {"Obj_18AA50_Subj",        0x018AA50, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Obj_189E70_Threat",      0x0189E70, 15, 7, {0x4C,0x8B,0xDC,0x49,0x89,0x4B,0x08,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55}},
    {"Obj_18B370_Enemy",       0x018B370, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Obj_18C8F0_Friend",      0x018C8F0, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x53,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"Obj_18DD00_Prot",        0x018DD00, 16, 5, {0x40,0x53,0x56,0x41,0x54,0x41,0x55,0x41,0x56,0x48,0x81,0xEC,0x80,0x00,0x00,0x00}},
    {"Obj_1829B0_Dec",         0x01829B0, 20, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xEC,0x38,0x02,0x00,0x00}},
    {"Obj_183420_Sub",         0x0183420, 15, 7, {0x48,0x8B,0xC4,0x48,0x89,0x48,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55}},
    {"King_0E4890_V58",        0x00E4890, 16, 5, {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xFA}},
    {"King_13D4C0_FM",         0x013D4C0, 15, 7, {0x48,0x8B,0xC4,0x48,0x89,0x50,0x10,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55}},
    {"King_14ACC0_Tick",       0x014ACC0, 15, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7C,0x24,0x20}},
    {"King_0D16F0_Adm",        0x00D16F0, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"King_1B4180_Col",        0x01B4180, 16, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x41,0x56,0x48,0x83,0xEC,0x20}},
    {"King_11DC00_Gen",        0x011DC00, 15, 5, {0x48,0x89,0x5C,0x24,0x10,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8B,0xEC}},
    {"King_152F20_Expl",       0x0152F20, 14, 5, {0x48,0x89,0x54,0x24,0x10,0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57}},
    {"King_14B6B0_Unit",       0x014B6B0, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"King_162260_Sub",        0x0162260, 14, 5, {0x48,0x89,0x5C,0x24,0x10,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"King_146EE0_Sub",        0x0146EE0, 15, 7, {0x48,0x8B,0xC4,0x4C,0x89,0x40,0x18,0x48,0x89,0x50,0x10,0x48,0x89,0x48,0x08}},
    {"King_150740_Sub",        0x0150740, 15, 5, {0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20}},
    {"King_104680_Sub",        0x0104680, 14, 5, {0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x41,0x28}},
    {"King_15C2F0_Sub",        0x015C2F0, 18, 13, {0x48,0x83,0xEC,0x28,0x65,0x48,0x8B,0x04,0x25,0x58,0x00,0x00,0x00,0xBA,0x08,0x00,0x00,0x00}},
    {"P2_92ECE0_#18",          0x092ECE0, 15, 5, {0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56}},
    {"P2_932EA0_#38",          0x0932EA0, 16, 5, {0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8B,0xEC}},
};

using Fn8 = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
Fn8 g_orig_ep[EP_COUNT]{};

struct alignas(128) ProbeStats {
    std::atomic<uint64_t> calls[PHASE_COUNT]{};
    std::atomic<uint64_t> tsc[PHASE_COUNT]{};

    std::atomic<uint64_t> cm_calls[CMK_COUNT]{};
    std::atomic<uint64_t> cm_tsc[CMK_COUNT]{};
};
ProbeStats g_ep_stats[EP_COUNT]{};

std::atomic<uint64_t> g_cser_alive_calls{0};
std::atomic<uint64_t> g_cser_alive_tsc{0};
std::atomic<uint64_t> g_cser_dead_calls{0};
std::atomic<uint64_t> g_cser_dead_tsc{0};

template <uint32_t Id>
uint64_t __fastcall DetourEngineProbe(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                                      uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8) {
    int32_t cser_owned = -1;
    if constexpr (Id == EP_Monthly_2F36C0_CtrySer) {
        if (a1) cser_owned = *reinterpret_cast<const int32_t*>(a1 + 0x1344);
    }
    uint64_t t0 = __rdtsc();
    uint64_t r = g_orig_ep[Id](a1, a2, a3, a4, a5, a6, a7, a8);
    uint64_t dt = __rdtsc() - t0;
    uint8_t ph = g_cur_phase.load(std::memory_order_relaxed);
    g_ep_stats[Id].calls[ph].fetch_add(1, std::memory_order_relaxed);
    g_ep_stats[Id].tsc[ph].fetch_add(dt, std::memory_order_relaxed);
    if constexpr (Id == EP_Monthly_2F36C0_CtrySer) {
        if (cser_owned > 0) {
            g_cser_alive_calls.fetch_add(1, std::memory_order_relaxed);
            g_cser_alive_tsc.fetch_add(dt, std::memory_order_relaxed);
        } else {
            g_cser_dead_calls.fetch_add(1, std::memory_order_relaxed);
            g_cser_dead_tsc.fetch_add(dt, std::memory_order_relaxed);
        }
    }
    if constexpr (Id >= EP_CalcMod_93AE10_Clear && Id <= EP_Estate_2F2B00_Post) {
        uint8_t k = static_cast<uint8_t>(t_cm_kind);
        g_ep_stats[Id].cm_calls[k].fetch_add(1, std::memory_order_relaxed);
        g_ep_stats[Id].cm_tsc[k].fetch_add(dt, std::memory_order_relaxed);
    }
    return r;
}

void* const kEpDetours[EP_COUNT] = {
    reinterpret_cast<void*>(&DetourEngineProbe<0>),
    reinterpret_cast<void*>(&DetourEngineProbe<1>),
    reinterpret_cast<void*>(&DetourEngineProbe<2>),
    reinterpret_cast<void*>(&DetourEngineProbe<3>),
    reinterpret_cast<void*>(&DetourEngineProbe<4>),
    reinterpret_cast<void*>(&DetourEngineProbe<5>),
    reinterpret_cast<void*>(&DetourEngineProbe<6>),
    reinterpret_cast<void*>(&DetourEngineProbe<7>),
    reinterpret_cast<void*>(&DetourEngineProbe<8>),
    reinterpret_cast<void*>(&DetourEngineProbe<9>),
    reinterpret_cast<void*>(&DetourEngineProbe<10>),
    reinterpret_cast<void*>(&DetourEngineProbe<11>),
    reinterpret_cast<void*>(&DetourEngineProbe<12>),
    reinterpret_cast<void*>(&DetourEngineProbe<13>),
    reinterpret_cast<void*>(&DetourEngineProbe<14>),
    reinterpret_cast<void*>(&DetourEngineProbe<15>),
    reinterpret_cast<void*>(&DetourEngineProbe<16>),
    reinterpret_cast<void*>(&DetourEngineProbe<17>),
    reinterpret_cast<void*>(&DetourEngineProbe<18>),
    reinterpret_cast<void*>(&DetourEngineProbe<19>),
    reinterpret_cast<void*>(&DetourEngineProbe<20>),
    reinterpret_cast<void*>(&DetourEngineProbe<21>),
    reinterpret_cast<void*>(&DetourEngineProbe<22>),
    reinterpret_cast<void*>(&DetourEngineProbe<23>),
    reinterpret_cast<void*>(&DetourEngineProbe<24>),
    reinterpret_cast<void*>(&DetourEngineProbe<25>),
    reinterpret_cast<void*>(&DetourEngineProbe<26>),
    reinterpret_cast<void*>(&DetourEngineProbe<27>),
    reinterpret_cast<void*>(&DetourEngineProbe<28>),
    reinterpret_cast<void*>(&DetourEngineProbe<29>),
    reinterpret_cast<void*>(&DetourEngineProbe<30>),
    reinterpret_cast<void*>(&DetourEngineProbe<31>),
    reinterpret_cast<void*>(&DetourEngineProbe<32>),
    reinterpret_cast<void*>(&DetourEngineProbe<33>),
    reinterpret_cast<void*>(&DetourEngineProbe<34>),
    reinterpret_cast<void*>(&DetourEngineProbe<35>),
    reinterpret_cast<void*>(&DetourEngineProbe<36>),
    reinterpret_cast<void*>(&DetourEngineProbe<37>),
    reinterpret_cast<void*>(&DetourEngineProbe<38>),
    reinterpret_cast<void*>(&DetourEngineProbe<39>),
    reinterpret_cast<void*>(&DetourEngineProbe<40>),
    reinterpret_cast<void*>(&DetourEngineProbe<41>),
    reinterpret_cast<void*>(&DetourEngineProbe<42>),
    reinterpret_cast<void*>(&DetourEngineProbe<43>),
    reinterpret_cast<void*>(&DetourEngineProbe<44>),
    reinterpret_cast<void*>(&DetourEngineProbe<45>),
    reinterpret_cast<void*>(&DetourEngineProbe<46>),
    reinterpret_cast<void*>(&DetourEngineProbe<47>),
    reinterpret_cast<void*>(&DetourEngineProbe<48>),
    reinterpret_cast<void*>(&DetourEngineProbe<49>),
    reinterpret_cast<void*>(&DetourEngineProbe<50>),
    reinterpret_cast<void*>(&DetourEngineProbe<51>),
    reinterpret_cast<void*>(&DetourEngineProbe<52>),
    reinterpret_cast<void*>(&DetourEngineProbe<53>),
    reinterpret_cast<void*>(&DetourEngineProbe<54>),
    reinterpret_cast<void*>(&DetourEngineProbe<55>),
    reinterpret_cast<void*>(&DetourEngineProbe<56>),
    reinterpret_cast<void*>(&DetourEngineProbe<57>),
    reinterpret_cast<void*>(&DetourEngineProbe<58>),
};

using FnHeapAlloc = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
using FnHeapFree  = BOOL(WINAPI*)(HANDLE, DWORD, LPVOID);
FnHeapAlloc g_orig_heap_alloc = nullptr;
FnHeapFree  g_orig_heap_free  = nullptr;
bool g_iat_alloc_hooked = false;
bool g_iat_free_hooked  = false;

struct HeapPhaseStats {
    uint64_t alloc_calls = 0;
    uint64_t alloc_sampled_tsc = 0;
    uint64_t free_calls = 0;
    uint64_t free_sampled_tsc = 0;
    uint64_t size_buckets[6]{};
};
HeapPhaseStats g_heap_sim[PHASE_COUNT]{};
std::atomic<uint64_t> g_heap_other_thread_allocs{0};

LPVOID WINAPI DetourHeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes) {
    uint32_t sim_tid = g_sim_tid.load(std::memory_order_relaxed);
    uint32_t cur_tid = __readgsdword(0x48);
    if (sim_tid != 0 && cur_tid == sim_tid) {
        uint8_t ph = g_cur_phase.load(std::memory_order_relaxed);
        HeapPhaseStats& s = g_heap_sim[ph];
        uint64_t c = ++s.alloc_calls;
        int b = (dwBytes <= 32) ? 0 : (dwBytes <= 64) ? 1 : (dwBytes <= 128) ? 2 :
                (dwBytes <= 256) ? 3 : (dwBytes <= 1024) ? 4 : 5;
        ++s.size_buckets[b];
        if ((c & 15ULL) == 0) {
            uint64_t t0 = __rdtsc();
            LPVOID p = g_orig_heap_alloc(hHeap, dwFlags, dwBytes);
            s.alloc_sampled_tsc += (__rdtsc() - t0) << 4;
            return p;
        }
        return g_orig_heap_alloc(hHeap, dwFlags, dwBytes);
    }
    g_heap_other_thread_allocs.fetch_add(1, std::memory_order_relaxed);
    return g_orig_heap_alloc(hHeap, dwFlags, dwBytes);
}

BOOL WINAPI DetourHeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem) {
    uint32_t sim_tid = g_sim_tid.load(std::memory_order_relaxed);
    uint32_t cur_tid = __readgsdword(0x48);
    if (sim_tid != 0 && cur_tid == sim_tid) {
        uint8_t ph = g_cur_phase.load(std::memory_order_relaxed);
        HeapPhaseStats& s = g_heap_sim[ph];
        uint64_t c = ++s.free_calls;
        if ((c & 15ULL) == 0) {
            uint64_t t0 = __rdtsc();
            BOOL ok = g_orig_heap_free(hHeap, dwFlags, lpMem);
            s.free_sampled_tsc += (__rdtsc() - t0) << 4;
            return ok;
        }
    }
    return g_orig_heap_free(hHeap, dwFlags, lpMem);
}

bool SwapIatSlot(uintptr_t slot_addr, void* new_fn, void** out_orig) {
    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(slot_addr), sizeof(void*), PAGE_READWRITE, &old_prot))
        return false;
    auto* slot = reinterpret_cast<PVOID volatile*>(slot_addr);
    void* prev = nullptr;
    for (;;) {
        void* cur = *slot;
        if (!cur) break;
        if (out_orig) {
            *out_orig = cur;
            MemoryBarrier();
        }
        void* obs = InterlockedCompareExchangePointer(slot, new_fn, cur);
        if (obs == cur) {
            prev = cur;
            break;
        }
    }
    DWORD tmp = 0;
    VirtualProtect(reinterpret_cast<void*>(slot_addr), sizeof(void*), old_prot, &tmp);
    return prev != nullptr;
}

void AppendLog(const char* line) {
    eng::log::AppendLinePath(g_log_path, line);
}

void DumpTopVtbls(FILE* f, const char* title, const VtblEntry* tbl, size_t max_rows) {
    struct Row { uintptr_t rva; uint64_t calls; uint64_t tsc; uint64_t ph_tsc[PHASE_COUNT]; uint64_t ph_calls[PHASE_COUNT]; };
    std::vector<Row> rows;
    rows.reserve(64);
    for (uint32_t i = 0; i < kVtblTableSz; ++i) {
        if (tbl[i].key.load(std::memory_order_acquire) > 1 && tbl[i].calls > 0) {
            Row r{};
            r.rva = tbl[i].vtbl_rva;
            r.calls = tbl[i].calls;
            r.tsc = tbl[i].total_tsc;
            memcpy(r.ph_tsc, tbl[i].phase_tsc, sizeof(r.ph_tsc));
            memcpy(r.ph_calls, tbl[i].phase_calls, sizeof(r.ph_calls));
            rows.push_back(r);
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.tsc > b.tsc; });
    fprintf(f, "\n%s (distinct=%zu):\n", title, rows.size());
    fprintf(f, "  %-10s %10s %9s | %8s %8s %8s %8s %8s %8s\n",
            "VtblRVA", "Calls", "TotalMs", "Startup", "Jan2", "Feb1", "Month1", "Month2", "Normal");
    size_t lim = (rows.size() < max_rows) ? rows.size() : max_rows;
    for (size_t i = 0; i < lim; ++i) {
        const auto& r = rows[i];
        fprintf(f, "  0x%07llX %10llu %9.2f | %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f\n",
                static_cast<unsigned long long>(r.rva),
                static_cast<unsigned long long>(r.calls),
                TscToMs(r.tsc),
                TscToMs(r.ph_tsc[0]), TscToMs(r.ph_tsc[1]), TscToMs(r.ph_tsc[2]),
                TscToMs(r.ph_tsc[3]), TscToMs(r.ph_tsc[4]), TscToMs(r.ph_tsc[5]));
    }
}

}

bool InitDeepXRay(uintptr_t eu4_base, const char* report_path, const char* log_path, double qpc_to_ms) {
    g_eu4_base = eu4_base;
    g_qpc_to_ms = qpc_to_ms;
    if (report_path) strncpy_s(g_report_path, report_path, _TRUNCATE);
    if (log_path) strncpy_s(g_log_path, log_path, _TRUNCATE);

    LARGE_INTEGER q0{};
    QueryPerformanceCounter(&q0);
    g_startup_qpc0 = q0.QuadPart;
    g_startup_tsc0 = __rdtsc();

    if (eu4::g_active_storefront != eu4::Storefront::Steam_13750) {
        AppendLog("[DeepXRay] Dev-only probe table currently targets Steam 1.37.5.0 — skipping on non-Steam build");
        return false;
    }

    for (uint32_t i = 0; i < EP_SUB_START; ++i) {
        if (i == EP_Monthly_2F36C0_CtrySer) continue;
        const auto& sp = kEngineSpecs[i];
        if (!perf_hook::CheckPrologue(eu4_base + sp.rva, sp.prologue, sp.len)) {
            char buf[160];
            sprintf_s(buf, "[DeepXRay] Prologue mismatch on %s @ +0x%07llX — skipping DeepXRay",
                      sp.name, static_cast<unsigned long long>(sp.rva));
            AppendLog(buf);
            return false;
        }
    }

    uint32_t installed = 0;
    for (uint32_t i = 0; i < EP_COUNT; ++i) {
        if (i == EP_Monthly_2F36C0_CtrySer || i == EP_King_13D4C0_FM) {
            continue;
        }
        const auto& sp = kEngineSpecs[i];
        if (i >= EP_SUB_START && !perf_hook::CheckPrologue(eu4_base + sp.rva, sp.prologue, sp.len)) {
            char buf[160];
            sprintf_s(buf, "[DeepXRay] Optional sub-probe %s already hooked or mismatched — skipped", sp.name);
            AppendLog(buf);
            continue;
        }
        if (perf_hook::InstallHookNear5(sp.name, eu4_base + sp.rva, sp.prologue, sp.len, sp.near_len,
                                        kEpDetours[i], reinterpret_cast<void**>(&g_orig_ep[i]))) {
            ++installed;
        }
    }

    if (!eng::slab::GetSlabStats().active) {
        g_iat_alloc_hooked = SwapIatSlot(eu4_base + eu4::RVA_Iat_HeapAlloc,
                                         reinterpret_cast<void*>(&DetourHeapAlloc),
                                         reinterpret_cast<void**>(&g_orig_heap_alloc));
        g_iat_free_hooked  = SwapIatSlot(eu4_base + eu4::RVA_Iat_HeapFree,
                                         reinterpret_cast<void*>(&DetourHeapFree),
                                         reinterpret_cast<void**>(&g_orig_heap_free));
    }

    g_enabled = true;
    g_xray_active = true;
    char buf[180];
    sprintf_s(buf, "[DeepXRay v8.2] Active: %u/%u Engine Probes + HeapIAT(alloc=%d, free=%d)",
              installed, static_cast<unsigned>(EP_COUNT), g_iat_alloc_hooked ? 1 : 0, g_iat_free_hooked ? 1 : 0);
    AppendLog(buf);
    return true;
}

void PreUnhookDeepXRay(bool process_terminating) {
    if (process_terminating) return;
    if (g_iat_alloc_hooked && g_orig_heap_alloc) {
        SwapIatSlot(g_eu4_base + eu4::RVA_Iat_HeapAlloc, reinterpret_cast<void*>(g_orig_heap_alloc), nullptr);
        g_iat_alloc_hooked = false;
    }
    if (g_iat_free_hooked && g_orig_heap_free) {
        SwapIatSlot(g_eu4_base + eu4::RVA_Iat_HeapFree, reinterpret_cast<void*>(g_orig_heap_free), nullptr);
        g_iat_free_hooked = false;
    }
}

void ShutdownDeepXRay(bool process_terminating) {
    if (!g_enabled) return;
    WriteDeepXRayReport();
    g_enabled = false;
    g_xray_active = false;
    PreUnhookDeepXRay(process_terminating);
}

void NoteSimThread() {
    if (g_sim_tid.load(std::memory_order_relaxed) == 0) {
        uint32_t expected = 0;
        g_sim_tid.compare_exchange_strong(expected, __readgsdword(0x48), std::memory_order_relaxed);
    }
}

SimPhase GetCurrentPhase() {
    return static_cast<SimPhase>(g_cur_phase.load(std::memory_order_relaxed));
}

void OnDailyUpdateBegin(SimPhase phase, int64_t qpc_now, uint64_t tsc_now) {
    if (!g_enabled) return;
    g_sim_tid.store(__readgsdword(0x48), std::memory_order_relaxed);
    if (!g_startup_done) {
        g_startup_done = true;
        g_startup_wall_ms = static_cast<double>(qpc_now - g_startup_qpc0) * g_qpc_to_ms;
    }
    (void)tsc_now;
    g_cur_phase.store(static_cast<uint8_t>(phase), std::memory_order_relaxed);
}

void OnDailyUpdateEnd(SimPhase phase, int64_t qpc_dt, uint64_t tsc_dt) {
    if (!g_enabled) return;
    g_calib_qpc += qpc_dt;
    g_calib_tsc += tsc_dt;
    g_phase[phase].days++;
    g_phase[phase].daily_qpc += qpc_dt;
}

void OnBlockEnter() {
    if (!g_enabled) return;
    if (t_block_depth < kMaxBlockDepth) {
        t_child_tsc_stack[t_block_depth] = 0;
    }
    ++t_block_depth;
}

void OnBlockExit(uint64_t total_tsc, bool is_jit) {
    if (!g_enabled) return;
    --t_block_depth;
    uint64_t child_tsc = (t_block_depth >= 0 && t_block_depth < kMaxBlockDepth)
                         ? t_child_tsc_stack[t_block_depth] : 0;
    uint64_t self_tsc = (total_tsc > child_tsc) ? (total_tsc - child_tsc) : 0;
    SimPhase ph = GetCurrentPhase();
    PhaseTotals& pt = g_phase[ph];
    if (is_jit) {
        ++pt.jit_block_calls;
        pt.jit_block_incl_tsc += total_tsc;
        pt.jit_block_self_tsc += self_tsc;
    } else {
        ++pt.vm_block_calls;
        pt.vm_block_self_tsc += self_tsc;
    }

}

void RecordNativeChild(uintptr_t vtbl_rva, uint64_t dt_tsc, uint64_t ensure_tsc) {
    if (!g_enabled) return;
    if (t_block_depth > 0 && t_block_depth <= kMaxBlockDepth) {
        t_child_tsc_stack[t_block_depth - 1] += dt_tsc;
    }
    SimPhase ph = GetCurrentPhase();
    PhaseTotals& pt = g_phase[ph];
    ++pt.native_child_calls;
    pt.native_child_tsc += dt_tsc;
    pt.native_child_ensure_tsc += ensure_tsc;
    RecordVtblStat(g_native_child_tbl, vtbl_rva, dt_tsc, ph);
}

void RecordNativeTrig(uintptr_t vtbl_rva, uint64_t dt_tsc) {
    if (!g_enabled) return;
    if (t_block_depth > 0 && t_block_depth <= kMaxBlockDepth) {
        t_child_tsc_stack[t_block_depth - 1] += dt_tsc;
    }
    SimPhase ph = GetCurrentPhase();
    PhaseTotals& pt = g_phase[ph];
    ++pt.native_trig_calls;
    pt.native_trig_tsc += dt_tsc;
    RecordVtblStat(g_native_trig_tbl, vtbl_rva, dt_tsc, ph);
}

void RecordFallbackChild(uintptr_t vtbl_rva, uint64_t dt_tsc) {
    if (!g_enabled) return;
    SimPhase ph = GetCurrentPhase();
    PhaseTotals& pt = g_phase[ph];
    ++pt.fallback_child_calls;
    pt.fallback_child_tsc += dt_tsc;
    RecordVtblStat(g_fallback_child_tbl, vtbl_rva, dt_tsc, ph);
}

void RecordLogicTrig(uint64_t total_tsc, bool is_jit) {
    if (!g_enabled) return;
    SimPhase ph = GetCurrentPhase();
    PhaseTotals& pt = g_phase[ph];
    if (is_jit) {
        ++pt.logic_trig_jit_calls;
        pt.logic_trig_jit_tsc += total_tsc;
    } else {
        ++pt.logic_trig_vm_calls;
        pt.logic_trig_vm_tsc += total_tsc;
    }
}

void OnCalcModEnter(uintptr_t src_ptr, uint64_t country_ptr, CalcModKind& out_prev) {
    out_prev = t_cm_kind;
    if (!g_enabled) return;
    static std::atomic<uintptr_t> s_ptr_estate{0};
    static std::atomic<uintptr_t> s_ptr_addmod{0};
    static std::atomic<uintptr_t> s_ptr_remmod{0};
    CalcModKind kind = CMK_OTHER;
    if (src_ptr > 0x10000) {
        if (src_ptr == s_ptr_estate.load(std::memory_order_relaxed)) {
            kind = CMK_ESTATE;
        } else if (src_ptr == s_ptr_addmod.load(std::memory_order_relaxed)) {
            kind = CMK_ADDMOD;
        } else if (src_ptr == s_ptr_remmod.load(std::memory_order_relaxed)) {
            kind = CMK_REMMOD;
        } else {
            __try {
                const char* s = reinterpret_cast<const char*>(src_ptr);
                if (strstr(s, "estates.cpp:1278")) {
                    kind = CMK_ESTATE;
                    s_ptr_estate.store(src_ptr, std::memory_order_relaxed);
                } else if (strstr(s, "country.cpp:20214")) {
                    kind = CMK_ADDMOD;
                    s_ptr_addmod.store(src_ptr, std::memory_order_relaxed);
                } else if (strstr(s, "country.cpp:20135")) {
                    kind = CMK_REMMOD;
                    s_ptr_remmod.store(src_ptr, std::memory_order_relaxed);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    t_cm_kind = kind;
    g_cm_diag[kind].total_calls.fetch_add(1, std::memory_order_relaxed);
    if (country_ptr) {
        uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        int32_t owned = *reinterpret_cast<const int32_t*>(country_ptr + 0x1344);
        if (owned > 0 && owned < 10000) {
            g_cm_diag[kind].sum_owned_provs.fetch_add(static_cast<uint64_t>(owned), std::memory_order_relaxed);
        }
        bool early = (!gs) ||
                     (*reinterpret_cast<const uint8_t*>(gs + 0x7485) != 0) ||
                     (*reinterpret_cast<const uint8_t*>(gs + 0x2520) == 0) ||
                     (owned == 0 && *reinterpret_cast<const uint8_t*>(country_ptr + 0x26) != 7);
        if (early) g_cm_diag[kind].early_exit_calls.fetch_add(1, std::memory_order_relaxed);
        else       g_cm_diag[kind].full_exec_calls.fetch_add(1, std::memory_order_relaxed);
    }
}

void OnCalcModExit(CalcModKind prev) {
    t_cm_kind = prev;
}

void RecordRecalcEstateRet(uintptr_t ret_rva, bool coalesced) {
    if (!g_enabled) return;
    bool is_st = (GetCurrentPhase() == PHASE_STARTUP);
    uintptr_t k = ret_rva + 2;
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 6)) & (kRetTblSz - 1);
    for (uint32_t p = 0; p < 16; ++p) {
        EstateRetEntry& e = g_estate_ret_tbl[(idx + p) & (kRetTblSz - 1)];
        uintptr_t cur = e.key.load(std::memory_order_acquire);
        if (cur == k) {
            ++e.calls;
            if (coalesced) ++e.coalesced;
            if (is_st) ++e.startup_calls;
            return;
        }
        if (cur == 0) {
            uintptr_t exp = 0;
            if (e.key.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
                e.ret_rva = ret_rva;
                e.calls = 1;
                e.coalesced = coalesced ? 1 : 0;
                e.startup_calls = is_st ? 1 : 0;
                e.key.store(k, std::memory_order_release);
                return;
            }
            if (exp == k) {
                ++e.calls;
                if (coalesced) ++e.coalesced;
                if (is_st) ++e.startup_calls;
                return;
            }
        }
    }
}

void RecordEstateFlush(const char* reason, uintptr_t vtbl_rva, uint32_t flushed_cnt, uint64_t dt_tsc) {
    if (!g_enabled || flushed_cnt == 0) return;
    bool is_st = (GetCurrentPhase() == PHASE_STARTUP);
    uintptr_t rk = reinterpret_cast<uintptr_t>(reason);
    uintptr_t k = ((rk ^ (vtbl_rva * 1315423911ULL)) & ~uintptr_t(1)) | 2ULL;
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 7)) & (kFlushTblSz - 1);
    for (uint32_t p = 0; p < 24; ++p) {
        EstateFlushEntry& e = g_estate_flush_tbl[(idx + p) & (kFlushTblSz - 1)];
        uintptr_t cur = e.key.load(std::memory_order_acquire);
        if (cur == k) {
            ++e.flushes;
            e.recalcs += flushed_cnt;
            if (is_st) e.startup_recalcs += flushed_cnt;
            e.total_tsc += dt_tsc;
            return;
        }
        if (cur == 0) {
            uintptr_t exp = 0;
            if (e.key.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
                e.reason = reason ? reason : "?";
                e.vtbl_rva = vtbl_rva;
                e.flushes = 1;
                e.recalcs = flushed_cnt;
                e.startup_recalcs = is_st ? flushed_cnt : 0;
                e.total_tsc = dt_tsc;
                e.key.store(k, std::memory_order_release);
                return;
            }
            if (exp == k) {
                ++e.flushes;
                e.recalcs += flushed_cnt;
                if (is_st) e.startup_recalcs += flushed_cnt;
                e.total_tsc += dt_tsc;
                return;
            }
        }
    }
}

void RecordFeb1Flag(FlagSrc src, uint16_t flag_id) {
    if (!g_enabled || g_cur_phase.load(std::memory_order_relaxed) != PHASE_FEB1) return;
    ++g_feb1_flag_src[src];
    if ((src == FSRC_DETOUR_PROV || src == FSRC_JIT_PROV || src == FSRC_MT_LOOP) && flag_id < 8192) {
        ++g_feb1_prov_flag_cnt[flag_id];
    }
}

void WriteDeepXRayReport() {
    if (!g_enabled || !g_report_path[0]) return;
    FILE* f = nullptr;
    if (fopen_s(&f, g_report_path, "wb") != 0 || !f) return;

    double tsc_ghz = 0.0;
    if (g_calib_qpc > 0 && g_calib_tsc > 0) {
        tsc_ghz = static_cast<double>(g_calib_tsc) / (static_cast<double>(g_calib_qpc) * g_qpc_to_ms * 1e6);
    }

    fprintf(f, "====================================================================================================\n");
    fprintf(f, "  EU4 1.37.5.0 v6.2 READ-ONLY MICRO-X-RAY CT REPORT (TSC=%.3f GHz, StartupWall=%.1f ms)\n",
            tsc_ghz, g_startup_wall_ms);
    fprintf(f, "====================================================================================================\n\n");

    fprintf(f, "=== 1. PHASE-BY-PHASE SCRIPT vs JIT vs NATIVE CHILD BREAKDOWN (ms) ===\n");
    fprintf(f, "  %-9s %5s %9s | %9s %9s %9s %9s %9s %9s %9s\n",
            "Phase", "Days", "DailyMs", "JitSelfMs", "VmSelfMs", "NatChldMs", "EnsureMs", "NatTrigMs", "FbkChldMs", "LogTrigMs");
    for (int p = 0; p < PHASE_COUNT; ++p) {
        const auto& pt = g_phase[p];
        double d_ms = static_cast<double>(pt.daily_qpc) * g_qpc_to_ms;
        fprintf(f, "  %-9s %5llu %9.2f | %9.2f %9.2f %9.2f %9.2f %9.2f %9.2f %9.2f\n",
                kPhaseNames[p],
                static_cast<unsigned long long>(pt.days), d_ms,
                TscToMs(pt.jit_block_self_tsc),
                TscToMs(pt.vm_block_self_tsc),
                TscToMs(pt.native_child_tsc),
                TscToMs(pt.native_child_ensure_tsc),
                TscToMs(pt.native_trig_tsc),
                TscToMs(pt.fallback_child_tsc),
                TscToMs(pt.logic_trig_jit_tsc + pt.logic_trig_vm_tsc));
    }
    fprintf(f, "\n  Call counts per phase:\n");
    fprintf(f, "  %-9s | %10s %10s %10s %10s %10s\n",
            "Phase", "JitBlocks", "NatChild", "NatTrig", "FbkChild", "LogicTrig");
    for (int p = 0; p < PHASE_COUNT; ++p) {
        const auto& pt = g_phase[p];
        fprintf(f, "  %-9s | %10llu %10llu %10llu %10llu %10llu\n",
                kPhaseNames[p],
                static_cast<unsigned long long>(pt.jit_block_calls),
                static_cast<unsigned long long>(pt.native_child_calls),
                static_cast<unsigned long long>(pt.native_trig_calls),
                static_cast<unsigned long long>(pt.fallback_child_calls),
                static_cast<unsigned long long>(pt.logic_trig_jit_calls + pt.logic_trig_vm_calls));
    }

    fprintf(f, "\n=== 2. NATIVE C++ ENGINE SUB-FUNCTIONS BY PHASE (ms) ===\n");
    fprintf(f, "  %-24s %9s | %8s %8s %8s %8s %8s %8s | %10s\n",
            "Function", "TotalMs", "Startup", "Jan2", "Feb1", "Month1", "Month2", "Normal", "TotalCalls");
    for (uint32_t i = 0; i < EP_SUB_START; ++i) {
        uint64_t tot_tsc = 0, tot_calls = 0;
        uint64_t ph_t[PHASE_COUNT];
        for (int p = 0; p < PHASE_COUNT; ++p) {
            ph_t[p] = g_ep_stats[i].tsc[p].load(std::memory_order_relaxed);
            tot_tsc += ph_t[p];
            tot_calls += g_ep_stats[i].calls[p].load(std::memory_order_relaxed);
        }
        fprintf(f, "  %-24s %9.2f | %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f | %10llu\n",
                kEngineSpecs[i].name, TscToMs(tot_tsc),
                TscToMs(ph_t[0]), TscToMs(ph_t[1]), TscToMs(ph_t[2]),
                TscToMs(ph_t[3]), TscToMs(ph_t[4]), TscToMs(ph_t[5]),
                static_cast<unsigned long long>(tot_calls));
    }

    fprintf(f, "\n=== 2B. MONTHLY_2F36C0 ALIVE vs DEAD COUNTRIES ===\n");
    fprintf(f, "  Alive (owned>0):  %10llu calls | %9.2f ms\n",
            static_cast<unsigned long long>(g_cser_alive_calls.load(std::memory_order_relaxed)),
            TscToMs(g_cser_alive_tsc.load(std::memory_order_relaxed)));
    fprintf(f, "  Dead  (owned==0): %10llu calls | %9.2f ms\n",
            static_cast<unsigned long long>(g_cser_dead_calls.load(std::memory_order_relaxed)),
            TscToMs(g_cser_dead_tsc.load(std::memory_order_relaxed)));

    fprintf(f, "\n=== 2C. DEEP SUB-PROBES (Inside 2EE280 / 2F36C0 / 75B4B0 / 9F52E0, sorted by TotalMs) ===\n");
    fprintf(f, "  %-24s %9s | %8s %8s %8s %8s %8s %8s | %10s\n",
            "SubFunction", "TotalMs", "Startup", "Jan2", "Feb1", "Month1", "Month2", "Normal", "TotalCalls");
    struct SubRow { uint32_t id; uint64_t tot_tsc; uint64_t tot_calls; uint64_t ph_t[PHASE_COUNT]; };
    std::vector<SubRow> sub_rows;
    sub_rows.reserve(EP_COUNT - EP_SUB_START);
    for (uint32_t i = EP_SUB_START; i < EP_COUNT; ++i) {
        SubRow sr{i, 0, 0, {}};
        for (int p = 0; p < PHASE_COUNT; ++p) {
            sr.ph_t[p] = g_ep_stats[i].tsc[p].load(std::memory_order_relaxed);
            sr.tot_tsc += sr.ph_t[p];
            sr.tot_calls += g_ep_stats[i].calls[p].load(std::memory_order_relaxed);
        }
        sub_rows.push_back(sr);
    }
    std::sort(sub_rows.begin(), sub_rows.end(), [](const SubRow& a, const SubRow& b) { return a.tot_tsc > b.tot_tsc; });
    for (const auto& sr : sub_rows) {
        fprintf(f, "  %-24s %9.2f | %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f | %10llu\n",
                kEngineSpecs[sr.id].name, TscToMs(sr.tot_tsc),
                TscToMs(sr.ph_t[0]), TscToMs(sr.ph_t[1]), TscToMs(sr.ph_t[2]),
                TscToMs(sr.ph_t[3]), TscToMs(sr.ph_t[4]), TscToMs(sr.ph_t[5]),
                static_cast<unsigned long long>(sr.tot_calls));
    }

    fprintf(f, "\n=== 3. COUNTRYCALCMOD 555us vs 36us FORENSIC BREAKDOWN ===\n");
    fprintf(f, "  %-14s %9s %9s %9s %10s | %9s %9s %9s %9s %9s\n",
            "CallerKind", "Calls", "EarlyExit", "FullExec", "AvgOwned",
            "93AE10_Cl", "939EF0_Co", "93D130_P2", "93DA40_Tr", "2F2B00_Es");
    for (int k = 0; k < CMK_COUNT; ++k) {
        uint64_t tot = g_cm_diag[k].total_calls.load();
        uint64_t ee  = g_cm_diag[k].early_exit_calls.load();
        uint64_t fe  = g_cm_diag[k].full_exec_calls.load();
        double avg_ow = tot ? (static_cast<double>(g_cm_diag[k].sum_owned_provs.load()) / static_cast<double>(tot)) : 0.0;
        fprintf(f, "  %-14s %9llu %9llu %9llu %10.2f | %9.2f %9.2f %9.2f %9.2f %9.2f\n",
                kCmkNames[k],
                static_cast<unsigned long long>(tot),
                static_cast<unsigned long long>(ee),
                static_cast<unsigned long long>(fe),
                avg_ow,
                TscToMs(g_ep_stats[EP_CalcMod_93AE10_Clear].cm_tsc[k].load()),
                TscToMs(g_ep_stats[EP_CalcMod_939EF0_Collect].cm_tsc[k].load()),
                TscToMs(g_ep_stats[EP_CalcMod_93D130_Pass2].cm_tsc[k].load()),
                TscToMs(g_ep_stats[EP_CalcMod_93DA40_TrigMod].cm_tsc[k].load()),
                TscToMs(g_ep_stats[EP_Estate_2F2B00_Post].cm_tsc[k].load()));
    }

    fprintf(f, "\n=== 4A. RECALC_ESTATE_MODIFIERS CALLER RETURN RVAs ===\n");
    fprintf(f, "  %-10s %10s %10s %10s\n", "RetRVA", "TotalCalls", "Coalesced", "Startup");
    for (uint32_t i = 0; i < kRetTblSz; ++i) {
        if (g_estate_ret_tbl[i].key.load(std::memory_order_acquire) > 1 && g_estate_ret_tbl[i].calls > 0) {
            fprintf(f, "  0x%07llX %10llu %10llu %10llu\n",
                    static_cast<unsigned long long>(g_estate_ret_tbl[i].ret_rva),
                    static_cast<unsigned long long>(g_estate_ret_tbl[i].calls),
                    static_cast<unsigned long long>(g_estate_ret_tbl[i].coalesced),
                    static_cast<unsigned long long>(g_estate_ret_tbl[i].startup_calls));
        }
    }

    struct FlushSnap { const char* reason; uintptr_t vtbl; uint64_t flushes; uint64_t recalcs; uint64_t st; uint64_t tsc; };
    std::vector<FlushSnap> fsnaps;
    for (uint32_t i = 0; i < kFlushTblSz; ++i) {
        if (g_estate_flush_tbl[i].key.load(std::memory_order_acquire) > 1 && g_estate_flush_tbl[i].recalcs > 0) {
            fsnaps.push_back({g_estate_flush_tbl[i].reason, g_estate_flush_tbl[i].vtbl_rva,
                              g_estate_flush_tbl[i].flushes, g_estate_flush_tbl[i].recalcs,
                              g_estate_flush_tbl[i].startup_recalcs, g_estate_flush_tbl[i].total_tsc});
        }
    }
    std::sort(fsnaps.begin(), fsnaps.end(), [](const FlushSnap& a, const FlushSnap& b) { return a.recalcs > b.recalcs; });
    fprintf(f, "\n=== 4B. TOP ESTATE BATCH FLUSH CAUSES ===\n");
    fprintf(f, "  %-22s %-10s %9s %9s %9s %9s\n", "Reason", "VtblRVA", "Flushes", "Recalcs", "Startup", "TimeMs");
    size_t flim = (fsnaps.size() < 20) ? fsnaps.size() : 20;
    for (size_t i = 0; i < flim; ++i) {
        fprintf(f, "  %-22s 0x%07llX %9llu %9llu %9llu %9.2f\n",
                fsnaps[i].reason, static_cast<unsigned long long>(fsnaps[i].vtbl),
                static_cast<unsigned long long>(fsnaps[i].flushes),
                static_cast<unsigned long long>(fsnaps[i].recalcs),
                static_cast<unsigned long long>(fsnaps[i].st),
                TscToMs(fsnaps[i].tsc));
    }

    DumpTopVtbls(f, "=== 5A. TOP-25 JitNativeChildCb EFFECT VTABLES ===", g_native_child_tbl, 25);
    DumpTopVtbls(f, "=== 5B. TOP-25 JitNativeTrigCb TRIGGER VTABLES ===", g_native_trig_tbl, 25);
    DumpTopVtbls(f, "=== 5C. TOP-15 Compound/If FALLBACK EFFECT VTABLES ===", g_fallback_child_tbl, 15);

    fprintf(f, "\n=== 6. FEB 1 FLAG CHECK SPIKE FORENSICS ===\n");
    fprintf(f, "  By Source: DetourProv=%llu | DetourCtry=%llu | JitProv=%llu | JitCtry=%llu | MtLoop=%llu\n",
            static_cast<unsigned long long>(g_feb1_flag_src[FSRC_DETOUR_PROV]),
            static_cast<unsigned long long>(g_feb1_flag_src[FSRC_DETOUR_CTRY]),
            static_cast<unsigned long long>(g_feb1_flag_src[FSRC_JIT_PROV]),
            static_cast<unsigned long long>(g_feb1_flag_src[FSRC_JIT_CTRY]),
            static_cast<unsigned long long>(g_feb1_flag_src[FSRC_MT_LOOP]));
    std::vector<std::pair<uint64_t, uint16_t>> top_flags;
    for (uint16_t fid = 0; fid < 8192; ++fid) {
        if (g_feb1_prov_flag_cnt[fid] > 0) top_flags.push_back({g_feb1_prov_flag_cnt[fid], fid});
    }
    std::sort(top_flags.begin(), top_flags.end(), [](auto& a, auto& b) { return a.first > b.first; });
    fprintf(f, "  Top-15 Feb 1 Province Flag IDs:\n");
    size_t tflim = (top_flags.size() < 15) ? top_flags.size() : 15;
    for (size_t i = 0; i < tflim; ++i) {
        fprintf(f, "    #%2zu flag_id=%-5u : %12llu checks\n",
                i + 1, static_cast<unsigned>(top_flags[i].second),
                static_cast<unsigned long long>(top_flags[i].first));
    }

    fprintf(f, "\n=== 7. SIM-THREAD KERNEL32 HeapAlloc / HeapFree (1-in-16 Sampled) ===\n");
    fprintf(f, "  %-9s %12s %9s | %12s %9s | %10s %10s %10s %10s %10s %10s\n",
            "Phase", "AllocCalls", "AllocMs", "FreeCalls", "FreeMs",
            "<=32B", "<=64B", "<=128B", "<=256B", "<=1KB", ">1KB");
    uint64_t tot_ac = 0, tot_at = 0, tot_fc = 0, tot_ft = 0;
    for (int p = 0; p < PHASE_COUNT; ++p) {
        const auto& hs = g_heap_sim[p];
        tot_ac += hs.alloc_calls; tot_at += hs.alloc_sampled_tsc;
        tot_fc += hs.free_calls;  tot_ft += hs.free_sampled_tsc;
        fprintf(f, "  %-9s %12llu %9.2f | %12llu %9.2f | %10llu %10llu %10llu %10llu %10llu %10llu\n",
                kPhaseNames[p],
                static_cast<unsigned long long>(hs.alloc_calls), TscToMs(hs.alloc_sampled_tsc),
                static_cast<unsigned long long>(hs.free_calls), TscToMs(hs.free_sampled_tsc),
                static_cast<unsigned long long>(hs.size_buckets[0]),
                static_cast<unsigned long long>(hs.size_buckets[1]),
                static_cast<unsigned long long>(hs.size_buckets[2]),
                static_cast<unsigned long long>(hs.size_buckets[3]),
                static_cast<unsigned long long>(hs.size_buckets[4]),
                static_cast<unsigned long long>(hs.size_buckets[5]));
    }
    fprintf(f, "  TOTAL SIM %12llu %9.2f | %12llu %9.2f | (OtherThreadAllocs=%llu)\n",
            static_cast<unsigned long long>(tot_ac), TscToMs(tot_at),
            static_cast<unsigned long long>(tot_fc), TscToMs(tot_ft),
            static_cast<unsigned long long>(g_heap_other_thread_allocs.load()));

    fclose(f);
}

}
