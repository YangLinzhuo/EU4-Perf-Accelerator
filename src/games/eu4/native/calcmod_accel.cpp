#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include "calcmod_accel.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "sim_cache.h"
#include "async_log.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

namespace eu4_calcmod {

namespace {

struct SModContext {
    uint8_t* mod_data;
    uint8_t* country;
    uint8_t* mod_db;
};

using FnSlot        = void(__fastcall*)(SModContext* ctx);
using FnCModAdd     = void(__fastcall*)(void* dst_mod, const void* src_mod);
using FnGetInfScale = int32_t*(__fastcall*)(const void* estate, int32_t* out, const void* country_mod, const int32_t* zero_ptr);
using FnGetInf      = int32_t*(__fastcall*)(const void* estate, int32_t* out, const void* country_mod);
using FnIsModHidden = uint8_t(__fastcall*)(const void* mod_type_entry, uint64_t country_tag);
using FnScopeCtor   = void(__fastcall*)(void* scope, uint64_t tag, uint64_t r8, uint64_t r9);
using FnScopeDtor   = void(__fastcall*)(void* scope);
using FnTrigEval       = uint8_t(__fastcall*)(void* trig, void* scope);
using FnIsModDlcDis    = uint8_t(__fastcall*)(const void* mod);
using FnGetTradeGoodDb = void*(__fastcall*)();
using FnTradeGoodChk   = uint8_t(__fastcall*)(const void* good);
using FnGetProfMgr     = void*(__fastcall*)();
using FnGetTechMgr     = void*(__fastcall*)();
using FnGetDateYear    = int32_t(__fastcall*)(const void* date_ptr);
using FnSmallArrResize = void(__fastcall*)(void* small_arr, int32_t new_size, const void* fill_val);

constexpr uint32_t kNumSlots = 120;
constexpr int32_t  kMaxModId = 0x286;

CalcModAccelConfig g_cfg{};
uintptr_t          g_eu4_base = 0;
bool               g_dispatcher_installed = false;

FnSlot   g_orig_slots[kNumSlots]{};
FnSlot   g_active_slots[kNumSlots]{};

// Read-hot daily epoch isolated onto its own 64B cache line (written once/day, read on every CalcMod call).
alignas(64) std::atomic<uint32_t> g_day_epoch{1};

// Write-hot telemetry counters isolated from read-mostly state.
alignas(64) std::atomic<uint64_t> g_pass2_calls{0};
std::atomic<uint64_t> g_slot4_fast{0};
std::atomic<uint64_t> g_slot7_fast{0};
std::atomic<uint64_t> g_slot17_fast{0};
std::atomic<uint64_t> g_slot18_fast{0};
std::atomic<uint64_t> g_slot28_fast{0};
std::atomic<uint64_t> g_slot38_fast{0};
std::atomic<uint64_t> g_slot38_atwar{0};
alignas(64) std::atomic<uint64_t> g_slot48_fast{0};
std::atomic<uint64_t> g_slot80_fast{0};
std::atomic<uint64_t> g_slot82_fast{0};
std::atomic<uint64_t> g_slot111_fast{0};
std::atomic<uint64_t> g_slot18_hidden_hits{0};
std::atomic<uint64_t> g_wn_s27_skips{0};
std::atomic<uint64_t> g_verify_mismatches{0};
std::atomic<uint32_t> g_verify_logged{0};

#define CM_HOT_INC(atom_var) do { \
    if (g_cfg.log_bench) { \
        thread_local uint32_t tl_cm_ = 0; \
        if ((++tl_cm_ & 63u) == 0u) (atom_var).fetch_add(64u, std::memory_order_relaxed); \
    } \
} while (0)

// Thread-local per-(session, day) 22-DLC disabled modifier kind bitmask (for Slot 17 0x43F000 bypass).
// Re-queried cleanly on every session/day change so SP->MP host DLC overrides & TLS state can never go stale.
thread_local uint64_t tl_dlc_mask_session = 0;
thread_local uint32_t tl_dlc_mask_day     = 0;
thread_local uint32_t tl_dlc_disabled_mask = 0;

FnCModAdd        fn_cmod_add      = nullptr;
FnGetInfScale    fn_get_infscale  = nullptr;
FnGetInf         fn_get_inf       = nullptr;
FnIsModHidden    fn_is_hidden     = nullptr;
FnScopeCtor      fn_scope_ctor    = nullptr;
FnScopeDtor      fn_scope_dtor    = nullptr;
FnIsModDlcDis    fn_is_mod_dlcdis = nullptr;
FnGetTradeGoodDb fn_get_tg_db     = nullptr;
FnTradeGoodChk   fn_tg_check      = nullptr;
FnGetProfMgr     fn_get_prof_mgr  = nullptr;
FnGetTechMgr     fn_get_tech_mgr    = nullptr;
FnGetDateYear    fn_get_date_year   = nullptr;
FnSmallArrResize fn_smallarr_resize = nullptr;

struct EstateModIdCacheEntry {
    uint64_t key = 0;
    const uint8_t* est_beg = nullptr;
    const uint8_t* est_end = nullptr;
    uintptr_t state_sig = 0;
    uint32_t epoch = 0;
    uint32_t session = 0;
    uint32_t cmod_ep = 0;
    int32_t  loyalty_mod_id = kMaxModId;
    int32_t  infl_mod_id    = kMaxModId;
};
constexpr uint32_t kEstateCacheSize = 1024;
constexpr uint32_t kEstateCacheMask = kEstateCacheSize - 1u;
thread_local EstateModIdCacheEntry tl_estate_id_cache[kEstateCacheSize]{};

__forceinline bool IsPureAiCountry(const uint8_t* country) {
    if (!country || !g_eu4_base) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(country + 0x20);
    int16_t cid = static_cast<int16_t>(tag >> 32);
    if (cid < 0) return false;

    // Never skip tooltips for local player or observed country
    uint64_t ptag = *reinterpret_cast<const uint64_t*>(gs + 0x1E60);
    if (static_cast<int16_t>(ptag >> 32) == cid) return false;
    if (*reinterpret_cast<const uint8_t*>(gs + 0x1E66) == 7 &&
        *reinterpret_cast<const uint8_t*>(gs + 0x1E6F) != 0) {
        uint64_t otag = *reinterpret_cast<const uint64_t*>(gs + 0x1E68);
        if (static_cast<int16_t>(otag >> 32) == cid) return false;
    }

    const int32_t* beg = *reinterpret_cast<const int32_t* const*>(gs + 0x1D48);
    const int32_t* end = *reinterpret_cast<const int32_t* const*>(gs + 0x1D50);
    if (!beg || beg >= end) return false;
    ptrdiff_t cnt = end - beg;
    if (cid >= cnt) return false;
    return (beg[cid] == 0);
}

struct ModPair {
    int32_t id;
    int32_t val;
};

__declspec(noinline) void AddDynamicModToDense(uint8_t* dst_mod, int32_t id, int32_t val) {
    if (!dst_mod || id <= kMaxModId) return;
    int32_t cnt = *reinterpret_cast<const int32_t*>(dst_mod + 0x64);
    auto* arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (arr) {
        for (int32_t i = kMaxModId + 1; i < cnt; ++i) {
            if (arr[i].id == id) {
                arr[i].val += val;
                return;
            }
        }
    }
    if (fn_smallarr_resize) {
        ModPair pair{id, val};
        fn_smallarr_resize(dst_mod + 0x50, cnt + 1, &pair);
    }
}

__forceinline void DirectAddCModToDense(uint8_t* dst_mod, const uint8_t* src_mod) {
    if (!src_mod) return;
    int32_t cnt = *reinterpret_cast<const int32_t*>(src_mod + 0x64);
    if (cnt <= 0) return;
    const auto* src_arr = *reinterpret_cast<const ModPair* const*>(src_mod + 0x58);
    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!src_arr || !dst_arr) return;
    const bool src_dense = (*reinterpret_cast<const uint8_t*>(src_mod + 0x10) != 0);

    for (int32_t i = 0; i < cnt; ++i) {
        int32_t id = src_arr[i].id;
        if (id == kMaxModId) continue;
        int32_t val = (src_dense && id >= 0 && id < kMaxModId) ? src_arr[id].val : src_arr[i].val;
        if (id >= 0 && id < kMaxModId) {
            dst_arr[id].id = id;
            dst_arr[id].val += val;
        } else if (id > kMaxModId) {
            AddDynamicModToDense(dst_mod, id, val);
            dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
            if (!dst_arr) return;
        }
    }
}

__forceinline void DirectAddCModScaledToDense(uint8_t* dst_mod, const uint8_t* src_mod, int32_t scale) {
    if (!src_mod) return;
    int32_t cnt = *reinterpret_cast<const int32_t*>(src_mod + 0x64);
    if (cnt <= 0) return;
    const auto* src_arr = *reinterpret_cast<const ModPair* const*>(src_mod + 0x58);
    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!src_arr || !dst_arr) return;
    const bool src_dense = (*reinterpret_cast<const uint8_t*>(src_mod + 0x10) != 0);

    for (int32_t i = 0; i < cnt; ++i) {
        int32_t id = src_arr[i].id;
        if (id == kMaxModId) continue;
        int32_t val = (src_dense && id >= 0 && id < kMaxModId) ? src_arr[id].val : src_arr[i].val;
        int32_t scaled = (scale == 0 || val == 0)
            ? 0
            : static_cast<int32_t>((static_cast<int64_t>(val) * static_cast<int64_t>(scale)) / 1000LL);
        if (id >= 0 && id < kMaxModId) {
            if (scaled != 0 || dst_arr[id].id == kMaxModId) {
                dst_arr[id].id = id;
                dst_arr[id].val += scaled;
            }
        } else if (id > kMaxModId) {
            AddDynamicModToDense(dst_mod, id, scaled);
            dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
            if (!dst_arr) return;
        }
    }
}

struct DenseScratch {
    static constexpr uint32_t kMaxDyn = 128;
    int32_t  vals[kMaxModId]{};
    uint8_t  dirty[kMaxModId]{};
    uint16_t touched[kMaxModId]{};
    uint32_t touched_cnt = 0;
    ModPair  dyn[kMaxDyn]{};
    uint32_t dyn_cnt = 0;
    std::vector<ModPair> dyn_overflow;

    __forceinline void Reset() {
        for (uint32_t i = 0; i < touched_cnt; ++i) {
            uint16_t id = touched[i];
            dirty[id] = 0;
            vals[id] = 0;
        }
        touched_cnt = 0;
        dyn_cnt = 0;
        dyn_overflow.clear();
    }

    __forceinline void AddOne(int32_t id, int32_t v) {
        if (id >= 0 && id < kMaxModId) {
            if (!dirty[id]) {
                dirty[id] = 1;
                vals[id] = v;
                touched[touched_cnt++] = static_cast<uint16_t>(id);
            } else {
                vals[id] += v;
            }
        } else if (id > kMaxModId) {
            for (uint32_t j = 0; j < dyn_cnt; ++j) {
                if (dyn[j].id == id) { dyn[j].val += v; return; }
            }
            if (dyn_cnt < kMaxDyn) {
                dyn[dyn_cnt++] = {id, v};
                return;
            }
            for (auto& d : dyn_overflow) {
                if (d.id == id) { d.val += v; return; }
            }
            dyn_overflow.push_back({id, v});
        }
    }

    __forceinline void AddCMod(const uint8_t* src_mod) {
        if (!src_mod) return;
        int32_t cnt = *reinterpret_cast<const int32_t*>(src_mod + 0x64);
        if (cnt <= 0) return;
        const auto* src_arr = *reinterpret_cast<const ModPair* const*>(src_mod + 0x58);
        if (!src_arr) return;
        const bool src_dense = (*reinterpret_cast<const uint8_t*>(src_mod + 0x10) != 0);
        for (int32_t i = 0; i < cnt; ++i) {
            int32_t id = src_arr[i].id;
            if (id < 0 || id == kMaxModId) continue;
            int32_t v = (src_dense && id < kMaxModId) ? src_arr[id].val : src_arr[i].val;
            AddOne(id, v);
        }
    }

    __forceinline void AddCModScaled(const uint8_t* src_mod, int32_t scale) {
        if (!src_mod) return;
        int32_t cnt = *reinterpret_cast<const int32_t*>(src_mod + 0x64);
        if (cnt <= 0) return;
        const auto* src_arr = *reinterpret_cast<const ModPair* const*>(src_mod + 0x58);
        if (!src_arr) return;
        const bool src_dense = (*reinterpret_cast<const uint8_t*>(src_mod + 0x10) != 0);
        for (int32_t i = 0; i < cnt; ++i) {
            int32_t id = src_arr[i].id;
            if (id < 0 || id == kMaxModId) continue;
            int32_t v = (src_dense && id < kMaxModId) ? src_arr[id].val : src_arr[i].val;
            int32_t s = static_cast<int32_t>((static_cast<int64_t>(v) * static_cast<int64_t>(scale)) / 1000LL);
            AddOne(id, s);
        }
    }

    __forceinline void FlushAndReset(uint8_t* dst_mod) {
        auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
        for (uint32_t i = 0; i < touched_cnt; ++i) {
            uint16_t id = touched[i];
            dst_arr[id].id = id;
            dst_arr[id].val += vals[id];
            dirty[id] = 0;
            vals[id] = 0;
        }
        touched_cnt = 0;
        for (uint32_t i = 0; i < dyn_cnt; ++i) {
            AddDynamicModToDense(dst_mod, dyn[i].id, dyn[i].val);
        }
        dyn_cnt = 0;
        for (const auto& d : dyn_overflow) {
            AddDynamicModToDense(dst_mod, d.id, d.val);
        }
        dyn_overflow.clear();
    }
};

struct CalcModVerifySnapshot {
    int32_t before_ids[kMaxModId];
    int32_t before_vals[kMaxModId];
    int32_t before_cnt = 0;
    std::vector<ModPair> before_dyn;
    bool    valid = false;

    void Capture(const uint8_t* dst_mod) {
        valid = false;
        if (!dst_mod) return;
        const auto* arr = *reinterpret_cast<const ModPair* const*>(dst_mod + 0x58);
        int32_t cnt = *reinterpret_cast<const int32_t*>(dst_mod + 0x64);
        if (!arr || cnt < kMaxModId + 1) return;
        before_cnt = cnt;
        for (int i = 0; i < kMaxModId; ++i) {
            before_ids[i]  = arr[i].id;
            before_vals[i] = arr[i].val;
        }
        before_dyn.clear();
        if (cnt > kMaxModId + 1) {
            before_dyn.assign(arr + (kMaxModId + 1), arr + cnt);
        }
        valid = true;
    }

