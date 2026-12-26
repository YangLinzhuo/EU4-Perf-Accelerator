__forceinline int32_t ResolveProvIdFromFlagsPtr(uintptr_t fptr) {
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return -1;
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr || fptr < prov_arr) return -1;
    uintptr_t diff = fptr - prov_arr;
    if (diff >= static_cast<uintptr_t>(kMaxProvinces) * eu4::OFF_Province_Stride) return -1;
    uintptr_t pid = diff / eu4::OFF_Province_Stride;
    uintptr_t rem = diff - pid * eu4::OFF_Province_Stride;
    if (rem == 0x1B8 || rem == 0x1F8) return static_cast<int32_t>(pid);
    return -1;
}

uint64_t __fastcall DetourFlagsSet(uint64_t flags_u, uint64_t flag_id_u, uint64_t date_u, uint64_t a4) {
    uint64_t r = g_orig_flags_set(flags_u, flag_id_u, date_u, a4);
    uint16_t fid = static_cast<uint16_t>(flag_id_u);
    int32_t pid = ResolveProvIdFromFlagsPtr(static_cast<uintptr_t>(flags_u));
    if (pid > 0 && fid != 0xFFFFu) {
        NotifyProvFlagSet(pid, fid);
    } else {
        const int16_t cid = (fid != 0xFFFFu) ? ResolveCountryIdFromFlagsPtr(static_cast<uintptr_t>(flags_u)) : -1;
        if (cid >= 0) {
            NotifyCountryFlagSet(cid, fid);
        } else {
            if (fid != 0xFFFFu) NotifyCountryFlagMutated(fid);
            g_global_flag_epoch.fetch_add(1, std::memory_order_release);
        }
        g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
        eu4_simcache::BumpDiploMemoEpoch();
    }
    return r;
}

uint64_t __fastcall DetourFlagsClear(uint64_t flags_u, uint64_t flag_id_u, uint64_t a3, uint64_t a4) {
    uint64_t r = g_orig_flags_clear(flags_u, flag_id_u, a3, a4);
    uint16_t fid = static_cast<uint16_t>(flag_id_u);
    int32_t pid = ResolveProvIdFromFlagsPtr(static_cast<uintptr_t>(flags_u));
    if (pid > 0) {
        NotifyProvFlagClear(pid, fid);
    } else {
        const int16_t cid = (fid != 0xFFFFu) ? ResolveCountryIdFromFlagsPtr(static_cast<uintptr_t>(flags_u)) : -1;
        if (cid >= 0) {
            NotifyCountryFlagClear(cid, fid);
        } else {
            if (fid != 0xFFFFu) NotifyCountryFlagMutated(fid);
            g_global_flag_epoch.fetch_add(1, std::memory_order_release);
        }
        g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
        eu4_simcache::BumpDiploMemoEpoch();
    }
    return r;
}

uint64_t __fastcall DetourFlagsClearAll(uint64_t flags_u, uint64_t a2, uint64_t a3, uint64_t a4) {
    uint64_t r = g_orig_flags_clear_all(flags_u, a2, a3, a4);
    int32_t pid = ResolveProvIdFromFlagsPtr(static_cast<uintptr_t>(flags_u));
    if (pid > 0) {
        InvalidateProvFlagIndex();
    } else {
        InvalidateCountryFlagIndex();
        g_global_flag_epoch.fetch_add(1, std::memory_order_release);
        g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
        eu4_simcache::BumpDiploMemoEpoch();
    }
    return r;
}

uint64_t __fastcall DetourFlagsReadMember(uint64_t flags_u, uint64_t reader_u, uint64_t a3, uint64_t a4) {
    uint64_t r = g_orig_flags_read_member(flags_u, reader_u, a3, a4);
    InvalidateProvFlagIndex();
    InvalidateCountryFlagIndex();
    g_global_flag_epoch.fetch_add(1, std::memory_order_release);
    g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
    eu4_simcache::BumpDiploMemoEpoch();
    return r;
}

uint64_t __fastcall DetourDailySubXRay(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::InvalidateSimCachesGlobal();
    if (!g_cfg.log_bench && !g_cfg.deep_xray) {
        return g_orig_daily_sub(a1, a2, a3, a4);
    }
    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);
    uint64_t r = g_orig_daily_sub(a1, a2, a3, a4);
    QueryPerformanceCounter(&q1);
    g_xray_daily_sub_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    return r;
}

uint64_t __fastcall DetourMonthlySubXRay(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::InvalidateSimCachesGlobal();
    if (!g_cfg.log_bench && !g_cfg.deep_xray) {
        return g_orig_monthly_sub(a1, a2, a3, a4);
    }
    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);
    uint64_t r = g_orig_monthly_sub(a1, a2, a3, a4);
    QueryPerformanceCounter(&q1);
    g_xray_monthly_sub_qpc.fetch_add(q1.QuadPart - q0.QuadPart, std::memory_order_relaxed);
    return r;
}

void RecordCalcModCaller(uintptr_t src_ptr, uint8_t flag_r8, int64_t dt_qpc, bool is_startup) {
    uintptr_t k = (src_ptr << 1) | (flag_r8 != 0 ? 1u : 0u);
    if (k == 0) k = 2;
    uint32_t idx = static_cast<uint32_t>((k * 0x9e3779b97f4a7c15ULL) >> (64 - 7)) & (kMaxCalcModCallers - 1);
    for (uint32_t probe = 0; probe < 16; ++probe) {
        CalcModCallerSlot& slot = g_calcmod_callers[(idx + probe) & (kMaxCalcModCallers - 1)];
        uintptr_t cur = slot.key.load(std::memory_order_acquire);
        if (cur == k) {
            ++slot.calls;
            slot.qpc += dt_qpc;
            if (is_startup) { ++slot.startup_calls; slot.startup_qpc += dt_qpc; }
            return;
        }
        if (cur == 0) {
            uintptr_t expected = 0;
            if (slot.key.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
                slot.src_ptr = src_ptr;
                slot.flag_r8 = flag_r8;
                slot.calls = 1;
                slot.qpc = dt_qpc;
                slot.startup_calls = is_startup ? 1 : 0;
                slot.startup_qpc = is_startup ? dt_qpc : 0;
                slot.key.store(k, std::memory_order_release);
                return;
            }
            if (expected == k) {
                ++slot.calls;
                slot.qpc += dt_qpc;
                if (is_startup) { ++slot.startup_calls; slot.startup_qpc += dt_qpc; }
                return;
            }
        }
    }
}

void QueueDirtyCtryModBit(uint64_t country, uint8_t bit, uint64_t src_file, uint8_t flag_r8, uint8_t mod_eff_flags = 0x3u) {
    for (uint32_t i = t_dirty_ctry_mod_cnt; i-- > 0; ) {
        if (t_dirty_ctry_mods[i].country == country) {
            if (bit == 1u && (t_dirty_ctry_mods[i].mask & 1u) != 0) {
                ++g_ctry_mod_coalesced;
            }
            if (bit == 1u) {
                t_dirty_ctry_mods[i].src_file = src_file;
                t_dirty_ctry_mods[i].flag_r8 |= flag_r8;
            }
            t_dirty_ctry_mods[i].mask |= bit;
            t_dirty_ctry_mods[i].mod_eff_flags |= mod_eff_flags;
            return;
        }
    }
    if (t_dirty_ctry_mod_cnt >= kMaxDirtyCtryMods) {
        FlushDirtyEstatesInternal("ctry_mod_full", 0);
    }
    DirtyCtryModEntry e{};
    e.country       = country;
    e.src_file      = src_file;
    e.flag_r8       = flag_r8;
    e.mask          = bit;
    e.mod_eff_flags = mod_eff_flags;
    t_dirty_ctry_mods[t_dirty_ctry_mod_cnt++] = e;
}

__forceinline bool CtryHasModDef(const uint8_t* ctry, void* mod_def) noexcept {
    if (!ctry || !mod_def) return false;
    const uint8_t* node = *reinterpret_cast<const uint8_t* const*>(ctry + 0x1F0u);
    for (uint32_t guard = 0u; node && guard < 4096u; ++guard) {
        const uint8_t* entry = *reinterpret_cast<const uint8_t* const*>(node);
        if (entry && *reinterpret_cast<void* const*>(entry + 0x30u) == mod_def) return true;
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x10u);
    }
    return false;
}

__forceinline uint8_t ClassifyCModSailorEnvoyBits(const void* mod_def) noexcept {
    if (!mod_def) return 0x3u;
    const auto* m = reinterpret_cast<const uint8_t*>(mod_def);
    if (*reinterpret_cast<const uintptr_t*>(m + 0xA8u) != *reinterpret_cast<const uintptr_t*>(m + 0xB0u)) {
        return 0x3u;
    }
    const auto* data_ptr = *reinterpret_cast<const int32_t* const*>(m + 0x58u);
    const int32_t sz = *reinterpret_cast<const int32_t*>(m + 0x64u);
    if (sz <= 0) return 0u;
    if (!data_ptr || sz > 2048) return 0x3u;
    uint8_t bits = 0u;
    for (int32_t i = 0; i < sz; ++i) {
        const int32_t id  = data_ptr[static_cast<size_t>(i) * 2u];
        const int32_t val = data_ptr[static_cast<size_t>(i) * 2u + 1u];
        if (id == 0x286 || val == 0) continue;
        if (id >= 0x31 && id <= 0x34) bits |= 1u;
        else if (id >= 0x1F && id <= 0x22) bits |= 2u;
        if (bits == 0x3u) break;
    }
    return bits;
}

void SnapshotCtryModIfClean(uint64_t country, uint8_t mod_eff_flags) noexcept {
    if (!country) return;
    for (uint32_t i = t_dirty_ctry_mod_cnt; i-- > 0; ) {
        if (t_dirty_ctry_mods[i].country == country) {
            t_dirty_ctry_mods[i].mod_eff_flags |= mod_eff_flags;
            return;
        }
    }
    if (t_dirty_ctry_mod_cnt >= kMaxDirtyCtryMods) {
        FlushDirtyEstatesInternal("ctry_mod_snap_full", 0);
    }
    DirtyCtryModEntry e{};
    e.country       = country;
    e.mod_eff_flags = mod_eff_flags;
    e.snap_valid    = 1u;
    ComputeCtryTempModSig(reinterpret_cast<const uint8_t*>(country), e.snap_h1, e.snap_h2, e.snap_cnt);
    t_dirty_ctry_mods[t_dirty_ctry_mod_cnt++] = e;
}

uint64_t __fastcall DetourCalcModXRay(uint64_t country, uint64_t src_file, uint64_t flag_r8, uint64_t a4) {
    eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(country));
    eu4_simcache::BumpDiploMemoEpoch();
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && t_in_ctry_mod_eff > 0 && !t_flushing_estates && country != 0) {
        QueueDirtyCtryModBit(country, 1u, src_file, static_cast<uint8_t>(flag_r8 & 0xFF), t_cur_ctry_mod_bits);
        return 0;
    }
    if (!eu4_xray::IsDeepXRayEnabled()) {
        if (eu4_simcache::IsInMonCtrySer()) {
            LARGE_INTEGER q0{}, q1{};
            QueryPerformanceCounter(&q0);
            uint64_t r = g_orig_country_calc_mod(country, src_file, flag_r8, a4);
            eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(country));
            QueryPerformanceCounter(&q1);
            eu4_simcache::RecordMonCtryCmQpc(q1.QuadPart - q0.QuadPart);
            return r;
        }
        uint64_t r = g_orig_country_calc_mod(country, src_file, flag_r8, a4);
        eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(country));
        return r;
    }
    eu4_xray::NoteSimThread();
    eu4_xray::CalcModKind prev_cmk = eu4_xray::CMK_OTHER;
    eu4_xray::OnCalcModEnter(static_cast<uintptr_t>(src_file), country, prev_cmk);
    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);
    uint64_t r = g_orig_country_calc_mod(country, src_file, flag_r8, a4);
    eu4_simcache::InvalidateCountryModCache(reinterpret_cast<const void*>(country));
    QueryPerformanceCounter(&q1);
    eu4_xray::OnCalcModExit(prev_cmk);
    int64_t dt = q1.QuadPart - q0.QuadPart;
    bool is_startup = (g_bench.days == 0);
    g_xray_calc_mod_calls.fetch_add(1, std::memory_order_relaxed);
    g_xray_calc_mod_qpc.fetch_add(dt, std::memory_order_relaxed);
    if (is_startup) {
        g_xray_calc_mod_startup_calls.fetch_add(1, std::memory_order_relaxed);
        g_xray_calc_mod_startup_qpc.fetch_add(dt, std::memory_order_relaxed);
    }
    RecordCalcModCaller(static_cast<uintptr_t>(src_file), static_cast<uint8_t>(flag_r8 & 0xFF), dt, is_startup);
    return r;
}

uint64_t __fastcall DetourCtryMod34D160(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && t_in_ctry_mod_eff > 0 && !t_flushing_estates && country != 0) {
        QueueDirtyCtryModBit(country, 2u, 0, 0, t_cur_ctry_mod_bits);
        return 0;
    }
    return g_orig_ctry_34d160(country, a2, a3, a4);
}

uint64_t __fastcall DetourCtryMod34DEA0(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && t_in_ctry_mod_eff > 0 && !t_flushing_estates && country != 0) {
        QueueDirtyCtryModBit(country, 4u, 0, 0, t_cur_ctry_mod_bits);
        return 0;
    }
    return g_orig_ctry_34dea0(country, a2, a3, a4);
}

uint64_t __fastcall DetourCtryMod2E1670(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && t_in_ctry_mod_eff > 0 && !t_flushing_estates && country != 0) {
        QueueDirtyCtryModBit(country, 8u, 0, 0, t_cur_ctry_mod_bits);
        return 0;
    }
    return g_orig_ctry_2e1670(country, a2, a3, a4);
}

__forceinline bool ProvHasModDef(const uint8_t* prov, void* mod_def) {
    auto* beg = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F0);
    auto* end = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x2F8);
    for (auto* p = beg; p < end; ++p) {
        const uint8_t* entry = *p;
        if (entry && *reinterpret_cast<void* const*>(entry + 0x30) == mod_def) return true;
    }
    return false;
}

void SnapshotProvModIfClean(int32_t pid, const uint8_t* prov) {
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces || !prov) return;
    DirtyProvQueue* q = GetDirtyProvQueue();
    uint32_t w = static_cast<uint32_t>(pid) >> 6;
    uint64_t b = 1ULL << (static_cast<uint32_t>(pid) & 63u);
    if ((q->dirty_bits[w] & b) == 0 && (q->snap_valid_bits[w] & b) == 0) {
        ComputeProvTempModSig(prov, q->snap_h1[pid], q->snap_h2[pid], q->snap_cnt[pid]);
        q->snap_valid_bits[w] |= b;
    }
}

void QueueDirtyProvMod(int32_t pid, void* prov, bool needs_revolt, bool invalidate_netdiff = false) {
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        if (needs_revolt) g_fn_prov_calc_revolt(prov, 0, 1);
        g_fn_prov_calc_mod(prov);
        ++g_prov_mod_flushed;
        return;
    }
    eu4_simcache::InvalidateProvLocalEpochs(pid);
    DirtyProvQueue* q = GetDirtyProvQueue();
    uint32_t w = static_cast<uint32_t>(pid) >> 6;
    uint64_t b = 1ULL << (static_cast<uint32_t>(pid) & 63u);
    if (invalidate_netdiff) q->snap_valid_bits[w] &= ~b;
    if (q->dirty_bits[w] & b) {
        if (needs_revolt) q->revolt_bits[w] |= b;
        ++g_prov_mod_coalesced;
        return;
    }
    q->dirty_bits[w] |= b;
    if (needs_revolt) q->revolt_bits[w] |= b;
    uint32_t idx = t_dirty_prov_mod_cnt++;
    q->pids[idx]  = static_cast<uint16_t>(pid);
    q->provs[idx] = prov;
}

