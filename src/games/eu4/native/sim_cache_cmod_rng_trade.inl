using FnCModAdd              = void*(__fastcall*)(void* dst, const void* src);
using FnCModGetVal           = int32_t*(__fastcall*)(const void* mod, int32_t* out_val, int32_t mod_id);
using FnMt19937Next          = uint32_t(__fastcall*)(void* mt);
using FnIsTradeDownstream    = bool(__fastcall*)(void* rcx_unused, const void* cur_node, const void* target_node, const void* trade_sys);
using FnCtryRemoveTimedMods  = void(__fastcall*)(void* ctry, void* std_fn_pred);
using FnUpdateTrust          = void(__fastcall*)(void* self_ctry, uint64_t other_tag);
using FnOpinionProvScan      = void(__fastcall*)(int32_t* out_pids, const void* list_ptr, int32_t* out_sum, int32_t* out_extra, int32_t* out_cnt, uint64_t unused_arg6, uint64_t target_tag);
using FnGetDateYear          = int32_t(__fastcall*)(const int32_t* date_ptr);
using FnVecPushPtr           = void(__fastcall*)(void* vec_ptr, const void** pos, const void* const* elem);
using FnOpNewArr             = void*(__fastcall*)(size_t bytes);

bool g_w1_cmod_add_installed    = false;
bool g_w1_cmod_get_installed    = false;
bool g_w1_mt19937_installed     = false;
bool g_w1_trade_dag_installed   = false;
bool g_w1_ctry_prune_installed  = false;
bool g_w1_trust_installed       = false;
bool g_w1_opinion_installed     = false;
bool g_w1_has_avx2              = false;

FnCModAdd             g_orig_cmod_add         = nullptr;
FnCModGetVal          g_orig_cmod_getval      = nullptr;
FnMt19937Next         g_orig_mt19937          = nullptr;
FnIsTradeDownstream   g_orig_trade_downstream = nullptr;
FnCtryRemoveTimedMods g_orig_ctry_rm_mods     = nullptr;
FnUpdateTrust         g_orig_update_trust     = nullptr;
FnOpinionProvScan     g_orig_opinion_own      = nullptr;
FnOpinionProvScan     g_orig_opinion_subj     = nullptr;
FnGetDateYear         g_fn_w1_get_date_year   = nullptr;
FnVecPushPtr          g_fn_w1_vec_push_ptr    = nullptr;
FnOpNewArr            g_fn_w1_op_new_arr      = nullptr;

std::atomic<uint64_t> g_w1_cmod_add_fast{0};
std::atomic<uint64_t> g_w1_cmod_add_fbk{0};
std::atomic<uint64_t> g_w1_cmod_get_calls{0};
std::atomic<uint64_t> g_w1_mt19937_calls{0};
std::atomic<uint64_t> g_w1_trade_dag_hits{0};
std::atomic<uint64_t> g_w1_ctry_prune_calls{0};
std::atomic<uint64_t> g_w1_ctry_prune_skips{0};
std::atomic<uint64_t> g_w1_trust_calls{0};
std::atomic<uint64_t> g_w1_trust_skips{0};
std::atomic<uint64_t> g_w1_opinion_calls{0};
std::atomic<uint64_t> g_w1_opinion_hits{0};
std::atomic<uint64_t> g_w1_mismatches{0};

std::atomic<uint64_t> g_prov_owner_local_epoch{1};
std::atomic<const std::atomic<uint64_t>*> g_ext_prov_owner_dirty{nullptr};

__forceinline uint64_t GetCombinedProvOwnerEpoch() {
    uint64_t ep = g_prov_owner_local_epoch.load(std::memory_order_acquire);
    const std::atomic<uint64_t>* ext = g_ext_prov_owner_dirty.load(std::memory_order_acquire);
    if (ext) ep += ext->load(std::memory_order_acquire);
    return ep;
}

__forceinline int32_t FindPairI32KeyFast(const int32_t* pairs, int32_t count, int32_t needle) {
    if (count <= 8 || !g_w1_has_avx2) {
        for (int32_t i = 0; i < count; ++i) {
            if (pairs[static_cast<size_t>(i) * 2u] == needle) return i;
        }
        return -1;
    }
    return algo::bitset_simd::FindPairI32KeyAvx2(pairs, count, needle);
}

__forceinline void AppendModSrcPtr(uint8_t* dst, const void* src_void) noexcept {
    auto** msrc_end = *reinterpret_cast<const void***>(dst + 0x40);
    auto** msrc_cap = *reinterpret_cast<const void***>(dst + 0x48);
    if (msrc_end < msrc_cap) {
        *msrc_end = src_void;
        *reinterpret_cast<const void***>(dst + 0x40) = msrc_end + 1;
    } else {
        g_fn_w1_vec_push_ptr(dst + 0x38, msrc_end, &src_void);
    }
}

__forceinline bool GrowSparseDstCap(uint8_t* dst, int32_t*& dst_pairs, int32_t& dst_cap, int32_t dst_sz) noexcept {
    int32_t new_cap = dst_cap * 2;
    const int32_t min_cap = dst_sz + 1;
    if (min_cap > new_cap) new_cap = min_cap;
    if (new_cap <= 0 || new_cap > 0x0FFFFFFF) return false;
    auto* new_buf = reinterpret_cast<int32_t*>(g_fn_w1_op_new_arr(static_cast<size_t>(new_cap) * 8u));
    if (!new_buf) return false;
    if (dst_sz > 0 && dst_pairs) {
        std::memcpy(new_buf, dst_pairs, static_cast<size_t>(dst_sz) * 8u);
    }
    using FnArrFree = void(__fastcall*)(void*);
    auto* arr_vt = *reinterpret_cast<void* const* const*>(dst + 0x50);
    reinterpret_cast<FnArrFree>(arr_vt[2])(dst + 0x50);
    *reinterpret_cast<int32_t**>(dst + 0x58) = new_buf;
    *reinterpret_cast<int32_t*>(dst + 0x60)  = new_cap;
    dst_pairs = new_buf;
    dst_cap   = new_cap;
    return true;
}

