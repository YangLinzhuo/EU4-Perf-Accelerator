// EU4 AI Foreign Minister & War Native Hooks (0-RVA, 100% bit-exact, 0-LSB OOS, Ironman/MP safe):
//   1. CCountry::CalcLibertyDesire — non-subject instant early-out + 1D SeqlockRing cache
//   2. CAIForeignMinister::AddOrUpdateActionScore — O(K) -> O(1) thread-local hash index
//   3. CWar::CalcWarScore — AI_FM read-only SeqlockRing cache

using FnCalcLibertyDesire = int32_t*(__fastcall*)(
    const void* subject, int32_t* out_ld, const void* mods, void* tooltip, int32_t indent, uint8_t flag6);
using FnAiFmAddAction = void(__fastcall*)(
    void* this_fm, uint64_t actor_tag, uint64_t target_tag, uint64_t third_tag,
    int32_t action_type, const int32_t* score_ptr, uint64_t arg7_unused, const int32_t* extra_ptr);
using FnAiFmIsOngoing = uint8_t(__fastcall*)(const void* action_ptr);
using FnWarCalcWarScore = int32_t(__fastcall*)(
    const void* war, uint64_t tag1, uint64_t tag2, void* tooltip, uint8_t flag5);

FnCalcLibertyDesire g_orig_wg_calc_ld    = nullptr;
FnAiFmAddAction     g_orig_wg_add_action = nullptr;
FnAiFmIsOngoing     fn_wg_is_ongoing     = nullptr;
const int32_t*      g_wg_min_act_score   = nullptr;
FnWarCalcWarScore   g_orig_wg_warscore   = nullptr;

bool g_wg_ld_installed  = false;
bool g_wg_act_installed = false;
bool g_wg_ws_installed  = false;

alignas(64) std::atomic<uint64_t> g_wg_ld_calls{0};
std::atomic<uint64_t> g_wg_ld_nonsubj{0};
std::atomic<uint64_t> g_wg_ld_hits{0};
alignas(64) std::atomic<uint64_t> g_wg_act_calls{0};
std::atomic<uint64_t> g_wg_act_o1{0};
alignas(64) std::atomic<uint64_t> g_wg_ws_calls{0};
std::atomic<uint64_t> g_wg_ws_hits{0};
alignas(64) std::atomic<uint64_t> g_wg_mismatches{0};

thread_local int tl_wg_verifying = 0;

// G1: Direct-indexed 1D SeqlockRing (8192 slots = 4096 countries x 2 flag6 states, 0 hash collisions)
struct WgLdKey {
    uint64_t oep_ses      = 0;
    uint64_t overlord_tag = 0;
    uint32_t mep          = 0;
    uint32_t cmg          = 0;
    uint32_t tep          = 0;
    uint32_t cid_flag     = 0;
    bool operator==(const WgLdKey&) const = default;
};
constexpr uint32_t kWgLdSlots = 8192u;
using WgLdCache = eng::algo::SeqlockRing<WgLdKey, int32_t, kWgLdSlots, 64>;
static_assert(sizeof(WgLdCache::Slot) == 64, "WgLdCache::Slot must fit in one 64B cache line");
WgLdCache* g_wg_ld_cache = nullptr;

// G3: CWar::CalcWarScore SeqlockRing (4096 slots x 64B = 256 KB)
struct WgWarScoreKey {
    uintptr_t war_ptr   = 0;
    uint64_t  tags_pack = 0;
    uint64_t  oep_ses   = 0;
    uint32_t  mep       = 0;
    uint32_t  tep       = 0;
    bool operator==(const WgWarScoreKey&) const = default;
};
struct WgWarScoreHash {
    static uint32_t Hash(const WgWarScoreKey& k) noexcept {
        return eng::algo::SplitMix64Hasher::Hash(
            static_cast<uint64_t>(k.war_ptr) ^ (k.tags_pack * 0x9E3779B97F4A7C15ULL));
    }
};
constexpr uint32_t kWgWsSlots = 4096u;
using WgWarScoreCache = eng::algo::SeqlockRing<WgWarScoreKey, int32_t, kWgWsSlots, 64, WgWarScoreHash>;
static_assert(sizeof(WgWarScoreCache::Slot) == 64, "WgWarScoreCache::Slot must fit in one 64B cache line");
WgWarScoreCache* g_wg_ws_cache = nullptr;

