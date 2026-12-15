// EU4 Combat, Core History & AE Native Hooks (0-RVA, 100% bit-exact, 0-LSB OOS, Ironman/MP safe):
//   1. Rebel Faction Short-Circuit Reorder (+0x0A855B0 -> +0x0AA7230)
//   2. HRE Emperor Access Memo (+0x08275E0 -> +0x03BB250)
//   3. CRegiment::CalcUnitTypeStrength (+0x0AE01D0) Lock-Free SeqlockRing Memo
//   4. CProvince::GetLastCoreActivityDate (+0x09FA230) Top-Level SeqlockRing Memo
//   5. CalcAggressiveExpansion (+0x0388880) Lock-Free SeqlockRing Front-End (bypasses 0x1581820 spinlock)

using FnWnRebelShortCircuit   = void(__fastcall*)(void* mgr, void* ctry);
using FnWnCalcTotalUnrest     = int32_t*(__fastcall*)(void* fac, int32_t* out_unrest);
using FnWnRebelAddA85650      = void(__fastcall*)(void* mgr, void* fac, int32_t* zero_ptr);
using FnWnHreEmperorAccess    = void(__fastcall*)(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4);
using FnWnHasMilAccessOv      = uint8_t(__fastcall*)(void* ctry, uint64_t other_tag);
using FnWnCalcUnitTypeStr     = int32_t*(__fastcall*)(int32_t* out_ptr, void* ctry, void* unit_type, void* opt_prov);
using FnWnGetLastCoreActivity = int32_t*(__fastcall*)(void* prov, int32_t* out, void* hist_node,
                                                      uint64_t country_tag, const int32_t* min_date_ptr,
                                                      int32_t* in_out_best);
using FnWnCalcAE              = int32_t*(__fastcall*)(void* actor_ctry, int32_t* out_ae,
                                                      const int32_t* base_ae_ptr, void* prov,
                                                      uint8_t flag, void* tooltip,
                                                      uint64_t target_tag, void* explicit_cache);
using FnWnEtsLookup           = void**(__fastcall*)(void* ets_obj, uint8_t* out_exists);

FnWnRebelShortCircuit   g_orig_wn_rebel_sc       = nullptr;
FnWnCalcTotalUnrest     fn_wn_calc_total_unrest  = nullptr;
FnWnRebelAddA85650      fn_wn_rebel_add          = nullptr;
FnWnHreEmperorAccess    g_orig_wn_hre_access     = nullptr;
FnWnHasMilAccessOv      g_orig_wn_has_mil_acc_ov = nullptr;
FnWnCalcUnitTypeStr     g_orig_wn_calc_unit_str  = nullptr;
FnWnGetLastCoreActivity g_orig_wn_get_last_core  = nullptr;
FnWnCalcAE              g_orig_wn_calc_ae        = nullptr;
FnWnEtsLookup           fn_wn_ets_lookup         = nullptr;

std::atomic<bool> g_wn_rebel_sc_installed{false};
std::atomic<bool> g_wn_hre_memo_installed{false};
std::atomic<bool> g_wn_unit_str_installed{false};
std::atomic<bool> g_wn_core_act_installed{false};
std::atomic<bool> g_wn_calc_ae_installed{false};

alignas(64) std::atomic<uint64_t> g_wn_rebel_sc_skips{0};
alignas(64) std::atomic<uint64_t> g_wn_hre_memo_hits{0};
alignas(64) std::atomic<uint64_t> g_wn_unit_str_hits{0};
alignas(64) std::atomic<uint64_t> g_wn_core_act_hits{0};
alignas(64) std::atomic<uint64_t> g_wn_calc_ae_hits{0};
alignas(64) std::atomic<uint64_t> g_wn_mismatches{0};

// ============================================================================
// N6: Rebel Faction Short-Circuit Reorder (+0x0A855B0 -> +0x0AA7230)
// Verified 100% pure read-only 0xAA7230; check fac+0x148 < 100000 BEFORE CalcTotalUnrest!
// ============================================================================
void __fastcall Hook_WnRebelShortCircuit(void* mgr, void* ctry) {
    if (!mgr || !ctry || !fn_wn_calc_total_unrest || !fn_wn_rebel_add) {
        g_orig_wn_rebel_sc(mgr, ctry);
        return;
    }
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    if (*reinterpret_cast<const int32_t*>(cb + 0x1344u) == 0 && cb[0x26u] != 7u) {
        return;
    }
    void* const* beg = *reinterpret_cast<void* const* const*>(cb + 0xE68u);
    void* const* end = *reinterpret_cast<void* const* const*>(cb + 0xE70u);
    if (!beg || end <= beg) return;

    for (void* const* it = beg; it != end; ++it) {
        void* fac = *it;
        if (!fac) continue;
        if (*reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(fac) + 0x148u) < 100000) {
            SC_HOT_INC(g_wn_rebel_sc_skips);
            if (g_cfg.verify_mode) {
                int32_t dummy_u = 0;
                fn_wn_calc_total_unrest(fac, &dummy_u);
            }
            continue;
        }
        int32_t unrest = 0;
        fn_wn_calc_total_unrest(fac, &unrest);
        if (unrest > 0) {
            int32_t zero = 0;
            fn_wn_rebel_add(mgr, fac, &zero);
        }
    }
}

