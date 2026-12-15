using FnCalcBaseWarScore = int32_t*(__fastcall*)(const void* prov, int32_t* out_val, uint8_t flag_r8b, void* tooltip, int32_t indent);
using FnIsWithinAdjDepth = uint8_t(__fastcall*)(const void* prov, int32_t cur_depth, int32_t max_depth, uint64_t country_tag, const void* gs, uint8_t include_cores);
using FnCalcAiProvWeight = int64_t*(__fastcall*)(const void* prov, int64_t* out_val, uint64_t country_tag);

FnCalcBaseWarScore g_orig_w3_calc_base_ws  = nullptr;
FnIsWithinAdjDepth g_orig_w3_is_within_adj = nullptr;
FnCalcAiProvWeight g_orig_w3_calc_ai_prov_w = nullptr;

bool g_w3_ws_installed  = false;
bool g_w3_adj_installed = false;
bool g_w3_aiw_installed = false;

std::atomic<uint64_t> g_w3_ws_calls{0};
std::atomic<uint64_t> g_w3_ws_hits{0};
std::atomic<uint64_t> g_w3_adj_calls{0};
std::atomic<uint64_t> g_w3_adj_hits{0};
std::atomic<uint64_t> g_w3_aiw_calls{0};
std::atomic<uint64_t> g_w3_aiw_hits{0};
std::atomic<uint64_t> g_w3_mismatches{0};

std::atomic<const std::atomic<uint64_t>*> g_ext_prov_cc_dirty{nullptr};

thread_local int tl_w3_verifying = 0;

struct W3WarScoreKey {
    uint64_t oep       = 0;
    uint64_t owner_raw = 0;
    uint64_t state_sig = 0;
    uint32_t prov_lep  = 0;
    uint32_t tep       = 0;
    uint32_t cmg       = 0;
    uint32_t mep       = 0;
    bool operator==(const W3WarScoreKey&) const = default;
};
constexpr uint32_t kW3WsSlotCount = static_cast<uint32_t>(kMaxCachedProvs * 2u);
using W3WarScoreCache = eng::algo::SeqlockRing<W3WarScoreKey, int32_t, kW3WsSlotCount, 64>;
static_assert(sizeof(W3WarScoreCache::Slot) == 64, "W3WarScoreCache::Slot must fit in one 64B cache line");
W3WarScoreCache* g_w3_ws_cache = nullptr;

constexpr uint32_t kW3AdjTableBits      = 18u;
constexpr uint32_t kW3AdjCoresTableBits = 18u;
constexpr uint32_t kW3AdjKeyBits        = 37u;
using W3AdjDepthCache = eng::algo::AtomicEpochBitCache<kW3AdjTableBits, kW3AdjKeyBits>;
using W3AdjCoresCache = eng::algo::AtomicEpochBitCache<kW3AdjCoresTableBits, kW3AdjKeyBits>;
W3AdjDepthCache* g_w3_adj_cache       = nullptr;
W3AdjCoresCache* g_w3_adj_cores_cache = nullptr;

struct W3AiProvWeightKey {
    uint64_t  state_ep    = 0;
    uintptr_t list_head   = 0;
    uintptr_t list_tail   = 0;
    uint64_t  aux_sig     = 0;
    uint32_t  key_pid_cid = 0;
    uint32_t  prov_lep    = 0;
    uint32_t  list_cnt    = 0;
    uint32_t  pad         = 0;
    bool operator==(const W3AiProvWeightKey&) const = default;
};
struct W3AiProvWeightHash {
    static uint32_t Hash(const W3AiProvWeightKey& k) noexcept {
        return eng::algo::SplitMix64Hasher::Hash(k.key_pid_cid);
    }
};
constexpr uint32_t kW3AiwTableSize = 1u << 15;
using W3AiProvWeightCache = eng::algo::SeqlockRing<W3AiProvWeightKey, int64_t, kW3AiwTableSize, 64, W3AiProvWeightHash>;
W3AiProvWeightCache* g_w3_aiw_cache = nullptr;

