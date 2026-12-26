enum TswKind : uint8_t {
    TSW_NONE        = 0,
    TSW_PROV_FLAG   = 1,
    TSW_CTRY_FLAG   = 2,
    TSW_PROV_MOD    = 3,
    TSW_CTRY_MOD    = 4,
    TSW_HAS_BLDG    = 5,
    TSW_PROV_ID     = 6,
    TSW_TAG         = 7,
    TSW_AREA        = 8,
    TSW_TERRAIN     = 9,
    TSW_PROV_42C    = 10,
    TSW_CTRY_IDEA   = 11,
    TSW_PROV_ESTATE = 12,
    TSW_RELIGION    = 13,
    TSW_CTRY_E1C    = 14,
    TSW_RULER_ADM   = 15,
    TSW_RULER_DIP   = 16,
    TSW_RULER_MIL   = 17,
    TSW_CTRY_D18_6  = 18,
    TSW_CTRY_D18_5  = 19,
    TSW_CTRY_1C7C   = 20,
    TSW_CTRY_D18_4  = 21,
    TSW_CTRY_D18_3  = 22,
    TSW_SUPERREGION = 23,
    TSW_REGION      = 24,
    TSW_CONTINENT   = 25,
    TSW_CULT_GROUP  = 26,
    TSW_GOV_RANK    = 27,
    TSW_RELIG_GROUP = 28,
    TSW_HAS_REFORM  = 29,
    TSW_SUBJ_TYPE   = 30,
    TSW_GOVERNMENT  = 31,
    TSW_CULTURE     = 32,
};

__forceinline bool IsWorkerSafeTswKind(TswKind k) noexcept {
    return (k >= TSW_PROV_FLAG && k <= TSW_CULTURE);
}

struct TrigSwitchCompiled {
    TswKind kind          = TSW_NONE;
    uint32_t n            = 0;
    uint32_t aux          = 0;
    uint32_t fallback_idx = UINT32_MAX;
    bool use_map          = false;
    std::vector<uint64_t> keys;
    std::vector<void*>    effects;
    std::unordered_map<uint64_t, uint32_t> map_min_idx;
};

struct TswCacheSlot {
    std::atomic<uintptr_t> key{0};
    uint8_t state = 0;
    uintptr_t trig_vtbl_rva = 0;
    TrigSwitchCompiled* comp = nullptr;
};
constexpr uint32_t kTswCacheSz = 32768u;
TswCacheSlot g_tsw_cache[kTswCacheSz]{};

inline void RecordTswFallbackVtbl(uintptr_t vtbl_rva) {
    if (!g_cfg.log_bench || t_in_parallel_worker || !vtbl_rva) return;
    for (int i = 0; i < 16; ++i) {
        if (g_tsw_fbk_slots[i].vtbl_rva == vtbl_rva || g_tsw_fbk_slots[i].vtbl_rva == 0) {
            g_tsw_fbk_slots[i].vtbl_rva = vtbl_rva;
            ++g_tsw_fbk_slots[i].calls;
            return;
        }
    }
}

__forceinline uint32_t TswFindEq(const TrigSwitchCompiled* c, uint64_t val) {
    if (!c->use_map) {
        const uint32_t n = c->n;
        const uint64_t* ks = c->keys.data();
        for (uint32_t i = 0; i < n; ++i) {
            if (ks[i] == val) return i;
        }
        return n;
    }
    auto it = c->map_min_idx.find(val);
    return (it != c->map_min_idx.end()) ? it->second : c->n;
}

