__forceinline const uint8_t* GetCountryFromScopeFast(void* scope) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) == 0) return nullptr;
    int16_t cid = static_cast<int16_t>(tag >> 32);
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || cid < 0) return nullptr;
    int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (cnt <= 0 || cid >= cnt) return nullptr;
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr) return nullptr;
    return reinterpret_cast<const uint8_t*>(carr[cid]);
}

__forceinline const uint8_t* GetProvFromScopeFast(void* scope) {
    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return nullptr;
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return nullptr;
    const uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return nullptr;
    return reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
}

bool __fastcall FastTrig_CtryInt_1D079F0(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_ctry_int(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return *reinterpret_cast<const int32_t*>(c + 0x286C) ==
           *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_ProvPtr_1CF2668(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid == 0) return g_fn_orig_prov_ptr(trig, scope, a3, a4);
    int32_t sp = g_fn_trig_src_prov(trig, scope);
    if (sp != 0) pid = sp;
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return g_fn_orig_prov_ptr(trig, scope, a3, a4);
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_prov_ptr(trig, scope, a3, a4);
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return g_fn_orig_prov_ptr(trig, scope, a3, a4);
    const uint8_t* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    const uint8_t* sub = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
    if (!sub) return g_fn_orig_prov_ptr(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return *reinterpret_cast<void* const*>(sub + 0x30) ==
           *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_OverlordB_1CF3AE8(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_overlord_b(trig, scope, a3, a4);
    void* ov = g_fn_get_overlord(const_cast<uint8_t*>(c));
    bool has = (ov != nullptr && *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(ov) + 0x145) != 0);
    HOT_INC(g_fast_native_trig_hits);
    return has == (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68) != 0);
}

bool __fastcall FastTrig_GovFlag_1CF3168(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_gov_flag(trig, scope, a3, a4);
    void* gov = g_fn_get_country_gov(const_cast<uint8_t*>(c));
    bool val = g_fn_gov_check_7ac920(gov);
    HOT_INC(g_fast_native_trig_hits);
    return val == (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68) != 0);
}

bool __fastcall FastTrig_GovAttr_1D05760(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_gov_attr(trig, scope, a3, a4);
    void* gov = g_fn_get_country_gov(const_cast<uint8_t*>(c));
    HOT_INC(g_fast_native_trig_hits);
    return g_fn_gov_attr_7b1a80(gov, *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x88));
}

bool __fastcall FastTrig_GovReform_1D07830(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_gov_ref(trig, scope, a3, a4);
    const uint8_t* gov = reinterpret_cast<const uint8_t*>(g_fn_get_country_gov(const_cast<uint8_t*>(c)));
    int32_t target_id = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x6C);
    uint64_t sz = *reinterpret_cast<const uint64_t*>(gov + 0x38);
    HOT_INC(g_fast_native_trig_hits);
    if (sz == 0) return false;
    const uint8_t* deq = gov + 0x18;
    uint64_t map_mask = *reinterpret_cast<const uint64_t*>(deq + 0x10) - 1ULL;
    const uintptr_t* map_ptr = *reinterpret_cast<const uintptr_t* const*>(deq + 0x08);
    uint64_t myoff = *reinterpret_cast<const uint64_t*>(deq + 0x18);
    for (uint64_t idx = sz - 1; idx < sz; --idx) {
        uint64_t pos = myoff + idx;
        uintptr_t blk = map_ptr[(pos >> 1) & map_mask];
        void* reform = *reinterpret_cast<void* const*>(blk + (pos & 1ULL) * 8ULL);
        if (g_fn_gov_ref_7a6020(reform, target_id)) {
            return !g_fn_gov_ref_7a6650(reform, target_id);
        }
    }
    return false;
}

bool __fastcall FastTrig_IsYear_1D04660(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_is_year(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return GetCurrentYearCached(gs) >= *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_Ai_1CF49E8(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) == 0) return g_fn_orig_ai(trig, scope, a3, a4);
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_ai(trig, scope, a3, a4);
    uintptr_t beg = *reinterpret_cast<const uintptr_t*>(gs + 0x1D48);
    uintptr_t end = *reinterpret_cast<const uintptr_t*>(gs + 0x1D50);
    if (!beg || end < beg) return g_fn_orig_ai(trig, scope, a3, a4);
    int32_t cnt = static_cast<int32_t>((end - beg) >> 2);
    uint8_t is_ai = 0;
    if (cnt > 0) {
        int16_t cid = static_cast<int16_t>(tag >> 32);
        if (cid < 0 || cid >= cnt) return g_fn_orig_ai(trig, scope, a3, a4);
        is_ai = (*reinterpret_cast<const int32_t*>(beg + static_cast<int64_t>(cid) * 4) == 0) ? 1u : 0u;
    }
    HOT_INC(g_fast_native_trig_hits);
    return is_ai == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_IsAtWar_1D04248(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_is_at_war(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return c[0x289B] == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_IsSubject_1CF38E8(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_is_subj(trig, scope, a3, a4);
    uint8_t has_ov = static_cast<uint8_t>((*reinterpret_cast<const uint64_t*>(c + 0x18F0)) >> 56);
    HOT_INC(g_fast_native_trig_hits);
    return has_ov == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

struct GlobalFlagBitsetCache {
    std::atomic<uint64_t> valid_epoch{0};
    uint64_t              words[1024]{};
};
alignas(64) GlobalFlagBitsetCache g_gflag_cache{};
SRWLOCK                           g_gflag_build_lock = SRWLOCK_INIT;
std::atomic<uint64_t>             g_gflag_verify_ctr{0};

__forceinline bool QueryGlobalFlagBitset(uintptr_t gs, uint16_t fid) {
    if (!g_flag_hooks_installed || g_cfg.verify_mode) {
        const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
        const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
        return SimdScanU16Array(b, e, fid);
    }
    const uint64_t ep = g_global_flag_epoch.load(std::memory_order_acquire) + 1ULL;
    if (g_gflag_cache.valid_epoch.load(std::memory_order_acquire) != ep) {
        if (IsParallelPoolActive()) {
            const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
            const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
            return SimdScanU16Array(b, e, fid);
        }
        AcquireSRWLockExclusive(&g_gflag_build_lock);
        const uint64_t ep2 = g_global_flag_epoch.load(std::memory_order_acquire) + 1ULL;
        if (g_gflag_cache.valid_epoch.load(std::memory_order_acquire) != ep2) {
            std::memset(g_gflag_cache.words, 0, sizeof(g_gflag_cache.words));
            const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
            const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
            if (b && e > b) {
                for (const uint16_t* p = b; p < e; ++p) {
                    const uint16_t v = *p;
                    g_gflag_cache.words[static_cast<uint32_t>(v) >> 6] |= (1ULL << (static_cast<uint32_t>(v) & 63u));
                }
            }
            g_gflag_cache.valid_epoch.store(ep2, std::memory_order_release);
        }
        ReleaseSRWLockExclusive(&g_gflag_build_lock);
    }
    bool res = ((g_gflag_cache.words[static_cast<uint32_t>(fid) >> 6] >> (static_cast<uint32_t>(fid) & 63u)) & 1ULL) != 0ULL;
    HOT_INC(g_bitset_flag_hits);
    if (!IsParallelPoolActive() && (g_gflag_verify_ctr.fetch_add(1u, std::memory_order_relaxed) & 4095ULL) == 0ULL) {
        const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
        const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
        const bool real = SimdScanU16Array(b, e, fid);
        if (real != res) {
            g_gflag_cache.valid_epoch.store(0ULL, std::memory_order_release);
            res = real;
        }
    }
    return res;
}

bool __fastcall FastTrig_HasGlobalFlag_1CFC140(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* ft = reinterpret_cast<const uint8_t*>(trig);
    if (*reinterpret_cast<const uint64_t*>(ft + 0x80) != 0) {
        return g_fn_orig_has_glob_flag(trig, scope, a3, a4);
    }
    uint16_t fid = *reinterpret_cast<const uint16_t*>(ft + 0x68);
    if (fid == 0xFFFFu) return g_fn_orig_has_glob_flag(trig, scope, a3, a4);
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;
    HOT_INC(g_simd_flag_checks);
    return QueryGlobalFlagBitset(gs, fid);
}

bool __fastcall FastTrig2_IsYear(void* trig, void* scope)        { return FastTrig_IsYear_1D04660(trig, scope, 0, 0); }
bool __fastcall FastTrig2_Ai(void* trig, void* scope)            { return FastTrig_Ai_1CF49E8(trig, scope, 0, 0); }
bool __fastcall FastTrig2_IsAtWar(void* trig, void* scope)       { return FastTrig_IsAtWar_1D04248(trig, scope, 0, 0); }
bool __fastcall FastTrig2_IsSubject(void* trig, void* scope)     { return FastTrig_IsSubject_1CF38E8(trig, scope, 0, 0); }
bool __fastcall FastTrig2_HasGlobalFlag(void* trig, void* scope) { return FastTrig_HasGlobalFlag_1CFC140(trig, scope, 0, 0); }
bool __fastcall FastTrig2_CtryInt(void* trig, void* scope)       { return FastTrig_CtryInt_1D079F0(trig, scope, 0, 0); }

bool __fastcall FastTrig_NonSovSubjHolds_0BE8E10(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto call_orig = [&]() -> bool {
        auto* vt = *reinterpret_cast<void* const* const*>(trig);
        return reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(trig, scope, a3, a4);
    };
    const auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28u);
    if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return call_orig();
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
    if (!prov_arr) return call_orig();
    const auto* prov = reinterpret_cast<const uint8_t*>(
        prov_arr + static_cast<int64_t>(pid) * static_cast<int64_t>(eu4::OFF_Province_Stride));
    if (*reinterpret_cast<const int32_t*>(prov + 0x20u) == 0) return call_orig();

    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    uint64_t target_tag = *reinterpret_cast<const uint64_t*>(tr + 0x48u);
    if ((target_tag >> 56) == 0ULL) {
        g_fn_trig_src_country(trig, &target_tag, scope);
    }
    const uint16_t owner_u16  = static_cast<uint16_t>((*reinterpret_cast<const uint64_t*>(prov + 0x468u)) >> 32);
    const uint16_t target_u16 = static_cast<uint16_t>(target_tag >> 32);
    HOT_INC(g_fast_native_trig_hits);
    if (owner_u16 == target_u16) return true;

    const int16_t owner_cid = static_cast<int16_t>(owner_u16);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || owner_cid < 0) return false;
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr || owner_cid >= ccnt || !carr[owner_cid]) return false;
    const uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(carr[owner_cid] + 0x18F0u);
    return static_cast<uint16_t>(ov_tag >> 32) == target_u16;
}
bool __fastcall FastTrig2_NonSovSubjHolds(void* trig, void* scope) {
    return FastTrig_NonSovSubjHolds_0BE8E10(trig, scope, 0, 0);
}

bool __fastcall FastTrig2_HasReform(void* trig, void* scope)     { return FastTrig_GovReform_1D07830(trig, scope, 0, 0); }

bool __fastcall FastTrig2_Government(void* trig, void* scope) {
    const auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] ? 0x44u : 0x2Cu));
    if ((tag >> 56) == 0ULL) return g_fn_orig_government(trig, scope, 0, 0);
    if (static_cast<uint8_t>(tag >> 48) == 7u) return false;
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    const int32_t reb = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagReb);
    const int32_t pir = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagPir);
    const int32_t nat = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagNat);
    if (cid == reb || cid == pir || cid == nat) return false;
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || cid < 0) return g_fn_orig_government(trig, scope, 0, 0);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (!carr || cid >= ccnt || !carr[cid]) return g_fn_orig_government(trig, scope, 0, 0);
    const auto* ctry = reinterpret_cast<const uint8_t*>(carr[cid]);
    if (*reinterpret_cast<const int32_t*>(ctry + 0x1344) == 0 && ctry[0x26] != 7u) return false;
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    const auto* ref_obj = *reinterpret_cast<const uint8_t* const*>(tr + 0x70);
    void* cmp_gov = nullptr;
    if (ref_obj) {
        cmp_gov = const_cast<uint8_t*>(ref_obj + 0x78);
    } else if ((*reinterpret_cast<const uint32_t*>(tr + 0x60) & 0x4000u) != 0u) {
        return g_fn_orig_government(trig, scope, 0, 0);
    }
    void* my_gov = g_fn_get_country_gov(const_cast<uint8_t*>(ctry));
    const int32_t my_cat = g_fn_get_gov_cat(my_gov);
    HOT_INC(g_fast_native_trig_hits);
    if (cmp_gov) return my_cat == g_fn_get_gov_cat(cmp_gov);
    return my_cat == *reinterpret_cast<const int32_t*>(tr + 0x68);
}

bool __fastcall FastTrig2_SubjOfType(void* trig, void* scope) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_subj_of_type(trig, scope, 0, 0);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    HOT_INC(g_fast_native_trig_hits);
    if (tr[0x6F] != 0u) {
        const uint16_t cov = static_cast<uint16_t>((*reinterpret_cast<const uint64_t*>(c + 0x18F0)) >> 32);
        const uint16_t tov = static_cast<uint16_t>((*reinterpret_cast<const uint64_t*>(tr + 0x68)) >> 32);
        if (cov != tov) return false;
    }
    void* req_type = *reinterpret_cast<void* const*>(tr + 0x70);
    if (!req_type) return true;
    if (c[0x18F7] == 0u) return false;
    return g_fn_get_overlord(const_cast<uint8_t*>(c)) == req_type;
}

bool __fastcall FastTrig2_SubjOfType1(void* trig, void* scope) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_subj_of_type1(trig, scope, 0, 0);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    void* req_type = *reinterpret_cast<void* const*>(tr + 0x68);
    HOT_INC(g_fast_native_trig_hits);
    if (!req_type || c[0x18F7] == 0u) return false;
    return g_fn_get_overlord(const_cast<uint8_t*>(c)) == req_type;
}

bool __fastcall FastTrig_Government_1CFE7C0(void* trig, void* scope, uint64_t, uint64_t) { return FastTrig2_Government(trig, scope); }
bool __fastcall FastTrig_SubjOfType_1D06860(void* trig, void* scope, uint64_t, uint64_t) { return FastTrig2_SubjOfType(trig, scope); }
bool __fastcall FastTrig_SubjOfType1_1D069A0(void* trig, void* scope, uint64_t, uint64_t) { return FastTrig2_SubjOfType1(trig, scope); }