void* __fastcall Hook_CModAdd(void* dst_void, const void* src_void) {
    if (!dst_void || !src_void || dst_void == src_void || g_cfg.verify_mode ||
        !g_fn_w1_vec_push_ptr || !g_fn_w1_op_new_arr) {
        return g_orig_cmod_add(dst_void, src_void);
    }
    auto* dst = reinterpret_cast<uint8_t*>(dst_void);
    const auto* src = reinterpret_cast<const uint8_t*>(src_void);

    const int32_t src_cnt = *reinterpret_cast<const int32_t*>(src + 0x64);
    if (src_cnt <= 0) {
        AppendModSrcPtr(dst, src_void);
        SC_HOT_INC(g_w1_cmod_add_fast);
        return dst_void;
    }

    const auto* src_pairs = *reinterpret_cast<const int32_t* const*>(src + 0x58);
    auto* dst_pairs       = *reinterpret_cast<int32_t* const*>(dst + 0x58);
    if (!src_pairs) {
        SC_HOT_INC(g_w1_cmod_add_fbk);
        return g_orig_cmod_add(dst_void, src_void);
    }

    const bool dst_dense = (dst[0x10] != 0);
    const bool src_dense = (src[0x10] != 0);
    constexpr int32_t kModSentinel = 0x286;

    int32_t dst_cap = *reinterpret_cast<const int32_t*>(dst + 0x60);
    int32_t dst_sz  = *reinterpret_cast<const int32_t*>(dst + 0x64);
    if (dst_sz < 0 || dst_cap < dst_sz || dst_sz > 0x00FFFFFF || src_cnt > 0x00FFFFFF || (dst_sz > 0 && !dst_pairs)) {
        SC_HOT_INC(g_w1_cmod_add_fbk);
        return g_orig_cmod_add(dst_void, src_void);
    }

    auto insert_sparse_pair = [&](int32_t id, int32_t val) -> bool {
        const int32_t pos = (dst_sz > 0) ? FindPairI32KeyFast(dst_pairs, dst_sz, id) : -1;
        if (pos >= 0) {
            dst_pairs[static_cast<size_t>(pos) * 2u + 1u] += val;
            return true;
        }
        if (dst_sz + 1 > dst_cap) {
            if (!GrowSparseDstCap(dst, dst_pairs, dst_cap, dst_sz) || !dst_pairs) {
                return false;
            }
        }
        dst_pairs[static_cast<size_t>(dst_sz) * 2u]      = id;
        dst_pairs[static_cast<size_t>(dst_sz) * 2u + 1u] = val;
        ++dst_sz;
        return true;
    };

    if (dst_dense) {
        if (!dst_pairs) {
            SC_HOT_INC(g_w1_cmod_add_fbk);
            return g_orig_cmod_add(dst_void, src_void);
        }
        const int32_t init_dst_sz = dst_sz;
        if (src_dense) {
            if (src_cnt > 2048) {
                SC_HOT_INC(g_w1_cmod_add_fbk);
                return g_orig_cmod_add(dst_void, src_void);
            }
            int32_t idx_buf[2048];
            const int32_t n_act = g_w1_has_avx2
                ? algo::bitset_simd::ExtractNonSentinelPairIndicesAvx2(src_pairs, src_cnt, kModSentinel, idx_buf)
                : algo::bitset_simd::ExtractNonSentinelPairIndicesScalar(src_pairs, src_cnt, kModSentinel, idx_buf);
            for (int32_t k = 0; k < n_act; ++k) {
                const int32_t idx = idx_buf[k];
                const int32_t id  = src_pairs[static_cast<size_t>(idx) * 2u];
                const int32_t val = (id >= 0 && id <= kModSentinel)
                    ? src_pairs[static_cast<size_t>(id) * 2u + 1u]
                    : src_pairs[static_cast<size_t>(idx) * 2u + 1u];
                if (static_cast<uint32_t>(id) < static_cast<uint32_t>(kModSentinel)) {
                    dst_pairs[static_cast<size_t>(id) * 2u]      = id;
                    dst_pairs[static_cast<size_t>(id) * 2u + 1u] += val;
                } else {
                    if (!insert_sparse_pair(id, val)) break;
                }
            }
        } else {
            for (int32_t i = 0; i < src_cnt; ++i) {
                const int32_t id = src_pairs[static_cast<size_t>(i) * 2u];
                if (id == kModSentinel) continue;
                const int32_t val = src_pairs[static_cast<size_t>(i) * 2u + 1u];
                if (static_cast<uint32_t>(id) < static_cast<uint32_t>(kModSentinel)) {
                    dst_pairs[static_cast<size_t>(id) * 2u]      = id;
                    dst_pairs[static_cast<size_t>(id) * 2u + 1u] += val;
                } else {
                    if (!insert_sparse_pair(id, val)) break;
                }
            }
        }
        if (dst_sz != init_dst_sz) {
            *reinterpret_cast<int32_t*>(dst + 0x64) = dst_sz;
        }
        AppendModSrcPtr(dst, src_void);
        SC_HOT_INC(g_w1_cmod_add_fast);
        return dst_void;
    }

    if (src_dense) {
        if (src_cnt > 2048) {
            SC_HOT_INC(g_w1_cmod_add_fbk);
            return g_orig_cmod_add(dst_void, src_void);
        }
        int32_t idx_buf[2048];
        const int32_t n_act = g_w1_has_avx2
            ? algo::bitset_simd::ExtractNonSentinelPairIndicesAvx2(src_pairs, src_cnt, kModSentinel, idx_buf)
            : algo::bitset_simd::ExtractNonSentinelPairIndicesScalar(src_pairs, src_cnt, kModSentinel, idx_buf);
        for (int32_t k = 0; k < n_act; ++k) {
            const int32_t idx = idx_buf[k];
            const int32_t id  = src_pairs[static_cast<size_t>(idx) * 2u];
            const int32_t val = (id >= 0 && id <= kModSentinel)
                ? src_pairs[static_cast<size_t>(id) * 2u + 1u]
                : src_pairs[static_cast<size_t>(idx) * 2u + 1u];
            if (!insert_sparse_pair(id, val)) break;
        }
    } else {
        for (int32_t i = 0; i < src_cnt; ++i) {
            const int32_t id = src_pairs[static_cast<size_t>(i) * 2u];
            if (id == kModSentinel) continue;
            const int32_t val = src_pairs[static_cast<size_t>(i) * 2u + 1u];
            if (!insert_sparse_pair(id, val)) break;
        }
    }

    *reinterpret_cast<int32_t*>(dst + 0x64) = dst_sz;
    AppendModSrcPtr(dst, src_void);
    SC_HOT_INC(g_w1_cmod_add_fast);
    return dst_void;
}

__declspec(noinline) int32_t* Hook_CModGetVal_Verify(const void* mod_void, int32_t* out_val, int32_t mod_id) {
    int32_t orig_v = 0;
    g_orig_cmod_getval(mod_void, &orig_v, mod_id);
    if (orig_v != *out_val) {
        LogSimVerifyMismatch(g_w1_mismatches, 1u,
            "W1_CModGet mod_id=%d fast=%d orig=%d", mod_id, *out_val, orig_v);
        *out_val = orig_v;
    }
    return out_val;
}

alignas(64) uint8_t     g_mod_has_clamp[88]{};
std::atomic<uintptr_t>  g_mod_clamp_tbl{0};
std::atomic<uint8_t>    g_mod_clamp_build_lock{0};

__declspec(noinline) void BuildModClampBitmask(uintptr_t def_tbl) noexcept {
    if (!def_tbl) return;
    uint8_t exp = 0u;
    if (!g_mod_clamp_build_lock.compare_exchange_strong(exp, 1u, std::memory_order_acq_rel)) {
        return;
    }
    if (g_mod_clamp_tbl.load(std::memory_order_relaxed) != def_tbl) {
        uint8_t local[88]{};
        for (uint32_t id = 0u; id < 0x286u; ++id) {
            void* clamp_obj = *reinterpret_cast<void* const*>(def_tbl + static_cast<uint64_t>(id) * 96ULL + 0x40ULL);
            if (clamp_obj != nullptr) {
                local[id >> 3] |= static_cast<uint8_t>(1u << (id & 7u));
            }
        }
        std::memcpy(g_mod_has_clamp, local, sizeof(local));
        g_mod_clamp_tbl.store(def_tbl, std::memory_order_release);
    }
    g_mod_clamp_build_lock.store(0u, std::memory_order_release);
}