void __fastcall DetourAddProvModEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.prov_mod_opt || g_cfg.verify_mode || !eff_void || !scope) {
        g_orig_add_prov_mod(eff_void, scope, a3, a4);
        return;
    }
    if (t_in_parallel_worker) {
        int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
        if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) return;
        auto* eff = reinterpret_cast<const uint8_t*>(eff_void);
        void* mod_def = *reinterpret_cast<void* const*>(eff + 0x40);
        if (!mod_def) return;
        auto* mv = *reinterpret_cast<void* const* const*>(mod_def);
        auto is_valid = reinterpret_cast<FnModIsValid>(mv[0x90 / 8]);
        if (!is_valid(mod_def)) return;

        uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        if (!gs) return;
        uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
        if (!prov_arr) return;
        auto* prov = reinterpret_cast<uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);

        if (ParHasDeferredAddedMod(pid, mod_def) || ProvHasModDef(prov, mod_def)) {
            if (t_par_mod_collector) t_par_mod_collector->AddNoopSkip();
            return;
        }
        if (t_par_mod_collector) {
            const int32_t dur = *reinterpret_cast<const int32_t*>(eff + 0x38);
            const uint8_t hidden = *reinterpret_cast<const uint8_t*>(eff + 0x68);
            t_par_added_mods.push_back({pid, mod_def});
            t_par_mod_collector->PushAddDeferred(t_par_iter_order, t_par_mod_sub_seq++, pid, prov, mod_def, dur, hidden);
        }
        return;
    }
    if (t_estate_batch_depth <= 0 || t_flushing_estates) {
        g_orig_add_prov_mod(eff_void, scope, a3, a4);
        return;
    }
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        g_orig_add_prov_mod(eff_void, scope, a3, a4);
        return;
    }
    auto* eff = reinterpret_cast<const uint8_t*>(eff_void);
    void* mod_def = *reinterpret_cast<void* const*>(eff + 0x40);
    if (!mod_def) {
        g_orig_add_prov_mod(eff_void, scope, a3, a4);
        return;
    }
    auto* mv = *reinterpret_cast<void* const* const*>(mod_def);
    auto is_valid = reinterpret_cast<FnModIsValid>(mv[0x90 / 8]);
    if (!is_valid(mod_def)) return;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) { g_orig_add_prov_mod(eff_void, scope, a3, a4); return; }
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) { g_orig_add_prov_mod(eff_void, scope, a3, a4); return; }
    auto* prov = reinterpret_cast<uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);

    int32_t dur = *reinterpret_cast<const int32_t*>(eff + 0x38);
    uint8_t hidden = *reinterpret_cast<const uint8_t*>(eff + 0x68);
    if (ProvHasModDef(prov, mod_def)) {
        ++g_prov_mod_noop_skips;
        return;
    }
    SnapshotProvModIfClean(pid, prov);
    eu4_simcache::PushSuppressProvCalcMod();
    g_fn_prov_add_mod(prov, mod_def, dur, 0, hidden);
    eu4_simcache::PopSuppressProvCalcMod();
    QueueDirtyProvMod(pid, prov, true);
}

void __fastcall DetourRemProvModEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.prov_mod_opt || g_cfg.verify_mode || !eff_void || !scope) {
        g_orig_rem_prov_mod(eff_void, scope, a3, a4);
        return;
    }
    auto* eff = reinterpret_cast<const uint8_t*>(eff_void);
    void* mod_def = *reinterpret_cast<void* const*>(eff + 0x38);
    if (!mod_def) return;

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) { g_orig_rem_prov_mod(eff_void, scope, a3, a4); return; }
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) { g_orig_rem_prov_mod(eff_void, scope, a3, a4); return; }

    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    int32_t pid = *reinterpret_cast<const int32_t*>(sc + 0x28);
    if (pid != 0) {
        if (pid < 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
            if (t_in_parallel_worker) return;
            g_orig_rem_prov_mod(eff_void, scope, a3, a4);
            return;
        }
        auto* prov = reinterpret_cast<uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
        if (t_in_parallel_worker) {
            const bool had_def_add = ParEraseDeferredAddedMod(pid, mod_def);
            const bool had_native  = ProvHasModDef(prov, mod_def);
            if (!had_def_add && !had_native) {
                if (t_par_mod_collector) t_par_mod_collector->AddNoopSkip();
                return;
            }
            if (had_def_add && t_par_mod_collector) {
                t_par_mod_collector->PushRemoveDeferred(t_par_iter_order, t_par_mod_sub_seq++, pid, prov, mod_def);
            }
            if (had_native && t_par_mod_collector) {
                auto** beg = *reinterpret_cast<uint8_t***>(prov + 0x2F0);
                auto** end = *reinterpret_cast<uint8_t***>(prov + 0x2F8);
                intptr_t cnt = (beg && end > beg) ? (end - beg) : 0;
                for (intptr_t i = cnt - 1; i >= 0; --i) {
                    uint8_t* entry = beg[i];
                    if (entry && *reinterpret_cast<void* const*>(entry + 0x30) == mod_def) {
                        const size_t tail = static_cast<size_t>(cnt - 1 - i);
                        if (tail > 0u) {
                            std::memmove(beg + i, beg + i + 1, tail * sizeof(void*));
                        }
                        --cnt;
                        *reinterpret_cast<uint8_t***>(prov + 0x2F8) = beg + cnt;
                        t_par_mod_collector->PushRemoveUnlinked(t_par_iter_order, t_par_mod_sub_seq++, pid, prov, entry);
                    }
                }
            }
            return;
        }
        if (!ProvHasModDef(prov, mod_def)) {
            ++g_prov_mod_noop_skips;
            return;
        }
        const bool batch = (t_estate_batch_depth > 0 && !t_flushing_estates);
        if (batch) {
            SnapshotProvModIfClean(pid, prov);
            eu4_simcache::PushSuppressProvCalcMod();
            g_fn_prov_rem_mod(prov, mod_def);
            eu4_simcache::PopSuppressProvCalcMod();
            QueueDirtyProvMod(pid, prov, false);
        } else {
            g_fn_prov_rem_mod(prov, mod_def);
            g_fn_prov_calc_mod(prov);
        }
        return;
    }

    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) == 0) return;
    int16_t cid = static_cast<int16_t>(tag >> 32);
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || cid < 0) return;
    int32_t ctry_cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (ctry_cnt <= 0 || cid >= ctry_cnt) return;
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr || !carr[cid]) return;
    const auto* country = reinterpret_cast<const uint8_t*>(carr[cid]);
    const int32_t* pids = *reinterpret_cast<const int32_t* const*>(country + eu4::OFF_Country_OwnedProvs + 0x08);
    int32_t cnt = *reinterpret_cast<const int32_t*>(country + eu4::OFF_Country_OwnedProvs + 0x14);
    const bool batch = (t_estate_batch_depth > 0 && !t_flushing_estates);
    for (int32_t i = 0; i < cnt; ++i) {
        int32_t opid = pids[i];
        if (opid <= 0 || static_cast<uint32_t>(opid) >= kMaxProvinces) continue;
        auto* prov = reinterpret_cast<uint8_t*>(prov_arr + static_cast<uintptr_t>(opid) * eu4::OFF_Province_Stride);
        if (!ProvHasModDef(prov, mod_def)) {
            ++g_prov_mod_noop_skips;
            continue;
        }
        if (batch) {
            SnapshotProvModIfClean(opid, prov);
            eu4_simcache::PushSuppressProvCalcMod();
            g_fn_prov_rem_mod(prov, mod_def);
            eu4_simcache::PopSuppressProvCalcMod();
            QueueDirtyProvMod(opid, prov, false);
        } else {
            g_fn_prov_rem_mod(prov, mod_def);
            g_fn_prov_calc_mod(prov);
        }
    }
}

void __fastcall DetourChangeBaseDevEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.prov_mod_opt || g_cfg.verify_mode || !eff_void || !scope ||
        t_estate_batch_depth <= 0 || t_flushing_estates) {
        g_orig_change_base_dev(eff_void, scope, a3, a4);
        return;
    }
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        g_orig_change_base_dev(eff_void, scope, a3, a4);
        return;
    }
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    uintptr_t prov_arr = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0;
    if (!prov_arr) {
        g_orig_change_base_dev(eff_void, scope, a3, a4);
        return;
    }
    auto* prov = reinterpret_cast<uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
    eu4_simcache::PushSuppressProvCalcMod();
    g_orig_change_base_dev(eff_void, scope, a3, a4);
    eu4_simcache::PopSuppressProvCalcMod();
    QueueDirtyProvMod(pid, prov, false, true);
}

struct EveryCtryPlan {
    uint16_t req_flag_id    = 0xFFFFu;
    int32_t  min_cities     = 0;
    int8_t   req_ai         = -1;
    bool     has_limit      = false;
    bool     lim_batch_safe = false;
    CompiledTrigger* lim_ct = nullptr;
    CompiledBlock*   body_blk = nullptr;
};
struct EveryCtrySlot {
    std::atomic<uintptr_t> key{0};
    EveryCtryPlan* plan = nullptr;
};
constexpr uint32_t kEveryCtryCacheSz = 1024u;
EveryCtrySlot g_every_ctry_cache[kEveryCtryCacheSz]{};

EveryCtryPlan* GetOrBuildEveryCtryPlan(void* eff_void) {
    const uintptr_t k = reinterpret_cast<uintptr_t>(eff_void);
    const uint32_t base_idx = static_cast<uint32_t>((k >> 4) * 0x9E3779B1u) & (kEveryCtryCacheSz - 1u);
    for (uint32_t probe = 0; probe < 8u; ++probe) {
        EveryCtrySlot& sl = g_every_ctry_cache[(base_idx + probe) & (kEveryCtryCacheSz - 1u)];
        uintptr_t cur = sl.key.load(std::memory_order_acquire);
        if (cur == k) return sl.plan;
        if (cur == 0u) {
            uintptr_t exp = 0u;
            if (sl.key.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
                auto* eff = reinterpret_cast<uint8_t*>(eff_void);
                auto* plan = new EveryCtryPlan();
                auto* lim_arr = *reinterpret_cast<void* const* const*>(eff + 0x40);
                int32_t lim_cnt = *reinterpret_cast<const int32_t*>(eff + 0x4C);
                plan->has_limit = (lim_cnt > 0 && lim_arr != nullptr);
                if (plan->has_limit) {
                    bool all_lim_safe = true;
                    for (int32_t i = 0; i < lim_cnt; ++i) {
                        auto* t = reinterpret_cast<const uint8_t*>(lim_arr[i]);
                        if (!t) continue;
                        uintptr_t vt = *reinterpret_cast<const uintptr_t*>(t);
                        if (!IsBatchSafeTriggerTree(t, 0)) all_lim_safe = false;
                        if (vt == g_vtbl_ctry_flag && *reinterpret_cast<const uint64_t*>(t + 0x80) == 0) {
                            uint16_t fid = *reinterpret_cast<const uint16_t*>(t + 0x68);
                            if (fid != 0xFFFFu && plan->req_flag_id == 0xFFFFu) plan->req_flag_id = fid;
                        } else if (vt == g_vtbl_trig_num_of_cities && t[0x4F] == 0 &&
                                   (*reinterpret_cast<const uint32_t*>(t + 0x60) & 0x4000u) == 0) {
                            int32_t mc = *reinterpret_cast<const int32_t*>(t + 0x68);
                            if (mc > plan->min_cities) plan->min_cities = mc;
                        } else if (vt == g_vtbl_trig_ai) {
                            plan->req_ai = (t[0x68] != 0) ? 1 : 0;
                        }
                    }
                    plan->lim_batch_safe = all_lim_safe;
                    plan->lim_ct = GetOrCompileTrigger(eff + 0x38, true, true);
                }
                plan->body_blk = GetOrCompileBlock(eff_void, false);
                sl.plan = plan;
                sl.key.store(k, std::memory_order_release);
                return plan;
            }
            cur = sl.key.load(std::memory_order_acquire);
        }
        if (cur == 1u) {
            while (sl.key.load(std::memory_order_acquire) == 1u) { _mm_pause(); }
            if (sl.key.load(std::memory_order_acquire) == k) return sl.plan;
        }
    }
    return nullptr;
}

void __fastcall DetourEveryCountryEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!eff_void || !scope || g_cfg.verify_mode || AnyFlatBypass() ||
        FastGetLocalVarDepth() > 0 || !g_fn_cscope_ctor || !g_fn_cscope_dtor) {
        g_orig_every_country(eff_void, scope, a3, a4);
        return;
    }
    EveryCtryPlan* plan = GetOrBuildEveryCtryPlan(eff_void);
    if (!plan) {
        g_orig_every_country(eff_void, scope, a3, a4);
        return;
    }
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_every_country(eff_void, scope, a3, a4);
        return;
    }
    auto* c_beg = *reinterpret_cast<void* const* const*>(gs + 0x1D08);
    int32_t c_cnt = *reinterpret_cast<const int32_t*>(gs + 0x1D14);
    if (!c_beg || c_cnt <= 0) return;

    const int32_t* ai_beg = *reinterpret_cast<const int32_t* const*>(gs + 0x1D48);
    const int32_t* ai_end = *reinterpret_cast<const int32_t* const*>(gs + 0x1D50);
    const ptrdiff_t ai_cnt = (ai_beg && ai_end > ai_beg) ? (ai_end - ai_beg) : 0;

    alignas(16) uint8_t child_sc[0xD0];
    g_fn_cscope_ctor(child_sc, nullptr, scope);

    auto* eff = reinterpret_cast<uint8_t*>(eff_void);
    auto* lim_arr = *reinterpret_cast<void* const* const*>(eff + 0x40);
    const int32_t lim_cnt = *reinterpret_cast<const int32_t*>(eff + 0x4C);
    auto* b_beg = *reinterpret_cast<void* const* const*>(eff + 0x10);
    auto* b_end = *reinterpret_cast<void* const* const*>(eff + 0x18);
    const ptrdiff_t b_cnt = (b_beg && b_end > b_beg) ? (b_end - b_beg) : 0;

    EstateBatchGuard guard;

    for (int32_t i = 0; i < c_cnt; ++i) {
        const auto* ctry = reinterpret_cast<const uint8_t*>(c_beg[i]);
        if (!ctry) continue;
        if (plan->min_cities > 0 && *reinterpret_cast<const int32_t*>(ctry + 0x1FC8) < plan->min_cities) {
            continue;
        }
        const uint64_t ctag = *reinterpret_cast<const uint64_t*>(ctry + 0x20);
        const int16_t cid = static_cast<int16_t>(ctag >> 32);
        if (plan->req_ai >= 0 && cid >= 0 && cid < ai_cnt) {
            const bool is_ai = (ai_beg[cid] == 0);
            if (is_ai != (plan->req_ai != 0)) continue;
        }
        if (plan->req_flag_id != 0xFFFFu && !CheckCountryFlagSimd(cid, plan->req_flag_id)) {
            continue;
        }
        *reinterpret_cast<int32_t*>(child_sc + 0x28) = 0;
        *reinterpret_cast<uint64_t*>(child_sc + 0x2C) = ctag;

        if (plan->has_limit) {
            bool pass = true;
            if (plan->lim_ct) {
                if (plan->lim_ct->const_result != 0) {
                    pass = (plan->lim_ct->const_result == 2);
                } else {
                    FlatTable* rd_tbl = (g_country_tables && cid >= 0 && cid < kMaxCountries) ? &g_country_tables[cid] : nullptr;
                    if (rd_tbl) EnsureImported(rd_tbl, const_cast<uint8_t*>(ctry + eu4::OFF_Country_Variables));
                    if (plan->lim_ct->has_native_trig && HasAnyDirtyBatch()) {
                        if (plan->lim_batch_safe) {
                            HOT_INC(g_wm_every_ctry_lim_skip);
                        } else {
                            FlushDirtyEstatesInternal("every_ctry_lim", 0);
                        }
                    }
                    JitTrigFn tj = plan->lim_ct->jit_fn.load(std::memory_order_acquire);
                    if (tj) {
                        HOT_INC(g_trig_jit_calls);
                        pass = tj(rd_tbl, child_sc, &g_jit_runtime);
                    } else {
                        pass = EvalCompiledTrigger(plan->lim_ct, child_sc);
                    }
                }
            } else {
                for (int32_t li = 0; li < lim_cnt; ++li) {
                    auto* lt = lim_arr[li];
                    if (!lt) continue;
                    uintptr_t lvt = *reinterpret_cast<const uintptr_t*>(lt);
                    if (!IsBatchSafeTriggerVtbl(lvt) && HasAnyDirtyBatch()) {
                        FlushDirtyEstatesInternal("every_ctry_nat_lim", lvt - g_eu4_base);
                    }
                    auto fn = reinterpret_cast<FnTrigEval>(ResolveDirectTrigFn(lvt));
                    if (!fn(lt, child_sc, 0, 0)) { pass = false; break; }
                }
            }
            if (!pass) continue;
        }

        if (b_cnt <= 0) continue;
        if (plan->body_blk) {
            ExecutePreparedBlock(plan->body_blk, eff_void, child_sc, a3);
        } else {
            for (ptrdiff_t bi = 0; bi < b_cnt; ++bi) {
                auto* ce = b_beg[bi];
                if (!ce) continue;
                if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ce)) {
                    uintptr_t cvt_u = *reinterpret_cast<const uintptr_t*>(ce);
                    FlushDirtyEstatesInternal("every_ctry_body", cvt_u - g_eu4_base);
                }
                auto* cvt = *reinterpret_cast<void* const* const*>(ce);
                reinterpret_cast<FnEffExec>(cvt[0x78 / 8])(ce, child_sc, a3, a4);
            }
        }
    }

    g_fn_cscope_dtor(child_sc);
}

