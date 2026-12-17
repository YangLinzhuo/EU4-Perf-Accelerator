__forceinline const uint64_t* FindMaskI32(const std::unordered_map<int32_t, std::vector<uint64_t>>& mp, int32_t k) {
    if (mp.empty()) return nullptr;
    auto it = mp.find(k);
    return (it != mp.end()) ? it->second.data() : nullptr;
}

__forceinline const uint64_t* FindMaskPtr(const std::unordered_map<uintptr_t, std::vector<uint64_t>>& mp, uintptr_t k) {
    if (!k || mp.empty()) return nullptr;
    auto it = mp.find(k);
    return (it != mp.end()) ? it->second.data() : nullptr;
}

__forceinline void SetBit64(std::vector<uint64_t>& vec, uint32_t i) {
    vec[i >> 6] |= (1ULL << (i & 63u));
}

template <typename K>
__forceinline void SetMapKey(std::unordered_map<K, std::vector<uint64_t>>& mp, uint32_t W, K k, uint32_t i) {
    auto& v = mp[k];
    if (v.empty()) v.assign(W, 0ULL);
    v[i >> 6] |= (1ULL << (i & 63u));
}

template <typename K>
__forceinline void IndexMaskKeys(bool has, const std::vector<K>& keys, uint32_t W, uint32_t i,
                                 std::unordered_map<K, std::vector<uint64_t>>& mp,
                                 std::vector<uint64_t>& any_m, uint32_t* stat_cnt = nullptr) {
    if (has && !keys.empty()) {
        if (stat_cnt) ++(*stat_cnt);
        for (K k : keys) SetMapKey(mp, W, k, i);
    } else {
        SetBit64(any_m, i);
    }
}

inline void FormatTopUnindexedVtbls(const std::unordered_map<uintptr_t, uint32_t>& unindexed_vtbls,
                                    char* out_buf, size_t out_cap, size_t max_items = 6u) {
    if (!out_buf || out_cap == 0) return;
    out_buf[0] = '\0';
    std::vector<std::pair<uint32_t, uintptr_t>> top_u;
    top_u.reserve(unindexed_vtbls.size());
    for (const auto& kv : unindexed_vtbls) top_u.push_back({kv.second, kv.first});
    std::sort(top_u.begin(), top_u.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    size_t pos = 0;
    for (size_t k = 0; k < top_u.size() && k < max_items && pos + 1 < out_cap; ++k) {
        int written = _snprintf_s(out_buf + pos, out_cap - pos, _TRUNCATE, "%s+0x%llX(%u)",
                                  k ? "," : "", static_cast<unsigned long long>(top_u[k].second), top_u[k].first);
        if (written <= 0) break;
        pos += static_cast<size_t>(written);
    }
}

__forceinline bool IsExcludedCountryId(int32_t cid) {
    return cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0) ||
           cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1) ||
           cid == *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);
}

template <typename Fn>
__forceinline bool ForEachCountryReform(const uint8_t* ctry, Fn&& cb) {
    const uint8_t* gov_ref = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1420);
    const uint8_t* gov_obj = nullptr;
    if (gov_ref) {
        gov_obj = gov_ref + 0x38;
    } else {
        const uint8_t* def_gov = reinterpret_cast<const uint8_t*>(g_fn_get_def_gov());
        gov_obj = def_gov ? (def_gov + 0x78)
                          : (reinterpret_cast<const uint8_t*>(g_fn_get_fb_gov()) + 0x58);
    }
    if (!gov_obj) return false;
    const uint64_t dq_off = *reinterpret_cast<const uint64_t*>(gov_obj + 0x30);
    const uint64_t dq_sz  = *reinterpret_cast<const uint64_t*>(gov_obj + 0x38);
    const uintptr_t* const* dq_map = *reinterpret_cast<const uintptr_t* const* const*>(gov_obj + 0x20);
    const uint64_t dq_msz = *reinterpret_cast<const uint64_t*>(gov_obj + 0x28);
    if (dq_sz > 0 && dq_map && dq_msz > 0) {
        if (dq_sz > 32) return false;
        const uint64_t mmask = dq_msz - 1ULL;
        for (uint64_t k = 0; k < dq_sz; ++k) {
            const uint64_t pos = dq_off + k;
            const uintptr_t* blk = dq_map[(pos >> 1) & mmask];
            if (!blk) continue;
            const uintptr_t rp = blk[pos & 1ULL];
            if (!rp) continue;
            if (!cb(rp)) return true;
        }
    }
    return true;
}

template <typename Fn>
__forceinline bool ForEachCountryMod(const uint8_t* ctry, Fn&& cb,
                                     bool walk_timed = true, bool walk_trig = true,
                                     uint32_t trig_limit = 64u) {
    if (walk_timed) {
        const uint8_t* n1 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0);
        uint32_t guard = 0;
        while (n1) {
            if (++guard > 256u) return false;
            const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
            if (entry) {
                const uintptr_t md = *reinterpret_cast<const uintptr_t*>(entry + 0x30);
                if (md && !cb(md, false)) return true;
            }
            n1 = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10);
        }
    }
    if (walk_trig) {
        const uint8_t* n2 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x220);
        uint32_t guard = 0;
        while (n2) {
            if (++guard > trig_limit) return false;
            const uintptr_t tm = *reinterpret_cast<const uintptr_t*>(n2);
            if (tm && !cb(tm, true)) return true;
            n2 = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10);
        }
    }
    return true;
}

template <typename Fn>
__forceinline bool ForEachCountryMission(const uint8_t* ctry, Fn&& cb) {
    const uintptr_t m_head = *reinterpret_cast<const uintptr_t*>(ctry + 0x99A0);
    const uint64_t  m_size = *reinterpret_cast<const uint64_t*>(ctry + 0x99A8);
    if (m_size == 0 || !m_head) return true;
    if (m_size > 256u) return false;
    uintptr_t node = *reinterpret_cast<const uintptr_t*>(m_head);
    uint64_t walked = 0;
    while (node && node != m_head && walked < m_size) {
        ++walked;
        const uintptr_t mp = *reinterpret_cast<const uintptr_t*>(node + 0x10);
        if (mp && !cb(mp)) return true;
        node = *reinterpret_cast<const uintptr_t*>(node);
    }
    return true;
}

struct GovNameEntry {
    void*            obj = nullptr;
    CompiledTrigger* ct = nullptr;
    std::atomic<uint8_t> comp_state{0};
    uint16_t         req_cflag_id = 0xFFFFu;
    uint8_t          const_true = 0;
};

struct GovNameBitsetIndex {
    void* const* beg = nullptr;
    uint32_t     n = 0;
    uint32_t     w = 0;
    uint64_t     built_session = 0;
    std::vector<GovNameEntry> entries;
    std::vector<uint64_t> mask_valid;
    std::vector<uint64_t> mask_any_tag;
    std::vector<uint64_t> mask_subj_0;
    std::vector<uint64_t> mask_subj_1;
    std::vector<uint64_t> mask_any_subj_type;
    std::vector<uint64_t> mask_no_reform;
    std::vector<uint64_t> mask_any_gov;
    std::vector<uint64_t> mask_any_relig;
    std::vector<uint64_t> mask_any_rg;
    std::vector<uint64_t> mask_any_cult;
    std::vector<uint64_t> mask_any_cg;
    std::unordered_map<int32_t, std::vector<uint64_t>>   tag_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   gov_cat_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> subj_type_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> reform_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cg_masks;
};

GovNameBitsetIndex g_gov_idx;
std::atomic<int32_t> g_gov_idx_state{0};

inline bool EvalGovNameNative(void* gov_name_obj, void* scope) {
    auto* gb = reinterpret_cast<const uint8_t*>(gov_name_obj);
    auto* arr = *reinterpret_cast<void* const* const*>(gb + 0xE0);
    int32_t cnt = *reinterpret_cast<const int32_t*>(gb + 0xEC);
    return EvalNativeTriggerChildren(arr, cnt, scope);
}

void* EvalGovNameBruteForce(void* const* beg, uint32_t n, void* scope) {
    for (uint32_t i = 0; i < n; ++i) {
        void* obj = beg[i];
        if (!obj) continue;
        auto* vt = *reinterpret_cast<void* const* const*>(obj);
        auto vfn40 = reinterpret_cast<FnBool1>(vt[0x40 / 8]);
        if (!vfn40(obj)) continue;
        if (EvalGovNameNative(obj, scope)) return obj;
    }
    return nullptr;
}

struct GovNameExtractAcc {
    bool     perm_false = false;
    bool     has_tag_req = false;
    std::vector<int32_t> tag_cids;
    bool     has_gov_req = false;
    std::vector<int32_t> gov_cats;
    int8_t   req_subj = -1;
    bool     has_st_req = false;
    std::vector<uintptr_t> st_ptrs;
    bool     has_ref_req = false;
    std::vector<uintptr_t> ref_ptrs;
    bool     has_relig_req = false;
    std::vector<uintptr_t> relig_ptrs;
    bool     has_rg_req = false;
    std::vector<uintptr_t> rg_ptrs;
    bool     has_cult_req = false;
    std::vector<uintptr_t> cult_ptrs;
    bool     has_cg_req = false;
    std::vector<uintptr_t> cg_ptrs;
    bool     has_cmod_req = false;
    std::vector<uintptr_t> cmod_ptrs;
    bool     has_mis_req = false;
    std::vector<uintptr_t> mis_ptrs;
    bool     has_age_req = false;
    std::vector<uintptr_t> age_ptrs;
    uint64_t inst_or_mask = 0;
    int32_t  min_adm = -1;
    int32_t  min_dip = -1;
    int32_t  min_mil = -1;
    int32_t  min_cities = 0;
    bool     req_any_owned_prov = false;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    int32_t  min_tech[3] = {-1, -1, -1};
    int32_t  req_owned_bldg_id = -1;
    int8_t   req_female = -1;
    int8_t   req_consort = -1;
    int8_t   req_is_eoc = -1;
    int8_t   req_rev_target = -1;
    int8_t   req_at_war = -1;
    int8_t   req_uses_doom = -1;
    void*    req_relig_enabled = nullptr;
    int8_t   req_relig_enabled_want = -1;
    uint16_t req_cflag_id = 0xFFFFu;
    uint16_t req_gflag_id = 0xFFFFu;
    uint16_t forb_cflag_id = 0xFFFFu;
    uint16_t forb_gflag_id = 0xFFFFu;
    int8_t   req_ai = -1;
};

inline bool TryReadStaticGovCat(const uint8_t* tb, int32_t& out_cat) {
    uintptr_t gov_ptr = *reinterpret_cast<const uintptr_t*>(tb + 0x70);
    if (gov_ptr != 0) {
        out_cat = g_fn_get_gov_cat(reinterpret_cast<void*>(gov_ptr + 0x78));
        return true;
    }
    if ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) {
        out_cat = *reinterpret_cast<const int32_t*>(tb + 0x68);
        return true;
    }
    return false;
}

inline bool TryReadStaticRelig(uint8_t* tb, void* live_scope, uintptr_t& out_ptr) {
    uint8_t* s = tb + 0x68;
    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0 && s[0x1E] == 0) {
        uintptr_t p = reinterpret_cast<uintptr_t>(g_fn_resolve_relig(s, live_scope));
        if (p != 0) { out_ptr = p; return true; }
    }
    return false;
}

inline bool TryReadStaticReligGrp(uint8_t* tb, void* live_scope, uintptr_t& out_ptr) {
    uint8_t* s = tb + 0x68;
    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0 && s[0x1E] == 0) {
        uintptr_t p = reinterpret_cast<uintptr_t>(g_fn_resolve_relig_grp(s, live_scope));
        if (p != 0) { out_ptr = p; return true; }
    }
    return false;
}

inline bool TryReadStaticCult(uint8_t* tb, void* live_scope, uintptr_t& out_ptr) {
    int32_t mode = *reinterpret_cast<const int32_t*>(tb + 0x68);
    if (mode != 0 && mode != 1) return false;
    uint8_t* s = tb + 0x70;
    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0) {
        uintptr_t p = reinterpret_cast<uintptr_t>(g_fn_resolve_cult(s, live_scope));
        if (p != 0) { out_ptr = p; return true; }
    }
    return false;
}

inline bool TryReadStaticCultGrp(uint8_t* tb, void* live_scope, uintptr_t& out_ptr) {
    uint8_t* s = tb + 0x68;
    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0) {
        uintptr_t p = reinterpret_cast<uintptr_t>(g_fn_resolve_cult_grp(s, live_scope));
        if (p != 0) { out_ptr = p; return true; }
    }
    return false;
}

inline bool TryReadStaticSubjType(uintptr_t vt, const uint8_t* tb, uintptr_t vt_st2, uintptr_t vt_st1, uintptr_t& out_st) {
    if (vt == vt_st2) {
        uintptr_t st = *reinterpret_cast<const uintptr_t*>(tb + 0x70);
        if (st != 0) { out_st = st; return true; }
    } else if (vt == vt_st1) {
        uintptr_t st = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
        if (st != 0) { out_st = st; return true; }
    }
    return false;
}

void ExtractGovNameConjunction(void* node, bool force_and, int depth, void* live_scope,
                               GovNameExtractAcc& acc,
                               std::unordered_map<uintptr_t, uint32_t>& unindexed_vtbls) {
    if (!node || depth > 10 || acc.perm_false) return;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(node);
    auto* tb = reinterpret_cast<uint8_t*>(node);

    const uintptr_t vt_tag     = g_eu4_base + eu4::RVA_Vtbl_TrigTag;
    const uintptr_t vt_st2     = g_eu4_base + eu4::RVA_Vtbl_TrigSubjOfType;
    const uintptr_t vt_st1     = g_eu4_base + eu4::RVA_Vtbl_TrigSubjOfType1;
    const uintptr_t vt_gov     = g_eu4_base + eu4::RVA_Vtbl_TrigGovernment;
    const uintptr_t vt_relig   = g_eu4_base + eu4::RVA_Vtbl_TrigReligion;
    const uintptr_t vt_relig2  = g_eu4_base + eu4::RVA_Vtbl_TrigRelig2;
    const uintptr_t vt_rg      = g_eu4_base + eu4::RVA_Vtbl_TrigReligGroup;
    const uintptr_t vt_cult    = g_eu4_base + eu4::RVA_Vtbl_TrigCulture;
    const uintptr_t vt_cg      = g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup;
    const uintptr_t vt_gov_and = g_eu4_base + eu4::RVA_Vtbl_GovNameAndTrig;

    bool is_and = force_and || (vt == vt_gov_and) || IsAndTriggerVtbl(vt) ||
                  (vt == g_vtbl_and_bool_wrap && tb[0xA0] == 1);
    if (is_and) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (!arr || cnt <= 0 || cnt > 256) return;
        for (int32_t i = 0; i < cnt; ++i) {
            ExtractGovNameConjunction(arr[i], false, depth + 1, live_scope, acc, unindexed_vtbls);
            if (acc.perm_false) return;
        }
        return;
    }

    if (vt == g_vtbl_trig_always) {
        if (tb[0x68] == 0) acc.perm_false = true;
        return;
    }
    if (vt == g_vtbl_trig_is_subj) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_subj != -1 && acc.req_subj != want) acc.perm_false = true;
        else acc.req_subj = want;
        return;
    }
    uintptr_t st_val = 0;
    if (TryReadStaticSubjType(vt, tb, vt_st2, vt_st1, st_val)) {
        if (acc.req_subj == 0) { acc.perm_false = true; return; }
        acc.req_subj = 1;
        if (!acc.has_st_req) {
            acc.has_st_req = true;
            acc.st_ptrs.push_back(st_val);
        }
        return;
    }
    if (vt == vt_gov) {
        int32_t cat = 0;
        if (!acc.has_gov_req && TryReadStaticGovCat(tb, cat)) {
            acc.has_gov_req = true;
            acc.gov_cats.push_back(cat);
        }
        return;
    }
    if (vt == vt_relig || vt == vt_relig2) {
        uintptr_t rp = 0;
        if (!acc.has_relig_req && TryReadStaticRelig(tb, live_scope, rp)) {
            acc.has_relig_req = true;
            acc.relig_ptrs.push_back(rp);
        }
        return;
    }
    if (vt == vt_rg) {
        uintptr_t rgp = 0;
        if (!acc.has_rg_req && TryReadStaticReligGrp(tb, live_scope, rgp)) {
            acc.has_rg_req = true;
            acc.rg_ptrs.push_back(rgp);
        }
        return;
    }
    if (vt == vt_cult) {
        uintptr_t cp = 0;
        if (!acc.has_cult_req && TryReadStaticCult(tb, live_scope, cp)) {
            acc.has_cult_req = true;
            acc.cult_ptrs.push_back(cp);
        }
        return;
    }
    if (vt == vt_cg) {
        uintptr_t cgp = 0;
        if (!acc.has_cg_req && TryReadStaticCultGrp(tb, live_scope, cgp)) {
            acc.has_cg_req = true;
            acc.cg_ptrs.push_back(cgp);
        }
        return;
    }
    if (vt == g_vtbl_trig_gov_attr) {
        uintptr_t ref_ptr = *reinterpret_cast<const uintptr_t*>(tb + 0x88);
        if (ref_ptr != 0 && !acc.has_ref_req) {
            acc.has_ref_req = true;
            acc.ref_ptrs.push_back(ref_ptr);
        }
        return;
    }
    if (vt == vt_tag) {
        uint64_t t = *reinterpret_cast<const uint64_t*>(tb + 0x48);
        if (((t >> 56) & 0xFF) != 0 && !acc.has_tag_req) {
            acc.has_tag_req = true;
            acc.tag_cids.push_back(static_cast<int32_t>(static_cast<int16_t>(t >> 32)));
        }
        return;
    }
    if (vt == g_vtbl_ctry_flag) {
        if (acc.req_cflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
            uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
            if (fid != 0xFFFFu) acc.req_cflag_id = fid;
        }
        return;
    }
    if (vt == g_vtbl_has_glob_flag) {
        if (acc.req_gflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
            uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
            if (fid != 0xFFFFu) acc.req_gflag_id = fid;
        }
        return;
    }
    if (vt == g_vtbl_has_dlc) {
        if (g_fn_has_dlc_eval && live_scope && !g_fn_has_dlc_eval(node, live_scope, 0, 0)) {
            acc.perm_false = true;
        }
        return;
    }
    if (vt == g_vtbl_has_ctry_mod) {
        uintptr_t mdef = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
        if (mdef != 0 && !acc.has_cmod_req) {
            acc.has_cmod_req = true;
            acc.cmod_ptrs.push_back(mdef);
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigMissionComp) {
        uintptr_t mptr = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
        if (mptr != 0 && !acc.has_mis_req) {
            acc.has_mis_req = true;
            acc.mis_ptrs.push_back(mptr);
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigCurrentAge) {
        uintptr_t aptr = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
        if (aptr != 0 && !acc.has_age_req) {
            acc.has_age_req = true;
            acc.age_ptrs.push_back(aptr);
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigHasInstitution) {
        const uint8_t* inst = *reinterpret_cast<const uint8_t* const*>(tb + 0x68);
        if (inst) {
            int32_t iid = *reinterpret_cast<const int32_t*>(inst + 0x10);
            if (iid >= 0 && iid < 64 && acc.inst_or_mask == 0) {
                acc.inst_or_mask = (1ULL << static_cast<uint32_t>(iid));
            }
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerAdm ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerDip ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerMil) {
        if (tb[0x4F] == 0 && (*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) {
            int32_t req = *reinterpret_cast<const int32_t*>(tb + 0x68);
            if (req > 0) {
                if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerAdm) { if (req > acc.min_adm) acc.min_adm = req; }
                else if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerDip) { if (req > acc.min_dip) acc.min_dip = req; }
                else { if (req > acc.min_mil) acc.min_mil = req; }
            }
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigNumOfCities) {
        if (tb[0x4F] == 0 && (*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) {
            int32_t req = *reinterpret_cast<const int32_t*>(tb + 0x68);
            if (req > acc.min_cities) acc.min_cities = req;
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsYear) {
        int32_t y = *reinterpret_cast<const int32_t*>(tb + 0x68);
        if (y > acc.min_year) acc.min_year = y;
        if (acc.min_year > acc.max_year) acc.perm_false = true;
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigAnyOwnedProv) {
        acc.req_any_owned_prov = true;
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (arr && cnt > 0 && cnt <= 64 && acc.req_owned_bldg_id < 0) {
            const uintptr_t vt_bldg = g_eu4_base + eu4::RVA_Vtbl_TrigHasBuilding;
            for (int32_t i = 0; i < cnt; ++i) {
                void* ch = arr[i];
                if (!ch) continue;
                if (*reinterpret_cast<const uintptr_t*>(ch) == vt_bldg) {
                    const uint8_t* bdef = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(ch) + 0x68);
                    if (bdef) {
                        int32_t bid = *reinterpret_cast<const int32_t*>(bdef + 0x14);
                        if (bid > 0 && bid < 512) {
                            acc.req_owned_bldg_id = bid;
                            break;
                        }
                    }
                }
            }
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigTechLevel) {
        if ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) {
            const uint8_t* tt = *reinterpret_cast<const uint8_t* const*>(tb + 0x70);
            if (tt) {
                int32_t tidx = *reinterpret_cast<const int32_t*>(tt + 0x50);
                int32_t req  = *reinterpret_cast<const int32_t*>(tb + 0x68);
                if (tidx >= 0 && tidx < 3 && req > acc.min_tech[tidx]) {
                    acc.min_tech[tidx] = req;
                }
            }
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsRnw) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        const uint8_t* rnw = gs ? *reinterpret_cast<const uint8_t* const*>(gs + 0x2260) : nullptr;
        if (rnw) {
            bool is_rnw = (*reinterpret_cast<const int32_t*>(rnw + 0xB0) >= 0);
            if (is_rnw != (tb[0x68] != 0)) acc.perm_false = true;
        }
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsFemale) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_female != -1 && acc.req_female != want) acc.perm_false = true;
        else acc.req_female = want;
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigHasConsort) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_consort != -1 && acc.req_consort != want) acc.perm_false = true;
        else acc.req_consort = want;
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsEoC) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_is_eoc != -1 && acc.req_is_eoc != want) acc.perm_false = true;
        else acc.req_is_eoc = want;
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_rev_target != -1 && acc.req_rev_target != want) acc.perm_false = true;
        else acc.req_rev_target = want;
        return;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsAtWar) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_at_war != -1 && acc.req_at_war != want) acc.perm_false = true;
        else acc.req_at_war = want;
        return;
    }
    if (vt == g_vtbl_trig_ai) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_ai != -1 && acc.req_ai != want) acc.perm_false = true;
        else acc.req_ai = want;
        return;
    }
    if (g_vtbl_trig_normal_hist && vt == g_vtbl_trig_normal_hist) {
        if (live_scope) {
            auto* v = *reinterpret_cast<void* const* const*>(node);
            if (!reinterpret_cast<FnTrigEval>(v[0x30 / 8])(node, live_scope, 0, 0)) {
                acc.perm_false = true;
            }
        }
        return;
    }
    if (g_vtbl_trig_is_relig_enabled && vt == g_vtbl_trig_is_relig_enabled) {
        if (live_scope && g_fn_resolve_cult && !acc.req_relig_enabled) {
            uint8_t* s = tb + 0x68;
            if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0) {
                void* r = g_fn_resolve_cult(s, live_scope);
                if (r) {
                    acc.req_relig_enabled = r;
                    acc.req_relig_enabled_want = 1;
                }
            }
        }
        return;
    }
    if (g_vtbl_trig_uses_doom && vt == g_vtbl_trig_uses_doom) {
        int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_uses_doom != -1 && acc.req_uses_doom != want) acc.perm_false = true;
        else acc.req_uses_doom = want;
        return;
    }
    if (vt == g_vtbl_not) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (arr && cnt == 1 && arr[0]) {
            uintptr_t cvt = *reinterpret_cast<const uintptr_t*>(arr[0]);
            auto* ctb = reinterpret_cast<const uint8_t*>(arr[0]);
            if (cvt == g_vtbl_trig_is_subj) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_subj != -1 && acc.req_subj != want) acc.perm_false = true;
                else acc.req_subj = want;
            } else if (cvt == g_eu4_base + eu4::RVA_Vtbl_TrigIsYear) {
                int32_t y = *reinterpret_cast<const int32_t*>(ctb + 0x68) - 1;
                if (y < acc.max_year) acc.max_year = y;
                if (acc.min_year > acc.max_year) acc.perm_false = true;
            } else if (cvt == g_eu4_base + eu4::RVA_Vtbl_TrigIsEoC) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_is_eoc != -1 && acc.req_is_eoc != want) acc.perm_false = true;
                else acc.req_is_eoc = want;
            } else if (cvt == g_eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_rev_target != -1 && acc.req_rev_target != want) acc.perm_false = true;
                else acc.req_rev_target = want;
            } else if (cvt == g_eu4_base + eu4::RVA_Vtbl_TrigIsAtWar) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_at_war != -1 && acc.req_at_war != want) acc.perm_false = true;
                else acc.req_at_war = want;
            } else if (cvt == g_vtbl_trig_ai) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_ai != -1 && acc.req_ai != want) acc.perm_false = true;
                else acc.req_ai = want;
            } else if (cvt == g_vtbl_has_glob_flag) {
                if (acc.forb_gflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(ctb + 0x80) == 0ULL) {
                    const uint16_t fid = *reinterpret_cast<const uint16_t*>(ctb + 0x68);
                    if (fid != 0xFFFFu) acc.forb_gflag_id = fid;
                }
            } else if (cvt == g_vtbl_ctry_flag) {
                if (acc.forb_cflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(ctb + 0x80) == 0ULL) {
                    const uint16_t fid = *reinterpret_cast<const uint16_t*>(ctb + 0x68);
                    if (fid != 0xFFFFu) acc.forb_cflag_id = fid;
                }
            } else if (g_vtbl_trig_uses_doom && cvt == g_vtbl_trig_uses_doom) {
                int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_uses_doom != -1 && acc.req_uses_doom != want) acc.perm_false = true;
                else acc.req_uses_doom = want;
            } else if (g_vtbl_trig_normal_hist && cvt == g_vtbl_trig_normal_hist) {
                if (live_scope) {
                    auto* cv = *reinterpret_cast<void* const* const*>(arr[0]);
                    if (reinterpret_cast<FnTrigEval>(cv[0x30 / 8])(arr[0], live_scope, 0, 0)) {
                        acc.perm_false = true;
                    }
                }
            } else if (g_vtbl_trig_is_relig_enabled && cvt == g_vtbl_trig_is_relig_enabled) {
                if (live_scope && g_fn_resolve_cult && !acc.req_relig_enabled) {
                    uint8_t* s = reinterpret_cast<uint8_t*>(arr[0]) + 0x68;
                    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0) {
                        void* r = g_fn_resolve_cult(s, live_scope);
                        if (r) {
                            acc.req_relig_enabled = r;
                            acc.req_relig_enabled_want = 0;
                        }
                    }
                }
            }
        }
        return;
    }
    if (vt == g_vtbl_or) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (!arr || cnt <= 0 || cnt > 64) return;
        bool all_tag = true, all_gov = true, all_ref = true, all_st = true;
        bool all_relig = true, all_rg = true, all_cult = true, all_cg = true;
        bool all_cmod = true, all_mis = true, all_age = true, all_inst = true;
        bool all_req_owned = true;
        std::vector<int32_t>   tmp_tags, tmp_govs;
        std::vector<uintptr_t> tmp_refs, tmp_sts, tmp_religs, tmp_rgs, tmp_cults, tmp_cgs;
        std::vector<uintptr_t> tmp_cmods, tmp_miss, tmp_ages;
        uint64_t tmp_inst_mask = 0;
        const uintptr_t vt_mis  = g_eu4_base + eu4::RVA_Vtbl_TrigMissionComp;
        const uintptr_t vt_age  = g_eu4_base + eu4::RVA_Vtbl_TrigCurrentAge;
        const uintptr_t vt_inst = g_eu4_base + eu4::RVA_Vtbl_TrigHasInstitution;
        const uintptr_t vt_any_owned = g_eu4_base + eu4::RVA_Vtbl_TrigAnyOwnedProv;
        const uintptr_t vt_num_cit   = g_eu4_base + eu4::RVA_Vtbl_TrigNumOfCities;
        for (int32_t i = 0; i < cnt; ++i) {
            void* ch = arr[i];
            if (!ch) { all_tag = all_gov = all_ref = all_st = all_relig = all_rg = all_cult = all_cg = all_cmod = all_mis = all_age = all_inst = all_req_owned = false; break; }
            uintptr_t cvt = *reinterpret_cast<const uintptr_t*>(ch);
            auto* ctb = reinterpret_cast<uint8_t*>(ch);
            if (all_req_owned) {
                const bool branch_owned =
                    (cvt == vt_any_owned) ||
                    (cvt == vt_num_cit && ctb[0x4F] == 0 &&
                     (*reinterpret_cast<const uint32_t*>(ctb + 0x60) & 0x4000u) == 0 &&
                     *reinterpret_cast<const int32_t*>(ctb + 0x68) >= 1);
                if (!branch_owned) all_req_owned = false;
            }
            if (all_tag) {
                if (cvt == vt_tag && (((*reinterpret_cast<const uint64_t*>(ctb + 0x48)) >> 56) & 0xFF) != 0)
                    tmp_tags.push_back(static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(ctb + 0x48)) >> 32)));
                else all_tag = false;
            }
            if (all_gov) {
                int32_t cat = 0;
                if (cvt == vt_gov && TryReadStaticGovCat(ctb, cat)) tmp_govs.push_back(cat);
                else all_gov = false;
            }
            if (all_ref) {
                if (cvt == g_vtbl_trig_gov_attr && *reinterpret_cast<const uintptr_t*>(ctb + 0x88) != 0)
                    tmp_refs.push_back(*reinterpret_cast<const uintptr_t*>(ctb + 0x88));
                else all_ref = false;
            }
            if (all_st) {
                uintptr_t st = 0;
                if (TryReadStaticSubjType(cvt, ctb, vt_st2, vt_st1, st)) tmp_sts.push_back(st);
                else all_st = false;
            }
            if (all_relig) {
                uintptr_t rp = 0;
                if ((cvt == vt_relig || cvt == vt_relig2) && TryReadStaticRelig(ctb, live_scope, rp)) tmp_religs.push_back(rp);
                else all_relig = false;
            }
            if (all_rg) {
                uintptr_t rgp = 0;
                if (cvt == vt_rg && TryReadStaticReligGrp(ctb, live_scope, rgp)) tmp_rgs.push_back(rgp);
                else all_rg = false;
            }
            if (all_cult) {
                uintptr_t cp = 0;
                if (cvt == vt_cult && TryReadStaticCult(ctb, live_scope, cp)) tmp_cults.push_back(cp);
                else all_cult = false;
            }
            if (all_cg) {
                uintptr_t cgp = 0;
                if (cvt == vt_cg && TryReadStaticCultGrp(ctb, live_scope, cgp)) tmp_cgs.push_back(cgp);
                else all_cg = false;
            }
            if (all_cmod) {
                uintptr_t md = *reinterpret_cast<const uintptr_t*>(ctb + 0x68);
                if (cvt == g_vtbl_has_ctry_mod && md != 0) tmp_cmods.push_back(md);
                else all_cmod = false;
            }
            if (all_mis) {
                uintptr_t mp = *reinterpret_cast<const uintptr_t*>(ctb + 0x68);
                if (cvt == vt_mis && mp != 0) tmp_miss.push_back(mp);
                else all_mis = false;
            }
            if (all_age) {
                uintptr_t ap = *reinterpret_cast<const uintptr_t*>(ctb + 0x68);
                if (cvt == vt_age && ap != 0) tmp_ages.push_back(ap);
                else all_age = false;
            }
            if (all_inst) {
                if (cvt == vt_inst) {
                    const uint8_t* inst = *reinterpret_cast<const uint8_t* const*>(ctb + 0x68);
                    int32_t iid = inst ? *reinterpret_cast<const int32_t*>(inst + 0x10) : -1;
                    if (iid >= 0 && iid < 64) tmp_inst_mask |= (1ULL << static_cast<uint32_t>(iid));
                    else all_inst = false;
                } else all_inst = false;
            }
            if (!all_tag && !all_gov && !all_ref && !all_st && !all_relig && !all_rg && !all_cult && !all_cg &&
                !all_cmod && !all_mis && !all_age && !all_inst && !all_req_owned) break;
        }
        if (all_req_owned) acc.req_any_owned_prov = true;
        if (all_tag && !tmp_tags.empty() && !acc.has_tag_req)         { acc.has_tag_req = true;   acc.tag_cids = std::move(tmp_tags); }
        else if (all_gov && !tmp_govs.empty() && !acc.has_gov_req)    { acc.has_gov_req = true;   acc.gov_cats = std::move(tmp_govs); }
        else if (all_ref && !tmp_refs.empty() && !acc.has_ref_req)    { acc.has_ref_req = true;   acc.ref_ptrs = std::move(tmp_refs); }
        else if (all_st && !tmp_sts.empty() && !acc.has_st_req) {
            if (acc.req_subj == 0) { acc.perm_false = true; return; }
            acc.req_subj = 1; acc.has_st_req = true; acc.st_ptrs = std::move(tmp_sts);
        }
        else if (all_relig && !tmp_religs.empty() && !acc.has_relig_req) { acc.has_relig_req = true; acc.relig_ptrs = std::move(tmp_religs); }
        else if (all_rg && !tmp_rgs.empty() && !acc.has_rg_req)          { acc.has_rg_req = true;    acc.rg_ptrs = std::move(tmp_rgs); }
        else if (all_cult && !tmp_cults.empty() && !acc.has_cult_req)    { acc.has_cult_req = true;  acc.cult_ptrs = std::move(tmp_cults); }
        else if (all_cg && !tmp_cgs.empty() && !acc.has_cg_req)          { acc.has_cg_req = true;    acc.cg_ptrs = std::move(tmp_cgs); }
        else if (all_cmod && !tmp_cmods.empty() && !acc.has_cmod_req)    { acc.has_cmod_req = true;  acc.cmod_ptrs = std::move(tmp_cmods); }
        else if (all_mis && !tmp_miss.empty() && !acc.has_mis_req)       { acc.has_mis_req = true;   acc.mis_ptrs = std::move(tmp_miss); }
        else if (all_age && !tmp_ages.empty() && !acc.has_age_req)       { acc.has_age_req = true;   acc.age_ptrs = std::move(tmp_ages); }
        else if (all_inst && tmp_inst_mask != 0 && acc.inst_or_mask == 0){ acc.inst_or_mask = tmp_inst_mask; }
        return;
    }

    ++unindexed_vtbls[vt - g_eu4_base];
}

SRWLOCK g_gov_idx_lock = SRWLOCK_INIT;

bool EnsureGovNameIndex(void* const* beg, uint32_t n, void* live_scope) {
    if (!beg || n == 0 || n > 4096) return false;
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    int32_t st = g_gov_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_gov_idx.beg == beg && g_gov_idx.n == n && g_gov_idx.built_session == cur_ses) return true;

    AcquireSRWLockExclusive(&g_gov_idx_lock);
    st = g_gov_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_gov_idx.beg == beg && g_gov_idx.n == n && g_gov_idx.built_session == cur_ses) {
        ReleaseSRWLockExclusive(&g_gov_idx_lock);
        return true;
    }
    g_gov_idx_state.store(1, std::memory_order_release);

    const uint32_t W = (n + 63u) >> 6;
    g_gov_idx.beg = beg;
    g_gov_idx.n = n;
    g_gov_idx.w = W;
    g_gov_idx.built_session = cur_ses;
    g_gov_idx.entries = std::vector<GovNameEntry>(n);
    g_gov_idx.mask_valid.assign(W, 0);
    g_gov_idx.mask_any_tag.assign(W, 0);
    g_gov_idx.mask_subj_0.assign(W, 0);
    g_gov_idx.mask_subj_1.assign(W, 0);
    g_gov_idx.mask_any_subj_type.assign(W, 0);
    g_gov_idx.mask_no_reform.assign(W, 0);
    g_gov_idx.mask_any_gov.assign(W, 0);
    g_gov_idx.mask_any_relig.assign(W, 0);
    g_gov_idx.mask_any_rg.assign(W, 0);
    g_gov_idx.mask_any_cult.assign(W, 0);
    g_gov_idx.mask_any_cg.assign(W, 0);
    g_gov_idx.tag_masks.clear();
    g_gov_idx.gov_cat_masks.clear();
    g_gov_idx.subj_type_masks.clear();
    g_gov_idx.reform_masks.clear();
    g_gov_idx.relig_masks.clear();
    g_gov_idx.rg_masks.clear();
    g_gov_idx.cult_masks.clear();
    g_gov_idx.cg_masks.clear();

    uint32_t valid_cnt = 0, tag_filt = 0, gov_filt = 0, ref_filt = 0, subj_filt = 0;
    uint32_t rel_filt = 0, rg_filt = 0, cult_filt = 0, cg_filt = 0, cflag_filt = 0;
    std::unordered_map<uintptr_t, uint32_t> unindexed_vtbls;

    for (uint32_t i = 0; i < n; ++i) {
        void* obj = beg[i];
        GovNameEntry& e = g_gov_idx.entries[i];
        e.obj = obj;
        if (!obj) continue;
        auto* vt = *reinterpret_cast<void* const* const*>(obj);
        auto vfn40 = reinterpret_cast<FnBool1>(vt[0x40 / 8]);
        if (!vfn40(obj)) continue;

        auto* gb = reinterpret_cast<uint8_t*>(obj);
        int32_t cnt = *reinterpret_cast<const int32_t*>(gb + 0xEC);
        GovNameExtractAcc acc{};
        if (cnt <= 0) {
            e.const_true = 1;
            e.comp_state.store(2, std::memory_order_relaxed);
        } else {
            ExtractGovNameConjunction(gb + 0xD8, true, 0, live_scope, acc, unindexed_vtbls);
            if (acc.perm_false) continue;
        }

        ++valid_cnt;
        SetBit64(g_gov_idx.mask_valid, i);
        e.req_cflag_id = acc.req_cflag_id;
        if (acc.req_cflag_id != 0xFFFFu) ++cflag_filt;

        IndexMaskKeys(acc.has_tag_req, acc.tag_cids, W, i, g_gov_idx.tag_masks, g_gov_idx.mask_any_tag, &tag_filt);
        IndexMaskKeys(acc.has_gov_req, acc.gov_cats, W, i, g_gov_idx.gov_cat_masks, g_gov_idx.mask_any_gov, &gov_filt);
        if (acc.req_subj != 1) SetBit64(g_gov_idx.mask_subj_0, i);
        if (acc.req_subj != 0) SetBit64(g_gov_idx.mask_subj_1, i);
        if (acc.req_subj != -1) ++subj_filt;
        IndexMaskKeys(acc.has_st_req,    acc.st_ptrs,    W, i, g_gov_idx.subj_type_masks, g_gov_idx.mask_any_subj_type);
        IndexMaskKeys(acc.has_ref_req,   acc.ref_ptrs,   W, i, g_gov_idx.reform_masks,    g_gov_idx.mask_no_reform,     &ref_filt);
        IndexMaskKeys(acc.has_relig_req, acc.relig_ptrs, W, i, g_gov_idx.relig_masks,     g_gov_idx.mask_any_relig,     &rel_filt);
        IndexMaskKeys(acc.has_rg_req,    acc.rg_ptrs,    W, i, g_gov_idx.rg_masks,        g_gov_idx.mask_any_rg,        &rg_filt);
        IndexMaskKeys(acc.has_cult_req,  acc.cult_ptrs,  W, i, g_gov_idx.cult_masks,      g_gov_idx.mask_any_cult,      &cult_filt);
        IndexMaskKeys(acc.has_cg_req,    acc.cg_ptrs,    W, i, g_gov_idx.cg_masks,        g_gov_idx.mask_any_cg,        &cg_filt);
    }

    g_govname_total_entries = n;
    g_gov_idx_state.store(2, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_gov_idx_lock);

    if (g_cfg.log_bench) {
        char ubuf[200];
        FormatTopUnindexedVtbls(unindexed_vtbls, ubuf, sizeof(ubuf));
        char buf[460];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [GovName K-SWI 10D] N=%u (valid=%u, tag=%u, gov=%u, ref=%u, subj=%u, rel=%u, rg=%u, cult=%u, cg=%u, cf=%u) | other=[%s]",
                    n, valid_cnt, tag_filt, gov_filt, ref_filt, subj_filt, rel_filt, rg_filt, cult_filt, cg_filt, cflag_filt, ubuf);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
    return true;
}