// ============================================================================
// N7a: HRE Emperor Access Memo (+0x08275E0 -> +0x03BB250)
// Pure per-call memo with cycle guard; 0x03BB250 is non-leaf (standard Win64 ABI).
// ============================================================================
struct HreAccMemoFrame {
    HreAccMemoFrame* prev       = nullptr;
    uint64_t         active_tag = 0;
    uint8_t          state[8192]{}; // 0=unseen, 1=false, 2=true, 3=in_progress
};
thread_local HreAccMemoFrame* tl_wn_hre_memo = nullptr;

struct ScopedHreMemoFrame {
    HreAccMemoFrame frame{};
    ScopedHreMemoFrame() noexcept {
        frame.prev = tl_wn_hre_memo;
        tl_wn_hre_memo = &frame;
    }
    ~ScopedHreMemoFrame() noexcept {
        tl_wn_hre_memo = frame.prev;
    }
    ScopedHreMemoFrame(const ScopedHreMemoFrame&) = delete;
    ScopedHreMemoFrame& operator=(const ScopedHreMemoFrame&) = delete;
};

void __fastcall Hook_WnHreEmperorAccess(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    ScopedHreMemoFrame guard;
    g_orig_wn_hre_access(a1, a2, a3, a4);
}

uint8_t __fastcall Hook_WnHasMilAccessOv(void* ctry, uint64_t other_tag) {
    HreAccMemoFrame* mf = tl_wn_hre_memo;
    if (!mf || !ctry) {
        return g_orig_wn_has_mil_acc_ov(ctry, other_tag);
    }
    if (mf->active_tag == 0ULL) {
        mf->active_tag = other_tag;
    } else if (mf->active_tag != other_tag) {
        return g_orig_wn_has_mil_acc_ov(ctry, other_tag);
    }
    const int16_t cid = static_cast<int16_t>(
        (*reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(ctry) + 0x20u)) >> 32);
    if (cid < 0 || static_cast<uint32_t>(cid) >= 8192u) {
        return g_orig_wn_has_mil_acc_ov(ctry, other_tag);
    }
    const uint8_t st = mf->state[cid];
    if (st == 1u || st == 2u) {
        const uint8_t fast_r = (st == 2u) ? 1u : 0u;
        if (g_cfg.verify_mode) {
            const uint8_t orig_r = g_orig_wn_has_mil_acc_ov(ctry, other_tag);
            if (orig_r != fast_r) {
                LogSimVerifyMismatch(g_wn_mismatches, 1u,
                    "WN_HreMilAcc cid=%d fast=%u orig=%u", static_cast<int>(cid), fast_r, orig_r);
            }
            return orig_r;
        }
        SC_HOT_INC(g_wn_hre_memo_hits);
        return fast_r;
    }
    if (st == 3u) {
        return g_orig_wn_has_mil_acc_ov(ctry, other_tag);
    }
    mf->state[cid] = 3u;
    const uint8_t res = g_orig_wn_has_mil_acc_ov(ctry, other_tag);
    mf->state[cid] = res ? 2u : 1u;
    return res;
}

// ============================================================================
// N7b: CRegiment::CalcUnitTypeStrength (+0x0AE01D0) Lock-Free SeqlockRing Memo
// ============================================================================
struct UnitTypeStrKey {
    uintptr_t unit_type  = 0;
    uint64_t  tech_sig   = 0;
    uint64_t  cmg_gep    = 0;
    uint64_t  ses_cid_tc = 0;
    int32_t   cur_date   = 0;
    int32_t   prov_594   = 0;
    bool operator==(const UnitTypeStrKey& o) const noexcept {
        return unit_type == o.unit_type && tech_sig == o.tech_sig &&
               cmg_gep == o.cmg_gep && ses_cid_tc == o.ses_cid_tc &&
               cur_date == o.cur_date && prov_594 == o.prov_594;
    }
};
constexpr uint32_t kWnUnitStrSlots = 16384u;
struct alignas(64) UnitTypeStrSlot {
    std::atomic<uint32_t> seq{0};
    int32_t        val = 0;
    UnitTypeStrKey key{};
};
static_assert(sizeof(UnitTypeStrSlot) == 64, "UnitTypeStrSlot must fit in one 64B cache line");
std::atomic<UnitTypeStrSlot*> g_wn_unit_str_ring{nullptr};