    void VerifyAgainstOrig(SModContext* ctx, uint8_t* dst_mod, FnSlot orig_fn, const char* slot_name) {
        if (!valid || !dst_mod) return;
        int32_t fast_vals[kMaxModId];
        std::vector<ModPair> fast_dyn;
        {
            auto* arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
            int32_t cnt = *reinterpret_cast<const int32_t*>(dst_mod + 0x64);
            if (!arr || cnt < kMaxModId + 1) return;
            for (int i = 0; i < kMaxModId; ++i) {
                fast_vals[i] = arr[i].val;
                arr[i].id    = before_ids[i];
                arr[i].val   = before_vals[i];
            }
            if (cnt > kMaxModId + 1) {
                fast_dyn.assign(arr + (kMaxModId + 1), arr + cnt);
            }
            for (size_t i = 0; i < before_dyn.size(); ++i) {
                arr[kMaxModId + 1 + i] = before_dyn[i];
            }
            *reinterpret_cast<int32_t*>(dst_mod + 0x64) = before_cnt;
        }

        orig_fn(ctx);

        const auto* arr = *reinterpret_cast<const ModPair* const*>(dst_mod + 0x58);
        const int32_t orig_cnt = *reinterpret_cast<const int32_t*>(dst_mod + 0x64);
        if (!arr || orig_cnt < kMaxModId + 1) return;
        int32_t bad_id = -1, bad_fast = 0, bad_orig = 0;
        for (int i = 0; i < kMaxModId; ++i) {
            if (arr[i].val != fast_vals[i]) {
                bad_id = i; bad_fast = fast_vals[i]; bad_orig = arr[i].val;
                break;
            }
        }
        if (bad_id < 0 && (orig_cnt > kMaxModId + 1 || !fast_dyn.empty())) {
            auto lookup_dyn = [](const std::vector<ModPair>& d, int32_t id) -> int32_t {
                for (const auto& e : d) if (e.id == id) return e.val;
                return 0;
            };
            for (int32_t i = kMaxModId + 1; i < orig_cnt; ++i) {
                int32_t id = arr[i].id;
                int32_t ov = arr[i].val;
                int32_t fv = lookup_dyn(fast_dyn, id);
                if (ov != fv) { bad_id = id; bad_fast = fv; bad_orig = ov; break; }
            }
            if (bad_id < 0) {
                for (const auto& e : fast_dyn) {
                    int32_t id = e.id;
                    int32_t fv = e.val;
                    int32_t ov = 0;
                    for (int32_t j = kMaxModId + 1; j < orig_cnt; ++j) {
                        if (arr[j].id == id) { ov = arr[j].val; break; }
                    }
                    if (ov != fv) { bad_id = id; bad_fast = fv; bad_orig = ov; break; }
                }
            }
        }
        if (bad_id >= 0) {
            g_verify_mismatches.fetch_add(1u, std::memory_order_relaxed);
            uint32_t n = g_verify_logged.fetch_add(1u, std::memory_order_relaxed) + 1;
            if (n <= 16 && g_cfg.log_path[0]) {
                char msg[200];
                sprintf_s(msg, "[CalcMod VERIFY MISMATCH %s #%u] mod_id=%d fast=%d orig=%d",
                          slot_name, n, bad_id, bad_fast, bad_orig);
                eng::log::AppendLinePath(g_cfg.log_path, msg);
            }
        }
    }
};

__forceinline int32_t FixedDiv100(int32_t x) {
    return x / 100;
}

void __fastcall FastSlot4_PatriarchAuth(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || dst_mod[0x10] == 0 || !IsPureAiCountry(country)) {
        g_orig_slots[4](ctx);
        return;
    }

    const uint8_t* rel = *reinterpret_cast<const uint8_t* const*>(country + 0xF30);
    if (!rel || rel[0x113] == 0) {
        CM_HOT_INC(g_slot4_fast);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!dst_arr) {
        g_orig_slots[4](ctx);
        return;
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    int32_t auth = *reinterpret_cast<const int32_t*>(country + 0xF88);
    if (auth != 0 && ctx->mod_db) {
        const uint8_t* smod = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0x9C0);
        if (smod) {
            auto** vt = *reinterpret_cast<void***>(const_cast<uint8_t*>(smod));
            auto fn_has = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt[0x90 / sizeof(void*)]);
            if (fn_has(smod)) {
                DirectAddCModScaledToDense(dst_mod, smod, auth);
            }
        }
    }
    CM_HOT_INC(g_slot4_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[4], "Slot4");
}

__forceinline uint32_t GetDlcDisabledModMask() {
    uint64_t ses = eu4_simcache::GetSessionEpoch();
    uint32_t day = g_day_epoch.load(std::memory_order_acquire);
    if (tl_dlc_mask_session == ses && tl_dlc_mask_day == day) {
        return tl_dlc_disabled_mask;
    }
    uint32_t mask = 0u;
    alignas(16) uint8_t dummy[0x160]{};
    for (uint32_t k = 0; k <= 0x16u; ++k) {
        *reinterpret_cast<uint32_t*>(dummy + 0x154) = k;
        if (fn_is_mod_dlcdis(dummy) != 0) {
            mask |= (1u << k);
        }
    }
    tl_dlc_disabled_mask = mask;
    tl_dlc_mask_session  = ses;
    tl_dlc_mask_day      = day;
    return mask;
}

void __fastcall FastSlot17_CountryFlagsMods(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || !fn_is_mod_dlcdis) {
        g_orig_slots[17](ctx);
        return;
    }

    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(country + 0x1F0);
    if (!node) {
        CM_HOT_INC(g_slot17_fast);
        return;
    }

    const bool use_direct = (dst_mod[0x10] != 0 && IsPureAiCountry(country) &&
                             *reinterpret_cast<ModPair* const*>(dst_mod + 0x58) != nullptr);

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode && use_direct) vsnap.Capture(dst_mod);

    const uint32_t dlc_mask = GetDlcDisabledModMask();

    while (node) {
        const uint8_t* next = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
        if (next) {
            _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
        }
        const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(node);
        if (data) {
            const uint8_t* mod = *reinterpret_cast<const uint8_t* const*>(data + 0x30);
            if (mod) {
                uint32_t kind = *reinterpret_cast<const uint32_t*>(mod + 0x154);
                bool disabled = (kind != 0u && kind <= 0x16u && ((dlc_mask >> kind) & 1u) != 0u);
                if (!disabled) {
                    if (use_direct) {
                        if (*reinterpret_cast<const int32_t*>(mod + 0x64) > 0) {
                            DirectAddCModToDense(dst_mod, mod);
                        }
                    } else {
                        fn_cmod_add(dst_mod, mod);
                    }
                }
            }
        }
        node = next;
    }
    CM_HOT_INC(g_slot17_fast);

    if (g_cfg.verify_mode && use_direct) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[17], "Slot17");
}

void __fastcall FastSlot80_TradingIn(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || !fn_get_tg_db || !fn_tg_check) {
        g_orig_slots[80](ctx);
        return;
    }

    const uint8_t* trading_in = *reinterpret_cast<const uint8_t* const*>(country + 0xB0);
    if (!trading_in) {
        g_orig_slots[80](ctx);
        return;
    }

    const uint8_t* db = reinterpret_cast<const uint8_t*>(fn_get_tg_db());
    if (!db) {
        g_orig_slots[80](ctx);
        return;
    }
    const uintptr_t beg_addr = *reinterpret_cast<const uintptr_t*>(db + 0x10);
    const uintptr_t end_addr = *reinterpret_cast<const uintptr_t*>(db + 0x18);
    int64_t cnt = static_cast<int32_t>((end_addr - beg_addr) >> 3);
    if (cnt <= 1) {
        CM_HOT_INC(g_slot80_fast);
        return;
    }

    const bool use_direct = (dst_mod[0x10] != 0 && IsPureAiCountry(country) &&
                             *reinterpret_cast<ModPair* const*>(dst_mod + 0x58) != nullptr);

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode && use_direct) vsnap.Capture(dst_mod);

    const uint8_t* const* goods = reinterpret_cast<const uint8_t* const*>(beg_addr);
    for (int64_t i = 1; i < cnt; ++i) {
        if (trading_in[i] != 1u) continue;
        const uint8_t* good = goods[i];
        if (!good) continue;
        auto** vt = *reinterpret_cast<void***>(const_cast<uint8_t*>(good));
        auto fn_enabled = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt[0x40 / sizeof(void*)]);
        if (!fn_enabled(good)) continue;
        if (good[0x80] != 0) continue;
        if (fn_tg_check(good) != 0) continue;
        if (use_direct) {
            DirectAddCModToDense(dst_mod, good + 0xB8);
        } else {
            fn_cmod_add(dst_mod, good + 0xB8);
        }
    }
    CM_HOT_INC(g_slot80_fast);

    if (g_cfg.verify_mode && use_direct) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[80], "Slot80");
}

void __fastcall FastSlot48_PowerProj(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || dst_mod[0x10] == 0 || !IsPureAiCountry(country)) {
        g_orig_slots[48](ctx);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!dst_arr) {
        g_orig_slots[48](ctx);
        return;
    }

    int32_t pp = *reinterpret_cast<const int32_t*>(country + 0x227C);
    if (pp == 0) {
        CM_HOT_INC(g_slot48_fast);
        return;
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    if (ctx->mod_db) {
        const uint8_t* smod = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0xB60);
        if (smod) {
            auto** vt = *reinterpret_cast<void***>(const_cast<uint8_t*>(smod));
            auto fn_has = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt[0x90 / sizeof(void*)]);
            if (fn_has(smod)) {
                int32_t scale = FixedDiv100(pp);
                if (scale != 0) {
                    DirectAddCModScaledToDense(dst_mod, smod, scale);
                }
            }
        }
        if (pp >= 25000) {
            const uint8_t* smod25 = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0xB90);
            if (smod25) {
                DirectAddCModToDense(dst_mod, smod25);
            }
        }
    }
    CM_HOT_INC(g_slot48_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[48], "Slot48");
}

void __fastcall FastSlot82_Prof(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || !ctx->mod_db || !fn_get_prof_mgr ||
        dst_mod[0x10] == 0 || !IsPureAiCountry(country)) {
        g_orig_slots[82](ctx);
        return;
    }

    if (*reinterpret_cast<const uint8_t*>(g_eu4_base + eu4::RVA_g_ProfEnabled) == 0 ||
        *reinterpret_cast<const uint8_t*>(g_eu4_base + eu4::RVA_g_ProfDisabled) != 0) {
        g_orig_slots[82](ctx);
        return;
    }

    const int64_t prof    = *reinterpret_cast<const int64_t*>(country + 0x50);
    const int64_t min_low = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_g_ProfMinLow);
    const int64_t max_low = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_g_ProfMaxLow);
    const int64_t min_hi  = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_g_ProfMinHi);
    const int64_t max_hi  = *reinterpret_cast<const int64_t*>(g_eu4_base + eu4::RVA_g_ProfMaxHi);
    constexpr int64_t kOneQ15 = 32768LL;
    if (max_low <= min_low || max_hi <= min_hi || prof > kOneQ15) {
        g_orig_slots[82](ctx);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!dst_arr) {
        g_orig_slots[82](ctx);
        return;
    }

    const uint8_t* low_mod  = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0xD20);
    const uint8_t* high_mod = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0xD30);
    if (!low_mod || !high_mod) {
        g_orig_slots[82](ctx);
        return;
    }

    auto** vt_lo = *reinterpret_cast<void***>(const_cast<uint8_t*>(low_mod));
    auto** vt_hi = *reinterpret_cast<void***>(const_cast<uint8_t*>(high_mod));
    auto fn_has_lo = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt_lo[0x90 / sizeof(void*)]);
    auto fn_has_hi = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt_hi[0x90 / sizeof(void*)]);
    if (!fn_has_lo(low_mod) || !fn_has_hi(high_mod)) {
        CM_HOT_INC(g_slot82_fast);
        return;
    }

    const uint8_t* prof_mgr = reinterpret_cast<const uint8_t*>(fn_get_prof_mgr());
    if (!prof_mgr) {
        g_orig_slots[82](ctx);
        return;
    }
    const uintptr_t t_beg = *reinterpret_cast<const uintptr_t*>(prof_mgr + 0x10);
    const uintptr_t t_end = *reinterpret_cast<const uintptr_t*>(prof_mgr + 0x18);
    const int64_t   t_cnt = (t_beg && t_end >= t_beg) ? static_cast<int32_t>((t_end - t_beg) >> 3) : 0;
    const uint8_t* const* tiers = reinterpret_cast<const uint8_t* const*>(t_beg);

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    int64_t c_low = (prof < max_low) ? prof : max_low;
    if (c_low < min_low) c_low = min_low;
    int64_t r8 = (c_low << 15) / (max_low - min_low);

    int64_t c_hi = (prof < max_hi) ? prof : max_hi;
    if (c_hi < min_hi) c_hi = min_hi;
    int64_t rbx = (c_hi << 15) / (max_hi - min_hi);

    int32_t low_scale  = static_cast<int32_t>(((kOneQ15 - r8) * 0x1F40000LL) >> 30);
    int32_t high_scale = static_cast<int32_t>((rbx * 0x1F40000LL) >> 30);

    if (low_scale != 0)  DirectAddCModScaledToDense(dst_mod, low_mod, low_scale);
    if (high_scale != 0) DirectAddCModScaledToDense(dst_mod, high_mod, high_scale);

    alignas(16) uint8_t scope_buf[0xE0];
    bool scope_ready = false;
    for (int64_t i = 0; i < t_cnt; ++i) {
        const uint8_t* tier = tiers[i];
        if (!tier || prof < *reinterpret_cast<const int64_t*>(tier + 0x108)) continue;
        if (*reinterpret_cast<const int32_t*>(tier + 0x64) <= 0) continue;
        int32_t trig_cnt = *reinterpret_cast<const int32_t*>(tier + 0x124);
        bool pass = true;
        if (trig_cnt > 0) {
            if (!scope_ready) {
                uint64_t empty_tag = 0x0000002D2D2DULL;
                fn_scope_ctor(scope_buf, empty_tag, 0, 0);
                *reinterpret_cast<uintptr_t*>(scope_buf + 0x00) = g_eu4_base + eu4::RVA_Vtbl_EventScope;
                *reinterpret_cast<uint32_t*>(scope_buf + 0x28)  = 0;
                *reinterpret_cast<uint64_t*>(scope_buf + 0x2C)  = *reinterpret_cast<const uint64_t*>(country + 0x20);
                scope_ready = true;
            }
            auto* const* tbeg = *reinterpret_cast<void* const* const*>(tier + 0x118);
            for (int32_t k = 0; k < trig_cnt; ++k) {
                void* trig = tbeg[k];
                auto** vt = *reinterpret_cast<void***>(trig);
                auto eval = reinterpret_cast<FnTrigEval>(vt[0x30 / sizeof(void*)]);
                if (!eval(trig, scope_buf)) { pass = false; break; }
            }
        }
        if (pass) {
            DirectAddCModToDense(dst_mod, tier);
        }
    }
    if (scope_ready) {
        fn_scope_dtor(scope_buf);
    }
    CM_HOT_INC(g_slot82_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[82], "Slot82");
}

