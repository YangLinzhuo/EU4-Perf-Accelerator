// EU4 Tradition & Diplomacy Native Hooks (0-RVA, 100% bit-exact, 0-LSB OOS, Ironman/MP safe):
//   1. SetArmyTradition (+0x3571D0) & SetNavyTradition (+0x3572A0) thundering-herd elimination
//      with universal Runtime Mod-Safety Gate + exact-timing 0x2F08BF CountryCalcMod flush stub.
//   2. CGovernment::HasReform (+0x7B1A80) 2-per-block zero-proxy fast scan.
//   3. CRelation::HasAlliance (+0xA6ADE0) LTCG-safe single-pass W^X stub &
//      CDiplomacyManager::MonAgreements (+0x28AB40) hoisted dip_mgr / fast empty-bucket skip.

using FnSetTradition       = void(__fastcall*)(void* ctry, const int32_t* val);
using FnCtryCalcModWm      = void(__fastcall*)(void* ctry, const char* reason, uint8_t flag);
using FnCtryCachedDataUpd  = uint8_t(__fastcall*)(void* cached_data, const char* reason);
using FnGetStaticModsWm    = void*(__fastcall*)();
using FnRelHasAlliance     = uint8_t(__fastcall*)(const void* rel);
using FnDiploMonAgreements = void(__fastcall*)(void* diplo_vec_owner);
using FnGovHasAttr7B1A80   = uint8_t(__fastcall*)(const void* gov, const void* attr_ptr);

FnSetTradition       g_orig_wm_set_army_trad = nullptr;
FnSetTradition       g_orig_wm_set_navy_trad = nullptr;
FnCtryCalcModWm      fn_wm_ctry_calc_mod     = nullptr;
FnCtryCachedDataUpd  fn_wm_cached_data_upd   = nullptr;
FnGetStaticModsWm    fn_wm_get_static_mods   = nullptr;
FnRelHasAlliance     g_orig_wm_rel_alliance  = nullptr;
FnDiploMonAgreements g_orig_wm_diplo_mon     = nullptr;
FnGovHasAttr7B1A80   g_orig_wm_gov_attr      = nullptr;

bool g_wm_m1_installed       = false;
bool g_wm_alliance_installed = false;
bool g_wm_diplo_mon_installed = false;
bool g_wm_gov_attr_installed = false;

alignas(64) std::atomic<uint64_t> g_wm_trad_rk_elided_mon{0};
alignas(64) std::atomic<uint64_t> g_wm_trad_rk_elided_daily{0};
alignas(64) std::atomic<uint64_t> g_wm_trad_cm_flushed{0};
alignas(64) std::atomic<uint64_t> g_wm_alliance_fast{0};
alignas(64) std::atomic<uint64_t> g_wm_diplo_mon_fast{0};
alignas(64) std::atomic<uint64_t> g_wm_gov_attr_fast{0};
alignas(64) std::atomic<uint64_t> g_wm_mismatches{0};

// ============================================================================
// M1: SetArmyTradition / SetNavyTradition Thundering-Herd Elimination
// ============================================================================
constexpr uint32_t kWmMaxCids = 8192u;
alignas(64) std::atomic<uint8_t> g_wm_trad_cm_dirty[kWmMaxCids]{};

// Runtime Mod-Safety Gate state (re-checked per session epoch & static_mods ptr)
alignas(64) std::atomic<uint64_t> g_wm_safety_ses{0};
alignas(8)  std::atomic<uintptr_t> g_wm_safety_smods{0};
alignas(4)  std::atomic<uint8_t>  g_wm_army_safe{0};
alignas(4)  std::atomic<uint8_t>  g_wm_navy_safe{0};
alignas(4)  std::atomic<uint32_t> g_wm_safety_logged{0};

