// Optimization Hooks (0-RVA, 100% bit-exact, 0-LSB OOS, Ironman/MP safe):
//   K4:  CCountry::GetMonthlyPowerUpkeep (0-RVA) — bypass dead 1,400-relation tooltip loop when tooltip==nullptr && type==1
//   K5a: CCountry::UpdateTotalDevelopment (0-RVA) — fuse 5 owned-province passes into 1 single pass
//   K5b: Sub_93F2A0 (0-RVA) — hoist g_ModDefTable check + inline FastProvDev
//   K6:  CCountry::UpdatePowerProjection (0-RVA) — 10-field O(1) no-op guard (+ restore ctry[0x2294] = 0)

using FnGetMonthlyPowerUpkeep  = int32_t(__fastcall*)(void* ctry, int32_t power_type, void* tooltip);
using FnPowerUpkeepBase        = int32_t(__fastcall*)(void* ctry_plus_140, int32_t power_type, uint8_t flag3, void* tooltip);
using FnGetMaxFreeDipLeaders   = int32_t(__fastcall*)(void* ctry, void* tooltip);
using FnCModHasMod             = uint8_t(__fastcall*)(void* cmod, int32_t mod_id);
using FnCtryGetCachedModsWk    = uint8_t*(__fastcall*)(void* ctry_plus_28c0);

using FnUpdateTotalDev         = void(__fastcall*)(void* ctry, uint8_t skip_subj);
using FnUpdTotDevCheck         = uint8_t(__fastcall*)(void* gs, uint8_t flag);
using FnCalcTotalDev           = int32_t*(__fastcall*)(void* ctry, int32_t* out, uint8_t ignore_aut, uint8_t inc_subj, const int32_t* cap_ptr, uint64_t req_ov_tag);
using FnUpdTotDevE2C           = int32_t*(__fastcall*)(void* ctry, int32_t* out);
using FnUpdTotDevE34           = int32_t*(__fastcall*)(void* ctry, int32_t* out, void* cmod, int32_t a4, int32_t a5, uint8_t a6);
using FnRkDevMod93F2A0         = void(__fastcall*)(void* cached_plus_28c0);
using FnUpdatePowerProjection  = void(__fastcall*)(void* ctry);

FnGetMonthlyPowerUpkeep g_orig_wk_power_upkeep    = nullptr;
FnPowerUpkeepBase       fn_wk_power_upkeep_base   = nullptr;
FnGetMaxFreeDipLeaders  fn_wk_max_free_dip_ldr    = nullptr;
FnCModHasMod            fn_wk_cmod_has_mod        = nullptr;
FnCtryGetCachedModsWk   fn_wk_get_cached_mods     = nullptr;
const int32_t*          g_wk_leader_upkeep_cost   = nullptr;

FnUpdateTotalDev        g_orig_wk_upd_tot_dev     = nullptr;
FnUpdTotDevCheck        fn_wk_upd_tot_dev_chk     = nullptr;
FnCalcTotalDev          fn_wk_calc_tot_dev        = nullptr;
const int32_t*          g_wk_dev_cap_val          = nullptr;
FnUpdTotDevE2C          fn_wk_upd_tot_dev_e2c     = nullptr;
FnUpdTotDevE34          fn_wk_upd_tot_dev_e34     = nullptr;
const int32_t*          g_wk_e34_min              = nullptr;
const int32_t*          g_wk_e34_max              = nullptr;

FnRkDevMod93F2A0        g_orig_wk_rk_dev_mod      = nullptr;
const uintptr_t*        g_wk_mod_def_table_ptr    = nullptr;

FnUpdatePowerProjection g_orig_wk_upd_pp          = nullptr;

bool g_wk_upkeep_installed  = false;
bool g_wk_totdev_installed  = false;
bool g_wk_rk93f2_installed  = false;
bool g_wk_pp_installed      = false;

alignas(64) std::atomic<uint64_t> g_wk_upkeep_skip{0};
alignas(64) std::atomic<uint64_t> g_wk_pp_skip{0};
alignas(64) std::atomic<uint64_t> g_wk_rk_fused{0};
alignas(64) std::atomic<uint64_t> g_wk_mismatches{0};

