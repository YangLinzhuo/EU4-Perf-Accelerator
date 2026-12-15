// Event option RK elision, neighbor/dynasty fast triggers, and Casus Belli K-SWI:
//   1. CSelectEventOptionCommand::Execute (+0x6F2700, VTable) RK elision for empty/RK-clean options
//      (NEVER elides UpdateCasusBellis +0x442FE0 because it calls RNG +0x14C7420!)
//   2. is_neighbor_of (+0x1CF4118) Trigger JIT inline, dynasty (+0x1CF5658) VTable + JIT fast path,
//      and CDiplomacy::GetValidCasusBellis (+0x0440DA0) CB K-SWI with 1-bit neighbor prefilter.

using FnSelectEventOption   = void(__fastcall*)(void* cmd);
using FnResolveEventHandle  = void*(__fastcall*)(void* handle_ptr);
using FnRulerHasDynasty     = uint8_t(__fastcall*)(const void* ruler);
using FnGetDatabase1F9210   = void*(__fastcall*)();
using FnVecPushTagDFDE0     = void(__fastcall*)(void* vec_ptr, void* pos, const uint64_t* val);
using FnGetValidCasusBellis = void(__fastcall*)(void* out_cb_vecs, void* actor_ctry, void* scope_actor,
                                                void* scope_target, void* gs, void* existing_bitset);

FnSelectEventOption   g_orig_select_event_opt  = nullptr;
FnResolveEventHandle  g_fn_resolve_ev_handle   = nullptr;
FnTrigEval            g_orig_trig_dynasty      = nullptr;
FnRulerHasDynasty     g_fn_ruler_has_dynasty   = nullptr;
FnGetDatabase1F9210   g_fn_get_db_1f9210       = nullptr;
FnVecPushTagDFDE0     g_fn_vec_push_tag        = nullptr;
FnGetValidCasusBellis g_orig_get_valid_cbs     = nullptr;

bool g_wn_evopt_installed   = false;
bool g_wn_dynasty_installed = false;
bool g_wn_cb_kswi_installed = false;

// ---- N2: CSelectEventOptionCommand::Execute RK Elision ----

static bool IsRkCleanEffectTree(const void* eff_void, int depth) noexcept {
    if (!eff_void) return true;
    if (depth > 8) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(eff_void);
    if (IsPureCompoundVtbl(vt) || vt == g_vtbl_if || vt == g_vtbl_while) {
        const auto* ce  = reinterpret_cast<const uint8_t*>(eff_void);
        const auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10u);
        const auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18u);
        if (!beg || end < beg || (end - beg) > 256) return false;
        for (auto* p = beg; p < end; ++p) {
            if (!IsRkCleanEffectTree(*p, depth + 1)) return false;
        }
        if (vt == g_vtbl_if) {
            void* next_else_if = *reinterpret_cast<void* const*>(ce + 0xF0u);
            if (next_else_if && !IsRkCleanEffectTree(next_else_if, depth + 1)) return false;
            const auto* ebeg = *reinterpret_cast<void* const* const*>(ce + 0xB8u + 0x10u);
            const auto* eend = *reinterpret_cast<void* const* const*>(ce + 0xB8u + 0x18u);
            if (ebeg && eend > ebeg) {
                if ((eend - ebeg) > 256) return false;
                for (auto* p = ebeg; p < eend; ++p) {
                    if (!IsRkCleanEffectTree(*p, depth + 1)) return false;
                }
            }
        }
        return true;
    }
    // Strictly pure leaf effects proven to never alter territory, diplomacy, religion,
    // relations, subjects, wars, discovery, or modifiers read by RefreshKnowledge (0x93FE30).
    return vt == g_vtbl_custom_tooltip ||
           vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub ||
           vt == g_vtbl_mul || vt == g_vtbl_div || vt == g_vtbl_round ||
           vt == g_vtbl_mod || vt == g_vtbl_sqrt ||
           vt == g_vtbl_set_prov_flag || vt == g_vtbl_clr_prov_flag ||
           vt == g_vtbl_set_glob_flag || vt == g_vtbl_clr_glob_flag ||
           (g_vtbl_set_ctry_flag != 0u && vt == g_vtbl_set_ctry_flag) ||
           (g_vtbl_clr_ctry_flag != 0u && vt == g_vtbl_clr_ctry_flag);
}

