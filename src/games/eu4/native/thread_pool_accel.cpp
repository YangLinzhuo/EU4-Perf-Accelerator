#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "thread_pool_accel.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "os_tune.h"
#include "par_pool.h"
#include "async_log.h"

#include <atomic>
#include <cstdio>

namespace eu4_parpool {

namespace {

using FnThreadPoolInit   = void(__fastcall*)(void* self, int32_t num_threads);
using FnThreadPoolWorker = uint32_t(__fastcall*)(void* worker_ctx);
using FnParallelFor      = void(__fastcall*)(void* self, int32_t unused_edx, int32_t start, int32_t count, void* fn_body, void* fn_done);
using FnParallelWait2    = void(__fastcall*)(void* self);

ThreadPoolAccelConfig g_cfg{};
uintptr_t             g_eu4_base = 0;

FnThreadPoolInit   g_orig_tp_init        = nullptr;
FnThreadPoolWorker g_orig_tp_worker      = nullptr;
FnParallelFor      g_orig_parallel_for   = nullptr;
FnParallelWait2    g_orig_parallel_wait2 = nullptr;

bool g_tp_init_hooked   = false;
bool g_tp_worker_hooked = false;
bool g_parfor_hooked    = false;
bool g_parwait2_hooked  = false;
bool g_apprun_fixed     = false;

constexpr uint32_t kGateShutdown = 0x80000000u;
std::atomic<uint32_t> g_parfor_gate{kGateShutdown};
std::atomic<bool>     g_main_steered_once{false};

eng::par::DeterministicPool g_pool;
std::atomic<uint32_t>       g_pool_cfg_state{0u};

std::atomic<uint64_t> g_parfor_fast_calls{0};
std::atomic<uint64_t> g_parfor_inline_calls{0};
std::atomic<uint64_t> g_parfor_fallback_calls{0};
std::atomic<uint64_t> g_parfor_total_iters{0};
std::atomic<uint64_t> g_parwait2_fast_skips{0};
std::atomic<uint64_t> g_native_pool_caps{0};
std::atomic<uint64_t> g_lowprio_e_steers{0};

thread_local bool t_in_eu4_parfor = false;

struct ScopedGateGuard {
    ~ScopedGateGuard() noexcept {
        g_parfor_gate.fetch_sub(1u, std::memory_order_release);
    }
    ScopedGateGuard() = default;
    ScopedGateGuard(const ScopedGateGuard&) = delete;
    ScopedGateGuard& operator=(const ScopedGateGuard&) = delete;
};

inline bool TryEnterParForGate() noexcept {
    uint32_t cur = g_parfor_gate.load(std::memory_order_acquire);
    for (;;) {
        if ((cur & kGateShutdown) != 0u) return false;
        if (g_parfor_gate.compare_exchange_weak(
                cur, cur + 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
}

void __fastcall Hook_ThreadPoolInit(void* self, int32_t num_threads) {
    if (g_cfg.cap_native_pools && num_threads > 0) {
        const auto& topo = eng::os::GetTopologyInfo();
        uint32_t perf_cores = (eng::os::IsAsymmetricTopology() && topo.perf_cpu_set_count > 0)
            ? topo.perf_cpu_set_count
            : topo.logical_cpus;
        int32_t cap = static_cast<int32_t>(perf_cores);
        if (cap < 4) cap = 4;
        if ((g_parfor_gate.load(std::memory_order_relaxed) & kGateShutdown) == 0u) {
            if (cap > 8) cap = 8;
        } else {
            if (cap > 12) cap = 12;
        }
        if (num_threads > cap) {
            num_threads = cap;
            g_native_pool_caps.fetch_add(1u, std::memory_order_relaxed);
        }
    }
    g_orig_tp_init(self, num_threads);
}

uint32_t __fastcall Hook_ThreadPoolWorker(void* worker_ctx) {
    if (worker_ctx && g_eu4_base != 0 && eu4::RVA_g_ThreadPoolLowPrio != 0) {
        const uintptr_t low_prio_addr = g_eu4_base + eu4::RVA_g_ThreadPoolLowPrio;
        const uintptr_t pool_ptr = *reinterpret_cast<const uintptr_t*>(worker_ctx);
        if (pool_ptr == low_prio_addr || reinterpret_cast<uintptr_t>(worker_ctx) == low_prio_addr) {
            eng::os::SteerBackgroundThreadToEfficiencyCores();
            g_lowprio_e_steers.fetch_add(1u, std::memory_order_relaxed);
        }
    }
    return g_orig_tp_worker(worker_ctx);
}

void __fastcall Hook_ParallelFor(void* self, int32_t unused_edx, int32_t start, int32_t count, void* fn_body, void* fn_done) {
    const int64_t end64 = static_cast<int64_t>(start) + static_cast<int64_t>(count);
    const bool eligible =
        g_cfg.parallel_for_accel &&
        !t_in_eu4_parfor &&
        self != nullptr &&
        fn_body != nullptr &&
        count > 0 &&
        end64 <= 0x7FFFFFFFLL &&
        (*reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(self) + 0x20) == 2) &&
        (*reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(self) + 0x10) == nullptr) &&
        (*reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(fn_body) + 0x38) != nullptr) &&
        (fn_done == nullptr ||
         *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(fn_done) + 0x38) == nullptr);