TrigSwitchCompiled* CompileTriggerSwitchOnce(const uint8_t* ce, void* live_scope, uintptr_t& out_tvt_rva) {
    void* trig = *reinterpret_cast<void* const*>(ce + 0x38);
    const uint8_t* cbeg = *reinterpret_cast<const uint8_t* const*>(ce + 0x40);
    const uint8_t* cend = *reinterpret_cast<const uint8_t* const*>(ce + 0x48);
    void* const* effs   = *reinterpret_cast<void* const* const*>(ce + 0x58);
    if (!trig || !cbeg || cend <= cbeg || !effs) return nullptr;

    const ptrdiff_t n_raw = (cend - cbeg) / 0x208;
    if (n_raw <= 0 || n_raw > 2048) return nullptr;
    const uint32_t n = static_cast<uint32_t>(n_raw);

    const uintptr_t tvt = *reinterpret_cast<const uintptr_t*>(trig);
    out_tvt_rva = (tvt >= g_eu4_base) ? (tvt - g_eu4_base) : tvt;

    TswKind kind = TSW_NONE;
    const uintptr_t vt_tag       = g_eu4_base + eu4::RVA_Vtbl_TrigTag;
    const uintptr_t vt_prov42c   = g_eu4_base + eu4::RVA_Vtbl_TrigProv42C;
    const uintptr_t vt_idea      = g_eu4_base + eu4::RVA_Vtbl_TrigCtryIdea;
    const uintptr_t vt_pest      = g_eu4_base + eu4::RVA_Vtbl_TrigProvEstate;
    const uintptr_t vt_relig2    = g_eu4_base + eu4::RVA_Vtbl_TrigRelig2;
    const uintptr_t vt_ctry_e1c  = g_eu4_base + eu4::RVA_Vtbl_TrigCtryE1C;
    const uintptr_t vt_ruler_adm = g_eu4_base + eu4::RVA_Vtbl_TrigRulerAdm;
    const uintptr_t vt_ruler_dip = g_eu4_base + eu4::RVA_Vtbl_TrigRulerDip;
    const uintptr_t vt_ruler_mil = g_eu4_base + eu4::RVA_Vtbl_TrigRulerMil;
    const uintptr_t vt_d18_6     = g_eu4_base + eu4::RVA_Vtbl_TrigCtryD18_6;
    const uintptr_t vt_d18_5     = g_eu4_base + eu4::RVA_Vtbl_TrigCtryD18_5;
    const uintptr_t vt_ctry_1c7c = g_eu4_base + eu4::RVA_Vtbl_TrigCtry1C7C;
    const uintptr_t vt_relig_grp = g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup;
    const uintptr_t vt_subj_t1   = g_eu4_base + eu4::RVA_Vtbl_TrigSubjOfType1;
    const uintptr_t vt_gov       = g_eu4_base + eu4::RVA_Vtbl_TrigGovernment;

    if (tvt == g_vtbl_prov_flag)                                kind = TSW_PROV_FLAG;
    else if (tvt == g_vtbl_ctry_flag)                           kind = TSW_CTRY_FLAG;
    else if (tvt == g_vtbl_has_prov_mod)                        kind = TSW_PROV_MOD;
    else if (tvt == g_vtbl_has_ctry_mod)                        kind = TSW_CTRY_MOD;
    else if (tvt == g_vtbl_trig_has_building)                   kind = TSW_HAS_BLDG;
    else if (tvt == g_vtbl_trig_prov_id)                        kind = TSW_PROV_ID;
    else if (tvt == vt_tag)                                     kind = TSW_TAG;
    else if (tvt == g_vtbl_trig_area && g_fn_lookup_area)       kind = TSW_AREA;
    else if (tvt == g_vtbl_trig_prov_ptr)                       kind = TSW_TERRAIN;
    else if (tvt == vt_prov42c && g_fn_get_prov_data_9aa80)     kind = TSW_PROV_42C;
    else if (tvt == vt_idea)                                    kind = TSW_CTRY_IDEA;
    else if (tvt == vt_pest)                                    kind = TSW_PROV_ESTATE;
    else if (tvt == vt_relig2 && g_fn_resolve_relig)            kind = TSW_RELIGION;
    else if (tvt == vt_ctry_e1c)                                kind = TSW_CTRY_E1C;
    else if (tvt == vt_ruler_adm)                               kind = TSW_RULER_ADM;
    else if (tvt == vt_ruler_dip)                               kind = TSW_RULER_DIP;
    else if (tvt == vt_ruler_mil)                               kind = TSW_RULER_MIL;
    else if (tvt == vt_d18_6 && g_fn_ctry_d18_query)            kind = TSW_CTRY_D18_6;
    else if (tvt == vt_d18_5 && g_fn_ctry_d18_query)            kind = TSW_CTRY_D18_5;
    else if (tvt == vt_ctry_1c7c)                               kind = TSW_CTRY_1C7C;
    else if (g_vtbl_trig_light_ship != 0 && tvt == g_vtbl_trig_light_ship && g_fn_ctry_d18_query) kind = TSW_CTRY_D18_4;
    else if (g_vtbl_trig_heavy_ship != 0 && tvt == g_vtbl_trig_heavy_ship && g_fn_ctry_d18_query) kind = TSW_CTRY_D18_3;
    else if (tvt == g_vtbl_trig_superregion && g_fn_find_region)    kind = TSW_SUPERREGION;
    else if (tvt == g_vtbl_trig_region && g_fn_lookup_region)       kind = TSW_REGION;
    else if (tvt == g_vtbl_trig_continent && g_fn_lookup_continent) kind = TSW_CONTINENT;
    else if (tvt == g_vtbl_trig_cult_grp && g_fn_resolve_relig_grp) kind = TSW_CULT_GROUP;
    else if (g_vtbl_trig_gov_rank != 0u && tvt == g_vtbl_trig_gov_rank) kind = TSW_GOV_RANK;
    else if (tvt == vt_relig_grp && g_fn_resolve_cult_grp)          kind = TSW_RELIG_GROUP;
    else if (tvt == g_vtbl_trig_gov_attr && g_fn_get_def_gov && g_fn_get_fb_gov) kind = TSW_HAS_REFORM;
    else if (tvt == vt_subj_t1 && g_fn_get_overlord)                kind = TSW_SUBJ_TYPE;
    else if (tvt == vt_gov && g_fn_get_country_gov && g_fn_get_gov_cat) kind = TSW_GOVERNMENT;
    else if (g_vtbl_trig_culture_real != 0u && tvt == g_vtbl_trig_culture_real && g_fn_resolve_cult) kind = TSW_CULTURE;
    else return nullptr;

    auto* tv = *reinterpret_cast<void* const* const*>(trig);
    using FnSetVal = void(__fastcall*)(void*, const void*);
    using FnInit   = void(__fastcall*)(void*);
    auto fn_set = reinterpret_cast<FnSetVal>(tv[0x38 / 8]);
    auto fn_ini = reinterpret_cast<FnInit>(tv[0x68 / 8]);
    auto* tb = reinterpret_cast<uint8_t*>(trig);

    const bool has_flags60 = (kind == TSW_PROV_ID || kind == TSW_TAG || kind == TSW_AREA ||
                              kind == TSW_TERRAIN || kind == TSW_PROV_42C || kind == TSW_CTRY_IDEA ||
                              kind == TSW_CTRY_E1C || kind == TSW_RULER_ADM || kind == TSW_RULER_DIP ||
                              kind == TSW_RULER_MIL || kind == TSW_CTRY_D18_6 || kind == TSW_CTRY_D18_5 ||
                              kind == TSW_CTRY_1C7C || kind == TSW_CTRY_D18_4 || kind == TSW_CTRY_D18_3 ||
                              kind == TSW_SUPERREGION || kind == TSW_REGION || kind == TSW_CONTINENT ||
                              kind == TSW_GOVERNMENT);
    const bool has_tag48   = (kind == TSW_TAG || kind == TSW_CTRY_E1C || kind == TSW_RULER_ADM ||
                              kind == TSW_RULER_DIP || kind == TSW_RULER_MIL ||
                              kind == TSW_CTRY_D18_6 || kind == TSW_CTRY_D18_5 || kind == TSW_CTRY_1C7C ||
                              kind == TSW_CTRY_D18_4 || kind == TSW_CTRY_D18_3);
    const uint32_t saved_flags = has_flags60 ? *reinterpret_cast<const uint32_t*>(tb + 0x60) : 0u;
    const uint64_t saved_tag48 = has_tag48   ? *reinterpret_cast<const uint64_t*>(tb + 0x48) : 0ULL;
    const uintptr_t saved_ptr70 = (kind == TSW_GOVERNMENT) ? *reinterpret_cast<const uintptr_t*>(tb + 0x70) : 0u;
    const uintptr_t saved_ptr88 = (kind == TSW_HAS_REFORM || kind == TSW_CULTURE) ? *reinterpret_cast<const uintptr_t*>(tb + 0x88) : 0u;
    const uintptr_t saved_ptr80 = (kind == TSW_CULT_GROUP || kind == TSW_RELIG_GROUP) ? *reinterpret_cast<const uintptr_t*>(tb + 0x80) : 0u;

    uint32_t aux_val = 0;
    if (kind == TSW_CTRY_1C7C) {
        const uint32_t idx70 = *reinterpret_cast<const uint32_t*>(tb + 0x70);
        if (idx70 > 0x16u) return nullptr;
        aux_val = idx70;
    } else if (kind == TSW_CULTURE) {
        const int32_t mode = *reinterpret_cast<const int32_t*>(tb + 0x68);
        if (mode < 0 || mode > 2) return nullptr;
        aux_val = static_cast<uint32_t>(mode);
    }

    auto* comp = new TrigSwitchCompiled();
    comp->kind = kind;
    comp->n    = n;
    comp->aux  = aux_val;
    comp->keys.reserve(n);
    comp->effects.reserve(n);
    const bool is_eq_single = (kind == TSW_PROV_ID || kind == TSW_TAG || kind == TSW_AREA ||
                               kind == TSW_TERRAIN || kind == TSW_PROV_ESTATE || kind == TSW_RELIGION ||
                               kind == TSW_SUPERREGION || kind == TSW_REGION || kind == TSW_CONTINENT ||
                               kind == TSW_CULT_GROUP || kind == TSW_RELIG_GROUP ||
                               kind == TSW_SUBJ_TYPE || kind == TSW_GOVERNMENT || kind == TSW_CULTURE);
    const bool use_map = (kind == TSW_PROV_MOD || kind == TSW_CTRY_MOD || kind == TSW_CTRY_IDEA ||
                          kind == TSW_HAS_REFORM ||
                          (is_eq_single && n > 8u) ||
                          ((kind == TSW_PROV_FLAG || kind == TSW_CTRY_FLAG) && n > 12u));
    comp->use_map = use_map;
    if (use_map) {
        comp->map_min_idx.reserve(static_cast<size_t>(n) * 2u);
    }

    for (uint32_t i = 0; i < n; ++i) {
        if (has_flags60) *reinterpret_cast<uint32_t*>(tb + 0x60) = saved_flags;
        if (has_tag48)   *reinterpret_cast<uint64_t*>(tb + 0x48) = saved_tag48;
        if (kind == TSW_GOVERNMENT) *reinterpret_cast<uintptr_t*>(tb + 0x70) = saved_ptr70;
        if (kind == TSW_HAS_REFORM || kind == TSW_CULTURE) *reinterpret_cast<uintptr_t*>(tb + 0x88) = saved_ptr88;
        if (kind == TSW_CULT_GROUP || kind == TSW_RELIG_GROUP) *reinterpret_cast<uintptr_t*>(tb + 0x80) = saved_ptr80;
        fn_set(trig, cbeg + static_cast<size_t>(i) * 0x208u);
        fn_ini(trig);
        uint64_t kv = 0;
        bool ok = false;
        const bool no_scope_flag = has_flags60 ? ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) : true;
        switch (kind) {
            case TSW_PROV_FLAG:
            case TSW_CTRY_FLAG: {
                if (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
                    uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
                    if (fid != 0xFFFFu) { kv = fid; ok = true; }
                }
                break;
            }
            case TSW_PROV_MOD: {
                if (*reinterpret_cast<void* const*>(tb + 0x70) == nullptr) {
                    void* mdef = *reinterpret_cast<void* const*>(tb + 0x68);
                    if (mdef) { kv = reinterpret_cast<uintptr_t>(mdef); ok = true; }
                }
                break;
            }
            case TSW_CTRY_MOD: {
                void* mdef = *reinterpret_cast<void* const*>(tb + 0x68);
                if (mdef) { kv = reinterpret_cast<uintptr_t>(mdef); ok = true; }
                break;
            }
            case TSW_HAS_BLDG: {
                const auto* bldg = *reinterpret_cast<const uint8_t* const*>(tb + 0x68);
                if (bldg) {
                    int32_t bid = *reinterpret_cast<const int32_t*>(bldg + 0x14);
                    if (bid > 0) { kv = static_cast<uint64_t>(static_cast<uint32_t>(bid)); ok = true; }
                }
                break;
            }
            case TSW_PROV_ID: {
                if (no_scope_flag) {
                    int32_t pid = *reinterpret_cast<const int32_t*>(tb + 0x68);
                    if (pid > 0) { kv = static_cast<uint64_t>(static_cast<uint32_t>(pid)); ok = true; }
                }
                break;
            }
            case TSW_TAG: {
                if (no_scope_flag) {
                    uint64_t tag = *reinterpret_cast<const uint64_t*>(tb + 0x48);
                    if ((tag >> 56) != 0) {
                        kv = static_cast<uint64_t>(static_cast<uint16_t>(tag >> 32));
                        ok = true;
                    }
                }
                break;
            }
            case TSW_AREA: {
                if (no_scope_flag) {
                    void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
                    void* ap  = pgm ? g_fn_lookup_area(pgm, tb + 0x68) : nullptr;
                    if (ap) { kv = reinterpret_cast<uintptr_t>(ap); ok = true; }
                }
                break;
            }
            case TSW_TERRAIN: {
                if (no_scope_flag) {
                    uintptr_t tp = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
                    if (tp != 0) { kv = tp; ok = true; }
                }
                break;
            }
            case TSW_PROV_42C: {
                if (no_scope_flag) {
                    kv = static_cast<uint64_t>(static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(tb + 0x68)));
                    ok = true;
                }
                break;
            }
            case TSW_CTRY_IDEA: {
                if (no_scope_flag) {
                    uintptr_t p = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
                    if (p != 0) { kv = p; ok = true; }
                }
                break;
            }
            case TSW_PROV_ESTATE: {
                uintptr_t p = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
                if (p != 0) { kv = p; ok = true; }
                break;
            }
            case TSW_RELIGION: {
                uintptr_t rp = 0;
                if (TryReadStaticRelig(tb, live_scope, rp)) {
                    kv = rp;
                    ok = true;
                }
                break;
            }
            case TSW_CTRY_E1C:
            case TSW_RULER_ADM:
            case TSW_RULER_DIP:
            case TSW_RULER_MIL:
            case TSW_CTRY_1C7C: {
                if (tb[0x4F] == 0 && no_scope_flag) {
                    kv = static_cast<uint64_t>(static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(tb + 0x68)));
                    ok = true;
                }
                break;
            }
            case TSW_CTRY_D18_6:
            case TSW_CTRY_D18_5:
            case TSW_CTRY_D18_4:
            case TSW_CTRY_D18_3: {
                if (tb[0x4F] == 0 && no_scope_flag) {
                    int32_t scaled = static_cast<int32_t>(
                        static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(tb + 0x68)) * 1000u);
                    kv = static_cast<uint64_t>(static_cast<uint32_t>(scaled));
                    ok = true;
                }
                break;
            }
            case TSW_SUPERREGION: {
                if (no_scope_flag) {
                    void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
                    void* srp = pgm ? g_fn_find_region(pgm, tb + 0x68) : nullptr;
                    if (srp) { kv = reinterpret_cast<uintptr_t>(srp); ok = true; }
                }
                break;
            }
            case TSW_REGION: {
                if (no_scope_flag) {
                    void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
                    void* rgp = pgm ? g_fn_lookup_region(pgm, tb + 0x68) : nullptr;
                    if (rgp) { kv = reinterpret_cast<uintptr_t>(rgp); ok = true; }
                }
                break;
            }
            case TSW_CONTINENT: {
                if (no_scope_flag && *reinterpret_cast<const uint64_t*>(tb + 0x78) != 0ULL) {
                    void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
                    void* ctp = pgm ? g_fn_lookup_continent(pgm, tb + 0x68) : nullptr;
                    if (ctp) { kv = reinterpret_cast<uintptr_t>(ctp); ok = true; }
                }
                break;
            }
            case TSW_CULT_GROUP: {
                uintptr_t cgp = 0;
                if (TryReadStaticReligGrp(tb, live_scope, cgp)) {
                    kv = cgp;
                    ok = true;
                }
                break;
            }
            case TSW_GOV_RANK: {
                kv = static_cast<uint64_t>(static_cast<uint32_t>(*reinterpret_cast<const int32_t*>(tb + 0x68)));
                ok = true;
                break;
            }
            case TSW_RELIG_GROUP: {
                uintptr_t rgp = 0;
                if (TryReadStaticCultGrp(tb, live_scope, rgp)) {
                    kv = rgp;
                    ok = true;
                }
                break;
            }
            case TSW_HAS_REFORM: {
                uintptr_t rp = *reinterpret_cast<const uintptr_t*>(tb + 0x88);
                if (rp != 0) { kv = rp; ok = true; }
                break;
            }
            case TSW_SUBJ_TYPE: {
                uintptr_t st = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
                if (st != 0) { kv = st; ok = true; }
                break;
            }
            case TSW_GOVERNMENT: {
                int32_t cat = 0;
                if (TryReadStaticGovCat(tb, cat)) {
                    kv = static_cast<uint64_t>(static_cast<uint32_t>(cat));
                    ok = true;
                }
                break;
            }
            case TSW_CULTURE: {
                uint8_t* s = tb + 0x70u;
                if (s[0x18] == 0u && s[0x1A] == 0u && s[0x1B] == 0u && s[0x1C] == 0u) {
                    uintptr_t cp = reinterpret_cast<uintptr_t>(g_fn_resolve_cult(s, live_scope));
                    if (cp != 0u) {
                        kv = cp;
                        ok = true;
                    }
                }
                break;
            }
            default: break;
        }
        if (!ok || !effs[i]) {
            if (is_eq_single && i >= 2u && !effs[i] == false) {
                comp->fallback_idx = i;
                comp->n            = i;
                break;
            }
            if (has_flags60) *reinterpret_cast<uint32_t*>(tb + 0x60) = saved_flags;
            if (has_tag48)   *reinterpret_cast<uint64_t*>(tb + 0x48) = saved_tag48;
            if (kind == TSW_GOVERNMENT) *reinterpret_cast<uintptr_t*>(tb + 0x70) = saved_ptr70;
            if (kind == TSW_HAS_REFORM || kind == TSW_CULTURE) *reinterpret_cast<uintptr_t*>(tb + 0x88) = saved_ptr88;
            if (kind == TSW_CULT_GROUP || kind == TSW_RELIG_GROUP) *reinterpret_cast<uintptr_t*>(tb + 0x80) = saved_ptr80;
            delete comp;
            return nullptr;
        }
        comp->keys.push_back(kv);
        comp->effects.push_back(effs[i]);
        if (use_map) {
            comp->map_min_idx.emplace(kv, i);
        }
    }
    if (has_flags60) *reinterpret_cast<uint32_t*>(tb + 0x60) = saved_flags;
    if (has_tag48)   *reinterpret_cast<uint64_t*>(tb + 0x48) = saved_tag48;
    if (kind == TSW_GOVERNMENT) *reinterpret_cast<uintptr_t*>(tb + 0x70) = saved_ptr70;
    if (kind == TSW_HAS_REFORM || kind == TSW_CULTURE) *reinterpret_cast<uintptr_t*>(tb + 0x88) = saved_ptr88;
    if (kind == TSW_CULT_GROUP || kind == TSW_RELIG_GROUP) *reinterpret_cast<uintptr_t*>(tb + 0x80) = saved_ptr80;
    return comp;
}