int32_t* __fastcall Hook_CModGetVal(const void* mod_void, int32_t* out_val, int32_t mod_id) {
    if (!mod_void || !out_val || mod_id < 0) {
        return g_orig_cmod_getval(mod_void, out_val, mod_id);
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w1_cmod_get_calls);
    const auto* mb = reinterpret_cast<const uint8_t*>(mod_void);
    const auto* pairs = *reinterpret_cast<const int32_t* const*>(mb + 0x58);
    int32_t raw = 0;
    if (mb[0x10] != 0 && mod_id <= 0x286) {
        if (pairs) raw = pairs[static_cast<int64_t>(mod_id) * 2 + 1];
    } else {
        const int32_t sz = *reinterpret_cast<const int32_t*>(mb + 0x64);
        if (sz > 0 && pairs) {
            const int32_t pos = FindPairI32KeyFast(pairs, sz, mod_id);
            if (pos >= 0) raw = pairs[static_cast<int64_t>(pos) * 2 + 1];
        }
    }

    const uintptr_t def_tbl = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_ModDefTable);
    if (static_cast<uint32_t>(mod_id) < 0x286u && def_tbl != 0u) {
        if (g_mod_clamp_tbl.load(std::memory_order_acquire) != def_tbl) {
            BuildModClampBitmask(def_tbl);
        }
        if (g_mod_clamp_tbl.load(std::memory_order_acquire) == def_tbl &&
            (g_mod_has_clamp[static_cast<uint32_t>(mod_id) >> 3] & (1u << (mod_id & 7))) == 0u) {
            *out_val = raw;
            if (g_cfg.verify_mode) {
                return Hook_CModGetVal_Verify(mod_void, out_val, mod_id);
            }
            return out_val;
        }
    }
    void* clamp_obj = def_tbl
        ? *reinterpret_cast<void* const*>(def_tbl + static_cast<uint64_t>(static_cast<uint32_t>(mod_id)) * 96ULL + 0x40ULL)
        : nullptr;
    if (clamp_obj) {
        using FnClamp = void(__fastcall*)(void*, int32_t*, const void*, const int32_t*);
        auto* vt = *reinterpret_cast<void* const* const*>(clamp_obj);
        reinterpret_cast<FnClamp>(vt[1])(clamp_obj, out_val, mod_void, &raw);
    } else {
        *out_val = raw;
    }

    if (g_cfg.verify_mode) {
        return Hook_CModGetVal_Verify(mod_void, out_val, mod_id);
    }
    return out_val;
}

uint32_t __fastcall Hook_Mt19937Next_Cold(void* mt_void) {
    if (!mt_void) return g_orig_mt19937 ? g_orig_mt19937(mt_void) : 0u;
    auto* state = reinterpret_cast<int32_t*>(mt_void);
    auto* idx   = reinterpret_cast<int32_t*>(reinterpret_cast<uint8_t*>(mt_void) + 0x9C0);
    const int32_t cur_idx = *idx;
    if (static_cast<uint32_t>(cur_idx) >= 624u) {
        return g_orig_mt19937 ? g_orig_mt19937(mt_void) : 0u;
    }
    if (g_cfg.log_bench) g_w1_mt19937_calls.fetch_add(624u, std::memory_order_relaxed);
    return eng::cw::Mt19937NextFast(state, idx, g_w1_has_avx2);
}