// G1: CCountry::CalcLibertyDesire
int32_t* __fastcall Hook_CalcLibertyDesire(
    const void* subject, int32_t* out_ld, const void* mods, void* tooltip, int32_t indent, uint8_t flag6) {
    if (!subject || !out_ld || tl_wg_verifying > 0) {
        return g_orig_wg_calc_ld(subject, out_ld, mods, tooltip, indent, flag6);
    }

    const auto* sb = reinterpret_cast<const uint8_t*>(subject);

    // Fast Path 1: Non-subject instant early-out (GetSubjectType @ 0x3D79F0 returns nullptr whenever +0x18F7 == 0).
    // Bit-exact for ALL callers (including tooltip != nullptr).
    if (sb[0x18F7u] == 0u) {
        SC_HOT_INC(g_wg_ld_calls);
        SC_HOT_INC(g_wg_ld_nonsubj);
        if (g_cfg.verify_mode) {
            int32_t orig_v = -1;
            ++tl_wg_verifying;
            int32_t* ret = g_orig_wg_calc_ld(subject, &orig_v, mods, tooltip, indent, flag6);
            --tl_wg_verifying;
            if (orig_v != 0 || ret != &orig_v) {
                LogSimVerifyMismatch(g_wg_mismatches, 1u,
                    "WG_CalcLD_NonSubj orig=%d ret_match=%d", orig_v, (ret == &orig_v) ? 1 : 0);
            }
            *out_ld = orig_v;
            return (ret == &orig_v) ? out_ld : ret;
        }
        *out_ld = 0;
        return out_ld;
    }

    // Fast Path 2: 1D Cross-Thread SeqlockRing Cache for subjects during read-only AI_FM.
    // Verify mods == subject's own cached CModifier (subject + 0x28D0) so custom/stack modifiers never alias.
    if (tl_in_ai_fm <= 0 || tooltip != nullptr || !g_wg_ld_cache ||
        mods != (sb + 0x28D0u) ||
        g_mil_mut_depth.load(std::memory_order_acquire) != 0) {
        return g_orig_wg_calc_ld(subject, out_ld, mods, tooltip, indent, flag6);
    }

    const int16_t cid = *reinterpret_cast<const int16_t*>(sb + 0x24u);
    if (cid < 0 || static_cast<uint32_t>(cid) >= 4096u) {
        return g_orig_wg_calc_ld(subject, out_ld, mods, nullptr, indent, flag6);
    }

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t mep = g_mil_epoch.load(std::memory_order_acquire);
    if (gep == 0u || (mep & 1u) != 0u) {
        return g_orig_wg_calc_ld(subject, out_ld, mods, nullptr, indent, flag6);
    }

    SC_HOT_INC(g_wg_ld_calls);

    const uint32_t cmg          = g_country_mod_global_bump.load(std::memory_order_acquire);
    const uint32_t tep          = g_trade_power_epoch.load(std::memory_order_acquire);
    const uint64_t oep_ses      = GetCombinedProvOwnerEpoch() ^
                                  (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);
    const uint64_t overlord_tag = *reinterpret_cast<const uint64_t*>(sb + 0x18F0u);
    const uint32_t slot_idx     = (static_cast<uint32_t>(cid) << 1) | (flag6 != 0u ? 1u : 0u);
    const WgLdKey  key{oep_ses, overlord_tag, mep, cmg, tep, slot_idx};

    int32_t c_val = 0;
    if (g_wg_ld_cache->TryLookupIndexed(slot_idx, gep, key, c_val) &&
        g_mil_mut_depth.load(std::memory_order_acquire) == 0) {
        SC_HOT_INC(g_wg_ld_hits);
        if (g_cfg.verify_mode) {
            int32_t orig_v = 0;
            ++tl_wg_verifying;
            int32_t* ret = g_orig_wg_calc_ld(subject, &orig_v, mods, nullptr, indent, flag6);
            --tl_wg_verifying;
            if (orig_v != c_val) {
                LogSimVerifyMismatch(g_wg_mismatches, 1u,
                    "WG_CalcLD cid=%d flag6=%u cached=%d orig=%d",
                    static_cast<int>(cid), static_cast<unsigned>(flag6), c_val, orig_v);
            }
            *out_ld = orig_v;
            return (ret == &orig_v) ? out_ld : ret;
        }
        *out_ld = c_val;
        return out_ld;
    }

    int32_t* ret = g_orig_wg_calc_ld(subject, out_ld, mods, nullptr, indent, flag6);
    const int32_t computed = *out_ld;

    const uint64_t post_oep_ses = GetCombinedProvOwnerEpoch() ^
                                  (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        g_mil_epoch.load(std::memory_order_acquire) == mep &&
        g_country_mod_global_bump.load(std::memory_order_acquire) == cmg &&
        g_trade_power_epoch.load(std::memory_order_acquire) == tep &&
        post_oep_ses == oep_ses &&
        *reinterpret_cast<const uint64_t*>(sb + 0x18F0u) == overlord_tag) {
        g_wg_ld_cache->StoreIndexed(slot_idx, gep, key, computed);
    }
    return ret;
}