TrigSwitchCompiled* PreCompileTriggerSwitchForParallel(void* eff_void) {
    if (!eff_void || t_in_parallel_worker || !g_cfg.bytecode_effects || g_cfg.verify_mode) return nullptr;
    const uintptr_t k = reinterpret_cast<uintptr_t>(eff_void);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 4) * 0x9E3779B1u) & (kTswCacheSz - 1u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        TswCacheSlot& sl = g_tsw_cache[(base_idx + probe) & (kTswCacheSz - 1u)];
        uintptr_t cur_k = sl.key.load(std::memory_order_acquire);
        if (cur_k == k) {
            return (sl.state == 2u) ? sl.comp : nullptr;
        }
        if (cur_k == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                uintptr_t tvt_rva = 0u;
                TrigSwitchCompiled* c = CompileTriggerSwitchOnce(reinterpret_cast<const uint8_t*>(eff_void), nullptr, tvt_rva);
                sl.trig_vtbl_rva = tvt_rva;
                sl.comp  = c;
                sl.state = c ? 2u : 3u;
                sl.key.store(k, std::memory_order_release);
                return c;
            }
            cur_k = sl.key.load(std::memory_order_acquire);
        }
        if (cur_k == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) {
                return (sl.state == 2u) ? sl.comp : nullptr;
            }
        }
    }
    return nullptr;
}