bool __fastcall FastTrig_ReligTol_1D18DC0(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_relig_tol(trig, scope, a3, a4);
    void* relig = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x70);
    if (!relig) return g_fn_orig_relig_tol(trig, scope, a3, a4);
    int32_t out_tol = 0;
    g_fn_ctry_get_tol_3003b0(const_cast<uint8_t*>(c), &out_tol, g_empty_cmod, relig);
    HOT_INC(g_fast_native_trig_hits);
    return out_tol >= *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_IsCapital_1CF8510(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_is_capital(trig, scope, a3, a4);
    uint64_t tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
    bool is_cap = false;
    if ((tag >> 56) != 0) {
        int16_t cid = static_cast<int16_t>(tag >> 32);
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (cm && cid >= 0) {
            const auto* carr  = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
            const int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            if (carr && cnt > 0 && static_cast<int32_t>(cid) < cnt && carr[cid]) {
                is_cap = (*reinterpret_cast<const int32_t*>(carr[cid] + 0x14B8) ==
                          *reinterpret_cast<const int32_t*>(prov + 0x20));
            }
        }
    }
    HOT_INC(g_fast_native_trig_hits);
    return (is_cap ? 1u : 0u) == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_IsCityRaw_1CFC4C0(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_is_city_raw(trig, scope, a3, a4);
    uint8_t val = (*reinterpret_cast<const int32_t*>(prov + 0x3F8) > 0 && (prov[0x958] & 0x10u) == 0) ? 1u : 0u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_ProvBit3_1CFCA00(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_prov_bit3(trig, scope, a3, a4);
    const uint8_t* sub = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
    if (!sub) return g_fn_orig_prov_bit3(trig, scope, a3, a4);
    uint8_t val = (sub[0x229] >> 3) & 1u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_ProvPtr550_1D00280(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_prov_ptr550(trig, scope, a3, a4);
    uint8_t val = (*reinterpret_cast<const uint64_t*>(prov + 0x550) != 0) ? 1u : 0u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_HasBuilding_1CF9D10(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_has_building(trig, scope, a3, a4);
    const uint8_t* bldg = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
    HOT_INC(g_fast_native_trig_hits);
    if (!bldg) return false;
    int32_t bid = *reinterpret_cast<const int32_t*>(bldg + 0x14);
    if (bid <= 0) return false;
    const uint8_t* vb = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B0);
    const uint8_t* ve = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B8);
    int32_t cnt = static_cast<int32_t>((ve - vb) >> 4);
    if (bid >= cnt) return false;
    const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(vb + static_cast<int64_t>(bid) * 16);
    return entry != nullptr && (*reinterpret_cast<const int32_t*>(entry + 0x14) != 0);
}

bool __fastcall FastTrig_ProvId_1CF4CE8(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid == 0) return g_fn_orig_prov_id(trig, scope, a3, a4);
    auto* tr = reinterpret_cast<const uint8_t*>(trig);
    uint32_t flg = *reinterpret_cast<const uint32_t*>(tr + 0x60);
    if ((flg & 0x4000u) == 0) {
        HOT_INC(g_fast_native_trig_hits);
        return pid == *reinterpret_cast<const int32_t*>(tr + 0x68);
    }
    if ((flg & ~0x4000u) == 0x0004u) {
        const uint8_t* prev_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x20);
        int32_t sp = prev_sc ? *reinterpret_cast<const int32_t*>(prev_sc + 0x28) : 0;
        HOT_INC(g_fast_native_trig_hits);
        if (pid == sp) return true;
        return pid == *reinterpret_cast<const int32_t*>(tr + 0x68);
    }
    return g_fn_orig_prov_id(trig, scope, a3, a4);
}

bool __fastcall FastTrig_IsColony_1CFCA80(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_is_colony(trig, scope, a3, a4);
    uint8_t val = (prov[0x958] >> 4) & 1u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_Prov958Bit6_1CFC900(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_prov958_bit6(trig, scope, a3, a4);
    uint8_t val = (prov[0x958] >> 6) & 1u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_ProvPtr388_1CFC880(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_prov_ptr388(trig, scope, a3, a4);
    uint8_t val = (*reinterpret_cast<const uint64_t*>(prov + 0x388) != 0) ? 1u : 0u;
    HOT_INC(g_fast_native_trig_hits);
    return val == *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_ExistsTag_1D07230(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* tr = reinterpret_cast<const uint8_t*>(trig);
    uint64_t tag = *reinterpret_cast<const uint64_t*>(tr + 0x48);
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm) return g_fn_orig_exists_tag(trig, scope, a3, a4);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (!carr || ccnt <= 0) return g_fn_orig_exists_tag(trig, scope, a3, a4);
    if ((tag >> 56) != 0) {
        int16_t cid = static_cast<int16_t>(tag >> 32);
        if (cid < 0 || cid >= ccnt || !carr[cid]) return g_fn_orig_exists_tag(trig, scope, a3, a4);
        const uint8_t* c = reinterpret_cast<const uint8_t*>(carr[cid]);
        HOT_INC(g_fast_native_trig_hits);
        return (*reinterpret_cast<const int32_t*>(c + 0x1344) != 0) || (c[0x26] == 7u);
    }
    if ((*reinterpret_cast<const uint32_t*>(tr + 0x60) & 0x2000u) == 0) {
        const uint8_t* c = GetCountryFromScopeFast(scope);
        if (!c) return g_fn_orig_exists_tag(trig, scope, a3, a4);
        uint8_t ex = ((*reinterpret_cast<const int32_t*>(c + 0x1344) != 0) || (c[0x26] == 7u)) ? 1u : 0u;
        HOT_INC(g_fast_native_trig_hits);
        return ex == tr[0x68];
    }
    return g_fn_orig_exists_tag(trig, scope, a3, a4);
}

bool __fastcall FastTrig_InstProg_1D06AE0(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* prov = GetProvFromScopeFast(scope);
    if (!prov) return g_fn_orig_inst_prog(trig, scope, a3, a4);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    const auto* inst = *reinterpret_cast<const uint8_t* const*>(tr + 0x70);
    if (!inst) return g_fn_orig_inst_prog(trig, scope, a3, a4);
    const auto* arr     = *reinterpret_cast<const int32_t* const*>(prov + 0xD0);
    const auto* arr_end = *reinterpret_cast<const int32_t* const*>(prov + 0xD8);
    if (!arr || arr_end <= arr) return g_fn_orig_inst_prog(trig, scope, a3, a4);
    int32_t idx = *reinterpret_cast<const int32_t*>(inst + 0x10);
    if (idx < 0 || idx >= static_cast<int32_t>(arr_end - arr)) return g_fn_orig_inst_prog(trig, scope, a3, a4);
    int32_t req = static_cast<int32_t>(static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(tr + 0x68)) * 1000u);
    HOT_INC(g_fast_native_trig_hits);
    return arr[idx] >= req;
}

bool __fastcall FastTrig_HadProvFlag_1CFC260(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    auto* tr = reinterpret_cast<const uint8_t*>(trig);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces ||
        *reinterpret_cast<const uint64_t*>(tr + 0x80) != 0 || !g_fn_prov_get_flag_date) {
        return g_fn_orig_had_pflag(trig, scope, a3, a4);
    }
    uint16_t fid = *reinterpret_cast<const uint16_t*>(tr + 0x68);
    if (fid == 0xFFFFu) return g_fn_orig_had_pflag(trig, scope, a3, a4);
    bool bres = false;
    bool has_pf = TryQueryProvFlagBitsetImpl(pid, fid, bres) ? bres : CheckProvFlagSimd(pid, fid);
    HOT_INC(g_fast_native_trig_hits);
    if (!has_pf) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_had_pflag(trig, scope, a3, a4);
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return g_fn_orig_had_pflag(trig, scope, a3, a4);
    const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    int32_t fdate = 0;
    g_fn_prov_get_flag_date(prov, &fdate, fid);
    if (fdate <= 0x29C77F8) return false;
    int32_t days = *reinterpret_cast<const int32_t*>(tr + 0x90);
    int32_t cur_date = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
    return cur_date >= (fdate + days * 24);
}

bool __fastcall FastTrig_Area_1CFB190(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        return g_fn_orig_area(trig, scope, a3, a4);
    }
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_area(trig, scope, a3, a4);
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return g_fn_orig_area(trig, scope, a3, a4);
    auto* tr = reinterpret_cast<uint8_t*>(trig);
    uint32_t flg = *reinterpret_cast<const uint32_t*>(tr + 0x60);

    if ((flg & 0x4000u) == 0 && g_fn_lookup_area) {
        void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
        void* area_ptr = nullptr;
        if (pgm && !eu4_simcache::TryLookupAreaFast(pgm, tr + 0x68, area_ptr)) {
            area_ptr = g_fn_lookup_area(pgm, tr + 0x68);
        }
        if (area_ptr) {
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            HOT_INC(g_fast_native_trig_hits);
            return pinfo && (*reinterpret_cast<const void* const*>(pinfo + 0x40) == area_ptr);
        }
    }

    if ((flg & 0x4000u) != 0 && (flg & ~0x4000u) == 0x0004u) {
        const uint8_t* prev_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x20);
        int32_t sp = prev_sc ? *reinterpret_cast<const int32_t*>(prev_sc + 0x28) : 0;
        HOT_INC(g_fast_native_trig_hits);
        if (sp <= 0 || static_cast<uint32_t>(sp) >= kMaxProvinces) return false;
        const auto* prov  = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
        const auto* sprov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(sp) * eu4::OFF_Province_Stride);
        const auto* pi1 = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
        const auto* pi2 = *reinterpret_cast<const uint8_t* const*>(sprov + 0x28);
        return pi1 && pi2 && (*reinterpret_cast<const void* const*>(pi1 + 0x40) == *reinterpret_cast<const void* const*>(pi2 + 0x40));
    }
    return g_fn_orig_area(trig, scope, a3, a4);
}

bool __fastcall FastTrig_NumOfCities_1D00FC8(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* tr = reinterpret_cast<const uint8_t*>(trig);
    if (tr[0x4F] != 0 || (*reinterpret_cast<const uint32_t*>(tr + 0x60) & 0x4000u) != 0) {
        return g_fn_orig_num_of_cities(trig, scope, a3, a4);
    }
    const uint8_t* c = GetCountryFromScopeFast(scope);
    if (!c) return g_fn_orig_num_of_cities(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return *reinterpret_cast<const int32_t*>(c + 0x1FC8) >= *reinterpret_cast<const int32_t*>(tr + 0x68);
}

bool __fastcall FastTrig_HasAnyDis_1CF3068(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* cb = GetCountryFromScopeFast(scope);
    if (!cb) return g_fn_orig_has_any_dis(trig, scope, a3, a4);
    const bool has_dis = (*reinterpret_cast<void* const*>(cb + 0xC98) != *reinterpret_cast<void* const*>(cb + 0xCA0));
    HOT_INC(g_fast_native_trig_hits);
    return has_dis == (reinterpret_cast<const uint8_t*>(trig)[0x68] != 0);
}

bool __fastcall FastTrig_IsEoC_1CF1018(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] ? 0x44u : 0x2Cu));
    if ((tag >> 56) == 0) return g_fn_orig_is_eoc(trig, scope, a3, a4);
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_is_eoc(trig, scope, a3, a4);
    const uint64_t eoc_tag = *reinterpret_cast<const uint64_t*>(gs + 0x1B50);
    const bool is_eoc = (static_cast<int16_t>(eoc_tag >> 32) == static_cast<int16_t>(tag >> 32));
    HOT_INC(g_fast_native_trig_hits);
    return is_eoc == (reinterpret_cast<const uint8_t*>(trig)[0x68] != 0);
}

bool __fastcall FastTrig_CurrentAge_1D052E0(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    (void)scope; (void)a3; (void)a4;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_fn_orig_current_age(trig, scope, a3, a4);
    HOT_INC(g_fast_native_trig_hits);
    return *reinterpret_cast<void* const*>(gs + 0x2420) == *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig) + 0x68);
}

bool __fastcall FastTrig_Continent_1CFB310(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        return g_fn_orig_continent(trig, scope, a3, a4);
    }
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_arr) return g_fn_orig_continent(trig, scope, a3, a4);
    auto* tr = reinterpret_cast<uint8_t*>(trig);
    if (*reinterpret_cast<const uint64_t*>(tr + 0x78) != 0 && g_fn_lookup_continent) {
        void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
        void* cont_ptr = nullptr;
        if (pgm && !eu4_simcache::TryLookupContinentFast(pgm, tr + 0x68, cont_ptr)) {
            cont_ptr = g_fn_lookup_continent(pgm, tr + 0x68);
        }
        if (cont_ptr) {
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            HOT_INC(g_fast_native_trig_hits);
            return *reinterpret_cast<const void* const*>(prov + 0x560) == cont_ptr;
        }
    }
    uint32_t flg = *reinterpret_cast<const uint32_t*>(tr + 0x60);
    if ((flg & 0x4000u) != 0 && (flg & ~0x4000u) == 0x0004u) {
        const uint8_t* prev_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x20);
        // Vanilla 0xC54E38..0xC54E78 resolves PREV's country tag -> capital->continent FIRST,
        // only falling back to prev_sc->pid if capital->continent is null.
        const uint64_t ptag = prev_sc
            ? *reinterpret_cast<const uint64_t*>(prev_sc + (prev_sc[0x4B] ? 0x44u : 0x2Cu))
            : 0ULL;
        if ((ptag >> 56) == 0ULL) {
            int32_t sp = prev_sc ? *reinterpret_cast<const int32_t*>(prev_sc + 0x28) : 0;
            if (sp > 0 && static_cast<uint32_t>(sp) < kMaxProvinces) {
                const auto* p1 = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
                const auto* p2 = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(sp) * eu4::OFF_Province_Stride);
                HOT_INC(g_fast_native_trig_hits);
                return *reinterpret_cast<const void* const*>(p1 + 0x560) == *reinterpret_cast<const void* const*>(p2 + 0x560);
            }
        }
    }
    return g_fn_orig_continent(trig, scope, a3, a4);
}

