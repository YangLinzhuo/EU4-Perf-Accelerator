#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "render_accel.h"
#include "gfx_dx9_shadow.h"
#include "frame_governor.h"
#include "eu4_rvas.h"
#include "eu4_helpers.h"
#include "eu4_version.h"
#include "async_log.h"
#include "sig_engine.h"
#include "x64_len_dec.h"
#include "hook_util.h"

#include <atomic>
#include <cstdio>
#include <cstring>

namespace eu4_render {

namespace {

using FnSetScissor   = void(__fastcall*)(void** ctx_handle, const int16_t* rect4);
using FnSetIB        = void(__fastcall*)(void** ctx_handle, const void* ib_wrap);
using FnSetVB        = void(__fastcall*)(void** ctx_handle, uint32_t count, const void* const* vbs, uint32_t start_slot, const uint32_t* offsets, const uint32_t* strides);
using FnSetConst     = void(__fastcall*)(void** ctx_handle, const void* cbuf, uint32_t stage_mask, uint32_t r9_unused, uint32_t start_reg, int32_t float_cnt);
using FnSetTex       = void(__fastcall*)(void** ctx_handle, uint32_t count, const void* const* texs, uint32_t stage_mask, uint32_t start_stage, const void* const* samplers);
using FnCreateCtx    = uint64_t(__fastcall*)(void* init_params, uint64_t a2, uint64_t a3, uint64_t a4);
using FnReset        = uint64_t(__fastcall*)(void* master_ctx);
using FnPresent      = uint64_t(__fastcall*)(void* master_ctx);
using FnOutlinerUpd  = void(__fastcall*)(void* outliner);
using FnGovMechUi         = void(__fastcall*)(void* ui);
using FnDiploAddAct       = bool(__fastcall*)(void* mgr, void* rel, uint8_t flag);
using FnBookmarkDiploExec = void(__fastcall*)(void* cmd, uint8_t forward);
using FnDepDisable        = void(__fastcall*)(void* dep, uint8_t a2, uint8_t cancel_sup);
using FnSupCancel         = void(__fastcall*)(void* sup_rel);
using FnSupDtor           = void(__fastcall*)(void* sup_rel);
using FnOpDeleteSized     = void(__fastcall*)(void* ptr, size_t bytes);
using FnCtryNotifyRel     = void(__fastcall*)(void* ctry, const char* src_loc);
using FnUpdateDiploCache  = void(__fastcall*)(void* sub_obj, uint8_t a2, uint8_t a3);
using FnUpdateCtry28C0    = void(__fastcall*)(void* sub_obj);

RenderAccelConfig g_cfg{};
uintptr_t         g_eu4_base = 0;
uintptr_t         g_eu4_image_size = 0x4000000ULL;
bool              g_d3d9_installed = false;
bool              g_vsync_installed = false;
bool              g_outliner_installed = false;
bool              g_govmech_guard_installed = false;
bool              g_diplo_uaf_guard_installed = false;
bool              g_bookmark_uaf_guard_installed = false;
bool              g_sup_indep_guard_installed = false;
std::atomic<uint64_t> g_diplo_uaf_repaired{0};
std::atomic<uint64_t> g_bookmark_uaf_guarded{0};
std::atomic<uint64_t> g_sup_indep_guarded{0};
thread_local int32_t  tl_bookmark_diplo_depth  = 0;
thread_local void*    tl_bookmark_diplo_target = nullptr;
thread_local bool     tl_bookmark_diplo_failed = false;

FnSetScissor        g_orig_scissor        = nullptr;
FnSetIB             g_orig_ib             = nullptr;
FnSetVB             g_orig_vb             = nullptr;
FnSetConst          g_orig_const          = nullptr;
FnSetTex            g_orig_tex            = nullptr;
FnCreateCtx         g_orig_create         = nullptr;
FnReset             g_orig_reset          = nullptr;
FnPresent           g_orig_present        = nullptr;
FnOutlinerUpd       g_orig_outliner       = nullptr;
FnGovMechUi         g_orig_govmech        = nullptr;
FnDiploAddAct       g_orig_diplo_add      = nullptr;
FnBookmarkDiploExec g_orig_bookmark_diplo = nullptr;
FnDepDisable        g_orig_dep_disable    = nullptr;

struct SupportIndepGuardSpec {
    uint32_t           fn_rva          = 0u;
    uint32_t           off_sup_list    = 0u; // CCountry::supporters_head (0x19A0)
    uint32_t           off_rel_tbl     = 0u; // CCountry::rel_entries     (0x1510)
    uint32_t           off_sup_arr     = 0u; // CDiplomacy::sup_indep_arr (0x170)
    uint32_t           off_sup_cnt     = 0u; // CDiplomacy::sup_indep_cnt (0x17C)
    uint32_t           off_diplo_cache = 0u; // CCountry::+0x23C8
    uint32_t           off_28c0        = 0u; // CCountry::+0x28C0
    uint32_t           sup_obj_size    = 0u; // sizeof(CSupportIndependence) = 0x40
    FnSupCancel        fn_cancel       = nullptr;
    FnSupDtor          fn_dtor         = nullptr;
    FnOpDeleteSized    fn_delete       = nullptr;
    FnCtryNotifyRel    fn_notify       = nullptr;
    FnUpdateDiploCache fn_upd_cache    = nullptr;
    FnUpdateCtry28C0   fn_upd_28c0     = nullptr;
    const char*        str_1247        = nullptr;
    const char*        str_1248        = nullptr;
    bool               ready           = false;
};
SupportIndepGuardSpec g_sup_guard{};

using ckit::gfx_dx9::VbShadow;
using ckit::gfx_dx9::TexShadow;
using ckit::gfx_dx9::kMaxVbStreams;
using ckit::gfx_dx9::kMaxPsTex;
using ckit::gfx_dx9::kMaxPsRegs;
using ckit::gfx_dx9::kMaxVsRegs;
using ckit::gfx_dx9::D3D9ShadowState;
using ckit::gfx_dx9::AreRegBitsSet;
using ckit::gfx_dx9::SetRegBits;
using ckit::gfx_dx9::ClearRegBits;

D3D9ShadowState g_shadow{};

uint64_t g_scissor_calls    = 0;
uint64_t g_scissor_skipped  = 0;
uint64_t g_ib_calls         = 0;
uint64_t g_ib_skipped       = 0;
uint64_t g_vb_calls         = 0;
uint64_t g_vb_skipped       = 0;
uint64_t g_const_calls      = 0;
uint64_t g_const_skipped    = 0;
uint64_t g_tex_calls        = 0;
uint64_t g_tex_skipped      = 0;
uint64_t g_outliner_calls   = 0;
uint64_t g_outliner_skipped = 0;

void __fastcall Detour_SetScissorRect(void** ctx_handle, const int16_t* rect4) {
    ++g_scissor_calls;
    if (ctx_handle && *ctx_handle && rect4) {
        g_shadow.EnsureContext(*ctx_handle);
        uint64_t packed = 0;
        std::memcpy(&packed, rect4, sizeof(packed));
        if (g_shadow.scissor_valid && g_shadow.last_scissor == packed) {
            ++g_scissor_skipped;
            return;
        }
        g_orig_scissor(ctx_handle, rect4);
        g_shadow.scissor_valid = true;
        g_shadow.last_scissor  = packed;
        return;
    }
    g_orig_scissor(ctx_handle, rect4);
}

void __fastcall Detour_SetIndexBuffer(void** ctx_handle, const void* ib_wrap) {
    ++g_ib_calls;
    if (ctx_handle && *ctx_handle && ib_wrap) {
        auto* master_ctx = reinterpret_cast<uint8_t*>(*ctx_handle);
        g_shadow.EnsureContext(master_ctx);
        const void* d3d_ib = *reinterpret_cast<const void* const*>(ib_wrap);
        if (g_shadow.ib_valid && g_shadow.last_ib == d3d_ib) {
            *reinterpret_cast<uint32_t*>(master_ctx + 0x104) =
                *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(ib_wrap) + 8);
            ++g_ib_skipped;
            return;
        }
        g_orig_ib(ctx_handle, ib_wrap);
        g_shadow.ib_valid = true;
        g_shadow.last_ib  = d3d_ib;
        return;
    }
    g_orig_ib(ctx_handle, ib_wrap);
}

void __fastcall Detour_SetVertexBuffers(void** ctx_handle, uint32_t count, const void* const* vbs,
                                        uint32_t start_slot, const uint32_t* offsets, const uint32_t* strides) {
    ++g_vb_calls;
    if (ctx_handle && *ctx_handle && count == 1 && vbs && vbs[0] && start_slot < kMaxVbStreams) {
        auto* master_ctx = reinterpret_cast<uint8_t*>(*ctx_handle);
        g_shadow.EnsureContext(master_ctx);
        const auto* vb_wrap = reinterpret_cast<const uint8_t*>(vbs[0]);
        const void* d3d_vb  = *reinterpret_cast<const void* const*>(vb_wrap);
        if (d3d_vb) {
            uint32_t off = offsets ? offsets[0] : 0u;
            uint32_t str = strides ? strides[0] : *reinterpret_cast<const uint32_t*>(vb_wrap + 8);
            VbShadow& sh = g_shadow.vb[start_slot];
            if (sh.valid && sh.d3d_vb == d3d_vb && sh.offset == off && sh.stride == str) {
                if (start_slot == 0) {
                    *reinterpret_cast<uint32_t*>(master_ctx + 0x100) =
                        *reinterpret_cast<const uint32_t*>(vb_wrap + 0x0C);
                }
                ++g_vb_skipped;
                return;
            }
            g_orig_vb(ctx_handle, count, vbs, start_slot, offsets, strides);
            sh.d3d_vb = d3d_vb;
            sh.offset = off;
            sh.stride = str;
            sh.valid  = true;
            return;
        }
    }
    for (uint32_t i = 0; i < count && (start_slot + i) < kMaxVbStreams; ++i) {
        g_shadow.vb[start_slot + i].valid = false;
    }
    g_orig_vb(ctx_handle, count, vbs, start_slot, offsets, strides);
}

void __fastcall Detour_SetShaderConstants(void** ctx_handle, const void* cbuf, uint32_t stage_mask,
                                          uint32_t r9_unused, uint32_t start_reg, int32_t float_cnt) {
    ++g_const_calls;
    if (!ctx_handle || !*ctx_handle || !cbuf) {
        g_orig_const(ctx_handle, cbuf, stage_mask, r9_unused, start_reg, float_cnt);
        return;
    }

    g_shadow.EnsureContext(*ctx_handle);
    const auto* cb = reinterpret_cast<const uint8_t*>(cbuf);
    uint32_t raw_floats = (float_cnt == -1) ? *reinterpret_cast<const uint32_t*>(cb) : static_cast<uint32_t>(float_cnt);
    uint32_t vec4_cnt   = (raw_floats + 3u) >> 2;
    const float* src    = *reinterpret_cast<const float* const*>(cb + 8);

    if (!src || vec4_cnt == 0 || float_cnt < -1 || (raw_floats & 3u) != 0u) {
        if ((stage_mask & 1u) != 0u) ClearRegBits(g_shadow.ps_valid_bits, start_reg, vec4_cnt, kMaxPsRegs);
        if ((stage_mask & 2u) != 0u) ClearRegBits(g_shadow.vs_valid_bits, start_reg, vec4_cnt, kMaxVsRegs);
        g_orig_const(ctx_handle, cbuf, stage_mask, r9_unused, start_reg, float_cnt);
        return;
    }

    const size_t nbytes = static_cast<size_t>(vec4_cnt) * 16u;
    uint32_t needed_mask = stage_mask;

    if ((stage_mask & 1u) != 0u && start_reg < kMaxPsRegs && (start_reg + vec4_cnt) <= kMaxPsRegs) {
        float* dst = g_shadow.ps_regs + static_cast<size_t>(start_reg) * 4u;
        if (AreRegBitsSet(g_shadow.ps_valid_bits, start_reg, vec4_cnt) && std::memcmp(dst, src, nbytes) == 0) {
            needed_mask &= ~1u;
        }
    }
    if ((stage_mask & 2u) != 0u && start_reg < kMaxVsRegs && (start_reg + vec4_cnt) <= kMaxVsRegs) {
        float* dst = g_shadow.vs_regs + static_cast<size_t>(start_reg) * 4u;
        if (AreRegBitsSet(g_shadow.vs_valid_bits, start_reg, vec4_cnt) && std::memcmp(dst, src, nbytes) == 0) {
            needed_mask &= ~2u;
        }
    }

    if (needed_mask == 0u) {
        ++g_const_skipped;
        return;
    }

    g_orig_const(ctx_handle, cbuf, needed_mask, r9_unused, start_reg, float_cnt);

    if ((needed_mask & 1u) != 0u && start_reg < kMaxPsRegs) {
        if ((start_reg + vec4_cnt) <= kMaxPsRegs) {
            std::memcpy(g_shadow.ps_regs + static_cast<size_t>(start_reg) * 4u, src, nbytes);
            SetRegBits(g_shadow.ps_valid_bits, start_reg, vec4_cnt);
        } else {
            ClearRegBits(g_shadow.ps_valid_bits, start_reg, kMaxPsRegs - start_reg, kMaxPsRegs);
        }
    }
    if ((needed_mask & 2u) != 0u && start_reg < kMaxVsRegs) {
        if ((start_reg + vec4_cnt) <= kMaxVsRegs) {
            std::memcpy(g_shadow.vs_regs + static_cast<size_t>(start_reg) * 4u, src, nbytes);
            SetRegBits(g_shadow.vs_valid_bits, start_reg, vec4_cnt);
        } else {
            ClearRegBits(g_shadow.vs_valid_bits, start_reg, kMaxVsRegs - start_reg, kMaxVsRegs);
        }
    }
}

void __fastcall Detour_SetTexture(void** ctx_handle, uint32_t count, const void* const* texs,
                                  uint32_t stage_mask, uint32_t start_stage, const void* const* samplers) {
    ++g_tex_calls;
    if (ctx_handle && *ctx_handle && count == 1 && stage_mask == 1 && texs) {
        const auto* master_ctx = reinterpret_cast<const uint8_t*>(*ctx_handle);
        g_shadow.EnsureContext(master_ctx);
        const void* sampler = (samplers && samplers[0]) ? samplers[0] : nullptr;
        uint32_t stage = sampler
            ? *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(sampler) + 8)
            : start_stage;

        if (stage < kMaxPsTex) {
            const void* cur_sampler = *reinterpret_cast<const void* const*>(master_ctx + 0x140 + static_cast<size_t>(stage) * 8u);
            const void* tex_wrap = texs[0] ? texs[0] : *reinterpret_cast<const void* const*>(master_ctx + 0xF8);
            const void* d3d_tex = tex_wrap ? *reinterpret_cast<const void* const*>(tex_wrap) : nullptr;
            uint8_t srgb = (tex_wrap && *reinterpret_cast<const uint8_t*>(reinterpret_cast<const uint8_t*>(tex_wrap) + 8) != 0) ? 1u : 0u;

            if (sampler == nullptr || sampler == cur_sampler) {
                TexShadow& ts = g_shadow.ps_tex[stage];
                if (ts.valid && ts.d3d_tex == d3d_tex && ts.srgb == srgb) {
                    ++g_tex_skipped;
                    return;
                }
                g_orig_tex(ctx_handle, count, texs, stage_mask, start_stage, samplers);
                ts.d3d_tex = d3d_tex;
                ts.srgb    = srgb;
                ts.valid   = true;
                return;
            }
            g_orig_tex(ctx_handle, count, texs, stage_mask, start_stage, samplers);
            g_shadow.ps_tex[stage].d3d_tex = d3d_tex;
            g_shadow.ps_tex[stage].srgb    = srgb;
            g_shadow.ps_tex[stage].valid   = true;
            return;
        }
    }