void __fastcall DetourTriggerSwitchEffect(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!eff_void || !scope || g_cfg.verify_mode || !g_cfg.bytecode_effects ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        g_orig_trig_switch(eff_void, scope, a3, a4);
        return;
    }

    const uintptr_t k = reinterpret_cast<uintptr_t>(eff_void);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 4) * 0x9E3779B1u) & (kTswCacheSz - 1u);
    TswCacheSlot* found_sl = nullptr;
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        TswCacheSlot& sl = g_tsw_cache[(base_idx + probe) & (kTswCacheSz - 1u)];
        uintptr_t cur_k = sl.key.load(std::memory_order_acquire);
        if (cur_k == k) {
            found_sl = &sl;
            break;
        }
        if (cur_k == 0 && !t_in_parallel_worker) {
            uintptr_t exp = 0;
            if (sl.key.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
                uintptr_t tvt_rva = 0;
                TrigSwitchCompiled* c = CompileTriggerSwitchOnce(reinterpret_cast<const uint8_t*>(eff_void), scope, tvt_rva);
                sl.trig_vtbl_rva = tvt_rva;
                sl.comp  = c;
                sl.state = c ? 2u : 3u;
                sl.key.store(k, std::memory_order_release);
                found_sl = &sl;
                break;
            }
            cur_k = sl.key.load(std::memory_order_acquire);
        }
        if (cur_k == 1) {
            while (sl.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) {
                found_sl = &sl;
                break;
            }
        }
    }

    if (!found_sl) {
        HOT_INC(g_tsw_coll);
        HOT_INC(g_tsw_fbk);
        g_orig_trig_switch(eff_void, scope, a3, a4);
        return;
    }
    if (found_sl->state != 2u || !found_sl->comp) {
        if (found_sl->state == 3u) RecordTswFallbackVtbl(found_sl->trig_vtbl_rva);
        HOT_INC(g_tsw_fbk);
        g_orig_trig_switch(eff_void, scope, a3, a4);
        return;
    }

    const TrigSwitchCompiled* c = found_sl->comp;
    const auto* sc = reinterpret_cast<const uint8_t*>(scope);
    const uint32_t n = c->n;
    uint32_t matched = n;

    switch (c->kind) {
        case TSW_PROV_FLAG: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
                HOT_INC(g_tsw_fbk);
                g_orig_trig_switch(eff_void, scope, a3, a4);
                return;
            }
            if (!c->use_map) {
                for (uint32_t i = 0; i < n; ++i) {
                    bool bres = false;
                    uint16_t fid = static_cast<uint16_t>(c->keys[i]);
                    if (TryQueryProvFlagBitsetImpl(pid, fid, bres) ? bres : CheckProvFlagSimd(pid, fid)) {
                        matched = i;
                        break;
                    }
                }
            } else {
                uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                if (!prov_arr) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                auto scan_u16 = [&](const uint16_t* b, const uint16_t* e) {
                    for (const uint16_t* p = b; p < e; ++p) {
                        auto it = c->map_min_idx.find(*p);
                        if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                    }
                };
                scan_u16(*reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags1),
                         *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags1 + 8));
                scan_u16(*reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags2),
                         *reinterpret_cast<const uint16_t* const*>(prov + eu4::OFF_Province_Flags2 + 8));
            }
            break;
        }
        case TSW_CTRY_FLAG: {
            uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
            uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
            if ((tag >> 56) == 0) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            int16_t cid = static_cast<int16_t>(tag >> 32);
            if (!c->use_map) {
                for (uint32_t i = 0; i < n; ++i) {
                    if (CheckCountryFlagSimd(cid, static_cast<uint16_t>(c->keys[i]))) { matched = i; break; }
                }
            } else {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                auto scan_u16 = [&](const uint16_t* b, const uint16_t* e) {
                    for (const uint16_t* p = b; p < e; ++p) {
                        auto it = c->map_min_idx.find(*p);
                        if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                    }
                };
                scan_u16(*reinterpret_cast<const uint16_t* const*>(ctry + eu4::OFF_Country_Flags1),
                         *reinterpret_cast<const uint16_t* const*>(ctry + eu4::OFF_Country_Flags1 + 8));
                scan_u16(*reinterpret_cast<const uint16_t* const*>(ctry + eu4::OFF_Country_Flags2),
                         *reinterpret_cast<const uint16_t* const*>(ctry + eu4::OFF_Country_Flags2 + 8));
            }
            break;
        }
        case TSW_PROV_MOD: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const auto* mb = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F0);
            const auto* me = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F8);
            for (auto* p = mb; p < me; ++p) {
                if (!*p) continue;
                uintptr_t md = *reinterpret_cast<const uintptr_t*>(*p + 0x30);
                auto it = c->map_min_idx.find(md);
                if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
            }
            if (t_in_parallel_worker && !t_par_added_mods.empty()) {
                for (const auto& e : t_par_added_mods) {
                    if (e.pid != pid) continue;
                    auto it = c->map_min_idx.find(reinterpret_cast<uintptr_t>(e.mod_def));
                    if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                }
            }
            break;
        }
        case TSW_CTRY_MOD: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const uint8_t* n1 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0);
            while (n1) {
                const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
                if (entry) {
                    uintptr_t md = *reinterpret_cast<const uintptr_t*>(entry + 0x30);
                    auto it = c->map_min_idx.find(md);
                    if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                }
                n1 = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10);
            }
            const uint8_t* n2 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x220);
            while (n2) {
                uintptr_t md = *reinterpret_cast<const uintptr_t*>(n2);
                if (md) {
                    auto it = c->map_min_idx.find(md);
                    if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                }
                n2 = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10);
            }
            break;
        }
        case TSW_HAS_BLDG: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const auto* vb = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B0);
            const auto* ve = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B8);
            int32_t cnt = static_cast<int32_t>((ve - vb) >> 4);
            for (uint32_t i = 0; i < n; ++i) {
                int32_t bid = static_cast<int32_t>(c->keys[i]);
                if (bid < cnt) {
                    const auto* entry = *reinterpret_cast<const uint8_t* const*>(vb + static_cast<int64_t>(bid) * 16);
                    if (entry && *reinterpret_cast<const int32_t*>(entry + 0x14) != 0) {
                        matched = i;
                        break;
                    }
                }
            }
            break;
        }
        case TSW_PROV_ID: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            if (pid <= 0) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            matched = TswFindEq(c, static_cast<uint64_t>(static_cast<uint32_t>(pid)));
            break;
        }
        case TSW_TAG: {
            uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
            uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
            if ((tag >> 56) == 0) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            matched = TswFindEq(c, static_cast<uint64_t>(static_cast<uint16_t>(tag >> 32)));
            break;
        }
        case TSW_AREA:
        case TSW_TERRAIN: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            const size_t field_off = (c->kind == TSW_AREA) ? 0x40u : 0x30u;
            uintptr_t ptr_v = pinfo ? *reinterpret_cast<const uintptr_t*>(pinfo + field_off) : 0;
            if (ptr_v) matched = TswFindEq(c, ptr_v);
            break;
        }
        case TSW_PROV_42C: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            void* pgm = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_ProvGroupMgr);
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !pgm) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const uint8_t* pdata = g_fn_get_prov_data_9aa80(pgm, static_cast<int64_t>(pid));
            if (!pdata) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const int32_t cur_v = *reinterpret_cast<const int32_t*>(pdata + 0x42C);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_CTRY_IDEA: {
            uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
            uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
            int16_t cid = -1;
            if ((tag >> 56) != 0) {
                cid = static_cast<int16_t>(tag >> 32);
            } else {
                int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
                if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
                    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                    uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                    if (prov_arr) {
                        const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                        cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(prov + 0x468)) >> 32);
                    }
                }
            }
            if (cid < 0) break;
            uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
            if (!cm) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
            const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            if (!carr || cid >= ccnt || !carr[cid]) break;
            const auto* ctry = reinterpret_cast<const uint8_t*>(carr[cid]);
            const auto* ibeg = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1438);
            const auto* iend = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1440);
            for (const uint8_t* p = ibeg; p < iend; p += 0x10) {
                const auto* grp = *reinterpret_cast<const uint8_t* const*>(p);
                const int32_t cnt = *reinterpret_cast<const int32_t*>(p + 8);
                if (!grp || cnt <= 0) continue;
                const auto* arr = *reinterpret_cast<const uintptr_t* const*>(grp + 0x30);
                if (!arr) continue;
                for (int32_t j = 0; j < cnt; ++j) {
                    auto it = c->map_min_idx.find(arr[j]);
                    if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                }
            }
            break;
        }
        case TSW_PROV_ESTATE: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const auto* e1 = *reinterpret_cast<const uint8_t* const*>(prov + 0x2E0);
            const auto* e2 = e1 ? *reinterpret_cast<const uint8_t* const*>(e1 + 0x28) : nullptr;
            uintptr_t ep = e2 ? *reinterpret_cast<const uintptr_t*>(e2 + 0x10) : 0;
            if (ep) matched = TswFindEq(c, ep);
            break;
        }
        case TSW_RELIGION: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t rp = 0;
            if (pid != 0) {
                if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
                    HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
                }
                uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                if (!prov_arr) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                rp = *reinterpret_cast<const uintptr_t*>(prov + 0x440);
            } else {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                rp = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
            }
            if (rp) matched = TswFindEq(c, rp);
            break;
        }
        case TSW_CTRY_E1C: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const int32_t cur_v = *reinterpret_cast<const int32_t*>(ctry + 0xE1C);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_RULER_ADM:
        case TSW_RULER_DIP:
        case TSW_RULER_MIL: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            const uint8_t* ruler = ctry ? *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280) : nullptr;
            if (!ruler) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const size_t roff = (c->kind == TSW_RULER_ADM) ? 0x48u : ((c->kind == TSW_RULER_DIP) ? 0x4Cu : 0x50u);
            const int32_t cur_v = *reinterpret_cast<const int32_t*>(ruler + roff);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_CTRY_D18_6:
        case TSW_CTRY_D18_5:
        case TSW_CTRY_D18_4:
        case TSW_CTRY_D18_3: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            int32_t cur_v = 0;
            const int32_t d18_k = (c->kind == TSW_CTRY_D18_6) ? 6
                                : ((c->kind == TSW_CTRY_D18_5) ? 5
                                : ((c->kind == TSW_CTRY_D18_4) ? 4 : 3));
            g_fn_ctry_d18_query(ctry + 0xD18, &cur_v, d18_k, 0x2D2D2DULL);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_SUPERREGION:
        case TSW_CONTINENT: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const size_t field_off = (c->kind == TSW_SUPERREGION) ? 0x558u : 0x560u;
            uintptr_t ptr_v = *reinterpret_cast<const uintptr_t*>(prov + field_off);
            if (ptr_v) matched = TswFindEq(c, ptr_v);
            break;
        }
        case TSW_REGION: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
            if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov_arr) {
                HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
            }
            const auto* prov  = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
            const auto* pinfo = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            const auto* area  = pinfo ? *reinterpret_cast<const uint8_t* const*>(pinfo + 0x40) : nullptr;
            uintptr_t reg_v   = area ? *reinterpret_cast<const uintptr_t*>(area + 0x18) : 0;
            if (reg_v) matched = TswFindEq(c, reg_v);
            break;
        }
        case TSW_CULT_GROUP: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            const uint8_t* cult = nullptr;
            if (pid != 0) {
                if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
                    HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
                }
                uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                if (!prov_arr) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                cult = *reinterpret_cast<const uint8_t* const*>(prov + 0x440);
            } else {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                cult = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1228);
            }
            uintptr_t cg = cult ? *reinterpret_cast<const uintptr_t*>(cult + 0x88) : 0;
            if (cg) matched = TswFindEq(c, cg);
            break;
        }
        case TSW_CTRY_1C7C: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const int32_t cur_v = *reinterpret_cast<const int32_t*>(ctry + 0x1C7C + static_cast<size_t>(c->aux) * 4u);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_GOV_RANK: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const int32_t cur_v = *reinterpret_cast<const int32_t*>(ctry + 0x2860);
            const uint64_t* ks = c->keys.data();
            for (uint32_t i = 0; i < n; ++i) {
                if (cur_v >= static_cast<int32_t>(ks[i])) { matched = i; break; }
            }
            break;
        }
        case TSW_RELIG_GROUP: {
            int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
            const uint8_t* rel = nullptr;
            if (pid != 0) {
                if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
                    HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
                }
                uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                if (!prov_arr) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                rel = *reinterpret_cast<const uint8_t* const*>(prov + 0x448);
            } else {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                rel = *reinterpret_cast<const uint8_t* const*>(ctry + 0xF30);
            }
            uintptr_t rg = rel ? *reinterpret_cast<const uintptr_t*>(rel + 0xD8) : 0;
            if (rg) matched = TswFindEq(c, rg);
            break;
        }
        case TSW_HAS_REFORM: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const uint8_t* gov_ref = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1420);
            const uint8_t* gov_obj = nullptr;
            if (gov_ref) {
                gov_obj = gov_ref + 0x38;
            } else {
                const uint8_t* def_gov = reinterpret_cast<const uint8_t*>(g_fn_get_def_gov());
                gov_obj = def_gov ? (def_gov + 0x78)
                                  : (reinterpret_cast<const uint8_t*>(g_fn_get_fb_gov()) + 0x58);
            }
            if (!gov_obj) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            const uint64_t dq_off = *reinterpret_cast<const uint64_t*>(gov_obj + 0x30);
            const uint64_t dq_sz  = *reinterpret_cast<const uint64_t*>(gov_obj + 0x38);
            const uintptr_t* const* dq_map = *reinterpret_cast<const uintptr_t* const* const*>(gov_obj + 0x20);
            const uint64_t dq_msz = *reinterpret_cast<const uint64_t*>(gov_obj + 0x28);
            if (dq_sz > 0 && dq_map && dq_msz > 0) {
                const uint64_t mmask = dq_msz - 1ULL;
                for (uint64_t k_idx = 0; k_idx < dq_sz; ++k_idx) {
                    const uint64_t pos = dq_off + k_idx;
                    const uintptr_t* blk = dq_map[(pos >> 1) & mmask];
                    if (!blk) continue;
                    const uintptr_t rp = blk[pos & 1ULL];
                    if (!rp) continue;
                    auto it = c->map_min_idx.find(rp);
                    if (it != c->map_min_idx.end() && it->second < matched) matched = it->second;
                }
            }
            break;
        }
        case TSW_SUBJ_TYPE: {
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            uintptr_t st = reinterpret_cast<uintptr_t>(g_fn_get_overlord(const_cast<uint8_t*>(ctry)));
            if (st) matched = TswFindEq(c, st);
            break;
        }
        case TSW_GOVERNMENT: {
            uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
            uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
            if ((tag >> 56) == 0) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            if (((tag >> 48) & 0xFFu) == 7u) break;
            int32_t cid = static_cast<int32_t>(static_cast<int16_t>(tag >> 32));
            if (IsExcludedCountryId(cid)) break;
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            if (*reinterpret_cast<const int32_t*>(ctry + 0x1344) == 0 && ctry[0x26] != 7u) break;
            void* gov = g_fn_get_country_gov(const_cast<uint8_t*>(ctry));
            if (!gov) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
            int32_t cat = g_fn_get_gov_cat(gov);
            matched = TswFindEq(c, static_cast<uint64_t>(static_cast<uint32_t>(cat)));
            break;
        }
        case TSW_CULTURE: {
            const int32_t mode = static_cast<int32_t>(c->aux);
            const int32_t pid  = *reinterpret_cast<const int32_t*>(sc + 0x28);
            uintptr_t cp = 0u;
            if (mode == 2 || (mode == 0 && pid != 0)) {
                if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
                    HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return;
                }
                uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
                if (!prov_arr) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
                cp = *reinterpret_cast<const uintptr_t*>(prov + 0x448u);
            } else {
                const uint8_t* ctry = GetCountryFromScopeFast(scope);
                if (!ctry) { HOT_INC(g_tsw_fbk); g_orig_trig_switch(eff_void, scope, a3, a4); return; }
                cp = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30u);
            }
            if (cp) matched = TswFindEq(c, cp);
            break;
        }
        default:
            HOT_INC(g_tsw_fbk);
            g_orig_trig_switch(eff_void, scope, a3, a4);
            return;
    }

    if (matched >= n && c->fallback_idx != UINT32_MAX) {
        HOT_INC(g_tsw_fbk);
        g_orig_trig_switch(eff_void, scope, a3, a4);
        return;
    }

    if (g_cfg.verify_rk && !t_in_parallel_worker && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        const auto* ce = reinterpret_cast<const uint8_t*>(eff_void);
        void* trig = *reinterpret_cast<void* const*>(ce + 0x38);
        const uint8_t* cbeg = *reinterpret_cast<const uint8_t* const*>(ce + 0x40);
        auto* tv = *reinterpret_cast<void* const* const*>(trig);
        using FnSetVal = void(__fastcall*)(void*, const void*);
        using FnInit   = void(__fastcall*)(void*);
        using FnEvalT  = bool(__fastcall*)(void*, void*, uint64_t, uint64_t);
        auto fn_set = reinterpret_cast<FnSetVal>(tv[0x38 / 8]);
        auto fn_ini = reinterpret_cast<FnInit>(tv[0x68 / 8]);
        auto fn_ev  = reinterpret_cast<FnEvalT>(tv[0x30 / 8]);
        uint32_t nat_m = n;
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        for (uint32_t i = 0; i < n; ++i) {
            fn_set(trig, cbeg + static_cast<size_t>(i) * 0x208u);
            fn_ini(trig);
            if (fn_ev(trig, scope, 0, 0)) { nat_m = i; break; }
        }
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        RecordTrigVerify("TrigSwitch", eff_void, matched == nat_m, true);
        matched = nat_m;
    }

    HOT_INC(g_tsw_fast);
    if (matched < n) {
        void* teff = c->effects[matched];
        if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(teff)) {
            auto* tv = *reinterpret_cast<void* const* const*>(teff);
            FlushDirtyEstatesInternal("trig_switch_child", reinterpret_cast<uintptr_t>(tv) - g_eu4_base);
        }
        auto* tv = *reinterpret_cast<void* const* const*>(teff);
        reinterpret_cast<FnEffExec>(tv[0x78 / 8])(teff, scope, a3, 0);
    }
}