void __fastcall DetourAddCtryModEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_in_parallel_worker && t_par_ctry_collector != nullptr && eff_void && scope) {
        const auto* sc = reinterpret_cast<const uint8_t*>(scope);
        const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] != 0 ? 0x44u : 0x2Cu));
        if ((tag >> 56) != 0) {
            ParallelCtryMutItem it{};
            it.outer_iter_idx = t_par_iter_order;
            it.inner_prov_idx = t_par_inner_prov_idx;
            it.sub_seq        = t_par_ctry_sub_seq++;
            it.cid            = static_cast<int16_t>(tag >> 32);
            it.ctry_tag       = tag;
            it.eff_ptr        = eff_void;
            it.arg3           = a3;
            it.op             = ParallelCtryMutOp::ModAdd;
            t_par_ctry_collector->PushOnShard(eng::par::DeterministicPool::CurrentWorkerIndex(), it);
            return;
        }
    }
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && t_estate_batch_depth > 0 && !t_flushing_estates) {
        uint8_t mod_bits = 0x3u;
        if (eff_void && scope) {
            void* mod_def = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(eff_void) + 0x40u);
            mod_bits = ClassifyCModSailorEnvoyBits(mod_def);
            const uint8_t* ctry = GetCountryFromScopeFast(scope);
            if (ctry) SnapshotCtryModIfClean(reinterpret_cast<uint64_t>(ctry), mod_bits);
        }
        const uint8_t prev_bits = t_cur_ctry_mod_bits;
        t_cur_ctry_mod_bits = mod_bits;
        ++t_in_ctry_mod_eff;
        g_orig_add_ctry_mod(eff_void, scope, a3, a4);
        --t_in_ctry_mod_eff;
        t_cur_ctry_mod_bits = prev_bits;
        return;
    }
    g_orig_add_ctry_mod(eff_void, scope, a3, a4);
}

void __fastcall DetourSetCtryFlagEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_in_parallel_worker && t_par_ctry_collector != nullptr && eff_void && scope) {
        const auto* sc = reinterpret_cast<const uint8_t*>(scope);
        const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] != 0 ? 0x44u : 0x2Cu));
        if ((tag >> 56) != 0) {
            ParallelCtryMutItem it{};
            it.outer_iter_idx = t_par_iter_order;
            it.inner_prov_idx = t_par_inner_prov_idx;
            it.sub_seq        = t_par_ctry_sub_seq++;
            it.cid            = static_cast<int16_t>(tag >> 32);
            it.var_id         = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(eff_void) + 0x38);
            it.ctry_tag       = tag;
            it.eff_ptr        = eff_void;
            it.arg3           = a3;
            it.op             = ParallelCtryMutOp::FlagSet;
            t_par_ctry_collector->PushOnShard(eng::par::DeterministicPool::CurrentWorkerIndex(), it);
            return;
        }
    }
    g_orig_set_ctry_flag(eff_void, scope, a3, a4);
}

void __fastcall DetourClrCtryFlagEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_in_parallel_worker && t_par_ctry_collector != nullptr && eff_void && scope) {
        const auto* sc = reinterpret_cast<const uint8_t*>(scope);
        const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4B] != 0 ? 0x44u : 0x2Cu));
        if ((tag >> 56) != 0) {
            ParallelCtryMutItem it{};
            it.outer_iter_idx = t_par_iter_order;
            it.inner_prov_idx = t_par_inner_prov_idx;
            it.sub_seq        = t_par_ctry_sub_seq++;
            it.cid            = static_cast<int16_t>(tag >> 32);
            it.var_id         = *reinterpret_cast<const uint16_t*>(reinterpret_cast<const uint8_t*>(eff_void) + 0x38);
            it.ctry_tag       = tag;
            it.eff_ptr        = eff_void;
            it.arg3           = a3;
            it.op             = ParallelCtryMutOp::FlagClr;
            t_par_ctry_collector->PushOnShard(eng::par::DeterministicPool::CurrentWorkerIndex(), it);
            return;
        }
    }
    g_orig_clr_ctry_flag(eff_void, scope, a3, a4);
}

void __fastcall DetourRemCtryModEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    const uint8_t* ctry_for_bloom = scope ? GetCountryFromScopeFast(scope) : nullptr;
    if (g_cfg.country_mod_opt && !g_cfg.verify_mode && eff_void && scope) {
        const auto* sc = reinterpret_cast<const uint8_t*>(scope);
        const uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + (sc[0x4Bu] != 0u ? 0x44u : 0x2Cu));
        if ((tag >> 56) != 0ULL) {
            const uint8_t* ctry = ctry_for_bloom;
            void* mod_def = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(eff_void) + 0x38u);
            if (ctry && mod_def && !CtryHasModDef(ctry, mod_def)) {
                HOT_INC(g_wm_ctry_mod_noop);
                return;
            }
            if (t_estate_batch_depth > 0 && !t_flushing_estates) {
                const uint8_t mod_bits = ClassifyCModSailorEnvoyBits(mod_def);
                if (ctry) SnapshotCtryModIfClean(reinterpret_cast<uint64_t>(ctry), mod_bits);
                const uint8_t prev_bits = t_cur_ctry_mod_bits;
                t_cur_ctry_mod_bits = mod_bits;
                ++t_in_ctry_mod_eff;
                NotifyCountryModListChanged(ctry);
                g_orig_rem_ctry_mod(eff_void, scope, a3, a4);
                NotifyCountryModListChanged(ctry);
                --t_in_ctry_mod_eff;
                t_cur_ctry_mod_bits = prev_bits;
                return;
            }
        }
    }
    NotifyCountryModListChanged(ctry_for_bloom);
    g_orig_rem_ctry_mod(eff_void, scope, a3, a4);
    NotifyCountryModListChanged(ctry_for_bloom);
}

void __fastcall DetourRemBuildingEff(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.verify_mode && eff_void && scope) {
        const int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28u);
        if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
            const auto* bldg = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(eff_void) + 0x38u);
            if (!bldg) {
                HOT_INC(g_wm_rem_bldg_noop);
                return;
            }
            const int32_t bid = *reinterpret_cast<const int32_t*>(bldg + 0x14u);
            if (bid == 0) {
                HOT_INC(g_wm_rem_bldg_noop);
                return;
            }
            const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
            const uintptr_t pa = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
            if (pa) {
                const auto* prov = reinterpret_cast<const uint8_t*>(pa + static_cast<int64_t>(pid) * eu4::OFF_Province_Stride);
                const auto* beg = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x3B0u);
                const auto* end = *reinterpret_cast<const uint8_t* const* const*>(prov + 0x3B8u);
                const ptrdiff_t cnt = (beg && end > beg) ? ((end - beg) >> 1) : 0;
                if (bid >= cnt) {
                    HOT_INC(g_wm_rem_bldg_noop);
                    return;
                }
                if (bid > 0) {
                    const uint8_t* slot = beg[static_cast<size_t>(bid) * 2u];
                    if (!slot || *reinterpret_cast<const int32_t*>(slot + 0x14u) == 0) {
                        HOT_INC(g_wm_rem_bldg_noop);
                        return;
                    }
                }
            }
        }
    }
    g_orig_rem_bldg_eff(eff_void, scope, a3, a4);
}

void __fastcall DetourWhileEffect(void* eff_void, void* scope, uint64_t a3, uint64_t a4) {
    if (!g_cfg.fast_while_loop || g_cfg.verify_mode || !eff_void || !scope ||
        AnyFlatBypass() || FastGetLocalVarDepth() > 0) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("while_bypass", 0);
        g_orig_while_eff(eff_void, scope, a3, a4);
        return;
    }
    auto* we = reinterpret_cast<uint8_t*>(eff_void);
    int32_t lim_cnt = *reinterpret_cast<const int32_t*>(we + 0x4C);
    if (lim_cnt <= 0) return;

    CompiledTrigger* lim_ct = GetOrCompileTrigger(we + 0x38);
    CompiledBlock* body_blk = GetOrCompileBlock(eff_void, false);
    if (body_blk && body_blk->pure_var_ops < 2u) body_blk = nullptr;
    if (!lim_ct && !body_blk) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("while_uncomp", 0);
        g_orig_while_eff(eff_void, scope, a3, a4);
        return;
    }

    void* dst_cv = nullptr;
    FlatTable* dst_tbl = ResolveTargetScope(scope, dst_cv);
    void* rd_cv = nullptr;
    FlatTable* rd_tbl = ResolveReadScope(scope, rd_cv);
    if (!dst_tbl || !dst_cv) {
        if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("while_noscope", 0);
        g_orig_while_eff(eff_void, scope, a3, a4);
        return;
    }
    EnsureImported(dst_tbl, dst_cv);
    if (rd_tbl && rd_cv && rd_tbl != dst_tbl) EnsureImported(rd_tbl, rd_cv);

    ++g_while_fast_calls;
    EstateBatchGuard guard;

    auto* lim_arr = *reinterpret_cast<void* const* const*>(we + 0x40);
    auto* b_beg = *reinterpret_cast<void* const* const*>(we + 0x10);
    auto* b_end = *reinterpret_cast<void* const* const*>(we + 0x18);

    uint32_t iter = 0;
    for (; iter < 100000u; ++iter) {
        EnsureImported(dst_tbl, dst_cv);
        if (rd_tbl && rd_cv && rd_tbl != dst_tbl) EnsureImported(rd_tbl, rd_cv);
        bool cond = true;
        if (lim_ct) {
            if (lim_ct->const_result != 0) {
                cond = (lim_ct->const_result == 2);
            } else {
                JitTrigFn tj = lim_ct->jit_fn.load(std::memory_order_acquire);
                if (tj) {
                    if (lim_ct->has_native_trig && HasAnyDirtyBatch()) {
                        FlushDirtyEstatesInternal("while_lim_jit", 0);
                    }
                    HOT_INC(g_trig_jit_calls);
                    cond = tj(rd_tbl, scope, &g_jit_runtime);
                } else {
                    cond = DetourLogicTrigger<0>(we + 0x38, scope, 0, 0);
                }
            }
        } else {
            if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("while_lim_nat", 0);
            for (int32_t i = 0; i < lim_cnt; ++i) {
                void* lt = lim_arr[i];
                auto* vt = *reinterpret_cast<void* const* const*>(lt);
                auto fn = reinterpret_cast<FnTrigEval>(vt[0x30 / 8]);
                if (!fn(lt, scope, 0, 0)) { cond = false; break; }
            }
        }
        if (!cond) break;

        ++g_while_fast_iters;
        if (body_blk) {
            JitBlockFn bj = body_blk->jit_fn.load(std::memory_order_acquire);
            if (bj) {
                HOT_INC(g_jit_exec_calls);
                g_bytecode_ops_executed.fetch_add(body_blk->pure_var_ops, std::memory_order_relaxed);
                bj(dst_tbl, rd_tbl, scope, a3, &g_jit_runtime);
            } else {
                RunCompiledBlock(body_blk, scope, a3);
            }
        } else {
            for (auto* p = b_beg; p < b_end; ++p) {
                void* ch = *p;
                if (!ch) continue;
                if (HasAnyDirtyBatch() && !IsEstateBatchSafeEffect(ch)) {
                    auto* vt = *reinterpret_cast<void* const* const*>(ch);
                    FlushDirtyEstatesInternal("while_body_ch", reinterpret_cast<uintptr_t>(vt) - g_eu4_base);
                }
                auto* vt = *reinterpret_cast<void* const* const*>(ch);
                auto fn = reinterpret_cast<FnEffExec>(vt[0x78 / 8]);
                fn(ch, scope, a3, a4);
            }
        }
    }
    if (iter > 0 && body_blk) {
        if (!IsProvinceFlatTable(dst_tbl) && !t_in_parallel_worker) {
            g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
            NoteCountryVarMutated(dst_tbl);
        }
        if (eu4_simcache::IsInAiForeignMinister()) {
            eu4_simcache::BumpDiploMemoEpoch();
        }
    }
}

bool __fastcall DetourHasProvModTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_force_native_trig || !g_cfg.fast_mod_triggers || g_cfg.verify_mode || !trig_void || !scope) {
        return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    }
    int32_t pid = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    if (pid <= 0 || static_cast<uint32_t>(pid) >= kMaxProvinces) {
        return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    }
    auto* tr = reinterpret_cast<const uint8_t*>(trig_void);
    if (*reinterpret_cast<void* const*>(tr + 0x70) != nullptr) {
        return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    }
    void* mod_def = *reinterpret_cast<void* const*>(tr + 0x68);
    if (!mod_def) return false;
    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    uintptr_t prov_arr = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_arr) return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    const auto* prov = reinterpret_cast<const uint8_t*>(prov_arr + static_cast<uintptr_t>(pid) * eu4::OFF_Province_Stride);
    HOT_INC(g_fast_has_prov_mod);
    bool fast_r = (t_in_parallel_worker && ParHasDeferredAddedMod(pid, mod_def)) || ProvHasModDef(prov, mod_def);
    return VerifyTrigOrReturn("HasProvMod", trig_void, fast_r, [&] {
        return g_orig_has_prov_mod(trig_void, scope, a3, a4);
    });
}

bool __fastcall DetourHasCtryModTrig(void* trig_void, void* scope, uint64_t a3, uint64_t a4) {
    if (t_force_native_trig || !g_cfg.fast_mod_triggers || g_cfg.verify_mode || !trig_void || !scope) {
        return g_orig_has_ctry_mod(trig_void, scope, a3, a4);
    }
    auto* sc = reinterpret_cast<const uint8_t*>(scope);
    uint32_t off = (sc[0x4B] != 0) ? 0x44u : 0x2Cu;
    uint64_t tag = *reinterpret_cast<const uint64_t*>(sc + off);
    if ((tag >> 56) == 0) {
        return g_orig_has_ctry_mod(trig_void, scope, a3, a4);
    }
    int16_t cid = static_cast<int16_t>(tag >> 32);
    uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!cm || cid < 0) return g_orig_has_ctry_mod(trig_void, scope, a3, a4);
    int32_t ctry_cnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (ctry_cnt <= 0 || cid >= ctry_cnt) return g_orig_has_ctry_mod(trig_void, scope, a3, a4);
    const auto* carr = *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array);
    if (!carr || !carr[cid]) return false;
    const auto* country = reinterpret_cast<const uint8_t*>(carr[cid]);
    void* mod_def = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(trig_void) + 0x68);
    if (!mod_def) return false;

    HOT_INC(g_fast_has_ctry_mod);
    const bool fast_r = HasCountryModifierFast(country, mod_def);
    return VerifyTrigOrReturn("HasCtryMod", trig_void, fast_r, [&] {
        return g_orig_has_ctry_mod(trig_void, scope, a3, a4);
    });
}

uint64_t __fastcall DetourLocResolve(uint64_t parser_u, uint64_t slice_u, uint64_t a3, uint64_t a4) {
    if (parser_u && slice_u && !g_cfg.verify_mode) {
        auto* parser = reinterpret_cast<const uint8_t*>(parser_u);
        int32_t stype = *reinterpret_cast<const int32_t*>(parser + 0x28);
        void* cv = nullptr;
        FlatTable* tbl = nullptr;
        if (stype == 2) {
            uintptr_t prov = *reinterpret_cast<const uintptr_t*>(parser + 0x40);
            if (prov) {
                cv = reinterpret_cast<void*>(prov + eu4::OFF_Province_Variables);
                tbl = LookupTableForCVariables(cv);
            }
        } else if (stype == 1) {
            uintptr_t ctry = *reinterpret_cast<const uintptr_t*>(parser + 0x38);
            if (ctry) {
                cv = reinterpret_cast<void*>(ctry + eu4::OFF_Country_Variables);
                tbl = LookupTableForCVariables(cv);
            }
        } else if (stype == 0) {
            void* sc = *reinterpret_cast<void* const*>(parser + 0x30);
            if (sc) tbl = ResolveTargetScope(sc, cv);
        }
        if (tbl && cv) {
            const char* ptr = *reinterpret_cast<const char* const*>(slice_u);
            uint32_t len = *reinterpret_cast<const uint32_t*>(slice_u + 8);
            if (ptr && len > 0) {
                uint16_t vid = (len <= 512) ? FindExistingVarId(ptr, len) : 0;
                if (vid == 0) {
                    const void* dot = memchr(ptr, '.', len);
                    if (dot) {
                        size_t tok_len = static_cast<size_t>(reinterpret_cast<const char*>(dot) - ptr);
                        if (tok_len > 0 && tok_len <= 512) {
                            vid = FindExistingVarId(ptr, tok_len);
                        }
                    }
                }
                if (vid != 0) SyncSingleVarIfDirty(tbl, cv, vid);
            }
        }
    }
    return g_orig_loc_resolve(parser_u, slice_u, a3, a4);
}

