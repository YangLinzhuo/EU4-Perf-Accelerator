#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include "path_range_accel.h"
#include "eu4_rvas.h"
#include "eu4_version.h"
#include "hook_util.h"
#include "async_log.h"
#include "fpu_guard.h"
#include "sim_cache.h"
#include "seqlock_ring.h"
#include "witness_cache.h"
#include "path_memo_cache.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace eu4_pathrange {

namespace {

template <typename T>
__forceinline T ReadAt(const void* base, size_t off) noexcept {
    T val{};
    std::memcpy(&val, static_cast<const uint8_t*>(base) + off, sizeof(T));
    return val;
}

__forceinline int16_t TagOf(uint64_t info) noexcept {
    return static_cast<int16_t>(info >> 32);
}

PathRangeConfig g_cfg{};
uintptr_t       g_eu4_base = 0;

// Read-mostly kill switches & session epoch isolated onto dedicated 64B cache lines.
alignas(64) std::atomic<uint64_t> g_session_epoch{1};
std::atomic<bool>                 g_range_disabled{false};
std::atomic<bool>                 g_port_disabled{false};
std::atomic<bool>                 g_army_disabled{false};
std::atomic<bool>                 g_rough_disabled{false};
std::atomic<bool>                 g_ets_disabled{false};
std::atomic<bool>                 g_coring_disabled{false};

// Cold read-mostly line dedicated to ultra-hot CtryGetCachedMods / ETS / RoughTravel flags.
alignas(64) std::atomic<bool>     g_ctry_mods_disabled{false};
alignas(64) std::atomic<uint8_t>  g_ctry_mods_slow_flag{1};
bool                              g_pr_log_bench   = false;
bool                              g_pr_verify_mode = false;

// Write-hot per-subsystem counters isolated onto distinct 64B cache lines.
alignas(64) std::atomic<uint64_t> g_range_calls{0};
std::atomic<uint64_t> g_range_witness_hits{0};
std::atomic<uint64_t> g_range_fast_outs{0};
std::atomic<uint64_t> g_range_mismatches{0};

alignas(64) std::atomic<uint64_t> g_port_calls{0};
std::atomic<uint64_t> g_port_fast{0};
std::atomic<uint64_t> g_port_mismatches{0};

alignas(64) std::atomic<uint64_t> g_army_mod_calls{0};
std::atomic<uint64_t> g_army_mod_hits{0};
std::atomic<uint64_t> g_army_mod_mismatches{0};

alignas(64) std::atomic<uint64_t> g_rough_calls{0};
std::atomic<uint64_t> g_rough_mismatches{0};

alignas(64) std::atomic<uint64_t> g_ets_calls{0};
std::atomic<uint64_t> g_ets_fast{0};
std::atomic<uint64_t> g_ets_mismatches{0};

alignas(64) std::atomic<uint64_t> g_ctry_mods_calls{0};
std::atomic<uint64_t> g_ctry_mods_fast{0};
std::atomic<uint64_t> g_ctry_mods_mismatches{0};

alignas(64) std::atomic<uint64_t> g_coring_calls{0};
std::atomic<uint64_t> g_coring_hits{0};
std::atomic<uint64_t> g_coring_mismatches{0};

__declspec(noinline) void FlushCounter256(std::atomic<uint64_t>& ctr) noexcept {
    ctr.fetch_add(256u, std::memory_order_relaxed);
}
__declspec(noinline) void FlushCounter1024(std::atomic<uint64_t>& ctr) noexcept {
    ctr.fetch_add(1024u, std::memory_order_relaxed);
}

#define PR_HOT_INC(atom_var) do { \
    thread_local uint32_t tl_pr_ = 0; \
    if ((++tl_pr_ & 255u) == 0u) FlushCounter256(atom_var); \
} while (0)

#define PR_HOT_INC_1024(atom_var) do { \
    thread_local uint32_t tl_pr1024_ = 0; \
    if ((++tl_pr1024_ & 1023u) == 0u) FlushCounter1024(atom_var); \
} while (0)

bool g_range_installed     = false;
bool g_port_installed      = false;
bool g_army_installed      = false;
bool g_rough_installed     = false;
bool g_ets_installed       = false;
bool g_ctry_mods_installed = false;
bool g_coring_installed    = false;