__forceinline void InitDiploScopePair(uint8_t* root_sc, uint8_t* from_sc, uint64_t actor_tag, uint64_t target_tag) {
    InitCountryEventScope(from_sc, target_tag);
    InitCountryEventScope(root_sc, actor_tag);
    *reinterpret_cast<void**>(root_sc + 0x18) = from_sc;
}

bool IsStrictlyRootOnlyTrig(void* trig, bool force_and_children, int depth = 0) {
    if (!trig || depth > 6) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    const auto* tb = reinterpret_cast<const uint8_t*>(trig);

    if (force_and_children || IsAndTriggerVtbl(vt) || vt == g_vtbl_or || vt == g_vtbl_not) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (cnt <= 0) return true;
        if (!arr || cnt > 64) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsStrictlyRootOnlyTrig(arr[i], false, depth + 1)) return false;
        }
        return true;
    }

    if (vt == g_vtbl_scope_switch) {
        const auto* td = *reinterpret_cast<const uint8_t* const*>(tb + 0x68);
        if (!td) return false;
        if (td[0x213] == 0 && *reinterpret_cast<const int32_t*>(td) != 0x2D98) return false;
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (cnt <= 0) return true;
        if (!arr || cnt > 64) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsStrictlyRootOnlyTrig(arr[i], false, depth + 1)) return false;
        }
        return true;
    }

    if (vt == g_vtbl_trig_always || vt == g_vtbl_trig_is_year ||
        vt == g_vtbl_trig_ai || vt == g_vtbl_trig_is_at_war ||
        vt == g_vtbl_trig_is_subj || vt == g_vtbl_has_ctry_mod ||
        vt == g_vtbl_trig_gov_ref || vt == g_vtbl_trig_gov_attr ||
        vt == g_vtbl_trig_gov_flag ||
        vt == g_vtbl_trig_is_eoc || vt == g_vtbl_trig_is_emperor ||
        vt == g_vtbl_trig_has_any_dis || vt == g_vtbl_trig_current_age ||
        vt == g_vtbl_trig_is_month ||
        (g_vtbl_trig_gov_attr_bool != 0 && vt == g_vtbl_trig_gov_attr_bool)) {
        return true;
    }
    if (vt == g_vtbl_has_glob_flag || vt == g_vtbl_ctry_flag) {
        return (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0);
    }
    const bool no_scope_flag = ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0);
    if (vt == g_vtbl_trig_num_of_cities ||
        (g_vtbl_trig_absolutism != 0 && vt == g_vtbl_trig_absolutism)) {
        return (no_scope_flag || tb[0x4F] != 0);
    }
    const uintptr_t vt_tag    = g_eu4_base + eu4::RVA_Vtbl_TrigTag;
    const uintptr_t vt_gov    = g_eu4_base + eu4::RVA_Vtbl_TrigGovernment;
    const uintptr_t vt_relig  = g_eu4_base + eu4::RVA_Vtbl_TrigReligion;
    const uintptr_t vt_relig2 = g_eu4_base + eu4::RVA_Vtbl_TrigRelig2;
    const uintptr_t vt_rg     = g_eu4_base + eu4::RVA_Vtbl_TrigReligGroup;
    const uintptr_t vt_cult   = g_eu4_base + eu4::RVA_Vtbl_TrigCulture;
    const uintptr_t vt_cg     = g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup;
    if (vt == g_vtbl_trig_exists_tag || vt == vt_tag || vt == vt_gov ||
        vt == g_vtbl_chk || vt == g_vtbl_iseq) {
        return no_scope_flag;
    }
    if (vt == vt_relig || vt == vt_relig2 || vt == vt_rg) {
        const uint8_t* s = tb + 0x68;
        return (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0 && s[0x1E] == 0);
    }
    if (vt == vt_cult) {
        int32_t mode = *reinterpret_cast<const int32_t*>(tb + 0x68);
        const uint8_t* s = tb + 0x70;
        return ((mode == 0 || mode == 1) && s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0);
    }
    if (vt == vt_cg) {
        const uint8_t* s = tb + 0x68;
        return (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0);
    }
    return false;
}