bool __fastcall FastTrig_IsPartOfHRE_0C67420(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const uint8_t want = reinterpret_cast<const uint8_t*>(trig)[0x68];
    const int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        const uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
        if (prov_arr) {
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            HOT_INC(g_fast_native_trig_hits);
            return (((prov[0x958] >> 5) & 1u) == want);
        }
    } else if (pid == 0) {
        const uint8_t* ctry = GetCountryFromScopeFast(scope);
        const uint8_t* cap = ctry ? *reinterpret_cast<const uint8_t* const*>(ctry + 0x14B0) : nullptr;
        if (cap) {
            HOT_INC(g_fast_native_trig_hits);
            return (((cap[0x958] >> 5) & 1u) == want);
        }
    }
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    return reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8])(trig, scope, a3, a4);
}

bool __fastcall FastTrig_IsHomeOwnerArea_0C42C20(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        const uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
        const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
        if (prov_arr && carr && ccnt > 0) {
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            uint64_t tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
            if ((tag >> 56) == 0ULL) {
                const uint8_t* from_sc = *reinterpret_cast<const uint8_t* const*>(sc + 0x18);
                if (from_sc) {
                    tag = *reinterpret_cast<const uint64_t*>(from_sc + (from_sc[0x4B] ? 0x44u : 0x2Cu));
                }
            }
            const int16_t cid = static_cast<int16_t>(tag >> 32);
            if (cid >= 0 && cid < ccnt && carr[cid]) {
                const auto* ctry = reinterpret_cast<const uint8_t*>(carr[cid]);
                const auto* cap = *reinterpret_cast<const uint8_t* const*>(ctry + 0x14B0);
                if (cap) {
                    const uint8_t same = (*reinterpret_cast<const uintptr_t*>(prov + 0x340) ==
                                          *reinterpret_cast<const uintptr_t*>(cap + 0x340)) ? 1u : 0u;
                    HOT_INC(g_fast_native_trig_hits);
                    return same == reinterpret_cast<const uint8_t*>(trig)[0x68];
                }
            }
        }
    }
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    return reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8])(trig, scope, a3, a4);
}

struct StaticCultCacheSlot {
    std::atomic<uintptr_t> key{0};
    uintptr_t              cult_ptr = 0;
};
constexpr uint32_t kStaticCultCacheSz = 2048u;
StaticCultCacheSlot g_static_cult_cache[kStaticCultCacheSz]{};

// Fast inline static CCultureTrigger (+0xC09500) matching eu4.exe +0xC09519..+0xC095BB bit-for-bit.
bool __fastcall FastTrig_Culture_1D07A70(void* trig, void* scope, uint64_t a3, uint64_t a4) {
    auto* tb = reinterpret_cast<uint8_t*>(trig);
    auto* s = tb + 0x70u;
    if (s[0x18] == 0u && s[0x1A] == 0u && s[0x1B] == 0u && s[0x1C] == 0u && g_fn_resolve_cult) {
        uintptr_t cult = 0u;
        const uintptr_t k = reinterpret_cast<uintptr_t>(trig);
        const uint32_t base_idx = static_cast<uint32_t>((k >> 4) * 0x9E3779B1u) & (kStaticCultCacheSz - 1u);
        bool hit = false;
        for (uint32_t p = 0; p < 4u; ++p) {
            StaticCultCacheSlot& sl = g_static_cult_cache[(base_idx + p) & (kStaticCultCacheSz - 1u)];
            const uintptr_t cur = sl.key.load(std::memory_order_acquire);
            if (cur == k) {
                cult = sl.cult_ptr;
                hit = true;
                break;
            }
            if (cur == 0u) {
                cult = reinterpret_cast<uintptr_t>(g_fn_resolve_cult(s, scope));
                uintptr_t exp = 0u;
                if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                    sl.cult_ptr = cult;
                    sl.key.store(k, std::memory_order_release);
                }
                hit = true;
                break;
            }
        }
        if (hit) {
            const int32_t mode = *reinterpret_cast<const int32_t*>(tb + 0x68u);
            const auto* sc = reinterpret_cast<const uint8_t*>(scope);
            const int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28u);
            if (mode == 0) {
                if (pid != 0) {
                    if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
                        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                        const uintptr_t pa = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
                        if (pa) {
                            HOT_INC(g_fast_native_trig_hits);
                            return *reinterpret_cast<const uintptr_t*>(pa + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride + 0x448u) == cult;
                        }
                    }
                } else {
                    const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
                    if ((tag >> 56) != 0ULL) {
                        const uint8_t* ctry = GetCountryFromScopeFast(scope);
                        if (ctry) {
                            HOT_INC(g_fast_native_trig_hits);
                            return *reinterpret_cast<const uintptr_t*>(ctry + 0xF30u) == cult;
                        }
                    } else {
                        HOT_INC(g_fast_native_trig_hits);
                        return false;
                    }
                }
            } else if (mode == 2) {
                if (pid >= 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
                    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                    const uintptr_t pa = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
                    if (pa) {
                        HOT_INC(g_fast_native_trig_hits);
                        return *reinterpret_cast<const uintptr_t*>(pa + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride + 0x448u) == cult;
                    }
                }
            } else if (mode == 1) {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (ctry) {
                    HOT_INC(g_fast_native_trig_hits);
                    return *reinterpret_cast<const uintptr_t*>(ctry + 0xF30u) == cult;
                }
            } else {
                HOT_INC(g_fast_native_trig_hits);
                return false;
            }
        }
    }
    if (g_fn_orig_trig_culture) return g_fn_orig_trig_culture(trig, scope, a3, a4);
    auto* vtbl = *reinterpret_cast<void* const* const*>(trig);
    return reinterpret_cast<FnTrigEval>(vtbl[0x30 / 8])(trig, scope, a3, a4);
}

void* ResolveDirectTrigFn(uintptr_t vt, bool bypass_logic_detours = true) {
    if (g_cfg.fast_native_triggers && !g_cfg.verify_mode) {
        if (vt == g_vtbl_trig_is_year)      return reinterpret_cast<void*>(&FastTrig_IsYear_1D04660);
        if (vt == g_vtbl_trig_ai)           return reinterpret_cast<void*>(&FastTrig_Ai_1CF49E8);
        if (vt == g_vtbl_trig_is_at_war)    return reinterpret_cast<void*>(&FastTrig_IsAtWar_1D04248);
        if (vt == g_vtbl_trig_is_subj)      return reinterpret_cast<void*>(&FastTrig_IsSubject_1CF38E8);
        if (vt == g_vtbl_has_glob_flag)     return reinterpret_cast<void*>(&FastTrig_HasGlobalFlag_1CFC140);
        if (vt == g_vtbl_trig_relig_tol)    return reinterpret_cast<void*>(&FastTrig_ReligTol_1D18DC0);
        if (vt == g_vtbl_trig_is_capital)   return reinterpret_cast<void*>(&FastTrig_IsCapital_1CF8510);
        if (vt == g_vtbl_trig_is_city_raw)  return reinterpret_cast<void*>(&FastTrig_IsCityRaw_1CFC4C0);
        if (vt == g_vtbl_trig_is_colony)    return reinterpret_cast<void*>(&FastTrig_IsColony_1CFCA80);
        if (vt == g_vtbl_trig_prov958_bit6) return reinterpret_cast<void*>(&FastTrig_Prov958Bit6_1CFC900);
        if (vt == g_vtbl_trig_prov_bit3)    return reinterpret_cast<void*>(&FastTrig_ProvBit3_1CFCA00);
        if (vt == g_vtbl_trig_prov_ptr550)  return reinterpret_cast<void*>(&FastTrig_ProvPtr550_1D00280);
        if (vt == g_vtbl_trig_prov_ptr388)  return reinterpret_cast<void*>(&FastTrig_ProvPtr388_1CFC880);
        if (vt == g_vtbl_trig_has_building) return reinterpret_cast<void*>(&FastTrig_HasBuilding_1CF9D10);
        if (vt == g_vtbl_trig_prov_id)      return reinterpret_cast<void*>(&FastTrig_ProvId_1CF4CE8);
        if (vt == g_vtbl_trig_exists_tag)   return reinterpret_cast<void*>(&FastTrig_ExistsTag_1D07230);
        if (vt == g_vtbl_trig_inst_prog)    return reinterpret_cast<void*>(&FastTrig_InstProg_1D06AE0);
        if (vt == g_vtbl_trig_had_pflag)    return reinterpret_cast<void*>(&FastTrig_HadProvFlag_1CFC260);
        if (vt == g_vtbl_trig_area)         return reinterpret_cast<void*>(&FastTrig_Area_1CFB190);
        if (vt == g_vtbl_trig_num_of_cities) return reinterpret_cast<void*>(&FastTrig_NumOfCities_1D00FC8);
        if (vt == g_vtbl_trig_has_any_dis)   return reinterpret_cast<void*>(&FastTrig_HasAnyDis_1CF3068);
        if (vt == g_vtbl_trig_is_eoc)        return reinterpret_cast<void*>(&FastTrig_IsEoC_1CF1018);
        if (vt == g_vtbl_trig_current_age)   return reinterpret_cast<void*>(&FastTrig_CurrentAge_1D052E0);
        if (vt == g_vtbl_trig_continent)     return reinterpret_cast<void*>(&FastTrig_Continent_1CFB310);
        if (vt == g_vtbl_trig_gov_ref)      return reinterpret_cast<void*>(&FastTrig_GovReform_1D07830);
        if (vt == g_vtbl_trig_government)   return reinterpret_cast<void*>(&FastTrig_Government_1CFE7C0);
        if (vt == g_vtbl_trig_subj_of_type)  return reinterpret_cast<void*>(&FastTrig_SubjOfType_1D06860);
        if (vt == g_vtbl_trig_subj_of_type1) return reinterpret_cast<void*>(&FastTrig_SubjOfType1_1D069A0);
        if (vt == g_vtbl_trig_gov_attr)     return reinterpret_cast<void*>(&FastTrig_GovAttr_1D05760);
        if (vt == g_vtbl_trig_gov_flag)     return reinterpret_cast<void*>(&FastTrig_GovFlag_1CF3168);
        if (vt == g_vtbl_trig_overlord)     return reinterpret_cast<void*>(&FastTrig_OverlordB_1CF3AE8);
        if (vt == g_vtbl_trig_ctry_int)     return reinterpret_cast<void*>(&FastTrig_CtryInt_1D079F0);
        if (vt == g_vtbl_trig_prov_ptr)     return reinterpret_cast<void*>(&FastTrig_ProvPtr_1CF2668);
        if (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) {
            return reinterpret_cast<void*>(&FastTrig_NonSovSubjHolds_0BE8E10);
        }
        if (g_vtbl_trig_is_part_hre != 0u && vt == g_vtbl_trig_is_part_hre) {
            return reinterpret_cast<void*>(&FastTrig_IsPartOfHRE_0C67420);
        }
        if (g_vtbl_trig_is_home_owner_area != 0u && vt == g_vtbl_trig_is_home_owner_area) {
            return reinterpret_cast<void*>(&FastTrig_IsHomeOwnerArea_0C42C20);
        }
        if (g_vtbl_trig_culture_real != 0u && vt == g_vtbl_trig_culture_real) {
            return reinterpret_cast<void*>(&FastTrig_Culture_1D07A70);
        }
        if (g_vtbl_trig_is_neighbor != 0u && vt == g_vtbl_trig_is_neighbor) {
            return reinterpret_cast<void*>(&FastTrig_IsNeighborOf_Wrapper);
        }
        if (g_vtbl_trig_dynasty != 0u && vt == g_vtbl_trig_dynasty) {
            return reinterpret_cast<void*>(&DetourTrigDynasty);
        }
        if (bypass_logic_detours && g_cfg.bytecode_triggers && vt == g_vtbl_scope_switch) {
            return reinterpret_cast<void*>(&DetourScopeSwitchTrig);
        }
    }
    if (bypass_logic_detours) {
        if (g_cfg.fast_mod_triggers && !g_cfg.verify_mode) {
            if (vt == g_vtbl_has_prov_mod)  return reinterpret_cast<void*>(&DetourHasProvModTrig);
            if (vt == g_vtbl_has_ctry_mod)  return reinterpret_cast<void*>(&DetourHasCtryModTrig);
        }
        if (vt == g_vtbl_or && g_orig_or_trig)                   return reinterpret_cast<void*>(g_orig_or_trig);
        if (vt == g_vtbl_not && g_orig_not_trig)                 return reinterpret_cast<void*>(g_orig_not_trig);
        if (vt == g_vtbl_and_bool_wrap && g_orig_and_bool_wrap)  return reinterpret_cast<void*>(g_orig_and_bool_wrap);
        if (*reinterpret_cast<const uintptr_t*>(vt + 0x30) == g_fn_and_eval && g_orig_and_trig)
            return reinterpret_cast<void*>(g_orig_and_trig);
    }
    auto* vtbl = reinterpret_cast<void* const*>(vt);
    return vtbl[0x30 / 8];
}

bool IsPureCompoundVtbl(uintptr_t vtbl) {
    uintptr_t exec_fn = *reinterpret_cast<const uintptr_t*>(vtbl + 0x78);
    return exec_fn == reinterpret_cast<uintptr_t>(&DetourCompoundEffect) ||
           exec_fn == (g_eu4_base + eu4::kCompoundEffFnRva);
}

__forceinline bool IsAndTriggerVtbl(uintptr_t vtbl) {
    return *reinterpret_cast<const uintptr_t*>(vtbl + 0x30) == g_fn_and_eval;
}

constexpr size_t kBlockOpOverflowSoftCap = 56000u;
constexpr size_t kBlockOpHardCap         = 60000u;
constexpr uint32_t kBlockX64JitMaxOps    = 60000u;

struct TrigEmitStats {
    uint32_t pure_cnt = 0;
    uint32_t native_cnt = 0;
    bool     uses_vars = false;
    bool     has_native_trig = false;
};