void* __fastcall GovNameFastSelect(void* self_c_void, void* scope) {
    void* list_obj = g_fn_get_all_gov_names();
    if (!list_obj) return nullptr;
    auto* beg = *reinterpret_cast<void* const* const*>(reinterpret_cast<const uint8_t*>(list_obj) + 0x10);
    auto* end = *reinterpret_cast<void* const* const*>(reinterpret_cast<const uint8_t*>(list_obj) + 0x18);
    if (!beg || end <= beg) return nullptr;
    const uint32_t n = static_cast<uint32_t>(end - beg);

    if (t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || !self_c_void || AnyFlatBypass() || FastGetLocalVarDepth() > 0 ||
        !EnsureGovNameIndex(beg, n, scope)) {
        return EvalGovNameBruteForce(beg, n, scope);
    }

    LARGE_INTEGER q0{}, q1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    const auto* self_c = reinterpret_cast<const uint8_t*>(self_c_void);
    const int16_t this_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(self_c + 0x20)) >> 32);
    const bool is_subj = (self_c[0x18F7] != 0);
    const uintptr_t subj_type = is_subj ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(self_c_void)) : 0;

    void* ctry_gov = g_fn_get_country_gov(self_c_void);
    const int32_t my_gov_cat = ctry_gov ? g_fn_get_gov_cat(ctry_gov) : -1;
    const uintptr_t my_relig = *reinterpret_cast<const uintptr_t*>(self_c + 0x1228);
    const uintptr_t my_rg    = my_relig ? *reinterpret_cast<const uintptr_t*>(my_relig + 0x88) : 0;
    const uintptr_t my_cult  = *reinterpret_cast<const uintptr_t*>(self_c + 0xF30);
    const uintptr_t my_cg    = my_cult  ? *reinterpret_cast<const uintptr_t*>(my_cult + 0xD8) : 0;

    const uint64_t* ref_bits[32];
    uint32_t nref_hit = 0;
    const bool ref_overflow = !ForEachCountryReform(self_c, [&](uintptr_t rp) {
        if (const uint64_t* rb = FindMaskPtr(g_gov_idx.reform_masks, rp)) {
            ref_bits[nref_hit++] = rb;
        }
        return true;
    });

    const uint64_t* tag_bits   = FindMaskI32(g_gov_idx.tag_masks, static_cast<int32_t>(this_cid));
    const uint64_t* gov_bits   = FindMaskI32(g_gov_idx.gov_cat_masks, my_gov_cat);
    const uint64_t* st_bits    = is_subj ? FindMaskPtr(g_gov_idx.subj_type_masks, subj_type) : nullptr;
    const uint64_t* rel_bits   = FindMaskPtr(g_gov_idx.relig_masks, my_relig);
    const uint64_t* rg_bits    = FindMaskPtr(g_gov_idx.rg_masks, my_rg);
    const uint64_t* cult_bits  = FindMaskPtr(g_gov_idx.cult_masks, my_cult);
    const uint64_t* cg_bits    = FindMaskPtr(g_gov_idx.cg_masks, my_cg);

    const uint32_t W = g_gov_idx.w;
    const uint64_t* m_any_tag   = g_gov_idx.mask_any_tag.data();
    const uint64_t* m_any_gov   = g_gov_idx.mask_any_gov.data();
    const uint64_t* m_subj      = is_subj ? g_gov_idx.mask_subj_1.data() : g_gov_idx.mask_subj_0.data();
    const uint64_t* m_any_st    = g_gov_idx.mask_any_subj_type.data();
    const uint64_t* m_no_ref    = g_gov_idx.mask_no_reform.data();
    const uint64_t* m_any_relig = g_gov_idx.mask_any_relig.data();
    const uint64_t* m_any_rg    = g_gov_idx.mask_any_rg.data();
    const uint64_t* m_any_cult  = g_gov_idx.mask_any_cult.data();
    const uint64_t* m_any_cg    = g_gov_idx.mask_any_cg.data();
    GovNameEntry* entries = g_gov_idx.entries.data();

    void* winner = nullptr;
    uint64_t cands = 0;

    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = m_any_tag[w];
        if (tag_bits) bits |= tag_bits[w];
        bits &= m_subj[w];
        if (!bits) continue;

        {
            uint64_t gb = m_any_gov[w];
            if (gov_bits) gb |= gov_bits[w];
            bits &= gb;
            if (!bits) continue;
        }
        {
            uint64_t rb = m_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
            if (!bits) continue;
        }
        {
            uint64_t rgb = m_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
            if (!bits) continue;
        }
        {
            uint64_t cb = m_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
            if (!bits) continue;
        }
        {
            uint64_t cgb = m_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
            if (!bits) continue;
        }
        if (is_subj) {
            uint64_t sb = m_any_st[w];
            if (st_bits) sb |= st_bits[w];
            bits &= sb;
            if (!bits) continue;
        }
        if (!ref_overflow) {
            uint64_t rf = m_no_ref[w];
            for (uint32_t r = 0; r < nref_hit; ++r) rf |= ref_bits[r][w];
            bits &= rf;
            if (!bits) continue;
        }

        while (bits) {
            unsigned long b = 0;
            _BitScanForward64(&b, bits);
            bits &= (bits - 1);
            const uint32_t idx = (w << 6) | static_cast<uint32_t>(b);
            GovNameEntry& e = entries[idx];
            if (e.req_cflag_id != 0xFFFFu && !CheckCountryFlagSimd(this_cid, e.req_cflag_id)) {
                continue;
            }
            ++cands;
            uint8_t cs = e.comp_state.load(std::memory_order_acquire);
            if (cs == 0) {
                uint8_t exp = 0;
                if (e.comp_state.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
                    CompiledTrigger* ct = GetOrCompileTrigger(reinterpret_cast<uint8_t*>(e.obj) + 0xD8, true, true);
                    e.ct = ct;
                    if (ct && ct->const_result == 2) e.const_true = 1;
                    e.comp_state.store(2, std::memory_order_release);
                    cs = 2;
                } else {
                    cs = e.comp_state.load(std::memory_order_acquire);
                }
            }
            if (cs == 2 && e.const_true) {
                winner = e.obj;
                goto found_winner;
            }
            bool match = (cs == 2 && e.ct) ? EvalCompiledTrigger(e.ct, scope) : EvalGovNameNative(e.obj, scope);
            if (match) {
                winner = e.obj;
                goto found_winner;
            }
        }
    }

found_winner:
    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_govname_calls.fetch_add(1, std::memory_order_relaxed);
        g_govname_cands.fetch_add(cands, std::memory_order_relaxed);
        g_govname_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    }

    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        void* orig_w = EvalGovNameBruteForce(beg, n, scope);
        t_force_native_trig = prev_force;
        --t_in_trig_verify;
        RecordTrigVerify("GovName", self_c_void, winner == orig_w, true);
        return orig_w;
    }
    return winner;
}

void* EmitGovNameFastStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<unsigned char*>(perf_hook::AllocNearStub(64));
    if (!buf) return nullptr;
    size_t n = 0;
    auto b   = [&](uint8_t v)  { buf[n++] = v; };
    auto u64 = [&](uint64_t v) { memcpy(buf + n, &v, 8); n += 8; };
    auto i32 = [&](int32_t v)  { memcpy(buf + n, &v, 4); n += 4; };

    b(0x4C); b(0x89); b(0xE9);
    b(0x48); b(0x8D); b(0x54); b(0x24); b(0x30);
    b(0x48); b(0x83); b(0xEC); b(0x20);
    b(0x48); b(0xB8); u64(reinterpret_cast<uint64_t>(&GovNameFastSelect));
    b(0xFF); b(0xD0);
    b(0x48); b(0x83); b(0xC4); b(0x20);
    b(0x48); b(0x85); b(0xC0);
    b(0x74); b(0x07);
    b(0x49); b(0x89); b(0x85); i32(0x2720);
    int64_t rel = static_cast<int64_t>(eu4_base + eu4::RVA_UpdateGovName_Exit) -
                  static_cast<int64_t>(reinterpret_cast<uintptr_t>(buf + n + 5));
    b(0xE9); i32(static_cast<int32_t>(rel));

    FlushInstructionCache(GetCurrentProcess(), buf, n);
    return buf;
}

struct DisasterModEntry {
    uint8_t*         ptr  = nullptr;
    CompiledTrigger* ct   = nullptr;
    int32_t          val  = 0;
    uint8_t          cres = 0;
};

struct DisasterEntry {
    void*            obj = nullptr;
    CompiledTrigger* ct_pot   = nullptr;
    CompiledTrigger* ct_start = nullptr;
    CompiledTrigger* ct_stop  = nullptr;
    CompiledTrigger* ct_end   = nullptr;
    uint8_t          c_pot    = 0;
    uint8_t          c_start  = 0;
    uint8_t          c_stop   = 0;
    uint8_t          c_end    = 0;
    uint16_t         req_cflag_id = 0xFFFFu;
    uint16_t         req_gflag_id = 0xFFFFu;
    void*            req_relig_enabled = nullptr;
    int8_t           req_relig_enabled_want = -1;
    int32_t          min_year = -1000000;
    int32_t          max_year =  1000000;
    int32_t          min_cities = 0;
    uint16_t         start_req_cflag_id = 0xFFFFu;
    uint16_t         start_req_gflag_id = 0xFFFFu;
    void*            start_req_relig_enabled = nullptr;
    int8_t           start_req_relig_enabled_want = -1;
    int32_t          start_min_year = -1000000;
    int32_t          start_max_year =  1000000;
    int32_t          start_min_cities = 0;
    std::atomic<uint8_t> comp_state{0};
    std::atomic<uint8_t> mods_state{0};
    std::vector<DisasterModEntry> prog_mods;
    std::vector<DisasterModEntry> dec_mods;
};

struct DisasterBitsetIndex {
    void* const* beg = nullptr;
    uint32_t     n = 0;
    uint32_t     w = 0;
    uint64_t     built_session = 0;
    DisasterEntry* entries = nullptr;
    std::unordered_map<void*, uint32_t> ptr_to_idx;
    std::vector<uint64_t> mask_valid;
    std::vector<uint64_t> mask_any_tag;
    std::vector<uint64_t> mask_subj_0;
    std::vector<uint64_t> mask_subj_1;
    std::vector<uint64_t> mask_doom_0;
    std::vector<uint64_t> mask_doom_1;
    std::vector<uint64_t> mask_war_0;
    std::vector<uint64_t> mask_war_1;
    std::vector<uint64_t> mask_any_subj_type;
    std::vector<uint64_t> mask_no_reform;
    std::vector<uint64_t> mask_any_gov;
    std::vector<uint64_t> mask_any_relig;
    std::vector<uint64_t> mask_any_rg;
    std::vector<uint64_t> mask_any_cult;
    std::vector<uint64_t> mask_any_cg;
    std::unordered_map<int32_t, std::vector<uint64_t>>   tag_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   gov_cat_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> subj_type_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> reform_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cg_masks;

    // Parallel can_start (+0xB0) K-SWI masks (applied strictly when proging[i] == 0).
    std::vector<uint64_t> start_mask_valid;
    std::vector<uint64_t> start_mask_any_tag;
    std::vector<uint64_t> start_mask_subj_0;
    std::vector<uint64_t> start_mask_subj_1;
    std::vector<uint64_t> start_mask_doom_0;
    std::vector<uint64_t> start_mask_doom_1;
    std::vector<uint64_t> start_mask_war_0;
    std::vector<uint64_t> start_mask_war_1;
    std::vector<uint64_t> start_mask_no_reform;
    std::vector<uint64_t> start_mask_any_gov;
    std::vector<uint64_t> start_mask_any_relig;
    std::vector<uint64_t> start_mask_any_rg;
    std::vector<uint64_t> start_mask_any_cult;
    std::vector<uint64_t> start_mask_any_cg;
    std::unordered_map<int32_t, std::vector<uint64_t>>   start_tag_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   start_gov_cat_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> start_reform_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> start_relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> start_rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> start_cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> start_cg_masks;
};

DisasterBitsetIndex g_dis_idx;
std::atomic<int32_t> g_dis_idx_state{0};

__forceinline bool EvalRawAndTriggerArray(const uint8_t* trig_obj, void* sc) {
    auto* arr = *reinterpret_cast<void* const* const*>(trig_obj + 0x08);
    const int32_t cnt = *reinterpret_cast<const int32_t*>(trig_obj + 0x14);
    return EvalNativeTriggerChildren(arr, cnt, sc);
}

__forceinline void CompileOneAndField(uint8_t* trig_obj, CompiledTrigger*& out_ct, uint8_t& out_c) {
    const int32_t cnt = *reinterpret_cast<const int32_t*>(trig_obj + 0x14);
    if (cnt <= 0) {
        out_ct = nullptr;
        out_c  = 2;
        return;
    }
    out_ct = GetOrCompileTrigger(trig_obj, true, true);
    out_c  = out_ct ? out_ct->const_result : 0;
}

__forceinline bool EvalCachedAndField(uint8_t* trig_obj, CompiledTrigger* ct, uint8_t cres, void* sc) {
    if (cres == 1) return false;
    if (cres == 2) return true;
    return ct ? EvalCompiledTrigger(ct, sc) : EvalRawAndTriggerArray(trig_obj, sc);
}

void EnsureDisasterEntryCompiled(DisasterEntry& e) {
    uint8_t cs = e.comp_state.load(std::memory_order_acquire);
    if (cs == 2) return;
    uint8_t exp = 0;
    if (e.comp_state.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
        auto* db = reinterpret_cast<uint8_t*>(e.obj);
        CompileOneAndField(db + 0x38,  e.ct_pot,   e.c_pot);
        CompileOneAndField(db + 0xB0,  e.ct_start, e.c_start);
        CompileOneAndField(db + 0x128, e.ct_stop,  e.c_stop);
        CompileOneAndField(db + 0x1A0, e.ct_end,   e.c_end);
        e.comp_state.store(2, std::memory_order_release);
    } else {
        while (e.comp_state.load(std::memory_order_acquire) != 2) { _mm_pause(); }
    }
}

void EnsureDisasterModsCompiled(DisasterEntry& e) {
    uint8_t ms = e.mods_state.load(std::memory_order_acquire);
    if (ms == 2) return;
    uint8_t exp = 0;
    if (e.mods_state.compare_exchange_strong(exp, 1, std::memory_order_acq_rel)) {
        auto* db = reinterpret_cast<uint8_t*>(e.obj);
        auto build_vec = [](uint8_t* b, uint8_t* end, std::vector<DisasterModEntry>& out) {
            for (uint8_t* m = b; m < end; m += 0xF0) {
                DisasterModEntry me{};
                me.ptr = m;
                me.val = *reinterpret_cast<const int32_t*>(m + 0x68);
                CompileOneAndField(m, me.ct, me.cres);
                out.push_back(me);
            }
        };
        build_vec(*reinterpret_cast<uint8_t* const*>(db + 0x4C8),
                  *reinterpret_cast<uint8_t* const*>(db + 0x4D0), e.prog_mods);
        build_vec(*reinterpret_cast<uint8_t* const*>(db + 0x500),
                  *reinterpret_cast<uint8_t* const*>(db + 0x508), e.dec_mods);
        e.mods_state.store(2, std::memory_order_release);
    } else {
        while (e.mods_state.load(std::memory_order_acquire) != 2) { _mm_pause(); }
    }
}

SRWLOCK g_dis_idx_lock = SRWLOCK_INIT;
std::vector<DisasterEntry*> g_retired_dis_entries;

bool EnsureDisasterIndex(void* const* beg, uint32_t n, void* live_scope) {
    if (!beg || n == 0 || n > 4096) return false;
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    int32_t st = g_dis_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_dis_idx.beg == beg && g_dis_idx.n == n && g_dis_idx.built_session == cur_ses) return true;
    AcquireSRWLockExclusive(&g_dis_idx_lock);
    st = g_dis_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_dis_idx.beg == beg && g_dis_idx.n == n && g_dis_idx.built_session == cur_ses) {
        ReleaseSRWLockExclusive(&g_dis_idx_lock);
        return true;
    }
    g_dis_idx_state.store(1, std::memory_order_release);

    const uint32_t W = (n + 63u) >> 6;
    g_dis_idx.beg = beg;
    g_dis_idx.n   = n;
    g_dis_idx.w   = W;
    g_dis_idx.built_session = cur_ses;
    if (g_dis_idx.entries) {
        g_retired_dis_entries.push_back(g_dis_idx.entries);
    }
    g_dis_idx.entries = new DisasterEntry[n]();
    g_dis_idx.ptr_to_idx.clear();
    g_dis_idx.mask_valid.assign(W, 0ULL);
    g_dis_idx.mask_any_tag.assign(W, 0ULL);
    g_dis_idx.mask_subj_0.assign(W, 0ULL);
    g_dis_idx.mask_subj_1.assign(W, 0ULL);
    g_dis_idx.mask_doom_0.assign(W, 0ULL);
    g_dis_idx.mask_doom_1.assign(W, 0ULL);
    g_dis_idx.mask_war_0.assign(W, 0ULL);
    g_dis_idx.mask_war_1.assign(W, 0ULL);
    g_dis_idx.mask_any_subj_type.assign(W, 0ULL);
    g_dis_idx.mask_no_reform.assign(W, 0ULL);
    g_dis_idx.mask_any_gov.assign(W, 0ULL);
    g_dis_idx.mask_any_relig.assign(W, 0ULL);
    g_dis_idx.mask_any_rg.assign(W, 0ULL);
    g_dis_idx.mask_any_cult.assign(W, 0ULL);
    g_dis_idx.mask_any_cg.assign(W, 0ULL);
    g_dis_idx.tag_masks.clear();
    g_dis_idx.gov_cat_masks.clear();
    g_dis_idx.subj_type_masks.clear();
    g_dis_idx.reform_masks.clear();
    g_dis_idx.relig_masks.clear();
    g_dis_idx.rg_masks.clear();
    g_dis_idx.cult_masks.clear();
    g_dis_idx.cg_masks.clear();

    g_dis_idx.start_mask_valid.assign(W, 0ULL);
    g_dis_idx.start_mask_any_tag.assign(W, 0ULL);
    g_dis_idx.start_mask_subj_0.assign(W, 0ULL);
    g_dis_idx.start_mask_subj_1.assign(W, 0ULL);
    g_dis_idx.start_mask_doom_0.assign(W, 0ULL);
    g_dis_idx.start_mask_doom_1.assign(W, 0ULL);
    g_dis_idx.start_mask_war_0.assign(W, 0ULL);
    g_dis_idx.start_mask_war_1.assign(W, 0ULL);
    g_dis_idx.start_mask_no_reform.assign(W, 0ULL);
    g_dis_idx.start_mask_any_gov.assign(W, 0ULL);
    g_dis_idx.start_mask_any_relig.assign(W, 0ULL);
    g_dis_idx.start_mask_any_rg.assign(W, 0ULL);
    g_dis_idx.start_mask_any_cult.assign(W, 0ULL);
    g_dis_idx.start_mask_any_cg.assign(W, 0ULL);
    g_dis_idx.start_tag_masks.clear();
    g_dis_idx.start_gov_cat_masks.clear();
    g_dis_idx.start_reform_masks.clear();
    g_dis_idx.start_relig_masks.clear();
    g_dis_idx.start_rg_masks.clear();
    g_dis_idx.start_cult_masks.clear();
    g_dis_idx.start_cg_masks.clear();

    std::unordered_map<uintptr_t, uint32_t> unindexed_vtbls;
    std::unordered_map<uintptr_t, uint32_t> start_unindexed_vtbls;
    uint32_t cnt_valid = 0, cnt_tag = 0, cnt_gov = 0, cnt_ref = 0, cnt_subj = 0;
    uint32_t cnt_rel = 0, cnt_rg = 0, cnt_cult = 0, cnt_cg = 0, cnt_cf = 0;
    uint32_t cnt_doom = 0, cnt_relen = 0, cnt_start_idx = 0;

    for (uint32_t i = 0; i < n; ++i) {
        void* obj = beg[i];
        DisasterEntry& ent = g_dis_idx.entries[i];
        ent.obj = obj;
        if (!obj) continue;
        g_dis_idx.ptr_to_idx[obj] = i;

        GovNameExtractAcc acc{};
        ExtractGovNameConjunction(reinterpret_cast<uint8_t*>(obj) + 0x38, true, 0, live_scope, acc, unindexed_vtbls);
        if (acc.perm_false) continue;

        ++cnt_valid;
        SetBit64(g_dis_idx.mask_valid, i);

        IndexMaskKeys(acc.has_tag_req, acc.tag_cids, W, i, g_dis_idx.tag_masks, g_dis_idx.mask_any_tag, &cnt_tag);
        IndexMaskKeys(acc.has_gov_req, acc.gov_cats, W, i, g_dis_idx.gov_cat_masks, g_dis_idx.mask_any_gov, &cnt_gov);

        if (acc.req_subj == 0) { ++cnt_subj; SetBit64(g_dis_idx.mask_subj_0, i); }
        else if (acc.req_subj == 1) { ++cnt_subj; SetBit64(g_dis_idx.mask_subj_1, i); }
        else { SetBit64(g_dis_idx.mask_subj_0, i); SetBit64(g_dis_idx.mask_subj_1, i); }

        if (acc.req_uses_doom == 0) { ++cnt_doom; SetBit64(g_dis_idx.mask_doom_0, i); }
        else if (acc.req_uses_doom == 1) { ++cnt_doom; SetBit64(g_dis_idx.mask_doom_1, i); }
        else { SetBit64(g_dis_idx.mask_doom_0, i); SetBit64(g_dis_idx.mask_doom_1, i); }

        if (acc.req_at_war != 1) SetBit64(g_dis_idx.mask_war_0, i);
        if (acc.req_at_war != 0) SetBit64(g_dis_idx.mask_war_1, i);

        IndexMaskKeys(acc.has_st_req,    acc.st_ptrs,    W, i, g_dis_idx.subj_type_masks, g_dis_idx.mask_any_subj_type);
        IndexMaskKeys(acc.has_ref_req,   acc.ref_ptrs,   W, i, g_dis_idx.reform_masks,    g_dis_idx.mask_no_reform,     &cnt_ref);
        IndexMaskKeys(acc.has_relig_req, acc.relig_ptrs, W, i, g_dis_idx.relig_masks,     g_dis_idx.mask_any_relig,     &cnt_rel);
        IndexMaskKeys(acc.has_rg_req,    acc.rg_ptrs,    W, i, g_dis_idx.rg_masks,        g_dis_idx.mask_any_rg,        &cnt_rg);
        IndexMaskKeys(acc.has_cult_req,  acc.cult_ptrs,  W, i, g_dis_idx.cult_masks,      g_dis_idx.mask_any_cult,      &cnt_cult);
        IndexMaskKeys(acc.has_cg_req,    acc.cg_ptrs,    W, i, g_dis_idx.cg_masks,        g_dis_idx.mask_any_cg,        &cnt_cg);

        if (acc.req_cflag_id != 0xFFFFu) { ++cnt_cf; ent.req_cflag_id = acc.req_cflag_id; }
        ent.req_gflag_id = acc.req_gflag_id;
        if (acc.req_relig_enabled) {
            ++cnt_relen;
            ent.req_relig_enabled = acc.req_relig_enabled;
            ent.req_relig_enabled_want = acc.req_relig_enabled_want;
        }
        ent.min_year = acc.min_year;
        ent.max_year = acc.max_year;
        ent.min_cities = acc.min_cities;

        // Also index can_start (+0xB0) for fast rejection when proging[i] == 0.
        GovNameExtractAcc sacc{};
        ExtractGovNameConjunction(reinterpret_cast<uint8_t*>(obj) + 0xB0, true, 0, live_scope, sacc, start_unindexed_vtbls);
        if (!sacc.perm_false) {
            SetBit64(g_dis_idx.start_mask_valid, i);
            IndexMaskKeys(sacc.has_tag_req, sacc.tag_cids, W, i, g_dis_idx.start_tag_masks, g_dis_idx.start_mask_any_tag);
            IndexMaskKeys(sacc.has_gov_req, sacc.gov_cats, W, i, g_dis_idx.start_gov_cat_masks, g_dis_idx.start_mask_any_gov);
            if (sacc.req_subj != 1) SetBit64(g_dis_idx.start_mask_subj_0, i);
            if (sacc.req_subj != 0) SetBit64(g_dis_idx.start_mask_subj_1, i);
            if (sacc.req_uses_doom != 1) SetBit64(g_dis_idx.start_mask_doom_0, i);
            if (sacc.req_uses_doom != 0) SetBit64(g_dis_idx.start_mask_doom_1, i);
            if (sacc.req_at_war != 1) SetBit64(g_dis_idx.start_mask_war_0, i);
            if (sacc.req_at_war != 0) SetBit64(g_dis_idx.start_mask_war_1, i);
            IndexMaskKeys(sacc.has_ref_req,   sacc.ref_ptrs,   W, i, g_dis_idx.start_reform_masks, g_dis_idx.start_mask_no_reform);
            IndexMaskKeys(sacc.has_relig_req, sacc.relig_ptrs, W, i, g_dis_idx.start_relig_masks,  g_dis_idx.start_mask_any_relig);
            IndexMaskKeys(sacc.has_rg_req,    sacc.rg_ptrs,    W, i, g_dis_idx.start_rg_masks,     g_dis_idx.start_mask_any_rg);
            IndexMaskKeys(sacc.has_cult_req,  sacc.cult_ptrs,  W, i, g_dis_idx.start_cult_masks,   g_dis_idx.start_mask_any_cult);
            IndexMaskKeys(sacc.has_cg_req,    sacc.cg_ptrs,    W, i, g_dis_idx.start_cg_masks,     g_dis_idx.start_mask_any_cg);
            ent.start_req_cflag_id = sacc.req_cflag_id;
            ent.start_req_gflag_id = sacc.req_gflag_id;
            ent.start_req_relig_enabled = sacc.req_relig_enabled;
            ent.start_req_relig_enabled_want = sacc.req_relig_enabled_want;
            ent.start_min_year = sacc.min_year;
            ent.start_max_year = sacc.max_year;
            ent.start_min_cities = sacc.min_cities;
            if (sacc.has_tag_req || sacc.has_gov_req || sacc.req_subj != -1 || sacc.req_uses_doom != -1 ||
                sacc.req_at_war != -1 || sacc.has_ref_req || sacc.has_relig_req || sacc.has_rg_req ||
                sacc.has_cult_req || sacc.has_cg_req || sacc.req_cflag_id != 0xFFFFu ||
                sacc.req_gflag_id != 0xFFFFu || sacc.req_relig_enabled != nullptr ||
                sacc.min_year > -1000000 || sacc.max_year < 1000000 || sacc.min_cities > 0) {
                ++cnt_start_idx;
            }
        } else {
            ++cnt_start_idx;
        }
    }

    g_disaster_total_entries = n;
    g_dis_idx_state.store(2, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_dis_idx_lock);

    if (g_cfg.log_path[0]) {
        char extra[256];
        FormatTopUnindexedVtbls(unindexed_vtbls, extra, sizeof(extra));
        char buf[512];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, EU4_PERF_LOG_PREFIX " [Disaster K-SWI 14D+Start] N=%u (valid=%u, tag=%u, gov=%u, ref=%u, subj=%u, doom=%u, rel=%u, relen=%u, rg=%u, cult=%u, cg=%u, cf=%u, start=%u) | other=[%s]",
                    n, cnt_valid, cnt_tag, cnt_gov, cnt_ref, cnt_subj, cnt_doom, cnt_rel, cnt_relen, cnt_rg, cnt_cult, cnt_cg, cnt_cf, cnt_start_idx, extra);
        LogLine(g_cfg.log_path, buf);
    }
    return true;
}

