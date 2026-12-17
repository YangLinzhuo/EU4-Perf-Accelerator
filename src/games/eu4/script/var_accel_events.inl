static const struct { uint32_t off; const uintptr_t* global_rva; } kEventDlcPairs[11] = {
    {0xA64, &eu4::RVA_g_Dlc_A64}, {0xA62, &eu4::RVA_g_Dlc_A62}, {0xA63, &eu4::RVA_g_Dlc_A63}, {0xA65, &eu4::RVA_g_Dlc_A65},
    {0xA66, &eu4::RVA_g_Dlc_A66}, {0xA68, &eu4::RVA_g_Dlc_A68}, {0xA67, &eu4::RVA_g_Dlc_A67}, {0xA69, &eu4::RVA_g_Dlc_A69},
    {0xA6A, &eu4::RVA_g_Dlc_A6A}, {0xA6C, &eu4::RVA_g_Dlc_A6C}, {0xA6B, &eu4::RVA_g_Dlc_A6B},
};

uint16_t ComputeEventDlcMask(const uint8_t* ev) {
    uint16_t mask = 0;
    for (uint32_t i = 0; i < 11; ++i) {
        if (ev[kEventDlcPairs[i].off] != 0) {
            mask |= static_cast<uint16_t>(1u << i);
        }
    }
    return mask;
}

__forceinline bool CheckEventDlcMaskExact(uint16_t mask) {
    uint32_t m = mask;
    unsigned long bit = 0;
    while (_BitScanForward(&bit, m)) {
        m &= (m - 1);
        if (!g_fn_check_dlc(reinterpret_cast<const uint8_t*>(g_eu4_base + *kEventDlcPairs[bit].global_rva))) {
            return false;
        }
    }
    return true;
}

struct Tier0FlagAtomMap {
    static constexpr uint32_t kFixedAtoms  = 6u;
    static constexpr uint32_t kMaxDynAtoms = 58u;
    static constexpr uint32_t kHashSize    = 128u;
    static constexpr uint32_t kHashMask    = kHashSize - 1u;

    uint32_t keys[kHashSize]{};
    uint8_t  atom_ids[kHashSize]{};
    uint32_t count = 0u;

    static constexpr uint32_t PackKey(uint8_t kind, uint16_t fid) noexcept {
        return (static_cast<uint32_t>(kind) << 16) | static_cast<uint32_t>(fid);
    }

    static constexpr uint32_t HashKey(uint32_t key) noexcept {
        return ((key * 2654435761u) >> 25) & kHashMask;
    }

    void Clear() noexcept {
        std::memset(keys, 0, sizeof(keys));
        std::memset(atom_ids, 0xFF, sizeof(atom_ids));
        count = 0u;
    }

    uint8_t InsertKey(uint32_t key) noexcept {
        if (count >= kMaxDynAtoms || key == 0u) return 0xFFu;
        const uint32_t h = HashKey(key);
        for (uint32_t p = 0u; p < kHashSize; ++p) {
            const uint32_t slot = (h + p) & kHashMask;
            if (keys[slot] == key) return atom_ids[slot];
            if (keys[slot] == 0u) {
                const uint8_t aid = static_cast<uint8_t>(kFixedAtoms + count++);
                keys[slot] = key;
                atom_ids[slot] = aid;
                return aid;
            }
        }
        return 0xFFu;
    }

    __forceinline uint8_t Find(uint8_t kind, uint16_t fid) const noexcept {
        if (count == 0u || fid == 0xFFFFu || kind == 0u) return 0xFFu;
        const uint32_t key = PackKey(kind, fid);
        const uint32_t h = HashKey(key);
        for (uint32_t p = 0u; p < kHashSize; ++p) {
            const uint32_t slot = (h + p) & kHashMask;
            const uint32_t k = keys[slot];
            if (k == key) return atom_ids[slot];
            if (k == 0u) return 0xFFu;
        }
        return 0xFFu;
    }
};

static inline void BuildTier0FlagAtomMap(std::vector<uint32_t>& raw_keys, Tier0FlagAtomMap& out_map) {
    out_map.Clear();
    if (raw_keys.empty()) return;
    std::sort(raw_keys.begin(), raw_keys.end());
    struct KeyFreq {
        uint32_t key;
        uint32_t freq;
    };
    std::vector<KeyFreq> counts;
    counts.reserve(raw_keys.size());
    for (size_t i = 0u; i < raw_keys.size(); ) {
        size_t j = i + 1u;
        while (j < raw_keys.size() && raw_keys[j] == raw_keys[i]) ++j;
        counts.push_back(KeyFreq{raw_keys[i], static_cast<uint32_t>(j - i)});
        i = j;
    }
    std::sort(counts.begin(), counts.end(), [](const KeyFreq& a, const KeyFreq& b) noexcept {
        if (a.freq != b.freq) return a.freq > b.freq;
        return a.key < b.key;
    });
    const size_t lim = (counts.size() < Tier0FlagAtomMap::kMaxDynAtoms) ? counts.size() : Tier0FlagAtomMap::kMaxDynAtoms;
    for (size_t i = 0u; i < lim; ++i) {
        (void)out_map.InsertKey(counts[i].key);
    }
}

struct EventSweepTier0Pruner {
    static constexpr uint32_t kAtomAiTrue    = 0u;
    static constexpr uint32_t kAtomAiFalse   = 1u;
    static constexpr uint32_t kAtomWarTrue   = 2u;
    static constexpr uint32_t kAtomWarFalse  = 3u;
    static constexpr uint32_t kAtomSubjTrue  = 4u;
    static constexpr uint32_t kAtomSubjFalse = 5u;

    static constexpr uint8_t kKindReqGFlag    = 1u;
    static constexpr uint8_t kKindForbGFlag   = 2u;
    static constexpr uint8_t kKindReqCFlag    = 3u;
    static constexpr uint8_t kKindForbCFlag   = 4u;
    static constexpr uint8_t kKindReqPFlag    = 5u;
    static constexpr uint8_t kKindForbPFlag   = 6u;
    static constexpr uint8_t kKindOwnReqCFlag = 7u;

    algo_core::SpernerAntichainPruner<64u, 16u> pruner;
    const Tier0FlagAtomMap* flag_map = nullptr;
    int32_t  bound_pid = -1;
    int16_t  bound_cid = -1;
    uint8_t  has_bound_cid = 0u;
    uint8_t  has_bound_pid = 0u;
    uint32_t extra_failed_keys[16]{};
    uint8_t  extra_failed_cnt = 0u;

    __forceinline void Reset(const Tier0FlagAtomMap* fmap = nullptr,
                             int16_t cid = -1, bool bind_cid = false,
                             int32_t pid = -1, bool bind_pid = false) noexcept {
        pruner.Reset();
        flag_map = fmap;
        bound_cid = cid;
        has_bound_cid = bind_cid ? 1u : 0u;
        bound_pid = pid;
        has_bound_pid = bind_pid ? 1u : 0u;
        extra_failed_cnt = 0u;
    }

    __forceinline void Invalidate() noexcept {
        pruner.Reset();
        extra_failed_cnt = 0u;
    }

    __forceinline bool MatchesCid(int16_t cid) const noexcept {
        return has_bound_cid != 0u && cid == bound_cid;
    }

    __forceinline bool MatchesPid(int32_t pid) const noexcept {
        return has_bound_pid != 0u && pid == bound_pid;
    }

    __forceinline bool IsPrunedMask(uint64_t rule_mask) const noexcept {
        return rule_mask != 0ULL && pruner.IsPruned(rule_mask);
    }

    __forceinline void RecordFailedAtom(uint32_t atom_id) noexcept {
        if (atom_id < 64u) {
            pruner.RecordFailedAtom(atom_id);
        }
    }

    __forceinline bool IsExtraFailed(uint8_t kind, uint16_t fid) const noexcept {
        if (extra_failed_cnt == 0u) return false;
        const uint32_t key = Tier0FlagAtomMap::PackKey(kind, fid);
        for (uint8_t i = 0u; i < extra_failed_cnt; ++i) {
            if (extra_failed_keys[i] == key) return true;
        }
        return false;
    }

    __forceinline bool IsFlagPruned(uint8_t kind, uint16_t fid) const noexcept {
        if (flag_map) {
            const uint8_t aid = flag_map->Find(kind, fid);
            if (aid < 64u) {
                return pruner.IsPruned(1ULL << aid);
            }
        }
        return IsExtraFailed(kind, fid);
    }

    __forceinline void RecordFailedFlag(uint8_t kind, uint16_t fid, uint8_t pre_atom_id = 0xFFu) noexcept {
        if (pre_atom_id < 64u) {
            pruner.RecordFailedAtom(pre_atom_id);
            return;
        }
        if (flag_map) {
            const uint8_t aid = flag_map->Find(kind, fid);
            if (aid < 64u) {
                pruner.RecordFailedAtom(aid);
                return;
            }
        }
        const uint32_t key = Tier0FlagAtomMap::PackKey(kind, fid);
        for (uint8_t i = 0u; i < extra_failed_cnt; ++i) {
            if (extra_failed_keys[i] == key) return;
        }
        if (extra_failed_cnt < 16u) {
            extra_failed_keys[extra_failed_cnt++] = key;
        }
    }
};
static_assert(alignof(EventSweepTier0Pruner) <= 8u, "EventSweepTier0Pruner must not require >=16B alignment");

