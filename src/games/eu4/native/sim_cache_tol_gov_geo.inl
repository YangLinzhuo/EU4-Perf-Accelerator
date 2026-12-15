using FnGetToleranceRelig  = int32_t*(__fastcall*)(void* country, int32_t* out_fp, const void* prov, const void* relig);
using FnGetToleranceImpl   = int32_t*(__fastcall*)(void* country, int32_t* out_fp, const void* cmod, const void* relig);
using FnGovHasReformAttr   = bool(__fastcall*)(const void* gov, int32_t attr_id);
using FnFindStaticModifier = void*(__fastcall*)(const void* db, const void* std_str_key);
using FnGeoTrigEval        = bool(__fastcall*)(const void* trig, const void* scope);
using FnIsInSameFederation = bool(__fastcall*)(const void* self_country, uint64_t other_tag);
using FnMapDbLookup        = const void*(__fastcall*)(const void* db, const void* std_str_key);

FnGetToleranceRelig  g_orig_get_tol_relig  = nullptr;
FnGetToleranceImpl   g_fn_get_tol_impl     = nullptr;
FnGovHasReformAttr   g_orig_gov_has_attr   = nullptr;
FnFindStaticModifier g_orig_find_stat_mod  = nullptr;
FnGeoTrigEval        g_orig_superreg_trig  = nullptr;
FnIsInSameFederation g_orig_is_same_fed    = nullptr;
FnGeoTrigEval        g_orig_area_trig      = nullptr;
FnGeoTrigEval        g_orig_region_trig    = nullptr;
FnGeoTrigEval        g_orig_pgroup_trig    = nullptr;
FnMapDbLookup        g_fn_w2_lookup_area   = nullptr;
FnMapDbLookup        g_fn_w2_lookup_region = nullptr;
FnMapDbLookup        g_fn_w2_lookup_pgroup = nullptr;

bool g_w2_tol_installed    = false;
bool g_w2_gov_installed    = false;
bool g_w2_smod_installed   = false;
bool g_w2_sreg_installed   = false;
bool g_w2_fed_installed    = false;
bool g_w2_area_installed   = false;
bool g_w2_region_installed = false;
bool g_w2_pgroup_installed = false;

std::atomic<uint64_t> g_w2_tol_calls{0};
std::atomic<uint64_t> g_w2_gov_calls{0};
std::atomic<uint64_t> g_w2_gov_fast{0};
std::atomic<uint64_t> g_w2_smod_calls{0};
std::atomic<uint64_t> g_w2_smod_hits{0};
std::atomic<uint64_t> g_w2_sreg_calls{0};
std::atomic<uint64_t> g_w2_sreg_hits{0};
std::atomic<uint64_t> g_w2_fed_calls{0};
std::atomic<uint64_t> g_w2_geo_trig_calls{0};
std::atomic<uint64_t> g_w2_geo_trig_hits{0};
std::atomic<uint64_t> g_w2_mismatches{0};

struct alignas(64) EmptyCModifierStub {
    uint8_t raw[0xD0]{};
    void Init(uintptr_t eu4_base) {
        std::memset(raw, 0, sizeof(raw));
        *reinterpret_cast<uintptr_t*>(raw + 0x00) = eu4_base + eu4::RVA_Vtbl_CModMain;
        *reinterpret_cast<uint32_t*>(raw + 0x08)  = 0x165u;
        *reinterpret_cast<uint64_t*>(raw + 0x30)  = 0x0FULL;
        *reinterpret_cast<uintptr_t*>(raw + 0x50) = eu4_base + eu4::RVA_Vtbl_CModInnerArr;
        *reinterpret_cast<uintptr_t*>(raw + 0x58) = reinterpret_cast<uintptr_t>(raw + 0x68);
        *reinterpret_cast<int32_t*>(raw + 0x60)   = 8;
        *reinterpret_cast<int32_t*>(raw + 0x64)   = 0;
    }
};
EmptyCModifierStub g_w2_empty_cmod{};