// Universal modifier-name whitelist: ONLY modifiers proven NEVER read by
// RefreshKnowledge (0x93FE30), UpdatePowerProjection (0x3D00C0 -> mod 0xB7),
// UpdateOpinions (0x38B1F0), CalcMaxManpower (0x34D160), CalcMaxSailors (0x34DEA0),
// or UpdateEnvoyCount (0x2E1670).
bool IsTraditionModifierNameSafe(const char* name) noexcept {
    if (!name || !name[0]) return false;
    const size_t len = std::strlen(name);

    // Estate loyalty equilibrium modifiers (e.g. nobles_loyalty_modifier, burghers_loyalty_modifier, etc.)
    if (len > 17u && std::strcmp(name + len - 17u, "_loyalty_modifier") == 0) return true;
    // Special unit fractions (e.g. allowed_tercio_fraction, allowed_samurai_fraction, allowed_geobukseon_fraction, ...)
    if (len > 17u && std::strncmp(name, "allowed_", 8u) == 0 &&
        std::strcmp(name + len - 9u, "_fraction") == 0) return true;
    // Faction influence & mechanic monthly tick modifiers (never diplomacy/opinion/favor/trust)
    if (len > 10u && std::strcmp(name + len - 10u, "_influence") == 0) {
        if (std::strstr(name, "estate") == nullptr && std::strstr(name, "papal") == nullptr) return true;
    }
    if (len > 8u && std::strncmp(name, "monthly_", 8u) == 0) {
        if (std::strstr(name, "favor") == nullptr && std::strstr(name, "trust") == nullptr &&
            std::strstr(name, "diplomat") == nullptr && std::strstr(name, "opinion") == nullptr &&
            std::strstr(name, "splendor") == nullptr && std::strstr(name, "reform") == nullptr) {
            return true;
        }
    }

    static constexpr const char* kSafeExact[] = {
        "recover_army_morale_speed",
        "land_morale",
        "manpower_recovery_speed",
        "siege_ability",
        "recover_navy_morale_speed",
        "naval_morale",
        "trade_steering",
        "privateer_efficiency",
        "blockade_efficiency",
        "sailors_recovery_speed",
        "discipline",
        "land_attrition",
        "naval_attrition",
        "reinforce_speed",
        "reinforce_cost_modifier",
        "land_maintenance_modifier",
        "naval_maintenance_modifier",
        "movement_speed",
        "ship_durability",
        "capture_ship_chance",
        "sunk_ship_morale_hit_recieved",
        "global_naval_engagement_modifier",
        "disengagement_chance",
        "heavy_ship_power",
        "light_ship_power",
        "galley_power",
        "infantry_power",
        "cavalry_power",
        "artillery_power",
        "fire_damage",
        "shock_damage",
        "fire_damage_received",
        "shock_damage_received",
        "morale_damage",
        "morale_damage_received",
        "naval_morale_damage",
        "naval_morale_damage_received",
        "defensiveness",
        "garrison_size",
        "leader_cost",
        "general_cost",
        "admiral_cost",
        "free_leader_pool",
        "prestige_from_land",
        "prestige_from_naval",
        "army_tradition_decay",
        "navy_tradition_decay",
        "yearly_army_professionalism",
        "drill_gain_modifier",
        "drill_decay_modifier",
        "global_regiment_recruit_speed",
        "global_ship_recruit_speed",
        "global_regiment_cost",
        "global_ship_cost",
        "mercenary_discipline",
        "merc_maintenance_modifier",
        "regiment_manpower_usage",
        "sailor_maintenance_modifer",
        "artillery_levels_available_vs_fort",
        "assault_fort_ability",
        "backrow_artillery_damage",
        "cavalry_flanking",
        "cav_to_inf_ratio",
        "own_coast_naval_combat_bonus",
        "naval_tradition_from_battle",
        "army_tradition_from_battle",
        "army_tradition_from_dip",
        "army_tradition",
        "navy_tradition",
        "naval_morale_constant",
        "land_morale_constant",
        "leader_land_fire",
        "leader_land_shock",
        "leader_land_manuever",
        "leader_siege",
        "leader_naval_fire",
        "leader_naval_shock",
        "leader_naval_manuever",
        "global_ship_repair",
        "hostile_attrition",
        "max_hostile_attrition",
        "shock_damage_received",
        "reserves_organisation",
        "military_tactics",
    };
    for (const char* s : kSafeExact) {
        if (std::strcmp(name, s) == 0) return true;
    }
    return false;
}