__forceinline bool CheckEventTier0Reject(EventCacheSlot& slot, void* scope,
                                         EventSweepTier0Pruner* sweep_pruner = nullptr) {
    if (!slot.has_tier0_guards) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return false;

    if (slot.min_year > -1000000 || slot.max_year < 1000000) {
        int32_t cy = GetCurrentYearCached(gs);
        if (cy < slot.min_year || cy > slot.max_year) return true;
    }
    if (slot.req_tag_cid >= 0 || slot.forb_tag_cid >= 0) {
        auto* sc = reinterpret_cast<const uint8_t*>(scope);
        uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
        uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
        if ((tag >> 56) != 0) {
            int16_t cid = static_cast<int16_t>(tag >> 32);
            if (slot.req_tag_cid >= 0 && cid != slot.req_tag_cid) return true;
            if (slot.forb_tag_cid >= 0 && cid == slot.forb_tag_cid) return true;
        }
    }
    if (slot.req_gflag_id != 0xFFFFu) {
        if (sweep_pruner && sweep_pruner->IsFlagPruned(EventSweepTier0Pruner::kKindReqGFlag, slot.req_gflag_id)) {
            return true;
        }
        uint32_t ep = g_global_flag_epoch.load(std::memory_order_acquire);
        bool has_gf = false;
        uint64_t packed = slot.cached_gflag_packed.load(std::memory_order_acquire);
        if (g_flag_hooks_installed && ep != 0 && static_cast<uint32_t>(packed >> 1) == ep) {
            has_gf = ((packed & 1ULL) != 0);
        } else {
            const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
            const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
            has_gf = SimdScanU16Array(b, e, slot.req_gflag_id);
            if (g_flag_hooks_installed && ep != 0) {
                uint64_t np = (static_cast<uint64_t>(ep) << 1) | (has_gf ? 1ULL : 0ULL);
                slot.cached_gflag_packed.store(np, std::memory_order_release);
            }
        }
        if (!has_gf) {
            if (sweep_pruner) sweep_pruner->RecordFailedFlag(EventSweepTier0Pruner::kKindReqGFlag, slot.req_gflag_id);
            return true;
        }
    }
    if (slot.forb_gflag_id != 0xFFFFu) {
        if (sweep_pruner && sweep_pruner->IsFlagPruned(EventSweepTier0Pruner::kKindForbGFlag, slot.forb_gflag_id)) {
            return true;
        }
        const auto* b = *reinterpret_cast<const uint16_t* const*>(gs + 0xB48);
        const auto* e = *reinterpret_cast<const uint16_t* const*>(gs + 0xB50);
        if (SimdScanU16Array(b, e, slot.forb_gflag_id)) {
            if (sweep_pruner) sweep_pruner->RecordFailedFlag(EventSweepTier0Pruner::kKindForbGFlag, slot.forb_gflag_id);
            return true;
        }
    }
    if (slot.req_pflag_id != 0xFFFFu) {
        int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
        if (pid > 0) {
            const bool pid_ok = (sweep_pruner != nullptr && sweep_pruner->MatchesPid(pid));
            if (pid_ok && sweep_pruner->IsFlagPruned(EventSweepTier0Pruner::kKindReqPFlag, slot.req_pflag_id)) {
                return true;
            }
            bool bres = false;
            bool has_pf = TryQueryProvFlagBitsetImpl(pid, slot.req_pflag_id, bres)
                ? bres : CheckProvFlagSimd(pid, slot.req_pflag_id);
            if (!has_pf) {
                if (pid_ok) sweep_pruner->RecordFailedFlag(EventSweepTier0Pruner::kKindReqPFlag, slot.req_pflag_id);
                return true;
            }
        }
    }
    if (slot.req_cflag_id != 0xFFFFu || slot.forb_cflag_id != 0xFFFFu) {
        auto* sc = reinterpret_cast<const uint8_t*>(scope);
        uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
        uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
        if ((tag >> 56) != 0) {
            int16_t cid = static_cast<int16_t>(tag >> 32);
            const bool cid_ok = (sweep_pruner != nullptr && sweep_pruner->MatchesCid(cid));
            if (slot.req_cflag_id != 0xFFFFu) {
                if (cid_ok && sweep_pruner->IsFlagPruned(EventSweepTier0Pruner::kKindReqCFlag, slot.req_cflag_id)) {
                    return true;
                }
                if (!CheckCountryFlagSimd(cid, slot.req_cflag_id)) {
                    if (cid_ok) sweep_pruner->RecordFailedFlag(EventSweepTier0Pruner::kKindReqCFlag, slot.req_cflag_id);
                    return true;
                }
            }
            if (slot.forb_cflag_id != 0xFFFFu) {
                if (cid_ok && sweep_pruner->IsFlagPruned(EventSweepTier0Pruner::kKindForbCFlag, slot.forb_cflag_id)) {
                    return true;
                }
                if (CheckCountryFlagSimd(cid, slot.forb_cflag_id)) {
                    if (cid_ok) sweep_pruner->RecordFailedFlag(EventSweepTier0Pruner::kKindForbCFlag, slot.forb_cflag_id);
                    return true;
                }
            }
        }
    }
    if (slot.req_ai | slot.req_war | slot.req_subj) {
        auto* sc = reinterpret_cast<const uint8_t*>(scope);
        uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
        uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
        if ((tag >> 56) != 0) {
            int16_t cid = static_cast<int16_t>(tag >> 32);
            const bool cid_ok = (sweep_pruner != nullptr && sweep_pruner->MatchesCid(cid));
            if (cid_ok && sweep_pruner->IsPrunedMask(static_cast<uint64_t>(slot.tier0_fixed_mask))) {
                return true;
            }
            if (slot.req_ai != 0) {
                uintptr_t beg = *reinterpret_cast<const uintptr_t*>(gs + 0x1D48);
                uintptr_t end = *reinterpret_cast<const uintptr_t*>(gs + 0x1D50);
                int32_t cnt = (beg && end >= beg) ? static_cast<int32_t>((end - beg) >> 2) : 0;
                if (cnt > 0 && cid >= 0 && cid < cnt) {
                    uint8_t is_ai = (*reinterpret_cast<const int32_t*>(beg + static_cast<int64_t>(cid) * 4) == 0) ? 1u : 0u;
                    uint8_t want  = (slot.req_ai == 1u) ? 1u : 0u;
                    if (is_ai != want) {
                        if (cid_ok) {
                            sweep_pruner->RecordFailedAtom(slot.req_ai == 1u
                                ? EventSweepTier0Pruner::kAtomAiTrue : EventSweepTier0Pruner::kAtomAiFalse);
                        }
                        return true;
                    }
                }
            }
            if (slot.req_war | slot.req_subj) {
                const uint8_t* c = GetCountryFromScopeFast(scope);
                if (c) {
                    if (slot.req_war != 0) {
                        uint8_t want = (slot.req_war == 1u) ? 1u : 0u;
                        if (c[0x289B] != want) {
                            if (cid_ok) {
                                sweep_pruner->RecordFailedAtom(slot.req_war == 1u
                                    ? EventSweepTier0Pruner::kAtomWarTrue : EventSweepTier0Pruner::kAtomWarFalse);
                            }
                            return true;
                        }
                    }
                    if (slot.req_subj != 0) {
                        uint8_t has_ov = static_cast<uint8_t>((*reinterpret_cast<const uint64_t*>(c + 0x18F0)) >> 56);
                        uint8_t want = (slot.req_subj == 1u) ? 1u : 0u;
                        if (has_ov != want) {
                            if (cid_ok) {
                                sweep_pruner->RecordFailedAtom(slot.req_subj == 1u
                                    ? EventSweepTier0Pruner::kAtomSubjTrue : EventSweepTier0Pruner::kAtomSubjFalse);
                            }
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

bool ExtractEventTier0Cert(const uint8_t* ev, void* live_scope, EventCacheSlot& out_cert) {
    auto* arr = *reinterpret_cast<void* const* const*>(ev + 0x40 + 0x08);
    int32_t cnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
    if (!arr || cnt <= 0 || cnt > 256) return false;

    const uintptr_t vt_tag = g_eu4_base + eu4::RVA_Vtbl_TrigTag;
    const uintptr_t vt_not = g_eu4_base + eu4::RVA_Vtbl_NotTrig;
    bool perm_false = false;
    bool any_guard = false;
    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        if (!ch) continue;
        uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
        auto* tb = reinterpret_cast<const uint8_t*>(ch);
        if (vt == g_vtbl_trig_always && tb[0x68] == 0) {
            perm_false = true;
            break;
        } else if (vt == g_vtbl_has_dlc && g_fn_has_dlc_eval) {
            if (!g_fn_has_dlc_eval(ch, live_scope, 0, 0)) {
                g_has_dlc_folded.fetch_add(1, std::memory_order_relaxed);
                perm_false = true;
                break;
            }
        } else if (vt == g_vtbl_trig_is_year) {
            int32_t y = *reinterpret_cast<const int32_t*>(tb + 0x68);
            if (y > out_cert.min_year) out_cert.min_year = y;
            if (out_cert.min_year > out_cert.max_year) { perm_false = true; break; }
            any_guard = true;
        } else if (vt == vt_tag) {
            const uint64_t t = *reinterpret_cast<const uint64_t*>(tb + 0x48);
            if (((t >> 56) & 0xFFu) != 0u) {
                const int16_t cid = static_cast<int16_t>(t >> 32);
                if (cid >= 0) {
                    if (out_cert.req_tag_cid >= 0 && out_cert.req_tag_cid != cid) { perm_false = true; break; }
                    out_cert.req_tag_cid = cid;
                    any_guard = true;
                }
            }
        } else if (vt == vt_not) {
            auto* narr = *reinterpret_cast<void* const* const*>(tb + 0x08);
            const int32_t ncnt = *reinterpret_cast<const int32_t*>(tb + 0x14);
            if (narr && ncnt > 0 && ncnt <= 32) {
                for (int32_t j = 0; j < ncnt; ++j) {
                    void* nch = narr[j];
                    if (!nch) continue;
                    uintptr_t nvt = *reinterpret_cast<const uintptr_t*>(nch);
                    auto* ntb = reinterpret_cast<const uint8_t*>(nch);
                    if (nvt == g_vtbl_trig_is_year) {
                        int32_t y = *reinterpret_cast<const int32_t*>(ntb + 0x68) - 1;
                        if (y < out_cert.max_year) out_cert.max_year = y;
                        if (out_cert.min_year > out_cert.max_year) { perm_false = true; break; }
                        any_guard = true;
                    } else if (nvt == vt_tag && out_cert.forb_tag_cid < 0) {
                        const uint64_t t = *reinterpret_cast<const uint64_t*>(ntb + 0x48);
                        if (((t >> 56) & 0xFFu) != 0u) {
                            const int16_t cid = static_cast<int16_t>(t >> 32);
                            if (cid >= 0) {
                                out_cert.forb_tag_cid = cid;
                                any_guard = true;
                            }
                        }
                    } else if (nvt == g_vtbl_has_glob_flag && out_cert.forb_gflag_id == 0xFFFFu) {
                        if (*reinterpret_cast<const uint64_t*>(ntb + 0x80) == 0) {
                            uint16_t fid = *reinterpret_cast<const uint16_t*>(ntb + 0x68);
                            if (fid != 0xFFFFu) {
                                out_cert.forb_gflag_id = fid;
                                any_guard = true;
                            }
                        }
                    } else if (nvt == g_vtbl_ctry_flag && out_cert.forb_cflag_id == 0xFFFFu) {
                        if (*reinterpret_cast<const uint64_t*>(ntb + 0x80) == 0) {
                            uint16_t fid = *reinterpret_cast<const uint16_t*>(ntb + 0x68);
                            if (fid != 0xFFFFu) {
                                out_cert.forb_cflag_id = fid;
                                any_guard = true;
                            }
                        }
                    }
                }
                if (perm_false) break;
            }
        } else if (vt == g_vtbl_trig_ai) {
            uint8_t want = tb[0x68] ? 1u : 2u;
            if (out_cert.req_ai != 0 && out_cert.req_ai != want) { perm_false = true; break; }
            out_cert.req_ai = want;
            any_guard = true;
        } else if (vt == g_vtbl_trig_is_at_war) {
            uint8_t want = tb[0x68] ? 1u : 2u;
            if (out_cert.req_war != 0 && out_cert.req_war != want) { perm_false = true; break; }
            out_cert.req_war = want;
            any_guard = true;
        } else if (vt == g_vtbl_trig_is_subj) {
            uint8_t want = tb[0x68] ? 1u : 2u;
            if (out_cert.req_subj != 0 && out_cert.req_subj != want) { perm_false = true; break; }
            out_cert.req_subj = want;
            any_guard = true;
        } else if (vt == g_vtbl_has_glob_flag && out_cert.req_gflag_id == 0xFFFFu) {
            if (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
                uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
                if (fid != 0xFFFFu) {
                    out_cert.req_gflag_id = fid;
                    any_guard = true;
                }
            }
        } else if (vt == g_vtbl_ctry_flag && out_cert.req_cflag_id == 0xFFFFu) {
            if (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
                uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
                if (fid != 0xFFFFu) {
                    out_cert.req_cflag_id = fid;
                    any_guard = true;
                }
            }
        } else if (vt == g_vtbl_prov_flag && out_cert.req_pflag_id == 0xFFFFu) {
            if (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0) {
                uint16_t fid = *reinterpret_cast<const uint16_t*>(tb + 0x68);
                if (fid != 0xFFFFu) {
                    out_cert.req_pflag_id = fid;
                    any_guard = true;
                }
            }
        }
    }
    uint8_t fmask = 0u;
    if (out_cert.req_ai == 1u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomAiTrue);
    else if (out_cert.req_ai == 2u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomAiFalse);
    if (out_cert.req_war == 1u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomWarTrue);
    else if (out_cert.req_war == 2u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomWarFalse);
    if (out_cert.req_subj == 1u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomSubjTrue);
    else if (out_cert.req_subj == 2u) fmask |= static_cast<uint8_t>(1u << EventSweepTier0Pruner::kAtomSubjFalse);
    out_cert.tier0_fixed_mask = fmask;
    out_cert.has_tier0_guards = any_guard ? 1u : 0u;
    return perm_false;
}

// Fast read-only witness kinds; if witness passes, evaluate unmodified trigger in original order (0 reordering on TRUE, 0 OOS risk).
enum WitnessKind : uint8_t {
    WK_NONE        = 0,
    WK_PROV_FLAG   = 1,
    WK_CTRY_FLAG   = 2,
    WK_PROV_MOD    = 3,
    WK_CTRY_MOD    = 4,
    WK_GOV_REF     = 5,
    WK_GOV_ATTR    = 6,
    WK_GOV_FLAG    = 7,
    WK_OVERLORD    = 8,
    WK_CTRY_INT    = 9,
    WK_GLOB_FLAG   = 11,
    WK_IS_CITY_RAW = 12,
    WK_IS_COLONY   = 13,
    WK_HAS_BLDG    = 14,
    WK_IS_CAPITAL  = 15,
    WK_EXISTS_TAG  = 16,
    WK_PROV_PTR550 = 17,
    WK_PROV_BIT3   = 18,
    WK_PROV958_B6  = 19,
    WK_PROV_PTR388 = 20,
    WK_CHECK_VAR   = 21,
    WK_ISEQ_VAR    = 22,
    WK_NOT_PURE    = 23,
};

constexpr uint32_t kWitnessUnavailable = 0xFFFFFFFFu;

__forceinline bool EvalProvFlagDirect(void* ch, void* scope) {
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    auto* ft = reinterpret_cast<const uint8_t*>(ch);
    if (pid <= 0 || *reinterpret_cast<const uint64_t*>(ft + 0x80) != 0) {
        return g_orig_has_prov_flag(ch, scope, 0, 0);
    }
    uint16_t fid = *reinterpret_cast<const uint16_t*>(ft + 0x68);
    if (fid == 0xFFFFu) return g_orig_has_prov_flag(ch, scope, 0, 0);
    bool bres = false;
    return TryQueryProvFlagBitsetImpl(pid, fid, bres) ? bres : CheckProvFlagSimd(pid, fid);
}

__forceinline bool EvalCtryFlagDirect(void* ch, void* scope) {
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    auto* ft = reinterpret_cast<const uint8_t*>(ch);
    if ((tag >> 56) == 0 || *reinterpret_cast<const uint64_t*>(ft + 0x80) != 0) {
        return g_orig_has_ctry_flag(ch, scope, 0, 0);
    }
    uint16_t fid = *reinterpret_cast<const uint16_t*>(ft + 0x68);
    if (fid == 0xFFFFu) return g_orig_has_ctry_flag(ch, scope, 0, 0);
    return CheckCountryFlagSimd(static_cast<int16_t>(tag >> 32), fid);
}

__forceinline bool EvalProvModDirect(void* ch, void* scope) {
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        return g_orig_has_prov_mod(ch, scope, 0, 0);
    }
    auto* tr = reinterpret_cast<const uint8_t*>(ch);
    if (*reinterpret_cast<void* const*>(tr + 0x70) != nullptr) {
        return g_orig_has_prov_mod(ch, scope, 0, 0);
    }
    void* mod_def = *reinterpret_cast<void* const*>(tr + 0x68);
    if (!mod_def) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_orig_has_prov_mod(ch, scope, 0, 0);
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return g_orig_has_prov_mod(ch, scope, 0, 0);
    const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
    return ProvHasModDef(prov, mod_def);
}

// ============================================================================
// HasCountryModifier O(1) Per-Country 256-bit Bloom Cache
// 100% mathematically sound (zero false negatives):
//   - List 1 (ctry+0x1F0): single engine inserter 0x3283C0 hooked -> bumps g_ctry_mod_bloom_gen[cid]
//   - List 2 (ctry+0x220): single engine updater 0x2EC1D0 hooked -> bumps g_ctry_mod_bloom_gen[cid]
//   - Session reset / day tick bumps g_ctry_mod_bloom_epoch
//   - Stamp also validates (h1, t1, c1, h2, t2, c2) under lock-free seqlock
//   - On Bloom hit or contention -> exact list walk!
// ============================================================================
struct alignas(64) CtryModBloomSlot {
    static constexpr uint32_t kFlatCap = 128u;
    std::atomic<uint32_t> seq{0};
    uint32_t  gen      = 0;
    uint64_t  ses_ep   = 0;
    uintptr_t h1 = 0, t1 = 0, h2 = 0, t2 = 0;
    int32_t   c1 = -1, c2 = -1;
    uint16_t  mod_cnt  = 0;
    uint8_t   overflow = 0;
    uint8_t   pad      = 0;
    uint64_t  bits[4]{};
    uintptr_t mods[kFlatCap]{};
};

CtryModBloomSlot*                 g_ctry_mod_bloom_slots = nullptr;
alignas(64) std::atomic<uint32_t> g_ctry_mod_bloom_gen[kMaxCountries]{};
alignas(64) std::atomic<uint64_t> g_ctry_mod_bloom_epoch{1};
alignas(64) std::atomic<uint64_t> g_ctry_mod_bloom_neg_hits{0};
alignas(64) std::atomic<uint64_t> g_ctry_mod_bloom_pos_hits{0};
alignas(64) std::atomic<uint64_t> g_ctry_mod_bloom_rebuilds{0};
alignas(64) std::atomic<uint64_t> g_ctry_mod_bloom_mismatches{0};

// Unaligned SSE2 pointer scan (ZERO aligned non-stack SIMD -> Gate 3b clean!).
__forceinline bool SimdScanU64Flat(const uintptr_t* arr, uint32_t cnt, uintptr_t needle) noexcept {
    const __m128i vneedle = _mm_set1_epi64x(static_cast<long long>(needle));
    uint32_t i = 0u;
    for (; i + 4u <= cnt; i += 4u) {
        const __m128i v0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(arr + i));
        const __m128i v1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(arr + i + 2u));
        const __m128i eq0 = _mm_cmpeq_epi32(v0, vneedle);
        const __m128i eq1 = _mm_cmpeq_epi32(v1, vneedle);
        const int m0 = _mm_movemask_ps(_mm_castsi128_ps(eq0));
        const int m1 = _mm_movemask_ps(_mm_castsi128_ps(eq1));
        if (((m0 & 0x3) == 0x3) || ((m0 & 0xC) == 0xC) ||
            ((m1 & 0x3) == 0x3) || ((m1 & 0xC) == 0xC)) {
            return true;
        }
    }
    for (; i < cnt; ++i) {
        if (arr[i] == needle) return true;
    }
    return false;
}

__forceinline void NotifyCountryModListChanged(const void* ctry) noexcept {
    if (!ctry) return;
    const int16_t cid = *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(ctry) + 0x24u);
    if (cid >= 0 && cid < static_cast<int32_t>(kMaxCountries)) {
        g_ctry_mod_bloom_gen[cid].fetch_add(1u, std::memory_order_release);
    }
}

__forceinline void NotifyCountryModBloomGlobalInvalidate() noexcept {
    g_ctry_mod_bloom_epoch.fetch_add(1u, std::memory_order_release);
}

void __fastcall DetourCtryAddModList1F0(void* ctry, void* active_mod, uint8_t flag) {
    NotifyCountryModListChanged(ctry);
    g_orig_ctry_add_mod_list(ctry, active_mod, flag);
    NotifyCountryModListChanged(ctry);
}

__forceinline void CtryModBloomHash3(const void* mod_def, uint32_t& b0, uint32_t& b1, uint32_t& b2) noexcept {
    uint64_t x = reinterpret_cast<uintptr_t>(mod_def) >> 4;
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27; x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    b0 = static_cast<uint32_t>(x & 255u);
    b1 = static_cast<uint32_t>((x >> 8) & 255u);
    b2 = static_cast<uint32_t>((x >> 16) & 255u);
}

__forceinline bool WalkCountryModListsExact(const uint8_t* country, void* mod_def) noexcept {
    const uint8_t* n1 = *reinterpret_cast<const uint8_t* const*>(country + 0x1F0u);
    while (n1) {
        const uint8_t* next = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10u);
        if (next) _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
        if (entry && *reinterpret_cast<void* const*>(entry + 0x30u) == mod_def) return true;
        n1 = next;
    }
    const uint8_t* n2 = *reinterpret_cast<const uint8_t* const*>(country + 0x220u);
    while (n2) {
        const uint8_t* next = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10u);
        if (next) _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
        if (*reinterpret_cast<void* const*>(n2) == mod_def) return true;
        n2 = next;
    }
    return false;
}

__forceinline bool HasCountryModifierFast(const uint8_t* country, void* mod_def) noexcept {
    if (!country || !mod_def) return false;
    const uintptr_t h1 = *reinterpret_cast<const uintptr_t*>(country + 0x1F0u);
    const uintptr_t h2 = *reinterpret_cast<const uintptr_t*>(country + 0x220u);
    if (h1 == 0u && h2 == 0u) return false;

    if (!g_ctry_mod_bloom_slots || !g_ctry_mod_bloom_hook_installed || !g_upd_trig_mods_installed) {
        return WalkCountryModListsExact(country, mod_def);
    }

    const int16_t cid = *reinterpret_cast<const int16_t*>(country + 0x24u);
    if (cid < 0 || cid >= static_cast<int32_t>(kMaxCountries)) {
        return WalkCountryModListsExact(country, mod_def);
    }

    const uintptr_t t1 = *reinterpret_cast<const uintptr_t*>(country + 0x1F8u);
    const int32_t   c1 = *reinterpret_cast<const int32_t*>(country + 0x200u);
    const uintptr_t t2 = *reinterpret_cast<const uintptr_t*>(country + 0x228u);
    const int32_t   c2 = *reinterpret_cast<const int32_t*>(country + 0x230u);

    const uint64_t ses_ep = g_ctry_mod_bloom_epoch.load(std::memory_order_acquire);
    const uint32_t gen    = g_ctry_mod_bloom_gen[cid].load(std::memory_order_acquire);

    uint32_t b0 = 0u, b1 = 0u, b2 = 0u;
    CtryModBloomHash3(mod_def, b0, b1, b2);

    CtryModBloomSlot& sl = g_ctry_mod_bloom_slots[cid];
    const uint32_t sq1 = sl.seq.load(std::memory_order_acquire);
    if ((sq1 & 1u) == 0u &&
        sl.ses_ep == ses_ep && sl.gen == gen &&
        sl.h1 == h1 && sl.t1 == t1 && sl.c1 == c1 &&
        sl.h2 == h2 && sl.t2 == t2 && sl.c2 == c2) {
        const bool present =
            (((sl.bits[b0 >> 6] >> (b0 & 63u)) & 1ULL) != 0ULL) &&
            (((sl.bits[b1 >> 6] >> (b1 & 63u)) & 1ULL) != 0ULL) &&
            (((sl.bits[b2 >> 6] >> (b2 & 63u)) & 1ULL) != 0ULL);
        const uint16_t mc  = sl.mod_cnt;
        const uint8_t  ovf = sl.overflow;
        bool flat_ok = false;
        bool flat_hit = false;
        if (present && ovf == 0u && mc <= CtryModBloomSlot::kFlatCap) {
            flat_hit = SimdScanU64Flat(sl.mods, mc, reinterpret_cast<uintptr_t>(mod_def));
            flat_ok = true;
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (sl.seq.load(std::memory_order_relaxed) == sq1) {
            if (!present) {
                HOT_INC(g_ctry_mod_bloom_neg_hits);
                if (g_cfg.verify_mode) {
                    const bool exact = WalkCountryModListsExact(country, mod_def);
                    if (exact) {
                        g_ctry_mod_bloom_mismatches.fetch_add(1u, std::memory_order_relaxed);
                        return true;
                    }
                }
                return false;
            }
            if (flat_ok) {
                HOT_INC(g_ctry_mod_bloom_pos_hits);
                if (g_cfg.verify_mode) {
                    const bool exact = WalkCountryModListsExact(country, mod_def);
                    if (exact != flat_hit) {
                        g_ctry_mod_bloom_mismatches.fetch_add(1u, std::memory_order_relaxed);
                        return exact;
                    }
                }
                return flat_hit;
            }
            return WalkCountryModListsExact(country, mod_def);
        }
    }

    // Rebuild Bloom filter + flat contiguous void* array while simultaneously searching for mod_def (single walk!).
    uint32_t expected = sq1 & ~1u;
    if (!sl.seq.compare_exchange_strong(expected, expected + 1u, std::memory_order_acq_rel)) {
        return WalkCountryModListsExact(country, mod_def);
    }

    uint64_t  new_bits[4]{};
    uintptr_t new_mods[CtryModBloomSlot::kFlatCap];
    uint16_t  new_cnt = 0u;
    uint8_t   new_ovf = 0u;
    bool found = false;
    const uint8_t* n1 = reinterpret_cast<const uint8_t*>(h1);
    while (n1) {
        const uint8_t* next = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10u);
        if (next) _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
        if (entry) {
            void* m = *reinterpret_cast<void* const*>(entry + 0x30u);
            if (m) {
                if (m == mod_def) found = true;
                if (new_cnt < CtryModBloomSlot::kFlatCap) {
                    new_mods[new_cnt++] = reinterpret_cast<uintptr_t>(m);
                } else {
                    new_ovf = 1u;
                }
                uint32_t hb0 = 0u, hb1 = 0u, hb2 = 0u;
                CtryModBloomHash3(m, hb0, hb1, hb2);
                new_bits[hb0 >> 6] |= (1ULL << (hb0 & 63u));
                new_bits[hb1 >> 6] |= (1ULL << (hb1 & 63u));
                new_bits[hb2 >> 6] |= (1ULL << (hb2 & 63u));
            }
        }
        n1 = next;
    }
    const uint8_t* n2 = reinterpret_cast<const uint8_t*>(h2);
    while (n2) {
        const uint8_t* next = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10u);
        if (next) _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
        void* m = *reinterpret_cast<void* const*>(n2);
        if (m) {
            if (m == mod_def) found = true;
            if (new_cnt < CtryModBloomSlot::kFlatCap) {
                new_mods[new_cnt++] = reinterpret_cast<uintptr_t>(m);
            } else {
                new_ovf = 1u;
            }
            uint32_t hb0 = 0u, hb1 = 0u, hb2 = 0u;
            CtryModBloomHash3(m, hb0, hb1, hb2);
            new_bits[hb0 >> 6] |= (1ULL << (hb0 & 63u));
            new_bits[hb1 >> 6] |= (1ULL << (hb1 & 63u));
            new_bits[hb2 >> 6] |= (1ULL << (hb2 & 63u));
        }
        n2 = next;
    }

    // Re-check mutation epochs AFTER walking both lists so concurrent mutations can never publish stale state!
    if (g_ctry_mod_bloom_gen[cid].load(std::memory_order_acquire) != gen ||
        g_ctry_mod_bloom_epoch.load(std::memory_order_acquire) != ses_ep) {
        sl.ses_ep = 0ULL;
        sl.seq.store(expected + 2u, std::memory_order_release);
        return WalkCountryModListsExact(country, mod_def);
    }

    sl.ses_ep   = ses_ep;
    sl.gen      = gen;
    sl.h1 = h1; sl.t1 = t1; sl.c1 = c1;
    sl.h2 = h2; sl.t2 = t2; sl.c2 = c2;
    sl.mod_cnt  = new_cnt;
    sl.overflow = new_ovf;
    sl.bits[0]  = new_bits[0];
    sl.bits[1]  = new_bits[1];
    sl.bits[2]  = new_bits[2];
    sl.bits[3]  = new_bits[3];
    if (new_cnt > 0u) {
        std::memcpy(sl.mods, new_mods, static_cast<size_t>(new_cnt) * sizeof(uintptr_t));
    }
    sl.seq.store(expected + 2u, std::memory_order_release);
    HOT_INC(g_ctry_mod_bloom_rebuilds);
    return found;
}