void EmitTrigBranch(void* trig_void, bool jump_if_true, std::vector<MicroOp>& out_ops,
                    std::vector<size_t>& target_jumps, TrigEmitStats& st, int depth,
                    bool force_and_children = false) {
    if (!trig_void) return;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig_void);

    if (depth < 12 && out_ops.size() < kBlockOpOverflowSoftCap) {
        bool is_and  = force_and_children || IsAndTriggerVtbl(vt);
        bool is_or   = (!is_and && vt == g_vtbl_or);
        bool is_not  = (!is_and && !is_or && vt == g_vtbl_not);
        bool is_nand = false;

        if (!is_and && !is_or && !is_not && g_cfg.fast_native_triggers && vt == g_vtbl_and_bool_wrap) {
            auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
            uint8_t exp_b = tr[0xA0];
            if (exp_b == 1) {
                is_and = true;
                g_and_wrap_flattened.fetch_add(1, std::memory_order_relaxed);
                ++st.pure_cnt;
            } else if (exp_b == 0) {
                is_nand = true;
                g_and_wrap_flattened.fetch_add(1, std::memory_order_relaxed);
                ++st.pure_cnt;
            } else {
                if (!jump_if_true) {
                    MicroOp jmp{}; jmp.op = MOP_JMP;
                    target_jumps.push_back(out_ops.size());
                    out_ops.push_back(jmp);
                }
                g_and_wrap_flattened.fetch_add(1, std::memory_order_relaxed);
                ++st.pure_cnt;
                return;
            }
        }

        if (is_and || is_or || is_not || is_nand) {
            auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
            auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
            int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
            if (cnt >= 0 && cnt <= 256 && (cnt == 0 || arr != nullptr)) {
                g_logic_flattened_ops.fetch_add(1, std::memory_order_relaxed);
                if (is_and) {
                    if (!jump_if_true) {
                        for (int32_t i = 0; i < cnt; ++i) {
                            EmitTrigBranch(arr[i], false, out_ops, target_jumps, st, depth + 1);
                        }
                        return;
                    }
                    if (cnt == 0) {
                        MicroOp jmp{}; jmp.op = MOP_JMP;
                        target_jumps.push_back(out_ops.size());
                        out_ops.push_back(jmp);
                        return;
                    }
                    if (cnt == 1) {
                        EmitTrigBranch(arr[0], true, out_ops, target_jumps, st, depth + 1);
                        return;
                    }
                    std::vector<size_t> skip_jumps;
                    for (int32_t i = 0; i < cnt; ++i) {
                        EmitTrigBranch(arr[i], false, out_ops, skip_jumps, st, depth + 1);
                    }
                    MicroOp jmp{}; jmp.op = MOP_JMP;
                    target_jumps.push_back(out_ops.size());
                    out_ops.push_back(jmp);
                    uint16_t after_ip = static_cast<uint16_t>(out_ops.size());
                    for (size_t ji : skip_jumps) out_ops[ji].target_ip = after_ip;
                    return;
                } else if (is_nand) {

                    if (jump_if_true) {

                        for (int32_t i = 0; i < cnt; ++i) {
                            EmitTrigBranch(arr[i], false, out_ops, target_jumps, st, depth + 1);
                        }
                        return;
                    }

                    if (cnt == 0) {
                        MicroOp jmp{}; jmp.op = MOP_JMP;
                        target_jumps.push_back(out_ops.size());
                        out_ops.push_back(jmp);
                        return;
                    }
                    if (cnt == 1) {
                        EmitTrigBranch(arr[0], true, out_ops, target_jumps, st, depth + 1);
                        return;
                    }
                    std::vector<size_t> skip_jumps;
                    for (int32_t i = 0; i < cnt; ++i) {
                        EmitTrigBranch(arr[i], false, out_ops, skip_jumps, st, depth + 1);
                    }
                    MicroOp jmp{}; jmp.op = MOP_JMP;
                    target_jumps.push_back(out_ops.size());
                    out_ops.push_back(jmp);
                    uint16_t after_ip = static_cast<uint16_t>(out_ops.size());
                    for (size_t ji : skip_jumps) out_ops[ji].target_ip = after_ip;
                    return;
                } else if (is_or) {
                    if (jump_if_true) {
                        for (int32_t i = 0; i < cnt; ++i) {
                            EmitTrigBranch(arr[i], true, out_ops, target_jumps, st, depth + 1);
                        }
                        return;
                    }
                    if (cnt == 0) {
                        MicroOp jmp{}; jmp.op = MOP_JMP;
                        target_jumps.push_back(out_ops.size());
                        out_ops.push_back(jmp);
                        return;
                    }
                    if (cnt == 1) {
                        EmitTrigBranch(arr[0], false, out_ops, target_jumps, st, depth + 1);
                        return;
                    }
                    std::vector<size_t> pass_jumps;
                    for (int32_t i = 0; i < cnt; ++i) {
                        EmitTrigBranch(arr[i], true, out_ops, pass_jumps, st, depth + 1);
                    }
                    MicroOp jmp{}; jmp.op = MOP_JMP;
                    target_jumps.push_back(out_ops.size());
                    out_ops.push_back(jmp);
                    uint16_t after_ip = static_cast<uint16_t>(out_ops.size());
                    for (size_t ji : pass_jumps) out_ops[ji].target_ip = after_ip;
                    return;
                } else {

                    if (!jump_if_true) {
                        for (int32_t i = 0; i < cnt; ++i) {
                            EmitTrigBranch(arr[i], true, out_ops, target_jumps, st, depth + 1);
                        }
                        return;
                    }
                    if (cnt == 0) {
                        MicroOp jmp{}; jmp.op = MOP_JMP;
                        target_jumps.push_back(out_ops.size());
                        out_ops.push_back(jmp);
                        return;
                    }
                    if (cnt == 1) {
                        EmitTrigBranch(arr[0], false, out_ops, target_jumps, st, depth + 1);
                        return;
                    }
                    std::vector<size_t> skip_jumps;
                    for (int32_t i = 0; i < cnt; ++i) {
                        EmitTrigBranch(arr[i], true, out_ops, skip_jumps, st, depth + 1);
                    }
                    MicroOp jmp{}; jmp.op = MOP_JMP;
                    target_jumps.push_back(out_ops.size());
                    out_ops.push_back(jmp);
                    uint16_t after_ip = static_cast<uint16_t>(out_ops.size());
                    for (size_t ji : skip_jumps) out_ops[ji].target_ip = after_ip;
                    return;
                }
            }
        }
    }

    if (g_cfg.fast_native_triggers && vt == g_vtbl_trig_always) {
        bool val = (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(trig_void) + 0x68) != 0);
        if (val == jump_if_true) {
            MicroOp jmp{}; jmp.op = MOP_JMP;
            target_jumps.push_back(out_ops.size());
            out_ops.push_back(jmp);
        }
        ++st.pure_cnt;
        return;
    }

    uint8_t flg = jump_if_true ? MOP_FLAG_INVERT : 0u;
    if (g_cfg.fast_variables && (vt == g_vtbl_chk || vt == g_vtbl_iseq)) {
        auto* ct = reinterpret_cast<const uint8_t*>(trig_void);
        if ((*reinterpret_cast<const uint32_t*>(ct + 0x60) & 0x4000u) == 0) {
            uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ct + 0x68));
            bool has_rhs = (*reinterpret_cast<const uint64_t*>(ct + 0x98) != 0);
            uint16_t rhs_id = has_rhs ? InternAstString(reinterpret_cast<const eu4::MsvcString*>(ct + 0x88)) : 0;
            if (lhs_id != 0 && (!has_rhs || rhs_id != 0)) {
                MicroOp m{};
                m.flags = flg;
                m.lhs_id = lhs_id;
                m.rhs_id = rhs_id;
                m.imm = *reinterpret_cast<const int32_t*>(ct + 0xA8);
                if (vt == g_vtbl_chk) m.op = has_rhs ? MOP_JZ_CHECK_VAR : MOP_JZ_CHECK_IMM;
                else                  m.op = has_rhs ? MOP_JZ_ISEQ_VAR  : MOP_JZ_ISEQ_IMM;
                target_jumps.push_back(out_ops.size());
                out_ops.push_back(m);
                ++st.pure_cnt;
                st.uses_vars = true;
                return;
            }
        }
    } else if (g_cfg.simd_flags && (vt == g_vtbl_prov_flag || vt == g_vtbl_ctry_flag)) {
        auto* ft = reinterpret_cast<const uint8_t*>(trig_void);
        if (*reinterpret_cast<const uint64_t*>(ft + 0x80) == 0) {
            uint16_t fid = *reinterpret_cast<const uint16_t*>(ft + 0x68);
            if (fid != 0xFFFFu) {
                MicroOp m{};
                m.op = (vt == g_vtbl_prov_flag) ? MOP_JZ_PROV_FLAG : MOP_JZ_COUNTRY_FLAG;
                m.flags = flg;
                m.lhs_id = fid;
                target_jumps.push_back(out_ops.size());
                out_ops.push_back(m);
                ++st.pure_cnt;
                return;
            }
        }
    }
    if (g_cfg.fast_native_triggers && !g_cfg.verify_mode && !eu4_xray::IsDeepXRayEnabled() && IsBatchSafeTriggerVtbl(vt)) {
        if (vt == g_vtbl_trig_prov_id) {
            auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
            const uint32_t tflg = *reinterpret_cast<const uint32_t*>(tr + 0x60);
            const int32_t  tpid = *reinterpret_cast<const int32_t*>(tr + 0x68);
            if ((tflg & 0x4000u) == 0u && tpid > 0) {
                MicroOp m{};
                m.op        = MOP_JZ_MEM_I32_EQ;
                m.flags     = flg;
                m.lhs_id    = 0x28u;
                m.direct_fn = nullptr;
                m.imm       = tpid;
                target_jumps.push_back(out_ops.size());
                out_ops.push_back(m);
                ++st.pure_cnt;
                return;
            }
        }
        void* fast2 = nullptr;
        if      (vt == g_vtbl_trig_is_year)   fast2 = reinterpret_cast<void*>(&FastTrig2_IsYear);
        else if (vt == g_vtbl_trig_ai)        fast2 = reinterpret_cast<void*>(&FastTrig2_Ai);
        else if (vt == g_vtbl_trig_is_at_war) fast2 = reinterpret_cast<void*>(&FastTrig2_IsAtWar);
        else if (vt == g_vtbl_trig_is_subj)   fast2 = reinterpret_cast<void*>(&FastTrig2_IsSubject);
        else if (vt == g_vtbl_has_glob_flag)  fast2 = reinterpret_cast<void*>(&FastTrig2_HasGlobalFlag);
        else if (vt == g_vtbl_trig_ctry_int)  fast2 = reinterpret_cast<void*>(&FastTrig2_CtryInt);
        else if (vt == g_vtbl_trig_gov_ref)      fast2 = reinterpret_cast<void*>(&FastTrig2_HasReform);
        else if (vt == g_vtbl_trig_government)   fast2 = reinterpret_cast<void*>(&FastTrig2_Government);
        else if (vt == g_vtbl_trig_subj_of_type)  fast2 = reinterpret_cast<void*>(&FastTrig2_SubjOfType);
        else if (vt == g_vtbl_trig_subj_of_type1) fast2 = reinterpret_cast<void*>(&FastTrig2_SubjOfType1);
        else if (g_vtbl_trig_non_sov_subj_holds != 0u && vt == g_vtbl_trig_non_sov_subj_holds) {
            fast2 = reinterpret_cast<void*>(&FastTrig2_NonSovSubjHolds);
        }
        else if (g_vtbl_trig_is_neighbor != 0u && vt == g_vtbl_trig_is_neighbor) {
            fast2 = reinterpret_cast<void*>(&FastTrig2_IsNeighborOf);
        }
        else if (g_vtbl_trig_dynasty != 0u && vt == g_vtbl_trig_dynasty) {
            fast2 = reinterpret_cast<void*>(&FastTrig2_Dynasty);
        }
        if (fast2) {
            MicroOp m{};
            m.op         = MOP_JZ_DIRECT_BOOL2;
            m.flags      = flg;
            m.native_ptr = trig_void;
            m.direct_fn  = fast2;
            target_jumps.push_back(out_ops.size());
            out_ops.push_back(m);
            ++st.pure_cnt;
            return;
        }
    }
    MicroOp m{};
    m.op = MOP_JZ_NATIVE_TRIG;
    m.flags = flg;
    m.native_ptr = trig_void;
    m.direct_fn = ResolveDirectTrigFn(vt);
    target_jumps.push_back(out_ops.size());
    out_ops.push_back(m);
    ++st.native_cnt;
    if (!IsBatchSafeTriggerTree(trig_void, 0)) st.has_native_trig = true;
}

bool EmitIfEffectIR(void* if_void, std::vector<MicroOp>& out_ops,
                    uint32_t& pure_cnt, uint32_t& if_cnt, int depth) {
    if (out_ops.size() >= kBlockOpHardCap - 500u) return false;
    auto* ie = reinterpret_cast<const uint8_t*>(if_void);

    auto* lim_arr = *reinterpret_cast<void* const* const*>(ie + 0x40);
    int32_t lim_cnt = *reinterpret_cast<const int32_t*>(ie + 0x4C);
    if (lim_cnt < 0 || lim_cnt > 64 || (lim_cnt > 0 && !lim_arr)) return false;

    std::vector<size_t> fail_jumps;
    fail_jumps.reserve(static_cast<size_t>(lim_cnt) * 2 + 4);
    TrigEmitStats tst{};
    for (int32_t i = 0; i < lim_cnt; ++i) {
        EmitTrigBranch(lim_arr[i], false, out_ops, fail_jumps, tst, 0);
    }
    pure_cnt += tst.pure_cnt;

    auto* beg = *reinterpret_cast<void* const* const*>(ie + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ie + 0x18);
    ptrdiff_t body_cnt = end - beg;
    if (body_cnt < 0 || body_cnt > 4096) return false;
    for (ptrdiff_t i = 0; i < body_cnt; ++i) {
        if (!EmitEffectIR(beg[i], out_ops, pure_cnt, if_cnt, depth + 1)) return false;
    }

    void* next_else_if = *reinterpret_cast<void* const*>(ie + 0xF0);
    void* emb_else = const_cast<uint8_t*>(ie + 0xB8);
    bool has_else = false;
    if (next_else_if) {
        has_else = true;
    } else {
        auto* e_beg = *reinterpret_cast<void* const* const*>(ie + 0xB8 + 0x10);
        auto* e_end = *reinterpret_cast<void* const* const*>(ie + 0xB8 + 0x18);
        has_else = (e_end > e_beg);
    }

    size_t skip_else_jmp_idx = SIZE_MAX;
    if (has_else) {
        MicroOp jmp{};
        jmp.op = MOP_JMP;
        skip_else_jmp_idx = out_ops.size();
        out_ops.push_back(jmp);
    }

    uint16_t else_start_ip = static_cast<uint16_t>(out_ops.size());
    for (size_t ji : fail_jumps) {
        out_ops[ji].target_ip = else_start_ip;
    }

    if (has_else) {
        void* else_obj = next_else_if ? next_else_if : emb_else;
        if (!EmitEffectIR(else_obj, out_ops, pure_cnt, if_cnt, depth + 1)) return false;
        out_ops[skip_else_jmp_idx].target_ip = static_cast<uint16_t>(out_ops.size());
    }

    ++if_cnt;
    return true;
}