__declspec(noinline) void LogMismatch(std::atomic<uint64_t>& ctr, const char* tag, const char* detail) {
    const uint64_t n = ctr.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 16 && g_cfg.log_path[0]) {
        char buf[320];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [PathRange][VERIFY-MISMATCH #%llu] %s: %s",
                    static_cast<unsigned long long>(n), tag, detail);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void OnSessionReset() {
    g_session_epoch.fetch_add(1, std::memory_order_acq_rel);
}

using FnIsProvInRange = uint8_t(__fastcall*)(void* country, void* target_prov, const int32_t* mult_ptr);
using FnGetRangeBase  = int32_t*(__fastcall*)(void* country, int32_t* out);
using FnProvDist      = void*(__fastcall*)(int32_t* out, uint64_t country_info, const void* prov_a,
                                           const void* prov_b, void* blocked, uint64_t land_flag);
using FnMapLine       = int32_t(__fastcall*)(const int32_t* px_a, const int32_t* px_b,
                                             int32_t map_w, int32_t map_h, uint64_t map_type);
using FnRangeBonus    = uint8_t(__fastcall*)(void* country);
using FnRelatedBonus  = uint8_t(__fastcall*)(const void* mod_holder);
using FnGetGovPtr     = const uint8_t*(__fastcall*)();

FnIsProvInRange g_orig_is_prov_in_range = nullptr;
FnGetRangeBase  g_fn_get_range_base     = nullptr;
FnProvDist      g_fn_prov_dist          = nullptr;
FnMapLine       g_fn_map_line           = nullptr;
FnRangeBonus    g_fn_range_bonus        = nullptr;
FnRelatedBonus  g_fn_related_bonus      = nullptr;
FnGetGovPtr     g_fn_get_default_gov    = nullptr;
FnGetGovPtr     g_fn_get_fallback_gov   = nullptr;
const int32_t*  g_range_bonus_val       = nullptr;

struct RangeWitnessKey {
    uintptr_t country;
    int32_t   target_id;
    int32_t   threshold;
    bool operator==(const RangeWitnessKey& o) const noexcept {
        return country == o.country && target_id == o.target_id && threshold == o.threshold;
    }
};

struct RangeWitnessVal {
    int32_t related_idx; // -1 for own provinces, >= 0 for relation row index
    int32_t prov_id;
};

struct RangeWitnessHasher {
    size_t operator()(const RangeWitnessKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.country) ^
                     (static_cast<uint64_t>(static_cast<uint32_t>(k.target_id)) << 32) ^
                     static_cast<uint64_t>(static_cast<uint32_t>(k.threshold));
        h ^= h >> 33;
        h *= 0xFF51AFD7ED558CCDULL;
        h ^= h >> 33;
        h *= 0xC4CEB9FE1A85EC53ULL;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

constexpr size_t kProvStride = 0x2E10u;

__forceinline bool InInt32List(const int32_t* arr, int32_t count, int32_t needle) noexcept {
    if (!arr || count <= 0) return false;
    for (int32_t i = 0; i < count; ++i) {
        if (arr[i] == needle) return true;
    }
    return false;
}

__forceinline bool ProvHasCoreOrFriend(const uint8_t* prov, uint16_t tag_u16) noexcept {
    const auto* beg = ReadAt<const uint64_t*>(prov, 0x490);
    const auto* end = ReadAt<const uint64_t*>(prov, 0x498);
    for (const uint64_t* it = beg; it != end; ++it) {
        if (static_cast<uint16_t>(*it >> 32) == tag_u16) return true;
    }
    return false;
}

__forceinline bool RowGrantsRangeAccess(const uint8_t* row) noexcept {
    const uint8_t* rel_obj = ReadAt<const uint8_t*>(row, 0x00);
    if (!rel_obj) return false;
    const int32_t other_id = static_cast<int32_t>(static_cast<int16_t>(ReadAt<uint64_t>(row, 0x10) >> 32));
    const uint8_t* entry = ReadAt<const uint8_t*>(rel_obj, 0x128);
    const int32_t  cnt   = ReadAt<int32_t>(rel_obj, 0x134);
    for (int32_t i = 0; i < cnt; ++i, entry += 0x10) {
        if (ReadAt<int32_t>(entry, 0x00) != other_id) continue;
        const uint8_t* ptr = ReadAt<const uint8_t*>(entry, 0x08);
        if (!ptr) return false;
        const uint8_t* cfg = ReadAt<const uint8_t*>(ptr, 0x40);
        return cfg && cfg[0x11F] != 0;
    }
    return false;
}

bool EvalProvinceRangeScaled(const uint8_t* gmap,
                             void* country_for_bonus,
                             bool is_related,
                             const uint8_t* owner_ctry,
                             const uint8_t* cand_prov,
                             const uint8_t* target_prov,
                             int32_t& out_scaled) noexcept {
    const uint64_t owner_info = ReadAt<uint64_t>(owner_ctry, 0x20);
    int32_t by_path = 0;
    g_fn_prov_dist(&by_path, owner_info, cand_prov, target_prov, nullptr, 1);

    int32_t line = 0;
    const int32_t w_pid = ReadAt<int32_t>(cand_prov, 0x20);
    const int32_t t_pid = ReadAt<int32_t>(target_prov, 0x20);
    if (w_pid != t_pid) {
        const uint8_t  map_type = gmap[0x31];
        const uint8_t* recs     = ReadAt<const uint8_t*>(gmap, 0x6C0);
        if (!recs) return false;
        const int32_t px_t = ReadAt<int32_t>(recs + static_cast<int64_t>(static_cast<int16_t>(t_pid)) * 0x230, 0x7C);
        const int32_t px_w = ReadAt<int32_t>(recs + static_cast<int64_t>(static_cast<int16_t>(w_pid)) * 0x230, 0x7C);
        const int32_t raw_line = g_fn_map_line(&px_t, &px_w, ReadAt<int32_t>(gmap, 0x28), ReadAt<int32_t>(gmap, 0x2C), map_type);
        if (map_type != 0) {
            line = static_cast<int32_t>(static_cast<uint32_t>(raw_line) * 1000u);
        } else {
            if (raw_line < 0) return false;
            eng::fpu::EnsureDeterministicMxcsr();
            const float f = static_cast<float>(std::sqrt(static_cast<double>(raw_line))) * 1000.0f + 0.5f;
            if (f < 0.0f || f >= 2147483648.0f) return false;
            line = _mm_cvtt_ss2si(_mm_set_ss(f));
        }
    }

    const int32_t dist = (by_path < line) ? by_path : line;
    int32_t div = 1000;
    if (!is_related) {
        if (g_fn_range_bonus(country_for_bonus)) {
            div += *g_range_bonus_val;
        }
    } else {
        const uint8_t* mods = ReadAt<const uint8_t*>(owner_ctry, 0x1420);
        const void* holder = nullptr;
        if (mods) {
            holder = mods + 0x38;
        } else {
            const uint8_t* def_gov = g_fn_get_default_gov();
            if (def_gov) {
                holder = def_gov + 0x78;
            } else {
                const uint8_t* fb_gov = g_fn_get_fallback_gov();
                holder = fb_gov ? (fb_gov + 0x58) : nullptr;
            }
        }
        if (holder && g_fn_related_bonus(holder)) {
            div += *g_range_bonus_val;
        }
    }
    if (div == 0) return false;
    out_scaled = static_cast<int32_t>((static_cast<int64_t>(dist) * 1000LL) / static_cast<int64_t>(div));
    return true;
}

bool VerifyRangeWitness(const uint8_t* gs,
                        const uint8_t* gmap,
                        void* country,
                        const uint8_t* target_prov,
                        int32_t threshold,
                        const RangeWitnessVal& w) noexcept {
    const auto* cb = static_cast<const uint8_t*>(country);
    const uint8_t* provs_base = ReadAt<const uint8_t*>(gs, 0x1CA8);
    if (!provs_base || w.prov_id < 0) return false;

    const uint8_t* owner_ctry = cb;
    bool is_related = false;
    if (w.related_idx < 0) {
        if (!InInt32List(ReadAt<const int32_t*>(cb, 0x1338), ReadAt<int32_t>(cb, 0x1344), w.prov_id)) {
            return false;
        }
    } else {
        const uint8_t* rows_beg = ReadAt<const uint8_t*>(cb, 0x1510);
        const uint8_t* rows_end = ReadAt<const uint8_t*>(cb, 0x1518);
        const int64_t  row_cnt  = (rows_end - rows_beg) / 0x48;
        if (w.related_idx >= row_cnt) return false;
        if (!RowGrantsRangeAccess(rows_beg + static_cast<size_t>(w.related_idx) * 0x48u)) return false;
        const auto* countries = ReadAt<const uint8_t* const*>(gs, 0x1CE8);
        if (!countries) return false;
        owner_ctry = countries[w.related_idx];
        if (!owner_ctry) return false;
        if (!InInt32List(ReadAt<const int32_t*>(owner_ctry, 0x1338), ReadAt<int32_t>(owner_ctry, 0x1344), w.prov_id)) {
            return false;
        }
        is_related = true;
    }

    const uint8_t* wp = provs_base + static_cast<int64_t>(w.prov_id) * static_cast<int64_t>(kProvStride);
    if ((wp[0x958] & 0x10u) == 0) return false;
    const uint16_t owner_tag = static_cast<uint16_t>(ReadAt<uint64_t>(owner_ctry, 0x20) >> 32);
    if (!ProvHasCoreOrFriend(wp, owner_tag)) return false;

    int32_t scaled = 0;
    if (!EvalProvinceRangeScaled(gmap, country, is_related, owner_ctry, wp, target_prov, scaled)) {
        return false;
    }
    if (scaled >= 0x5F5DD18) return false;
    const int32_t rounded = (scaled / 1000) * 1000;
    return rounded <= threshold;
}

bool FindRangeWitness(const uint8_t* gs,
                      const uint8_t* gmap,
                      void* country,
                      const uint8_t* target_prov,
                      int32_t threshold,
                      RangeWitnessVal& out_witness,
                      bool& out_in_range) noexcept {
    const auto* cb = static_cast<const uint8_t*>(country);
    const uint8_t* provs_base = ReadAt<const uint8_t*>(gs, 0x1CA8);
    if (!provs_base) return false;

    int32_t best = 0x5F5DD18;
    RangeWitnessVal best_w{-1, -1};

    {
        const auto* own_ids = ReadAt<const int32_t*>(cb, 0x1338);
        const int32_t own_cnt = ReadAt<int32_t>(cb, 0x1344);
        const uint16_t my_tag = static_cast<uint16_t>(ReadAt<uint64_t>(cb, 0x20) >> 32);
        for (int32_t i = 0; i < own_cnt; ++i) {
            const int32_t pid = own_ids[i];
            const uint8_t* wp = provs_base + static_cast<int64_t>(pid) * static_cast<int64_t>(kProvStride);
            if ((wp[0x958] & 0x10u) == 0) continue;
            if (!ProvHasCoreOrFriend(wp, my_tag)) continue;
            int32_t scaled = 0;
            if (!EvalProvinceRangeScaled(gmap, country, false, cb, wp, target_prov, scaled)) return false;
            if (scaled < best) {
                best = scaled;
                best_w = {-1, pid};
            }
            if (best < threshold) {
                out_witness = best_w;
                out_in_range = true;
                return true;
            }
        }
    }

    {
        const uint8_t* rows_beg = ReadAt<const uint8_t*>(cb, 0x1510);
        const uint8_t* rows_end = ReadAt<const uint8_t*>(cb, 0x1518);
        const int64_t  row_cnt  = (rows_end - rows_beg) / 0x48;
        const auto* countries   = ReadAt<const uint8_t* const*>(gs, 0x1CE8);
        for (int64_t r = 0; r < row_cnt; ++r) {
            if (!RowGrantsRangeAccess(rows_beg + static_cast<size_t>(r) * 0x48u)) continue;
            const uint8_t* other = countries[r];
            if (!other) continue;
            const auto* ids = ReadAt<const int32_t*>(other, 0x1338);
            const int32_t cnt = ReadAt<int32_t>(other, 0x1344);
            const uint16_t other_tag = static_cast<uint16_t>(ReadAt<uint64_t>(other, 0x20) >> 32);
            for (int32_t i = 0; i < cnt; ++i) {
                const int32_t pid = ids[i];
                const uint8_t* wp = provs_base + static_cast<int64_t>(pid) * static_cast<int64_t>(kProvStride);
                if ((wp[0x958] & 0x10u) == 0) continue;
                if (!ProvHasCoreOrFriend(wp, other_tag)) continue;
                int32_t scaled = 0;
                if (!EvalProvinceRangeScaled(gmap, country, true, other, wp, target_prov, scaled)) return false;
                if (scaled < best) {
                    best = scaled;
                    best_w = {static_cast<int32_t>(r), pid};
                }
                if (best < threshold) {
                    out_witness = best_w;
                    out_in_range = true;
                    return true;
                }
            }
        }
    }

    const int32_t rounded = (best / 1000) * 1000;
    out_in_range = (rounded <= threshold);
    if (out_in_range && best_w.prov_id >= 0) {
        out_witness = best_w;
    } else {
        out_witness = {-1, -1};
    }
    return true;
}

uint8_t __fastcall Hook_IsProvInRange(void* country, void* target_prov, const int32_t* mult_ptr) {
    g_range_calls.fetch_add(1, std::memory_order_relaxed);
    if (g_range_disabled.load(std::memory_order_relaxed) || !country || !target_prov || !mult_ptr || !g_eu4_base) {
        return g_orig_is_prov_in_range(country, target_prov, mult_ptr);
    }

    const auto* cb = static_cast<const uint8_t*>(country);
    const auto* tb = static_cast<const uint8_t*>(target_prov);
    const uint8_t* capital = ReadAt<const uint8_t*>(cb, 0x14B0);
    if (!capital) {
        return g_orig_is_prov_in_range(country, target_prov, mult_ptr);
    }

    if (ReadAt<uint64_t>(capital, 0xE8) == ReadAt<uint64_t>(tb, 0xE8)) {
        g_range_fast_outs.fetch_add(1, std::memory_order_relaxed);
        if (g_cfg.verify_mode) {
            const uint8_t orig = g_orig_is_prov_in_range(country, target_prov, mult_ptr);
            if (orig != 1) {
                LogMismatch(g_range_mismatches, "IsProvInRange(same_group)", "fast=1 orig=0");
                return orig;
            }
        }
        return 1;
    }

    const uint8_t* gs   = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_GameState);
    const uint8_t* gmap = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!gs || !gmap) {
        return g_orig_is_prov_in_range(country, target_prov, mult_ptr);
    }

    int32_t base_range = 0;
    g_fn_get_range_base(country, &base_range);
    const int32_t threshold = static_cast<int32_t>((static_cast<int64_t>(*mult_ptr) * static_cast<int64_t>(base_range)) / 1000LL);

    using RangeCacheT = algo::WitnessCache<RangeWitnessKey, RangeWitnessVal, 16384, RangeWitnessHasher, false>;
    thread_local RangeCacheT tl_cache;
    thread_local uint64_t    tl_ses_epoch = 0;
    thread_local int32_t     tl_last_date = -2147483647;

    const uint64_t cur_ses  = g_session_epoch.load(std::memory_order_acquire);
    const int32_t  cur_date = ReadAt<int32_t>(gs, 0x1DD0);
    if (tl_ses_epoch != cur_ses || cur_date < tl_last_date) {
        tl_cache.bump_epoch();
        tl_ses_epoch = cur_ses;
    }
    tl_last_date = cur_date;

    const RangeWitnessKey key{reinterpret_cast<uintptr_t>(country), ReadAt<int32_t>(tb, 0x20), threshold};

    bool used_cache_hit = false;
    bool scan_failed    = false;

    const uint64_t hits_before = tl_cache.stats().hits;
    const bool in_range = tl_cache.query(
        key,
        [&](const RangeWitnessVal& w) -> bool {
            return VerifyRangeWitness(gs, gmap, country, tb, threshold, w);
        },
        [&](RangeWitnessVal& out_w) -> bool {
            bool found = false;
            if (!FindRangeWitness(gs, gmap, country, tb, threshold, out_w, found)) {
                scan_failed = true;
                return false;
            }
            return found && out_w.prov_id >= 0;
        });

    if (scan_failed) {
        return g_orig_is_prov_in_range(country, target_prov, mult_ptr);
    }

    used_cache_hit = (tl_cache.stats().hits > hits_before);
    if (used_cache_hit) {
        g_range_witness_hits.fetch_add(1, std::memory_order_relaxed);
    }
    const uint8_t fast_ret = in_range ? 1u : 0u;

    if (g_cfg.verify_mode) {
        const uint8_t orig = g_orig_is_prov_in_range(country, target_prov, mult_ptr);
        if (orig != fast_ret) {
            char d[128];
            _snprintf_s(d, sizeof(d), _TRUNCATE, "pid=%d thr=%d hit=%d fast=%u orig=%u",
                        key.target_id, threshold, used_cache_hit ? 1 : 0, fast_ret, orig);
            LogMismatch(g_range_mismatches, "IsProvInRange", d);
            return orig;
        }
    }

    return fast_ret;
}