__forceinline bool EvalCtryModDirect(void* ch, void* scope) {
    const uint8_t* country = GetCountryFromScopeFast(scope);
    if (!country) return g_orig_has_ctry_mod(ch, scope, 0, 0);
    void* mod_def = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ch) + 0x68);
    if (!mod_def) return false;
    return HasCountryModifierFast(country, mod_def);
}

__forceinline bool EvalCheckVarDirect(void* ch, void* scope, bool is_eq) {
    auto* ct = reinterpret_cast<const uint8_t*>(ch);
    uint16_t lhs_id = InternAstString(reinterpret_cast<const eu4::MsvcString*>(ct + 0x68));
    bool has_rhs = (*reinterpret_cast<const uint64_t*>(ct + 0x98) != 0);
    uint16_t rhs_id = has_rhs ? InternAstString(reinterpret_cast<const eu4::MsvcString*>(ct + 0x88)) : 0;
    if (lhs_id == 0 || (has_rhs && rhs_id == 0)) return true;
    void* cv = nullptr;
    FlatTable* tbl = ResolveReadScope(scope, cv);
    if (!tbl || !cv) return true;
    EnsureImported(tbl, cv);
    int32_t lhs = FlatGetNoImport(tbl, lhs_id);
    int32_t rhs = has_rhs ? FlatGetNoImport(tbl, rhs_id) : *reinterpret_cast<const int32_t*>(ct + 0xA8);
    return is_eq ? (lhs == rhs) : (lhs >= rhs);
}

__forceinline uint8_t ClassifyPureWitnessLeaf(void* ch) {
    if (!ch) return WK_NONE;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
    auto* tb = reinterpret_cast<const uint8_t*>(ch);
    if (vt == g_vtbl_prov_flag && g_orig_has_prov_flag) {
        return (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0 &&
                *reinterpret_cast<const uint16_t*>(tb + 0x68) != 0xFFFFu) ? WK_PROV_FLAG : WK_NONE;
    }
    if (vt == g_vtbl_ctry_flag && g_orig_has_ctry_flag) {
        return (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0 &&
                *reinterpret_cast<const uint16_t*>(tb + 0x68) != 0xFFFFu) ? WK_CTRY_FLAG : WK_NONE;
    }
    if (vt == g_vtbl_has_prov_mod && g_orig_has_prov_mod) {
        return (*reinterpret_cast<void* const*>(tb + 0x70) == nullptr) ? WK_PROV_MOD : WK_NONE;
    }
    if (vt == g_vtbl_has_ctry_mod && g_orig_has_ctry_mod) {
        return WK_CTRY_MOD;
    }
    if (vt == g_vtbl_trig_gov_ref)      return WK_GOV_REF;
    if (vt == g_vtbl_trig_gov_attr)     return WK_GOV_ATTR;
    if (vt == g_vtbl_trig_gov_flag)     return WK_GOV_FLAG;
    if (vt == g_vtbl_trig_overlord)     return WK_OVERLORD;
    if (vt == g_vtbl_trig_ctry_int)     return WK_CTRY_INT;
    if (vt == g_vtbl_trig_is_city_raw)  return WK_IS_CITY_RAW;
    if (vt == g_vtbl_trig_is_colony)    return WK_IS_COLONY;
    if (vt == g_vtbl_trig_has_building) return WK_HAS_BLDG;
    if (vt == g_vtbl_trig_is_capital)   return WK_IS_CAPITAL;
    if (vt == g_vtbl_trig_exists_tag)   return WK_EXISTS_TAG;
    if (vt == g_vtbl_trig_prov_ptr550)  return WK_PROV_PTR550;
    if (vt == g_vtbl_trig_prov_bit3)    return WK_PROV_BIT3;
    if (vt == g_vtbl_trig_prov958_bit6) return WK_PROV958_B6;
    if (vt == g_vtbl_trig_prov_ptr388)  return WK_PROV_PTR388;
    if (vt == g_vtbl_has_glob_flag) {
        return (*reinterpret_cast<const uint64_t*>(tb + 0x80) == 0 &&
                *reinterpret_cast<const uint16_t*>(tb + 0x68) != 0xFFFFu) ? WK_GLOB_FLAG : WK_NONE;
    }
    if (g_cfg.fast_variables && (vt == g_vtbl_chk || vt == g_vtbl_iseq)) {
        if ((*reinterpret_cast<const uint32_t*>(tb + 0x60) & 0x4000u) == 0) {
            return (vt == g_vtbl_chk) ? WK_CHECK_VAR : WK_ISEQ_VAR;
        }
    }
    return WK_NONE;
}

__forceinline uint8_t ClassifyPureWitnessChild(void* ch) {
    if (!ch) return WK_NONE;
    uint8_t k = ClassifyPureWitnessLeaf(ch);
    if (k != WK_NONE) return k;
    uintptr_t vt = *reinterpret_cast<const uintptr_t*>(ch);
    if (vt == g_vtbl_not) {
        auto* tr = reinterpret_cast<const uint8_t*>(ch);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (cnt == 1 && arr && arr[0] && ClassifyPureWitnessLeaf(arr[0]) != WK_NONE) {
            return WK_NOT_PURE;
        }
    }
    return WK_NONE;
}

__forceinline bool EvalPureWitnessLeaf(void* ch, uint8_t kind, void* scope) {
    switch (kind) {
        case WK_PROV_FLAG:   return EvalProvFlagDirect(ch, scope);
        case WK_CTRY_FLAG:   return EvalCtryFlagDirect(ch, scope);
        case WK_PROV_MOD:    return EvalProvModDirect(ch, scope);
        case WK_CTRY_MOD:    return EvalCtryModDirect(ch, scope);
        case WK_GOV_REF:     return FastTrig_GovReform_1D07830(ch, scope, 0, 0);
        case WK_GOV_ATTR:    return FastTrig_GovAttr_1D05760(ch, scope, 0, 0);
        case WK_GOV_FLAG:    return FastTrig_GovFlag_1CF3168(ch, scope, 0, 0);
        case WK_OVERLORD:    return FastTrig_OverlordB_1CF3AE8(ch, scope, 0, 0);
        case WK_CTRY_INT:    return FastTrig_CtryInt_1D079F0(ch, scope, 0, 0);
        case WK_GLOB_FLAG:   return FastTrig_HasGlobalFlag_1CFC140(ch, scope, 0, 0);
        case WK_IS_CITY_RAW: return FastTrig_IsCityRaw_1CFC4C0(ch, scope, 0, 0);
        case WK_IS_COLONY:   return FastTrig_IsColony_1CFCA80(ch, scope, 0, 0);
        case WK_HAS_BLDG:    return FastTrig_HasBuilding_1CF9D10(ch, scope, 0, 0);
        case WK_IS_CAPITAL:  return FastTrig_IsCapital_1CF8510(ch, scope, 0, 0);
        case WK_EXISTS_TAG:  return FastTrig_ExistsTag_1D07230(ch, scope, 0, 0);
        case WK_PROV_PTR550: return FastTrig_ProvPtr550_1D00280(ch, scope, 0, 0);
        case WK_PROV_BIT3:   return FastTrig_ProvBit3_1CFCA00(ch, scope, 0, 0);
        case WK_PROV958_B6:  return FastTrig_Prov958Bit6_1CFC900(ch, scope, 0, 0);
        case WK_PROV_PTR388: return FastTrig_ProvPtr388_1CFC880(ch, scope, 0, 0);
        case WK_CHECK_VAR:   return EvalCheckVarDirect(ch, scope, false);
        case WK_ISEQ_VAR:    return EvalCheckVarDirect(ch, scope, true);
        default:             return true;
    }
}

__forceinline bool EvalPureWitnessChild(void* ch, uint8_t kind, void* scope) {
    if (kind == WK_NOT_PURE) {
        auto* tr = reinterpret_cast<const uint8_t*>(ch);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        if (!arr || !arr[0]) return true;
        uint8_t ik = ClassifyPureWitnessLeaf(arr[0]);
        if (ik == WK_NONE) return true;
        // Never false-reject on missing read scope for check_variable inside NOT
        if (ik == WK_CHECK_VAR || ik == WK_ISEQ_VAR) {
            void* cv = nullptr;
            if (!ResolveReadScope(scope, cv) || !cv) return true;
        }
        return !EvalPureWitnessLeaf(arr[0], ik, scope);
    }
    return EvalPureWitnessLeaf(ch, kind, scope);
}

void LearnEventWitness(EventCacheSlot& slot, const uint8_t* ev, void* scope) {
    auto* arr = *reinterpret_cast<void* const* const*>(ev + 0x40 + 0x08);
    int32_t cnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
    if (!arr || cnt < 2) {
        slot.witness_packed.store(kWitnessUnavailable, std::memory_order_relaxed);
        return;
    }
    int32_t lim = (cnt < 32) ? cnt : 32;
    bool any_candidate = false;
    uint32_t prev_w1 = slot.witness_packed.load(std::memory_order_relaxed);
    uint32_t found1 = 0, found2 = 0;
    for (int32_t i = 0; i < lim; ++i) {
        uint8_t k = ClassifyPureWitnessChild(arr[i]);
        if (k == WK_NONE) continue;
        any_candidate = true;
        if (!EvalPureWitnessChild(arr[i], k, scope)) {
            uint32_t packed = (static_cast<uint32_t>(k) << 16) | static_cast<uint32_t>(i);
            if (found1 == 0) {
                found1 = packed;
            } else {
                found2 = packed;
                break;
            }
        }
    }
    if (found1 != 0) {
        if (prev_w1 != 0 && prev_w1 != kWitnessUnavailable && prev_w1 != found1 && found2 == 0) {
            if (slot.witness2_packed.load(std::memory_order_relaxed) != prev_w1) {
                slot.witness2_packed.store(prev_w1, std::memory_order_relaxed);
            }
        } else if (found2 != 0 && slot.witness2_packed.load(std::memory_order_relaxed) != found2) {
            slot.witness2_packed.store(found2, std::memory_order_relaxed);
        }
        if (prev_w1 != found1) {
            slot.witness_packed.store(found1, std::memory_order_relaxed);
        }
        if (slot.witness_misses.load(std::memory_order_relaxed) != 0) {
            slot.witness_misses.store(0, std::memory_order_relaxed);
        }
        return;
    }
    if (!any_candidate) {
        if (prev_w1 != kWitnessUnavailable) {
            slot.witness_packed.store(kWitnessUnavailable, std::memory_order_relaxed);
        }
    } else if (prev_w1 == 0 && slot.witness_misses.load(std::memory_order_relaxed) == 0) {
        slot.witness_misses.store(1, std::memory_order_relaxed);
    }
}

bool EvalEventSlotFast(EventCacheSlot& slot, void* ev_void, void* scope, uint64_t a3, uint64_t a4, bool& out_used_fast,
                       EventSweepTier0Pruner* sweep_pruner = nullptr) {
    HOT_INC(g_fast_event_can_trig);
    if (slot.dlc_mask != 0 && !CheckEventDlcMaskExact(slot.dlc_mask)) {
        HOT_INC(g_fast_event_dlc_skips);
        return false;
    }
    uint8_t st = slot.state;
    if (st == EV_FALSE) { HOT_INC(g_fast_event_dlc_skips); return false; }
    if (st == EV_TRUE)  return true;
    if (CheckEventTier0Reject(slot, scope, sweep_pruner)) {
        HOT_INC(g_kswi_tier0_skips);
        return false;
    }

    auto* ev = reinterpret_cast<const uint8_t*>(ev_void);
    uint32_t wp = slot.witness_packed.load(std::memory_order_relaxed);
    if (wp != 0 && wp != kWitnessUnavailable) {
        auto* arr = *reinterpret_cast<void* const* const*>(ev + 0x40 + 0x08);
        int32_t cnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
        uint32_t wi = wp & 0xFFFFu;
        uint8_t  wk = static_cast<uint8_t>(wp >> 16);
        if (arr && wi < static_cast<uint32_t>(cnt) && arr[wi]) {
            if (!EvalPureWitnessChild(arr[wi], wk, scope)) {
                HOT_INC(g_event_witness_skips);
                out_used_fast = true;
                return false;
            }
        }
        uint32_t wp2 = slot.witness2_packed.load(std::memory_order_relaxed);
        if (wp2 != 0 && wp2 != kWitnessUnavailable) {
            uint32_t wi2 = wp2 & 0xFFFFu;
            uint8_t  wk2 = static_cast<uint8_t>(wp2 >> 16);
            if (arr && wi2 < static_cast<uint32_t>(cnt) && arr[wi2]) {
                if (!EvalPureWitnessChild(arr[wi2], wk2, scope)) {
                    HOT_INC(g_event_witness_skips);
                    out_used_fast = true;
                    return false;
                }
            }
        }
    }

    bool res = false;
    if (st == EV_COMPILED) {
        res = EvalCompiledTrigger(slot.trig, scope);
    } else {
        out_used_fast = false;
        res = g_orig_event_can_trigger(ev_void, scope, a3, a4);
    }

    if (!res && wp != kWitnessUnavailable) {
        thread_local uint32_t tl_witness_sample = 0;
        if (wp == 0) {
            if (slot.witness_misses.load(std::memory_order_relaxed) == 0 ||
                (++tl_witness_sample & 255u) == 0u) {
                LearnEventWitness(slot, ev, scope);
            }
        } else if ((++tl_witness_sample & 1023u) == 0u) {
            LearnEventWitness(slot, ev, scope);
        }
    }
    return res;
}

bool EvalEventCanTriggerFast(void* ev_void, void* scope, uint64_t a3, uint64_t a4, bool& out_used_fast,
                             EventSweepTier0Pruner* sweep_pruner = nullptr) {
    out_used_fast = true;
    auto* ev = reinterpret_cast<const uint8_t*>(ev_void);
    uintptr_t k = reinterpret_cast<uintptr_t>(ev_void);
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 15)) & kEventCacheMask;
    for (uint32_t probe = 0; probe < 16; ++probe) {
        EventCacheSlot& slot = g_event_cache[(idx + probe) & kEventCacheMask];
        uintptr_t cur = slot.key.load(std::memory_order_acquire);
        if (cur == k) {
            return EvalEventSlotFast(slot, ev_void, scope, a3, a4, out_used_fast, sweep_pruner);
        }
        if (cur == 0) {
            EventCacheSlot tmp{};
            tmp.dlc_mask = ComputeEventDlcMask(ev);
            uint8_t st = EV_FALLBACK;
            CompiledTrigger* ct = nullptr;
            int32_t cnt = *reinterpret_cast<const int32_t*>(ev + 0x40 + 0x14);
            if (cnt == 0) {
                st = EV_TRUE;
            } else if (ExtractEventTier0Cert(ev, scope, tmp)) {
                st = EV_FALSE;
            } else if (g_cfg.bytecode_triggers) {
                ct = GetOrCompileTrigger(const_cast<uint8_t*>(ev + 0x40), true, false);
                if (ct) {
                    if (ct->const_result == 1)      st = EV_FALSE;
                    else if (ct->const_result == 2) st = EV_TRUE;
                    else                            st = EV_COMPILED;
                }
            }
            uintptr_t expected = 0;
            if (slot.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                slot.trig             = ct;
                slot.min_year         = tmp.min_year;
                slot.max_year         = tmp.max_year;
                slot.req_tag_cid      = tmp.req_tag_cid;
                slot.forb_tag_cid     = tmp.forb_tag_cid;
                slot.forb_gflag_id    = tmp.forb_gflag_id;
                slot.forb_cflag_id    = tmp.forb_cflag_id;
                slot.dlc_mask         = tmp.dlc_mask;
                slot.req_gflag_id     = tmp.req_gflag_id;
                slot.req_cflag_id     = tmp.req_cflag_id;
                slot.req_pflag_id     = tmp.req_pflag_id;
                slot.state            = st;
                slot.req_ai           = tmp.req_ai;
                slot.req_war          = tmp.req_war;
                slot.req_subj         = tmp.req_subj;
                slot.has_tier0_guards = tmp.has_tier0_guards;
                slot.tier0_fixed_mask = tmp.tier0_fixed_mask;
                slot.witness_packed.store(0, std::memory_order_relaxed);
                slot.witness2_packed.store(0, std::memory_order_relaxed);
                slot.witness_misses.store(0, std::memory_order_relaxed);
                slot.key.store(k, std::memory_order_release);
                return EvalEventSlotFast(slot, ev_void, scope, a3, a4, out_used_fast, sweep_pruner);
            } else if (expected == 1) {
                while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            }
            if (slot.key.load(std::memory_order_acquire) == k) {
                return EvalEventSlotFast(slot, ev_void, scope, a3, a4, out_used_fast, sweep_pruner);
            }
            tmp.state = st;
            tmp.trig = ct;
            return EvalEventSlotFast(tmp, ev_void, scope, a3, a4, out_used_fast, sweep_pruner);
        } else if (cur == 1) {
            while (slot.key.load(std::memory_order_acquire) == 1) { _mm_pause(); }
            if (slot.key.load(std::memory_order_acquire) == k) {
                return EvalEventSlotFast(slot, ev_void, scope, a3, a4, out_used_fast, sweep_pruner);
            }
        }
    }
    out_used_fast = false;
    return g_orig_event_can_trigger(ev_void, scope, a3, a4);
}