void __fastcall FastSlot28_TechIdeas(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || !fn_get_tech_mgr || !fn_get_date_year ||
        dst_mod[0x10] == 0 || !IsPureAiCountry(country)) {
        g_orig_slots[28](ctx);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uint8_t* tech_mgr = reinterpret_cast<const uint8_t*>(fn_get_tech_mgr());
    const uint8_t* c_tech   = *reinterpret_cast<const uint8_t* const*>(country + 0x2440);
    if (!dst_arr || !gs || !tech_mgr || !c_tech) {
        g_orig_slots[28](ctx);
        return;
    }

    const auto* cats_beg = *reinterpret_cast<const uint8_t* const* const*>(tech_mgr + 0x18);
    const auto* cats_end = *reinterpret_cast<const uint8_t* const* const*>(tech_mgr + 0x20);
    const int32_t num_cats = (cats_beg && cats_end >= cats_beg) ? static_cast<int32_t>(cats_end - cats_beg) : 0;
    if (num_cats <= 0 || num_cats > 16) {
        g_orig_slots[28](ctx);
        return;
    }

    int32_t tc_vals[16]{};
    int32_t tc_mod_ids[16]{};
    int32_t tc_grp_cats[16]{};
    for (int32_t i = 0; i < num_cats; ++i) {
        const uint8_t* cat = cats_beg[i];
        if (!cat) { g_orig_slots[28](ctx); return; }
        tc_mod_ids[i]  = *reinterpret_cast<const int32_t*>(cat + 0x58);
        tc_grp_cats[i] = *reinterpret_cast<const int32_t*>(cat + 0x78);
    }

    const uint8_t* mod_type_tbl_pre = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
    if (mod_type_tbl_pre) {
        for (int32_t i = 0; i < num_cats; ++i) {
            int32_t mid = tc_mod_ids[i];
            if (mid >= 0 && mid != kMaxModId) {
                const void* clamp_fn = *reinterpret_cast<const void* const*>(
                    mod_type_tbl_pre + static_cast<size_t>(mid) * 0x60 + 0x40);
                if (clamp_fn) {
                    g_orig_slots[28](ctx);
                    return;
                }
            }
        }
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    const int32_t* tech_lvls = *reinterpret_cast<const int32_t* const*>(c_tech + 0x128);
    const int32_t  cur_year  = fn_get_date_year(reinterpret_cast<const void*>(gs + 0x1DD0));

    for (int32_t i = 0; i < num_cats; ++i) {
        const uint8_t* cat = cats_beg[i];
        int32_t cat_idx = *reinterpret_cast<const int32_t*>(cat + 0x50);
        int32_t lvl     = tech_lvls[cat_idx];
        const auto* tbeg = *reinterpret_cast<const uint8_t* const* const*>(cat + 0x60);
        const auto* tend = *reinterpret_cast<const uint8_t* const* const*>(cat + 0x68);
        int32_t max_lvl  = (tbeg && tend >= tbeg) ? static_cast<int32_t>(tend - tbeg) : 0;
        if (lvl < 0 || lvl >= max_lvl || (*reinterpret_cast<const int32_t*>(tbeg[lvl] + 0x14) - cur_year > 0)) {
            const uint8_t* ahead_mod = *reinterpret_cast<const uint8_t* const*>(cat + 0x80);
            if (ahead_mod) DirectAddCModToDense(dst_mod, ahead_mod);
        }
    }

    const int32_t idea_tech_disc = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_IdeaTechDiscount);

    struct IdeaGrpEntry {
        const uint8_t* grp;
        int32_t        unlocked;
        int32_t        pad;
    };
    const auto* ig_beg = *reinterpret_cast<const IdeaGrpEntry* const*>(country + 0x1438);
    const auto* ig_end = *reinterpret_cast<const IdeaGrpEntry* const*>(country + 0x1440);
    for (const IdeaGrpEntry* it = ig_beg; it < ig_end; ++it) {
        const uint8_t* grp = it->grp;
        if (!grp) continue;
        const int32_t unlocked = it->unlocked;
        if (grp[0x568] != 0u) {
            DirectAddCModToDense(dst_mod, grp + 0x350);
        } else {
            int32_t disc = static_cast<int32_t>(
                (static_cast<int64_t>(unlocked * 1000) * static_cast<int64_t>(idea_tech_disc)) / 1000LL);
            int32_t gcat = *reinterpret_cast<const int32_t*>(grp + 0x570);
            for (int32_t i = 0; i < num_cats; ++i) {
                int32_t mid = tc_mod_ids[i];
                if (tc_grp_cats[i] == gcat && mid >= 0 && mid != kMaxModId) {
                    tc_vals[i] += disc;
                }
            }
        }

        const auto* ideas_beg = *reinterpret_cast<const uint8_t* const* const*>(grp + 0x30);
        const auto* ideas_end = *reinterpret_cast<const uint8_t* const* const*>(grp + 0x38);
        int32_t total_ideas   = (ideas_beg && ideas_end >= ideas_beg) ? static_cast<int32_t>(ideas_end - ideas_beg) : 0;
        int32_t k_lim         = (unlocked < total_ideas) ? unlocked : total_ideas;
        for (int32_t k = 0; k < k_lim; ++k) {
            DirectAddCModToDense(dst_mod, ideas_beg[k]);
        }
        if (unlocked >= total_ideas) {
            DirectAddCModToDense(dst_mod, grp + 0x138);
        }
    }

    dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (dst_arr) {
        for (int32_t i = 0; i < num_cats; ++i) {
            int32_t mid = tc_mod_ids[i];
            if (tc_vals[i] != 0) {
                if (mid >= 0 && mid < kMaxModId) {
                    dst_arr[mid].id   = mid;
                    dst_arr[mid].val += tc_vals[i];
                } else if (mid > kMaxModId) {
                    AddDynamicModToDense(dst_mod, mid, tc_vals[i]);
                    dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
                    if (!dst_arr) break;
                }
            }
        }
    }
    CM_HOT_INC(g_slot28_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[28], "Slot28");
}

void __fastcall FastSlot111_Subjects(SModContext* ctx) {
    const uint8_t* country = ctx->country;
    if (country) {
        const uint64_t beg = *reinterpret_cast<const uint64_t*>(country + 0x1A18);
        const uint64_t end = *reinterpret_cast<const uint64_t*>(country + 0x1A20);
        if (beg == end) {
            CM_HOT_INC(g_slot111_fast);
            return;
        }
    }
    g_orig_slots[111](ctx);
}

void __fastcall FastSlot7_TimedMods(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || dst_mod[0x10] == 0 || !IsPureAiCountry(country)) {
        g_orig_slots[7](ctx);
        return;
    }

    int32_t cnt = *reinterpret_cast<const int32_t*>(country + 0x9AD4);
    if (cnt <= 0) {
        CM_HOT_INC(g_slot7_fast);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!dst_arr) {
        g_orig_slots[7](ctx);
        return;
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    const uint8_t* const* entries = *reinterpret_cast<const uint8_t* const* const*>(country + 0x9AC8);
    for (int32_t i = 0; i < cnt; ++i) {
        if (i + 2 < cnt && entries[i + 2]) {
            _mm_prefetch(reinterpret_cast<const char*>(entries[i + 2] + 0x40), _MM_HINT_T0);
        }
        const uint8_t* ent = entries[i];
        if (!ent) continue;
        const uint8_t* src_mod = *reinterpret_cast<const uint8_t* const*>(ent + 0x40);
        if (src_mod) {
            DirectAddCModToDense(dst_mod, src_mod);
        }
    }
    CM_HOT_INC(g_slot7_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[7], "Slot7");
}

__forceinline bool EvalTriggerArray(const uint8_t* arr_hdr, void* scope_buf) {
    auto* const* beg = *reinterpret_cast<void* const* const*>(arr_hdr);
    int32_t cnt = *reinterpret_cast<const int32_t*>(arr_hdr + 0x0C);
    for (int32_t i = 0; i < cnt; ++i) {
        void* trig = beg[i];
        auto** vt = *reinterpret_cast<void***>(trig);
        auto eval = reinterpret_cast<FnTrigEval>(vt[0x30 / sizeof(void*)]);
        if (!eval(trig, scope_buf)) return false;
    }
    return true;
}

void LookupEstateModIdsCached(const uint8_t* est_def, const uint8_t* country, uint64_t country_tag,
                              const uint8_t* est_beg, const uint8_t* est_end,
                              int32_t& out_loyalty_id, int32_t& out_infl_id) {
    uint32_t ep      = g_day_epoch.load(std::memory_order_acquire);
    uint32_t ses     = static_cast<uint32_t>(eu4_simcache::GetSessionEpoch());
    uint64_t cid     = (country_tag >> 32) & 0xFFFFULL;
    uint32_t cmod_ep = eu4_simcache::GetCountryModEpochForCid(static_cast<int16_t>(cid));
    uintptr_t state_sig = (*reinterpret_cast<const uintptr_t*>(country + 0xF30)) ^
                          ((*reinterpret_cast<const uintptr_t*>(country + 0x1228)) * 0x9E3779B97F4A7C15ULL) ^
                          ((*reinterpret_cast<const uintptr_t*>(country + 0x2720)) << 7);
    uint64_t key = (reinterpret_cast<uintptr_t>(est_def) ^ (cid * 0x9E3779B97F4A7C15ULL)) | 1ULL;
    uint32_t idx = static_cast<uint32_t>((key * 0xBF58476D1CE4E5B9ULL) >> 54) & kEstateCacheMask;

    EstateModIdCacheEntry& ce = tl_estate_id_cache[idx];
    if (ce.epoch == ep && ce.session == ses && ce.cmod_ep == cmod_ep && ce.key == key &&
        ce.est_beg == est_beg && ce.est_end == est_end && ce.state_sig == state_sig) {
        out_loyalty_id = ce.loyalty_mod_id;
        out_infl_id    = ce.infl_mod_id;
        g_slot18_hidden_hits.fetch_add(1u, std::memory_order_relaxed);
        return;
    }

    int32_t loy_id = kMaxModId;
    int32_t inf_id = kMaxModId;
    int32_t n = *reinterpret_cast<const int32_t*>(est_def + 0x564);
    const uint8_t* arr = *reinterpret_cast<const uint8_t* const*>(est_def + 0x558);
    const uint8_t* mod_types_base = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_ModHookMgr);

    if (n > 0 && arr && mod_types_base) {
        for (int32_t i = 0; i < n; ++i) {
            const uint8_t* ent = arr + static_cast<size_t>(i) * 0x40;
            int32_t kind = *reinterpret_cast<const int32_t*>(ent + 0x38);
            if (kind == 0 && loy_id == kMaxModId) {
                int32_t mid = *reinterpret_cast<const int32_t*>(ent + 0x3C);
                const uint8_t* mtype = mod_types_base + static_cast<size_t>(mid) * 0x60;
                if (!fn_is_hidden(mtype, country_tag)) {
                    loy_id = mid;
                }
            } else if (kind == 1 && inf_id == kMaxModId) {
                int32_t mid = *reinterpret_cast<const int32_t*>(ent + 0x3C);
                const uint8_t* mtype = mod_types_base + static_cast<size_t>(mid) * 0x60;
                if (!fn_is_hidden(mtype, country_tag)) {
                    inf_id = mid;
                }
            }
            if (loy_id != kMaxModId && inf_id != kMaxModId) break;
        }
    }

    ce.loyalty_mod_id = loy_id;
    ce.infl_mod_id    = inf_id;
    ce.est_beg        = est_beg;
    ce.est_end        = est_end;
    ce.state_sig      = state_sig;
    ce.key            = key;
    ce.session        = ses;
    ce.cmod_ep        = cmod_ep;
    ce.epoch          = ep;
    out_loyalty_id = loy_id;
    out_infl_id = inf_id;
}

thread_local int tl_slot18_depth = 0;

void RunFastSlot18Body(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    uint64_t country_tag = *reinterpret_cast<const uint64_t*>(country + 0x20);
    const uint8_t* est_beg = *reinterpret_cast<const uint8_t* const*>(country + 0x21B0);
    const uint8_t* est_end = *reinterpret_cast<const uint8_t* const*>(country + 0x21B8);

    const int32_t happy_thresh   = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_EstateHappyThresh);
    const int32_t neutral_thresh = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_EstateNeutralThr);
    const uintptr_t scope_vtbl   = g_eu4_base + eu4::RVA_Vtbl_EventScope;

    alignas(16) uint8_t scope_buf[0xE0];
    bool scope_ready = false;

    thread_local DenseScratch tl_priv_scratch{};
    tl_priv_scratch.Reset();

    auto ensure_scope = [&]() {
        if (!scope_ready) {
            uint64_t empty_tag = 0x0000002D2D2DULL;
            fn_scope_ctor(scope_buf, empty_tag, 0, 0);
            *reinterpret_cast<uintptr_t*>(scope_buf + 0x00) = scope_vtbl;
            *reinterpret_cast<uint32_t*>(scope_buf + 0x28)  = 0;
            *reinterpret_cast<uint64_t*>(scope_buf + 0x2C)  = country_tag;
            scope_ready = true;
        }
    };

    for (const uint8_t* est = est_beg; est != est_end; est += 0xA8) {
        const uint8_t* est_def = *reinterpret_cast<const uint8_t* const*>(est + 0x10);
        if (!est_def) continue;

        int32_t loyalty = *reinterpret_cast<const int32_t*>(est + 0x18);
        const uint8_t* loy_src = (loyalty >= happy_thresh)
            ? (est_def + 0x38)
            : ((loyalty >= neutral_thresh) ? (est_def + 0x118) : (est_def + 0x1F8));
        if (*reinterpret_cast<const int32_t*>(loy_src + 0x64) > 0) {
            int32_t zero_val = 0;
            int32_t scale_out = 0;
            int32_t* pscale = fn_get_infscale(est, &scale_out, dst_mod, &zero_val);
            if (pscale && *pscale != 0) {
                DirectAddCModScaledToDense(dst_mod, loy_src, *pscale);
            }
        }

        if (*reinterpret_cast<const uint64_t*>(est + 0x98) != 0) {
            int32_t loy_mod_id = kMaxModId;
            int32_t inf_mod_id = kMaxModId;
            LookupEstateModIdsCached(est_def, country, country_tag, est_beg, est_end, loy_mod_id, inf_mod_id);

            int32_t land_scale = FixedDiv100(*reinterpret_cast<const int32_t*>(est + 0x20));
            int32_t loy_scale  = FixedDiv100(loyalty);

            const uint8_t* head = *reinterpret_cast<const uint8_t* const*>(est + 0x90);
            const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(head);
            while (node && node[0x19] == 0) {
                const uint8_t* priv = *reinterpret_cast<const uint8_t* const*>(node + 0x20);
                if (priv) {
                    tl_priv_scratch.AddCModScaled(priv + 0x648, land_scale);
                    tl_priv_scratch.AddCMod(priv + 0x1A8);
                    tl_priv_scratch.AddCMod(priv + 0x320);

                    if (loy_mod_id != kMaxModId) {
                        tl_priv_scratch.AddOne(loy_mod_id, *reinterpret_cast<const int32_t*>(priv + 0x850));
                    }
                    if (inf_mod_id != kMaxModId) {
                        tl_priv_scratch.AddOne(inf_mod_id, *reinterpret_cast<const int32_t*>(priv + 0x854));
                    }
                    tl_priv_scratch.AddOne(0x113, *reinterpret_cast<const int32_t*>(priv + 0x85C));

                    int32_t c1 = *reinterpret_cast<const int32_t*>(priv + 0x614);
                    if (c1 > 0) {
                        const uint8_t* p1 = *reinterpret_cast<const uint8_t* const*>(priv + 0x608);
                        for (int32_t k = 0; k < c1; ++k, p1 += 0x270) {
                            int32_t tcnt = *reinterpret_cast<const int32_t*>(p1 + 0x14);
                            bool pass = true;
                            if (tcnt > 0) {
                                ensure_scope();
                                pass = EvalTriggerArray(p1 + 0x08, scope_buf);
                            }
                            if (pass) tl_priv_scratch.AddCMod(p1 + 0x78);
                        }
                    }

                    int32_t c2 = *reinterpret_cast<const int32_t*>(priv + 0x644);
                    if (c2 > 0) {
                        const uint8_t* p2 = *reinterpret_cast<const uint8_t* const*>(priv + 0x638);
                        for (int32_t k = 0; k < c2; ++k, p2 += 0x270) {
                            int32_t tcnt = *reinterpret_cast<const int32_t*>(p2 + 0x14);
                            bool pass = true;
                            if (tcnt > 0) {
                                ensure_scope();
                                pass = EvalTriggerArray(p2 + 0x08, scope_buf);
                            }
                            if (pass) tl_priv_scratch.AddCModScaled(p2 + 0x78, loy_scale);
                        }
                    }

                    int32_t c3 = *reinterpret_cast<const int32_t*>(priv + 0x62C);
                    if (c3 > 0) {
                        const uint8_t* p3 = *reinterpret_cast<const uint8_t* const*>(priv + 0x620);
                        for (int32_t k = 0; k < c3; ++k, p3 += 0x270) {
                            int32_t tcnt = *reinterpret_cast<const int32_t*>(p3 + 0x14);
                            bool pass = true;
                            if (tcnt > 0) {
                                ensure_scope();
                                pass = EvalTriggerArray(p3 + 0x08, scope_buf);
                            }
                            if (pass) {
                                int32_t inf_out = 0;
                                int32_t* pinf = fn_get_inf(est, &inf_out, dst_mod);
                                int32_t inf_scale = FixedDiv100(pinf ? *pinf : 0);
                                tl_priv_scratch.AddCModScaled(p3 + 0x78, inf_scale);
                            }
                        }
                    }
                }

                const uint8_t* right = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
                if (right[0x19] == 0) {
                    node = right;
                    while (true) {
                        const uint8_t* left = *reinterpret_cast<const uint8_t* const*>(node);
                        if (left[0x19] != 0) break;
                        node = left;
                    }
                } else {
                    const uint8_t* par = *reinterpret_cast<const uint8_t* const*>(node + 8);
                    while (par[0x19] == 0 && node == *reinterpret_cast<const uint8_t* const*>(par + 0x10)) {
                        node = par;
                        par = *reinterpret_cast<const uint8_t* const*>(par + 8);
                    }
                    node = par;
                }
            }

            tl_priv_scratch.FlushAndReset(dst_mod);
        }

        int32_t land_share = *reinterpret_cast<const int32_t*>(est + 0x20);
        if (land_share != 0 && *reinterpret_cast<const int32_t*>(est_def + 0x2D8 + 0x64) > 0) {
            DirectAddCModScaledToDense(dst_mod, est_def + 0x2D8, FixedDiv100(land_share));
        }
    }

    if (scope_ready) {
        fn_scope_dtor(scope_buf);
    }

    uint8_t* agenda = *reinterpret_cast<uint8_t* const*>(country + 0x21C8);
    if (agenda) {
        const uint8_t* agenda_def = *reinterpret_cast<const uint8_t* const*>(agenda);
        if (agenda_def) {
            DirectAddCModToDense(dst_mod, agenda_def + 0x3E0);
        }
    }
}