// LTCG-safe W^X stub for MT19937_Next (+0x14C71B0):
// Callers in eu4.exe (+0xBC9E7, +0xBF6D0, +0x12DD37, +0x12E2A0) keep XMM0/XMM1 live across call 0x14C71B0.
// Fast path (623/624 calls, 1 <= cur_idx < 624): pure GPR leaf (0 XMM regs, 0 stack ops, clobbers only {RAX,RDX,R8,R9}).
// Cold path (1/624 twist or null/oob): saves R10, R11, XMM0..XMM5 with 16B stack alignment + 0x20 shadow space
// around calling Hook_Mt19937Next_Cold (which runs AVX2 twist + vzeroupper).
void* EmitMt19937NextStub() {
    auto* buf = reinterpret_cast<uint8_t*>(perf_hook::AllocNearStub(224));
    if (!buf) return nullptr;
    size_t n = 0;
    auto b   = [&](uint8_t v)  { buf[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(buf + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(buf + n, &v, 8); n += 8; };

    b(0x48); b(0x85); b(0xC9);                      // test rcx, rcx
    const size_t jz1 = n; b(0x74); b(0x00);         // je cold_path
    b(0x8B); b(0x91); u32(0x9C0u);                  // mov edx, dword ptr [rcx + 0x9C0]
    b(0x85); b(0xD2);                               // test edx, edx
    const size_t jz2 = n; b(0x74); b(0x00);         // je cold_path (cur_idx == 0 -> twist)
    b(0x81); b(0xFA); u32(624u);                    // cmp edx, 624
    const size_t jae = n; b(0x73); b(0x00);         // jae cold_path

    // Fast path (623/624 calls): bit-exact Clausewitz MT19937 tempering (signed sar >> 11, >> 18)
    b(0x8B); b(0x04); b(0x91);                      // mov eax, dword ptr [rcx + rdx*4]
    b(0x41); b(0x89); b(0xC0);                      // mov r8d, eax
    b(0x41); b(0xC1); b(0xF8); b(0x0B);             // sar r8d, 11
    b(0x44); b(0x31); b(0xC0);                      // xor eax, r8d
    b(0x41); b(0x89); b(0xC0);                      // mov r8d, eax
    b(0x41); b(0x81); b(0xE0); u32(0xFF3A58ADu);    // and r8d, 0xFF3A58AD
    b(0x41); b(0xC1); b(0xE0); b(0x07);             // shl r8d, 7
    b(0x44); b(0x31); b(0xC0);                      // xor eax, r8d
    b(0x41); b(0x89); b(0xC0);                      // mov r8d, eax
    b(0x41); b(0x81); b(0xE0); u32(0xFFFFDF8Cu);    // and r8d, 0xFFFFDF8C
    b(0x41); b(0xC1); b(0xE0); b(0x0F);             // shl r8d, 15
    b(0x44); b(0x31); b(0xC0);                      // xor eax, r8d
    b(0x41); b(0x89); b(0xC0);                      // mov r8d, eax
    b(0x41); b(0xC1); b(0xF8); b(0x12);             // sar r8d, 18
    b(0x44); b(0x31); b(0xC0);                      // xor eax, r8d
    b(0xFF); b(0xC2);                               // inc edx
    b(0x45); b(0x31); b(0xC9);                      // xor r9d, r9d
    b(0x81); b(0xFA); u32(624u);                    // cmp edx, 624
    b(0x41); b(0x0F); b(0x44); b(0xD1);             // cmove edx, r9d
    b(0x89); b(0x91); u32(0x9C0u);                  // mov dword ptr [rcx + 0x9C0], edx
    b(0xC3);                                        // ret

    const size_t cold = n;
    buf[jz1 + 1] = static_cast<uint8_t>(cold - (jz1 + 2));
    buf[jz2 + 1] = static_cast<uint8_t>(cold - (jz2 + 2));
    buf[jae + 1] = static_cast<uint8_t>(cold - (jae + 2));

    // Cold path: preserve R10, R11, XMM0..XMM5; maintain 16B stack alignment + 0x20 shadow space
    b(0x41); b(0x52);                               // push r10
    b(0x41); b(0x53);                               // push r11
    b(0x48); b(0x81); b(0xEC); u32(0x88u);          // sub rsp, 0x88
    b(0xF3); b(0x0F); b(0x7F); b(0x44); b(0x24); b(0x20); // movdqu [rsp+0x20], xmm0
    b(0xF3); b(0x0F); b(0x7F); b(0x4C); b(0x24); b(0x30); // movdqu [rsp+0x30], xmm1
    b(0xF3); b(0x0F); b(0x7F); b(0x54); b(0x24); b(0x40); // movdqu [rsp+0x40], xmm2
    b(0xF3); b(0x0F); b(0x7F); b(0x5C); b(0x24); b(0x50); // movdqu [rsp+0x50], xmm3
    b(0xF3); b(0x0F); b(0x7F); b(0x64); b(0x24); b(0x60); // movdqu [rsp+0x60], xmm4
    b(0xF3); b(0x0F); b(0x7F); b(0x6C); b(0x24); b(0x70); // movdqu [rsp+0x70], xmm5
    b(0x48); b(0xB8); u64(reinterpret_cast<uint64_t>(&Hook_Mt19937Next_Cold));
    b(0xFF); b(0xD0);                               // call rax
    b(0xF3); b(0x0F); b(0x6F); b(0x44); b(0x24); b(0x20); // movdqu xmm0, [rsp+0x20]
    b(0xF3); b(0x0F); b(0x6F); b(0x4C); b(0x24); b(0x30); // movdqu xmm1, [rsp+0x30]
    b(0xF3); b(0x0F); b(0x6F); b(0x54); b(0x24); b(0x40); // movdqu xmm2, [rsp+0x40]
    b(0xF3); b(0x0F); b(0x6F); b(0x5C); b(0x24); b(0x50); // movdqu xmm3, [rsp+0x50]
    b(0xF3); b(0x0F); b(0x6F); b(0x64); b(0x24); b(0x60); // movdqu xmm4, [rsp+0x60]
    b(0xF3); b(0x0F); b(0x6F); b(0x6C); b(0x24); b(0x70); // movdqu xmm5, [rsp+0x70]
    b(0x48); b(0x81); b(0xC4); u32(0x88u);          // add rsp, 0x88
    b(0x41); b(0x5B);                               // pop r11
    b(0x41); b(0x5A);                               // pop r10
    b(0xC3);                                        // ret

    FlushInstructionCache(GetCurrentProcess(), buf, n);
    return buf;
}

constexpr int32_t kMaxTradeDagNodes = 512;
// Double-buffered immutable publication so lockless readers NEVER observe in-place memset/rebuild!
struct TradeDagMatrix {
    uint64_t    ready_epoch = 0;
    const void* trade_sys   = nullptr;
    uintptr_t   nodes_base  = 0;
    int32_t     node_cnt    = 0;
    bool        valid       = false;
    uint64_t    reach[kMaxTradeDagNodes][kMaxTradeDagNodes / 64]{};
};
TradeDagMatrix                    g_trade_dag_bufs[2]{};
uint32_t                          g_trade_dag_write_idx = 0;
std::atomic<const TradeDagMatrix*> g_trade_dag_pub{nullptr};
SRWLOCK                           g_trade_dag_lock = SRWLOCK_INIT;

const TradeDagMatrix* EnsureTradeDagBuilt(const void* trade_sys, uintptr_t nodes_base, int32_t node_cnt) {
    const uint64_t ses = g_session_epoch.load(std::memory_order_acquire) + 1ULL;
    const TradeDagMatrix* cur = g_trade_dag_pub.load(std::memory_order_acquire);
    if (cur && cur->ready_epoch == ses && cur->trade_sys == trade_sys &&
        cur->nodes_base == nodes_base && cur->node_cnt == node_cnt) {
        return cur->valid ? cur : nullptr;
    }

    AcquireSRWLockExclusive(&g_trade_dag_lock);
    cur = g_trade_dag_pub.load(std::memory_order_relaxed);
    if (cur && cur->ready_epoch == ses && cur->trade_sys == trade_sys &&
        cur->nodes_base == nodes_base && cur->node_cnt == node_cnt) {
        const TradeDagMatrix* res = cur->valid ? cur : nullptr;
        ReleaseSRWLockExclusive(&g_trade_dag_lock);
        return res;
    }

    TradeDagMatrix& dst = g_trade_dag_bufs[g_trade_dag_write_idx & 1u];
    g_trade_dag_write_idx ^= 1u;
    dst.ready_epoch = ses;
    dst.trade_sys   = trade_sys;
    dst.nodes_base  = nodes_base;
    dst.node_cnt    = node_cnt;
    dst.valid       = false;

    if (nodes_base && node_cnt > 0 && node_cnt <= kMaxTradeDagNodes) {
        std::memset(dst.reach, 0, sizeof(dst.reach));
        bool ok = true;
        const int32_t words = (node_cnt + 63) >> 6;
        for (int32_t i = 0; i < node_cnt && ok; ++i) {
            dst.reach[i][i >> 6] |= (1ULL << (i & 63));
            const auto* node = reinterpret_cast<const uint8_t*>(nodes_base + static_cast<size_t>(i) * 0x138u);
            const auto* def  = *reinterpret_cast<const uint8_t* const*>(node + 0xA8);
            if (!def) continue;
            const uintptr_t lbeg = *reinterpret_cast<const uintptr_t*>(def + 0x98);
            const uintptr_t lend = *reinterpret_cast<const uintptr_t*>(def + 0xA0);
            if (!lbeg || lend <= lbeg) continue;
            const size_t nlinks = (lend - lbeg) / 0x78u;
            for (size_t k = 0; k < nlinks; ++k) {
                const auto* tgt_def = *reinterpret_cast<const uint8_t* const*>(lbeg + k * 0x78u + 0x30u);
                if (!tgt_def) { ok = false; break; }
                const int32_t tid = *reinterpret_cast<const int32_t*>(tgt_def + 0xD8);
                if (tid <= 0 || tid >= node_cnt) { ok = false; break; }
                dst.reach[i][tid >> 6] |= (1ULL << (tid & 63));
            }
        }
        if (ok) {
            for (int32_t k = 0; k < node_cnt; ++k) {
                const uint32_t kw = static_cast<uint32_t>(k) >> 6;
                const uint64_t km = 1ULL << (static_cast<uint32_t>(k) & 63u);
                for (int32_t i = 0; i < node_cnt; ++i) {
                    if (dst.reach[i][kw] & km) {
                        for (int32_t w = 0; w < words; ++w) {
                            dst.reach[i][w] |= dst.reach[k][w];
                        }
                    }
                }
            }
            dst.valid = true;
        }
    }
    g_trade_dag_pub.store(&dst, std::memory_order_release);
    const TradeDagMatrix* res = dst.valid ? &dst : nullptr;
    ReleaseSRWLockExclusive(&g_trade_dag_lock);
    return res;
}

thread_local int tl_w1_tdag_verifying = 0;

bool __fastcall Hook_IsTradeNodeDownstream(void* rcx_unused, const void* cur_node, const void* target_node, const void* trade_sys) {
    if (tl_w1_tdag_verifying > 0) {
        return g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
    }
    if (cur_node == target_node) return true;
    if (!cur_node || !target_node || !trade_sys) {
        return g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
    }
    const auto* ts = reinterpret_cast<const uint8_t*>(trade_sys);
    const uintptr_t base = *reinterpret_cast<const uintptr_t*>(ts + 0x18);
    const int32_t   cnt  = *reinterpret_cast<const int32_t*>(ts + 0x24);
    const uintptr_t ucur = reinterpret_cast<uintptr_t>(cur_node);
    const uintptr_t utgt = reinterpret_cast<uintptr_t>(target_node);
    if (!base || cnt <= 0 || cnt > kMaxTradeDagNodes || ucur < base || utgt < base) {
        return g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
    }
    const size_t dcur = static_cast<size_t>(ucur - base);
    const size_t dtgt = static_cast<size_t>(utgt - base);
    const size_t sc   = dcur / 0x138u;
    const size_t st   = dtgt / 0x138u;
    if (sc * 0x138u != dcur || st * 0x138u != dtgt ||
        sc >= static_cast<size_t>(cnt) || st >= static_cast<size_t>(cnt)) {
        return g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
    }
    const TradeDagMatrix* dag = EnsureTradeDagBuilt(trade_sys, base, cnt);
    if (!dag) {
        return g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
    }
    const bool res = ((dag->reach[sc][st >> 6] >> (st & 63u)) & 1ULL) != 0ULL;
    SC_HOT_INC(g_w1_trade_dag_hits);
    if (g_cfg.verify_mode) {
        ++tl_w1_tdag_verifying;
        const bool orig = g_orig_trade_downstream(rcx_unused, cur_node, target_node, trade_sys);
        --tl_w1_tdag_verifying;
        if (orig != res) {
            LogSimVerifyMismatch(g_w1_mismatches, 1u,
                "W1_TradeDAG sc=%zu st=%zu fast=%d orig=%d", sc, st, res ? 1 : 0, orig ? 1 : 0);
            return orig;
        }
    }
    return res;
}

struct alignas(64) CtryPruneSlot {
    std::atomic<uint32_t> seq{0};
    uint32_t  cached_mod_ep = 0;
    uintptr_t head          = 0;
    uintptr_t tail          = 0;
    uint64_t  cached_ses    = 0;
    int32_t   min_expiry    = INT32_MAX;
};
constexpr uint32_t kWave1MaxCountries = 4096u;
CtryPruneSlot g_ctry_prune_slots[kWave1MaxCountries]{};

__forceinline void DestroyMsvcStdFunction(void* fn_obj) {
    auto** impl_slot = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(fn_obj) + 0x38u);
    void* impl = *impl_slot;
    if (impl) {
        using FnDeleteThis = void(__fastcall*)(void*, uint8_t);
        auto* vt = *reinterpret_cast<void* const* const*>(impl);
        reinterpret_cast<FnDeleteThis>(vt[4])(impl, (impl != fn_obj) ? 1u : 0u);
        *impl_slot = nullptr;
    }
}

void __fastcall Hook_CtryRemoveTimedMods(void* ctry_void, void* std_fn_pred) {
    if (!ctry_void || !std_fn_pred || g_cfg.verify_mode) {
        NotifyCtryModRemovedCallbacks(ctry_void);
        g_orig_ctry_rm_mods(ctry_void, std_fn_pred);
        NotifyCtryModRemovedCallbacks(ctry_void);
        return;
    }
    auto* cb = reinterpret_cast<const uint8_t*>(ctry_void);
    const uintptr_t head = *reinterpret_cast<const uintptr_t*>(cb + 0x1F0);
    if (head == 0ULL) {
        SC_HOT_INC(g_w1_ctry_prune_calls);
        SC_HOT_INC(g_w1_ctry_prune_skips);
        DestroyMsvcStdFunction(std_fn_pred);
        return;
    }

    void* impl = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(std_fn_pred) + 0x38u);
    const uintptr_t expected_vtbl = g_eu4_base + eu4::RVA_Vtbl_CountryModExpPred;
    if (!impl || *reinterpret_cast<const uintptr_t*>(impl) != expected_vtbl) {
        NotifyCtryModRemovedCallbacks(ctry_void);
        g_orig_ctry_rm_mods(ctry_void, std_fn_pred);
        NotifyCtryModRemovedCallbacks(ctry_void);
        return;
    }

    SC_HOT_INC(g_w1_ctry_prune_calls);
    const int32_t* p_cur_date = *reinterpret_cast<const int32_t* const*>(reinterpret_cast<const uint8_t*>(impl) + 0x08u);
    if (!p_cur_date) {
        NotifyCtryModRemovedCallbacks(ctry_void);
        g_orig_ctry_rm_mods(ctry_void, std_fn_pred);
        NotifyCtryModRemovedCallbacks(ctry_void);
        return;
    }
    const int32_t cur_date = *p_cur_date;
    const uint64_t tag = *reinterpret_cast<const uint64_t*>(cb + 0x20);
    const int32_t cid  = static_cast<int32_t>(static_cast<int16_t>(tag >> 32));
    const uintptr_t tail = *reinterpret_cast<const uintptr_t*>(cb + 0x1F8);
    const uint64_t ses = g_session_epoch.load(std::memory_order_acquire) + 1ULL;

    if (cid >= 0 && static_cast<uint32_t>(cid) < kWave1MaxCountries) {
        CtryPruneSlot& sl = g_ctry_prune_slots[cid];
        const uint32_t mod_ep = GetCountryModEpoch(static_cast<int16_t>(cid));
        const uint32_t sq1 = sl.seq.load(std::memory_order_acquire);
        if ((sq1 & 1u) == 0u) {
            const uint64_t  c_ses = sl.cached_ses;
            const uint32_t  c_mep = sl.cached_mod_ep;
            const uintptr_t c_hd  = sl.head;
            const uintptr_t c_tl  = sl.tail;
            const int32_t   c_min = sl.min_expiry;
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t sq2 = sl.seq.load(std::memory_order_relaxed);
            if (sq1 == sq2 && c_ses == ses && c_mep == mod_ep &&
                c_hd == head && c_tl == tail && cur_date < c_min) {
                SC_HOT_INC(g_w1_ctry_prune_skips);
                DestroyMsvcStdFunction(std_fn_pred);
                return;
            }
        }

        int32_t min_exp = INT32_MAX;
        bool any_expired = false;
        const uint8_t* node = reinterpret_cast<const uint8_t*>(head);
        uint32_t guard = 0;
        while (node && ++guard <= 2048u) {
            const auto* mod = *reinterpret_cast<const uint8_t* const*>(node);
            if (mod) {
                const int32_t exp = *reinterpret_cast<const int32_t*>(mod + 0x44);
                if (cur_date >= exp) {
                    if (g_fn_w1_get_date_year && g_fn_w1_get_date_year(&exp) > 1) {
                        any_expired = true;
                        break;
                    }
                } else if (exp < min_exp) {
                    min_exp = exp;
                }
            }
            node = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
        }
        if (guard > 2048u) any_expired = true;

        uint32_t expected_sq = sl.seq.load(std::memory_order_relaxed);
        if (!any_expired) {
            if ((expected_sq & 1u) == 0u &&
                sl.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
                sl.head          = head;
                sl.tail          = tail;
                sl.min_expiry    = min_exp;
                sl.cached_mod_ep = mod_ep;
                sl.cached_ses    = ses;
                sl.seq.store(expected_sq + 2u, std::memory_order_release);
            }
            SC_HOT_INC(g_w1_ctry_prune_skips);
            DestroyMsvcStdFunction(std_fn_pred);
            return;
        }
        if ((expected_sq & 1u) == 0u &&
            sl.seq.compare_exchange_strong(expected_sq, expected_sq + 1u, std::memory_order_acq_rel)) {
            sl.cached_ses = 0ULL;
            sl.seq.store(expected_sq + 2u, std::memory_order_release);
        }
    }

    NotifyCtryModRemovedCallbacks(ctry_void);
    g_orig_ctry_rm_mods(ctry_void, std_fn_pred);
    NotifyCtryModRemovedCallbacks(ctry_void);
}