bool AuditStaticCModifierSafe(const void* cmod_void, const uint8_t* def_beg, size_t def_cnt,
                              char* out_bad_name, size_t out_bad_sz) noexcept {
    if (!cmod_void || !def_beg || def_cnt == 0u) return false;
    const auto* m = reinterpret_cast<const uint8_t*>(cmod_void);
    // Custom/extra modifier vector at +0xA8..+0xB0 (verified from +0x8EA318):
    // if non-empty, bail out conservatively!
    const uintptr_t extra_beg = *reinterpret_cast<const uintptr_t*>(m + 0xA8u);
    const uintptr_t extra_end = *reinterpret_cast<const uintptr_t*>(m + 0xB0u);
    if (extra_beg != extra_end) {
        if (out_bad_name && out_bad_sz) strncpy_s(out_bad_name, out_bad_sz, "<extra_mod_vec>", _TRUNCATE);
        return false;
    }
    // Verified on eu4.exe +0x8EA470 (CModifier::AddTo):
    // BOTH flat (m[0x10]!=0) and sparse (m[0x10]==0) store 8-byte {int32_t id, int32_t val} pairs
    // at *(m + 0x58) with count *(int32_t*)(m + 0x64); unused slots have id == 0x286 (sentinel).
    const auto* data_ptr = *reinterpret_cast<const int32_t* const*>(m + 0x58u);
    const int32_t sz = *reinterpret_cast<const int32_t*>(m + 0x64u);
    if (sz <= 0) return true; // Empty modifier -> trivially safe!
    if (!data_ptr) return false;

    for (int32_t i = 0; i < sz; ++i) {
        const int32_t id  = data_ptr[static_cast<size_t>(i) * 2u];
        const int32_t val = data_ptr[static_cast<size_t>(i) * 2u + 1u];
        if (id == 0x286 || val == 0) continue;
        if (id < 0 || static_cast<size_t>(id) >= def_cnt) {
            if (out_bad_name && out_bad_sz) sprintf_s(out_bad_name, out_bad_sz, "id=%d(oob)", id);
            return false;
        }
        const auto* ms = reinterpret_cast<const eu4::MsvcString*>(def_beg + static_cast<size_t>(id) * 0x60u);
        const char* nm = ms->c_str();
        if (!IsTraditionModifierNameSafe(nm)) {
            if (out_bad_name && out_bad_sz) strncpy_s(out_bad_name, out_bad_sz, nm ? nm : "<null>", _TRUNCATE);
            return false;
        }
    }
    return true;
}

bool EnsureTraditionSafety(bool is_army) noexcept {
    if (!fn_wm_get_static_mods || !eu4::RVA_g_ModDefTable ||
        !eu4::OFF_StaticMods_ArmyTrad || !eu4::OFF_StaticMods_NavyTrad) {
        return false;
    }
    const uint64_t cur_ses = GetSessionEpoch();
    void* smods = fn_wm_get_static_mods();
    const uintptr_t sm_u = reinterpret_cast<uintptr_t>(smods);
    if (!sm_u) return false;

    if (g_wm_safety_ses.load(std::memory_order_acquire) == cur_ses &&
        g_wm_safety_smods.load(std::memory_order_acquire) == sm_u) {
        return is_army ? (g_wm_army_safe.load(std::memory_order_relaxed) != 0u)
                       : (g_wm_navy_safe.load(std::memory_order_relaxed) != 0u);
    }

    const uintptr_t tbl_addr = g_eu4_base + eu4::RVA_g_ModDefTable;
    const uint8_t* def_beg = *reinterpret_cast<const uint8_t* const*>(tbl_addr);
    const uint8_t* def_end = *reinterpret_cast<const uint8_t* const*>(tbl_addr + 8u);
    const size_t def_cnt = (def_beg && def_end > def_beg) ? (static_cast<size_t>(def_end - def_beg) / 0x60u) : 0u;
    if (def_cnt < 64u) return false;

    const auto* sm_b = reinterpret_cast<const uint8_t*>(smods);
    const void* army_mod = *reinterpret_cast<const void* const*>(sm_b + eu4::OFF_StaticMods_ArmyTrad);
    const void* navy_mod = *reinterpret_cast<const void* const*>(sm_b + eu4::OFF_StaticMods_NavyTrad);

    char bad_army[64]{};
    char bad_navy[64]{};
    const bool a_ok = AuditStaticCModifierSafe(army_mod, def_beg, def_cnt, bad_army, sizeof(bad_army));
    const bool n_ok = AuditStaticCModifierSafe(navy_mod, def_beg, def_cnt, bad_navy, sizeof(bad_navy));

    g_wm_army_safe.store(a_ok ? 1u : 0u, std::memory_order_relaxed);
    g_wm_navy_safe.store(n_ok ? 1u : 0u, std::memory_order_relaxed);
    g_wm_safety_smods.store(sm_u, std::memory_order_relaxed);
    g_wm_safety_ses.store(cur_ses, std::memory_order_release);

    if (g_cfg.log_path[0] && g_wm_safety_logged.fetch_add(1u, std::memory_order_relaxed) < 4u) {
        char buf[240];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [TradDiplo] Runtime Mod-Safety Gate: army_trad=%s(%s) navy_trad=%s(%s) defs=%zu",
                  a_ok ? "SAFE" : "DISABLED", a_ok ? "ok" : bad_army,
                  n_ok ? "SAFE" : "DISABLED", n_ok ? "ok" : bad_navy, def_cnt);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
    return is_army ? a_ok : n_ok;
}