void __fastcall FastSlot18_Estates(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    if (!country || !dst_mod || dst_mod[0x10] == 0 || tl_slot18_depth > 0 || !IsPureAiCountry(country)) {
        g_orig_slots[18](ctx);
        return;
    }

    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!dst_arr) {
        g_orig_slots[18](ctx);
        return;
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    ++tl_slot18_depth;
    RunFastSlot18Body(ctx);
    --tl_slot18_depth;
    CM_HOT_INC(g_slot18_fast);

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[18], "Slot18");
}

bool IsCountryElector(uintptr_t gs, int16_t cid) {
    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(gs + 0x1650);
    while (node) {
        uint64_t etag = *reinterpret_cast<const uint64_t*>(node);
        if (static_cast<int16_t>(etag >> 32) == cid) return true;
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
    }
    return false;
}

void __fastcall FastSlot38_OwnedProv(SModContext* ctx) {
    uint8_t* country = ctx->country;
    uint8_t* dst_mod = ctx->mod_data + 8;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!country || !dst_mod || !gs || dst_mod[0x10] == 0) {
        g_orig_slots[38](ctx);
        return;
    }

    const uint8_t* cap = *reinterpret_cast<const uint8_t* const*>(country + 0x14B0);
    const bool at_war = (*reinterpret_cast<const uint8_t*>(country + 0x289B) != 0);
    const bool cap_hre = (cap != nullptr) && ((*reinterpret_cast<const uint8_t*>(cap + 0x958) & 0x20u) != 0);
    const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(country + 0x20)) >> 32);
    const int16_t emp_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(gs + 0x15E0)) >> 32);

    if (cap_hre || cid == emp_cid || IsCountryElector(gs, cid) || !IsPureAiCountry(country)) {
        g_orig_slots[38](ctx);
        return;
    }

    const int32_t* owned = *reinterpret_cast<const int32_t* const*>(country + 0x1338);
    int32_t cnt = *reinterpret_cast<const int32_t*>(country + 0x1344);
    const uint8_t* prov_base = *reinterpret_cast<const uint8_t* const*>(gs + eu4::OFF_GameState_Provinces);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* countries = cm ? *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ctry_cnt = (cm && countries) ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    auto* dst_arr = *reinterpret_cast<ModPair* const*>(dst_mod + 0x58);
    if (!prov_base || !dst_arr) {
        g_orig_slots[38](ctx);
        return;
    }

    CalcModVerifySnapshot vsnap;
    if (g_cfg.verify_mode) vsnap.Capture(dst_mod);

    if (!at_war) {
        for (int32_t i = 0; i < cnt; ++i) {
            if (i + 3 < cnt) {
                const uint8_t* pf = prov_base + static_cast<size_t>(owned[i + 3]) * eu4::OFF_Province_Stride;
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x998), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x9F8), _MM_HINT_T0);
            }
            const uint8_t* p = prov_base + static_cast<size_t>(owned[i]) * eu4::OFF_Province_Stride;
            const uint8_t* pm = p + 0x998;
            if (*reinterpret_cast<const int32_t*>(pm + 0x64) > 0) {
                DirectAddCModToDense(dst_mod, pm);
            }
        }
        CM_HOT_INC(g_slot38_fast);
    } else {
        int32_t total_eff = 0;
        int32_t blk_eff   = 0;

        for (int32_t i = 0; i < cnt; ++i) {
            if (i + 3 < cnt) {
                const uint8_t* pf = prov_base + static_cast<size_t>(owned[i + 3]) * eu4::OFF_Province_Stride;
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x3E0), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x468), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x958), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x998), _MM_HINT_T0);
                _mm_prefetch(reinterpret_cast<const char*>(pf + 0x2DF0), _MM_HINT_T0);
            }
            const uint8_t* p = prov_base + static_cast<size_t>(owned[i]) * eu4::OFF_Province_Stride;
            const uint8_t* pm = p + 0x998;
            if (*reinterpret_cast<const int32_t*>(pm + 0x64) > 0) {
                DirectAddCModToDense(dst_mod, pm);
            }

            int32_t dev = *reinterpret_cast<const int32_t*>(p + 0x3E4) +
                          *reinterpret_cast<const int32_t*>(p + 0x3E8) +
                          *reinterpret_cast<const int32_t*>(p + 0x3E0);

            uint64_t own_tag = *reinterpret_cast<const uint64_t*>(p + 0x468);
            int16_t own_cid = static_cast<int16_t>(own_tag >> 32);
            const uint8_t* owner_ctry = (own_cid == cid)
                ? country
                : ((own_cid >= 0 && static_cast<int32_t>(own_cid) < ctry_cnt) ? countries[own_cid] : nullptr);
            if (owner_ctry) {
                const uint8_t* cap_bonus = *reinterpret_cast<const uint8_t* const*>(owner_ctry + 0x9A78);
                if (cap_bonus && *reinterpret_cast<const int32_t*>(owner_ctry + 0x14B8) ==
                                 *reinterpret_cast<const int32_t*>(p + 0x20)) {
                    dev += (*reinterpret_cast<const int32_t*>(cap_bonus + 0x1C) / 1000) * 1000 +
                           (*reinterpret_cast<const int32_t*>(cap_bonus + 0x20) / 1000) * 1000 +
                           (*reinterpret_cast<const int32_t*>(cap_bonus + 0x24) / 1000) * 1000;
                }
            }

            int32_t aut_min = *reinterpret_cast<const int32_t*>(p + 0x2DF0);
            int32_t aut_cur = *reinterpret_cast<const int32_t*>(p + 0x428);
            int32_t aut_max = *reinterpret_cast<const int32_t*>(p + 0x2DF4);
            int32_t aut = (aut_cur > aut_min) ? aut_cur : aut_min;
            if (aut > aut_max) aut = aut_max;
            int32_t aut_frac = FixedDiv100(aut);
            int32_t eff_dev = static_cast<int32_t>(
                (static_cast<int64_t>(1000 - aut_frac) * static_cast<int64_t>(dev)) / 1000LL);
            total_eff += eff_dev;

            bool blk_or_occ = ((p[0x958] & 0x40u) != 0);
            if (!blk_or_occ && (own_tag >> 56) != 0 &&
                *reinterpret_cast<const void* const*>(p + 0x550) != nullptr) {
                uint64_t ctrl_tag = *reinterpret_cast<const uint64_t*>(p + 0x470);
                if (static_cast<uint16_t>(own_tag >> 32) != static_cast<uint16_t>(ctrl_tag >> 32)) {
                    blk_or_occ = true;
                }
            }
            if (blk_or_occ) {
                blk_eff += eff_dev;
            }
        }

        if (total_eff != 0 && ctx->mod_db) {
            int32_t ratio = (blk_eff != 0)
                ? static_cast<int32_t>((static_cast<int64_t>(blk_eff) * 1000LL) / static_cast<int64_t>(total_eff))
                : 0;
            const uint8_t* smod = *reinterpret_cast<const uint8_t* const*>(ctx->mod_db + 0x7E0);
            if (smod) {
                auto** vt = *reinterpret_cast<void***>(const_cast<uint8_t*>(smod));
                auto fn_has = reinterpret_cast<uint8_t(__fastcall*)(const void*)>(vt[0x90 / sizeof(void*)]);
                if (fn_has(smod)) {
                    DirectAddCModScaledToDense(dst_mod, smod, ratio);
                }
            }
        }
        CM_HOT_INC(g_slot38_fast);
        g_slot38_atwar.fetch_add(1u, std::memory_order_relaxed);
    }

    if (g_cfg.verify_mode) vsnap.VerifyAgainstOrig(ctx, dst_mod, g_orig_slots[38], "Slot38");
}

void __fastcall Run120Slots_Hook(SModContext* ctx) {
    CM_HOT_INC(g_pass2_calls);
    const uint8_t* c = (ctx && !g_cfg.verify_mode) ? ctx->country : nullptr;
    if (!c) {
        for (uint32_t i = 0; i < kNumSlots; ++i) {
            g_active_slots[i](ctx);
        }
        return;
    }

    // Exact proven-noop skip bitmask for 120-slot CalcModifiers dispatcher.
    // Every skipped slot's first instructions in eu4.exe return immediately under these exact guards!
    uint64_t skip_lo = 0ULL;
    uint64_t skip_hi = 0ULL;
    const int32_t owned = *reinterpret_cast<const int32_t*>(c + 0x1344u);
    const bool is_dead  = (owned == 0 && c[0x26u] != 7u);
    const uint8_t f2883 = c[0x2883u];
    const uint8_t atwar = c[0x289Bu];

    if (f2883 == 0u)                                                 skip_lo |= (1ULL << 14); // 0x92EB90
    if (*reinterpret_cast<const int32_t*>(c + 0x21A8u) == 0)         skip_lo |= (1ULL << 23); // 0x9304D0
    if (is_dead || c[0x2891u] == 0u)                                 skip_lo |= (1ULL << 32); // 0x932990
    if (c[0xD08u] == 0u || atwar == 0u)                              skip_lo |= (1ULL << 41); // 0x9338D0
    if (owned <= 0)                                                  skip_lo |= (1ULL << 46); // 0x933B00
    if (f2883 != 0u || atwar == 0u)                                  skip_lo |= (1ULL << 54); // 0x934590

    const auto* tribal = *reinterpret_cast<const uint8_t* const*>(c + 0x9A78u);
    if (!tribal || *reinterpret_cast<void* const*>(tribal + 0x48u) == nullptr) {
        skip_hi |= (1ULL << (70 - 64)); // 0x935FF0 -> 0x373BC0 (avoids shared_ptr atomic refcount!)
    }
    if (*reinterpret_cast<void* const*>(c + 0x24C8u) == nullptr) {
        skip_hi |= (1ULL << (105 - 64)); // 0x930510
    }
    if (*reinterpret_cast<const uint64_t*>(c + 0x1A18u) == *reinterpret_cast<const uint64_t*>(c + 0x1A20u)) {
        skip_hi |= (1ULL << (111 - 64)); // FastSlot111_Subjects
    }

    for (uint32_t i = 0; i < 64u; ++i) {
        if ((skip_lo & (1ULL << i)) == 0ULL) g_active_slots[i](ctx);
    }
    for (uint32_t i = 64u; i < kNumSlots; ++i) {
        if ((skip_hi & (1ULL << (i - 64u))) == 0ULL) g_active_slots[i](ctx);
    }
}

static constexpr uint8_t kExpectedLoopBytes[11] = {
    0xFF, 0x13, 0x48, 0x83, 0xC3, 0x08, 0x49, 0x3B, 0xDC, 0x7C, 0xF0
};

struct ProvCalcCtx {
    void* pm;
    void* owner_c;
    void* ctrl_c;
    void* eff_c;
    void* prov;
    void* static_mods;
};
using FnProvCalcSlot  = void(__fastcall*)(ProvCalcCtx* ctx);
using FnGetStaticMods = void*(__fastcall*)();
using FnCtryCheckU8   = uint8_t(__fastcall*)(void* ctry);
using FnGetNameStr    = const uint8_t*(__fastcall*)(const void*);
using FnBoolPtr1      = uint8_t(__fastcall*)(const void*);

FnProvCalcSlot  g_orig_prov_s12   = nullptr;
FnProvCalcSlot  g_orig_prov_s15   = nullptr;
FnProvCalcSlot  g_orig_prov_s21   = nullptr;
FnProvCalcSlot  g_orig_prov_s22   = nullptr;
FnProvCalcSlot  g_orig_prov_s26   = nullptr;
FnProvCalcSlot  g_orig_prov_s33   = nullptr;
using FnS33_A07320 = int32_t*(__fastcall*)(const void* prov, int32_t* out, const int32_t* mod_val);
FnS33_A07320    fn_s33_a07320     = nullptr;
FnGetStaticMods fn_get_static_mod = nullptr;
FnCtryCheckU8   fn_s15_ctry_40d2b0 = nullptr;
const uint8_t*  g_s22_dlc_en_ptr   = nullptr;
const uint8_t*  g_s22_dlc_dis_ptr  = nullptr;
bool            g_prov_s12_installed = false;
bool            g_prov_s15_installed = false;
bool            g_prov_s21_installed = false;
bool            g_prov_s22_installed = false;
bool            g_prov_s26_installed = false;
bool            g_prov_s33_installed = false;

constexpr uint32_t kSnapRingSz   = 32;
constexpr uint32_t kSnapRingMask = kSnapRingSz - 1u;
constexpr uint32_t kMonAreaCap   = 256;
constexpr uint32_t kMonRegionCap = 128;

struct MonSpatialSnap {
    std::atomic<uint32_t> seq{0};
    uint64_t  key        = 0;
    uintptr_t mon_arr    = 0;
    int32_t   mon_cnt    = -1;
    uint32_t  area_cnt   = 0;
    uint32_t  region_cnt = 0;
    bool      overflow   = false;
    uint64_t  prov_bits[1024]{};
    uintptr_t area_set[kMonAreaCap]{};
    uintptr_t region_set[kMonRegionCap]{};
};

__forceinline bool PtrSetInsert(uintptr_t* tbl, uint32_t cap, uintptr_t key, uint32_t& cnt) {
    if (!key) return true;
    const uint32_t mask = cap - 1u;
    uint32_t idx = static_cast<uint32_t>((key * 0x9E3779B97F4A7C15ULL) >> 52) & mask;
    for (uint32_t p = 0; p < cap; ++p) {
        const uint32_t s = (idx + p) & mask;
        if (tbl[s] == key) return true;
        if (tbl[s] == 0u) {
            if (cnt * 4u >= cap * 3u) return false;
            tbl[s] = key;
            ++cnt;
            return true;
        }
    }
    return false;
}

__forceinline bool PtrSetContains(const uintptr_t* tbl, uint32_t cap, uintptr_t key) {
    if (!key) return false;
    const uint32_t mask = cap - 1u;
    uint32_t idx = static_cast<uint32_t>((key * 0x9E3779B97F4A7C15ULL) >> 52) & mask;
    for (uint32_t p = 0; p < cap; ++p) {
        const uintptr_t v = tbl[(idx + p) & mask];
        if (v == key) return true;
        if (v == 0u) return false;
    }
    return false;
}

SRWLOCK                            g_mon_build_lock = SRWLOCK_INIT;
MonSpatialSnap                     g_mon_ring[kSnapRingSz]{};
uint32_t                           g_mon_ring_idx = 0;
std::atomic<const MonSpatialSnap*> g_mon_pub_snap{nullptr};
std::atomic<uint32_t>              g_mon_reloc_epoch{1};