void __fastcall Hook_UpdateTrust(void* self_void, uint64_t other_tag) {
    if (!self_void) {
        g_orig_update_trust(self_void, other_tag);
        return;
    }
    SC_HOT_INC(g_w1_trust_calls);

    const uint8_t o_val = static_cast<uint8_t>(other_tag >> 56);
    const uint8_t o_typ = static_cast<uint8_t>(other_tag >> 48);
    if (o_val == 0u || o_typ == 7u) {
        SC_HOT_INC(g_w1_trust_skips);
        return;
    }
    const int16_t o_cid = static_cast<int16_t>(other_tag >> 32);
    const auto* self = reinterpret_cast<const uint8_t*>(self_void);
    const int16_t s_cid = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(self + 0x20)) >> 32);
    const int32_t excl0 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl0);
    const int32_t excl1 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl1);
    const int32_t excl2 = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_g_TagExcl2);
    if (o_cid == excl0 || o_cid == excl1 || o_cid == excl2) {
        SC_HOT_INC(g_w1_trust_skips);
        return;
    }

    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    const auto* carr = cm ? *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array) : nullptr;
    const int32_t ccnt = cm ? *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C) : 0;
    if (!carr || o_cid < 0 || o_cid >= ccnt || s_cid < 0 || s_cid >= ccnt || !carr[o_cid]) {
        g_orig_update_trust(self_void, other_tag);
        return;
    }
    const uint8_t* other = carr[o_cid];
    const auto* rel_base = *reinterpret_cast<const uint8_t* const*>(other + 0x1510);
    if (!rel_base) {
        g_orig_update_trust(self_void, other_tag);
        return;
    }
    const uint8_t* rel = rel_base + static_cast<size_t>(static_cast<int32_t>(s_cid)) * 72u;
    const int32_t trust = static_cast<int32_t>(rel[0x1E]);
    const int32_t base_trust = *reinterpret_cast<const int32_t*>(g_eu4_base + eu4::RVA_Defines_BaseTrust);

    bool can_skip = false;
    if (trust == base_trust && o_cid != s_cid &&
        s_cid != excl0 && s_cid != excl1 && s_cid != excl2) {
        const int16_t s_ov = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(self + 0x18F0)) >> 32);
        const int16_t o_ov = static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(other + 0x18F0)) >> 32);
        if (s_ov != o_cid && o_ov != s_cid) {
            bool hit = false;
            const auto* a1548 = *reinterpret_cast<const uint8_t* const*>(self + 0x1548);
            const int32_t c1554 = *reinterpret_cast<const int32_t*>(self + 0x1554);
            for (int32_t i = 0; i < c1554; ++i) {
                if (*reinterpret_cast<const int32_t*>(a1548 + static_cast<size_t>(i) * 16u) == static_cast<int32_t>(o_cid)) {
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                const auto* node = *reinterpret_cast<const uint8_t* const*>(self + 0x2248);
                while (node) {
                    if (static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(node + 0x10)) >> 32) == o_cid) {
                        hit = true;
                        break;
                    }
                    node = *reinterpret_cast<const uint8_t* const*>(node + 0x28);
                }
            }
            if (!hit) {
                const auto* rel_owner = *reinterpret_cast<const uint8_t* const*>(rel);
                if (rel_owner) {
                    const int32_t rel_other_cid = static_cast<int32_t>(static_cast<int16_t>((*reinterpret_cast<const uint64_t*>(rel + 0x10)) >> 32));
                    const auto* a80 = *reinterpret_cast<const uint8_t* const*>(rel_owner + 0x80);
                    const int32_t c8c = *reinterpret_cast<const int32_t*>(rel_owner + 0x8C);
                    for (int32_t i = 0; i < c8c; ++i) {
                        if (*reinterpret_cast<const int32_t*>(a80 + static_cast<size_t>(i) * 16u) == rel_other_cid) {
                            hit = true;
                            break;
                        }
                    }
                } else {
                    hit = true;
                }
            }
            if (!hit) can_skip = true;
        }
    }

    if (can_skip) {
        if (g_cfg.verify_mode) {
            const uint8_t b_trust = rel[0x1E];
            const int32_t b_fav   = *reinterpret_cast<const int32_t*>(rel + 0x20);
            g_orig_update_trust(self_void, other_tag);
            if (rel[0x1E] != b_trust || *reinterpret_cast<const int32_t*>(rel + 0x20) != b_fav) {
                LogSimVerifyMismatch(g_w1_mismatches, 1u,
                    "W1_UpdateTrust o_cid=%d trust=%u->%u fav=%d->%d",
                    static_cast<int>(o_cid), static_cast<unsigned>(b_trust), static_cast<unsigned>(rel[0x1E]),
                    b_fav, *reinterpret_cast<const int32_t*>(rel + 0x20));
            }
            return;
        }
        SC_HOT_INC(g_w1_trust_skips);
        return;
    }

    g_orig_update_trust(self_void, other_tag);
}