void __fastcall DetourUpdateDisasters(void* ctry_void) {
    if (!ctry_void) return;
    auto* ctry = reinterpret_cast<uint8_t*>(ctry_void);
    if (ctry[0x27] == 0 || ctry[0x26] == 7) return;
    const int32_t this_cid = static_cast<int32_t>(*reinterpret_cast<const int16_t*>(ctry + 0x24));
    if (IsExcludedCountryId(this_cid)) {
        return;
    }
    if (*reinterpret_cast<const int32_t*>(ctry + 0x1344) == 0) return;

    auto* act_beg = *reinterpret_cast<void* const* const*>(ctry + 0xC98);
    auto* act_end = *reinterpret_cast<void* const* const*>(ctry + 0xCA0);
    if (t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0 ||
        (act_beg != act_end && *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_FireOnEndMgr) == nullptr)) {
        if (!g_cfg.log_bench) {
            g_orig_update_disasters(ctry_void);
            return;
        }
        LARGE_INTEGER q0{}, q1{};
        QueryPerformanceCounter(&q0);
        g_orig_update_disasters(ctry_void);
        QueryPerformanceCounter(&q1);
        const int64_t dt = q1.QuadPart - q0.QuadPart;
        g_disaster_calls.fetch_add(1, std::memory_order_relaxed);
        g_disaster_qpc.fetch_add(dt, std::memory_order_relaxed);
        if (eu4_simcache::IsInMonCtrySer()) eu4_simcache::RecordMonCtryProgQpc(dt);
        return;
    }

    LARGE_INTEGER q0{}, q1{};
    int64_t on_end_qpc = 0;
    int64_t on_monthly_qpc = 0;
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    using FnRngSeed      = uint32_t(__fastcall*)(const char*, uint32_t);
    using FnStartDis     = void(__fastcall*)(void*, void*, void*);
    using FnFireOnEnd    = void(__fastcall*)(void*, void*, void*);
    using FnStrCtorCStr  = void*(__fastcall*)(void*, const char*);
    using FnStrAppend    = void*(__fastcall*)(void*, const char*, size_t);
    using FnDisSetVar    = void(__fastcall*)(void*, const void*, const int32_t*);
    using FnStrTidy      = void(__fastcall*)(void*);

    auto fn_db       = reinterpret_cast<FnGetPtr0>(g_eu4_base + eu4::RVA_Fn_DisasterDbInst);
    auto fn_rng      = reinterpret_cast<FnRngSeed>(g_eu4_base + eu4::RVA_Fn_RngSeed14C7420);
    auto fn_start    = reinterpret_cast<FnStartDis>(g_eu4_base + eu4::RVA_Fn_StartDisaster);
    auto fn_on_end   = reinterpret_cast<FnFireOnEnd>(g_eu4_base + eu4::RVA_Fn_FireOnEnd943D00);
    auto fn_str_ctor = reinterpret_cast<FnStrCtorCStr>(g_eu4_base + eu4::RVA_Fn_StrCtorCStr);
    auto fn_str_app  = reinterpret_cast<FnStrAppend>(g_eu4_base + eu4::RVA_Fn_StrAppend);
    auto fn_set_var  = reinterpret_cast<FnDisSetVar>(g_eu4_base + eu4::RVA_Fn_SetVarD7C450);
    auto fn_str_dtor = reinterpret_cast<FnStrTidy>(g_eu4_base + eu4::RVA_Fn_StrTidy);

    const uint64_t country_tag = *reinterpret_cast<const uint64_t*>(ctry + 0x20);

    alignas(16) uint8_t root_sc[0xD0];
    InitCountryEventScope(root_sc, country_tag);

    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, country_tag);
    *reinterpret_cast<void**>(sc + 0x10) = root_sc;

    auto* db_ptr = reinterpret_cast<const uint8_t*>(fn_db());
    auto* dis_beg = *reinterpret_cast<void* const* const*>(db_ptr + 0x10);
    auto* dis_end = *reinterpret_cast<void* const* const*>(db_ptr + 0x18);
    const uint32_t n = (dis_beg && dis_end >= dis_beg) ? static_cast<uint32_t>(dis_end - dis_beg) : 0u;

    if (!EnsureDisasterIndex(dis_beg, n, sc)) {
        if (ScopeNeedsDtor(root_sc)) g_fn_cscope_dtor(root_sc);
        if (ScopeNeedsDtor(sc))      g_fn_cscope_dtor(sc);
        g_orig_update_disasters(ctry_void);
        if (g_cfg.log_bench) {
            QueryPerformanceCounter(&q1);
            const int64_t dt = q1.QuadPart - q0.QuadPart;
            g_disaster_calls.fetch_add(1, std::memory_order_relaxed);
            g_disaster_qpc.fetch_add(dt, std::memory_order_relaxed);
            if (eu4_simcache::IsInMonCtrySer()) eu4_simcache::RecordMonCtryProgQpc(dt);
        }
        return;
    }

    const uint32_t seed = fn_rng(reinterpret_cast<const char*>(g_eu4_base + eu4::RVA_Str_CountryCpp), 0xDCC1u);
    *reinterpret_cast<uint32_t*>(sc + 0x38) = seed;
    *reinterpret_cast<uint32_t*>(sc + 0x3C) = seed;
    *reinterpret_cast<uint32_t*>(sc + 0x40) = seed;

    DisasterEntry* entries = g_dis_idx.entries;

    for (size_t ai = 0; ; ) {
        auto* ab = *reinterpret_cast<void* const* const*>(ctry + 0xC98);
        auto* ae = *reinterpret_cast<void* const* const*>(ctry + 0xCA0);
        if (!ab || ae <= ab || ai >= static_cast<size_t>(ae - ab)) break;
        void* d_obj = ab[ai];
        if (!d_obj) { ++ai; continue; }
        bool still_active = true;
        auto it = g_dis_idx.ptr_to_idx.find(d_obj);
        if (it != g_dis_idx.ptr_to_idx.end()) {
            DisasterEntry& de = entries[it->second];
            EnsureDisasterEntryCompiled(de);
            still_active = EvalCachedAndField(reinterpret_cast<uint8_t*>(d_obj) + 0x1A0, de.ct_end, de.c_end, sc);
        } else {
            still_active = EvalRawAndTriggerArray(reinterpret_cast<uint8_t*>(d_obj) + 0x1A0, sc);
        }
        if (!still_active) {
            void* mgr = *reinterpret_cast<void* const*>(g_eu4_base + eu4::RVA_g_FireOnEndMgr);
            LARGE_INTEGER eq0{}, eq1{};
            if (g_cfg.log_bench) QueryPerformanceCounter(&eq0);
            fn_on_end(mgr, reinterpret_cast<uint8_t*>(d_obj) + 0x218, sc);
            if (g_cfg.log_bench) {
                QueryPerformanceCounter(&eq1);
                on_end_qpc += (eq1.QuadPart - eq0.QuadPart);
            }
            g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
            auto* ab2 = *reinterpret_cast<void* const* const*>(ctry + 0xC98);
            auto* ae2 = *reinterpret_cast<void* const* const*>(ctry + 0xCA0);
            if (!ab2 || ae2 <= ab2 || ai >= static_cast<size_t>(ae2 - ab2)) break;
            if (ab2[ai] != d_obj) continue;
        }
        ++ai;
    }

    const bool is_subj = (ctry[0x18F7] != 0);
    const bool is_at_war = (ctry[0x289B] != 0);
    const bool has_doom_fn = (g_fn_ctry_uses_doom != nullptr);
    const bool uses_doom = has_doom_fn ? (g_fn_ctry_uses_doom(ctry_void) != 0) : false;
    const int32_t my_cities = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const int32_t cur_year = gs ? GetCurrentYearCached(gs) : 0;
    const uint16_t* gf_beg = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB48) : nullptr;
    const uint16_t* gf_end = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB50) : nullptr;
    const uintptr_t subj_type = is_subj ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(ctry_void)) : 0;
    void* ctry_gov = g_fn_get_country_gov(ctry_void);
    const int32_t my_gov_cat = ctry_gov ? g_fn_get_gov_cat(ctry_gov) : -1;
    const uintptr_t my_relig = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
    const uintptr_t my_rg    = my_relig ? *reinterpret_cast<const uintptr_t*>(my_relig + 0x88) : 0;
    const uintptr_t my_cult  = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
    const uintptr_t my_cg    = my_cult  ? *reinterpret_cast<const uintptr_t*>(my_cult + 0xD8) : 0;

    const uint64_t* ref_bits[32];
    const uint64_t* sref_bits[32];
    uint32_t nref_hit = 0;
    uint32_t nsref_hit = 0;
    const bool ref_overflow = !ForEachCountryReform(ctry, [&](uintptr_t rp) {
        if (const uint64_t* rb = FindMaskPtr(g_dis_idx.reform_masks, rp)) {
            ref_bits[nref_hit++] = rb;
        }
        if (const uint64_t* srb = FindMaskPtr(g_dis_idx.start_reform_masks, rp)) {
            sref_bits[nsref_hit++] = srb;
        }
        return true;
    });

    const uint64_t* tag_bits   = FindMaskI32(g_dis_idx.tag_masks, this_cid);
    const uint64_t* gov_bits   = FindMaskI32(g_dis_idx.gov_cat_masks, my_gov_cat);
    const uint64_t* st_bits    = is_subj ? FindMaskPtr(g_dis_idx.subj_type_masks, subj_type) : nullptr;
    const uint64_t* rel_bits   = FindMaskPtr(g_dis_idx.relig_masks, my_relig);
    const uint64_t* rg_bits    = FindMaskPtr(g_dis_idx.rg_masks, my_rg);
    const uint64_t* cult_bits  = FindMaskPtr(g_dis_idx.cult_masks, my_cult);
    const uint64_t* cg_bits    = FindMaskPtr(g_dis_idx.cg_masks, my_cg);

    const uint64_t* stag_bits  = FindMaskI32(g_dis_idx.start_tag_masks, this_cid);
    const uint64_t* sgov_bits  = FindMaskI32(g_dis_idx.start_gov_cat_masks, my_gov_cat);
    const uint64_t* srel_bits  = FindMaskPtr(g_dis_idx.start_relig_masks, my_relig);
    const uint64_t* srg_bits   = FindMaskPtr(g_dis_idx.start_rg_masks, my_rg);
    const uint64_t* scult_bits = FindMaskPtr(g_dis_idx.start_cult_masks, my_cult);
    const uint64_t* scg_bits   = FindMaskPtr(g_dis_idx.start_cg_masks, my_cg);

    const uint32_t W = g_dis_idx.w;
    uint64_t cand_words[64];
    uint64_t cand_start_words[64];
    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = g_dis_idx.mask_valid[w];
        if (bits) {
            uint64_t tb = g_dis_idx.mask_any_tag[w];
            if (tag_bits) tb |= tag_bits[w];
            bits &= tb;
        }
        bits &= (is_subj ? g_dis_idx.mask_subj_1[w] : g_dis_idx.mask_subj_0[w]);
        if (bits && has_doom_fn) {
            bits &= (uses_doom ? g_dis_idx.mask_doom_1[w] : g_dis_idx.mask_doom_0[w]);
        }
        if (bits) {
            bits &= (is_at_war ? g_dis_idx.mask_war_1[w] : g_dis_idx.mask_war_0[w]);
        }
        if (bits) {
            uint64_t gb = g_dis_idx.mask_any_gov[w];
            if (gov_bits) gb |= gov_bits[w];
            bits &= gb;
        }
        if (bits) {
            uint64_t rb = g_dis_idx.mask_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
        }
        if (bits) {
            uint64_t rgb = g_dis_idx.mask_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
        }
        if (bits) {
            uint64_t cb = g_dis_idx.mask_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
        }
        if (bits) {
            uint64_t cgb = g_dis_idx.mask_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
        }
        if (bits && is_subj) {
            uint64_t sb = g_dis_idx.mask_any_subj_type[w];
            if (st_bits) sb |= st_bits[w];
            bits &= sb;
        }
        if (bits && !ref_overflow) {
            uint64_t rf = g_dis_idx.mask_no_reform[w];
            for (uint32_t r = 0; r < nref_hit; ++r) rf |= ref_bits[r][w];
            bits &= rf;
        }
        cand_words[w] = bits;

        uint64_t sbits = bits & g_dis_idx.start_mask_valid[w];
        if (sbits) {
            uint64_t stb = g_dis_idx.start_mask_any_tag[w];
            if (stag_bits) stb |= stag_bits[w];
            sbits &= stb;
        }
        if (sbits) {
            sbits &= (is_subj ? g_dis_idx.start_mask_subj_1[w] : g_dis_idx.start_mask_subj_0[w]);
        }
        if (sbits && has_doom_fn) {
            sbits &= (uses_doom ? g_dis_idx.start_mask_doom_1[w] : g_dis_idx.start_mask_doom_0[w]);
        }
        if (sbits) {
            sbits &= (is_at_war ? g_dis_idx.start_mask_war_1[w] : g_dis_idx.start_mask_war_0[w]);
        }
        if (sbits) {
            uint64_t sgb = g_dis_idx.start_mask_any_gov[w];
            if (sgov_bits) sgb |= sgov_bits[w];
            sbits &= sgb;
        }
        if (sbits) {
            uint64_t srb = g_dis_idx.start_mask_any_relig[w];
            if (srel_bits) srb |= srel_bits[w];
            sbits &= srb;
        }
        if (sbits) {
            uint64_t srgb = g_dis_idx.start_mask_any_rg[w];
            if (srg_bits) srgb |= srg_bits[w];
            sbits &= srgb;
        }
        if (sbits) {
            uint64_t scb = g_dis_idx.start_mask_any_cult[w];
            if (scult_bits) scb |= scult_bits[w];
            sbits &= scb;
        }
        if (sbits) {
            uint64_t scgb = g_dis_idx.start_mask_any_cg[w];
            if (scg_bits) scgb |= scg_bits[w];
            sbits &= scgb;
        }
        if (sbits && !ref_overflow) {
            uint64_t srf = g_dis_idx.start_mask_no_reform[w];
            for (uint32_t r = 0; r < nsref_hit; ++r) srf |= sref_bits[r][w];
            sbits &= srf;
        }
        cand_start_words[w] = sbits;
    }

    auto is_relig_enabled_now = [](const void* r) -> bool {
        const auto* rb = reinterpret_cast<const uint8_t*>(r);
        return g_fn_get_date_year(rb + 0x108) > 1 && g_fn_get_date_year(rb + 0x10C) > 1;
    };

    auto* prog_arr   = *reinterpret_cast<int32_t* const*>(ctry + 0xCB0);
    auto* proging    = *reinterpret_cast<uint8_t* const*>(ctry + 0xCC8);
    uint64_t cands   = 0;
    bool state_mutated = false;

    for (uint32_t i = 0; i < n; ++i) {
        void* d_obj = dis_beg[i];
        void* const* ab = *reinterpret_cast<void* const* const*>(ctry + 0xC98);
        void* const* ae = *reinterpret_cast<void* const* const*>(ctry + 0xCA0);
        bool is_active = false;
        for (void* const* p = ab; p < ae; ++p) {
            if (*p == d_obj) { is_active = true; break; }
        }
        if (is_active) continue;

        DisasterEntry& de = entries[i];
        if (!state_mutated) {
            bool kswi_pass = ((cand_words[i >> 6] >> (i & 63u)) & 1ULL) != 0 &&
                             (de.min_cities <= 0 || my_cities >= de.min_cities) &&
                             (!gs || (cur_year >= de.min_year && cur_year <= de.max_year)) &&
                             (de.req_cflag_id == 0xFFFFu ||
                              CheckCountryFlagSimd(static_cast<int16_t>(this_cid), de.req_cflag_id)) &&
                             (de.req_gflag_id == 0xFFFFu ||
                              (gf_beg && SimdScanU16Array(gf_beg, gf_end, de.req_gflag_id))) &&
                             (!de.req_relig_enabled ||
                              (is_relig_enabled_now(de.req_relig_enabled) == (de.req_relig_enabled_want != 0)));
            if (kswi_pass && proging[i] == 0) {
                kswi_pass = ((cand_start_words[i >> 6] >> (i & 63u)) & 1ULL) != 0 &&
                            (de.start_min_cities <= 0 || my_cities >= de.start_min_cities) &&
                            (!gs || (cur_year >= de.start_min_year && cur_year <= de.start_max_year)) &&
                            (de.start_req_cflag_id == 0xFFFFu ||
                             CheckCountryFlagSimd(static_cast<int16_t>(this_cid), de.start_req_cflag_id)) &&
                            (de.start_req_gflag_id == 0xFFFFu ||
                             (gf_beg && SimdScanU16Array(gf_beg, gf_end, de.start_req_gflag_id))) &&
                            (!de.start_req_relig_enabled ||
                             (is_relig_enabled_now(de.start_req_relig_enabled) == (de.start_req_relig_enabled_want != 0)));
            }
            if (!kswi_pass) {
                proging[i]  = 0;
                prog_arr[i] = 0;
                continue;
            }
        }

        ++cands;
        EnsureDisasterEntryCompiled(de);
        auto* db = reinterpret_cast<uint8_t*>(d_obj);

        if (!EvalCachedAndField(db + 0x38, de.ct_pot, de.c_pot, sc)) {
            proging[i]  = 0;
            prog_arr[i] = 0;
            continue;
        }

        bool do_progress = false;
        if (proging[i] == 0) {
            if (EvalCachedAndField(db + 0x128, de.ct_stop, de.c_stop, sc) ||
                !EvalCachedAndField(db + 0xB0, de.ct_start, de.c_start, sc)) {
                proging[i]  = 0;
                prog_arr[i] = 0;
                continue;
            }
            do_progress = true;
        } else {
            if (EvalCachedAndField(db + 0x128, de.ct_stop, de.c_stop, sc)) {
                if (db[0x520] != 0) {
                    proging[i]  = 0;
                    prog_arr[i] = 0;
                } else {
                    EnsureDisasterModsCompiled(de);
                    int32_t decay = -(*reinterpret_cast<const int32_t*>(db + 0x4F8));
                    for (const auto& dm : de.dec_mods) {
                        if (EvalCachedAndField(dm.ptr, dm.ct, dm.cres, sc)) {
                            decay -= dm.val;
                        }
                    }
                    int32_t nv = prog_arr[i] + decay;
                    if (nv <= 0) {
                        prog_arr[i] = 0;
                        proging[i]  = 0;
                    } else {
                        prog_arr[i] = nv;
                    }
                }
                continue;
            }
            do_progress = true;
        }

        if (do_progress) {
            proging[i] = 1;
            EnsureDisasterModsCompiled(de);
            int32_t delta = *reinterpret_cast<const int32_t*>(db + 0x4C0);
            for (const auto& pm : de.prog_mods) {
                if (EvalCachedAndField(pm.ptr, pm.ct, pm.cres, sc)) {
                    delta += pm.val;
                }
            }
            int32_t nv = prog_arr[i] + delta;
            if (nv < 0) nv = 0;
            else if (nv > 100000) nv = 100000;
            prog_arr[i] = nv;

            if (nv >= 100000) {
                fn_start(ctry_void, d_obj, sc);
                state_mutated = true;
            } else if (delta > 0) {
                uint64_t eff_tag = (sc[0x4B] != 0) ? *reinterpret_cast<const uint64_t*>(sc + 0x44)
                                                   : *reinterpret_cast<const uint64_t*>(sc + 0x2C);
                int16_t eff_cid = static_cast<int16_t>(eff_tag >> 32);
                uint8_t* var_ctry = ctry;
                uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
                if (cm && eff_cid >= 0) {
                    const auto* carr  = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
                    const int32_t cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
                    if (carr && cnt > 0 && static_cast<int32_t>(eff_cid) < cnt && carr[eff_cid]) {
                        var_ctry = reinterpret_cast<uint8_t*>(carr[eff_cid]);
                    }
                }
                alignas(8) uint8_t sbuf[0x20]{};
                const uint8_t* nm_str = db + 0x18;
                const char* nm_cstr = (*reinterpret_cast<const uint64_t*>(nm_str + 0x18) >= 0x10ULL)
                                          ? *reinterpret_cast<const char* const*>(nm_str)
                                          : reinterpret_cast<const char*>(nm_str);
                fn_str_ctor(sbuf, nm_cstr);
                fn_str_app(sbuf, reinterpret_cast<const char*>(g_eu4_base + eu4::RVA_Str_ProgressSuf), 9u);
                int32_t prog_v = nv;
                fn_set_var(var_ctry + 0x330, sbuf, &prog_v);
                fn_str_dtor(sbuf);

                void* on_m = db + 0x2F0;
                LARGE_INTEGER mq0{}, mq1{};
                if (g_cfg.log_bench) QueryPerformanceCounter(&mq0);
                if (IsPureCompoundVtbl(*reinterpret_cast<const uintptr_t*>(on_m))) {
                    eu4_accel::ExecuteCompoundFast(on_m, sc, 0);
                } else {
                    auto* mvt = *reinterpret_cast<void* const* const*>(on_m);
                    reinterpret_cast<void(__fastcall*)(void*, void*, uint8_t)>(mvt[0x78 / 8])(on_m, sc, 0);
                }
                if (g_cfg.log_bench) {
                    QueryPerformanceCounter(&mq1);
                    on_monthly_qpc += (mq1.QuadPart - mq0.QuadPart);
                }
                state_mutated = true;
            }
        }
    }

    if (ScopeNeedsDtor(root_sc)) g_fn_cscope_dtor(root_sc);
    if (ScopeNeedsDtor(sc))      g_fn_cscope_dtor(sc);

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        const int64_t dt = q1.QuadPart - q0.QuadPart;
        const int64_t check_dt = (dt > (on_end_qpc + on_monthly_qpc)) ? (dt - on_end_qpc - on_monthly_qpc) : 0;
        g_disaster_calls.fetch_add(1, std::memory_order_relaxed);
        g_disaster_cands.fetch_add(cands, std::memory_order_relaxed);
        g_disaster_qpc.fetch_add(check_dt, std::memory_order_relaxed);
        if (on_end_qpc > 0) g_disaster_on_end_qpc.fetch_add(on_end_qpc, std::memory_order_relaxed);
        if (on_monthly_qpc > 0) g_disaster_on_monthly_qpc.fetch_add(on_monthly_qpc, std::memory_order_relaxed);
        if (eu4_simcache::IsInMonCtrySer()) eu4_simcache::RecordMonCtryProgQpc(dt);
    }
}

inline uint64_t ReadCountryInstMask(const uint8_t* ctry, int32_t max_inst_id, bool& out_valid) {
    if (max_inst_id < 0 || max_inst_id >= 64) { out_valid = false; return ~0ULL; }
    const int32_t* beg = *reinterpret_cast<const int32_t* const*>(ctry + 0xC68);
    const int32_t* end = *reinterpret_cast<const int32_t* const*>(ctry + 0xC70);
    if (!beg || end < beg || (end - beg) <= max_inst_id) { out_valid = false; return ~0ULL; }
    uint64_t m = 0;
    for (int32_t i = 0; i <= max_inst_id; ++i) {
        if (beg[i] != 0) m |= (1ULL << static_cast<uint32_t>(i));
    }
    out_valid = true;
    return m;
}

struct TrigModKswiEntry {
    void*    obj = nullptr;
    uint64_t inst_or_mask = 0;
    int32_t  min_adm = -1;
    int32_t  min_dip = -1;
    int32_t  min_mil = -1;
    int32_t  min_tech[3] = {-1, -1, -1};
    int32_t  min_cities = 0;
    bool     req_any_owned_prov = false;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    int32_t  home_prov = 0;
    int8_t   req_female = -1;
    int8_t   req_consort = -1;
    int8_t   req_is_eoc = -1;
    int8_t   req_rev_target = -1;
    int8_t   req_at_war = -1;
    uint16_t req_cflag_id = 0xFFFFu;
    uint16_t req_gflag_id = 0xFFFFu;
};

struct TrigModBitsetIndex {
    void* const* beg = nullptr;
    uint32_t     n = 0;
    uint32_t     w = 0;
    int32_t      max_inst_id = -1;
    uint64_t     built_session = 0;
    std::vector<TrigModKswiEntry> entries;
    std::unordered_map<void*, uint32_t> ptr_to_idx;
    std::vector<uint64_t> mask_valid;
    std::vector<uint64_t> mask_any_tag;
    std::vector<uint64_t> mask_subj_0;
    std::vector<uint64_t> mask_subj_1;
    std::vector<uint64_t> mask_any_subj_type;
    std::vector<uint64_t> mask_no_reform;
    std::vector<uint64_t> mask_any_gov;
    std::vector<uint64_t> mask_any_relig;
    std::vector<uint64_t> mask_any_rg;
    std::vector<uint64_t> mask_any_cult;
    std::vector<uint64_t> mask_any_cg;
    std::vector<uint64_t> mask_no_cmod;
    std::vector<uint64_t> mask_no_mis;
    std::vector<uint64_t> mask_any_age;
    std::vector<uint64_t> mask_allow_dead;
    std::vector<uint64_t> mask_war_0;
    std::vector<uint64_t> mask_war_1;
    bool                  any_allow_dead = false;
    std::vector<uint64_t> mask_no_owned_bldg;
    std::vector<int32_t>  watched_bldgs;
    std::vector<std::vector<uint64_t>> watched_bldg_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   tag_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   gov_cat_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> subj_type_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> reform_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cmod_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> mis_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> age_masks;
    Tier0FlagAtomMap tier0_flag_map{};
};

TrigModBitsetIndex   g_tm_idx;
std::atomic<int32_t> g_tm_idx_state{0};
SRWLOCK              g_tm_idx_lock = SRWLOCK_INIT;

bool EnsureTrigModIndex(void* const* beg, uint32_t n, uint64_t sample_tag) {
    if (!beg || n == 0 || n > 4096) return false;
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    int32_t st = g_tm_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_tm_idx.beg == beg && g_tm_idx.n == n && g_tm_idx.built_session == cur_ses) return true;

    AcquireSRWLockExclusive(&g_tm_idx_lock);
    st = g_tm_idx_state.load(std::memory_order_acquire);
    if (st == 2 && g_tm_idx.beg == beg && g_tm_idx.n == n && g_tm_idx.built_session == cur_ses) {
        ReleaseSRWLockExclusive(&g_tm_idx_lock);
        return true;
    }
    g_tm_idx_state.store(1, std::memory_order_release);

    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, sample_tag);

    const uint32_t W = (n + 63u) >> 6;
    g_tm_idx.beg = beg;
    g_tm_idx.n = n;
    g_tm_idx.w = W;
    g_tm_idx.max_inst_id = -1;
    g_tm_idx.built_session = cur_ses;
    g_tm_idx.entries.assign(n, TrigModKswiEntry{});
    g_tm_idx.ptr_to_idx.clear();
    g_tm_idx.ptr_to_idx.reserve(n * 2);

    auto zero_v = [W](std::vector<uint64_t>& v) { v.assign(W, 0ULL); };
    zero_v(g_tm_idx.mask_valid);
    zero_v(g_tm_idx.mask_any_tag);
    zero_v(g_tm_idx.mask_subj_0);
    zero_v(g_tm_idx.mask_subj_1);
    zero_v(g_tm_idx.mask_any_subj_type);
    zero_v(g_tm_idx.mask_no_reform);
    zero_v(g_tm_idx.mask_any_gov);
    zero_v(g_tm_idx.mask_any_relig);
    zero_v(g_tm_idx.mask_any_rg);
    zero_v(g_tm_idx.mask_any_cult);
    zero_v(g_tm_idx.mask_any_cg);
    zero_v(g_tm_idx.mask_no_cmod);
    zero_v(g_tm_idx.mask_no_mis);
    zero_v(g_tm_idx.mask_any_age);
    zero_v(g_tm_idx.mask_allow_dead);
    zero_v(g_tm_idx.mask_war_0);
    zero_v(g_tm_idx.mask_war_1);
    g_tm_idx.any_allow_dead = false;
    g_tm_idx.tag_masks.clear();
    g_tm_idx.gov_cat_masks.clear();
    g_tm_idx.subj_type_masks.clear();
    g_tm_idx.reform_masks.clear();
    g_tm_idx.relig_masks.clear();
    g_tm_idx.rg_masks.clear();
    g_tm_idx.cult_masks.clear();
    g_tm_idx.cg_masks.clear();
    g_tm_idx.cmod_masks.clear();
    g_tm_idx.mis_masks.clear();
    g_tm_idx.age_masks.clear();

    std::unordered_map<uintptr_t, uint32_t> unindexed_vtbls;
    uint32_t c_val = 0, c_tag = 0, c_ref = 0, c_mod = 0, c_mis = 0, c_age = 0, c_rel = 0, c_cf = 0, c_gf = 0, c_inst = 0, c_stat = 0;

    for (uint32_t i = 0; i < n; ++i) {
        void* tm = beg[i];
        if (!tm) continue;
        g_tm_idx.entries[i].obj = tm;
        g_tm_idx.ptr_to_idx[tm] = i;

        GovNameExtractAcc acc;
        auto* tb = reinterpret_cast<uint8_t*>(tm);
        if (*reinterpret_cast<const int32_t*>(tb + 0x18C) > 0) {
            ExtractGovNameConjunction(tb + 0x178, true, 0, sc, acc, unindexed_vtbls);
        }
        if (!acc.perm_false && *reinterpret_cast<const int32_t*>(tb + 0x204) > 0) {
            ExtractGovNameConjunction(tb + 0x1F0, true, 0, sc, acc, unindexed_vtbls);
        }
        if (acc.perm_false) continue;

        ++c_val;
        SetBit64(g_tm_idx.mask_valid, i);
        auto& ent = g_tm_idx.entries[i];
        ent.req_cflag_id = acc.req_cflag_id;
        ent.req_gflag_id = acc.req_gflag_id;
        ent.inst_or_mask = acc.inst_or_mask;
        ent.min_adm      = acc.min_adm;
        ent.min_dip      = acc.min_dip;
        ent.min_mil      = acc.min_mil;
        ent.min_tech[0]  = acc.min_tech[0];
        ent.min_tech[1]  = acc.min_tech[1];
        ent.min_tech[2]  = acc.min_tech[2];
        ent.req_female   = acc.req_female;
        ent.req_consort  = acc.req_consort;
        ent.req_is_eoc   = acc.req_is_eoc;
        ent.req_rev_target = acc.req_rev_target;
        ent.req_at_war   = acc.req_at_war;
        ent.min_cities   = acc.min_cities;
        ent.req_any_owned_prov = acc.req_any_owned_prov;
        ent.min_year     = acc.min_year;
        ent.max_year     = acc.max_year;
        if (acc.req_cflag_id != 0xFFFFu) ++c_cf;
        if (acc.req_gflag_id != 0xFFFFu) ++c_gf;
        if (acc.inst_or_mask != 0) {
            ++c_inst;
            unsigned long hi = 0;
            _BitScanReverse64(&hi, acc.inst_or_mask);
            if (static_cast<int32_t>(hi) > g_tm_idx.max_inst_id) g_tm_idx.max_inst_id = static_cast<int32_t>(hi);
        }
        if (acc.min_adm > 0 || acc.min_dip > 0 || acc.min_mil > 0 || acc.min_cities > 0 ||
            acc.min_year > -1000000 || acc.max_year < 1000000) ++c_stat;

        IndexMaskKeys(acc.has_tag_req,   acc.tag_cids,   W, i, g_tm_idx.tag_masks,       g_tm_idx.mask_any_tag,       &c_tag);
        if (acc.req_subj != 1) SetBit64(g_tm_idx.mask_subj_0, i);
        if (acc.req_subj != 0) SetBit64(g_tm_idx.mask_subj_1, i);
        IndexMaskKeys(acc.has_st_req,    acc.st_ptrs,    W, i, g_tm_idx.subj_type_masks, g_tm_idx.mask_any_subj_type);
        IndexMaskKeys(acc.has_ref_req,   acc.ref_ptrs,   W, i, g_tm_idx.reform_masks,    g_tm_idx.mask_no_reform,     &c_ref);
        IndexMaskKeys(acc.has_gov_req,   acc.gov_cats,   W, i, g_tm_idx.gov_cat_masks,   g_tm_idx.mask_any_gov);
        IndexMaskKeys(acc.has_relig_req, acc.relig_ptrs, W, i, g_tm_idx.relig_masks,     g_tm_idx.mask_any_relig,     &c_rel);
        IndexMaskKeys(acc.has_rg_req,    acc.rg_ptrs,    W, i, g_tm_idx.rg_masks,        g_tm_idx.mask_any_rg);
        IndexMaskKeys(acc.has_cult_req,  acc.cult_ptrs,  W, i, g_tm_idx.cult_masks,      g_tm_idx.mask_any_cult);
        IndexMaskKeys(acc.has_cg_req,    acc.cg_ptrs,    W, i, g_tm_idx.cg_masks,        g_tm_idx.mask_any_cg);
        IndexMaskKeys(acc.has_cmod_req,  acc.cmod_ptrs,  W, i, g_tm_idx.cmod_masks,      g_tm_idx.mask_no_cmod,       &c_mod);
        IndexMaskKeys(acc.has_mis_req,   acc.mis_ptrs,   W, i, g_tm_idx.mis_masks,       g_tm_idx.mask_no_mis,        &c_mis);
        IndexMaskKeys(acc.has_age_req,   acc.age_ptrs,   W, i, g_tm_idx.age_masks,       g_tm_idx.mask_any_age,       &c_age);
        if (acc.min_cities <= 0 && !acc.req_any_owned_prov) {
            SetBit64(g_tm_idx.mask_allow_dead, i);
            g_tm_idx.any_allow_dead = true;
        }
        if (acc.req_at_war != 1) SetBit64(g_tm_idx.mask_war_0, i);
        if (acc.req_at_war != 0) SetBit64(g_tm_idx.mask_war_1, i);
    }

    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
    g_tm_total_entries = n;
    g_tm_idx_state.store(2, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_tm_idx_lock);

    if (g_cfg.log_path[0]) {
        char extra[180];
        FormatTopUnindexedVtbls(unindexed_vtbls, extra, sizeof(extra));
        char buf[512];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [TrigMod K-SWI 20D] N=%u (valid=%u, tag=%u, ref=%u, mod=%u, mis=%u, age=%u, inst=%u, stat=%u, rel=%u, cf=%u, gf=%u) | other=[%s]",
                    n, c_val, c_tag, c_ref, c_mod, c_mis, c_age, c_inst, c_stat, c_rel, c_cf, c_gf, extra);
        LogLine(g_cfg.log_path, buf);
    }
    return true;
}

__forceinline bool EvalTrigModEntryMemo(void* tm_void, uint64_t tag) {
    bool res = false;
    if (g_cfg.bytecode_triggers && !t_force_native_trig && !g_cfg.verify_mode &&
        !AnyFlatBypass() && FastGetLocalVarDepth() == 0) {
        bool unused_fast = false;
        res = EvalCTrigModFast(tm_void, tag, unused_fast);
    } else {
        res = g_orig_trigmod_eval(tm_void, tag);
    }
    const uint32_t midx = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(tm_void) >> 5) * 0x9E3779B1u) & (kTrigModMemoSz - 1u);
    tl_tm_memo[midx] = {tm_void, tag, tl_tm_pass_id, res};
    return res;
}

void __fastcall DetourUpdateTriggeredMods(void* ctry_void, uint8_t flag) {
    if (!ctry_void) return;
    auto* ctry = reinterpret_cast<const uint8_t*>(ctry_void);
    if (ctry[0x27] == 0) return;

    LARGE_INTEGER q0{}, q1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    using FnGetTrigModMgr = void*(__fastcall*)();
    auto fn_mgr = reinterpret_cast<FnGetTrigModMgr>(g_eu4_base + eu4::RVA_Fn_GetTrigModMgr);
    auto* mgr = reinterpret_cast<const uint8_t*>(fn_mgr());
    auto* tm_beg = mgr ? *reinterpret_cast<void* const* const*>(mgr + 0x10) : nullptr;
    auto* tm_end = mgr ? *reinterpret_cast<void* const* const*>(mgr + 0x18) : nullptr;
    const uint32_t n = (tm_beg && tm_end >= tm_beg) ? static_cast<uint32_t>(tm_end - tm_beg) : 0u;

    const uint64_t tag = *reinterpret_cast<const uint64_t*>(ctry + 0x20);
    if (n == 0 || g_cfg.verify_mode || !EnsureTrigModIndex(tm_beg, n, tag)) {
        ++tl_tm_pass_id;
        ++tl_tm_active;
        NotifyCountryModListChanged(ctry_void);
        g_orig_upd_trig_mods(ctry_void, flag);
        NotifyCountryModListChanged(ctry_void);
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        --tl_tm_active;
        return;
    }

    const int32_t this_cid = static_cast<int32_t>(static_cast<int16_t>(tag >> 32));
    const bool is_alive = (*reinterpret_cast<const int32_t*>(ctry + 0x1344) > 0);
    const bool is_at_war = (ctry[0x289B] != 0);
    if (!is_alive && !g_tm_idx.any_allow_dead && *reinterpret_cast<const uintptr_t*>(ctry + 0x220) == 0ULL) {
        g_tm_kswi_calls.fetch_add(1, std::memory_order_relaxed);
        if (g_cfg.log_bench) {
            QueryPerformanceCounter(&q1);
            g_tm_kswi_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
        }
        return;
    }
    const bool is_subj = (ctry[0x18F7] != 0);
    const uintptr_t subj_type = is_subj ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(ctry_void)) : 0;
    void* ctry_gov = g_fn_get_country_gov(ctry_void);
    const int32_t my_gov_cat = ctry_gov ? g_fn_get_gov_cat(ctry_gov) : -1;
    const uintptr_t my_relig = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
    const uintptr_t my_rg    = my_relig ? *reinterpret_cast<const uintptr_t*>(my_relig + 0x88) : 0;
    const uintptr_t my_cult  = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
    const uintptr_t my_cg    = my_cult  ? *reinterpret_cast<const uintptr_t*>(my_cult + 0xD8) : 0;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cur_age = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x2420) : 0;
    const uint16_t* gf_beg = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB48) : nullptr;
    const uint16_t* gf_end = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB50) : nullptr;

    const uint64_t* ref_bits[32];
    uint32_t nref_hit = 0;
    const bool ref_overflow = !ForEachCountryReform(ctry, [&](uintptr_t rp) {
        if (const uint64_t* rb = FindMaskPtr(g_tm_idx.reform_masks, rp)) ref_bits[nref_hit++] = rb;
        return true;
    });

    void* active_tms[64];
    uint32_t n_active_tms = 0;
    bool active_tm_overflow = false;
    const uint64_t* cmod_bits[64];
    uint32_t ncmod_hit = 0;
    bool cmod_overflow = false;
    if (!g_tm_idx.cmod_masks.empty()) {
        if (!ForEachCountryMod(ctry, [&](uintptr_t md, bool) {
                if (const uint64_t* cb = FindMaskPtr(g_tm_idx.cmod_masks, md)) {
                    if (ncmod_hit < 64) cmod_bits[ncmod_hit++] = cb;
                    else { cmod_overflow = true; return false; }
                }
                return true;
            }, true, false)) {
            cmod_overflow = true;
        }
    }
    if (!ForEachCountryMod(ctry, [&](uintptr_t tm_ptr, bool) {
            active_tms[n_active_tms++] = reinterpret_cast<void*>(tm_ptr);
            if (!cmod_overflow && !g_tm_idx.cmod_masks.empty()) {
                if (const uint64_t* cb = FindMaskPtr(g_tm_idx.cmod_masks, tm_ptr)) {
                    if (ncmod_hit < 64) cmod_bits[ncmod_hit++] = cb;
                    else cmod_overflow = true;
                }
            }
            return true;
        }, false, true, 64u)) {
        active_tm_overflow = true;
        cmod_overflow = true;
    }

    if (active_tm_overflow) {
        ++tl_tm_pass_id;
        ++tl_tm_active;
        NotifyCountryModListChanged(ctry_void);
        g_orig_upd_trig_mods(ctry_void, flag);
        NotifyCountryModListChanged(ctry_void);
        g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        --tl_tm_active;
        return;
    }

    const uint64_t* mis_bits[64];
    uint32_t nmis_hit = 0;
    bool mis_overflow = false;
    if (!g_tm_idx.mis_masks.empty()) {
        if (!ForEachCountryMission(ctry, [&](uintptr_t mp) {
                if (const uint64_t* mb = FindMaskPtr(g_tm_idx.mis_masks, mp)) {
                    if (nmis_hit < 64) mis_bits[nmis_hit++] = mb;
                    else { mis_overflow = true; return false; }
                }
                return true;
            })) {
            mis_overflow = true;
        }
    }

    const uint64_t* tag_bits  = FindMaskI32(g_tm_idx.tag_masks, this_cid);
    const uint64_t* gov_bits  = FindMaskI32(g_tm_idx.gov_cat_masks, my_gov_cat);
    const uint64_t* st_bits   = is_subj ? FindMaskPtr(g_tm_idx.subj_type_masks, subj_type) : nullptr;
    const uint64_t* rel_bits  = FindMaskPtr(g_tm_idx.relig_masks, my_relig);
    const uint64_t* rg_bits   = FindMaskPtr(g_tm_idx.rg_masks, my_rg);
    const uint64_t* cult_bits = FindMaskPtr(g_tm_idx.cult_masks, my_cult);
    const uint64_t* cg_bits   = FindMaskPtr(g_tm_idx.cg_masks, my_cg);
    const uint64_t* age_bits  = FindMaskPtr(g_tm_idx.age_masks, cur_age);

    const uint32_t W = g_tm_idx.w;
    uint64_t cand_words[64];
    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = g_tm_idx.mask_valid[w];
        if (!bits) { cand_words[w] = 0; continue; }
        if (!is_alive) {
            bits &= g_tm_idx.mask_allow_dead[w];
            if (!bits) { cand_words[w] = 0; continue; }
        }
        bits &= (is_at_war ? g_tm_idx.mask_war_1[w] : g_tm_idx.mask_war_0[w]);
        if (!bits) { cand_words[w] = 0; continue; }
        {
            uint64_t tb = g_tm_idx.mask_any_tag[w];
            if (tag_bits) tb |= tag_bits[w];
            bits &= tb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        bits &= (is_subj ? g_tm_idx.mask_subj_1[w] : g_tm_idx.mask_subj_0[w]);
        if (!bits) { cand_words[w] = 0; continue; }
        {
            uint64_t gb = g_tm_idx.mask_any_gov[w];
            if (gov_bits) gb |= gov_bits[w];
            bits &= gb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (cur_age) {
            uint64_t ab = g_tm_idx.mask_any_age[w];
            if (age_bits) ab |= age_bits[w];
            bits &= ab;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!ref_overflow) {
            uint64_t rf = g_tm_idx.mask_no_reform[w];
            for (uint32_t r = 0; r < nref_hit; ++r) rf |= ref_bits[r][w];
            bits &= rf;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!cmod_overflow) {
            uint64_t cm = g_tm_idx.mask_no_cmod[w];
            for (uint32_t r = 0; r < ncmod_hit; ++r) cm |= cmod_bits[r][w];
            bits &= cm;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!mis_overflow) {
            uint64_t ms = g_tm_idx.mask_no_mis[w];
            for (uint32_t r = 0; r < nmis_hit; ++r) ms |= mis_bits[r][w];
            bits &= ms;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t rb = g_tm_idx.mask_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t rgb = g_tm_idx.mask_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t cb = g_tm_idx.mask_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t cgb = g_tm_idx.mask_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (is_subj) {
            uint64_t sb = g_tm_idx.mask_any_subj_type[w];
            if (st_bits) sb |= st_bits[w];
            bits &= sb;
        }
        cand_words[w] = bits;
    }

    ++tl_tm_pass_id;
    ++tl_tm_active;

    bool need_vanilla = false;
    uint64_t cands_eval = 0;
    const TrigModKswiEntry* entries = g_tm_idx.entries.data();

    const int32_t cur_year = gs ? GetCurrentYearCached(gs) : 0;
    bool inst_valid = false;
    const uint64_t my_inst_mask = ReadCountryInstMask(ctry, g_tm_idx.max_inst_id, inst_valid);
    const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280);
    const int32_t my_adm = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x48) : 999;
    const int32_t my_dip = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x4C) : 999;
    const int32_t my_mil = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x50) : 999;
    const int8_t  my_fem = ruler ? (ruler[0x74] ? 1 : 0) : -1;
    const int8_t  my_con = ruler ? (*reinterpret_cast<const uintptr_t*>(ruler + 0x78) ? 1 : 0) : -1;
    const uint8_t* tech_obj = *reinterpret_cast<const uint8_t* const*>(ctry + 0x2440);
    const int32_t* tech_arr = tech_obj ? *reinterpret_cast<const int32_t* const*>(tech_obj + 0x128) : nullptr;
    const int32_t my_t0 = tech_arr ? tech_arr[0] : 999;
    const int32_t my_t1 = tech_arr ? tech_arr[1] : 999;
    const int32_t my_t2 = tech_arr ? tech_arr[2] : 999;
    const int32_t my_cities = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8);
    const int32_t my_owned_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344);
    const uint64_t eoc_tag = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x1B50) : 0ULL;
    const uint64_t rev_tag = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x15E0) : 0ULL;
    const int8_t  my_eoc = ((eoc_tag >> 56) != 0ULL && static_cast<int16_t>(eoc_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;
    const int8_t  my_rev = ((rev_tag >> 56) != 0ULL && static_cast<int16_t>(rev_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;
    const int8_t  my_war = ctry[0x289B] ? 1 : 0;

    auto pass_flags = [&](const TrigModKswiEntry& e) -> bool {
        if (e.req_any_owned_prov && my_owned_cnt <= 0) return false;
        if (e.req_is_eoc != -1 && my_eoc != e.req_is_eoc) return false;
        if (e.req_rev_target != -1 && my_rev != e.req_rev_target) return false;
        if (e.req_at_war != -1 && my_war != e.req_at_war) return false;
        if (e.min_cities > 0 && my_cities < e.min_cities) return false;
        if (cur_year < e.min_year || cur_year > e.max_year) return false;
        if (e.inst_or_mask != 0 && inst_valid && (my_inst_mask & e.inst_or_mask) == 0ULL) return false;
        if (e.min_adm > 0 && my_adm < e.min_adm) return false;
        if (e.min_dip > 0 && my_dip < e.min_dip) return false;
        if (e.min_mil > 0 && my_mil < e.min_mil) return false;
        if (e.min_tech[0] > 0 && my_t0 < e.min_tech[0]) return false;
        if (e.min_tech[1] > 0 && my_t1 < e.min_tech[1]) return false;
        if (e.min_tech[2] > 0 && my_t2 < e.min_tech[2]) return false;
        if (e.req_female != -1 && my_fem != -1 && my_fem != e.req_female) return false;
        if (e.req_consort != -1 && my_con != -1 && my_con != e.req_consort) return false;
        if (e.req_cflag_id != 0xFFFFu && !CheckCountryFlagSimd(static_cast<int16_t>(this_cid), e.req_cflag_id)) {
            return false;
        }
        if (e.req_gflag_id != 0xFFFFu && (!gf_beg || !SimdScanU16Array(gf_beg, gf_end, e.req_gflag_id))) {
            return false;
        }
        return true;
    };

    for (uint32_t a = 0; a < n_active_tms; ++a) {
        void* tm = active_tms[a];
        auto it = g_tm_idx.ptr_to_idx.find(tm);
        if (it != g_tm_idx.ptr_to_idx.end()) {
            const uint32_t idx = it->second;
            if (((cand_words[idx >> 6] >> (idx & 63u)) & 1ULL) == 0 || !pass_flags(entries[idx])) {
                need_vanilla = true;
                break;
            }
        }
        ++cands_eval;
        if (!EvalTrigModEntryMemo(tm, tag)) {
            need_vanilla = true;
            break;
        }
    }

    if (!need_vanilla) {
        for (uint32_t w = 0; w < W && !need_vanilla; ++w) {
            uint64_t bits = cand_words[w];
            while (bits) {
                unsigned long bidx = 0;
                _BitScanForward64(&bidx, bits);
                bits &= (bits - 1ULL);
                const uint32_t i = (w << 6) + static_cast<uint32_t>(bidx);
                if (i >= n) break;
                const TrigModKswiEntry& e = entries[i];
                if (!pass_flags(e)) continue;
                bool already_active = false;
                for (uint32_t a = 0; a < n_active_tms; ++a) {
                    if (active_tms[a] == e.obj) { already_active = true; break; }
                }
                if (already_active) continue;
                ++cands_eval;
                if (EvalTrigModEntryMemo(e.obj, tag)) {
                    need_vanilla = true;
                    break;
                }
            }
        }
    }

    if (need_vanilla || g_cfg.verify_rk) {
        if (need_vanilla) {
            g_tm_kswi_changes.fetch_add(1, std::memory_order_relaxed);
            ++tl_tm_mut_epoch;
            g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
        }
        ++tl_tm_pass_id;
        if (g_cfg.verify_rk && !need_vanilla) {
            const uint32_t before_cnt = *reinterpret_cast<const uint32_t*>(ctry + 0x230);
            NotifyCountryModListChanged(ctry_void);
            g_orig_upd_trig_mods(ctry_void, flag);
            NotifyCountryModListChanged(ctry_void);
            const uint32_t after_cnt = *reinterpret_cast<const uint32_t*>(ctry + 0x230);
            if (before_cnt != after_cnt) {
                RecordTrigVerify("TrigModKSWI", ctry_void, false, true);
            }
        } else {
            NotifyCountryModListChanged(ctry_void);
            g_orig_upd_trig_mods(ctry_void, flag);
            NotifyCountryModListChanged(ctry_void);
        }
    }

    --tl_tm_active;

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_tm_kswi_calls.fetch_add(1, std::memory_order_relaxed);
        g_tm_kswi_cands.fetch_add(cands_eval, std::memory_order_relaxed);
        g_tm_kswi_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    }
}

struct MercTrigSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger*       ct = nullptr;
    uint8_t                state = 0;
};
constexpr uint32_t kMercTrigCacheSz   = 4096;
constexpr uint32_t kMercTrigCacheMask = kMercTrigCacheSz - 1;
MercTrigSlot g_merc_trig_cache[kMercTrigCacheSz];

__forceinline bool CheckMercHomeProvDiscovered(int32_t hp, uint64_t tag, uintptr_t provs_base) {
    if (hp == 0 || !provs_base) return true;
    const uint8_t tag_valid = static_cast<uint8_t>(tag >> 56);
    const uint8_t tag_type  = static_cast<uint8_t>(tag >> 48);
    if (tag_valid == 0 || tag_type == 7u) return true;
    const uint8_t* prov = reinterpret_cast<const uint8_t*>(provs_base + static_cast<int64_t>(hp) * 0x2E10LL);
    if ((prov[0x959] & 0x10u) == 0u) return true;
    const int32_t cid = static_cast<int32_t>(static_cast<int16_t>(tag >> 32));
    if (cid < 0) return true;
    const uint32_t* disc_bits = *reinterpret_cast<const uint32_t* const*>(prov + 0x5E0);
    if (!disc_bits) return false;
    return (((disc_bits[static_cast<uint32_t>(cid) >> 5]) >> (cid & 31)) & 1u) != 0u;
}

bool EvalMercCanHireFast(void* tmpl_void, uint64_t tag, bool skip_home_check, uintptr_t provs_base, bool& out_used_fast) {
    out_used_fast = true;
    auto* tmpl = reinterpret_cast<uint8_t*>(tmpl_void);
    if (!skip_home_check) {
        const int32_t hp = *reinterpret_cast<const int32_t*>(tmpl + 0x25C);
        if (hp != 0) {
            if (!provs_base) {
                const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
                provs_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x1CA8) : 0;
            }
            if (!CheckMercHomeProvDiscovered(hp, tag, provs_base)) {
                HOT_INC(g_merc_canhire_jit);
                return false;
            }
        }
    }

    const int32_t trig_cnt = *reinterpret_cast<const int32_t*>(tmpl + 0x1EC);
    if (trig_cnt <= 0) {
        HOT_INC(g_merc_canhire_jit);
        return true;
    }

    const uintptr_t k = reinterpret_cast<uintptr_t>(tmpl_void);
    const uint32_t h0 = static_cast<uint32_t>((k * 0x9E3779B97F4A7C15ULL) >> (64 - 12)) & kMercTrigCacheMask;
    uint8_t st = 4;
    CompiledTrigger* ct = nullptr;
    for (uint32_t p = 0; p < 16; ++p) {
        MercTrigSlot& s = g_merc_trig_cache[(h0 + p) & kMercTrigCacheMask];
        uintptr_t cur = s.key.load(std::memory_order_acquire);
        if (cur == k) {
            st = s.state;
            ct = s.ct;
            break;
        }
        if (cur == 0) {
            CompiledTrigger* comp = GetOrCompileTrigger(tmpl + 0x1D8, true, false);
            uint8_t nst = 4;
            if (comp) {
                if (comp->const_result == 1)      nst = 1;
                else if (comp->const_result == 2) nst = 2;
                else                              nst = 3;
            }
            uintptr_t exp = 0;
            if (s.key.compare_exchange_strong(exp, 1ULL, std::memory_order_acq_rel)) {
                s.ct = comp;
                s.state = nst;
                s.key.store(k, std::memory_order_release);
            }
            st = nst;
            ct = comp;
            break;
        }
    }

    if (st == 1) { HOT_INC(g_merc_canhire_jit); return false; }
    if (st == 2) { HOT_INC(g_merc_canhire_jit); return true; }
    if (st == 3 && ct) {
        alignas(16) uint8_t sc[0xD0];
        InitCountryEventScope(sc, tag);
        bool res = EvalCompiledTrigger(ct, sc);
        if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
        HOT_INC(g_merc_canhire_jit);
        return res;
    }

    out_used_fast = false;
    return g_orig_merc_can_hire(tmpl_void, tag, nullptr);
}