uint64_t __fastcall DetourRecalcEstate(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    uintptr_t ret_rva = eu4_xray::IsDeepXRayEnabled()
                        ? (reinterpret_cast<uintptr_t>(_ReturnAddress()) - g_eu4_base) : 0;
    if (g_cfg.estate_batch && !g_cfg.verify_mode && country != 0 && t_estate_batch_depth > 0 && !t_flushing_estates) {
        for (uint32_t i = t_dirty_estate_cnt; i-- > 0; ) {
            if (t_dirty_estates[i] == country) {
                ++g_estate_coalesced;
                if (g_bench.days == 0) ++g_estate_startup_coalesced;
                if (ret_rva) eu4_xray::RecordRecalcEstateRet(ret_rva, true);
                return 0;
            }
        }
        if (ret_rva) eu4_xray::RecordRecalcEstateRet(ret_rva, false);
        if (t_dirty_estate_cnt < kMaxDirtyEstates) {
            t_dirty_estates[t_dirty_estate_cnt++] = country;
            return 0;
        }
        FlushDirtyEstatesInternal("batch_full", 0);
        t_dirty_estates[t_dirty_estate_cnt++] = country;
        return 0;
    }
    if (ret_rva) eu4_xray::RecordRecalcEstateRet(ret_rva, false);
    ++g_estate_executed;
    return g_orig_recalc_estate(country, a2, a3, a4);
}

uint64_t __fastcall DetourCountryReset(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (t_dirty_estate_cnt > 0) {
        for (uint32_t i = 0; i < t_dirty_estate_cnt; ++i) {
            if (t_dirty_estates[i] == country) {
                t_dirty_estates[i] = t_dirty_estates[--t_dirty_estate_cnt];
                break;
            }
        }
    }
    if (t_dirty_ctry_mod_cnt > 0) {
        for (uint32_t i = 0; i < t_dirty_ctry_mod_cnt; ++i) {
            if (t_dirty_ctry_mods[i].country == country) {
                t_dirty_ctry_mods[i] = t_dirty_ctry_mods[--t_dirty_ctry_mod_cnt];
                break;
            }
        }
    }
    FlatTable* ctry_tbl = country
        ? LookupTableForCVariables(reinterpret_cast<void*>(country + eu4::OFF_Country_Variables))
        : nullptr;
    if (ctry_tbl) InvalidateTable(ctry_tbl);
    NotifyCountryModListChanged(reinterpret_cast<const void*>(country));
    uint64_t r = g_orig_country_reset(country, a2, a3, a4);
    NotifyCountryModListChanged(reinterpret_cast<const void*>(country));
    if (ctry_tbl) InvalidateTable(ctry_tbl);
    InvalidateCountryFlagIndex();
    g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
    return r;
}

uint64_t __fastcall DetourMapClear(uint64_t map_ptr, uint64_t a2, uint64_t a3, uint64_t a4) {
    FlatTable* tbl = (map_ptr > 0x10)
        ? LookupTableForCVariables(reinterpret_cast<void*>(map_ptr - 0x10))
        : nullptr;
    if (tbl) InvalidateTable(tbl);
    uint64_t r = g_orig_map_clear(map_ptr, a2, a3, a4);
    if (tbl) InvalidateTable(tbl);
    return r;
}

uint64_t __fastcall DetourNativeMutGlobal(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, Fn4 orig) {
    FlushAllDirtyTables();
    InvalidateAllCountryTables();
    InvalidateAllProvinceTables();
    ++t_bypass_flat_vars;
    uint64_t r = orig(a1, a2, a3, a4);
    --t_bypass_flat_vars;
    InvalidateAllCountryTables();
    InvalidateAllProvinceTables();
    InvalidateCountryFlagIndex();
    InvalidateProvFlagIndex();
    g_global_flag_epoch.fetch_add(1u, std::memory_order_release);
    g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
    return r;
}

uint64_t RunTargetedCountryMut(const int16_t* cids, uint32_t cid_cnt, bool push_bypass,
                               uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, Fn4 orig) {
    if (push_bypass && (t_bypass_cid_cnt + cid_cnt > 64u)) {
        return DetourNativeMutGlobal(a1, a2, a3, a4, orig);
    }
    const uint32_t prev_bypass = t_bypass_cid_cnt;
    for (uint32_t i = 0u; i < cid_cnt; ++i) {
        const int16_t cid = cids[i];
        void* cv = nullptr;
        FlatTable* tbl = ResolveCountryTable(cid, cv);
        if (tbl && cv) {
            FlushTableToNative(tbl, cv);
            InvalidateTable(tbl);
        }
        if (push_bypass) {
            t_bypass_cids[t_bypass_cid_cnt++] = cid;
        }
    }
    uint64_t r = orig(a1, a2, a3, a4);
    if (push_bypass) {
        t_bypass_cid_cnt = prev_bypass;
    }
    for (uint32_t i = 0u; i < cid_cnt; ++i) {
        const int16_t cid = cids[i];
        if (g_country_tables && cid >= 0 && static_cast<uint32_t>(cid) < kMaxCountries) {
            FlatTable* tbl = &g_country_tables[cid];
            InvalidateTable(tbl);
            NoteCountryVarMutated(tbl);
        }
    }
    g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
    g_mut_targeted.fetch_add(1u, std::memory_order_relaxed);
    return r;
}

uint64_t __fastcall DetourMut1(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (!a1 || g_cfg.verify_mode) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut1);
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (gs && *reinterpret_cast<const uint8_t*>(gs + 0x7484) == 0u) {
        g_mut_targeted.fetch_add(1u, std::memory_order_relaxed);
        return g_orig_mut1(a1, a2, a3, a4);
    }
    int16_t cids[64];
    uint32_t cnt = 0u;
    const auto* combat = reinterpret_cast<const uint8_t*>(a1);
    for (int s = 0; s < 2; ++s) {
        const auto* side = *reinterpret_cast<const uint8_t* const*>(combat + (s == 0 ? 0x20 : 0x28));
        if (!side) continue;
        const uint8_t* beg = *reinterpret_cast<const uint8_t* const*>(side + 0x100);
        const uint8_t* end = *reinterpret_cast<const uint8_t* const*>(side + 0x108);
        if (beg == end) continue;
        if (!beg || end < beg) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut1);
        const ptrdiff_t bytes = end - beg;
        if ((bytes & 0x1F) != 0 || bytes > (64 * 0x20)) {
            return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut1);
        }
        for (const uint8_t* p = beg; p < end; p += 0x20) {
            const uint64_t tag = *reinterpret_cast<const uint64_t*>(p + 0x10);
            const int16_t cid = static_cast<int16_t>(tag >> 32);
            if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) continue;
            bool dup = false;
            for (uint32_t j = 0u; j < cnt; ++j) {
                if (cids[j] == cid) { dup = true; break; }
            }
            if (!dup) {
                if (cnt >= 64u) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut1);
                cids[cnt++] = cid;
            }
        }
    }
    return RunTargetedCountryMut(cids, cnt, true, a1, a2, a3, a4, g_orig_mut1);
}
uint64_t __fastcall DetourMut2(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (!a1 || g_cfg.verify_mode) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut2);
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(a1 + 0x10);
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) {
        return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut2);
    }
    return RunTargetedCountryMut(&cid, 1u, false, a1, a2, a3, a4, g_orig_mut2);
}
uint64_t __fastcall DetourMut3(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (!a1 || g_cfg.verify_mode) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut3);
    int16_t cids[2];
    uint32_t cnt = 0u;
    const int16_t cid1 = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(a1 + 0x10)) >> 32);
    const int16_t cid2 = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(a1 + 0x18)) >> 32);
    if (cid1 >= 0 && static_cast<uint32_t>(cid1) < kMaxCountries) cids[cnt++] = cid1;
    if (cid2 >= 0 && static_cast<uint32_t>(cid2) < kMaxCountries && (cnt == 0u || cids[0] != cid2)) cids[cnt++] = cid2;
    if (cnt == 0u) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut3);
    return RunTargetedCountryMut(cids, cnt, false, a1, a2, a3, a4, g_orig_mut3);
}
uint64_t __fastcall DetourMut4(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (!a1 || g_cfg.verify_mode) return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut4);
    if (*reinterpret_cast<const uint64_t*>(a1 + 0x50) == 0ULL) {
        g_mut_targeted.fetch_add(1u, std::memory_order_relaxed);
        return g_orig_mut4(a1, a2, a3, a4);
    }
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(a1 + 0x10);
    const int16_t cid = static_cast<int16_t>(tag >> 32);
    if (cid < 0 || static_cast<uint32_t>(cid) >= kMaxCountries) {
        return DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_mut4);
    }
    return RunTargetedCountryMut(&cid, 1u, true, a1, a2, a3, a4, g_orig_mut4);
}
uint64_t __fastcall DetourChangeTags(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::FlushDeferredTradeRouteClearAll();
    uint64_t r = 0;
    if (!g_cfg.fast_variables) {
        r = g_orig_change_tags(a1, a2, a3, a4);
    } else if (!g_cfg.verify_mode && a2 != 0 && a3 != 0) {
        int16_t cids[2]{};
        uint32_t cnt = 0u;
        const int16_t old_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(a2)) >> 32);
        const int16_t new_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(a3)) >> 32);
        if (old_cid >= 0 && static_cast<uint32_t>(old_cid) < kMaxCountries) cids[cnt++] = old_cid;
        if (new_cid >= 0 && static_cast<uint32_t>(new_cid) < kMaxCountries && (cnt == 0u || cids[0] != new_cid)) cids[cnt++] = new_cid;
        if (cnt > 0u) {
            r = RunTargetedCountryMut(cids, cnt, true, a1, a2, a3, a4, g_orig_change_tags);
        } else {
            r = DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_change_tags);
        }
    } else {
        r = DetourNativeMutGlobal(a1, a2, a3, a4, g_orig_change_tags);
    }
    eu4_rk::MarkWorldReligDirty();
    eu4_simcache::NotifyProvOwnerMutated();
    eu4_simcache::InvalidateSimCachesGlobal();
    InvalidateCountryFlagIndex();
    InvalidateProvFlagIndex();
    NotifyCountryModBloomGlobalInvalidate();
    g_global_flag_epoch.fetch_add(1, std::memory_order_release);
    g_pure_any_ctry_epoch.fetch_add(1, std::memory_order_release);
    return r;
}