bool __fastcall DetourEventCanTrigger(void* ev_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_force_native_trig || !g_cfg.fast_event_triggers || g_cfg.verify_mode || !ev_void || !scope ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return g_orig_event_can_trigger(ev_void, scope, a3, a4);
    }
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool fast_r = EvalEventCanTriggerFast(ev_void, scope, a3, a4, used_fast);
        --t_in_trig_verify;
        if (!used_fast) return fast_r;
        return VerifyTrigOrReturn("EventCanTrig", ev_void, fast_r, [&] {
            return g_orig_event_can_trigger(ev_void, scope, a3, a4);
        });
    }
    bool unused_fast = false;
    return EvalEventCanTriggerFast(ev_void, scope, a3, a4, unused_fast);
}

struct EstateCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger*       ct = nullptr;
    uint8_t                const_res = 0;
};
constexpr uint32_t kEstateCacheSize = 64;
constexpr uint32_t kEstateCacheMask = kEstateCacheSize - 1u;
alignas(64) EstateCacheSlot g_estate_valid_cache[kEstateCacheSize]{};

struct UpdEstatesFrame {
    const uint8_t* ctry           = nullptr;
    uint64_t       country_tag    = 0;
    const uint8_t* gov_ref_snap   = nullptr;
    uint64_t       gov_dq_sz_snap = 0;
    uintptr_t      estates_sz_snap = 0;
    int8_t         has_no_estates = -1;
    bool           scope_init     = false;
    bool           scope_in_use   = false;
    bool            kswi_init        = false;
    int16_t         this_cid         = -1;
    bool            is_subj          = false;
    uintptr_t       subj_type        = 0;
    int32_t         my_gov_cat       = -1;
    uintptr_t       my_relig         = 0;
    uintptr_t       my_rg            = 0;
    uintptr_t       my_cult          = 0;
    uintptr_t       my_cg            = 0;
    uintptr_t       cur_age          = 0;
    int32_t         cur_year         = 0;
    int32_t         my_cities        = 0;
    int32_t         my_owned_cnt     = 0;
    int32_t         my_adm           = 999;
    int32_t         my_dip           = 999;
    int32_t         my_mil           = 999;
    int8_t          my_fem           = -1;
    int8_t          my_con           = -1;
    int32_t         my_t0            = 999;
    int32_t         my_t1            = 999;
    int32_t         my_t2            = 999;
    int8_t          my_eoc           = 0;
    int8_t          my_rev           = 0;
    int8_t          my_war           = 0;
    int32_t         my_inst_cnt      = 0;
    uint64_t        my_inst_mask     = 0;
    const uint16_t* gf_beg           = nullptr;
    const uint16_t* gf_end           = nullptr;
    uint32_t        n_reforms        = 0;
    bool            reforms_overflow = false;
    uintptr_t       reforms[32]{};
    alignas(16) uint8_t sc[0xD0];
    UpdEstatesFrame* prev         = nullptr;
};
thread_local UpdEstatesFrame* tl_updest_frame = nullptr;

__forceinline void InitCountryEventScope(uint8_t* sc, uint64_t tag);
bool CheckEstateKswiReject(void* estate_void, uint64_t tag);
void __fastcall DetourDailyProvTbb1(void* prov_void, const int32_t* rand_table);
void __fastcall DetourCountryCheckRandomEvents(void* ctry_void, const int32_t* rand_table);

__forceinline uintptr_t ReadCountryEstatesSpan(const uint8_t* ctry) {
    if (!ctry) return 0u;
    return *reinterpret_cast<const uintptr_t*>(ctry + 0x21B8)
         - *reinterpret_cast<const uintptr_t*>(ctry + 0x21B0);
}

__forceinline void InvalidateUpdEstatesFrame(uint64_t tag) {
    if (tl_updest_frame && tl_updest_frame->country_tag == tag) {
        tl_updest_frame->has_no_estates = -1;
        tl_updest_frame->kswi_init = false;
    }
}

struct UpdEstatesFrameGuard {
    UpdEstatesFrame frame{};
    explicit UpdEstatesFrameGuard(const void* ctry_void) {
        if (ctry_void) {
            frame.ctry = reinterpret_cast<const uint8_t*>(ctry_void);
            frame.country_tag = *reinterpret_cast<const uint64_t*>(frame.ctry + 0x20);
            frame.estates_sz_snap = ReadCountryEstatesSpan(frame.ctry);
        }
        frame.prev = tl_updest_frame;
        tl_updest_frame = &frame;
    }
    ~UpdEstatesFrameGuard() {
        tl_updest_frame = frame.prev;
        if (frame.scope_init && ScopeNeedsDtor(frame.sc)) {
            g_fn_cscope_dtor(frame.sc);
        }
    }
};

struct HoistedScopeLease {
    UpdEstatesFrame* owner = nullptr;
    uint8_t*         ptr   = nullptr;
    bool             local_init = false;
    alignas(16) uint8_t local_sc[0xD0];

    __forceinline uint8_t* Acquire(uint64_t tag) {
        if (ptr) return ptr;
        if (tl_updest_frame && tl_updest_frame->country_tag == tag && !tl_updest_frame->scope_in_use) {
            owner = tl_updest_frame;
            owner->scope_in_use = true;
            if (!owner->scope_init) {
                InitCountryEventScope(owner->sc, tag);
                owner->scope_init = true;
            }
            ptr = owner->sc;
            return ptr;
        }
        InitCountryEventScope(local_sc, tag);
        local_init = true;
        ptr = local_sc;
        return ptr;
    }

    __forceinline void ResetIfDirty(uint64_t tag) {
        if (ptr && ScopeNeedsDtor(ptr)) {
            g_fn_cscope_dtor(ptr);
            InitCountryEventScope(ptr, tag);
        }
    }

    ~HoistedScopeLease() {
        if (owner) {
            if (ScopeNeedsDtor(owner->sc)) {
                g_fn_cscope_dtor(owner->sc);
                owner->scope_init = false;
            }
            owner->scope_in_use = false;
        } else if (local_init && ScopeNeedsDtor(local_sc)) {
            g_fn_cscope_dtor(local_sc);
        }
    }
};

__forceinline bool EvalNativeTriggerChildren(void* const* arr, int32_t cnt, void* sc) {
    for (int32_t i = 0; i < cnt; ++i) {
        void* ch = arr[i];
        if (!ch) continue;
        auto* vt = *reinterpret_cast<void* const* const*>(ch);
        if (!reinterpret_cast<FnTrigEval>(vt[0x30 / 8])(ch, sc, 0, 0)) return false;
    }
    return true;
}

__forceinline bool CheckHasNoEstatesCached(uint64_t tag, bool& out_ok) {
    out_ok = false;
    const uint8_t* country = nullptr;
    UpdEstatesFrame* fr = (tl_updest_frame && tl_updest_frame->ctry && tl_updest_frame->country_tag == tag)
                              ? tl_updest_frame : nullptr;
    if (fr) {
        country = fr->ctry;
    } else {
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (!cm) return false;
        int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
        int16_t cid = static_cast<int16_t>(tag >> 32);
        if (cid < 0 || cid >= ccnt) return false;
        const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
        if (!carr || !carr[cid]) return false;
        country = reinterpret_cast<const uint8_t*>(carr[cid]);
    }

    const uintptr_t cur_est_sz = ReadCountryEstatesSpan(country);
    if (fr && cur_est_sz != fr->estates_sz_snap) {
        fr->has_no_estates  = -1;
        fr->kswi_init       = false;
        fr->estates_sz_snap = cur_est_sz;
    }

    uint8_t* gov_ref = *reinterpret_cast<uint8_t* const*>(country + 0x1420);
    const uint64_t dq_sz = gov_ref ? *reinterpret_cast<const uint64_t*>(gov_ref + 0x70) : 0ULL;
    if (fr && fr->has_no_estates >= 0 && fr->gov_ref_snap == gov_ref && fr->gov_dq_sz_snap == dq_sz) {
        out_ok = true;
        return fr->has_no_estates != 0;
    }

    uint8_t* gov_ptr = gov_ref ? *reinterpret_cast<uint8_t* const*>(gov_ref + 0x10)
                               : reinterpret_cast<uint8_t*>(g_fn_get_def_gov());
    void* no_est_arg = gov_ref ? static_cast<void*>(gov_ref + 0x38)
                               : (gov_ptr ? static_cast<void*>(gov_ptr + 0x78)
                                          : static_cast<void*>(reinterpret_cast<uint8_t*>(g_fn_get_fb_gov()) + 0x58));
    const bool no_est = g_fn_gov_no_estates(no_est_arg, 0);
    if (fr) {
        fr->gov_ref_snap    = gov_ref;
        fr->gov_dq_sz_snap  = dq_sz;
        fr->estates_sz_snap = cur_est_sz;
        fr->has_no_estates  = no_est ? 1 : 0;
    }
    out_ok = true;
    return no_est;
}

void __fastcall DetourValidateReforms(void* gov_void, uint64_t country_tag, uint8_t a3, uint8_t a4);
bool CheckAllReformsValidReadOnly(void* gov_void, uint64_t country_tag);
bool EvalEstateIsValidFast(void* estate_void, uint64_t tag, bool& out_used_fast, bool& out_kswi_rejected);
void __fastcall DetourEstateUpdatePriv(void* est_void, uint64_t tag, uint8_t flag_r8);

// + J2d: 100% bit-exact daily (a2 == 0 && a3 == 0) AND monthly empty-estate
// (a2 != 0 && a3 == 0 && total <= 1 && n_est == 0 && ctry+0x1280->+0x78->+0x10 == nullptr)
// live-country UpdateEstates fast-path. Proven from eu4.exe +0x37C730..+0x37D690.
static bool TryDailyUpdEstatesFastPath(void* ctry_void, uint8_t a2) {
    if (!ctry_void || eu4::RVA_g_EstateDb == 0u ||
        !g_orig_estate_is_valid || !g_orig_estate_update_priv || !g_orig_validate_reforms) {
        return false;
    }
    const auto* c = reinterpret_cast<const uint8_t*>(ctry_void);
    if (*reinterpret_cast<const int32_t*>(c + 0x1344u) == 0 && c[0x26u] != 7u) {
        return false;
    }
    uint8_t* gov_ref = *reinterpret_cast<uint8_t* const*>(c + 0x1420u);
    if (!gov_ref) return false;

    const uint8_t* db = *reinterpret_cast<const uint8_t* const*>(g_eu4_base + eu4::RVA_g_EstateDb);
    if (!db) return false;
    const int32_t total = *reinterpret_cast<const int32_t*>(db + 0x18u);
    auto* arr_beg = *reinterpret_cast<void* const* const*>(db + 0x00u);
    auto* arr_end = *reinterpret_cast<void* const* const*>(db + 0x08u);
    if (total < 1 || !arr_beg || arr_end < arr_beg || static_cast<int64_t>(total) > (arr_end - arr_beg)) {
        return false;
    }

    const uintptr_t eb = *reinterpret_cast<const uintptr_t*>(c + 0x21B0u);
    const uintptr_t ee = *reinterpret_cast<const uintptr_t*>(c + 0x21B8u);
    const size_t n_est = (ee > eb) ? ((ee - eb) / 0xA8u) : 0u;

    if (a2 != 0u) {
        // Monthly fast-path: proven from +0x37C8AE->+0x37CB59->+0x37CF12->+0x37D357->+0x37D426->+0x37D668:
        // when total <= 1, n_est == 0, and ctry+0x1280->+0x78->+0x10 == nullptr, vanilla skips loyalty drift
        // & coup check completely and does nothing else after ValidateReforms.
        if (total > 1 || n_est != 0u) return false;
        const auto* p1 = *reinterpret_cast<const uint8_t* const*>(c + 0x1280u);
        const auto* p2 = p1 ? *reinterpret_cast<const uint8_t* const*>(p1 + 0x78u) : nullptr;
        const auto* p3 = p2 ? *reinterpret_cast<const uint8_t* const*>(p2 + 0x10u) : nullptr;
        if (p3 != nullptr) return false;
    }

    const uint64_t tag = *reinterpret_cast<const uint64_t*>(c + 0x20u);

    // Step 1: Read-only reform validation (zero mutations on failure -> bail to vanilla).
    if (!CheckAllReformsValidReadOnly(gov_ref + 0x38u, tag)) {
        return false;
    }

    if (a2 != 0u) {
        // Re-verify empty estates post-check (total <= 1 && n_est == 0 && no coup check).
        HOT_INC(g_valref_fast);
        HOT_INC(g_upd_estates_daily_fast);
        return true;
    }

    // Snapshot owned estate definitions into L1 stack buffer for O(n_est) compare.
    void* owned_defs[32];
    const bool use_stack_defs = (n_est <= 32u);
    if (use_stack_defs) {
        for (size_t k = 0; k < n_est; ++k) {
            owned_defs[k] = *reinterpret_cast<void* const*>(eb + k * 0xA8u + 0x10u);
        }
    }

    // Step 2: Verify every estate definition i = 1..total-1 matches current membership.
    for (int32_t i = 1; i < total; ++i) {
        void* est_def = arr_beg[i];
        if (!est_def) return false;
        bool used_fast = false;
        bool kswi_rej  = false;
        const bool is_valid = EvalEstateIsValidFast(est_def, tag, used_fast, kswi_rej);
        bool has_est = false;
        if (use_stack_defs) {
            for (size_t k = 0; k < n_est; ++k) {
                if (owned_defs[k] == est_def) { has_est = true; break; }
            }
        } else {
            const uintptr_t cur_eb = *reinterpret_cast<const uintptr_t*>(c + 0x21B0u);
            const uintptr_t cur_ee = *reinterpret_cast<const uintptr_t*>(c + 0x21B8u);
            for (uintptr_t p = cur_eb; p + 0xA8u <= cur_ee; p += 0xA8u) {
                if (*reinterpret_cast<void* const*>(p + 0x10u) == est_def) { has_est = true; break; }
            }
        }
        if (is_valid != has_est) {
            return false; // Estate gained or lost -> bail to vanilla with 0 mutations!
        }
    }

    // All reforms valid & estate membership unchanged -> commit valref fast count and update privileges in-place.
    HOT_INC(g_valref_fast);
    for (size_t k = 0; k < n_est; ++k) {
        uint8_t* ecur = *reinterpret_cast<uint8_t* const*>(c + 0x21B0u) + k * 0xA8u;
        DetourEstateUpdatePriv(ecur, *reinterpret_cast<const uint64_t*>(c + 0x20u), 0u);
    }
    HOT_INC(g_upd_estates_daily_fast);
    return true;
}

void __fastcall DetourCtryUpdEstates(void* ctry_void, uint8_t a2, uint8_t a3) {
    // 100% bit-exact dead-country empty-estates early return (proven from 0x37C773->0x37D32C->0x37D426->0x37D668).
    // 100% bit-exact live-country has_no_estates + empty-estates early return (proven from 0x37C7ED->0x7B2940->0x37C8C0->0x723120->0x37D668).
    // Avoids estate loop, std::map alloc/free, and spurious g_ai_fm_epoch invalidation on zero-estate countries!
    if (!g_cfg.verify_mode && ctry_void != nullptr) {
        const auto* c = reinterpret_cast<const uint8_t*>(ctry_void);
        const bool estates_empty = (*reinterpret_cast<const uintptr_t*>(c + 0x21B0u) ==
                                    *reinterpret_cast<const uintptr_t*>(c + 0x21B8u));
        if (estates_empty) {
            if (*reinterpret_cast<const int32_t*>(c + 0x1344u) == 0 && c[0x26u] != 7u) {
                bool early_ret = (a2 == 0u);
                if (!early_ret) {
                    const auto* p1 = *reinterpret_cast<const uint8_t* const*>(c + 0x1280u);
                    const auto* p2 = p1 ? *reinterpret_cast<const uint8_t* const*>(p1 + 0x78u) : nullptr;
                    const auto* p3 = p2 ? *reinterpret_cast<const uint8_t* const*>(p2 + 0x10u) : nullptr;
                    early_ret = (p3 == nullptr);
                }
                if (early_ret) {
                    g_upd_estates_dead_skips.fetch_add(1u, std::memory_order_relaxed);
                    return;
                }
            } else if (g_fn_gov_no_estates != nullptr && g_orig_validate_reforms != nullptr) {
                uint8_t* gov_ref = *reinterpret_cast<uint8_t* const*>(c + 0x1420u);
                if (gov_ref != nullptr && g_fn_gov_no_estates(gov_ref + 0x38u, 0)) {
                    // Run exact vanilla Gov_7B2940 reform validation first (may remove invalid reforms).
                    const uint64_t tag = *reinterpret_cast<const uint64_t*>(c + 0x20u);
                    DetourValidateReforms(gov_ref + 0x38u, tag, 0u, 1u);
                    // Re-verify post-validation: gov_ref valid, estates still empty, still has_no_estates.
                    // Because CEstate::IsValid (+0x723120) checks g_fn_gov_no_estates on entry and returns false,
                    // and CCountry_FindEstate (+0x37BF20) returns nullptr on empty estates, vanilla does nothing else.
                    gov_ref = *reinterpret_cast<uint8_t* const*>(c + 0x1420u);
                    if (gov_ref != nullptr &&
                        *reinterpret_cast<const uintptr_t*>(c + 0x21B0u) == *reinterpret_cast<const uintptr_t*>(c + 0x21B8u) &&
                        g_fn_gov_no_estates(gov_ref + 0x38u, 0)) {
                        g_upd_estates_live_noest_skips.fetch_add(1u, std::memory_order_relaxed);
                        return;
                    }
                }
            }
        }
    }
    UpdEstatesFrameGuard guard(ctry_void);
    struct SimUpdEstatesGuard {
        SimUpdEstatesGuard() { eu4_simcache::BeginUpdEstatesScope(); }
        ~SimUpdEstatesGuard() { eu4_simcache::EndUpdEstatesScope(); }
    } sim_est_guard;
    const bool try_daily_fast =
        (a3 == 0u && !g_cfg.verify_mode && !g_cfg.verify_rk &&
         !t_force_native_trig && g_cfg.fast_event_triggers &&
         !AnyFlatBypass() && FastGetLocalVarDepth() == 0);
    if (g_cfg.log_bench) {
        thread_local uint32_t tl_ue_n = 0;
        const bool sample = ((++tl_ue_n & 15u) == 0u);
        if (sample) {
            LARGE_INTEGER q0{}, q1{};
            QueryPerformanceCounter(&q0);
            if (!try_daily_fast || !TryDailyUpdEstatesFastPath(ctry_void, a2)) {
                g_orig_ctry_upd_estates(ctry_void, a2, a3);
            }
            QueryPerformanceCounter(&q1);
            eu4_simcache::RecordUpdEstatesQpc(q1.QuadPart - q0.QuadPart, true);
            return;
        }
        eu4_simcache::RecordUpdEstatesQpc(0, false);
    }
    if (!try_daily_fast || !TryDailyUpdEstatesFastPath(ctry_void, a2)) {
        g_orig_ctry_upd_estates(ctry_void, a2, a3);
    }
}