struct OpinionProvBucket {
    int32_t cid   = -1;
    int32_t sum   = 0;
    int32_t cnt   = 0;
    int32_t extra = 0;
    int32_t pids[10]{};
};

struct OpinionProvCacheEntry {
    static constexpr uint32_t kMapSz   = 512;
    static constexpr uint32_t kMapMask = kMapSz - 1u;

    const void* list_ptr = nullptr;
    uintptr_t   head     = 0;
    uintptr_t   tail     = 0;
    int32_t     list_cnt = 0;
    uint64_t    owner_ep = 0;
    uint64_t    ses_ep   = 0;
    bool        own_valid  = false;
    bool        subj_valid = false;
    uint32_t    own_used   = 0;
    uint32_t    subj_used  = 0;
    OpinionProvBucket own_map[kMapSz]{};
    OpinionProvBucket subj_map[kMapSz]{};

    static void ResetMap(OpinionProvBucket* m) {
        for (uint32_t i = 0; i < kMapSz; ++i) m[i].cid = -1;
    }
    static bool Accumulate(OpinionProvBucket* m, uint32_t& used, int32_t cid, int32_t weight, int32_t pid20) {
        uint32_t slot = (static_cast<uint32_t>(cid) * 0x9E3779B1u) & kMapMask;
        for (uint32_t p = 0; p < kMapSz; ++p) {
            OpinionProvBucket& b = m[(slot + p) & kMapMask];
            if (b.cid == -1) {
                if (used >= 384u) return false;
                ++used;
                b.cid   = cid;
                b.sum   = (weight < 0x4E20) ? weight : 0x4E20;
                b.cnt   = 1;
                b.extra = 0;
                b.pids[0] = pid20;
                return true;
            }
            if (b.cid == cid) {
                const int32_t s = b.sum + weight;
                b.sum = (s < 0x4E20) ? s : 0x4E20;
                if (b.cnt < 10) {
                    b.pids[b.cnt++] = pid20;
                } else {
                    ++b.extra;
                }
                return true;
            }
        }
        return false;
    }
    static const OpinionProvBucket* Lookup(const OpinionProvBucket* m, int32_t cid) {
        uint32_t slot = (static_cast<uint32_t>(cid) * 0x9E3779B1u) & kMapMask;
        for (uint32_t p = 0; p < kMapSz; ++p) {
            const OpinionProvBucket& b = m[(slot + p) & kMapMask];
            if (b.cid == cid) return &b;
            if (b.cid == -1) return nullptr;
        }
        return nullptr;
    }
};