// G2: CAIForeignMinister::AddOrUpdateActionScore — O(K) -> O(1) Thread-Local Hash Index
void __fastcall Hook_AiFmAddAction(
    void* this_fm, uint64_t actor_tag, uint64_t target_tag, uint64_t third_tag,
    int32_t action_type, const int32_t* score_ptr, uint64_t arg7_unused, const int32_t* extra_ptr) {
    thread_local AiFmActionHashTable tl_act_idx;

    if (!this_fm || !score_ptr || !extra_ptr || tl_in_ai_fm <= 0 ||
        !fn_wg_is_ongoing || !g_wg_min_act_score || !fn_op_new) {
        tl_act_idx.Invalidate();
        g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
        return;
    }

    auto* fm = reinterpret_cast<uint8_t*>(this_fm);
    // If EU4 debug logging on this CAIForeignMinister (+0xAF0) is enabled, run vanilla directly.
    if (fm[0xAF0u] != 0u) {
        tl_act_idx.Invalidate();
        g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
        return;
    }

    auto** data    = *reinterpret_cast<AiFmAction***>(fm + 0xAB0u);
    const int32_t cap   = *reinterpret_cast<const int32_t*>(fm + 0xAB8u);
    const int32_t count = *reinterpret_cast<const int32_t*>(fm + 0xABCu);
    if (count < 0 || (count > 0 && !data)) {
        tl_act_idx.Invalidate();
        g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
        return;
    }

    if (!tl_act_idx.IsSynced(this_fm, tl_aifm_seq, data, count)) {
        tl_act_idx.Rebuild(this_fm, tl_aifm_seq, data, count);
    }

    SC_HOT_INC(g_wg_act_calls);

    const AiFmActionKey key = AiFmActionKey::Make(action_type, actor_tag, target_tag, third_tag);
    const AiFmLookupResult hit = tl_act_idx.Find(key);

    if (g_cfg.verify_mode) {
        int ref_cnt = 0;
        AiFmAction* ref_ptr = nullptr;
        for (int32_t i = 0; i < count; ++i) {
            AiFmAction* e = data[i];
            if (!e || e->field_18 != 0) continue;
            if (AiFmActionKey::FromAction(*e) == key) {
                ++ref_cnt;
                ref_ptr = e;
            }
        }
        const bool ok =
            (ref_cnt == 0 && hit.state == AiFmLookupState::NotFound) ||
            (ref_cnt == 1 && hit.state == AiFmLookupState::Unique && hit.ptr == ref_ptr) ||
            (ref_cnt >= 2 && hit.state == AiFmLookupState::MultiDuplicate);
        if (!ok) {
            LogSimVerifyMismatch(g_wg_mismatches, 1u,
                "WG_AiFmActIdx state=%u ref_cnt=%d count=%d act=%d",
                static_cast<unsigned>(hit.state), ref_cnt, count, action_type);
        }
    }

    if (hit.state == AiFmLookupState::MultiDuplicate) {
        g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
        tl_act_idx.Invalidate();
        return;
    }

    const int32_t score = *score_ptr;

    if (hit.state == AiFmLookupState::Unique) {
        AiFmAction* e = hit.ptr;
        if (e->active == 0u) e->active = 1u;
        e->score = score;
        if (score >= 0) {
            SC_HOT_INC(g_wg_act_o1);
            return;
        }
        if (fn_wg_is_ongoing(e) != 0u) {
            SC_HOT_INC(g_wg_act_o1);
            return;
        }
        // Negative non-ongoing action must be erased & deleted via EU4's exact allocator/order.
        g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
        auto** new_data = *reinterpret_cast<AiFmAction***>(fm + 0xAB0u);
        const int32_t new_count = *reinterpret_cast<const int32_t*>(fm + 0xABCu);
        if (new_data == data && new_count == count - 1) {
            tl_act_idx.Erase(key);
            tl_act_idx.UpdateSync(new_data, new_count);
        } else {
            tl_act_idx.Invalidate();
        }
        return;
    }

    // NotFound in m_vecActions:
    if (score < *g_wg_min_act_score) {
        AiFmAction tmp{};
        tmp.actor_tag   = actor_tag;
        tmp.target_tag  = target_tag;
        tmp.third_tag   = third_tag;
        tmp.field_18    = 0;
        tmp.action_type = action_type;
        tmp.extra_val   = *extra_ptr;
        tmp.active      = 1u;
        tmp.score       = score;
        tmp.field_2c    = 0;
        if (fn_wg_is_ongoing(&tmp) == 0u) {
            SC_HOT_INC(g_wg_act_o1);
            return;
        }
    }

    // Insert new AiFmAction*: O(1) fast append when capacity allows; vanilla geometric grow when full.
    if (data != nullptr && count < cap) {
        auto* e = static_cast<AiFmAction*>(fn_op_new(sizeof(AiFmAction)));
        if (e) {
            e->actor_tag   = actor_tag;
            e->target_tag  = target_tag;
            e->third_tag   = third_tag;
            e->field_18    = 0;
            e->action_type = action_type;
            e->extra_val   = *extra_ptr;
            e->active      = 1u;
            e->pad25[0]    = 0u;
            e->pad25[1]    = 0u;
            e->pad25[2]    = 0u;
            e->score       = score;
            e->field_2c    = 0;
            data[count] = e;
            *reinterpret_cast<int32_t*>(fm + 0xABCu) = count + 1;
            tl_act_idx.InsertUnique(key, e);
            tl_act_idx.UpdateSync(data, count + 1);
            SC_HOT_INC(g_wg_act_o1);
            return;
        }
    }

    g_orig_wg_add_action(this_fm, actor_tag, target_tag, third_tag, action_type, score_ptr, arg7_unused, extra_ptr);
    auto** new_data = *reinterpret_cast<AiFmAction***>(fm + 0xAB0u);
    const int32_t new_count = *reinterpret_cast<const int32_t*>(fm + 0xABCu);
    if (new_data && new_count == count + 1 && new_data[count] != nullptr) {
        tl_act_idx.InsertUnique(key, new_data[count]);
        tl_act_idx.UpdateSync(new_data, new_count);
    } else {
        tl_act_idx.Invalidate();
    }
}