bool EvalEstateIsValidFast(void* estate_void, uint64_t tag, bool& out_used_fast, bool& out_kswi_rejected) {
    out_used_fast = true;
    out_kswi_rejected = false;
    auto* est = reinterpret_cast<uint8_t*>(estate_void);

    bool ok_ne = false;
    if (CheckHasNoEstatesCached(tag, ok_ne)) {
        HOT_INC(g_estate_isvalid_fast);
        return false;
    }
    if (!ok_ne) {
        out_used_fast = false;
        return g_orig_estate_is_valid(estate_void, tag);
    }

    const int32_t cnt = *reinterpret_cast<const int32_t*>(est + 0x3CC);
    if (cnt <= 0) {
        HOT_INC(g_estate_isvalid_fast);
        HOT_INC(g_estate_isvalid_const);
        return true;
    }

    if (CheckEstateKswiReject(estate_void, tag)) {
        out_kswi_rejected = true;
        HOT_INC(g_estate_isvalid_fast);
        HOT_INC(g_estate_kswi_rejects);
        return false;
    }

    if (!g_cfg.bytecode_triggers) {
        void* const* arr = *reinterpret_cast<void* const* const*>(est + 0x3C0);
        if (!arr) {
            out_used_fast = false;
            return g_orig_estate_is_valid(estate_void, tag);
        }
        HoistedScopeLease lease;
        uint8_t* sc = lease.Acquire(tag);
        const bool res = EvalNativeTriggerChildren(arr, cnt, sc);
        HOT_INC(g_estate_isvalid_fast);
        return res;
    }

    uintptr_t k = reinterpret_cast<uintptr_t>(estate_void);
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 6)) & kEstateCacheMask;
    EstateCacheSlot& es = g_estate_valid_cache[idx];
    CompiledTrigger* ct = nullptr;
    uint8_t cres = 0;

    if (es.key.load(std::memory_order_acquire) == k) {
        cres = es.const_res;
        ct   = es.ct;
    } else {
        ct = GetOrCompileTrigger(est + 0x3B8, true, true);
        if (ct) cres = ct->const_result;
        uintptr_t expected = 0;
        if (es.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
            es.ct = ct;
            es.const_res = cres;
            es.key.store(k, std::memory_order_release);
        }
    }

    if (cres == 1) {
        HOT_INC(g_estate_isvalid_fast);
        HOT_INC(g_estate_isvalid_const);
        return false;
    }
    if (cres == 2) {
        HOT_INC(g_estate_isvalid_fast);
        HOT_INC(g_estate_isvalid_const);
        return true;
    }
    if (!ct) {
        out_used_fast = false;
        return g_orig_estate_is_valid(estate_void, tag);
    }

    HoistedScopeLease lease;
    uint8_t* sc = lease.Acquire(tag);
    bool res = EvalCompiledTrigger(ct, sc);
    HOT_INC(g_estate_isvalid_fast);
    return res;
}

bool __fastcall DetourEstateIsValid(void* estate_void, uint64_t tag) {
    if (t_force_native_trig || !g_cfg.fast_event_triggers ||
        g_cfg.verify_mode || !estate_void || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return g_orig_estate_is_valid(estate_void, tag);
    }
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used_fast = false;
        bool kswi_rej = false;
        bool fast_r = EvalEstateIsValidFast(estate_void, tag, used_fast, kswi_rej);
        --t_in_trig_verify;
        if (!kswi_rej && !used_fast) return fast_r;
        return VerifyTrigOrReturn(kswi_rej ? "EstateKSWI" : "EstateIsValid",
                                  estate_void, kswi_rej ? false : fast_r, [&] {
            return g_orig_estate_is_valid(estate_void, tag);
        });
    }
    bool unused_fast = false;
    bool unused_kswi = false;
    return EvalEstateIsValidFast(estate_void, tag, unused_fast, unused_kswi);
}

struct PrivTrigCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger* ct = nullptr;
    uint8_t const_res = 0;
};
constexpr uint32_t kPrivTrigCacheSz = 1024;
PrivTrigCacheSlot g_priv_trig_cache[kPrivTrigCacheSz]{};

__forceinline void GetOrCachePrivIsValid(uint8_t* priv, CompiledTrigger*& out_ct, uint8_t& out_cres) {
    const uintptr_t k = reinterpret_cast<uintptr_t>(priv);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 5) * 0x9E3779B1u) & (kPrivTrigCacheSz - 1u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        PrivTrigCacheSlot& sl = g_priv_trig_cache[(base_idx + probe) & (kPrivTrigCacheSz - 1u)];
        uintptr_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == k) {
            out_ct = sl.ct;
            out_cres = sl.const_res;
            return;
        }
        if (cur == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                const int32_t cnt = *reinterpret_cast<const int32_t*>(priv + 0x59C);
                if (cnt <= 0) {
                    out_ct = nullptr;
                    out_cres = 2u;
                } else {
                    out_ct = GetOrCompileTrigger(priv + 0x588, true, true);
                    out_cres = out_ct ? out_ct->const_result : 0u;
                }
                sl.ct = out_ct;
                sl.const_res = out_cres;
                sl.key.store(k, std::memory_order_release);
                return;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) {
                out_ct = sl.ct;
                out_cres = sl.const_res;
                return;
            }
        }
    }
    const int32_t cnt = *reinterpret_cast<const int32_t*>(priv + 0x59C);
    if (cnt <= 0) { out_ct = nullptr; out_cres = 2u; }
    else { out_ct = GetOrCompileTrigger(priv + 0x588, true, true); out_cres = out_ct ? out_ct->const_result : 0u; }
}

__declspec(noinline) void DetourEstateUpdatePrivSlow(void* est_void, uint64_t tag, uint8_t flag_r8) {
    auto* est = reinterpret_cast<const uint8_t*>(est_void);
    if (t_force_native_trig || !g_cfg.fast_event_triggers ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        HOT_INC(g_estpriv_fbk);
        InvalidateUpdEstatesFrame(tag);
        g_orig_estate_update_priv(est_void, tag, flag_r8);
        return;
    }

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        HOT_INC(g_estpriv_fbk);
        InvalidateUpdEstatesFrame(tag);
        g_orig_estate_update_priv(est_void, tag, flag_r8);
        return;
    }
    const int32_t cur_date = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
    const uint8_t* head = *reinterpret_cast<const uint8_t* const*>(est + 0x90);
    if (!head) {
        HOT_INC(g_estpriv_fbk);
        InvalidateUpdEstatesFrame(tag);
        g_orig_estate_update_priv(est_void, tag, flag_r8);
        return;
    }

    const bool use_bc = g_cfg.bytecode_triggers;
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    FlatTable* rd_tbl = (use_bc && g_country_tables && cid >= 0 && cid < kMaxCountries) ? &g_country_tables[cid] : nullptr;
    if (rd_tbl) {
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
        const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
        if (carr && cid < ccnt && carr[cid]) {
            EnsureImported(rd_tbl, reinterpret_cast<void*>(carr[cid] + eu4::OFF_Country_Variables));
        }
    }

    bool all_ok = true;
    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(head);
    uint32_t guard = 0;

    {
        HoistedScopeLease lease;
        while (node && node[0x19] == 0) {
            if (++guard > 256u) { all_ok = false; break; }
            if (*reinterpret_cast<const int32_t*>(node + 0x28) == cur_date) {
                all_ok = false;
                break;
            }
            auto* priv = *reinterpret_cast<uint8_t* const*>(node + 0x20);
            if (priv && (flag_r8 == 0 || priv[0x880] != 0)) {
                if (use_bc) {
                    CompiledTrigger* ct = nullptr;
                    uint8_t cres = 0;
                    GetOrCachePrivIsValid(priv, ct, cres);
                    if (cres == 1u) {
                        all_ok = false;
                        break;
                    }
                    if (cres == 0u) {
                        if (!ct) { all_ok = false; break; }
                        uint8_t* sc = lease.Acquire(tag);
                        IsolatedScopeGuard iso;
                        bool pass = false;
                        JitTrigFn tj = ct->jit_fn.load(std::memory_order_acquire);
                        if (tj) {
                            if (ct->has_native_trig && HasAnyDirtyBatch()) {
                                FlushDirtyEstatesInternal("est_priv_jit", 0);
                            }
                            HOT_INC(g_trig_jit_calls);
                            pass = tj(rd_tbl, sc, &g_jit_runtime);
                        } else {
                            pass = EvalCompiledTrigger(ct, sc);
                        }
                        lease.ResetIfDirty(tag);
                        if (!pass) { all_ok = false; break; }
                    }
                } else {
                    const int32_t cnt = *reinterpret_cast<const int32_t*>(priv + 0x59C);
                    if (cnt > 0) {
                        void* const* arr = *reinterpret_cast<void* const* const*>(priv + 0x590);
                        if (!arr) { all_ok = false; break; }
                        uint8_t* sc = lease.Acquire(tag);
                        const bool pass = EvalNativeTriggerChildren(arr, cnt, sc);
                        lease.ResetIfDirty(tag);
                        if (!pass) { all_ok = false; break; }
                    }
                }
            }
            const uint8_t* right = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
            if (right && right[0x19] == 0) {
                node = right;
                while (true) {
                    const uint8_t* left = *reinterpret_cast<const uint8_t* const*>(node);
                    if (!left || left[0x19] != 0) break;
                    node = left;
                }
            } else {
                const uint8_t* par = *reinterpret_cast<const uint8_t* const*>(node + 0x08);
                while (par && par[0x19] == 0 && node == *reinterpret_cast<const uint8_t* const*>(par + 0x10)) {
                    node = par;
                    par = *reinterpret_cast<const uint8_t* const*>(par + 0x08);
                }
                node = par;
            }
        }
    }

    if (all_ok) {
        HOT_INC(g_estpriv_fast);
        if (g_cfg.verify_rk) {
            const uint64_t before_cnt = *reinterpret_cast<const uint64_t*>(est + 0x98);
            InvalidateUpdEstatesFrame(tag);
            g_orig_estate_update_priv(est_void, tag, flag_r8);
            const uint64_t after_cnt = *reinterpret_cast<const uint64_t*>(est + 0x98);
            if (after_cnt != before_cnt) {
                RecordTrigVerify("EstateUpdPriv", est_void, true, false);
            }
            return;
        }
        return;
    }

    HOT_INC(g_estpriv_fbk);
    InvalidateUpdEstatesFrame(tag);
    g_orig_estate_update_priv(est_void, tag, flag_r8);
}

void __fastcall DetourEstateUpdatePriv(void* est_void, uint64_t tag, uint8_t flag_r8) {
    if (!est_void) {
        InvalidateUpdEstatesFrame(tag);
        g_orig_estate_update_priv(est_void, tag, flag_r8);
        return;
    }
    if (*reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(est_void) + 0x98) == 0) {
        HOT_INC(g_estpriv_empty);
        return;
    }
    DetourEstateUpdatePrivSlow(est_void, tag, flag_r8);
}

struct TrigModCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger* ct_pot = nullptr;
    CompiledTrigger* ct_trg = nullptr;
    uint8_t cres_pot = 0;
    uint8_t cres_trg = 0;
};
constexpr uint32_t kTrigModCacheSz = 4096;
TrigModCacheSlot g_trigmod_cache[kTrigModCacheSz]{};

struct TrigModPassMemo {
    const void* tm = nullptr;
    uint64_t tag = 0;
    uint64_t pass_id = 0;
    bool res = false;
};
constexpr uint32_t kTrigModMemoSz = 1024;
thread_local TrigModPassMemo tl_tm_memo[kTrigModMemoSz]{};
thread_local uint64_t tl_tm_pass_id = 0;
thread_local int32_t  tl_tm_active = 0;
thread_local uint64_t tl_tm_mut_epoch = 0;

void __fastcall DetourUpdateTriggeredMods(void* ctry, uint8_t flag);

__forceinline void GetOrCacheTrigMod(void* tm_void, CompiledTrigger*& ct_pot, uint8_t& cres_pot,
                                     CompiledTrigger*& ct_trg, uint8_t& cres_trg) {
    const uintptr_t k = reinterpret_cast<uintptr_t>(tm_void);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 5) * 0x9E3779B1u) & (kTrigModCacheSz - 1u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        TrigModCacheSlot& sl = g_trigmod_cache[(base_idx + probe) & (kTrigModCacheSz - 1u)];
        uintptr_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == k) {
            ct_pot = sl.ct_pot; cres_pot = sl.cres_pot;
            ct_trg = sl.ct_trg; cres_trg = sl.cres_trg;
            return;
        }
        if (cur == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                auto* tb = reinterpret_cast<uint8_t*>(tm_void);
                const int32_t c1 = *reinterpret_cast<const int32_t*>(tb + 0x18C);
                if (c1 <= 0) { cres_pot = 2u; ct_pot = nullptr; }
                else { ct_pot = GetOrCompileTrigger(tb + 0x178, true, true); cres_pot = ct_pot ? ct_pot->const_result : 0u; }
                const int32_t c2 = *reinterpret_cast<const int32_t*>(tb + 0x204);
                if (c2 <= 0) { cres_trg = 2u; ct_trg = nullptr; }
                else { ct_trg = GetOrCompileTrigger(tb + 0x1F0, true, true); cres_trg = ct_trg ? ct_trg->const_result : 0u; }
                sl.ct_pot = ct_pot; sl.cres_pot = cres_pot;
                sl.ct_trg = ct_trg; sl.cres_trg = cres_trg;
                sl.key.store(k, std::memory_order_release);
                return;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) {
                ct_pot = sl.ct_pot; cres_pot = sl.cres_pot;
                ct_trg = sl.ct_trg; cres_trg = sl.cres_trg;
                return;
            }
        }
    }
    auto* tb = reinterpret_cast<uint8_t*>(tm_void);
    const int32_t c1 = *reinterpret_cast<const int32_t*>(tb + 0x18C);
    if (c1 <= 0) { cres_pot = 2u; ct_pot = nullptr; }
    else { ct_pot = GetOrCompileTrigger(tb + 0x178, true, true); cres_pot = ct_pot ? ct_pot->const_result : 0u; }
    const int32_t c2 = *reinterpret_cast<const int32_t*>(tb + 0x204);
    if (c2 <= 0) { cres_trg = 2u; ct_trg = nullptr; }
    else { ct_trg = GetOrCompileTrigger(tb + 0x1F0, true, true); cres_trg = ct_trg ? ct_trg->const_result : 0u; }
}

bool EvalCTrigModFast(void* tm_void, uint64_t tag, bool& out_used_fast) {
    out_used_fast = true;
    CompiledTrigger* ct_pot = nullptr;
    CompiledTrigger* ct_trg = nullptr;
    uint8_t cres_pot = 0, cres_trg = 0;
    GetOrCacheTrigMod(tm_void, ct_pot, cres_pot, ct_trg, cres_trg);

    if (cres_pot == 1u || cres_trg == 1u) { HOT_INC(g_trigmod_fast); return false; }
    if (cres_pot == 2u && cres_trg == 2u) { HOT_INC(g_trigmod_fast); return true; }
    if ((cres_pot == 0u && !ct_pot) || (cres_trg == 0u && !ct_trg)) {
        out_used_fast = false;
        HOT_INC(g_trigmod_fbk);
        return g_orig_trigmod_eval(tm_void, tag);
    }

    const int16_t cid = static_cast<int16_t>(tag >> 32);
    FlatTable* rd_tbl = (g_country_tables && cid >= 0 && cid < kMaxCountries) ? &g_country_tables[cid] : nullptr;
    if (rd_tbl) {
        uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
        const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
        if (carr && cid < ccnt && carr[cid]) {
            EnsureImported(rd_tbl, reinterpret_cast<void*>(carr[cid] + eu4::OFF_Country_Variables));
        }
    }

    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, tag);
    IsolatedScopeGuard iso;
    bool res = true;
    if (cres_pot == 0u) {
        JitTrigFn tj = ct_pot->jit_fn.load(std::memory_order_acquire);
        if (tj) {
            if (ct_pot->has_native_trig && HasAnyDirtyBatch()) {
                FlushDirtyEstatesInternal("trigmod_pot_jit", 0);
            }
            HOT_INC(g_trig_jit_calls);
            res = tj(rd_tbl, sc, &g_jit_runtime);
        } else {
            res = EvalCompiledTrigger(ct_pot, sc);
        }
    }
    if (res && cres_trg == 0u) {
        JitTrigFn tj = ct_trg->jit_fn.load(std::memory_order_acquire);
        if (tj) {
            if (ct_trg->has_native_trig && HasAnyDirtyBatch()) {
                FlushDirtyEstatesInternal("trigmod_trg_jit", 0);
            }
            HOT_INC(g_trig_jit_calls);
            res = tj(rd_tbl, sc, &g_jit_runtime);
        } else {
            res = EvalCompiledTrigger(ct_trg, sc);
        }
    }
    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
    HOT_INC(g_trigmod_fast);
    return res;
}

bool __fastcall DetourCTrigModEval(void* tm_void, uint64_t tag) {
    if (!tm_void) return false;
    if (tl_tm_active > 0 && !g_cfg.verify_mode) {
        const uint32_t midx = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(tm_void) >> 5) * 0x9E3779B1u) & (kTrigModMemoSz - 1u);
        TrigModPassMemo& mm = tl_tm_memo[midx];
        if (mm.tm == tm_void && mm.tag == tag && mm.pass_id == tl_tm_pass_id) {
            if (g_cfg.verify_rk) {
                bool orig_r = g_orig_trigmod_eval(tm_void, tag);
                RecordTrigVerify("CTrigModMemo", tm_void, mm.res, orig_r);
                return orig_r;
            }
            HOT_INC(g_trigmod_memo);
            return mm.res;
        }
    }
    if (t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        HOT_INC(g_trigmod_fbk);
        bool orig_r = g_orig_trigmod_eval(tm_void, tag);
        if (tl_tm_active > 0) {
            const uint32_t midx = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(tm_void) >> 5) * 0x9E3779B1u) & (kTrigModMemoSz - 1u);
            tl_tm_memo[midx] = {tm_void, tag, tl_tm_pass_id, orig_r};
        }
        return orig_r;
    }
    if (g_cfg.verify_rk) {
        bool used_fast = false;
        bool fast_r = EvalCTrigModFast(tm_void, tag, used_fast);
        bool orig_r = g_orig_trigmod_eval(tm_void, tag);
        if (used_fast) RecordTrigVerify("CTrigModEval", tm_void, fast_r, orig_r);
        if (tl_tm_active > 0) {
            const uint32_t midx = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(tm_void) >> 5) * 0x9E3779B1u) & (kTrigModMemoSz - 1u);
            tl_tm_memo[midx] = {tm_void, tag, tl_tm_pass_id, orig_r};
        }
        return orig_r;
    }
    bool unused_fast = false;
    bool res = EvalCTrigModFast(tm_void, tag, unused_fast);
    if (tl_tm_active > 0) {
        const uint32_t midx = static_cast<uint32_t>((reinterpret_cast<uintptr_t>(tm_void) >> 5) * 0x9E3779B1u) & (kTrigModMemoSz - 1u);
        tl_tm_memo[midx] = {tm_void, tag, tl_tm_pass_id, res};
    }
    return res;
}