struct OpinionProvTlsCache {
    static constexpr uint32_t kSlots = 4;
    OpinionProvCacheEntry slots[kSlots]{};
    uint32_t              rr = 0;
};
thread_local std::unique_ptr<OpinionProvTlsCache> tl_opinion_cache;

__forceinline OpinionProvCacheEntry* GetOrBuildOpinionBuckets(const void* list_ptr) {
    if (!g_ext_prov_owner_dirty.load(std::memory_order_acquire)) return nullptr;
    const auto* lb = reinterpret_cast<const uint8_t*>(list_ptr);
    const uintptr_t head = *reinterpret_cast<const uintptr_t*>(lb);
    if (!head) return nullptr;
    const uintptr_t tail = *reinterpret_cast<const uintptr_t*>(lb + 0x08);
    const int32_t   lcnt = *reinterpret_cast<const int32_t*>(lb + 0x10);
    if (lcnt <= 0) return nullptr;

    const uint64_t oep = GetCombinedProvOwnerEpoch() ^
                         (static_cast<uint64_t>(g_global_epoch.load(std::memory_order_acquire)) * 0x9E3779B97F4A7C15ULL) ^
                         (g_ai_prov_desire_epoch.load(std::memory_order_acquire) * 0xBF58476D1CE4E5B9ULL);
    const uint64_t sep = g_session_epoch.load(std::memory_order_acquire) + 1ULL;

    if (!tl_opinion_cache) tl_opinion_cache.reset(new OpinionProvTlsCache());
    for (uint32_t i = 0; i < OpinionProvTlsCache::kSlots; ++i) {
        OpinionProvCacheEntry& e = tl_opinion_cache->slots[i];
        if (e.list_ptr == list_ptr && e.head == head && e.tail == tail &&
            e.list_cnt == lcnt && e.owner_ep == oep && e.ses_ep == sep) {
            return &e;
        }
    }

    const uintptr_t gs = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_GameState);
    const uintptr_t cm = *reinterpret_cast<const uintptr_t*>(g_eu4_base + eu4::RVA_g_CountryMgr);
    if (!gs || !cm) return nullptr;
    const uintptr_t prov_base = *reinterpret_cast<const uintptr_t*>(gs + eu4::OFF_GameState_Provinces);
    const auto* carr = *reinterpret_cast<const uint8_t* const* const*>(cm + eu4::OFF_CountryMgr_Array);
    const int32_t ccnt = *reinterpret_cast<const int32_t*>(cm + eu4::OFF_CountryMgr_Array + 0x0C);
    if (!prov_base || !carr || ccnt <= 0) return nullptr;

    OpinionProvCacheEntry& e = tl_opinion_cache->slots[(tl_opinion_cache->rr++) & (OpinionProvTlsCache::kSlots - 1u)];
    e.list_ptr   = list_ptr;
    e.head       = head;
    e.tail       = tail;
    e.list_cnt   = lcnt;
    e.owner_ep   = oep;
    e.ses_ep     = sep;
    e.own_valid  = true;
    e.subj_valid = true;
    e.own_used   = 0;
    e.subj_used  = 0;
    OpinionProvCacheEntry::ResetMap(e.own_map);
    OpinionProvCacheEntry::ResetMap(e.subj_map);

    const auto* node = reinterpret_cast<const uint8_t*>(head);
    uint32_t guard = 0;
    while (node && ++guard <= 8192u) {
        const auto* item = *reinterpret_cast<const uint8_t* const*>(node);
        if (item) {
            const int32_t pid_idx = *reinterpret_cast<const int32_t*>(item + 0x10);
            const int32_t weight  = *reinterpret_cast<const int32_t*>(item + 0x14);
            const auto* prov = reinterpret_cast<const uint8_t*>(prov_base + static_cast<int64_t>(pid_idx) * eu4::OFF_Province_Stride);
            const int32_t pid20 = *reinterpret_cast<const int32_t*>(prov + 0x20);
            const uint64_t otag = *reinterpret_cast<const uint64_t*>(prov + 0x468);
            const int32_t owner_cid = static_cast<int32_t>(static_cast<int16_t>(otag >> 32));
            if (owner_cid >= 0) {
                if (e.own_valid && !OpinionProvCacheEntry::Accumulate(e.own_map, e.own_used, owner_cid, weight, pid20)) {
                    e.own_valid = false;
                }
                if (e.subj_valid && owner_cid < ccnt && carr[owner_cid]) {
                    const uint64_t ov_tag = *reinterpret_cast<const uint64_t*>(carr[owner_cid] + 0x18F0);
                    if ((ov_tag >> 56) != 0ULL) {
                        const int32_t ov_cid = static_cast<int32_t>(static_cast<int16_t>(ov_tag >> 32));
                        if (ov_cid >= 0 && !OpinionProvCacheEntry::Accumulate(e.subj_map, e.subj_used, ov_cid, weight, pid20)) {
                            e.subj_valid = false;
                        }
                    }
                }
            }
        }
        node = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
    }
    if (guard > 8192u) {
        e.own_valid  = false;
        e.subj_valid = false;
    }
    return &e;
}