void __fastcall Hook_ProvCalcS12(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->prov || !ctx->pm) {
        g_orig_prov_s12(ctx);
        return;
    }
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
    if (*reinterpret_cast<const uintptr_t*>(prov + 0x3C8) != *reinterpret_cast<const uintptr_t*>(prov + 0x3D0)) {
        const MonSpatialSnap* cur_sp = g_mon_pub_snap.load(std::memory_order_acquire);
        if (cur_sp && pid >= 0 && pid < 65536) {
            const uint32_t sq = cur_sp->seq.load(std::memory_order_acquire);
            if ((sq & 1u) == 0u &&
                ((cur_sp->prov_bits[static_cast<uint32_t>(pid) >> 6] >> (static_cast<uint32_t>(pid) & 63u)) & 1ULL) == 0ULL) {
                g_mon_reloc_epoch.fetch_add(1u, std::memory_order_release);
            }
        }
        g_orig_prov_s12(ctx);
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_prov_s12(ctx);
        return;
    }
    const auto* mon_mgr = *reinterpret_cast<const uint8_t* const*>(gs + 0x25B0);
    if (!mon_mgr) return;
    const auto* mon_arr = *reinterpret_cast<const uint8_t* const*>(mon_mgr + 0x58);
    const int32_t mon_cnt = *reinterpret_cast<const int32_t*>(mon_mgr + 0x64);
    if (mon_cnt <= 0 || !mon_arr) {
        return;
    }

    const uint64_t day_ep  = g_day_epoch.load(std::memory_order_acquire);
    const uint32_t cm_bump = eu4_simcache::GetCountryModGlobalBump();
    const uint32_t rel_ep  = g_mon_reloc_epoch.load(std::memory_order_acquire);
    const uint64_t ses_ep  = eu4_simcache::GetSessionEpoch();
    const uint64_t cur_key = (ses_ep << 40) ^ (day_ep << 20) ^
                             (static_cast<uint64_t>(cm_bump) ^ (static_cast<uint64_t>(rel_ep) * 0x9E3779B1ULL)) ^ 1ULL;
    const uintptr_t arr_u  = reinterpret_cast<uintptr_t>(mon_arr);

    auto try_eval_snap = [&](const MonSpatialSnap* sp, bool& out_covered) -> int {
        if (!sp) return 0;
        const uint32_t sq1 = sp->seq.load(std::memory_order_acquire);
        if ((sq1 & 1u) != 0u) return -1;
        const uint64_t  sk = sp->key;
        const uintptr_t sa = sp->mon_arr;
        const int32_t   sc = sp->mon_cnt;
        if (sk != cur_key || sa != arr_u || sc != mon_cnt) {
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sp->seq.load(std::memory_order_relaxed) != sq1) return -1;
            return 0;
        }
        bool cov = false;
        if (sp->overflow || pid < 0 || pid >= 65536) {
            cov = true;
        } else if (((sp->prov_bits[static_cast<uint32_t>(pid) >> 6] >> (static_cast<uint32_t>(pid) & 63u)) & 1ULL) != 0ULL) {
            cov = true;
        } else if (sp->area_cnt > 0 || sp->region_cnt > 0) {
            const auto* tmpl = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            const uintptr_t area = tmpl ? *reinterpret_cast<const uintptr_t*>(tmpl + 0x40) : 0;
            if (sp->area_cnt > 0 && area && PtrSetContains(sp->area_set, kMonAreaCap, area)) {
                cov = true;
            } else if (sp->region_cnt > 0 && area) {
                const uintptr_t reg = *reinterpret_cast<const uintptr_t*>(area + 0x18);
                if (reg && PtrSetContains(sp->region_set, kMonRegionCap, reg)) {
                    cov = true;
                }
            }
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sp->seq.load(std::memory_order_relaxed) != sq1) return -1;
        out_covered = cov;
        return 1;
    };

    bool covered = false;
    int status = try_eval_snap(g_mon_pub_snap.load(std::memory_order_acquire), covered);
    if (status == 0) {
        AcquireSRWLockExclusive(&g_mon_build_lock);
        const MonSpatialSnap* cur = g_mon_pub_snap.load(std::memory_order_relaxed);
        if (!cur || cur->key != cur_key || cur->mon_arr != arr_u || cur->mon_cnt != mon_cnt) {
            const uint32_t slot = (g_mon_ring_idx + 1u) & kSnapRingMask;
            g_mon_ring_idx = slot;
            MonSpatialSnap& s = g_mon_ring[slot];
            s.seq.fetch_add(1u, std::memory_order_release);
            s.key        = cur_key;
            s.mon_arr    = arr_u;
            s.mon_cnt    = mon_cnt;
            s.area_cnt   = 0;
            s.region_cnt = 0;
            s.overflow   = false;
            std::memset(s.prov_bits, 0, sizeof(s.prov_bits));
            std::memset(s.area_set, 0, sizeof(s.area_set));
            std::memset(s.region_set, 0, sizeof(s.region_set));
            const uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
            if (!prov_base) {
                s.overflow = true;
            } else {
                for (int32_t i = 0; i < mon_cnt; ++i) {
                    const uint8_t* m = mon_arr + static_cast<size_t>(i) * 0x5E8u;
                    const int32_t m_pid = *reinterpret_cast<const int32_t*>(m + 0x5E0);
                    if (m_pid < 0 || m_pid >= 65536) { s.overflow = true; break; }
                    s.prov_bits[static_cast<uint32_t>(m_pid) >> 6] |= (1ULL << (static_cast<uint32_t>(m_pid) & 63u));

                    // Unconditionally index every monument's area & region so Tier 0 -> Tier 1+ upgrades never go stale.
                    const auto* m_prov = reinterpret_cast<const uint8_t*>(
                        prov_base + static_cast<size_t>(m_pid) * eu4::OFF_Province_Stride);
                    const auto* m_tmpl = *reinterpret_cast<const uint8_t* const*>(m_prov + 0x28);
                    const uintptr_t m_area = m_tmpl ? *reinterpret_cast<const uintptr_t*>(m_tmpl + 0x40) : 0;
                    if (m_area) {
                        if (!PtrSetInsert(s.area_set, kMonAreaCap, m_area, s.area_cnt)) {
                            s.overflow = true; break;
                        }
                        const uintptr_t m_reg = *reinterpret_cast<const uintptr_t*>(m_area + 0x18);
                        if (m_reg && !PtrSetInsert(s.region_set, kMonRegionCap, m_reg, s.region_cnt)) {
                            s.overflow = true; break;
                        }
                    }
                }
            }
            s.seq.fetch_add(1u, std::memory_order_release);
            g_mon_pub_snap.store(&s, std::memory_order_release);
        }
        ReleaseSRWLockExclusive(&g_mon_build_lock);
        status = try_eval_snap(g_mon_pub_snap.load(std::memory_order_acquire), covered);
    }

    if (status != 1 || covered) {
        g_orig_prov_s12(ctx);
        return;
    }

    if (g_cfg.verify_mode) {
        const auto* pm_cmod = reinterpret_cast<const uint8_t*>(ctx->pm) + 0x10;
        const uintptr_t ref_end_before = *reinterpret_cast<const uintptr_t*>(pm_cmod + 0x40);
        g_orig_prov_s12(ctx);
        const uintptr_t ref_end_after = *reinterpret_cast<const uintptr_t*>(pm_cmod + 0x40);
        if (ref_end_after != ref_end_before) {
            g_verify_mismatches.fetch_add(1u, std::memory_order_relaxed);
            if (g_cfg.log_path[0]) {
                char msg[200];
                sprintf_s(msg, "[CalcModAccel VERIFY MISMATCH ProvCalcS12] pid=%d added=%zu refs",
                          pid, static_cast<size_t>((ref_end_after - ref_end_before) >> 3));
                eng::log::AppendLinePath(g_cfg.log_path, msg);
            }
        }
    }
}

__forceinline bool IsPureNumericStaticMod(const uint8_t* sm) {
    if (!sm) return false;
    return sm[0xC0] == 0 && sm[0x150] == 0 && sm[0x151] == 0 && sm[0x152] == 0 &&
           *reinterpret_cast<void* const*>(sm + 0xA8) == *reinterpret_cast<void* const*>(sm + 0xB0) &&
           *reinterpret_cast<void* const*>(sm + 0xC8) == *reinterpret_cast<void* const*>(sm + 0xD0) &&
           *reinterpret_cast<void* const*>(sm + 0xE0) == *reinterpret_cast<void* const*>(sm + 0xE8) &&
           *reinterpret_cast<void* const*>(sm + 0xF8) == *reinterpret_cast<void* const*>(sm + 0x100);
}

void __fastcall Hook_ProvCalcS21(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->prov || !ctx->pm || !fn_get_static_mod) {
        g_orig_prov_s21(ctx);
        return;
    }
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    int32_t d = *reinterpret_cast<const int32_t*>(prov + 0x2DF0);
    const int32_t a = *reinterpret_cast<const int32_t*>(prov + 0x428);
    if (a > d) d = a;
    int32_t b = *reinterpret_cast<const int32_t*>(prov + 0x2DF4);
    if (d < b) b = d;

    if (b == 0) {
        const auto* pm = reinterpret_cast<const uint8_t*>(ctx->pm);
        const auto* sm_db = reinterpret_cast<const uint8_t*>(fn_get_static_mod());
        const bool tc_flag = (prov[0x958] & 4u) != 0u;
        const uint8_t* smod1 = sm_db ? *reinterpret_cast<const uint8_t* const*>(sm_db + (tc_flag ? 0x530 : 0x510)) : nullptr;
        const uint8_t* smod2 = sm_db ? *reinterpret_cast<const uint8_t* const*>(sm_db + (tc_flag ? 0x540 : 0x520)) : nullptr;
        if (*reinterpret_cast<const int32_t*>(pm + 0x4A8 + 0x64) == 0 &&
            *reinterpret_cast<const int32_t*>(pm + 0x1AB0 + 0x64) == 0 &&
            IsPureNumericStaticMod(smod1) && IsPureNumericStaticMod(smod2)) {
            if (g_cfg.verify_mode) {
                const auto* pm_cmod = pm + 0x10;
                int32_t before_vals[kMaxModId]{};
                const bool is_flat = (pm_cmod[0x10] != 0);
                const auto* flat_before = is_flat ? *reinterpret_cast<const int32_t* const*>(pm_cmod + 0x58) : nullptr;
                if (flat_before) {
                    for (int32_t k = 0; k < kMaxModId; ++k) {
                        before_vals[k] = (flat_before[k * 2] != kMaxModId) ? flat_before[k * 2 + 1] : 0;
                    }
                }
                g_orig_prov_s21(ctx);
                if (flat_before && pm_cmod[0x10] != 0) {
                    const auto* flat_after = *reinterpret_cast<const int32_t* const*>(pm_cmod + 0x58);
                    for (int32_t k = 0; k < kMaxModId; ++k) {
                        const int32_t av = (flat_after[k * 2] != kMaxModId) ? flat_after[k * 2 + 1] : 0;
                        if (av != before_vals[k]) {
                            g_verify_mismatches.fetch_add(1u, std::memory_order_relaxed);
                            if (g_cfg.log_path[0]) {
                                char msg[200];
                                sprintf_s(msg, "[CalcModAccel VERIFY MISMATCH ProvCalcS21] key=%d before=%d after=%d",
                                          k, before_vals[k], av);
                                eng::log::AppendLinePath(g_cfg.log_path, msg);
                            }
                            break;
                        }
                    }
                }
            }
            return;
        }
    }
    g_orig_prov_s21(ctx);
}

__forceinline void FastAddRefToFlatProv(uint8_t* d, const void* src_v) {
    const auto* s = static_cast<const uint8_t*>(src_v);
    auto* d_arr       = *reinterpret_cast<ModPair* const*>(d + 0x58);
    void** ref_end    = *reinterpret_cast<void** const*>(d + 0x40);
    void** ref_cap    = *reinterpret_cast<void** const*>(d + 0x48);
    const int32_t scnt = *reinterpret_cast<const int32_t*>(s + 0x64);
    if (d[0x10] != 0 && s[0x10] == 0 && d_arr && ref_end < ref_cap) {
        if (scnt <= 0) {
            *ref_end = const_cast<void*>(src_v);
            *reinterpret_cast<void***>(d + 0x40) = ref_end + 1;
            return;
        }
        const auto* s_arr = *reinterpret_cast<const ModPair* const*>(s + 0x58);
        if (s_arr) {
            bool ok = true;
            for (int32_t i = 0; i < scnt; ++i) {
                if (static_cast<uint32_t>(s_arr[i].id) > static_cast<uint32_t>(kMaxModId)) { ok = false; break; }
            }
            if (ok) {
                for (int32_t i = 0; i < scnt; ++i) {
                    const int32_t k = s_arr[i].id;
                    if (k != kMaxModId) {
                        d_arr[k].id   = k;
                        d_arr[k].val += s_arr[i].val;
                    }
                }
                *ref_end = const_cast<void*>(src_v);
                *reinterpret_cast<void***>(d + 0x40) = ref_end + 1;
                return;
            }
        }
    }
    fn_cmod_add(d, src_v);
}

struct ProvSlotVerifySnapshot {
    ModPair before_flat[kMaxModId]{};
    int32_t before_cnt = 0;
    size_t  before_ref_cnt = 0;
    std::vector<ModPair> before_dyn;

    void CaptureBefore(const uint8_t* pm_cmod) {
        before_cnt = *reinterpret_cast<const int32_t*>(pm_cmod + 0x64);
        const auto* arr = *reinterpret_cast<const ModPair* const*>(pm_cmod + 0x58);
        if (arr && pm_cmod[0x10] != 0) {
            std::memcpy(before_flat, arr, sizeof(before_flat));
            if (before_cnt > kMaxModId) {
                before_dyn.assign(arr + kMaxModId, arr + before_cnt);
            }
        }
        const auto* ref_beg = *reinterpret_cast<void* const* const*>(pm_cmod + 0x38);
        const auto* ref_end = *reinterpret_cast<void* const* const*>(pm_cmod + 0x40);
        before_ref_cnt = (ref_beg && ref_end >= ref_beg) ? static_cast<size_t>(ref_end - ref_beg) : 0u;
    }