// Shared 0-LSB tribal capital bonus sum helper (exact match to 0xA0D6B0/0xA0DFF0/0xA0DB50)
__forceinline int32_t ComputeTribalCapDevBonusSum(const uint8_t* ctry) noexcept {
    const auto* tribal = *reinterpret_cast<const uint8_t* const*>(ctry + 0x9A78u);
    if (!tribal) return 0;
    const int32_t bt = (*reinterpret_cast<const int32_t*>(tribal + 0x1Cu) / 1000) * 1000;
    const int32_t bp = (*reinterpret_cast<const int32_t*>(tribal + 0x20u) / 1000) * 1000;
    const int32_t bm = (*reinterpret_cast<const int32_t*>(tribal + 0x24u) / 1000) * 1000;
    return bt + bp + bm;
}

// Exact 0-LSB autonomy scaling verified from Sub_338DD0 (0x338F31..0x338FCB).
__forceinline int32_t ScaleDevByAutonomyExact(int32_t dev, const uint8_t* prov) noexcept {
    const int32_t lo  = *reinterpret_cast<const int32_t*>(prov + 0x2DF0u);
    const int32_t raw = *reinterpret_cast<const int32_t*>(prov + 0x428u);
    const int32_t hi  = *reinterpret_cast<const int32_t*>(prov + 0x2DF4u);
    int32_t aut = (raw > lo) ? raw : lo;
    if (aut > hi) aut = hi;
    const int32_t aut_div = static_cast<int32_t>((static_cast<int64_t>(aut) * 1000LL) / 100000LL);
    return static_cast<int32_t>((static_cast<int64_t>(dev) * static_cast<int64_t>(1000 - aut_div)) / 1000LL);
}

// ============================================================================
// K4: CCountry::GetMonthlyPowerUpkeep (0-RVA)
// ============================================================================
__declspec(noinline) int32_t Hook_GetMonthlyPowerUpkeep_Verify(
    void* ctry, int32_t power_type, int32_t fast_res) {
    const int32_t orig_res = g_orig_wk_power_upkeep(ctry, power_type, nullptr);
    if (orig_res != fast_res) {
        LogSimVerifyMismatch(g_wk_mismatches, 1u,
            "WK4_PowerUpkeep type=%d fast=%d orig=%d", power_type, fast_res, orig_res);
    }
    return orig_res;
}

int32_t __fastcall Hook_GetMonthlyPowerUpkeep(void* ctry, int32_t power_type, void* tooltip) {
    if (tooltip != nullptr || power_type != 1 || !ctry) {
        return g_orig_wk_power_upkeep(ctry, power_type, tooltip);
    }
    auto* cb = reinterpret_cast<uint8_t*>(ctry);

    // 1. Base power upkeep from CCountry+0x140 (exact match to 0x384A96..0x384AAB).
    int32_t total = fn_wk_power_upkeep_base(cb + 0x140u, 1, 0u, nullptr);

    // 2. Keep cached mods lazy-init side effect (costs ~1 ns with K1).
    (void)fn_wk_get_cached_mods(cb + 0x28C0u);

    // 3. Diplomatic relations over cap (0x384B5A..0x384BFA, bypassing dead 1,400-relation tooltip loop!).
    const int32_t rel_over = *reinterpret_cast<const int32_t*>(cb + 0x98C4u) -
                             *reinterpret_cast<const int32_t*>(cb + 0x98C8u);
    if (rel_over > 0) total += rel_over;

    // 4. DIP leader upkeep (0x3852D6..0x3853D4).
    const int32_t max_free = fn_wk_max_free_dip_ldr(ctry, nullptr);
    int32_t ldr_cnt = 0;
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu) : 0;

    const auto* node = *reinterpret_cast<const uint8_t* const*>(cb + 0x1468u);
    while (node) {
        const auto* ldr = *reinterpret_cast<const uint8_t* const*>(node);
        if (ldr &&
            *reinterpret_cast<const int32_t*>(ldr + 0x78u) == 0 &&
            *reinterpret_cast<const int32_t*>(ldr + 0x7Cu) == 0) {
            const int32_t t = *reinterpret_cast<const int32_t*>(ldr + 0x40u);
            if (t != 0 && t != 2) {
                bool exempt = false;
                const uint64_t ltag = *reinterpret_cast<const uint64_t*>(ldr + 0x70u);
                const int16_t lcid = static_cast<int16_t>(ltag >> 32);
                if (carr && lcid >= 0 && lcid < ccnt && carr[lcid]) {
                    uint8_t* lcm = fn_wk_get_cached_mods(reinterpret_cast<uint8_t*>(carr[lcid]) + 0x28C0u);
                    if (fn_wk_cmod_has_mod(lcm + 8u, 0xDD) != 0u && t == 3) {
                        const auto* unit = *reinterpret_cast<const uint8_t* const*>(ldr + 0x58u);
                        void* sub = unit ? *reinterpret_cast<void* const*>(unit + 0x1F8u) : nullptr;
                        if (sub) {
                            using FnGetSubType = int32_t(__fastcall*)(void*);
                            auto* vt = *reinterpret_cast<void* const* const*>(sub);
                            const int32_t sv = reinterpret_cast<FnGetSubType>(vt[0x50 / 8])(sub);
                            if (sv == 5 || sv == 11 || sv == 12) exempt = true;
                        }
                    }
                }
                if (!exempt) ++ldr_cnt;
            }
        }
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x10u);
    }
    const int32_t extra = ldr_cnt - max_free;
    if (extra > 0) {
        total += extra * (*g_wk_leader_upkeep_cost);
    }

    if (g_cfg.log_bench) SC_HOT_INC(g_wk_upkeep_skip);
    if (g_cfg.verify_mode) {
        return Hook_GetMonthlyPowerUpkeep_Verify(ctry, power_type, total);
    }
    return total;
}