struct CompiledAndWithRootGuards {
    void*            trig_field     = nullptr;
    CompiledTrigger* ct             = nullptr;
    CompiledTrigger* target_only_ct = nullptr;
    uint8_t          const_res      = 0;
    bool             all_root       = false;
    uint8_t          n_guards       = 0;
    CompiledTrigger* root_guards[16]{};
    void*            root_guard_raw[16]{};
};

void CompileAndWithRootGuards(void* field_ptr, CompiledAndWithRootGuards& out) {
    out.trig_field = field_ptr;
    auto* arr = *reinterpret_cast<void* const* const*>(reinterpret_cast<const uint8_t*>(field_ptr) + 0x08);
    int32_t cnt = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(field_ptr) + 0x14);
    if (cnt <= 0 || !arr) {
        out.const_res = 2;
        out.all_root  = true;
        return;
    }
    out.ct = GetOrCompileTrigger(field_ptr, true, true);
    if (out.ct) out.const_res = out.ct->const_result;
    if (out.const_res != 0) {
        out.all_root = true;
        return;
    }
    bool all_r = true;
    uint8_t ng = 0;
    std::vector<void*> target_children;
    target_children.reserve(static_cast<size_t>(cnt));
    for (int32_t i = 0; i < cnt; ++i) {
        if (IsStrictlyRootOnlyTrig(arr[i], false, 0)) {
            if (ng < 16u) {
                out.root_guard_raw[ng] = arr[i];
                out.root_guards[ng]    = GetOrCompileTrigger(arr[i], true, false);
                ++ng;
            } else {
                target_children.push_back(arr[i]);
            }
        } else {
            all_r = false;
            target_children.push_back(arr[i]);
        }
    }
    out.all_root = all_r;
    out.n_guards = all_r ? 0u : ng;
    if (!all_r && ng > 0u && !target_children.empty()) {
        out.target_only_ct = CompileTriggerChildren(target_children.data(), static_cast<int32_t>(target_children.size()));
    }
}

__forceinline bool EvalAndFieldWithGuards(const CompiledAndWithRootGuards& g, void* scope) {
    if (g.const_res != 0) return (g.const_res == 2);
    if (g.ct) return EvalCompiledTrigger(g.ct, scope);
    auto* arr = *reinterpret_cast<void* const* const*>(reinterpret_cast<const uint8_t*>(g.trig_field) + 0x08);
    int32_t cnt = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(g.trig_field) + 0x14);
    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        auto* vt = *reinterpret_cast<void* const* const*>(ch);
        if (!reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(ch, scope, 0, 0)) return false;
    }
    return true;
}

__forceinline bool EvalTargetOnlyOrFull(const CompiledAndWithRootGuards& g, void* scope) {
    if (g.target_only_ct) return EvalCompiledTrigger(g.target_only_ct, scope);
    return EvalAndFieldWithGuards(g, scope);
}

__forceinline bool EvalRootGuardsOnly(const CompiledAndWithRootGuards& g, void* root_only_sc) {
    for (uint8_t i = 0; i < g.n_guards; ++i) {
        if (g.root_guards[i]) {
            if (!EvalCompiledTrigger(g.root_guards[i], root_only_sc)) return false;
        } else {
            void* ch = g.root_guard_raw[i];
            auto* vt = *reinterpret_cast<void* const* const*>(ch);
            if (!reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(ch, root_only_sc, 0, 0)) return false;
        }
    }
    return true;
}

struct DiploCondItem {
    CompiledAndWithRootGuards pot;
    CompiledAndWithRootGuards allow;
};

struct DiploCondActionEntry {
    void* mgr_snapshot  = nullptr;
    bool  always_true   = false;
    bool  always_false  = false;
    bool  has_root_opt  = false;
    std::vector<DiploCondItem> items;
};

struct DiploCondSlot {
    std::atomic<uint32_t> key{0};
    DiploCondActionEntry* entry = nullptr;
};
constexpr uint32_t kDiploCondTableSz = 512u;
DiploCondSlot g_diplo_cond_slots[kDiploCondTableSz]{};

struct DiploCondActorMemo {
    const DiploCondActionEntry* entry = nullptr;
    uint64_t actor_tag     = 0;
    uint64_t local_seq     = 0;
    uint64_t fm_epoch      = 0;
    uint64_t session_epoch = 0;
    int32_t  date          = -1;
    uint64_t active_mask   = 0;
    uint64_t pot_true_mask = 0;
    bool     always_false  = false;
};
thread_local DiploCondActorMemo t_diplo_cond_memo[kDiploCondTableSz]{};