    void VerifyAgainstOrig(uint8_t* pm_cmod, ProvCalcCtx* ctx, FnProvCalcSlot orig_fn,
                           const char* slot_name, int32_t pid) const {
        if (!pm_cmod || pm_cmod[0x10] == 0) return;
        ModPair fast_flat[kMaxModId]{};
        const int32_t fast_cnt = *reinterpret_cast<const int32_t*>(pm_cmod + 0x64);
        const auto* fast_arr = *reinterpret_cast<const ModPair* const*>(pm_cmod + 0x58);
        if (!fast_arr) return;
        std::memcpy(fast_flat, fast_arr, sizeof(fast_flat));
        std::vector<ModPair> fast_dyn;
        if (fast_cnt > kMaxModId) {
            fast_dyn.assign(fast_arr + kMaxModId, fast_arr + fast_cnt);
        }

        auto** ref_beg = *reinterpret_cast<void** const*>(pm_cmod + 0x38);
        auto** ref_end = *reinterpret_cast<void** const*>(pm_cmod + 0x40);
        const size_t fast_ref_cnt = (ref_beg && ref_end >= ref_beg) ? static_cast<size_t>(ref_end - ref_beg) : 0u;
        const size_t added_n = (fast_ref_cnt > before_ref_cnt) ? (fast_ref_cnt - before_ref_cnt) : 0u;

        struct AddedRefSnap {
            const void* ptr = nullptr;
            std::vector<ModPair> kvs;
        };
        std::vector<AddedRefSnap> fast_refs;
        fast_refs.reserve(added_n);
        for (size_t i = 0; i < added_n; ++i) {
            AddedRefSnap s{};
            s.ptr = ref_beg[before_ref_cnt + i];
            if (s.ptr) {
                const auto* rm = static_cast<const uint8_t*>(s.ptr);
                const int32_t rcnt = *reinterpret_cast<const int32_t*>(rm + 0x64);
                const auto* rarr = *reinterpret_cast<const ModPair* const*>(rm + 0x58);
                if (rcnt > 0 && rarr) s.kvs.assign(rarr, rarr + rcnt);
            }
            fast_refs.push_back(std::move(s));
        }

        auto* dst_arr = *reinterpret_cast<ModPair* const*>(pm_cmod + 0x58);
        std::memcpy(dst_arr, before_flat, sizeof(before_flat));
        if (!before_dyn.empty()) {
            std::memcpy(dst_arr + kMaxModId, before_dyn.data(), before_dyn.size() * sizeof(ModPair));
        }
        *reinterpret_cast<int32_t*>(pm_cmod + 0x64) = before_cnt;
        if (ref_beg) {
            *reinterpret_cast<void***>(pm_cmod + 0x40) = ref_beg + before_ref_cnt;
        }

        orig_fn(ctx);

        const int32_t orig_cnt = *reinterpret_cast<const int32_t*>(pm_cmod + 0x64);
        const auto* orig_arr = *reinterpret_cast<const ModPair* const*>(pm_cmod + 0x58);
        bool mismatch = false;
        char detail[160]{};

        for (int32_t k = 0; k < kMaxModId; ++k) {
            if (orig_arr[k].id != fast_flat[k].id || orig_arr[k].val != fast_flat[k].val) {
                mismatch = true;
                sprintf_s(detail, "flat[%d] fast=(%d,%d) orig=(%d,%d)",
                          k, fast_flat[k].id, fast_flat[k].val, orig_arr[k].id, orig_arr[k].val);
                break;
            }
        }
        if (!mismatch && orig_cnt != fast_cnt) {
            mismatch = true;
            sprintf_s(detail, "cnt fast=%d orig=%d", fast_cnt, orig_cnt);
        }
        if (!mismatch && orig_cnt > kMaxModId) {
            for (int32_t i = kMaxModId; i < orig_cnt; ++i) {
                const size_t di = static_cast<size_t>(i - kMaxModId);
                if (di >= fast_dyn.size() || orig_arr[i].id != fast_dyn[di].id || orig_arr[i].val != fast_dyn[di].val) {
                    mismatch = true;
                    sprintf_s(detail, "dyn[%d] orig=(%d,%d)", i, orig_arr[i].id, orig_arr[i].val);
                    break;
                }
            }
        }
        if (!mismatch) {
            auto** orig_ref_beg = *reinterpret_cast<void** const*>(pm_cmod + 0x38);
            auto** orig_ref_end = *reinterpret_cast<void** const*>(pm_cmod + 0x40);
            const size_t orig_ref_cnt = (orig_ref_beg && orig_ref_end >= orig_ref_beg)
                ? static_cast<size_t>(orig_ref_end - orig_ref_beg) : 0u;
            if (orig_ref_cnt != fast_ref_cnt) {
                mismatch = true;
                sprintf_s(detail, "ref_cnt fast=%zu orig=%zu", fast_ref_cnt, orig_ref_cnt);
            } else {
                for (size_t i = 0; i < added_n; ++i) {
                    const void* op = orig_ref_beg[before_ref_cnt + i];
                    if (op != fast_refs[i].ptr) {
                        mismatch = true;
                        sprintf_s(detail, "ref_ptr[%zu] fast=%p orig=%p", i, fast_refs[i].ptr, op);
                        break;
                    }
                    if (op) {
                        const auto* rm = static_cast<const uint8_t*>(op);
                        const int32_t rcnt = *reinterpret_cast<const int32_t*>(rm + 0x64);
                        const auto* rarr = *reinterpret_cast<const ModPair* const*>(rm + 0x58);
                        if (static_cast<size_t>(rcnt > 0 ? rcnt : 0) != fast_refs[i].kvs.size()) {
                            mismatch = true;
                            sprintf_s(detail, "ref[%zu].kv_cnt fast=%zu orig=%d", i, fast_refs[i].kvs.size(), rcnt);
                            break;
                        }
                        for (int32_t j = 0; j < rcnt; ++j) {
                            if (rarr[j].id != fast_refs[i].kvs[static_cast<size_t>(j)].id ||
                                rarr[j].val != fast_refs[i].kvs[static_cast<size_t>(j)].val) {
                                mismatch = true;
                                sprintf_s(detail, "ref[%zu].kv[%d] fast=(%d,%d) orig=(%d,%d)",
                                          i, j,
                                          fast_refs[i].kvs[static_cast<size_t>(j)].id,
                                          fast_refs[i].kvs[static_cast<size_t>(j)].val,
                                          rarr[j].id, rarr[j].val);
                                break;
                            }
                        }
                        if (mismatch) break;
                    }
                }
            }
        }
        if (mismatch) {
            g_verify_mismatches.fetch_add(1u, std::memory_order_relaxed);
            if (g_cfg.log_path[0] && g_verify_logged.fetch_add(1u, std::memory_order_relaxed) < 64u) {
                char msg[260];
                sprintf_s(msg, "[CalcModAccel VERIFY MISMATCH %s] pid=%d %s", slot_name, pid, detail);
                eng::log::AppendLinePath(g_cfg.log_path, msg);
            }
        }
    }
};

struct S15TermCache {
    static constexpr uint32_t kMaxKv = 32;
    bool    has_mod   = false;
    bool    fast_ok   = false;
    int32_t kv_cnt    = 0;
    int32_t field_154 = -1;
    uint32_t name_len = 0;
    char    name[64]{};
    ModPair kvs[kMaxKv]{};
};

struct S15StaticData {
    S15TermCache prod{};
    S15TermCache tax{};
    S15TermCache manp{};
    S15TermCache dev{};
    bool         has_scaled    = false;
    int32_t      scaled_raw_0d = 0;
    bool         all_fast_ok   = false;
};

struct S15StaticSnap {
    std::atomic<uint32_t> seq{0};
    uint64_t      key   = 0;
    uintptr_t     sm_db = 0;
    S15StaticData data{};
};

__forceinline bool IsEmptyMsvcStr(const uint8_t* s) {
    return *reinterpret_cast<const uint64_t*>(s + 0x10) == 0ULL;
}

bool ExtractS15Term(const uint8_t* sm, S15TermCache& out) {
    out = S15TermCache{};
    if (!sm) return false;
    const auto* vt = *reinterpret_cast<void* const* const*>(sm);
    if (!vt) return false;
    out.has_mod = (reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(sm) != 0);
    if (!out.has_mod) {
        out.fast_ok = true;
        return true;
    }
    if (!IsPureNumericStaticMod(sm) ||
        !IsEmptyMsvcStr(sm + 0x110) || !IsEmptyMsvcStr(sm + 0x130) || !IsEmptyMsvcStr(sm + 0x158)) {
        return false;
    }
    const uint8_t* s_name = reinterpret_cast<FnGetNameStr>(vt[0x40 / 8])(sm);
    if (!s_name) return false;
    const uint64_t slen = *reinterpret_cast<const uint64_t*>(s_name + 0x10);
    if (slen >= sizeof(out.name)) return false;
    const uint64_t scap = *reinterpret_cast<const uint64_t*>(s_name + 0x18);
    const char* sbuf = (scap >= 0x10ULL)
        ? *reinterpret_cast<const char* const*>(s_name)
        : reinterpret_cast<const char*>(s_name);
    if (slen > 0) std::memcpy(out.name, sbuf, static_cast<size_t>(slen));
    out.name[slen] = '\0';
    out.name_len = static_cast<uint32_t>(slen);
    out.field_154 = *reinterpret_cast<const int32_t*>(sm + 0x154);

    const int32_t cnt = *reinterpret_cast<const int32_t*>(sm + 0x64);
    const auto* arr = *reinterpret_cast<const ModPair* const*>(sm + 0x58);
    if (cnt > 0 && !arr) return false;
    int32_t n = 0;
    for (int32_t i = 0; i < cnt; ++i) {
        const int32_t k = arr[i].id;
        if (k == kMaxModId) continue;
        if (k < 0 || k > kMaxModId) return false;
        if (static_cast<uint32_t>(n) >= S15TermCache::kMaxKv) return false;
        out.kvs[n++] = {k, arr[i].val};
    }
    out.kv_cnt = n;
    out.fast_ok = true;
    return true;
}

SRWLOCK                           g_s15_lock = SRWLOCK_INIT;
S15StaticSnap                     g_s15_ring[kSnapRingSz]{};
uint32_t                          g_s15_ring_idx = 0;
std::atomic<const S15StaticSnap*> g_s15_pub_snap{nullptr};

bool ReadS15StaticSnap(const uint8_t* sm_db, S15StaticData& out) {
    const uint64_t ses_ep  = eu4_simcache::GetSessionEpoch();
    const uint64_t day_ep  = g_day_epoch.load(std::memory_order_acquire);
    const uint64_t cur_key = (ses_ep << 32) ^ day_ep ^ 1ULL;
    const uintptr_t smdb_u = reinterpret_cast<uintptr_t>(sm_db);

    auto try_read = [&](const S15StaticSnap* sp) -> int {
        if (!sp) return 0;
        const uint32_t sq1 = sp->seq.load(std::memory_order_acquire);
        if ((sq1 & 1u) != 0u) return -1;
        if (sp->key != cur_key || sp->sm_db != smdb_u) {
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sp->seq.load(std::memory_order_relaxed) != sq1) return -1;
            return 0;
        }
        out = sp->data;
        std::atomic_thread_fence(std::memory_order_acquire);
        return (sp->seq.load(std::memory_order_relaxed) == sq1) ? 1 : -1;
    };

    const int r = try_read(g_s15_pub_snap.load(std::memory_order_acquire));
    if (r == 1) return true;
    if (r < 0)  return false;

    AcquireSRWLockExclusive(&g_s15_lock);
    const S15StaticSnap* cur = g_s15_pub_snap.load(std::memory_order_relaxed);
    if (!cur || cur->key != cur_key || cur->sm_db != smdb_u) {
        const uint32_t slot = (g_s15_ring_idx + 1u) & kSnapRingMask;
        g_s15_ring_idx = slot;
        S15StaticSnap& s = g_s15_ring[slot];
        s.seq.fetch_add(1u, std::memory_order_release);
        s.key   = cur_key;
        s.sm_db = smdb_u;
        s.data  = S15StaticData{};
        const auto* sm_prod   = *reinterpret_cast<const uint8_t* const*>(sm_db + 0x400);
        const auto* sm_tax    = *reinterpret_cast<const uint8_t* const*>(sm_db + 0x3F0);
        const auto* sm_manp   = *reinterpret_cast<const uint8_t* const*>(sm_db + 0x380);
        const auto* sm_dev    = *reinterpret_cast<const uint8_t* const*>(sm_db + 0x3A0);
        const auto* sm_scaled = *reinterpret_cast<const uint8_t* const*>(sm_db + 0x3B0);
        bool ok = ExtractS15Term(sm_prod, s.data.prod) &&
                  ExtractS15Term(sm_tax,  s.data.tax)  &&
                  ExtractS15Term(sm_manp, s.data.manp) &&
                  ExtractS15Term(sm_dev,  s.data.dev);
        if (ok && sm_scaled) {
            const auto* svt = *reinterpret_cast<void* const* const*>(sm_scaled);
            s.data.has_scaled = svt && (reinterpret_cast<FnBoolPtr1>(svt[0x90 / 8])(sm_scaled) != 0);
            if (s.data.has_scaled) {
                int32_t raw0d = 0;
                const auto* sarr = *reinterpret_cast<const ModPair* const*>(sm_scaled + 0x58);
                if (sm_scaled[0x10] != 0) {
                    if (sarr && sarr[0x0D].id == 0x0D) raw0d = sarr[0x0D].val;
                } else {
                    const int32_t scnt = *reinterpret_cast<const int32_t*>(sm_scaled + 0x64);
                    for (int32_t i = 0; i < scnt; ++i) {
                        if (sarr[i].id == 0x0D) { raw0d = sarr[i].val; break; }
                    }
                }
                s.data.scaled_raw_0d = raw0d;
            }
        } else if (!sm_scaled) {
            ok = false;
        }
        s.data.all_fast_ok = ok;
        s.seq.fetch_add(1u, std::memory_order_release);
        g_s15_pub_snap.store(&s, std::memory_order_release);
        cur = &s;
    }
    out = cur->data;
    ReleaseSRWLockExclusive(&g_s15_lock);
    return true;
}

__forceinline bool CanFastPopulateNamedMod(const uint8_t* d, const S15TermCache& tc, int32_t extra_keys) {
    if (d[0x10] != 0) return false;
    const int32_t needed = tc.kv_cnt + extra_keys;
    const int32_t dcap = *reinterpret_cast<const int32_t*>(d + 0x60);
    if (needed > dcap) return false;
    if (needed > 0 && *reinterpret_cast<void* const*>(d + 0x58) == nullptr) return false;
    if (*reinterpret_cast<const uint64_t*>(d + 0x18 + 0x18) < tc.name_len) return false;
    return IsPureNumericStaticMod(d) &&
           IsEmptyMsvcStr(d + 0x110) && IsEmptyMsvcStr(d + 0x130) && IsEmptyMsvcStr(d + 0x158);
}

__forceinline void WriteMsvcStrNoAlloc(uint8_t* dst_s, const char* src, uint32_t slen) {
    const uint64_t dcap = *reinterpret_cast<const uint64_t*>(dst_s + 0x18);
    char* dbuf = (dcap >= 0x10ULL) ? *reinterpret_cast<char* const*>(dst_s) : reinterpret_cast<char*>(dst_s);
    if (slen > 0) std::memcpy(dbuf, src, slen);
    dbuf[slen] = '\0';
    *reinterpret_cast<uint64_t*>(dst_s + 0x10) = slen;
}

__forceinline void SetOrAppendModKey(ModPair* arr, int32_t& cnt, int32_t key, int32_t val) {
    for (int32_t i = 0; i < cnt; ++i) {
        if (arr[i].id == key) {
            arr[i].val = val;
            return;
        }
    }
    arr[cnt++] = {key, val};
}

__forceinline void ApplyS15SimpleTerm(uint8_t* d, const S15TermCache& tc, int32_t scale,
                                      ModPair* pm_flat, void**& ref_end) {
    WriteMsvcStrNoAlloc(d + 0x18, tc.name, tc.name_len);
    *reinterpret_cast<int32_t*>(d + 0x154) = tc.field_154;
    auto* d_arr = *reinterpret_cast<ModPair* const*>(d + 0x58);
    const int32_t n = tc.kv_cnt;
    for (int32_t i = 0; i < n; ++i) {
        const int32_t k = tc.kvs[i].id;
        const int32_t v = tc.kvs[i].val;
        const int32_t sv = (v == 0) ? 0 : static_cast<int32_t>((static_cast<int64_t>(v) * static_cast<int64_t>(scale)) / 1000LL);
        d_arr[i] = {k, sv};
        pm_flat[k].id = k;
        pm_flat[k].val += sv;
    }
    *reinterpret_cast<int32_t*>(d + 0x64) = n;
    *ref_end++ = d;
}