using FnUpdatePortTable = void(__fastcall*)(void* country);
using FnPortRange       = int32_t*(__fastcall*)(void* country, int32_t* out);

FnUpdatePortTable g_orig_port_table = nullptr;
FnPortRange       g_fn_port_range   = nullptr;

struct PortItem {
    const uint8_t* prov;
    uint64_t       grp;
    int32_t        s_mat;
    int16_t        self_id;
};

// Bit-exact match to eu4.exe 0x1417128A0(out, &v, 0) (CFixedPoint::Round(0) to nearest 1000).
__forceinline int32_t RoundFixed1000(int32_t v) noexcept {
    const int32_t adj = (v > 0) ? 500 : -500;
    const int32_t s   = v + adj;
    return s - (s % 1000);
}

__forceinline bool PortEligible(const uint8_t* prov, int16_t req_tag) noexcept {
    const uint8_t flags = prov[0x958];
    if ((flags & 0x10u) == 0) return false;
    const uint64_t owner = ReadAt<uint64_t>(prov, 0x468);
    if (TagOf(ReadAt<uint64_t>(prov, 0x470)) != TagOf(owner)) return false;
    if ((owner >> 56) == 0 || ReadAt<const void*>(prov, 0x550) == nullptr) return false;
    const auto* beg = ReadAt<const uint64_t*>(prov, 0x490);
    const auto* end = ReadAt<const uint64_t*>(prov, 0x498);
    for (const uint64_t* it = beg; it != end; ++it) {
        if (TagOf(*it) == req_tag) return (flags & 0x40u) == 0;
    }
    return false;
}

__forceinline bool RowLendsPorts(const uint8_t* row) noexcept {
    const uint8_t* rel = ReadAt<const uint8_t*>(row, 0x00);
    if (!rel) return false;
    const int16_t tag = TagOf(ReadAt<uint64_t>(row, 0x10));
    const uint8_t* eA = ReadAt<const uint8_t*>(rel, 0xE0);
    const int32_t  nA = ReadAt<int32_t>(rel, 0xEC);
    for (int32_t i = 0; i < nA; ++i, eA += 0x10) {
        if (ReadAt<int32_t>(eA, 0x00) != tag) continue;
        const uint8_t* obj = ReadAt<const uint8_t*>(eA, 0x08);
        if (obj && TagOf(ReadAt<uint64_t>(obj, 0x18)) == tag) return true;
        break;
    }
    const uint8_t* eB = ReadAt<const uint8_t*>(rel, 0x128);
    const int32_t  nB = ReadAt<int32_t>(rel, 0x134);
    for (int32_t i = 0; i < nB; ++i, eB += 0x10) {
        if (ReadAt<int32_t>(eB, 0x00) == tag) return true;
    }
    return false;
}

__forceinline bool CountryOpenToAllProvinces(const uint8_t* cb) noexcept {
    for (const uint8_t* node = ReadAt<const uint8_t*>(cb, 0x1468); node != nullptr;
         node = ReadAt<const uint8_t*>(node, 0x10)) {
        const uint8_t* war = ReadAt<const uint8_t*>(node, 0x00);
        if (war && ReadAt<int32_t>(war, 0x40) == 3) return true;
    }
    return false;
}

__forceinline bool TargetProvCounts(const uint8_t* target, uint64_t country_info, bool open_all) noexcept {
    const uint8_t* cls = ReadAt<const uint8_t*>(target, 0x28);
    if (!cls || (cls[0x228] & 8u) != 0) return false;
    if (open_all) return true;
    if ((target[0x959] & 0x10u) == 0) return true;
    if ((country_info >> 56) == 0 || static_cast<uint8_t>(country_info >> 48) == 7u) return true;
    const uint32_t idx = static_cast<uint32_t>(static_cast<int32_t>(TagOf(country_info)));
    const auto* bits = ReadAt<const uint32_t*>(target, 0x5E0);
    return bits && ((bits[idx >> 5] >> (idx & 31u)) & 1u) != 0;
}