    if ((stage_mask & 1u) != 0u) {
        for (uint32_t i = 0; i < kMaxPsTex; ++i) g_shadow.ps_tex[i].valid = false;
    }
    g_orig_tex(ctx_handle, count, texs, stage_mask, start_stage, samplers);
}

uint64_t __fastcall Detour_CreateContext(void* init_params, uint64_t a2, uint64_t a3, uint64_t a4) {
    g_shadow.InvalidateAll();
    if (g_cfg.disable_vsync_stall && init_params) {
        reinterpret_cast<uint8_t*>(init_params)[0x1C] = 0;
    }
    return g_orig_create(init_params, a2, a3, a4);
}

uint64_t __fastcall Detour_Reset(void* master_ctx) {
    g_shadow.InvalidateAll();
    if (g_cfg.disable_vsync_stall && master_ctx) {
        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(master_ctx) + 0x6C) = 0x80000000u;
    }
    return g_orig_reset(master_ctx);
}

uint64_t __fastcall Detour_Present(void* master_ctx) {
    g_shadow.InvalidateAll();
    return g_orig_present(master_ctx);
}

int32_t  g_outliner_last_day    = -1;
uint64_t g_outliner_last_player = 0;
uint64_t g_outliner_last_ms     = 0;

void __fastcall Hook_OutlinerUpdate(void* outliner) {
    ++g_outliner_calls;
    if (!outliner || !g_eu4_base) {
        g_orig_outliner(outliner);
        return;
    }

    if (eu4_frame::IsSkippingForegroundVisuals()) {
        ++g_outliner_skipped;
        eu4_frame::NotifyFgOutlinerSkipped();
        return;
    }

    uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    if (!gs) {
        g_orig_outliner(outliner);
        return;
    }

    const auto* gs_b = reinterpret_cast<const uint8_t*>(gs);
    const int32_t cur_day = *reinterpret_cast<const int32_t*>(gs_b + eu4::OFF_GameState_Date);
    const uint64_t cur_player = (gs_b[0x1E66] == 7 && gs_b[0x1E6F] != 0)
        ? *reinterpret_cast<const uint64_t*>(gs_b + 0x1E68)
        : *reinterpret_cast<const uint64_t*>(gs_b + 0x1E60);
    const uint64_t now_ms = GetTickCount64();

    bool user_active = false;
    LASTINPUTINFO lii{};
    lii.cbSize = sizeof(lii);
    if (GetLastInputInfo(&lii)) {
        uint32_t idle = static_cast<uint32_t>(GetTickCount() - lii.dwTime);
        if (idle < 250u) user_active = true;
    }

    if (user_active ||
        cur_day != g_outliner_last_day ||
        cur_player != g_outliner_last_player ||
        (now_ms - g_outliner_last_ms) >= g_cfg.outliner_min_ms) {
        g_outliner_last_day    = cur_day;
        g_outliner_last_player = cur_player;
        g_outliner_last_ms     = now_ms;
        g_orig_outliner(outliner);
        return;
    }

    ++g_outliner_skipped;
}