__forceinline uint32_t HashUnitTypeStrKey(const UnitTypeStrKey& k) noexcept {
    uint64_t h = k.unit_type ^ (k.tech_sig * 0x9E3779B97F4A7C15ULL);
    h ^= (k.ses_cid_tc * 0xBF58476D1CE4E5B9ULL) ^ k.cmg_gep ^
         (static_cast<uint64_t>(static_cast<uint32_t>(k.prov_594)) * 0x94D049BB133111EBULL);
    h ^= (h >> 33);
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= (h >> 33);
    return static_cast<uint32_t>(h) & (kWnUnitStrSlots - 1u);
}

int32_t* __fastcall Hook_WnCalcUnitTypeStr(int32_t* out_ptr, void* ctry, void* unit_type, void* opt_prov) {
    UnitTypeStrSlot* ring = g_wn_unit_str_installed.load(std::memory_order_acquire)
        ? g_wn_unit_str_ring.load(std::memory_order_acquire)
        : nullptr;
    if (!out_ptr || !ctry || !unit_type || !ring) {
        return g_orig_wn_calc_unit_str(out_ptr, ctry, unit_type, opt_prov);
    }
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    const auto* tech = *reinterpret_cast<const uint8_t* const*>(cb + 0x2440u);
    if (!tech) {
        return g_orig_wn_calc_unit_str(out_ptr, ctry, unit_type, opt_prov);
    }
    uint8_t tc = 0u;
    int32_t prov_594 = 0;
    if (opt_prov) {
        const auto* pb    = reinterpret_cast<const uint8_t*>(opt_prov);
        const auto* pdata = *reinterpret_cast<const uint8_t* const*>(pb + 0x28u);
        const auto* terr  = pdata ? *reinterpret_cast<const uint8_t* const*>(pdata + 0x30u) : nullptr;
        if (!terr) return g_orig_wn_calc_unit_str(out_ptr, ctry, unit_type, opt_prov);
        tc = (terr[0x10Au] != 0u || terr[0x10Eu] != 0u) ? 2u : 1u;
        // Both 0x0AE01D0 (+0xAE0E41) and 0x03C77C0 (+0x3C79B6) read [opt_prov+0x594]
        // (native ferocity / strength bonus) when cid matches the native tag.
        prov_594 = *reinterpret_cast<const int32_t*>(pb + 0x594u);
    }

    const int16_t  cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20u)) >> 32);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const int32_t  cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : -1;
    const uint32_t cmg = g_country_mod_global_bump.load(std::memory_order_acquire);
    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t ses = static_cast<uint32_t>(g_session_epoch.load(std::memory_order_acquire));

    const uint64_t t38 = *reinterpret_cast<const uint64_t*>(tech + 0x38u);
    const uint64_t t40 = *reinterpret_cast<const uint64_t*>(tech + 0x40u);
    const uint64_t t48 = *reinterpret_cast<const uint64_t*>(tech + 0x48u);
    const uint32_t t58 = *reinterpret_cast<const uint32_t*>(tech + 0x58u);
    const auto*    gov = *reinterpret_cast<const uint8_t* const*>(cb + 0x1420u);
    const uint64_t gov_sig = gov
        ? (reinterpret_cast<uintptr_t>(gov) ^ (*reinterpret_cast<const uintptr_t*>(gov + 0x1F8u) * 0x9E3779B97F4A7C15ULL))
        : 0ULL;
    const uint64_t tech_sig = t38 ^ (t40 * 0x9E3779B97F4A7C15ULL) ^
                              (t48 * 0xBF58476D1CE4E5B9ULL) ^ (static_cast<uint64_t>(t58) << 17) ^
                              (gov_sig * 0x94D049BB133111EBULL);

    UnitTypeStrKey key{};
    key.unit_type  = reinterpret_cast<uintptr_t>(unit_type);
    key.tech_sig   = tech_sig;
    key.cmg_gep    = (static_cast<uint64_t>(cmg) << 32) | static_cast<uint64_t>(gep);
    key.ses_cid_tc = (static_cast<uint64_t>(ses) << 32) | (static_cast<uint64_t>(static_cast<uint16_t>(cid)) << 8) | tc;
    key.cur_date   = cur_date;
    key.prov_594   = prov_594;

    const uint32_t idx = HashUnitTypeStrKey(key);
    UnitTypeStrSlot& sl = ring[idx];

    const uint32_t s1 = sl.seq.load(std::memory_order_acquire);
    if ((s1 & 1u) == 0u && s1 != 0u) {
        const UnitTypeStrKey rk = sl.key;
        const int32_t rv = sl.val;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sl.seq.load(std::memory_order_relaxed) == s1 && rk == key) {
            if (g_cfg.verify_mode) {
                int32_t orig_v = 0;
                g_orig_wn_calc_unit_str(&orig_v, ctry, unit_type, opt_prov);
                if (orig_v != rv) {
                    LogSimVerifyMismatch(g_wn_mismatches, 1u,
                        "WN_UnitStr cid=%d tc=%u p594=%d fast=%d orig=%d",
                        static_cast<int>(cid), tc, prov_594, rv, orig_v);
                }
                *out_ptr = orig_v;
                return out_ptr;
            }
            SC_HOT_INC(g_wn_unit_str_hits);
            *out_ptr = rv;
            return out_ptr;
        }
    }

    int32_t* ret = g_orig_wn_calc_unit_str(out_ptr, ctry, unit_type, opt_prov);
    const int32_t computed = *out_ptr;
    // Publish only if no concurrent invalidation occurred during computation.
    if (g_country_mod_global_bump.load(std::memory_order_acquire) == cmg &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        static_cast<uint32_t>(g_session_epoch.load(std::memory_order_acquire)) == ses) {
        uint32_t exp = sl.seq.load(std::memory_order_relaxed) & ~1u;
        if (sl.seq.compare_exchange_strong(exp, exp + 1u, std::memory_order_acq_rel)) {
            sl.key = key;
            sl.val = computed;
            sl.seq.store(exp + 2u, std::memory_order_release);
        }
    }
    return ret;
}