__forceinline uint64_t PackAdjDepthKeyImpl(uint16_t prov_id, uint8_t rem_depth, uint16_t country_idx, uint8_t inc_cores) noexcept {
    return (static_cast<uint64_t>(country_idx) << 21) |
           (static_cast<uint64_t>(prov_id) << 5) |
           (static_cast<uint64_t>(rem_depth & 0x0Fu) << 1) |
           static_cast<uint64_t>(inc_cores != 0u ? 1u : 0u);
}

// Proven from eu4.exe +0xA22140 disassembly:
//   - include_cores == 0 reads ONLY static map adjacency/flags + prov+0x468 (owner).
//     Exact epoch: session + strict owner mutations (ProvSetOwner1/2/3 + ChangeTags + ProvReset).
//     Never invalidated by daily/monthly ticks, mil access, diplo, or core/claim edits!
//   - include_cores != 0 also reads cores (+0x490), claims (+0x4C0), and perm-claims (+0x4A8).
//     Keep g_global_epoch + cc_ext for 0-stale guarantee on perm-claims, while dropping g_mil_epoch.
__forceinline uint64_t ComputeW3AdjOwnerOnlyEpoch(const std::atomic<uint64_t>* ow_ext) noexcept {
    return g_session_epoch.load(std::memory_order_acquire)
         + g_prov_owner_strict_epoch.load(std::memory_order_acquire)
         + (ow_ext ? ow_ext->load(std::memory_order_acquire) : 0ULL);
}

__forceinline uint64_t ComputeW3AdjWithCoresEpoch(const std::atomic<uint64_t>* ow_ext,
                                                  const std::atomic<uint64_t>* cc_ext) noexcept {
    return static_cast<uint64_t>(g_global_epoch.load(std::memory_order_acquire))
         + g_session_epoch.load(std::memory_order_acquire)
         + g_prov_owner_strict_epoch.load(std::memory_order_acquire)
         + (ow_ext ? ow_ext->load(std::memory_order_acquire) : 0ULL)
         + (cc_ext ? cc_ext->load(std::memory_order_acquire) : 0ULL);
}