void RebuildPortTableFast(const uint8_t* gs, uint8_t* cb, int16_t* table, int32_t prov_count) {
    thread_local std::vector<PortItem> tl_ports;
    tl_ports.clear();

    const uint8_t* provs_base = ReadAt<const uint8_t*>(gs, 0x1CA8);
    const uint64_t country_info = ReadAt<uint64_t>(cb, 0x20);
    const int16_t  my_tag = TagOf(country_info);

    const uint8_t* gmap = (g_eu4_base && eu4::RVA_g_MapDatabase)
        ? *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase)
        : nullptr;
    const uint8_t* recs       = gmap ? ReadAt<const uint8_t*>(gmap, 0x6C0) : nullptr;
    const int32_t  mat_dim    = gmap ? ReadAt<int32_t>(gmap, 0x17C0) : 0;
    const int32_t* sea_matrix = (gmap && mat_dim > 0) ? ReadAt<const int32_t*>(gmap, 0x17C8) : nullptr;
    const bool     has_matrix = (recs != nullptr && sea_matrix != nullptr && mat_dim > 0);

    auto push_port = [&](const uint8_t* p) {
        const int16_t sid = ReadAt<int16_t>(p, 0x20);
        int32_t smat = -1;
        if (has_matrix && sid > 0 && sid < prov_count) {
            const int32_t m = ReadAt<int32_t>(recs + static_cast<int64_t>(sid) * 0x230, 0x1B0);
            if (m >= 0 && m < mat_dim) smat = m;
        }
        tl_ports.push_back({p, ReadAt<uint64_t>(p, 0x338), smat, sid});
    };

    const auto* own_ids = ReadAt<const int32_t*>(cb, 0x1338);
    const int32_t own_cnt = ReadAt<int32_t>(cb, 0x1344);
    for (int32_t i = 0; i < own_cnt; ++i) {
        const uint8_t* p = provs_base + static_cast<int64_t>(own_ids[i]) * static_cast<int64_t>(kProvStride);
        if (PortEligible(p, my_tag)) {
            push_port(p);
        }
    }

    const uint8_t* rows_beg = ReadAt<const uint8_t*>(cb, 0x1510);
    const uint8_t* rows_end = ReadAt<const uint8_t*>(cb, 0x1518);
    const int64_t  row_cnt  = (rows_end - rows_beg) / 0x48;
    const auto* countries   = ReadAt<const uint8_t* const*>(gs, 0x1CE8);
    for (int64_t r = 0; r < row_cnt; ++r) {
        if (!RowLendsPorts(rows_beg + static_cast<size_t>(r) * 0x48u)) continue;
        const uint8_t* other = countries[r];
        if (!other) continue;
        const auto* ids = ReadAt<const int32_t*>(other, 0x1338);
        const int32_t cnt = ReadAt<int32_t>(other, 0x1344);
        for (int32_t i = 0; i < cnt; ++i) {
            const uint8_t* p = provs_base + static_cast<int64_t>(ids[i]) * static_cast<int64_t>(kProvStride);
            if (PortEligible(p, TagOf(ReadAt<uint64_t>(p, 0x468)))) {
                push_port(p);
            }
        }
    }

    const bool open_all = CountryOpenToAllProvinces(cb);
    int32_t reach = 0;
    bool reach_known = false;
    const size_t nports = tl_ports.size();

    for (int32_t pid = 1; pid < prov_count; ++pid) {
        const uint8_t* target = provs_base + static_cast<int64_t>(pid) * static_cast<int64_t>(kProvStride);
        if (!TargetProvCounts(target, country_info, open_all)) continue;
        table[pid] = 0;
        if (!reach_known) {
            g_fn_port_range(cb, &reach);
            reach_known = true;
        }
        if (nports == 0) continue;

        int32_t best = 0x5F5DD18;
        int16_t best_id = 0;
        bool found = false;

        if (!has_matrix) {
            for (size_t i = 0; i < nports; ++i) {
                int32_t d = 0;
                g_fn_prov_dist(&d, country_info, tl_ports[i].prov, target, nullptr, 1);
                if (d < best) {
                    best = d;
                    best_id = tl_ports[i].self_id;
                    found = true;
                }
            }
            if (found) {
                table[pid] = (reach < best) ? static_cast<int16_t>(-best_id) : best_id;
            }
            continue;
        }

        // Exact disassembly-verified fast path for CProvince::GetDistance(..., flag=1) (0x2D2520):
        // Pre-scan target's adjacency list ONCE per target instead of nports times, then use
        // direct sea_matrix[t_mat * mat_dim + s_mat] row lookups (50x-200x faster, 100% bit-exact).
        const uint64_t t_grp   = ReadAt<uint64_t>(target, 0x338);
        const uint8_t* t_cls   = ReadAt<const uint8_t*>(target, 0x28);
        const int32_t  t_mat   = t_cls ? ReadAt<int32_t>(t_cls, 0x1B0) : -1;
        const bool     t_owned = (ReadAt<uint64_t>(target, 0x468) >> 56) != 0;

        uint64_t owned_nbr_grps[16]{};
        uint32_t owned_nbr_cnt = 0u;
        bool     fallback_all  = false;

        const uint8_t* adj_beg = t_cls ? ReadAt<const uint8_t*>(t_cls, 0x168) : nullptr;
        const uint8_t* adj_end = t_cls ? ReadAt<const uint8_t*>(t_cls, 0x170) : nullptr;
        const int64_t  adj_cnt = (adj_beg && adj_end >= adj_beg) ? ((adj_end - adj_beg) / 36) : 0;

        if (!t_owned) {
            for (int64_t k = 0; k < adj_cnt; ++k) {
                const int32_t nbr_pid = ReadAt<int32_t>(adj_beg + static_cast<size_t>(k) * 36u, 0x00);
                if (nbr_pid <= 0 || nbr_pid >= prov_count) {
                    fallback_all = true;
                    break;
                }
                const uint8_t* nbr = provs_base + static_cast<int64_t>(nbr_pid) * static_cast<int64_t>(kProvStride);
                if ((ReadAt<uint64_t>(nbr, 0x468) >> 56) != 0) {
                    const uint64_t g = ReadAt<uint64_t>(nbr, 0x338);
                    bool dup = false;
                    for (uint32_t u = 0; u < owned_nbr_cnt; ++u) {
                        if (owned_nbr_grps[u] == g) { dup = true; break; }
                    }
                    if (!dup) {
                        if (owned_nbr_cnt < 16u) {
                            owned_nbr_grps[owned_nbr_cnt++] = g;
                        } else {
                            fallback_all = true;
                            break;
                        }
                    }
                }
            }
        }

        auto is_local_grp = [&](uint64_t g) noexcept -> bool {
            if (g == t_grp) return true;
            for (uint32_t u = 0; u < owned_nbr_cnt; ++u) {
                if (owned_nbr_grps[u] == g) return true;
            }
            return false;
        };

        if (!fallback_all && t_mat >= 0 && t_mat < mat_dim) {
            // Direct sea_matrix row lookup for all distant ports; exact g_fn_prov_dist for local-group ports.
            const int32_t* const sea_row = sea_matrix + static_cast<size_t>(t_mat) * static_cast<size_t>(mat_dim);
            int32_t raw_thresh = best - 500;
            for (size_t i = 0; i < nports; ++i) {
                const PortItem& pt = tl_ports[i];
                if (pt.s_mat < 0 || is_local_grp(pt.grp)) {
                    int32_t d = 0;
                    g_fn_prov_dist(&d, country_info, pt.prov, target, nullptr, 1);
                    if (d < best) {
                        best = d;
                        best_id = pt.self_id;
                        found = true;
                        raw_thresh = best - 500;
                    }
                } else {
                    const int32_t raw = sea_row[pt.s_mat];
                    if (raw <= raw_thresh) {
                        const int32_t d = RoundFixed1000(raw);
                        if (d < best) {
                            best = d;
                            best_id = pt.self_id;
                            found = true;
                            raw_thresh = best - 500;
                        }
                    }
                }
            }
        } else if (!fallback_all && t_mat < 0 && t_grp != 0 && !(t_owned && (target[0x958] & 0x10u) != 0)) {
            // Inland target (0x2D2BDD..0x2D2DB6): distant ports can ONLY reach target if a neighbor is owned
            // by my_tag or a subject of my_tag and has a non-empty landmass port list. Check once per target!
            bool has_friendly_nbr = false;
            if (!countries || row_cnt <= 0) {
                has_friendly_nbr = true;
            } else {
                for (int64_t k = 0; k < adj_cnt; ++k) {
                    const int32_t nbr_pid = ReadAt<int32_t>(adj_beg + static_cast<size_t>(k) * 36u, 0x00);
                    if (nbr_pid <= 0 || nbr_pid >= prov_count) {
                        has_friendly_nbr = true;
                        break;
                    }
                    const uint8_t* nbr = provs_base + static_cast<int64_t>(nbr_pid) * static_cast<int64_t>(kProvStride);
                    const int16_t ntag = TagOf(ReadAt<uint64_t>(nbr, 0x468));
                    bool friendly = (ntag == my_tag);
                    if (!friendly) {
                        if (ntag < 0 || static_cast<int64_t>(ntag) >= row_cnt || !countries[ntag]) {
                            has_friendly_nbr = true;
                            break;
                        }
                        friendly = (TagOf(ReadAt<uint64_t>(countries[ntag], 0x18F0)) == my_tag);
                    }
                    if (friendly) {
                        const uint8_t* ngrp = ReadAt<const uint8_t*>(nbr, 0x338);
                        if (ngrp && ReadAt<const void*>(ngrp, 0x08) != nullptr) {
                            has_friendly_nbr = true;
                            break;
                        }
                    }
                }
            }

            if (!has_friendly_nbr) {
                // Distant ports are guaranteed unreachable (0x5F5DD18); only evaluate local-group / non-matrix ports.
                for (size_t i = 0; i < nports; ++i) {
                    const PortItem& pt = tl_ports[i];
                    if (pt.s_mat < 0 || is_local_grp(pt.grp)) {
                        int32_t d = 0;
                        g_fn_prov_dist(&d, country_info, pt.prov, target, nullptr, 1);
                        if (d < best) {
                            best = d;
                            best_id = pt.self_id;
                            found = true;
                        }
                    }
                }
            } else {
                for (size_t i = 0; i < nports; ++i) {
                    int32_t d = 0;
                    g_fn_prov_dist(&d, country_info, tl_ports[i].prov, target, nullptr, 1);
                    if (d < best) {
                        best = d;
                        best_id = tl_ports[i].self_id;
                        found = true;
                    }
                }
            }
        } else {
            for (size_t i = 0; i < nports; ++i) {
                int32_t d = 0;
                g_fn_prov_dist(&d, country_info, tl_ports[i].prov, target, nullptr, 1);
                if (d < best) {
                    best = d;
                    best_id = tl_ports[i].self_id;
                    found = true;
                }
            }
        }

        if (found) {
            table[pid] = (reach < best) ? static_cast<int16_t>(-best_id) : best_id;
        }
    }
}