bool __fastcall DetourMercCanHire(void* tmpl_void, uint64_t tag, void* tooltip_out) {
    if (tooltip_out != nullptr || !tmpl_void || !g_cfg.bytecode_triggers || t_force_native_trig ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return g_orig_merc_can_hire(tmpl_void, tag, tooltip_out);
    }
    // Never cache dynamic mercenary templates (gs+0x2588), which are freed/reallocated across save-load!
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs) {
        auto* dyn_beg = *reinterpret_cast<void* const* const*>(gs + 0x2590);
        const int32_t dyn_cnt = *reinterpret_cast<const int32_t*>(gs + 0x259C);
        if (dyn_cnt > 256) {
            eu4::ScopedBoolGuard force_native(t_force_native_trig);
            return g_orig_merc_can_hire(tmpl_void, tag, tooltip_out);
        }
        if (dyn_beg && dyn_cnt > 0) {
            for (int32_t d = 0; d < dyn_cnt; ++d) {
                if (dyn_beg[d] == tmpl_void) {
                    // MUST set t_force_native_trig so DetourLogicTrigger never caches freed dynamic ASTs!
                    eu4::ScopedBoolGuard force_native(t_force_native_trig);
                    return g_orig_merc_can_hire(tmpl_void, tag, tooltip_out);
                }
            }
        }
    }
    bool used_fast = false;
    bool res = EvalMercCanHireFast(tmpl_void, tag, false, 0, used_fast);
    if (used_fast) {
        return VerifyTrigOrReturn("MercCanHire", tmpl_void, res, [&] {
            return g_orig_merc_can_hire(tmpl_void, tag, nullptr);
        });
    }
    return res;
}

TrigModBitsetIndex   g_merc_idx[2];
std::atomic<int32_t> g_merc_idx_state[2] = {0, 0};
SRWLOCK              g_merc_idx_lock = SRWLOCK_INIT;

int32_t EnsureMercIndex(void* const* beg, uint32_t n, uint64_t sample_tag) {
    if (!beg || n == 0 || n > 4096) return -1;
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    for (int32_t s = 0; s < 2; ++s) {
        if (g_merc_idx_state[s].load(std::memory_order_acquire) == 2 &&
            g_merc_idx[s].beg == beg && g_merc_idx[s].n == n && g_merc_idx[s].built_session == cur_ses) {
            return s;
        }
    }

    AcquireSRWLockExclusive(&g_merc_idx_lock);
    for (int32_t s = 0; s < 2; ++s) {
        if (g_merc_idx_state[s].load(std::memory_order_acquire) == 2 &&
            g_merc_idx[s].beg == beg && g_merc_idx[s].n == n && g_merc_idx[s].built_session == cur_ses) {
            ReleaseSRWLockExclusive(&g_merc_idx_lock);
            return s;
        }
    }
    int32_t slot = (g_merc_idx_state[0].load(std::memory_order_relaxed) != 2 ||
                    g_merc_idx[0].built_session != cur_ses ||
                    g_merc_idx[0].beg == beg) ? 0 : 1;
    g_merc_idx_state[slot].store(1, std::memory_order_release);

    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, sample_tag);

    TrigModBitsetIndex& idx = g_merc_idx[slot];
    const uint32_t W = (n + 63u) >> 6;
    idx.beg = beg;
    idx.n = n;
    idx.w = W;
    idx.max_inst_id = -1;
    idx.built_session = cur_ses;
    idx.entries.assign(n, TrigModKswiEntry{});
    idx.ptr_to_idx.clear();
    idx.ptr_to_idx.reserve(n * 2);

    auto zero_v = [W](std::vector<uint64_t>& v) { v.assign(W, 0ULL); };
    zero_v(idx.mask_valid);
    zero_v(idx.mask_any_tag);
    zero_v(idx.mask_subj_0);
    zero_v(idx.mask_subj_1);
    zero_v(idx.mask_any_subj_type);
    zero_v(idx.mask_no_reform);
    zero_v(idx.mask_any_gov);
    zero_v(idx.mask_any_relig);
    zero_v(idx.mask_any_rg);
    zero_v(idx.mask_any_cult);
    zero_v(idx.mask_any_cg);
    zero_v(idx.mask_no_cmod);
    zero_v(idx.mask_no_mis);
    zero_v(idx.mask_any_age);
    zero_v(idx.mask_no_owned_bldg);
    idx.watched_bldgs.clear();
    idx.watched_bldg_masks.clear();
    idx.tag_masks.clear();
    idx.gov_cat_masks.clear();
    idx.subj_type_masks.clear();
    idx.reform_masks.clear();
    idx.relig_masks.clear();
    idx.rg_masks.clear();
    idx.cult_masks.clear();
    idx.cg_masks.clear();
    idx.cmod_masks.clear();
    idx.mis_masks.clear();
    idx.age_masks.clear();

    std::unordered_map<uintptr_t, uint32_t> unindexed_vtbls;
    std::unordered_map<int32_t, uint32_t> bldg_to_watch;
    uint32_t c_val = 0, c_hp = 0, c_tag = 0, c_ref = 0, c_mis = 0, c_age = 0, c_yr = 0, c_cf = 0, c_bldg = 0, c_tech = 0;

    for (uint32_t i = 0; i < n; ++i) {
        void* tmpl = beg[i];
        if (!tmpl) continue;
        idx.entries[i].obj = tmpl;
        idx.ptr_to_idx[tmpl] = i;

        GovNameExtractAcc acc;
        auto* tb = reinterpret_cast<uint8_t*>(tmpl);
        if (*reinterpret_cast<const int32_t*>(tb + 0x1EC) > 0) {
            ExtractGovNameConjunction(tb + 0x1D8, true, 0, sc, acc, unindexed_vtbls);
        }
        if (acc.perm_false) continue;

        ++c_val;
        SetBit64(idx.mask_valid, i);
        auto& ent = idx.entries[i];
        ent.home_prov    = *reinterpret_cast<const int32_t*>(tb + 0x25C);
        ent.req_cflag_id = acc.req_cflag_id;
        ent.req_gflag_id = acc.req_gflag_id;
        ent.inst_or_mask = acc.inst_or_mask;
        ent.min_adm      = acc.min_adm;
        ent.min_dip      = acc.min_dip;
        ent.min_mil      = acc.min_mil;
        ent.min_tech[0]  = acc.min_tech[0];
        ent.min_tech[1]  = acc.min_tech[1];
        ent.min_tech[2]  = acc.min_tech[2];
        ent.req_female   = acc.req_female;
        ent.req_consort  = acc.req_consort;
        ent.req_is_eoc   = acc.req_is_eoc;
        ent.req_rev_target = acc.req_rev_target;
        ent.req_at_war   = acc.req_at_war;
        ent.min_cities   = acc.min_cities;
        ent.req_any_owned_prov = acc.req_any_owned_prov;
        ent.min_year     = acc.min_year;
        ent.max_year     = acc.max_year;
        if (ent.home_prov != 0) ++c_hp;
        if (acc.req_cflag_id != 0xFFFFu) ++c_cf;
        if (acc.min_year > -1000000 || acc.max_year < 1000000) ++c_yr;
        if (acc.min_tech[0] > 0 || acc.min_tech[1] > 0 || acc.min_tech[2] > 0) ++c_tech;
        if (acc.req_owned_bldg_id > 0) {
            auto bit = bldg_to_watch.find(acc.req_owned_bldg_id);
            uint32_t wi = 0;
            if (bit != bldg_to_watch.end()) {
                wi = bit->second;
            } else if (idx.watched_bldgs.size() < 64) {
                wi = static_cast<uint32_t>(idx.watched_bldgs.size());
                bldg_to_watch[acc.req_owned_bldg_id] = wi;
                idx.watched_bldgs.push_back(acc.req_owned_bldg_id);
                idx.watched_bldg_masks.emplace_back(W, 0ULL);
            } else {
                wi = 0xFFFFFFFFu;
            }
            if (wi != 0xFFFFFFFFu) {
                ++c_bldg;
                SetBit64(idx.watched_bldg_masks[wi], i);
            } else {
                SetBit64(idx.mask_no_owned_bldg, i);
            }
        } else {
            SetBit64(idx.mask_no_owned_bldg, i);
        }
        if (acc.inst_or_mask != 0) {
            unsigned long hi = 0;
            _BitScanReverse64(&hi, acc.inst_or_mask);
            if (static_cast<int32_t>(hi) > idx.max_inst_id) idx.max_inst_id = static_cast<int32_t>(hi);
        }

        IndexMaskKeys(acc.has_tag_req,   acc.tag_cids,   W, i, idx.tag_masks,       idx.mask_any_tag,       &c_tag);
        if (acc.req_subj != 1) SetBit64(idx.mask_subj_0, i);
        if (acc.req_subj != 0) SetBit64(idx.mask_subj_1, i);
        IndexMaskKeys(acc.has_st_req,    acc.st_ptrs,    W, i, idx.subj_type_masks, idx.mask_any_subj_type);
        IndexMaskKeys(acc.has_ref_req,   acc.ref_ptrs,   W, i, idx.reform_masks,    idx.mask_no_reform,     &c_ref);
        IndexMaskKeys(acc.has_gov_req,   acc.gov_cats,   W, i, idx.gov_cat_masks,   idx.mask_any_gov);
        IndexMaskKeys(acc.has_relig_req, acc.relig_ptrs, W, i, idx.relig_masks,     idx.mask_any_relig);
        IndexMaskKeys(acc.has_rg_req,    acc.rg_ptrs,    W, i, idx.rg_masks,        idx.mask_any_rg);
        IndexMaskKeys(acc.has_cult_req,  acc.cult_ptrs,  W, i, idx.cult_masks,      idx.mask_any_cult);
        IndexMaskKeys(acc.has_cg_req,    acc.cg_ptrs,    W, i, idx.cg_masks,        idx.mask_any_cg);
        IndexMaskKeys(acc.has_cmod_req,  acc.cmod_ptrs,  W, i, idx.cmod_masks,      idx.mask_no_cmod);
        IndexMaskKeys(acc.has_mis_req,   acc.mis_ptrs,   W, i, idx.mis_masks,       idx.mask_no_mis,        &c_mis);
        IndexMaskKeys(acc.has_age_req,   acc.age_ptrs,   W, i, idx.age_masks,       idx.mask_any_age,       &c_age);
    }

    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
    if (slot == 0) g_merc_total_entries = n;
    g_merc_idx_state[slot].store(2, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_merc_idx_lock);

    if (g_cfg.log_path[0]) {
        char extra[180];
        FormatTopUnindexedVtbls(unindexed_vtbls, extra, sizeof(extra));
        char buf[512];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [Merc K-SWI 24D #%d] N=%u (valid=%u, home=%u, bldg=%u(%zuw), tech=%u, tag=%u, ref=%u, mis=%u, age=%u, yr=%u, cf=%u) | other=[%s]",
                    slot, n, c_val, c_hp, c_bldg, idx.watched_bldgs.size(), c_tech, c_tag, c_ref, c_mis, c_age, c_yr, c_cf, extra);
        LogLine(g_cfg.log_path, buf);
    }
    return slot;
}

void __fastcall DetourAddAvailMercs(void* ctx_void, void* arr_void) {
    if (!ctx_void || !arr_void || g_cfg.verify_mode) {
        g_orig_add_avail_mercs(ctx_void, arr_void);
        return;
    }
    auto* ctry_void = *reinterpret_cast<void* const*>(ctx_void);
    auto* arr_b = reinterpret_cast<const uint8_t*>(arr_void);
    auto* beg = *reinterpret_cast<void* const* const*>(arr_b + 0x08);
    const int32_t cnt_i = *reinterpret_cast<const int32_t*>(arr_b + 0x14);
    if (!ctry_void || !beg || cnt_i <= 0 || cnt_i > 4096) {
        if (cnt_i > 0) g_orig_add_avail_mercs(ctx_void, arr_void);
        return;
    }
    // Never index or cache dynamic mercenary templates (gs+0x2588), which are freed/reallocated on save-load!
    const uintptr_t gs_chk = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs_chk && (arr_void == reinterpret_cast<void*>(gs_chk + 0x2588) ||
                   beg == *reinterpret_cast<void* const* const*>(gs_chk + 0x2590))) {
        g_orig_add_avail_mercs(ctx_void, arr_void);
        return;
    }
    const uint32_t n = static_cast<uint32_t>(cnt_i);
    auto* ctry = reinterpret_cast<const uint8_t*>(ctry_void);
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(ctry + 0x20);

    const int32_t slot = EnsureMercIndex(beg, n, tag);
    if (slot < 0) {
        g_orig_add_avail_mercs(ctx_void, arr_void);
        return;
    }

    LARGE_INTEGER q0{}, q1{};
    if (g_cfg.log_bench) QueryPerformanceCounter(&q0);

    const TrigModBitsetIndex& idx = g_merc_idx[slot];
    const uint32_t W = idx.w;

    uint64_t already_avail[64] = {};
    {
        auto* cur_arr = *reinterpret_cast<void* const* const*>(ctry + 0x23F0);
        const int32_t cur_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x23FC);
        if (cur_arr && cur_cnt > 0) {
            for (int32_t k = 0; k < cur_cnt; ++k) {
                auto* comp = reinterpret_cast<const uint8_t*>(cur_arr[k]);
                if (!comp) continue;
                void* t = *reinterpret_cast<void* const*>(comp + 0x28);
                auto it = idx.ptr_to_idx.find(t);
                if (it != idx.ptr_to_idx.end()) {
                    const uint32_t ti = it->second;
                    already_avail[ti >> 6] |= (1ULL << (ti & 63u));
                }
            }
        }
    }

    const int32_t this_cid = static_cast<int32_t>(static_cast<int16_t>(tag >> 32));
    const bool is_subj = (ctry[0x18F7] != 0);
    const uintptr_t subj_type = is_subj ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(ctry_void)) : 0;
    void* ctry_gov = g_fn_get_country_gov(ctry_void);
    const int32_t my_gov_cat = ctry_gov ? g_fn_get_gov_cat(ctry_gov) : -1;
    const uintptr_t my_relig = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
    const uintptr_t my_rg    = my_relig ? *reinterpret_cast<const uintptr_t*>(my_relig + 0x88) : 0;
    const uintptr_t my_cult  = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
    const uintptr_t my_cg    = my_cult  ? *reinterpret_cast<const uintptr_t*>(my_cult + 0xD8) : 0;

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t provs_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x1CA8) : 0;
    const uintptr_t cur_age = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x2420) : 0;
    const uint16_t* gf_beg = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB48) : nullptr;
    const uint16_t* gf_end = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB50) : nullptr;

    const uint64_t* ref_bits[32];
    uint32_t nref_hit = 0;
    bool ref_overflow = false;
    if (!idx.reform_masks.empty()) {
        ref_overflow = !ForEachCountryReform(ctry, [&](uintptr_t rp) {
            if (const uint64_t* rb = FindMaskPtr(idx.reform_masks, rp)) ref_bits[nref_hit++] = rb;
            return true;
        });
    }

    const uint64_t* cmod_bits[64];
    uint32_t ncmod_hit = 0;
    bool cmod_overflow = false;
    if (!idx.cmod_masks.empty()) {
        if (!ForEachCountryMod(ctry, [&](uintptr_t md, bool) {
                if (const uint64_t* cb = FindMaskPtr(idx.cmod_masks, md)) {
                    if (ncmod_hit < 64) cmod_bits[ncmod_hit++] = cb;
                    else { cmod_overflow = true; return false; }
                }
                return true;
            }, true, true, 64u)) {
            cmod_overflow = true;
        }
    }

    const uint64_t* mis_bits[64];
    uint32_t nmis_hit = 0;
    bool mis_overflow = false;
    if (!idx.mis_masks.empty()) {
        if (!ForEachCountryMission(ctry, [&](uintptr_t mp) {
                if (const uint64_t* mb = FindMaskPtr(idx.mis_masks, mp)) {
                    if (nmis_hit < 64) mis_bits[nmis_hit++] = mb;
                    else { mis_overflow = true; return false; }
                }
                return true;
            })) {
            mis_overflow = true;
        }
    }

    const uint64_t* tag_bits  = FindMaskI32(idx.tag_masks, this_cid);
    const uint64_t* gov_bits  = FindMaskI32(idx.gov_cat_masks, my_gov_cat);
    const uint64_t* st_bits   = is_subj ? FindMaskPtr(idx.subj_type_masks, subj_type) : nullptr;
    const uint64_t* rel_bits  = FindMaskPtr(idx.relig_masks, my_relig);
    const uint64_t* rg_bits   = FindMaskPtr(idx.rg_masks, my_rg);
    const uint64_t* cult_bits = FindMaskPtr(idx.cult_masks, my_cult);
    const uint64_t* cg_bits   = FindMaskPtr(idx.cg_masks, my_cg);
    const uint64_t* age_bits  = FindMaskPtr(idx.age_masks, cur_age);

    const int32_t cur_year = gs ? GetCurrentYearCached(gs) : 0;
    bool inst_valid = false;
    const uint64_t my_inst_mask = ReadCountryInstMask(ctry, idx.max_inst_id, inst_valid);
    const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280);
    const int32_t my_adm = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x48) : 999;
    const int32_t my_dip = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x4C) : 999;
    const int32_t my_mil = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x50) : 999;
    const int8_t  my_fem = ruler ? (ruler[0x74] ? 1 : 0) : -1;
    const int8_t  my_con = ruler ? (*reinterpret_cast<const uintptr_t*>(ruler + 0x78) ? 1 : 0) : -1;
    const uint8_t* tech_obj = *reinterpret_cast<const uint8_t* const*>(ctry + 0x2440);
    const int32_t* tech_arr = tech_obj ? *reinterpret_cast<const int32_t* const*>(tech_obj + 0x128) : nullptr;
    const int32_t my_t0 = tech_arr ? tech_arr[0] : 999;
    const int32_t my_t1 = tech_arr ? tech_arr[1] : 999;
    const int32_t my_t2 = tech_arr ? tech_arr[2] : 999;
    const int32_t my_cities = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8);
    const int32_t my_owned_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344);
    const uint64_t eoc_tag = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x1B50) : 0ULL;
    const uint64_t rev_tag = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x15E0) : 0ULL;
    const int8_t  my_eoc = ((eoc_tag >> 56) != 0ULL && static_cast<int16_t>(eoc_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;
    const int8_t  my_rev = ((rev_tag >> 56) != 0ULL && static_cast<int16_t>(rev_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;
    const int8_t  my_war = ctry[0x289B] ? 1 : 0;

    const TrigModKswiEntry* entries = idx.entries.data();
    void* add_buf[512];
    uint32_t add_cnt = 0;
    uint64_t cands_eval = 0;

    uint64_t cand_words[64];
    bool need_bldg_scan = false;
    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = idx.mask_valid[w] & ~already_avail[w];
        if (!bits) { cand_words[w] = 0; continue; }
        {
            uint64_t tb = idx.mask_any_tag[w];
            if (tag_bits) tb |= tag_bits[w];
            bits &= tb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        bits &= (is_subj ? idx.mask_subj_1[w] : idx.mask_subj_0[w]);
        if (!bits) { cand_words[w] = 0; continue; }
        {
            uint64_t gb = idx.mask_any_gov[w];
            if (gov_bits) gb |= gov_bits[w];
            bits &= gb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (cur_age) {
            uint64_t ab = idx.mask_any_age[w];
            if (age_bits) ab |= age_bits[w];
            bits &= ab;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!ref_overflow && !idx.reform_masks.empty()) {
            uint64_t rf = idx.mask_no_reform[w];
            for (uint32_t r = 0; r < nref_hit; ++r) rf |= ref_bits[r][w];
            bits &= rf;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!cmod_overflow && !idx.cmod_masks.empty()) {
            uint64_t cm = idx.mask_no_cmod[w];
            for (uint32_t r = 0; r < ncmod_hit; ++r) cm |= cmod_bits[r][w];
            bits &= cm;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (!mis_overflow && !idx.mis_masks.empty()) {
            uint64_t ms = idx.mask_no_mis[w];
            for (uint32_t r = 0; r < nmis_hit; ++r) ms |= mis_bits[r][w];
            bits &= ms;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t rb = idx.mask_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t rgb = idx.mask_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t cb = idx.mask_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        {
            uint64_t cgb = idx.mask_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        if (is_subj) {
            uint64_t sb = idx.mask_any_subj_type[w];
            if (st_bits) sb |= st_bits[w];
            bits &= sb;
            if (!bits) { cand_words[w] = 0; continue; }
        }
        cand_words[w] = bits;
        if ((bits & ~idx.mask_no_owned_bldg[w]) != 0ULL) need_bldg_scan = true;
    }

    if (need_bldg_scan && !idx.watched_bldgs.empty() && provs_base) {
        const uint32_t nw = static_cast<uint32_t>(idx.watched_bldgs.size());
        uint64_t rem = (nw == 64u) ? ~0ULL : ((1ULL << nw) - 1ULL);
        uint64_t found_mask = 0ULL;
        const int32_t* own_arr = *reinterpret_cast<const int32_t* const*>(ctry + 0x1338);
        const int32_t  own_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344);
        if (own_arr && own_cnt > 0) {
            const int32_t* wb = idx.watched_bldgs.data();
            for (int32_t p = 0; p < own_cnt && rem != 0ULL; ++p) {
                const int32_t pid = own_arr[p];
                if (pid <= 0) continue;
                const uint8_t* prov = reinterpret_cast<const uint8_t*>(provs_base + static_cast<int64_t>(pid) * 0x2E10LL);
                const uint8_t* b_beg = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B0);
                const uint8_t* b_end = *reinterpret_cast<const uint8_t* const*>(prov + 0x3B8);
                if (!b_beg || b_end <= b_beg) continue;
                const int32_t b_cnt = static_cast<int32_t>((b_end - b_beg) >> 4);
                uint64_t cur = rem;
                while (cur) {
                    unsigned long bi = 0;
                    _BitScanForward64(&bi, cur);
                    cur &= (cur - 1ULL);
                    const int32_t bid = wb[bi];
                    if (bid < b_cnt) {
                        const uint8_t* bslot = *reinterpret_cast<const uint8_t* const*>(b_beg + static_cast<size_t>(bid) * 16u);
                        if (bslot && *reinterpret_cast<const int32_t*>(bslot + 0x14) != 0) {
                            found_mask |= (1ULL << bi);
                            rem &= ~(1ULL << bi);
                        }
                    }
                }
            }
        }
        for (uint32_t w = 0; w < W; ++w) {
            if (!cand_words[w]) continue;
            uint64_t ok_b = idx.mask_no_owned_bldg[w];
            uint64_t fm = found_mask;
            while (fm) {
                unsigned long bi = 0;
                _BitScanForward64(&bi, fm);
                fm &= (fm - 1ULL);
                ok_b |= idx.watched_bldg_masks[bi][w];
            }
            cand_words[w] &= ok_b;
        }
    }

    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = cand_words[w];
        while (bits) {
            unsigned long bidx = 0;
            _BitScanForward64(&bidx, bits);
            bits &= (bits - 1ULL);
            const uint32_t i = (w << 6) + static_cast<uint32_t>(bidx);
            if (i >= n) break;
            const TrigModKswiEntry& e = entries[i];
            if (e.home_prov != 0 && !CheckMercHomeProvDiscovered(e.home_prov, tag, provs_base)) continue;
            if (e.req_any_owned_prov && my_owned_cnt <= 0) continue;
            if (e.req_is_eoc != -1 && my_eoc != e.req_is_eoc) continue;
            if (e.req_rev_target != -1 && my_rev != e.req_rev_target) continue;
            if (e.req_at_war != -1 && my_war != e.req_at_war) continue;
            if (e.min_cities > 0 && my_cities < e.min_cities) continue;
            if (cur_year < e.min_year || cur_year > e.max_year) continue;
            if (e.inst_or_mask != 0 && inst_valid && (my_inst_mask & e.inst_or_mask) == 0ULL) continue;
            if (e.min_adm > 0 && my_adm < e.min_adm) continue;
            if (e.min_dip > 0 && my_dip < e.min_dip) continue;
            if (e.min_mil > 0 && my_mil < e.min_mil) continue;
            if (e.min_tech[0] > 0 && my_t0 < e.min_tech[0]) continue;
            if (e.min_tech[1] > 0 && my_t1 < e.min_tech[1]) continue;
            if (e.min_tech[2] > 0 && my_t2 < e.min_tech[2]) continue;
            if (e.req_female != -1 && my_fem != -1 && my_fem != e.req_female) continue;
            if (e.req_consort != -1 && my_con != -1 && my_con != e.req_consort) continue;
            if (e.req_cflag_id != 0xFFFFu && !CheckCountryFlagSimd(static_cast<int16_t>(this_cid), e.req_cflag_id)) continue;
            if (e.req_gflag_id != 0xFFFFu && (!gf_beg || !SimdScanU16Array(gf_beg, gf_end, e.req_gflag_id))) continue;

            ++cands_eval;
            bool used_fast = false;
            bool ok_hire = false;
            if (g_cfg.bytecode_triggers && !t_force_native_trig && !AnyFlatBypass() && FastGetLocalVarDepth() == 0) {
                ok_hire = EvalMercCanHireFast(e.obj, tag, true, provs_base, used_fast);
            } else {
                ok_hire = g_orig_merc_can_hire(e.obj, tag, nullptr);
            }
            if (ok_hire) {
                if (add_cnt < 512) add_buf[add_cnt++] = e.obj;
                else { add_cnt = 513; break; }
            }
        }
        if (add_cnt > 512) break;
    }

    if (add_cnt > 512) {
        g_orig_add_avail_mercs(ctx_void, arr_void);
    } else if (add_cnt > 0) {
        g_merc_kswi_added.fetch_add(add_cnt, std::memory_order_relaxed);
        struct StackMercCArray {
            void*   vtbl_unused;
            void**  data;
            int32_t cap;
            int32_t size;
        } tmp_arr = {nullptr, add_buf, static_cast<int32_t>(add_cnt), static_cast<int32_t>(add_cnt)};
        g_orig_add_avail_mercs(ctx_void, &tmp_arr);
    }

    if (g_cfg.verify_rk && add_cnt <= 512) {
        const int32_t mid_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x23FC);
        g_orig_add_avail_mercs(ctx_void, arr_void);
        const int32_t after_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x23FC);
        if (after_cnt != mid_cnt) {
            RecordTrigVerify("MercKSWI", ctry_void, false, true);
        }
    }

    if (g_cfg.log_bench) {
        QueryPerformanceCounter(&q1);
        g_merc_kswi_calls.fetch_add(1, std::memory_order_relaxed);
        g_merc_kswi_cands.fetch_add(cands_eval, std::memory_order_relaxed);
        g_merc_kswi_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    }
}

using Eu4GeoIndex    = eng::cw::GeoSemiJoinIndex<4u, 16384u>;
using Eu4GeoSnapshot = Eu4GeoIndex::Snapshot;
Eu4GeoIndex g_geo_prov_idx{};

Eu4GeoSnapshot* GetOrBuildStaticGeoProvIndex(uintptr_t gs) {
    if (!gs) return nullptr;
    const uintptr_t all_provs_u = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_AllProvs);
    const int32_t   all_cnt     = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_AllProvCnt);
    if (!all_provs_u || all_cnt <= 0 || all_cnt > 65536) return nullptr;

    return g_geo_prov_idx.GetOrBuild(eu4_simcache::GetSessionEpoch(), gs, all_provs_u, all_cnt, [&](Eu4GeoSnapshot& idx) {
        idx.layers[0].reserve(128);
        idx.layers[1].reserve(512);
        idx.layers[2].reserve(512);
        idx.layers[3].reserve(2048);

        const auto* all_provs = reinterpret_cast<const uint8_t* const*>(all_provs_u);
        int32_t valid_land = 0;
        for (int32_t i = 0; i < all_cnt; ++i) {
            const uint8_t* prov = all_provs[i];
            if (!prov) continue;
            const uint8_t* pdef = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            if (!pdef || (pdef[0x228] & 8u) == 0u || (pdef[0x229] & 8u) != 0u) continue;
            ++valid_land;
            const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
            if (pid <= 0) continue;

            const uint8_t* area = *reinterpret_cast<const uint8_t* const*>(pdef + 0x40);
            if (area) {
                idx.AddEntry(3u, area, pid);
                idx.AddEntry(0u, *reinterpret_cast<const void* const*>(area + 0x18), pid);
            }
            idx.AddEntry(1u, *reinterpret_cast<const void* const*>(prov + 0x558), pid);

            const auto* pg_beg = *reinterpret_cast<const void* const* const*>(prov + 0x568);
            const auto* pg_end = *reinterpret_cast<const void* const* const*>(prov + 0x570);
            if (pg_beg && pg_end > pg_beg && (pg_end - pg_beg) <= 128) {
                for (const void* const* p = pg_beg; p < pg_end; ++p) {
                    idx.AddEntry(2u, *p, pid, true);
                }
            }
        }
        idx.total_valid_cnt = valid_land;
    });
}

const std::vector<int32_t>* ResolveStaticGeoChildPids(Eu4GeoSnapshot* geo, void* geo_ch, uint8_t geo_kind) {
    if (!geo || !geo_ch || geo_kind == 0u || geo_kind > 4u) return nullptr;
    const uintptr_t key = reinterpret_cast<uintptr_t>(geo_ch);
    const std::vector<int32_t>* cached = nullptr;
    uint8_t status = 0u;
    if (geo->LookupCached(key, cached, status)) {
        return (status == 1u) ? cached : nullptr;
    }

    if (eu4::RVA_g_MapDatabase == 0) return nullptr;
    const void* db = *reinterpret_cast<const void* const*>(g_eu4_base + eu4::RVA_g_MapDatabase);
    if (!db) return nullptr;

    uintptr_t lookup_rva = 0;
    if (geo_kind == 4u)      lookup_rva = eu4::RVA_LookupArea;
    else if (geo_kind == 3u) lookup_rva = eu4::RVA_LookupProvGroup;
    else if (geo_kind == 2u) lookup_rva = eu4::RVA_Fn_FindRegion;
    else if (geo_kind == 1u) lookup_rva = eu4::RVA_LookupRegion;
    if (lookup_rva == 0) return nullptr;

    using FnDbLookup = const void*(__fastcall*)(const void* db, const void* std_str_key);
    const void* target_ptr = reinterpret_cast<FnDbLookup>(g_eu4_base + lookup_rva)(
        db, reinterpret_cast<const uint8_t*>(geo_ch) + 0x68u);
    return geo->CacheLeafResult(key, static_cast<size_t>(geo_kind - 1u), target_ptr);
}

__forceinline uint8_t ClassifyStaticGeoChild(void* ch, uintptr_t vt_area, uintptr_t vt_pg, uintptr_t vt_reg, uintptr_t vt_sreg) noexcept {
    if (!ch) return 0u;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
    uint8_t gk = 0u;
    if (vt == vt_area)      gk = 4u;
    else if (vt == vt_pg)   gk = 3u;
    else if (vt == vt_reg)  gk = 2u;
    else if (vt == vt_sreg) gk = 1u;
    if (gk != 0u && (*reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(ch) + 0x60u) & 0x4000u) == 0u) {
        return gk;
    }
    return 0u;
}

__forceinline bool IsPlainAndTriggerObj(void* ch, uintptr_t fn_and_eval) noexcept {
    if (!ch || fn_and_eval == 0u) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
    return (*reinterpret_cast<const uintptr_t*>(vt + 0x30u) == fn_and_eval);
}

const std::vector<int32_t>* ResolveStaticGeoOrUnionPids(
    Eu4GeoSnapshot* geo, void* or_ch,
    uintptr_t vt_area, uintptr_t vt_pg, uintptr_t vt_reg, uintptr_t vt_sreg,
    uintptr_t fn_and_eval, bool& out_exact) {
    out_exact = false;
    if (!geo || !or_ch) return nullptr;
    const uintptr_t key = reinterpret_cast<uintptr_t>(or_ch);
    const std::vector<int32_t>* cached = nullptr;
    uint8_t status = 0u;
    if (geo->LookupCached(key, cached, status)) {
        if (status == 1u || status == 3u) {
            out_exact = (status == 1u);
            return cached;
        }
        return nullptr;
    }

    const auto* ob = reinterpret_cast<const uint8_t*>(or_ch);
    auto* or_arr = *reinterpret_cast<void* const* const*>(ob + 0x08);
    const int32_t or_cnt = *reinterpret_cast<const int32_t*>(ob + 0x14);
    uint8_t new_status = 2u;
    std::vector<int32_t> merged;

    if (or_arr && or_cnt > 0 && or_cnt <= 32) {
        bool all_ok = true;
        bool all_pure_leaf = true;
        const std::vector<int32_t>* branch_vecs[32]{};
        for (int32_t i = 0; i < or_cnt; ++i) {
            void* br = or_arr[i];
            if (!br) { all_ok = false; break; }
            uint8_t gk = ClassifyStaticGeoChild(br, vt_area, vt_pg, vt_reg, vt_sreg);
            if (gk != 0u) {
                const std::vector<int32_t>* bv = ResolveStaticGeoChildPids(geo, br, gk);
                if (!bv) { all_ok = false; break; }
                branch_vecs[i] = bv;
            } else if (IsPlainAndTriggerObj(br, fn_and_eval)) {
                all_pure_leaf = false;
                const auto* ab = reinterpret_cast<const uint8_t*>(br);
                auto* a_arr = *reinterpret_cast<void* const* const*>(ab + 0x08);
                const int32_t a_cnt = *reinterpret_cast<const int32_t*>(ab + 0x14);
                const std::vector<int32_t>* best_bv = nullptr;
                if (a_arr && a_cnt > 0 && a_cnt <= 32) {
                    for (int32_t j = 0; j < a_cnt; ++j) {
                        uint8_t agk = ClassifyStaticGeoChild(a_arr[j], vt_area, vt_pg, vt_reg, vt_sreg);
                        if (agk != 0u) {
                            const std::vector<int32_t>* bv = ResolveStaticGeoChildPids(geo, a_arr[j], agk);
                            if (bv && (!best_bv || bv->size() < best_bv->size())) best_bv = bv;
                        }
                    }
                }
                if (!best_bv) { all_ok = false; break; }
                branch_vecs[i] = best_bv;
            } else {
                all_ok = false;
                break;
            }
        }
        if (all_ok) {
            size_t tot = 0;
            for (int32_t i = 0; i < or_cnt; ++i) tot += branch_vecs[i]->size();
            merged.reserve(tot);
            for (int32_t i = 0; i < or_cnt; ++i) {
                merged.insert(merged.end(), branch_vecs[i]->begin(), branch_vecs[i]->end());
            }
            std::sort(merged.begin(), merged.end());
            merged.erase(std::unique(merged.begin(), merged.end()), merged.end());
            if (static_cast<int32_t>(merged.size()) < (geo->total_valid_cnt * 3) / 4) {
                new_status = all_pure_leaf ? 1u : 3u;
            }
        }
    }

    return geo->CacheUnionResult(key, std::move(merged), new_status, out_exact);
}