__forceinline uint64_t ComputeW3WarScoreStateSig(const uint8_t* pb, int32_t pid, uint64_t owner_raw, uint8_t flag_r8b, bool& ok) noexcept {
    uint32_t cap_tag = 0u;
    if (!ComputeProvCapTag(owner_raw, pid, cap_tag)) {
        ok = false;
        return 0ULL;
    }
    ok = true;

    const uintptr_t b3b0      = *reinterpret_cast<const uintptr_t*>(pb + 0x3B0u);
    const uintptr_t e3b8      = *reinterpret_cast<const uintptr_t*>(pb + 0x3B8u);
    const uintptr_t b3c8      = *reinterpret_cast<const uintptr_t*>(pb + 0x3C8u);
    const uintptr_t e3d0      = *reinterpret_cast<const uintptr_t*>(pb + 0x3D0u);
    const uint32_t  raw_manp  = *reinterpret_cast<const uint32_t*>(pb + 0x3E0u);
    const uint32_t  raw_tax   = *reinterpret_cast<const uint32_t*>(pb + 0x3E4u);
    const uint32_t  raw_prod  = *reinterpret_cast<const uint32_t*>(pb + 0x3E8u);
    const uint32_t  prov_3f8  = *reinterpret_cast<const uint32_t*>(pb + 0x3F8u);
    const uint32_t  prov_428  = *reinterpret_cast<const uint32_t*>(pb + 0x428u);
    const uint8_t   prov_958  = pb[0x958u];
    const uint32_t  prov_2de0 = *reinterpret_cast<const uint32_t*>(pb + 0x2DE0u);
    const uint32_t  prov_2df0 = *reinterpret_cast<const uint32_t*>(pb + 0x2DF0u);
    const uint32_t  prov_2df4 = *reinterpret_cast<const uint32_t*>(pb + 0x2DF4u);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    uint64_t rev_tag = 0ULL;
    if (gs) {
        const auto* gsb = reinterpret_cast<const uint8_t*>(gs);
        rev_tag = (gsb[0x1E66u] == 7u && gsb[0x1E6Fu] != 0u)
            ? *reinterpret_cast<const uint64_t*>(gsb + 0x1E68u)
            : *reinterpret_cast<const uint64_t*>(gsb + 0x1E60u);
    }

    uint64_t owner_aux = 0ULL;
    uint64_t overlord_tag = 0ULL;
    uint8_t  overlord_145 = 0u;
    if ((owner_raw >> 56) != 0ULL) {
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        const auto* carr   = cm ? *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
        const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
        const int16_t ocid = static_cast<int16_t>(owner_raw >> 32);
        if (carr && ocid >= 0 && ocid < ccnt && carr[ocid]) {
            overlord_tag = *reinterpret_cast<const uint64_t*>(carr[ocid] + 0x18F0u);
            if ((overlord_tag >> 56) != 0ULL) {
                const int16_t ovid = static_cast<int16_t>(overlord_tag >> 32);
                if (ovid >= 0 && ovid < ccnt && carr[ovid]) {
                    overlord_145 = carr[ovid][0x145u];
                }
            }
            if (flag_r8b != 0u && static_cast<int32_t>(prov_2de0) < 1) {
                const uint32_t o_1fd4 = *reinterpret_cast<const uint32_t*>(carr[ocid] + 0x1FD4u);
                const uint32_t o_e1c  = *reinterpret_cast<const uint32_t*>(carr[ocid] + 0xE1Cu);
                owner_aux = (static_cast<uint64_t>(o_1fd4) << 32) | static_cast<uint64_t>(o_e1c);
            }
        }
    }

    const uint64_t raw_dev_mix =
        ((static_cast<uint64_t>(raw_tax) << 32) | static_cast<uint64_t>(raw_prod)) ^
        ((static_cast<uint64_t>(raw_manp) << 32) | static_cast<uint64_t>(cap_tag)) * 0x5851F42D4C957F2DULL;

    uint64_t h = (static_cast<uint64_t>(e3b8 - b3b0) * 0x9E3779B97F4A7C15ULL) ^
                 (static_cast<uint64_t>(b3b0) * 0xD6E8FEB86659FD93ULL) ^
                 (static_cast<uint64_t>(e3d0 - b3c8) * 0x517CC1B727220A95ULL) ^
                 raw_dev_mix ^
                 ((static_cast<uint64_t>(prov_428) << 32) | static_cast<uint64_t>(prov_2df0)) ^
                 ((static_cast<uint64_t>(prov_2df4) << 32) | static_cast<uint64_t>(prov_2de0)) * 0xA0761D6478BD642FULL ^
                 ((static_cast<uint64_t>(prov_3f8) << 16) | (static_cast<uint64_t>(prov_958) << 8) | static_cast<uint64_t>(overlord_145)) * 0xE7037ED1A0B428DBULL ^
                 (rev_tag * 0xBF58476D1CE4E5B9ULL) ^
                 (overlord_tag * 0x2545F4914F6CDD1DULL) ^
                 (owner_aux * 0x94D049BB133111EBULL);
    return h;
}