thread_local int t_emit_while_depth = 0;

bool EmitWhileEffectIR(void* while_void, std::vector<MicroOp>& out_ops,
                       uint32_t& pure_cnt, uint32_t& if_cnt, int depth) {
    if (t_emit_while_depth > 0 || out_ops.size() >= kBlockOpOverflowSoftCap) return false;
    auto* we = reinterpret_cast<const uint8_t*>(while_void);

    auto* lim_arr = *reinterpret_cast<void* const* const*>(we + 0x40);
    int32_t lim_cnt = *reinterpret_cast<const int32_t*>(we + 0x4C);
    if (lim_cnt <= 0 || lim_cnt > 32 || !lim_arr) return false;

    auto* beg = *reinterpret_cast<void* const* const*>(we + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(we + 0x18);
    ptrdiff_t body_cnt = end - beg;
    if (body_cnt <= 0 || body_cnt > 256) return false;

    MicroOp init_op{};
    init_op.op  = MOP_LOOP_INIT;
    init_op.imm = 100000;
    out_ops.push_back(init_op);

    uint16_t loop_head = static_cast<uint16_t>(out_ops.size());
    std::vector<size_t> fail_jumps;
    fail_jumps.reserve(static_cast<size_t>(lim_cnt) * 2 + 4);
    TrigEmitStats tst{};
    for (int32_t i = 0; i < lim_cnt; ++i) {
        EmitTrigBranch(lim_arr[i], false, out_ops, fail_jumps, tst, 0);
    }
    if (tst.pure_cnt == 0) return false;

    uint32_t body_pure_before = pure_cnt;
    ++t_emit_while_depth;
    bool body_ok = true;
    for (ptrdiff_t i = 0; i < body_cnt; ++i) {
        if (!EmitEffectIR(beg[i], out_ops, pure_cnt, if_cnt, depth + 1)) {
            body_ok = false;
            break;
        }
    }
    --t_emit_while_depth;
    if (!body_ok || pure_cnt == body_pure_before) return false;

    MicroOp back_op{};
    back_op.op        = MOP_LOOP_DEC_JNZ;
    back_op.target_ip = loop_head;
    out_ops.push_back(back_op);

    uint16_t loop_exit = static_cast<uint16_t>(out_ops.size());
    for (size_t ji : fail_jumps) {
        out_ops[ji].target_ip = loop_exit;
    }

    pure_cnt += tst.pure_cnt;
    ++if_cnt;
    return true;
}

bool EmitEffectIR(void* child_void, std::vector<MicroOp>& out_ops,
                  uint32_t& pure_cnt, uint32_t& if_cnt, int depth) {
    if (!child_void) return true;
    if (out_ops.size() >= kBlockOpHardCap) return false;
    // Overflow fallback at soft cap (56K ops) — emit MOP_NATIVE_CHILD for remaining
    // subtree instead of aborting the entire block to blk = nullptr (eliminates L5_UNCOMPILED)!
    if (out_ops.size() >= kBlockOpOverflowSoftCap) {
        MicroOp mop{};
        mop.op = MOP_NATIVE_CHILD;
        mop.native_ptr = child_void;
        out_ops.push_back(mop);
        return true;
    }
    uintptr_t vtbl = *reinterpret_cast<const uintptr_t*>(child_void);

    if (depth < 32 && IsPureCompoundVtbl(vtbl)) {
        auto* ce = reinterpret_cast<const uint8_t*>(child_void);
        auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
        auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
        ptrdiff_t cnt = end - beg;
        if (cnt >= 0 && cnt <= 4096) {
            for (ptrdiff_t i = 0; i < cnt; ++i) {
                if (!EmitEffectIR(beg[i], out_ops, pure_cnt, if_cnt, depth + 1)) return false;
            }
            return true;
        }
    }

    if (depth < 32 && vtbl == g_vtbl_if) {
        size_t save_sz = out_ops.size();
        uint32_t save_pure = pure_cnt;
        uint32_t save_if = if_cnt;
        if (EmitIfEffectIR(child_void, out_ops, pure_cnt, if_cnt, depth + 1)) {
            return true;
        }

        out_ops.resize(save_sz);
        pure_cnt = save_pure;
        if_cnt = save_if;
    }

    if (depth < 32 && vtbl == g_vtbl_while && g_cfg.fast_while_loop && t_emit_while_depth == 0) {
        size_t save_sz = out_ops.size();
        uint32_t save_pure = pure_cnt;
        uint32_t save_if = if_cnt;
        if (EmitWhileEffectIR(child_void, out_ops, pure_cnt, if_cnt, depth + 1)) {
            return true;
        }
        out_ops.resize(save_sz);
        pure_cnt = save_pure;
        if_cnt = save_if;
    }

    if (vtbl == g_vtbl_sqrt) {
        auto* eff = reinterpret_cast<const uint8_t*>(child_void);
        uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(eff + 0x38));
        if (lhs_id != 0) {
            MicroOp mop{};
            mop.op = MOP_SQRT;
            mop.lhs_id = lhs_id;
            out_ops.push_back(mop);
            ++pure_cnt;
            return true;
        }
    }

    int op_kind = -1;
    if (vtbl == g_vtbl_set)        op_kind = 0;
    else if (vtbl == g_vtbl_chg)   op_kind = 1;
    else if (vtbl == g_vtbl_sub)   op_kind = 2;
    else if (vtbl == g_vtbl_mul)   op_kind = 3;
    else if (vtbl == g_vtbl_div)   op_kind = 4;
    else if (vtbl == g_vtbl_round) op_kind = 5;
    else if (vtbl == g_vtbl_mod)   op_kind = 6;

    if (op_kind >= 0) {
        auto* eff = reinterpret_cast<const uint8_t*>(child_void);
        uint32_t flags = *reinterpret_cast<const uint32_t*>(eff + 0x2C);
        if ((flags & 0x400u) == 0) {
            uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(eff + 0x38));
            if (lhs_id != 0) {
                bool has_rhs_var = (*reinterpret_cast<const uint64_t*>(eff + 0x68) != 0);
                if (!(op_kind == 5 && has_rhs_var)) {
                    uint16_t rhs_id = has_rhs_var ? InternAstString(reinterpret_cast<const eu4::MsvcString*>(eff + 0x58)) : 0;
                    if (!has_rhs_var || rhs_id != 0) {
                        MicroOp mop{};
                        mop.lhs_id = lhs_id;
                        mop.rhs_id = rhs_id;
                        mop.imm = *reinterpret_cast<const int32_t*>(eff + 0x78);
                        mop.div_fallback_eff = (op_kind == 4) ? child_void : nullptr;
                        static constexpr MicroOpCode kImmMap[7] = {
                            MOP_SET_IMM, MOP_ADD_IMM, MOP_SUB_IMM, MOP_MUL_IMM, MOP_DIV_IMM, MOP_ROUND_IMM, MOP_MOD_IMM
                        };
                        static constexpr MicroOpCode kVarMap[7] = {
                            MOP_SET_VAR, MOP_ADD_VAR, MOP_SUB_VAR, MOP_MUL_VAR, MOP_DIV_VAR, MOP_ROUND_IMM, MOP_MOD_VAR
                        };
                        mop.op = has_rhs_var ? kVarMap[op_kind] : kImmMap[op_kind];
                        out_ops.push_back(mop);
                        ++pure_cnt;
                        return true;
                    }
                }
            }
        }
    }

    MicroOp mop{};
    mop.op = MOP_NATIVE_CHILD;
    mop.native_ptr = child_void;
    out_ops.push_back(mop);
    return true;
}

static bool HasWorkerSafeNativeChild(const std::vector<MicroOp>& ops) noexcept {
    for (const MicroOp& m : ops) {
        if (m.op != MOP_NATIVE_CHILD || !m.native_ptr) continue;
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(m.native_ptr);
        if (vt == g_vtbl_set_prov_flag || vt == g_vtbl_clr_prov_flag ||
            vt == g_vtbl_add_prov_mod || vt == g_vtbl_rem_prov_mod ||
            vt == g_vtbl_export_var ||
            vt == g_vtbl_set || vt == g_vtbl_chg || vt == g_vtbl_sub ||
            vt == g_vtbl_mul || vt == g_vtbl_div || vt == g_vtbl_round ||
            vt == g_vtbl_mod || vt == g_vtbl_scope_switch_eff ||
            vt == g_vtbl_trig_switch) {
            return true;
        }
    }
    return false;
}

CompiledTrigger* GetOrCompileTrigger(void* trig_void, bool allow_native_only = false, bool force_and_children = false);
bool EvalCompiledTrigger(CompiledTrigger* ct, void* scope);

BlockCacheSlot* LookupOrCompileBlockSlot(void* eff_void, bool is_if_root, bool allow_single_op = false) {
    uintptr_t k = reinterpret_cast<uintptr_t>(eff_void);
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 17)) & kBlockCacheMask;
    for (uint32_t probe = 0; probe < 16; ++probe) {
        BlockCacheSlot& slot = g_block_cache[(idx + probe) & kBlockCacheMask];
        uintptr_t cur = slot.key.load(std::memory_order_acquire);
        if (cur == k) return &slot;
        if (cur == 0) {
            std::vector<MicroOp> ops;
            uint32_t pure_cnt = 0;
            uint32_t if_cnt = 0;
            bool ok = false;

            if (is_if_root) {
                ops.reserve(32);
                ok = EmitIfEffectIR(eff_void, ops, pure_cnt, if_cnt, 0);
            } else {
                auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
                auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
                auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
                ptrdiff_t cnt = end - beg;
                if (cnt > 0 && cnt <= 4096) {
                    ops.reserve(static_cast<size_t>(cnt));
                    ok = true;
                    for (ptrdiff_t i = 0; i < cnt; ++i) {
                        if (!EmitEffectIR(beg[i], ops, pure_cnt, if_cnt, 0)) {
                            ok = false;
                            break;
                        }
                    }
                }
            }

            CompiledBlock* blk = nullptr;
            CompiledTrigger* if_lim = nullptr;
            void* if_else_obj = nullptr;
            uint8_t kind = 0;
            uint8_t has_else = 0;

            const bool meet_min_ops = (pure_cnt >= 2u) ||
                                      (allow_single_op && (pure_cnt >= 1u || HasWorkerSafeNativeChild(ops)));
            if (ok && meet_min_ops && !ops.empty() && ops.size() <= kBlockOpHardCap) {
                size_t bytes = sizeof(CompiledBlock) + (ops.size() > 1 ? (ops.size() - 1) * sizeof(MicroOp) : 0);
                blk = reinterpret_cast<CompiledBlock*>(g_jit_pool.Alloc(bytes, 16));
                if (blk) {
                    blk->count = static_cast<uint32_t>(ops.size());
                    blk->pure_var_ops = pure_cnt;
                    blk->if_branches = if_cnt;
                    blk->exec_count.store(0, std::memory_order_relaxed);
                    blk->jit_state.store(0, std::memory_order_relaxed);
                    blk->jit_fn.store(nullptr, std::memory_order_relaxed);
                    memcpy(blk->ops, ops.data(), ops.size() * sizeof(MicroOp));
                    g_bytecode_blocks_compiled.fetch_add(1, std::memory_order_relaxed);
                    if (if_cnt) g_if_branches_compiled.fetch_add(if_cnt, std::memory_order_relaxed);
                    kind = 1;
                }
            } else if (is_if_root && g_cfg.bytecode_triggers) {

                auto* ie = reinterpret_cast<const uint8_t*>(eff_void);
                void* next_else_if = *reinterpret_cast<void* const*>(ie + 0xF0);
                if (next_else_if) {
                    has_else = 1;
                    if_else_obj = next_else_if;
                } else {
                    auto* e_beg = *reinterpret_cast<void* const* const*>(ie + 0xB8 + 0x10);
                    auto* e_end = *reinterpret_cast<void* const* const*>(ie + 0xB8 + 0x18);
                    if (e_end > e_beg) {
                        has_else = 1;
                        if_else_obj = const_cast<uint8_t*>(ie + 0xB8);
                    }
                }
                int32_t lim_cnt = *reinterpret_cast<const int32_t*>(ie + 0x4C);
                if (lim_cnt > 0) {
                    if_lim = GetOrCompileTrigger(const_cast<uint8_t*>(ie + 0x38), true, false);
                }
                if (lim_cnt == 0 || if_lim != nullptr) {
                    kind = 2;
                }
            }

            uintptr_t expected = 0;
            if (slot.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                slot.block = blk;
                slot.if_limit_trig = if_lim;
                slot.if_else_obj = if_else_obj;
                slot.kind = kind;
                slot.has_else = has_else;
                slot.key.store(k, std::memory_order_release);
                return &slot;
            }
            if (expected == k) return &slot;
            if (expected == 1) {
                while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
                if (slot.key.load(std::memory_order_acquire) == k) return &slot;
            }
        } else if (cur == 1) {
            while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            if (slot.key.load(std::memory_order_acquire) == k) return &slot;
        }
    }
    return nullptr;
}

CompiledBlock* GetOrCompileBlock(void* eff_void, bool is_if_root, bool allow_single_op = false) {
    BlockCacheSlot* slot = LookupOrCompileBlockSlot(eff_void, is_if_root, allow_single_op);
    return (slot && slot->kind == 1) ? slot->block : nullptr;
}