// ============================================================================
// N8.2: CProvince::GetLastCoreActivityDate (+0x09FA230) Top-Level SeqlockRing Memo
// Kills Spike #12 (198ms) — exact key includes owner & core/claim epochs + list state.
// ============================================================================
struct LastCoreActKey {
    uint64_t pid_cid_min = 0; // pid(16) | cid(16) | min_date(32)
    uint64_t best_hcnt   = 0; // init_best(32) | h_cnt(32)
    uint64_t h_tail      = 0;
    uint64_t own_cc_ep   = 0;
    uint64_t ses_hhead   = 0;
    bool operator==(const LastCoreActKey& o) const noexcept {
        return pid_cid_min == o.pid_cid_min && best_hcnt == o.best_hcnt &&
               h_tail == o.h_tail && own_cc_ep == o.own_cc_ep && ses_hhead == o.ses_hhead;
    }
};
constexpr uint32_t kWnCoreActSlots = 16384u;
struct alignas(64) LastCoreActSlot {
    std::atomic<uint32_t> seq{0};
    int32_t        val = 0;
    LastCoreActKey key{};
};
std::atomic<LastCoreActSlot*> g_wn_core_act_ring{nullptr};

__forceinline uint32_t HashLastCoreActKey(const LastCoreActKey& k) noexcept {
    uint64_t h = k.pid_cid_min ^ (k.best_hcnt * 0x9E3779B97F4A7C15ULL) ^ (k.h_tail * 0xBF58476D1CE4E5B9ULL);
    h ^= (h >> 33);
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= (h >> 33);
    return static_cast<uint32_t>(h) & (kWnCoreActSlots - 1u);
}