__forceinline void InitCountryEventScope(uint8_t* sc, uint64_t tag) {
    memset(sc, 0, 0xD0);
    *reinterpret_cast<uintptr_t*>(sc + 0x00) = g_eu4_base + eu4::RVA_Vtbl_CEventScope;
    *reinterpret_cast<int32_t*>(sc + 0x08)   = 0x165;
    *reinterpret_cast<void**>(sc + 0x10)     = sc;
    *reinterpret_cast<void**>(sc + 0x18)     = sc;
    *reinterpret_cast<void**>(sc + 0x20)     = sc;
    *reinterpret_cast<int32_t*>(sc + 0x28)   = 0;
    *reinterpret_cast<uint64_t*>(sc + 0x2C)  = tag;
    *reinterpret_cast<int32_t*>(sc + 0x34)   = 1;
    *reinterpret_cast<uint16_t*>(sc + 0x44)  = 0x2D2D;
    *reinterpret_cast<uint32_t*>(sc + 0x46)  = 0x2D;
    *reinterpret_cast<uint16_t*>(sc + 0x4A)  = 0;
}

__forceinline void InitProvEventScope(uint8_t* sc, int32_t pid) {
    memset(sc, 0, 0xD0);
    *reinterpret_cast<uintptr_t*>(sc + 0x00) = g_eu4_base + eu4::RVA_Vtbl_CEventScope;
    *reinterpret_cast<int32_t*>(sc + 0x08)   = 0x165;
    *reinterpret_cast<void**>(sc + 0x10)     = sc;
    *reinterpret_cast<void**>(sc + 0x18)     = sc;
    *reinterpret_cast<void**>(sc + 0x20)     = sc;
    *reinterpret_cast<int32_t*>(sc + 0x28)   = pid;
    *reinterpret_cast<uint16_t*>(sc + 0x2C)  = 0x2D2D;
    *reinterpret_cast<uint32_t*>(sc + 0x2E)  = 0x2D;
    *reinterpret_cast<uint16_t*>(sc + 0x32)  = 0;
    *reinterpret_cast<int32_t*>(sc + 0x34)   = 1;
    *reinterpret_cast<uint16_t*>(sc + 0x44)  = 0x2D2D;
    *reinterpret_cast<uint32_t*>(sc + 0x46)  = 0x2D;
    *reinterpret_cast<uint16_t*>(sc + 0x4A)  = 0;
}

constexpr uint16_t kReformDepCoarseFlags = 1u << 0;
constexpr uint16_t kReformDepCoarseVars  = 1u << 1;
constexpr uint16_t kReformDepCoarseMods  = 1u << 2;
constexpr uint16_t kReformDepInsts       = 1u << 3;
constexpr uint16_t kReformDepIdeas       = 1u << 4;
constexpr uint16_t kReformDepAbsolutism  = 1u << 5;
constexpr uint16_t kReformDepNumCities   = 1u << 6;
constexpr uint16_t kReformDepYear        = 1u << 7;
constexpr uint16_t kReformDepAge         = 1u << 8;
constexpr uint16_t kReformDepRevTarget   = 1u << 9;
constexpr uint16_t kReformDepOverlordRev = 1u << 10;
constexpr uint16_t kReformDepCapScope    = 1u << 11;

struct ReformExactDeps {
    uint16_t  deps = 0;
    uint8_t   var_cnt = 0;
    uint8_t   cflag_cnt = 0;
    uint8_t   gflag_cnt = 0;
    uint8_t   mod_cnt = 0;
    uint8_t   cap_var_cnt = 0;
    uint16_t  var_ids[16]{};
    uint16_t  cflag_ids[8]{};
    uint16_t  gflag_ids[8]{};
    uintptr_t mod_defs[8]{};
    uint16_t  cap_var_ids[4]{};
};

static inline void ReformAddVarId(ReformExactDeps& d, uint16_t id) noexcept {
    if (id == 0u) { d.deps |= kReformDepCoarseVars; return; }
    for (uint8_t i = 0; i < d.var_cnt; ++i) {
        if (d.var_ids[i] == id) return;
    }
    if (d.var_cnt < 16u) d.var_ids[d.var_cnt++] = id;
    else d.deps |= kReformDepCoarseVars;
}

static inline void ReformAddCFlagId(ReformExactDeps& d, uint16_t id) noexcept {
    if (id == 0xFFFFu) { d.deps |= kReformDepCoarseFlags; return; }
    for (uint8_t i = 0; i < d.cflag_cnt; ++i) {
        if (d.cflag_ids[i] == id) return;
    }
    if (d.cflag_cnt < 8u) d.cflag_ids[d.cflag_cnt++] = id;
    else d.deps |= kReformDepCoarseFlags;
}

static inline void ReformAddGFlagId(ReformExactDeps& d, uint16_t id) noexcept {
    if (id == 0xFFFFu) { d.deps |= kReformDepCoarseFlags; return; }
    for (uint8_t i = 0; i < d.gflag_cnt; ++i) {
        if (d.gflag_ids[i] == id) return;
    }
    if (d.gflag_cnt < 8u) d.gflag_ids[d.gflag_cnt++] = id;
    else d.deps |= kReformDepCoarseFlags;
}

static inline void ReformAddModDef(ReformExactDeps& d, uintptr_t md) noexcept {
    if (md == 0u) { d.deps |= kReformDepCoarseMods; return; }
    for (uint8_t i = 0; i < d.mod_cnt; ++i) {
        if (d.mod_defs[i] == md) return;
    }
    if (d.mod_cnt < 8u) d.mod_defs[d.mod_cnt++] = md;
    else d.deps |= kReformDepCoarseMods;
}

static inline bool ReformAddCapVarId(ReformExactDeps& d, uint16_t id) noexcept {
    if (id == 0u) return false;
    for (uint8_t i = 0; i < d.cap_var_cnt; ++i) {
        if (d.cap_var_ids[i] == id) return true;
    }
    if (d.cap_var_cnt < 4u) {
        d.cap_var_ids[d.cap_var_cnt++] = id;
        return true;
    }
    return false;
}

static inline bool MergeReformExactDeps(ReformExactDeps& dst, const ReformExactDeps& src) noexcept {
    dst.deps |= src.deps;
    for (uint8_t i = 0; i < src.var_cnt; ++i)   ReformAddVarId(dst, src.var_ids[i]);
    for (uint8_t i = 0; i < src.cflag_cnt; ++i) ReformAddCFlagId(dst, src.cflag_ids[i]);
    for (uint8_t i = 0; i < src.gflag_cnt; ++i) ReformAddGFlagId(dst, src.gflag_ids[i]);
    for (uint8_t i = 0; i < src.mod_cnt; ++i)   ReformAddModDef(dst, src.mod_defs[i]);
    for (uint8_t i = 0; i < src.cap_var_cnt; ++i) {
        if (!ReformAddCapVarId(dst, src.cap_var_ids[i])) return false;
    }
    return true;
}

struct GovRefCacheSlot {
    std::atomic<uintptr_t> key{0};
    CompiledTrigger* ct_pot = nullptr;
    CompiledTrigger* ct_val = nullptr;
    uint8_t cres_pot = 0;
    uint8_t cres_val = 0;
    uint8_t pure_local = 0;
    ReformExactDeps exact{};
};
constexpr uint32_t kGovRefCacheSz = 1024;
GovRefCacheSlot g_govref_cache[kGovRefCacheSz]{};

static bool IsPureOverlordSubTrig(void* trig, int depth) noexcept {
    if (!trig) return true;
    if (depth > 6) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    if (IsAndTriggerVtbl(vt) || vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap) {
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (cnt < 0 || cnt > 64 || (cnt > 0 && !arr)) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsPureOverlordSubTrig(arr[i], depth + 1)) return false;
        }
        return true;
    }
    return vt == g_vtbl_trig_always ||
           (g_vtbl_trig_is_revolutionary != 0 && vt == g_vtbl_trig_is_revolutionary);
}

static bool IsPureCapitalSubTrig(void* trig, int depth, ReformExactDeps& out) noexcept {
    if (!trig) return true;
    if (depth > 6) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);
    if (IsAndTriggerVtbl(vt) || vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap) {
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (cnt < 0 || cnt > 64 || (cnt > 0 && !arr)) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsPureCapitalSubTrig(arr[i], depth + 1, out)) return false;
        }
        return true;
    }
    if (vt == g_vtbl_trig_always) return true;
    const uint32_t flg = *reinterpret_cast<const uint32_t*>(tr + 0x60);
    if ((flg & 0x4000u) != 0u) return false;
    if ((g_vtbl_trig_prov_group != 0 && vt == g_vtbl_trig_prov_group) ||
        vt == g_vtbl_trig_area ||
        (g_vtbl_trig_region != 0 && vt == g_vtbl_trig_region) ||
        (g_vtbl_trig_superregion != 0 && vt == g_vtbl_trig_superregion)) {
        return true;
    }
    if (vt == g_vtbl_trig_continent) {
        return *reinterpret_cast<const uint64_t*>(tr + 0x78) != 0ULL;
    }
    if (vt == g_vtbl_chk || vt == g_vtbl_iseq) {
        const uint16_t lhs = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tr + 0x68));
        if (!ReformAddCapVarId(out, lhs)) return false;
        if (*reinterpret_cast<const uint64_t*>(tr + 0x98) != 0ULL) {
            const uint16_t rhs = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tr + 0x88));
            if (!ReformAddCapVarId(out, rhs)) return false;
        }
        return true;
    }
    return false;
}

static bool IsPureLocalReformTrig(void* trig, int depth, ReformExactDeps& out) noexcept {
    if (!trig) return true;
    if (depth > 10) return false;
    const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(trig);
    const auto* tr = reinterpret_cast<const uint8_t*>(trig);

    // Composite triggers (includes AND, custom_trigger_tooltip, hidden_trigger via IsAndTriggerVtbl, OR, NOT, AndBoolWrap)
    if (IsAndTriggerVtbl(vt) || vt == g_vtbl_or || vt == g_vtbl_not || vt == g_vtbl_and_bool_wrap) {
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (cnt < 0 || cnt > 128 || (cnt > 0 && !arr)) return false;
        for (int32_t i = 0; i < cnt; ++i) {
            if (!IsPureLocalReformTrig(arr[i], depth + 1, out)) return false;
        }
        return true;
    }

    // Scope-switch triggers for overlord = { is_revolutionary = ... } (0x2CB6)
    // and capital_scope = { province_group/area/region/superregion/continent/check_variable/is_variable_equal } (0x2A01).
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_ScopeSwitchTrig) && depth < 8) {
        const auto* td = *reinterpret_cast<const uint8_t* const*>(tr + 0x68);
        if (!td || td[0x213] != 0u) return false;
        const int32_t tok = *reinterpret_cast<const int32_t*>(td);
        auto* arr = *reinterpret_cast<void* const* const*>(tr + 0x08);
        const int32_t cnt = *reinterpret_cast<const int32_t*>(tr + 0x14);
        if (cnt < 0 || cnt > 64 || (cnt > 0 && !arr)) return false;
        if (tok == 0x2CB6) { // overlord
            for (int32_t i = 0; i < cnt; ++i) {
                if (!IsPureOverlordSubTrig(arr[i], depth + 1)) return false;
            }
            out.deps |= kReformDepOverlordRev;
            return true;
        }
        if (tok == 0x2A01) { // capital_scope
            for (int32_t i = 0; i < cnt; ++i) {
                if (!IsPureCapitalSubTrig(arr[i], depth + 1, out)) return false;
            }
            out.deps |= kReformDepCapScope;
            return true;
        }
        return false;
    }

    // Session-constant & core scalar-fingerprinted country/gov leaves (all fields verified in eu4.exe 1.37.5.0).
    if (vt == g_vtbl_trig_always ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_HasDlcTrig) ||
        vt == g_vtbl_trig_gov_ref ||
        vt == g_vtbl_trig_gov_attr ||
        vt == g_vtbl_trig_gov_flag ||
        (g_vtbl_trig_gov_attr_bool != 0 && vt == g_vtbl_trig_gov_attr_bool) ||
        (g_vtbl_trig_is_revolutionary != 0 && vt == g_vtbl_trig_is_revolutionary) ||
        vt == g_vtbl_trig_is_subj ||
        vt == g_vtbl_trig_subj_of_type ||
        vt == g_vtbl_trig_subj_of_type1 ||
        vt == g_vtbl_trig_overlord ||
        (g_vtbl_trig_former_colonial != 0 && vt == g_vtbl_trig_former_colonial) ||
        vt == g_vtbl_trig_ai ||
        (g_vtbl_trig_gov_rank != 0 && vt == g_vtbl_trig_gov_rank) ||
        (g_vtbl_trig_normal_hist != 0 && vt == g_vtbl_trig_normal_hist)) {
        return true;
    }
    if (vt == g_vtbl_trig_is_year) {
        out.deps |= kReformDepYear;
        return true;
    }
    if (vt == g_vtbl_trig_current_age) {
        out.deps |= kReformDepAge;
        return true;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigIsRevTarget)) {
        out.deps |= kReformDepRevTarget;
        return true;
    }
    if (g_vtbl_trig_absolutism != 0 && vt == g_vtbl_trig_absolutism) {
        if (tr[0x4Fu] != 0u || ((*reinterpret_cast<const uint32_t*>(tr + 0x60u) & 0x4000u) != 0u)) return false;
        out.deps |= kReformDepAbsolutism;
        return true;
    }
    if (vt == g_vtbl_trig_num_of_cities) {
        if (tr[0x4Fu] != 0u || ((*reinterpret_cast<const uint32_t*>(tr + 0x60u) & 0x4000u) != 0u)) return false;
        out.deps |= kReformDepNumCities;
        return true;
    }
    if (vt == g_vtbl_trig_government) {
        return (*reinterpret_cast<void* const*>(tr + 0x70) != nullptr) ||
               ((*reinterpret_cast<const uint32_t*>(tr + 0x60) & 0x4000u) == 0u);
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigTag)) {
        return ((*reinterpret_cast<const uint64_t*>(tr + 0x48)) >> 56) != 0ULL &&
               (*reinterpret_cast<const uint64_t*>(tr + 0x78) == 0ULL);
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigReligion) ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_TrigRelig2) ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_TrigReligGroup) ||
        vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCultGroup)) {
        const uint8_t* s = tr + 0x68;
        return s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 &&
               s[0x1C] == 0 && s[0x1D] == 0 && s[0x1E] == 0;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCulture)) {
        const uint8_t* s = tr + 0x70;
        return s[0x18] == 0 && s[0x1A] == 0 && s[0x1B] == 0 &&
               s[0x1C] == 0 && s[0x1D] == 0 && s[0x1E] == 0;
    }
    if (vt == g_vtbl_ctry_flag) {
        if (*reinterpret_cast<const uint64_t*>(tr + 0x80) != 0ULL) return false;
        ReformAddCFlagId(out, *reinterpret_cast<const uint16_t*>(tr + 0x68));
        return true;
    }
    if (vt == g_vtbl_has_glob_flag) {
        if (*reinterpret_cast<const uint64_t*>(tr + 0x80) != 0ULL) return false;
        ReformAddGFlagId(out, *reinterpret_cast<const uint16_t*>(tr + 0x68));
        return true;
    }
    if (vt == g_vtbl_chk || vt == g_vtbl_iseq) {
        if ((*reinterpret_cast<const uint32_t*>(tr + 0x60) & 0x4000u) != 0u) return false;
        const uint16_t lhs = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tr + 0x68));
        ReformAddVarId(out, lhs);
        if (*reinterpret_cast<const uint64_t*>(tr + 0x98) != 0ULL) {
            const uint16_t rhs = InternAstString(reinterpret_cast<const eu4::MsvcString*>(tr + 0x88));
            ReformAddVarId(out, rhs);
        }
        return true;
    }
    if (vt == g_vtbl_has_ctry_mod) {
        ReformAddModDef(out, *reinterpret_cast<const uintptr_t*>(tr + 0x68));
        return true;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigHasInstitution)) {
        out.deps |= kReformDepInsts;
        return true;
    }
    if (vt == (g_eu4_base + eu4::RVA_Vtbl_TrigCtryIdea)) {
        out.deps |= kReformDepIdeas;
        return true;
    }
    return false;
}

static bool IsPureLocalReformChildren(const uint8_t* rb, size_t off_arr, size_t off_cnt,
                                      ReformExactDeps& out) noexcept {
    const int32_t cnt = *reinterpret_cast<const int32_t*>(rb + off_cnt);
    if (cnt <= 0) return true;
    auto* arr = *reinterpret_cast<void* const* const*>(rb + off_arr);
    if (!arr || cnt > 128) return false;
    for (int32_t i = 0; i < cnt; ++i) {
        if (!IsPureLocalReformTrig(arr[i], 0, out)) return false;
    }
    return true;
}

static uint8_t ComputeCountryModExactMask(const uint8_t* ctry, const uintptr_t* defs, uint8_t cnt) noexcept {
    if (cnt == 0u) return 0u;
    uint8_t mask = 0u;
    const uint8_t full = static_cast<uint8_t>((1u << cnt) - 1u);
    const uint8_t* n1 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0u);
    uint32_t steps = 0u;
    while (n1 && steps < 512u) {
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
        if (entry) {
            const uintptr_t md = *reinterpret_cast<const uintptr_t*>(entry + 0x30u);
            for (uint8_t i = 0; i < cnt; ++i) {
                if (defs[i] == md) mask |= static_cast<uint8_t>(1u << i);
            }
            if (mask == full) return mask;
        }
        n1 = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10u);
        ++steps;
    }
    const uint8_t* n2 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x220u);
    steps = 0u;
    while (n2 && steps < 512u) {
        const uintptr_t md = *reinterpret_cast<const uintptr_t*>(n2);
        for (uint8_t i = 0; i < cnt; ++i) {
            if (defs[i] == md) mask |= static_cast<uint8_t>(1u << i);
        }
        if (mask == full) return mask;
        n2 = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10u);
        ++steps;
    }
    return mask;
}