int32_t* __fastcall Hook_CalcBaseWarScore(const void* prov, int32_t* out_val, uint8_t flag_r8b, void* tooltip, int32_t indent) {
    if (!prov || !out_val || tooltip != nullptr || !g_w3_ws_cache || !g_prov_dev_slots || tl_w3_verifying > 0) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, tooltip, indent);
    }
    if (g_mil_mut_depth.load(std::memory_order_acquire) != 0) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    }
    if (!g_ext_prov_owner_dirty.load(std::memory_order_acquire)) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    const int32_t pid = *reinterpret_cast<const int32_t*>(pb + 0x20u);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxCachedProvs) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    }

    const uint32_t prov_lep = g_prov_dev_slots[pid].local_epoch.load(std::memory_order_acquire);
    const uint32_t gep      = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t mep      = g_mil_epoch.load(std::memory_order_acquire);
    if ((prov_lep & 1u) != 0u || (mep & 1u) != 0u || gep == 0u) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    }

    const uint64_t owner_raw = *reinterpret_cast<const uint64_t*>(pb + 0x468u);
    bool sig_ok = false;
    const uint64_t state_sig = ComputeW3WarScoreStateSig(pb, pid, owner_raw, flag_r8b, sig_ok);
    if (!sig_ok) {
        return g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    }

    if (g_cfg.log_bench) SC_HOT_INC(g_w3_ws_calls);

    const uint32_t tep = g_trade_power_epoch.load(std::memory_order_acquire);
    const uint32_t cmg = g_country_mod_global_bump.load(std::memory_order_acquire);
    const uint64_t oep = GetCombinedProvOwnerEpoch() ^
                         (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);

    const W3WarScoreKey key{oep, owner_raw, state_sig, prov_lep, tep, cmg, mep};
    const uint32_t slot_idx = (static_cast<uint32_t>(pid) << 1) | (flag_r8b != 0u ? 1u : 0u);

    int32_t c_val = 0;
    if (g_w3_ws_cache->TryLookupIndexed(slot_idx, gep, key, c_val) &&
        g_mil_mut_depth.load(std::memory_order_acquire) == 0) {
        if (g_cfg.log_bench) SC_HOT_INC(g_w3_ws_hits);
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            ++tl_w3_verifying;
            int32_t* ret = g_orig_w3_calc_base_ws(prov, &orig_v, flag_r8b, nullptr, indent);
            --tl_w3_verifying;
            if (orig_v != c_val) {
                LogSimVerifyMismatch(g_w3_mismatches, 1u,
                    "W3_WarScore pid=%d flag=%u cached=%d orig=%d",
                    pid, static_cast<unsigned>(flag_r8b), c_val, orig_v);
            }
            *out_val = orig_v;
            return (ret == &orig_v) ? out_val : ret;
        }
        *out_val = c_val;
        return out_val;
    }

    int32_t* ret = g_orig_w3_calc_base_ws(prov, out_val, flag_r8b, nullptr, indent);
    const int32_t computed = *out_val;

    const uint64_t post_oep = GetCombinedProvOwnerEpoch() ^
                              (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);
    bool post_sig_ok = false;
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        g_prov_dev_slots[pid].local_epoch.load(std::memory_order_acquire) == prov_lep &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        g_trade_power_epoch.load(std::memory_order_acquire) == tep &&
        g_country_mod_global_bump.load(std::memory_order_acquire) == cmg &&
        g_mil_epoch.load(std::memory_order_acquire) == mep &&
        post_oep == oep &&
        *reinterpret_cast<const uint64_t*>(pb + 0x468u) == owner_raw &&
        ComputeW3WarScoreStateSig(pb, pid, owner_raw, flag_r8b, post_sig_ok) == state_sig &&
        post_sig_ok) {
        g_w3_ws_cache->StoreIndexed(slot_idx, gep, key, computed);
    }
    return ret;
}