int32_t* __fastcall Hook_GetToleranceZeroCopy(void* country, int32_t* out_fp, const void* prov, const void* relig) {
    if (!country || !out_fp || !relig || !g_fn_get_tol_impl) {
        return g_orig_get_tol_relig(country, out_fp, prov, relig);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_tol_calls);

    const void* mod_ptr = prov
        ? reinterpret_cast<const void*>(reinterpret_cast<const uint8_t*>(prov) + 0x998u)
        : reinterpret_cast<const void*>(g_w2_empty_cmod.raw);
    int32_t* ret = g_fn_get_tol_impl(country, out_fp, mod_ptr, relig);

    if (g_cfg.verify_mode) {
        int32_t orig_v = 0;
        g_orig_get_tol_relig(country, &orig_v, prov, relig);
        if (orig_v != *out_fp) {
            g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed);
            *out_fp = orig_v;
        }
    }
    return ret;
}

eng::algo::AttrBitset256Cache<4096u, 16u> g_reform_attr_cache{};

inline bool CheckGovDlcTableEnabled() noexcept {
    const uintptr_t beg = g_eu4_base + eu4::RVA_g_GovDlcTableStart;
    const uintptr_t end = g_eu4_base + eu4::RVA_g_GovDlcTableEnd;
    for (uintptr_t p = beg; p < end; p += 0x18u) {
        const uint8_t* dlc_obj = *reinterpret_cast<const uint8_t* const*>(p + 0x10u);
        if (!dlc_obj || dlc_obj[1] == 0u) return false;
    }
    return true;
}

bool __fastcall Hook_GovHasReformAttr(const void* gov_void, int32_t attr_id) {
    if (!gov_void) {
        return g_orig_gov_has_attr(gov_void, attr_id);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_gov_calls);

    const auto* gov = reinterpret_cast<const uint8_t*>(gov_void);
    const int32_t rcnt = *reinterpret_cast<const int32_t*>(gov + 0x5BCu);

    auto probe_gov_own = [&]() -> bool {
        const uint64_t s1_sz = *reinterpret_cast<const uint64_t*>(gov + 0x4F8u);
        const uint64_t s2_sz = *reinterpret_cast<const uint64_t*>(gov + 0x578u);
        if (s1_sz == 0ULL && s2_sz == 0ULL) return false;
        const uint64_t h = eng::algo::Fnv1aI32(attr_id);
        return eng::algo::ProbeMsvcUnorderedSetI32(gov, 0x4E8u, attr_id, h) ||
               eng::algo::ProbeMsvcUnorderedSetI32(gov, 0x568u, attr_id, h);
    };

    bool result  = false;
    bool handled = false;

    if (rcnt <= 0) {
        result  = probe_gov_own();
        handled = true;
    } else if (static_cast<uint32_t>(attr_id) < 256u) {
        const auto* reforms = *reinterpret_cast<const uint8_t* const* const*>(gov + 0x5B0u);
        if (reforms) {
            bool any_unconditional_hit = false;
            bool need_vanilla = false;
            for (int32_t i = 0; i < rcnt; ++i) {
                const uint8_t* r = reforms[i];
                if (!r) { need_vanilla = true; break; }
                const int32_t tcnt = *reinterpret_cast<const int32_t*>(r + 0x2B4u);
                const eng::algo::AttrBitset256Entry* ent = g_reform_attr_cache.LookupOrBuildDualSet(r, 0x4E8u, 0x568u, tcnt);
                if (!ent || ent->incomplete) { need_vanilla = true; break; }
                if (ent->TestBit(static_cast<uint32_t>(attr_id))) {
                    if (ent->aux_tag == 0) {
                        any_unconditional_hit = true;
                        break;
                    }
                    need_vanilla = true;
                    break;
                }
            }
            if (!need_vanilla) {
                result  = (any_unconditional_hit && CheckGovDlcTableEnabled()) ? true : probe_gov_own();
                handled = true;
            }
        }
    }

    if (!handled) return g_orig_gov_has_attr(gov_void, attr_id);
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_gov_fast);
    if (g_cfg.verify_mode) {
        const bool orig_r = g_orig_gov_has_attr(gov_void, attr_id);
        if (orig_r != result) {
            g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed);
            result = orig_r;
        }
    }
    return result;
}