void __fastcall Hook_GovMechUiGuard(void* ui) {
    if (ui && g_eu4_base && eu4::RVA_Str_GovMechBg != 0) {
        const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
        const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
        if (gs && cm) {
            uint64_t tag = (*reinterpret_cast<const uint8_t*>(gs + 0x1E66) == 7 &&
                            *reinterpret_cast<const uint8_t*>(gs + 0x1E6F) != 0)
                ? *reinterpret_cast<const uint64_t*>(gs + 0x1E68)
                : *reinterpret_cast<const uint64_t*>(gs + 0x1E60);
            int16_t cid = static_cast<int16_t>(tag >> 32);
            const uint8_t* const* ctrs = *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array);
            const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
            const uint8_t* ctry = (ctrs && cid >= 0 && cid < ccnt) ? ctrs[cid] : nullptr;
            if (!ctry) return;
            const void* gov = *reinterpret_cast<const void* const*>(ctry + 0x1420);
            if (!gov) {
                void* win = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(ui) + 0xA0);
                if (!win) return;
                auto** vt = *reinterpret_cast<void***>(win);
                using FnFindWidget = void*(__fastcall*)(void*, const char*);
                auto fn_find = reinterpret_cast<FnFindWidget>(vt[0xC8 / sizeof(void*)]);
                const char* wname = reinterpret_cast<const char*>(g_eu4_base + eu4::RVA_Str_GovMechBg);
                if (fn_find(win, wname) == nullptr) {
                    return;
                }
            }
        }
    }
    g_orig_govmech(ui);
}