__forceinline bool EvalNativeTriggerChildrenSkipOne(void* const* arr, int32_t cnt, int32_t skip_idx, void* scope) {
    using FnEvalChild = bool(__fastcall*)(void*, void*);
    for (int32_t i = 0; i < cnt; ++i) {
        if (i == skip_idx) continue;
        void* ch = arr[i];
        if (!ch) continue;
        auto* vt = *reinterpret_cast<void* const* const*>(ch);
        if (!reinterpret_cast<FnEvalChild>(vt[6])(ch, scope)) return false;
    }
    return true;
}

bool __fastcall DetourAnyProvinceTrig(void* trig_void, void* parent_scope, uint64_t a3, uint64_t a4) {
    if (!trig_void || !parent_scope || t_force_native_trig || g_cfg.verify_mode ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    }
    auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
    auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
    const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
    if (!arr || cnt <= 0 || cnt > 64) {
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    }

    const uintptr_t vt_owned = g_eu4_base + eu4::RVA_Vtbl_TrigOwnedBy;
    const uintptr_t vt_subjh = g_eu4_base + eu4::RVA_Vtbl_TrigSubjHolds;
    const uintptr_t vt_ctrl  = g_eu4_base + eu4::RVA_Vtbl_TrigControlledBy;
    const uintptr_t vt_area  = eu4::RVA_Vtbl_TrigArea        ? (g_eu4_base + eu4::RVA_Vtbl_TrigArea)        : 0;
    const uintptr_t vt_pg    = eu4::RVA_Vtbl_TrigProvGroup   ? (g_eu4_base + eu4::RVA_Vtbl_TrigProvGroup)   : 0;
    const uintptr_t vt_reg   = eu4::RVA_Vtbl_TrigRegion      ? (g_eu4_base + eu4::RVA_Vtbl_TrigRegion)      : 0;
    const uintptr_t vt_sreg  = eu4::RVA_Vtbl_TrigSuperRegion ? (g_eu4_base + eu4::RVA_Vtbl_TrigSuperRegion) : 0;
    const uintptr_t vt_or    = eu4::RVA_Vtbl_OrTrig          ? (g_eu4_base + eu4::RVA_Vtbl_OrTrig)          : 0;
    const uintptr_t fn_and   = eu4::kHookAndTrig.rva         ? (g_eu4_base + eu4::kHookAndTrig.rva)         : 0;

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    Eu4GeoSnapshot* geo_idx = nullptr;
    auto ensure_geo = [&]() -> Eu4GeoSnapshot* {
        if (!geo_idx && gs) geo_idx = GetOrBuildStaticGeoProvIndex(gs);
        return geo_idx;
    };

    void*                       join_ch         = nullptr;
    void*                       ctrl_ch         = nullptr;
    const std::vector<int32_t>* geo_pids        = nullptr;
    int32_t                     geo_skip_idx    = -1;
    bool                        is_subj_holds   = false;
    bool                        geo_is_area     = false;

    auto consider_geo = [&](const std::vector<int32_t>* cand, int32_t skip_idx, bool is_area) {
        if (!cand) return;
        if (!geo_pids || cand->size() < geo_pids->size()) {
            geo_pids     = cand;
            geo_skip_idx = skip_idx;
            geo_is_area  = is_area;
        }
    };

    auto scan_child = [&](void* ch, int32_t direct_idx) {
        if (!ch) return;
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
        if (vt == vt_owned) {
            if (!join_ch || is_subj_holds) { join_ch = ch; is_subj_holds = false; }
        } else if (vt == vt_subjh) {
            if (!join_ch) { join_ch = ch; is_subj_holds = true; }
        } else if (vt == vt_ctrl && !ctrl_ch) {
            ctrl_ch = ch;
        } else {
            const uint8_t gk = ClassifyStaticGeoChild(ch, vt_area, vt_pg, vt_reg, vt_sreg);
            if (gk != 0u) {
                if (Eu4GeoSnapshot* g = ensure_geo()) {
                    consider_geo(ResolveStaticGeoChildPids(g, ch, gk), direct_idx, (gk == 4u));
                }
            } else if (vt == vt_or) {
                if (Eu4GeoSnapshot* g = ensure_geo()) {
                    bool exact = false;
                    const std::vector<int32_t>* uv = ResolveStaticGeoOrUnionPids(g, ch, vt_area, vt_pg, vt_reg, vt_sreg, fn_and, exact);
                    consider_geo(uv, exact ? direct_idx : -1, false);
                }
            }
        }
    };

    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        if (!ch) continue;
        if (IsPlainAndTriggerObj(ch, fn_and)) {
            const auto* ab = reinterpret_cast<const uint8_t*>(ch);
            auto* a_arr = *reinterpret_cast<void* const* const*>(ab + 0x08);
            const int32_t a_cnt = *reinterpret_cast<const int32_t*>(ab + 0x14);
            if (a_arr && a_cnt > 0 && a_cnt <= 32) {
                for (int32_t j = 0; j < a_cnt; ++j) scan_child(a_arr[j], -1);
            }
        } else {
            scan_child(ch, i);
        }
    }

    auto run_geo_pushdown = [&]() -> bool {
        if (geo_pids->empty()) {
            HOT_INC(g_semijoin_prov_geo_hits);
            return VerifyTrigOrReturn("SemiJoinAnyProvGeo", trig_void, false, [&] {
                return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
            });
        }
        if (cnt == 1 && geo_skip_idx == 0) {
            HOT_INC(g_semijoin_prov_geo_hits);
            return VerifyTrigOrReturn("SemiJoinAnyProvGeo", trig_void, true, [&] {
                return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
            });
        }
        using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
        auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
        alignas(16) uint8_t sc[0xD0];
        fn_sctor(sc, 0, parent_scope);
        CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
        bool res = false;
        const int32_t* pdata = geo_pids->data();
        const size_t   pcnt  = geo_pids->size();
        for (size_t i = 0; i < pcnt; ++i) {
            *reinterpret_cast<int32_t*>(sc + 0x28)  = pdata[i];
            *reinterpret_cast<uint64_t*>(sc + 0x2C) = 0x00000000002D2D2DULL;
            if (ct) {
                if (EvalCompiledTrigger(ct, sc)) { res = true; break; }
            } else if (EvalNativeTriggerChildrenSkipOne(arr, cnt, geo_skip_idx, sc)) {
                res = true;
                break;
            }
        }
        g_fn_cscope_dtor(sc);
        HOT_INC(g_semijoin_prov_geo_hits);
        return VerifyTrigOrReturn("SemiJoinAnyProvGeo", trig_void, res, [&] {
            return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
        });
    };

    if (!join_ch) {
        if (ctrl_ch && tl_tm_active > 0 && eu4_simcache::IsInMonCtrySer()) {
            const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
            const uint8_t* const* ctry_arr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118) : nullptr;
            const int32_t ctry_cnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124) : 0;
            if (ctry_arr && ctry_cnt > 0) {
                auto* cb = reinterpret_cast<const uint8_t*>(ctrl_ch);
                uint64_t ctag = *reinterpret_cast<const uint64_t*>(cb + 0x48);
                bool resolved_tag = ((ctag >> 56) != 0ULL);
                const uint32_t cfl = *reinterpret_cast<const uint32_t*>(cb + 0x60);
                if (!resolved_tag && (cfl & (1u << 14)) != 0u &&
                    (cfl & (2u | 4u | 8u | 16u)) != 0u && (cfl & (1u | 0x20u | 0x40u | 0x80u)) == 0u) {
                    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
                    using FnResolveTag = uint64_t*(__fastcall*)(void* trig, uint64_t* out_tag, void* scope);
                    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
                    auto fn_rtag  = reinterpret_cast<FnResolveTag>(g_eu4_base + eu4::RVA_TrigGetSrcCountry);
                    alignas(16) uint8_t sc[0xD0];
                    fn_sctor(sc, 0, parent_scope);
                    uint64_t tmp_t = 0;
                    ctag = *fn_rtag(ctrl_ch, &tmp_t, sc);
                    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
                    resolved_tag = ((ctag >> 56) != 0ULL);
                }
                if (resolved_tag && ((ctag >> 48) & 0xFFu) != 7u) {
                    const int32_t cid = static_cast<int32_t>(static_cast<int16_t>(ctag >> 32));
                    if (cid >= 0 && cid < ctry_cnt && !IsExcludedCountryId(cid) && ctry_arr[cid]) {
                        const uint8_t* tc = ctry_arr[cid];
                        if (*reinterpret_cast<const int32_t*>(tc + 0x1344) == 0 && tc[0x289B] == 0u) {
                            HOT_INC(g_semijoin_prov_hits);
                            return VerifyTrigOrReturn("SemiJoinAnyProvCtrl", trig_void, false, [&] {
                                return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
                            });
                        }
                    }
                }
            }
        }
        if (geo_pids) {
            return run_geo_pushdown();
        }
        bool flag_idx_res = false;
        if (mt_custom::TryEvalAnyProvFlagIndexed(trig_void, parent_scope, flag_idx_res)) {
            return flag_idx_res;
        }
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    }

    const uintptr_t provs_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x1CA8) : 0;
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* ctry_arr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118) : nullptr;
    const int32_t ctry_cnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124) : 0;
    if (!provs_base || !ctry_arr || ctry_cnt <= 0) {
        if (geo_pids) return run_geo_pushdown();
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    }

    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
    using FnResolveTag = uint64_t*(__fastcall*)(void* trig, uint64_t* out_tag, void* scope);
    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
    auto fn_rtag  = reinterpret_cast<FnResolveTag>(g_eu4_base + eu4::RVA_TrigGetSrcCountry);

    alignas(16) uint8_t sc[0xD0];
    fn_sctor(sc, 0, parent_scope);

    uint64_t tgt_tag = *reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(join_ch) + 0x48);
    if ((tgt_tag >> 56) == 0ULL) {
        const uint32_t jfl = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(join_ch) + 0x60);
        if ((jfl & 0x4000u) == 0u || (jfl & (2u | 4u | 8u | 16u)) == 0u || (jfl & (1u | 0x20u | 0x40u | 0x80u)) != 0u) {
            g_fn_cscope_dtor(sc);
            if (geo_pids) return run_geo_pushdown();
            return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
        }
        uint64_t tmp_t = 0;
        tgt_tag = *fn_rtag(join_ch, &tmp_t, sc);
    }
    const uint8_t t_valid = static_cast<uint8_t>(tgt_tag >> 56);
    const uint8_t t_type  = static_cast<uint8_t>(tgt_tag >> 48);
    const int32_t t_cid   = static_cast<int32_t>(static_cast<int16_t>(tgt_tag >> 32));
    if (t_valid == 0 || t_type == 7u || t_cid < 0 || t_cid >= ctry_cnt || !ctry_arr[t_cid]) {
        g_fn_cscope_dtor(sc);
        if (geo_pids) return run_geo_pushdown();
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    }

    const uint8_t* tc = ctry_arr[t_cid];
    if (geo_pids) {
        const int32_t tc_pcnt = *reinterpret_cast<const int32_t*>(tc + 0x1344);
        if (geo_pids->empty() || static_cast<size_t>(tc_pcnt) > geo_pids->size() || (is_subj_holds && geo_is_area)) {
            g_fn_cscope_dtor(sc);
            return run_geo_pushdown();
        }
    }

    CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
    auto eval_country_provs = [&](const uint8_t* c) -> bool {
        if (!c) return false;
        const int32_t* p_arr = *reinterpret_cast<const int32_t* const*>(c + 0x1338);
        const int32_t  p_cnt = *reinterpret_cast<const int32_t*>(c + 0x1344);
        if (!p_arr || p_cnt <= 0) return false;
        for (int32_t p = 0; p < p_cnt; ++p) {
            const int32_t pid = p_arr[p];
            if (pid <= 0) continue;
            const uint8_t* prov = reinterpret_cast<const uint8_t*>(provs_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            const uint8_t* pdef = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            if (!pdef || (pdef[0x228] & 8u) == 0u || (pdef[0x229] & 8u) != 0u) continue;
            *reinterpret_cast<int32_t*>(sc + 0x28)  = pid;
            *reinterpret_cast<uint64_t*>(sc + 0x2C) = 0x00000000002D2D2DULL;
            if (ct) {
                if (EvalCompiledTrigger(ct, sc)) return true;
            } else if (EvalNativeTriggerChildren(arr, cnt, sc)) {
                return true;
            }
        }
        return false;
    };

    bool res = eval_country_provs(tc);
    if (!res && is_subj_holds) {
        int32_t bfs_cids[512];
        int32_t bfs_head = 0;
        int32_t bfs_tail = 0;
        bfs_cids[bfs_tail++] = t_cid;
        bool bfs_overflow = false;
        while (bfs_head < bfs_tail && !res) {
            const uint8_t* cur_c = ctry_arr[bfs_cids[bfs_head++]];
            if (!cur_c) continue;
            const uint64_t* sbeg = *reinterpret_cast<const uint64_t* const*>(cur_c + 0x1A18);
            const uint64_t* send = *reinterpret_cast<const uint64_t* const*>(cur_c + 0x1A20);
            if (!sbeg || send <= sbeg) continue;
            for (const uint64_t* sp = sbeg; sp < send; ++sp) {
                const uint64_t stag = *sp;
                if ((stag >> 56) == 0ULL) continue;
                const int32_t scid = static_cast<int32_t>(static_cast<int16_t>(stag >> 32));
                if (scid < 0 || scid >= ctry_cnt || !ctry_arr[scid]) continue;
                bool dup = false;
                for (int32_t k = 0; k < bfs_tail; ++k) {
                    if (bfs_cids[k] == scid) { dup = true; break; }
                }
                if (dup) continue;
                if (bfs_tail >= 512) { bfs_overflow = true; break; }
                bfs_cids[bfs_tail++] = scid;
                if (eval_country_provs(ctry_arr[scid])) { res = true; break; }
            }
            if (bfs_overflow) break;
        }
        if (bfs_overflow && !res) {
            g_fn_cscope_dtor(sc);
            if (geo_pids) return run_geo_pushdown();
            return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
        }
    }

    g_fn_cscope_dtor(sc);
    HOT_INC(g_semijoin_prov_hits);

    return VerifyTrigOrReturn("SemiJoinAnyProv", trig_void, res, [&] {
        return g_orig_any_province_trig(trig_void, parent_scope, a3, a4);
    });
}

void __fastcall DetourAllProvCount(void* trig_void, void* parent_scope, int32_t* out_matched, int32_t* out_total) {
    if (!trig_void || !parent_scope || !out_matched || !out_total || t_force_native_trig ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }
    auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
    auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
    const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
    if (!arr || cnt <= 0 || cnt > 64) {
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    Eu4GeoSnapshot* geo_idx = GetOrBuildStaticGeoProvIndex(gs);
    if (!geo_idx) {
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }

    const uintptr_t vt_owned = g_eu4_base + eu4::RVA_Vtbl_TrigOwnedBy;
    const uintptr_t vt_subjh = g_eu4_base + eu4::RVA_Vtbl_TrigSubjHolds;
    const uintptr_t vt_area  = eu4::RVA_Vtbl_TrigArea        ? (g_eu4_base + eu4::RVA_Vtbl_TrigArea)        : 0;
    const uintptr_t vt_pg    = eu4::RVA_Vtbl_TrigProvGroup   ? (g_eu4_base + eu4::RVA_Vtbl_TrigProvGroup)   : 0;
    const uintptr_t vt_reg   = eu4::RVA_Vtbl_TrigRegion      ? (g_eu4_base + eu4::RVA_Vtbl_TrigRegion)      : 0;
    const uintptr_t vt_sreg  = eu4::RVA_Vtbl_TrigSuperRegion ? (g_eu4_base + eu4::RVA_Vtbl_TrigSuperRegion) : 0;
    const uintptr_t vt_or    = eu4::RVA_Vtbl_OrTrig          ? (g_eu4_base + eu4::RVA_Vtbl_OrTrig)          : 0;
    const uintptr_t fn_and   = eu4::kHookAndTrig.rva         ? (g_eu4_base + eu4::kHookAndTrig.rva)         : 0;

    void*                       join_ch       = nullptr;
    const std::vector<int32_t>* geo_pids      = nullptr;
    int32_t                     geo_skip_idx  = -1;
    bool                        is_subj_holds = false;
    bool                        geo_is_area   = false;

    auto consider_geo = [&](const std::vector<int32_t>* cand, int32_t skip_idx, bool is_area) {
        if (!cand) return;
        if (!geo_pids || cand->size() < geo_pids->size()) {
            geo_pids     = cand;
            geo_skip_idx = skip_idx;
            geo_is_area  = is_area;
        }
    };

    auto scan_child = [&](void* ch, int32_t direct_idx) {
        if (!ch) return;
        const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
        if (vt == vt_owned) {
            if (!join_ch || is_subj_holds) { join_ch = ch; is_subj_holds = false; }
        } else if (vt == vt_subjh) {
            if (!join_ch) { join_ch = ch; is_subj_holds = true; }
        } else {
            const uint8_t gk = ClassifyStaticGeoChild(ch, vt_area, vt_pg, vt_reg, vt_sreg);
            if (gk != 0u) {
                consider_geo(ResolveStaticGeoChildPids(geo_idx, ch, gk), direct_idx, (gk == 4u));
            } else if (vt == vt_or) {
                bool exact = false;
                const std::vector<int32_t>* uv = ResolveStaticGeoOrUnionPids(geo_idx, ch, vt_area, vt_pg, vt_reg, vt_sreg, fn_and, exact);
                consider_geo(uv, exact ? direct_idx : -1, false);
            }
        }
    };

    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        if (!ch) continue;
        if (IsPlainAndTriggerObj(ch, fn_and)) {
            const auto* ab = reinterpret_cast<const uint8_t*>(ch);
            auto* a_arr = *reinterpret_cast<void* const* const*>(ab + 0x08);
            const int32_t a_cnt = *reinterpret_cast<const int32_t*>(ab + 0x14);
            if (a_arr && a_cnt > 0 && a_cnt <= 32) {
                for (int32_t j = 0; j < a_cnt; ++j) scan_child(a_arr[j], -1);
            }
        } else {
            scan_child(ch, i);
        }
    }

    if (!join_ch && !geo_pids) {
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }

    auto run_geo_count = [&]() {
        if (geo_pids->empty()) {
            *out_total += geo_idx->total_valid_cnt;
            HOT_INC(g_semijoin_allprov_hits);
            return;
        }
        if (cnt == 1 && geo_skip_idx == 0) {
            *out_matched += static_cast<int32_t>(geo_pids->size());
            *out_total   += geo_idx->total_valid_cnt;
            HOT_INC(g_semijoin_allprov_hits);
            return;
        }
        using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
        auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
        alignas(16) uint8_t sc[0xD0];
        fn_sctor(sc, 0, parent_scope);
        CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
        int32_t matched = 0;
        const int32_t* pdata = geo_pids->data();
        const size_t   pcnt  = geo_pids->size();
        for (size_t i = 0; i < pcnt; ++i) {
            *reinterpret_cast<int32_t*>(sc + 0x28)  = pdata[i];
            *reinterpret_cast<uint64_t*>(sc + 0x2C) = 0x00000000002D2D2DULL;
            if (ct) {
                if (EvalCompiledTrigger(ct, sc)) ++matched;
            } else if (EvalNativeTriggerChildrenSkipOne(arr, cnt, geo_skip_idx, sc)) {
                ++matched;
            }
        }
        g_fn_cscope_dtor(sc);
        *out_matched += matched;
        *out_total   += geo_idx->total_valid_cnt;
        HOT_INC(g_semijoin_allprov_hits);
    };

    if (!join_ch) {
        run_geo_count();
        return;
    }

    const uintptr_t provs_base = *reinterpret_cast<const uintptr_t*>(gs + 0x1CA8);
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* ctry_arr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118) : nullptr;
    const int32_t ctry_cnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124) : 0;
    if (!provs_base || !ctry_arr || ctry_cnt <= 0) {
        if (geo_pids) { run_geo_count(); return; }
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }

    using FnScopeCtor  = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
    using FnResolveTag = uint64_t*(__fastcall*)(void* trig, uint64_t* out_tag, void* scope);
    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
    auto fn_rtag  = reinterpret_cast<FnResolveTag>(g_eu4_base + eu4::RVA_TrigGetSrcCountry);

    alignas(16) uint8_t sc[0xD0];
    fn_sctor(sc, 0, parent_scope);

    uint64_t tgt_tag = *reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(join_ch) + 0x48);
    if ((tgt_tag >> 56) == 0ULL) {
        const uint32_t jfl = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(join_ch) + 0x60);
        if ((jfl & 0x4000u) == 0u || (jfl & (2u | 4u | 8u | 16u)) == 0u || (jfl & (1u | 0x20u | 0x40u | 0x80u)) != 0u) {
            g_fn_cscope_dtor(sc);
            if (geo_pids) { run_geo_count(); return; }
            g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
            return;
        }
        uint64_t tmp_t = 0;
        tgt_tag = *fn_rtag(join_ch, &tmp_t, sc);
    }
    const uint8_t t_valid = static_cast<uint8_t>(tgt_tag >> 56);
    const uint8_t t_type  = static_cast<uint8_t>(tgt_tag >> 48);
    const int32_t t_cid   = static_cast<int32_t>(static_cast<int16_t>(tgt_tag >> 32));
    if (t_valid == 0 || t_type == 7u || t_cid < 0 || t_cid >= ctry_cnt || !ctry_arr[t_cid]) {
        g_fn_cscope_dtor(sc);
        if (geo_pids) { run_geo_count(); return; }
        g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
        return;
    }

    const uint8_t* tc = ctry_arr[t_cid];
    if (geo_pids) {
        const int32_t tc_pcnt = *reinterpret_cast<const int32_t*>(tc + 0x1344);
        if (geo_pids->empty() || static_cast<size_t>(tc_pcnt) > geo_pids->size() || (is_subj_holds && geo_is_area)) {
            g_fn_cscope_dtor(sc);
            run_geo_count();
            return;
        }
    }

    CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
    int32_t matched = 0;
    auto count_country_provs = [&](const uint8_t* c) {
        if (!c) return;
        const int32_t* p_arr = *reinterpret_cast<const int32_t* const*>(c + 0x1338);
        const int32_t  p_cnt = *reinterpret_cast<const int32_t*>(c + 0x1344);
        if (!p_arr || p_cnt <= 0) return;
        for (int32_t p = 0; p < p_cnt; ++p) {
            const int32_t pid = p_arr[p];
            if (pid <= 0) continue;
            const uint8_t* prov = reinterpret_cast<const uint8_t*>(provs_base + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
            const uint8_t* pdef = *reinterpret_cast<const uint8_t* const*>(prov + 0x28);
            if (!pdef || (pdef[0x228] & 8u) == 0u || (pdef[0x229] & 8u) != 0u) continue;
            *reinterpret_cast<int32_t*>(sc + 0x28)  = pid;
            *reinterpret_cast<uint64_t*>(sc + 0x2C) = 0x00000000002D2D2DULL;
            if (ct) {
                if (EvalCompiledTrigger(ct, sc)) ++matched;
            } else if (EvalNativeTriggerChildren(arr, cnt, sc)) {
                ++matched;
            }
        }
    };

    if (is_subj_holds) {
        int32_t seen_cids[512];
        int32_t bfs_head = 0;
        int32_t seen_cnt = 0;
        seen_cids[seen_cnt++] = t_cid;
        bool bfs_overflow = false;
        while (bfs_head < seen_cnt) {
            const uint8_t* cur_c = ctry_arr[seen_cids[bfs_head++]];
            if (!cur_c) continue;
            const uint64_t* sbeg = *reinterpret_cast<const uint64_t* const*>(cur_c + 0x1A18);
            const uint64_t* send = *reinterpret_cast<const uint64_t* const*>(cur_c + 0x1A20);
            if (!sbeg || send <= sbeg) continue;
            for (const uint64_t* sp = sbeg; sp < send; ++sp) {
                const uint64_t stag = *sp;
                if ((stag >> 56) == 0ULL) continue;
                const int32_t scid = static_cast<int32_t>(static_cast<int16_t>(stag >> 32));
                if (scid < 0 || scid >= ctry_cnt || !ctry_arr[scid]) continue;
                bool dup = false;
                for (int32_t k = 0; k < seen_cnt; ++k) {
                    if (seen_cids[k] == scid) { dup = true; break; }
                }
                if (dup) continue;
                if (seen_cnt >= 512) { bfs_overflow = true; break; }
                seen_cids[seen_cnt++] = scid;
            }
            if (bfs_overflow) break;
        }
        if (bfs_overflow) {
            g_fn_cscope_dtor(sc);
            if (geo_pids) { run_geo_count(); return; }
            g_orig_all_prov_count(trig_void, parent_scope, out_matched, out_total);
            return;
        }
        for (int32_t k = 0; k < seen_cnt; ++k) {
            count_country_provs(ctry_arr[seen_cids[k]]);
        }
    } else {
        count_country_provs(tc);
    }

    g_fn_cscope_dtor(sc);
    *out_matched += matched;
    *out_total   += geo_idx->total_valid_cnt;
    HOT_INC(g_semijoin_allprov_hits);
}

// Lock-free shared SeqlockRing for pure self-only any_country triggers
// active during both MonCtrySer and parallel CtryTbb1 UpdateTriggeredModifiers!
struct PureAnyCtryKey {
    uintptr_t trig = 0;
    uint64_t  session = 0;
    uint64_t  mut_epoch = 0;
    int32_t   date = 0;
    int32_t   all_cnt = 0;
    bool operator==(const PureAnyCtryKey& o) const noexcept {
        return trig == o.trig && session == o.session &&
               mut_epoch == o.mut_epoch && date == o.date && all_cnt == o.all_cnt;
    }
};
struct PureAnyCtryVal {
    int16_t  first_cid = -1;
    uint8_t  match_cnt = 0;
    uint8_t  pad = 0;
};
struct PureAnyCtryHash {
    static uint32_t Hash(const PureAnyCtryKey& k) noexcept {
        return eng::algo::SplitMix64Hasher::Hash(k.trig ^ (static_cast<uint64_t>(static_cast<uint32_t>(k.date)) << 32));
    }
};
using PureAnyCtryRing = eng::algo::SeqlockRing<PureAnyCtryKey, PureAnyCtryVal, 256u, 64u, PureAnyCtryHash>;
PureAnyCtryRing g_pure_any_ctry_ring{};

inline bool IsCountryActiveInWorld(uintptr_t gs, const uint8_t* c) {
    if (!c) return false;
    if (*reinterpret_cast<const int32_t*>(c + 0x1344) > 0) return true;
    if (!gs) return false;
    const uint8_t* const* all_c = *reinterpret_cast<const uint8_t* const* const*>(gs + 0x1D08);
    const int32_t all_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
    if (!all_c || all_cnt <= 0) return false;
    for (int32_t i = 0; i < all_cnt; ++i) {
        if (all_c[i] == c) return true;
    }
    return false;
}

bool IsPureSelfOnlyCountryTrig(void* ch, int depth) {
    if (!ch || depth > 4) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
    auto* cb = reinterpret_cast<const uint8_t*>(ch);
    if (vt == g_eu4_base + eu4::RVA_Vtbl_NotTrig ||
        vt == g_eu4_base + eu4::RVA_Vtbl_OrTrig ||
        *reinterpret_cast<const uintptr_t*>(vt + 0x30) == g_eu4_base + eu4::RVA_Fn_AndTrigEval) {
        auto* arr = *reinterpret_cast<void* const* const*>(cb + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(cb + 0x14);
        if (!arr || cnt <= 0 || cnt > 16) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsPureSelfOnlyCountryTrig(arr[i], depth + 1)) return false;
        }
        return true;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_CheckVarTrig ||
        vt == g_eu4_base + eu4::RVA_Vtbl_IsEqVarTrig ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigGreatPowerRank ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigTechLevel ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerAdm ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerDip ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigRulerMil) {
        const uint32_t fl = *reinterpret_cast<const uint32_t*>(cb + 0x60);
        return (fl & 0x4000u) == 0u;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigNumOfCities) {
        const uint32_t fl = *reinterpret_cast<const uint32_t*>(cb + 0x60);
        return cb[0x4F] == 0u && (fl & 0x4000u) == 0u;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_HasCountryFlag ||
        vt == g_eu4_base + eu4::RVA_Vtbl_HasGlobalFlag) {
        return *reinterpret_cast<const uint64_t*>(cb + 0x80) == 0ULL;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsYear ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsAtWar ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsFemale ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigHasConsort ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigIsRnw) {
        return true;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigTag) {
        return ((*reinterpret_cast<const uint64_t*>(cb + 0x48)) >> 56) != 0ULL &&
               *reinterpret_cast<const uint64_t*>(cb + 0x78) == 0ULL;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigReligion ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigReligGroup ||
        vt == g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup) {
        const uint8_t* s = cb + 0x68;
        return s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0 && s[0x1E] == 0;
    }
    if (vt == g_eu4_base + eu4::RVA_Vtbl_TrigCulture) {
        const uint8_t* s = cb + 0x70;
        return s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0 && s[0x1E] == 0;
    }
    return false;
}