void __fastcall DetourSelectEventOption(void* cmd_void) {
    if (!cmd_void || !g_fn_resolve_ev_handle || !eu4::RVA_Str_EvOptRKReason ||
        !eu4::OFF_Ctry_RKDirty || g_cfg.verify_mode) {
        g_orig_select_event_opt(cmd_void);
        return;
    }
    auto* cmd = reinterpret_cast<uint8_t*>(cmd_void);
    void* ev_void = g_fn_resolve_ev_handle(cmd + 0x58u);
    if (!ev_void) {
        g_orig_select_event_opt(cmd_void);
        return;
    }
    const auto* ev = reinterpret_cast<const uint8_t*>(ev_void);
    const auto* opt_beg = *reinterpret_cast<void* const* const*>(ev + 0x790u);
    const auto* opt_end = *reinterpret_cast<void* const* const*>(ev + 0x798u);
    const int32_t opt_idx = *reinterpret_cast<const int32_t*>(cmd + 0x60u);
    const ptrdiff_t n_opts = (opt_beg && opt_end >= opt_beg) ? (opt_end - opt_beg) : 0;
    if (opt_idx < 0 || opt_idx >= n_opts || !opt_beg[opt_idx]) {
        g_orig_select_event_opt(cmd_void);
        return;
    }
    const auto* opt = reinterpret_cast<const uint8_t*>(opt_beg[opt_idx]);

    // Check BOTH option effect (opt + 0x50) and event after effect (ev + 0x4B0) are RK-clean.
    if (!IsRkCleanEffectTree(opt + 0x50u, 0) || !IsRkCleanEffectTree(ev + 0x4B0u, 0)) {
        g_orig_select_event_opt(cmd_void);
        return;
    }

    // Resolve target country matching 0x6F2924..0x6F2990:
    // cmd + 0x68 is CEventScope; root = *(cmd + 0x68 + 0x10) (or cmd + 0x68 if self/null).
    const uint8_t* sc = cmd + 0x68u;
    const uint8_t* rsc = *reinterpret_cast<const uint8_t* const*>(sc + 0x10u);
    if (!rsc) rsc = sc;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(rsc + (rsc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
    if ((tag >> 56) == 0ULL) {
        const int32_t pid = *reinterpret_cast<const int32_t*>(rsc + 0x28u);
        if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
            const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            const uintptr_t pa = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
            if (pa) {
                tag = *reinterpret_cast<const uint64_t*>(pa + static_cast<size_t>(pid) * eu4::OFF_Province_Stride + 0x468u);
            }
        } else {
            tag = *reinterpret_cast<const uint64_t*>(sc + 0x2Cu);
        }
    }
    if ((tag >> 56) == 0ULL) {
        g_orig_select_event_opt(cmd_void);
        return;
    }
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* carr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118u) : nullptr;
    const int32_t ccnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124u) : 0;
    if (!carr || cid < 0 || cid >= ccnt || !carr[cid]) {
        g_orig_select_event_opt(cmd_void);
        return;
    }
    void* target_ctry = const_cast<uint8_t*>(carr[cid]);
    if (carr[cid][eu4::OFF_Ctry_RKDirty] != 0u) {
        g_orig_select_event_opt(cmd_void);
        return;
    }

    const void* reason_str = reinterpret_cast<const void*>(g_eu4_base + eu4::RVA_Str_EvOptRKReason);
    eu4_rk::ScopedEvOptRkElideGuard rk_guard(
        target_ctry, reason_str,
        eu4_simcache::GetProvOwnerEpoch(),
        eu4_simcache::GetMilEpoch(),
        eu4_simcache::GetCountryModEpochForCid(cid));
    g_orig_select_event_opt(cmd_void);
}

// ---- N3a: is_neighbor_of (+0x0CA26C0, VTable +0x1CF4118) Fast Trigger ----