template <bool IsSubj>
__declspec(noinline) void Hook_OpinionProvScan_Verify(
    FnOpinionProvScan orig_fn, int32_t* out_pids, const void* list_ptr,
    int32_t* out_sum, int32_t* out_extra, int32_t* out_cnt,
    uint64_t unused_arg6, uint64_t target_tag, int32_t target_cid) {
    int32_t vpids[10]{}, vsum = 0, vext = 0, vcnt = 0;
    orig_fn(vpids, list_ptr, &vsum, &vext, &vcnt, unused_arg6, target_tag);
    bool eq = (vsum == *out_sum && vext == *out_extra && vcnt == *out_cnt);
    for (int32_t i = 0; eq && i < vcnt; ++i) {
        if (vpids[i] != out_pids[i]) eq = false;
    }
    if (!eq) {
        LogSimVerifyMismatch(g_w1_mismatches, 1u,
            "W1_OpinionProv(subj=%d) cid=%d sum=%d/%d cnt=%d/%d ext=%d/%d",
            IsSubj ? 1 : 0, target_cid, *out_sum, vsum, *out_cnt, vcnt, *out_extra, vext);
        *out_sum   = vsum;
        *out_cnt   = vcnt;
        *out_extra = vext;
        for (int32_t i = 0; i < vcnt; ++i) out_pids[i] = vpids[i];
    }
}

template <bool IsSubj>
void __fastcall Hook_OpinionProvScan(int32_t* out_pids, const void* list_ptr,
                                     int32_t* out_sum, int32_t* out_extra,
                                     int32_t* out_cnt, uint64_t unused_arg6, uint64_t target_tag) {
    FnOpinionProvScan orig_fn = IsSubj ? g_orig_opinion_subj : g_orig_opinion_own;
    if (!list_ptr || !out_pids || !out_sum || !out_extra || !out_cnt ||
        *out_sum != 0 || *out_cnt != 0 || *out_extra != 0) {
        orig_fn(out_pids, list_ptr, out_sum, out_extra, out_cnt, unused_arg6, target_tag);
        return;
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w1_opinion_calls);
    if (*reinterpret_cast<const uintptr_t*>(list_ptr) == 0ULL) {
        if (g_cfg.log_bench) SC_HOT_INC(g_w1_opinion_hits);
        return;
    }
    OpinionProvCacheEntry* ce = GetOrBuildOpinionBuckets(list_ptr);
    const bool ok = ce && (IsSubj ? ce->subj_valid : ce->own_valid);
    if (!ok) {
        orig_fn(out_pids, list_ptr, out_sum, out_extra, out_cnt, unused_arg6, target_tag);
        return;
    }
    const int32_t target_cid = static_cast<int32_t>(static_cast<int16_t>(target_tag >> 32));
    const OpinionProvBucket* b = OpinionProvCacheEntry::Lookup(IsSubj ? ce->subj_map : ce->own_map, target_cid);
    if (b) {
        *out_sum   = b->sum;
        *out_cnt   = b->cnt;
        *out_extra = b->extra;
        for (int32_t i = 0; i < b->cnt; ++i) out_pids[i] = b->pids[i];
    }
    if (g_cfg.log_bench) SC_HOT_INC(g_w1_opinion_hits);

    if (g_cfg.verify_mode) {
        Hook_OpinionProvScan_Verify<IsSubj>(orig_fn, out_pids, list_ptr, out_sum, out_extra, out_cnt,
                                            unused_arg6, target_tag, target_cid);
    }
}

void InitWave1Hooks(uintptr_t eu4_base) {
    g_w1_has_avx2 = algo::bitset_simd::HasVarSimdAvx2();
    if (eu4::RVA_Fn_GetDateYear != 0) {
        g_fn_w1_get_date_year = reinterpret_cast<FnGetDateYear>(eu4_base + eu4::RVA_Fn_GetDateYear);
    }
    if (eu4::RVA_Fn_VecPushPtr != 0) {
        g_fn_w1_vec_push_ptr = reinterpret_cast<FnVecPushPtr>(eu4_base + eu4::RVA_Fn_VecPushPtr);
    }
    if (eu4::RVA_Fn_OpNewArr != 0) {
        g_fn_w1_op_new_arr = reinterpret_cast<FnOpNewArr>(eu4_base + eu4::RVA_Fn_OpNewArr);
    }

    if (eu4::kHookCModAdd.rva != 0) {
        g_w1_cmod_add_installed = InstallHookSpec(eu4::kHookCModAdd, &Hook_CModAdd, &g_orig_cmod_add);
    }
    if (eu4::kHookCModGetVal.rva != 0 && eu4::RVA_g_ModDefTable != 0) {
        g_w1_cmod_get_installed = InstallHookSpec(eu4::kHookCModGetVal, &Hook_CModGetVal, &g_orig_cmod_getval);
    }
    if (eu4::kHookMt19937Next.rva != 0) {
        void* stub = EmitMt19937NextStub();
        if (stub) {
            g_w1_mt19937_installed = InstallHookSpec(
                eu4::kHookMt19937Next,
                reinterpret_cast<FnMt19937Next>(stub),
                &g_orig_mt19937);
        }
    }
    if (eu4::kHookIsTradeNodeDownstream.rva != 0) {
        g_w1_trade_dag_installed = InstallHookSpec(eu4::kHookIsTradeNodeDownstream, &Hook_IsTradeNodeDownstream, &g_orig_trade_downstream);
    }
    if (eu4::kHookCtryRemoveTimedMods.rva != 0 && eu4::RVA_Vtbl_CountryModExpPred != 0) {
        g_w1_ctry_prune_installed = InstallHookSpec(eu4::kHookCtryRemoveTimedMods, &Hook_CtryRemoveTimedMods, &g_orig_ctry_rm_mods);
    }
    if (eu4::kHookUpdateTrust.rva != 0 && eu4::RVA_Defines_BaseTrust != 0) {
        g_w1_trust_installed = InstallHookSpec(eu4::kHookUpdateTrust, &Hook_UpdateTrust, &g_orig_update_trust);
    }
    if (eu4::kHookOpinionProvOwn.rva != 0 && eu4::kHookOpinionProvSubj.rva != 0) {
        perf_hook::PatchTransaction txn(false);
        const bool ok1 = InstallHookSpec(eu4::kHookOpinionProvOwn,  &Hook_OpinionProvScan<false>, &g_orig_opinion_own);
        const bool ok2 = ok1 && InstallHookSpec(eu4::kHookOpinionProvSubj, &Hook_OpinionProvScan<true>,  &g_orig_opinion_subj);
        if (ok1 && ok2) txn.Commit();
        g_w1_opinion_installed = ok1 && ok2;
    }

    if (g_cfg.log_path[0]) {
        char buf[380];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [CModRngTrade] CModAdd=%s CModGet=%s MT19937=%s (avx2=%d) TradeDAG=%s CtryPrune=%s UpdateTrust=%s OpinionProv=%s",
                  g_w1_cmod_add_installed   ? "OK" : "OFF",
                  g_w1_cmod_get_installed   ? "OK" : "OFF",
                  g_w1_mt19937_installed    ? "OK" : "OFF",
                  g_w1_has_avx2 ? 1 : 0,
                  g_w1_trade_dag_installed  ? "OK" : "OFF",
                  g_w1_ctry_prune_installed ? "OK" : "OFF",
                  g_w1_trust_installed      ? "OK" : "OFF",
                  g_w1_opinion_installed    ? "OK" : "OFF");
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }
}