void __fastcall Hook_UpdatePortTable(void* country) {
    g_port_calls.fetch_add(1, std::memory_order_relaxed);
    if (g_port_disabled.load(std::memory_order_relaxed) || !country || !g_eu4_base) {
        g_orig_port_table(country);
        return;
    }

    const uint8_t* gs = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_port_table(country);
        return;
    }

    auto* cb = static_cast<uint8_t*>(country);
    const auto* ids_beg = ReadAt<const uint8_t*>(gs, 0x1C90);
    const auto* ids_end = ReadAt<const uint8_t*>(gs, 0x1C98);
    const int64_t prov_count = (ids_end - ids_beg) >> 3;
    auto* tbl_beg = ReadAt<int16_t*>(cb, 0x2320);
    auto* tbl_end = ReadAt<int16_t*>(cb, 0x2328);

    if (prov_count <= 1 || !tbl_beg || (tbl_end - tbl_beg) != prov_count ||
        (ReadAt<int32_t>(cb, 0x1344) == 0 && cb[0x26] != 7u) ||
        ReadAt<int32_t>(cb, 0x1C78) == 0) {
        g_orig_port_table(country);
        return;
    }

    if (!g_cfg.verify_mode) {
        RebuildPortTableFast(gs, cb, tbl_beg, static_cast<int32_t>(prov_count));
        cb[0x2887] = 0;
        g_port_fast.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    thread_local std::vector<int16_t> tl_shadow;
    tl_shadow.assign(tbl_beg, tbl_end);
    RebuildPortTableFast(gs, cb, tl_shadow.data(), static_cast<int32_t>(prov_count));
    g_orig_port_table(country);
    g_port_fast.fetch_add(1, std::memory_order_relaxed);

    if (std::memcmp(tl_shadow.data(), tbl_beg, static_cast<size_t>(prov_count) * sizeof(int16_t)) != 0) {
        int32_t first_diff = -1;
        for (int32_t i = 0; i < static_cast<int32_t>(prov_count); ++i) {
            if (tl_shadow[i] != tbl_beg[i]) {
                first_diff = i;
                break;
            }
        }
        char d[128];
        _snprintf_s(d, sizeof(d), _TRUNCATE, "cid=%d cell=%d fast=%d orig=%d",
                    static_cast<int>(TagOf(ReadAt<uint64_t>(cb, 0x20))),
                    first_diff,
                    first_diff >= 0 ? static_cast<int>(tl_shadow[first_diff]) : 0,
                    first_diff >= 0 ? static_cast<int>(tbl_beg[first_diff]) : 0);
        LogMismatch(g_port_mismatches, "UpdatePortTable", d);
    }
}

using FnAiArmySearch = uint64_t(__fastcall*)(void* scorer, int32_t mode, void* army, uint64_t arg,
                                             float* score, uint8_t a6, uint8_t* a7, uint8_t* a8,
                                             uint8_t* a9, uint8_t a10, uint8_t a11, void* path);
using FnUnitPathSearch = uint8_t(__fastcall*)(void* a1, void* a2, void* a3, void* a4,
                                              void* a5, void* a6, void* a7, void* a8);
using FnUnitNeighbourMoves = void(__fastcall*)(void* a1, void* unit, int32_t prov,
                                               uint8_t a4, void* a5, void* a6);
using FnArmyHasMod    = uint8_t(__fastcall*)(void* army, uint32_t mod_id, uint8_t via_loc, int64_t arg);
using FnArmyGetModVal = int32_t*(__fastcall*)(void* army, int32_t* out, uint32_t mod_id, uint8_t a4, void* a5);

FnAiArmySearch       g_orig_ai_army_search    = nullptr;
FnUnitPathSearch     g_orig_unit_path_search  = nullptr;
FnUnitNeighbourMoves g_orig_unit_nbr_moves    = nullptr;
FnArmyHasMod         g_orig_army_has_mod      = nullptr;
FnArmyGetModVal      g_orig_army_get_mod_val  = nullptr;

struct ArmyModKey {
    uintptr_t army;
    uint32_t  kind; // 0 = ZoC flag (0xE0), 1 = movement speed (0xFB)
    bool operator==(const ArmyModKey& o) const noexcept {
        return army == o.army && kind == o.kind;
    }
};

struct ArmyModHasher {
    size_t operator()(const ArmyModKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.army) ^ (static_cast<uint64_t>(k.kind) * 0x9E3779B97F4A7C15ULL);
        h ^= h >> 33;
        h *= 0xFF51AFD7ED558CCDULL;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

thread_local algo::PathMemoCache<ArmyModKey, int32_t, 64, uint32_t, ArmyModHasher> tl_army_memo;
thread_local uint32_t tl_army_scope_depth = 0;
thread_local uint32_t tl_in_army_mod_eval = 0;

struct ArmySearchScopeGuard {
    ArmySearchScopeGuard() noexcept {
        if (tl_army_scope_depth == 0) {
            tl_army_memo.bump_epoch();
        }
        ++tl_army_scope_depth;
    }
    ~ArmySearchScopeGuard() noexcept {
        if (tl_army_scope_depth > 0) --tl_army_scope_depth;
        if (tl_army_scope_depth == 0) {
            tl_army_memo.bump_epoch();
        }
    }
};

uint64_t __fastcall Hook_AiArmySearch(void* scorer, int32_t mode, void* army, uint64_t arg,
                                      float* score, uint8_t a6, uint8_t* a7, uint8_t* a8,
                                      uint8_t* a9, uint8_t a10, uint8_t a11, void* path) {
    ArmySearchScopeGuard guard;
    return g_orig_ai_army_search(scorer, mode, army, arg, score, a6, a7, a8, a9, a10, a11, path);
}

uint8_t __fastcall Hook_UnitPathSearch(void* a1, void* a2, void* a3, void* a4,
                                       void* a5, void* a6, void* a7, void* a8) {
    ArmySearchScopeGuard guard;
    return g_orig_unit_path_search(a1, a2, a3, a4, a5, a6, a7, a8);
}

void __fastcall Hook_UnitNeighbourMoves(void* a1, void* unit, int32_t prov,
                                        uint8_t a4, void* a5, void* a6) {
    ArmySearchScopeGuard guard;
    g_orig_unit_nbr_moves(a1, unit, prov, a4, a5, a6);
}

uint8_t __fastcall Hook_ArmyHasMod(void* army, uint32_t mod_id, uint8_t via_loc, int64_t arg) {
    if (tl_army_scope_depth == 0 || tl_in_army_mod_eval > 0 ||
        mod_id != 0xE0u || via_loc != 0u || !army ||
        g_army_disabled.load(std::memory_order_relaxed)) {
        return g_orig_army_has_mod(army, mod_id, via_loc, arg);
    }

    if (g_pr_log_bench) PR_HOT_INC(g_army_mod_calls);
    const ArmyModKey key{reinterpret_cast<uintptr_t>(army), 0u};

    auto compute = [&]() -> int32_t {
        ++tl_in_army_mod_eval;
        const uint8_t r = g_orig_army_has_mod(army, mod_id, via_loc, arg);
        --tl_in_army_mod_eval;
        return static_cast<int32_t>(r);
    };

    const uint64_t hits_before = tl_army_memo.stats().hits;
    if (!g_pr_verify_mode) {
        const int32_t val = tl_army_memo.lookup_or_compute(key, compute);
        if (g_pr_log_bench && tl_army_memo.stats().hits > hits_before) {
            PR_HOT_INC(g_army_mod_hits);
        }
        return static_cast<uint8_t>(val);
    }

    const uint64_t mm_before = tl_army_memo.stats().verify_mismatches;
    const int32_t val = tl_army_memo.lookup_or_compute_verified(key, compute);
    if (g_pr_log_bench && tl_army_memo.stats().hits > hits_before) {
        PR_HOT_INC(g_army_mod_hits);
    }
    if (tl_army_memo.stats().verify_mismatches > mm_before) {
        LogMismatch(g_army_mod_mismatches, "ArmyHasMod(0xE0)", "cached != orig");
    }
    return static_cast<uint8_t>(val);
}

int32_t* __fastcall Hook_ArmyGetModVal(void* army, int32_t* out, uint32_t mod_id, uint8_t a4, void* a5) {
    if (tl_army_scope_depth == 0 || tl_in_army_mod_eval > 0 ||
        mod_id != 0xFBu || a4 != 0u || a5 != nullptr || !army || !out ||
        g_army_disabled.load(std::memory_order_relaxed)) {
        return g_orig_army_get_mod_val(army, out, mod_id, a4, a5);
    }

    if (g_pr_log_bench) PR_HOT_INC(g_army_mod_calls);
    const ArmyModKey key{reinterpret_cast<uintptr_t>(army), 1u};

    auto compute = [&]() -> int32_t {
        ++tl_in_army_mod_eval;
        int32_t tmp = 0;
        int32_t* r = g_orig_army_get_mod_val(army, &tmp, mod_id, a4, a5);
        --tl_in_army_mod_eval;
        return r ? *r : tmp;
    };

    const uint64_t hits_before = tl_army_memo.stats().hits;
    if (!g_pr_verify_mode) {
        *out = tl_army_memo.lookup_or_compute(key, compute);
        if (g_pr_log_bench && tl_army_memo.stats().hits > hits_before) {
            PR_HOT_INC(g_army_mod_hits);
        }
        return out;
    }

    const uint64_t mm_before = tl_army_memo.stats().verify_mismatches;
    *out = tl_army_memo.lookup_or_compute_verified(key, compute);
    if (g_pr_log_bench && tl_army_memo.stats().hits > hits_before) {
        PR_HOT_INC(g_army_mod_hits);
    }
    if (tl_army_memo.stats().verify_mismatches > mm_before) {
        LogMismatch(g_army_mod_mismatches, "ArmyGetModVal(0xFB)", "cached != orig");
    }
    return out;
}

using FnRoughTravel = int32_t*(__fastcall*)(int32_t* out, const void* from_prov, const void* to_prov);
FnRoughTravel g_orig_rough_travel = nullptr;

__declspec(noinline) int32_t* Hook_RoughTravel_Verify(
    int32_t* out, const void* from_prov, const void* to_prov, int32_t d, int32_t r, int32_t ans) {
    int32_t* ret = g_orig_rough_travel(out, from_prov, to_prov);
    if (*out != ans) {
        char msg[128];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "d=%d r=%d fast=%d orig=%d", d, r, ans, *out);
        LogMismatch(g_rough_mismatches, "RoughTravel", msg);
    }
    return ret;
}