template <bool IsKnown>
bool __fastcall DetourAnyCountryTrig(void* trig_void, void* parent_scope, uint64_t a3, uint64_t a4) {
    FnTrigEval orig_fn = IsKnown ? g_orig_any_known_ctry_trig : g_orig_any_country_trig;
    if (!trig_void || !parent_scope || t_force_native_trig || g_cfg.verify_mode ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return orig_fn(trig_void, parent_scope, a3, a4);
    }
    auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
    auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
    const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
    if (!arr || cnt <= 0 || cnt > 64) {
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    const uintptr_t vt_war   = g_eu4_base + eu4::RVA_Vtbl_TrigWarWith;
    const uintptr_t vt_dwar  = g_eu4_base + eu4::RVA_Vtbl_TrigDefWarWith;
    const uintptr_t vt_owar  = g_eu4_base + eu4::RVA_Vtbl_TrigOffWarWith;
    const uintptr_t vt_ally  = g_eu4_base + eu4::RVA_Vtbl_TrigAllianceWith;
    const uintptr_t vt_rev   = g_eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget;

    void* war_ch = nullptr;
    void* ally_ch = nullptr;
    void* rev_ch = nullptr;
    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        if (!ch) continue;
        uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
        if (vt == vt_rev && reinterpret_cast<const uint8_t*>(ch)[0x68] != 0u) { rev_ch = ch; break; }
        if (vt == vt_war || vt == vt_dwar || vt == vt_owar) { if (!war_ch) war_ch = ch; }
        else if (vt == vt_ally && !ally_ch) { ally_ch = ch; }
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cmgr = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const uint8_t* const* ctry_arr = cmgr ? *reinterpret_cast<const uint8_t* const* const*>(cmgr + 0x118) : nullptr;
    const int32_t ctry_cnt = cmgr ? *reinterpret_cast<const int32_t*>(cmgr + 0x124) : 0;

    if (rev_ch && gs && ctry_arr && ctry_cnt > 0) {
        const uint64_t rev_tag = *reinterpret_cast<const uint64_t*>(gs + 0x15E0);
        const int32_t rev_cid = static_cast<int32_t>(static_cast<int16_t>(rev_tag >> 32));
        bool res = false;
        if ((rev_tag >> 56) != 0ULL && ((rev_tag >> 48) & 0xFFu) != 7u &&
            rev_cid >= 0 && rev_cid < ctry_cnt && ctry_arr[rev_cid]) {
            const auto* par_b = reinterpret_cast<const uint8_t*>(parent_scope);
            const uint64_t par_tag = *reinterpret_cast<const uint64_t*>(par_b + (par_b[0x4B] ? 0x44u : 0x2Cu));
            const bool     par_has_ctry = ((par_tag >> 56) != 0ULL && ((par_tag >> 48) & 0xFFu) != 7u);
            const int16_t  par_cid = static_cast<int16_t>(par_tag >> 32);
            if (!IsExcludedCountryId(rev_cid) && (!par_has_ctry || rev_cid != par_cid)) {
                const uint8_t* rc = ctry_arr[rev_cid];
                const uint64_t rtag = *reinterpret_cast<const uint64_t*>(rc + 0x20);
                bool ok_known = ((rtag >> 56) != 0ULL && ((rtag >> 48) & 0xFFu) != 7u && IsCountryActiveInWorld(gs, rc));
                if constexpr (IsKnown) {
                    if (ok_known) {
                        const uint8_t* cap = *reinterpret_cast<const uint8_t* const*>(rc + 0x14B0);
                        const uint8_t par_val = static_cast<uint8_t>(par_tag >> 56);
                        const uint8_t par_typ = static_cast<uint8_t>(par_tag >> 48);
                        if (cap && (cap[0x959] & 0x10u) != 0u && par_val != 0u && par_typ != 7u && par_cid >= 0) {
                            const uint32_t* db = *reinterpret_cast<const uint32_t* const*>(cap + 0x5E0);
                            if (!db || (((db[static_cast<uint32_t>(par_cid) >> 5]) >> (par_cid & 31)) & 1u) == 0u) {
                                ok_known = false;
                            }
                        }
                    }
                }
                if (ok_known) {
                    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
                    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
                    alignas(16) uint8_t sc[0xD0];
                    fn_sctor(sc, 0, parent_scope);
                    *reinterpret_cast<int32_t*>(sc + 0x28)  = 0;
                    *reinterpret_cast<uint64_t*>(sc + 0x2C) = rtag;
                    CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
                    res = ct ? EvalCompiledTrigger(ct, sc) : EvalNativeTriggerChildren(arr, cnt, sc);
                    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
                }
            }
        }
        HOT_INC(g_semijoin_ctry_skips);
        return VerifyTrigOrReturn("SemiJoinAnyCtryRev", trig_void, res, [&] {
            return orig_fn(trig_void, parent_scope, a3, a4);
        });
    }

    if constexpr (!IsKnown) {
        if (!war_ch && !ally_ch && tl_tm_active > 0 && eu4_simcache::IsInDailyTbb1() &&
            gs && ctry_arr && ctry_cnt > 0) {
            const uint8_t* const* all_c = *reinterpret_cast<const uint8_t* const* const*>(gs + 0x1D08);
            const int32_t all_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
            if (all_c && all_cnt > 0) {
                const uint64_t sess = eu4_simcache::GetSessionEpoch();
                const uint64_t cur_mut =
                    g_pure_any_ctry_epoch.load(std::memory_order_acquire) ^
                    (static_cast<uint64_t>(g_global_flag_epoch.load(std::memory_order_acquire)) << 12) ^
                    (static_cast<uint64_t>(eu4_simcache::GetCountryModGlobalBump()) << 24) ^
                    (static_cast<uint64_t>(eu4_simcache::GetGlobalEpoch()) << 40) ^
                    (static_cast<uint64_t>(eu4_simcache::GetMilEpoch()) * 0xBF58476D1CE4E5B9ULL) ^
                    (static_cast<uint64_t>(g_ctry_var_global_epoch.load(std::memory_order_acquire)) * 0x94D049BB133111EBULL) ^
                    (eu4_simcache::GetProvOwnerEpoch() * 0x9E3779B97F4A7C15ULL);
                const int32_t cur_d = *reinterpret_cast<const int32_t*>(gs + 0x1DD0);
                const PureAnyCtryKey key{reinterpret_cast<uintptr_t>(trig_void), sess, cur_mut, cur_d, all_cnt};
                const auto* par_b = reinterpret_cast<const uint8_t*>(parent_scope);
                const uint64_t par_tag = *reinterpret_cast<const uint64_t*>(par_b + (par_b[0x4B] ? 0x44u : 0x2Cu));
                const bool     par_has_ctry = ((par_tag >> 56) != 0ULL && ((par_tag >> 48) & 0xFFu) != 7u);
                const int16_t  par_cid = static_cast<int16_t>(par_tag >> 32);

                const uint32_t h = PureAnyCtryHash::Hash(key);
                PureAnyCtryVal hit_val{};
                if (g_pure_any_ctry_ring.Lookup(h, key, hit_val)) {
                    const bool res = (hit_val.match_cnt == 0u) ? false : ((hit_val.match_cnt >= 2u) ? true : (!par_has_ctry || par_cid != hit_val.first_cid));
                    HOT_INC(g_semijoin_ctry_skips);
                    return VerifyTrigOrReturn("SemiJoinAnyCtryPure", trig_void, res, [&] {
                        return orig_fn(trig_void, parent_scope, a3, a4);
                    });
                }

                bool all_pure = true;
                for (int32_t i = 0; i < cnt; ++i) {
                    if (!IsPureSelfOnlyCountryTrig(arr[i], 0)) { all_pure = false; break; }
                }
                if (all_pure) {
                    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
                    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
                    alignas(16) uint8_t sc[0xD0];
                    fn_sctor(sc, 0, parent_scope);
                    CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;

                    uint8_t mcnt = 0;
                    int16_t first_c = -1;
                    for (int32_t ci = 0; ci < all_cnt; ++ci) {
                        const uint8_t* cc = all_c[ci];
                        if (!cc) continue;
                        const uint64_t ctag = *reinterpret_cast<const uint64_t*>(cc + 0x20);
                        if ((ctag >> 56) == 0ULL || ((ctag >> 48) & 0xFFu) == 7u) continue;
                        const int16_t ccid = static_cast<int16_t>(ctag >> 32);
                        if (IsExcludedCountryId(ccid)) continue;
                        *reinterpret_cast<int32_t*>(sc + 0x28)  = 0;
                        *reinterpret_cast<uint64_t*>(sc + 0x2C) = ctag;
                        const bool matched = ct ? EvalCompiledTrigger(ct, sc) : EvalNativeTriggerChildren(arr, cnt, sc);
                        if (matched) {
                            if (mcnt == 0u) first_c = ccid;
                            ++mcnt;
                            if (mcnt >= 2u) break;
                        }
                    }
                    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
                    g_pure_any_ctry_ring.Store(h, key, PureAnyCtryVal{first_c, mcnt, 0u});
                    const bool res = (mcnt == 0u) ? false : ((mcnt >= 2u) ? true : (!par_has_ctry || par_cid != first_c));
                    HOT_INC(g_semijoin_ctry_skips);
                    return res;
                }
            }
        }
    }

    if (!war_ch && !ally_ch) {
        if constexpr (IsKnown) {
            if (g_cfg.bytecode_triggers && gs && !g_cfg.verify_mode) {
                const uint8_t* const* all_c = *reinterpret_cast<const uint8_t* const* const*>(gs + 0x1D08);
                const int32_t all_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
                CompiledTrigger* ct = (all_c && all_cnt > 0) ? GetOrCompileTrigger(trig_void, true, true) : nullptr;
                if (ct) {
                    const auto* par_b = reinterpret_cast<const uint8_t*>(parent_scope);
                    const uint64_t par_tag = *reinterpret_cast<const uint64_t*>(par_b + (par_b[0x4B] ? 0x44u : 0x2Cu));
                    const uint8_t  par_val = static_cast<uint8_t>(par_tag >> 56);
                    const uint8_t  par_typ = static_cast<uint8_t>(par_tag >> 48);
                    const int16_t  par_cid = static_cast<int16_t>(par_tag >> 32);
                    const bool check_disc  = (par_val != 0u && par_typ != 7u && par_cid >= 0);
                    const uint32_t disc_word = check_disc ? (static_cast<uint32_t>(static_cast<int32_t>(par_cid)) >> 5) : 0u;
                    const uint32_t disc_mask = check_disc ? (1u << (static_cast<uint32_t>(static_cast<int32_t>(par_cid)) & 31u)) : 0u;

                    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
                    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
                    alignas(16) uint8_t sc[0xD0];
                    fn_sctor(sc, 0, parent_scope);

                    bool found = false;
                    for (int32_t ci = 0; ci < all_cnt; ++ci) {
                        const uint8_t* cc = all_c[ci];
                        if (!cc) continue;
                        const uint64_t ctag = *reinterpret_cast<const uint64_t*>(cc + 0x20);
                        if ((ctag >> 56) == 0ULL || ((ctag >> 48) & 0xFFu) == 7u) continue;
                        const int16_t ccid = static_cast<int16_t>(ctag >> 32);
                        if (IsExcludedCountryId(ccid)) continue;
                        if (check_disc) {
                            const uint8_t* cap = *reinterpret_cast<const uint8_t* const*>(cc + 0x14B0);
                            if (cap && (cap[0x959] & 0x10u) != 0u) {
                                const uint32_t* db = *reinterpret_cast<const uint32_t* const*>(cap + 0x5E0);
                                if (!db || (db[disc_word] & disc_mask) == 0u) continue;
                            }
                        }
                        if (check_disc && ccid == par_cid) continue;
                        *reinterpret_cast<int32_t*>(sc + 0x28)  = 0;
                        *reinterpret_cast<uint64_t*>(sc + 0x2C) = ctag;
                        if (EvalCompiledTrigger(ct, sc)) {
                            found = true;
                            break;
                        }
                    }
                    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
                    HOT_INC(g_semijoin_ctry_skips);
                    return found;
                }
            }
        }
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    void* join_ch = war_ch ? war_ch : ally_ch;
    auto* jcb = reinterpret_cast<const uint8_t*>(join_ch);
    const uint64_t static_t = *reinterpret_cast<const uint64_t*>(jcb + 0x48);
    const uint32_t scope_fl = *reinterpret_cast<const uint32_t*>(jcb + 0x60);
    // Only push down static tags or ROOT/PREV/FROM/EVENT_TARGET (never THIS!).
    if ((static_t >> 56) == 0ULL && (scope_fl & (2u | 4u | 8u | 16u)) == 0u) {
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    if (!ctry_arr || ctry_cnt <= 0) {
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    using FnScopeCtor = void(__fastcall*)(void* dst, uint8_t flag, void* parent);
    using FnDiploTag  = uint64_t*(__fastcall*)(void* trig, uint64_t* out_tag, void* scope);
    auto fn_sctor = reinterpret_cast<FnScopeCtor>(g_eu4_base + eu4::RVA_CScope_Ctor);
    auto fn_dtag  = reinterpret_cast<FnDiploTag>(g_eu4_base + eu4::RVA_Fn_DiploTrigGetTag);

    alignas(16) uint8_t sc[0xD0];
    fn_sctor(sc, 0, parent_scope);

    uint64_t tmp_t = 0;
    const uint64_t tgt_tag = *fn_dtag(join_ch, &tmp_t, sc);
    const uint8_t t_valid = static_cast<uint8_t>(tgt_tag >> 56);
    const uint8_t t_type  = static_cast<uint8_t>(tgt_tag >> 48);
    const int32_t t_cid   = static_cast<int32_t>(static_cast<int16_t>(tgt_tag >> 32));
    if (t_valid == 0 || t_type == 7u || t_cid < 0 || t_cid >= ctry_cnt || !ctry_arr[t_cid]) {
        g_fn_cscope_dtor(sc);
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    const uint8_t* tc = ctry_arr[t_cid];
    if (war_ch) {
        if (tc[0x289B] == 0u) {
            g_fn_cscope_dtor(sc);
            HOT_INC(g_semijoin_ctry_skips);
            return VerifyTrigOrReturn("SemiJoinAnyCtryWar", trig_void, false, [&] {
                return orig_fn(trig_void, parent_scope, a3, a4);
            });
        }
        g_fn_cscope_dtor(sc);
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    const int32_t ally_cnt = *reinterpret_cast<const int32_t*>(tc + 0x1584);
    if (ally_cnt <= 0) {
        g_fn_cscope_dtor(sc);
        HOT_INC(g_semijoin_ctry_skips);
        return VerifyTrigOrReturn("SemiJoinAnyCtryAlly0", trig_void, false, [&] {
            return orig_fn(trig_void, parent_scope, a3, a4);
        });
    }
    const uint8_t* ally_data = *reinterpret_cast<const uint8_t* const*>(tc + 0x1578);
    if (!ally_data) {
        g_fn_cscope_dtor(sc);
        return orig_fn(trig_void, parent_scope, a3, a4);
    }

    const auto* par_b = reinterpret_cast<const uint8_t*>(parent_scope);
    const uint64_t par_tag = *reinterpret_cast<const uint64_t*>(par_b + (par_b[0x4B] ? 0x44u : 0x2Cu));
    const int16_t  par_cid = static_cast<int16_t>(par_tag >> 32);
    const uint8_t  par_val = static_cast<uint8_t>(par_tag >> 56);
    const uint8_t  par_typ = static_cast<uint8_t>(par_tag >> 48);
    CompiledTrigger* ct = g_cfg.bytecode_triggers ? GetOrCompileTrigger(trig_void, true, true) : nullptr;

    bool res = false;
    for (int32_t a = 0; a < ally_cnt; ++a) {
        const int32_t acid = *reinterpret_cast<const int32_t*>(ally_data + static_cast<size_t>(a) * 16u);
        if (acid < 0 || acid >= ctry_cnt || IsExcludedCountryId(acid) || acid == par_cid) continue;
        const uint8_t* ac = ctry_arr[acid];
        if (!ac || !IsCountryActiveInWorld(gs, ac)) continue;
        const uint64_t atag = *reinterpret_cast<const uint64_t*>(ac + 0x20);
        if ((atag >> 56) == 0ULL || ((atag >> 48) & 0xFFu) == 7u) continue;
        if constexpr (IsKnown) {
            const uint8_t* cap = *reinterpret_cast<const uint8_t* const*>(ac + 0x14B0);
            if (cap && (cap[0x959] & 0x10u) != 0u && par_val != 0u && par_typ != 7u && par_cid >= 0) {
                const uint32_t* db = *reinterpret_cast<const uint32_t* const*>(cap + 0x5E0);
                if (!db || (((db[static_cast<uint32_t>(par_cid) >> 5]) >> (par_cid & 31)) & 1u) == 0u) continue;
            }
        }
        *reinterpret_cast<int32_t*>(sc + 0x28)  = 0;
        *reinterpret_cast<uint64_t*>(sc + 0x2C) = atag;
        if (ct ? EvalCompiledTrigger(ct, sc) : EvalNativeTriggerChildren(arr, cnt, sc)) {
            res = true;
            break;
        }
    }

    g_fn_cscope_dtor(sc);
    HOT_INC(g_semijoin_ctry_skips);
    return VerifyTrigOrReturn("SemiJoinAnyCtryAlly", trig_void, res, [&] {
        return orig_fn(trig_void, parent_scope, a3, a4);
    });
}

struct EstateKswiEntry {
    bool     perm_false = false;
    bool     has_any_guard = false;
    bool     has_tag_req = false;
    std::vector<int32_t>   tag_cids;
    bool     has_gov_req = false;
    std::vector<int32_t>   gov_cats;
    int8_t   req_subj = -1;
    bool     has_st_req = false;
    std::vector<uintptr_t> st_ptrs;
    bool     has_ref_req = false;
    std::vector<uintptr_t> ref_ptrs;
    bool     has_relig_req = false;
    std::vector<uintptr_t> relig_ptrs;
    bool     has_rg_req = false;
    std::vector<uintptr_t> rg_ptrs;
    bool     has_cult_req = false;
    std::vector<uintptr_t> cult_ptrs;
    bool     has_cg_req = false;
    std::vector<uintptr_t> cg_ptrs;
    bool     has_cmod_req = false;
    std::vector<uintptr_t> cmod_ptrs;
    bool     has_mis_req = false;
    std::vector<uintptr_t> mis_ptrs;
    bool     has_age_req = false;
    std::vector<uintptr_t> age_ptrs;
    uint64_t inst_or_mask = 0;
    int32_t  max_inst_id = -1;
    int32_t  min_adm = -1;
    int32_t  min_dip = -1;
    int32_t  min_mil = -1;
    int32_t  min_cities = 0;
    bool     req_any_owned_prov = false;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    int32_t  min_tech[3] = {-1, -1, -1};
    int8_t   req_female = -1;
    int8_t   req_consort = -1;
    int8_t   req_is_eoc = -1;
    int8_t   req_rev_target = -1;
    int8_t   req_at_war = -1;
    uint16_t req_cflag_id = 0xFFFFu;
    uint16_t req_gflag_id = 0xFFFFu;
};

constexpr uint32_t kEstateKswiSlots = 256u;
constexpr uint32_t kEstateKswiMask  = kEstateKswiSlots - 1u;

struct EstateKswiSlot {
    std::atomic<uintptr_t> key{0};
    EstateKswiEntry*       entry = nullptr;
};

struct EstateKswiTable {
    uint64_t       session = 0;
    EstateKswiSlot slots[kEstateKswiSlots]{};
};

std::atomic<EstateKswiTable*> g_estate_kswi_tbl{nullptr};
SRWLOCK                       g_estate_kswi_lock = SRWLOCK_INIT;
std::vector<EstateKswiTable*> g_estate_kswi_retired;
std::vector<EstateKswiEntry*> g_estate_kswi_owned;

static EstateKswiEntry* BuildEstateKswiEntryLocked(void* estate_void, uint64_t sample_tag) {
    auto* e = new EstateKswiEntry();
    auto* est = reinterpret_cast<uint8_t*>(estate_void);
    const int32_t cnt = *reinterpret_cast<const int32_t*>(est + 0x3CC);
    if (cnt > 0) {
        alignas(16) uint8_t sc[0xD0];
        InitCountryEventScope(sc, sample_tag);
        GovNameExtractAcc acc{};
        std::unordered_map<uintptr_t, uint32_t> unindexed;
        ExtractGovNameConjunction(est + 0x3B8, true, 0, sc, acc, unindexed);
        if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);

        e->perm_false         = acc.perm_false;
        e->has_tag_req        = acc.has_tag_req;
        e->tag_cids           = std::move(acc.tag_cids);
        e->has_gov_req        = acc.has_gov_req;
        e->gov_cats           = std::move(acc.gov_cats);
        e->req_subj           = acc.req_subj;
        e->has_st_req         = acc.has_st_req;
        e->st_ptrs            = std::move(acc.st_ptrs);
        e->has_ref_req        = acc.has_ref_req;
        e->ref_ptrs           = std::move(acc.ref_ptrs);
        e->has_relig_req      = acc.has_relig_req;
        e->relig_ptrs         = std::move(acc.relig_ptrs);
        e->has_rg_req         = acc.has_rg_req;
        e->rg_ptrs            = std::move(acc.rg_ptrs);
        e->has_cult_req       = acc.has_cult_req;
        e->cult_ptrs          = std::move(acc.cult_ptrs);
        e->has_cg_req         = acc.has_cg_req;
        e->cg_ptrs            = std::move(acc.cg_ptrs);
        e->has_cmod_req       = acc.has_cmod_req;
        e->cmod_ptrs          = std::move(acc.cmod_ptrs);
        e->has_mis_req        = acc.has_mis_req;
        e->mis_ptrs           = std::move(acc.mis_ptrs);
        e->has_age_req        = acc.has_age_req;
        e->age_ptrs           = std::move(acc.age_ptrs);
        e->inst_or_mask       = acc.inst_or_mask;
        if (acc.inst_or_mask != 0ULL) {
            unsigned long hi = 0;
            if (_BitScanReverse64(&hi, acc.inst_or_mask)) {
                e->max_inst_id = static_cast<int32_t>(hi);
            }
        }
        e->min_adm            = acc.min_adm;
        e->min_dip            = acc.min_dip;
        e->min_mil            = acc.min_mil;
        e->min_cities         = acc.min_cities;
        e->req_any_owned_prov = acc.req_any_owned_prov;
        e->min_year           = acc.min_year;
        e->max_year           = acc.max_year;
        e->min_tech[0]        = acc.min_tech[0];
        e->min_tech[1]        = acc.min_tech[1];
        e->min_tech[2]        = acc.min_tech[2];
        e->req_female         = acc.req_female;
        e->req_consort        = acc.req_consort;
        e->req_is_eoc         = acc.req_is_eoc;
        e->req_rev_target     = acc.req_rev_target;
        e->req_at_war         = acc.req_at_war;
        e->req_cflag_id       = acc.req_cflag_id;
        e->req_gflag_id       = acc.req_gflag_id;

        e->has_any_guard = e->has_tag_req || e->has_gov_req || (e->req_subj != -1) ||
            e->has_st_req || e->has_ref_req || e->has_relig_req || e->has_rg_req ||
            e->has_cult_req || e->has_cg_req || e->has_cmod_req || e->has_mis_req ||
            e->has_age_req || (e->inst_or_mask != 0ULL) ||
            (e->min_adm > 0) || (e->min_dip > 0) || (e->min_mil > 0) ||
            (e->min_cities > 0) || e->req_any_owned_prov ||
            (e->min_year > -1000000) || (e->max_year < 1000000) ||
            (e->min_tech[0] > 0) || (e->min_tech[1] > 0) || (e->min_tech[2] > 0) ||
            (e->req_female != -1) || (e->req_consort != -1) ||
            (e->req_is_eoc != -1) || (e->req_rev_target != -1) || (e->req_at_war != -1) ||
            (e->req_cflag_id != 0xFFFFu) || (e->req_gflag_id != 0xFFFFu);
    }
    g_estate_kswi_owned.push_back(e);
    return e;
}

static const EstateKswiEntry* GetOrBuildEstateKswi(void* estate_void, uint64_t sample_tag) {
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    EstateKswiTable* tbl = g_estate_kswi_tbl.load(std::memory_order_acquire);
    if (!tbl || tbl->session != cur_ses) {
        AcquireSRWLockExclusive(&g_estate_kswi_lock);
        tbl = g_estate_kswi_tbl.load(std::memory_order_acquire);
        if (!tbl || tbl->session != cur_ses) {
            auto* nt = new EstateKswiTable();
            nt->session = cur_ses;
            if (tbl) g_estate_kswi_retired.push_back(tbl);
            g_estate_kswi_tbl.store(nt, std::memory_order_release);
            tbl = nt;
        }
        ReleaseSRWLockExclusive(&g_estate_kswi_lock);
    }

    const uintptr_t k = reinterpret_cast<uintptr_t>(estate_void);
    const uint32_t base = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 8)) & kEstateKswiMask;
    for (uint32_t probe = 0; probe < 16u; ++probe) {
        EstateKswiSlot& sl = tbl->slots[(base + probe) & kEstateKswiMask];
        uintptr_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == k) return sl.entry;
        if (cur == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                AcquireSRWLockExclusive(&g_estate_kswi_lock);
                EstateKswiEntry* e = BuildEstateKswiEntryLocked(estate_void, sample_tag);
                ReleaseSRWLockExclusive(&g_estate_kswi_lock);
                sl.entry = e;
                sl.key.store(k, std::memory_order_release);
                return e;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) return sl.entry;
        }
    }
    return nullptr;
}

static void PopulateUpdEstatesKswi(UpdEstatesFrame& fr, const uint8_t* ctry, uint64_t tag, uintptr_t gs) {
    fr.this_cid = static_cast<int16_t>(tag >> 32);
    fr.is_subj  = (ctry[0x18F7] != 0);
    fr.subj_type = fr.is_subj ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(const_cast<uint8_t*>(ctry))) : 0;
    void* ctry_gov = g_fn_get_country_gov(const_cast<uint8_t*>(ctry));
    fr.my_gov_cat = ctry_gov ? g_fn_get_gov_cat(ctry_gov) : -1;
    fr.my_relig = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
    fr.my_rg    = fr.my_relig ? *reinterpret_cast<const uintptr_t*>(fr.my_relig + 0x88) : 0;
    fr.my_cult  = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
    fr.my_cg    = fr.my_cult  ? *reinterpret_cast<const uintptr_t*>(fr.my_cult + 0xD8) : 0;
    fr.cur_age  = gs ? *reinterpret_cast<const uintptr_t*>(gs + 0x2420) : 0;
    fr.cur_year = gs ? GetCurrentYearCached(gs) : 0;
    fr.gf_beg   = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB48) : nullptr;
    fr.gf_end   = gs ? *reinterpret_cast<const uint16_t* const*>(gs + 0xB50) : nullptr;

    fr.my_cities    = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8);
    fr.my_owned_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344);

    const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280);
    fr.my_adm = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x48) : 999;
    fr.my_dip = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x4C) : 999;
    fr.my_mil = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x50) : 999;
    fr.my_fem = ruler ? (ruler[0x74] ? 1 : 0) : -1;
    fr.my_con = ruler ? (*reinterpret_cast<const uintptr_t*>(ruler + 0x78) ? 1 : 0) : -1;

    const uint8_t* tech_obj = *reinterpret_cast<const uint8_t* const*>(ctry + 0x2440);
    const int32_t* tech_arr = tech_obj ? *reinterpret_cast<const int32_t* const*>(tech_obj + 0x128) : nullptr;
    fr.my_t0 = tech_arr ? tech_arr[0] : 999;
    fr.my_t1 = tech_arr ? tech_arr[1] : 999;
    fr.my_t2 = tech_arr ? tech_arr[2] : 999;

    const uint64_t eoc_t = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x1B50) : 0ULL;
    const uint64_t rev_t = gs ? *reinterpret_cast<const uint64_t*>(gs + 0x15E0) : 0ULL;
    fr.my_eoc = ((eoc_t >> 56) != 0ULL && static_cast<int16_t>(eoc_t >> 32) == fr.this_cid) ? 1 : 0;
    fr.my_rev = ((rev_t >> 56) != 0ULL && static_cast<int16_t>(rev_t >> 32) == fr.this_cid) ? 1 : 0;
    fr.my_war = ctry[0x289B] ? 1 : 0;

    const int32_t* ibeg = *reinterpret_cast<const int32_t* const*>(ctry + 0xC68);
    const int32_t* iend = *reinterpret_cast<const int32_t* const*>(ctry + 0xC70);
    int32_t ic = (ibeg && iend > ibeg) ? static_cast<int32_t>(iend - ibeg) : 0;
    if (ic > 64) ic = 64;
    fr.my_inst_cnt = ic;
    bool iv_tmp = false;
    fr.my_inst_mask = (ic > 0) ? ReadCountryInstMask(ctry, ic - 1, iv_tmp) : 0ULL;

    const uint8_t* gov_ref = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1420);
    fr.gov_ref_snap    = gov_ref;
    fr.gov_dq_sz_snap  = gov_ref ? *reinterpret_cast<const uint64_t*>(gov_ref + 0x70) : 0ULL;
    fr.estates_sz_snap = ReadCountryEstatesSpan(ctry);
    fr.n_reforms       = 0;
    fr.reforms_overflow = !ForEachCountryReform(ctry, [&](uintptr_t rp) {
        fr.reforms[fr.n_reforms++] = rp;
        return true;
    });
    fr.kswi_init = true;
}

template <typename T>
__forceinline bool VecContains(const std::vector<T>& v, T val) {
    for (T x : v) {
        if (x == val) return true;
    }
    return false;
}

static bool CountryHasAnyCMod(const uint8_t* ctry, const std::vector<uintptr_t>& want) {
    bool found = false;
    if (!ForEachCountryMod(ctry, [&](uintptr_t md, bool) {
            if (VecContains(want, md)) { found = true; return false; }
            return true;
        }, true, true, 128u)) {
        return true;
    }
    return found;
}

static bool CountryHasAnyMission(const uint8_t* ctry, const std::vector<uintptr_t>& want) {
    bool found = false;
    if (!ForEachCountryMission(ctry, [&](uintptr_t mp) {
            if (VecContains(want, mp)) { found = true; return false; }
            return true;
        })) {
        return true;
    }
    return found;
}

static bool CountryHasAnyReformLive(const uint8_t* ctry, const std::vector<uintptr_t>& want) {
    bool found = false;
    if (!ForEachCountryReform(ctry, [&](uintptr_t rp) {
            if (VecContains(want, rp)) { found = true; return false; }
            return true;
        })) {
        return true;
    }
    return found;
}

bool CheckEstateKswiReject(void* estate_void, uint64_t tag) {
    const EstateKswiEntry* e = GetOrBuildEstateKswi(estate_void, tag);
    if (!e) return false;
    if (e->perm_false) return true;
    if (!e->has_any_guard) return false;

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;

    UpdEstatesFrame* fr = (tl_updest_frame && tl_updest_frame->ctry && tl_updest_frame->country_tag == tag)
                              ? tl_updest_frame : nullptr;
    const uint8_t* ctry = nullptr;
    if (fr) {
        ctry = fr->ctry;
        const uintptr_t cur_est_sz = ReadCountryEstatesSpan(ctry);
        if (cur_est_sz != fr->estates_sz_snap) {
            fr->has_no_estates  = -1;
            fr->kswi_init       = false;
            fr->estates_sz_snap = cur_est_sz;
        }
        const uint8_t* gov_ref = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1420);
        const uint64_t dq_sz   = gov_ref ? *reinterpret_cast<const uint64_t*>(gov_ref + 0x70) : 0ULL;
        if (!fr->kswi_init || fr->gov_ref_snap != gov_ref || fr->gov_dq_sz_snap != dq_sz) {
            PopulateUpdEstatesKswi(*fr, ctry, tag, gs);
        }

        if (e->has_tag_req && !VecContains(e->tag_cids, static_cast<int32_t>(fr->this_cid))) return true;
        if (e->req_subj != -1 && (fr->is_subj ? 1 : 0) != e->req_subj) return true;
        if (e->has_st_req && (!fr->is_subj || !VecContains(e->st_ptrs, fr->subj_type))) return true;
        if (e->has_gov_req && fr->my_gov_cat >= 0 && !VecContains(e->gov_cats, fr->my_gov_cat)) return true;
        if (e->has_relig_req && !VecContains(e->relig_ptrs, fr->my_relig)) return true;
        if (e->has_rg_req && !VecContains(e->rg_ptrs, fr->my_rg)) return true;
        if (e->has_cult_req && !VecContains(e->cult_ptrs, fr->my_cult)) return true;
        if (e->has_cg_req && !VecContains(e->cg_ptrs, fr->my_cg)) return true;
        if (e->has_age_req && fr->cur_age != 0 && !VecContains(e->age_ptrs, fr->cur_age)) return true;
        if (e->has_ref_req && !fr->reforms_overflow) {
            bool hit = false;
            for (uint32_t r = 0; r < fr->n_reforms; ++r) {
                if (VecContains(e->ref_ptrs, fr->reforms[r])) { hit = true; break; }
            }
            if (!hit) return true;
        }
        if (e->req_any_owned_prov && fr->my_owned_cnt <= 0) return true;
        if (e->min_cities > 0 && fr->my_cities < e->min_cities) return true;
        if (fr->cur_year < e->min_year || fr->cur_year > e->max_year) return true;
        if (e->inst_or_mask != 0ULL && e->max_inst_id >= 0 && fr->my_inst_cnt > e->max_inst_id &&
            (fr->my_inst_mask & e->inst_or_mask) == 0ULL) return true;
        if (e->min_adm > 0 && fr->my_adm < e->min_adm) return true;
        if (e->min_dip > 0 && fr->my_dip < e->min_dip) return true;
        if (e->min_mil > 0 && fr->my_mil < e->min_mil) return true;
        if (e->min_tech[0] > 0 && fr->my_t0 < e->min_tech[0]) return true;
        if (e->min_tech[1] > 0 && fr->my_t1 < e->min_tech[1]) return true;
        if (e->min_tech[2] > 0 && fr->my_t2 < e->min_tech[2]) return true;
        if (e->req_female != -1 && fr->my_fem != -1 && fr->my_fem != e->req_female) return true;
        if (e->req_consort != -1 && fr->my_con != -1 && fr->my_con != e->req_consort) return true;
        if (e->req_is_eoc != -1 && fr->my_eoc != e->req_is_eoc) return true;
        if (e->req_rev_target != -1 && fr->my_rev != e->req_rev_target) return true;
        if (e->req_at_war != -1 && fr->my_war != e->req_at_war) return true;
        if (e->req_cflag_id != 0xFFFFu && !CheckCountryFlagSimd(fr->this_cid, e->req_cflag_id)) return true;
        if (e->req_gflag_id != 0xFFFFu && (!fr->gf_beg || !SimdScanU16Array(fr->gf_beg, fr->gf_end, e->req_gflag_id))) return true;
        if (e->has_cmod_req && !CountryHasAnyCMod(ctry, e->cmod_ptrs)) return true;
        if (e->has_mis_req && !CountryHasAnyMission(ctry, e->mis_ptrs)) return true;
        return false;
    }

    const int16_t cid = static_cast<int16_t>(tag >> 32);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || cid < 0) return false;
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr || cid >= ccnt || !carr[cid]) return false;
    ctry = reinterpret_cast<const uint8_t*>(carr[cid]);

    if (e->has_tag_req && !VecContains(e->tag_cids, static_cast<int32_t>(cid))) return true;
    if (e->req_subj != -1 && (ctry[0x18F7] ? 1 : 0) != e->req_subj) return true;
    if (e->has_st_req) {
        if (ctry[0x18F7] == 0) return true;
        const uintptr_t st = reinterpret_cast<uintptr_t>(g_fn_get_overlord(const_cast<uint8_t*>(ctry)));
        if (!VecContains(e->st_ptrs, st)) return true;
    }
    if (e->has_relig_req || e->has_rg_req) {
        const uintptr_t rel = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
        if (e->has_relig_req && !VecContains(e->relig_ptrs, rel)) return true;
        const uintptr_t rg = rel ? *reinterpret_cast<const uintptr_t*>(rel + 0x88) : 0;
        if (e->has_rg_req && !VecContains(e->rg_ptrs, rg)) return true;
    }
    if (e->has_cult_req || e->has_cg_req) {
        const uintptr_t cult = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
        if (e->has_cult_req && !VecContains(e->cult_ptrs, cult)) return true;
        const uintptr_t cg = cult ? *reinterpret_cast<const uintptr_t*>(cult + 0xD8) : 0;
        if (e->has_cg_req && !VecContains(e->cg_ptrs, cg)) return true;
    }
    if (e->has_gov_req) {
        void* cg = g_fn_get_country_gov(const_cast<uint8_t*>(ctry));
        const int32_t gcat = cg ? g_fn_get_gov_cat(cg) : -1;
        if (gcat >= 0 && !VecContains(e->gov_cats, gcat)) return true;
    }
    if (e->has_age_req) {
        const uintptr_t age = *reinterpret_cast<const uintptr_t*>(gs + 0x2420);
        if (age != 0 && !VecContains(e->age_ptrs, age)) return true;
    }
    if (e->min_year > -1000000 || e->max_year < 1000000) {
        const int32_t cy = GetCurrentYearCached(gs);
        if (cy < e->min_year || cy > e->max_year) return true;
    }
    if (e->req_any_owned_prov && *reinterpret_cast<const int32_t*>(ctry + 0x1344) <= 0) return true;
    if (e->min_cities > 0 && *reinterpret_cast<const int32_t*>(ctry + 0x1FC8) < e->min_cities) return true;
    if (e->req_at_war != -1 && (ctry[0x289B] ? 1 : 0) != e->req_at_war) return true;
    if (e->req_is_eoc != -1) {
        const uint64_t et = *reinterpret_cast<const uint64_t*>(gs + 0x1B50);
        const int8_t eoc = ((et >> 56) != 0ULL && static_cast<int16_t>(et >> 32) == cid) ? 1 : 0;
        if (eoc != e->req_is_eoc) return true;
    }
    if (e->req_rev_target != -1) {
        const uint64_t rt = *reinterpret_cast<const uint64_t*>(gs + 0x15E0);
        const int8_t rev = ((rt >> 56) != 0ULL && static_cast<int16_t>(rt >> 32) == cid) ? 1 : 0;
        if (rev != e->req_rev_target) return true;
    }
    if (e->inst_or_mask != 0ULL && e->max_inst_id >= 0) {
        bool iv = false;
        const uint64_t im = ReadCountryInstMask(ctry, e->max_inst_id, iv);
        if (iv && (im & e->inst_or_mask) == 0ULL) return true;
    }
    if (e->min_adm > 0 || e->min_dip > 0 || e->min_mil > 0 || e->req_female != -1 || e->req_consort != -1) {
        const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280);
        if (ruler) {
            if (e->min_adm > 0 && *reinterpret_cast<const int32_t*>(ruler + 0x48) < e->min_adm) return true;
            if (e->min_dip > 0 && *reinterpret_cast<const int32_t*>(ruler + 0x4C) < e->min_dip) return true;
            if (e->min_mil > 0 && *reinterpret_cast<const int32_t*>(ruler + 0x50) < e->min_mil) return true;
            if (e->req_female != -1 && (ruler[0x74] ? 1 : 0) != e->req_female) return true;
            if (e->req_consort != -1 && (*reinterpret_cast<const uintptr_t*>(ruler + 0x78) ? 1 : 0) != e->req_consort) return true;
        }
    }
    if (e->min_tech[0] > 0 || e->min_tech[1] > 0 || e->min_tech[2] > 0) {
        const uint8_t* to = *reinterpret_cast<const uint8_t* const*>(ctry + 0x2440);
        const int32_t* ta = to ? *reinterpret_cast<const int32_t* const*>(to + 0x128) : nullptr;
        if (ta) {
            if (e->min_tech[0] > 0 && ta[0] < e->min_tech[0]) return true;
            if (e->min_tech[1] > 0 && ta[1] < e->min_tech[1]) return true;
            if (e->min_tech[2] > 0 && ta[2] < e->min_tech[2]) return true;
        }
    }
    if (e->has_ref_req && !CountryHasAnyReformLive(ctry, e->ref_ptrs)) return true;
    if (e->req_cflag_id != 0xFFFFu && !CheckCountryFlagSimd(cid, e->req_cflag_id)) return true;
    if (e->req_gflag_id != 0xFFFFu) {
        const uint16_t* gfb = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
        const uint16_t* gfe = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
        if (!gfb || !SimdScanU16Array(gfb, gfe, e->req_gflag_id)) return true;
    }
    if (e->has_cmod_req && !CountryHasAnyCMod(ctry, e->cmod_ptrs)) return true;
    if (e->has_mis_req && !CountryHasAnyMission(ctry, e->mis_ptrs)) return true;
    return false;
}

constexpr uint32_t kMaxProvMtthEvents = 8192u;
constexpr uint32_t kMaxProvMtthWords  = kMaxProvMtthEvents / 64u;

struct ProvMtthEntry {
    void*    ev = nullptr;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    int32_t  own_min_cities = 0;
    uint16_t req_gflag_id = 0xFFFFu;
    uint16_t forb_gflag_id = 0xFFFFu;
    uint16_t req_pflag_id = 0xFFFFu;
    uint16_t forb_pflag_id = 0xFFFFu;
    uint16_t own_req_cflag_id = 0xFFFFu;
    uint8_t  has_mtth_mods = 0;
    uint8_t  has_a60 = 0;
    uint8_t  own_req_any_owned_prov = 0;
    int8_t   own_req_at_war = -1;
    int8_t   own_req_is_eoc = -1;
    int8_t   own_req_rev_target = -1;
    uint8_t  atom_req_gflag = 0xFFu;
    uint8_t  atom_forb_gflag = 0xFFu;
    uint8_t  atom_req_pflag = 0xFFu;
    uint8_t  atom_forb_pflag = 0xFFu;
    uint8_t  atom_own_req_cflag = 0xFFu;
    uint64_t tier0_atom_mask = 0ULL;
};

struct ProvMtthIndex {
    void* const* ev_arr = nullptr;
    uint32_t     n = 0;
    uint32_t     w = 0;
    uint64_t     built_session = 0;
    std::vector<ProvMtthEntry> entries;

    std::vector<uint64_t> mask_valid;
    std::vector<uint64_t> mask_any_pid;
    std::vector<uint64_t> mask_any_relig;
    std::vector<uint64_t> mask_any_rg;
    std::vector<uint64_t> mask_any_cult;
    std::vector<uint64_t> mask_any_cg;
    std::vector<uint64_t> mask_city_0;
    std::vector<uint64_t> mask_city_1;
    std::vector<uint64_t> mask_col_0;
    std::vector<uint64_t> mask_col_1;
    std::vector<uint64_t> mask_any_age;
    std::vector<uint64_t> mask_any_owned_by;
    std::vector<uint64_t> mask_no_owner_scope;

    std::vector<uint64_t> mask_own_any_tag;
    std::vector<uint64_t> mask_own_subj_0;
    std::vector<uint64_t> mask_own_subj_1;
    std::vector<uint64_t> mask_own_any_st;
    std::vector<uint64_t> mask_own_any_gov;
    std::vector<uint64_t> mask_own_no_ref;
    std::vector<uint64_t> mask_own_any_relig;
    std::vector<uint64_t> mask_own_any_rg;
    std::vector<uint64_t> mask_own_any_cult;
    std::vector<uint64_t> mask_own_any_cg;

    std::unordered_map<int32_t, std::vector<uint64_t>>   pid_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> age_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   owned_by_masks;

    std::unordered_map<int32_t, std::vector<uint64_t>>   own_tag_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_st_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   own_gov_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_ref_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> own_cg_masks;
    Tier0FlagAtomMap tier0_flag_map{};
};

std::atomic<ProvMtthIndex*> g_pmtth_idx_ptr{nullptr};
SRWLOCK                     g_pmtth_idx_lock = SRWLOCK_INIT;
std::vector<ProvMtthIndex*> g_pmtth_retired;

struct ProvMtthExtractAcc {
    bool     perm_false = false;
    bool     has_pid_req = false;
    std::vector<int32_t>   pids;
    bool     has_relig_req = false;
    std::vector<uintptr_t> relig_ptrs;
    bool     has_rg_req = false;
    std::vector<uintptr_t> rg_ptrs;
    bool     has_cult_req = false;
    std::vector<uintptr_t> cult_ptrs;
    bool     has_cg_req = false;
    std::vector<uintptr_t> cg_ptrs;
    int8_t   req_city = -1;
    int8_t   req_col = -1;
    bool     has_age_req = false;
    std::vector<uintptr_t> age_ptrs;
    bool     has_owned_by_req = false;
    std::vector<int32_t>   owned_by_cids;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    uint16_t req_gflag_id = 0xFFFFu;
    uint16_t forb_gflag_id = 0xFFFFu;
    uint16_t req_pflag_id = 0xFFFFu;
    uint16_t forb_pflag_id = 0xFFFFu;

    bool              has_owner_scope = false;
    GovNameExtractAcc owner_acc{};
};

static bool TryReadStaticProvCult(uint8_t* tb, void* live_scope, uintptr_t& out_ptr) {
    const int32_t mode = *reinterpret_cast<const int32_t*>(tb + 0x68);
    if (mode != 0 && mode != 2) return false;
    uint8_t* s = tb + 0x70;
    if (s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 && s[0x1C] == 0) {
        uintptr_t p = reinterpret_cast<uintptr_t>(g_fn_resolve_cult(s, live_scope));
        if (p != 0) { out_ptr = p; return true; }
    }
    return false;
}