bool SafeReadDate(uintptr_t gs, eu4::DecodedDate& out) {
    __try {
        if (!gs) return false;
        int32_t raw = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
        out = eu4::DecodeEu4Date(raw);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SafeCopyCallerLabel(uintptr_t src_ptr, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (src_ptr < 0x10000) {
        sprintf_s(out, out_sz, "<null/0x%llX>", static_cast<unsigned long long>(src_ptr));
        return;
    }
    __try {
        const char* s = reinterpret_cast<const char*>(src_ptr);
        size_t n = 0;
        while (n < 120 && s[n] >= 32 && s[n] < 127) ++n;
        if (n >= 4 && s[n] == '\0') {
            const char* base = s;
            for (size_t i = 0; i < n; ++i) {
                if (s[i] == '\\' || s[i] == '/') base = s + i + 1;
            }
            strncpy_s(out, out_sz, base, _TRUNCATE);
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    sprintf_s(out, out_sz, "0x%llX", static_cast<unsigned long long>(src_ptr));
}

void WriteAccelSummary() {
    auto ps_chk = eu4_parser::GetParserStats();
    if (!g_cfg.summary_path[0] || (g_bench.days == 0 && ps_chk.lexer_calls == 0)) return;
    if (g_bench.days == 0 && GetFileAttributesA(g_cfg.summary_path) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = nullptr;
    if (fopen_s(&f, g_cfg.summary_path, "wb") != 0 || !f) return;

    auto hs = perf_hook::GetHookStats();
    fprintf(f, "================================================================================\n");
    fprintf(f, "  EU4 1.37.5.0 v%s (%s) Benchmark Summary\n",
            EU4_PERF_VERSION_STR,
            g_cfg.verify_mode ? "DUAL-TRACK VERIFY" : "UNIVERSAL NATIVE ALGO + MIMALLOC + MOD-BATCH + O(K) BITSET + TIERED JIT");
    fprintf(f, "================================================================================\n");
    fprintf(f, "Total Days          : %llu\n", static_cast<unsigned long long>(g_bench.days));
    fprintf(f, "Total DailyUpdate   : %.2f ms (avg %.2f ms/day)\n",
            g_bench.total_ms, g_bench.days ? (g_bench.total_ms / static_cast<double>(g_bench.days)) : 0.0);
    if (g_bench.jan1_n)
        fprintf(f, "  Jan 1 (%llu days)  : total %.2f ms (avg %.2f ms/day)\n",
                static_cast<unsigned long long>(g_bench.jan1_n), g_bench.jan1_ms, g_bench.jan1_ms / g_bench.jan1_n);
    if (g_bench.jan2_n)
        fprintf(f, "  Jan 2 (%llu days)  : total %.2f ms (avg %.2f ms/day)\n",
                static_cast<unsigned long long>(g_bench.jan2_n), g_bench.jan2_ms, g_bench.jan2_ms / g_bench.jan2_n);
    if (g_bench.feb1_n)
        fprintf(f, "  Feb 1 (%llu days)  : total %.2f ms (avg %.2f ms/day)\n",
                static_cast<unsigned long long>(g_bench.feb1_n), g_bench.feb1_ms, g_bench.feb1_ms / g_bench.feb1_n);
    if (g_bench.month1_n)
        fprintf(f, "  Other 1st (%llu)   : total %.2f ms (avg %.2f ms/day)\n",
                static_cast<unsigned long long>(g_bench.month1_n), g_bench.month1_ms, g_bench.month1_ms / g_bench.month1_n);
    if (g_bench.other_n)
        fprintf(f, "  Normal (%llu days) : total %.2f ms (avg %.2f ms/day)\n",
                static_cast<unsigned long long>(g_bench.other_n), g_bench.other_ms, g_bench.other_ms / g_bench.other_n);

    double ds_ms = static_cast<double>(g_xray_daily_sub_qpc.load()) * g_qpc_to_ms;
    double ms_ms = static_cast<double>(g_xray_monthly_sub_qpc.load()) * g_qpc_to_ms;
    double cm_ms = static_cast<double>(g_xray_calc_mod_qpc.load()) * g_qpc_to_ms;
    double cm_st_ms = static_cast<double>(g_xray_calc_mod_startup_qpc.load()) * g_qpc_to_ms;
    double tot_nz = (g_bench.total_ms > 0.0) ? g_bench.total_ms : 1.0;
    fprintf(f, "\nRemaining Hotspot X-Ray:\n");
    fprintf(f, "  DailySub             : %8.2f ms (%5.1f%% of DailyUpdate)\n", ds_ms, 100.0 * ds_ms / tot_nz);
    fprintf(f, "  MonthlySub           : %8.2f ms (%5.1f%% of DailyUpdate)\n", ms_ms, 100.0 * ms_ms / tot_nz);
    fprintf(f, "  CountryCalcMod       : %8.2f ms (%5.1f%% | total=%llu | startup=%llu calls, %.2f ms)\n",
            cm_ms, 100.0 * cm_ms / tot_nz,
            static_cast<unsigned long long>(g_xray_calc_mod_calls.load()),
            static_cast<unsigned long long>(g_xray_calc_mod_startup_calls.load()), cm_st_ms);

    struct CallerSnap { uintptr_t src; uint8_t r8; uint64_t calls; int64_t qpc; uint64_t st_calls; int64_t st_qpc; };
    std::vector<CallerSnap> snaps;
    snaps.reserve(64);
    for (uint32_t i = 0; i < kMaxCalcModCallers; ++i) {
        uintptr_t k = g_calcmod_callers[i].key.load(std::memory_order_acquire);
        if (k > 1 && g_calcmod_callers[i].calls > 0) {
            snaps.push_back({g_calcmod_callers[i].src_ptr, g_calcmod_callers[i].flag_r8,
                             g_calcmod_callers[i].calls, g_calcmod_callers[i].qpc,
                             g_calcmod_callers[i].startup_calls, g_calcmod_callers[i].startup_qpc});
        }
    }
    for (size_t i = 0; i < snaps.size(); ++i) {
        for (size_t j = i + 1; j < snaps.size(); ++j) {
            if (snaps[j].qpc > snaps[i].qpc) std::swap(snaps[i], snaps[j]);
        }
    }
    if (!snaps.empty()) {
        fprintf(f, "  Top CountryCalcMod Callers:\n");
        size_t lim = (snaps.size() < 15) ? snaps.size() : 15;
        for (size_t i = 0; i < lim; ++i) {
            char lbl[64];
            SafeCopyCallerLabel(snaps[i].src, lbl, sizeof(lbl));
            fprintf(f, "    #%-2zu %-34s r8=%u : %7llu calls, %8.2f ms (startup: %6llu, %7.2f ms)\n",
                    i + 1, lbl, static_cast<unsigned>(snaps[i].r8),
                    static_cast<unsigned long long>(snaps[i].calls),
                    static_cast<double>(snaps[i].qpc) * g_qpc_to_ms,
                    static_cast<unsigned long long>(snaps[i].st_calls),
                    static_cast<double>(snaps[i].st_qpc) * g_qpc_to_ms);
        }
    }

    fprintf(f, "\nLayer 0 (Imperceptible Hook Engine):\n");
    fprintf(f, "  Pure VTable Hooks    : %zu (0 .text bytes modified!)\n", hs.vtable_hooks);
    fprintf(f, "  5-Byte Near Inline   : %zu (fallback 14B: %zu, total .text patched: %zu bytes)\n",
            hs.inline_near5_hooks, hs.inline_abs14_hooks, hs.total_text_bytes_patched);

    fprintf(f, "\nLayer 1 (Universal Clausewitz v1.0) Stats:\n");
    fprintf(f, "  Interned Var Names   : %u\n", g_next_var_id.load() - 1);
    fprintf(f, "  Native Imports       : %llu\n", static_cast<unsigned long long>(g_import_count.load()));
    fprintf(f, "  Fast SaveLoad Vars   : read=%llu | write=%llu (calls=%llu, flush_avoid=%llu, %.1fms)\n",
            static_cast<unsigned long long>(g_fast_readmember_cnt),
            static_cast<unsigned long long>(g_fast_savewrite_vars),
            static_cast<unsigned long long>(g_fast_savewrite_calls),
            static_cast<unsigned long long>(g_fast_savewrite_flushes_avoided),
            static_cast<double>(g_fast_savewrite_qpc) * g_qpc_to_ms);
    fprintf(f, "  Dirty Flushes        : %llu (UI LocVar 1-var syncs=%llu | fast div0=%llu, round=%llu, mod=%llu, export=%llu)\n",
            static_cast<unsigned long long>(g_flush_count.load()),
            static_cast<unsigned long long>(g_loc_var_syncs),
            static_cast<unsigned long long>(g_div0_fast_cnt.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_round_fast_cnt.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_mod_fast_cnt.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_export_var_fast_cnt.load(std::memory_order_relaxed)));
    fprintf(f, "  Estate Recalc Batch  : coalesced=%llu (startup=%llu), executed=%llu\n",
            static_cast<unsigned long long>(g_estate_coalesced),
            static_cast<unsigned long long>(g_estate_startup_coalesced),
            static_cast<unsigned long long>(g_estate_executed));
    fprintf(f, "  ProvMod / CtryMod    : prov_noop=%llu prov_coal=%llu prov_flush=%llu | ctry_coal=%llu ctry_flush=%llu\n",
            static_cast<unsigned long long>(g_prov_mod_noop_skips),
            static_cast<unsigned long long>(g_prov_mod_coalesced),
            static_cast<unsigned long long>(g_prov_mod_flushed),
            static_cast<unsigned long long>(g_ctry_mod_coalesced),
            static_cast<unsigned long long>(g_ctry_mod_flushed));
    fprintf(f, "  WhileJIT / ModTrigs  : while_calls=%llu (iters=%llu) | fast_prov_mod=%llu fast_ctry_mod=%llu (bloom_neg=%llu reb=%llu mm=%llu)\n",
            static_cast<unsigned long long>(g_while_fast_calls),
            static_cast<unsigned long long>(g_while_fast_iters),
            static_cast<unsigned long long>(g_fast_has_prov_mod.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_fast_has_ctry_mod.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_ctry_mod_bloom_neg_hits.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_ctry_mod_bloom_rebuilds.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_ctry_mod_bloom_mismatches.load(std::memory_order_relaxed)));
    if (g_cmtth_hook_installed || g_pmtth_hook_installed) {
        fprintf(f, "  MTTH K-SWI           : prov_mtth=(pulses=%llu evals=%llu queued=%llu) ctry_mtth=(pulses=%llu evals=%llu queued=%llu mm=%llu)\n",
                static_cast<unsigned long long>(g_pmtth_pulse_calls.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_pmtth_cands_eval.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_pmtth_queued.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_cmtth_pulse_calls.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_cmtth_cands_eval.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_cmtth_queued.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_cmtth_mismatches.load(std::memory_order_relaxed)));
    }
    auto ss = eng::slab::GetSlabStats();
    if (ss.active) {
        fprintf(f, "  mimalloc v2.1.9 Alloc: zero-lock active (cross_dll=%llu, shielded=%llu, pass=%llu) commit=%llu MB (peak %llu MB)\n",
                static_cast<unsigned long long>(ss.cross_dll_frees),
                static_cast<unsigned long long>(ss.shielded_dlls),
                static_cast<unsigned long long>(ss.passthrough_allocs),
                static_cast<unsigned long long>(ss.current_commit_mb),
                static_cast<unsigned long long>(ss.peak_commit_mb));
    }
    fprintf(f, "  Fast Stack LocalVars : %llu | Zero-Flush Overlay hits=%llu misses=%llu (fallbacks: %llu)\n",
            static_cast<unsigned long long>(g_fast_localvar_exec.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_overlay_localvar_hits),
            static_cast<unsigned long long>(g_overlay_localvar_misses),
            static_cast<unsigned long long>(g_fallback_localvar));
    fprintf(f, "  IR Blocks Compiled   : %llu (if-branches: %llu, AND/OR/NOT flattened: %llu, ops exec: %llu, Tier0 VM: %llu)\n",
            static_cast<unsigned long long>(g_bytecode_blocks_compiled.load()),
            static_cast<unsigned long long>(g_if_branches_compiled.load()),
            static_cast<unsigned long long>(g_logic_flattened_ops.load()),
            static_cast<unsigned long long>(g_bytecode_ops_executed.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_vm_tier0_calls.load(std::memory_order_relaxed)));
    fprintf(f, "  Tiered x64 Effect JIT: %llu fns (%llu bytes total JIT, calls: %llu)\n",
            static_cast<unsigned long long>(ckit::jit::GetJitCompiledCount()),
            static_cast<unsigned long long>(ckit::jit::GetJitBytesEmitted()),
            static_cast<unsigned long long>(g_jit_exec_calls.load(std::memory_order_relaxed)));
    fprintf(f, "  Tiered x64 Trig JIT  : %llu fns (compiled trigs: %llu, evals: %llu, jit calls: %llu)\n",
            static_cast<unsigned long long>(ckit::jit::GetJitTrigCompiledCount()),
            static_cast<unsigned long long>(g_trigs_compiled.load()),
            static_cast<unsigned long long>(g_trigs_fused_executed.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_trig_jit_calls.load(std::memory_order_relaxed)));
    fprintf(f, "  Event/Trig Accel     : events=%llu (dlc/const_skips=%llu, kswi_t0_skips=%llu, witness_skips=%llu) | fast_if_false=%llu | fast_nat_trigs=%llu (wrap_flat=%llu, dlc_fold=%llu, scope_sw=%llu, scope_eff=%llu)\n",
            static_cast<unsigned long long>(g_fast_event_can_trig.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_fast_event_dlc_skips.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_kswi_tier0_skips.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_event_witness_skips.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_fast_if_early_false.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_fast_native_trig_hits.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_and_wrap_flattened.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_has_dlc_folded.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_scope_switch_fast.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_scope_switch_eff_fast.load(std::memory_order_relaxed)));
    if (g_estate_isvalid_fast.load(std::memory_order_relaxed) > 0) {
        fprintf(f, "  Estate IsValid JIT   : fast=%llu (const_fold=%llu) | Priv71E: empty=%llu fast=%llu fbk=%llu | GovRef JIT: fast=%llu (const=%llu) | ValRef: fast=%llu fbk=%llu\n",
                static_cast<unsigned long long>(g_estate_isvalid_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_estate_isvalid_const.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_estpriv_empty.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_estpriv_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_estpriv_fbk.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_govref_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_govref_const.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_valref_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_valref_fbk.load(std::memory_order_relaxed)));
    }
    if (g_trigmod_fast.load(std::memory_order_relaxed) > 0 || g_trigmod_memo.load(std::memory_order_relaxed) > 0) {
        fprintf(f, "  TriggeredMod JIT     : fast=%llu memo=%llu fbk=%llu\n",
                static_cast<unsigned long long>(g_trigmod_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_trigmod_memo.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_trigmod_fbk.load(std::memory_order_relaxed)));
    }
    if (g_tsw_fast.load(std::memory_order_relaxed) > 0 || g_tsw_fbk.load(std::memory_order_relaxed) > 0) {
        TswFbkSlot ts[16];
        for (int i = 0; i < 16; ++i) ts[i] = g_tsw_fbk_slots[i];
        std::sort(ts, ts + 16, [](const TswFbkSlot& a, const TswFbkSlot& b) { return a.calls > b.calls; });
        fprintf(f, "  TriggerSwitch O(1)   : fast=%llu fbk=%llu (coll=%llu) | top_fbk=[",
                static_cast<unsigned long long>(g_tsw_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_tsw_fbk.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_tsw_coll.load(std::memory_order_relaxed)));
        for (int i = 0; i < 6 && ts[i].calls > 0; ++i) {
            fprintf(f, "%s+0x%llX(%llu)", i ? "," : "",
                    static_cast<unsigned long long>(ts[i].vtbl_rva),
                    static_cast<unsigned long long>(ts[i].calls));
        }
        fprintf(f, "]\n");
    }
    if (g_diplo_cond_fast.load(std::memory_order_relaxed) > 0 || g_diplo_cond_fbk.load(std::memory_order_relaxed) > 0 ||
        g_newdiplo_fast.load(std::memory_order_relaxed) > 0 || g_newdiplo_fbk.load(std::memory_order_relaxed) > 0) {
        fprintf(f, "  DiploCond / NewDiplo : cond=%llu(memo=%llu,fbk=%llu) | new=%llu(memo=%llu,fbk=%llu)\n",
                static_cast<unsigned long long>(g_diplo_cond_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_diplo_cond_memo.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_diplo_cond_fbk.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_newdiplo_fast.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_newdiplo_memo.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_newdiplo_fbk.load(std::memory_order_relaxed)));
    }
    if (g_govname_hook_installed) {
        uint64_t gc = g_govname_calls.load(std::memory_order_relaxed);
        uint64_t gcand = g_govname_cands.load(std::memory_order_relaxed);
        double gms = static_cast<double>(g_govname_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        fprintf(f, "  GovName K-SWI JIT    : calls=%llu | N=%u -> avg_cands=%.1f | tot=%.1fms\n",
                static_cast<unsigned long long>(gc), g_govname_total_entries,
                gc ? (static_cast<double>(gcand) / static_cast<double>(gc)) : 0.0, gms);
    }
    if (g_disaster_hook_installed) {
        uint64_t dc = g_disaster_calls.load(std::memory_order_relaxed);
        uint64_t dcand = g_disaster_cands.load(std::memory_order_relaxed);
        double dms = static_cast<double>(g_disaster_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        double ems = static_cast<double>(g_disaster_on_end_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        double mms = static_cast<double>(g_disaster_on_monthly_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        fprintf(f, "  Disaster K-SWI JIT   : calls=%llu | N=%u -> avg_cands=%.1f | check=%.1fms | on_monthly=%.1fms | on_progress=%.1fms\n",
                static_cast<unsigned long long>(dc), g_disaster_total_entries,
                dc ? (static_cast<double>(dcand) / static_cast<double>(dc)) : 0.0, dms, ems, mms);
    }
    if (g_tm_kswi_calls.load(std::memory_order_relaxed) > 0) {
        uint64_t tc    = g_tm_kswi_calls.load(std::memory_order_relaxed);
        uint64_t tcand = g_tm_kswi_cands.load(std::memory_order_relaxed);
        uint64_t tchg  = g_tm_kswi_changes.load(std::memory_order_relaxed);
        double tms     = static_cast<double>(g_tm_kswi_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        fprintf(f, "  TrigMod K-SWI 20D    : calls=%llu (chg=%llu) | N=%u -> avg_cands=%.1f | tot=%.1fms\n",
                static_cast<unsigned long long>(tc), static_cast<unsigned long long>(tchg),
                g_tm_total_entries,
                tc ? (static_cast<double>(tcand) / static_cast<double>(tc)) : 0.0, tms);
    }
    if (g_merc_kswi_calls.load(std::memory_order_relaxed) > 0) {
        uint64_t mc    = g_merc_kswi_calls.load(std::memory_order_relaxed);
        uint64_t mcand = g_merc_kswi_cands.load(std::memory_order_relaxed);
        uint64_t madd  = g_merc_kswi_added.load(std::memory_order_relaxed);
        uint64_t mjit  = g_merc_canhire_jit.load(std::memory_order_relaxed);
        double mms     = static_cast<double>(g_merc_kswi_qpc.load(std::memory_order_relaxed)) * g_qpc_to_ms;
        fprintf(f, "  Merc K-SWI 24D JIT   : calls=%llu (add=%llu) | N=%u -> avg_cands=%.1f | canhire_jit=%llu | tot=%.1fms\n",
                static_cast<unsigned long long>(mc), static_cast<unsigned long long>(madd),
                g_merc_total_entries,
                mc ? (static_cast<double>(mcand) / static_cast<double>(mc)) : 0.0,
                static_cast<unsigned long long>(mjit), mms);
    }
    if (g_semijoin_prov_hits.load(std::memory_order_relaxed) > 0 ||
        g_semijoin_prov_geo_hits.load(std::memory_order_relaxed) > 0 ||
        g_semijoin_allprov_hits.load(std::memory_order_relaxed) > 0 ||
        g_semijoin_ctry_skips.load(std::memory_order_relaxed) > 0) {
        fprintf(f, "  SemiJoin Pushdown    : any_prov=%llu (geo=%llu) | all_prov_cnt=%llu | any_ctry_skip=%llu\n",
                static_cast<unsigned long long>(g_semijoin_prov_hits.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_semijoin_prov_geo_hits.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_semijoin_allprov_hits.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(g_semijoin_ctry_skips.load(std::memory_order_relaxed)));
    }
    {
        auto sc = eu4_simcache::GetSimCacheStats();
        if (sc.rel_calls > 0 || sc.dev_calls > 0 || sc.mil_calls > 0) {
            const uint64_t csm_tot = sc.csm_fast + sc.csm_fbk;
            fprintf(f, "  SimCache Live        : RelStr=%llu/%llu (%.1f%% | miss: navy=%llu allies=%llu war=%llu oth=%llu) | ProvDev=%.1f%% | MilAcc=%.1f%% | Prune=%.1f%% | MonCtrySer=%llu(%.1fms | dead=%llu:%.1fms) ProvCalcMod=%llu(%.1fms: rst=%.1fms c36=%.1fms | CsmAssign=%.1f%%:%llu/%llu m[df=%llu v=%llu c8=%llu cap=%llu s=%llu])\n",
                    static_cast<unsigned long long>(sc.rel_hits), static_cast<unsigned long long>(sc.rel_calls),
                    sc.rel_calls ? (100.0 * static_cast<double>(sc.rel_hits) / static_cast<double>(sc.rel_calls)) : 0.0,
                    static_cast<unsigned long long>(sc.rel_miss_navy),
                    static_cast<unsigned long long>(sc.rel_miss_allies),
                    static_cast<unsigned long long>(sc.rel_miss_war),
                    static_cast<unsigned long long>(sc.rel_miss_other),
                    sc.dev_calls ? (100.0 * static_cast<double>(sc.dev_hits) / static_cast<double>(sc.dev_calls)) : 0.0,
                    sc.mil_calls ? (100.0 * static_cast<double>(sc.mil_hits) / static_cast<double>(sc.mil_calls)) : 0.0,
                    sc.prune_calls ? (100.0 * static_cast<double>(sc.prune_hits) / static_cast<double>(sc.prune_calls)) : 0.0,
                    static_cast<unsigned long long>(sc.mon_cser_calls), sc.mon_cser_ms,
                    static_cast<unsigned long long>(sc.mon_cser_dead_calls), sc.mon_cser_dead_ms,
                    static_cast<unsigned long long>(sc.prov_cm_calls), sc.prov_cm_ms, sc.prov_cm_rst_ms, sc.prov_cm_c36_ms,
                    csm_tot ? (100.0 * static_cast<double>(sc.csm_fast) / static_cast<double>(csm_tot)) : 0.0,
                    static_cast<unsigned long long>(sc.csm_fast), static_cast<unsigned long long>(csm_tot),
                    static_cast<unsigned long long>(sc.csm_m_dflat),
                    static_cast<unsigned long long>(sc.csm_m_vec),
                    static_cast<unsigned long long>(sc.csm_m_c8),
                    static_cast<unsigned long long>(sc.csm_m_cap),
                    static_cast<unsigned long long>(sc.csm_m_str));
            fprintf(f, "  MonCtrySer Sub       : RK=%.1fms CtryCM=%.1fms Prog=%.1fms\n",
                    sc.mon_rk_ms, sc.mon_cm_ms, sc.mon_prog_ms);
            if (sc.loyeq_calls > 0) {
                fprintf(f, "  Native Memo T1.5     : LoyEq=%llu/%llu(mm=%llu)\n",
                        static_cast<unsigned long long>(sc.loyeq_hits), static_cast<unsigned long long>(sc.loyeq_calls), static_cast<unsigned long long>(sc.loyeq_mismatches));
            }
            if (sc.w1_cmod_add_fast > 0 || sc.w1_cmod_get_calls > 0 || sc.w1_mt19937_calls > 0 ||
                sc.w1_trade_dag_hits > 0 || sc.w1_ctry_prune_calls > 0 || sc.w1_trust_calls > 0 || sc.w1_opinion_calls > 0) {
                fprintf(f, "  CMod/RNG/Trade Live  : CModAdd=%llu(fbk=%llu) CModGet=%llu MT19937=%llu TradeDAG=%llu CtryPrune=%.1f%%(%llu/%llu) TrustSkip=%.1f%%(%llu/%llu) OpinProv=%.1f%%(%llu/%llu) mm=%llu\n",
                        static_cast<unsigned long long>(sc.w1_cmod_add_fast),
                        static_cast<unsigned long long>(sc.w1_cmod_add_fbk),
                        static_cast<unsigned long long>(sc.w1_cmod_get_calls),
                        static_cast<unsigned long long>(sc.w1_mt19937_calls),
                        static_cast<unsigned long long>(sc.w1_trade_dag_hits),
                        sc.w1_ctry_prune_calls ? (100.0 * static_cast<double>(sc.w1_ctry_prune_skips) / static_cast<double>(sc.w1_ctry_prune_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w1_ctry_prune_skips), static_cast<unsigned long long>(sc.w1_ctry_prune_calls),
                        sc.w1_trust_calls ? (100.0 * static_cast<double>(sc.w1_trust_skips) / static_cast<double>(sc.w1_trust_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w1_trust_skips), static_cast<unsigned long long>(sc.w1_trust_calls),
                        sc.w1_opinion_calls ? (100.0 * static_cast<double>(sc.w1_opinion_hits) / static_cast<double>(sc.w1_opinion_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w1_opinion_hits), static_cast<unsigned long long>(sc.w1_opinion_calls),
                        static_cast<unsigned long long>(sc.w1_mismatches));
            }
            if (sc.w2_tol_calls > 0 || sc.w2_gov_calls > 0 || sc.w2_smod_calls > 0 || sc.w2_sreg_calls > 0 ||
                sc.w2_fed_calls > 0 || sc.w2_geo_trig_calls > 0) {
                fprintf(f, "  Tol/Gov/Geo Live     : GetTolZeroCopy=%llu GovAttr=%.1f%%(%llu/%llu) StaticMod=%.1f%%(%llu/%llu) SuperReg=%.1f%%(%llu/%llu) SameFed=%llu GeoTrig=%.1f%%(%llu/%llu) mm=%llu\n",
                        static_cast<unsigned long long>(sc.w2_tol_calls),
                        sc.w2_gov_calls ? (100.0 * static_cast<double>(sc.w2_gov_fast) / static_cast<double>(sc.w2_gov_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w2_gov_fast), static_cast<unsigned long long>(sc.w2_gov_calls),
                        sc.w2_smod_calls ? (100.0 * static_cast<double>(sc.w2_smod_hits) / static_cast<double>(sc.w2_smod_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w2_smod_hits), static_cast<unsigned long long>(sc.w2_smod_calls),
                        sc.w2_sreg_calls ? (100.0 * static_cast<double>(sc.w2_sreg_hits) / static_cast<double>(sc.w2_sreg_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w2_sreg_hits), static_cast<unsigned long long>(sc.w2_sreg_calls),
                        static_cast<unsigned long long>(sc.w2_fed_calls),
                        sc.w2_geo_trig_calls ? (100.0 * static_cast<double>(sc.w2_geo_trig_hits) / static_cast<double>(sc.w2_geo_trig_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w2_geo_trig_hits), static_cast<unsigned long long>(sc.w2_geo_trig_calls),
                        static_cast<unsigned long long>(sc.w2_mismatches));
            }
            if (sc.w3_ws_calls > 0 || sc.w3_adj_calls > 0 || sc.w3_aiw_calls > 0 || sc.w3_mismatches > 0) {
                fprintf(f, "  War/Adj/AI Live      : WarScore=%.1f%%(%llu/%llu) AdjDepth=%.1f%%(%llu/%llu) AiProvW=%.1f%%(%llu/%llu) mm=%llu\n",
                        sc.w3_ws_calls ? (100.0 * static_cast<double>(sc.w3_ws_hits) / static_cast<double>(sc.w3_ws_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w3_ws_hits), static_cast<unsigned long long>(sc.w3_ws_calls),
                        sc.w3_adj_calls ? (100.0 * static_cast<double>(sc.w3_adj_hits) / static_cast<double>(sc.w3_adj_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w3_adj_hits), static_cast<unsigned long long>(sc.w3_adj_calls),
                        sc.w3_aiw_calls ? (100.0 * static_cast<double>(sc.w3_aiw_hits) / static_cast<double>(sc.w3_aiw_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.w3_aiw_hits), static_cast<unsigned long long>(sc.w3_aiw_calls),
                        static_cast<unsigned long long>(sc.w3_mismatches));
            }
            if (sc.wg_ld_calls > 0 || sc.wg_act_calls > 0 || sc.wg_ws_calls > 0 || sc.wg_mismatches > 0) {
                fprintf(f, "  AiFM/WarScore Live   : ai_fm_ld=%.1f%%(%llu+%llu/%llu) ai_fm_act_o1=%.1f%%(%llu/%llu) ai_fm_ws=%.1f%%(%llu/%llu) mm=%llu\n",
                        sc.wg_ld_calls ? (100.0 * static_cast<double>(sc.wg_ld_nonsubj + sc.wg_ld_hits) / static_cast<double>(sc.wg_ld_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.wg_ld_nonsubj), static_cast<unsigned long long>(sc.wg_ld_hits),
                        static_cast<unsigned long long>(sc.wg_ld_calls),
                        sc.wg_act_calls ? (100.0 * static_cast<double>(sc.wg_act_o1) / static_cast<double>(sc.wg_act_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.wg_act_o1), static_cast<unsigned long long>(sc.wg_act_calls),
                        sc.wg_ws_calls ? (100.0 * static_cast<double>(sc.wg_ws_hits) / static_cast<double>(sc.wg_ws_calls)) : 0.0,
                        static_cast<unsigned long long>(sc.wg_ws_hits), static_cast<unsigned long long>(sc.wg_ws_calls),
                        static_cast<unsigned long long>(sc.wg_mismatches));
            }
            if (sc.wk_upkeep_skip > 0 || sc.wk_pp_skip > 0 || sc.wk_rk_fused > 0 || sc.wk_mismatches > 0 ||
                g_mut_targeted.load(std::memory_order_relaxed) > 0) {
                fprintf(f, "  CtryEcon Live        : mut_targeted=%llu upkeep_skip=%llu pp_skip=%llu rk_fused=%llu upd_est_memo=%llu(full=%llu,split=%llu) mm=%llu\n",
                        static_cast<unsigned long long>(g_mut_targeted.load(std::memory_order_relaxed)),
                        static_cast<unsigned long long>(sc.wk_upkeep_skip),
                        static_cast<unsigned long long>(sc.wk_pp_skip),
                        static_cast<unsigned long long>(sc.wk_rk_fused),
                        static_cast<unsigned long long>(g_upd_est_memo.load(std::memory_order_relaxed)),
                        static_cast<unsigned long long>(g_upd_est_memo_full.load(std::memory_order_relaxed)),
                        static_cast<unsigned long long>(g_upd_est_memo_split.load(std::memory_order_relaxed)),
                        static_cast<unsigned long long>(sc.wk_mismatches));
            }
            if (sc.wl_coal_fast > 0 || sc.wl_diplo_fast > 0 || sc.wl_bldg_hits > 0 || sc.wl_mismatches > 0) {
                fprintf(f, "  Diplo/Bldg Live      : coal_fast=%llu diplo_fast=%llu bldg_memo=%llu mm=%llu\n",
                        static_cast<unsigned long long>(sc.wl_coal_fast),
                        static_cast<unsigned long long>(sc.wl_diplo_fast),
                        static_cast<unsigned long long>(sc.wl_bldg_hits),
                        static_cast<unsigned long long>(sc.wl_mismatches));
            }
            {
                const auto rk_st = eu4_rk::GetRkStats();
                const uint64_t trad_tot = sc.wm_trad_rk_elided_mon + sc.wm_trad_rk_elided_daily;
                if (trad_tot > 0 || sc.wm_alliance_fast > 0 || sc.wm_diplo_mon_fast > 0 || sc.wm_gov_attr_fast > 0 ||
                    rk_st.wm_rk_border_div_sparse > 0 || rk_st.wm_rk_addborder_skip > 0 ||
                    g_wm_xscope_inline_hits.load(std::memory_order_relaxed) > 0 ||
                    g_wm_rem_bldg_noop.load(std::memory_order_relaxed) > 0 ||
                    g_wm_ctry_mod_noop.load(std::memory_order_relaxed) > 0) {
                    fprintf(f, "  RK/Script/CMod Live  : trad_rk_elided=%llu(mon=%llu,daily=%llu,cm_flush=%llu) | rk_sparse(div=%llu,zero=%llu,abp_skip=%llu) | xscope(inl=%llu,cache=%llu) | cmod(noop=%llu,net=%llu,s34d=%llu,s2e1=%llu,eclim=%llu) | rem_bldg_noop=%llu | ally=%llu diplo_ag=%llu gov_attr=%llu mm=%llu\n",
                            static_cast<unsigned long long>(trad_tot),
                            static_cast<unsigned long long>(sc.wm_trad_rk_elided_mon),
                            static_cast<unsigned long long>(sc.wm_trad_rk_elided_daily),
                            static_cast<unsigned long long>(sc.wm_trad_cm_flushed),
                            static_cast<unsigned long long>(rk_st.wm_rk_border_div_sparse),
                            static_cast<unsigned long long>(rk_st.wm_rk_zero_sparse),
                            static_cast<unsigned long long>(rk_st.wm_rk_addborder_skip),
                            static_cast<unsigned long long>(g_wm_xscope_inline_hits.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_xscope_cache_hits.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_ctry_mod_noop.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_ctry_mod_netdiff.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_ctry_mod_skip_34dea0.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_ctry_mod_skip_2e1670.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_every_ctry_lim_skip.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wm_rem_bldg_noop.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(sc.wm_alliance_fast),
                            static_cast<unsigned long long>(sc.wm_diplo_mon_fast),
                            static_cast<unsigned long long>(sc.wm_gov_attr_fast),
                            static_cast<unsigned long long>(sc.wm_mismatches + rk_st.verify_mismatches));
                }
                const auto cm_st = eu4_calcmod::GetCalcModAccelStats();
                const uint64_t wn_mm = sc.wn_mismatches + rk_st.wn_border_stamp_mm +
                                       g_wn_cb_mismatches.load(std::memory_order_relaxed);
                if (sc.wn_trdclr_o1_skips > 0 || rk_st.wn_evopt_rk_elided > 0 ||
                    g_wn_cb_nb_skips.load(std::memory_order_relaxed) > 0 ||
                    g_wn_dynasty_fast.load(std::memory_order_relaxed) > 0 ||
                    g_wn_is_neighbor_fast.load(std::memory_order_relaxed) > 0 ||
                    sc.wn_rebel_sc_skips > 0 || sc.wn_hre_memo_hits > 0 ||
                    sc.wn_unit_str_hits > 0 || sc.wn_core_act_hits > 0 ||
                    cm_st.wn_s27_skips > 0 || rk_st.wn_border_stamp_fast > 0 ||
                    sc.wn_calc_ae_hits > 0 || wn_mm > 0) {
                    fprintf(f, "  CB/Trade/Late Live   : trdclr_o1=%llu(fl=%llu) evopt_rk=%llu | cb_kswi(c=%llu,nb_sk=%llu,ev=%llu) nb_jit=%llu dyn=%llu | rebel_sc=%llu hre_memo=%llu ustr=%llu core_act=%llu s27=%llu bstamp=%llu ae=%llu | mm=%llu\n",
                            static_cast<unsigned long long>(sc.wn_trdclr_o1_skips),
                            static_cast<unsigned long long>(sc.wn_trdclr_flushes),
                            static_cast<unsigned long long>(rk_st.wn_evopt_rk_elided),
                            static_cast<unsigned long long>(g_wn_cb_calls.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wn_cb_nb_skips.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wn_cb_evals.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wn_is_neighbor_fast.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(g_wn_dynasty_fast.load(std::memory_order_relaxed)),
                            static_cast<unsigned long long>(sc.wn_rebel_sc_skips),
                            static_cast<unsigned long long>(sc.wn_hre_memo_hits),
                            static_cast<unsigned long long>(sc.wn_unit_str_hits),
                            static_cast<unsigned long long>(sc.wn_core_act_hits),
                            static_cast<unsigned long long>(cm_st.wn_s27_skips),
                            static_cast<unsigned long long>(rk_st.wn_border_stamp_fast),
                            static_cast<unsigned long long>(sc.wn_calc_ae_hits),
                            static_cast<unsigned long long>(wn_mm));
                }
            }
            {
                const auto pr = eu4_pathrange::GetPathRangeStats();
                const uint64_t pr_mm = pr.range_mismatches + pr.port_mismatches + pr.army_mod_mismatches +
                                       pr.rough_mismatches + pr.ets_mismatches + pr.ctry_mods_mismatches +
                                       pr.coring_mismatches;
                if (pr.range_calls > 0 || pr.port_calls > 0 || pr.army_mod_calls > 0 ||
                    pr.rough_calls > 0 || pr.ets_calls > 0 || pr.ctry_mods_calls > 0 ||
                    pr.coring_calls > 0 || pr_mm > 0) {
                    fprintf(f, "  PathRange+ETS Live   : RangeWit=%.1f%%(%llu+%llu/%llu) PortTbl=%llu/%llu ArmyMemo=%.1f%%(%llu/%llu) Rough=%llu EtsTeb=%.1f%%(%llu/%llu) CtryMods=%.1f%%(%llu/%llu) ai_fm_core=%.1f%%(%llu/%llu) mm=%llu\n",
                            pr.range_calls ? (100.0 * static_cast<double>(pr.range_witness_hits + pr.range_fast_outs) / static_cast<double>(pr.range_calls)) : 0.0,
                            static_cast<unsigned long long>(pr.range_witness_hits),
                            static_cast<unsigned long long>(pr.range_fast_outs),
                            static_cast<unsigned long long>(pr.range_calls),
                            static_cast<unsigned long long>(pr.port_fast),
                            static_cast<unsigned long long>(pr.port_calls),
                            pr.army_mod_calls ? (100.0 * static_cast<double>(pr.army_mod_hits) / static_cast<double>(pr.army_mod_calls)) : 0.0,
                            static_cast<unsigned long long>(pr.army_mod_hits),
                            static_cast<unsigned long long>(pr.army_mod_calls),
                            static_cast<unsigned long long>(pr.rough_calls),
                            pr.ets_calls ? (100.0 * static_cast<double>(pr.ets_fast) / static_cast<double>(pr.ets_calls)) : 0.0,
                            static_cast<unsigned long long>(pr.ets_fast),
                            static_cast<unsigned long long>(pr.ets_calls),
                            pr.ctry_mods_calls ? (100.0 * static_cast<double>(pr.ctry_mods_fast) / static_cast<double>(pr.ctry_mods_calls)) : 0.0,
                            static_cast<unsigned long long>(pr.ctry_mods_fast),
                            static_cast<unsigned long long>(pr.ctry_mods_calls),
                            pr.coring_calls ? (100.0 * static_cast<double>(pr.coring_hits) / static_cast<double>(pr.coring_calls)) : 0.0,
                            static_cast<unsigned long long>(pr.coring_hits),
                            static_cast<unsigned long long>(pr.coring_calls),
                            static_cast<unsigned long long>(pr_mm));
                }
            }
            uint64_t tot_pcm_cyc = 0;
            int idx_pcm[36];
            for (int i = 0; i < 36; ++i) { tot_pcm_cyc += sc.pcm_slot_cyc[i]; idx_pcm[i] = i; }
            if (tot_pcm_cyc > 0) {
                for (int i = 0; i < 36; ++i) {
                    for (int j = i + 1; j < 36; ++j) {
                        if (sc.pcm_slot_cyc[idx_pcm[j]] > sc.pcm_slot_cyc[idx_pcm[i]]) std::swap(idx_pcm[i], idx_pcm[j]);
                    }
                }
                fprintf(f, "  ProvCalc36 Top-8     :");
                for (int k = 0; k < 8; ++k) {
                    int s = idx_pcm[k];
                    double pct = 100.0 * static_cast<double>(sc.pcm_slot_cyc[s]) / static_cast<double>(tot_pcm_cyc);
                    fprintf(f, " S%02d=%.1f%%", s, pct);
                }
                fprintf(f, "\n");
            }
            if (sc.updest_calls > 0 || sc.aifm_calls > 0) {
                fprintf(f, "  Daily Hotspots       : UpdEstates=%.1fms (%llu) | AI_FM=%.1fmsCPU (%llu)\n",
                        sc.updest_ms, static_cast<unsigned long long>(sc.updest_calls),
                        sc.aifm_ms, static_cast<unsigned long long>(sc.aifm_calls));
            }
        }
    }
    fprintf(f, "  SSE2 SIMD Flag Checks: %llu (O(1) L1 Bitset hits: %llu)\n",
            static_cast<unsigned long long>(g_simd_flag_checks.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(g_bitset_flag_hits.load(std::memory_order_relaxed)));
    {
        auto rks = eu4_rk::GetRkStats();
        if (rks.rk_active || rks.truce_active || rks.rel_noop_active || rks.n3_loop2_active || rks.n4_cm_clear_active || rks.n5_loop1_active || g_orig_estate_update_priv != nullptr || rks.ai_pv_active) {
            fprintf(f, "  Native Algo          : RK=%d(%s,outer=%d) Truce=%d RelNoop=%d N3Loop2=%d N4CmClr=%d N5Loop1=%d Est71E=%d AiPV=%d | rk_calls=%llu (fast=%llu, out=%llu, fbk=%llu) rk_tot=%.1fms (prep=%.1fms, pre=%.1fms, sw=[%llu/%llu fbk:s=%llu b7=%llu r46=%llu r13=%llu or=%llu o17=%llu ov=%llu]) relig_rb=%llu | map=%u (%u land), %u rev_edges\n",
                    rks.rk_active ? 1 : 0, rks.verify_mode ? "VERIFY" : "ACCEL",
                    rks.rk_outer_active ? 1 : 0,
                    rks.truce_active ? 1 : 0,
                    rks.rel_noop_active ? 1 : 0,
                    rks.n3_loop2_active ? 1 : 0,
                    rks.n4_cm_clear_active ? 1 : 0,
                    rks.n5_loop1_active ? 1 : 0,
                    g_orig_estate_update_priv != nullptr ? 1 : 0,
                    rks.ai_pv_active ? 1 : 0,
                    static_cast<unsigned long long>(rks.rk_calls),
                    static_cast<unsigned long long>(rks.rk_fast_prepared),
                    static_cast<unsigned long long>(rks.rk_outer_prepared),
                    static_cast<unsigned long long>(rks.rk_fallbacks),
                    rks.rk_total_ms, rks.rk_prep_ms, rks.rk_pre_outer_ms,
                    static_cast<unsigned long long>(rks.rk_sweep_fast),
                    static_cast<unsigned long long>(rks.rk_sweep_fbk),
                    static_cast<unsigned long long>(rks.rk_fbk_r[0]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[1]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[3]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[4] + rks.rk_fbk_r[5]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[6]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[7]),
                    static_cast<unsigned long long>(rks.rk_fbk_r[8] + rks.rk_fbk_r[9]),
                    static_cast<unsigned long long>(rks.relig_rebuilds),
                    rks.static_provs, rks.static_valid_land, rks.static_rev_edges);
            if (rks.n5_loop1_active) {
                fprintf(f, "  RelLoop1 N5          : calls=%llu | skip_dead=%llu skip_undisc=%llu exec=%llu | tot=%.1fms\n",
                        static_cast<unsigned long long>(rks.n5_calls),
                        static_cast<unsigned long long>(rks.n5_skip_dead),
                        static_cast<unsigned long long>(rks.n5_skip_undisc),
                        static_cast<unsigned long long>(rks.n5_exec),
                        rks.n5_total_ms);
            }
            if (rks.ai_pv_active) {
                fprintf(f, "  AI CalcProvVal       : calls=%llu (ctry_skip=%llu, harm=%llu) tot=%.1fms | provs=%llu -> land=%llu -> disc=%llu -> nonzero=%llu\n",
                        static_cast<unsigned long long>(rks.pv_calls),
                        static_cast<unsigned long long>(rks.pv_early_ctry_skips),
                        static_cast<unsigned long long>(rks.pv_harm_calls),
                        rks.pv_total_ms,
                        static_cast<unsigned long long>(rks.pv_total_provs),
                        static_cast<unsigned long long>(rks.pv_after_static),
                        static_cast<unsigned long long>(rks.pv_after_disc),
                        static_cast<unsigned long long>(rks.pv_nonzero));
            }
        }
        auto ps = eu4_parser::GetParserStats();
        if (rks.verify_mode || g_cfg.verify_rk) {
            fprintf(f, "  ShadowVerify         : rk_pairs=%llu (MISMATCHES=%llu) | n3_rels=%llu (MISMATCHES=%llu) | n4_cm=%llu (MISMATCHES=%llu) | n5_rels=%llu (MISMATCHES=%llu) | ai_pv=%llu (MISMATCHES=%llu) | trigs=%llu (MISMATCHES=%llu) | lex_tok=%llu (MISMATCHES=%llu) | fix_pt=%llu (MISMATCHES=%llu) | vfs_stat=%llu (MISMATCHES=%llu) | meta=%llu (MISMATCHES=%llu)\n",
                    static_cast<unsigned long long>(rks.verified_pairs),
                    static_cast<unsigned long long>(rks.verify_mismatches),
                    static_cast<unsigned long long>(rks.n3_verified),
                    static_cast<unsigned long long>(rks.n3_mismatches),
                    static_cast<unsigned long long>(rks.n4_verified),
                    static_cast<unsigned long long>(rks.n4_mismatches),
                    static_cast<unsigned long long>(rks.n5_verified),
                    static_cast<unsigned long long>(rks.n5_mismatches),
                    static_cast<unsigned long long>(rks.pv_verified),
                    static_cast<unsigned long long>(rks.pv_mismatches),
                    static_cast<unsigned long long>(g_trig_verified.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_trig_mismatches.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(ps.tok_verified),
                    static_cast<unsigned long long>(ps.tok_mismatches),
                    static_cast<unsigned long long>(ps.fixed_verified),
                    static_cast<unsigned long long>(ps.fixed_mismatches),
                    static_cast<unsigned long long>(ps.vfs_verified),
                    static_cast<unsigned long long>(ps.vfs_mismatches),
                    static_cast<unsigned long long>(ps.meta_verified),
                    static_cast<unsigned long long>(ps.meta_mismatches));
        }
        if (ps.lexer_active || ps.fixed_active || ps.vfs_active || ps.meta_active) {
            fprintf(f, "  Fast Parser / VFS    : Lexer=%d(%s) FixedPt=%d VfsStat=%d(dirs=%u) Meta=%d | tok_map=%u | lex=%llu(fast=%llu) | fixed=%llu(fast=%llu) | vfs=%llu(fast=%llu,neg=%llu) | meta=%llu(fast=%llu)\n",
                    ps.lexer_active ? 1 : 0, ps.verify_mode ? "VERIFY" : "ACCEL",
                    ps.fixed_active ? 1 : 0, ps.vfs_active ? 1 : 0, ps.vfs_dirs_cached,
                    ps.meta_active ? 1 : 0, ps.tok_map_entries,
                    static_cast<unsigned long long>(ps.lexer_calls),
                    static_cast<unsigned long long>(ps.lexer_fast_hits),
                    static_cast<unsigned long long>(ps.fixed_calls),
                    static_cast<unsigned long long>(ps.fixed_fast_hits),
                    static_cast<unsigned long long>(ps.vfs_calls),
                    static_cast<unsigned long long>(ps.vfs_fast_hits),
                    static_cast<unsigned long long>(ps.vfs_neg_hits),
                    static_cast<unsigned long long>(ps.meta_calls),
                    static_cast<unsigned long long>(ps.meta_fast_hits));
        }
    }
    {
        uint64_t tot_c = 0;
        for (int t = 0; t < 5; ++t) tot_c += g_par_census[t].calls;
        if (tot_c > 0) {
            static const char* kTierNames[5] = {
                "L1_PURE_PROV", "L2_OWNER_PURE", "L3_MOD_EXPORT", "L4_IMPURE_COMP", "L5_UNCOMPILED"
            };
            const uint32_t shared_w = eu4_parpool::GetThreadPoolAccelStats().active_workers;
            fprintf(f, "\n[ParallelCensus] Province Loop Purity Breakdown (All-Run | Jan2-Only | SharedParJIT: %u threads, %llu loops, %llu provs, %.1f ms):\n",
                    shared_w ? (shared_w + 1u) : 0u,
                    static_cast<unsigned long long>(g_par_pool.par_loops),
                    static_cast<unsigned long long>(g_par_pool.par_provs),
                    static_cast<double>(g_par_pool.par_qpc) * g_qpc_to_ms);
            for (int t = 0; t < 5; ++t) {
                const auto& s = g_par_census[t];
                fprintf(f, "  %-14s : %6llu calls %8llu iters %11llu ops %8.1f ms | Jan2: %5llu calls %7llu iters %10llu ops %7.1f ms\n",
                        kTierNames[t],
                        static_cast<unsigned long long>(s.calls),
                        static_cast<unsigned long long>(s.iters),
                        static_cast<unsigned long long>(s.ops),
                        static_cast<double>(s.qpc) * g_qpc_to_ms,
                        static_cast<unsigned long long>(s.jan2_calls),
                        static_cast<unsigned long long>(s.jan2_iters),
                        static_cast<unsigned long long>(s.jan2_ops),
                        static_cast<double>(s.jan2_qpc) * g_qpc_to_ms);
            }
            BlockerSlot bsort[kMaxBlockerSlots];
            uint32_t bcnt = 0;
            for (uint32_t i = 0; i < kMaxBlockerSlots; ++i) {
                if (g_par_blockers[i].key != 0) bsort[bcnt++] = g_par_blockers[i];
            }
            for (uint32_t i = 0; i < bcnt; ++i) {
                for (uint32_t j = i + 1; j < bcnt; ++j) {
                    if (bsort[j].jan2_qpc > bsort[i].jan2_qpc ||
                        (bsort[j].jan2_qpc == bsort[i].jan2_qpc && bsort[j].qpc > bsort[i].qpc)) {
                        std::swap(bsort[i], bsort[j]);
                    }
                }
            }
            if (bcnt > 0) {
                fprintf(f, "  Top Parallelism Blockers (sorted by Jan2 ms):\n");
                uint32_t lim = (bcnt < 12) ? bcnt : 12;
                for (uint32_t i = 0; i < lim; ++i) {
                    bool is_t = (bsort[i].key & (1ULL << 63)) != 0;
                    uintptr_t rva = bsort[i].key & ~(1ULL << 63);
                    fprintf(f, "    #%-2u %s vtbl=+0x%07llX : %6llu calls %8llu iters | total=%7.1f ms | Jan2=%7.1f ms\n",
                            i + 1, is_t ? "TRIG" : "EFF ",
                            static_cast<unsigned long long>(rva),
                            static_cast<unsigned long long>(bsort[i].calls),
                            static_cast<unsigned long long>(bsort[i].iters),
                            static_cast<double>(bsort[i].qpc) * g_qpc_to_ms,
                            static_cast<double>(bsort[i].jan2_qpc) * g_qpc_to_ms);
                }
            }
        }
    }
    {
        uint64_t oreg_tot = g_oreg_stats[0].calls + g_oreg_stats[1].calls + g_oreg_stats[2].calls;
        if (oreg_tot > 0) {
            static const char* kORegNames[3] = { "R1_REGION_PURE", "R2_REG_DEFER", "R3_REG_IMPURE" };
            fprintf(f, "\n[OuterRegionAudit] Disjoint-Region Parallelism (ParallelReg: %llu loops, %llu regions, %.1f ms | par_rem_mod=%llu par_add_mod=%llu par_ctry_mut=%llu mut_targeted=%llu upd_est_dead_skip=%llu upd_est_live_noest_skip=%llu upd_est_daily_fast=%llu upd_est_memo=%llu(full=%llu,split=%llu) gov_bool_trig=0x%llX):\n",
                    static_cast<unsigned long long>(g_par_pool.par_reg_loops),
                    static_cast<unsigned long long>(g_par_pool.par_reg_regions),
                    static_cast<double>(g_par_pool.par_reg_qpc) * g_qpc_to_ms,
                    static_cast<unsigned long long>(g_par_rem_mod_committed),
                    static_cast<unsigned long long>(g_par_add_mod_committed),
                    static_cast<unsigned long long>(g_par_ctry_mut_committed),
                    static_cast<unsigned long long>(g_mut_targeted.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_estates_dead_skips.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_estates_live_noest_skips.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_estates_daily_fast.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_est_memo.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_est_memo_full.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(g_upd_est_memo_split.load(std::memory_order_relaxed)),
                    static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovAttrBool));
            for (int t = 0; t < 3; ++t) {
                const auto& s = g_oreg_stats[t];
                fprintf(f, "  %-14s : %5llu calls (disj=%5llu) %7llu iters %7.1f ms | Jan2: %4llu calls (disj=%4llu) %6llu iters %7.1f ms\n",
                        kORegNames[t],
                        static_cast<unsigned long long>(s.calls),
                        static_cast<unsigned long long>(s.disjoint_calls),
                        static_cast<unsigned long long>(s.iters),
                        static_cast<double>(s.qpc) * g_qpc_to_ms,
                        static_cast<unsigned long long>(s.jan2_calls),
                        static_cast<unsigned long long>(s.jan2_disjoint),
                        static_cast<unsigned long long>(s.jan2_iters),
                        static_cast<double>(s.jan2_qpc) * g_qpc_to_ms);
            }
            BlockerSlot bsort[kMaxBlockerSlots];
            uint32_t bcnt = 0;
            for (uint32_t i = 0; i < kMaxBlockerSlots; ++i) {
                if (g_oreg_blockers[i].key != 0) bsort[bcnt++] = g_oreg_blockers[i];
            }
            for (uint32_t i = 0; i < bcnt; ++i) {
                for (uint32_t j = i + 1; j < bcnt; ++j) {
                    if (bsort[j].jan2_qpc > bsort[i].jan2_qpc ||
                        (bsort[j].jan2_qpc == bsort[i].jan2_qpc && bsort[j].qpc > bsort[i].qpc)) {
                        std::swap(bsort[i], bsort[j]);
                    }
                }
            }
            if (bcnt > 0) {
                fprintf(f, "  Top Inner-Region Leaf Blockers (sorted by Jan2 ms):\n");
                uint32_t lim = (bcnt < 12) ? bcnt : 12;
                for (uint32_t i = 0; i < lim; ++i) {
                    bool is_t = (bsort[i].key & (1ULL << 63)) != 0;
                    uint32_t rva = static_cast<uint32_t>(bsort[i].key & 0xFFFFFFFFULL);
                    uint32_t sub = static_cast<uint32_t>((bsort[i].key >> 32) & 0x7FFFFFFFULL);
                    fprintf(f, "    #%-2u %s vtbl=+0x%07X (sub=0x%X) : %5llu calls %7llu iters | total=%7.1f ms | Jan2=%7.1f ms\n",
                            i + 1, is_t ? "TRIG" : "EFF ", rva, sub,
                            static_cast<unsigned long long>(bsort[i].calls),
                            static_cast<unsigned long long>(bsort[i].iters),
                            static_cast<double>(bsort[i].qpc) * g_qpc_to_ms,
                            static_cast<double>(bsort[i].jan2_qpc) * g_qpc_to_ms);
                }
            }
        }
    }
    if (g_cfg.verify_mode) {
        fprintf(f, "  Verified Ops         : %llu\n", static_cast<unsigned long long>(g_verify_ops.load()));
        fprintf(f, "  MISMATCHES           : %llu\n", static_cast<unsigned long long>(g_verify_mismatches.load()));
    }
    fclose(f);
}

bool SafeReadDateNext(uintptr_t gs, eu4::DecodedDate& out) {
    __try {
        if (!gs) return false;
        int32_t raw = *reinterpret_cast<const int32_t*>(gs + eu4::OFF_GameState_Date);
        out = eu4::DecodeEu4Date(raw + 24);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t __fastcall DetourDailyUpdateBench(uint64_t gs, uint64_t a2, uint64_t a3, uint64_t a4) {
    eu4_simcache::PollWorldInstanceChange(static_cast<uintptr_t>(gs));
    eu4_frame::NotifySimulationActive();
    eu4_simcache::InvalidateSimCachesGlobal();
    eu4_calcmod::NotifyCalcModDayTick();
    NotifyCountryModBloomGlobalInvalidate();
    static bool s_startup_done_notified = false;
    if (!s_startup_done_notified) {
        s_startup_done_notified = true;
        eng::log::StartBackgroundDrainThread();
        eng::os::SteerSimThreadToPerfCores();
        eu4_parser::OnStartupPhaseDone();
    }
    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("daily_pre", 0);
    eu4::DecodedDate dt_pred{0, 0, 0};
    eu4_xray::SimPhase ph = eu4_xray::PHASE_NORMAL;
    if (SafeReadDateNext(gs, dt_pred)) {
        if (dt_pred.month == 1 && dt_pred.day == 2) ph = eu4_xray::PHASE_JAN2;
        else if (dt_pred.month == 2 && dt_pred.day == 1) ph = eu4_xray::PHASE_FEB1;
        else if (dt_pred.day == 1) ph = eu4_xray::PHASE_MONTH1;
        else if (dt_pred.day == 2) ph = eu4_xray::PHASE_MONTH2;
        else ph = eu4_xray::PHASE_NORMAL;
    }
    const bool want_timing = g_cfg.log_bench || g_cfg.deep_xray || g_cfg.auto_exit_days > 0;
    LARGE_INTEGER q0{}, q1{};
    uint64_t tsc0 = 0, tsc1 = 0;
    if (want_timing) {
        QueryPerformanceCounter(&q0);
        if (g_cfg.deep_xray) {
            tsc0 = __rdtsc();
            eu4_xray::OnDailyUpdateBegin(ph, q0.QuadPart, tsc0);
        }
    }
    t_in_jan2_day = (ph == eu4_xray::PHASE_JAN2);
    uint64_t ret = g_orig_daily_update(gs, a2, a3, a4);
    t_in_jan2_day = false;
    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("daily_post", 0);
    if (!want_timing) {
        return ret;
    }
    if (g_cfg.deep_xray) {
        tsc1 = __rdtsc();
    }
    QueryPerformanceCounter(&q1);
    if (g_cfg.deep_xray) {
        eu4_xray::OnDailyUpdateEnd(ph, q1.QuadPart - q0.QuadPart, tsc1 - tsc0);
    }

    double ms = static_cast<double>(q1.QuadPart - q0.QuadPart) * g_qpc_to_ms;
    eu4::DecodedDate dt{0, 0, 0};
    SafeReadDate(gs, dt);

    g_bench.days++;
    g_bench.total_ms += ms;
    if (dt.month == 1 && dt.day == 1) { g_bench.jan1_ms += ms; g_bench.jan1_n++; }
    else if (dt.month == 1 && dt.day == 2) { g_bench.jan2_ms += ms; g_bench.jan2_n++; }
    else if (dt.month == 2 && dt.day == 1) { g_bench.feb1_ms += ms; g_bench.feb1_n++; }
    else if (dt.day == 1) { g_bench.month1_ms += ms; g_bench.month1_n++; }
    else { g_bench.other_ms += ms; g_bench.other_n++; }

    bool force = (dt.day == 1) || (dt.month == 1 && dt.day <= 5) || (dt.month == 2 && dt.day <= 3);
    if (g_cfg.log_bench && (force || ms >= g_cfg.log_min_day_ms)) {
        if (!g_csv_hdr) {
            g_csv_hdr = true;
            LogLine(g_cfg.csv_path, "Date,DayTotalMs,InternedVars,JitCalls,BytecodeOps,FusedTrigs,SimdFlags,FastLocalVars,FastReadVars");
        }
        char line[320];
        sprintf_s(line, "%04d-%02d-%02d,%.2f,%u,%llu,%llu,%llu,%llu,%llu,%llu",
                  dt.year, dt.month, dt.day, ms,
                  g_next_var_id.load(std::memory_order_relaxed) - 1,
                  static_cast<unsigned long long>(g_jit_exec_calls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_bytecode_ops_executed.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_trigs_fused_executed.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_simd_flag_checks.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_fast_localvar_exec.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_fast_readmember_cnt));
        LogLine(g_cfg.csv_path, line);
    }

    if (dt.day == 1 || (g_bench.days % 30) == 0) {
        if (g_cfg.log_bench) {
            WriteAccelSummary();
            mt_custom::FlushMtCustomStats();
        }
        if (g_cfg.deep_xray) {
            eu4_xray::WriteDeepXRayReport();
        }
    }
    if (g_cfg.auto_exit_days > 0 && g_bench.days >= g_cfg.auto_exit_days) {
        if (g_cfg.log_bench) {
            WriteAccelSummary();
            mt_custom::FlushMtCustomStats();
        }
        if (g_cfg.deep_xray) {
            eu4_xray::WriteDeepXRayReport();
        }
        char ebuf[180];
        sprintf_s(ebuf, EU4_PERF_LOG_PREFIX " [AutoExit] Reached auto_exit_days=%u (total=%.2fs); flushing logs & exiting.",
                  g_cfg.auto_exit_days, g_bench.total_ms / 1000.0);
        LogLine(g_cfg.log_path, ebuf);
        eng::log::FlushAll();
        ExitProcess(0);
    }
    return ret;
}

struct HarmonyDailyTimingState {
    bool active = false;
    bool want_timing = false;
    eu4_xray::SimPhase ph = eu4_xray::PHASE_NORMAL;
    LARGE_INTEGER q0{};
    uint64_t tsc0 = 0;
};
thread_local HarmonyDailyTimingState tl_harmony_day{};

void OnHarmonyDailyUpdateBeginImpl(uint64_t gs) {
    eu4_simcache::PollWorldInstanceChange(static_cast<uintptr_t>(gs));
    eu4_simcache::InvalidateSimCachesGlobal();
    eu4_calcmod::NotifyCalcModDayTick();
    NotifyCountryModBloomGlobalInvalidate();
    static std::atomic<bool> s_harmony_startup_done{false};
    if (!s_harmony_startup_done.load(std::memory_order_acquire) &&
        !s_harmony_startup_done.exchange(true, std::memory_order_acq_rel)) {
        eng::log::StartBackgroundDrainThread();
        eng::os::SteerSimThreadToPerfCores();
    }
    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("daily_pre", 0);
    eu4::DecodedDate dt_pred{0, 0, 0};
    eu4_xray::SimPhase ph = eu4_xray::PHASE_NORMAL;
    if (SafeReadDateNext(gs, dt_pred)) {
        if (dt_pred.month == 1 && dt_pred.day == 2) ph = eu4_xray::PHASE_JAN2;
        else if (dt_pred.month == 2 && dt_pred.day == 1) ph = eu4_xray::PHASE_FEB1;
        else if (dt_pred.day == 1) ph = eu4_xray::PHASE_MONTH1;
        else if (dt_pred.day == 2) ph = eu4_xray::PHASE_MONTH2;
        else ph = eu4_xray::PHASE_NORMAL;
    }
    const bool want_timing = g_cfg.log_bench || g_cfg.deep_xray || g_cfg.auto_exit_days > 0;
    tl_harmony_day.active = true;
    tl_harmony_day.want_timing = want_timing;
    tl_harmony_day.ph = ph;
    tl_harmony_day.q0 = {};
    tl_harmony_day.tsc0 = 0;
    if (want_timing) {
        QueryPerformanceCounter(&tl_harmony_day.q0);
        if (g_cfg.deep_xray) {
            tl_harmony_day.tsc0 = __rdtsc();
            eu4_xray::OnDailyUpdateBegin(ph, tl_harmony_day.q0.QuadPart, tl_harmony_day.tsc0);
        }
    }
    t_in_jan2_day = (ph == eu4_xray::PHASE_JAN2);
}

void OnHarmonyDailyUpdateEndImpl(uint64_t gs) {
    t_in_jan2_day = false;
    if (HasAnyDirtyBatch()) FlushDirtyEstatesInternal("daily_post", 0);
    if (!tl_harmony_day.active) return;
    const bool want_timing = tl_harmony_day.want_timing;
    const eu4_xray::SimPhase ph = tl_harmony_day.ph;
    const LARGE_INTEGER q0 = tl_harmony_day.q0;
    const uint64_t tsc0 = tl_harmony_day.tsc0;
    tl_harmony_day.active = false;
    if (!want_timing) return;

    uint64_t tsc1 = 0;
    if (g_cfg.deep_xray) {
        tsc1 = __rdtsc();
    }
    LARGE_INTEGER q1{};
    QueryPerformanceCounter(&q1);
    if (g_cfg.deep_xray) {
        eu4_xray::OnDailyUpdateEnd(ph, q1.QuadPart - q0.QuadPart, tsc1 - tsc0);
    }

    double ms = static_cast<double>(q1.QuadPart - q0.QuadPart) * g_qpc_to_ms;
    eu4::DecodedDate dt{0, 0, 0};
    SafeReadDate(gs, dt);

    g_bench.days++;
    g_bench.total_ms += ms;
    if (dt.month == 1 && dt.day == 1) { g_bench.jan1_ms += ms; g_bench.jan1_n++; }
    else if (dt.month == 1 && dt.day == 2) { g_bench.jan2_ms += ms; g_bench.jan2_n++; }
    else if (dt.month == 2 && dt.day == 1) { g_bench.feb1_ms += ms; g_bench.feb1_n++; }
    else if (dt.day == 1) { g_bench.month1_ms += ms; g_bench.month1_n++; }
    else { g_bench.other_ms += ms; g_bench.other_n++; }

    bool force = (dt.day == 1) || (dt.month == 1 && dt.day <= 5) || (dt.month == 2 && dt.day <= 3);
    if (g_cfg.log_bench && (force || ms >= g_cfg.log_min_day_ms)) {
        if (!g_csv_hdr) {
            g_csv_hdr = true;
            LogLine(g_cfg.csv_path, "Date,DayTotalMs,InternedVars,JitCalls,BytecodeOps,FusedTrigs,SimdFlags,FastLocalVars,FastReadVars");
        }
        char line[320];
        sprintf_s(line, "%04d-%02d-%02d,%.2f,%u,%llu,%llu,%llu,%llu,%llu,%llu",
                  dt.year, dt.month, dt.day, ms,
                  g_next_var_id.load(std::memory_order_relaxed) - 1,
                  static_cast<unsigned long long>(g_jit_exec_calls.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_bytecode_ops_executed.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_trigs_fused_executed.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_simd_flag_checks.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_fast_localvar_exec.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(g_fast_readmember_cnt));
        LogLine(g_cfg.csv_path, line);
    }

    if (dt.day == 1 || (g_bench.days % 30) == 0) {
        if (g_cfg.log_bench) {
            WriteAccelSummary();
            mt_custom::FlushMtCustomStats();
        }
        if (g_cfg.deep_xray) {
            eu4_xray::WriteDeepXRayReport();
        }
    }
    if (g_cfg.auto_exit_days > 0 && g_bench.days >= g_cfg.auto_exit_days) {
        if (g_cfg.log_bench) {
            WriteAccelSummary();
            mt_custom::FlushMtCustomStats();
        }
        if (g_cfg.deep_xray) {
            eu4_xray::WriteDeepXRayReport();
        }
        char ebuf[180];
        sprintf_s(ebuf, EU4_PERF_LOG_PREFIX " [AutoExit] Reached auto_exit_days=%u (total=%.2fs); flushing logs & exiting.",
                  g_cfg.auto_exit_days, g_bench.total_ms / 1000.0);
        LogLine(g_cfg.log_path, ebuf);
        eng::log::FlushAll();
        ExitProcess(0);
    }
}

void InvalidateAstCachesForSessionReset() {
    if (g_ast_cache) {
        for (uint32_t i = 0; i < kAstCacheSize; ++i) {
            if (g_ast_cache[i].key.load(std::memory_order_relaxed) != 0u) {
                g_ast_cache[i].var_id = 0u;
                g_ast_cache[i].key.store(0u, std::memory_order_release);
            }
        }
    }
    if (g_block_cache) {
        for (uint32_t i = 0; i < kBlockCacheSize; ++i) {
            if (g_block_cache[i].key.load(std::memory_order_relaxed) != 0u) {
                g_block_cache[i].block = nullptr;
                g_block_cache[i].if_limit_trig = nullptr;
                g_block_cache[i].if_else_obj = nullptr;
                g_block_cache[i].kind = 0u;
                g_block_cache[i].has_else = 0u;
                g_block_cache[i].key.store(0u, std::memory_order_release);
            }
        }
    }
    if (g_trig_cache) {
        for (uint32_t i = 0; i < kTrigCacheSize; ++i) {
            if (g_trig_cache[i].key.load(std::memory_order_relaxed) != 0u) {
                g_trig_cache[i].trig = nullptr;
                g_trig_cache[i].key.store(0u, std::memory_order_release);
            }
        }
    }
    if (g_var_arith_cache) {
        for (uint32_t i = 0; i < kVarArithCacheSz; ++i) {
            if (g_var_arith_cache[i].key.load(std::memory_order_relaxed) != 0u) {
                g_var_arith_cache[i].va = nullptr;
                g_var_arith_cache[i].key.store(0u, std::memory_order_release);
            }
        }
    }
    for (uint32_t i = 0; i < kTswCacheSz; ++i) {
        if (g_tsw_cache[i].key.load(std::memory_order_relaxed) != 0u) {
            delete g_tsw_cache[i].comp;
            g_tsw_cache[i].comp = nullptr;
            g_tsw_cache[i].state = 0u;
            g_tsw_cache[i].trig_vtbl_rva = 0u;
            g_tsw_cache[i].key.store(0u, std::memory_order_release);
        }
    }
    for (uint32_t i = 0; i < kStaticCultCacheSz; ++i) {
        if (g_static_cult_cache[i].key.load(std::memory_order_relaxed) != 0u) {
            g_static_cult_cache[i].cult_ptr = 0u;
            g_static_cult_cache[i].key.store(0u, std::memory_order_release);
        }
    }
    for (uint32_t i = 0; i < kStaticXScopeCacheSz; ++i) {
        if (g_static_xscope_cache[i].key.load(std::memory_order_relaxed) != 0u) {
            g_static_xscope_cache[i].pid = 0;
            g_static_xscope_cache[i].tag = 0ULL;
            g_static_xscope_cache[i].key.store(0u, std::memory_order_release);
        }
    }
    for (uint32_t i = 0; i < kEveryCtryCacheSz; ++i) {
        if (g_every_ctry_cache[i].key.load(std::memory_order_relaxed) != 0u) {
            delete g_every_ctry_cache[i].plan;
            g_every_ctry_cache[i].plan = nullptr;
            g_every_ctry_cache[i].key.store(0u, std::memory_order_release);
        }
    }
}

void OnHarmonyWorldResetImpl() {
    t_in_jan2_day = false;
    tl_harmony_day.active = false;
    t_dirty_estate_cnt = 0u;
    t_dirty_ctry_mod_cnt = 0u;
    if (t_dirty_prov_mod_cnt > 0u && t_dirty_prov_q) {
        for (uint32_t i = 0; i < t_dirty_prov_mod_cnt; ++i) {
            uint32_t pid = t_dirty_prov_q->pids[i];
            if (pid < kMaxProvinces) {
                uint32_t w = pid >> 6;
                uint64_t b = 1ULL << (pid & 63u);
                t_dirty_prov_q->dirty_bits[w]  &= ~b;
                t_dirty_prov_q->revolt_bits[w] &= ~b;
            }
        }
    }
    t_dirty_prov_mod_cnt = 0u;
    InvalidateAllCountryTables();
    InvalidateAllProvinceTables();
    if (g_country_ptr_map) {
        for (size_t i = 0; i < kCountryMapSize; ++i) {
            g_country_ptr_map[i].cv_ptr.store(0u, std::memory_order_relaxed);
            g_country_ptr_map[i].country_id.store(0u, std::memory_order_relaxed);
        }
    }
    InvalidateProvFlagIndex();
    InvalidateCountryFlagIndex();
    NotifyCountryModBloomGlobalInvalidate();
    g_global_flag_epoch.fetch_add(1u, std::memory_order_release);
    g_pure_any_ctry_epoch.fetch_add(1u, std::memory_order_release);
}

template <typename FnPtr>
bool InstallVTableTyped(const eu4::VTableHookSpec& spec, void* detour, FnPtr* out_orig) {
    bool ok = perf_hook::InstallVTableHook(spec.name,
                                           g_eu4_base + spec.slot_rva,
                                           g_eu4_base + spec.fn_rva,
                                           detour,
                                           reinterpret_cast<void**>(out_orig));
    char buf[160];
    sprintf_s(buf, "  [VTable 0B .text] %-16s @ slot +0x%07llX : %s",
              spec.name, static_cast<unsigned long long>(spec.slot_rva), ok ? "OK" : "MISMATCH");
    LogLine(g_cfg.log_path, buf);
    return ok;
}

template <typename FnPtr>
bool InstallNear5Typed(const eu4::HookSpec& spec, void* detour, FnPtr* out_orig) {
    bool ok = perf_hook::InstallHookNear5(spec.name,
                                          g_eu4_base + spec.rva,
                                          spec.prologue, spec.len, spec.near_len,
                                          detour,
                                          reinterpret_cast<void**>(out_orig));
    char buf[160];
    sprintf_s(buf, "  [Near%zuB .text]   %-16s @ fn   +0x%07llX : %s",
              spec.near_len, spec.name, static_cast<unsigned long long>(spec.rva), ok ? "OK" : "MISMATCH");
    LogLine(g_cfg.log_path, buf);
    return ok;
}