void __fastcall Hook_ProvCalcS15(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->pm || !ctx->prov || !ctx->static_mods || !fn_s15_ctry_40d2b0) {
        g_orig_prov_s15(ctx);
        return;
    }
    auto* pm      = reinterpret_cast<uint8_t*>(ctx->pm);
    auto* pm_cmod = pm + 0x10;
    if (pm_cmod[0x10] == 0) {
        g_orig_prov_s15(ctx);
        return;
    }
    auto* pm_flat = *reinterpret_cast<ModPair* const*>(pm_cmod + 0x58);
    void** ref_end = *reinterpret_cast<void** const*>(pm_cmod + 0x40);
    void** ref_cap = *reinterpret_cast<void** const*>(pm_cmod + 0x48);
    if (!pm_flat || static_cast<size_t>(ref_cap - ref_end) < 4u) {
        g_orig_prov_s15(ctx);
        return;
    }

    S15StaticData snap{};
    if (!ReadS15StaticSnap(reinterpret_cast<const uint8_t*>(ctx->static_mods), snap) || !snap.all_fast_ok) {
        g_orig_prov_s15(ctx);
        return;
    }

    if (snap.has_scaled) {
        const uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModHookMgr);
        if (mgr && *reinterpret_cast<void* const*>(mgr + 0x520) != nullptr) {
            g_orig_prov_s15(ctx);
            return;
        }
    }

    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ccnt = (cm && carr) ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    const uint64_t own_tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
    const int16_t own_cid = static_cast<int16_t>(own_tag >> 32);
    if (!carr || own_cid < 0 || static_cast<int32_t>(own_cid) >= ccnt) {
        g_orig_prov_s15(ctx);
        return;
    }
    auto* owner_c = reinterpret_cast<uint8_t*>(carr[own_cid]);
    if (!owner_c) {
        g_orig_prov_s15(ctx);
        return;
    }

    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
    const auto* cap_bonus = *reinterpret_cast<const uint8_t* const*>(owner_c + 0x9A78);
    const bool is_cap = (cap_bonus != nullptr && *reinterpret_cast<const int32_t*>(owner_c + 0x14B8) == pid);

    const int32_t prod_val = *reinterpret_cast<const int32_t*>(prov + 0x3E8)
        + (is_cap ? (*reinterpret_cast<const int32_t*>(cap_bonus + 0x20) / 1000) * 1000 : 0);
    const int32_t tax_val  = *reinterpret_cast<const int32_t*>(prov + 0x3E4)
        + (is_cap ? (*reinterpret_cast<const int32_t*>(cap_bonus + 0x1C) / 1000) * 1000 : 0);
    const int32_t manp_val = *reinterpret_cast<const int32_t*>(prov + 0x3E0)
        + (is_cap ? (*reinterpret_cast<const int32_t*>(cap_bonus + 0x24) / 1000) * 1000 : 0);
    const int32_t dev_val  = tax_val + prod_val + manp_val;

    const bool do_prod = (prod_val > 0 && snap.prod.has_mod);
    const bool do_tax  = (tax_val  > 0 && snap.tax.has_mod);
    const bool do_manp = (manp_val > 0 && snap.manp.has_mod);
    const bool do_dev  = (dev_val  > 0 && snap.dev.has_mod);

    if ((do_prod && !CanFastPopulateNamedMod(pm + 0xC00, snap.prod, 0)) ||
        (do_tax  && !CanFastPopulateNamedMod(pm + 0xA88, snap.tax,  0)) ||
        (do_manp && !CanFastPopulateNamedMod(pm + 0xD78, snap.manp, 0)) ||
        (do_dev  && !CanFastPopulateNamedMod(pm + 0xEF0, snap.dev,  3))) {
        g_orig_prov_s15(ctx);
        return;
    }

    ProvSlotVerifySnapshot vsnap{};
    if (g_cfg.verify_mode) vsnap.CaptureBefore(pm_cmod);

    if (do_prod) ApplyS15SimpleTerm(pm + 0xC00, snap.prod, prod_val, pm_flat, ref_end);
    if (do_tax)  ApplyS15SimpleTerm(pm + 0xA88, snap.tax,  tax_val,  pm_flat, ref_end);
    if (do_manp) ApplyS15SimpleTerm(pm + 0xD78, snap.manp, manp_val, pm_flat, ref_end);
    if (do_dev) {
        uint8_t* d = pm + 0xEF0;
        WriteMsvcStrNoAlloc(d + 0x18, snap.dev.name, snap.dev.name_len);
        *reinterpret_cast<int32_t*>(d + 0x154) = snap.dev.field_154;
        auto* d_arr = *reinterpret_cast<ModPair* const*>(d + 0x58);
        int32_t cnt = snap.dev.kv_cnt;
        for (int32_t i = 0; i < cnt; ++i) {
            const int32_t k = snap.dev.kvs[i].id;
            const int32_t v = snap.dev.kvs[i].val;
            const int32_t sv = (v == 0) ? 0 : static_cast<int32_t>((static_cast<int64_t>(v) * static_cast<int64_t>(dev_val)) / 1000LL);
            d_arr[i] = {k, sv};
        }
        if (snap.has_scaled) {
            const int32_t dev_int = dev_val / 1000;
            const int32_t decades = dev_int / 10;
            const int32_t rem     = dev_int - decades * 10;
            const int64_t r8_num  = static_cast<int64_t>(decades * 1000) * static_cast<int64_t>((rem + 1) * 1000);
            const int32_t r8d     = static_cast<int32_t>(r8_num / 1000LL);
            const int32_t tri     = ((decades - 1) * decades) / 2;
            const int32_t scaled_amt = tri * 10000 + r8d;
            const int32_t val_0d = (scaled_amt == 0 || snap.scaled_raw_0d == 0)
                ? 0
                : static_cast<int32_t>((static_cast<int64_t>(snap.scaled_raw_0d) * static_cast<int64_t>(scaled_amt)) / 1000LL);
            SetOrAppendModKey(d_arr, cnt, 0x0D, val_0d);
        }
        const bool has_owner = ((own_tag >> 56) != 0);
        if (!has_owner || *reinterpret_cast<const uintptr_t*>(prov + 0x550) == 0) {
            SetOrAppendModKey(d_arr, cnt, 0x37, 0);
            SetOrAppendModKey(d_arr, cnt, 0x31, 0);
        }
        if (!has_owner || fn_s15_ctry_40d2b0(owner_c) != 0) {
            SetOrAppendModKey(d_arr, cnt, 0x31, 0);
        }
        *reinterpret_cast<int32_t*>(d + 0x64) = cnt;
        for (int32_t i = 0; i < cnt; ++i) {
            const int32_t k = d_arr[i].id;
            pm_flat[k].id = k;
            pm_flat[k].val += d_arr[i].val;
        }
        *ref_end++ = d;
    }

    *reinterpret_cast<void***>(pm_cmod + 0x40) = ref_end;

    if (g_cfg.verify_mode) {
        vsnap.VerifyAgainstOrig(pm_cmod, ctx, g_orig_prov_s15, "ProvCalcS15", pid);
    }
}

struct S22MrData {
    static constexpr uint32_t kCap = 64;
    uint32_t mr_cnt   = 0;
    bool     overflow = false;
    int16_t  mr_cids[kCap]{};
};

struct S22MrSnap {
    std::atomic<uint32_t> seq{0};
    uint64_t  key    = 0;
    uintptr_t mr_beg = 0;
    uintptr_t mr_end = 0;
    S22MrData data{};
};

SRWLOCK                       g_s22_mr_lock = SRWLOCK_INIT;
S22MrSnap                     g_s22_mr_ring[kSnapRingSz]{};
uint32_t                      g_s22_mr_ring_idx = 0;
std::atomic<const S22MrSnap*> g_s22_mr_pub_snap{nullptr};

bool ReadS22MrSnap(uintptr_t mr_beg, uintptr_t mr_end, S22MrData& out) {
    const uint64_t ses_ep  = eu4_simcache::GetSessionEpoch();
    const uint64_t day_ep  = g_day_epoch.load(std::memory_order_acquire);
    const uint32_t cm_bump = eu4_simcache::GetCountryModGlobalBump();
    const uint64_t cur_key = (ses_ep << 40) ^ (day_ep << 20) ^ static_cast<uint64_t>(cm_bump) ^ 1ULL;

    auto try_read = [&](const S22MrSnap* sp) -> int {
        if (!sp) return 0;
        const uint32_t sq1 = sp->seq.load(std::memory_order_acquire);
        if ((sq1 & 1u) != 0u) return -1;
        if (sp->key != cur_key || sp->mr_beg != mr_beg || sp->mr_end != mr_end) {
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sp->seq.load(std::memory_order_relaxed) != sq1) return -1;
            return 0;
        }
        out = sp->data;
        std::atomic_thread_fence(std::memory_order_acquire);
        return (sp->seq.load(std::memory_order_relaxed) == sq1) ? 1 : -1;
    };

    const int r = try_read(g_s22_mr_pub_snap.load(std::memory_order_acquire));
    if (r == 1) return true;
    if (r < 0)  return false;

    AcquireSRWLockExclusive(&g_s22_mr_lock);
    const S22MrSnap* cur = g_s22_mr_pub_snap.load(std::memory_order_relaxed);
    if (!cur || cur->key != cur_key || cur->mr_beg != mr_beg || cur->mr_end != mr_end) {
        const uint32_t slot = (g_s22_mr_ring_idx + 1u) & kSnapRingMask;
        g_s22_mr_ring_idx = slot;
        S22MrSnap& s = g_s22_mr_ring[slot];
        s.seq.fetch_add(1u, std::memory_order_release);
        s.key    = cur_key;
        s.mr_beg = mr_beg;
        s.mr_end = mr_end;
        s.data   = S22MrData{};
        const auto* p  = reinterpret_cast<const uint8_t* const*>(mr_beg);
        const auto* pe = reinterpret_cast<const uint8_t* const*>(mr_end);
        for (; p < pe; ++p) {
            if (!*p) continue;
            if (s.data.mr_cnt >= S22MrData::kCap) { s.data.overflow = true; break; }
            const uint64_t mtag = *reinterpret_cast<const uint64_t*>(*p + 0x20);
            s.data.mr_cids[s.data.mr_cnt++] = static_cast<int16_t>(mtag >> 32);
        }
        s.seq.fetch_add(1u, std::memory_order_release);
        g_s22_mr_pub_snap.store(&s, std::memory_order_release);
        cur = &s;
    }
    out = cur->data;
    ReleaseSRWLockExclusive(&g_s22_mr_lock);
    return true;
}

__forceinline int32_t CalcMrTradePowerShare(const uint8_t* tn, int16_t mr_cid) {
    if (!tn || mr_cid < 0) return 0;
    const int64_t total_tp = *reinterpret_cast<const int32_t*>(tn + 0xC8);
    if (total_tp == 0) return 0;
    const auto* arr = *reinterpret_cast<const uint8_t* const*>(tn + 0x18);
    if (!arr) return 0;
    const uint8_t* e = arr + static_cast<ptrdiff_t>(mr_cid) * 0xC0;
    const int64_t v44 = *reinterpret_cast<const int32_t*>(e + 0x44);
    const int64_t v4c = *reinterpret_cast<const int32_t*>(e + 0x4C);
    const int32_t prod = static_cast<int32_t>((v44 * v4c) / 1000LL);
    int32_t r8d = (prod > 0) ? prod : 0;
    const int32_t v48 = *reinterpret_cast<const int32_t*>(e + 0x48);
    if (v48 < r8d) r8d = v48;
    r8d += (*reinterpret_cast<const int32_t*>(e + 0x54) - *reinterpret_cast<const int32_t*>(e + 0x50));
    const int32_t share = static_cast<int32_t>((static_cast<int64_t>(r8d) * 1000LL) / total_tp);
    if (share < 0) return 0;
    return (share > 1000) ? 1000 : share;
}

void __fastcall Hook_ProvCalcS22(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->pm || !ctx->prov || !fn_get_static_mod || !g_s22_dlc_en_ptr || !g_s22_dlc_dis_ptr) {
        g_orig_prov_s22(ctx);
        return;
    }
    auto* pm_cmod = reinterpret_cast<uint8_t*>(ctx->pm) + 0x10;
    if (pm_cmod[0x10] == 0) {
        g_orig_prov_s22(ctx);
        return;
    }
    if (*g_s22_dlc_en_ptr == 0 || *g_s22_dlc_dis_ptr != 0) {
        g_orig_prov_s22(ctx);
        return;
    }
    const auto* prov = reinterpret_cast<const uint8_t*>(ctx->prov);
    const auto* good = *reinterpret_cast<const uint8_t* const*>(prov + 0x458);
    if (!good) {
        g_orig_prov_s22(ctx);
        return;
    }
    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);

    if (good[0x80] != 0) {
        ProvSlotVerifySnapshot vsnap{};
        if (g_cfg.verify_mode) vsnap.CaptureBefore(pm_cmod);
        FastAddRefToFlatProv(pm_cmod, good + 0x1A0);
        if (g_cfg.verify_mode) {
            vsnap.VerifyAgainstOrig(pm_cmod, ctx, g_orig_prov_s22, "ProvCalcS22_G80", pid);
        }
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!gs || !cm) {
        g_orig_prov_s22(ctx);
        return;
    }

    const auto* tn = *reinterpret_cast<const uint8_t* const*>(prov + 0xE8);

    if ((prov[0x958] & 4u) == 0u && tn &&
        *reinterpret_cast<const int32_t*>(tn + 0xCC) != 0 &&
        *reinterpret_cast<const uintptr_t*>(tn + 0x58) != *reinterpret_cast<const uintptr_t*>(tn + 0x60)) {
        g_orig_prov_s22(ctx);
        return;
    }

    const uintptr_t mr_beg = *reinterpret_cast<const uintptr_t*>(gs + 0x1D30);
    const uintptr_t mr_end = *reinterpret_cast<const uintptr_t*>(gs + 0x1D38);
    if (mr_beg && mr_end > mr_beg) {
        S22MrData mr_snap{};
        if (!ReadS22MrSnap(mr_beg, mr_end, mr_snap) || mr_snap.overflow) {
            g_orig_prov_s22(ctx);
            return;
        }
        if (mr_snap.mr_cnt > 0 && tn && *reinterpret_cast<const int32_t*>(tn + 0xC8) != 0) {
            const int16_t own_cid = static_cast<int16_t>(*reinterpret_cast<const uint64_t*>(prov + 0x468) >> 32);
            int32_t mr_sum = 0;
            for (uint32_t i = 0; i < mr_snap.mr_cnt; ++i) {
                const int16_t mcid = mr_snap.mr_cids[i];
                if (mcid == own_cid) continue;
                mr_sum += CalcMrTradePowerShare(tn, mcid);
            }
            if (mr_sum > 0) {
                g_orig_prov_s22(ctx);
                return;
            }
        }
    }

    ProvSlotVerifySnapshot vsnap{};
    if (g_cfg.verify_mode) vsnap.CaptureBefore(pm_cmod);

    FastAddRefToFlatProv(pm_cmod, good + 0x1A0);

    const uint32_t good_idx = *reinterpret_cast<const uint32_t*>(good + 0x78);
    const auto* leader_arr = *reinterpret_cast<const uint64_t* const*>(gs + 0x1DB8);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int32_t ccnt = carr ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    if (leader_arr && carr) {
        const int16_t leader_cid = static_cast<int16_t>(leader_arr[good_idx] >> 32);
        if (leader_cid >= 0 && static_cast<int32_t>(leader_cid) < ccnt &&
            reinterpret_cast<void*>(carr[leader_cid]) == ctx->owner_c) {
            const auto* sm_db = reinterpret_cast<const uint8_t*>(fn_get_static_mod());
            if (sm_db) {
                const void* mod800 = *reinterpret_cast<const void* const*>(sm_db + 0x800);
                if (mod800) {
                    const auto* vt = *reinterpret_cast<void* const* const*>(mod800);
                    if (vt && reinterpret_cast<FnBoolPtr1>(vt[0x90 / 8])(mod800) != 0) {
                        FastAddRefToFlatProv(pm_cmod, mod800);
                    }
                }
            }
        }
    }

    if (g_cfg.verify_mode) {
        vsnap.VerifyAgainstOrig(pm_cmod, ctx, g_orig_prov_s22, "ProvCalcS22", pid);
    }
}

// ProvCalcS26 (+0x95FD00, slot 26 in ProvCalc36) — check owner_c+0x17C4 <= 0 FIRST,
// bypassing DLC/TLS check + GetStaticModifiers() + virtual call [sm+0x410]->vtable+0x90!
void __fastcall Hook_ProvCalcS26(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->owner_c) {
        g_orig_prov_s26(ctx);
        return;
    }
    const auto* oc = reinterpret_cast<const uint8_t*>(ctx->owner_c);
    if (*reinterpret_cast<const int32_t*>(oc + 0x17C4u) <= 0) {
        if (g_cfg.verify_mode && ctx->pm) {
            ProvSlotVerifySnapshot vsnap{};
            auto* pm_cmod = reinterpret_cast<uint8_t*>(ctx->pm) + 0x10;
            vsnap.CaptureBefore(pm_cmod);
            const int32_t pid = ctx->prov ? *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ctx->prov) + 0x20) : 0;
            vsnap.VerifyAgainstOrig(pm_cmod, ctx, g_orig_prov_s26, "ProvCalcS26", pid);
        }
        return;
    }
    g_orig_prov_s26(ctx);
}