template <bool IsArmy>
void __fastcall Hook_SetTraditionImpl(void* ctry, const int32_t* val) {
    FnSetTradition orig = IsArmy ? g_orig_wm_set_army_trad : g_orig_wm_set_navy_trad;
    if (!ctry || !val || g_cfg.verify_mode || !EnsureTraditionSafety(IsArmy)) {
        orig(ctry, val);
        return;
    }
    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    const uint8_t   prev_dirty  = cb[eu4::OFF_Ctry_RKDirty];
    const uintptr_t prev_reason = *reinterpret_cast<const uintptr_t*>(cb + eu4::OFF_Ctry_RKReason);

    orig(ctry, val);

    if (prev_dirty == 0u && cb[eu4::OFF_Ctry_RKDirty] == 1u) {
        // Guard: if CCountryCachedData is dirty ([cached_data + 0x18] != 0), do NOT suppress!
        const auto* cd = *reinterpret_cast<const uint8_t* const*>(cb + eu4::OFF_Ctry_CachedData);
        if (cd && cd[0x18u] != 0u) return;

        if (t_wm_mon_ctry_cur == ctry) {
            // Inside MonCtrySer: CountryCalcMod(ctry, "country.cpp:10766", 1) runs ~100 insns later!
            cb[eu4::OFF_Ctry_RKDirty] = 0u;
            *reinterpret_cast<uintptr_t*>(cb + eu4::OFF_Ctry_RKReason) = prev_reason;
            SC_HOT_INC(g_wm_trad_rk_elided_mon);
            return;
        }
        const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20u)) >> 32);
        if (cid >= 0 && static_cast<uint32_t>(cid) < kWmMaxCids) {
            cb[eu4::OFF_Ctry_RKDirty] = 0u;
            *reinterpret_cast<uintptr_t*>(cb + eu4::OFF_Ctry_RKReason) = prev_reason;
            g_wm_trad_cm_dirty[cid].store(1u, std::memory_order_release);
            SC_HOT_INC(g_wm_trad_rk_elided_daily);
        }
    }
}

void __fastcall M1_FlushTradCalcModIfDirty(void* ctry) {
    if (!ctry) return;
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    const int16_t cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(cb + 0x20u)) >> 32);
    if (cid < 0 || static_cast<uint32_t>(cid) >= kWmMaxCids) return;
    if (g_wm_trad_cm_dirty[cid].load(std::memory_order_acquire) == 0u) return;
    if (g_wm_trad_cm_dirty[cid].exchange(0u, std::memory_order_acq_rel) == 0u) return;

    const char* reason = eu4::RVA_CtryDailyUpd_ReasonStr
        ? reinterpret_cast<const char*>(g_eu4_base + eu4::RVA_CtryDailyUpd_ReasonStr)
        : "country.cpp:9210";
    if (fn_wm_ctry_calc_mod) {
        fn_wm_ctry_calc_mod(ctry, reason, 0u);
    }
    if (fn_wm_cached_data_upd && eu4::OFF_Ctry_CachedData) {
        void* cd = *reinterpret_cast<void* const*>(cb + eu4::OFF_Ctry_CachedData);
        if (cd && reinterpret_cast<const uint8_t*>(cd)[0x18u] != 0u) {
            fn_wm_cached_data_upd(cd, reason);
        }
    }
    g_wm_trad_cm_flushed.fetch_add(1u, std::memory_order_relaxed);
}