// G3: CWar::CalcWarScore
int32_t __fastcall Hook_WarCalcWarScore(
    const void* war, uint64_t tag1, uint64_t tag2, void* tooltip, uint8_t flag5) {
    if (tl_in_ai_fm <= 0 || tooltip != nullptr || !war || !g_wg_ws_cache || tl_wg_verifying > 0 ||
        g_mil_mut_depth.load(std::memory_order_acquire) != 0) {
        return g_orig_wg_warscore(war, tag1, tag2, tooltip, flag5);
    }

    const uint32_t gep = g_global_epoch.load(std::memory_order_acquire);
    const uint32_t mep = g_mil_epoch.load(std::memory_order_acquire);
    if (gep == 0u || (mep & 1u) != 0u) {
        return g_orig_wg_warscore(war, tag1, tag2, nullptr, flag5);
    }

    SC_HOT_INC(g_wg_ws_calls);

    const uint32_t tep     = g_trade_power_epoch.load(std::memory_order_acquire);
    const uint64_t oep_ses = GetCombinedProvOwnerEpoch() ^
                             (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);
    const uint64_t tags_pack =
        (static_cast<uint64_t>(static_cast<uint16_t>(tag1 >> 32)) << 48) |
        (static_cast<uint64_t>(static_cast<uint16_t>(tag2 >> 32)) << 32) |
        (static_cast<uint64_t>((tag1 >> 56) != 0ULL ? 1u : 0u) << 16) |
        (static_cast<uint64_t>((tag2 >> 56) != 0ULL ? 1u : 0u) << 8) |
        static_cast<uint64_t>(flag5 != 0u ? 1u : 0u);
    const WgWarScoreKey key{reinterpret_cast<uintptr_t>(war), tags_pack, oep_ses, mep, tep};

    int32_t c_val = 0;
    if (g_wg_ws_cache->TryLookupOnce(gep, key, c_val) &&
        g_mil_mut_depth.load(std::memory_order_acquire) == 0) {
        SC_HOT_INC(g_wg_ws_hits);
        if (g_cfg.verify_mode) {
            ++tl_wg_verifying;
            const int32_t orig_v = g_orig_wg_warscore(war, tag1, tag2, nullptr, flag5);
            --tl_wg_verifying;
            if (orig_v != c_val) {
                LogSimVerifyMismatch(g_wg_mismatches, 1u,
                    "WG_WarScore war=0x%llX tags=0x%llX cached=%d orig=%d",
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(war)),
                    static_cast<unsigned long long>(tags_pack), c_val, orig_v);
            }
            return orig_v;
        }
        return c_val;
    }

    const int32_t computed = g_orig_wg_warscore(war, tag1, tag2, nullptr, flag5);

    const uint64_t post_oep_ses = GetCombinedProvOwnerEpoch() ^
                                  (g_session_epoch.load(std::memory_order_acquire) * 0x517CC1B727220A95ULL);
    if (g_mil_mut_depth.load(std::memory_order_acquire) == 0 &&
        g_global_epoch.load(std::memory_order_acquire) == gep &&
        g_mil_epoch.load(std::memory_order_acquire) == mep &&
        g_trade_power_epoch.load(std::memory_order_acquire) == tep &&
        post_oep_ses == oep_ses) {
        g_wg_ws_cache->Store(gep, key, computed);
    }
    return computed;
}

