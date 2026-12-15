// EU4 Diplomacy & Building Native Hooks (0-RVA, 100% bit-exact, 0-LSB OOS, Ironman/MP safe):
//   1. CCountry::UpdateCoalitionTargets (+0x038B070) — hoist dip_mgr+0xE0 partners into stack bitset ONCE
//   2. CCountryCachedModifiers::CalcDiploRelSlots (+0x093E630) — O(deg) candidate collection from 6 dip_mgr arrays
//   3. CProvince::CountBuildings (+0x0A034B0) + CAi::BuildBuildings (+0x0118D20) — TLS 1-entry memo strictly scoped to AI eval

using FnUpdateCoalitionTargets = void(__fastcall*)(void* ctry);
using FnCoalitionFallback      = void*(__fastcall*)();
using FnCoalPushPtr            = void(__fastcall*)(void* vec, void* whereptr, const void* elem_ptr);

using FnCalcDiploRelSlots      = void(__fastcall*)(void* r14);
using FnCountsTowardsRelLimit  = uint8_t(__fastcall*)(const void* rel, void* tooltip);
using FnUpdateActiveCountries  = void(__fastcall*)(void* gs, uint8_t flag);

using FnAiBuildBuildings       = void(__fastcall*)(void* a1, void* a2, void* a3, uint8_t a4);
using FnCountProvBuildings     = int32_t(__fastcall*)(const void* prov);

FnUpdateCoalitionTargets g_orig_wl_coal          = nullptr;
FnCoalitionFallback      fn_wl_coal_fbk          = nullptr;
FnCoalPushPtr            fn_wl_vec_push          = nullptr;

FnCalcDiploRelSlots      g_orig_wl_diplo_slots   = nullptr;
FnCountsTowardsRelLimit  fn_wl_counts_rel        = nullptr;
FnUpdateActiveCountries  g_orig_wl_upd_act       = nullptr;
FnCtryGetCachedModsWk    fn_wl_get_cached_mods   = nullptr;
const uintptr_t*         g_wl_mod_def_table_ptr  = nullptr;

FnAiBuildBuildings       g_orig_wl_ai_build      = nullptr;
FnCountProvBuildings     g_orig_wl_cnt_bldgs     = nullptr;

bool g_wl_coal_installed        = false;
bool g_wl_diplo_slots_installed = false;
bool g_wl_upd_act_installed     = false;
bool g_wl_ai_build_installed    = false;
bool g_wl_cnt_bldgs_installed   = false;

alignas(64) std::atomic<uint64_t> g_wl_coal_fast{0};
alignas(64) std::atomic<uint64_t> g_wl_diplo_fast{0};
alignas(64) std::atomic<uint64_t> g_wl_bldg_hits{0};
alignas(64) std::atomic<uint64_t> g_wl_mismatches{0};

// ============================================================================
// L5.1: CCountry::UpdateCoalitionTargets (0-RVA, +0x038B070)
// Hoist dip_mgr+0xE0 partner cids into a stack 4096-bit bitset ONCE before the
// outer gs+0x21B0 loop (zero inner dip_mgr scans when dip_mgr+0xEC == 0!).
// ============================================================================
__declspec(noinline) void Hook_UpdateCoalitionTargets_Verify(
    void* ctry, const void* const* fast_buf, size_t fast_cnt) {
    g_orig_wl_coal(ctry);
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    const auto* obeg = *reinterpret_cast<void* const* const*>(cb + 0x2368u);
    const auto* oend = *reinterpret_cast<void* const* const*>(cb + 0x2370u);
    const size_t ocnt = (obeg && oend >= obeg) ? static_cast<size_t>(oend - obeg) : 0u;
    bool mm = (ocnt != fast_cnt);
    if (!mm && fast_cnt > 0u) {
        for (size_t i = 0; i < fast_cnt; ++i) {
            if (obeg[i] != fast_buf[i]) { mm = true; break; }
        }
    }
    if (mm) {
        LogSimVerifyMismatch(g_wl_mismatches, 1u,
            "WL5.1_CoalTgts fast_cnt=%zu orig_cnt=%zu", fast_cnt, ocnt);
    }
}