void* EmitM1DailyFlushStub(uintptr_t eu4_base) {
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(96));
    if (!buf) return nullptr;
    size_t n = 0;
    auto b   = [&](uint8_t v)  { buf[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(buf + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(buf + n, &v, 8); n += 8; };

    // Fast inline check before calling C++ helper? Calling C++ helper with aligned stack is ~3ns when not dirty,
    // wait: r14 = ctry; save shadow space (0x28 to keep 16B alignment: caller at 0x2F08BF is already 16B aligned,
    // so sub rsp, 0x20 keeps 16B alignment!).
    // Actually: fast inline check on g_wm_trad_cm_dirty[cid] right in ASM avoids even a call on 99.9% of days!
    // mov rax, [r14 + 0x20]         ; 49 8B 46 20
    // shr rax, 0x20                 ; 48 C1 E8 20
    // movsx rax, ax                 ; 48 0F BF C0
    // cmp eax, 0x2000               ; 3D 00 20 00 00
    // jae skip_flush                ; 73 1A
    // mov rcx, &g_wm_trad_cm_dirty  ; 48 B9 <imm64>
    // cmp byte ptr [rcx + rax], 0   ; 80 3C 01 00
    // je skip_flush                 ; 74 0C
    // mov rcx, r14                  ; 49 8B CE
    // mov rax, &M1_FlushTrad...     ; 48 B8 <imm64>
    // call rax                      ; FF D0 (caller already has >=0x20 shadow space & 16B aligned rsp!)
    // skip_flush:
    // cmp byte ptr [r14 + 0x2885], 0 ; 41 80 BE 85 28 00 00 00
    // jmp rel32 (FlushRes)          ; E9 <rel32>

    b(0x49); b(0x8B); b(0x46); b(0x20);             // mov rax, [r14 + 0x20]
    b(0x48); b(0xC1); b(0xE8); b(0x20);             // shr rax, 32
    b(0x48); b(0x0F); b(0xBF); b(0xC0);             // movsx rax, ax
    b(0x3D); u32(kWmMaxCids);                       // cmp eax, 8192
    const size_t jae_pos = n;
    b(0x73); b(0x00);                               // jae skip_flush (patched below)
    b(0x48); b(0xB9); u64(reinterpret_cast<uint64_t>(g_wm_trad_cm_dirty)); // mov rcx, imm64
    b(0x80); b(0x3C); b(0x01); b(0x00);             // cmp byte ptr [rcx + rax], 0
    const size_t je_pos = n;
    b(0x74); b(0x00);                               // je skip_flush (patched below)
    b(0x49); b(0x8B); b(0xCE);                      // mov rcx, r14
    b(0x48); b(0x83); b(0xEC); b(0x20);             // sub rsp, 0x20 (preserve caller shadow space + 16B align)
    b(0x48); b(0xB8); u64(reinterpret_cast<uint64_t>(&M1_FlushTradCalcModIfDirty));
    b(0xFF); b(0xD0);                               // call rax
    b(0x48); b(0x83); b(0xC4); b(0x20);             // add rsp, 0x20
    const size_t skip_pos = n;
    buf[jae_pos + 1] = static_cast<uint8_t>(skip_pos - (jae_pos + 2));
    buf[je_pos  + 1] = static_cast<uint8_t>(skip_pos - (je_pos  + 2));

    // Re-execute exact original 8 bytes at RVA_CtryDailyUpd_FlushSite
    std::memcpy(buf + n, reinterpret_cast<const void*>(eu4_base + eu4::RVA_CtryDailyUpd_FlushSite), 8u);
    n += 8u;
    const uintptr_t res_va = eu4_base + eu4::RVA_CtryDailyUpd_FlushRes;
    const intptr_t rel = static_cast<intptr_t>(res_va) - static_cast<intptr_t>(reinterpret_cast<uintptr_t>(buf + n + 5));
    b(0xE9); u32(static_cast<uint32_t>(static_cast<int32_t>(rel)));

    FlushInstructionCache(GetCurrentProcess(), buf, n);
    return buf;
}

// ============================================================================
// M5.4a: CRelation::HasAlliance (+0x0A6ADE0) — LTCG-Safe Single-Pass W^X Stub
// CRITICAL LTCG ABI INVARIANT: eu4.exe+0x3D5C58 keeps R10 live across call
// 0xA6ADE0 because vanilla 0xA6ADE0 is a leaf that only clobbers {RAX,RCX,RDX,R8,R9}.
// This 83-byte W^X stub clobbers ONLY {RAX,RDX,R8,R9} (strict subset of vanilla!),
// preserving RCX, R10, R11, all callee-saved GPRs, XMM0..15, and RSP!
// Replaces vanilla's redundant double linear scan of dip_mgr+0x128 with 1 pass.
// ============================================================================
void* EmitRelHasAllianceStub() {
    static constexpr uint8_t kStubBytes[83] = {
        0x48, 0x8B, 0x01,                         // mov    rax, [rcx]
        0x4C, 0x8B, 0x49, 0x10,                   // mov    r9, [rcx + 0x10]
        0x49, 0xC1, 0xE9, 0x20,                   // shr    r9, 32
        0x48, 0x8B, 0x90, 0x28, 0x01, 0x00, 0x00, // mov    rdx, [rax + 0x128]
        0x4C, 0x63, 0x80, 0x34, 0x01, 0x00, 0x00, // movsxd r8, dword [rax + 0x134]
        0x4D, 0x85, 0xC0,                         // test   r8, r8
        0x7E, 0x18,                               // jle    ret_false (0x36)
        0x49, 0xC1, 0xE0, 0x04,                   // shl    r8, 4
        0x49, 0x01, 0xD0,                         // add    r8, rdx
        0x41, 0x0F, 0xBF, 0xC1,                   // movsx  eax, r9w
        0x39, 0x02,                               // loop: cmp dword [rdx], eax
        0x74, 0x0C,                               // je     found (0x39)
        0x48, 0x83, 0xC2, 0x10,                   // add    rdx, 0x10
        0x4C, 0x39, 0xC2,                         // cmp    rdx, r8
        0x75, 0xF3,                               // jne    loop (0x29)
        0x30, 0xC0,                               // ret_false: xor al, al
        0xC3,                                     // ret
        0x48, 0x8B, 0x42, 0x08,                   // found: mov rax, [rdx + 8]
        0x48, 0x85, 0xC0,                         // test   rax, rax
        0x74, 0xF4,                               // je     ret_false (0x36)
        0x48, 0x8B, 0x40, 0x18,                   // mov    rax, [rax + 0x18]
        0x48, 0xC1, 0xE8, 0x20,                   // shr    rax, 32
        0x66, 0x44, 0x39, 0xC8,                   // cmp    ax, r9w
        0x75, 0xE6,                               // jne    ret_false (0x36)
        0xB0, 0x01,                               // mov    al, 1
        0xC3                                      // ret
    };
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(sizeof(kStubBytes)));
    if (!buf) return nullptr;
    std::memcpy(buf, kStubBytes, sizeof(kStubBytes));
    FlushInstructionCache(GetCurrentProcess(), buf, sizeof(kStubBytes));
    return buf;
}