eng::algo::MsvcStringMapMirror g_w2_smod_mirror{};

void* __fastcall Hook_FindStaticModifier(const void* db_void, const void* std_str_key) {
    if (!db_void || !std_str_key) {
        return g_orig_find_stat_mod(db_void, std_str_key);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_smod_calls);

    void* res = nullptr;
    if (!g_w2_smod_mirror.TryFind(reinterpret_cast<const uint8_t*>(db_void) + 0x590u, std_str_key, res)) {
        return g_orig_find_stat_mod(db_void, std_str_key);
    }

    if (g_cfg.log_bench) SC_HOT_INC(g_w2_smod_hits);
    if (g_cfg.verify_mode) {
        void* orig_res = g_orig_find_stat_mod(db_void, std_str_key);
        if (orig_res != res) {
            g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed);
            res = orig_res;
        }
    }
    return res;
}

eng::algo::MsvcStringMapMirror g_w2_area_mirror{};
eng::algo::MsvcStringMapMirror g_w2_region_mirror{};
eng::algo::MsvcStringMapMirror g_w2_pgroup_mirror{};
eng::algo::MsvcStringMapMirror g_w2_cont_mirror{};

// CRITICAL: Never cache geo triggers by trigger-object pointer!
// EU4 trigger_switch reuses ONE CTrigger instance and mutates trig+0x68 in place per branch.
template <uint32_t DbMapOff, typename FallbackFn>
__forceinline const void* ResolveGeoTargetByName(eng::algo::MsvcStringMapMirror& mirror,
                                                 const uint8_t* trig, const uint8_t* db,
                                                 FallbackFn&& fallback_fn) {
    void* target_ptr = nullptr;
    if (mirror.TryFind(db + DbMapOff, trig + 0x68u, target_ptr)) {
        return target_ptr;
    }
    return fallback_fn();
}

bool __fastcall Hook_SuperRegionTrig(const void* trig_void, const void* scope_void) {
    if (!trig_void || !scope_void) return g_orig_superreg_trig(trig_void, scope_void);
    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope_void) + 0x28u);
    const auto* trig  = reinterpret_cast<const uint8_t*>(trig_void);
    if (pid <= 0 || (*reinterpret_cast<const uint32_t*>(trig + 0x60u) & 0x4000u) != 0u) {
        return g_orig_superreg_trig(trig_void, scope_void);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_sreg_calls);

    const auto* db = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!db) return g_orig_superreg_trig(trig_void, scope_void);

    const void* target_ptr = ResolveGeoTargetByName<0x590u>(g_w2_smod_mirror, trig, db, [&]() -> const void* {
        return g_w2_smod_installed
            ? g_orig_find_stat_mod(db, trig + 0x68u)
            : (eu4::RVA_LookupRegion
                ? reinterpret_cast<FnFindStaticModifier>(g_eu4_base + eu4::RVA_LookupRegion)(db, trig + 0x68u)
                : nullptr);
    });
    if (!target_ptr) return g_orig_superreg_trig(trig_void, scope_void);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_base) return g_orig_superreg_trig(trig_void, scope_void);

    const auto* prov = reinterpret_cast<const uint8_t*>(prov_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    const auto* pdef = *reinterpret_cast<const uint8_t* const*>(prov + 0x28u);
    const auto* area = pdef ? *reinterpret_cast<const uint8_t* const*>(pdef + 0x40u) : nullptr;
    bool res = (area != nullptr) && (*reinterpret_cast<const void* const*>(area + 0x18u) == target_ptr);

    if (g_cfg.log_bench) SC_HOT_INC(g_w2_sreg_hits);
    if (g_cfg.verify_mode) {
        const bool orig_r = g_orig_superreg_trig(trig_void, scope_void);
        if (orig_r != res) { g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed); res = orig_r; }
    }
    return res;
}