void ExecuteBlockVmDirect(const CompiledBlock* blk, FlatTable* dst_tbl, FlatTable* rd_tbl, void* scope, uint64_t arg3) {
    const uint32_t n = blk->count;
    const MicroOp* ops = blk->ops;
    uint32_t ip = 0;
    uint32_t loop_counter = 0;
    while (ip < n) {
        const MicroOp& m = ops[ip++];
        switch (m.op) {
            case MOP_SET_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, m.imm);
                break;
            case MOP_SET_VAR:
                FlatSetNoImport(dst_tbl, m.lhs_id, rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0);
                break;
            case MOP_ADD_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedAdd(FlatGetNoImport(dst_tbl, m.lhs_id), m.imm));
                break;
            case MOP_ADD_VAR:
                FlatSetNoImport(dst_tbl, m.lhs_id,
                    eu4::FixedAdd(FlatGetNoImport(dst_tbl, m.lhs_id), rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                break;
            case MOP_SUB_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedSub(FlatGetNoImport(dst_tbl, m.lhs_id), m.imm));
                break;
            case MOP_SUB_VAR:
                FlatSetNoImport(dst_tbl, m.lhs_id,
                    eu4::FixedSub(FlatGetNoImport(dst_tbl, m.lhs_id), rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                break;
            case MOP_MUL_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedMul(FlatGetNoImport(dst_tbl, m.lhs_id), m.imm));
                break;
            case MOP_MUL_VAR:
                FlatSetNoImport(dst_tbl, m.lhs_id,
                    eu4::FixedMul(FlatGetNoImport(dst_tbl, m.lhs_id), rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                break;
            case MOP_DIV_IMM: {
                int32_t d = (m.imm == 0) ? 1 : m.imm;
                if (m.imm == 0) g_div0_fast_cnt.fetch_add(1u, std::memory_order_relaxed);
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedDiv(FlatGetNoImport(dst_tbl, m.lhs_id), d));
                break;
            }
            case MOP_DIV_VAR: {
                int32_t rhs = rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0;
                if (rhs == 0) {
                    rhs = 1;
                    g_div0_fast_cnt.fetch_add(1u, std::memory_order_relaxed);
                }
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedDiv(FlatGetNoImport(dst_tbl, m.lhs_id), rhs));
                break;
            }
            case MOP_SQRT:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedSqrt(FlatGetNoImport(dst_tbl, m.lhs_id)));
                break;
            case MOP_LOOP_INIT:
                loop_counter = static_cast<uint32_t>(m.imm);
                break;
            case MOP_LOOP_DEC_JNZ:
                if (loop_counter > 0 && --loop_counter != 0) ip = m.target_ip;
                break;
            case MOP_NATIVE_CHILD:
                JitNativeChildCb(m.native_ptr, scope, arg3, dst_tbl, rd_tbl);
                break;
            case MOP_JZ_CHECK_IMM: {
                bool cond = ((rd_tbl ? FlatGetNoImport(rd_tbl, m.lhs_id) : 0) >= m.imm);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_CHECK_VAR: {
                bool cond = ((rd_tbl ? FlatGetNoImport(rd_tbl, m.lhs_id) : 0) >= (rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_ISEQ_IMM: {
                bool cond = ((rd_tbl ? FlatGetNoImport(rd_tbl, m.lhs_id) : 0) == m.imm);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_ISEQ_VAR: {
                bool cond = ((rd_tbl ? FlatGetNoImport(rd_tbl, m.lhs_id) : 0) == (rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_PROV_FLAG: {
                bool cond = JitProvFlagCb(scope, m.lhs_id);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_COUNTRY_FLAG: {
                bool cond = JitCountryFlagCb(scope, m.lhs_id);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_NATIVE_TRIG: {
                bool cond = JitNativeTrigCb(m.native_ptr, scope, m.direct_fn);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_DIRECT_BOOL2: {
                using FnBool2 = bool(__fastcall*)(void*, void*);
                bool cond = reinterpret_cast<FnBool2>(m.direct_fn)(m.native_ptr, scope);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JZ_MEM_I32_EQ:
            case MOP_JZ_MEM_I32_GE: {
                const uint8_t* base_p = reinterpret_cast<const uint8_t*>(m.direct_fn ? m.direct_fn : scope);
                const int32_t v = *reinterpret_cast<const int32_t*>(base_p + m.lhs_id);
                const bool cond = (m.op == MOP_JZ_MEM_I32_EQ) ? (v == m.imm) : (v >= m.imm);
                if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) ip = m.target_ip;
                break;
            }
            case MOP_JMP:
                ip = m.target_ip;
                break;
            case MOP_ROUND_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedRound(FlatGetNoImport(dst_tbl, m.lhs_id), m.imm));
                break;
            case MOP_MOD_IMM:
                FlatSetNoImport(dst_tbl, m.lhs_id, eu4::FixedMod(FlatGetNoImport(dst_tbl, m.lhs_id), m.imm));
                break;
            case MOP_MOD_VAR:
                FlatSetNoImport(dst_tbl, m.lhs_id,
                    eu4::FixedMod(FlatGetNoImport(dst_tbl, m.lhs_id), rd_tbl ? FlatGetNoImport(rd_tbl, m.rhs_id) : 0));
                break;
        }
    }
}

bool RunCompiledBlock(CompiledBlock* blk, void* scope, uint64_t arg3) {
    void* dst_cv = nullptr;
    FlatTable* dst_tbl = ResolveTargetScope(scope, dst_cv);
    if (!dst_tbl || !dst_cv) return false;
    // never let compiled/JIT blocks write directly to shared country FlatTables
    // from parallel workers; fall back to AST child dispatch so mutations defer cleanly to t_par_ctry_collector.
    if (t_in_parallel_worker && t_par_ctry_collector != nullptr && !IsProvinceFlatTable(dst_tbl)) {
        return false;
    }

    void* rd_cv = nullptr;
    FlatTable* rd_tbl = ResolveReadScope(scope, rd_cv);
    EnsureImported(dst_tbl, dst_cv);
    if (rd_tbl && rd_cv && rd_tbl != dst_tbl) {
        EnsureImported(rd_tbl, rd_cv);
    }

    HOT_ADD(g_bytecode_ops_executed, blk->pure_var_ops);

    JitBlockFn jfn = blk->jit_fn.load(std::memory_order_acquire);
    if (jfn) {
        HOT_INC(g_jit_exec_calls);
        if (eu4_xray::IsDeepXRayEnabled()) {
            eu4_xray::OnBlockEnter();
            uint64_t t0 = __rdtsc();
            jfn(dst_tbl, rd_tbl, scope, arg3, &g_jit_runtime);
            eu4_xray::OnBlockExit(__rdtsc() - t0, true);
        } else {
            jfn(dst_tbl, rd_tbl, scope, arg3, &g_jit_runtime);
        }
        if (!IsProvinceFlatTable(dst_tbl) && !t_in_parallel_worker) {
            g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
            NoteCountryVarMutated(dst_tbl);
        }
        if (eu4_simcache::IsInAiForeignMinister()) {
            eu4_simcache::BumpDiploMemoEpoch();
        }
        return true;
    }

    if (g_cfg.x64_jit && !t_in_parallel_worker && blk->pure_var_ops >= 2 && blk->count <= kBlockX64JitMaxOps) {
        uint32_t ec = blk->exec_count.fetch_add(1, std::memory_order_relaxed) + 1;
        uint32_t thresh = (blk->count >= 1024u) ? 2u : ((blk->pure_var_ops >= 3) ? 16u : 64u);
        if (ec == thresh) {
            uint8_t expected = 0;
            if (blk->jit_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                const auto tier = (blk->count >= 16u && blk->count <= 16384u)
                                      ? ckit::jit::BlockOptTier::SsaGvnLinearScan
                                      : ckit::jit::BlockOptTier::MiniSsa;
                JitBlockFn compiled = ckit::jit::CompileBlockToX64Ex(blk->ops, blk->count, false, tier);
                blk->jit_fn.store(compiled, std::memory_order_release);
                blk->jit_state.store(2, std::memory_order_release);
                if (compiled) {
                    HOT_INC(g_jit_exec_calls);
                    if (eu4_xray::IsDeepXRayEnabled()) {
                        eu4_xray::OnBlockEnter();
                        uint64_t t0 = __rdtsc();
                        compiled(dst_tbl, rd_tbl, scope, arg3, &g_jit_runtime);
                        eu4_xray::OnBlockExit(__rdtsc() - t0, true);
                    } else {
                        compiled(dst_tbl, rd_tbl, scope, arg3, &g_jit_runtime);
                    }
                    if (!IsProvinceFlatTable(dst_tbl)) {
                        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
                        NoteCountryVarMutated(dst_tbl);
                    }
                    if (eu4_simcache::IsInAiForeignMinister()) {
                        eu4_simcache::BumpDiploMemoEpoch();
                    }
                    return true;
                }
            }
        }
    }
    g_vm_tier0_calls.fetch_add(1u, std::memory_order_relaxed);

    const bool xr_vm = eu4_xray::IsDeepXRayEnabled();
    if (xr_vm) eu4_xray::OnBlockEnter();
    uint64_t vm_t0 = xr_vm ? __rdtsc() : 0;
    ExecuteBlockVmDirect(blk, dst_tbl, rd_tbl, scope, arg3);
    if (xr_vm) eu4_xray::OnBlockExit(__rdtsc() - vm_t0, false);
    if (!IsProvinceFlatTable(dst_tbl) && !t_in_parallel_worker) {
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        NoteCountryVarMutated(dst_tbl);
    }
    if (eu4_simcache::IsInAiForeignMinister()) {
        eu4_simcache::BumpDiploMemoEpoch();
    }
    return true;
}

void __fastcall DetourCompoundEffect(void* eff, void* scope, uint64_t a3, uint64_t a4) {
    eu4_xray::NoteSimThread();
    if (!g_cfg.bytecode_effects || g_cfg.verify_mode || !eff || !scope ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("compound_bypass", 0);
        g_orig_compound_eff(eff, scope, a3, a4);
        return;
    }

    auto* ce = reinterpret_cast<const uint8_t*>(eff);
    auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
    if (beg == end) return;

    BlockCacheSlot* slot = LookupOrCompileBlockSlot(eff, false);
    if (slot && slot->kind == 1 && slot->block && slot->block->pure_var_ops >= 2u) {
        EstateBatchGuard guard;
        if (RunCompiledBlock(slot->block, scope, a3)) return;
    }

    const bool xr = eu4_xray::IsDeepXRayEnabled();
    const bool batch_enabled = (g_cfg.estate_batch || g_cfg.prov_mod_opt || g_cfg.country_mod_opt);

    // Only bypass EstateBatchGuard when batch coalescing is disabled; otherwise top-level
    // compound effects must raise t_estate_batch_depth so estate/modifier recalcs coalesce.
    if (!xr && !batch_enabled && !HasAnyDirtyBatch() && t_estate_batch_depth == 0) {
        g_orig_compound_eff(eff, scope, a3, a4);
        return;
    }

    EstateBatchGuard guard;
    if (!beg || end < beg) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("compound_empty", 0);
        g_orig_compound_eff(eff, scope, a3, a4);
        return;
    }
    for (auto* p = beg; p < end; ++p) {
        void* ch = *p;
        if (!ch) continue;
        auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
        uintptr_t vtbl_rva = reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base;
        if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
            FlushDirtyEstatesInternal("compound_fbk_child", vtbl_rva);
        }
        uint64_t t0 = xr ? __rdtsc() : 0;
        auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
        fn(ch, scope, a3, a4);
        if (t0) eu4_xray::RecordFallbackChild(vtbl_rva, __rdtsc() - t0);
    }
}

void __fastcall DetourIfEffect(void* eff, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.bytecode_effects || g_cfg.verify_mode || !eff || !scope ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("if_bypass", 0);
        g_orig_if_eff(eff, scope, a3, a4);
        return;
    }
    BlockCacheSlot* slot = LookupOrCompileBlockSlot(eff, true);
    if (slot) {
        if (slot->kind == 1 && slot->block) {
            EstateBatchGuard guard;
            if (RunCompiledBlock(slot->block, scope, a3)) return;
        } else if (slot->kind == 2) {

            bool cond = slot->if_limit_trig ? EvalCompiledTrigger(slot->if_limit_trig, scope) : true;
            if (!cond) {
                if (!slot->has_else) {
                    HOT_INC(g_fast_if_early_false);
                    return;
                }
                void* eo = slot->if_else_obj;
                auto* vtbl = *reinterpret_cast<void* const* const*>(eo);
                auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
                fn(eo, scope, a3, a4);
                return;
            }

            const bool batch_enabled = (g_cfg.estate_batch || g_cfg.prov_mod_opt || g_cfg.country_mod_opt);
            if (!batch_enabled && !HasAnyDirtyBatch() && t_estate_batch_depth == 0) {
                g_orig_compound_eff(eff, scope, a3, a4);
                return;
            }
            EstateBatchGuard guard;
            auto* ce = reinterpret_cast<const uint8_t*>(eff);
            auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
            auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
            for (auto* p = beg; p < end; ++p) {
                void* ch = *p;
                if (!ch) continue;
                auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
                if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
                    FlushDirtyEstatesInternal("fast_if_then", reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base);
                }
                auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
                fn(ch, scope, a3, a4);
            }
            return;
        }
    }

    EstateBatchGuard guard;
    if (HasAnyDirtyBatch()) {
        uintptr_t lim_vt = 0;
        auto* ie = reinterpret_cast<const uint8_t*>(eff);
        auto* lim_arr = *reinterpret_cast<void* const* const*>(ie + 0x40);
        int32_t lim_cnt = *reinterpret_cast<const int32_t*>(ie + 0x4C);
        if (lim_cnt > 0 && lim_arr && lim_arr[0]) {
            lim_vt = *reinterpret_cast<const uintptr_t*>(lim_arr[0]) - g_eu4_base;
        }
        FlushDirtyEstatesInternal("if_uncompiled", lim_vt);
    }
    uint64_t t0 = eu4_xray::IsDeepXRayEnabled() ? __rdtsc() : 0;
    g_orig_if_eff(eff, scope, a3, a4);
    if (t0) eu4_xray::RecordFallbackChild(eu4::RVA_Vtbl_IfEff, __rdtsc() - t0);
}

CompiledTrigger* GetOrCompileTrigger(void* trig_void, bool allow_native_only, bool force_and_children) {
    uintptr_t k = reinterpret_cast<uintptr_t>(trig_void) | (force_and_children ? 2ULL : 0ULL);
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 18)) & kTrigCacheMask;
    for (uint32_t probe = 0; probe < 16; ++probe) {
        TrigCacheSlot& slot = g_trig_cache[(idx + probe) & kTrigCacheMask];
        uintptr_t cur = slot.key.load(std::memory_order_acquire);
        if (cur == k) return slot.trig;
        if (cur == 0) {
            std::vector<MicroOp> ops;
            ops.reserve(16);
            std::vector<size_t> fail_jumps;
            fail_jumps.reserve(16);
            TrigEmitStats tst{};

            EmitTrigBranch(trig_void, false, ops, fail_jumps, tst, 0, force_and_children);

            bool self_ref = (ops.size() == 1 && ops[0].op == MOP_JZ_NATIVE_TRIG && ops[0].native_ptr == trig_void);
            CompiledTrigger* ct_out = nullptr;
            bool should_compile = !self_ref && ((tst.pure_cnt >= 1) ||
                                  ((allow_native_only || g_cfg.fast_native_triggers) && tst.native_cnt >= 1));
            if (should_compile && ops.size() <= 1024) {
                uint8_t const_res = 0;
                if (ops.empty()) {
                    const_res = 2;
                } else if (ops[0].op == MOP_JMP && !fail_jumps.empty() && fail_jumps[0] == 0) {
                    const_res = 1;
                }
                uint16_t fail_ip = static_cast<uint16_t>(ops.size() + 1);
                for (size_t ji : fail_jumps) {
                    ops[ji].target_ip = fail_ip;
                }
                size_t bytes = sizeof(CompiledTrigger) + (ops.size() > 1 ? (ops.size() - 1) * sizeof(MicroOp) : 0);
                ct_out = reinterpret_cast<CompiledTrigger*>(g_jit_pool.Alloc(bytes, 16));
                if (ct_out) {
                    ct_out->count = static_cast<uint32_t>(ops.size());
                    ct_out->fused_ops = tst.pure_cnt + tst.native_cnt;
                    ct_out->uses_vars = tst.uses_vars ? 1u : 0u;
                    ct_out->has_native_trig = tst.has_native_trig ? 1u : 0u;
                    ct_out->const_result = const_res;
                    ct_out->pad_ = 0;
                    ct_out->exec_count.store(0, std::memory_order_relaxed);
                    ct_out->jit_state.store(0, std::memory_order_relaxed);
                    ct_out->jit_fn.store(nullptr, std::memory_order_relaxed);
                    if (!ops.empty()) {
                        memcpy(ct_out->ops, ops.data(), ops.size() * sizeof(MicroOp));
                    }
                    g_trigs_compiled.fetch_add(1, std::memory_order_relaxed);
                }
            }

            uintptr_t expected = 0;
            if (slot.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                slot.trig = ct_out;
                slot.key.store(k, std::memory_order_release);
                return ct_out;
            }
            if (expected == k) return slot.trig;
            if (expected == 1) {
                while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
                if (slot.key.load(std::memory_order_acquire) == k) return slot.trig;
            }
        } else if (cur == 1) {
            while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            if (slot.key.load(std::memory_order_acquire) == k) return slot.trig;
        }
    }
    return nullptr;
}

CompiledTrigger* CompileTriggerChildren(void* const* children, int32_t cnt) {
    if (!children || cnt <= 0 || cnt > 256) return nullptr;
    std::vector<MicroOp> ops;
    ops.reserve(static_cast<size_t>(cnt) * 2u + 4u);
    std::vector<size_t> fail_jumps;
    fail_jumps.reserve(static_cast<size_t>(cnt) * 2u + 4u);
    TrigEmitStats tst{};
    for (int32_t i = 0; i < cnt; ++i) {
        EmitTrigBranch(children[i], false, ops, fail_jumps, tst, 0, false);
    }
    if (ops.size() > 1024u) return nullptr;
    uint8_t const_res = 0u;
    if (ops.empty()) {
        const_res = 2u;
    } else if (ops[0].op == MOP_JMP && !fail_jumps.empty() && fail_jumps[0] == 0u) {
        const_res = 1u;
    }
    const uint16_t fail_ip = static_cast<uint16_t>(ops.size() + 1u);
    for (size_t ji : fail_jumps) {
        ops[ji].target_ip = fail_ip;
    }
    const size_t bytes = sizeof(CompiledTrigger) + (ops.size() > 1u ? (ops.size() - 1u) * sizeof(MicroOp) : 0u);
    auto* ct_out = reinterpret_cast<CompiledTrigger*>(g_jit_pool.Alloc(bytes, 16));
    if (!ct_out) return nullptr;
    ct_out->count = static_cast<uint32_t>(ops.size());
    ct_out->fused_ops = tst.pure_cnt + tst.native_cnt;
    ct_out->uses_vars = tst.uses_vars ? 1u : 0u;
    ct_out->has_native_trig = tst.has_native_trig ? 1u : 0u;
    ct_out->const_result = const_res;
    ct_out->pad_ = 0u;
    ct_out->exec_count.store(0u, std::memory_order_relaxed);
    ct_out->jit_state.store(0u, std::memory_order_relaxed);
    ct_out->jit_fn.store(nullptr, std::memory_order_relaxed);
    if (!ops.empty()) {
        memcpy(ct_out->ops, ops.data(), ops.size() * sizeof(MicroOp));
    }
    g_trigs_compiled.fetch_add(1u, std::memory_order_relaxed);
    return ct_out;
}

bool EvalCompiledTrigger(CompiledTrigger* ct, void* scope) {

    if (ct->const_result != 0) {
        return (ct->const_result == 2);
    }

    if (ct->has_native_trig && HasAnyDirtyBatch()) {
        FlushDirtyEstatesInternal("trig_pre_barrier", 0);
    }

    FlatTable* tbl = nullptr;
    if (ct->uses_vars) {
        void* cv = nullptr;
        tbl = ResolveReadScope(scope, cv);
        if (tbl && cv) EnsureImported(tbl, cv);
    }

    HOT_INC(g_trigs_fused_executed);

    JitTrigFn jfn = ct->jit_fn.load(std::memory_order_acquire);
    if (jfn) {
        HOT_INC(g_trig_jit_calls);
        if (eu4_xray::IsDeepXRayEnabled()) {
            uint64_t t0 = __rdtsc();
            bool r = jfn(tbl, scope, &g_jit_runtime);
            eu4_xray::RecordLogicTrig(__rdtsc() - t0, true);
            return r;
        }
        return jfn(tbl, scope, &g_jit_runtime);
    }

    if (g_cfg.x64_jit && !t_in_parallel_worker && ct->count >= 1 && ct->jit_state.load(std::memory_order_relaxed) == 0) {
        uint32_t ec = ct->exec_count.fetch_add(1, std::memory_order_relaxed) + 1;
        if (ec == 8) {
            uint8_t expected = 0;
            if (ct->jit_state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                const bool direct_calls = !eu4_xray::IsDeepXRayEnabled();
                JitTrigFn compiled = ckit::jit::CompileTriggerToX64(ct->ops, ct->count, direct_calls);
                ct->jit_fn.store(compiled, std::memory_order_release);
                ct->jit_state.store(2, std::memory_order_release);
                if (compiled) {
                    HOT_INC(g_trig_jit_calls);
                    return compiled(tbl, scope, &g_jit_runtime);
                }
            }
        }
    }

    const uint32_t n = ct->count;
    const MicroOp* ops = ct->ops;
    const bool xr = eu4_xray::IsDeepXRayEnabled();
    uint32_t ip = 0;
    while (ip < n) {
        const MicroOp& m = ops[ip++];
        bool cond = false;
        switch (m.op) {
            case MOP_JZ_CHECK_IMM:
                cond = ((tbl ? FlatGetNoImport(tbl, m.lhs_id) : 0) >= m.imm);
                break;
            case MOP_JZ_CHECK_VAR:
                cond = ((tbl ? FlatGetNoImport(tbl, m.lhs_id) : 0) >= (tbl ? FlatGetNoImport(tbl, m.rhs_id) : 0));
                break;
            case MOP_JZ_ISEQ_IMM:
                cond = ((tbl ? FlatGetNoImport(tbl, m.lhs_id) : 0) == m.imm);
                break;
            case MOP_JZ_ISEQ_VAR:
                cond = ((tbl ? FlatGetNoImport(tbl, m.lhs_id) : 0) == (tbl ? FlatGetNoImport(tbl, m.rhs_id) : 0));
                break;
            case MOP_JZ_PROV_FLAG:
                cond = JitProvFlagCb(scope, m.lhs_id);
                break;
            case MOP_JZ_COUNTRY_FLAG:
                cond = JitCountryFlagCb(scope, m.lhs_id);
                break;
            case MOP_JZ_NATIVE_TRIG:
                if (!xr && m.direct_fn) {
                    cond = reinterpret_cast<FnTrigEval>(m.direct_fn)(m.native_ptr, scope, 0, 0);
                } else {
                    cond = JitNativeTrigCb(m.native_ptr, scope, m.direct_fn);
                }
                break;
            case MOP_JZ_DIRECT_BOOL2: {
                using FnBool2 = bool(__fastcall*)(void*, void*);
                cond = reinterpret_cast<FnBool2>(m.direct_fn)(m.native_ptr, scope);
                break;
            }
            case MOP_JZ_MEM_I32_EQ:
            case MOP_JZ_MEM_I32_GE: {
                const uint8_t* base_p = reinterpret_cast<const uint8_t*>(m.direct_fn ? m.direct_fn : scope);
                const int32_t v = *reinterpret_cast<const int32_t*>(base_p + m.lhs_id);
                cond = (m.op == MOP_JZ_MEM_I32_EQ) ? (v == m.imm) : (v >= m.imm);
                break;
            }
            case MOP_JMP:
                ip = m.target_ip;
                continue;
        }
        if (cond == ((m.flags & MOP_FLAG_INVERT) != 0)) {
            ip = m.target_ip;
        }
    }
    return (ip == n);
}

void RecordTrigVerify(const char* kind, void* obj, bool fast_res, bool orig_res) {
    HOT_INC(g_trig_verified);
    if (fast_res != orig_res) {
        g_trig_mismatches.fetch_add(1, std::memory_order_relaxed);
        uint32_t n = g_trig_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 32) {
            uintptr_t vt = obj ? (*reinterpret_cast<const uintptr_t*>(obj) - g_eu4_base) : 0;
            char buf[200];
            sprintf_s(buf, "[TRIG_VERIFY MISMATCH #%u] kind=%s obj=0x%llX vtbl=+0x%llX fast=%d orig=%d",
                      n, kind, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(obj)),
                      static_cast<unsigned long long>(vt), fast_res ? 1 : 0, orig_res ? 1 : 0);
            LogLine(g_cfg.log_path, buf);
        }
    }
}

template <typename OrigFn>
__forceinline bool VerifyTrigOrReturn(const char* name, void* obj, bool fast_res, OrigFn&& orig_call) {
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        const bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        const bool orig_r = orig_call();
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        RecordTrigVerify(name, obj, fast_res, orig_r);
        return orig_r;
    }
    return fast_res;
}