bool __fastcall FastTrig2_IsNeighborOf(void* trig, void* scope) {
    if (trig && scope) {
        const auto* tb = reinterpret_cast<const uint8_t*>(trig);
        const auto* sc = reinterpret_cast<const uint8_t*>(scope);
        const uint64_t self_tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
        if ((self_tag >> 56) != 0ULL) {
            uint64_t tgt_tag = *reinterpret_cast<const uint64_t*>(tb + 0x48u);
            bool resolved = ((tgt_tag >> 56) != 0ULL);
            if (!resolved) {
                const uint32_t fl = *reinterpret_cast<const uint32_t*>(tb + 0x60u);
                const uint8_t* ref_sc = nullptr;
                if      (fl & 0x02u) ref_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x10u); // ROOT
                else if (fl & 0x04u) ref_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x20u); // PREV
                else if (fl & 0x08u) ref_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x18u); // FROM
                else if (fl & 0x01u) ref_sc = sc;                                                    // THIS
                if (ref_sc) {
                    tgt_tag = *reinterpret_cast<const uint64_t*>(ref_sc + (ref_sc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
                    resolved = ((tgt_tag >> 56) != 0ULL);
                }
            }
            if (resolved) {
                const int16_t self_cid = static_cast<int16_t>(self_tag >> 32);
                const int16_t tgt_cid  = static_cast<int16_t>(tgt_tag >> 32);
                const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
                const uint8_t* const* carr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118u) : nullptr;
                const int32_t ccnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124u) : 0;
                if (carr && tgt_cid >= 0 && tgt_cid < ccnt && self_cid >= 0 && self_cid < ccnt && carr[tgt_cid]) {
                    const uint8_t* rels = *reinterpret_cast<const uint8_t* const*>(carr[tgt_cid] + 0x1510u);
                    if (rels) {
                        HOT_INC(g_fast_native_trig_hits);
                        HOT_INC(g_wn_is_neighbor_fast);
                        return ((rels[static_cast<size_t>(self_cid) * 72u + 0x46u] >> 1) & 1u) != 0u;
                    }
                }
            }
        }
    }
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    return reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8])(trig, scope, 0, 0);
}

bool __fastcall FastTrig_IsNeighborOf_Wrapper(void* trig, void* scope, uint64_t, uint64_t) {
    return FastTrig2_IsNeighborOf(trig, scope);
}

// ---- N3b: dynasty (+0x0C956E0, VTable +0x1CF5658) Fast Path ----

__forceinline bool EvalDynastyFast(const void* trig, const void* scope, bool& out_res) noexcept {
    if (!trig || !scope || !g_fn_ruler_has_dynasty) return false;
    const auto* tb = reinterpret_cast<const uint8_t*>(trig);
    const auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const uint64_t self_tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
    if ((self_tag >> 56) == 0ULL) return false;
    const int16_t self_cid = static_cast<int16_t>(self_tag >> 32);
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* carr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118u) : nullptr;
    const int32_t ccnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124u) : 0;
    if (!carr || self_cid < 0 || self_cid >= ccnt || !carr[self_cid]) return false;
    const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(carr[self_cid] + 0x1280u);
    if (!ruler) return false;
    // Regency / interregnum localized dynasty string fallback (0xC95A20..0xC95A51)
    if (*reinterpret_cast<const uint64_t*>(ruler + 0x38u) == 0ULL && g_fn_ruler_has_dynasty(ruler) != 0u) {
        return false;
    }
    const auto* r_ms = reinterpret_cast<const eu4::MsvcString*>(ruler + 0x28u);
    const char* rs = r_ms->c_str();
    const size_t rlen = r_ms->size;
    if (!rs || rlen == 0u) {
        out_res = false;
        return true;
    }
    const auto* t_ms = reinterpret_cast<const eu4::MsvcString*>(tb + 0x68u);
    const char* ts = t_ms->c_str();
    const size_t tlen = t_ms->size;
    if (ts && rlen == tlen && std::memcmp(rs, ts, rlen) == 0) {
        out_res = true;
        return true;
    }
    // Proven at 0xC95AE4..0xC95C88: if ruler dynasty string contains NO space (0x20),
    // split() yields 1 token, loop skips, and second memcmp is identical to the first (false)!
    if (std::memchr(rs, ' ', rlen) == nullptr) {
        out_res = false;
        return true;
    }
    return false;
}

bool __fastcall DetourTrigDynasty(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    bool fast_res = false;
    if (EvalDynastyFast(trig, scope, fast_res)) {
        HOT_INC(g_wn_dynasty_fast);
        if (g_cfg.verify_mode) {
            const bool orig_res = g_orig_trig_dynasty(trig, scope, a3, a4);
            if (orig_res != fast_res) {
                RecordTrigVerify("WnDynasty", trig, fast_res, orig_res);
            }
            return orig_res;
        }
        return fast_res;
    }
    return g_orig_trig_dynasty(trig, scope, a3, a4);
}

bool __fastcall FastTrig2_Dynasty(void* trig, void* scope) {
    bool fast_res = false;
    if (EvalDynastyFast(trig, scope, fast_res)) {
        HOT_INC(g_fast_native_trig_hits);
        HOT_INC(g_wn_dynasty_fast);
        return fast_res;
    }
    if (g_orig_trig_dynasty) return g_orig_trig_dynasty(trig, scope, 0, 0);
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    return reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8])(trig, scope, 0, 0);
}