uint8_t __fastcall Hook_IsWithinAdjDepth(const void* prov, int32_t cur_depth, int32_t max_depth,
                                         uint64_t country_tag, const void* gs, uint8_t include_cores) {
    if (!prov || !gs || !g_w3_adj_cache || tl_w3_verifying > 0) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }
    if (tl_in_ai_fm <= 0 || g_mil_mut_depth.load(std::memory_order_acquire) != 0) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    const std::atomic<uint64_t>* ow_ext = g_ext_prov_owner_dirty.load(std::memory_order_acquire);
    const std::atomic<uint64_t>* cc_ext = g_ext_prov_cc_dirty.load(std::memory_order_acquire);
    if (!ow_ext || !cc_ext) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    const uintptr_t cur_gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (reinterpret_cast<uintptr_t>(gs) != cur_gs) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(prov) + 0x20u);
    const int64_t rem64 = (cur_depth < max_depth)
        ? (static_cast<int64_t>(max_depth) - static_cast<int64_t>(cur_depth))
        : 0LL;
    // Bypass cache for recursive rem64 == 0 leaf calls (cheap direct check; avoids thrashing expensive rem >= 1 sea-BFS entries!).
    if (pid < 0 || pid >= 65536 || rem64 <= 0LL || rem64 >= 16LL) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    if ((g_mil_epoch.load(std::memory_order_acquire) & 1u) != 0u) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    const uint16_t cid    = static_cast<uint16_t>(country_tag >> 32);
    const uint8_t  inc    = (include_cores != 0u) ? 1u : 0u;
    const uint64_t key37  = PackAdjDepthKeyImpl(static_cast<uint16_t>(pid), static_cast<uint8_t>(rem64), cid, inc);

    if (inc == 0u) {
        const uint64_t raw_ep = ComputeW3AdjOwnerOnlyEpoch(ow_ext);
        const W3AdjDepthCache::Snapshot snap = g_w3_adj_cache->Prepare(raw_ep, key37);
        if (!snap.valid) {
            return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
        }
        if (g_cfg.log_bench) SC_HOT_INC(g_w3_adj_calls);

        uint8_t cached = 0;
        if (g_w3_adj_cache->TryLookup(snap, cached) &&
            g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
            ComputeW3AdjOwnerOnlyEpoch(ow_ext) == raw_ep) {
            if (g_cfg.log_bench) SC_HOT_INC(g_w3_adj_hits);
            if (g_cfg.verify_mode) {
                ++tl_w3_verifying;
                const uint8_t orig_r = g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
                --tl_w3_verifying;
                if (orig_r != cached) {
                    LogSimVerifyMismatch(g_w3_mismatches, 1u,
                        "W3_AdjDepth pid=%d rem=%lld cid=%u inc=0 cached=%u orig=%u",
                        pid, static_cast<long long>(rem64), static_cast<unsigned>(cid),
                        static_cast<unsigned>(cached), static_cast<unsigned>(orig_r));
                }
                return orig_r;
            }
            return cached;
        }

        const uint8_t res = g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
        if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
            ComputeW3AdjOwnerOnlyEpoch(ow_ext) == raw_ep) {
            g_w3_adj_cache->Store(snap, res);
        }
        return res;
    }

    if (!g_w3_adj_cores_cache) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }
    const uint64_t raw_ep = ComputeW3AdjWithCoresEpoch(ow_ext, cc_ext);
    const W3AdjCoresCache::Snapshot snap = g_w3_adj_cores_cache->Prepare(raw_ep, key37);
    if (!snap.valid) {
        return g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    }

    if (g_cfg.log_bench) SC_HOT_INC(g_w3_adj_calls);

    uint8_t cached = 0;
    if (g_w3_adj_cores_cache->TryLookup(snap, cached) &&
        g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        ComputeW3AdjWithCoresEpoch(ow_ext, cc_ext) == raw_ep) {
        if (g_cfg.log_bench) SC_HOT_INC(g_w3_adj_hits);
        if (g_cfg.verify_mode) {
            ++tl_w3_verifying;
            const uint8_t orig_r = g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
            --tl_w3_verifying;
            if (orig_r != cached) {
                LogSimVerifyMismatch(g_w3_mismatches, 1u,
                    "W3_AdjDepth pid=%d rem=%lld cid=%u inc=1 cached=%u orig=%u",
                    pid, static_cast<long long>(rem64), static_cast<unsigned>(cid),
                    static_cast<unsigned>(cached), static_cast<unsigned>(orig_r));
            }
            return orig_r;
        }
        return cached;
    }

    const uint8_t res = g_orig_w3_is_within_adj(prov, cur_depth, max_depth, country_tag, gs, include_cores);
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        ComputeW3AdjWithCoresEpoch(ow_ext, cc_ext) == raw_ep) {
        g_w3_adj_cores_cache->Store(snap, res);
    }
    return res;
}