int32_t* __fastcall Hook_WnGetLastCoreActivity(void* prov, int32_t* out, void* hist_node,
                                               uint64_t country_tag, const int32_t* min_date_ptr,
                                               int32_t* in_out_best) {
    LastCoreActSlot* ring = g_wn_core_act_installed.load(std::memory_order_acquire)
        ? g_wn_core_act_ring.load(std::memory_order_acquire)
        : nullptr;
    if (!prov || !out || !hist_node || !min_date_ptr || !in_out_best || !ring) {
        return g_orig_wn_get_last_core(prov, out, hist_node, country_tag, min_date_ptr, in_out_best);
    }
    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    // Only memoize top-level calls (r8 == prov + 0x30); recursive calls run vanilla directly.
    if (hist_node != (pb + 0x30u)) {
        return g_orig_wn_get_last_core(prov, out, hist_node, country_tag, min_date_ptr, in_out_best);
    }
    // Fast vanilla owner-match path (5 instructions, doesn't modify *in_out_best)
    const int16_t owner_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(pb + 0x468u)) >> 32);
    const int16_t tgt_cid   = static_cast<int16_t>(country_tag >> 32);
    if (owner_cid == tgt_cid) {
        return g_orig_wn_get_last_core(prov, out, hist_node, country_tag, min_date_ptr, in_out_best);
    }

    const int32_t   pid    = *reinterpret_cast<const int32_t*>(pb + 0x20u);
    const auto*     hn     = reinterpret_cast<const uint8_t*>(hist_node);
    const uintptr_t h_head = *reinterpret_cast<const uintptr_t*>(hn + 0x20u);
    const uintptr_t h_tail = *reinterpret_cast<const uintptr_t*>(hn + 0x28u);
    const uint32_t  h_cnt  = *reinterpret_cast<const uint32_t*>(hn + 0x30u);
    const int32_t   min_d  = *min_date_ptr;
    const int32_t   init_b = *in_out_best;
    const uint64_t  own_ep = GetCombinedProvOwnerEpoch();
    const auto*     cc_ptr = g_ext_prov_cc_dirty.load(std::memory_order_acquire);
    const uint64_t  cc_ep  = cc_ptr ? cc_ptr->load(std::memory_order_acquire) : 0ULL;
    const uint64_t  ses    = g_session_epoch.load(std::memory_order_acquire);

    LastCoreActKey key{};
    key.pid_cid_min = static_cast<uint64_t>(static_cast<uint16_t>(pid)) |
                      (static_cast<uint64_t>(static_cast<uint16_t>(tgt_cid)) << 16) |
                      (static_cast<uint64_t>(static_cast<uint32_t>(min_d)) << 32);
    key.best_hcnt   = static_cast<uint64_t>(static_cast<uint32_t>(init_b)) |
                      (static_cast<uint64_t>(h_cnt) << 32);
    key.h_tail      = static_cast<uint64_t>(h_tail);
    key.own_cc_ep   = own_ep ^ (cc_ep * 0x9E3779B97F4A7C15ULL);
    key.ses_hhead   = (ses << 48) ^ static_cast<uint64_t>(h_head);

    const uint32_t idx = HashLastCoreActKey(key);
    LastCoreActSlot& sl = ring[idx];

    const uint32_t s1 = sl.seq.load(std::memory_order_acquire);
    if ((s1 & 1u) == 0u && s1 != 0u) {
        const LastCoreActKey rk = sl.key;
        const int32_t rv = sl.val;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sl.seq.load(std::memory_order_relaxed) == s1 && rk == key) {
            if (g_cfg.verify_mode) {
                int32_t orig_out = 0;
                int32_t orig_best = init_b;
                g_orig_wn_get_last_core(prov, &orig_out, hist_node, country_tag, min_date_ptr, &orig_best);
                if (orig_out != rv || orig_best != rv) {
                    LogSimVerifyMismatch(g_wn_mismatches, 1u,
                        "WN_CoreAct pid=%d cid=%d fast=%d orig=%d/%d",
                        pid, static_cast<int>(tgt_cid), rv, orig_out, orig_best);
                }
                *in_out_best = orig_best;
                *out = orig_out;
                return out;
            }
            SC_HOT_INC(g_wn_core_act_hits);
            *in_out_best = rv;
            *out = rv;
            return out;
        }
    }

    int32_t* ret = g_orig_wn_get_last_core(prov, out, hist_node, country_tag, min_date_ptr, in_out_best);
    const int32_t res_val = *out;
    const auto* post_cc_ptr = g_ext_prov_cc_dirty.load(std::memory_order_acquire);
    const uint64_t post_cc_ep = post_cc_ptr ? post_cc_ptr->load(std::memory_order_acquire) : 0ULL;
    if (*in_out_best == res_val &&
        GetCombinedProvOwnerEpoch() == own_ep &&
        post_cc_ep == cc_ep &&
        g_session_epoch.load(std::memory_order_acquire) == ses) {
        uint32_t exp = sl.seq.load(std::memory_order_relaxed) & ~1u;
        if (sl.seq.compare_exchange_strong(exp, exp + 1u, std::memory_order_acq_rel)) {
            sl.key = key;
            sl.val = res_val;
            sl.seq.store(exp + 2u, std::memory_order_release);
        }
    }
    return ret;
}