// ProvCalcS33 (+0x95F9A0, slot 33 in ProvCalc36) — read mod_id 0x0A directly
// from ctx->pm+0x10 flat table (avoiding 0x8E6BD0 call) and early-out when val <= 0!
void __fastcall Hook_ProvCalcS33(ProvCalcCtx* ctx) {
    if (!ctx || !ctx->pm || !ctx->prov || !fn_s33_a07320 || !eu4::RVA_g_ModDefTable) {
        g_orig_prov_s33(ctx);
        return;
    }
    auto* pm_cmod = reinterpret_cast<uint8_t*>(ctx->pm) + 0x10;
    const auto* pairs = *reinterpret_cast<const int32_t* const*>(pm_cmod + 0x58u);
    int32_t raw = 0;
    if (pm_cmod[0x10u] != 0u) {
        if (pairs) raw = pairs[0x0A * 2 + 1];
    } else {
        const int32_t sz = *reinterpret_cast<const int32_t*>(pm_cmod + 0x64u);
        if (sz > 0 && pairs) {
            for (int32_t i = 0; i < sz; ++i) {
                if (pairs[static_cast<int64_t>(i) * 2] == 0x0A) {
                    raw = pairs[static_cast<int64_t>(i) * 2 + 1];
                    break;
                }
            }
        }
    }
    int32_t mod_val = raw;
    const uintptr_t def_tbl = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModDefTable);
    void* clamp_obj = def_tbl
        ? *reinterpret_cast<void* const*>(def_tbl + static_cast<uint64_t>(0x0Au) * 96ULL + 0x40ULL)
        : nullptr;
    if (clamp_obj) {
        using FnClamp = void(__fastcall*)(void*, int32_t*, const void*, const int32_t*);
        auto* vt = *reinterpret_cast<void* const* const*>(clamp_obj);
        reinterpret_cast<FnClamp>(vt[1])(clamp_obj, &mod_val, pm_cmod, &raw);
    }

    int32_t val = 0;
    fn_s33_a07320(ctx->prov, &val, &mod_val);
    if (val <= 0) {
        if (g_cfg.verify_mode) {
            ProvSlotVerifySnapshot vsnap{};
            vsnap.CaptureBefore(pm_cmod);
            const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(ctx->prov) + 0x20);
            vsnap.VerifyAgainstOrig(pm_cmod, ctx, g_orig_prov_s33, "ProvCalcS33", pid);
        }
        return;
    }
    g_orig_prov_s33(ctx);
}

// ProvCalc36[27] (+0x95FE20 -> +0xB44F50) — skip std::unordered_set heap alloc/free
// when the small array count *(int32_t*)(rcx + 0x14) == 0 (proven 100% no-op in 0xB44F50!).
using FnProvCalcS27 = void(__fastcall*)(void* list_obj, void* a2, void* a3, void* a4);
FnProvCalcS27 g_orig_prov_s27      = nullptr;
bool          g_prov_s27_installed = false;

void __fastcall Hook_ProvCalcS27(void* list_obj, void* a2, void* a3, void* a4) {
    if (list_obj && *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(list_obj) + 0x14u) == 0) {
        g_wn_s27_skips.fetch_add(1u, std::memory_order_relaxed);
        if (g_cfg.verify_mode) {
            g_orig_prov_s27(list_obj, a2, a3, a4);
        }
        return;
    }
    g_orig_prov_s27(list_obj, a2, a3, a4);
}

}

void NotifyCalcModDayTick() {
    g_day_epoch.fetch_add(1u, std::memory_order_release);
}

bool InitCalcModAccel(uintptr_t eu4_base, const CalcModAccelConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    if (!cfg.enabled || !eu4_base) return false;

    fn_cmod_add        = reinterpret_cast<FnCModAdd>(eu4_base + eu4::RVA_Fn_CModAddRef);
    fn_get_infscale    = reinterpret_cast<FnGetInfScale>(eu4_base + eu4::RVA_Fn_GetInfScale);
    fn_get_inf         = reinterpret_cast<FnGetInf>(eu4_base + eu4::RVA_Fn_GetInf);
    fn_is_hidden       = reinterpret_cast<FnIsModHidden>(eu4_base + eu4::RVA_Fn_IsModHidden);
    fn_scope_ctor      = reinterpret_cast<FnScopeCtor>(eu4_base + eu4::RVA_Fn_ScopeRootCtor);
    fn_scope_dtor      = reinterpret_cast<FnScopeDtor>(eu4_base + eu4::RVA_CScope_Dtor);
    fn_is_mod_dlcdis   = reinterpret_cast<FnIsModDlcDis>(eu4_base + eu4::RVA_Fn_IsModDlcDis);
    fn_get_tg_db       = reinterpret_cast<FnGetTradeGoodDb>(eu4_base + eu4::RVA_Fn_GetTradeGoodDb);
    fn_tg_check        = reinterpret_cast<FnTradeGoodChk>(eu4_base + eu4::RVA_Fn_TradeGoodChk);
    fn_get_prof_mgr    = reinterpret_cast<FnGetProfMgr>(eu4_base + eu4::RVA_Fn_GetProfMgr);
    fn_get_tech_mgr    = reinterpret_cast<FnGetTechMgr>(eu4_base + eu4::RVA_Fn_GetTechMgr);
    fn_get_date_year   = reinterpret_cast<FnGetDateYear>(eu4_base + eu4::RVA_Fn_GetDateYear);
    fn_smallarr_resize = reinterpret_cast<FnSmallArrResize>(eu4_base + eu4::RVA_Fn_SmallArrResize);

    uintptr_t patch_site = eu4_base + eu4::RVA_CalcMod_LoopSite;
    if (!perf_hook::CheckPrologue(patch_site, kExpectedLoopBytes, sizeof(kExpectedLoopBytes))) {
        return false;
    }

    const auto* rdata_tbl = reinterpret_cast<const FnSlot*>(eu4_base + eu4::RVA_CalcMod_SlotTable120);
    for (uint32_t i = 0; i < kNumSlots; ++i) {
        g_orig_slots[i]   = rdata_tbl[i];
        g_active_slots[i] = rdata_tbl[i];
    }

    if (cfg.fast_slot4_ai)  g_active_slots[4]   = &FastSlot4_PatriarchAuth;
    if (cfg.fast_slot7_ai)  g_active_slots[7]   = &FastSlot7_TimedMods;
    if (cfg.fast_slot17)    g_active_slots[17]  = &FastSlot17_CountryFlagsMods;
    if (cfg.fast_slot18_ai) g_active_slots[18]  = &FastSlot18_Estates;
    if (cfg.fast_slot28_ai) g_active_slots[28]  = &FastSlot28_TechIdeas;
    if (cfg.fast_slot38)    g_active_slots[38]  = &FastSlot38_OwnedProv;
    if (cfg.fast_slot48_ai) g_active_slots[48]  = &FastSlot48_PowerProj;
    if (cfg.fast_slot80)    g_active_slots[80]  = &FastSlot80_TradingIn;
    if (cfg.fast_slot82_ai) g_active_slots[82]  = &FastSlot82_Prof;
    if (cfg.fast_slot111)   g_active_slots[111] = &FastSlot111_Subjects;

    uint8_t relay_code[32]{};
    relay_code[0]  = 0xFF; relay_code[1]  = 0x15; relay_code[2]  = 0x0A; relay_code[3]  = 0; relay_code[4]  = 0; relay_code[5]  = 0;
    relay_code[6]  = 0xFF; relay_code[7]  = 0x25; relay_code[8]  = 0x0C; relay_code[9]  = 0; relay_code[10] = 0; relay_code[11] = 0;
    relay_code[12] = 0xCC; relay_code[13] = 0xCC; relay_code[14] = 0xCC; relay_code[15] = 0xCC;
    uintptr_t dst_fn  = reinterpret_cast<uintptr_t>(&Run120Slots_Hook);
    uintptr_t ret_rip = patch_site + sizeof(kExpectedLoopBytes);
    std::memcpy(relay_code + 16, &dst_fn, 8);
    std::memcpy(relay_code + 24, &ret_rip, 8);

    void* relay = perf_hook::AllocNearStub(sizeof(relay_code));
    if (!relay) return false;
    std::memcpy(relay, relay_code, sizeof(relay_code));

    if (!perf_hook::InstallRawNear5Jump("CalcMod_120SlotLoop", patch_site,
            kExpectedLoopBytes, sizeof(kExpectedLoopBytes), relay)) {
        return false;
    }

    g_dispatcher_installed = true;

    fn_get_static_mod = reinterpret_cast<FnGetStaticMods>(eu4_base + eu4::RVA_Fn_GetStaticMods);
    if (cfg.v4_daily_monthly) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS12.rva,
                                     eu4::kHookProvCalcS12.prologue, eu4::kHookProvCalcS12.len)) {
            g_prov_s12_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS12, &Hook_ProvCalcS12, &g_orig_prov_s12);
        }
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS15.rva,
                                     eu4::kHookProvCalcS15.prologue, eu4::kHookProvCalcS15.len)) {
            static constexpr uint8_t kS15PreBytes[11] = {
                0x48, 0x8B, 0x88, 0x18, 0x01, 0x00, 0x00, 0x4A, 0x8B, 0x0C, 0xC1
            };
            static constexpr uint8_t kS15PostBytes[4] = {0x84, 0xC0, 0x74, 0x15};
            const auto* s15_code = reinterpret_cast<const uint8_t*>(eu4_base + eu4::kHookProvCalcS15.rva);
            if (std::memcmp(s15_code + 0x34B, kS15PreBytes, sizeof(kS15PreBytes)) == 0 &&
                s15_code[0x356] == 0xE8u &&
                std::memcmp(s15_code + 0x35B, kS15PostBytes, sizeof(kS15PostBytes)) == 0) {
                int32_t rel = 0;
                std::memcpy(&rel, s15_code + 0x357, 4);
                fn_s15_ctry_40d2b0 = reinterpret_cast<FnCtryCheckU8>(
                    eu4_base + eu4::kHookProvCalcS15.rva + 0x35Bu + static_cast<intptr_t>(rel));
                g_prov_s15_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS15, &Hook_ProvCalcS15, &g_orig_prov_s15);
            }
        }
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS21.rva,
                                     eu4::kHookProvCalcS21.prologue, eu4::kHookProvCalcS21.len)) {
            g_prov_s21_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS21, &Hook_ProvCalcS21, &g_orig_prov_s21);
        }
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS22.rva,
                                     eu4::kHookProvCalcS22.prologue, eu4::kHookProvCalcS22.len)) {
            const auto* s22_code = reinterpret_cast<const uint8_t*>(eu4_base + eu4::kHookProvCalcS22.rva);
            if (s22_code[0x1B] == 0x80u && s22_code[0x1C] == 0x3Du && s22_code[0x21] == 0x00u &&
                s22_code[0x2B] == 0x80u && s22_code[0x2C] == 0x3Du && s22_code[0x31] == 0x00u) {
                int32_t disp_en = 0, disp_dis = 0;
                std::memcpy(&disp_en,  s22_code + 0x1D, 4);
                std::memcpy(&disp_dis, s22_code + 0x2D, 4);
                g_s22_dlc_en_ptr  = reinterpret_cast<const uint8_t*>(
                    eu4_base + eu4::kHookProvCalcS22.rva + 0x22u + static_cast<intptr_t>(disp_en));
                g_s22_dlc_dis_ptr = reinterpret_cast<const uint8_t*>(
                    eu4_base + eu4::kHookProvCalcS22.rva + 0x32u + static_cast<intptr_t>(disp_dis));
                g_prov_s22_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS22, &Hook_ProvCalcS22, &g_orig_prov_s22);
            }
        }
        if (eu4::kHookProvCalcS26.rva && eu4::kHookProvCalcS26.near_len >= 5u &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS26.rva,
                                     eu4::kHookProvCalcS26.prologue, eu4::kHookProvCalcS26.len)) {
            g_prov_s26_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS26, &Hook_ProvCalcS26, &g_orig_prov_s26);
        }
        if (eu4::kHookProvCalcS33.rva && eu4::kHookProvCalcS33.near_len >= 5u && eu4::RVA_Fn_S33_A07320 &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS33.rva,
                                     eu4::kHookProvCalcS33.prologue, eu4::kHookProvCalcS33.len)) {
            fn_s33_a07320 = reinterpret_cast<FnS33_A07320>(eu4_base + eu4::RVA_Fn_S33_A07320);
            g_prov_s33_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS33, &Hook_ProvCalcS33, &g_orig_prov_s33);
        }
        if (eu4::kHookProvCalcS27.rva && eu4::kHookProvCalcS27.near_len >= 5u &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookProvCalcS27.rva,
                                     eu4::kHookProvCalcS27.prologue, eu4::kHookProvCalcS27.len)) {
            g_prov_s27_installed = eu4::InstallNear5Typed(eu4_base, eu4::kHookProvCalcS27, &Hook_ProvCalcS27, &g_orig_prov_s27);
        }
    }

    if (cfg.log_path[0]) {
        char buf[512];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [CalcModAccel] 120-Slot Dispatcher=OK (S4=%d S7=%d S17=%d S18=%d S28=%d S38=%d S48=%d S80=%d S82=%d S111=%d, ProvS12=%s S15=%s S21=%s S22=%s S26=%s S27=%s S33=%s, ver=%d)",
                  cfg.fast_slot4_ai ? 1 : 0, cfg.fast_slot7_ai ? 1 : 0, cfg.fast_slot17 ? 1 : 0,
                  cfg.fast_slot18_ai ? 1 : 0, cfg.fast_slot28_ai ? 1 : 0, cfg.fast_slot38 ? 1 : 0,
                  cfg.fast_slot48_ai ? 1 : 0, cfg.fast_slot80 ? 1 : 0, cfg.fast_slot82_ai ? 1 : 0,
                  cfg.fast_slot111 ? 1 : 0,
                  g_prov_s12_installed ? "OK" : "OFF", g_prov_s15_installed ? "OK" : "OFF",
                  g_prov_s21_installed ? "OK" : "OFF", g_prov_s22_installed ? "OK" : "OFF",
                  g_prov_s26_installed ? "OK" : "OFF", g_prov_s27_installed ? "OK" : "OFF",
                  g_prov_s33_installed ? "OK" : "OFF",
                  cfg.verify_mode ? 1 : 0);
        eng::log::AppendLinePath(cfg.log_path, buf);
    }
    return true;
}

void ShutdownCalcModAccel(bool process_terminating) {
    (void)process_terminating;
    g_dispatcher_installed = false;
    g_prov_s12_installed   = false;
    g_prov_s15_installed   = false;
    g_prov_s21_installed   = false;
    g_prov_s22_installed   = false;
    g_prov_s26_installed   = false;
    g_prov_s27_installed   = false;
    g_prov_s33_installed   = false;
}

CalcModAccelStats GetCalcModAccelStats() {
    CalcModAccelStats s{};
    s.pass2_calls        = g_pass2_calls.load(std::memory_order_relaxed);
    s.slot4_fast_calls   = g_slot4_fast.load(std::memory_order_relaxed);
    s.slot7_fast_calls   = g_slot7_fast.load(std::memory_order_relaxed);
    s.slot17_fast_calls  = g_slot17_fast.load(std::memory_order_relaxed);
    s.slot18_fast_calls  = g_slot18_fast.load(std::memory_order_relaxed);
    s.slot28_fast_calls  = g_slot28_fast.load(std::memory_order_relaxed);
    s.slot38_fast_calls  = g_slot38_fast.load(std::memory_order_relaxed);
    s.slot38_atwar_calls = g_slot38_atwar.load(std::memory_order_relaxed);
    s.slot48_fast_calls  = g_slot48_fast.load(std::memory_order_relaxed);
    s.slot80_fast_calls  = g_slot80_fast.load(std::memory_order_relaxed);
    s.slot82_fast_calls  = g_slot82_fast.load(std::memory_order_relaxed);
    s.slot111_fast_calls = g_slot111_fast.load(std::memory_order_relaxed);
    s.slot18_hidden_hits = g_slot18_hidden_hits.load(std::memory_order_relaxed);
    s.wn_s27_skips       = g_wn_s27_skips.load(std::memory_order_relaxed);
    s.verify_mismatches  = g_verify_mismatches.load(std::memory_order_relaxed);
    return s;
}

}