// ---- N3c: CDiplomacy::GetValidCasusBellis (+0x0440DA0) CB K-SWI ----

struct CbKswiEntry {
    uint8_t*         cb_obj   = nullptr;
    int32_t          cb_id    = 0;
    bool             req_nb_from = false;
    CompiledTrigger* cond_ct  = nullptr;
};

struct CbKswiTable {
    void* const* beg = nullptr;
    void* const* end = nullptr;
    uint64_t     session = 0;
    std::vector<CbKswiEntry> entries;
};

std::atomic<const CbKswiTable*> g_cb_kswi_ptr{nullptr};
SRWLOCK                         g_cb_kswi_lock = SRWLOCK_INIT;
std::vector<const CbKswiTable*> g_cb_kswi_retired;

static bool IsDirectNeighborOfFromChild(const void* ch_void) noexcept {
    if (!ch_void || g_vtbl_trig_is_neighbor == 0u) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch_void);
    if (vt != g_vtbl_trig_is_neighbor) return false;
    const auto* tb = reinterpret_cast<const uint8_t*>(ch_void);
    // Static tag unset, event_target unset, and 0xB979B0 bitmask strictly selects FROM (0x08, no higher-priority 0x02/0x04/0x10).
    if (((*reinterpret_cast<const uint64_t*>(tb + 0x48u)) >> 56) != 0ULL) return false;
    if (*reinterpret_cast<const uint64_t*>(tb + 0x78u) != 0ULL) return false;
    const uint32_t fl = *reinterpret_cast<const uint32_t*>(tb + 0x60u);
    return ((fl & 0x1Eu) == 0x08u);
}

static const CbKswiTable* EnsureCbKswiBuilt(void* const* cb_beg, void* const* cb_end) {
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    const CbKswiTable* cur = g_cb_kswi_ptr.load(std::memory_order_acquire);
    if (cur && cur->beg == cb_beg && cur->end == cb_end && cur->session == cur_ses && !cur->entries.empty()) {
        return cur;
    }
    AcquireSRWLockExclusive(&g_cb_kswi_lock);
    cur = g_cb_kswi_ptr.load(std::memory_order_acquire);
    if (cur && cur->beg == cb_beg && cur->end == cb_end && cur->session == cur_ses && !cur->entries.empty()) {
        ReleaseSRWLockExclusive(&g_cb_kswi_lock);
        return cur;
    }
    const ptrdiff_t n = cb_end - cb_beg;
    if (!cb_beg || n <= 0 || n > 256) {
        ReleaseSRWLockExclusive(&g_cb_kswi_lock);
        return nullptr;
    }
    auto* fresh = new CbKswiTable();
    fresh->beg     = cb_beg;
    fresh->end     = cb_end;
    fresh->session = cur_ses;
    fresh->entries.reserve(static_cast<size_t>(n));
    for (ptrdiff_t i = 0; i < n; ++i) {
        auto* cb = reinterpret_cast<uint8_t*>(cb_beg[i]);
        CbKswiEntry e{};
        e.cb_obj = cb;
        if (cb) {
            e.cb_id = *reinterpret_cast<const int32_t*>(cb + 0x10u);
            auto* carr = *reinterpret_cast<void* const* const*>(cb + 0xB8u);
            const int32_t ccnt = *reinterpret_cast<const int32_t*>(cb + 0xC4u);
            if (carr && ccnt > 0 && ccnt <= 64) {
                for (int32_t k = 0; k < ccnt; ++k) {
                    if (IsDirectNeighborOfFromChild(carr[k])) {
                        e.req_nb_from = true;
                        break;
                    }
                }
            }
            if (g_cfg.bytecode_triggers) {
                e.cond_ct = GetOrCompileTrigger(cb + 0xB0u, true, true);
            }
        }
        fresh->entries.push_back(e);
    }
    const CbKswiTable* old_t = g_cb_kswi_ptr.exchange(fresh, std::memory_order_acq_rel);
    if (old_t) {
        g_cb_kswi_retired.push_back(old_t);
        if (g_cb_kswi_retired.size() > 16u) {
            delete g_cb_kswi_retired.front();
            g_cb_kswi_retired.erase(g_cb_kswi_retired.begin());
        }
    }
    ReleaseSRWLockExclusive(&g_cb_kswi_lock);
    return fresh;
}