static uint64_t ComputeCountryModHash(const uint8_t* ctry) noexcept {
    uint64_t h = 0xCBF29CE484222325ULL;
    uint32_t c1 = 0u, c2 = 0u;
    const uint8_t* n1 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0u);
    while (n1 && c1 < 512u) {
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(n1);
        const uintptr_t md = entry ? *reinterpret_cast<const uintptr_t*>(entry + 0x30u) : 0u;
        h ^= static_cast<uint64_t>(md);
        h *= 0x100000001B3ULL;
        n1 = *reinterpret_cast<const uint8_t* const*>(n1 + 0x10u);
        ++c1;
    }
    h ^= (static_cast<uint64_t>(c1) << 32) | 0xA5A5A5A5ULL;
    h *= 0x100000001B3ULL;
    const uint8_t* n2 = *reinterpret_cast<const uint8_t* const*>(ctry + 0x220u);
    while (n2 && c2 < 512u) {
        const uintptr_t md = *reinterpret_cast<const uintptr_t*>(n2);
        h ^= static_cast<uint64_t>(md);
        h *= 0x100000001B3ULL;
        n2 = *reinterpret_cast<const uint8_t* const*>(n2 + 0x10u);
        ++c2;
    }
    h ^= static_cast<uint64_t>(c2);
    h *= 0x100000001B3ULL;
    if (n1 || n2) return 0ULL;
    return h ? h : 1ULL;
}

static uint64_t ComputeCountryInstHash(const uint8_t* ctry) noexcept {
    const int32_t* beg = *reinterpret_cast<const int32_t* const*>(ctry + 0xC68u);
    const int32_t* end = *reinterpret_cast<const int32_t* const*>(ctry + 0xC70u);
    if (!beg || end < beg) return 0ULL;
    const ptrdiff_t n = end - beg;
    if (n > 64) return 0ULL;
    uint64_t mask = 0ULL;
    for (ptrdiff_t i = 0; i < n; ++i) {
        if (beg[i] != 0) mask |= (1ULL << static_cast<uint32_t>(i));
    }
    return (mask ^ (static_cast<uint64_t>(n) * 0x9E3779B97F4A7C15ULL)) | 1ULL;
}

static uint64_t ComputeCountryIdeaHash(const uint8_t* ctry) noexcept {
    const auto* ibeg = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1438u);
    const auto* iend = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1440u);
    if (!ibeg || iend < ibeg) return 0ULL;
    uint64_t h = 0xCBF29CE484222325ULL;
    uint32_t cnt = 0u;
    for (const uint8_t* p = ibeg; p + 0x10u <= iend && cnt < 64u; p += 0x10u, ++cnt) {
        const uintptr_t grp = *reinterpret_cast<const uintptr_t*>(p);
        const int32_t n = *reinterpret_cast<const int32_t*>(p + 8u);
        h ^= static_cast<uint64_t>(grp) ^ (static_cast<uint64_t>(static_cast<uint32_t>(n)) << 48);
        h *= 0x100000001B3ULL;
    }
    h ^= static_cast<uint64_t>(cnt);
    return h ? h : 1ULL;
}

__forceinline void GetOrCacheGovReform(void* ref_void, CompiledTrigger*& ct_pot, uint8_t& cres_pot,
                                       CompiledTrigger*& ct_val, uint8_t& cres_val,
                                       uint8_t* out_pure_local = nullptr,
                                       ReformExactDeps* out_exact = nullptr) {
    const uintptr_t k = reinterpret_cast<uintptr_t>(ref_void);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 5) * 0x9E3779B1u) & (kGovRefCacheSz - 1u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        GovRefCacheSlot& gs = g_govref_cache[(base_idx + probe) & (kGovRefCacheSz - 1u)];
        uintptr_t cur = gs.key.load(std::memory_order_acquire);
        if (cur == 1u) {
            while ((cur = gs.key.load(std::memory_order_acquire)) == 1u) { _mm_pause(); }
        }
        if (cur == k) {
            ct_pot = gs.ct_pot; cres_pot = gs.cres_pot;
            ct_val = gs.ct_val; cres_val = gs.cres_val;
            if (out_pure_local) *out_pure_local = gs.pure_local;
            if (out_exact)      *out_exact      = gs.exact;
            return;
        }
        if (cur == 0u) {
            auto* rb = reinterpret_cast<uint8_t*>(ref_void);
            const int32_t cnt1 = *reinterpret_cast<const int32_t*>(rb + 0x1C4);
            if (cnt1 <= 0) {
                cres_pot = 2; ct_pot = nullptr;
            } else {
                ct_pot = GetOrCompileTrigger(rb + 0x1B0, true, true);
                cres_pot = ct_pot ? ct_pot->const_result : 0;
            }
            const int32_t cnt2 = *reinterpret_cast<const int32_t*>(rb + 0x23C);
            if (cnt2 <= 0) {
                cres_val = 2; ct_val = nullptr;
            } else {
                ct_val = GetOrCompileTrigger(rb + 0x228, true, true);
                cres_val = ct_val ? ct_val->const_result : 0;
            }
            ReformExactDeps ex{};
            const bool is_pure =
                IsPureLocalReformChildren(rb, 0x1B8u, 0x1C4u, ex) &&
                IsPureLocalReformChildren(rb, 0x230u, 0x23Cu, ex);
            const uint8_t pl = is_pure ? 1u : 0u;
            if (!is_pure) ex = ReformExactDeps{};
            uintptr_t exp = 0;
            if (gs.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                gs.ct_pot = ct_pot; gs.cres_pot = cres_pot;
                gs.ct_val = ct_val; gs.cres_val = cres_val;
                gs.pure_local = pl; gs.exact = ex;
                gs.key.store(k, std::memory_order_release);
            }
            if (out_pure_local) *out_pure_local = pl;
            if (out_exact)      *out_exact      = ex;
            return;
        }
    }
    // Fallback if all 8 probe slots are occupied: compute uncached.
    auto* rb = reinterpret_cast<uint8_t*>(ref_void);
    const int32_t cnt1 = *reinterpret_cast<const int32_t*>(rb + 0x1C4);
    if (cnt1 <= 0) { cres_pot = 2; ct_pot = nullptr; }
    else { ct_pot = GetOrCompileTrigger(rb + 0x1B0, true, true); cres_pot = ct_pot ? ct_pot->const_result : 0; }
    const int32_t cnt2 = *reinterpret_cast<const int32_t*>(rb + 0x23C);
    if (cnt2 <= 0) { cres_val = 2; ct_val = nullptr; }
    else { ct_val = GetOrCompileTrigger(rb + 0x228, true, true); cres_val = ct_val ? ct_val->const_result : 0; }
    if (out_pure_local) *out_pure_local = 0u;
    if (out_exact)      *out_exact      = ReformExactDeps{};
}

struct ReformValidMemoSlot {
    uint64_t        session_epoch  = 0;
    uint64_t        tag            = 0;
    uintptr_t       gov_ptr        = 0;
    uint64_t        dq_sz          = 0;
    uint64_t        dq_hash        = 0;
    uintptr_t       gov_rev_ptr    = 0;
    uint64_t        gov_rev_val    = 0;
    uint64_t        overlord_tag   = 0;
    uintptr_t       subj_type      = 0;
    uint64_t        col_parent_tag = 0;
    uintptr_t       relig_ptr      = 0;
    uintptr_t       cult_ptr       = 0;
    uint64_t        rev_target_tag = 0;
    uintptr_t       cur_age        = 0;
    uintptr_t       ov_gov_rev_ptr = 0;
    uint64_t        ov_gov_rev_val = 0;
    uint64_t        native_var_sz  = 0;
    uint64_t        mod_hash       = 0;
    uint64_t        inst_hash      = 0;
    uint64_t        idea_hash      = 0;
    uint64_t        pure_mask      = 0; // Bit k = 1 iff enacted reform k is pure_local (or skipped rb[0x58]!=0) and passed!
    uint64_t        flag_epoch     = 0; // Packed (g_global_flag_epoch << 32) | g_ctry_flag_mut_epoch
    uint32_t        var_epoch      = 0;
    int32_t         gov_rank       = 0;
    int32_t         absolutism     = 0;
    int32_t         num_cities     = 0;
    int32_t         cur_year       = 0;
    int32_t         cap_pid        = 0;
    int32_t         var_vals[16]{};
    int32_t         cap_var_vals[4]{};
    ReformExactDeps exact{};
    uint8_t         cflag_mask     = 0;
    uint8_t         gflag_mask     = 0;
    uint8_t         mod_mask       = 0;
    uint8_t         live_flag      = 0;
    uint8_t         is_ai          = 0;
    uint8_t         all_pure       = 0;
    uint8_t         valid          = 0;
};
ReformValidMemoSlot g_reform_memo[kMaxCountries]{};

bool EvalGovReformFast(void* ref_void, uint64_t tag, bool check_both, bool& out_used_fast) {
    out_used_fast = true;
    CompiledTrigger* ct_pot = nullptr; CompiledTrigger* ct_val = nullptr;
    uint8_t cres_pot = 0, cres_val = 0;
    GetOrCacheGovReform(ref_void, ct_pot, cres_pot, ct_val, cres_val);

    if (cres_pot == 1 || (check_both && cres_val == 1)) {
        HOT_INC(g_govref_fast);
        HOT_INC(g_govref_const);
        return false;
    }
    if (cres_pot == 2 && (!check_both || cres_val == 2)) {
        HOT_INC(g_govref_fast);
        HOT_INC(g_govref_const);
        return true;
    }
    if ((cres_pot == 0 && !ct_pot) || (check_both && cres_val == 0 && !ct_val)) {
        out_used_fast = false;
        return check_both ? g_orig_govref_is_valid(ref_void, tag) : g_orig_govref_is_pot(ref_void, tag);
    }

    alignas(16) uint8_t sc[0xD0];
    InitCountryEventScope(sc, tag);
    bool res = true;
    if (cres_pot != 2) res = EvalCompiledTrigger(ct_pot, sc);
    if (res && check_both && cres_val != 2) res = EvalCompiledTrigger(ct_val, sc);
    if (ScopeNeedsDtor(sc)) g_fn_cscope_dtor(sc);
    HOT_INC(g_govref_fast);
    return res;
}

template <bool CheckBoth>
bool __fastcall DetourGovReformCheck(void* ref_void, uint64_t tag) {
    auto orig_fn = CheckBoth ? g_orig_govref_is_valid : g_orig_govref_is_pot;
    if (t_force_native_trig || !g_cfg.fast_event_triggers || !g_cfg.bytecode_triggers ||
        g_cfg.verify_mode || !ref_void || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        return orig_fn(ref_void, tag);
    }
    if (g_cfg.verify_rk && t_in_trig_verify == 0) {
        ++t_in_trig_verify;
        bool used = false;
        bool fast_r = EvalGovReformFast(ref_void, tag, CheckBoth, used);
        --t_in_trig_verify;
        if (!used) return fast_r;
        return VerifyTrigOrReturn(CheckBoth ? "GovRefIsValid" : "GovRefIsPot", ref_void, fast_r, [&] {
            return orig_fn(ref_void, tag);
        });
    }
    bool unused = false;
    return EvalGovReformFast(ref_void, tag, CheckBoth, unused);
}