int32_t* __fastcall Hook_RoughTravel(int32_t* out, const void* from_prov, const void* to_prov) {
    if (g_pr_log_bench) PR_HOT_INC_1024(g_rough_calls);
    if (g_rough_disabled.load(std::memory_order_relaxed) || !out || !from_prov || !to_prov || !g_eu4_base) {
        return g_orig_rough_travel(out, from_prov, to_prov);
    }

    const uint8_t* gmap = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    const uint8_t* r1   = ReadAt<const uint8_t*>(from_prov, 0x28);
    const uint8_t* r2   = ReadAt<const uint8_t*>(to_prov, 0x28);
    if (!gmap || !r1 || !r2) {
        return g_orig_rough_travel(out, from_prov, to_prov);
    }

    const int32_t  width = ReadAt<int32_t>(gmap, 0x28);
    const uint32_t p1    = ReadAt<uint32_t>(r1, 0x7C);
    const uint32_t p2    = ReadAt<uint32_t>(r2, 0x7C);

    int16_t dx16 = static_cast<int16_t>(static_cast<uint16_t>(p1) - static_cast<uint16_t>(p2));
    const int16_t dy16 = static_cast<int16_t>(static_cast<uint16_t>(p1 >> 16) - static_cast<uint16_t>(p2 >> 16));
    const int32_t half_w = width / 2;
    if (static_cast<int32_t>(dx16) < -half_w) {
        dx16 = static_cast<int16_t>(static_cast<uint16_t>(dx16) + static_cast<uint16_t>(width));
    }
    if (static_cast<int32_t>(dx16) > half_w) {
        dx16 = static_cast<int16_t>(static_cast<uint16_t>(dx16) - static_cast<uint16_t>(width));
    }

    const int32_t dx = static_cast<int32_t>(dx16);
    const int32_t dy = static_cast<int32_t>(dy16);
    const int32_t d  = static_cast<int32_t>(static_cast<uint32_t>(dy * dy) + static_cast<uint32_t>(dx * dx));
    const int32_t r  = (d < 2) ? d : static_cast<int32_t>(algo::ExactGridDistance::isqrt64(static_cast<uint64_t>(d)));
    const int32_t scaled = static_cast<int32_t>(static_cast<uint32_t>(r) * 1000u);
    const int32_t ans    = static_cast<int32_t>((static_cast<int64_t>(scaled) * 1000LL) / 3000LL);

    if (g_pr_verify_mode) {
        return Hook_RoughTravel_Verify(out, from_prov, to_prov, d, r, ans);
    }
    *out = ans;
    return out;
}

using FnEtsTableLookup    = void*(__fastcall*)(void* ets, bool* exists);
using FnCtryGetCachedMods = void*(__fastcall*)(void* cached);

FnEtsTableLookup    g_orig_ets_lookup          = nullptr;
FnCtryGetCachedMods g_orig_ctry_get_cached_mods = nullptr;

__declspec(noinline) void* Hook_EtsTableLookup_Verify(void* ets, bool* exists, void* elem) {
    bool orig_exists = false;
    void* orig = g_orig_ets_lookup(ets, &orig_exists);
    if (orig != elem || !orig_exists) {
        LogMismatch(g_ets_mismatches, "EtsTableLookup", "fast != orig");
    }
    *exists = orig_exists;
    return orig;
}

void* __fastcall Hook_EtsTableLookup(void* ets, bool* exists) {
    if (g_pr_log_bench) PR_HOT_INC_1024(g_ets_calls);
    if (g_ets_disabled.load(std::memory_order_relaxed) || !ets || !exists) {
        return g_orig_ets_lookup(ets, exists);
    }

    const auto* ets_root_ptr = reinterpret_cast<const uint8_t* const volatile*>(
        static_cast<const uint8_t*>(ets) + 0x08);
    const uint8_t* root = *ets_root_ptr;
    if (!root) {
        return g_orig_ets_lookup(ets, exists);
    }

    const uint32_t tid = __readgsdword(0x48);
    const uint64_t lg  = ReadAt<uint64_t>(root, 0x08);
    if (lg >= 64u) {
        return g_orig_ets_lookup(ets, exists);
    }
    const uint64_t mask = (1ULL << lg) - 1ULL;
    const uint32_t shift = (64u - static_cast<uint32_t>(lg)) & 63u;
    uint64_t idx = (static_cast<uint64_t>(tid) * 0x9E3779B97F4A7C15ULL) >> shift;

    for (uint64_t probes = 0; probes <= mask; ++probes) {
        const uint8_t* slot = root + ((idx + 1ULL) << 4);
        const uint32_t key = *reinterpret_cast<const volatile uint32_t*>(slot);
        if (key == 0u) break;
        if (key == tid) {
            void* elem = *reinterpret_cast<void* const volatile*>(slot + 0x08);
            if (*ets_root_ptr == root) {
                if (g_pr_log_bench) PR_HOT_INC_1024(g_ets_fast);
                if (g_pr_verify_mode) {
                    return Hook_EtsTableLookup_Verify(ets, exists, elem);
                }
                *exists = true;
                return elem;
            }
            break;
        }
        idx = (idx + 1ULL) & mask;
    }

    return g_orig_ets_lookup(ets, exists);
}

// K1 + Cold helper for log_bench / verify_mode / disabled / fallback so hot path
// of Hook_CtryGetCachedMods has ZERO stack frame, ZERO /GS cookie, and ONE flag load.
__declspec(noinline) void* Hook_CtryGetCachedMods_Cold(void* cached) {
    if (g_pr_log_bench) PR_HOT_INC_1024(g_ctry_mods_calls);
    if (cached && !g_ctry_mods_disabled.load(std::memory_order_relaxed)) {
        auto* p = static_cast<uint8_t*>(cached) + 0x08;
        if (*reinterpret_cast<const volatile int32_t*>(p) != 1) {
            if (g_pr_log_bench) PR_HOT_INC_1024(g_ctry_mods_fast);
            if (g_pr_verify_mode) {
                void* orig = g_orig_ctry_get_cached_mods(cached);
                if (orig != p) {
                    LogMismatch(g_ctry_mods_mismatches, "CtryGetCachedMods", "fast != orig");
                }
                return orig;
            }
            return p;
        }
    }
    return g_orig_ctry_get_cached_mods(cached);
}

void* __fastcall Hook_CtryGetCachedMods(void* cached) {
    if (cached && g_ctry_mods_slow_flag.load(std::memory_order_relaxed) == 0u) {
        auto* p = static_cast<uint8_t*>(cached) + 0x08;
        if (*reinterpret_cast<const volatile int32_t*>(p) != 1) {
            return p;
        }
    }
    return Hook_CtryGetCachedMods_Cold(cached);
}