void __fastcall Hook_UpdateCoalitionTargets(void* ctry) {
    if (!ctry) {
        g_orig_wl_coal(ctry);
        return;
    }
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_wl_coal(ctry);
        return;
    }
    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    auto* vec_beg = *reinterpret_cast<void**>(cb + 0x2368u);
    *reinterpret_cast<void**>(cb + 0x2370u) = vec_beg;

    const int32_t coal_cnt = *reinterpret_cast<const int32_t*>(gs + 0x21BCu);
    if (coal_cnt <= 0) {
        SC_HOT_INC(g_wl_coal_fast);
        return;
    }

    const auto* rel_beg = *reinterpret_cast<const uint8_t* const*>(cb + 0x1510u);
    const auto* rel_end = *reinterpret_cast<const uint8_t* const*>(cb + 0x1518u);
    if (!rel_beg || rel_end <= rel_beg) {
        g_orig_wl_coal(ctry);
        return;
    }
    const uint8_t* dip_mgr = *reinterpret_cast<const uint8_t* const*>(rel_beg);
    if (!dip_mgr) {
        g_orig_wl_coal(ctry);
        return;
    }

    const int32_t e0_cnt = *reinterpret_cast<const int32_t*>(dip_mgr + 0xECu);
    uint64_t partner_bits[64]{};
    uint32_t partner_cnt = 0u;
    if (e0_cnt > 0) {
        const auto* e0_arr = *reinterpret_cast<const uint8_t* const*>(dip_mgr + 0xE0u);
        if (!e0_arr) {
            g_orig_wl_coal(ctry);
            return;
        }
        uint64_t seen_bits[64]{};
        for (int32_t i = 0; i < e0_cnt; ++i) {
            const uint8_t* ent = e0_arr + static_cast<size_t>(i) * 16u;
            const int32_t cid = *reinterpret_cast<const int32_t*>(ent);
            if (cid < 0 || cid >= 4096) {
                g_orig_wl_coal(ctry);
                return;
            }
            const uint32_t wi = static_cast<uint32_t>(cid) >> 6;
            const uint64_t bm = 1ULL << (static_cast<uint32_t>(cid) & 63u);
            if ((seen_bits[wi] & bm) != 0ULL) continue; // Exact first-match semantics!
            seen_bits[wi] |= bm;
            const auto* ptr = *reinterpret_cast<const uint8_t* const*>(ent + 8u);
            if (ptr) {
                const int16_t p_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(ptr + 0x18u)) >> 32);
                if (static_cast<int32_t>(p_cid) == cid) {
                    partner_bits[wi] |= bm;
                    ++partner_cnt;
                }
            }
        }
    }

    const int16_t my_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20u)) >> 32);
    const uintptr_t coal_base = *reinterpret_cast<const uintptr_t*>(gs + 0x21B0u);
    const size_t rel_cnt = static_cast<size_t>(rel_end - rel_beg) / 0x48u;

    for (int32_t idx = 0; idx < coal_cnt; ++idx) {
        void* coal = (idx > 0 && idx < coal_cnt)
            ? reinterpret_cast<void*>(coal_base + static_cast<int64_t>(idx) * 0x138)
            : fn_wl_coal_fbk();
        const auto* coal_b = reinterpret_cast<const uint8_t*>(coal);
        const auto* mbeg = *reinterpret_cast<const uint8_t* const*>(coal_b + 0x40u);
        const auto* mend = *reinterpret_cast<const uint8_t* const*>(coal_b + 0x48u);
        const int32_t mcnt = (mbeg && mend > mbeg) ? static_cast<int32_t>((mend - mbeg) / 12) : 0;
        if (mcnt <= 0) continue;

        bool matched = false;
        for (int32_t k = 0; k < mcnt; ++k) {
            const int16_t mcid = static_cast<int16_t>(
                (*reinterpret_cast<const uint64_t*>(mbeg + static_cast<size_t>(k) * 12u)) >> 32);
            if (mcid == my_cid) {
                matched = true;
                break;
            }
            if (partner_cnt > 0u) {
                // Verify exact rel_base[mcid].other_cid if in-bounds (100% faithful to 0x38B127..0x38B13B)
                if (mcid >= 0 && static_cast<size_t>(mcid) < rel_cnt) {
                    const uint8_t* rel = rel_beg + static_cast<size_t>(mcid) * 0x48u;
                    const int16_t other_cid = static_cast<int16_t>(
                        (*reinterpret_cast<const uint64_t*>(rel + 0x10u)) >> 32);
                    if (other_cid >= 0 && other_cid < 4096 &&
                        ((partner_bits[static_cast<uint32_t>(other_cid) >> 6] >>
                          (static_cast<uint32_t>(other_cid) & 63u)) & 1ULL) != 0ULL) {
                        matched = true;
                        break;
                    }
                }
            }
        }
        if (matched) {
            auto* cur_end = *reinterpret_cast<void***>(cb + 0x2370u);
            auto* cur_cap = *reinterpret_cast<void***>(cb + 0x2378u);
            if (cur_end != cur_cap) {
                *cur_end = coal;
                *reinterpret_cast<void***>(cb + 0x2370u) = cur_end + 1;
            } else {
                fn_wl_vec_push(cb + 0x2368u, cur_end, &coal);
            }
        }
    }

    SC_HOT_INC(g_wl_coal_fast);
    if (g_cfg.verify_mode) {
        const auto* fbeg = *reinterpret_cast<void* const* const*>(cb + 0x2368u);
        const auto* fend = *reinterpret_cast<void* const* const*>(cb + 0x2370u);
        const size_t fcnt = (fbeg && fend >= fbeg) ? static_cast<size_t>(fend - fbeg) : 0u;
        void* fcopy[64];
        if (fcnt <= 64u) {
            if (fcnt > 0u) std::memcpy(fcopy, fbeg, fcnt * sizeof(void*));
            Hook_UpdateCoalitionTargets_Verify(ctry, fcopy, fcnt);
        } else {
            g_orig_wl_coal(ctry);
        }
    }
}