void InitWaveGHooks(uintptr_t eu4_base) {
    if (!eu4_base) return;
    if (!fn_op_new && eu4::RVA_Fn_OpNew != 0u) {
        fn_op_new = reinterpret_cast<FnOpNew>(eu4_base + eu4::RVA_Fn_OpNew);
    }

    if (eu4::kHookCalcLibertyDesire.rva != 0u) {
        g_wg_ld_cache = new WgLdCache();
        g_wg_ld_installed = InstallHookSpec(eu4::kHookCalcLibertyDesire, &Hook_CalcLibertyDesire, &g_orig_wg_calc_ld);
        if (!g_wg_ld_installed) {
            delete g_wg_ld_cache;
            g_wg_ld_cache = nullptr;
        }
    }

    if (eu4::kHookAiFmAddAction.rva != 0u &&
        eu4::RVA_Fn_AiFmIsOngoing != 0u &&
        eu4::RVA_g_AiFmMinActScore != 0u &&
        fn_op_new != nullptr) {
        fn_wg_is_ongoing   = reinterpret_cast<FnAiFmIsOngoing>(eu4_base + eu4::RVA_Fn_AiFmIsOngoing);
        g_wg_min_act_score = reinterpret_cast<const int32_t*>(eu4_base + eu4::RVA_g_AiFmMinActScore);
        g_wg_act_installed = InstallHookSpec(eu4::kHookAiFmAddAction, &Hook_AiFmAddAction, &g_orig_wg_add_action);
    }

    if (eu4::kHookWarCalcWarScore.rva != 0u) {
        g_wg_ws_cache = new WgWarScoreCache();
        g_wg_ws_installed = InstallHookSpec(eu4::kHookWarCalcWarScore, &Hook_WarCalcWarScore, &g_orig_wg_warscore);
        if (!g_wg_ws_installed) {
            delete g_wg_ws_cache;
            g_wg_ws_cache = nullptr;
        }
    }

    if (g_cfg.log_path[0]) {
        char buf[320];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [WaveG-AiFM] CalcLD=%s ActO1=%s WarScore=%s (G4-StrMaxFL + I5-CDW retired)",
                  g_wg_ld_installed  ? "OK" : "OFF",
                  g_wg_act_installed ? "OK" : "OFF",
                  g_wg_ws_installed  ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownWaveGHooks(bool process_terminating) {
    g_wg_ld_installed  = false;
    g_wg_act_installed = false;
    g_wg_ws_installed  = false;
    if (!process_terminating) {
        delete g_wg_ld_cache;  g_wg_ld_cache  = nullptr;
        delete g_wg_ws_cache;  g_wg_ws_cache  = nullptr;
    }
}