// ============================================================================
// K5a: CCountry::UpdateTotalDevelopment (0-RVA single-pass owned-province fusion)
// ============================================================================
__declspec(noinline) void Hook_UpdateTotalDev_Verify(
    void* ctry, uint8_t skip_subj, int32_t e1c, int32_t e20, int32_t e24, int32_t e28, int32_t e2c, int32_t e30, int32_t e34) {
    g_orig_wk_upd_tot_dev(ctry, skip_subj);
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    const int32_t oe1c = *reinterpret_cast<const int32_t*>(cb + 0xE1Cu);
    const int32_t oe20 = *reinterpret_cast<const int32_t*>(cb + 0xE20u);
    const int32_t oe24 = *reinterpret_cast<const int32_t*>(cb + 0xE24u);
    const int32_t oe28 = *reinterpret_cast<const int32_t*>(cb + 0xE28u);
    const int32_t oe2c = *reinterpret_cast<const int32_t*>(cb + 0xE2Cu);
    const int32_t oe30 = *reinterpret_cast<const int32_t*>(cb + 0xE30u);
    const int32_t oe34 = *reinterpret_cast<const int32_t*>(cb + 0xE34u);
    if (e1c != oe1c || e20 != oe20 || e24 != oe24 || (!skip_subj && e28 != oe28) ||
        e2c != oe2c || e30 != oe30 || e34 != oe34) {
        LogSimVerifyMismatch(g_wk_mismatches, 1u,
            "WK5a_UpdTotDev fast=(%d,%d,%d,%d,%d,%d,%d) orig=(%d,%d,%d,%d,%d,%d,%d)",
            e1c, e20, e24, e28, e2c, e30, e34,
            oe1c, oe20, oe24, oe28, oe2c, oe30, oe34);
    }
}

