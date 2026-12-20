using FnRelHasAlliance     = uint8_t(__fastcall*)(const void* rel);
using FnDiploMonAgreements = void(__fastcall*)(void* diplo_vec_owner);
using FnGovHasAttr7B1A80   = uint8_t(__fastcall*)(const void* gov, const void* attr_ptr);

FnRelHasAlliance     g_orig_wm_rel_alliance  = nullptr;
FnDiploMonAgreements g_orig_wm_diplo_mon     = nullptr;
FnGovHasAttr7B1A80   g_orig_wm_gov_attr      = nullptr;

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

// LTCG ABI: caller eu4.exe+0x3D5C58 keeps R10 live across 0xA6ADE0; stub clobbers only {RAX,RDX,R8,R9}.
void* EmitRelHasAllianceStub() {
    static constexpr uint8_t kStubBytes[83] = {
        0x48, 0x8B, 0x01,
        0x4C, 0x8B, 0x49, 0x10,
        0x49, 0xC1, 0xE9, 0x20,
        0x48, 0x8B, 0x90, 0x28, 0x01, 0x00, 0x00,
        0x4C, 0x63, 0x80, 0x34, 0x01, 0x00, 0x00,
        0x4D, 0x85, 0xC0,
        0x7E, 0x18,
        0x49, 0xC1, 0xE0, 0x04,
        0x49, 0x01, 0xD0,
        0x41, 0x0F, 0xBF, 0xC1,
        0x39, 0x02,
        0x74, 0x0C,
        0x48, 0x83, 0xC2, 0x10,
        0x4C, 0x39, 0xC2,
        0x75, 0xF3,
        0x30, 0xC0,
        0xC3,
        0x48, 0x8B, 0x42, 0x08,
        0x48, 0x85, 0xC0,
        0x74, 0xF4,
        0x48, 0x8B, 0x40, 0x18,
        0x48, 0xC1, 0xE8, 0x20,
        0x66, 0x44, 0x39, 0xC8,
        0x75, 0xE6,
        0xB0, 0x01,
        0xC3
    };
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(sizeof(kStubBytes)));
    if (!buf) return nullptr;
    std::memcpy(buf, kStubBytes, sizeof(kStubBytes));
    FlushInstructionCache(GetCurrentProcess(), buf, sizeof(kStubBytes));
    return buf;
}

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
        if (bcnt <= 0) continue;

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
                rels = *reinterpret_cast<const uint8_t* const*>(owner + 0x18u);
                cached_dip = nullptr;
            }
        }
    }
    SC_HOT_INC(g_wm_diplo_mon_fast);
}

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
            if ((cur & 1u) != 0u) {
                const void* const* blk = map[(cur >> 1) & mask];
                if (blk[1] == target_ptr) { res = 1u; goto done_gov; }
                ++cur;
            }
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

void InitTraditionDiploHooks(uintptr_t eu4_base) {
    if (!eu4_base) return;

    if (eu4::kHookRelHasAlliance.rva && eu4::kHookRelHasAlliance.near_len >= 5u) {
        void* stub = EmitRelHasAllianceStub();
        if (stub) {
            g_wm_alliance_installed = InstallHookSpec(
                eu4::kHookRelHasAlliance,
                reinterpret_cast<FnRelHasAlliance>(stub),
                &g_orig_wm_rel_alliance);
        }
    }

    if (eu4::kHookDiploMonAgreements.rva && eu4::kHookDiploMonAgreements.near_len >= 5u) {
        g_wm_diplo_mon_installed = InstallHookSpec(
            eu4::kHookDiploMonAgreements, &Hook_DiploMonAgreements, &g_orig_wm_diplo_mon);
    }

    if (eu4::kHookGovAttr7B1A80.rva && eu4::kHookGovAttr7B1A80.near_len >= 5u) {
        g_wm_gov_attr_installed = InstallHookSpec(
            eu4::kHookGovAttr7B1A80, &Hook_GovHasAttr7B1A80, &g_orig_wm_gov_attr);
    }

    if (g_cfg.log_path[0]) {
        char buf[260];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [TradDiplo] TradHerd=OFF HasAlliance=%s DiploMon=%s GovAttr7B=%s",
                  g_wm_alliance_installed ? "OK" : "OFF",
                  g_wm_diplo_mon_installed ? "OK" : "OFF",
                  g_wm_gov_attr_installed ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}

void ShutdownTraditionDiploHooks(bool) {
    g_wm_alliance_installed  = false;
    g_wm_diplo_mon_installed = false;
    g_wm_gov_attr_installed  = false;
}