uint32_t RepairCountryDiploDanglingPtr(uintptr_t cm, int16_t self_id, int16_t other_id,
                                       void* dead_rel, void* live_rel) {
    uintptr_t c_arr = 0;
    int32_t c_cnt = 0;
    if (!eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array, c_arr) ||
        !eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array + 0x0C, c_cnt) ||
        !c_arr || self_id < 0 || self_id >= c_cnt || other_id < 0 || other_id >= c_cnt) {
        return 0;
    }
    uintptr_t self_c = 0;
    if (!eu4::SafeReadPod(c_arr + static_cast<size_t>(self_id) * 8u, self_c) || !self_c) return 0;

    uintptr_t rel_entries = 0;
    if (!eu4::SafeReadPod(self_c + 0x1510u, rel_entries) || !rel_entries) return 0;

    uintptr_t diplo = 0;
    if (!eu4::SafeReadPod(rel_entries + static_cast<size_t>(other_id) * 0x48u, diplo) || !diplo) return 0;

    uint32_t fixed = 0;
    static constexpr uint32_t kDiploTableOffs[] = {
        0x48, 0x60, 0x78, 0x90, 0xA8, 0xC0, 0xD8, 0xF0, 0x108,
        0x120, 0x138, 0x150, 0x168, 0x180, 0x198, 0x1B0, 0x1C8,
        0x1E0, 0x1F8, 0x210, 0x228, 0x240, 0x258, 0x270, 0x288,
        0x2A0, 0x2B8, 0x2D0
    };
    for (uint32_t off : kDiploTableOffs) {
        uintptr_t arr_data = 0;
        int32_t arr_len = 0;
        if (!eu4::SafeReadPod(diplo + off + 0x08u, arr_data) ||
            !eu4::SafeReadPod(diplo + off + 0x14u, arr_len) ||
            !arr_data || arr_len <= 0 || arr_len > 4096) {
            continue;
        }
        for (int32_t i = 0; i < arr_len; ++i) {
            uintptr_t elem = arr_data + static_cast<size_t>(i) * 16u;
            int32_t cid = -1;
            uintptr_t ptr = 0;
            if (eu4::SafeReadPod(elem, cid) && cid == other_id &&
                eu4::SafeReadPod(elem + 8u, ptr) && ptr == reinterpret_cast<uintptr_t>(dead_rel)) {
                *reinterpret_cast<void**>(elem + 8u) = live_rel;
                ++fixed;
            }
        }
    }

    uintptr_t all_base = 0;
    int32_t all_len = 0;
    if (eu4::SafeReadPod(diplo + 0x38u, all_base) && all_base &&
        eu4::SafeReadPod(diplo + 0x44u, all_len) && other_id >= 0 && other_id < all_len) {
        uintptr_t slot = all_base + static_cast<size_t>(other_id) * 0x18u;
        uintptr_t vec_data = 0;
        int32_t vec_len = 0;
        if (eu4::SafeReadPod(slot + 0x08u, vec_data) &&
            eu4::SafeReadPod(slot + 0x14u, vec_len) &&
            vec_data && vec_len > 0 && vec_len <= 256) {
            bool has_live = false;
            int32_t dead_idx = -1;
            for (int32_t i = 0; i < vec_len; ++i) {
                uintptr_t p = 0;
                if (!eu4::SafeReadPod(vec_data + static_cast<size_t>(i) * 8u, p)) continue;
                if (p == reinterpret_cast<uintptr_t>(live_rel)) has_live = true;
                if (p == reinterpret_cast<uintptr_t>(dead_rel) && dead_idx < 0) dead_idx = i;
            }
            if (dead_idx >= 0) {
                auto** arr = reinterpret_cast<void**>(vec_data);
                if (!has_live) {
                    arr[dead_idx] = live_rel;
                } else {
                    for (int32_t j = dead_idx + 1; j < vec_len; ++j) arr[j - 1] = arr[j];
                    *reinterpret_cast<int32_t*>(slot + 0x14u) = vec_len - 1;
                }
                ++fixed;
            }
        }
    }
    return fixed;
}

bool __fastcall Hook_DiploAddActiveGuard(void* mgr, void* rel, uint8_t flag) {
    const bool ok = g_orig_diplo_add(mgr, rel, flag);
    if (!ok && tl_bookmark_diplo_depth > 0 && rel == tl_bookmark_diplo_target) {
        tl_bookmark_diplo_failed = true;
    }
    if (ok || !rel || !mgr || !g_eu4_base) return ok;

    uintptr_t vt = 0, tag1 = 0, tag2 = 0;
    if (!eu4::SafeReadPod(reinterpret_cast<uintptr_t>(rel), vt) || !vt ||
        !eu4::SafeReadPod(reinterpret_cast<uintptr_t>(rel) + 0x10u, tag1) ||
        !eu4::SafeReadPod(reinterpret_cast<uintptr_t>(rel) + 0x18u, tag2)) {
        return false;
    }
    uintptr_t fn_type_addr = 0;
    if (!eu4::SafeReadPod(vt + 0x48u, fn_type_addr) || !fn_type_addr) return false;

    using FnGetRelType = int32_t(__fastcall*)(void*);
    const int32_t rel_type = reinterpret_cast<FnGetRelType>(fn_type_addr)(rel);
    const int16_t c1_id = static_cast<int16_t>(tag1 >> 32);
    const int16_t c2_id = static_cast<int16_t>(tag2 >> 32);
    if (c1_id < 0 || c2_id < 0) return false;

    uintptr_t vec_beg = 0, vec_end = 0;
    if (!eu4::SafeReadPod(reinterpret_cast<uintptr_t>(mgr) + 0x10u, vec_beg) ||
        !eu4::SafeReadPod(reinterpret_cast<uintptr_t>(mgr) + 0x18u, vec_end) ||
        !vec_beg || vec_end <= vec_beg) {
        return false;
    }
    const size_t n_lists = (vec_end - vec_beg) / 0x18u;
    if (static_cast<size_t>(c1_id) >= n_lists) return false;

    void* live_rel = nullptr;
    uintptr_t node = 0;
    eu4::SafeReadPod(vec_beg + static_cast<size_t>(c1_id) * 0x18u, node);
    for (int iter = 0; node && iter < 4096; ++iter) {
        uintptr_t cand = 0;
        if (eu4::SafeReadPod(node, cand) && cand && cand != reinterpret_cast<uintptr_t>(rel)) {
            uintptr_t cvt = 0, cfn = 0, ctag2 = 0;
            if (eu4::SafeReadPod(cand, cvt) && cvt &&
                eu4::SafeReadPod(cvt + 0x48u, cfn) && cfn &&
                eu4::SafeReadPod(cand + 0x18u, ctag2)) {
                const int16_t cc2 = static_cast<int16_t>(ctag2 >> 32);
                if (cc2 == c2_id &&
                    reinterpret_cast<FnGetRelType>(cfn)(reinterpret_cast<void*>(cand)) == rel_type) {
                    live_rel = reinterpret_cast<void*>(cand);
                    break;
                }
            }
        }
        uintptr_t next_node = 0;
        if (!eu4::SafeReadPod(node + 0x10u, next_node)) break;
        node = next_node;
    }

    if (live_rel) {
        uintptr_t cm = 0;
        if (eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_CountryMgr, cm) && cm) {
            uint32_t fixed = RepairCountryDiploDanglingPtr(cm, c1_id, c2_id, rel, live_rel);
            fixed += RepairCountryDiploDanglingPtr(cm, c2_id, c1_id, rel, live_rel);
            if (fixed > 0) {
                uint64_t total = g_diplo_uaf_repaired.fetch_add(1, std::memory_order_relaxed) + 1;
                if (g_cfg.log_path[0] && total <= 16) {
                    char buf[220];
                    sprintf_s(buf, EU4_PERF_LOG_PREFIX " [DiploUAFGuard] Prevented vanilla EU4 dangling CRelation* UAF (type=%d, c1=%d, c2=%d, fixed=%u, total=%llu)",
                              rel_type, static_cast<int>(c1_id), static_cast<int>(c2_id), fixed,
                              static_cast<unsigned long long>(total));
                    eng::log::AppendLinePath(g_cfg.log_path, buf);
                }
            }
        }
    }
    return false;
}

void __fastcall Hook_BookmarkDiploExec(void* cmd, uint8_t forward) {
    if (!cmd) return;
    auto** dep_slot = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(cmd) + 0x40u);
    void* dep = *dep_slot;
    if (!dep) return;

    uintptr_t vt = 0;
    if (!eu4::SafeReadPod(reinterpret_cast<uintptr_t>(dep), vt) ||
        vt < g_eu4_base || vt >= g_eu4_base + g_eu4_image_size) {
        *dep_slot = nullptr;
        uint64_t total = g_bookmark_uaf_guarded.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (g_cfg.log_path[0] && total <= 8) {
            char buf[200];
            sprintf_s(buf, EU4_PERF_LOG_PREFIX " [BookmarkDiploUAFGuard] Blocked dangling history dep ptr (vt=0x%llX, total=%llu)",
                      static_cast<unsigned long long>(vt), static_cast<unsigned long long>(total));
            eng::log::AppendLinePath(g_cfg.log_path, buf);
        }
        return;
    }

    const bool  prev_failed = tl_bookmark_diplo_failed;
    void* const prev_target = tl_bookmark_diplo_target;
    tl_bookmark_diplo_failed = false;
    tl_bookmark_diplo_target = dep;
    ++tl_bookmark_diplo_depth;
    g_orig_bookmark_diplo(cmd, forward);
    --tl_bookmark_diplo_depth;
    if (tl_bookmark_diplo_failed) {
        *dep_slot = nullptr;
        uint64_t total = g_bookmark_uaf_guarded.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (g_cfg.log_path[0] && total <= 8) {
            char buf[200];
            sprintf_s(buf, EU4_PERF_LOG_PREFIX " [BookmarkDiploUAFGuard] Nulled deleted history dep slot after failed AddDependency (total=%llu)",
                      static_cast<unsigned long long>(total));
            eng::log::AppendLinePath(g_cfg.log_path, buf);
        }
    }
    tl_bookmark_diplo_target = prev_target;
    tl_bookmark_diplo_failed = prev_failed;
}