void __fastcall Hook_UpdateTotalDev(void* ctry, uint8_t skip_subj) {
    if (!ctry) {
        g_orig_wk_upd_tot_dev(ctry, skip_subj);
        return;
    }
    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_wk_upd_tot_dev(ctry, skip_subj);
        return;
    }
    if (fn_wk_upd_tot_dev_chk(reinterpret_cast<void*>(gs), 1u) == 0u) {
        return;
    }
    const uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    if (!prov_base) {
        g_orig_wk_upd_tot_dev(ctry, skip_subj);
        return;
    }

    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    const auto* pids = *reinterpret_cast<const int32_t* const*>(cb + 0x1338u);
    const int32_t pcnt = *reinterpret_cast<const int32_t*>(cb + 0x1344u);
    if (pcnt < 0 || (pcnt > 0 && !pids)) {
        g_orig_wk_upd_tot_dev(ctry, skip_subj);
        return;
    }

    const int32_t cap_pid    = *reinterpret_cast<const int32_t*>(cb + 0x14B8u);
    const int32_t tribal_sum = ComputeTribalCapDevBonusSum(cb);
    const int32_t dev_cap    = *g_wk_dev_cap_val;

    int32_t raw_sum   = 0;
    int32_t aut_sum   = 0;
    int32_t cap_sum   = 0;
    int32_t state_sum = 0;

    for (int32_t i = 0; i < pcnt; ++i) {
        const int32_t pid = pids[i];
        const auto* prov = reinterpret_cast<const uint8_t*>(
            prov_base + static_cast<int64_t>(pid) * static_cast<int64_t>(eu4::OFF_Province_Stride));
        int32_t dev = *reinterpret_cast<const int32_t*>(prov + 0x3E4u) +
                      *reinterpret_cast<const int32_t*>(prov + 0x3E8u) +
                      *reinterpret_cast<const int32_t*>(prov + 0x3E0u);
        if (tribal_sum != 0 && *reinterpret_cast<const int32_t*>(prov + 0x20u) == cap_pid) {
            dev += tribal_sum;
        }
        raw_sum += dev;
        aut_sum += ScaleDevByAutonomyExact(dev, prov);
        int32_t cdev = dev;
        if (dev_cap > 0 && cdev > dev_cap) cdev = dev_cap;
        cap_sum += cdev;
        if ((prov[0x95Au] & 1u) != 0u) {
            state_sum += dev;
        }
    }

    int32_t subj_sum = aut_sum;
    if (skip_subj == 0u) {
        const auto* sbeg = *reinterpret_cast<const uint64_t* const*>(cb + 0x1A18u);
        const auto* send = *reinterpret_cast<const uint64_t* const*>(cb + 0x1A20u);
        if (sbeg && send > sbeg) {
            const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
            const auto* carr = cm ? *reinterpret_cast<const uintptr_t* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
            const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0Cu) : 0;
            const uint64_t my_tag = *reinterpret_cast<const uint64_t*>(cb + 0x20u);
            const int32_t my_cid = static_cast<int32_t>(static_cast<int16_t>(my_tag >> 32));
            const int32_t neg1000 = -1000;
            for (const uint64_t* sp = sbeg; sp < send; ++sp) {
                const int16_t scid = static_cast<int16_t>((*sp) >> 32);
                if (!carr || scid < 0 || scid >= ccnt || !carr[scid]) continue;
                auto* sub = reinterpret_cast<uint8_t*>(carr[scid]);
                const auto* rel_base = *reinterpret_cast<const uint8_t* const*>(sub + 0x1510u);
                if (!rel_base || my_cid < 0) continue;
                const uint8_t* rel = rel_base + static_cast<int64_t>(my_cid) * 0x48;
                const auto* dip_mgr = *reinterpret_cast<const uint8_t* const*>(rel);
                if (!dip_mgr) continue;
                const int32_t other_cid = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(rel + 0x10u)) >> 32));
                const auto* ent_beg = *reinterpret_cast<const uint8_t* const*>(dip_mgr + 0x128u);
                const int32_t ent_cnt = *reinterpret_cast<const int32_t*>(dip_mgr + 0x134u);
                const uint8_t* srel = nullptr;
                for (int32_t k = 0; k < ent_cnt; ++k) {
                    const uint8_t* ep = ent_beg + static_cast<int64_t>(k) * 0x10;
                    if (*reinterpret_cast<const int32_t*>(ep) == other_cid) {
                        srel = *reinterpret_cast<const uint8_t* const*>(ep + 8u);
                        break;
                    }
                }
                if (!srel) continue;
                const auto* stype = *reinterpret_cast<const uint8_t* const*>(srel + 0x40u);
                if (!stype || stype[0x149u] == 0u) continue;
                int32_t sv = 0;
                subj_sum += *fn_wk_calc_tot_dev(sub, &sv, 0u, 1u, &neg1000, my_tag);
            }
        }
    }

    // If any sum is negative, delegate to vanilla so negative-dev warning logs match 100%.
    if (raw_sum < 0 || aut_sum < 0 || cap_sum < 0 || (skip_subj == 0u && subj_sum < 0)) {
        g_orig_wk_upd_tot_dev(ctry, skip_subj);
        return;
    }

    *reinterpret_cast<int32_t*>(cb + 0xE20u) = aut_sum;
    *reinterpret_cast<int32_t*>(cb + 0xE1Cu) = raw_sum;
    if (skip_subj == 0u) {
        *reinterpret_cast<int32_t*>(cb + 0xE28u) = subj_sum;
    }
    *reinterpret_cast<int32_t*>(cb + 0xE24u) = cap_sum;
    *reinterpret_cast<int32_t*>(cb + 0xE30u) = state_sum;

    int32_t tmp_e2c = 0;
    const int32_t e2c = *fn_wk_upd_tot_dev_e2c(ctry, &tmp_e2c);
    *reinterpret_cast<int32_t*>(cb + 0xE2Cu) = e2c;

    uint8_t* cm_ptr = fn_wk_get_cached_mods(cb + 0x28C0u);
    int32_t tmp_e34 = 0;
    int32_t e34 = *fn_wk_upd_tot_dev_e34(ctry, &tmp_e34, cm_ptr + 8u, 0, 0, 0u);
    const int32_t lo_e34 = *g_wk_e34_min;
    const int32_t hi_e34 = *g_wk_e34_max;
    if (e34 < lo_e34) e34 = lo_e34;
    else if (e34 > hi_e34) e34 = hi_e34;
    *reinterpret_cast<int32_t*>(cb + 0xE34u) = e34;

    if (g_cfg.log_bench) SC_HOT_INC(g_wk_rk_fused);
    if (g_cfg.verify_mode) {
        Hook_UpdateTotalDev_Verify(ctry, skip_subj, raw_sum, aut_sum, cap_sum, subj_sum, e2c, state_sum, e34);
    }
}