static void ExtractProvMtthConjunction(void* node, bool force_and, int depth, void* live_scope,
                                       ProvMtthExtractAcc& acc) {
    if (!node || depth > 8 || acc.perm_false) return;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(node);
    auto* tb = reinterpret_cast<uint8_t*>(node);

    const bool is_and = force_and || IsAndTriggerVtbl(vt) ||
                        (vt == g_vtbl_and_bool_wrap && tb[0xA0] == 1);
    if (is_and) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (!arr || cnt <= 0 || cnt > 256) return;
        for (int32_t i = 0; i < cnt; ++i) {
            ExtractProvMtthConjunction(arr[i], false, depth + 1, live_scope, acc);
            if (acc.perm_false) return;
        }
        return;
    }

    const uintptr_t vt_relig2 = g_eu4_base + eu4::RVA_Vtbl_TrigRelig2;
    const uintptr_t vt_rg     = g_eu4_base + eu4::RVA_Vtbl_TrigReligGroup;
    const uintptr_t vt_cult   = g_eu4_base + eu4::RVA_Vtbl_TrigCulture;
    const uintptr_t vt_cg     = g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup;
    const uintptr_t vt_age    = g_eu4_base + eu4::RVA_Vtbl_TrigCurrentAge;
    const uintptr_t vt_rnw    = g_eu4_base + eu4::RVA_Vtbl_TrigIsRnw;

    if (vt == g_vtbl_trig_always) {
        if (tb[0x68] == 0) acc.perm_false = true;
        return;
    }
    if (vt == g_vtbl_has_dlc) {
        if (g_fn_has_dlc_eval && live_scope && !g_fn_has_dlc_eval(node, live_scope, 0, 0)) {
            acc.perm_false = true;
        }
        return;
    }
    if (vt == vt_rnw) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        const uint8_t* rnw = gs ? *reinterpret_cast<const uint8_t* const*>(gs + 0x2260) : nullptr;
        if (rnw) {
            const bool is_rnw = (*reinterpret_cast<const int32_t*>(rnw + 0xB0) >= 0);
            if (is_rnw != (tb[0x68] != 0)) acc.perm_false = true;
        }
        return;
    }
    if (vt == g_vtbl_trig_is_year) {
        const int32_t y = *reinterpret_cast<const int32_t*>(tb + 0x68);
        if (y > acc.min_year) acc.min_year = y;
        if (acc.min_year > acc.max_year) acc.perm_false = true;
        return;
    }
    if (vt == g_vtbl_has_glob_flag) {
        if (acc.req_gflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(tb + 0x80) == 0ULL) {
            const uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
            if (fid != 0xFFFFu) acc.req_gflag_id = fid;
        }
        return;
    }
    if (vt == g_vtbl_prov_flag) {
        if (acc.req_pflag_id == 0xFFFFu && *reinterpret_cast<const uint64_t*>(tb + 0x80) == 0ULL) {
            const uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
            if (fid != 0xFFFFu) acc.req_pflag_id = fid;
        }
        return;
    }
    if (vt == g_vtbl_trig_prov_id) {
        if ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0u && !acc.has_pid_req) {
            const int32_t pid = *reinterpret_cast<const int32_t*>(tb + 0x68);
            if (pid > 0) {
                acc.has_pid_req = true;
                acc.pids.push_back(pid);
            }
        }
        return;
    }
    if (vt == vt_relig2) {
        uintptr_t rp = 0;
        if (!acc.has_relig_req && TryReadStaticRelig(tb, live_scope, rp)) {
            acc.has_relig_req = true;
            acc.relig_ptrs.push_back(rp);
        }
        return;
    }
    if (vt == vt_rg) {
        uintptr_t rgp = 0;
        if (!acc.has_rg_req && TryReadStaticReligGrp(tb, live_scope, rgp)) {
            acc.has_rg_req = true;
            acc.rg_ptrs.push_back(rgp);
        }
        return;
    }
    if (vt == vt_cult) {
        uintptr_t cp = 0;
        if (!acc.has_cult_req && TryReadStaticProvCult(tb, live_scope, cp)) {
            acc.has_cult_req = true;
            acc.cult_ptrs.push_back(cp);
        }
        return;
    }
    if (vt == vt_cg) {
        uintptr_t cgp = 0;
        if (!acc.has_cg_req && TryReadStaticCultGrp(tb, live_scope, cgp)) {
            acc.has_cg_req = true;
            acc.cg_ptrs.push_back(cgp);
        }
        return;
    }
    if (vt == g_vtbl_trig_is_city_raw) {
        const int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_city != -1 && acc.req_city != want) acc.perm_false = true;
        else acc.req_city = want;
        return;
    }
    if (vt == g_vtbl_trig_is_colony) {
        const int8_t want = tb[0x68] ? 1 : 0;
        if (acc.req_col != -1 && acc.req_col != want) acc.perm_false = true;
        else acc.req_col = want;
        return;
    }
    if (vt == vt_age) {
        const uintptr_t ap = *reinterpret_cast<const uintptr_t*>(tb + 0x68);
        if (ap != 0 && !acc.has_age_req) {
            acc.has_age_req = true;
            acc.age_ptrs.push_back(ap);
        }
        return;
    }
    if (vt == g_vtbl_trig_owned_by) {
        if ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0u && !acc.has_owned_by_req) {
            const uint64_t t = *reinterpret_cast<const uint64_t*>(tb + 0x48);
            if (((t >> 56) & 0xFFu) != 0u) {
                acc.has_owned_by_req = true;
                acc.owned_by_cids.push_back(static_cast<int32_t>(static_cast<int16_t>(t >> 32)));
            }
        }
        return;
    }
    if (vt == g_vtbl_scope_switch) {
        const uint8_t* td = *reinterpret_cast<const uint8_t* const*>(tb + 0x68);
        if (td && td[0x213] == 0u && *reinterpret_cast<const int32_t*>(td) == 0x2841) {
            acc.has_owner_scope = true;
            std::unordered_map<uintptr_t, uint32_t> dummy_unindexed;
            ExtractGovNameConjunction(node, true, depth + 1, live_scope, acc.owner_acc, dummy_unindexed);
            if (acc.owner_acc.perm_false) acc.perm_false = true;
            if (acc.owner_acc.min_year > acc.min_year) acc.min_year = acc.owner_acc.min_year;
            if (acc.owner_acc.max_year < acc.max_year) acc.max_year = acc.owner_acc.max_year;
            if (acc.min_year > acc.max_year) acc.perm_false = true;
            if (acc.req_gflag_id == 0xFFFFu && acc.owner_acc.req_gflag_id != 0xFFFFu) {
                acc.req_gflag_id = acc.owner_acc.req_gflag_id;
            }
            if (!acc.has_age_req && acc.owner_acc.has_age_req) {
                acc.has_age_req = true;
                acc.age_ptrs = acc.owner_acc.age_ptrs;
            }
        }
        return;
    }
    // Strictly cnt == 1 for NOT (NOT = { A B } is !(A && B), never !A && !B!)
    if (vt == g_vtbl_not) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (arr && cnt == 1 && arr[0]) {
            const uintptr_t cvt = *reinterpret_cast<const uintptr_t*>(arr[0]);
            const auto* ctb = reinterpret_cast<const uint8_t*>(arr[0]);
            if (cvt == g_vtbl_trig_is_year) {
                const int32_t y = *reinterpret_cast<const int32_t*>(ctb + 0x68) - 1;
                if (y < acc.max_year) acc.max_year = y;
                if (acc.min_year > acc.max_year) acc.perm_false = true;
            } else if (cvt == g_vtbl_has_glob_flag && acc.forb_gflag_id == 0xFFFFu) {
                if (*reinterpret_cast<const uint64_t*>(ctb + 0x80) == 0ULL) {
                    const uint16_t fid = *reinterpret_cast<const uint16_t*>(ctb + 0x68);
                    if (fid != 0xFFFFu) acc.forb_gflag_id = fid;
                }
            } else if (cvt == g_vtbl_prov_flag && acc.forb_pflag_id == 0xFFFFu) {
                if (*reinterpret_cast<const uint64_t*>(ctb + 0x80) == 0ULL) {
                    const uint16_t fid = *reinterpret_cast<const uint16_t*>(ctb + 0x68);
                    if (fid != 0xFFFFu) acc.forb_pflag_id = fid;
                }
            } else if (cvt == g_vtbl_trig_is_city_raw) {
                const int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_city != -1 && acc.req_city != want) acc.perm_false = true;
                else acc.req_city = want;
            } else if (cvt == g_vtbl_trig_is_colony) {
                const int8_t want = ctb[0x68] ? 0 : 1;
                if (acc.req_col != -1 && acc.req_col != want) acc.perm_false = true;
                else acc.req_col = want;
            }
        }
        return;
    }
    if (vt == g_vtbl_or) {
        auto* arr = *reinterpret_cast<void* const* const*>(tb + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
        if (!arr || cnt <= 0 || cnt > 64) return;
        bool all_pid = true, all_relig = true, all_rg = true, all_cult = true, all_cg = true, all_own = true, all_age = true;
        std::vector<int32_t>   tmp_pids, tmp_owns;
        std::vector<uintptr_t> tmp_religs, tmp_rgs, tmp_cults, tmp_cgs, tmp_ages;
        for (int32_t i = 0; i < cnt; ++i) {
            void* ch = arr[i];
            if (!ch) { all_pid = all_relig = all_rg = all_cult = all_cg = all_own = all_age = false; break; }
            const uintptr_t cvt = *reinterpret_cast<const uintptr_t*>(ch);
            auto* ctb = reinterpret_cast<uint8_t*>(ch);
            if (all_pid) {
                if (cvt == g_vtbl_trig_prov_id && (*reinterpret_cast<const uint32_t*>(ctb + 0x60) & 0x4000u) == 0u) {
                    const int32_t p = *reinterpret_cast<const int32_t*>(ctb + 0x68);
                    if (p > 0) tmp_pids.push_back(p); else all_pid = false;
                } else all_pid = false;
            }
            if (all_relig) {
                uintptr_t rp = 0;
                if (cvt == vt_relig2 && TryReadStaticRelig(ctb, live_scope, rp)) tmp_religs.push_back(rp);
                else all_relig = false;
            }
            if (all_rg) {
                uintptr_t rgp = 0;
                if (cvt == vt_rg && TryReadStaticReligGrp(ctb, live_scope, rgp)) tmp_rgs.push_back(rgp);
                else all_rg = false;
            }
            if (all_cult) {
                uintptr_t cp = 0;
                if (cvt == vt_cult && TryReadStaticProvCult(ctb, live_scope, cp)) tmp_cults.push_back(cp);
                else all_cult = false;
            }
            if (all_cg) {
                uintptr_t cgp = 0;
                if (cvt == vt_cg && TryReadStaticCultGrp(ctb, live_scope, cgp)) tmp_cgs.push_back(cgp);
                else all_cg = false;
            }
            if (all_own) {
                if (cvt == g_vtbl_trig_owned_by && (*reinterpret_cast<const uint32_t*>(ctb + 0x60) & 0x4000u) == 0u) {
                    const uint64_t t = *reinterpret_cast<const uint64_t*>(ctb + 0x48);
                    if (((t >> 56) & 0xFFu) != 0u) tmp_owns.push_back(static_cast<int32_t>(static_cast<int16_t>(t >> 32)));
                    else all_own = false;
                } else all_own = false;
            }
            if (all_age) {
                const uintptr_t ap = *reinterpret_cast<const uintptr_t*>(ctb + 0x68);
                if (cvt == vt_age && ap != 0) tmp_ages.push_back(ap);
                else all_age = false;
            }
            if (!all_pid && !all_relig && !all_rg && !all_cult && !all_cg && !all_own && !all_age) break;
        }
        if (all_pid && !tmp_pids.empty() && !acc.has_pid_req)              { acc.has_pid_req = true;      acc.pids = std::move(tmp_pids); }
        else if (all_relig && !tmp_religs.empty() && !acc.has_relig_req)   { acc.has_relig_req = true;    acc.relig_ptrs = std::move(tmp_religs); }
        else if (all_rg && !tmp_rgs.empty() && !acc.has_rg_req)            { acc.has_rg_req = true;       acc.rg_ptrs = std::move(tmp_rgs); }
        else if (all_cult && !tmp_cults.empty() && !acc.has_cult_req)      { acc.has_cult_req = true;     acc.cult_ptrs = std::move(tmp_cults); }
        else if (all_cg && !tmp_cgs.empty() && !acc.has_cg_req)            { acc.has_cg_req = true;       acc.cg_ptrs = std::move(tmp_cgs); }
        else if (all_own && !tmp_owns.empty() && !acc.has_owned_by_req)    { acc.has_owned_by_req = true; acc.owned_by_cids = std::move(tmp_owns); }
        else if (all_age && !tmp_ages.empty() && !acc.has_age_req)         { acc.has_age_req = true;      acc.age_ptrs = std::move(tmp_ages); }
        return;
    }
}

static ProvMtthIndex* EnsureProvMtthIndex(void* const* ev_arr, uint32_t n, void* live_scope) {
    if (!ev_arr || n == 0u || n > kMaxProvMtthEvents) return nullptr;
    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    ProvMtthIndex* cur = g_pmtth_idx_ptr.load(std::memory_order_acquire);
    if (cur && cur->ev_arr == ev_arr && cur->n == n && cur->built_session == cur_ses) {
        return cur;
    }

    AcquireSRWLockExclusive(&g_pmtth_idx_lock);
    cur = g_pmtth_idx_ptr.load(std::memory_order_acquire);
    if (cur && cur->ev_arr == ev_arr && cur->n == n && cur->built_session == cur_ses) {
        ReleaseSRWLockExclusive(&g_pmtth_idx_lock);
        return cur;
    }

    auto* idx = new ProvMtthIndex();
    const uint32_t W = (n + 63u) >> 6;
    idx->ev_arr        = ev_arr;
    idx->n             = n;
    idx->w             = W;
    idx->built_session = cur_ses;
    idx->entries.assign(n, ProvMtthEntry{});

    auto zv = [W](std::vector<uint64_t>& v) { v.assign(W, 0ULL); };
    zv(idx->mask_valid);
    zv(idx->mask_any_pid);
    zv(idx->mask_any_relig);
    zv(idx->mask_any_rg);
    zv(idx->mask_any_cult);
    zv(idx->mask_any_cg);
    zv(idx->mask_city_0);
    zv(idx->mask_city_1);
    zv(idx->mask_col_0);
    zv(idx->mask_col_1);
    zv(idx->mask_any_age);
    zv(idx->mask_any_owned_by);
    zv(idx->mask_no_owner_scope);
    zv(idx->mask_own_any_tag);
    zv(idx->mask_own_subj_0);
    zv(idx->mask_own_subj_1);
    zv(idx->mask_own_any_st);
    zv(idx->mask_own_any_gov);
    zv(idx->mask_own_no_ref);
    zv(idx->mask_own_any_relig);
    zv(idx->mask_own_any_rg);
    zv(idx->mask_own_any_cult);
    zv(idx->mask_own_any_cg);

    uint32_t valid_cnt = 0, mtth_mod_cnt_stat = 0, owner_sc_stat = 0;
    for (uint32_t i = 0; i < n; ++i) {
        void* ev_void = ev_arr[i];
        ProvMtthEntry& e = idx->entries[i];
        e.ev = ev_void;
        if (!ev_void) continue;
        auto* ev = reinterpret_cast<uint8_t*>(ev_void);

        const int64_t opt_cnt = (*reinterpret_cast<const int64_t*>(ev + 0x798) -
                                 *reinterpret_cast<const int64_t*>(ev + 0x790)) >> 3;
        if (static_cast<int32_t>(opt_cnt) == 0) continue;

        const uint16_t dlc_mask = ComputeEventDlcMask(ev);
        if (dlc_mask != 0u && !CheckEventDlcMaskExact(dlc_mask)) continue;

        const int64_t raw_m = (*reinterpret_cast<const int64_t*>(ev + 0x7C8) -
                               *reinterpret_cast<const int64_t*>(ev + 0x7C0)) >> 4;
        const int32_t m_cnt = static_cast<int32_t>(static_cast<uint64_t>(raw_m) * 0xEEEEEEEEEEEEEEEFULL);
        e.has_mtth_mods = (m_cnt != 0) ? 1u : 0u;
        e.has_a60       = (ev[0xA60] != 0u) ? 1u : 0u;
        if (e.has_mtth_mods) ++mtth_mod_cnt_stat;

        ProvMtthExtractAcc acc{};
        const int32_t tcnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
        if (tcnt > 0) {
            ExtractProvMtthConjunction(ev + 0x40, true, 0, live_scope, acc);
            if (acc.perm_false) continue;
        }

        e.min_year               = acc.min_year;
        e.max_year               = acc.max_year;
        e.req_gflag_id           = acc.req_gflag_id;
        e.forb_gflag_id          = acc.forb_gflag_id;
        e.req_pflag_id           = acc.req_pflag_id;
        e.forb_pflag_id          = acc.forb_pflag_id;
        e.own_req_cflag_id       = acc.has_owner_scope ? acc.owner_acc.req_cflag_id : 0xFFFFu;
        e.own_min_cities         = acc.has_owner_scope ? acc.owner_acc.min_cities : 0;
        e.own_req_any_owned_prov = (acc.has_owner_scope && acc.owner_acc.req_any_owned_prov) ? 1u : 0u;
        e.own_req_at_war         = acc.has_owner_scope ? acc.owner_acc.req_at_war : -1;
        e.own_req_is_eoc         = acc.has_owner_scope ? acc.owner_acc.req_is_eoc : -1;
        e.own_req_rev_target     = acc.has_owner_scope ? acc.owner_acc.req_rev_target : -1;

        ++valid_cnt;
        SetBit64(idx->mask_valid, i);

        IndexMaskKeys(acc.has_pid_req,      acc.pids,          W, i, idx->pid_masks,      idx->mask_any_pid);
        IndexMaskKeys(acc.has_relig_req,    acc.relig_ptrs,    W, i, idx->relig_masks,    idx->mask_any_relig);
        IndexMaskKeys(acc.has_rg_req,       acc.rg_ptrs,       W, i, idx->rg_masks,       idx->mask_any_rg);
        IndexMaskKeys(acc.has_cult_req,     acc.cult_ptrs,     W, i, idx->cult_masks,     idx->mask_any_cult);
        IndexMaskKeys(acc.has_cg_req,       acc.cg_ptrs,       W, i, idx->cg_masks,       idx->mask_any_cg);
        IndexMaskKeys(acc.has_age_req,      acc.age_ptrs,      W, i, idx->age_masks,      idx->mask_any_age);
        IndexMaskKeys(acc.has_owned_by_req, acc.owned_by_cids, W, i, idx->owned_by_masks, idx->mask_any_owned_by);

        if (acc.req_city != 1) SetBit64(idx->mask_city_0, i);
        if (acc.req_city != 0) SetBit64(idx->mask_city_1, i);
        if (acc.req_col  != 1) SetBit64(idx->mask_col_0, i);
        if (acc.req_col  != 0) SetBit64(idx->mask_col_1, i);

        if (!acc.has_owner_scope) {
            SetBit64(idx->mask_no_owner_scope, i);
            SetBit64(idx->mask_own_any_tag, i);
            SetBit64(idx->mask_own_subj_0, i);
            SetBit64(idx->mask_own_subj_1, i);
            SetBit64(idx->mask_own_any_st, i);
            SetBit64(idx->mask_own_any_gov, i);
            SetBit64(idx->mask_own_no_ref, i);
            SetBit64(idx->mask_own_any_relig, i);
            SetBit64(idx->mask_own_any_rg, i);
            SetBit64(idx->mask_own_any_cult, i);
            SetBit64(idx->mask_own_any_cg, i);
        } else {
            ++owner_sc_stat;
            const auto& oa = acc.owner_acc;
            IndexMaskKeys(oa.has_tag_req,   oa.tag_cids,   W, i, idx->own_tag_masks,   idx->mask_own_any_tag);
            if (oa.req_subj != 1) SetBit64(idx->mask_own_subj_0, i);
            if (oa.req_subj != 0) SetBit64(idx->mask_own_subj_1, i);
            IndexMaskKeys(oa.has_st_req,    oa.st_ptrs,    W, i, idx->own_st_masks,    idx->mask_own_any_st);
            IndexMaskKeys(oa.has_gov_req,   oa.gov_cats,   W, i, idx->own_gov_masks,   idx->mask_own_any_gov);
            IndexMaskKeys(oa.has_ref_req,   oa.ref_ptrs,   W, i, idx->own_ref_masks,   idx->mask_own_no_ref);
            IndexMaskKeys(oa.has_relig_req, oa.relig_ptrs, W, i, idx->own_relig_masks, idx->mask_own_any_relig);
            IndexMaskKeys(oa.has_rg_req,    oa.rg_ptrs,    W, i, idx->own_rg_masks,    idx->mask_own_any_rg);
            IndexMaskKeys(oa.has_cult_req,  oa.cult_ptrs,  W, i, idx->own_cult_masks,  idx->mask_own_any_cult);
            IndexMaskKeys(oa.has_cg_req,    oa.cg_ptrs,    W, i, idx->own_cg_masks,    idx->mask_own_any_cg);
        }
    }

    {
        std::vector<uint32_t> flag_keys;
        flag_keys.reserve(valid_cnt * 2u);
        for (uint32_t i = 0; i < n; ++i) {
            if ((idx->mask_valid[i >> 6] & (1ULL << (i & 63u))) == 0ULL) continue;
            const ProvMtthEntry& e = idx->entries[i];
            if (e.req_gflag_id != 0xFFFFu)     flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id));
            if (e.forb_gflag_id != 0xFFFFu)    flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id));
            if (e.req_pflag_id != 0xFFFFu)     flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindReqPFlag, e.req_pflag_id));
            if (e.forb_pflag_id != 0xFFFFu)    flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindForbPFlag, e.forb_pflag_id));
            if (e.own_req_cflag_id != 0xFFFFu) flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindOwnReqCFlag, e.own_req_cflag_id));
        }
        BuildTier0FlagAtomMap(flag_keys, idx->tier0_flag_map);
        for (uint32_t i = 0; i < n; ++i) {
            if ((idx->mask_valid[i >> 6] & (1ULL << (i & 63u))) == 0ULL) continue;
            ProvMtthEntry& e = idx->entries[i];
            uint64_t m = 0ULL;
            auto bind_atom = [&](uint8_t kind, uint16_t fid, uint8_t& out_aid) {
                if (fid == 0xFFFFu) return;
                const uint8_t aid = idx->tier0_flag_map.Find(kind, fid);
                out_aid = aid;
                if (aid < 64u) m |= (1ULL << aid);
            };
            bind_atom(EventSweepTier0Pruner::kKindReqGFlag,    e.req_gflag_id,     e.atom_req_gflag);
            bind_atom(EventSweepTier0Pruner::kKindForbGFlag,   e.forb_gflag_id,    e.atom_forb_gflag);
            bind_atom(EventSweepTier0Pruner::kKindReqPFlag,    e.req_pflag_id,     e.atom_req_pflag);
            bind_atom(EventSweepTier0Pruner::kKindForbPFlag,   e.forb_pflag_id,    e.atom_forb_pflag);
            bind_atom(EventSweepTier0Pruner::kKindOwnReqCFlag, e.own_req_cflag_id, e.atom_own_req_cflag);
            e.tier0_atom_mask = m;
        }
    }

    if (cur) g_pmtth_retired.push_back(cur);
    g_pmtth_idx_ptr.store(idx, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_pmtth_idx_lock);

    if (g_cfg.log_bench) {
        char buf[320];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [ProvMTTH K-SWI] N=%u (valid=%u, with_mtth_mods=%u, owner_scope=%u, pids=%zu, rel=%zu, cult=%zu)",
                    n, valid_cnt, mtth_mod_cnt_stat, owner_sc_stat,
                    idx->pid_masks.size(), idx->relig_masks.size(), idx->cult_masks.size());
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
    return idx;
}

__forceinline void QueueProvMtthEvent(uint8_t* prov, void* ev_void) {
    uint8_t* qarr = prov + 0x850;
    int32_t sz = *reinterpret_cast<int32_t*>(qarr + 0x14);
    const int32_t new_sz = sz + 1;
    const int32_t cap = *reinterpret_cast<int32_t*>(qarr + 0x10);
    if (new_sz > cap) {
        int32_t new_cap = cap + cap;
        if (new_sz > new_cap) new_cap = new_sz;
        void* new_mem = g_fn_op_new_arr(static_cast<size_t>(new_cap) * sizeof(void*));
        g_fn_carray_realloc(qarr, new_mem, new_cap);
        sz = *reinterpret_cast<int32_t*>(qarr + 0x14);
    }
    void** data = *reinterpret_cast<void***>(qarr + 0x08);
    data[sz] = ev_void;
    *reinterpret_cast<int32_t*>(qarr + 0x14) = new_sz;
}

void __fastcall DetourDailyProvTbb1(void* prov_void, const int32_t* rand_table) {
    if (!prov_void || !rand_table || !g_pmtth_pulse_ptr || !g_fn_get_event_mgr ||
        !g_fn_calc_mtth_chance || !g_fn_op_new_arr || !g_fn_carray_realloc ||
        t_force_native_trig || !g_cfg.fast_event_triggers || g_cfg.verify_mode ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }

    const uint8_t pulse = *g_pmtth_pulse_ptr;
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (pulse == 0u || !gs) {
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }

    const int32_t day_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1DE8);
    const int32_t rem = day_cnt % static_cast<int32_t>(pulse);
    auto* prov = reinterpret_cast<uint8_t*>(prov_void);
    if (prov[0x818] != static_cast<uint8_t>(rem)) return;

    const int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
    if (pid <= 0) {
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }

    void* ev_mgr = g_fn_get_event_mgr();
    if (!ev_mgr) {
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }
    const auto* arr_obj = reinterpret_cast<const uint8_t*>(ev_mgr) + 0x58;
    const int32_t ev_cnt = *reinterpret_cast<const int32_t*>(arr_obj + 0x14);
    if (ev_cnt <= 0) return;
    void* const* ev_arr = *reinterpret_cast<void* const* const*>(arr_obj + 0x08);
    if (!ev_arr || static_cast<uint32_t>(ev_cnt) > kMaxProvMtthEvents) {
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }

    alignas(16) uint8_t sc[0xD0];
    InitProvEventScope(sc, pid);

    ProvMtthIndex* idx = EnsureProvMtthIndex(ev_arr, static_cast<uint32_t>(ev_cnt), sc);
    if (!idx) {
        if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        return;
    }

    HOT_INC(g_pmtth_pulse_calls);

    const uintptr_t p_relig = *reinterpret_cast<const uintptr_t*>(prov + 0x440);
    const uintptr_t p_rg    = p_relig ? *reinterpret_cast<const uintptr_t*>(p_relig + 0x88) : 0;
    const uintptr_t p_cult  = *reinterpret_cast<const uintptr_t*>(prov + 0x448);
    const uintptr_t p_cg    = p_cult  ? *reinterpret_cast<const uintptr_t*>(p_cult + 0xD8) : 0;
    const bool      p_city  = (*reinterpret_cast<const int32_t*>(prov + 0x3F8) > 0 && (prov[0x958] & 0x10u) == 0u);
    const bool      p_col   = ((prov[0x958] & 0x10u) != 0u);
    const uintptr_t cur_age = *reinterpret_cast<const uintptr_t*>(gs + 0x2420);
    const uint64_t  owner_tag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
    const bool      has_owner = ((owner_tag >> 56) != 0ULL);
    const int16_t   owner_cid = static_cast<int16_t>(owner_tag >> 32);

    const uint8_t* owner_ctry = nullptr;
    if (has_owner && owner_cid >= 0) {
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (cm) {
            const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
            if (carr && owner_cid < ccnt && carr[owner_cid]) {
                owner_ctry = reinterpret_cast<const uint8_t*>(carr[owner_cid]);
            }
        }
    }

    const uint64_t* pid_bits   = FindMaskI32(idx->pid_masks, pid);
    const uint64_t* rel_bits   = FindMaskPtr(idx->relig_masks, p_relig);
    const uint64_t* rg_bits    = FindMaskPtr(idx->rg_masks, p_rg);
    const uint64_t* cult_bits  = FindMaskPtr(idx->cult_masks, p_cult);
    const uint64_t* cg_bits    = FindMaskPtr(idx->cg_masks, p_cg);
    const uint64_t* age_bits   = FindMaskPtr(idx->age_masks, cur_age);
    const uint64_t* ownby_bits = FindMaskI32(idx->owned_by_masks, static_cast<int32_t>(owner_cid));

    bool            o_subj = false;
    bool            o_gov_ok = false;
    const uint64_t* o_tag_bits   = nullptr;
    const uint64_t* o_st_bits    = nullptr;
    const uint64_t* o_gov_bits   = nullptr;
    const uint64_t* o_rel_bits   = nullptr;
    const uint64_t* o_rg_bits    = nullptr;
    const uint64_t* o_cult_bits  = nullptr;
    const uint64_t* o_cg_bits    = nullptr;
    const uint64_t* o_ref_bits[32];
    uint32_t        o_nref_hit = 0;
    bool            o_ref_overflow = false;
    int32_t         o_cities = 0;
    int32_t         o_owned_cnt = 0;
    int8_t          o_war = 0;
    int8_t          o_eoc = 0;
    int8_t          o_rev = 0;

    if (owner_ctry) {
        o_subj = (owner_ctry[0x18F7] != 0u);
        o_tag_bits = FindMaskI32(idx->own_tag_masks, static_cast<int32_t>(owner_cid));
        if (o_subj && !idx->own_st_masks.empty()) {
            const uintptr_t st = reinterpret_cast<uintptr_t>(g_fn_get_overlord(const_cast<uint8_t*>(owner_ctry)));
            o_st_bits = FindMaskPtr(idx->own_st_masks, st);
        }
        if (!idx->own_gov_masks.empty()) {
            void* cg = g_fn_get_country_gov(const_cast<uint8_t*>(owner_ctry));
            if (cg) {
                o_gov_ok = true;
                o_gov_bits = FindMaskI32(idx->own_gov_masks, g_fn_get_gov_cat(cg));
            }
        }
        if (!idx->own_relig_masks.empty() || !idx->own_rg_masks.empty()) {
            const uintptr_t orel = *reinterpret_cast<const uintptr_t*>(owner_ctry + 0x1228);
            const uintptr_t org  = orel ? *reinterpret_cast<const uintptr_t*>(orel + 0x88) : 0;
            o_rel_bits = FindMaskPtr(idx->own_relig_masks, orel);
            o_rg_bits  = FindMaskPtr(idx->own_rg_masks, org);
        }
        if (!idx->own_cult_masks.empty() || !idx->own_cg_masks.empty()) {
            const uintptr_t ocult = *reinterpret_cast<const uintptr_t*>(owner_ctry + 0xF30);
            const uintptr_t ocg   = ocult ? *reinterpret_cast<const uintptr_t*>(ocult + 0xD8) : 0;
            o_cult_bits = FindMaskPtr(idx->own_cult_masks, ocult);
            o_cg_bits   = FindMaskPtr(idx->own_cg_masks, ocg);
        }
        if (!idx->own_ref_masks.empty()) {
            o_ref_overflow = !ForEachCountryReform(owner_ctry, [&](uintptr_t rp) {
                if (const uint64_t* rb = FindMaskPtr(idx->own_ref_masks, rp)) o_ref_bits[o_nref_hit++] = rb;
                return true;
            });
        }
        o_cities    = *reinterpret_cast<const int32_t*>(owner_ctry + 0x1FC8);
        o_owned_cnt = *reinterpret_cast<const int32_t*>(owner_ctry + 0x1344);
        o_war       = owner_ctry[0x289B] ? 1 : 0;
        const uint64_t et = *reinterpret_cast<const uint64_t*>(gs + 0x1B50);
        const uint64_t rt = *reinterpret_cast<const uint64_t*>(gs + 0x15E0);
        o_eoc = ((et >> 56) != 0ULL && static_cast<int16_t>(et >> 32) == owner_cid) ? 1 : 0;
        o_rev = ((rt >> 56) != 0ULL && static_cast<int16_t>(rt >> 32) == owner_cid) ? 1 : 0;
    }

    const uint32_t W = idx->w;
    uint64_t cand_words[kMaxProvMtthWords];
    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = idx->mask_valid[w];
        if (!bits) { cand_words[w] = 0ULL; continue; }

        bits &= (p_city ? idx->mask_city_1[w] : idx->mask_city_0[w]);
        if (!bits) { cand_words[w] = 0ULL; continue; }
        bits &= (p_col  ? idx->mask_col_1[w]  : idx->mask_col_0[w]);
        if (!bits) { cand_words[w] = 0ULL; continue; }

        {
            uint64_t pb = idx->mask_any_pid[w];
            if (pid_bits) pb |= pid_bits[w];
            bits &= pb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        {
            uint64_t rb = idx->mask_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        {
            uint64_t rgb = idx->mask_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        {
            uint64_t cb = idx->mask_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        {
            uint64_t cgb = idx->mask_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (cur_age) {
            uint64_t ab = idx->mask_any_age[w];
            if (age_bits) ab |= age_bits[w];
            bits &= ab;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        {
            uint64_t ob = idx->mask_any_owned_by[w];
            if (ownby_bits) ob |= ownby_bits[w];
            bits &= ob;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!has_owner) {
            bits &= idx->mask_no_owner_scope[w];
        } else if (owner_ctry) {
            {
                uint64_t tb = idx->mask_own_any_tag[w];
                if (o_tag_bits) tb |= o_tag_bits[w];
                bits &= tb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            bits &= (o_subj ? idx->mask_own_subj_1[w] : idx->mask_own_subj_0[w]);
            if (!bits) { cand_words[w] = 0ULL; continue; }
            if (o_subj) {
                uint64_t sb = idx->mask_own_any_st[w];
                if (o_st_bits) sb |= o_st_bits[w];
                bits &= sb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (o_gov_ok && !idx->own_gov_masks.empty()) {
                uint64_t gb = idx->mask_own_any_gov[w];
                if (o_gov_bits) gb |= o_gov_bits[w];
                bits &= gb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (!o_ref_overflow && !idx->own_ref_masks.empty()) {
                uint64_t rf = idx->mask_own_no_ref[w];
                for (uint32_t r = 0; r < o_nref_hit; ++r) rf |= o_ref_bits[r][w];
                bits &= rf;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (!idx->own_relig_masks.empty()) {
                uint64_t orb = idx->mask_own_any_relig[w];
                if (o_rel_bits) orb |= o_rel_bits[w];
                bits &= orb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (!idx->own_rg_masks.empty()) {
                uint64_t orgb = idx->mask_own_any_rg[w];
                if (o_rg_bits) orgb |= o_rg_bits[w];
                bits &= orgb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (!idx->own_cult_masks.empty()) {
                uint64_t ocb = idx->mask_own_any_cult[w];
                if (o_cult_bits) ocb |= o_cult_bits[w];
                bits &= ocb;
                if (!bits) { cand_words[w] = 0ULL; continue; }
            }
            if (!idx->own_cg_masks.empty()) {
                uint64_t ocgb = idx->mask_own_any_cg[w];
                if (o_cg_bits) ocgb |= o_cg_bits[w];
                bits &= ocgb;
            }
        }
        cand_words[w] = bits;
    }

    const int32_t cur_year = GetCurrentYearCached(gs);
    const uint16_t* gf_beg = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
    const uint16_t* gf_end = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);

    const bool verifying = (g_cfg.verify_rk && t_in_trig_verify == 0);
    void* verify_buf[64];
    uint32_t verify_cnt = 0;
    bool verify_overflow = false;

    const ProvMtthEntry* entries = idx->entries.data();
    const uint32_t n = idx->n;
    bool has_a60 = false;
    EventSweepTier0Pruner sweep_pruner{};
    sweep_pruner.Reset(&idx->tier0_flag_map, -1, false, pid, true);

    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = cand_words[w];
        while (bits) {
            unsigned long bidx = 0;
            _BitScanForward64(&bidx, bits);
            bits &= (bits - 1ULL);
            const uint32_t ev_i = (w << 6) + static_cast<uint32_t>(bidx);
            if (ev_i >= n) break;

            const ProvMtthEntry& e = entries[ev_i];
            if (has_a60 && e.has_a60) continue;
            if (sweep_pruner.IsPrunedMask(e.tier0_atom_mask)) {
                if (g_cfg.log_bench) g_kswi_tier0_skips.fetch_add(1u, std::memory_order_relaxed);
                continue;
            }

            if (cur_year < e.min_year || cur_year > e.max_year) continue;
            if (e.req_gflag_id != 0xFFFFu) {
                if (e.atom_req_gflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id)) {
                    continue;
                }
                if (!gf_beg || !SimdScanU16Array(gf_beg, gf_end, e.req_gflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id, e.atom_req_gflag);
                    continue;
                }
            }
            if (e.forb_gflag_id != 0xFFFFu) {
                if (e.atom_forb_gflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id)) {
                    continue;
                }
                if (gf_beg && SimdScanU16Array(gf_beg, gf_end, e.forb_gflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id, e.atom_forb_gflag);
                    continue;
                }
            }
            if (e.req_pflag_id != 0xFFFFu) {
                if (e.atom_req_pflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindReqPFlag, e.req_pflag_id)) {
                    continue;
                }
                bool bres = false;
                const bool has_pf = TryQueryProvFlagBitsetImpl(pid, e.req_pflag_id, bres)
                    ? bres : CheckProvFlagSimd(pid, e.req_pflag_id);
                if (!has_pf) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindReqPFlag, e.req_pflag_id, e.atom_req_pflag);
                    continue;
                }
            }
            if (e.forb_pflag_id != 0xFFFFu) {
                if (e.atom_forb_pflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindForbPFlag, e.forb_pflag_id)) {
                    continue;
                }
                bool bres = false;
                const bool has_pf = TryQueryProvFlagBitsetImpl(pid, e.forb_pflag_id, bres)
                    ? bres : CheckProvFlagSimd(pid, e.forb_pflag_id);
                if (has_pf) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindForbPFlag, e.forb_pflag_id, e.atom_forb_pflag);
                    continue;
                }
            }
            if (owner_ctry) {
                if (e.own_req_cflag_id != 0xFFFFu) {
                    if (e.atom_own_req_cflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindOwnReqCFlag, e.own_req_cflag_id)) {
                        continue;
                    }
                    if (!CheckCountryFlagSimd(owner_cid, e.own_req_cflag_id)) {
                        sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindOwnReqCFlag, e.own_req_cflag_id, e.atom_own_req_cflag);
                        continue;
                    }
                }
                if (e.own_req_any_owned_prov && o_owned_cnt <= 0) continue;
                if (e.own_min_cities > 0 && o_cities < e.own_min_cities) continue;
                if (e.own_req_at_war != -1 && o_war != e.own_req_at_war) continue;
                if (e.own_req_is_eoc != -1 && o_eoc != e.own_req_is_eoc) continue;
                if (e.own_req_rev_target != -1 && o_rev != e.own_req_rev_target) continue;
            }

            HOT_INC(g_pmtth_cands_eval);
            const int32_t ridx = (pid + 0x1654 + static_cast<int32_t>(ev_i)) % 1000;
            const int32_t roll = rand_table[ridx] % 1000000;

            bool fired = false;
            if (!e.has_mtth_mods) {
                const int32_t chance = g_fn_calc_mtth_chance(e.ev, sc, pulse);
                if (roll < chance) {
                    bool unused_f = false;
                    if (EvalEventCanTriggerFast(e.ev, sc, 0, 0, unused_f, &sweep_pruner)) {
                        fired = true;
                    }
                }
            } else {
                bool unused_f = false;
                if (EvalEventCanTriggerFast(e.ev, sc, 0, 0, unused_f, &sweep_pruner)) {
                    const int32_t chance = g_fn_calc_mtth_chance(e.ev, sc, pulse);
                    if (roll < chance) {
                        fired = true;
                    }
                }
            }

            if (fired) {
                sweep_pruner.Invalidate();
                if (e.has_a60) has_a60 = true;
                if (verifying) {
                    if (verify_cnt < 64u) verify_buf[verify_cnt++] = e.ev;
                    else verify_overflow = true;
                } else {
                    QueueProvMtthEvent(prov, e.ev);
                    HOT_INC(g_pmtth_queued);
                }
            }
        }
    }

    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);

    if (verifying) {
        ++t_in_trig_verify;
        const int32_t before_sz = *reinterpret_cast<const int32_t*>(prov + 0x850 + 0x14);
        const bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        g_orig_daily_prov_tbb1(prov_void, rand_table);
        t_force_native_trig = prev_force;
        const int32_t after_sz = *reinterpret_cast<const int32_t*>(prov + 0x850 + 0x14);
        --t_in_trig_verify;

        if (!verify_overflow) {
            const uint32_t orig_added = (after_sz >= before_sz) ? static_cast<uint32_t>(after_sz - before_sz) : 0xFFFFFFFFu;
            bool match = (orig_added == verify_cnt);
            if (match && verify_cnt > 0u) {
                void* const* qdata = *reinterpret_cast<void* const* const*>(prov + 0x850 + 0x08);
                for (uint32_t k = 0; k < verify_cnt; ++k) {
                    if (!qdata || qdata[before_sz + static_cast<int32_t>(k)] != verify_buf[k]) {
                        match = false;
                        break;
                    }
                }
            }
            RecordTrigVerify("DailyProvTbb1", prov_void, match, true);
        }
    }
}