// ============================================================================
// L5.2: CCountryCachedModifiers::CalcDiploRelSlots (0-RVA, +0x093E630)
// Collect deduplicated candidate cids from the exact 6 dip_mgr arrays checked
// by CountsTowardsRelLimit (+0xA752B0), filter by seqlock-cached active 1D08
// bitset, and fall back to original for Native American Federations.
// ============================================================================
struct WlActive1D08Cache {
    alignas(64) std::atomic<uint32_t> seq{0};
    uint64_t  ses_ep   = 0;
    uint32_t  gen      = 0;
    uintptr_t arr_ptr  = 0;
    int32_t   cnt      = -1;
    uintptr_t first_c  = 0;
    uintptr_t last_c   = 0;
    bool      overflow = false;
    uint64_t  bits[64]{}; // 4096-bit membership set for gs+0x1D08
};

alignas(64) std::atomic<uint32_t> g_wl_active_gen{1};
WlActive1D08Cache g_wl_act_cache{};

void __fastcall Hook_UpdateActiveCountries(void* gs, uint8_t flag) {
    g_wl_active_gen.fetch_add(1u, std::memory_order_release);
    g_orig_wl_upd_act(gs, flag);
    g_wl_active_gen.fetch_add(1u, std::memory_order_release);
}

void NotifyDiploBuildingsDayOrSessionChange() noexcept {
    g_wl_active_gen.fetch_add(1u, std::memory_order_release);
}