    if (!eligible || !TryEnterParForGate()) {
        g_parfor_fallback_calls.fetch_add(1u, std::memory_order_relaxed);
        g_orig_parallel_for(self, unused_edx, start, count, fn_body, fn_done);
        return;
    }

    ScopedGateGuard gate_guard;

    if (g_cfg.fix_main_thread_affinity && !g_main_steered_once.load(std::memory_order_relaxed)) {
        if (!g_main_steered_once.exchange(true, std::memory_order_relaxed)) {
            eng::os::SteerSimThreadToPerfCores(g_cfg.hard_pin_perf_cores);
        }
    }

    void* const impl = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(fn_body) + 0x38);
    void* const* vtbl = *reinterpret_cast<void* const* const*>(impl);
    const auto do_call = reinterpret_cast<eng::par::MsvcDoCallFn>(vtbl[2]);

    eng::par::DispatchResult res{};
    {
        eu4::ScopedBoolGuard reent_guard(t_in_eu4_parfor);
        res = g_pool.DispatchMsvcDoCall(start, count, impl, do_call);
    }

    if (res == eng::par::DispatchResult::Busy) {
        g_parfor_fallback_calls.fetch_add(1u, std::memory_order_relaxed);
        g_orig_parallel_for(self, unused_edx, start, count, fn_body, fn_done);
        return;
    }

    if (res == eng::par::DispatchResult::Inline) {
        g_parfor_inline_calls.fetch_add(1u, std::memory_order_relaxed);
    } else {
        g_parfor_fast_calls.fetch_add(1u, std::memory_order_relaxed);
    }
    g_parfor_total_iters.fetch_add(static_cast<uint64_t>(count), std::memory_order_relaxed);
}

void __fastcall Hook_ParallelWait2(void* self) {
    if (!self || *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(self) + 0x10) == nullptr) {
        g_parwait2_fast_skips.fetch_add(1u, std::memory_order_relaxed);
        return;
    }
    g_orig_parallel_wait2(self);
}

void LogSummaryStats() {
    if (!g_cfg.log_path[0]) return;
    char buf[448];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE,
        EU4_PERF_LOG_PREFIX " [ThreadPoolAccel] Summary: fast=%llu inline=%llu fallback=%llu iters=%llu wait2_skips=%llu native_caps=%llu lowprio_e=%llu workers=%u wait_api=%s",
        static_cast<unsigned long long>(g_parfor_fast_calls.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_parfor_inline_calls.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_parfor_fallback_calls.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_parfor_total_iters.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_parwait2_fast_skips.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_native_pool_caps.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(g_lowprio_e_steers.load(std::memory_order_relaxed)),
        g_pool.ActiveWorkers(),
        g_pool.UsingWaitOnAddress() ? "WaitOnAddress" : "SRW+CV");
    eng::log::AppendLinePath(g_cfg.log_path, buf);
}

}

bool InitThreadPoolAccel(uintptr_t eu4_base, const ThreadPoolAccelConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    g_parfor_gate.store(kGateShutdown, std::memory_order_relaxed);
    g_main_steered_once.store(false, std::memory_order_relaxed);

    if (!cfg.enabled || eu4_base == 0) {
        return false;
    }

    eng::os::InitOsTune();

    eng::par::PoolConfig pcfg{};
    pcfg.max_threads         = cfg.max_threads;
    pcfg.hard_pin_perf_cores = cfg.hard_pin_perf_cores;
    pcfg.single_thread_mode  = cfg.single_thread_verify;
    pcfg.spin_window_us      = 150u;
    pcfg.inline_threshold    = 16u;
    g_pool.Configure(pcfg);
    g_pool_cfg_state.store(2u, std::memory_order_release);

    if (cfg.fix_main_thread_affinity) {
        g_apprun_fixed = eng::os::PatchAppRunAffinityCall(eu4_base, eu4::RVA_AppRun_SetAffinityCall);
        eng::os::SteerSimThreadToPerfCores(cfg.hard_pin_perf_cores);
    }

    if (cfg.cap_native_pools) {
        g_tp_init_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookThreadPoolInit, &Hook_ThreadPoolInit, &g_orig_tp_init);
        g_tp_worker_hooked = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookThreadPoolWorker, &Hook_ThreadPoolWorker, &g_orig_tp_worker);
    }

    if (cfg.parallel_for_accel &&
        eu4::kHookParallelWait2.rva && eu4::kHookParallelWait2.near_len >= 5u &&
        eu4::kHookParallelFor.rva && eu4::kHookParallelFor.near_len >= 5u) {
        perf_hook::PatchTransaction txn(false);
        const bool h1 = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookParallelWait2, &Hook_ParallelWait2, &g_orig_parallel_wait2);
        const bool h2 = h1 && eu4::InstallNear5Typed(
            eu4_base, eu4::kHookParallelFor, &Hook_ParallelFor, &g_orig_parallel_for);
        if (h1 && h2) {
            txn.Commit();
            g_parwait2_hooked = true;
            g_parfor_hooked   = true;
            g_parfor_gate.store(0u, std::memory_order_release);
        }
    }

    const bool parfor_active = ((g_parfor_gate.load(std::memory_order_relaxed) & kGateShutdown) == 0u);
    if (g_cfg.log_path[0]) {
        const uint32_t target_w = g_pool.ComputeTargetWorkerCount();
        char buf[448];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            EU4_PERF_LOG_PREFIX " [ThreadPoolAccel] AppRunFix=%s (HardPin=%d PerfMask=0x%llX) | ParFor=%s (Wait2=%s, TargetThreads=%u, VerifySerial=%d) | NativeCap=%s (WorkerE=%s)",
            g_apprun_fixed ? "OK" : (cfg.fix_main_thread_affinity ? "SKIP" : "OFF"),
            cfg.hard_pin_perf_cores ? 1 : 0,
            static_cast<unsigned long long>(eng::os::GetPerfAffinityMask()),
            parfor_active ? "OK" : "OFF",
            g_parwait2_hooked ? "OK" : "OFF",
            target_w + 1u,
            cfg.single_thread_verify ? 1 : 0,
            g_tp_init_hooked ? "OK" : "OFF",
            g_tp_worker_hooked ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }

    return g_apprun_fixed || g_tp_init_hooked || g_tp_worker_hooked || parfor_active;
}