void LogLogicTrigMismatchDetail(void* trig_void, CompiledTrigger* ct, void* scope,
                                bool fast_r, bool orig_r, bool dirty_before) {
    static std::atomic<uint32_t> s_detail_logged{0};
    const uint32_t n = s_detail_logged.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (n > 16u || !trig_void || !ct || !scope) return;
    const auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] ? 0x44u : 0x2Cu));
    const int16_t cid = ((tag >> 56) != 0) ? static_cast<int16_t>(tag >> 32) : static_cast<int16_t>(-1);
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig_void) - g_eu4_base;
    const auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
    const int32_t ch_cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
    const uint8_t exp_b = (vt == (g_vtbl_and_bool_wrap - g_eu4_base)) ? tr[0xA0] : 0xFFu;
    char buf[768];
    int pos = sprintf_s(
        buf,
        "[TRIG_VERIFY DETAIL #%u] vtbl=+0x%llX fast=%d orig=%d ops=%u cr=%u nat=%u var=%u jit=%d dirty=%d pid=%d cid=%d ch=%d a0=%u |",
        n, static_cast<unsigned long long>(vt), fast_r ? 1 : 0, orig_r ? 1 : 0,
        ct->count, ct->const_result, ct->has_native_trig, ct->uses_vars,
        ct->jit_fn.load(std::memory_order_acquire) ? 1 : 0, dirty_before ? 1 : 0,
        pid, static_cast<int>(cid), ch_cnt, static_cast<unsigned>(exp_b));
    const uint32_t max_ops = (ct->count < 8u) ? ct->count : 8u;
    for (uint32_t i = 0; i < max_ops && pos > 0 && pos < static_cast<int>(sizeof(buf)) - 64; ++i) {
        const MicroOp& m = ct->ops[i];
        uintptr_t mvt = m.native_ptr ? (*reinterpret_cast<const uintptr_t*>(m.native_ptr) - g_eu4_base) : 0;
        pos += sprintf_s(buf + pos, sizeof(buf) - static_cast<size_t>(pos),
                         " [%u:op%u,f%u,vt+0x%llX,l%u]",
                         i, static_cast<unsigned>(m.op), static_cast<unsigned>(m.flags),
                         static_cast<unsigned long long>(mvt), static_cast<unsigned>(m.lhs_id));
    }
    LogLine(g_cfg.log_path, buf);
}