// Returns true if we successfully determined active membership for all cands[0..cand_cnt-1]
// into out_active[0..cand_cnt-1]; false -> caller falls back to original.
__forceinline bool QueryActive1D08Batch(const uintptr_t* act_arr, int32_t act_cnt,
                                        const int32_t* cands, uint32_t cand_cnt,
                                        uint8_t* out_active) noexcept {
    const uint64_t  ses_ep  = GetSessionEpoch();
    const uint32_t  gen     = g_wl_active_gen.load(std::memory_order_acquire);
    const uintptr_t arr_u   = reinterpret_cast<uintptr_t>(act_arr);
    const uintptr_t first_c = act_arr[0];
    const uintptr_t last_c  = act_arr[act_cnt - 1];

    // Lock-free seqlock read attempt
    const uint32_t sq1 = g_wl_act_cache.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u &&
        g_wl_act_cache.ses_ep == ses_ep && g_wl_act_cache.gen == gen &&
        g_wl_act_cache.arr_ptr == arr_u && g_wl_act_cache.cnt == act_cnt &&
        g_wl_act_cache.first_c == first_c && g_wl_act_cache.last_c == last_c) {
        const bool ov = g_wl_act_cache.overflow;
        if (!ov) {
            for (uint32_t i = 0; i < cand_cnt; ++i) {
                const uint32_t c = static_cast<uint32_t>(cands[i]);
                out_active[i] = static_cast<uint8_t>((g_wl_act_cache.bits[c >> 6] >> (c & 63u)) & 1ULL);
            }
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_wl_act_cache.seq.load(std::memory_order_relaxed) == sq1) {
            return !ov;
        }
    }

    // Try non-blocking rebuild (if contended, caller falls back to original cleanly)
    uint32_t expected = sq1 & ~1u;
    if (!g_wl_act_cache.seq.compare_exchange_strong(expected, expected + 1u, std::memory_order_acq_rel)) {
        return false;
    }
    uint64_t new_bits[64]{};
    bool ov = false;
    for (int32_t i = 0; i < act_cnt; ++i) {
        const uintptr_t cp = act_arr[i];
        if (!cp) { ov = true; break; }
        const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cp + 0x20u)) >> 32);
        if (cid < 0 || cid >= 4096) { ov = true; break; }
        const uint32_t wi = static_cast<uint32_t>(cid) >> 6;
        const uint64_t bm = 1ULL << (static_cast<uint32_t>(cid) & 63u);
        if ((new_bits[wi] & bm) != 0ULL) { ov = true; break; } // Duplicate guard -> fallback!
        new_bits[wi] |= bm;
    }
    g_wl_act_cache.ses_ep   = ses_ep;
    g_wl_act_cache.gen      = gen;
    g_wl_act_cache.arr_ptr  = arr_u;
    g_wl_act_cache.cnt      = act_cnt;
    g_wl_act_cache.first_c  = first_c;
    g_wl_act_cache.last_c   = last_c;
    g_wl_act_cache.overflow = ov;
    std::memcpy(g_wl_act_cache.bits, new_bits, sizeof(new_bits));
    g_wl_act_cache.seq.store(expected + 2u, std::memory_order_release);

    if (ov) return false;
    for (uint32_t i = 0; i < cand_cnt; ++i) {
        const uint32_t c = static_cast<uint32_t>(cands[i]);
        out_active[i] = static_cast<uint8_t>((new_bits[c >> 6] >> (c & 63u)) & 1ULL);
    }
    return true;
}

__declspec(noinline) void Hook_CalcDiploRelSlots_Verify(void* r14, int32_t f7004, int32_t f7008) {
    g_orig_wl_diplo_slots(r14);
    const auto* b = reinterpret_cast<const uint8_t*>(r14);
    const int32_t o7004 = *reinterpret_cast<const int32_t*>(b + 0x7004u);
    const int32_t o7008 = *reinterpret_cast<const int32_t*>(b + 0x7008u);
    if (f7004 != o7004 || f7008 != o7008) {
        LogSimVerifyMismatch(g_wl_mismatches, 1u,
            "WL5.2_DiploSlots fast=(%d,%d) orig=(%d,%d)", f7004, f7008, o7004, o7008);
    }
}