DiploCondActionEntry* GetOrBuildDiploCondEntry(int32_t act_type, void* mgr, uint32_t& out_slot_idx) {
    const uint32_t tk = static_cast<uint32_t>(act_type) | 0x80000000u;
    if (tk == 0xFFFFFFFFu) return nullptr;
    const uint32_t base_idx = (static_cast<uint32_t>(act_type) * 0x9E3779B1u >> 23) & (kDiploCondTableSz - 1u);

    for (uint32_t probe = 0; probe < 16u; ++probe) {
        const uint32_t idx = (base_idx + probe) & (kDiploCondTableSz - 1u);
        DiploCondSlot& sl = g_diplo_cond_slots[idx];
        uint32_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == tk) {
            if (sl.entry && sl.entry->mgr_snapshot == mgr) {
                out_slot_idx = idx;
                return sl.entry;
            }
            return nullptr;
        }
        if (cur == 0u) {
            uint32_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 0xFFFFFFFFu, std::memory_order_acq_rel)) {
                auto* m = reinterpret_cast<const uint8_t*>(mgr);
                void* const* beg = *reinterpret_cast<void* const* const*>(m + 0x00);
                void* const* end = *reinterpret_cast<void* const* const*>(m + 0x08);
                const uint8_t* def = nullptr;
                if (beg && end > beg) {
                    for (void* const* p = beg; p < end; ++p) {
                        const auto* e = reinterpret_cast<const uint8_t*>(*p);
                        if (e && *reinterpret_cast<const int32_t*>(e + 0x30) == act_type) {
                            def = e;
                            break;
                        }
                    }
                }
                if (!def) {
                    def = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_EmptyDiploCond);
                }
                auto* ent = new DiploCondActionEntry();
                ent->mgr_snapshot = mgr;
                if (def) {
                    void* const* cbeg = *reinterpret_cast<void* const* const*>(def + 0x38);
                    void* const* cend = *reinterpret_cast<void* const* const*>(def + 0x40);
                    if (cbeg && cend > cbeg) {
                        const size_t n = static_cast<size_t>(cend - cbeg);
                        ent->items.reserve(n);
                        for (size_t i = 0; i < n; ++i) {
                            auto* cond = reinterpret_cast<uint8_t*>(cbeg[i]);
                            if (!cond) continue;
                            DiploCondItem item{};
                            CompileAndWithRootGuards(cond + 0x30, item.pot);
                            if (item.pot.const_res == 1u) continue;
                            CompileAndWithRootGuards(cond + 0xA8, item.allow);
                            if (item.allow.const_res == 2u) continue;
                            if (item.pot.const_res == 2u && item.allow.const_res == 1u) {
                                ent->always_false = true;
                                break;
                            }
                            if (item.pot.all_root || item.pot.n_guards > 0 ||
                                (item.pot.const_res == 2u && (item.allow.all_root || item.allow.n_guards > 0))) {
                                ent->has_root_opt = true;
                            }
                            ent->items.push_back(item);
                        }
                    }
                }
                if (!ent->always_false && ent->items.empty()) ent->always_true = true;
                sl.entry = ent;
                sl.key.store(tk, std::memory_order_release);
                out_slot_idx = idx;
                return ent;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 0xFFFFFFFFu) {
            while (sl.key.load(std::memory_order_acquire) == 0xFFFFFFFFu) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == tk) {
                if (sl.entry && sl.entry->mgr_snapshot == mgr) {
                    out_slot_idx = idx;
                    return sl.entry;
                }
                return nullptr;
            }
        }
    }
    return nullptr;
}

bool EvalDiploCondFast(void* action, bool& out_used_fast) {
    out_used_fast = true;
    void* mgr = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_DiploCondMgr);
    if (!mgr) { out_used_fast = false; return false; }
    if (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(mgr) + 0x18) == 0) {
        HOT_INC(g_diplo_cond_fast);
        HOT_INC(g_diplo_cond_memo);
        return true;
    }
    auto* vt = *reinterpret_cast<void* const* const*>(action);
    using FnGetActType = int32_t(__fastcall*)(void*);
    const int32_t act_type = reinterpret_cast<FnGetActType>(vt[0x98 / 8])(action);
    uint32_t slot_idx = 0;
    DiploCondActionEntry* ent = GetOrBuildDiploCondEntry(act_type, mgr, slot_idx);
    if (!ent) { out_used_fast = false; return false; }
    if (ent->always_true)  { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return true; }
    if (ent->always_false) { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return false; }

    const auto* ab = reinterpret_cast<const uint8_t*>(action);
    const uint64_t actor_tag  = *reinterpret_cast<const uint64_t*>(ab + 0x10);
    const uint64_t target_tag = *reinterpret_cast<const uint64_t*>(ab + 0x20);
    const size_t n = ent->items.size();

    uint64_t active_mask   = (n >= 64u) ? ~0ULL : ((1ULL << n) - 1ULL);
    uint64_t pot_true_mask = 0ULL;
    bool     used_root_memo = false;

    if (ent->has_root_opt && n <= 64u && eu4_simcache::IsInAiForeignMinister()) {
        uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        int32_t  cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : -2;
        uint64_t cur_lseq = eu4_simcache::GetAiFmLocalSeq();
        uint64_t cur_fm   = eu4_simcache::GetAiFmEpoch();
        uint64_t cur_ses  = eu4_simcache::GetSessionEpoch();
        DiploCondActorMemo& memo = t_diplo_cond_memo[slot_idx];
        if (memo.entry == ent && memo.actor_tag == actor_tag &&
            memo.date == cur_date && memo.local_seq == cur_lseq &&
            memo.fm_epoch == cur_fm && memo.session_epoch == cur_ses) {
            if (memo.always_false) { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return false; }
            if (memo.active_mask == 0ULL) { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return true; }
            active_mask   = memo.active_mask;
            pot_true_mask = memo.pot_true_mask;
            used_root_memo = true;
        } else {
            alignas(16) uint8_t rsc[0xD0];
            InitCountryEventScope(rsc, actor_tag);
            uint64_t am = 0ULL;
            uint64_t pm = 0ULL;
            bool af = false;
            for (size_t i = 0; i < n; ++i) {
                const DiploCondItem& it = ent->items[i];
                bool pot_known_true = false;
                if (it.pot.all_root) {
                    if (!EvalAndFieldWithGuards(it.pot, rsc)) continue;
                    pot_known_true = true;
                } else if (it.pot.n_guards > 0) {
                    if (!EvalRootGuardsOnly(it.pot, rsc)) continue;
                }
                if (pot_known_true) {
                    if (it.allow.all_root) {
                        if (!EvalAndFieldWithGuards(it.allow, rsc)) { af = true; break; }
                        continue;
                    } else if (it.allow.n_guards > 0) {
                        if (!EvalRootGuardsOnly(it.allow, rsc)) { af = true; break; }
                    }
                    pm |= (1ULL << i);
                }
                am |= (1ULL << i);
            }
            if (ScopeNeedsDtor(rsc)) g_fn_cscope_dtor(rsc);
            memo.entry         = ent;
            memo.actor_tag     = actor_tag;
            memo.local_seq     = cur_lseq;
            memo.fm_epoch      = cur_fm;
            memo.session_epoch = cur_ses;
            memo.date          = cur_date;
            memo.active_mask   = am;
            memo.pot_true_mask = pm;
            memo.always_false  = af;
            if (af) { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return false; }
            if (am == 0ULL) { HOT_INC(g_diplo_cond_fast); HOT_INC(g_diplo_cond_memo); return true; }
            active_mask   = am;
            pot_true_mask = pm;
            used_root_memo = true;
        }
    }

    alignas(16) uint8_t from_sc[0xD0];
    alignas(16) uint8_t root_sc[0xD0];
    InitDiploScopePair(root_sc, from_sc, actor_tag, target_tag);

    bool ok = true;
    if (n <= 64u) {
        uint64_t m = active_mask;
        unsigned long bit = 0;
        while (_BitScanForward64(&bit, m)) {
            m &= (m - 1ULL);
            const DiploCondItem& it = ent->items[bit];
            const bool pot_known = (((pot_true_mask >> bit) & 1ULL) != 0);
            const bool pot_ok = pot_known ||
                ((used_root_memo && it.pot.n_guards > 0)
                    ? EvalTargetOnlyOrFull(it.pot, root_sc)
                    : EvalAndFieldWithGuards(it.pot, root_sc));
            if (pot_ok) {
                const bool allow_ok = (pot_known && used_root_memo && it.allow.n_guards > 0)
                    ? EvalTargetOnlyOrFull(it.allow, root_sc)
                    : EvalAndFieldWithGuards(it.allow, root_sc);
                if (!allow_ok) {
                    ok = false;
                    break;
                }
            }
        }
    } else {
        for (size_t i = 0; i < n; ++i) {
            const DiploCondItem& it = ent->items[i];
            if (EvalAndFieldWithGuards(it.pot, root_sc)) {
                if (!EvalAndFieldWithGuards(it.allow, root_sc)) {
                    ok = false;
                    break;
                }
            }
        }
    }

    if (ScopeNeedsDtor(from_sc)) g_fn_cscope_dtor(from_sc);
    if (ScopeNeedsDtor(root_sc)) g_fn_cscope_dtor(root_sc);
    HOT_INC(g_diplo_cond_fast);
    return ok;
}