template <int LogicMode>
bool __fastcall DetourLogicTrigger(void* trig_void, void* scope, uint64_t a3, uint64_t a4) {
    FnTrigEval orig_fn = (LogicMode == 0) ? g_orig_and_trig
                       : ((LogicMode == 1) ? g_orig_or_trig
                       : ((LogicMode == 2) ? g_orig_not_trig : g_orig_and_bool_wrap));
    if (t_force_native_trig || !g_cfg.bytecode_triggers || g_cfg.verify_mode || !trig_void || !scope ||
        AnyFlatBypass() || HasActiveLocalVars()) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("logic_trig_bypass", 0);
        return orig_fn(trig_void, scope, a3, a4);
    }

    CompiledTrigger* ct = GetOrCompileTrigger(trig_void, false, (LogicMode == 0));
    if (!ct) {
        if (HasAnyDirtyBatch()) {
            uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig_void) - g_eu4_base;
            FlushDirtyEstatesInternal("logic_trig_uncomp", vt);
        }
        return orig_fn(trig_void, scope, a3, a4);
    }

    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        const bool dirty_before = HasAnyDirtyBatch();
        ++t_in_trig_verify;
        const bool fast_r = EvalCompiledTrigger(ct, scope);
        const bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        const bool orig_r = orig_fn(trig_void, scope, a3, a4);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        RecordTrigVerify("LogicTrig", trig_void, fast_r, orig_r);
        if (fast_r != orig_r) {
            LogLogicTrigMismatchDetail(trig_void, ct, scope, fast_r, orig_r, dirty_before);
        }
        return orig_r;
    }

    return EvalCompiledTrigger(ct, scope);
}

__forceinline bool ScopeNeedsDtor(const uint8_t* sc) {
    return (*reinterpret_cast<const uint64_t*>(sc + 0x68) |
            *reinterpret_cast<const uint64_t*>(sc + 0x80) |
            *reinterpret_cast<const uint64_t*>(sc + 0x98) |
            *reinterpret_cast<const uint64_t*>(sc + 0xB0) |
            *reinterpret_cast<const uint64_t*>(sc + 0xB8) |
            *reinterpret_cast<const uint64_t*>(sc + 0xC0)) != 0;
}

__forceinline void InitFastCountryScope(uint8_t* new_scope, const void* parent_scope, uint64_t tag) {
    memset(new_scope, 0, 0xD0);
    auto* par = reinterpret_cast<const uint8_t*>(parent_scope);
    *reinterpret_cast<uintptr_t*>(new_scope + 0x00) = g_eu4_base + eu4::RVA_Vtbl_CEventScope;
    *reinterpret_cast<uint32_t*>(new_scope + 0x08)  = 0x165u;
    *reinterpret_cast<uint64_t*>(new_scope + 0x10)  = *reinterpret_cast<const uint64_t*>(par + 0x10);
    *reinterpret_cast<uint64_t*>(new_scope + 0x18)  = *reinterpret_cast<const uint64_t*>(par + 0x18);
    *reinterpret_cast<uintptr_t*>(new_scope + 0x20) = reinterpret_cast<uintptr_t>(parent_scope);
    *reinterpret_cast<uint64_t*>(new_scope + 0x2C)  = tag;
    new_scope[0x34] = 1;
    uint32_t s38 = *reinterpret_cast<const uint32_t*>(par + 0x38);
    *reinterpret_cast<uint32_t*>(new_scope + 0x38)  = s38;
    *reinterpret_cast<uint32_t*>(new_scope + 0x3C)  = s38;
    *reinterpret_cast<uint32_t*>(new_scope + 0x40)  = s38;
    *reinterpret_cast<uint64_t*>(new_scope + 0x44)  = 0x00000000002D2D2DULL;
}

__forceinline bool FastResolveScopeSwitch(uint8_t* new_scope, void* parent_scope, void* target_desc) {
    if (target_desc) {
        auto* td = reinterpret_cast<const uint8_t*>(target_desc);
        if (td[0x213] != 0) {
            uint64_t tag = *reinterpret_cast<const uint64_t*>(td + 0x20C);
            InitFastCountryScope(new_scope, parent_scope, tag);
            return true;
        }
        int32_t tok = *reinterpret_cast<const int32_t*>(td);
        if (tok == 0x2D99 || tok == 0x2D98 || tok == 0x2992) {
            auto* par = reinterpret_cast<const uint8_t*>(parent_scope);
            const uint8_t* src = *reinterpret_cast<const uint8_t* const*>(
                par + ((tok == 0x2D99) ? 0x20u : ((tok == 0x2D98) ? 0x10u : 0x18u)));
            if (!src || src[0x34] == 0) return false;
            int32_t spid = *reinterpret_cast<const int32_t*>(src + 0x28);
            uint64_t stag = *reinterpret_cast<const uint64_t*>(src + (src[0x4B] ? 0x44u : 0x2Cu));
            uint32_t s54 = *reinterpret_cast<const uint32_t*>(src + 0x54);
            uint32_t s58 = *reinterpret_cast<const uint32_t*>(src + 0x58);
            if (spid == 0 && (stag >> 56) == 0 && s54 == 0 && s58 == 0) return false;
            memset(new_scope, 0, 0xD0);
            *reinterpret_cast<uintptr_t*>(new_scope + 0x00) = g_eu4_base + eu4::RVA_Vtbl_CEventScope;
            *reinterpret_cast<uint32_t*>(new_scope + 0x08)  = 0x165u;
            *reinterpret_cast<uint64_t*>(new_scope + 0x10)  = *reinterpret_cast<const uint64_t*>(par + 0x10);
            *reinterpret_cast<uint64_t*>(new_scope + 0x18)  = *reinterpret_cast<const uint64_t*>(par + 0x18);
            *reinterpret_cast<uintptr_t*>(new_scope + 0x20) = reinterpret_cast<uintptr_t>(parent_scope);
            *reinterpret_cast<int32_t*>(new_scope + 0x28)   = spid;
            *reinterpret_cast<uint64_t*>(new_scope + 0x2C)  = *reinterpret_cast<const uint64_t*>(src + 0x2C);
            new_scope[0x34] = 1;
            uint32_t s38 = *reinterpret_cast<const uint32_t*>(par + 0x38);
            *reinterpret_cast<uint32_t*>(new_scope + 0x38)  = s38;
            *reinterpret_cast<uint32_t*>(new_scope + 0x3C)  = s38;
            *reinterpret_cast<uint32_t*>(new_scope + 0x40)  = s38;
            *reinterpret_cast<uint64_t*>(new_scope + 0x44)  = *reinterpret_cast<const uint64_t*>(src + 0x44);
            *reinterpret_cast<uint64_t*>(new_scope + 0x4C)  = *reinterpret_cast<const uint64_t*>(src + 0x4C);
            *reinterpret_cast<uint64_t*>(new_scope + 0x54)  = *reinterpret_cast<const uint64_t*>(src + 0x54);
            *reinterpret_cast<uint64_t*>(new_scope + 0x5C)  = *reinterpret_cast<const uint64_t*>(src + 0x5C);
            return true;
        }
        if (tok == 0x2841 || tok == 0x2842) {
            int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(parent_scope) + 0x28);
            if (pid == 0) return false;
            if (pid > 0) {
                uintptr_t mgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
                if (mgr) {
                    uintptr_t beg = *reinterpret_cast<const uintptr_t*>(mgr + 0x6F0);
                    uintptr_t end = *reinterpret_cast<const uintptr_t*>(mgr + 0x6F8);
                    uint64_t off = static_cast<uint64_t>(pid) * eu4::OFF_Province_Stride;
                    if (beg && end > beg && off < (end - beg)) {
                        uint64_t tag = *reinterpret_cast<const uint64_t*>(beg + off + ((tok == 0x2841) ? 0x468u : 0x470u));
                        if ((tag >> 56) == 0) return false;
                        InitFastCountryScope(new_scope, parent_scope, tag);
                        return true;
                    }
                }
            }
        }
        if (tok == 0x2A01) { // capital_scope (proven from 0x6FE29B..0x6FE30D)
            const uint8_t* c = GetCountryFromScopeFast(parent_scope);
            if (!c) return false;
            const int32_t cap_pid = *reinterpret_cast<const int32_t*>(c + 0x14B8);
            if (cap_pid == 0) return false;
            memset(new_scope, 0, 0xD0);
            auto* par = reinterpret_cast<const uint8_t*>(parent_scope);
            *reinterpret_cast<uintptr_t*>(new_scope + 0x00) = g_eu4_base + eu4::RVA_Vtbl_CEventScope;
            *reinterpret_cast<uint32_t*>(new_scope + 0x08)  = 0x165u;
            *reinterpret_cast<uint64_t*>(new_scope + 0x10)  = *reinterpret_cast<const uint64_t*>(par + 0x10);
            *reinterpret_cast<uint64_t*>(new_scope + 0x18)  = *reinterpret_cast<const uint64_t*>(par + 0x18);
            *reinterpret_cast<uintptr_t*>(new_scope + 0x20) = reinterpret_cast<uintptr_t>(parent_scope);
            *reinterpret_cast<int32_t*>(new_scope + 0x28)   = cap_pid;
            *reinterpret_cast<uint64_t*>(new_scope + 0x2C)  = 0x00000000002D2D2DULL;
            new_scope[0x34] = 1;
            uint32_t s38 = *reinterpret_cast<const uint32_t*>(par + 0x38);
            *reinterpret_cast<uint32_t*>(new_scope + 0x38)  = s38;
            *reinterpret_cast<uint32_t*>(new_scope + 0x3C)  = s38;
            *reinterpret_cast<uint32_t*>(new_scope + 0x40)  = s38;
            *reinterpret_cast<uint64_t*>(new_scope + 0x44)  = 0x00000000002D2D2DULL;
            return true;
        }
        if (tok == 0x2CB6) { // overlord (proven from 0x6FE312..0x6FE360)
            const uint8_t* c = GetCountryFromScopeFast(parent_scope);
            if (!c) return false;
            const uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(c + 0x18F0);
            if ((ov_tag >> 56) == 0) return false;
            InitFastCountryScope(new_scope, parent_scope, ov_tag);
            return true;
        }
        if (tok == 0x2CAC || tok == 0x35B4 || tok == 0x2939) { // emperor / emperor_of_china / revolution_target
            const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            if (!gs) return false;
            uint64_t tag = 0;
            if (tok == 0x2CAC) {
                const auto* hre = *reinterpret_cast<const uint64_t* const*>(gs + 0x7470);
                if (!hre) return false;
                tag = *hre;
            } else if (tok == 0x35B4) {
                tag = *reinterpret_cast<const uint64_t*>(gs + 0x1B50);
            } else {
                tag = *reinterpret_cast<const uint64_t*>(gs + 0x15E0);
            }
            if ((tag >> 56) == 0) return false;
            InitFastCountryScope(new_scope, parent_scope, tag);
            return true;
        }
    }
    g_fn_resolve_target_scope(new_scope, parent_scope, target_desc);
    if (new_scope[0x34] != 0) return true;
    if (ScopeNeedsDtor(new_scope)) g_fn_cscope_dtor(new_scope);
    return false;
}

bool __fastcall DetourScopeSwitchTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_force_native_trig || !g_cfg.bytecode_triggers || !g_cfg.fast_native_triggers || g_cfg.verify_mode ||
        !trig_void || !scope || AnyFlatBypass() || HasActiveLocalVars()) {
        return g_orig_scope_switch_trig(trig_void, scope, a3, a4);
    }
    const bool do_verify = (g_cfg.verify_rk && t_in_trig_verify == 0);
    if (do_verify) ++t_in_trig_verify;
    alignas(16) uint8_t new_scope[0x100];
    void* target_desc = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig_void) + 0x68);
    bool res = false;
    if (FastResolveScopeSwitch(new_scope, scope, target_desc)) {
        HOT_INC(g_scope_switch_fast);
        CompiledTrigger* ct = GetOrCompileTrigger(trig_void, true, true);
        if (ct) {
            res = EvalCompiledTrigger(ct, new_scope);
        } else {
            if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("scope_switch_uncomp", 0);
            auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
            auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
            int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
            res = true;
            for (int32_t i = 0; i < cnt; ++i) {
                void* ch = arr[i];
                auto* vt = *reinterpret_cast<void* const* const*>(ch);
                auto fn = reinterpret_cast<FnTrigEval>(vt[0x30 / 8]);
                if (!fn(ch, new_scope, 0, 0)) { res = false; break; }
            }
        }
        if (ScopeNeedsDtor(new_scope)) g_fn_cscope_dtor(new_scope);
    }
    if (do_verify) {
        --t_in_trig_verify;
        return VerifyTrigOrReturn("ScopeSwitch", trig_void, res, [&] {
            return g_orig_scope_switch_trig(trig_void, scope, a3, a4);
        });
    }
    return res;
}

void __fastcall DetourScopeSwitchEffect(void* eff, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.bytecode_effects || g_cfg.verify_mode || !eff || !scope ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("scope_eff_bypass", 0);
        g_orig_scope_switch_eff(eff, scope, a3, a4);
        return;
    }
    auto* ce = reinterpret_cast<const uint8_t*>(eff);
    auto* beg = *reinterpret_cast<void* const* const*>(ce + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(ce + 0x18);
    if (beg == end) return;

    alignas(16) uint8_t new_scope[0x100];
    void* target_desc = *reinterpret_cast<void* const*>(ce + 0x38);
    if (!FastResolveScopeSwitch(new_scope, scope, target_desc)) return;

    HOT_INC(g_scope_switch_eff_fast);
    BlockCacheSlot* slot = LookupOrCompileBlockSlot(eff, false);
    if (slot && slot->kind == 1 && slot->block && slot->block->pure_var_ops >= 2u) {
        EstateBatchGuard guard;
        if (RunCompiledBlock(slot->block, new_scope, a3)) {
            if (ScopeNeedsDtor(new_scope)) g_fn_cscope_dtor(new_scope);
            return;
        }
    }

    const bool xr = eu4_xray::IsDeepXRayEnabled();
    {
        EstateBatchGuard guard;
        for (auto* p = beg; p < end; ++p) {
            void* ch = *p;
            if (!ch) continue;
            auto* vtbl = *reinterpret_cast<void* const* const*>(ch);
            uintptr_t vtbl_rva = reinterpret_cast<uintptr_t>(vtbl) - g_eu4_base;
            if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
                FlushDirtyEstatesInternal("scope_eff_child", vtbl_rva);
            }
            uint64_t t0 = xr ? __rdtsc() : 0;
            auto fn = reinterpret_cast<FnEffExec>(vtbl[0x78 / 8]);
            fn(ch, new_scope, a3, a4);
            if (t0) eu4_xray::RecordFallbackChild(vtbl_rva, __rdtsc() - t0);
        }
    }
    if (ScopeNeedsDtor(new_scope)) g_fn_cscope_dtor(new_scope);
}