// ============================================================================
// M5.4b: CDiplomacyManager::MonAgreements (+0x028AB40) — Hoisted dip_mgr + Fast Empty Skip
// ============================================================================
void __fastcall Hook_DiploMonAgreements(void* owner_void) {
    if (!owner_void || g_cfg.verify_mode) {
        g_orig_wm_diplo_mon(owner_void);
        return;
    }
    const auto* owner = reinterpret_cast<const uint8_t*>(owner_void);
    const auto* beg = *reinterpret_cast<const uint8_t* const*>(owner + 0x18u);
    const auto* end = *reinterpret_cast<const uint8_t* const*>(owner + 0x20u);
    const int32_t n = (beg && end > beg) ? static_cast<int32_t>((end - beg) / 0x48) : 0;
    if (n <= 0) {
        SC_HOT_INC(g_wm_diplo_mon_fast);
        return;
    }

    // Fast hoisted loop: cache last dip_mgr + buckets pointer across consecutive relations (99.9% identical!)
    // and only reload owner+0x18 after a virtual call (matching vanilla 0x28AB90 reload semantics!).
    const uint8_t* cached_dip  = nullptr;
    const uint8_t* cached_bkts = nullptr;
    const uint8_t* rels = beg;
    for (int32_t i = 0; i < n; ++i) {
        const uint8_t* rel = rels + static_cast<size_t>(i) * 0x48u;
        const uint8_t* dip = *reinterpret_cast<const uint8_t* const*>(rel);
        if (dip != cached_dip) {
            cached_dip  = dip;
            cached_bkts = *reinterpret_cast<const uint8_t* const*>(dip + 0x38u);
        }
        const int16_t ocid16 = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(rel + 0x10u)) >> 32);
        const int64_t bkt_off = static_cast<int64_t>(ocid16) * 24LL;
        const int32_t bcnt = *reinterpret_cast<const int32_t*>(cached_bkts + bkt_off + 0x14);
        if (bcnt <= 0) continue; // 99% fast-skip without touching bkt+0x08!

        auto* it  = *reinterpret_cast<uint8_t* const* const*>(cached_bkts + bkt_off + 8);
        auto* ite = it + static_cast<size_t>(bcnt);
        for (; it != ite; ++it) {
            uint8_t* item = *it;
            const int16_t rel_cid16 = static_cast<int16_t>(
                (*reinterpret_cast<const uint64_t*>(rels + static_cast<size_t>(i) * 0x48u + 0x10u)) >> 32);
            const int16_t item_cid16 = static_cast<int16_t>(
                (*reinterpret_cast<const uint64_t*>(item + 0x18u)) >> 32);
            if (item_cid16 == rel_cid16) {
                auto* vt = *reinterpret_cast<void* const* const*>(item);
                using FnV70 = void(__fastcall*)(void*);
                reinterpret_cast<FnV70>(vt[0x70 / 8])(item);
                // Re-read rels & invalidate dip cache after arbitrary virtual call
                rels = *reinterpret_cast<const uint8_t* const*>(owner + 0x18u);
                cached_dip = nullptr;
            }
        }
    }
    SC_HOT_INC(g_wm_diplo_mon_fast);
}