// Pure 0-RVA resolver for vanilla EU4 CDependency::OnDisable (relation.cpp:1247/1248).
// Vanilla iterates `[vassal + 0x19A0]` (support-independence linked list) while calling
// `UpdateCachedDiplomaticLists` (0x442FE0) inside the loop body, freeing the current node
// before `mov rax, [rbx + 0x10]` — a deterministic UAF + NULL-deref crash when >=2 nations
// support a subject's independence and its overlord is annexed.
bool ResolveSupportIndepGuard(uintptr_t eu4_base, SupportIndepGuardSpec& out) {
    out = SupportIndepGuardSpec{};
    if (!eu4_base || eu4::RVA_g_CountryMgr == 0u) return false;

    sig_engine::PeView pe;
    if (!pe.InitFromMappedImage(eu4_base, true)) return false;

    const uint32_t str1247_rva = pe.FindUniqueStringSuffixRdata("source\\relation.cpp:1247", 24u);
    if (!str1247_rva || !pe.text.ptr || pe.text.SpanSize() < 16u) return false;

    const uint8_t* const tb = pe.text.ptr;
    const uint32_t tva = pe.text.va;
    const uint32_t tsz = pe.text.SpanSize();

    uint32_t lea_rva = 0u;
    uint32_t lea_hits = 0u;
    for (uint32_t i = 0u; i + 7u <= tsz; ++i) {
        if (tb[i] == 0x48u && tb[i + 1u] == 0x8Du && tb[i + 2u] == 0x15u) {
            int32_t rel = 0;
            std::memcpy(&rel, tb + i + 3u, 4u);
            const int64_t tgt = static_cast<int64_t>(tva + i + 7u) + static_cast<int64_t>(rel);
            if (tgt == static_cast<int64_t>(str1247_rva)) {
                lea_rva = tva + i;
                ++lea_hits;
                if (lea_hits > 1u) return false;
            }
        }
    }
    if (lea_hits != 1u || !lea_rva) return false;

    uint32_t fn_beg = 0u, fn_end = 0u;
    if (!pe.LookupFunction(lea_rva, fn_beg, fn_end) || fn_beg >= lea_rva || (fn_end - fn_beg) < 0x200u) {
        return false;
    }

    const uint32_t pre_len = lea_rva - fn_beg;
    if (pre_len < 0x60u || pre_len > 0x200u) return false;
    const uint8_t* const fn_p = pe.RvaToPtr(fn_beg, pre_len);
    if (!fn_p) return false;

    uint32_t off_sup_list = 0u;
    uint32_t off_rel_tbl  = 0u;
    uint32_t off_sup_arr  = 0u;
    uint32_t off_sup_cnt  = 0u;
    uint32_t cancel_rva   = 0u;

    for (uint32_t i = 0u; i < pre_len; ) {
        const sig_x64::InsnInfo ins = sig_x64::DecodeInsn(fn_p + i, pre_len - i);
        if (ins.len == 0u) break;
        if (!off_sup_list && ins.len == 7u &&
            fn_p[i] == 0x48u && fn_p[i + 1u] == 0x8Bu && fn_p[i + 2u] == 0x9Eu) {
            std::memcpy(&off_sup_list, fn_p + i + 3u, 4u);
        } else if (!off_rel_tbl && ins.len == 7u &&
                   fn_p[i] == 0x48u && fn_p[i + 1u] == 0x8Bu && fn_p[i + 2u] == 0x82u) {
            std::memcpy(&off_rel_tbl, fn_p + i + 3u, 4u);
        } else if (!off_sup_arr && ins.len == 7u &&
                   fn_p[i] == 0x49u && fn_p[i + 1u] == 0x8Bu && fn_p[i + 2u] == 0x88u) {
            std::memcpy(&off_sup_arr, fn_p + i + 3u, 4u);
        } else if (!off_sup_cnt && ins.len == 7u &&
                   fn_p[i] == 0x49u && fn_p[i + 1u] == 0x63u && fn_p[i + 2u] == 0x90u) {
            std::memcpy(&off_sup_cnt, fn_p + i + 3u, 4u);
        } else if (ins.len == 2u && fn_p[i] == 0x33u && fn_p[i + 1u] == 0xC9u && i + 7u <= pre_len &&
                   fn_p[i + 2u] == 0xE8u) {
            int32_t rel = 0;
            std::memcpy(&rel, fn_p + i + 3u, 4u);
            const int64_t tgt = static_cast<int64_t>(fn_beg + i + 7u) + static_cast<int64_t>(rel);
            if (tgt > 0 && pe.IsTextRva(static_cast<uint32_t>(tgt))) {
                cancel_rva = static_cast<uint32_t>(tgt);
            }
        }
        i += ins.len;
    }
    if (!off_sup_list || !off_rel_tbl || !off_sup_arr || off_sup_cnt != off_sup_arr + 0x0Cu || !cancel_rva) {
        return false;
    }

    const uint32_t post_max = (fn_end - lea_rva > 0x180u) ? 0x180u : (fn_end - lea_rva);
    const uint8_t* const post_p = pe.RvaToPtr(lea_rva, post_max);
    if (!post_p) return false;

    uint32_t notify_rva    = 0u;
    uint32_t str1248_rva   = 0u;
    uint32_t off_23c8      = 0u;
    uint32_t upd_cache_rva = 0u;
    uint32_t off_28c0      = 0u;
    uint32_t upd_28c0_rva  = 0u;
    uint32_t uaf_off       = 0u;
    uint32_t dtor_rva      = 0u;
    uint32_t delete_rva    = 0u;
    uint32_t obj_size      = 0u;

    for (uint32_t i = 7u; i < post_max; ) {
        const sig_x64::InsnInfo ins = sig_x64::DecodeInsn(post_p + i, post_max - i);
        if (ins.len == 0u) break;

        if (!notify_rva && i <= 24u && ins.is_direct_call_rel32) {
            const int64_t tgt = static_cast<int64_t>(lea_rva + i + ins.len) + static_cast<int64_t>(ins.rel32);
            if (tgt > 0 && pe.IsTextRva(static_cast<uint32_t>(tgt))) {
                notify_rva = static_cast<uint32_t>(tgt);
            }
        }
        if (!str1248_rva && i <= 64u && ins.len == 7u &&
            post_p[i] == 0x48u && post_p[i + 1u] == 0x8Du && post_p[i + 2u] == 0x15u) {
            const int64_t tgt = static_cast<int64_t>(lea_rva + i + 7u) + static_cast<int64_t>(ins.disp32);
            if (tgt > 0 && pe.IsRdataRva(static_cast<uint32_t>(tgt), 18u)) {
                const uint8_t* sp = pe.RvaToPtr(static_cast<uint32_t>(tgt), 18u);
                if (sp && std::strstr(reinterpret_cast<const char*>(sp), "relation.cpp:1248") != nullptr) {
                    str1248_rva = static_cast<uint32_t>(tgt);
                }
            }
        }
        if (!upd_cache_rva && ins.len == 7u && i + 12u <= post_max &&
            post_p[i] == 0x48u && post_p[i + 1u] == 0x8Bu && post_p[i + 2u] == 0x89u && post_p[i + 7u] == 0xE8u) {
            uint32_t disp = 0u;
            int32_t rel = 0;
            std::memcpy(&disp, post_p + i + 3u, 4u);
            std::memcpy(&rel, post_p + i + 8u, 4u);
            const int64_t tgt = static_cast<int64_t>(lea_rva + i + 12u) + static_cast<int64_t>(rel);
            if (disp >= 0x1000u && disp < 0x10000u && tgt > 0 && pe.IsTextRva(static_cast<uint32_t>(tgt))) {
                off_23c8      = disp;
                upd_cache_rva = static_cast<uint32_t>(tgt);
            }
        }
        if (upd_cache_rva && !upd_28c0_rva && ins.len == 7u && i + 12u <= post_max &&
            post_p[i] == 0x48u && post_p[i + 1u] == 0x81u && post_p[i + 2u] == 0xC1u && post_p[i + 7u] == 0xE8u) {
            uint32_t disp = 0u;
            int32_t rel = 0;
            std::memcpy(&disp, post_p + i + 3u, 4u);
            std::memcpy(&rel, post_p + i + 8u, 4u);
            const int64_t tgt = static_cast<int64_t>(lea_rva + i + 12u) + static_cast<int64_t>(rel);
            if (disp >= 0x1000u && disp < 0x10000u && tgt > 0 && pe.IsTextRva(static_cast<uint32_t>(tgt))) {
                off_28c0     = disp;
                upd_28c0_rva = static_cast<uint32_t>(tgt);
            }
        }
        if (upd_28c0_rva && !uaf_off && ins.len == 4u && i + 10u <= post_max &&
            post_p[i] == 0x48u && post_p[i + 1u] == 0x8Bu && post_p[i + 2u] == 0x43u && post_p[i + 3u] == 0x10u &&
            post_p[i + 4u] == 0x48u && post_p[i + 5u] == 0x8Bu && post_p[i + 6u] == 0xD8u &&
            post_p[i + 7u] == 0x48u && post_p[i + 8u] == 0x85u && post_p[i + 9u] == 0xC0u) {
            uaf_off = i;
        }
        if (uaf_off && !dtor_rva && i >= uaf_off + 10u && ins.len == 4u && i + 40u <= post_max &&
            post_p[i] == 0x48u && post_p[i + 1u] == 0x8Bu && post_p[i + 2u] == 0x79u && post_p[i + 3u] == 0x08u &&
            post_p[i + 4u] == 0x48u && post_p[i + 5u] == 0x8Bu && post_p[i + 6u] == 0xCFu && post_p[i + 7u] == 0xE8u) {
            int32_t r_can = 0;
            std::memcpy(&r_can, post_p + i + 8u, 4u);
            if (static_cast<int64_t>(lea_rva + i + 12u) + r_can == static_cast<int64_t>(cancel_rva)) {
                uint32_t p = i + 12u;
                if (post_p[p] == 0x48u && post_p[p + 1u] == 0x85u && post_p[p + 2u] == 0xFFu) {
                    p += 3u;
                    if (post_p[p] == 0x0Fu && post_p[p + 1u] == 0x84u) p += 6u;
                    else if (post_p[p] == 0x74u) p += 2u;
                    else p = post_max;
                } else {
                    p = post_max;
                }
                if (p + 21u <= post_max &&
                    post_p[p] == 0x48u && post_p[p + 1u] == 0x8Bu && post_p[p + 2u] == 0xCFu && post_p[p + 3u] == 0xE8u &&
                    post_p[p + 8u] == 0xBAu &&
                    post_p[p + 13u] == 0x48u && post_p[p + 14u] == 0x8Bu && post_p[p + 15u] == 0xCFu && post_p[p + 16u] == 0xE8u) {
                    int32_t r_dtor = 0, r_del = 0;
                    std::memcpy(&r_dtor, post_p + p + 4u, 4u);
                    std::memcpy(&obj_size, post_p + p + 9u, 4u);
                    std::memcpy(&r_del, post_p + p + 17u, 4u);
                    const int64_t t_dtor = static_cast<int64_t>(lea_rva + p + 8u) + r_dtor;
                    const int64_t t_del  = static_cast<int64_t>(lea_rva + p + 21u) + r_del;
                    if (t_dtor > 0 && t_del > 0 && obj_size >= 0x20u && obj_size <= 0x200u &&
                        pe.IsTextRva(static_cast<uint32_t>(t_dtor)) && pe.IsTextRva(static_cast<uint32_t>(t_del))) {
                        dtor_rva   = static_cast<uint32_t>(t_dtor);
                        delete_rva = static_cast<uint32_t>(t_del);
                    }
                }
            }
        }
        i += ins.len;
    }
    if (!notify_rva || !str1248_rva || !off_23c8 || !upd_cache_rva || !off_28c0 || !upd_28c0_rva ||
        !uaf_off || !dtor_rva || !delete_rva || !obj_size) {
        return false;
    }

    out.fn_rva          = fn_beg;
    out.off_sup_list    = off_sup_list;
    out.off_rel_tbl     = off_rel_tbl;
    out.off_sup_arr     = off_sup_arr;
    out.off_sup_cnt     = off_sup_cnt;
    out.off_diplo_cache = off_23c8;
    out.off_28c0        = off_28c0;
    out.sup_obj_size    = obj_size;
    out.fn_cancel       = reinterpret_cast<FnSupCancel>(eu4_base + cancel_rva);
    out.fn_dtor         = reinterpret_cast<FnSupDtor>(eu4_base + dtor_rva);
    out.fn_delete       = reinterpret_cast<FnOpDeleteSized>(eu4_base + delete_rva);
    out.fn_notify       = reinterpret_cast<FnCtryNotifyRel>(eu4_base + notify_rva);
    out.fn_upd_cache    = reinterpret_cast<FnUpdateDiploCache>(eu4_base + upd_cache_rva);
    out.fn_upd_28c0     = reinterpret_cast<FnUpdateCtry28C0>(eu4_base + upd_28c0_rva);
    out.str_1247        = reinterpret_cast<const char*>(eu4_base + str1247_rva);
    out.str_1248        = reinterpret_cast<const char*>(eu4_base + str1248_rva);
    out.ready           = true;
    return true;
}