void __fastcall Hook_CalcDiploRelSlots(void* r14) {
    if (!r14) {
        g_orig_wl_diplo_slots(r14);
        return;
    }
    const auto* ctry = *reinterpret_cast<const uint8_t* const*>(r14);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!ctry || !gs) {
        g_orig_wl_diplo_slots(r14);
        return;
    }
    // Federation check (0xA75702 -> 0x373DC0): if ctry is in a Native Federation, run exact vanilla!
    const auto* tribal = *reinterpret_cast<const uint8_t* const*>(ctry + 0x9A78u);
    if (tribal && *reinterpret_cast<void* const*>(tribal + 0x48u) != nullptr) {
        g_orig_wl_diplo_slots(r14);
        return;
    }

    const auto* act_arr = *reinterpret_cast<const uintptr_t* const*>(gs + 0x1D08u);
    const int32_t act_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14u);
    int32_t rel_used = 0;

    if (act_cnt > 0 && act_arr) {
        const auto* rel_beg = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1510u);
        const auto* rel_end = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1518u);
        if (!rel_beg || rel_end <= rel_beg) {
            g_orig_wl_diplo_slots(r14);
            return;
        }
        const uint8_t* dip_mgr = *reinterpret_cast<const uint8_t* const*>(rel_beg);
        if (!dip_mgr) {
            g_orig_wl_diplo_slots(r14);
            return;
        }
        const size_t rel_cnt = static_cast<size_t>(rel_end - rel_beg) / 0x48u;

        // Collect unique candidate cids from the exact 6 dip_mgr 16-byte-stride arrays checked by 0xA752B0!
        static constexpr uint32_t kDipArrOffs[6] = { 0x128u, 0xB0u, 0x68u, 0x170u, 0x80u, 0x1A0u };
        int32_t  cands[128];
        uint32_t cand_cnt = 0u;
        uint64_t seen[64]{};
        for (uint32_t a = 0; a < 6u; ++a) {
            const uint32_t off = kDipArrOffs[a];
            const int32_t cnt = *reinterpret_cast<const int32_t*>(dip_mgr + off + 0x0Cu);
            if (cnt <= 0) continue;
            const auto* arr = *reinterpret_cast<const uint8_t* const*>(dip_mgr + off);
            if (!arr) {
                g_orig_wl_diplo_slots(r14);
                return;
            }
            for (int32_t i = 0; i < cnt; ++i) {
                const int32_t cid = *reinterpret_cast<const int32_t*>(arr + static_cast<size_t>(i) * 16u);
                if (cid < 0 || cid >= 4096 || static_cast<size_t>(cid) >= rel_cnt) {
                    g_orig_wl_diplo_slots(r14);
                    return;
                }
                const uint32_t wi = static_cast<uint32_t>(cid) >> 6;
                const uint64_t bm = 1ULL << (static_cast<uint32_t>(cid) & 63u);
                if ((seen[wi] & bm) == 0ULL) {
                    if (cand_cnt >= 128u) {
                        g_orig_wl_diplo_slots(r14);
                        return;
                    }
                    seen[wi] |= bm;
                    cands[cand_cnt++] = cid;
                }
            }
        }

        if (cand_cnt > 0u) {
            uint8_t is_act[128];
            if (!QueryActive1D08Batch(act_arr, act_cnt, cands, cand_cnt, is_act)) {
                g_orig_wl_diplo_slots(r14);
                return;
            }
            for (uint32_t i = 0; i < cand_cnt; ++i) {
                if (!is_act[i]) continue;
                const uint8_t* rel = rel_beg + static_cast<size_t>(cands[i]) * 0x48u;
                if (fn_wl_counts_rel(rel, nullptr) != 0u) {
                    ++rel_used;
                }
            }
        }
    }

    // Exact tail matching 0x93E694..0x93E753
    uint8_t* cm = fn_wl_get_cached_mods(r14);
    const uint8_t* r8 = cm + 8u;
    int32_t raw_val = 0;
    if (cm[0x18u] != 0u) {
        const auto* pairs = *reinterpret_cast<const uint8_t* const*>(r8 + 0x58u);
        if (pairs) raw_val = *reinterpret_cast<const int32_t*>(pairs + 0x4FCu);
    } else {
        const int32_t sz = *reinterpret_cast<const int32_t*>(r8 + 0x64u);
        const auto* pairs = *reinterpret_cast<const int32_t* const*>(r8 + 0x58u);
        if (sz > 0 && pairs) {
            const int32_t pos = FindPairI32KeyFast(pairs, sz, 0x9F);
            if (pos >= 0) raw_val = pairs[static_cast<int64_t>(pos) * 2 + 1];
        }
    }

    const uintptr_t def_tbl = *g_wl_mod_def_table_ptr;
    void* clamp_obj = def_tbl ? *reinterpret_cast<void* const*>(def_tbl + 0x3BE0u) : nullptr;
    if (clamp_obj) {
        int32_t clamped = 0;
        using FnClamp = void(__fastcall*)(void*, int32_t*, const void*, const int32_t*);
        auto* vt = *reinterpret_cast<void* const* const*>(clamp_obj);
        reinterpret_cast<FnClamp>(vt[1])(clamp_obj, &clamped, r8, &raw_val);
        raw_val = clamped;
    }

    const int32_t max_slots = raw_val / 1000;
    const int32_t diff = max_slots - rel_used;
    auto* out = reinterpret_cast<uint8_t*>(r14);
    int32_t v7004 = 0, v7008 = 0;
    if (diff >= 0) {
        v7004 = 0;
        v7008 = diff;
    } else {
        v7004 = -diff;
        v7008 = 0;
    }
    *reinterpret_cast<int32_t*>(out + 0x7004u) = v7004;
    *reinterpret_cast<int32_t*>(out + 0x7008u) = v7008;

    SC_HOT_INC(g_wl_diplo_fast);
    if (g_cfg.verify_mode) {
        Hook_CalcDiploRelSlots_Verify(r14, v7004, v7008);
    }
}