__forceinline uint64_t ComputeW3AiwStateEpoch(uint32_t gep, uint32_t mep) noexcept {
    return (static_cast<uint64_t>(gep) * 0x9E3779B97F4A7C15ULL) ^
           (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL) ^
           (static_cast<uint64_t>(mep) * 0xBF58476D1CE4E5B9ULL) ^
           (static_cast<uint64_t>(g_country_mod_global_bump.load(std::memory_order_acquire)) * 0x94D049BB133111EBULL) ^
           (GetCombinedProvOwnerEpoch() * 0xD6E8FEB86659FD93ULL) ^
           (g_ai_prov_desire_epoch.load(std::memory_order_acquire) * 0xE7037ED1A0B428DBULL);
}

int64_t* __fastcall Hook_CalcAiProvWeight(const void* prov, int64_t* out_val, uint64_t country_tag) {
    if (!prov || !out_val || !g_w3_aiw_cache || !g_prov_dev_slots || tl_w3_verifying > 0) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }
    if (tl_in_ai_fm <= 0 || g_mil_mut_depth.load(std::memory_order_acquire) != 0) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }
    if (!g_ext_prov_owner_dirty.load(std::memory_order_acquire)) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }

    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    const int32_t pid = *reinterpret_cast<const int32_t*>(pb + 0x20u);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxCachedProvs) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }

    const uint32_t prov_lep = g_prov_dev_slots[pid].local_epoch.load(std::memory_order_acquire);
    const uint32_t gep      = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t mep      = g_mil_epoch.load(std::memory_order_acquire);
    if ((prov_lep & 1u) != 0u || (mep & 1u) != 0u || gep == 0u) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }

    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const auto* carr   = cm ? *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    const int16_t tcid = static_cast<int16_t>(country_tag >> 32);
    const uint64_t owner_raw = *reinterpret_cast<const uint64_t*>(pb + 0x468u);
    const int16_t ocid = static_cast<int16_t>(owner_raw >> 32);
    if (!carr || tcid < 0 || tcid >= ccnt || !carr[tcid] || ocid < 0 || ocid >= ccnt || !carr[ocid]) {
        return g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    }

    if (g_cfg.log_bench) SC_HOT_INC(g_w3_aiw_calls);

    const uint8_t*  tctry    = carr[tcid];
    const uint8_t*  octry    = carr[ocid];
    const uintptr_t lhead    = *reinterpret_cast<const uintptr_t*>(tctry + 0x470u);
    const uintptr_t ltail    = *reinterpret_cast<const uintptr_t*>(tctry + 0x478u);
    const uint32_t  lcnt     = *reinterpret_cast<const uint32_t*>(tctry + 0x480u);
    const int32_t   ocap     = *reinterpret_cast<const int32_t*>(octry + 0x14B8u);
    const uint8_t*  tcap_p   = *reinterpret_cast<const uint8_t* const*>(tctry + 0x14B0u);
    const uint64_t  tcap_340 = tcap_p ? *reinterpret_cast<const uint64_t*>(tcap_p + 0x340u) : 0ULL;

    const uint64_t state_ep = ComputeW3AiwStateEpoch(gep, mep);
    const uint64_t aux_sig  = (owner_raw * 0x9E3779B97F4A7C15ULL) ^
                              (static_cast<uint64_t>(static_cast<uint32_t>(ocap)) << 32) ^
                              tcap_340;
    const uint32_t key_pid_cid = (static_cast<uint32_t>(static_cast<uint16_t>(tcid)) << 16) |
                                 static_cast<uint32_t>(static_cast<uint16_t>(pid));
    const W3AiProvWeightKey key{state_ep, lhead, ltail, aux_sig, key_pid_cid, prov_lep, lcnt, 0u};

    int64_t c_val = 0;
    if (g_w3_aiw_cache->TryLookupOnce(gep, key, c_val) &&
        g_mil_mut_depth.load(std::memory_order_acquire) == 0) {
        if (g_cfg.log_bench) SC_HOT_INC(g_w3_aiw_hits);
        if (g_cfg.verify_mode) {
            int64_t orig_v = 0;
            ++tl_w3_verifying;
            int64_t* ret = g_orig_w3_calc_ai_prov_w(prov, &orig_v, country_tag);
            --tl_w3_verifying;
            if (orig_v != c_val) {
                LogSimVerifyMismatch(g_w3_mismatches, 1u,
                    "W3_AiProvW pid=%d tcid=%d cached=%lld orig=%lld",
                    pid, static_cast<int>(tcid),
                    static_cast<long long>(c_val), static_cast<long long>(orig_v));
            }
            *out_val = orig_v;
            return (ret == &orig_v) ? out_val : ret;
        }
        *out_val = c_val;
        return out_val;
    }

    int64_t* ret = g_orig_w3_calc_ai_prov_w(prov, out_val, country_tag);
    const int64_t computed = *out_val;

    const uint32_t post_gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t post_mep = g_mil_epoch.load(std::memory_order_acquire);
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        post_gep == gep && post_mep == mep &&
        g_prov_dev_slots[pid].local_epoch.load(std::memory_order_acquire) == prov_lep &&
        ComputeW3AiwStateEpoch(post_gep, post_mep) == state_ep &&
        *reinterpret_cast<const uint64_t*>(pb + 0x468u) == owner_raw &&
        *reinterpret_cast<const uintptr_t*>(tctry + 0x470u) == lhead &&
        *reinterpret_cast<const uintptr_t*>(tctry + 0x478u) == ltail &&
        *reinterpret_cast<const uint32_t*>(tctry + 0x480u) == lcnt) {
        g_w3_aiw_cache->Store(gep, key, computed);
    }
    return ret;
}