void __fastcall Hook_SupportIndepUAFGuard(void* dep, uint8_t a2, uint8_t cancel_sup) {
    if (!dep || cancel_sup == 0u || !g_sup_guard.ready || !g_eu4_base) {
        g_orig_dep_disable(dep, a2, cancel_sup);
        return;
    }

    uintptr_t cm = 0;
    if (!eu4::SafeReadPod(g_eu4_base + eu4::RVA_g_CountryMgr, cm) || !cm) {
        g_orig_dep_disable(dep, a2, cancel_sup);
        return;
    }

    uint64_t vassal_tag = 0;
    if (!eu4::SafeReadPod(reinterpret_cast<uintptr_t>(dep) + 0x18u, vassal_tag)) {
        g_orig_dep_disable(dep, a2, cancel_sup);
        return;
    }
    const int16_t vassal_cid = static_cast<int16_t>(vassal_tag >> 32);

    auto read_country = [&](int16_t cid) -> uintptr_t {
        uintptr_t c_arr = 0;
        int32_t c_cnt = 0;
        if (!eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array, c_arr) ||
            !eu4::SafeReadPod(cm + eu4::OFF_CountryMgr_Array + 0x0Cu, c_cnt) ||
            !c_arr || cid < 0 || cid >= c_cnt) {
            return 0u;
        }
        uintptr_t cptr = 0;
        if (!eu4::SafeReadPod(c_arr + static_cast<size_t>(cid) * 8u, cptr)) return 0u;
        return cptr;
    };

    const uintptr_t vassal = read_country(vassal_cid);
    if (!vassal) {
        g_orig_dep_disable(dep, a2, cancel_sup);
        return;
    }

    uintptr_t head = 0;
    if (!eu4::SafeReadPod(vassal + g_sup_guard.off_sup_list, head) || !head) {
        g_orig_dep_disable(dep, a2, cancel_sup);
        return;
    }

    // Drain the support-independence list safely from a stack snapshot BEFORE entering
    // vanilla's buggy linked-list loop (0xA6196D..0xA61AE1) that dereferences freed nodes.
    int32_t total_cancelled = 0;
    int32_t null_skipped = 0;
    uintptr_t prev_head = 0;
    for (int pass = 0; pass < 4; ++pass) {
        if (!eu4::SafeReadPod(vassal + g_sup_guard.off_sup_list, head) || !head) break;
        if (head == prev_head) break;
        prev_head = head;

        int16_t snap[128];
        int32_t n_snap = 0;
        uintptr_t node = head;
        while (node && n_snap < 128) {
            uint64_t stag = 0;
            uintptr_t next_node = 0;
            if (!eu4::SafeReadPod(node, stag)) break;
            snap[n_snap++] = static_cast<int16_t>(stag >> 32);
            if (!eu4::SafeReadPod(node + 0x10u, next_node) || next_node == node) break;
            node = next_node;
        }
        if (n_snap == 0) break;

        for (int32_t k = 0; k < n_snap; ++k) {
            const int16_t sup_cid = snap[k];
            const uintptr_t sup_c = read_country(sup_cid);
            if (!sup_c) continue;

            // Exact lookup matching 0xA61996..0xA619E3
            void* sup_rel = nullptr;
            uintptr_t rel_tbl = 0;
            if (eu4::SafeReadPod(sup_c + g_sup_guard.off_rel_tbl, rel_tbl) && rel_tbl) {
                const uintptr_t rel_ent = rel_tbl + static_cast<size_t>(vassal_cid) * 0x48u;
                uintptr_t diplo = 0;
                uint64_t ent_tag = 0;
                if (eu4::SafeReadPod(rel_ent, diplo) && diplo &&
                    eu4::SafeReadPod(rel_ent + 0x10u, ent_tag)) {
                    const int32_t want_cid = static_cast<int32_t>(static_cast<int16_t>(ent_tag >> 32));
                    uintptr_t arr_data = 0;
                    int32_t arr_cnt = 0;
                    if (eu4::SafeReadPod(diplo + g_sup_guard.off_sup_arr, arr_data) &&
                        eu4::SafeReadPod(diplo + g_sup_guard.off_sup_cnt, arr_cnt) &&
                        arr_data && arr_cnt > 0 && arr_cnt <= 4096) {
                        for (int32_t i = 0; i < arr_cnt; ++i) {
                            const uintptr_t elem = arr_data + static_cast<size_t>(i) * 16u;
                            int32_t ecid = -1;
                            uintptr_t eptr = 0;
                            if (eu4::SafeReadPod(elem, ecid) && ecid == want_cid &&
                                eu4::SafeReadPod(elem + 8u, eptr)) {
                                sup_rel = reinterpret_cast<void*>(eptr);
                                break;
                            }
                        }
                    }
                }
            }

            if (!sup_rel) {
                ++null_skipped;
                continue;
            }

            g_sup_guard.fn_cancel(sup_rel);
            g_sup_guard.fn_dtor(sup_rel);
            g_sup_guard.fn_delete(sup_rel, g_sup_guard.sup_obj_size);
            ++total_cancelled;

            // Exact 6 vanilla post-cancel updates (0xA619EC..0xA61AC9)
            if (const uintptr_t c1 = read_country(sup_cid)) {
                g_sup_guard.fn_notify(reinterpret_cast<void*>(c1), g_sup_guard.str_1247);
            }
            if (const uintptr_t c2 = read_country(vassal_cid)) {
                g_sup_guard.fn_notify(reinterpret_cast<void*>(c2), g_sup_guard.str_1248);
            }
            if (const uintptr_t c1 = read_country(sup_cid)) {
                uintptr_t sub1 = 0;
                if (eu4::SafeReadPod(c1 + g_sup_guard.off_diplo_cache, sub1) && sub1) {
                    g_sup_guard.fn_upd_cache(reinterpret_cast<void*>(sub1), 1u, 0u);
                }
            }
            if (const uintptr_t c2 = read_country(vassal_cid)) {
                uintptr_t sub2 = 0;
                if (eu4::SafeReadPod(c2 + g_sup_guard.off_diplo_cache, sub2) && sub2) {
                    g_sup_guard.fn_upd_cache(reinterpret_cast<void*>(sub2), 1u, 0u);
                }
            }
            if (const uintptr_t c1 = read_country(sup_cid)) {
                g_sup_guard.fn_upd_28c0(reinterpret_cast<void*>(c1 + g_sup_guard.off_28c0));
            }
            if (const uintptr_t c2 = read_country(vassal_cid)) {
                g_sup_guard.fn_upd_28c0(reinterpret_cast<void*>(c2 + g_sup_guard.off_28c0));
            }
        }
        if (n_snap < 128) break;
    }

    if (total_cancelled > 0 || null_skipped > 0) {
        const uint64_t total = g_sup_indep_guarded.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (g_cfg.log_path[0] && total <= 16u) {
            char buf[240];
            sprintf_s(buf, EU4_PERF_LOG_PREFIX " [SupportIndepUAFGuard] Safely drained subject support-independence list (vassal=%d, cancelled=%d, null_guarded=%d, total=%llu)",
                      static_cast<int>(vassal_cid), total_cancelled, null_skipped,
                      static_cast<unsigned long long>(total));
            eng::log::AppendLinePath(g_cfg.log_path, buf);
        }
    }

    // Now [vassal + 0x19A0] is empty so vanilla skips 0xA6196D..0xA61AE1 while preserving
    // original `cancel_sup` (r12b) for downstream 0xA61C80. If any ghost node remained,
    // pass 0 as a last-resort anti-crash guard.
    uintptr_t rem_head = 0;
    const uint8_t pass_flag = (eu4::SafeReadPod(vassal + g_sup_guard.off_sup_list, rem_head) && rem_head != 0u)
                                  ? 0u
                                  : cancel_sup;
    g_orig_dep_disable(dep, a2, pass_flag);
}