void __fastcall Hook_GetValidCasusBellis(void* out_cb_vecs, void* actor_ctry, void* scope_actor,
                                        void* scope_target, void* gs_void, void* existing_bitset) {
    if (!out_cb_vecs || !actor_ctry || !scope_actor || !scope_target || !gs_void || !existing_bitset ||
        !g_fn_get_db_1f9210 || !g_fn_vec_push_tag || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        g_orig_get_valid_cbs(out_cb_vecs, actor_ctry, scope_actor, scope_target, gs_void, existing_bitset);
        return;
    }

    const auto* db = reinterpret_cast<const uint8_t*>(g_fn_get_db_1f9210());
    if (!db) {
        g_orig_get_valid_cbs(out_cb_vecs, actor_ctry, scope_actor, scope_target, gs_void, existing_bitset);
        return;
    }
    auto* cb_beg = *reinterpret_cast<void* const* const*>(db + 0xE8u);
    auto* cb_end = *reinterpret_cast<void* const* const*>(db + 0xF0u);
    const ptrdiff_t n_cbs = (cb_beg && cb_end >= cb_beg) ? (cb_end - cb_beg) : 0;
    const CbKswiTable* tbl = (n_cbs > 0 && n_cbs <= 256) ? EnsureCbKswiBuilt(cb_beg, cb_end) : nullptr;
    if (!tbl || static_cast<ptrdiff_t>(tbl->entries.size()) != n_cbs) {
        g_orig_get_valid_cbs(out_cb_vecs, actor_ctry, scope_actor, scope_target, gs_void, existing_bitset);
        return;
    }

    // Verify mode: snapshot out_cb_vecs sizes before fast run (safe across vector reallocations!),
    // run fast, capture fast additions, revert vec ends, run vanilla, and compare bit-for-bit!
    struct VecSnapshot { size_t orig_size = 0; std::vector<uint64_t> fast_added; };
    std::vector<VecSnapshot> v_snaps;
    const bool do_verify = g_cfg.verify_mode;
    const CbKswiEntry* entries = tbl->entries.data();
    uint8_t* vec_base = *reinterpret_cast<uint8_t* const*>(out_cb_vecs);
    if (do_verify) {
        v_snaps.resize(static_cast<size_t>(n_cbs));
        for (ptrdiff_t i = 0; i < n_cbs; ++i) {
            const int32_t cid = entries[i].cb_id;
            uint8_t* vptr = vec_base + static_cast<size_t>(cid) * 24u;
            uint64_t* vbeg = *reinterpret_cast<uint64_t* const*>(vptr + 0x00u);
            uint64_t* vend = *reinterpret_cast<uint64_t* const*>(vptr + 0x08u);
            v_snaps[static_cast<size_t>(i)].orig_size = (vbeg && vend >= vbeg) ? static_cast<size_t>(vend - vbeg) : 0u;
        }
    }

    g_wn_cb_calls.fetch_add(1u, std::memory_order_relaxed);

    // 1. Stack-allocate valid_idx[256] (ZERO heap allocation!) and evaluate CB prereqs ONCE.
    uint16_t valid_idx[256];
    uint32_t n_valid = 0u;
    for (ptrdiff_t i = 0; i < n_cbs; ++i) {
        const uint8_t* cb = entries[i].cb_obj;
        if (!cb) continue;
        auto* parr = *reinterpret_cast<void* const* const*>(cb + 0x40u);
        const int32_t pcnt = *reinterpret_cast<const int32_t*>(cb + 0x4Cu);
        bool ok = true;
        for (int32_t k = 0; k < pcnt; ++k) {
            void* pt = parr[k];
            if (!pt) continue;
            auto* vt = *reinterpret_cast<void* const* const*>(pt);
            if (!reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(pt, scope_actor, 0, 0)) {
                ok = false;
                break;
            }
        }
        if (ok) {
            valid_idx[n_valid++] = static_cast<uint16_t>(i);
        }
    }

    const auto* gs = reinterpret_cast<const uint8_t*>(gs_void);
    const auto* all_c = *reinterpret_cast<const uint8_t* const* const*>(gs + 0x1D08u);
    const int32_t all_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14u);

    uint64_t local_nb_skips = 0u;
    uint64_t local_evals    = 0u;

    if (n_valid > 0u && all_c && all_cnt > 0) {
        const auto* actor = reinterpret_cast<const uint8_t*>(actor_ctry);
        const uint64_t actor_tag = *reinterpret_cast<const uint64_t*>(actor + 0x20u);
        const int16_t  actor_cid = static_cast<int16_t>(actor_tag >> 32);

        const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        const uint8_t* const* carr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118u) : nullptr;
        const int32_t ccnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124u) : 0;

        // Precompute actor + overlord chain tags ONCE (avoids walking +0x18F0 inside every target iteration!).
        uint64_t disc_tags[16]{};
        uint32_t n_disc_tags = 0u;
        disc_tags[n_disc_tags++] = actor_tag;
        {
            uint64_t ov = *reinterpret_cast<const uint64_t*>(actor + 0x18F0u);
            while ((ov >> 56) != 0ULL && n_disc_tags < 16u && carr) {
                const int16_t ocid = static_cast<int16_t>(ov >> 32);
                if (ocid < 0 || ocid >= ccnt || !carr[ocid]) break;
                const uint8_t* oc = carr[ocid];
                const uint64_t otag = *reinterpret_cast<const uint64_t*>(oc + 0x20u);
                disc_tags[n_disc_tags++] = otag;
                ov = *reinterpret_cast<const uint64_t*>(oc + 0x18F0u);
            }
        }

        const int32_t excl0 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0);
        const int32_t excl1 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1);
        const int32_t excl2 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);

        const uint8_t* excl_arr = *reinterpret_cast<const uint8_t* const*>(actor + 0x1548u);
        const int32_t  excl_cnt = *reinterpret_cast<const int32_t*>(actor + 0x1554u);

        const auto* bs = reinterpret_cast<const uint8_t*>(existing_bitset);
        const int32_t   bs_stride = *reinterpret_cast<const int32_t*>(bs + 0x00u);
        const uint32_t* bs_words  = *reinterpret_cast<const uint32_t* const*>(bs + 0x08u);
        const uint64_t  bs_nbits  = *reinterpret_cast<const uint64_t*>(bs + 0x20u);

        auto* stgt_b = reinterpret_cast<uint8_t*>(scope_target);
        const size_t actor_rel_off = (actor_cid >= 0) ? (static_cast<size_t>(actor_cid) * 72u + 0x46u) : 0u;

        for (int32_t ti = 0; ti < all_cnt; ++ti) {
            const uint8_t* tgt = all_c[ti];
            if (!tgt || tgt == actor) continue;
            if (*reinterpret_cast<const int32_t*>(tgt + 0x1344u) == 0 && tgt[0x26u] != 7u) continue;
            const uint64_t tgt_tag = *reinterpret_cast<const uint64_t*>(tgt + 0x20u);
            if ((tgt_tag >> 56) == 0ULL || ((tgt_tag >> 48) & 0xFFu) == 7u) continue;
            const int32_t tgt_cid = static_cast<int32_t>(static_cast<int16_t>(tgt_tag >> 32));
            if (tgt_cid == excl0 || tgt_cid == excl1 || tgt_cid == excl2) continue;

            // Capital discovery check against actor + overlord chain (0x441025..0x441113).
            const uint8_t* cap = *reinterpret_cast<const uint8_t* const*>(tgt + 0x14B0u);
            bool discovered = false;
            if (cap) {
                const uint8_t cap_fl = cap[0x959u];
                if ((cap_fl & 0x10u) == 0u) {
                    discovered = true;
                } else {
                    const uint32_t* dbits = *reinterpret_cast<const uint32_t* const*>(cap + 0x5E0u);
                    for (uint32_t d = 0u; d < n_disc_tags; ++d) {
                        const uint64_t dt = disc_tags[d];
                        if ((dt >> 56) == 0ULL || ((dt >> 48) & 0xFFu) == 7u) {
                            discovered = true;
                            break;
                        }
                        const int32_t dcid = static_cast<int32_t>(static_cast<int16_t>(dt >> 32));
                        if (dbits && dcid >= 0 && ((dbits[static_cast<uint32_t>(dcid) >> 5] >> (dcid & 31)) & 1u) != 0u) {
                            discovered = true;
                            break;
                        }
                    }
                }
            }
            if (!discovered) continue;

            // Check actor+0x1548 exclusion list (0x441119..0x441143).
            if (excl_arr && excl_cnt > 0) {
                bool skip_excl = false;
                for (int32_t k = 0; k < excl_cnt; ++k) {
                    if (*reinterpret_cast<const int32_t*>(excl_arr + static_cast<size_t>(k) * 16u) == tgt_cid) {
                        skip_excl = true;
                        break;
                    }
                }
                if (skip_excl) continue;
            }

            // Update scope_target (FROM for scope_actor).
            *reinterpret_cast<int32_t*>(stgt_b + 0x28u)  = 0;
            *reinterpret_cast<uint64_t*>(stgt_b + 0x2Cu) = tgt_tag;

            // Compute is_neighbor ONCE per target (exact direction matching 0xCA29F1: tgt->m_Relations[actor_cid][0x46] & 2).
            bool is_neighbor = true;
            if (actor_cid >= 0) {
                const uint8_t* tgt_rels     = *reinterpret_cast<const uint8_t* const*>(tgt + 0x1510u);
                const uint8_t* tgt_rels_end = *reinterpret_cast<const uint8_t* const*>(tgt + 0x1518u);
                is_neighbor = (tgt_rels != nullptr) && (tgt_rels_end > tgt_rels) &&
                              (actor_rel_off < static_cast<size_t>(tgt_rels_end - tgt_rels)) &&
                              ((tgt_rels[actor_rel_off] & 2u) != 0u);
            }

            const int64_t bit_base = static_cast<int64_t>(tgt_cid) * static_cast<int64_t>(bs_stride);
            for (uint32_t vi = 0u; vi < n_valid; ++vi) {
                const CbKswiEntry& e = entries[valid_idx[vi]];
                const int64_t bit_idx = bit_base + static_cast<int64_t>(e.cb_id);
                if (static_cast<uint64_t>(bit_idx) < bs_nbits && bs_words) {
                    if (((bs_words[static_cast<uint64_t>(bit_idx) >> 5] >> (bit_idx & 31)) & 1u) != 0u) {
                        continue;
                    }
                }
                if (e.req_nb_from && !is_neighbor) {
                    ++local_nb_skips;
                    continue;
                }
                ++local_evals;
                bool ok = false;
                if (e.cond_ct) {
                    ok = EvalCompiledTrigger(e.cond_ct, scope_actor);
                } else {
                    auto* cond_obj = e.cb_obj + 0xB0u;
                    auto* vt = *reinterpret_cast<void* const* const*>(cond_obj);
                    ok = reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(cond_obj, scope_actor, 0, 0);
                }
                if (ok) {
                    vec_base = *reinterpret_cast<uint8_t* const*>(out_cb_vecs);
                    uint8_t* vptr = vec_base + static_cast<size_t>(e.cb_id) * 24u;
                    uint64_t* vend = *reinterpret_cast<uint64_t* const*>(vptr + 0x08u);
                    uint64_t* vcap = *reinterpret_cast<uint64_t* const*>(vptr + 0x10u);
                    if (vend < vcap) {
                        *vend = tgt_tag;
                        *reinterpret_cast<uint64_t**>(vptr + 0x08u) = vend + 1;
                    } else {
                        g_fn_vec_push_tag(vptr, vend, &tgt_tag);
                    }
                }
            }
        }
    }

    if (local_nb_skips) g_wn_cb_nb_skips.fetch_add(local_nb_skips, std::memory_order_relaxed);
    if (local_evals)    g_wn_cb_evals.fetch_add(local_evals, std::memory_order_relaxed);

    if (do_verify) {
        vec_base = *reinterpret_cast<uint8_t* const*>(out_cb_vecs);
        for (ptrdiff_t i = 0; i < n_cbs; ++i) {
            const int32_t cid = entries[i].cb_id;
            uint8_t* vptr = vec_base + static_cast<size_t>(cid) * 24u;
            uint64_t* vbeg    = *reinterpret_cast<uint64_t* const*>(vptr + 0x00u);
            uint64_t* cur_end = *reinterpret_cast<uint64_t* const*>(vptr + 0x08u);
            uint64_t* orig_e  = vbeg ? (vbeg + v_snaps[static_cast<size_t>(i)].orig_size) : nullptr;
            if (orig_e && cur_end > orig_e) {
                v_snaps[static_cast<size_t>(i)].fast_added.assign(orig_e, cur_end);
                *reinterpret_cast<uint64_t**>(vptr + 0x08u) = orig_e;
            }
        }
        g_orig_get_valid_cbs(out_cb_vecs, actor_ctry, scope_actor, scope_target, gs_void, existing_bitset);
        vec_base = *reinterpret_cast<uint8_t* const*>(out_cb_vecs);
        for (ptrdiff_t i = 0; i < n_cbs; ++i) {
            const int32_t cid = entries[i].cb_id;
            uint8_t* vptr = vec_base + static_cast<size_t>(cid) * 24u;
            uint64_t* vbeg    = *reinterpret_cast<uint64_t* const*>(vptr + 0x00u);
            uint64_t* cur_end = *reinterpret_cast<uint64_t* const*>(vptr + 0x08u);
            uint64_t* orig_e  = vbeg ? (vbeg + v_snaps[static_cast<size_t>(i)].orig_size) : nullptr;
            const auto& fa = v_snaps[static_cast<size_t>(i)].fast_added;
            const size_t va_sz = (orig_e && cur_end >= orig_e) ? static_cast<size_t>(cur_end - orig_e) : 0u;
            bool eq = (va_sz == fa.size());
            if (eq && va_sz > 0u) {
                eq = (std::memcmp(orig_e, fa.data(), va_sz * sizeof(uint64_t)) == 0);
            }
            if (!eq) {
                g_wn_cb_mismatches.fetch_add(1u, std::memory_order_relaxed);
            }
        }
    }
}