// (G6): CCountry::IsProvInCoringRange (0-RVA) SeqlockRing cache during read-only AI_FM.
using FnIsProvInCoringRange = uint8_t(__fastcall*)(
    const void* country, const void* target_prov, const int32_t* mult_ptr,
    int32_t* out_dist, void* tooltip, uint8_t* out_flag6, uint8_t allow_col, uint8_t flag8);

FnIsProvInCoringRange g_orig_is_prov_in_coring = nullptr;

struct CoreRangeKey {
    uint64_t cid_pid_flags = 0;
    uint64_t oep_ses       = 0;
    int32_t  mult_val      = 0;
    uint32_t mep           = 0;
    uint32_t cmg           = 0;
    uint32_t pad           = 0;
    bool operator==(const CoreRangeKey&) const = default;
};

struct CoreRangeVal {
    int32_t  dist = 0;
    uint8_t  ret  = 0;
    uint8_t  pad[3]{};
};

struct CoreRangeHash {
    static uint32_t Hash(const CoreRangeKey& k) noexcept {
        return eng::algo::SplitMix64Hasher::Hash(
            k.cid_pid_flags ^ (static_cast<uint64_t>(static_cast<uint32_t>(k.mult_val)) * 0x9E3779B97F4A7C15ULL));
    }
};

constexpr uint32_t kCoreRangeSlots = 8192u;
using CoreRangeCache = eng::algo::SeqlockRing<CoreRangeKey, CoreRangeVal, kCoreRangeSlots, 64, CoreRangeHash>;
static_assert(sizeof(CoreRangeCache::Slot) == 64, "CoreRangeCache::Slot must fit in one 64B cache line");
CoreRangeCache* g_coring_range_cache = nullptr;

thread_local int tl_in_coring_verify = 0;

__declspec(noinline) uint8_t Hook_IsProvInCoringRange_Verify(
    const void* country, const void* target_prov, const int32_t* mult_ptr,
    int32_t* out_dist, uint8_t allow_col, uint8_t flag8, int16_t cid, int32_t pid, CoreRangeVal c_val) {
    int32_t orig_dist = 0;
    ++tl_in_coring_verify;
    const uint8_t orig_ret = g_orig_is_prov_in_coring(
        country, target_prov, mult_ptr, out_dist ? &orig_dist : nullptr, nullptr, nullptr, allow_col, flag8);
    --tl_in_coring_verify;
    if (orig_ret != c_val.ret || (out_dist != nullptr && orig_dist != c_val.dist)) {
        char msg[128];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "cid=%d pid=%d ret=%u/%u dist=%d/%d",
                    static_cast<int>(cid), pid,
                    static_cast<unsigned>(c_val.ret), static_cast<unsigned>(orig_ret),
                    c_val.dist, orig_dist);
        LogMismatch(g_coring_mismatches, "IsProvInCoringRange", msg);
    }
    if (out_dist) *out_dist = orig_dist;
    return orig_ret;
}

uint8_t __fastcall Hook_IsProvInCoringRange(
    const void* country, const void* target_prov, const int32_t* mult_ptr,
    int32_t* out_dist, void* tooltip, uint8_t* out_flag6, uint8_t allow_col, uint8_t flag8) {
    if (!eu4_simcache::IsInAiForeignMinister() || tooltip != nullptr || out_flag6 != nullptr ||
        !country || !target_prov || !mult_ptr || !g_coring_range_cache ||
        g_coring_disabled.load(std::memory_order_relaxed) ||
        tl_in_coring_verify > 0 ||
        !eu4_simcache::IsMilMutIdle()) {
        return g_orig_is_prov_in_coring(country, target_prov, mult_ptr, out_dist, tooltip, out_flag6, allow_col, flag8);
    }

    const uint32_t gep = eu4_simcache::GetGlobalEpoch();
    const uint32_t mep = eu4_simcache::GetMilEpoch();
    if (gep == 0u || (mep & 1u) != 0u) {
        return g_orig_is_prov_in_coring(country, target_prov, mult_ptr, out_dist, nullptr, nullptr, allow_col, flag8);
    }

    const int16_t cid = ReadAt<int16_t>(country, 0x24u);
    const int32_t pid = ReadAt<int32_t>(target_prov, 0x20u);
    if (cid < 0 || pid < 0 || pid >= 65536) {
        return g_orig_is_prov_in_coring(country, target_prov, mult_ptr, out_dist, nullptr, nullptr, allow_col, flag8);
    }

    if (g_pr_log_bench) PR_HOT_INC(g_coring_calls);

    const uint32_t cmg      = eu4_simcache::GetCountryModGlobalBump();
    const uint64_t oep_ses  = eu4_simcache::GetProvOwnerEpoch() ^
                              (eu4_simcache::GetSessionEpoch() * 0x517CC1B727220A95ULL);
    const int32_t  mult_val = *mult_ptr;
    const uint64_t cpf =
        (static_cast<uint64_t>(static_cast<uint16_t>(cid)) << 48) |
        (static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 16) |
        (static_cast<uint64_t>(allow_col != 0u ? 1u : 0u) << 2) |
        (static_cast<uint64_t>(flag8 != 0u ? 1u : 0u) << 1) |
        static_cast<uint64_t>(out_dist != nullptr ? 1u : 0u);
    const CoreRangeKey key{cpf, oep_ses, mult_val, mep, cmg, 0u};

    CoreRangeVal c_val{};
    if (g_coring_range_cache->TryLookupOnce(gep, key, c_val) && eu4_simcache::IsMilMutIdle()) {
        if (g_pr_log_bench) PR_HOT_INC(g_coring_hits);
        if (g_pr_verify_mode) {
            return Hook_IsProvInCoringRange_Verify(
                country, target_prov, mult_ptr, out_dist, allow_col, flag8, cid, pid, c_val);
        }
        if (out_dist) *out_dist = c_val.dist;
        return c_val.ret;
    }

    int32_t local_dist = 0;
    const uint8_t res = g_orig_is_prov_in_coring(
        country, target_prov, mult_ptr, out_dist ? &local_dist : nullptr, nullptr, nullptr, allow_col, flag8);
    if (out_dist) *out_dist = local_dist;

    const uint64_t post_oep_ses = eu4_simcache::GetProvOwnerEpoch() ^
                                  (eu4_simcache::GetSessionEpoch() * 0x517CC1B727220A95ULL);
    if (eu4_simcache::IsMilMutIdle() &&
        eu4_simcache::GetGlobalEpoch() == gep &&
        eu4_simcache::GetMilEpoch() == mep &&
        eu4_simcache::GetCountryModGlobalBump() == cmg &&
        post_oep_ses == oep_ses) {
        CoreRangeVal sv{};
        sv.dist = local_dist;
        sv.ret  = res;
        g_coring_range_cache->Store(gep, key, sv);
    }
    return res;
}

} // namespace