template <typename FnPtr>
inline bool SwapDataTableSlot(uintptr_t slot_rva, uintptr_t expected_rva, FnPtr detour, FnPtr* out_orig) {
    return ckit::gfx_dx9::SwapDataTableSlot(g_eu4_base, slot_rva, expected_rva, detour, out_orig);
}

template <typename FnPtr>
inline void RestoreDataTableSlot(uintptr_t slot_rva, FnPtr& orig) {
    ckit::gfx_dx9::RestoreDataTableSlot(g_eu4_base, slot_rva, orig);
}

}

bool InitRenderAccel(uintptr_t eu4_base, const RenderAccelConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    if (!eu4_base) return false;

    g_eu4_image_size = 0x4000000ULL;
    IMAGE_DOS_HEADER dos{};
    if (eu4::SafeReadPod(eu4_base, dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        dos.e_lfanew > 0 && dos.e_lfanew < 0x10000) {
        IMAGE_NT_HEADERS64 nt{};
        if (eu4::SafeReadPod(eu4_base + static_cast<uintptr_t>(dos.e_lfanew), nt) &&
            nt.Signature == IMAGE_NT_SIGNATURE && nt.OptionalHeader.SizeOfImage >= 0x100000u) {
            g_eu4_image_size = nt.OptionalHeader.SizeOfImage;
        }
    }

    if (cfg.enabled && cfg.d3d9_state_dedup) {
        g_shadow.InvalidateAll();
        bool inv_ok = true;
        inv_ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_Present,   eu4::RVA_Fn_GfxDX9_Present,   &Detour_Present,       &g_orig_present);
        inv_ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_CreateCtx, eu4::RVA_Fn_GfxDX9_CreateCtx, &Detour_CreateContext, &g_orig_create);
        inv_ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_Reset,     eu4::RVA_Fn_GfxDX9_Reset,     &Detour_Reset,         &g_orig_reset);

        bool ok = inv_ok;
        if (ok) {
            ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_SetScissor, eu4::RVA_Fn_GfxDX9_SetScissor, &Detour_SetScissorRect,    &g_orig_scissor);
            ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_SetIB,      eu4::RVA_Fn_GfxDX9_SetIB,      &Detour_SetIndexBuffer,    &g_orig_ib);
            ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_SetVB,      eu4::RVA_Fn_GfxDX9_SetVB,      &Detour_SetVertexBuffers,  &g_orig_vb);
            ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_SetConst,   eu4::RVA_Fn_GfxDX9_SetConst,   &Detour_SetShaderConstants,&g_orig_const);
            ok &= SwapDataTableSlot(eu4::RVA_GfxDX9_SetTex,     eu4::RVA_Fn_GfxDX9_SetTex,     &Detour_SetTexture,        &g_orig_tex);
        }
        if (!ok) {
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetTex,     g_orig_tex);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetConst,   g_orig_const);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetVB,      g_orig_vb);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetIB,      g_orig_ib);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetScissor, g_orig_scissor);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_Present,    g_orig_present);
            if (!cfg.disable_vsync_stall) {
                RestoreDataTableSlot(eu4::RVA_GfxDX9_Reset,     g_orig_reset);
                RestoreDataTableSlot(eu4::RVA_GfxDX9_CreateCtx, g_orig_create);
            } else {
                g_vsync_installed = (g_orig_create != nullptr || g_orig_reset != nullptr);
            }
        }
        g_d3d9_installed = ok;
    } else if (cfg.disable_vsync_stall) {
        bool v1 = SwapDataTableSlot(eu4::RVA_GfxDX9_CreateCtx, eu4::RVA_Fn_GfxDX9_CreateCtx, &Detour_CreateContext, &g_orig_create);
        bool v2 = SwapDataTableSlot(eu4::RVA_GfxDX9_Reset,     eu4::RVA_Fn_GfxDX9_Reset,     &Detour_Reset,         &g_orig_reset);
        g_vsync_installed = v1 || v2;
    }

    if (cfg.outliner_throttle) {
        g_outliner_installed = eu4::InstallNear5Typed(
            eu4_base, eu4::kProbeOutlinerUpdate, &Hook_OutlinerUpdate, &g_orig_outliner);
    }

    if (cfg.gov_mech_guard && eu4::RVA_Str_GovMechBg != 0) {
        g_govmech_guard_installed = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookGovMechUiGuard, &Hook_GovMechUiGuard, &g_orig_govmech);
    }

    if (cfg.diplo_uaf_guard) {
        g_diplo_uaf_guard_installed = eu4::InstallNear5Typed(
            eu4_base, eu4::kHookDiploAddActive, &Hook_DiploAddActiveGuard, &g_orig_diplo_add);
        if (g_diplo_uaf_guard_installed && eu4::kHookBookmarkDiploExec.rva != 0) {
            g_bookmark_uaf_guard_installed = eu4::InstallNear5Typed(
                eu4_base, eu4::kHookBookmarkDiploExec, &Hook_BookmarkDiploExec, &g_orig_bookmark_diplo);
        }
        if (ResolveSupportIndepGuard(eu4_base, g_sup_guard) && g_sup_guard.ready) {
            const uintptr_t addr = eu4_base + g_sup_guard.fn_rva;
            const uint8_t* fn_bytes = reinterpret_cast<const uint8_t*>(addr);
            const size_t near_len = sig_x64::AutoComputeNearLen(fn_bytes, 24u, 5u);
            const size_t abs_len  = sig_x64::AutoComputeNearLen(fn_bytes, 24u, 14u);
            void* orig = nullptr;
            if (near_len >= 5u &&
                eng::patch::InstallInlineAuto("SupportIndep_Disable",
                                              addr,
                                              near_len,
                                              abs_len ? abs_len : 15u,
                                              reinterpret_cast<void*>(&Hook_SupportIndepUAFGuard),
                                              &orig)) {
                g_orig_dep_disable = reinterpret_cast<FnDepDisable>(orig);
                g_sup_indep_guard_installed = true;
            }
        }
    }

    if (cfg.log_path[0]) {
        char buf[420];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [RenderAccel] D3D9StateDedup=%s (0B .text), OutlinerThrottle=%s (%ums), NoVSyncStall=%d, ObsCrashGuard=%s, DiploUAFGuard=%s, BookmarkUAFGuard=%s, SupportIndepUAFGuard=%s",
                  g_d3d9_installed ? "OK" : "OFF",
                  g_outliner_installed ? "OK" : "OFF",
                  cfg.outliner_min_ms,
                  cfg.disable_vsync_stall ? 1 : 0,
                  g_govmech_guard_installed ? "OK" : "OFF",
                  g_diplo_uaf_guard_installed ? "OK" : "OFF",
                  g_bookmark_uaf_guard_installed ? "OK" : "OFF",
                  g_sup_indep_guard_installed ? "OK" : "OFF");
        eng::log::AppendLinePath(cfg.log_path, buf);
    }

    return g_d3d9_installed || g_outliner_installed || g_govmech_guard_installed ||
           g_diplo_uaf_guard_installed || g_sup_indep_guard_installed;
}

void PreUnhookRenderAccel(bool process_terminating) {
    if (!process_terminating && g_eu4_base && (g_d3d9_installed || g_vsync_installed)) {
        if (g_d3d9_installed) {
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetScissor, g_orig_scissor);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetIB,      g_orig_ib);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetVB,      g_orig_vb);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetConst,   g_orig_const);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_SetTex,     g_orig_tex);
            RestoreDataTableSlot(eu4::RVA_GfxDX9_Present,    g_orig_present);
            g_d3d9_installed = false;
        }
        RestoreDataTableSlot(eu4::RVA_GfxDX9_CreateCtx,  g_orig_create);
        RestoreDataTableSlot(eu4::RVA_GfxDX9_Reset,      g_orig_reset);
        g_vsync_installed = false;
    }
}

void ShutdownRenderAccel(bool process_terminating) {
    PreUnhookRenderAccel(process_terminating);
    g_outliner_installed = false;
    g_govmech_guard_installed = false;
    g_diplo_uaf_guard_installed = false;
    g_sup_indep_guard_installed = false;
}

}