void OnWave3SessionReset() {
    g_ai_prov_desire_epoch.fetch_add(1u, std::memory_order_acq_rel);
    const std::atomic<uint64_t>* ow_ext = g_ext_prov_owner_dirty.load(std::memory_order_acquire);
    const std::atomic<uint64_t>* cc_ext = g_ext_prov_cc_dirty.load(std::memory_order_acquire);
    if (g_w3_adj_cache) {
        g_w3_adj_cache->Reset(ComputeW3AdjOwnerOnlyEpoch(ow_ext));
    }
    if (g_w3_adj_cores_cache) {
        g_w3_adj_cores_cache->Reset(ComputeW3AdjWithCoresEpoch(ow_ext, cc_ext));
    }
}

// LTCG-safe W^X wrapper for IsWithinAdjDepth (+0x0A22140): preserves R10/R11/XMM0..5 and forwards args 5..6.
void* EmitIsWithinAdjDepthStub() {
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(160));
    if (!buf) return nullptr;
    size_t n = 0;
    auto b   = [&](uint8_t v)  { buf[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(buf + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(buf + n, &v, 8); n += 8; };

    b(0x41); b(0x52);
    b(0x41); b(0x53);
    b(0x48); b(0x81); b(0xEC); u32(0x98u);
    b(0xF3); b(0x0F); b(0x7F); b(0x44); b(0x24); b(0x30);
    b(0xF3); b(0x0F); b(0x7F); b(0x4C); b(0x24); b(0x40);
    b(0xF3); b(0x0F); b(0x7F); b(0x54); b(0x24); b(0x50);
    b(0xF3); b(0x0F); b(0x7F); b(0x5C); b(0x24); b(0x60);
    b(0xF3); b(0x0F); b(0x7F); b(0x64); b(0x24); b(0x70);
    b(0xF3); b(0x0F); b(0x7F); b(0xAC); b(0x24); u32(0x80u);
    b(0x48); b(0x8B); b(0x84); b(0x24); u32(0xD0u);
    b(0x48); b(0x89); b(0x44); b(0x24); b(0x20);
    b(0x48); b(0x8B); b(0x84); b(0x24); u32(0xD8u);
    b(0x48); b(0x89); b(0x44); b(0x24); b(0x28);
    b(0x48); b(0xB8); u64(reinterpret_cast<uint64_t>(&Hook_IsWithinAdjDepth));
    b(0xFF); b(0xD0);
    b(0xF3); b(0x0F); b(0x6F); b(0x44); b(0x24); b(0x30);
    b(0xF3); b(0x0F); b(0x6F); b(0x4C); b(0x24); b(0x40);
    b(0xF3); b(0x0F); b(0x6F); b(0x54); b(0x24); b(0x50);
    b(0xF3); b(0x0F); b(0x6F); b(0x5C); b(0x24); b(0x60);
    b(0xF3); b(0x0F); b(0x6F); b(0x64); b(0x24); b(0x70);
    b(0xF3); b(0x0F); b(0x6F); b(0xAC); b(0x24); u32(0x80u);
    b(0x48); b(0x81); b(0xC4); u32(0x98u);
    b(0x41); b(0x5B);
    b(0x41); b(0x5A);
    b(0xC3);

    FlushInstructionCache(GetCurrentProcess(), buf, n);
    return buf;
}

void InitWave3Hooks(uintptr_t eu4_base) {
    (void)eu4_base;
    static bool s_w3_reset_cb_registered = false;
    if (!s_w3_reset_cb_registered) {
        s_w3_reset_cb_registered = true;
        RegisterSessionResetCallback(&OnWave3SessionReset);
    }

    if (eu4::kHookCalcBaseWarScore.rva != 0 && g_prov_dev_slots != nullptr) {
        g_w3_ws_cache = new W3WarScoreCache();
        g_w3_ws_installed = InstallHookSpec(eu4::kHookCalcBaseWarScore, &Hook_CalcBaseWarScore, &g_orig_w3_calc_base_ws);
        if (!g_w3_ws_installed) {
            delete g_w3_ws_cache;
            g_w3_ws_cache = nullptr;
        }
    }
    if (eu4::kHookIsWithinAdjDepth.rva != 0) {
        g_w3_adj_cache       = new W3AdjDepthCache();
        g_w3_adj_cores_cache = new W3AdjCoresCache();
        OnWave3SessionReset();
        if (void* adj_stub = EmitIsWithinAdjDepthStub()) {
            g_w3_adj_installed = InstallHookSpec(
                eu4::kHookIsWithinAdjDepth,
                reinterpret_cast<decltype(&Hook_IsWithinAdjDepth)>(adj_stub),
                &g_orig_w3_is_within_adj);
        }
        if (!g_w3_adj_installed) {
            delete g_w3_adj_cache;       g_w3_adj_cache       = nullptr;
            delete g_w3_adj_cores_cache; g_w3_adj_cores_cache = nullptr;
        }
    }
    if (eu4::kHookCalcAiProvWeight.rva != 0 && g_prov_dev_slots != nullptr) {
        g_w3_aiw_cache = new W3AiProvWeightCache();
        g_w3_aiw_installed = InstallHookSpec(eu4::kHookCalcAiProvWeight, &Hook_CalcAiProvWeight, &g_orig_w3_calc_ai_prov_w);
        if (!g_w3_aiw_installed) {
            delete g_w3_aiw_cache;
            g_w3_aiw_cache = nullptr;
        }
    }

    if (g_cfg.log_path[0]) {
        char buf[320];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [Wave3-LateAI] CalcBaseWarScore=%s IsWithinAdjDepth=%s CalcAiProvWeight=%s",
                  g_w3_ws_installed  ? "OK" : "OFF",
                  g_w3_adj_installed ? "OK" : "OFF",
                  g_w3_aiw_installed ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownWave3Hooks(bool process_terminating) {
    g_w3_ws_installed  = false;
    g_w3_adj_installed = false;
    g_w3_aiw_installed = false;
    if (!process_terminating) {
        delete g_w3_ws_cache;        g_w3_ws_cache        = nullptr;
        delete g_w3_adj_cache;       g_w3_adj_cache       = nullptr;
        delete g_w3_adj_cores_cache; g_w3_adj_cores_cache = nullptr;
        delete g_w3_aiw_cache;       g_w3_aiw_cache       = nullptr;
    }
}