// ============================================================================
// M5.3c: CGovernment::HasReform (+0x07B1A80) — 2-per-Block Zero-Proxy Fast Scan
// ============================================================================
uint8_t __fastcall Hook_GovHasAttr7B1A80(const void* gov_void, const void* target_ptr) {
    if (!gov_void) return 0u;
    const auto* g = reinterpret_cast<const uint8_t*>(gov_void);
    const size_t sz = *reinterpret_cast<const size_t*>(g + 0x38u);
    uint8_t res = 0u;
    if (sz > 0u) {
        const size_t off = *reinterpret_cast<const size_t*>(g + 0x30u);
        const size_t map_sz = *reinterpret_cast<const size_t*>(g + 0x28u);
        const auto* map = *reinterpret_cast<const void* const* const* const*>(g + 0x20u);
        if (map && map_sz > 0u) {
            const size_t mask = map_sz - 1u;
            size_t cur = off;
            const size_t end = off + sz;
            // Handle odd starting index first
            if ((cur & 1u) != 0u) {
                const void* const* blk = map[(cur >> 1) & mask];
                if (blk[1] == target_ptr) { res = 1u; goto done_gov; }
                ++cur;
            }
            // Pairwise scan: 1 block load per 2 elements!
            while (cur + 1u < end) {
                const void* const* blk = map[(cur >> 1) & mask];
                if (blk[0] == target_ptr || blk[1] == target_ptr) { res = 1u; goto done_gov; }
                cur += 2u;
            }
            if (cur < end) {
                const void* const* blk = map[(cur >> 1) & mask];
                if (blk[0] == target_ptr) res = 1u;
            }
        } else {
            return g_orig_wm_gov_attr(gov_void, target_ptr);
        }
    }
done_gov:
    SC_HOT_INC(g_wm_gov_attr_fast);
    if (g_cfg.verify_mode) {
        const uint8_t orig_r = g_orig_wm_gov_attr(gov_void, target_ptr);
        if (orig_r != res) {
            LogSimVerifyMismatch(g_wm_mismatches, 1u, "WM5.3_GovAttr7B1A80 fast=%u orig=%u", res, orig_r);
        }
        return orig_r;
    }
    return res;
}

void NotifyTraditionDiploCalcModRan(const void* ctry) noexcept {
    if (!ctry) return;
    const int16_t cid = static_cast<int16_t>(
        (*reinterpret_cast<const uint64_t*>(reinterpret_cast<const uint8_t*>(ctry) + 0x20u)) >> 32);
    if (cid >= 0 && static_cast<uint32_t>(cid) < kWmMaxCids) {
        if (g_wm_trad_cm_dirty[cid].load(std::memory_order_relaxed) != 0u) {
            g_wm_trad_cm_dirty[cid].store(0u, std::memory_order_release);
        }
    }
}

void NotifyTraditionDiploSessionReset() noexcept {
    for (uint32_t i = 0; i < kWmMaxCids; ++i) {
        g_wm_trad_cm_dirty[i].store(0u, std::memory_order_relaxed);
    }
    g_wm_safety_ses.store(0u, std::memory_order_release);
    g_wm_safety_smods.store(0u, std::memory_order_release);
}