// ============================================================================
// L5.3: CProvince::CountBuildings (+0x0A034B0) TLS 1-entry memo strictly scoped
// to CAi::BuildBuildings (+0x0118D20), which evaluates all buildings on the
// same province without mutating prov+0x3B0.
// ============================================================================
thread_local uint32_t    t_wl_ai_build_depth = 0u;
thread_local const void* t_wl_bldg_prov      = nullptr;
thread_local uintptr_t   t_wl_bldg_beg       = 0u;
thread_local uintptr_t   t_wl_bldg_end       = 0u;
thread_local int32_t     t_wl_bldg_cnt       = 0;

void __fastcall Hook_AiBuildBuildings(void* a1, void* a2, void* a3, uint8_t a4) {
    ++t_wl_ai_build_depth;
    t_wl_bldg_prov = nullptr;
    g_orig_wl_ai_build(a1, a2, a3, a4);
    t_wl_bldg_prov = nullptr;
    --t_wl_ai_build_depth;
}

int32_t __fastcall Hook_CountProvBuildings(const void* prov) {
    if (!prov) return 0;
    const auto* pb = reinterpret_cast<const uint8_t*>(prov);
    const uintptr_t beg = *reinterpret_cast<const uintptr_t*>(pb + 0x3B0u);
    const uintptr_t end = *reinterpret_cast<const uintptr_t*>(pb + 0x3B8u);
    if (t_wl_ai_build_depth > 0u && prov == t_wl_bldg_prov && beg == t_wl_bldg_beg && end == t_wl_bldg_end) {
        SC_HOT_INC(g_wl_bldg_hits);
        if (g_cfg.verify_mode) {
            const int32_t orig_r = g_orig_wl_cnt_bldgs(prov);
            if (orig_r != t_wl_bldg_cnt) {
                LogSimVerifyMismatch(g_wl_mismatches, 1u,
                    "WL5.3_CntBldgs fast=%d orig=%d", t_wl_bldg_cnt, orig_r);
            }
            return orig_r;
        }
        return t_wl_bldg_cnt;
    }
    int32_t cnt = 0;
    for (uintptr_t p = beg; p != end; p += 16u) {
        const auto* b = *reinterpret_cast<const uint8_t* const*>(p);
        if (*reinterpret_cast<const int32_t*>(b + 0x14u) != 0) ++cnt;
    }
    if (t_wl_ai_build_depth > 0u) {
        t_wl_bldg_prov = prov;
        t_wl_bldg_beg  = beg;
        t_wl_bldg_end  = end;
        t_wl_bldg_cnt  = cnt;
    }
    return cnt;
}