// ============================================================================
// CalcAggressiveExpansion (+0x0388880) Lock-Free SeqlockRing Front-End
// Bypasses vanilla's 0x1581820 single-byte spinlock on repeat (actor,target,prov,flag) lookups.
// ABA-hardened: checks vanilla unordered_map size at [ae_cache+0x10] (never hits on empty map!)
// and keys on mil_epoch, country_mod_global_bump, and prov_owner_epoch.
// ============================================================================
struct CalcAeKey {
    uintptr_t ae_cache   = 0;
    uintptr_t cache_head = 0;
    uint64_t  key7       = 0;
    uint64_t  base_date  = 0; // base_ae(32) | cur_date(32)
    uint64_t  gep_ses    = 0; // gep(32) | ses(32)
    uint64_t  mil_cmg    = 0; // mil_ep(32) | cmg(32)
    uint64_t  own_ep     = 0;
    bool operator==(const CalcAeKey& o) const noexcept {
        return ae_cache == o.ae_cache && cache_head == o.cache_head &&
               key7 == o.key7 && base_date == o.base_date && gep_ses == o.gep_ses &&
               mil_cmg == o.mil_cmg && own_ep == o.own_ep;
    }
};
constexpr uint32_t kWnCalcAeSlots = 32768u;
struct alignas(64) CalcAeSlot {
    std::atomic<uint32_t> seq{0};
    int32_t   val = 0;
    CalcAeKey key{};
};
static_assert(sizeof(CalcAeSlot) == 64, "CalcAeSlot must fit in one 64B cache line");
std::atomic<CalcAeSlot*> g_wn_calc_ae_ring{nullptr};

__forceinline uint32_t HashCalcAeKey(const CalcAeKey& k) noexcept {
    uint64_t h = k.key7 ^ (k.base_date * 0x9E3779B97F4A7C15ULL) ^ (k.cache_head >> 4);
    h ^= (h >> 33);
    h *= 0xFF51AFD7ED558CCDULL;
    h ^= (h >> 33);
    return static_cast<uint32_t>(h) & (kWnCalcAeSlots - 1u);
}