// ============================================================================
// K5b: Sub_93F2A0 (0-RVA hoisted g_ModDefTable check + inline FastProvDev)
// ============================================================================
__declspec(noinline) void Hook_RkDevMod93F2A0_Verify(void* cached, int32_t v6c, int32_t v70) {
    g_orig_wk_rk_dev_mod(cached);
    const auto* cb = reinterpret_cast<const uint8_t*>(cached);
    const int32_t o6c = *reinterpret_cast<const int32_t*>(cb + 0x706Cu);
    const int32_t o70 = *reinterpret_cast<const int32_t*>(cb + 0x7070u);
    if (v6c != o6c || v70 != o70) {
        LogSimVerifyMismatch(g_wk_mismatches, 1u,
            "WK5b_RkDevMod93F2A0 fast=(%d,%d) orig=(%d,%d)", v6c, v70, o6c, o70);
    }
}

void __fastcall Hook_RkDevMod93F2A0(void* cached) {
    if (!cached || !g_wk_mod_def_table_ptr) {
        g_orig_wk_rk_dev_mod(cached);
        return;
    }
    auto* cb = reinterpret_cast<uint8_t*>(cached);
    *reinterpret_cast<uint64_t*>(cb + 0x706Cu) = 0ULL;

    const auto* ctry = *reinterpret_cast<const uint8_t* const*>(cb);
    if (!ctry) return;
    const auto* pids = *reinterpret_cast<const int32_t* const*>(ctry + 0x1338u);
    const int32_t pcnt = *reinterpret_cast<const int32_t*>(ctry + 0x1344u);
    if (pcnt <= 0 || !pids) return;

    const uintptr_t mdt = *g_wk_mod_def_table_ptr;
    if (!mdt) {
        g_orig_wk_rk_dev_mod(cached);
        return;
    }
    const auto* mdtb = reinterpret_cast<const uint8_t*>(mdt);

    // Hoist global mod 0x1D1 flag check ONCE outside owned-province loop!
    void* clamp_1d1 = *reinterpret_cast<void* const*>(mdtb + 0xAEA0u);
    uint32_t id_1d1 = *reinterpret_cast<const uint32_t*>(mdtb + 0xAEB4u);
    if (clamp_1d1) {
        using FnGetId = uint32_t(__fastcall*)(void*);
        auto* vt = *reinterpret_cast<void* const* const*>(clamp_1d1);
        id_1d1 = reinterpret_cast<FnGetId>(vt[0x10 / 8])(clamp_1d1);
    }
    if (((mdtb + static_cast<size_t>(id_1d1) * 96u)[0x5Cu] & 0x40u) == 0u) {
        if (g_cfg.log_bench) SC_HOT_INC(g_wk_rk_fused);
        if (g_cfg.verify_mode) Hook_RkDevMod93F2A0_Verify(cached, 0, 0);
        return;
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t prov_base = gs ? *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces) : 0u;
    if (!prov_base) {
        g_orig_wk_rk_dev_mod(cached);
        return;
    }

    void* clamp_1d3 = *reinterpret_cast<void* const*>(mdtb + 0xAF60u);
    const int32_t cap_pid = *reinterpret_cast<const int32_t*>(ctry + 0x14B8u);
    const int32_t tribal_sum = ComputeTribalCapDevBonusSum(ctry);
    using FnClamp = void(__fastcall*)(void*, int32_t*, void*, int32_t*);

    int32_t sum_6c = 0;
    int32_t sum_70 = 0;

    for (int32_t i = 0; i < pcnt; ++i) {
        const auto* prov = reinterpret_cast<const uint8_t*>(
            prov_base + static_cast<int64_t>(pids[i]) * static_cast<int64_t>(eu4::OFF_Province_Stride));
        const uint8_t* cmod = prov + 0x998u;
        int32_t v1 = 0;
        if (cmod[0x10u] != 0u) {
            const auto* flat = *reinterpret_cast<const uint8_t* const*>(cmod + 0x58u);
            v1 = *reinterpret_cast<const int32_t*>(flat + 0xE8Cu);
        } else {
            const int32_t mcnt = *reinterpret_cast<const int32_t*>(cmod + 0x64u);
            const auto* pairs = *reinterpret_cast<const int32_t* const*>(cmod + 0x58u);
            for (int32_t k = 0; k < mcnt; ++k) {
                if (pairs[k * 2] == 0x1D1) { v1 = pairs[k * 2 + 1]; break; }
            }
        }
        if (clamp_1d1) {
            int32_t in_v = v1, out_v = v1;
            auto* vt = *reinterpret_cast<void* const* const*>(clamp_1d1);
            reinterpret_cast<FnClamp>(vt[0x08 / 8])(clamp_1d1, &out_v, const_cast<uint8_t*>(cmod), &in_v);
            v1 = out_v;
        }
        if (v1 != 0) {
            int32_t dev = *reinterpret_cast<const int32_t*>(prov + 0x3E4u) +
                          *reinterpret_cast<const int32_t*>(prov + 0x3E8u) +
                          *reinterpret_cast<const int32_t*>(prov + 0x3E0u);
            if (tribal_sum != 0 && *reinterpret_cast<const int32_t*>(prov + 0x20u) == cap_pid) {
                dev += tribal_sum;
            }
            sum_6c += dev;

            int32_t v3 = 0;
            if (cmod[0x10u] != 0u) {
                const auto* flat = *reinterpret_cast<const uint8_t* const*>(cmod + 0x58u);
                v3 = *reinterpret_cast<const int32_t*>(flat + 0xE9Cu);
            } else {
                const int32_t mcnt = *reinterpret_cast<const int32_t*>(cmod + 0x64u);
                const auto* pairs = *reinterpret_cast<const int32_t* const*>(cmod + 0x58u);
                for (int32_t k = 0; k < mcnt; ++k) {
                    if (pairs[k * 2] == 0x1D3) { v3 = pairs[k * 2 + 1]; break; }
                }
            }
            if (clamp_1d3) {
                int32_t in_v = v3, out_v = v3;
                auto* vt = *reinterpret_cast<void* const* const*>(clamp_1d3);
                reinterpret_cast<FnClamp>(vt[0x08 / 8])(clamp_1d3, &out_v, const_cast<uint8_t*>(cmod), &in_v);
                v3 = out_v;
            }
            sum_70 += v3;
        }
    }

    *reinterpret_cast<int32_t*>(cb + 0x706Cu) = sum_6c;
    *reinterpret_cast<int32_t*>(cb + 0x7070u) = sum_70;
    if (g_cfg.log_bench) SC_HOT_INC(g_wk_rk_fused);
    if (g_cfg.verify_mode) {
        Hook_RkDevMod93F2A0_Verify(cached, sum_6c, sum_70);
    }
}