// ============================================================================
// Country MTTH K-SWI (CCountry::CheckRandomEvents, +0x03CE5B0)
// Flattens the 3 sorted buckets in ev_mgr (+0x78/+0x84/+0xB8, +0x90/+0x9C/+0xBC,
// +0xA8/+0xB4) preserving 100% exact iteration order, active slice ranges,
// fire_only_once hash-bucket checks, stateless RNG parity, and ctry+0x9950 queue.
// ============================================================================
constexpr uint32_t kMaxCtryMtthEvents = 8192u;
constexpr uint32_t kMaxCtryMtthWords  = kMaxCtryMtthEvents / 64u;

struct CtryEvRef {
    void*    ev;
    int32_t  ev_idx;
    uint32_t pad;
};
static_assert(sizeof(CtryEvRef) == 16u, "CtryEvRef must be 16 bytes");

struct CtryMtthEntry {
    void*    ev = nullptr;
    int32_t  ev_idx = 0;
    int32_t  min_year = -1000000;
    int32_t  max_year =  1000000;
    int32_t  min_cities = 0;
    int32_t  min_adm = -1;
    int32_t  min_dip = -1;
    int32_t  min_mil = -1;
    int32_t  min_tech[3] = {-1, -1, -1};
    uint64_t inst_or_mask = 0;
    uint16_t req_cflag_id = 0xFFFFu;
    uint16_t forb_cflag_id = 0xFFFFu;
    uint16_t req_gflag_id = 0xFFFFu;
    uint16_t forb_gflag_id = 0xFFFFu;
    uint8_t  has_mtth_mods = 0;
    uint8_t  has_a60 = 0;
    uint8_t  fire_only_once = 0;
    uint8_t  req_any_owned_prov = 0;
    int8_t   req_female = -1;
    int8_t   req_consort = -1;
    int8_t   req_is_eoc = -1;
    int8_t   req_rev_target = -1;
    uint8_t  atom_req_cflag = 0xFFu;
    uint8_t  atom_forb_cflag = 0xFFu;
    uint8_t  atom_req_gflag = 0xFFu;
    uint8_t  atom_forb_gflag = 0xFFu;
    uint64_t tier0_atom_mask = 0ULL;
};

struct CtryMtthIndex {
    const CtryEvRef* arr1 = nullptr;
    const CtryEvRef* arr2 = nullptr;
    const CtryEvRef* arr3 = nullptr;
    uint32_t         tot1 = 0;
    uint32_t         tot2 = 0;
    uint32_t         tot3 = 0;
    uint32_t         n = 0;
    uint32_t         w = 0;
    int32_t          max_inst_id = -1;
    uint64_t         built_session = 0;
    std::vector<CtryMtthEntry> entries;

    std::vector<uint64_t> mask_valid;
    std::vector<uint64_t> mask_any_tag;
    std::vector<uint64_t> mask_subj_0;
    std::vector<uint64_t> mask_subj_1;
    std::vector<uint64_t> mask_ai_0;
    std::vector<uint64_t> mask_ai_1;
    std::vector<uint64_t> mask_war_0;
    std::vector<uint64_t> mask_war_1;
    std::vector<uint64_t> mask_any_st;
    std::vector<uint64_t> mask_any_gov;
    std::vector<uint64_t> mask_no_reform;
    std::vector<uint64_t> mask_any_relig;
    std::vector<uint64_t> mask_any_rg;
    std::vector<uint64_t> mask_any_cult;
    std::vector<uint64_t> mask_any_cg;
    std::vector<uint64_t> mask_no_cmod;
    std::vector<uint64_t> mask_no_mis;
    std::vector<uint64_t> mask_any_age;

    std::unordered_map<int32_t, std::vector<uint64_t>>   tag_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> st_masks;
    std::unordered_map<int32_t, std::vector<uint64_t>>   gov_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> ref_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> relig_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> rg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cult_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cg_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> cmod_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> mis_masks;
    std::unordered_map<uintptr_t, std::vector<uint64_t>> age_masks;
    Tier0FlagAtomMap tier0_flag_map{};
};

std::atomic<CtryMtthIndex*> g_cmtth_idx_ptr{nullptr};
SRWLOCK                     g_cmtth_idx_lock = SRWLOCK_INIT;
std::vector<CtryMtthIndex*> g_cmtth_retired;

__forceinline uint64_t ActiveRangeWordMask(uint32_t word_lo, uint32_t r_beg, uint32_t r_end) noexcept {
    if (r_end <= word_lo || r_beg >= word_lo + 64u || r_beg >= r_end) return 0ULL;
    const uint32_t a = (r_beg > word_lo) ? (r_beg - word_lo) : 0u;
    const uint32_t b = (r_end < word_lo + 64u) ? (r_end - word_lo) : 64u;
    const uint32_t len = b - a;
    if (len >= 64u) return ~0ULL;
    return ((1ULL << len) - 1ULL) << a;
}

__forceinline bool HasEventFiredFast(uintptr_t gs, const void* ev_void) noexcept {
    const uint32_t nbuckets = *reinterpret_cast<const uint32_t*>(gs + 0x1E74);
    if (nbuckets == 0u) return false;
    const auto* buckets = *reinterpret_cast<const uintptr_t* const*>(gs + 0x1E78);
    if (!buckets) return false;
    const auto* ev = reinterpret_cast<const uint8_t*>(ev_void);
    const uint32_t id_lo = *reinterpret_cast<const uint32_t*>(ev + 0x10);
    const uint32_t id_hi = *reinterpret_cast<const uint32_t*>(ev + 0x14);
    const uint32_t h = ((id_lo << 16) + id_hi) % nbuckets;
    uintptr_t node = buckets[h];
    while (node) {
        const auto* item = *reinterpret_cast<const uint8_t* const*>(node);
        if (item) {
            const uint64_t iid = *reinterpret_cast<const uint64_t*>(item + 0x10);
            if (static_cast<uint32_t>(iid >> 32) == id_hi && static_cast<uint32_t>(iid) == id_lo) {
                return item == ev;
            }
        }
        node = *reinterpret_cast<const uintptr_t*>(node + 8);
    }
    return false;
}

__forceinline void QueueCtryMtthEvent(uint8_t* ctry, void* ev_void) {
    uint8_t* qarr = ctry + 0x9950;
    int32_t sz = *reinterpret_cast<int32_t*>(qarr + 0x14);
    const int32_t new_sz = sz + 1;
    const int32_t cap = *reinterpret_cast<int32_t*>(qarr + 0x10);
    if (new_sz > cap) {
        int32_t new_cap = cap + cap;
        if (new_sz > new_cap) new_cap = new_sz;
        void* new_mem = g_fn_op_new_arr(static_cast<size_t>(new_cap) * sizeof(void*));
        g_fn_carray_realloc(qarr, new_mem, new_cap);
        sz = *reinterpret_cast<int32_t*>(qarr + 0x14);
    }
    void** data = *reinterpret_cast<void***>(qarr + 0x08);
    data[sz] = ev_void;
    *reinterpret_cast<int32_t*>(qarr + 0x14) = new_sz;
}

static CtryMtthIndex* EnsureCtryMtthIndex(const CtryEvRef* arr1, uint32_t tot1,
                                          const CtryEvRef* arr2, uint32_t tot2,
                                          const CtryEvRef* arr3, uint32_t tot3,
                                          void* live_scope) {
    const uint32_t n = tot1 + tot2 + tot3;
    if (n == 0u || n > kMaxCtryMtthEvents) return nullptr;
    if ((tot1 > 0u && !arr1) || (tot2 > 0u && !arr2) || (tot3 > 0u && !arr3)) return nullptr;

    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    CtryMtthIndex* cur = g_cmtth_idx_ptr.load(std::memory_order_acquire);
    if (cur && cur->arr1 == arr1 && cur->tot1 == tot1 &&
        cur->arr2 == arr2 && cur->tot2 == tot2 &&
        cur->arr3 == arr3 && cur->tot3 == tot3 &&
        cur->built_session == cur_ses) {
        return cur;
    }

    AcquireSRWLockExclusive(&g_cmtth_idx_lock);
    cur = g_cmtth_idx_ptr.load(std::memory_order_acquire);
    if (cur && cur->arr1 == arr1 && cur->tot1 == tot1 &&
        cur->arr2 == arr2 && cur->tot2 == tot2 &&
        cur->arr3 == arr3 && cur->tot3 == tot3 &&
        cur->built_session == cur_ses) {
        ReleaseSRWLockExclusive(&g_cmtth_idx_lock);
        return cur;
    }

    auto* idx = new CtryMtthIndex();
    const uint32_t W = (n + 63u) >> 6;
    idx->arr1 = arr1; idx->tot1 = tot1;
    idx->arr2 = arr2; idx->tot2 = tot2;
    idx->arr3 = arr3; idx->tot3 = tot3;
    idx->n = n;
    idx->w = W;
    idx->max_inst_id = -1;
    idx->built_session = cur_ses;
    idx->entries.assign(n, CtryMtthEntry{});

    auto zv = [W](std::vector<uint64_t>& v) { v.assign(W, 0ULL); };
    zv(idx->mask_valid);
    zv(idx->mask_any_tag);
    zv(idx->mask_subj_0);
    zv(idx->mask_subj_1);
    zv(idx->mask_ai_0);
    zv(idx->mask_ai_1);
    zv(idx->mask_war_0);
    zv(idx->mask_war_1);
    zv(idx->mask_any_st);
    zv(idx->mask_any_gov);
    zv(idx->mask_no_reform);
    zv(idx->mask_any_relig);
    zv(idx->mask_any_rg);
    zv(idx->mask_any_cult);
    zv(idx->mask_any_cg);
    zv(idx->mask_no_cmod);
    zv(idx->mask_no_mis);
    zv(idx->mask_any_age);

    std::unordered_map<uintptr_t, uint32_t> unindexed_vtbls;
    uint32_t valid_cnt = 0, mtth_mod_stat = 0, c_tag = 0, c_ref = 0, c_rel = 0, c_age = 0;

    auto index_one = [&](uint32_t flat_i, const CtryEvRef& ref) {
        CtryMtthEntry& e = idx->entries[flat_i];
        e.ev = ref.ev;
        e.ev_idx = ref.ev_idx;
        if (!ref.ev) return;
        auto* ev = reinterpret_cast<uint8_t*>(ref.ev);

        const int64_t opt_cnt = (*reinterpret_cast<const int64_t*>(ev + 0x798) -
                                 *reinterpret_cast<const int64_t*>(ev + 0x790)) >> 3;
        if (static_cast<int32_t>(opt_cnt) == 0) return;

        const uint16_t dlc_mask = ComputeEventDlcMask(ev);
        if (dlc_mask != 0u && !CheckEventDlcMaskExact(dlc_mask)) return;

        const int64_t raw_m = (*reinterpret_cast<const int64_t*>(ev + 0x7C8) -
                               *reinterpret_cast<const int64_t*>(ev + 0x7C0)) >> 4;
        const int32_t m_cnt = static_cast<int32_t>(static_cast<uint64_t>(raw_m) * 0xEEEEEEEEEEEEEEEFULL);
        e.has_mtth_mods  = (m_cnt != 0) ? 1u : 0u;
        e.has_a60        = (ev[0xA60] != 0u) ? 1u : 0u;
        e.fire_only_once = (ev[0xA5F] != 0u) ? 1u : 0u;
        if (e.has_mtth_mods) ++mtth_mod_stat;

        GovNameExtractAcc acc{};
        const int32_t tcnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
        if (tcnt > 0) {
            ExtractGovNameConjunction(ev + 0x40, true, 0, live_scope, acc, unindexed_vtbls);
            if (acc.perm_false) return;
        }

        e.min_year           = acc.min_year;
        e.max_year           = acc.max_year;
        e.min_cities         = acc.min_cities;
        e.min_adm            = acc.min_adm;
        e.min_dip            = acc.min_dip;
        e.min_mil            = acc.min_mil;
        e.min_tech[0]        = acc.min_tech[0];
        e.min_tech[1]        = acc.min_tech[1];
        e.min_tech[2]        = acc.min_tech[2];
        e.inst_or_mask       = acc.inst_or_mask;
        e.req_cflag_id       = acc.req_cflag_id;
        e.forb_cflag_id      = acc.forb_cflag_id;
        e.req_gflag_id       = acc.req_gflag_id;
        e.forb_gflag_id      = acc.forb_gflag_id;
        e.req_any_owned_prov = acc.req_any_owned_prov ? 1u : 0u;
        e.req_female         = acc.req_female;
        e.req_consort        = acc.req_consort;
        e.req_is_eoc         = acc.req_is_eoc;
        e.req_rev_target     = acc.req_rev_target;

        if (acc.inst_or_mask != 0ULL) {
            unsigned long hi = 0;
            _BitScanReverse64(&hi, acc.inst_or_mask);
            if (static_cast<int32_t>(hi) > idx->max_inst_id) idx->max_inst_id = static_cast<int32_t>(hi);
        }

        ++valid_cnt;
        SetBit64(idx->mask_valid, flat_i);

        IndexMaskKeys(acc.has_tag_req,   acc.tag_cids,   W, flat_i, idx->tag_masks,   idx->mask_any_tag, &c_tag);
        if (acc.req_subj   != 1) SetBit64(idx->mask_subj_0, flat_i);
        if (acc.req_subj   != 0) SetBit64(idx->mask_subj_1, flat_i);
        if (acc.req_ai     != 1) SetBit64(idx->mask_ai_0, flat_i);
        if (acc.req_ai     != 0) SetBit64(idx->mask_ai_1, flat_i);
        if (acc.req_at_war != 1) SetBit64(idx->mask_war_0, flat_i);
        if (acc.req_at_war != 0) SetBit64(idx->mask_war_1, flat_i);
        IndexMaskKeys(acc.has_st_req,    acc.st_ptrs,    W, flat_i, idx->st_masks,    idx->mask_any_st);
        IndexMaskKeys(acc.has_gov_req,   acc.gov_cats,   W, flat_i, idx->gov_masks,   idx->mask_any_gov);
        IndexMaskKeys(acc.has_ref_req,   acc.ref_ptrs,   W, flat_i, idx->ref_masks,   idx->mask_no_reform, &c_ref);
        IndexMaskKeys(acc.has_relig_req, acc.relig_ptrs, W, flat_i, idx->relig_masks, idx->mask_any_relig, &c_rel);
        IndexMaskKeys(acc.has_rg_req,    acc.rg_ptrs,    W, flat_i, idx->rg_masks,    idx->mask_any_rg);
        IndexMaskKeys(acc.has_cult_req,  acc.cult_ptrs,  W, flat_i, idx->cult_masks,  idx->mask_any_cult);
        IndexMaskKeys(acc.has_cg_req,    acc.cg_ptrs,    W, flat_i, idx->cg_masks,    idx->mask_any_cg);
        IndexMaskKeys(acc.has_cmod_req,  acc.cmod_ptrs,  W, flat_i, idx->cmod_masks,  idx->mask_no_cmod);
        IndexMaskKeys(acc.has_mis_req,   acc.mis_ptrs,   W, flat_i, idx->mis_masks,   idx->mask_no_mis);
        IndexMaskKeys(acc.has_age_req,   acc.age_ptrs,   W, flat_i, idx->age_masks,   idx->mask_any_age, &c_age);
    };

    for (uint32_t i = 0; i < tot1; ++i) index_one(i, arr1[i]);
    for (uint32_t i = 0; i < tot2; ++i) index_one(tot1 + i, arr2[i]);
    for (uint32_t i = 0; i < tot3; ++i) index_one(tot1 + tot2 + i, arr3[i]);

    {
        std::vector<uint32_t> flag_keys;
        flag_keys.reserve(valid_cnt * 2u);
        for (uint32_t i = 0; i < n; ++i) {
            if ((idx->mask_valid[i >> 6] & (1ULL << (i & 63u))) == 0ULL) continue;
            const CtryMtthEntry& e = idx->entries[i];
            if (e.req_cflag_id != 0xFFFFu)  flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindReqCFlag, e.req_cflag_id));
            if (e.forb_cflag_id != 0xFFFFu) flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindForbCFlag, e.forb_cflag_id));
            if (e.req_gflag_id != 0xFFFFu)  flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id));
            if (e.forb_gflag_id != 0xFFFFu) flag_keys.push_back(Tier0FlagAtomMap::PackKey(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id));
        }
        BuildTier0FlagAtomMap(flag_keys, idx->tier0_flag_map);
        for (uint32_t i = 0; i < n; ++i) {
            if ((idx->mask_valid[i >> 6] & (1ULL << (i & 63u))) == 0ULL) continue;
            CtryMtthEntry& e = idx->entries[i];
            uint64_t m = 0ULL;
            auto bind_atom = [&](uint8_t kind, uint16_t fid, uint8_t& out_aid) {
                if (fid == 0xFFFFu) return;
                const uint8_t aid = idx->tier0_flag_map.Find(kind, fid);
                out_aid = aid;
                if (aid < 64u) m |= (1ULL << aid);
            };
            bind_atom(EventSweepTier0Pruner::kKindReqCFlag,  e.req_cflag_id,  e.atom_req_cflag);
            bind_atom(EventSweepTier0Pruner::kKindForbCFlag, e.forb_cflag_id, e.atom_forb_cflag);
            bind_atom(EventSweepTier0Pruner::kKindReqGFlag,  e.req_gflag_id,  e.atom_req_gflag);
            bind_atom(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id, e.atom_forb_gflag);
            e.tier0_atom_mask = m;
        }
    }

    if (cur) g_cmtth_retired.push_back(cur);
    g_cmtth_idx_ptr.store(idx, std::memory_order_release);
    ReleaseSRWLockExclusive(&g_cmtth_idx_lock);

    if (g_cfg.log_bench) {
        char buf[320];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [CtryMTTH K-SWI] N=%u (%u+%u+%u, valid=%u, with_mtth_mods=%u, tag=%u, ref=%u, rel=%u, age=%u)",
                    n, tot1, tot2, tot3, valid_cnt, mtth_mod_stat, c_tag, c_ref, c_rel, c_age);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
    return idx;
}

void __fastcall DetourCountryCheckRandomEvents(void* ctry_void, const int32_t* rand_table) {
    if (!ctry_void || !rand_table || !g_pmtth_pulse_ptr || !g_fn_get_event_mgr ||
        !g_fn_calc_mtth_chance || !g_fn_op_new_arr || !g_fn_carray_realloc ||
        !g_fn_get_date_year || !g_fn_get_date_doy ||
        t_force_native_trig || !g_cfg.fast_ctry_mtth || !g_cfg.fast_event_triggers || g_cfg.verify_mode ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }

    auto* ctry = reinterpret_cast<uint8_t*>(ctry_void);
    if (ctry[0x27] == 0u) return;
    const int32_t owned_cnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344);
    if (owned_cnt == 0 && ctry[0x26] != 7u) return;

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }
    const auto* gsb = reinterpret_cast<const uint8_t*>(gs);
    if (gsb[0x7484] == 0u || gsb[0x7483] != 0u) return;

    const uint8_t pulse = *g_pmtth_pulse_ptr;
    if (pulse == 0u) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }

    const int32_t yr = g_fn_get_date_year(reinterpret_cast<const void*>(gs + 0x1DD0));
    const int32_t doy = g_fn_get_date_doy(reinterpret_cast<const void*>(gs + 0x1DD0));
    const int32_t this_cid = static_cast<int32_t>(*reinterpret_cast<const int16_t*>(ctry + 0x24));
    const int32_t rem = (yr * 365 + doy + this_cid) % static_cast<int32_t>(pulse);
    if (static_cast<uint8_t>(rem) != 0u) return;

    void* ev_mgr_void = g_fn_get_event_mgr();
    if (!ev_mgr_void) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }
    const auto* evm = reinterpret_cast<const uint8_t*>(ev_mgr_void);
    const auto* arr1 = *reinterpret_cast<const CtryEvRef* const*>(evm + 0x78);
    const auto* arr2 = *reinterpret_cast<const CtryEvRef* const*>(evm + 0x90);
    const auto* arr3 = *reinterpret_cast<const CtryEvRef* const*>(evm + 0xA8);
    const int32_t tot1_i = *reinterpret_cast<const int32_t*>(evm + 0x84);
    const int32_t tot2_i = *reinterpret_cast<const int32_t*>(evm + 0x9C);
    const int32_t tot3_i = *reinterpret_cast<const int32_t*>(evm + 0xB4);
    const int32_t cnt1_i = *reinterpret_cast<const int32_t*>(evm + 0xB8);
    const int32_t cnt2_i = *reinterpret_cast<const int32_t*>(evm + 0xBC);
    const int32_t cnt3_i = tot3_i;

    if (tot1_i < 0 || tot2_i < 0 || tot3_i < 0 ||
        cnt1_i < 0 || cnt1_i > tot1_i ||
        cnt2_i < 0 || cnt2_i > tot2_i ||
        cnt3_i < 0 || cnt3_i > tot3_i) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }
    if (cnt1_i == 0 && cnt2_i == 0 && cnt3_i == 0) return;

    const uint32_t tot1 = static_cast<uint32_t>(tot1_i);
    const uint32_t tot2 = static_cast<uint32_t>(tot2_i);
    const uint32_t tot3 = static_cast<uint32_t>(tot3_i);
    if (tot1 + tot2 + tot3 > kMaxCtryMtthEvents) {
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }

    const uint64_t tag = *reinterpret_cast<const uint64_t*>(ctry + 0x20);
    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, tag);

    CtryMtthIndex* idx = EnsureCtryMtthIndex(arr1, tot1, arr2, tot2, arr3, tot3, sc);
    if (!idx) {
        if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        return;
    }

    HOT_INC(g_cmtth_pulse_calls);

    const bool is_subj   = (ctry[0x18F7] != 0u);
    const bool is_at_war = (ctry[0x289B] != 0u);
    bool ai_known = false;
    bool is_ai    = false;
    {
        const uintptr_t abeg = *reinterpret_cast<const uintptr_t*>(gs + 0x1D48);
        const uintptr_t aend = *reinterpret_cast<const uintptr_t*>(gs + 0x1D50);
        const int32_t acnt = (abeg && aend >= abeg) ? static_cast<int32_t>((aend - abeg) >> 2) : 0;
        if (acnt > 0 && this_cid >= 0 && this_cid < acnt) {
            ai_known = true;
            is_ai = (*reinterpret_cast<const int32_t*>(abeg + static_cast<int64_t>(this_cid) * 4) == 0);
        }
    }

    const uintptr_t subj_type = (is_subj && !idx->st_masks.empty())
        ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(ctry_void)) : 0;
    bool gov_ok = false;
    int32_t my_gov_cat = -1;
    if (!idx->gov_masks.empty()) {
        void* cg = g_fn_get_country_gov(ctry_void);
        if (cg) {
            gov_ok = true;
            my_gov_cat = g_fn_get_gov_cat(cg);
        }
    }
    const uintptr_t my_relig = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228);
    const uintptr_t my_rg    = my_relig ? *reinterpret_cast<const uintptr_t*>(my_relig + 0x88) : 0;
    const uintptr_t my_cult  = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30);
    const uintptr_t my_cg    = my_cult  ? *reinterpret_cast<const uintptr_t*>(my_cult + 0xD8) : 0;
    const uintptr_t cur_age  = *reinterpret_cast<const uintptr_t*>(gs + 0x2420);

    const uint64_t* ref_bits[32];
    uint32_t nref_hit = 0;
    bool ref_overflow = false;
    if (!idx->ref_masks.empty()) {
        ref_overflow = !ForEachCountryReform(ctry, [&](uintptr_t rp) {
            if (const uint64_t* rb = FindMaskPtr(idx->ref_masks, rp)) ref_bits[nref_hit++] = rb;
            return true;
        });
    }

    const uint64_t* cmod_bits[64];
    uint32_t ncmod_hit = 0;
    bool cmod_overflow = false;
    if (!idx->cmod_masks.empty()) {
        if (!ForEachCountryMod(ctry, [&](uintptr_t md, bool) {
                if (const uint64_t* cb = FindMaskPtr(idx->cmod_masks, md)) {
                    if (ncmod_hit < 64u) cmod_bits[ncmod_hit++] = cb;
                    else { cmod_overflow = true; return false; }
                }
                return true;
            }, true, true, 64u)) {
            cmod_overflow = true;
        }
    }

    const uint64_t* mis_bits[64];
    uint32_t nmis_hit = 0;
    bool mis_overflow = false;
    if (!idx->mis_masks.empty()) {
        if (!ForEachCountryMission(ctry, [&](uintptr_t mp) {
                if (const uint64_t* mb = FindMaskPtr(idx->mis_masks, mp)) {
                    if (nmis_hit < 64u) mis_bits[nmis_hit++] = mb;
                    else { mis_overflow = true; return false; }
                }
                return true;
            })) {
            mis_overflow = true;
        }
    }

    const uint64_t* tag_bits  = FindMaskI32(idx->tag_masks, this_cid);
    const uint64_t* gov_bits  = gov_ok ? FindMaskI32(idx->gov_masks, my_gov_cat) : nullptr;
    const uint64_t* st_bits   = is_subj ? FindMaskPtr(idx->st_masks, subj_type) : nullptr;
    const uint64_t* rel_bits  = FindMaskPtr(idx->relig_masks, my_relig);
    const uint64_t* rg_bits   = FindMaskPtr(idx->rg_masks, my_rg);
    const uint64_t* cult_bits = FindMaskPtr(idx->cult_masks, my_cult);
    const uint64_t* cg_bits   = FindMaskPtr(idx->cg_masks, my_cg);
    const uint64_t* age_bits  = FindMaskPtr(idx->age_masks, cur_age);

    const uint32_t W = idx->w;
    const uint32_t r1_end = static_cast<uint32_t>(cnt1_i);
    const uint32_t r2_beg = idx->tot1;
    const uint32_t r2_end = r2_beg + static_cast<uint32_t>(cnt2_i);
    const uint32_t r3_beg = idx->tot1 + idx->tot2;
    const uint32_t r3_end = r3_beg + static_cast<uint32_t>(cnt3_i);

    uint64_t cand_words[kMaxCtryMtthWords];
    for (uint32_t w = 0; w < W; ++w) {
        const uint32_t wlo = w << 6;
        const uint64_t active_w =
            ActiveRangeWordMask(wlo, 0u, r1_end) |
            ActiveRangeWordMask(wlo, r2_beg, r2_end) |
            ActiveRangeWordMask(wlo, r3_beg, r3_end);
        uint64_t bits = idx->mask_valid[w] & active_w;
        if (!bits) { cand_words[w] = 0ULL; continue; }

        bits &= (is_subj ? idx->mask_subj_1[w] : idx->mask_subj_0[w]);
        if (!bits) { cand_words[w] = 0ULL; continue; }
        if (ai_known) {
            bits &= (is_ai ? idx->mask_ai_1[w] : idx->mask_ai_0[w]);
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        bits &= (is_at_war ? idx->mask_war_1[w] : idx->mask_war_0[w]);
        if (!bits) { cand_words[w] = 0ULL; continue; }

        {
            uint64_t tb = idx->mask_any_tag[w];
            if (tag_bits) tb |= tag_bits[w];
            bits &= tb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (gov_ok && !idx->gov_masks.empty()) {
            uint64_t gb = idx->mask_any_gov[w];
            if (gov_bits) gb |= gov_bits[w];
            bits &= gb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (cur_age && !idx->age_masks.empty()) {
            uint64_t ab = idx->mask_any_age[w];
            if (age_bits) ab |= age_bits[w];
            bits &= ab;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!ref_overflow && !idx->ref_masks.empty()) {
            uint64_t rf = idx->mask_no_reform[w];
            for (uint32_t r = 0; r < nref_hit; ++r) rf |= ref_bits[r][w];
            bits &= rf;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!cmod_overflow && !idx->cmod_masks.empty()) {
            uint64_t cm = idx->mask_no_cmod[w];
            for (uint32_t r = 0; r < ncmod_hit; ++r) cm |= cmod_bits[r][w];
            bits &= cm;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!mis_overflow && !idx->mis_masks.empty()) {
            uint64_t ms = idx->mask_no_mis[w];
            for (uint32_t r = 0; r < nmis_hit; ++r) ms |= mis_bits[r][w];
            bits &= ms;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!idx->relig_masks.empty()) {
            uint64_t rb = idx->mask_any_relig[w];
            if (rel_bits) rb |= rel_bits[w];
            bits &= rb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!idx->rg_masks.empty()) {
            uint64_t rgb = idx->mask_any_rg[w];
            if (rg_bits) rgb |= rg_bits[w];
            bits &= rgb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!idx->cult_masks.empty()) {
            uint64_t cb = idx->mask_any_cult[w];
            if (cult_bits) cb |= cult_bits[w];
            bits &= cb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (!idx->cg_masks.empty()) {
            uint64_t cgb = idx->mask_any_cg[w];
            if (cg_bits) cgb |= cg_bits[w];
            bits &= cgb;
            if (!bits) { cand_words[w] = 0ULL; continue; }
        }
        if (is_subj && !idx->st_masks.empty()) {
            uint64_t sb = idx->mask_any_st[w];
            if (st_bits) sb |= st_bits[w];
            bits &= sb;
        }
        cand_words[w] = bits;
    }

    const int32_t cur_year = yr;
    const uint16_t* gf_beg = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
    const uint16_t* gf_end = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
    bool inst_valid = false;
    const uint64_t my_inst_mask = ReadCountryInstMask(ctry, idx->max_inst_id, inst_valid);
    const uint8_t* ruler = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1280);
    const int32_t my_adm = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x48) : 999;
    const int32_t my_dip = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x4C) : 999;
    const int32_t my_mil = ruler ? *reinterpret_cast<const int32_t*>(ruler + 0x50) : 999;
    const int8_t  my_fem = ruler ? (ruler[0x74] ? 1 : 0) : -1;
    const int8_t  my_con = ruler ? (*reinterpret_cast<const uintptr_t*>(ruler + 0x78) ? 1 : 0) : -1;
    const uint8_t* tech_obj = *reinterpret_cast<const uint8_t* const*>(ctry + 0x2440);
    const int32_t* tech_arr = tech_obj ? *reinterpret_cast<const int32_t* const*>(tech_obj + 0x128) : nullptr;
    const int32_t my_t0 = tech_arr ? tech_arr[0] : 999;
    const int32_t my_t1 = tech_arr ? tech_arr[1] : 999;
    const int32_t my_t2 = tech_arr ? tech_arr[2] : 999;
    const int32_t my_cities = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8);
    const uint64_t eoc_tag = *reinterpret_cast<const uint64_t*>(gs + 0x1B50);
    const uint64_t rev_tag = *reinterpret_cast<const uint64_t*>(gs + 0x15E0);
    const int8_t  my_eoc = ((eoc_tag >> 56) != 0ULL && static_cast<int16_t>(eoc_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;
    const int8_t  my_rev = ((rev_tag >> 56) != 0ULL && static_cast<int16_t>(rev_tag >> 32) == static_cast<int16_t>(this_cid)) ? 1 : 0;

    const bool verifying = (g_cfg.verify_rk && t_in_trig_verify == 0);
    void* verify_buf[64];
    uint32_t verify_cnt = 0;
    bool verify_overflow = false;

    const CtryMtthEntry* entries = idx->entries.data();
    const uint32_t n = idx->n;
    bool has_a60 = false;
    EventSweepTier0Pruner sweep_pruner{};
    sweep_pruner.Reset(&idx->tier0_flag_map, static_cast<int16_t>(this_cid), true, -1, false);

    for (uint32_t w = 0; w < W; ++w) {
        uint64_t bits = cand_words[w];
        while (bits) {
            unsigned long bidx = 0;
            _BitScanForward64(&bidx, bits);
            bits &= (bits - 1ULL);
            const uint32_t flat_i = (w << 6) + static_cast<uint32_t>(bidx);
            if (flat_i >= n) break;

            const CtryMtthEntry& e = entries[flat_i];
            if (has_a60 && e.has_a60) continue;
            if (e.fire_only_once && HasEventFiredFast(gs, e.ev)) continue;
            if (sweep_pruner.IsPrunedMask(e.tier0_atom_mask)) {
                if (g_cfg.log_bench) g_kswi_tier0_skips.fetch_add(1u, std::memory_order_relaxed);
                continue;
            }

            if (cur_year < e.min_year || cur_year > e.max_year) continue;
            if (e.req_any_owned_prov && owned_cnt <= 0) continue;
            if (e.min_cities > 0 && my_cities < e.min_cities) continue;
            if (e.req_is_eoc != -1 && my_eoc != e.req_is_eoc) continue;
            if (e.req_rev_target != -1 && my_rev != e.req_rev_target) continue;
            if (e.inst_or_mask != 0ULL && inst_valid && (my_inst_mask & e.inst_or_mask) == 0ULL) continue;
            if (e.min_adm > 0 && my_adm < e.min_adm) continue;
            if (e.min_dip > 0 && my_dip < e.min_dip) continue;
            if (e.min_mil > 0 && my_mil < e.min_mil) continue;
            if (e.min_tech[0] > 0 && my_t0 < e.min_tech[0]) continue;
            if (e.min_tech[1] > 0 && my_t1 < e.min_tech[1]) continue;
            if (e.min_tech[2] > 0 && my_t2 < e.min_tech[2]) continue;
            if (e.req_female != -1 && my_fem != -1 && my_fem != e.req_female) continue;
            if (e.req_consort != -1 && my_con != -1 && my_con != e.req_consort) continue;
            if (e.req_cflag_id != 0xFFFFu) {
                if (e.atom_req_cflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindReqCFlag, e.req_cflag_id)) {
                    continue;
                }
                if (!CheckCountryFlagSimd(static_cast<int16_t>(this_cid), e.req_cflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindReqCFlag, e.req_cflag_id, e.atom_req_cflag);
                    continue;
                }
            }
            if (e.forb_cflag_id != 0xFFFFu) {
                if (e.atom_forb_cflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindForbCFlag, e.forb_cflag_id)) {
                    continue;
                }
                if (CheckCountryFlagSimd(static_cast<int16_t>(this_cid), e.forb_cflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindForbCFlag, e.forb_cflag_id, e.atom_forb_cflag);
                    continue;
                }
            }
            if (e.req_gflag_id != 0xFFFFu) {
                if (e.atom_req_gflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id)) {
                    continue;
                }
                if (!gf_beg || !SimdScanU16Array(gf_beg, gf_end, e.req_gflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindReqGFlag, e.req_gflag_id, e.atom_req_gflag);
                    continue;
                }
            }
            if (e.forb_gflag_id != 0xFFFFu) {
                if (e.atom_forb_gflag == 0xFFu && sweep_pruner.IsExtraFailed(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id)) {
                    continue;
                }
                if (gf_beg && SimdScanU16Array(gf_beg, gf_end, e.forb_gflag_id)) {
                    sweep_pruner.RecordFailedFlag(EventSweepTier0Pruner::kKindForbGFlag, e.forb_gflag_id, e.atom_forb_gflag);
                    continue;
                }
            }

            HOT_INC(g_cmtth_cands_eval);
            const int32_t ridx = (e.ev_idx + 0xCD81 + this_cid) % 1000;
            const int32_t roll = (ridx >= 0 && ridx < 1000) ? (rand_table[ridx] % 1000000) : 0;

            bool fired = false;
            if (!e.has_mtth_mods) {
                const int32_t chance = g_fn_calc_mtth_chance(e.ev, sc, pulse);
                if (roll < chance) {
                    bool unused_f = false;
                    if (EvalEventCanTriggerFast(e.ev, sc, 0, 0, unused_f, &sweep_pruner)) {
                        fired = true;
                    }
                }
            } else {
                bool unused_f = false;
                if (EvalEventCanTriggerFast(e.ev, sc, 0, 0, unused_f, &sweep_pruner)) {
                    const int32_t chance = g_fn_calc_mtth_chance(e.ev, sc, pulse);
                    if (roll < chance) {
                        fired = true;
                    }
                }
            }

            if (fired) {
                sweep_pruner.Invalidate();
                if (e.has_a60) has_a60 = true;
                if (verifying) {
                    if (verify_cnt < 64u) verify_buf[verify_cnt++] = e.ev;
                    else verify_overflow = true;
                } else {
                    QueueCtryMtthEvent(ctry, e.ev);
                    HOT_INC(g_cmtth_queued);
                }
            }
        }
    }

    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);

    if (verifying) {
        ++t_in_trig_verify;
        const int32_t before_sz = *reinterpret_cast<const int32_t*>(ctry + 0x9950 + 0x14);
        const bool prev_force = t_force_native_trig;
        t_force_native_trig = true;
        g_orig_ctry_check_rand_ev(ctry_void, rand_table);
        t_force_native_trig = prev_force;
        const int32_t after_sz = *reinterpret_cast<const int32_t*>(ctry + 0x9950 + 0x14);
        --t_in_trig_verify;

        if (!verify_overflow) {
            const uint32_t orig_added = (after_sz >= before_sz) ? static_cast<uint32_t>(after_sz - before_sz) : 0xFFFFFFFFu;
            bool match = (orig_added == verify_cnt);
            if (match && verify_cnt > 0u) {
                void* const* qdata = *reinterpret_cast<void* const* const*>(ctry + 0x9950 + 0x08);
                for (uint32_t k = 0; k < verify_cnt; ++k) {
                    if (!qdata || qdata[before_sz + static_cast<int32_t>(k)] != verify_buf[k]) {
                        match = false;
                        break;
                    }
                }
            }
            if (!match) g_cmtth_mismatches.fetch_add(1u, std::memory_order_relaxed);
            RecordTrigVerify("CtryMTTH", ctry_void, match, true);
        }
    }
}