int32_t* __fastcall Hook_WnCalcAE(void* actor_ctry, int32_t* out_ae,
                                  const int32_t* base_ae_ptr, void* prov,
                                  uint8_t flag, void* tooltip,
                                  uint64_t target_tag, void* explicit_cache) {
    CalcAeSlot* ring = g_wn_calc_ae_installed.load(std::memory_order_acquire)
        ? g_wn_calc_ae_ring.load(std::memory_order_acquire)
        : nullptr;
    if (tooltip != nullptr || !actor_ctry || !out_ae || !base_ae_ptr || !prov || !ring) {
        return g_orig_wn_calc_ae(actor_ctry, out_ae, base_ae_ptr, prov, flag, tooltip, target_tag, explicit_cache);
    }
    const int32_t base_ae = *base_ae_ptr;
    if (base_ae <= 0) {
        *out_ae = 0;
        return out_ae;
    }
    void* ae_cache = explicit_cache;
    if (!ae_cache && fn_wn_ets_lookup && eu4::RVA_g_AeCacheEts) {
        uint8_t exists = 0u;
        void** slot = fn_wn_ets_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_AeCacheEts), &exists);
        ae_cache = slot ? *slot : nullptr;
    }
    if (!ae_cache) {
        return g_orig_wn_calc_ae(actor_ctry, out_ae, base_ae_ptr, prov, flag, tooltip, target_tag, explicit_cache);
    }

    const auto* aec_b = reinterpret_cast<const uint8_t*>(ae_cache);
    const uintptr_t cache_head = *reinterpret_cast<const uintptr_t*>(aec_b + 0x08u);
    const uint64_t  map_sz     = *reinterpret_cast<const uint64_t*>(aec_b + 0x10u);
    if (!cache_head) {
        return g_orig_wn_calc_ae(actor_ctry, out_ae, base_ae_ptr, prov, flag, tooltip, target_tag, explicit_cache);
    }
    const uint16_t actor_cid  = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(actor_ctry) + 0x24u);
    const uint16_t target_cid = static_cast<uint16_t>(target_tag >> 32);
    const uint16_t prov_id    = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(prov) + 0x20u);
    const uint64_t key7       = static_cast<uint64_t>(actor_cid) |
                                (static_cast<uint64_t>(target_cid) << 16) |
                                (static_cast<uint64_t>(prov_id) << 32) |
                                (static_cast<uint64_t>(flag) << 48);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const int32_t  cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : -1;
    const uint32_t gep      = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t ses      = static_cast<uint32_t>(g_session_epoch.load(std::memory_order_acquire));
    const uint32_t mil_ep   = g_mil_epoch.load(std::memory_order_acquire);
    const uint32_t cmg      = g_country_mod_global_bump.load(std::memory_order_acquire);
    const uint64_t own_ep   = GetCombinedProvOwnerEpoch();

    CalcAeKey key{};
    key.ae_cache   = reinterpret_cast<uintptr_t>(ae_cache);
    key.cache_head = cache_head;
    key.key7       = key7;
    key.base_date  = static_cast<uint64_t>(static_cast<uint32_t>(base_ae)) |
                     (static_cast<uint64_t>(static_cast<uint32_t>(cur_date)) << 32);
    key.gep_ses    = static_cast<uint64_t>(gep) | (static_cast<uint64_t>(ses) << 32);
    key.mil_cmg    = (static_cast<uint64_t>(mil_ep) << 32) | static_cast<uint64_t>(cmg);
    key.own_ep     = own_ep;

    const uint32_t idx = HashCalcAeKey(key);
    CalcAeSlot& sl = ring[idx];

    // ABA guard: an empty vanilla unordered_map (map_sz == 0) can NEVER hold cached AE!
    if (map_sz > 0ULL) {
        const uint32_t s1 = sl.seq.load(std::memory_order_acquire);
        if ((s1 & 1u) == 0u && s1 != 0u) {
            const CalcAeKey rk = sl.key;
            const int32_t rv = sl.val;
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sl.seq.load(std::memory_order_relaxed) == s1 && rk == key) {
                if (g_cfg.verify_mode) {
                    int32_t orig_v = 0;
                    g_orig_wn_calc_ae(actor_ctry, &orig_v, base_ae_ptr, prov, flag, tooltip, target_tag, explicit_cache);
                    if (orig_v != rv) {
                        LogSimVerifyMismatch(g_wn_mismatches, 1u,
                            "WN_CalcAE a=%u t=%u p=%u fast=%d orig=%d", actor_cid, target_cid, prov_id, rv, orig_v);
                    }
                    *out_ae = orig_v;
                    return out_ae;
                }
                SC_HOT_INC(g_wn_calc_ae_hits);
                *out_ae = rv;
                return out_ae;
            }
        }
    }

    int32_t* ret = g_orig_wn_calc_ae(actor_ctry, out_ae, base_ae_ptr, prov, flag, tooltip, target_tag, explicit_cache);
    const int32_t res_val = *out_ae;
    if (*reinterpret_cast<const uintptr_t*>(aec_b + 0x08u) == cache_head &&
        *reinterpret_cast<const uint64_t*>(aec_b + 0x10u) > 0ULL &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        static_cast<uint32_t>(g_session_epoch.load(std::memory_order_acquire)) == ses &&
        g_mil_epoch.load(std::memory_order_acquire) == mil_ep &&
        g_country_mod_global_bump.load(std::memory_order_acquire) == cmg &&
        GetCombinedProvOwnerEpoch() == own_ep) {
        uint32_t exp = sl.seq.load(std::memory_order_relaxed) & ~1u;
        if (sl.seq.compare_exchange_strong(exp, exp + 1u, std::memory_order_acq_rel)) {
            sl.key = key;
            sl.val = res_val;
            sl.seq.store(exp + 2u, std::memory_order_release);
        }
    }
    return ret;
}