bool CheckAllReformsValidReadOnly(void* gov_void, uint64_t country_tag) {
    if (!gov_void) return true;
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return true;
    const auto* gsb = reinterpret_cast<const uint8_t*>(gs);
    if (gsb[0x7484] == 0 || gsb[0x7485] != 0) return true;

    const auto* gov = reinterpret_cast<const uint8_t*>(gov_void);
    const uint64_t dq_off = *reinterpret_cast<const uint64_t*>(gov + 0x30);
    const uint64_t dq_sz  = *reinterpret_cast<const uint64_t*>(gov + 0x38);
    if (dq_sz == 0) return true;
    const uintptr_t* const* dq_map = *reinterpret_cast<const uintptr_t* const* const*>(gov + 0x20);
    const uint64_t dq_msz = *reinterpret_cast<const uint64_t*>(gov + 0x28);
    if (!dq_map || dq_msz == 0) return false;

    const uint64_t mmask = dq_msz - 1ULL;

    // Exact per-variable/per-flag/per-mod + overlord/capital_scope + dep-gated fingerprint memo.
    const int16_t cid = static_cast<int16_t>(country_tag >> 32);
    const uint8_t* ctry = nullptr;
    const uintptr_t* carr = nullptr;
    int32_t ccnt = 0;
    FlatTable* rd_tbl = nullptr;
    if (cid >= 0 && cid < static_cast<int16_t>(kMaxCountries)) {
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (cm) {
            ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
            if (carr && cid < ccnt && carr[cid]) {
                ctry = reinterpret_cast<const uint8_t*>(carr[cid]);
            }
        }
        if (g_country_tables) rd_tbl = &g_country_tables[cid];
    }

    uint64_t dq_hash = 0xCBF29CE484222325ULL;
    bool memo_eligible = (ctry != nullptr && !t_in_parallel_worker && dq_sz <= 64u && g_flag_hooks_installed);
    void* stack_refs[64];
    if (memo_eligible) {
        for (uint64_t k = 0; k < dq_sz; ++k) {
            const uint64_t pos = dq_off + k;
            const uintptr_t* blk = dq_map[(pos >> 1) & mmask];
            if (!blk) return false;
            void* rv = reinterpret_cast<void*>(blk[pos & 1ULL]);
            if (!rv) return false;
            stack_refs[k] = rv;
            const auto* rb = reinterpret_cast<const uint8_t*>(rv);
            dq_hash ^= (reinterpret_cast<uintptr_t>(rv) ^ (rb[0x58] ? 1ULL : 0ULL));
            dq_hash *= 0x100000001B3ULL;
        }
    }

    auto read_ov_gov_rev = [&](uint64_t ov_tag, uintptr_t& out_ptr, uint64_t& out_val) noexcept {
        out_ptr = 0u;
        out_val = 0ULL;
        if ((ov_tag >> 56) == 0ULL || !carr || !g_fn_get_country_gov) return;
        const int16_t ov_cid = static_cast<int16_t>(ov_tag >> 32);
        if (ov_cid < 0 || ov_cid >= ccnt || !carr[ov_cid]) return;
        void* ov_gov = g_fn_get_country_gov(reinterpret_cast<void*>(carr[ov_cid]));
        if (!ov_gov) return;
        const uintptr_t rp_u = *reinterpret_cast<const uintptr_t*>(reinterpret_cast<const uint8_t*>(ov_gov) + 0x238u);
        out_ptr = rp_u;
        if (rp_u != 0u) {
            const auto* rp = reinterpret_cast<const uint8_t*>(rp_u);
            out_val = static_cast<uint64_t>(*reinterpret_cast<const uint32_t*>(rp)) |
                      (static_cast<uint64_t>(rp[8u]) << 32);
        }
    };

    auto read_cflag_mask = [&](const uint16_t* ids, uint8_t cnt) noexcept -> uint8_t {
        uint8_t m = 0u;
        for (uint8_t i = 0; i < cnt; ++i) {
            bool b = false;
            if (!TryQueryCountryFlagBitset(cid, ids[i], b)) b = CheckCountryFlagSimd(cid, ids[i]);
            if (b) m |= static_cast<uint8_t>(1u << i);
        }
        return m;
    };

    auto read_gflag_mask = [&](const uint16_t* ids, uint8_t cnt) noexcept -> uint8_t {
        uint8_t m = 0u;
        for (uint8_t i = 0; i < cnt; ++i) {
            if (QueryGlobalFlagBitset(gs, ids[i])) m |= static_cast<uint8_t>(1u << i);
        }
        return m;
    };

    ReformValidMemoSlot cur_fp{};
    bool memo_hit = false;
    uint64_t hit_skip_mask = 0ULL;
    bool computed_mod_h = false, computed_inst_h = false, computed_idea_h = false;
    bool ctry_imported = false;

    if (memo_eligible) {
        cur_fp.session_epoch  = eu4_simcache::GetSessionEpoch();
        cur_fp.tag            = country_tag;
        cur_fp.gov_ptr        = reinterpret_cast<uintptr_t>(gov_void);
        cur_fp.dq_sz          = dq_sz;
        cur_fp.dq_hash        = dq_hash;
        cur_fp.gov_rev_ptr    = *reinterpret_cast<const uintptr_t*>(gov + 0x238u);
        if (cur_fp.gov_rev_ptr != 0u) {
            const auto* rp = reinterpret_cast<const uint8_t*>(cur_fp.gov_rev_ptr);
            cur_fp.gov_rev_val = static_cast<uint64_t>(*reinterpret_cast<const uint32_t*>(rp)) |
                                 (static_cast<uint64_t>(rp[8u]) << 32);
        }
        cur_fp.overlord_tag   = *reinterpret_cast<const uint64_t*>(ctry + 0x18F0u);
        cur_fp.subj_type      = ((cur_fp.overlord_tag >> 56) != 0ULL && g_fn_get_overlord)
                                    ? reinterpret_cast<uintptr_t>(g_fn_get_overlord(const_cast<uint8_t*>(ctry)))
                                    : 0u;
        cur_fp.col_parent_tag = *reinterpret_cast<const uint64_t*>(ctry + 0xBC0u);
        cur_fp.relig_ptr      = *reinterpret_cast<const uintptr_t*>(ctry + 0xF30u);
        cur_fp.cult_ptr       = *reinterpret_cast<const uintptr_t*>(ctry + 0x1228u);
        cur_fp.gov_rank       = *reinterpret_cast<const int32_t*>(ctry + 0x2860u);
        cur_fp.live_flag      = (*reinterpret_cast<const int32_t*>(ctry + 0x1344u) != 0 || ctry[0x26u] == 7u) ? 1u : 0u;
        {
            const uintptr_t abeg = *reinterpret_cast<const uintptr_t*>(gsb + 0x1D48u);
            const uintptr_t aend = *reinterpret_cast<const uintptr_t*>(gsb + 0x1D50u);
            if (abeg && aend > abeg && static_cast<int32_t>((aend - abeg) >> 2) > cid) {
                cur_fp.is_ai = (*reinterpret_cast<const int32_t*>(abeg + static_cast<int64_t>(cid) * 4) == 0) ? 1u : 0u;
            }
        }
        const ReformValidMemoSlot& sl = g_reform_memo[cid];
        const uint16_t sdeps = sl.exact.deps;
        if (sl.valid != 0u &&
            sl.pure_mask      != 0ULL &&
            sl.session_epoch  == cur_fp.session_epoch &&
            sl.tag            == cur_fp.tag &&
            sl.gov_ptr        == cur_fp.gov_ptr &&
            sl.dq_sz          == cur_fp.dq_sz &&
            sl.dq_hash        == cur_fp.dq_hash &&
            sl.gov_rev_ptr    == cur_fp.gov_rev_ptr &&
            sl.gov_rev_val    == cur_fp.gov_rev_val &&
            sl.overlord_tag   == cur_fp.overlord_tag &&
            sl.subj_type      == cur_fp.subj_type &&
            sl.col_parent_tag == cur_fp.col_parent_tag &&
            sl.relig_ptr      == cur_fp.relig_ptr &&
            sl.cult_ptr       == cur_fp.cult_ptr &&
            sl.gov_rank       == cur_fp.gov_rank &&
            sl.live_flag      == cur_fp.live_flag &&
            sl.is_ai          == cur_fp.is_ai) {
            bool ext_ok = true;
            if ((sdeps & kReformDepAbsolutism) != 0u &&
                sl.absolutism != *reinterpret_cast<const int32_t*>(ctry + 0x4Cu)) ext_ok = false;
            if (ext_ok && (sdeps & kReformDepNumCities) != 0u &&
                sl.num_cities != *reinterpret_cast<const int32_t*>(ctry + 0x1FC8u)) ext_ok = false;
            if (ext_ok && (sdeps & kReformDepYear) != 0u &&
                sl.cur_year != GetCurrentYearCached(gs)) ext_ok = false;
            if (ext_ok && (sdeps & kReformDepAge) != 0u &&
                sl.cur_age != *reinterpret_cast<const uintptr_t*>(gsb + 0x2420u)) ext_ok = false;
            if (ext_ok && (sdeps & kReformDepRevTarget) != 0u &&
                sl.rev_target_tag != *reinterpret_cast<const uint64_t*>(gsb + 0x15E0u)) ext_ok = false;
            if (ext_ok && (sdeps & kReformDepOverlordRev) != 0u) {
                uintptr_t op = 0; uint64_t ov = 0;
                read_ov_gov_rev(cur_fp.overlord_tag, op, ov);
                if (op != sl.ov_gov_rev_ptr || ov != sl.ov_gov_rev_val) ext_ok = false;
            }
            if (ext_ok && (sdeps & kReformDepCapScope) != 0u) {
                const int32_t cpid = *reinterpret_cast<const int32_t*>(ctry + 0x14B8u);
                if (cpid != sl.cap_pid) {
                    ext_ok = false;
                } else if (sl.exact.cap_var_cnt > 0u) {
                    if (cpid > 0 && static_cast<uint32_t>(cpid) < kMaxProvinces) {
                        const uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
                        if (!prov_arr || !g_prov_tables || !g_cfg.fast_variables) {
                            ext_ok = false;
                        } else {
                            FlatTable* ptbl = &g_prov_tables[cpid];
                            EnsureImported(ptbl, reinterpret_cast<void*>(
                                prov_arr + static_cast<uintptr_t>(cpid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables));
                            for (uint8_t i = 0; i < sl.exact.cap_var_cnt; ++i) {
                                if (FlatGetNoImport(ptbl, sl.exact.cap_var_ids[i]) != sl.cap_var_vals[i]) {
                                    ext_ok = false;
                                    break;
                                }
                            }
                        }
                    } else {
                        for (uint8_t i = 0; i < sl.exact.cap_var_cnt; ++i) {
                            if (sl.cap_var_vals[i] != 0) { ext_ok = false; break; }
                        }
                    }
                }
            }
            if (ext_ok && (sdeps & kReformDepCoarseFlags) != 0u) {
                const uint64_t fep = (static_cast<uint64_t>(g_global_flag_epoch.load(std::memory_order_acquire)) << 32) |
                                     static_cast<uint64_t>(g_ctry_flag_mut_epoch.load(std::memory_order_acquire));
                if (sl.flag_epoch != fep) ext_ok = false;
            } else if (ext_ok) {
                if (sl.exact.cflag_cnt > 0u && read_cflag_mask(sl.exact.cflag_ids, sl.exact.cflag_cnt) != sl.cflag_mask) {
                    ext_ok = false;
                }
                if (ext_ok && sl.exact.gflag_cnt > 0u && read_gflag_mask(sl.exact.gflag_ids, sl.exact.gflag_cnt) != sl.gflag_mask) {
                    ext_ok = false;
                }
            }
            if (ext_ok && (sdeps & kReformDepCoarseVars) != 0u) {
                const uint32_t vep = g_ctry_var_epoch[cid].load(std::memory_order_acquire) ^
                                     g_ctry_var_global_epoch.load(std::memory_order_acquire);
                const uint64_t nsz = *reinterpret_cast<const uint64_t*>(ctry + eu4::OFF_Country_Variables + 0x20u);
                if (sl.var_epoch != vep || sl.native_var_sz != nsz) ext_ok = false;
            } else if (ext_ok && sl.exact.var_cnt > 0u) {
                if (!rd_tbl || !g_cfg.fast_variables) {
                    ext_ok = false;
                } else {
                    EnsureImported(rd_tbl,
                                   reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(ctry) + eu4::OFF_Country_Variables));
                    ctry_imported = true;
                    for (uint8_t i = 0; i < sl.exact.var_cnt; ++i) {
                        if (FlatGetNoImport(rd_tbl, sl.exact.var_ids[i]) != sl.var_vals[i]) {
                            ext_ok = false;
                            break;
                        }
                    }
                }
            }
            if (ext_ok && (sdeps & kReformDepCoarseMods) != 0u) {
                cur_fp.mod_hash = ComputeCountryModHash(ctry);
                computed_mod_h = true;
                if (cur_fp.mod_hash == 0ULL || cur_fp.mod_hash != sl.mod_hash) ext_ok = false;
            } else if (ext_ok && sl.exact.mod_cnt > 0u) {
                if (ComputeCountryModExactMask(ctry, sl.exact.mod_defs, sl.exact.mod_cnt) != sl.mod_mask) {
                    ext_ok = false;
                }
            }
            if (ext_ok && (sdeps & kReformDepInsts) != 0u) {
                cur_fp.inst_hash = ComputeCountryInstHash(ctry);
                computed_inst_h = true;
                if (cur_fp.inst_hash == 0ULL || cur_fp.inst_hash != sl.inst_hash) ext_ok = false;
            }
            if (ext_ok && (sdeps & kReformDepIdeas) != 0u) {
                cur_fp.idea_hash = ComputeCountryIdeaHash(ctry);
                computed_idea_h = true;
                if (cur_fp.idea_hash == 0ULL || cur_fp.idea_hash != sl.idea_hash) ext_ok = false;
            }
            if (ext_ok) {
                memo_hit = true;
                hit_skip_mask = sl.pure_mask;
                if (sl.all_pure != 0u && !g_cfg.verify_mode && !g_cfg.verify_rk) {
                    HOT_INC(g_upd_est_memo);
                    HOT_INC(g_upd_est_memo_full);
                    return true;
                }
            }
        }
    }

    // Hoist EnsureImported once per country + direct ct->jit_fn invocation.
    if (!ctry_imported && rd_tbl && ctry) {
        EnsureImported(rd_tbl,
                       reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(ctry) + eu4::OFF_Country_Variables));
        ctry_imported = true;
    }

    const bool use_bc = g_cfg.bytecode_triggers;
    const bool xr_on  = eu4_xray::IsDeepXRayEnabled();
    const bool split_fast_skip = (memo_hit && hit_skip_mask != 0ULL && !g_cfg.verify_mode && !g_cfg.verify_rk);
    if (split_fast_skip) {
        HOT_INC(g_upd_est_memo);
        HOT_INC(g_upd_est_memo_split);
    }

    bool all_pure_local = memo_eligible && use_bc;
    uint64_t new_pure_mask = 0ULL;
    ReformExactDeps new_exact{};
    HoistedScopeLease lease;

    auto eval_reform_ct = [&](CompiledTrigger* ct, uint8_t* sc) -> bool {
        if (JitTrigFn jfn = ct->jit_fn.load(std::memory_order_acquire)) {
            if (!xr_on && (!ct->has_native_trig || !HasAnyDirtyBatch())) {
                HOT_INC(g_trigs_fused_executed);
                HOT_INC(g_trig_jit_calls);
                return jfn(rd_tbl, sc, &g_jit_runtime);
            }
        }
        return EvalCompiledTrigger(ct, sc);
    };

    for (uint64_t k = 0; k < dq_sz; ++k) {
        const uint64_t kbit = (k < 64u) ? (1ULL << k) : 0ULL;
        if (split_fast_skip && (hit_skip_mask & kbit) != 0ULL) {
            continue;
        }
        void* ref_void = nullptr;
        if (memo_eligible) {
            ref_void = stack_refs[k];
        } else {
            const uint64_t pos = dq_off + k;
            const uintptr_t* blk = dq_map[(pos >> 1) & mmask];
            if (!blk) return false;
            ref_void = reinterpret_cast<void*>(blk[pos & 1ULL]);
            if (!ref_void) return false;
        }
        const auto* rb = reinterpret_cast<const uint8_t*>(ref_void);
        if (rb[0x58] != 0) {
            new_pure_mask |= kbit;
            continue;
        }

        if (use_bc) {
            CompiledTrigger* ct_pot = nullptr; CompiledTrigger* ct_val = nullptr;
            uint8_t cres_pot = 0, cres_val = 0;
            uint8_t pl = 0;
            ReformExactDeps rex{};
            GetOrCacheGovReform(ref_void, ct_pot, cres_pot, ct_val, cres_val, &pl, &rex);
            if (!pl || !MergeReformExactDeps(new_exact, rex)) {
                all_pure_local = false;
            } else {
                new_pure_mask |= kbit;
            }

            if (cres_pot == 1 || cres_val == 1) {
                if (memo_hit && (hit_skip_mask & kbit) != 0ULL && g_cfg.verify_rk) {
                    RecordTrigVerify("UpdEstReformMemo", gov_void, true, false);
                }
                return false;
            }
            if (cres_pot == 2 && cres_val == 2) continue;
            if ((cres_pot == 0 && !ct_pot) || (cres_val == 0 && !ct_val)) {
                if (memo_hit && (hit_skip_mask & kbit) != 0ULL && g_cfg.verify_rk) {
                    RecordTrigVerify("UpdEstReformMemo", gov_void, true, false);
                }
                return false;
            }

            uint8_t* sc = lease.Acquire(country_tag);
            if (cres_pot != 2 && !eval_reform_ct(ct_pot, sc)) {
                if (memo_hit && (hit_skip_mask & kbit) != 0ULL && g_cfg.verify_rk) {
                    RecordTrigVerify("UpdEstReformMemo", gov_void, true, false);
                }
                return false;
            }
            lease.ResetIfDirty(country_tag);
            if (cres_val != 2 && !eval_reform_ct(ct_val, sc)) {
                if (memo_hit && (hit_skip_mask & kbit) != 0ULL && g_cfg.verify_rk) {
                    RecordTrigVerify("UpdEstReformMemo", gov_void, true, false);
                }
                return false;
            }
            lease.ResetIfDirty(country_tag);
        } else {
            const int32_t cnt1 = *reinterpret_cast<const int32_t*>(rb + 0x1C4);
            const int32_t cnt2 = *reinterpret_cast<const int32_t*>(rb + 0x23C);
            if (cnt1 <= 0 && cnt2 <= 0) continue;
            uint8_t* sc = lease.Acquire(country_tag);
            if (cnt1 > 0) {
                void* const* arr1 = *reinterpret_cast<void* const* const*>(rb + 0x1B8);
                if (!arr1 || !EvalNativeTriggerChildren(arr1, cnt1, sc)) return false;
                lease.ResetIfDirty(country_tag);
            }
            if (cnt2 > 0) {
                void* const* arr2 = *reinterpret_cast<void* const* const*>(rb + 0x230);
                if (!arr2 || !EvalNativeTriggerChildren(arr2, cnt2, sc)) return false;
                lease.ResetIfDirty(country_tag);
            }
        }
    }

    if (!split_fast_skip && memo_eligible && use_bc && new_pure_mask != 0ULL) {
        bool store_ok = true;
        if ((new_exact.deps & kReformDepAbsolutism) != 0u) cur_fp.absolutism = *reinterpret_cast<const int32_t*>(ctry + 0x4Cu);
        if ((new_exact.deps & kReformDepNumCities)  != 0u) cur_fp.num_cities = *reinterpret_cast<const int32_t*>(ctry + 0x1FC8u);
        if ((new_exact.deps & kReformDepYear)       != 0u) cur_fp.cur_year   = GetCurrentYearCached(gs);
        if ((new_exact.deps & kReformDepAge)        != 0u) cur_fp.cur_age    = *reinterpret_cast<const uintptr_t*>(gsb + 0x2420u);
        if ((new_exact.deps & kReformDepRevTarget)  != 0u) cur_fp.rev_target_tag = *reinterpret_cast<const uint64_t*>(gsb + 0x15E0u);
        if ((new_exact.deps & kReformDepOverlordRev) != 0u) {
            read_ov_gov_rev(cur_fp.overlord_tag, cur_fp.ov_gov_rev_ptr, cur_fp.ov_gov_rev_val);
        }
        if ((new_exact.deps & kReformDepCapScope) != 0u) {
            const int32_t cpid = *reinterpret_cast<const int32_t*>(ctry + 0x14B8u);
            cur_fp.cap_pid = cpid;
            if (new_exact.cap_var_cnt > 0u) {
                if (cpid > 0 && static_cast<uint32_t>(cpid) < kMaxProvinces) {
                    const uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
                    if (!prov_arr || !g_prov_tables || !g_cfg.fast_variables) {
                        store_ok = false;
                    } else {
                        FlatTable* ptbl = &g_prov_tables[cpid];
                        EnsureImported(ptbl, reinterpret_cast<void*>(
                            prov_arr + static_cast<uintptr_t>(cpid) * eu4::OFF_Province_Stride + eu4::OFF_Province_Variables));
                        for (uint8_t i = 0; i < new_exact.cap_var_cnt; ++i) {
                            cur_fp.cap_var_vals[i] = FlatGetNoImport(ptbl, new_exact.cap_var_ids[i]);
                        }
                    }
                } else {
                    for (uint8_t i = 0; i < new_exact.cap_var_cnt; ++i) cur_fp.cap_var_vals[i] = 0;
                }
            }
        }
        if (store_ok && (new_exact.deps & kReformDepCoarseFlags) != 0u) {
            cur_fp.flag_epoch = (static_cast<uint64_t>(g_global_flag_epoch.load(std::memory_order_acquire)) << 32) |
                                static_cast<uint64_t>(g_ctry_flag_mut_epoch.load(std::memory_order_acquire));
        } else if (store_ok) {
            cur_fp.cflag_mask = read_cflag_mask(new_exact.cflag_ids, new_exact.cflag_cnt);
            cur_fp.gflag_mask = read_gflag_mask(new_exact.gflag_ids, new_exact.gflag_cnt);
        }
        if (store_ok && (new_exact.deps & kReformDepCoarseVars) != 0u) {
            cur_fp.var_epoch = g_ctry_var_epoch[cid].load(std::memory_order_acquire) ^
                               g_ctry_var_global_epoch.load(std::memory_order_acquire);
            cur_fp.native_var_sz = *reinterpret_cast<const uint64_t*>(ctry + eu4::OFF_Country_Variables + 0x20u);
        } else if (store_ok && new_exact.var_cnt > 0u) {
            if (!rd_tbl || !g_cfg.fast_variables) {
                store_ok = false;
            } else {
                for (uint8_t i = 0; i < new_exact.var_cnt; ++i) {
                    cur_fp.var_vals[i] = FlatGetNoImport(rd_tbl, new_exact.var_ids[i]);
                }
            }
        }
        if (store_ok && (new_exact.deps & kReformDepCoarseMods) != 0u) {
            if (!computed_mod_h) cur_fp.mod_hash = ComputeCountryModHash(ctry);
            if (cur_fp.mod_hash == 0ULL) store_ok = false;
        } else if (store_ok && new_exact.mod_cnt > 0u) {
            cur_fp.mod_mask = ComputeCountryModExactMask(ctry, new_exact.mod_defs, new_exact.mod_cnt);
        }
        if (store_ok && (new_exact.deps & kReformDepInsts) != 0u) {
            if (!computed_inst_h) cur_fp.inst_hash = ComputeCountryInstHash(ctry);
            if (cur_fp.inst_hash == 0ULL) store_ok = false;
        }
        if (store_ok && (new_exact.deps & kReformDepIdeas) != 0u) {
            if (!computed_idea_h) cur_fp.idea_hash = ComputeCountryIdeaHash(ctry);
            if (cur_fp.idea_hash == 0ULL) store_ok = false;
        }
        if (store_ok) {
            cur_fp.exact     = new_exact;
            cur_fp.pure_mask = new_pure_mask;
            cur_fp.all_pure  = all_pure_local ? 1u : 0u;
            cur_fp.valid     = 1u;
            g_reform_memo[cid] = cur_fp;
        }
    }
    return true;
}

void __fastcall DetourValidateReforms(void* gov_void, uint64_t country_tag, uint8_t a3, uint8_t a4) {
    if (!gov_void) return;
    if (t_force_native_trig || !g_cfg.fast_event_triggers ||
        g_cfg.verify_mode || AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        InvalidateUpdEstatesFrame(country_tag);
        g_orig_validate_reforms(gov_void, country_tag, a3, a4);
        return;
    }
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return;
    const auto* gsb = reinterpret_cast<const uint8_t*>(gs);
    if (gsb[0x7484] == 0 || gsb[0x7485] != 0) return;

    const auto* gov = reinterpret_cast<const uint8_t*>(gov_void);
    const uint64_t dq_sz  = *reinterpret_cast<const uint64_t*>(gov + 0x38);
    if (dq_sz == 0) return;

    if (!CheckAllReformsValidReadOnly(gov_void, country_tag)) {
        InvalidateUpdEstatesFrame(country_tag);
        g_orig_validate_reforms(gov_void, country_tag, a3, a4);
        HOT_INC(g_valref_fbk);
        return;
    }
    HOT_INC(g_valref_fast);
    if (g_cfg.verify_rk) {
        const uint64_t before_sz = *reinterpret_cast<const uint64_t*>(gov + 0x38);
        g_orig_validate_reforms(gov_void, country_tag, a3, a4);
        const uint64_t after_sz = *reinterpret_cast<const uint64_t*>(gov + 0x38);
        if (after_sz != before_sz) {
            RecordTrigVerify("ValidateReforms", gov_void, true, false);
        }
    }
}