// ============================================================================
// K6: CCountry::UpdatePowerProjection (0-RVA 10-field O(1) no-op guard)
// ============================================================================
__declspec(noinline) void Hook_UpdatePowerProjection_Verify(void* ctry) {
    const auto* cb = reinterpret_cast<const uint8_t*>(ctry);
    g_orig_wk_upd_pp(ctry);
    if (*reinterpret_cast<const int32_t*>(cb + 0x227Cu) != 0 ||
        *reinterpret_cast<const void* const*>(cb + 0x2280u) != nullptr ||
        cb[0x2294u] != 0u) {
        LogSimVerifyMismatch(g_wk_mismatches, 1u,
            "WK6_UpdatePP_Guard pp=%d list=%p flag=%u",
            *reinterpret_cast<const int32_t*>(cb + 0x227Cu),
            *reinterpret_cast<const void* const*>(cb + 0x2280u),
            static_cast<unsigned>(cb[0x2294u]));
    }
}

void __fastcall Hook_UpdatePowerProjection(void* ctry) {
    if (!ctry) {
        g_orig_wk_upd_pp(ctry);
        return;
    }
    auto* cb = reinterpret_cast<uint8_t*>(ctry);
    // Mathematically proven 10-field no-op guard (eu4.exe 0x3D00C0..0x3D1754):
    if (((*reinterpret_cast<const uint64_t*>(cb + 0x18F0u)) >> 56) == 0ULL &&
        *reinterpret_cast<const int32_t*>(cb + 0x2258u) == 0 &&
        *reinterpret_cast<const int32_t*>(cb + 0x6A8u) <= 0 &&
        *reinterpret_cast<const void* const*>(cb + 0x2218u) == *reinterpret_cast<const void* const*>(cb + 0x2220u) &&
        *reinterpret_cast<const void* const*>(cb + 0x19B8u) == nullptr &&
        *reinterpret_cast<const void* const*>(cb + 0x2280u) == nullptr &&
        *reinterpret_cast<const void* const*>(cb + 0x22A0u) == nullptr &&
        *reinterpret_cast<const void* const*>(cb + 0x2248u) == nullptr &&
        *reinterpret_cast<const int32_t*>(cb + 0x28u) <= 0 &&
        *reinterpret_cast<const int32_t*>(cb + 0x227Cu) == 0) {
        if (cb[0x2294u] != 0u) cb[0x2294u] = 0u;
        if (g_cfg.log_bench) SC_HOT_INC(g_wk_pp_skip);
        if (g_cfg.verify_mode) {
            Hook_UpdatePowerProjection_Verify(ctry);
        }
        return;
    }
    g_orig_wk_upd_pp(ctry);
}