bool __fastcall Hook_AreaTrig(const void* trig_void, const void* scope_void) {
    if (!trig_void || !scope_void || !g_fn_w2_lookup_area) return g_orig_area_trig(trig_void, scope_void);
    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope_void) + 0x28u);
    const auto* trig  = reinterpret_cast<const uint8_t*>(trig_void);
    if (pid <= 0 || (*reinterpret_cast<const uint32_t*>(trig + 0x60u) & 0x4000u) != 0u) {
        return g_orig_area_trig(trig_void, scope_void);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_calls);
    const auto* db = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!db) return g_orig_area_trig(trig_void, scope_void);
    const void* target_area = ResolveGeoTargetByName<0x5D0u>(g_w2_area_mirror, trig, db, [&]() {
        return g_fn_w2_lookup_area(db, trig + 0x68u);
    });
    if (!target_area) return g_orig_area_trig(trig_void, scope_void);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_base) return g_orig_area_trig(trig_void, scope_void);

    const auto* prov = reinterpret_cast<const uint8_t*>(prov_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    const auto* pdef = *reinterpret_cast<const uint8_t* const*>(prov + 0x28u);
    bool res = (pdef != nullptr) && (*reinterpret_cast<const void* const*>(pdef + 0x40u) == target_area);
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_hits);
    if (g_cfg.verify_mode) {
        const bool orig_r = g_orig_area_trig(trig_void, scope_void);
        if (orig_r != res) { g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed); res = orig_r; }
    }
    return res;
}

bool __fastcall Hook_RegionTrig(const void* trig_void, const void* scope_void) {
    if (!trig_void || !scope_void || !g_fn_w2_lookup_region) return g_orig_region_trig(trig_void, scope_void);
    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope_void) + 0x28u);
    const auto* trig  = reinterpret_cast<const uint8_t*>(trig_void);
    if (pid <= 0 || (*reinterpret_cast<const uint32_t*>(trig + 0x60u) & 0x4000u) != 0u) {
        return g_orig_region_trig(trig_void, scope_void);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_calls);
    const auto* db = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!db) return g_orig_region_trig(trig_void, scope_void);
    const void* target_reg = ResolveGeoTargetByName<0x610u>(g_w2_region_mirror, trig, db, [&]() {
        return g_fn_w2_lookup_region(db, trig + 0x68u);
    });
    if (!target_reg) return g_orig_region_trig(trig_void, scope_void);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_base) return g_orig_region_trig(trig_void, scope_void);

    const auto* prov = reinterpret_cast<const uint8_t*>(prov_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    bool res = (*reinterpret_cast<const void* const*>(prov + 0x558u) == target_reg);
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_hits);
    if (g_cfg.verify_mode) {
        const bool orig_r = g_orig_region_trig(trig_void, scope_void);
        if (orig_r != res) { g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed); res = orig_r; }
    }
    return res;
}

bool __fastcall Hook_ProvGroupTrig(const void* trig_void, const void* scope_void) {
    if (!trig_void || !scope_void || !g_fn_w2_lookup_pgroup) return g_orig_pgroup_trig(trig_void, scope_void);
    const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope_void) + 0x28u);
    const auto* trig  = reinterpret_cast<const uint8_t*>(trig_void);
    if (pid <= 0 || (*reinterpret_cast<const uint32_t*>(trig + 0x60u) & 0x4000u) != 0u) {
        return g_orig_pgroup_trig(trig_void, scope_void);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_calls);
    const auto* db = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!db) return g_orig_pgroup_trig(trig_void, scope_void);
    const void* target_pg = ResolveGeoTargetByName<0x650u>(g_w2_pgroup_mirror, trig, db, [&]() {
        return g_fn_w2_lookup_pgroup(db, trig + 0x68u);
    });
    if (!target_pg) return g_orig_pgroup_trig(trig_void, scope_void);

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_base) return g_orig_pgroup_trig(trig_void, scope_void);

    const auto* prov = reinterpret_cast<const uint8_t*>(prov_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
    const auto* beg  = *reinterpret_cast<const void* const* const*>(prov + 0x568u);
    const auto* end  = *reinterpret_cast<const void* const* const*>(prov + 0x570u);
    bool res = false;
    for (const void* const* p = beg; p && p < end; ++p) {
        if (*p == target_pg) { res = true; break; }
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_geo_trig_hits);
    if (g_cfg.verify_mode) {
        const bool orig_r = g_orig_pgroup_trig(trig_void, scope_void);
        if (orig_r != res) { g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed); res = orig_r; }
    }
    return res;
}