void InitCombatCoreAeHooks(uintptr_t eu4_base) {
    // Rebel Faction Short-Circuit Reorder
    if (eu4::kHookRebelShortCircuit.rva && eu4::kHookRebelShortCircuit.near_len >= 5u &&
        eu4::RVA_Fn_CalcTotalUnrest && eu4::RVA_Fn_RebelAddA85650) {
        fn_wn_calc_total_unrest = reinterpret_cast<FnWnCalcTotalUnrest>(eu4_base + eu4::RVA_Fn_CalcTotalUnrest);
        fn_wn_rebel_add         = reinterpret_cast<FnWnRebelAddA85650>(eu4_base + eu4::RVA_Fn_RebelAddA85650);
        g_wn_rebel_sc_installed.store(
            InstallHookSpec(eu4::kHookRebelShortCircuit, &Hook_WnRebelShortCircuit, &g_orig_wn_rebel_sc),
            std::memory_order_release);
    }

    // HRE Emperor Access Memo
    if (eu4::kHookHreEmperorAccess.rva && eu4::kHookHreEmperorAccess.near_len >= 5u &&
        eu4::kHookHasMilAccessOverlord.rva && eu4::kHookHasMilAccessOverlord.near_len >= 5u) {
        perf_hook::PatchTransaction txn(false);
        const bool h1 = InstallHookSpec(eu4::kHookHreEmperorAccess, &Hook_WnHreEmperorAccess, &g_orig_wn_hre_access);
        const bool h2 = h1 && InstallHookSpec(eu4::kHookHasMilAccessOverlord, &Hook_WnHasMilAccessOv, &g_orig_wn_has_mil_acc_ov);
        if (h1 && h2) txn.Commit();
        g_wn_hre_memo_installed.store(h1 && h2, std::memory_order_release);
    }

    // CRegiment::CalcUnitTypeStrength Memo
    if (eu4::kHookCalcUnitTypeStrength.rva && eu4::kHookCalcUnitTypeStrength.near_len >= 5u) {
        if (!g_wn_unit_str_ring.load(std::memory_order_acquire)) {
            g_wn_unit_str_ring.store(new UnitTypeStrSlot[kWnUnitStrSlots](), std::memory_order_release);
        }
        g_wn_unit_str_installed.store(
            InstallHookSpec(eu4::kHookCalcUnitTypeStrength, &Hook_WnCalcUnitTypeStr, &g_orig_wn_calc_unit_str),
            std::memory_order_release);
    }

    // CProvince::GetLastCoreActivityDate Memo
    if (eu4::kHookGetLastCoreActivity.rva && eu4::kHookGetLastCoreActivity.near_len >= 5u) {
        if (!g_wn_core_act_ring.load(std::memory_order_acquire)) {
            g_wn_core_act_ring.store(new LastCoreActSlot[kWnCoreActSlots](), std::memory_order_release);
        }
        g_wn_core_act_installed.store(
            InstallHookSpec(eu4::kHookGetLastCoreActivity, &Hook_WnGetLastCoreActivity, &g_orig_wn_get_last_core),
            std::memory_order_release);
    }

    // CalcAggressiveExpansion Lock-Free Front-End
    if (eu4::kHookCalcAggressiveExp.rva && eu4::kHookCalcAggressiveExp.near_len >= 5u &&
        eu4::kHookEtsTableLookup.rva && eu4::RVA_g_AeCacheEts) {
        fn_wn_ets_lookup = reinterpret_cast<FnWnEtsLookup>(eu4_base + eu4::kHookEtsTableLookup.rva);
        if (!g_wn_calc_ae_ring.load(std::memory_order_acquire)) {
            g_wn_calc_ae_ring.store(new CalcAeSlot[kWnCalcAeSlots](), std::memory_order_release);
        }
        g_wn_calc_ae_installed.store(
            InstallHookSpec(eu4::kHookCalcAggressiveExp, &Hook_WnCalcAE, &g_orig_wn_calc_ae),
            std::memory_order_release);
    }

    if (g_cfg.log_path[0]) {
        char buf[360];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [CombatCoreAE] RebelSC=%s HreMemo=%s UnitStr=%s CoreAct=%s CalcAE=%s",
                  g_wn_rebel_sc_installed.load(std::memory_order_relaxed) ? "OK" : "OFF",
                  g_wn_hre_memo_installed.load(std::memory_order_relaxed) ? "OK" : "OFF",
                  g_wn_unit_str_installed.load(std::memory_order_relaxed) ? "OK" : "OFF",
                  g_wn_core_act_installed.load(std::memory_order_relaxed) ? "OK" : "OFF",
                  g_wn_calc_ae_installed.load(std::memory_order_relaxed)  ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownCombatCoreAeHooks(bool process_terminating) {
    g_wn_rebel_sc_installed.store(false, std::memory_order_release);
    g_wn_hre_memo_installed.store(false, std::memory_order_release);
    g_wn_unit_str_installed.store(false, std::memory_order_release);
    g_wn_core_act_installed.store(false, std::memory_order_release);
    g_wn_calc_ae_installed.store(false, std::memory_order_release);
    if (!process_terminating) {
        UnitTypeStrSlot* u = g_wn_unit_str_ring.exchange(nullptr, std::memory_order_acq_rel);
        LastCoreActSlot* c = g_wn_core_act_ring.exchange(nullptr, std::memory_order_acq_rel);
        CalcAeSlot*      a = g_wn_calc_ae_ring.exchange(nullptr, std::memory_order_acq_rel);
        delete[] u;
        delete[] c;
        delete[] a;
    }
}