void InitWaveKHooks(uintptr_t eu4_base) {
    if (!eu4_base) return;

    // K4: GetMonthlyPowerUpkeep
    if (eu4::kHookGetMonthlyPowerUpkeep.rva && eu4::kHookGetMonthlyPowerUpkeep.near_len >= 5u &&
        eu4::RVA_Fn_PowerUpkeepBase && eu4::RVA_Fn_GetMaxFreeDipLeaders &&
        eu4::RVA_Fn_CModHasMod && eu4::RVA_g_LeaderUpkeepCost && eu4::kHookCtryGetCachedMods.rva) {
        fn_wk_power_upkeep_base = reinterpret_cast<FnPowerUpkeepBase>(eu4_base + eu4::RVA_Fn_PowerUpkeepBase);
        fn_wk_max_free_dip_ldr  = reinterpret_cast<FnGetMaxFreeDipLeaders>(eu4_base + eu4::RVA_Fn_GetMaxFreeDipLeaders);
        fn_wk_cmod_has_mod      = reinterpret_cast<FnCModHasMod>(eu4_base + eu4::RVA_Fn_CModHasMod);
        fn_wk_get_cached_mods   = reinterpret_cast<FnCtryGetCachedModsWk>(eu4_base + eu4::kHookCtryGetCachedMods.rva);
        g_wk_leader_upkeep_cost = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_LeaderUpkeepCost);
        g_wk_upkeep_installed   = InstallHookSpec(eu4::kHookGetMonthlyPowerUpkeep, &Hook_GetMonthlyPowerUpkeep, &g_orig_wk_power_upkeep);
    }

    // K5a: UpdateTotalDevelopment
    if (eu4::kHookUpdateTotalDev.rva && eu4::kHookUpdateTotalDev.near_len >= 5u &&
        eu4::RVA_Fn_UpdTotDev_Check && eu4::RVA_Fn_CalcTotalDev && eu4::RVA_g_DevCapVal &&
        eu4::RVA_Fn_UpdTotDev_E2C && eu4::RVA_Fn_UpdTotDev_E34 && eu4::RVA_g_E34Min && eu4::RVA_g_E34Max &&
        eu4::kHookCtryGetCachedMods.rva) {
        fn_wk_upd_tot_dev_chk = reinterpret_cast<FnUpdTotDevCheck>(eu4_base + eu4::RVA_Fn_UpdTotDev_Check);
        fn_wk_calc_tot_dev    = reinterpret_cast<FnCalcTotalDev>(eu4_base + eu4::RVA_Fn_CalcTotalDev);
        g_wk_dev_cap_val      = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_DevCapVal);
        fn_wk_upd_tot_dev_e2c = reinterpret_cast<FnUpdTotDevE2C>(eu4_base + eu4::RVA_Fn_UpdTotDev_E2C);
        fn_wk_upd_tot_dev_e34 = reinterpret_cast<FnUpdTotDevE34>(eu4_base + eu4::RVA_Fn_UpdTotDev_E34);
        g_wk_e34_min          = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_E34Min);
        g_wk_e34_max          = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_E34Max);
        if (!fn_wk_get_cached_mods) {
            fn_wk_get_cached_mods = reinterpret_cast<FnCtryGetCachedModsWk>(eu4_base + eu4::kHookCtryGetCachedMods.rva);
        }
        g_wk_totdev_installed = InstallHookSpec(eu4::kHookUpdateTotalDev, &Hook_UpdateTotalDev, &g_orig_wk_upd_tot_dev);
    }

    // K5b: Sub_93F2A0
    if (eu4::kHookRkDevMod93F2A0.rva && eu4::kHookRkDevMod93F2A0.near_len >= 5u && eu4::RVA_g_ModDefTable) {
        g_wk_mod_def_table_ptr = reinterpret_cast<const uintptr_t*>(eu4_base + eu4::RVA_g_ModDefTable);
        g_wk_rk93f2_installed  = InstallHookSpec(eu4::kHookRkDevMod93F2A0, &Hook_RkDevMod93F2A0, &g_orig_wk_rk_dev_mod);
    }

    // K6: UpdatePowerProjection
    if (eu4::kHookUpdatePowerProjection.rva && eu4::kHookUpdatePowerProjection.near_len >= 5u) {
        g_wk_pp_installed = InstallHookSpec(eu4::kHookUpdatePowerProjection, &Hook_UpdatePowerProjection, &g_orig_wk_upd_pp);
    }

    if (g_cfg.log_path[0]) {
        char buf[256];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [CtryEcon] Upkeep=%s, UpdTotDev=%s, Rk93F2=%s, UpdPP=%s",
            g_wk_upkeep_installed ? "OK" : "OFF",
            g_wk_totdev_installed ? "OK" : "OFF",
            g_wk_rk93f2_installed ? "OK" : "OFF",
            g_wk_pp_installed     ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownWaveKHooks(bool /*process_terminating*/) {
    g_wk_upkeep_installed = false;
    g_wk_totdev_installed = false;
    g_wk_rk93f2_installed = false;
    g_wk_pp_installed     = false;
}