__declspec(noinline) bool Hook_IsInSameFederation_Verify(const void* self_void, uint64_t other_tag, bool res) {
    const bool orig_r = g_orig_is_same_fed(self_void, other_tag);
    if (orig_r != res) { g_w2_mismatches.fetch_add(1u, std::memory_order_relaxed); return orig_r; }
    return res;
}

bool __fastcall Hook_IsInSameFederation(const void* self_void, uint64_t other_tag) {
    if (!self_void) return g_orig_is_same_fed(self_void, other_tag);
    if (g_cfg.log_bench) SC_HOT_INC(g_w2_fed_calls);

    const auto* self  = reinterpret_cast<const uint8_t*>(self_void);
    const auto* s_obj = *reinterpret_cast<const uint8_t* const*>(self + 0x9A78u);
    bool res = false;
    if (s_obj) {
        const void* s_ptr = *reinterpret_cast<const void* const*>(s_obj + 0x48u);
        if (s_ptr) {
            const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
            const auto* carr   = cm ? *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
            const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
            const int16_t o_cid = static_cast<int16_t>(other_tag >> 32);
            if ((other_tag >> 56) != 0ULL && carr && o_cid >= 0 && o_cid < ccnt && carr[o_cid]) {
                const auto* o_obj = *reinterpret_cast<const uint8_t* const*>(carr[o_cid] + 0x9A78u);
                const void* o_ptr = o_obj ? *reinterpret_cast<const void* const*>(o_obj + 0x48u) : nullptr;
                res = (s_ptr == o_ptr);
            }
        }
    }

    if (g_cfg.verify_mode) {
        return Hook_IsInSameFederation_Verify(self_void, other_tag, res);
    }
    return res;
}

void OnWave2SessionReset() {
    g_w2_smod_mirror.Reset(false);
    g_w2_area_mirror.Reset(false);
    g_w2_region_mirror.Reset(false);
    g_w2_pgroup_mirror.Reset(false);
    g_w2_cont_mirror.Reset(false);
}

