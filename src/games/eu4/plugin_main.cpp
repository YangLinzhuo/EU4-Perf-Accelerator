#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "cpu_features.h"
#include "hook_util.h"
#include "var_accel.h"
#include "mt_custom.h"
#include "mod_detect.h"
#include "async_log.h"
#include "compat_shield.h"
#include "eu4_sigs.h"
#include "sig_capability.h"
#include "os_tune.h"
#include "zip_accel.h"
#include "mp_transfer_accel.h"
#include "frame_governor.h"
#include "thread_pool_accel.h"
#include "sim_cache.h"
#include "path_range_accel.h"
#include "calcmod_accel.h"
#include "render_accel.h"
#include "parser_accel.h"
#include "rk_accel.h"
#include "slab_alloc.h"
#include "large_page_alloc.h"
#include "mimalloc.h"
#include "deep_xray.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

enum class RunMode { Disabled, Verify, Accel };
RunMode g_run_mode = RunMode::Disabled;
bool g_initialized = false;
bool g_harmony_coexist = false;
HMODULE g_self_module = nullptr;

bool IsHarmonyCoexistEnvSet() {
    char buf[16] = {};
    DWORD n = GetEnvironmentVariableA("EU4_HARMONY_COEXIST", buf, static_cast<DWORD>(sizeof(buf)));
    return n > 0 && buf[0] == '1';
}

struct ActiveSubsystems {
    bool sim_cache    = false;
    bool path_range   = false;
    bool var_accel    = false;
    bool parser_accel = false;
    bool rk_accel     = false;
    bool zip_accel    = false;
    bool mp_transfer  = false;
    bool frame_gov    = false;
    bool thread_pool  = false;
    bool calcmod      = false;
    bool render       = false;
    bool mt_custom    = false;
    bool slab_alloc   = false;
    bool deep_xray    = false;
};
ActiveSubsystems g_active{};

using FnFallbackDailyUpdate = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
using FnFallbackChangeTags  = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
FnFallbackDailyUpdate g_orig_fallback_daily_update = nullptr;
FnFallbackChangeTags  g_orig_fallback_change_tags  = nullptr;

uint64_t __fastcall DetourFallbackDailyUpdate(uint64_t gs, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::PollWorldInstanceChange(static_cast<uintptr_t>(gs));
    eu4_frame::NotifySimulationActive();
    eu4_simcache::InvalidateSimCachesGlobal();
    eu4_calcmod::NotifyCalcModDayTick();
    static bool s_startup_done_notified = false;
    if (!s_startup_done_notified) {
        s_startup_done_notified = true;
        eng::log::StartBackgroundDrainThread();
        eng::os::SteerSimThreadToPerfCores();
        eu4_parser::OnStartupPhaseDone();
    }
    return g_orig_fallback_daily_update(gs, a2, a3, a4);
}

uint64_t __fastcall DetourFallbackChangeTags(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::FlushDeferredTradeRouteClearAll();
    uint64_t r = g_orig_fallback_change_tags(a1, a2, a3, a4);
    eu4_rk::MarkWorldReligDirty();
    eu4_simcache::NotifyProvOwnerMutated();
    eu4_simcache::InvalidateSimCachesGlobal();
    return r;
}

bool IsSubForceDisabled(const char* a, const char* b = nullptr, const char* c = nullptr) noexcept {
    if (eu4_sigs::IsSubsystemForceDisabled("all")) return true;
    if (a && eu4_sigs::IsSubsystemForceDisabled(a)) return true;
    if (b && eu4_sigs::IsSubsystemForceDisabled(b)) return true;
    if (c && eu4_sigs::IsSubsystemForceDisabled(c)) return true;
    return false;
}

void GetDllDirectory(HMODULE hMod, char* out, size_t out_sz) {
    char path[MAX_PATH] = {};
    GetModuleFileNameA(hMod, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) *(slash + 1) = '\0';
    else path[0] = '\0';
    strncpy_s(out, out_sz, path, _TRUNCATE);
}

bool ProbeCorePeSections(uintptr_t base,
                         uint32_t& out_text_va,
                         uint32_t& out_text_vsize,
                         uint32_t& out_rdata_va,
                         uint32_t& out_rdata_vsize,
                         uint32_t& out_data_va) {
    out_text_va = out_text_vsize = out_rdata_va = out_rdata_vsize = out_data_va = 0u;
    if (!base) return false;
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x10000) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<size_t>(dos->e_lfanew));
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
        const uint16_t nsec = nt->FileHeader.NumberOfSections;
        if (nsec == 0 || nsec > 128) return false;
        const auto* secs = IMAGE_FIRST_SECTION(nt);
        for (uint16_t i = 0; i < nsec; ++i) {
            char nm[9] = {};
            memcpy(nm, secs[i].Name, 8);
            if (strcmp(nm, ".text") == 0) {
                out_text_va    = secs[i].VirtualAddress;
                out_text_vsize = secs[i].Misc.VirtualSize;
            } else if (strcmp(nm, ".rdata") == 0) {
                out_rdata_va    = secs[i].VirtualAddress;
                out_rdata_vsize = secs[i].Misc.VirtualSize;
            } else if (strcmp(nm, ".data") == 0) {
                out_data_va = secs[i].VirtualAddress;
            }
        }
        return out_text_va != 0u && out_rdata_va != 0u && out_data_va != 0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void FormatPeSummary(eng::compat::PeIdentity& pe_id, eu4::Storefront sf) {
    _snprintf_s(pe_id.summary, sizeof(pe_id.summary), _TRUNCATE,
                "PE(%s, img=0x%X, ts=0x%08X, anchors=%d) | foreign_dlls=[%s] | lexer_hooked=%d, qstr_hooked=%d",
                eu4::StorefrontName(sf),
                pe_id.size_of_image, pe_id.timestamp, pe_id.anchors_ok ? 1 : 0,
                eng::compat::GetDetectedForeignModsSummary(),
                eng::compat::g_foreign_lexer_hooked.load(std::memory_order_relaxed) ? 1 : 0,
                eng::compat::g_foreign_qstr_hooked.load(std::memory_order_relaxed) ? 1 : 0);
}