// LTCG-safe W^X wrapper stub for CProvince::CountBuildings (+0x0A034B0):
// Vanilla 0xA034B0 is a leaf clobbering only {RAX, RCX, RDX, R8, R9}; caller eu4.exe+0x32B240 keeps R10D live
// across call 0xA034B0. Save/restore R10, R11, and XMM0..XMM5 with 16B stack alignment + 0x20 shadow space
// around calling Hook_CountProvBuildings so C++ codegen can never clobber caller-live LTCG registers.
void* EmitCountProvBuildingsStub() {
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(128));
    if (!buf) return nullptr;
    size_t n = 0;
    auto b   = [&](uint8_t v)  { buf[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(buf + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(buf + n, &v, 8); n += 8; };

    b(0x41); b(0x52);                               // push r10
    b(0x41); b(0x53);                               // push r11
    b(0x48); b(0x81); b(0xEC); u32(0x88u);          // sub rsp, 0x88 (0x20 shadow + 0x60 XMM0..5 + 8B align)
    b(0xF3); b(0x0F); b(0x7F); b(0x44); b(0x24); b(0x20); // movdqu [rsp+0x20], xmm0
    b(0xF3); b(0x0F); b(0x7F); b(0x4C); b(0x24); b(0x30); // movdqu [rsp+0x30], xmm1
    b(0xF3); b(0x0F); b(0x7F); b(0x54); b(0x24); b(0x40); // movdqu [rsp+0x40], xmm2
    b(0xF3); b(0x0F); b(0x7F); b(0x5C); b(0x24); b(0x50); // movdqu [rsp+0x50], xmm3
    b(0xF3); b(0x0F); b(0x7F); b(0x64); b(0x24); b(0x60); // movdqu [rsp+0x60], xmm4
    b(0xF3); b(0x0F); b(0x7F); b(0x6C); b(0x24); b(0x70); // movdqu [rsp+0x70], xmm5
    b(0x48); b(0xB8); u64(reinterpret_cast<uint64_t>(&Hook_CountProvBuildings));
    b(0xFF); b(0xD0);                               // call rax
    b(0xF3); b(0x0F); b(0x6F); b(0x44); b(0x24); b(0x20); // movdqu xmm0, [rsp+0x20]
    b(0xF3); b(0x0F); b(0x6F); b(0x4C); b(0x24); b(0x30); // movdqu xmm1, [rsp+0x30]
    b(0xF3); b(0x0F); b(0x6F); b(0x54); b(0x24); b(0x40); // movdqu xmm2, [rsp+0x40]
    b(0xF3); b(0x0F); b(0x6F); b(0x5C); b(0x24); b(0x50); // movdqu xmm3, [rsp+0x50]
    b(0xF3); b(0x0F); b(0x6F); b(0x64); b(0x24); b(0x60); // movdqu xmm4, [rsp+0x60]
    b(0xF3); b(0x0F); b(0x6F); b(0x6C); b(0x24); b(0x70); // movdqu xmm5, [rsp+0x70]
    b(0x48); b(0x81); b(0xC4); u32(0x88u);          // add rsp, 0x88
    b(0x41); b(0x5B);                               // pop r11
    b(0x41); b(0x5A);                               // pop r10
    b(0xC3);                                        // ret

    FlushInstructionCache(GetCurrentProcess(), buf, n);
    return buf;
}

void InitDiploBuildingsHooks(uintptr_t eu4_base) {
    if (!eu4_base) return;

    // UpdateCoalitionTargets (0x38B070)
    if (eu4::kHookUpdateCoalitionTargets.rva && eu4::kHookUpdateCoalitionTargets.near_len >= 5u &&
        eu4::RVA_Fn_CoalitionFallback && eu4::RVA_Fn_CoalitionPushPtr) {
        fn_wl_coal_fbk = reinterpret_cast<FnCoalitionFallback>(eu4_base + eu4::RVA_Fn_CoalitionFallback);
        fn_wl_vec_push = reinterpret_cast<FnCoalPushPtr>(eu4_base + eu4::RVA_Fn_CoalitionPushPtr);
        g_wl_coal_installed = InstallHookSpec(eu4::kHookUpdateCoalitionTargets, &Hook_UpdateCoalitionTargets, &g_orig_wl_coal);
    }

    // CalcDiploRelSlots (0x93E630) + UpdateActiveCountries (0x75AB30)
    if (eu4::kHookCalcDiploRelSlots.rva && eu4::kHookCalcDiploRelSlots.near_len >= 5u &&
        eu4::RVA_Fn_CountsTowardsRelLimit && eu4::kHookCtryGetCachedMods.rva &&
        eu4::RVA_g_ModDefTable &&
        eu4::kHookUpdateActiveCountries.rva && eu4::kHookUpdateActiveCountries.near_len >= 5u) {
        fn_wl_counts_rel       = reinterpret_cast<FnCountsTowardsRelLimit>(eu4_base + eu4::RVA_Fn_CountsTowardsRelLimit);
        fn_wl_get_cached_mods  = reinterpret_cast<FnCtryGetCachedModsWk>(eu4_base + eu4::kHookCtryGetCachedMods.rva);
        g_wl_mod_def_table_ptr = reinterpret_cast<const uintptr_t*>(eu4_base + eu4::RVA_g_ModDefTable);
        perf_hook::PatchTransaction txn(false);
        const bool h1 = InstallHookSpec(eu4::kHookUpdateActiveCountries, &Hook_UpdateActiveCountries, &g_orig_wl_upd_act);
        const bool h2 = h1 && InstallHookSpec(eu4::kHookCalcDiploRelSlots, &Hook_CalcDiploRelSlots, &g_orig_wl_diplo_slots);
        if (h1 && h2) {
            txn.Commit();
            g_wl_upd_act_installed     = true;
            g_wl_diplo_slots_installed = true;
        }
    }

    // AiBuildBuildings (0x118D20) + CountProvBuildings (0xA034B0 via LTCG-safe W^X stub)
    if (eu4::kHookAiBuildBuildings.rva && eu4::kHookAiBuildBuildings.near_len >= 5u &&
        eu4::kHookCountProvBuildings.rva && eu4::kHookCountProvBuildings.near_len >= 5u) {
        void* stub = EmitCountProvBuildingsStub();
        if (stub) {
            perf_hook::PatchTransaction txn(false);
            const bool h1 = InstallHookSpec(eu4::kHookAiBuildBuildings, &Hook_AiBuildBuildings, &g_orig_wl_ai_build);
            const bool h2 = h1 && InstallHookSpec(
                eu4::kHookCountProvBuildings,
                reinterpret_cast<FnCountProvBuildings>(stub),
                &g_orig_wl_cnt_bldgs);
            if (h1 && h2) {
                txn.Commit();
                g_wl_ai_build_installed  = true;
                g_wl_cnt_bldgs_installed = true;
            }
        }
    }

    if (g_cfg.log_path[0]) {
        char buf[256];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [DiploBldg] CoalTgts=%s, DiploSlots=%s, AiCntBldgs=%s",
            g_wl_coal_installed        ? "OK" : "OFF",
            g_wl_diplo_slots_installed ? "OK" : "OFF",
            (g_wl_ai_build_installed && g_wl_cnt_bldgs_installed) ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownDiploBuildingsHooks(bool /*process_terminating*/) {
    g_wl_coal_installed        = false;
    g_wl_diplo_slots_installed = false;
    g_wl_upd_act_installed     = false;
    g_wl_ai_build_installed    = false;
    g_wl_cnt_bldgs_installed   = false;
}