void InitTraditionDiploHooks(uintptr_t eu4_base) {
    if (!eu4_base) return;

    // M1: SetArmyTradition + SetNavyTradition + DailyUpdate exact-timing flush mid-hook
    if (eu4::kHookSetArmyTradition.rva && eu4::kHookSetArmyTradition.near_len >= 5u &&
        eu4::kHookSetNavyTradition.rva && eu4::kHookSetNavyTradition.near_len >= 5u &&
        eu4::RVA_CtryDailyUpd_FlushSite && eu4::RVA_CtryDailyUpd_FlushRes &&
        eu4::kHookCountryCalcMod.rva && eu4::RVA_Fn_GetStaticMods &&
        eu4::OFF_Ctry_RKDirty && eu4::OFF_Ctry_RKReason && eu4::OFF_Ctry_CachedData &&
        eu4::OFF_StaticMods_ArmyTrad && eu4::OFF_StaticMods_NavyTrad) {
        fn_wm_ctry_calc_mod   = reinterpret_cast<FnCtryCalcModWm>(eu4_base + eu4::kHookCountryCalcMod.rva);
        fn_wm_cached_data_upd = eu4::RVA_Fn_CtryCachedDataUpd
            ? reinterpret_cast<FnCtryCachedDataUpd>(eu4_base + eu4::RVA_Fn_CtryCachedDataUpd)
            : nullptr;
        fn_wm_get_static_mods = reinterpret_cast<FnGetStaticModsWm>(eu4_base + eu4::RVA_Fn_GetStaticMods);

        const uint8_t* fsite = reinterpret_cast<const uint8_t*>(eu4_base + eu4::RVA_CtryDailyUpd_FlushSite);
        if (fsite[0] == 0x41u && fsite[1] == 0x80u && fsite[2] == 0xBEu && fsite[7] == 0x00u) {
            void* stub = EmitM1DailyFlushStub(eu4_base);
            if (stub) {
                perf_hook::PatchTransaction txn(false);
                const bool h_flush = perf_hook::InstallRawNear5Jump(
                    "M1_DailyTradFlush", eu4_base + eu4::RVA_CtryDailyUpd_FlushSite, fsite, 8u, stub);
                const bool h_army = h_flush && InstallHookSpec(
                    eu4::kHookSetArmyTradition, &Hook_SetTraditionImpl<true>, &g_orig_wm_set_army_trad);
                const bool h_navy = h_army && InstallHookSpec(
                    eu4::kHookSetNavyTradition, &Hook_SetTraditionImpl<false>, &g_orig_wm_set_navy_trad);
                g_wm_m1_installed = (h_flush && h_army && h_navy);
                if (g_wm_m1_installed) txn.Commit();
            }
        }
    }

    // M5.4a: CRelation::HasAlliance (+0x0A6ADE0) — LTCG-safe W^X micro-stub (preserves R10/R11/XMM!)
    if (eu4::kHookRelHasAlliance.rva && eu4::kHookRelHasAlliance.near_len >= 5u) {
        void* stub = EmitRelHasAllianceStub();
        if (stub) {
            g_wm_alliance_installed = InstallHookSpec(
                eu4::kHookRelHasAlliance,
                reinterpret_cast<FnRelHasAlliance>(stub),
                &g_orig_wm_rel_alliance);
        }
    }

    // M5.4b: CDiplomacyManager::MonAgreements (+0x028AB40)
    if (eu4::kHookDiploMonAgreements.rva && eu4::kHookDiploMonAgreements.near_len >= 5u) {
        g_wm_diplo_mon_installed = InstallHookSpec(
            eu4::kHookDiploMonAgreements, &Hook_DiploMonAgreements, &g_orig_wm_diplo_mon);
    }

    // M5.3c: CGovernment::HasReform (+0x07B1A80)
    if (eu4::kHookGovAttr7B1A80.rva && eu4::kHookGovAttr7B1A80.near_len >= 5u) {
        g_wm_gov_attr_installed = InstallHookSpec(
            eu4::kHookGovAttr7B1A80, &Hook_GovHasAttr7B1A80, &g_orig_wm_gov_attr);
    }

    if (g_cfg.log_path[0]) {
        char buf[260];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [TradDiplo] TradHerd=%s HasAlliance=%s DiploMon=%s GovAttr7B=%s",
                  g_wm_m1_installed ? "OK" : "OFF",
                  g_wm_alliance_installed ? "OK" : "OFF",
                  g_wm_diplo_mon_installed ? "OK" : "OFF",
                  g_wm_gov_attr_installed ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownTraditionDiploHooks(bool) {
    g_wm_m1_installed        = false;
    g_wm_alliance_installed  = false;
    g_wm_diplo_mon_installed = false;
    g_wm_gov_attr_installed  = false;
}