bool InitPathRangeAccel(uintptr_t eu4_base, const PathRangeConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    g_pr_log_bench   = cfg.log_bench;
    g_pr_verify_mode = cfg.verify_mode;
    g_range_disabled.store(false, std::memory_order_relaxed);
    g_port_disabled.store(false, std::memory_order_relaxed);
    g_army_disabled.store(false, std::memory_order_relaxed);
    g_rough_disabled.store(false, std::memory_order_relaxed);
    g_ets_disabled.store(false, std::memory_order_relaxed);
    g_ctry_mods_disabled.store(false, std::memory_order_relaxed);
    g_coring_disabled.store(false, std::memory_order_relaxed);

    g_range_installed     = false;
    g_port_installed      = false;
    g_army_installed      = false;
    g_rough_installed     = false;
    g_ets_installed       = false;
    g_ctry_mods_installed = false;
    g_coring_installed    = false;

    if (!cfg.enabled || !eu4_base) return false;

    eu4_simcache::RegisterSessionResetCallback(&OnSessionReset);

    auto install_hook = [&](const eu4::HookSpec& spec, void* detour, void** orig) -> bool {
        if (spec.rva == 0) return false;
        if (!perf_hook::CheckPrologue(eu4_base + spec.rva, spec.prologue, spec.len)) return false;
        return perf_hook::InstallHookNear5(spec.name, eu4_base + spec.rva, spec.prologue, spec.len, spec.near_len,
                                           detour, orig);
    };

    if (cfg.range_witness &&
        eu4::RVA_Fn_GetRangeBase && eu4::RVA_Fn_ProvDist && eu4::RVA_Fn_MapLine &&
        eu4::RVA_Fn_RangeBonus && eu4::RVA_Fn_RelatedBonus && eu4::RVA_Fn_GetDefaultGov &&
        eu4::RVA_Fn_GetFallbackGov && eu4::RVA_g_RangeBonusVal &&
        eu4::RVA_g_GameState && eu4::RVA_g_MapDatabase) {
        g_fn_get_range_base   = reinterpret_cast<FnGetRangeBase>(eu4_base + eu4::RVA_Fn_GetRangeBase);
        g_fn_prov_dist        = reinterpret_cast<FnProvDist>(eu4_base + eu4::RVA_Fn_ProvDist);
        g_fn_map_line         = reinterpret_cast<FnMapLine>(eu4_base + eu4::RVA_Fn_MapLine);
        g_fn_range_bonus      = reinterpret_cast<FnRangeBonus>(eu4_base + eu4::RVA_Fn_RangeBonus);
        g_fn_related_bonus    = reinterpret_cast<FnRelatedBonus>(eu4_base + eu4::RVA_Fn_RelatedBonus);
        g_fn_get_default_gov  = reinterpret_cast<FnGetGovPtr>(eu4_base + eu4::RVA_Fn_GetDefaultGov);
        g_fn_get_fallback_gov = reinterpret_cast<FnGetGovPtr>(eu4_base + eu4::RVA_Fn_GetFallbackGov);
        g_range_bonus_val     = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_RangeBonusVal);

        g_range_installed = install_hook(eu4::kHookIsProvInRange,
                                         reinterpret_cast<void*>(&Hook_IsProvInRange),
                                         reinterpret_cast<void**>(&g_orig_is_prov_in_range));
    }

    if (cfg.port_table_hoist && eu4::RVA_Fn_PortRange && eu4::RVA_Fn_ProvDist && eu4::RVA_g_GameState) {
        g_fn_port_range = reinterpret_cast<FnPortRange>(eu4_base + eu4::RVA_Fn_PortRange);
        g_fn_prov_dist  = reinterpret_cast<FnProvDist>(eu4_base + eu4::RVA_Fn_ProvDist);
        g_port_installed = install_hook(eu4::kHookUpdatePortTable,
                                        reinterpret_cast<void*>(&Hook_UpdatePortTable),
                                        reinterpret_cast<void**>(&g_orig_port_table));
    }

    if (cfg.army_search_memo &&
        eu4::kHookAiArmySearch.rva && eu4::kHookUnitPathSearch.rva &&
        eu4::kHookUnitNeighbourMoves.rva && eu4::kHookArmyHasMod.rva &&
        eu4::kHookArmyGetModVal.rva) {
        perf_hook::PatchTransaction txn(false);
        const bool ok5 =
            install_hook(eu4::kHookAiArmySearch,
                         reinterpret_cast<void*>(&Hook_AiArmySearch),
                         reinterpret_cast<void**>(&g_orig_ai_army_search)) &&
            install_hook(eu4::kHookUnitPathSearch,
                         reinterpret_cast<void*>(&Hook_UnitPathSearch),
                         reinterpret_cast<void**>(&g_orig_unit_path_search)) &&
            install_hook(eu4::kHookUnitNeighbourMoves,
                         reinterpret_cast<void*>(&Hook_UnitNeighbourMoves),
                         reinterpret_cast<void**>(&g_orig_unit_nbr_moves)) &&
            install_hook(eu4::kHookArmyHasMod,
                         reinterpret_cast<void*>(&Hook_ArmyHasMod),
                         reinterpret_cast<void**>(&g_orig_army_has_mod)) &&
            install_hook(eu4::kHookArmyGetModVal,
                         reinterpret_cast<void*>(&Hook_ArmyGetModVal),
                         reinterpret_cast<void**>(&g_orig_army_get_mod_val));
        if (ok5) txn.Commit();
        g_army_installed = ok5;
        if (!g_army_installed) {
            g_army_disabled.store(true, std::memory_order_release);
        }
    }

    if (cfg.rough_travel_isqrt && eu4::RVA_g_MapDatabase) {
        g_rough_installed = install_hook(eu4::kHookRoughTravel,
                                         reinterpret_cast<void*>(&Hook_RoughTravel),
                                         reinterpret_cast<void**>(&g_orig_rough_travel));
    }

    if (cfg.ets_teb_fastpath) {
        g_ctry_mods_slow_flag.store((cfg.log_bench || cfg.verify_mode) ? 1u : 0u, std::memory_order_release);
        g_ets_installed = install_hook(eu4::kHookEtsTableLookup,
                                       reinterpret_cast<void*>(&Hook_EtsTableLookup),
                                       reinterpret_cast<void**>(&g_orig_ets_lookup));
        g_ctry_mods_installed = install_hook(eu4::kHookCtryGetCachedMods,
                                             reinterpret_cast<void*>(&Hook_CtryGetCachedMods),
                                             reinterpret_cast<void**>(&g_orig_ctry_get_cached_mods));
    }

    if (cfg.range_witness && eu4::kHookIsProvInCoreRange.rva != 0u) {
        g_coring_range_cache = new CoreRangeCache();
        g_coring_installed = install_hook(eu4::kHookIsProvInCoreRange,
                                          reinterpret_cast<void*>(&Hook_IsProvInCoringRange),
                                          reinterpret_cast<void**>(&g_orig_is_prov_in_coring));
        if (!g_coring_installed) {
            delete g_coring_range_cache;
            g_coring_range_cache = nullptr;
        }
    }

    if (cfg.log_path[0]) {
        char buf[352];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [PathRange] RangeWitness=%s PortTable=%s ArmyMemo=%s RoughTravel=%s EtsTeb=%s CtryMods=%s CoreRange=%s (ver=%d)",
                    g_range_installed ? "OK" : "OFF",
                    g_port_installed ? "OK" : "OFF",
                    g_army_installed ? "OK" : "OFF",
                    g_rough_installed ? "OK" : "OFF",
                    g_ets_installed ? "OK" : "OFF",
                    g_ctry_mods_installed ? "OK" : "OFF",
                    g_coring_installed ? "OK" : "OFF",
                    cfg.verify_mode ? 1 : 0);
        eng::log::AppendLinePath(cfg.log_path, buf);
    }

    return g_range_installed || g_port_installed || g_army_installed ||
           g_rough_installed || g_ets_installed || g_ctry_mods_installed || g_coring_installed;
}

void ShutdownPathRangeAccel(bool process_terminating) {
    g_range_disabled.store(true, std::memory_order_release);
    g_port_disabled.store(true, std::memory_order_release);
    g_army_disabled.store(true, std::memory_order_release);
    g_rough_disabled.store(true, std::memory_order_release);
    g_ets_disabled.store(true, std::memory_order_release);
    g_ctry_mods_disabled.store(true, std::memory_order_release);
    g_ctry_mods_slow_flag.store(1u, std::memory_order_release);
    g_coring_disabled.store(true, std::memory_order_release);
    g_range_installed     = false;
    g_port_installed      = false;
    g_army_installed      = false;
    g_rough_installed     = false;
    g_ets_installed       = false;
    g_ctry_mods_installed = false;
    g_coring_installed    = false;
    if (!process_terminating) {
        delete g_coring_range_cache;
        g_coring_range_cache = nullptr;
    }
}

PathRangeStats GetPathRangeStats() {
    PathRangeStats s{};
    s.range_calls          = g_range_calls.load(std::memory_order_relaxed);
    s.range_witness_hits   = g_range_witness_hits.load(std::memory_order_relaxed);
    s.range_fast_outs      = g_range_fast_outs.load(std::memory_order_relaxed);
    s.range_mismatches     = g_range_mismatches.load(std::memory_order_relaxed);
    s.port_calls           = g_port_calls.load(std::memory_order_relaxed);
    s.port_fast            = g_port_fast.load(std::memory_order_relaxed);
    s.port_mismatches      = g_port_mismatches.load(std::memory_order_relaxed);
    s.army_mod_calls       = g_army_mod_calls.load(std::memory_order_relaxed);
    s.army_mod_hits        = g_army_mod_hits.load(std::memory_order_relaxed);
    s.army_mod_mismatches  = g_army_mod_mismatches.load(std::memory_order_relaxed);
    s.rough_calls          = g_rough_calls.load(std::memory_order_relaxed);
    s.rough_mismatches     = g_rough_mismatches.load(std::memory_order_relaxed);
    s.ets_calls            = g_ets_calls.load(std::memory_order_relaxed);
    s.ets_fast             = g_ets_fast.load(std::memory_order_relaxed);
    s.ets_mismatches       = g_ets_mismatches.load(std::memory_order_relaxed);
    s.ctry_mods_calls      = g_ctry_mods_calls.load(std::memory_order_relaxed);
    s.ctry_mods_fast       = g_ctry_mods_fast.load(std::memory_order_relaxed);
    s.ctry_mods_mismatches = g_ctry_mods_mismatches.load(std::memory_order_relaxed);
    s.coring_calls         = g_coring_calls.load(std::memory_order_relaxed);
    s.coring_hits          = g_coring_hits.load(std::memory_order_relaxed);
    s.coring_mismatches    = g_coring_mismatches.load(std::memory_order_relaxed);
    return s;
}

}