void InitPlugin(HMODULE hMod, bool harmony_coexist = false, const char* override_ini_path = nullptr) {
    if (g_initialized) return;
    g_initialized = true;
    g_harmony_coexist = harmony_coexist;

    char dir[MAX_PATH] = {};
    GetDllDirectory(hMod, dir, sizeof(dir));

    char ini[MAX_PATH] = {};
    if (override_ini_path && override_ini_path[0] != '\0') {
        strncpy_s(ini, sizeof(ini), override_ini_path, _TRUNCATE);
    } else if (harmony_coexist) {
        char harmony_ini[MAX_PATH] = {};
        _snprintf_s(harmony_ini, sizeof(harmony_ini), _TRUNCATE, "%seu4_perf_accel_harmony.ini", dir);
        if (GetFileAttributesA(harmony_ini) != INVALID_FILE_ATTRIBUTES) {
            strncpy_s(ini, sizeof(ini), harmony_ini, _TRUNCATE);
        } else {
            _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%seu4_perf_accel.ini", dir);
        }
    } else {
        _snprintf_s(ini, sizeof(ini), _TRUNCATE, "%seu4_perf_accel.ini", dir);
    }

    int enabled = GetPrivateProfileIntA("general", "enabled", 1, ini);
    if (!enabled) return;

    char mode_str[32] = {};
    GetPrivateProfileStringA("general", "mode", "accel", mode_str, sizeof(mode_str), ini);

    uintptr_t eu4_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (!eu4_base) return;

    eng::log::InitAsyncLogger();
    eng::os::InitOsTune();
    auto pe_id = eng::compat::InitCompatShield(eu4_base, reinterpret_cast<uintptr_t>(hMod), "eu4_perf_accel.dll");

    const bool use_dyn_default = !harmony_coexist && (GetPrivateProfileIntA("general", "use_dynamic_sigs", 1, ini) != 0);
    const bool force_dyn       = !harmony_coexist && (GetPrivateProfileIntA("general", "force_dynamic_sigs", 0, ini) != 0);

    eu4::Storefront sf = eu4::Storefront::Unknown;
    if (pe_id.valid_pe && !use_dyn_default && !force_dyn) {
        sf = eu4::InitRvaTableForPe(pe_id.size_of_image, pe_id.timestamp);
        if (sf == eu4::Storefront::Unknown) {
            uint32_t t_va = 0, t_vs = 0, r_va = 0, r_vs = 0, d_va = 0;
            if (ProbeCorePeSections(eu4_base, t_va, t_vs, r_va, r_vs, d_va)) {
                sf = eu4::InitRvaTableForExtendedPe(pe_id.size_of_image, pe_id.timestamp, t_va, t_vs, r_va, r_vs, d_va);
            }
        }
        if (sf != eu4::Storefront::Unknown && pe_id.size_of_image > 0x2000000u) {
            const bool is_ext = (sf == eu4::Storefront::Steam_13750_Extended || sf == eu4::Storefront::Gog_13752_Extended);
            if (is_ext) {
                static constexpr uint8_t kGovMechPrefix[16] = {
                    'g','o','v','e','r','n','m','e','n','t','_','m','e','c','h','a'
                };
                const eng::compat::PeAnchorSpec ext_anchors[3] = {
                    { eu4::kHookDailyUpdate.rva, eu4::kHookDailyUpdate.prologue, 5, true },
                    { eu4::kHookSetVariable.rva, eu4::kHookSetVariable.prologue, 5, true },
                    { eu4::RVA_Str_GovMechBg,    kGovMechPrefix,                 16, false },
                };
                pe_id.anchors_ok = eng::compat::VerifyPeAnchors(eu4_base, ext_anchors, 3);
                if (!pe_id.anchors_ok) {
                    eu4::g_active_storefront = eu4::Storefront::Unknown;
                    sf = eu4::Storefront::Unknown;
                }
            } else {
                const eng::compat::PeAnchorSpec anchors[2] = {
                    { harmony_coexist ? eu4::kHookGetVariable.rva : eu4::kHookDailyUpdate.rva,
                      harmony_coexist ? eu4::kHookGetVariable.prologue : eu4::kHookDailyUpdate.prologue, 5, true },
                    { eu4::kHookSetVariable.rva, eu4::kHookSetVariable.prologue, 5, true },
                };
                pe_id.anchors_ok = eng::compat::VerifyPeAnchors(eu4_base, anchors, 2);
            }
            if (pe_id.anchors_ok) {
                eng::compat::ProbeForeignLexerHooks(eu4_base, eu4::RVA_Fn_LexerGetNextToken, eu4::RVA_Fn_LexerQuotedStr);
            }
        }
    }
    FormatPeSummary(pe_id, sf);
    bool used_dyn_sigs = false;
    eu4_sigs::SigResolveReport sig_rep{};
    if (pe_id.valid_pe && (use_dyn_default || force_dyn || eu4::g_active_storefront == eu4::Storefront::Unknown || !pe_id.anchors_ok)) {
        wchar_t wdir[MAX_PATH] = {};
        if (MultiByteToWideChar(CP_ACP, 0, dir, -1, wdir, MAX_PATH) > 0) {
            used_dyn_sigs = true;
            if (eu4_sigs::ResolveAllEu4Symbols(eu4_base, wdir, sig_rep, true) && sig_rep.caps.core_engine) {
                eu4::g_active_storefront = eu4::Storefront::DynamicResolved;
                sf = eu4::Storefront::DynamicResolved;
                pe_id.anchors_ok = true;
                eng::compat::ProbeForeignLexerHooks(eu4_base, eu4::RVA_Fn_LexerGetNextToken, eu4::RVA_Fn_LexerQuotedStr);
                FormatPeSummary(pe_id, sf);
            } else {
                eu4::g_active_storefront = eu4::Storefront::Unknown;
                sf = eu4::Storefront::Unknown;
                pe_id.anchors_ok = false;
            }
        }
    }
    if (eu4_sigs::IsSubsystemForceDisabled("all")) {
        char log_path[MAX_PATH] = {};
        _snprintf_s(log_path, sizeof(log_path), _TRUNCATE, "%seu4_perf_accel.log", dir);
        char msg[512];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [OVERRIDE] Day-0 master kill-switch (\"all\") active — skipping all hook/patch installation (0-patch no-op).");
        eng::log::AppendLinePath(log_path, msg);
        eng::log::FlushAll();
        return;
    }
    if (!pe_id.valid_pe || eu4::g_active_storefront == eu4::Storefront::Unknown || !pe_id.anchors_ok) {
        char log_path[MAX_PATH] = {};
        _snprintf_s(log_path, sizeof(log_path), _TRUNCATE, "%seu4_perf_accel.log", dir);
        char msg[512];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [ABORT] Unsupported EU4 binary (%s | sig=%s) — safe 0-patch no-op!",
                    pe_id.summary, used_dyn_sigs ? sig_rep.summary : "not_run");
        eng::log::AppendLinePath(log_path, msg);
        return;
    }

    if (_stricmp(mode_str, "profile") == 0) {
        char log_path[MAX_PATH] = {};
        _snprintf_s(log_path, sizeof(log_path), _TRUNCATE, "%seu4_perf_accel.log", dir);
        eng::log::AppendLinePath(log_path, EU4_PERF_LOG_PREFIX " [Diag] mode=profile is not available in this build.");
        eng::log::FlushAll();
        return;
    }

    if (_stricmp(mode_str, "verify") == 0 || _stricmp(mode_str, "accel") == 0) {
        bool is_verify = (_stricmp(mode_str, "verify") == 0);
        g_run_mode = is_verify ? RunMode::Verify : RunMode::Accel;

        char profile_str[32] = {};
        GetPrivateProfileStringA("general", "profile", "auto", profile_str, sizeof(profile_str), ini);

        char exe_dir[MAX_PATH] = {};
        GetDllDirectory(GetModuleHandleA(nullptr), exe_dir, sizeof(exe_dir));

        bool use_custom = (_stricmp(profile_str, "custom") == 0);
        bool enable_heavy_script = false;
        ckit::mod::ModDetectResult det{};
        const char* chosen_label = "CUSTOM";

        if (!use_custom) {
            if (_stricmp(profile_str, "mt30") == 0 || _stricmp(profile_str, "mt") == 0 || _stricmp(profile_str, "full") == 0) {
                enable_heavy_script = true;
                chosen_label = "MT30 (forced)";
            } else if (_stricmp(profile_str, "universal") == 0 || _stricmp(profile_str, "native") == 0) {
                enable_heavy_script = false;
                chosen_label = "UNIVERSAL_NATIVE (forced)";
            } else {

                det = ckit::mod::DetectActiveModProfile(exe_dir, eu4::DefaultModProfileConfig());
                enable_heavy_script = det.is_heavy_script;
                chosen_label = enable_heavy_script ? "MT30 (auto-detected)" : "UNIVERSAL_NATIVE (auto-detected)";
            }
        }

        eu4_accel::AccelConfig acfg{};
        acfg.verify_mode = is_verify;
        acfg.log_bench    = (GetPrivateProfileIntA("accel", "log_bench", 0, ini) != 0);
        acfg.deep_xray    = (GetPrivateProfileIntA("accel", "deep_xray", 0, ini) != 0);
        const bool legacy_startup_xray = (GetPrivateProfileIntA("accel", "startup_xray", 0, ini) != 0);
        acfg.allow_mt_custom_hooks  = (!used_dyn_sigs || sig_rep.caps.mt_custom);
        acfg.allow_v4_daily_monthly = (!used_dyn_sigs || sig_rep.caps.v4_daily_monthly);
        acfg.harmony_coexist        = harmony_coexist;

        if (use_custom || is_verify) {
            acfg.fast_variables       = (GetPrivateProfileIntA("universal", "fast_variables", 1, ini) != 0);
            acfg.fast_save_load       = (GetPrivateProfileIntA("universal", "fast_save_load", 1, ini) != 0);
            acfg.bytecode_effects     = (GetPrivateProfileIntA("universal", "bytecode_effects", 1, ini) != 0);
            acfg.x64_jit              = (GetPrivateProfileIntA("universal", "x64_jit", 1, ini) != 0);
            acfg.bytecode_triggers    = (GetPrivateProfileIntA("universal", "bytecode_triggers", 1, ini) != 0);
            acfg.fast_localvar        = (GetPrivateProfileIntA("universal", "fast_localvar", 1, ini) != 0);
            acfg.simd_flags           = (GetPrivateProfileIntA("universal", "simd_flags", 1, ini) != 0);
            acfg.fast_slab_alloc      = (GetPrivateProfileIntA("universal", "fast_slab_alloc", 1, ini) != 0);
            acfg.estate_batch         = (GetPrivateProfileIntA("universal", "estate_batch", 1, ini) != 0);
            acfg.prov_mod_opt         = (GetPrivateProfileIntA("universal", "prov_mod_opt", 1, ini) != 0);
            acfg.country_mod_opt      = (GetPrivateProfileIntA("universal", "country_mod_opt", 1, ini) != 0);
            acfg.fast_while_loop      = (GetPrivateProfileIntA("universal", "fast_while_loop", 1, ini) != 0);
            acfg.fast_mod_triggers    = (GetPrivateProfileIntA("universal", "fast_mod_triggers", 1, ini) != 0);
            acfg.fast_event_triggers  = (GetPrivateProfileIntA("universal", "fast_event_triggers", 1, ini) != 0);
            acfg.fast_native_triggers = (GetPrivateProfileIntA("universal", "fast_native_triggers", 1, ini) != 0);
        } else {
            acfg.fast_variables       = enable_heavy_script;
            acfg.fast_save_load       = enable_heavy_script;
            acfg.bytecode_effects     = enable_heavy_script;
            acfg.x64_jit              = true;
            acfg.bytecode_triggers    = true;
            acfg.fast_localvar        = enable_heavy_script;
            acfg.simd_flags           = true;
            acfg.fast_slab_alloc      = true;
            acfg.estate_batch         = enable_heavy_script;
            acfg.prov_mod_opt         = enable_heavy_script;
            acfg.country_mod_opt      = enable_heavy_script;
            acfg.fast_while_loop      = enable_heavy_script;
            acfg.fast_mod_triggers    = true;
            acfg.fast_event_triggers  = (GetPrivateProfileIntA("universal", "fast_event_triggers", 1, ini) != 0);
            acfg.fast_native_triggers = true;
        }

        acfg.fast_ctry_mtth         = (GetPrivateProfileIntA("universal", "fast_ctry_mtth", 1, ini) != 0);
        acfg.fast_refresh_knowledge = (GetPrivateProfileIntA("universal", "fast_refresh_knowledge", 1, ini) != 0);
        acfg.fast_truce_check       = (GetPrivateProfileIntA("universal", "fast_truce_check", 1, ini) != 0);
        acfg.fast_rel_noop          = (GetPrivateProfileIntA("universal", "fast_rel_noop", 1, ini) != 0);
        acfg.fast_ai_prov_val       = (GetPrivateProfileIntA("universal", "fast_ai_prov_val", 1, ini) != 0);
        acfg.fast_parser            = (GetPrivateProfileIntA("universal", "fast_parser", 1, ini) != 0);
        acfg.fast_trade_route_clear = !harmony_coexist && (!used_dyn_sigs || sig_rep.caps.sim_cache) &&
                                      (GetPrivateProfileIntA("universal", "fast_trade_route_clear", 1, ini) != 0);
        if (harmony_coexist) {
            acfg.fast_parser            = false;
            acfg.fast_refresh_knowledge = false;
            acfg.fast_truce_check       = false;
            acfg.fast_rel_noop          = false;
            acfg.fast_ai_prov_val       = false;
            acfg.fast_slab_alloc        = false;
        }
        acfg.verify_rk              = (GetPrivateProfileIntA("universal", "verify_rk", 0, ini) != 0);
        acfg.auto_exit_days         = static_cast<uint32_t>(GetPrivateProfileIntA("accel", "auto_exit_days", 0, ini));

        char min_ms_buf[32] = {};
        GetPrivateProfileStringA("profile", "log_min_day_ms", "2.0", min_ms_buf, sizeof(min_ms_buf), ini);
        acfg.log_min_day_ms = atof(min_ms_buf);

        _snprintf_s(acfg.log_path, sizeof(acfg.log_path), _TRUNCATE, "%seu4_perf_accel.log", dir);
        _snprintf_s(acfg.verify_log_path, sizeof(acfg.verify_log_path), _TRUNCATE, "%seu4_perf_verify.log", dir);
        _snprintf_s(acfg.summary_path, sizeof(acfg.summary_path), _TRUNCATE, "%seu4_perf_accel_summary.txt", dir);
        _snprintf_s(acfg.csv_path, sizeof(acfg.csv_path), _TRUNCATE, "%seu4_perf_accel_days.csv", dir);
        _snprintf_s(acfg.xray_path, sizeof(acfg.xray_path), _TRUNCATE, "%seu4_perf_xray_v62.txt", dir);

        {
            char pbuf[512];
            const auto& cf = eng::cpu::GetCpuFeatures();
            _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [CPU] Logical=%u, RAM=%lluMB (low_ram=%d), AVX2+BMI2+POPCNT=%d, SSSE3=%d",
                cf.logical_cpus, static_cast<unsigned long long>(cf.total_phys_mb),
                eng::cpu::IsLowRamMachine() ? 1 : 0, cf.has_avx2_full ? 1 : 0, cf.has_ssse3 ? 1 : 0);
            eng::log::AppendLinePath(acfg.log_path, pbuf);
            _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [OSTune] %s", eng::os::GetTopologyInfo().summary);
            eng::log::AppendLinePath(acfg.log_path, pbuf);
            _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [CompatShield] %s", pe_id.summary);
            eng::log::AppendLinePath(acfg.log_path, pbuf);
            if (used_dyn_sigs) {
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [SigEngine] %s", sig_rep.summary);
                eng::log::AppendLinePath(acfg.log_path, pbuf);
                if (sig_rep.overrides_applied > 0u || sig_rep.force_disabled_count > 0u) {
                    _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE,
                                EU4_PERF_LOG_PREFIX " [OVERRIDE] applied=%u force_disabled=%u%s%s%s",
                                sig_rep.overrides_applied, sig_rep.force_disabled_count,
                                sig_rep.override_summary[0] ? " [" : "",
                                sig_rep.override_summary[0] ? sig_rep.override_summary : "",
                                sig_rep.override_summary[0] ? "]" : "");
                    eng::log::AppendLinePath(acfg.log_path, pbuf);
                }
                if (sig_rep.body_contracts_checked > 0u) {
                    _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE,
                                EU4_PERF_LOG_PREFIX " [BodyContract] Auto-sleep guard: %u/%u verified, %u slept%s%s%s",
                                sig_rep.body_contracts_checked - sig_rep.body_contracts_slept,
                                sig_rep.body_contracts_checked,
                                sig_rep.body_contracts_slept,
                                sig_rep.body_contracts_slept ? " [" : "",
                                sig_rep.body_contracts_slept ? sig_rep.body_contract_slept_names : "",
                                sig_rep.body_contracts_slept ? "]" : "");
                    eng::log::AppendLinePath(acfg.log_path, pbuf);
                }
                const auto& scaps = sig_rep.caps;
                const sig_engine::AnchorContract eu4_cap_contracts[] = {
                    { "sim_core",     sig_engine::EngineCapability::SimCore,          sig_engine::DeterminismProof::BitExact,                 true, true, false },
                    { "path_range",   sig_engine::EngineCapability::AiExactPrune,     sig_engine::DeterminismProof::BitExact,                 true, true, true  },
                    { "script_jit",   sig_engine::EngineCapability::ScriptJit,        sig_engine::DeterminismProof::BitExact,                 true, true, true  },
                    { "save_zip",     sig_engine::EngineCapability::SaveParallelShard,sig_engine::DeterminismProof::BitExact,                 true, true, true  },
                    { "mp_transfer",  sig_engine::EngineCapability::MpTransfer,       sig_engine::DeterminismProof::IoOnlyChecksumNeutral,    true, true, true  },
                    { "vfs_parser",   sig_engine::EngineCapability::VfsAssetMeta,     sig_engine::DeterminismProof::IoOnlyChecksumNeutral,    true, true, true  },
                    { "gfx_pacing",   sig_engine::EngineCapability::GfxUploadCoalesce,sig_engine::DeterminismProof::VisualOnlyRenderIsolated, true, true, true  },
                };
                const bool eu4_cap_resolved[] = {
                    scaps.core_engine,
                    scaps.path_range,
                    scaps.bytecode_effects && scaps.bytecode_triggers,
                    scaps.zip_accel,
                    scaps.mp_transfer,
                    scaps.parser_accel,
                    scaps.render_accel || scaps.frame_governor,
                };
                const auto cap_audit = sig_engine::CapabilityAuditSummary::Audit(
                    eu4_cap_contracts, eu4_cap_resolved, std::size(eu4_cap_contracts));
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [CapabilityAudit] 0-RVA=ON resolved=%u/%u mp_safe=%s ironman=%s cap_mask=0x%X",
                    cap_audit.resolved_anchors, cap_audit.total_anchors,
                    cap_audit.all_mp_safe ? "OK" : "FAIL",
                    cap_audit.all_ironman_safe ? "OK" : "FAIL",
                    cap_audit.mp_ready_cap_mask);
                eng::log::AppendLinePath(acfg.log_path, pbuf);
                if (!scaps.var_accel) { acfg.fast_variables = false; acfg.fast_save_load = false; acfg.fast_localvar = false; }
                if (!scaps.flag_accel) { acfg.simd_flags = false; }
                if (!scaps.bytecode_effects) { acfg.bytecode_effects = false; acfg.x64_jit = false; acfg.fast_while_loop = false; }
                if (!scaps.bytecode_triggers) { acfg.bytecode_triggers = false; acfg.fast_mod_triggers = false; acfg.fast_event_triggers = false; acfg.fast_native_triggers = false; }
                if (!scaps.parser_accel) { acfg.fast_parser = false; }
                if (!scaps.slab_alloc) { acfg.fast_slab_alloc = false; }
                if (!scaps.rk_accel) { acfg.fast_refresh_knowledge = false; acfg.fast_truce_check = false; acfg.fast_rel_noop = false; acfg.fast_ai_prov_val = false; }
                if (!scaps.mt_custom) { acfg.estate_batch = false; acfg.prov_mod_opt = false; acfg.country_mod_opt = false; }
            }
            if (det.matched_mod_name[0]) {
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, "[Profile] %s | matched=\"%s\" (%s)", chosen_label, det.matched_mod_name, det.reason);
            } else if (det.reason[0]) {
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, "[Profile] %s | %s", chosen_label, det.reason);
            } else {
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE, "[Profile] %s", chosen_label);
            }
            eng::log::AppendLinePath(acfg.log_path, pbuf);
            if (harmony_coexist) {
                _snprintf_s(pbuf, sizeof(pbuf), _TRUNCATE,
                            EU4_PERF_LOG_PREFIX " [HarmonyCoexist] Active (ini=\"%s\"): daily/world-reset bridged by eu4-harmony; conflicting render/thread/parser/rk/zip/slab hooks disabled.",
                            ini);
                eng::log::AppendLinePath(acfg.log_path, pbuf);
            }
        }

        g_active = {};
        perf_hook::InitNearPool(eu4_base);
        perf_hook::BeginHookBatch();

        const bool dis_var = IsSubForceDisabled("var_accel", "script_accel");
        const bool var_ok  = !dis_var && eu4_accel::InitVarAccel(eu4_base, acfg);
        g_active.var_accel = var_ok;

        if (!is_verify) {
            bool daily_tick_ok  = var_ok;
            bool change_tags_ok = var_ok;
            if (!var_ok) {
                char vbuf[256];
                _snprintf_s(vbuf, sizeof(vbuf), _TRUNCATE,
                            EU4_PERF_LOG_PREFIX " [Init] InitVarAccel %s — skipping var/script/mt_custom; continuing independent subsystems!",
                            dis_var ? "force-disabled by override" : "returned false");
                eng::log::AppendLinePath(acfg.log_path, vbuf);

                if (harmony_coexist) {
                    daily_tick_ok = true;
                } else if (eu4::kHookDailyUpdate.rva != 0u && eu4::kHookDailyUpdate.near_len >= 5u &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookDailyUpdate.rva,
                                             eu4::kHookDailyUpdate.prologue, eu4::kHookDailyUpdate.len)) {
                    daily_tick_ok = perf_hook::InstallHookNear5(
                        eu4::kHookDailyUpdate.name,
                        eu4_base + eu4::kHookDailyUpdate.rva,
                        eu4::kHookDailyUpdate.prologue,
                        eu4::kHookDailyUpdate.len,
                        eu4::kHookDailyUpdate.near_len,
                        reinterpret_cast<void*>(&DetourFallbackDailyUpdate),
                        reinterpret_cast<void**>(&g_orig_fallback_daily_update));
                }
                if (eu4::kHookChangeTags.rva != 0u && eu4::kHookChangeTags.near_len >= 5u &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookChangeTags.rva,
                                             eu4::kHookChangeTags.prologue, eu4::kHookChangeTags.len)) {
                    change_tags_ok = perf_hook::InstallHookNear5(
                        eu4::kHookChangeTags.name,
                        eu4_base + eu4::kHookChangeTags.rva,
                        eu4::kHookChangeTags.prologue,
                        eu4::kHookChangeTags.len,
                        eu4::kHookChangeTags.near_len,
                        reinterpret_cast<void*>(&DetourFallbackChangeTags),
                        reinterpret_cast<void**>(&g_orig_fallback_change_tags));
                }
            }

            const bool dis_parser    = harmony_coexist || IsSubForceDisabled("parser", "parser_accel", "startup");
            const bool dis_rk        = harmony_coexist || IsSubForceDisabled("rk", "rk_accel");
            const bool dis_zip       = harmony_coexist || IsSubForceDisabled("zip", "zip_accel");
            const bool dis_mp        = harmony_coexist || IsSubForceDisabled("mp", "mp_transfer");
            const bool dis_frame_gov = harmony_coexist || IsSubForceDisabled("frame_gov", "frame_governor");
            const bool dis_tpool     = harmony_coexist || IsSubForceDisabled("thread_pool", "parallel_pool");
            const bool dis_simcache  = IsSubForceDisabled("sim_cache");
            const bool dis_pathrange = harmony_coexist || IsSubForceDisabled("path_range");
            const bool dis_calcmod   = IsSubForceDisabled("calcmod", "calcmod_accel");
            const bool dis_render    = harmony_coexist || IsSubForceDisabled("render", "render_accel");
            const bool dis_mt        = IsSubForceDisabled("mt_custom");

            if (!dis_parser && acfg.fast_parser) {
                eu4_parser::ParserConfig pcfg{};
                pcfg.fast_lexer      = true;
                pcfg.fast_fixedpoint = true;
                pcfg.fast_vfs_stat   = true;
                pcfg.fast_metascript = true;
                pcfg.verify_parser   = acfg.verify_rk;
                strncpy_s(pcfg.log_path, acfg.log_path, _TRUNCATE);
                g_active.parser_accel = eu4_parser::InitParserAccel(eu4_base, pcfg);
            }

            if (!dis_rk && change_tags_ok &&
                (acfg.fast_refresh_knowledge || acfg.fast_truce_check || acfg.fast_rel_noop || acfg.fast_ai_prov_val)) {
                eu4_rk::RkConfig rk_cfg{};
                rk_cfg.fast_refresh_knowledge = acfg.fast_refresh_knowledge;
                rk_cfg.fast_truce_check       = acfg.fast_truce_check;
                rk_cfg.fast_rel_noop          = acfg.fast_rel_noop;
                rk_cfg.fast_ai_prov_val       = acfg.fast_ai_prov_val;
                rk_cfg.verify_rk              = acfg.verify_rk;
                rk_cfg.log_bench              = acfg.log_bench;
                strncpy_s(rk_cfg.log_path, acfg.log_path, _TRUNCATE);
                g_active.rk_accel = eu4_rk::InitRkAccel(eu4_base, rk_cfg);
            }

            eu4_zip::ZipAccelConfig zcfg{};
            zcfg.enabled          = !dis_zip &&
                                    (GetPrivateProfileIntA("universal", "fast_zip_save", 1, ini) != 0) &&
                                    (!used_dyn_sigs || sig_rep.caps.zip_accel);
            zcfg.parallel_deflate = zcfg.enabled;
            zcfg.fast_inflate     = zcfg.enabled;
            zcfg.max_threads      = GetPrivateProfileIntA("universal", "zip_max_threads", 8, ini);
            strncpy_s(zcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.zip_accel = eu4_zip::InitZipAccel(eu4_base, zcfg);

            const bool want_mp_xfer = !dis_mp &&
                                      (GetPrivateProfileIntA("universal", "fast_mp_transfer", 1, ini) != 0) &&
                                      (!used_dyn_sigs || sig_rep.caps.mp_transfer);
            if (want_mp_xfer) {
                ckit::mp::MpTransferPolicy mp_pol{};
                int s_kb = GetPrivateProfileIntA("mp_transfer", "steam_chunk_kb", 64, ini);
                int n_kb = GetPrivateProfileIntA("mp_transfer", "nakama_chunk_kb", 64, ini);
                int s_w  = GetPrivateProfileIntA("mp_transfer", "steam_window", 10, ini);
                int n_w  = GetPrivateProfileIntA("mp_transfer", "nakama_window", 24, ini);
                int t_s  = GetPrivateProfileIntA("mp_transfer", "timeout_sec", 3, ini);
                int hj_z = GetPrivateProfileIntA("mp_transfer", "compress_hotjoin", 1, ini);
                int hj_l = GetPrivateProfileIntA("mp_transfer", "hotjoin_zip_level", 3, ini);
                int hj_t = GetPrivateProfileIntA("mp_transfer", "hotjoin_zip_threads", zcfg.max_threads > 0 ? zcfg.max_threads : 8, ini);
                if (s_kb < 32) s_kb = 32; else if (s_kb > 256) s_kb = 256; // <=256KB prevents _alloca stack overflow
                if (n_kb < 32) n_kb = 32; else if (n_kb > 256) n_kb = 256;
                if (s_w < 1) s_w = 1; else if (s_w > 16) s_w = 16;
                if (n_w < 1) n_w = 1; else if (n_w > 32) n_w = 32;
                if (t_s < 2) t_s = 2; else if (t_s > 30) t_s = 30;
                if (hj_l < 1) hj_l = 1; else if (hj_l > 9) hj_l = 9;
                if (hj_t < 1) hj_t = 1; else if (hj_t > 16) hj_t = 16;
                mp_pol.steam_chunk_bytes      = static_cast<uint32_t>(s_kb) * 1024u;
                mp_pol.nakama_chunk_bytes     = static_cast<uint32_t>(n_kb) * 1024u;
                mp_pol.steam_max_window       = static_cast<uint32_t>(s_w);
                mp_pol.nakama_max_window      = static_cast<uint32_t>(n_w);
                mp_pol.retransmit_timeout_sec = static_cast<double>(t_s);
                mp_pol.compress_hotjoin       = (hj_z != 0);
                mp_pol.hotjoin_zip_level      = hj_l;
                mp_pol.hotjoin_zip_threads    = hj_t;
                g_active.mp_transfer = eu4_mp::InitMpTransferAccel(eu4_base, acfg.log_path, mp_pol);
            }

            eu4_frame::FrameGovernorConfig fcfg{};
            const bool fg_ok           = !dis_frame_gov && (!used_dyn_sigs || sig_rep.caps.frame_governor);
            const bool dec_ok          = fg_ok && (!used_dyn_sigs || sig_rep.caps.speed5_decouple);
            fcfg.speed5_governor       = fg_ok && (GetPrivateProfileIntA("universal", "speed5_frame_governor", 1, ini) != 0);
            fcfg.unthrottle_background = fg_ok && (GetPrivateProfileIntA("universal", "unthrottle_background", 1, ini) != 0);
            fcfg.fg_speed5_decouple    = dec_ok && (GetPrivateProfileIntA("universal", "fg_speed5_decouple", 1, ini) != 0);
            fcfg.fg_speed5_render_ms   = static_cast<double>(GetPrivateProfileIntA("universal", "fg_speed5_render_ms", 33, ini));
            fcfg.fg_idle_grace_ms      = static_cast<uint32_t>(GetPrivateProfileIntA("universal", "fg_idle_grace_ms", 400, ini));
            fcfg.speed5_multi_tick     = dec_ok && (GetPrivateProfileIntA("universal", "speed5_multi_tick", 0, ini) != 0);
            fcfg.speed5_max_batch      = GetPrivateProfileIntA("universal", "speed5_max_batch", 3, ini);
            fcfg.enabled               = fcfg.speed5_governor || fcfg.unthrottle_background ||
                                         fcfg.fg_speed5_decouple || fcfg.speed5_multi_tick;
            fcfg.speed5_yield_ms       = static_cast<double>(GetPrivateProfileIntA("universal", "speed5_yield_ms", 25, ini));
            strncpy_s(fcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.frame_gov = eu4_frame::InitFrameGovernor(eu4_base, fcfg);

            eu4_parpool::ThreadPoolAccelConfig tpcfg{};
            const bool tp_ok               = !dis_tpool && (!used_dyn_sigs || sig_rep.caps.v4_parallel_pool);
            tpcfg.fix_main_thread_affinity = tp_ok && (GetPrivateProfileIntA("universal", "fix_main_thread_affinity", 1, ini) != 0);
            tpcfg.hard_pin_perf_cores      = (GetPrivateProfileIntA("universal", "hard_pin_perf_cores", 1, ini) != 0);
            tpcfg.parallel_for_accel       = tp_ok && (GetPrivateProfileIntA("universal", "fast_thread_pool", 1, ini) != 0);
            tpcfg.cap_native_pools         = tp_ok && (GetPrivateProfileIntA("universal", "cap_native_pools", 1, ini) != 0);
            tpcfg.max_threads              = GetPrivateProfileIntA("universal", "parfor_max_threads", 0, ini);
            tpcfg.single_thread_verify     = (GetPrivateProfileIntA("universal", "parfor_single_thread_verify", 0, ini) != 0);
            tpcfg.enabled                  = tpcfg.fix_main_thread_affinity || tpcfg.parallel_for_accel || tpcfg.cap_native_pools;
            tpcfg.log_bench                = acfg.log_bench;
            strncpy_s(tpcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.thread_pool = eu4_parpool::InitThreadPoolAccel(eu4_base, tpcfg);

            eu4_simcache::SimCacheConfig scfg{};
            const bool sc_ok = !dis_simcache && daily_tick_ok && change_tags_ok &&
                               (!used_dyn_sigs || sig_rep.caps.sim_cache);
            const bool v4_dm_ok = (!used_dyn_sigs || sig_rep.caps.v4_daily_monthly);
            scfg.harmony_coexist     = harmony_coexist;
            scfg.v4_daily_monthly    = v4_dm_ok;
            scfg.rel_strength_cache  = sc_ok && (GetPrivateProfileIntA("universal", "fast_rel_strength_cache", 1, ini) != 0);
            scfg.prov_dev_dbsp_cache = sc_ok && (GetPrivateProfileIntA("universal", "fast_prov_dev_cache", 1, ini) != 0);
            scfg.mil_access_cache    = !harmony_coexist && sc_ok && (GetPrivateProfileIntA("universal", "fast_mil_access_cache", 1, ini) != 0);
            scfg.fort_level_cache    = sc_ok && (GetPrivateProfileIntA("universal", "fast_fort_level_cache", 1, ini) != 0);
            scfg.winter_cache        = sc_ok && (GetPrivateProfileIntA("universal", "fast_winter_cache", 1, ini) != 0);
            scfg.prov_prune_cache    = sc_ok && (GetPrivateProfileIntA("universal", "fast_prov_prune_cache", 1, ini) != 0);
            scfg.trade_route_clear   = !harmony_coexist && sc_ok && var_ok && (GetPrivateProfileIntA("universal", "fast_trade_route_clear", 1, ini) != 0);
            scfg.border_dist_fast    = !harmony_coexist && sc_ok && (GetPrivateProfileIntA("universal", "fast_border_dist", 1, ini) != 0);
            scfg.rebel_fac_hoist     = sc_ok && (GetPrivateProfileIntA("universal", "fast_rebel_fac_hoist", 1, ini) != 0);
            scfg.trade_power_cache   = !harmony_coexist && sc_ok && v4_dm_ok &&
                                       (GetPrivateProfileIntA("universal", "fast_trade_power_cache", 1, ini) != 0);
            scfg.enabled             = scfg.rel_strength_cache || scfg.prov_dev_dbsp_cache || scfg.mil_access_cache ||
                                       scfg.fort_level_cache || scfg.winter_cache || scfg.prov_prune_cache ||
                                       scfg.trade_route_clear || scfg.border_dist_fast || scfg.rebel_fac_hoist ||
                                       scfg.trade_power_cache;
            scfg.verify_mode         = acfg.verify_rk;
            scfg.log_bench           = acfg.log_bench;
            strncpy_s(scfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.sim_cache = eu4_simcache::InitSimCache(eu4_base, scfg);

            eu4_pathrange::PathRangeConfig prcfg{};
            const bool pr_cap_ok = !dis_pathrange && (!used_dyn_sigs || sig_rep.caps.path_range);
            const bool pr_on     = pr_cap_ok && (GetPrivateProfileIntA("universal", "fast_path_range", 1, ini) != 0);
            prcfg.enabled            = pr_on;
            prcfg.range_witness      = pr_on;
            prcfg.port_table_hoist   = pr_on;
            prcfg.army_search_memo   = pr_on;
            prcfg.rough_travel_isqrt = pr_on;
            prcfg.ets_teb_fastpath   = pr_on;
            prcfg.verify_mode        = acfg.verify_rk;
            prcfg.log_bench          = acfg.log_bench;
            strncpy_s(prcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.path_range = eu4_pathrange::InitPathRangeAccel(eu4_base, prcfg);

            const bool legacy_deep_probes = (GetPrivateProfileIntA("accel", "deep_probes", 0, ini) != 0);
            eu4_calcmod::CalcModAccelConfig cmcfg{};
            const bool fast_cm_slots = !dis_calcmod && daily_tick_ok &&
                                       (GetPrivateProfileIntA("universal", "fast_calcmod_slots", 1, ini) != 0) &&
                                       (!used_dyn_sigs || sig_rep.caps.calcmod_accel);
            cmcfg.v4_daily_monthly = v4_dm_ok;
            cmcfg.fast_slot4_ai  = fast_cm_slots;
            cmcfg.fast_slot7_ai  = fast_cm_slots;
            cmcfg.fast_slot17    = fast_cm_slots;
            cmcfg.fast_slot18_ai = fast_cm_slots;
            cmcfg.fast_slot28_ai = fast_cm_slots;
            cmcfg.fast_slot38    = fast_cm_slots;
            cmcfg.fast_slot48_ai = fast_cm_slots;
            cmcfg.fast_slot80    = fast_cm_slots;
            cmcfg.fast_slot82_ai = fast_cm_slots;
            cmcfg.fast_slot111   = fast_cm_slots;
            cmcfg.enabled        = fast_cm_slots;
            cmcfg.verify_mode    = acfg.verify_rk;
            cmcfg.log_bench      = acfg.log_bench;
            strncpy_s(cmcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.calcmod = eu4_calcmod::InitCalcModAccel(eu4_base, cmcfg);

            eu4_render::RenderAccelConfig rcfg{};
            const bool ren_ok        = !dis_render && (!used_dyn_sigs || sig_rep.caps.render_accel);
            rcfg.d3d9_state_dedup    = ren_ok && (GetPrivateProfileIntA("universal", "fast_d3d9_state_dedup", 1, ini) != 0);
            rcfg.outliner_throttle   = ren_ok && (GetPrivateProfileIntA("universal", "fast_outliner_throttle", 1, ini) != 0);
            rcfg.disable_vsync_stall = ren_ok && (GetPrivateProfileIntA("universal", "disable_vsync_stall", 0, ini) != 0);
            rcfg.gov_mech_guard      = !dis_render && (!used_dyn_sigs || sig_rep.caps.gov_mech_guard);
            rcfg.diplo_uaf_guard     = ren_ok;
            rcfg.enabled             = rcfg.d3d9_state_dedup || rcfg.outliner_throttle || rcfg.disable_vsync_stall ||
                                       rcfg.gov_mech_guard || rcfg.diplo_uaf_guard;
            strncpy_s(rcfg.log_path, acfg.log_path, _TRUNCATE);
            g_active.render = eu4_render::InitRenderAccel(eu4_base, rcfg);

            if (legacy_deep_probes) {
                eng::log::AppendLinePath(acfg.log_path, EU4_PERF_LOG_PREFIX " [Diag] deep_probes is not available in this build.");
            }

            {
                char sbuf[320];
                bool has_d3d9   = (GetModuleHandleA("d3d9.dll") != nullptr);
                bool has_dxgi   = (GetModuleHandleA("dxgi.dll") != nullptr);
                bool has_dinput = (GetModuleHandleA("dinput8.dll") != nullptr);
                _snprintf_s(sbuf, sizeof(sbuf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [SelfCheck] Coexist: d3d9=%d dxgi=%d dinput8=%d | VarAccel=%d EventKSWI=%d SimCache(Rel=%d,Dev=%d,Mil=%d,Fort=%d) CalcMod=%d Render=%d Zip=%d MpXfer=%d FrameGov=%d",
                    has_d3d9 ? 1 : 0, has_dxgi ? 1 : 0, has_dinput ? 1 : 0,
                    var_ok ? 1 : 0,
                    (var_ok && acfg.fast_event_triggers) ? 1 : 0,
                    scfg.rel_strength_cache ? 1 : 0, scfg.prov_dev_dbsp_cache ? 1 : 0,
                    scfg.mil_access_cache ? 1 : 0, scfg.fort_level_cache ? 1 : 0,
                    cmcfg.enabled ? 1 : 0, rcfg.enabled ? 1 : 0,
                    zcfg.enabled ? 1 : 0, g_active.mp_transfer ? 1 : 0, fcfg.enabled ? 1 : 0);
                eng::log::AppendLinePath(acfg.log_path, sbuf);
            }

            if (var_ok && !dis_mt) {
                mt_custom::MtCustomConfig mcfg{};
                const bool mt_cap_ok = (!used_dyn_sigs || (sig_rep.caps.mt_custom && sig_rep.caps.bytecode_effects));
                if (use_custom) {
                    mcfg.enabled        = mt_cap_ok && acfg.fast_variables && (GetPrivateProfileIntA("mt_custom", "enabled", 1, ini) != 0);
                    mcfg.loop_prefilter = (GetPrivateProfileIntA("mt_custom", "loop_prefilter", 1, ini) != 0);
                    mcfg.log_loop_stats = (GetPrivateProfileIntA("mt_custom", "log_loop_stats", 0, ini) != 0);
                } else {
                    mcfg.enabled        = mt_cap_ok && enable_heavy_script;
                    mcfg.loop_prefilter = enable_heavy_script;
                    mcfg.log_loop_stats = acfg.log_bench && enable_heavy_script;
                }
                _snprintf_s(mcfg.stats_path, sizeof(mcfg.stats_path), _TRUNCATE, "%seu4_perf_mt_custom.txt", dir);
                g_active.mt_custom = mt_custom::InitMtCustom(eu4_base, mcfg);
            }
        }

        perf_hook::EndHookBatch();

        if (!is_verify) {
            const bool dis_slab = IsSubForceDisabled("slab", "slab_alloc");
            const bool dis_xray = IsSubForceDisabled("deep_xray");
            if (!dis_slab && acfg.fast_slab_alloc) {
                if (engine_core::TryEnableLockMemoryPrivilege()) {
                    mi_option_set(mi_option_allow_large_os_pages, 1);
                }
                eng::slab::SlabBinding sb{};
                sb.host_base            = eu4_base;
                sb.host_name            = "eu4.exe";
                sb.log_tag              = EU4_PERF_VERSION_TAG;
                sb.rva_crt_heap_ptr     = eu4::RVA_g_CrtHeap;
                sb.rva_iat_heap_alloc   = eu4::RVA_Iat_HeapAlloc;
                sb.rva_iat_heap_free    = eu4::RVA_Iat_HeapFree;
                sb.rva_iat_heap_realloc = eu4::RVA_Iat_HeapReAlloc;
                sb.rva_iat_heap_size    = eu4::RVA_Iat_HeapSize;
                g_active.slab_alloc = eng::slab::InitSlabAllocator(sb, acfg.log_path);
            }
            if (var_ok && !dis_xray && acfg.deep_xray) {
                g_active.deep_xray = eu4_xray::InitDeepXRay(eu4_base, acfg.xray_path, acfg.log_path, eu4_accel::GetQpcToMs());
            }
            if (legacy_startup_xray) {
                eng::log::AppendLinePath(acfg.log_path, EU4_PERF_LOG_PREFIX " [Diag] startup_xray is not available in this build.");
            }
        }
        eng::log::FlushAll();
    }
}

void ShutdownPlugin(bool process_terminating) {
    if (!g_initialized) return;
    if (process_terminating) {
        eng::log::NotifyProcessTerminating();
    }

    if (g_run_mode == RunMode::Verify || g_run_mode == RunMode::Accel) {
        if (g_active.var_accel)   eu4_accel::FlushAccelSummary();
        if (g_active.deep_xray)   eu4_xray::WriteDeepXRayReport();

        if (!process_terminating) {
            if (g_active.deep_xray)    eu4_xray::PreUnhookDeepXRay(false);
            if (g_active.slab_alloc)   eng::slab::ShutdownSlabAllocator();
            if (g_active.render)       eu4_render::PreUnhookRenderAccel(false);
            if (g_active.thread_pool)  eu4_parpool::PreUnhookThreadPoolAccel(false);
            if (g_active.parser_accel) eu4_parser::PreUnhookParserAccel(false);
            perf_hook::UninstallAllHooks();

            Sleep(20);
        }

        if (g_active.deep_xray)    eu4_xray::ShutdownDeepXRay(process_terminating);
        if (g_active.slab_alloc)   eng::slab::ShutdownSlabAllocator();
        if (g_active.mt_custom)    mt_custom::ShutdownMtCustom();
        if (g_active.render)       eu4_render::ShutdownRenderAccel(process_terminating);
        if (g_active.calcmod)      eu4_calcmod::ShutdownCalcModAccel(process_terminating);
        if (g_active.path_range)   eu4_pathrange::ShutdownPathRangeAccel(process_terminating);
        if (g_active.sim_cache)    eu4_simcache::ShutdownSimCache(process_terminating);
        if (g_active.thread_pool || eu4_parpool::IsSharedSimPoolInitialized()) {
            eu4_parpool::ShutdownThreadPoolAccel(process_terminating);
        }
        if (g_active.frame_gov)    eu4_frame::ShutdownFrameGovernor(process_terminating);
        if (g_active.mp_transfer)  eu4_mp::ShutdownMpTransferAccel(process_terminating);
        if (g_active.zip_accel)    eu4_zip::ShutdownZipAccel(process_terminating);
        if (g_active.rk_accel)     eu4_rk::ShutdownRkAccel();
        if (g_active.parser_accel) eu4_parser::ShutdownParserAccel(process_terminating);
        if (g_active.var_accel)    eu4_accel::ShutdownVarAccel(process_terminating);
    }

    eng::compat::ShutdownCompatShield(process_terminating);
    eng::log::ShutdownAsyncLogger(process_terminating);
    g_active = {};
    g_initialized = false;
    g_harmony_coexist = false;
}

}

extern "C" {

__declspec(dllexport) int eu4_perf_init_for_harmony(uintptr_t eu4_base, const char* ini_path_utf8) {
    if (!g_self_module) return 0;
    uintptr_t self_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    if (eu4_base != 0 && self_base != 0 && eu4_base != self_base) {
        return 0;
    }
    InitPlugin(g_self_module, true, ini_path_utf8);
    return (g_initialized && (g_active.var_accel || g_active.sim_cache || g_active.calcmod)) ? 1 : 0;
}

__declspec(dllexport) void eu4_perf_on_daily_begin(uint64_t world_ptr) {
    if (!g_initialized || !g_harmony_coexist) return;
    if (g_active.var_accel) {
        eu4_accel::OnHarmonyDailyUpdateBegin(world_ptr);
        return;
    }
    eu4_simcache::PollWorldInstanceChange(static_cast<uintptr_t>(world_ptr));
    eu4_simcache::InvalidateSimCachesGlobal();
    eu4_calcmod::NotifyCalcModDayTick();
}

__declspec(dllexport) void eu4_perf_on_daily_end(uint64_t world_ptr) {
    if (!g_initialized || !g_harmony_coexist) return;
    if (g_active.var_accel) {
        eu4_accel::OnHarmonyDailyUpdateEnd(world_ptr);
    }
}

__declspec(dllexport) void eu4_perf_on_world_reset() {
    if (!g_initialized || !g_harmony_coexist) return;
    if (g_active.var_accel) {
        eu4_accel::OnHarmonyWorldReset();
    }
    eu4_simcache::InvalidateSimCachesGlobal();
    eu4_simcache::NotifySessionReset();
}

__declspec(dllexport) void eu4_perf_shutdown(int process_terminating) {
    ShutdownPlugin(process_terminating != 0);
}

}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_self_module = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        if (!IsHarmonyCoexistEnvSet()) {
            InitPlugin(hinstDLL, false, nullptr);
        }
    } else if (fdwReason == DLL_PROCESS_DETACH) {
        ShutdownPlugin(lpvReserved != nullptr);
    }
    return TRUE;
}