void InitWave2Hooks(uintptr_t eu4_base) {
    static bool s_reset_cb_registered = false;
    if (!s_reset_cb_registered) {
        s_reset_cb_registered = true;
        RegisterSessionResetCallback(&OnWave2SessionReset);
    }

    const bool empty_cmod_ok = (eu4::RVA_Vtbl_CModMain != 0 && eu4::RVA_Vtbl_CModInnerArr != 0);
    if (empty_cmod_ok) {
        g_w2_empty_cmod.Init(eu4_base);
    }
    if (eu4::RVA_Fn_GetToleranceImpl != 0) {
        g_fn_get_tol_impl = reinterpret_cast<FnGetToleranceImpl>(eu4_base + eu4::RVA_Fn_GetToleranceImpl);
    }
    if (eu4::RVA_LookupArea != 0)      g_fn_w2_lookup_area   = reinterpret_cast<FnMapDbLookup>(eu4_base + eu4::RVA_LookupArea);
    if (eu4::RVA_Fn_FindRegion != 0)   g_fn_w2_lookup_region = reinterpret_cast<FnMapDbLookup>(eu4_base + eu4::RVA_Fn_FindRegion);
    if (eu4::RVA_LookupProvGroup != 0) g_fn_w2_lookup_pgroup = reinterpret_cast<FnMapDbLookup>(eu4_base + eu4::RVA_LookupProvGroup);

    if (empty_cmod_ok && eu4::kHookGetToleranceOfReligion.rva != 0 && g_fn_get_tol_impl != nullptr) {
        g_w2_tol_installed = InstallHookSpec(eu4::kHookGetToleranceOfReligion, &Hook_GetToleranceZeroCopy, &g_orig_get_tol_relig);
    }
    if (eu4::kHookGovHasReformAttr.rva != 0 && eu4::RVA_g_GovDlcTableStart != 0 && eu4::RVA_g_GovDlcTableEnd != 0) {
        g_w2_gov_installed = InstallHookSpec(eu4::kHookGovHasReformAttr, &Hook_GovHasReformAttr, &g_orig_gov_has_attr);
    }
    if (eu4::kHookFindStaticModifier.rva != 0) {
        g_w2_smod_installed = InstallHookSpec(eu4::kHookFindStaticModifier, &Hook_FindStaticModifier, &g_orig_find_stat_mod);
    }
    if (eu4::kHookSuperRegionTrig.rva != 0 && eu4::RVA_g_MapDatabase != 0 &&
        (g_w2_smod_installed || eu4::RVA_LookupRegion != 0)) {
        g_w2_sreg_installed = InstallHookSpec(eu4::kHookSuperRegionTrig, &Hook_SuperRegionTrig, &g_orig_superreg_trig);
    }
    if (eu4::kHookIsInSameFederation.rva != 0) {
        g_w2_fed_installed = InstallHookSpec(eu4::kHookIsInSameFederation, &Hook_IsInSameFederation, &g_orig_is_same_fed);
    }
    if (eu4::kHookAreaTrig.rva != 0 && eu4::RVA_g_MapDatabase != 0 && g_fn_w2_lookup_area) {
        g_w2_area_installed = InstallHookSpec(eu4::kHookAreaTrig, &Hook_AreaTrig, &g_orig_area_trig);
    }
    if (eu4::kHookRegionTrig.rva != 0 && eu4::RVA_g_MapDatabase != 0 && g_fn_w2_lookup_region) {
        g_w2_region_installed = InstallHookSpec(eu4::kHookRegionTrig, &Hook_RegionTrig, &g_orig_region_trig);
    }
    if (eu4::kHookProvGroupTrig.rva != 0 && eu4::RVA_g_MapDatabase != 0 && g_fn_w2_lookup_pgroup) {
        g_w2_pgroup_installed = InstallHookSpec(eu4::kHookProvGroupTrig, &Hook_ProvGroupTrig, &g_orig_pgroup_trig);
    }

    if (g_cfg.log_path[0]) {
        char buf[420];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [Wave2-XRay] GetTolZeroCopy=%s GovReformBitset=%s StaticModFlat=%s SuperRegCache=%s SameFedZeroLock=%s GeoTrigCache=%s/%s/%s",
                  g_w2_tol_installed    ? "OK" : "OFF",
                  g_w2_gov_installed    ? "OK" : "OFF",
                  g_w2_smod_installed   ? "OK" : "OFF",
                  g_w2_sreg_installed   ? "OK" : "OFF",
                  g_w2_fed_installed    ? "OK" : "OFF",
                  g_w2_area_installed   ? "A" : "-",
                  g_w2_region_installed ? "R" : "-",
                  g_w2_pgroup_installed ? "P" : "-");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownWave2Hooks(bool process_terminating) {
    g_w2_tol_installed    = false;
    g_w2_gov_installed    = false;
    g_w2_smod_installed   = false;
    g_w2_sreg_installed   = false;
    g_w2_fed_installed    = false;
    g_w2_area_installed   = false;
    g_w2_region_installed = false;
    g_w2_pgroup_installed = false;
    g_w2_smod_mirror.Reset(process_terminating);
    g_w2_area_mirror.Reset(process_terminating);
    g_w2_region_mirror.Reset(process_terminating);
    g_w2_pgroup_mirror.Reset(process_terminating);
    g_w2_cont_mirror.Reset(process_terminating);
}