bool __fastcall DetourDiploActionCond(void* action, void* out_tooltip) {
    if (out_tooltip || !action || t_force_native_trig || !g_cfg.fast_event_triggers ||
        !g_cfg.bytecode_triggers || g_cfg.verify_mode || AnyFlatBypass()) {
        HOT_INC(g_diplo_cond_fbk);
        return g_orig_diplo_cond(action, out_tooltip);
    }
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool fast_r = false;
        {
            IsolatedScopeGuard iso_guard;
            fast_r = EvalDiploCondFast(action, used_fast);
        }
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        bool orig_r = g_orig_diplo_cond(action, out_tooltip);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        if (used_fast) RecordTrigVerify("DiploCond", action, fast_r, orig_r);
        return orig_r;
    }
    bool used_fast = false;
    bool res = false;
    {
        IsolatedScopeGuard iso_guard;
        res = EvalDiploCondFast(action, used_fast);
    }
    if (!used_fast) {
        HOT_INC(g_diplo_cond_fbk);
        return g_orig_diplo_cond(action, out_tooltip);
    }
    return res;
}

struct NewDiploSlot {
    std::atomic<uintptr_t> key{0};
    CompiledAndWithRootGuards* comp = nullptr;
};
constexpr uint32_t kNewDiploCacheSz = 512u;
NewDiploSlot g_newdiplo_cache[kNewDiploCacheSz]{};

struct NewDiploActorMemo {
    uintptr_t field_key     = 0;
    uint64_t  actor_tag     = 0;
    uint64_t  local_seq     = 0;
    uint64_t  fm_epoch      = 0;
    uint64_t  session_epoch = 0;
    int32_t   date          = -1;
    uint8_t   res           = 0;
};
thread_local NewDiploActorMemo t_newdiplo_memo[kNewDiploCacheSz]{};

bool EvalNewDiploFast(void* field_ptr, uint64_t actor_tag, uint64_t target_tag, bool& out_used_fast) {
    out_used_fast = true;
    const uintptr_t k = reinterpret_cast<uintptr_t>(field_ptr);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 3) * 0x9E3779B1u) & (kNewDiploCacheSz - 1u);
    uint32_t slot_idx = 0;
    CompiledAndWithRootGuards* g = nullptr;

    for (uint32_t probe = 0; probe < 8u; ++probe) {
        uint32_t idx = (base_idx + probe) & (kNewDiploCacheSz - 1u);
        NewDiploSlot& sl = g_newdiplo_cache[idx];
        uintptr_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == k) {
            g = sl.comp;
            slot_idx = idx;
            break;
        }
        if (cur == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                auto* cg = new CompiledAndWithRootGuards();
                CompileAndWithRootGuards(field_ptr, *cg);
                sl.comp = cg;
                sl.key.store(k, std::memory_order_release);
                g = cg;
                slot_idx = idx;
                break;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) {
                g = sl.comp;
                slot_idx = idx;
                break;
            }
        }
    }
    if (!g) { out_used_fast = false; return false; }
    if (g->const_res != 0u) {
        HOT_INC(g_newdiplo_fast);
        HOT_INC(g_newdiplo_memo);
        return (g->const_res == 2u);
    }

    bool root_guards_passed = false;
    if ((g->all_root || g->n_guards > 0) && eu4_simcache::IsInAiForeignMinister()) {
        uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        int32_t  cur_date = gs ? *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date) : -2;
        uint64_t cur_lseq = eu4_simcache::GetAiFmLocalSeq();
        uint64_t cur_fm   = eu4_simcache::GetAiFmEpoch();
        uint64_t cur_ses  = eu4_simcache::GetSessionEpoch();
        NewDiploActorMemo& memo = t_newdiplo_memo[slot_idx];
        if (memo.field_key == k && memo.actor_tag == actor_tag &&
            memo.date == cur_date && memo.local_seq == cur_lseq &&
            memo.fm_epoch == cur_fm && memo.session_epoch == cur_ses) {
            if (memo.res == 1u) { HOT_INC(g_newdiplo_fast); HOT_INC(g_newdiplo_memo); return false; }
            if (memo.res == 2u) { HOT_INC(g_newdiplo_fast); HOT_INC(g_newdiplo_memo); return true; }
            if (memo.res == 3u) root_guards_passed = true;
        } else {
            alignas(16) uint8_t rsc[0xD0];
            InitCountryEventScope(rsc, actor_tag);
            uint8_t mres = 3u;
            if (g->all_root) {
                mres = EvalAndFieldWithGuards(*g, rsc) ? 2u : 1u;
            } else {
                mres = EvalRootGuardsOnly(*g, rsc) ? 3u : 1u;
            }
            if (ScopeNeedsDtor(rsc)) g_fn_cscope_dtor(rsc);
            memo.field_key     = k;
            memo.actor_tag     = actor_tag;
            memo.local_seq     = cur_lseq;
            memo.fm_epoch      = cur_fm;
            memo.session_epoch = cur_ses;
            memo.date          = cur_date;
            memo.res           = mres;
            if (mres == 1u) { HOT_INC(g_newdiplo_fast); HOT_INC(g_newdiplo_memo); return false; }
            if (mres == 2u) { HOT_INC(g_newdiplo_fast); HOT_INC(g_newdiplo_memo); return true; }
            if (mres == 3u) root_guards_passed = true;
        }
    }

    alignas(16) uint8_t from_sc[0xD0];
    alignas(16) uint8_t root_sc[0xD0];
    InitDiploScopePair(root_sc, from_sc, actor_tag, target_tag);
    bool res = root_guards_passed ? EvalTargetOnlyOrFull(*g, root_sc) : EvalAndFieldWithGuards(*g, root_sc);
    if (ScopeNeedsDtor(from_sc)) g_fn_cscope_dtor(from_sc);
    if (ScopeNeedsDtor(root_sc)) g_fn_cscope_dtor(root_sc);
    HOT_INC(g_newdiplo_fast);
    return res;
}

bool __fastcall DetourNewDiploIsVisible(void* act, uint64_t actor_tag, uint64_t target_tag) {
    if (!act || t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || AnyFlatBypass()) {
        HOT_INC(g_newdiplo_fbk);
        return g_orig_newdiplo_vis(act, actor_tag, target_tag);
    }
    void* fptr = reinterpret_cast<uint8_t*>(act) + 0x100;
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool fast_r = false;
        {
            IsolatedScopeGuard iso_guard;
            fast_r = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
        }
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        bool orig_r = g_orig_newdiplo_vis(act, actor_tag, target_tag);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        if (used_fast) RecordTrigVerify("NewDiploVis", act, fast_r, orig_r);
        return orig_r;
    }
    bool used_fast = false;
    bool res = false;
    {
        IsolatedScopeGuard iso_guard;
        res = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
    }
    if (!used_fast) { HOT_INC(g_newdiplo_fbk); return g_orig_newdiplo_vis(act, actor_tag, target_tag); }
    return res;
}

bool __fastcall DetourNewDiploIsAllowed(void* act, uint64_t actor_tag, uint64_t target_tag, void* out_tooltip) {
    if (out_tooltip || !act || t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || AnyFlatBypass()) {
        HOT_INC(g_newdiplo_fbk);
        return g_orig_newdiplo_all(act, actor_tag, target_tag, out_tooltip);
    }
    void* fptr = reinterpret_cast<uint8_t*>(act) + 0x178;
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool fast_r = false;
        {
            IsolatedScopeGuard iso_guard;
            fast_r = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
        }
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        bool orig_r = g_orig_newdiplo_all(act, actor_tag, target_tag, out_tooltip);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        if (used_fast) RecordTrigVerify("NewDiploAll", act, fast_r, orig_r);
        return orig_r;
    }
    bool used_fast = false;
    bool res = false;
    {
        IsolatedScopeGuard iso_guard;
        res = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
    }
    if (!used_fast) { HOT_INC(g_newdiplo_fbk); return g_orig_newdiplo_all(act, actor_tag, target_tag, out_tooltip); }
    return res;
}

bool __fastcall DetourNewDiploAIWillDo(void* act, uint64_t actor_tag, uint64_t target_tag) {
    if (!act || t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || AnyFlatBypass()) {
        HOT_INC(g_newdiplo_fbk);
        return g_orig_newdiplo_ai(act, actor_tag, target_tag);
    }
    void* fptr = reinterpret_cast<uint8_t*>(act) + 0x88;
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool fast_r = false;
        {
            IsolatedScopeGuard iso_guard;
            fast_r = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
        }
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        bool orig_r = g_orig_newdiplo_ai(act, actor_tag, target_tag);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        if (used_fast) RecordTrigVerify("NewDiploAI", act, fast_r, orig_r);
        return orig_r;
    }
    bool used_fast = false;
    bool res = false;
    {
        IsolatedScopeGuard iso_guard;
        res = EvalNewDiploFast(fptr, actor_tag, target_tag, used_fast);
    }
    if (!used_fast) { HOT_INC(g_newdiplo_fbk); return g_orig_newdiplo_ai(act, actor_tag, target_tag); }
    return res;
}