void PreUnhookThreadPoolAccel(bool process_terminating) {
    g_parfor_gate.fetch_or(kGateShutdown, std::memory_order_acq_rel);
    if (!process_terminating && g_apprun_fixed) {
        eng::os::RestoreAppRunAffinityCall();
        g_apprun_fixed = false;
    }
}

void ShutdownThreadPoolAccel(bool process_terminating) {
    PreUnhookThreadPoolAccel(process_terminating);

    if (g_cfg.log_bench &&
        (g_parfor_fast_calls.load(std::memory_order_relaxed) > 0 ||
         g_parfor_inline_calls.load(std::memory_order_relaxed) > 0 ||
         g_native_pool_caps.load(std::memory_order_relaxed) > 0)) {
        LogSummaryStats();
    }

    if (process_terminating) {
        g_pool.Shutdown(true);
        return;
    }

    for (uint32_t ms = 0u; ms < 2000u && (g_parfor_gate.load(std::memory_order_acquire) & ~kGateShutdown) != 0u; ++ms) {
        Sleep(1);
    }

    g_pool.Shutdown(false);

    if (g_apprun_fixed) {
        eng::os::RestoreAppRunAffinityCall();
        g_apprun_fixed = false;
    }

    g_tp_init_hooked   = false;
    g_tp_worker_hooked = false;
    g_parfor_hooked    = false;
    g_parwait2_hooked  = false;
}

ThreadPoolAccelStats GetThreadPoolAccelStats() {
    ThreadPoolAccelStats s{};
    s.parfor_fast_calls     = g_parfor_fast_calls.load(std::memory_order_relaxed);
    s.parfor_inline_calls   = g_parfor_inline_calls.load(std::memory_order_relaxed);
    s.parfor_fallback_calls = g_parfor_fallback_calls.load(std::memory_order_relaxed);
    s.parfor_total_iters    = g_parfor_total_iters.load(std::memory_order_relaxed);
    s.parwait2_fast_skips   = g_parwait2_fast_skips.load(std::memory_order_relaxed);
    s.native_pool_caps      = g_native_pool_caps.load(std::memory_order_relaxed);
    s.lowprio_e_steers      = g_lowprio_e_steers.load(std::memory_order_relaxed);
    s.active_workers        = g_pool.ActiveWorkers();
    s.apprun_affinity_fixed = g_apprun_fixed;
    s.using_wait_on_address = g_pool.UsingWaitOnAddress();
    return s;
}

eng::par::DeterministicPool& GetSharedSimPool() {
    if (g_pool_cfg_state.load(std::memory_order_acquire) != 2u) {
        uint32_t exp = 0u;
        if (g_pool_cfg_state.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
            eng::os::InitOsTune();
            eng::par::PoolConfig pcfg{};
            pcfg.max_threads         = 0;
            pcfg.hard_pin_perf_cores = false;
            pcfg.single_thread_mode  = false;
            pcfg.spin_window_us      = 150u;
            pcfg.inline_threshold    = 16u;
            g_pool.Configure(pcfg);
            g_pool_cfg_state.store(2u, std::memory_order_release);
        } else {
            while (g_pool_cfg_state.load(std::memory_order_acquire) == 1u) {
                YieldProcessor();
            }
        }
    }
    return g_pool;
}

bool IsSharedSimPoolInitialized() {
    return g_pool_cfg_state.load(std::memory_order_acquire) == 2u;
}

}