void InitEventsCbScriptHooks(uintptr_t eu4_base, const AccelConfig& cfg) {
    if (eu4::RVA_Fn_ResolveEventHandle != 0u) {
        g_fn_resolve_ev_handle = reinterpret_cast<FnResolveEventHandle>(eu4_base + eu4::RVA_Fn_ResolveEventHandle);
    }
    if (eu4::RVA_Fn_RulerHasDynasty != 0u) {
        g_fn_ruler_has_dynasty = reinterpret_cast<FnRulerHasDynasty>(eu4_base + eu4::RVA_Fn_RulerHasDynasty);
    }
    if (eu4::RVA_Fn_GetDatabase1F9210 != 0u) {
        g_fn_get_db_1f9210 = reinterpret_cast<FnGetDatabase1F9210>(eu4_base + eu4::RVA_Fn_GetDatabase1F9210);
    }
    if (eu4::RVA_Fn_VecPushTagDFDE0 != 0u) {
        g_fn_vec_push_tag = reinterpret_cast<FnVecPushTagDFDE0>(eu4_base + eu4::RVA_Fn_VecPushTagDFDE0);
    }

    if (!cfg.verify_mode && eu4::kVHookSelectEventOpt.slot_rva != 0u && eu4::kVHookSelectEventOpt.fn_rva != 0u &&
        g_fn_resolve_ev_handle && eu4::RVA_Str_EvOptRKReason && eu4::OFF_Ctry_RKDirty &&
        perf_hook::CheckVTableSlot(eu4_base + eu4::kVHookSelectEventOpt.slot_rva,
                                   eu4_base + eu4::kVHookSelectEventOpt.fn_rva)) {
        g_wn_evopt_installed = InstallVTableTyped(eu4::kVHookSelectEventOpt, &DetourSelectEventOption, &g_orig_select_event_opt);
    }

    if (cfg.fast_native_triggers && eu4::kVHookTrigDynasty.slot_rva != 0u && eu4::kVHookTrigDynasty.fn_rva != 0u &&
        g_fn_ruler_has_dynasty &&
        perf_hook::CheckVTableSlot(eu4_base + eu4::kVHookTrigDynasty.slot_rva,
                                   eu4_base + eu4::kVHookTrigDynasty.fn_rva)) {
        g_wn_dynasty_installed = InstallVTableTyped(eu4::kVHookTrigDynasty, &DetourTrigDynasty, &g_orig_trig_dynasty);
    }

    if (cfg.fast_event_triggers && cfg.bytecode_triggers &&
        eu4::kHookGetValidCasusBellis.rva != 0u && eu4::kHookGetValidCasusBellis.near_len >= 5u &&
        g_fn_get_db_1f9210 && g_fn_vec_push_tag &&
        perf_hook::CheckPrologue(eu4_base + eu4::kHookGetValidCasusBellis.rva,
                                 eu4::kHookGetValidCasusBellis.prologue, eu4::kHookGetValidCasusBellis.len)) {
        g_wn_cb_kswi_installed = InstallNear5Typed(eu4::kHookGetValidCasusBellis, &Hook_GetValidCasusBellis, &g_orig_get_valid_cbs);
    }

    if (cfg.log_path[0]) {
        char buf[260];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [EventsCB] EvOptRK=%s IsNeighborJIT=%s Dynasty=%s CbKSWI=%s",
                  g_wn_evopt_installed ? "OK" : "OFF",
                  g_vtbl_trig_is_neighbor ? "OK" : "OFF",
                  g_wn_dynasty_installed ? "OK" : "OFF",
                  g_wn_cb_kswi_installed ? "OK" : "OFF");
        LogLine(cfg.log_path, buf);
    }
}
