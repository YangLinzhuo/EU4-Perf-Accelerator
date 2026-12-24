#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "fixed_point.h"
#include "seqlock_ring.h"
#include "kswi_bitset.h"
#include "umbra_map.h"
#include "static_ptr_cache.h"
#include "msvc_umap_mirror.h"
#include "attr_bitset_cache.h"
#include "deferred_commit.h"
#include "clausewitz_rng.h"
#include "geo_semijoin_index.h"
#include "var_simd_avx2.h"
#include "parser_simd_avx2.h"
#include "cpu_features.h"
#include "os_tune.h"
#include "async_log.h"
#include "compat_shield.h"
#include "hook_util.h"
#include "slab_alloc.h"
#include "fpu_guard.h"
#include "virtual_arena.h"
#include "par_pool.h"
#include "zip_core.h"
#include "sig_engine.h"
#include "x64_len_dec.h"
#include "ctfi.h"
#include "sig_solver.h"
#include "mod_detect.h"
#include "jit_x64.h"
#include "frame_governor_core.h"
#include "dual_end_lpt.h"
#include "physfs_vfs_cache.h"
#include "metascript_expander.h"
#include "mp_transfer.h"
#include "witness_cache.h"
#include "interval_bound_pruner.h"
#include "parallel_save_arena.h"
#include "async_commit_spool.h"
#include "epoch_read_snapshot.h"
#include "asset_meta_cache.h"
#include "gfx_dx9_shadow.h"
#include "save_pipeline_bridge.h"
#include "startup_prefetch.h"
#include "path_memo_cache.h"
#include "vfs_dir_index.h"
#include "deferred_checksum.h"
#include "modifier_pool_reuse.h"
#include "session_lifecycle.h"
#include "body_contract.h"
#include "present_adapter.h"
#include "dxc_shader_cache.h"
#include "abi_layout.h"
#include "flag_container_index.h"
#include "radix_sort16.h"
#include "x64_trigger_asm.h"
#include "loc_hash_index.h"
#include "render2d_tree_dfs.h"
#include "dbsp_zero_alloc.h"
#include "merkle_oos_hasher.h"
#include "correlated_predicate_opt.h"
#include "supernode_bitset_conn.h"
#include "shadow_soa.h"
#include "block_cut_tree.h"
#include "graph_coloring.h"
#include "boolean_lattice.h"
#include "vertical_bitset_index.h"
#include "large_page_alloc.h"
#include "ioring_reader.h"
#include "bool_dag_fold.h"
#include "cch_graph.h"
#include "pgm_index.h"
#include "kswi_v2.h"
#include "iwcoj_reljoin.h"
#include "batch_coalescer.h"
#include "csr_dijkstra.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("[FAIL] %s (line %d)\n", (msg), __LINE__);         \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

void TestFixedPointAndJominiScale() {
    CHECK(eng::fixed::FixedMul(1500, 2000) == 3000, "eng::fixed::FixedMul exact");
    CHECK(eng::fixed::FixedDiv(3000, 1500) == 2000, "eng::fixed::FixedDiv exact");
    CHECK(eng::fixed::FixedSqrt(0) == 0 && eng::fixed::FixedSqrt(-5000) == 0, "eng::fixed::FixedSqrt non-positive");
    {
        int32_t s = eng::fixed::FixedSqrt(9000);
        int64_t sq = (static_cast<int64_t>(s) * s) / 1000LL;
        CHECK(sq >= 8910 && sq <= 9090, "eng::fixed::FixedSqrt matches Clausewitz 1% Newton-Raphson tolerance");
    }

    constexpr auto m1000   = eng::fixed::ComputeSignedDivMagic64(1000);
    constexpr auto m100000 = eng::fixed::ComputeSignedDivMagic64(100000);
    CHECK(m1000.magic == 0x20C49BA5E353F7CFULL && m1000.shift == 7, "ComputeSignedDivMagic64(1000) matches Z3 constant");
    CHECK(m100000.magic != 0 && m100000.shift > 0, "ComputeSignedDivMagic64(100000) non-zero");

    int32_t v3 = 0;
    bool ok_p3_neg  = eng::fixed::FastParseFixedPointAscii<3, 6, int32_t>("-123.4567", v3);
    CHECK(ok_p3_neg && v3 == -123456, "FastParseFixedPointAscii<3> neg");
    bool ok_p3_half = eng::fixed::FastParseFixedPointAscii<3, 6, int32_t>("0.5", v3);
    CHECK(ok_p3_half && v3 == 500, "FastParseFixedPointAscii<3> half");
    bool ok_p3_lz   = eng::fixed::FastParseFixedPointAscii<3, 6, int32_t>("01.2", v3);
    CHECK(!ok_p3_lz, "FastParseFixedPointAscii<3> rejects leading zero");

    int64_t v5 = 0;
    bool ok_p5_pos = eng::fixed::FastParseFixedPointAscii<5, 9, int64_t>("12345.67891", v5);
    CHECK(ok_p5_pos && v5 == 1234567891LL, "FastParseFixedPointAscii<5> Jomini scale=100000");
    bool ok_p5_neg = eng::fixed::FastParseFixedPointAscii<5, 9, int64_t>("-0.00005", v5);
    CHECK(ok_p5_neg && v5 == -5LL, "FastParseFixedPointAscii<5> Jomini small neg");
    std::printf("[PASS] algo_core::fixed_point Clausewitz(1e3) + Jomini(1e5) magic & parser verified\n");
}

void TestUmbraAndBloom() {
    char low[32]{};
    bool non_ascii = false;
    uint64_t h1 = eng::algo::HashLowerAscii64("Set_Variable", 12, low, non_ascii);
    CHECK(!non_ascii && std::strcmp(low, "set_variable") == 0 && h1 != 0, "HashLowerAscii64 ASCII lowercase");
    uint64_t h2 = eng::algo::HashStringView64(std::string_view("set_variable"));
    CHECK(h1 == h2, "HashLowerAscii64 matches HashStringView64");

    eng::algo::Bitset256 bloom{};
    for (uint32_t id = 100; id < 120; ++id) bloom.BloomInsert(id);
    bool all_found = true;
    for (uint32_t id = 100; id < 120; ++id) {
        if (!bloom.BloomMayContain(id)) all_found = false;
    }
    CHECK(all_found, "Bitset256 Bloom 0% false negatives");
    std::printf("[PASS] algo_core::umbra_map + Bitset256 Bloom filter verified\n");
}

void TestSeqlockRingMultiThread() {
    eng::algo::SeqlockRing<uint64_t, uint64_t, 64, 32> ring;
    {
        uint64_t bogus = 999ULL;
        CHECK(!ring.TryLookupOnce(0u, 0ULL, bogus), "SeqlockRing rejects cur_epoch==0 in TryLookupOnce");
        CHECK(!ring.Lookup(0u, 0ULL, bogus), "SeqlockRing rejects cur_epoch==0 in Lookup");
        CHECK(!ring.TryLookupIndexed(0u, 0u, 0ULL, bogus), "SeqlockRing rejects cur_epoch==0 in TryLookupIndexed");
    }
    std::atomic<uint32_t> epoch{1};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> reads{0};
    std::atomic<uint64_t> torn{0};

    auto writer = [&](uint32_t wid) {
        for (uint32_t iter = 0; iter < 50000; ++iter) {
            if (wid == 0 && (iter % 2000) == 1999) {
                epoch.fetch_add(1u, std::memory_order_release);
            }
            uint32_t ep = epoch.load(std::memory_order_acquire);
            uint64_t k = static_cast<uint64_t>((iter + wid * 17u) & 255u) + 1ULL;
            uint64_t v = (k ^ 0xA5A55A5AF00DBABEULL) + ep;
            ring.Store(ep, k, v);
        }
    };

    auto reader = [&]() {
        while (!stop.load(std::memory_order_acquire)) {
            uint32_t ep = epoch.load(std::memory_order_acquire);
            for (uint64_t k = 1; k <= 64; ++k) {
                uint64_t v = 0;
                if (ring.TryLookupOnce(ep, k, v)) {
                    reads.fetch_add(1u, std::memory_order_relaxed);
                    uint64_t expected = (k ^ 0xA5A55A5AF00DBABEULL) + ep;
                    if (v != expected) {
                        torn.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
        }
    };

    std::thread r1(reader), r2(reader), r3(reader);
    std::thread w1(writer, 0), w2(writer, 1);
    w1.join();
    w2.join();
    stop.store(true, std::memory_order_release);
    r1.join();
    r2.join();
    r3.join();

    CHECK(torn.load() == 0, "SeqlockRing tear-free multi-reader invariant");
    CHECK(reads.load() > 0, "SeqlockRing recorded valid concurrent hits");
    std::printf("[PASS] algo_core::SeqlockRing(32B, TryLookupOnce) 5-thread stress test (hits=%llu, torn=0)\n",
                static_cast<unsigned long long>(reads.load()));
}

void TestKSwiIndexAvx2VsScalar() {
    std::mt19937_64 rng(0xC1A05E17ULL);
    eng::algo::KSwiIndex idx;
    idx.Reserve(128);
    for (uint32_t i = 0; i < 128; ++i) {
        eng::algo::Bitset256 req{};
        uint32_t nbits = 1u + static_cast<uint32_t>(rng() % 6u);
        for (uint32_t b = 0; b < nbits; ++b) {
            req.SetBit(static_cast<uint32_t>(rng() % 256u));
        }
        idx.Add(i, req);
    }

    auto matcher = algo::bitset_simd::HasVarSimdAvx2()
        ? &algo::bitset_simd::BitsetHasAll256Avx2
        : &algo::bitset_simd::BitsetHasAll256Scalar;

    uint64_t total_matches = 0;
    for (int trial = 0; trial < 500; ++trial) {
        eng::algo::Bitset256 state{};
        for (int w = 0; w < 4; ++w) state.w[w] = rng();

        std::vector<uint32_t> m_scalar, m_simd, m_inline;
        idx.Query(state, &algo::bitset_simd::BitsetHasAll256Scalar, [&](uint32_t id) { m_scalar.push_back(id); });
        idx.Query(state, matcher, [&](uint32_t id) { m_simd.push_back(id); });
        idx.QueryWith(state, [](const eng::algo::Bitset256& s, const eng::algo::Bitset256& r) noexcept {
            return algo::bitset_simd::BitsetHasAll256Scalar(s.w, r.w);
        }, [&](uint32_t id) { m_inline.push_back(id); });
        CHECK(m_scalar == m_simd && m_scalar == m_inline, "KSwiIndex AVX2 vs Scalar vs QueryWith bit-exact match");
        total_matches += m_simd.size();
    }
    std::printf("[PASS] algo_core::KSwiIndex 256-bit AVX2 vs Scalar vs QueryWith fuzz (500 trials, %llu matches)\n",
                static_cast<unsigned long long>(total_matches));
}

void TestDeterministicCommitBuffer() {
    struct TestOp { uint32_t entity; uint32_t seq; };
    eng::algo::DeterministicCommitBuffer<TestOp> buf;
    buf.ConfigureShards(4);

    std::vector<std::thread> workers;
    for (uint32_t t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            for (int k = 99; k >= 0; --k) {
                uint32_t entity = static_cast<uint32_t>(k) * 4u + t;
                uint64_t key = (static_cast<uint64_t>(entity) << 32) | static_cast<uint64_t>(t);
                buf.Push(t, key, TestOp{entity, t});
            }
        });
    }
    for (auto& w : workers) w.join();

    uint32_t expected_entity = 0;
    size_t committed = buf.CommitInOrder([&](const TestOp& op) {
        CHECK(op.entity == expected_entity, "DeterministicCommitBuffer canonical order");
        ++expected_entity;
    });
    CHECK(committed == 400, "DeterministicCommitBuffer exact op count");
    std::printf("[PASS] algo_core::DeterministicCommitBuffer 4-shard canonical commit (400/400 exact order)\n");
}

void TestEngineCorePrimitives() {
    {
        uint32_t saved = eng::fpu::ReadMxcsr();
        _mm_setcsr(saved | 0x8040u);
        CHECK(!eng::fpu::IsDeterministicMxcsr(eng::fpu::ReadMxcsr()), "Detects non-deterministic FTZ/DAZ MXCSR");
        {
            eng::fpu::ScopedDeterministicMxcsr guard;
            CHECK(eng::fpu::IsDeterministicMxcsr(eng::fpu::ReadMxcsr()), "ScopedDeterministicMxcsr restores IEEE-754 0x1F80");
        }
        eng::fpu::EnsureDeterministicMxcsr();
        CHECK(eng::fpu::IsDeterministicMxcsr(eng::fpu::ReadMxcsr()), "EnsureDeterministicMxcsr holds 0x1F80");
    }

    {
        eng::mem::WxDualMap reg{};
        CHECK(eng::mem::AllocWxDualMap(64 * 1024, false, reg), "AllocWxDualMap succeeded");
        CHECK(reg.rw_base != nullptr && reg.rx_base != nullptr, "AllocWxDualMap non-null");
        CHECK(reg.wx_dual && reg.rw_base != reg.rx_base, "AllocWxDualMap true W^X split views");
        reg.rw_base[0] = 0xC3;
        MEMORY_BASIC_INFORMATION mbi{};
        CHECK(VirtualQuery(reg.rx_base, &mbi, sizeof(mbi)) && mbi.Protect == PAGE_EXECUTE_READ,
              "AllocWxDualMap rx_base is PAGE_EXECUTE_READ");
        CHECK(reg.rx_base[0] == 0xC3, "AllocWxDualMap rw->rx alias coherent");
        eng::mem::FreeWxDualMap(reg);
    }

    {
        void* code_page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        CHECK(code_page != nullptr, "Test code_page allocated");
        auto* bytes = reinterpret_cast<unsigned char*>(code_page);
        const unsigned char orig_seq[6] = { 0xFF, 0x15, 0x11, 0x22, 0x33, 0x44 };
        const unsigned char nop_seq[6]  = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        std::memcpy(bytes, orig_seq, 6);

        void* dummy_a = reinterpret_cast<void*>(0x1111222233334444ULL);
        void* dummy_b = reinterpret_cast<void*>(0x5555666677778888ULL);
        void* slot_val = dummy_a;
        void* prev_ptr = nullptr;

        {
            perf_hook::PatchTransaction txn(false);
            CHECK(perf_hook::InstallCodeBytesPatch("test_nop6", reinterpret_cast<uintptr_t>(bytes), orig_seq, nop_seq, 6),
                  "InstallCodeBytesPatch succeeded");
            CHECK(perf_hook::InstallPtrSlotPatch("test_slot", reinterpret_cast<uintptr_t>(&slot_val),
                                                 reinterpret_cast<uintptr_t>(dummy_a), dummy_b, &prev_ptr, true),
                  "InstallPtrSlotPatch succeeded");
            CHECK(std::memcmp(bytes, nop_seq, 6) == 0 && slot_val == dummy_b && prev_ptr == dummy_a,
                  "Patches active inside uncommitted transaction");
        }
        CHECK(std::memcmp(bytes, orig_seq, 6) == 0 && slot_val == dummy_a,
              "PatchTransaction RAII rollback restored CodeBytes + PtrSlot");
        VirtualFree(code_page, 0, MEM_RELEASE);
    }

    {
        eng::par::DeterministicPool pool;
        eng::par::PoolConfig pcfg{};
        pcfg.max_threads      = 4;
        pcfg.inline_threshold = 4;
        pool.Configure(pcfg);
        pool.EnsureStarted();

        constexpr int32_t kN = 4096;
        eng::algo::DeterministicCommitBuffer<int32_t> commit_buf;
        commit_buf.ConfigureShards(pool.MaxShardCount());
        commit_buf.ReservePerShard(kN);

        struct ParCommitCtx {
            eng::algo::DeterministicCommitBuffer<int32_t>* buf;
            uint32_t max_shards;
            std::atomic<uint32_t> bad_shard{0};
        } pctx{&commit_buf, pool.MaxShardCount(), {0}};

        auto res = pool.Dispatch(0, kN, &pctx, [](void* raw, int32_t idx, std::atomic<int32_t>*) {
            auto* c = reinterpret_cast<ParCommitCtx*>(raw);
            const uint32_t wid = eng::par::DeterministicPool::CurrentWorkerIndex();
            if (wid >= c->max_shards) {
                c->bad_shard.fetch_add(1u, std::memory_order_relaxed);
                return;
            }
            const uint64_t key = (static_cast<uint64_t>(idx) << 32) | static_cast<uint64_t>(wid);
            c->buf->Push(wid, key, idx * 3 + 1);
        });
        CHECK(res == eng::par::DispatchResult::Parallel || res == eng::par::DispatchResult::Inline,
              "DeterministicPool dispatched cleanly");
        CHECK(pctx.bad_shard.load() == 0u, "CurrentWorkerIndex always within [0, MaxShardCount)");
        int32_t exp_i = 0;
        bool exact = true;
        const size_t committed = commit_buf.CommitUniqueKeysInOrder([&](int32_t val) {
            if (val != exp_i * 3 + 1) exact = false;
            ++exp_i;
        });
        CHECK(committed == static_cast<size_t>(kN) && exact,
              "DeterministicPool + CurrentWorkerIndex + CommitUniqueKeysInOrder exact across 4096 items");

        bool caught = false;
        std::atomic<bool> caller_entered{ false };
        try {
            pool.Dispatch(0, 4096, &caller_entered, [](void* ctx, int32_t, std::atomic<int32_t>*) {
                auto* flag = reinterpret_cast<std::atomic<bool>*>(ctx);
                if (eng::par::DeterministicPool::CurrentWorkerIndex() == 0u) {
                    flag->store(true, std::memory_order_release);
                    throw 42;
                }
                for (int w = 0; w < 50 && !flag->load(std::memory_order_acquire); ++w) {
                    Sleep(1);
                }
            });
        } catch (int v) {
            caught = (v == 42);
        }
        CHECK(caught, "DeterministicPool caller exception propagated cleanly after barrier drain");

        std::vector<int32_t> out2(64, 0);
        pool.DispatchOrInline(0, 64, out2.data(), [](void* ctx, int32_t idx, std::atomic<int32_t>*) {
            reinterpret_cast<int32_t*>(ctx)[idx] = idx + 7;
        });
        CHECK(out2[0] == 7 && out2[63] == 70, "DeterministicPool::DispatchOrInline exact after recovery");

        std::vector<int32_t> out3(8, 0);
        auto r3 = pool.DispatchWithThreshold(0, 8, 1u, out3.data(), [](void* ctx, int32_t idx, std::atomic<int32_t>*) {
            reinterpret_cast<int32_t*>(ctx)[idx] = idx * 3 + 1;
        });
        CHECK(r3 == eng::par::DispatchResult::Parallel || pool.ActiveWorkers() == 0u,
              "DeterministicPool::DispatchWithThreshold dispatches coarse jobs in parallel");
        CHECK(out3[0] == 1 && out3[7] == 22, "DeterministicPool::DispatchWithThreshold exact results");
        pool.Shutdown(false, true);
    }

    {
        using StubFn = uint32_t(__fastcall*)();
        static StubFn s_orig_rip = nullptr;
        static StubFn s_orig_call = nullptr;
        auto detour_rip = +[]() -> uint32_t { return s_orig_rip() + 1u; };
        auto detour_call = +[]() -> uint32_t { return s_orig_call() + 1u; };

        void* page = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        CHECK(page != nullptr, "Allocated test stub page");
        auto* p = reinterpret_cast<uint8_t*>(page);
        std::memset(p, 0xCC, 4096);

        const uint8_t code_a[7] = { 0x8B, 0x05, 0xFA, 0x00, 0x00, 0x00, 0xC3 };
        std::memcpy(p + 0x00, code_a, sizeof(code_a));
        const uint32_t magic_val = 0x13572468u;
        std::memcpy(p + 0x100, &magic_val, sizeof(magic_val));

        const uint8_t code_b[6] = { 0xE8, 0x2B, 0x00, 0x00, 0x00, 0xC3 };
        const uint8_t callee[6] = { 0xB8, 0xE0, 0xAC, 0x68, 0x24, 0xC3 };
        std::memcpy(p + 0x20, code_b, sizeof(code_b));
        std::memcpy(p + 0x50, callee, sizeof(callee));

        FlushInstructionCache(GetCurrentProcess(), page, 4096);

        CHECK(sig_x64::AutoComputeNearLen(p + 0x00, 16, 5) == 0,
              "AutoComputeNearLen rejects RIP-rel when non-relocating");
        CHECK(sig_x64::AutoComputeRelocatableLen(p + 0x00, 16, 5) == 6,
              "AutoComputeRelocatableLen accepts 6-byte RIP-rel mov");
        CHECK(sig_x64::AutoComputeRelocatableLen(p + 0x20, 16, 5) == 5,
              "AutoComputeRelocatableLen accepts 5-byte E8 rel32 call");

        auto fn_a = reinterpret_cast<StubFn>(p + 0x00);
        auto fn_b = reinterpret_cast<StubFn>(p + 0x20);
        CHECK(fn_a() == 0x13572468u, "Pre-hook RIP-rel stub returns magic");
        CHECK(fn_b() == 0x2468ACE0u, "Pre-hook E8-call stub returns magic");

        CHECK(eng::patch::InitNearPool(reinterpret_cast<uintptr_t>(page)), "InitNearPool near test page");
        CHECK(eng::patch::InstallHookNear5("test_rip_reloc", reinterpret_cast<uintptr_t>(p + 0x00),
                                           code_a, 6, 6, reinterpret_cast<void*>(detour_rip),
                                           reinterpret_cast<void**>(&s_orig_rip)),
              "InstallHookNear5 relocated RIP-relative prologue");
        CHECK(eng::patch::InstallHookNear5("test_e8_reloc", reinterpret_cast<uintptr_t>(p + 0x20),
                                           code_b, 5, 5, reinterpret_cast<void*>(detour_call),
                                           reinterpret_cast<void**>(&s_orig_call)),
              "InstallHookNear5 relocated E8 rel32 call prologue");

        CHECK(fn_a() == 0x13572469u, "Post-hook relocated RIP-rel trampoline returned exact value + 1");
        CHECK(fn_b() == 0x2468ACE1u, "Post-hook relocated E8-call trampoline returned exact value + 1");

        CHECK(eng::patch::UninstallPatchByTarget(reinterpret_cast<uintptr_t>(p + 0x00)), "Uninstalled RIP-rel hook");
        CHECK(eng::patch::UninstallPatchByTarget(reinterpret_cast<uintptr_t>(p + 0x20)), "Uninstalled E8-call hook");
        CHECK(fn_a() == 0x13572468u && fn_b() == 0x2468ACE0u, "Restored stubs match original values");

        const uint8_t foreign_abs14[14] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x00, 0x00 };
        std::memcpy(p + 0x80, foreign_abs14, sizeof(foreign_abs14));
        void* dummy_orig = nullptr;
        CHECK(!eng::patch::InstallHookNear5("test_reject_self_rip", reinterpret_cast<uintptr_t>(p + 0x80),
                                            foreign_abs14, 14, 14, reinterpret_cast<void*>(detour_rip), &dummy_orig),
              "InstallHookNear5 rejects self-referencing RIP-rel FF 25 [RIP+0]");

        ckit::ir::JitRuntime rt{};
        CHECK(rt.struct_size == sizeof(ckit::ir::JitRuntime), "JitRuntime self-describes struct_size");
        CHECK(ckit::ir::IsBranchMicroOp(ckit::ir::MOP_JMP) &&
              ckit::ir::IsBranchMicroOp(ckit::ir::MOP_LOOP_DEC_JNZ) &&
              ckit::ir::IsBranchMicroOp(0xFEu, ckit::ir::MOP_FLAG_HAS_TARGET) &&
              !ckit::ir::IsBranchMicroOp(ckit::ir::MOP_SET_IMM),
              "IsBranchMicroOp covers built-in and future flagged branch ops");

        VirtualFree(page, 0, MEM_RELEASE);
    }

    {
        (void)eng::cpu::GetCpuFeatures();
        (void)eng::os::GetTopologyInfo();
        (void)eng::compat::GetDetectedForeignModsSummary();
        (void)eng::slab::GetSlabStats();
        (void)ckit::jit::GetJitCompiledCount();
        (void)eng::algo::text_simd::DetectSimdLevel();
        (void)eng::algo::bitset_simd::HasVarSimdAvx2();

        eng::log::InitAsyncLogger();
        char tmp_dir_a[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, tmp_dir_a);
        char log_file[MAX_PATH] = {};
        _snprintf_s(log_file, sizeof(log_file), _TRUNCATE, "%stest_eng_async_log.txt", tmp_dir_a);
        DeleteFileA(log_file);

        uint32_t ch = eng::log::RegisterChannel(log_file);
        CHECK(ch != eng::log::kInvalidChannel, "eng::log::RegisterChannel succeeded");
        for (int wave = 0; wave < 4; ++wave) {
            std::vector<std::thread> ts;
            for (int t = 0; t < 4; ++t) {
                ts.emplace_back([ch, wave, t]() {
                    char msg[64];
                    for (int i = 0; i < 50; ++i) {
                        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "w%d_t%d_i%d", wave, t, i);
                        eng::log::AppendLine(ch, msg);
                    }
                });
            }
            for (auto& th : ts) th.join();
            eng::log::FlushAll();
        }
        eng::log::ShutdownAsyncLogger(false);

        FILE* fp = nullptr;
        size_t line_count = 0;
        if (fopen_s(&fp, log_file, "rb") == 0 && fp) {
            char line[128];
            while (std::fgets(line, sizeof(line), fp)) ++line_count;
            std::fclose(fp);
        }
        DeleteFileA(log_file);
        CHECK(line_count == 800, "eng::log flushed all 800 lines across 16 churned threads");
    }

    std::printf("[PASS] engine_core::(fpu_guard + virtual_arena W^X + PatchTransaction + DeterministicPool + RIP/E8 Reloc + async_log) verified\n");
}

void TestSigEngineAndClausewitzKit() {
    const char* vec = "123456789";
    CHECK(sig_engine::Crc32(vec, 9) == 0xCBF43926u, "sig_engine::Crc32 IEEE standard vector");

    wchar_t tmp_dir[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, tmp_dir);
    CHECK(n > 0 && n < MAX_PATH, "GetTempPathW succeeded");

    sig_engine::DiskCacheConfig cfg{};
    cfg.cache_dir      = tmp_dir;
    cfg.file_prefix    = L"test_eng_sig";
    cfg.magic          = 0x54534745u;
    cfg.format_version = 3u;

    std::vector<uint32_t> rvas = { 0x1000u, 0x2040u, 0x1A2B3Cu };
    std::vector<uint32_t> offs = { 0x10u, 0x88u };
    const uint8_t extra_in[7]  = { 0x48, 0x8B, 0x05, 0x11, 0x22, 0x33, 0x44 };

    CHECK(sig_engine::RvaDiskCache::Save(
              cfg, 0x12345678u, 0x01000000u, 0xABCDEF01u, 0xCAFEBABE12345678ULL,
              rvas, offs, extra_in, sizeof(extra_in)),
          "RvaDiskCache::Save generalized extra_blob");

    std::vector<uint32_t> out_rvas, out_offs;
    uint8_t extra_out[7]{};
    CHECK(sig_engine::RvaDiskCache::Load(
              cfg, 0x12345678u, 0x01000000u, 0xABCDEF01u, 0xCAFEBABE12345678ULL,
              static_cast<uint32_t>(rvas.size()), static_cast<uint32_t>(offs.size()), sizeof(extra_out),
              out_rvas, out_offs, extra_out),
          "RvaDiskCache::Load generalized extra_blob");
    CHECK(out_rvas == rvas && out_offs == offs && std::memcmp(extra_in, extra_out, sizeof(extra_in)) == 0,
          "RvaDiskCache payload + extra_blob bit-exact");

    wchar_t cleanup[MAX_PATH] = {};
    _snwprintf_s(cleanup, MAX_PATH, _TRUNCATE, L"%stest_eng_sig_12345678_01000000.cache", tmp_dir);
    DeleteFileW(cleanup);

    ckit::frame::GovernorCore gov;
    ckit::frame::GovernorPolicy pol{};
    pol.fg_speed5_decouple  = true;
    pol.fg_speed5_render_ms = 66.0;
    pol.fg_idle_grace_ms    = 300u;
    gov.Init(pol);
    gov.NotifyRenderCompletedAt(1000.0);
    CHECK(gov.ShouldSkipForegroundVisualsPure(1030.0, 500u, false), "GovernorCore skips within 66ms when idle");
    CHECK(!gov.ShouldSkipForegroundVisualsPure(1030.0, 100u, false), "GovernorCore respects input grace");
    CHECK(!gov.ShouldSkipForegroundVisualsPure(1030.0, 500u, true),  "GovernorCore wakes instantly on pending input");
    CHECK(!gov.ShouldSkipForegroundVisualsPure(1070.0, 500u, false), "GovernorCore renders once >= 66ms elapsed");

    auto make_msvc_str = [](const char* s) {
        eng::abi::MsvcString ms{};
        size_t len = std::strlen(s);
        std::memcpy(ms.buf, s, len + 1);
        ms.size = len;
        ms.cap  = 15;
        return ms;
    };
    eng::abi::MsvcString src_ms = make_msvc_str("hello $X$!");
    ckit::meta::MetaParamEntry pentry{};
    pentry.name  = make_msvc_str("X");
    pentry.start = 6;
    pentry.end   = 9;
    ckit::meta::MetaArgPair arg{};
    arg.name  = make_msvc_str("X");
    arg.value = make_msvc_str("PDX");
    std::string expanded;
    CHECK(ckit::meta::ExpandMetaParams(&pentry, 1, &src_ms, &arg, 1, expanded) && expanded == "hello PDX!",
          "ExpandMetaParams exact linear expansion");

    std::printf("[PASS] sig_engine::(Crc32 + RvaDiskCache) + clausewitz_kit::(GovernorCore + Metascript) verified\n");
}

void TestZipCoreRoundtrip() {
    std::vector<uint8_t> src(768 * 1024);
    for (size_t i = 0; i < src.size(); ++i) {
        src[i] = static_cast<uint8_t>((i * 31u + (i >> 8)) & 0xFFu);
    }
    std::vector<uint8_t> comp;
    uint32_t crc = 0;
    CHECK(eng::zip::ParallelDeflateRaw(src.data(), src.size(), 6, 0xFFFFFFFFu, 4, comp, crc),
          "eng::zip::ParallelDeflateRaw succeeded");
    std::vector<uint8_t> dst(src.size(), 0);
    for (int rep = 0; rep < 3; ++rep) {
        std::fill(dst.begin(), dst.end(), static_cast<uint8_t>(0));
        CHECK(eng::zip::FastInflateRaw(comp.data(), comp.size(), dst.data(), dst.size(), crc),
              "eng::zip::FastInflateRaw TLS decompressor reuse + CRC32 succeeded");
        CHECK(dst == src, "eng::zip roundtrip bit-exact");
    }

    std::vector<uint8_t> hotjoin_raw;
    hotjoin_raw.reserve(2u * 1024u * 1024u);
    for (int p = 1; p <= 28000; ++p) {
        char line[96];
        int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "-%d={\n\towner=\"MNG\"\n\tpop=%d.%03d\n}\n",
                            p, (p * 13) % 999, (p * 29) % 1000);
        if (n > 0) hotjoin_raw.insert(hotjoin_raw.end(), line, line + n);
    }
    std::vector<uint8_t> zip_pkg, extracted;
    CHECK(eng::zip::BuildSingleEntryZip(hotjoin_raw.data(), hotjoin_raw.size(), "data", 3, 4, zip_pkg),
          "eng::zip::BuildSingleEntryZip succeeded");
    CHECK(zip_pkg.size() < hotjoin_raw.size() / 4u, "BuildSingleEntryZip achieved >4x savegame compression");
    CHECK(eng::zip::ExtractSingleEntryZip(zip_pkg.data(), zip_pkg.size(), "data", extracted),
          "eng::zip::ExtractSingleEntryZip succeeded with strict LFH/CD/CRC32 parity");
    CHECK(extracted == hotjoin_raw, "BuildSingleEntryZip -> ExtractSingleEntryZip 100% bit-exact");

    std::printf("[PASS] engine_core::zip_core 4-thread RFC1951 + PKZIP 2.0 single-entry roundtrip verified (%zu -> %zu B, crc=0x%08X; hotjoin %zu -> %zu B)\n",
                src.size(), comp.size(), crc, hotjoin_raw.size(), zip_pkg.size());
}

void TestMpTransferEngine() {
    using namespace ckit::mp;

    {
        auto b64_decode = [](const std::string& s, std::vector<uint8_t>& out) -> bool {
            static int8_t dec[256];
            static bool init = false;
            if (!init) {
                std::memset(dec, -1, sizeof(dec));
                for (int c = 'A'; c <= 'Z'; ++c) dec[c] = static_cast<int8_t>(c - 'A');
                for (int c = 'a'; c <= 'z'; ++c) dec[c] = static_cast<int8_t>(c - 'a' + 26);
                for (int c = '0'; c <= '9'; ++c) dec[c] = static_cast<int8_t>(c - '0' + 52);
                dec[static_cast<uint8_t>('+')] = 62;
                dec[static_cast<uint8_t>('/')] = 63;
                init = true;
            }
            out.clear();
            if ((s.size() & 3u) != 0u) return false;
            for (size_t i = 0; i < s.size(); i += 4) {
                int a = dec[static_cast<uint8_t>(s[i])];
                int b = dec[static_cast<uint8_t>(s[i + 1])];
                if (a < 0 || b < 0) return false;
                out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
                if (s[i + 2] != '=') {
                    int c = dec[static_cast<uint8_t>(s[i + 2])];
                    if (c < 0) return false;
                    out.push_back(static_cast<uint8_t>(((b & 0x0F) << 4) | (c >> 2)));
                    if (s[i + 3] != '=') {
                        int d = dec[static_cast<uint8_t>(s[i + 3])];
                        if (d < 0) return false;
                        out.push_back(static_cast<uint8_t>(((c & 0x03) << 6) | d));
                    }
                }
            }
            return true;
        };

        struct Vec { const char* in; const char* exp; };
        const Vec vecs[] = {
            {"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"},
            {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"},
            {"M", "TQ=="}, {"Ma", "TWE="}, {"Man", "TWFu"}
        };
        std::string b64;
        for (const auto& v : vecs) {
            FastBase64Encode(reinterpret_cast<const uint8_t*>(v.in), std::strlen(v.in), b64);
            CHECK(b64 == v.exp, "FastBase64Encode RFC4648 test vector exact");
        }

        std::mt19937 rng(0x30101356u);
        std::vector<uint8_t> dec;
        size_t cap_after_first = 0;
        for (size_t rem = 0; rem < 3; ++rem) {
            const size_t n = 256u * 1024u + rem;
            std::vector<uint8_t> raw(n);
            for (size_t i = 0; i < n; ++i) raw[i] = static_cast<uint8_t>(rng() & 0xFFu);
            FastBase64Encode(raw.data(), raw.size(), b64);
            if (rem == 0) {
                cap_after_first = b64.capacity();
            } else {
                CHECK(b64.capacity() >= cap_after_first, "FastBase64Encode retains buffer capacity");
            }
            CHECK(b64_decode(b64, dec) && dec == raw, "FastBase64Encode 256KB binary roundtrip bit-exact");
        }
    }

    {
        MpTransferPolicy pol{};
        const size_t sizes[] = {
            1024u, 64u * 1024u, 4u * 1024u * 1024u, 50u * 1024u * 1024u,
            100u * 1024u * 1024u, 300u * 1024u * 1024u
        };
        for (TransportKind tk : { TransportKind::SteamP2P, TransportKind::Nakama }) {
            for (size_t sz : sizes) {
                const int32_t csz = ComputeAdaptiveChunkSize(sz, tk, pol);
                const size_t wire = EstimateBase64WireBytes(static_cast<size_t>(csz));
                const uint32_t w  = ComputeInitialWindow(csz, tk, pol);
                CHECK(csz > 0, "Adaptive chunk size positive");
                CHECK(wire < 1048576u, "Adaptive chunk wire size strictly < 1 MB hard ceiling");
                CHECK(w >= 1u && wire * w <= pol.max_in_flight_wire_bytes,
                      "Initial sliding window respects max_in_flight_wire_bytes");
            }
        }
    }

    {
        MpTransferPolicy pol{};
        pol.steam_chunk_bytes              = 384u * 1024u;
        pol.max_chunk_bytes                = 512u * 1024u;
        pol.steam_max_window               = 4u;
        pol.steam_max_in_flight_wire_bytes = 4096u * 1024u;
        pol.max_in_flight_wire_bytes       = 4096u * 1024u;
        pol.retransmit_timeout_sec         = 10.0;
        pol.rx_flush_grace_sec             = 3.0;

        TransferWindowManager mgr;
        mgr.Configure(pol);

        CHECK(!mgr.IsFlushBoostActive(100.0), "Flush boost initially inactive");
        mgr.NotifyChunkReceived(100.0);
        CHECK(mgr.IsFlushBoostActive(102.5), "RX chunk activates flush boost within grace window");
        CHECK(!mgr.IsFlushBoostActive(103.5), "RX flush boost expires cleanly after grace window");

        constexpr uintptr_t kKey = 0x12345678ULL;
        mgr.OnStartTransfer(kKey, 100u * 1024u * 1024u, 10, 384 * 1024, TransportKind::SteamP2P, 200.0);
        CHECK(mgr.IsFlushBoostActive(200.0), "Active send transfer enables flush boost");

        PumpPlan pre_kick = mgr.OnUpdateTick(kKey, 250.0);
        CHECK(!pre_kick.handled, "OnUpdateTick before kickoff ACK delegates to vanilla timeout");

        PumpPlan p0 = mgr.OnAckReceived(kKey, -1, 200.1);
        CHECK(p0.handled && p0.start_chunk == 0 && p0.end_chunk_excl == 4, "Kickoff pumps 0..W-1");
        for (int32_t c = 0; c < 4; ++c) {
            CHECK(mgr.OnChunkSendResult(kKey, c, true, 200.1), "Normal send succeeds");
        }

        PumpPlan p1 = mgr.OnAckReceived(kKey, 0, 200.2);
        CHECK(p1.handled && p1.start_chunk == 4 && p1.end_chunk_excl == 5, "ACK 0 opens slot for chunk 4");
        CHECK(!mgr.OnChunkSendResult(kKey, 4, false, 200.2), "Backpressure stops pumping immediately");

        PumpPlan dup = mgr.OnAckReceived(kKey, 0, 200.25);
        CHECK(dup.handled && dup.start_chunk >= dup.end_chunk_excl, "Stale/duplicate ACK yields empty plan");

        PumpPlan res = mgr.OnUpdateTick(kKey, 200.3);
        CHECK(res.handled && !res.is_retransmit && res.start_chunk == 4 && res.end_chunk_excl == 5,
              "Update tick resumes backpressure-paused chunk 4");
        CHECK(mgr.OnChunkSendResult(kKey, 4, true, 200.3), "Resumed chunk 4 succeeds");

        PumpPlan rt = mgr.OnUpdateTick(kKey, 211.5);
        CHECK(rt.handled && rt.is_retransmit && rt.start_chunk == 1 && rt.end_chunk_excl == 2,
              "Timeout rewinds to last_acked+1 and probes single head chunk");
        CHECK(mgr.OnChunkSendResult(kKey, 1, true, 211.5), "Retransmit head chunk succeeds");

        PumpPlan p_delayed = mgr.OnAckReceived(kKey, 3, 211.55);
        CHECK(p_delayed.handled && p_delayed.start_chunk == 4 && p_delayed.end_chunk_excl == 6,
              "Delayed ACK beyond rewound next_sent (<= max_sent) advances window with halved W=2");
        for (int32_t c = p_delayed.start_chunk; c < p_delayed.end_chunk_excl; ++c) {
            CHECK(mgr.OnChunkSendResult(kKey, c, true, 211.55), "Post-delayed-ACK chunk succeeds");
        }

        double t = 211.6;
        for (int32_t ack = 4; ack <= 9; ++ack) {
            t += 0.05;
            PumpPlan pn = mgr.OnAckReceived(kKey, ack, t);
            for (int32_t c = pn.start_chunk; c < pn.end_chunk_excl; ++c) {
                mgr.OnChunkSendResult(kKey, c, true, t);
            }
        }
        const auto st = mgr.GetStats();
        CHECK(st.transfers_started == 1 && st.transfers_completed == 1 &&
              st.active_send_transfers == 0 && st.dup_acks_ignored == 1 &&
              st.backpressure_pauses == 1 && st.timeout_retransmits == 1 &&
              st.large_cliff_rescues == 1,
              "TransferWindowManager stats exact across full lifecycle");

        mgr.OnStartTransfer(kKey + 1u, 1024u * 1024u, 4, 256 * 1024, TransportKind::Nakama, 300.0);
        CHECK(mgr.GetStats().active_send_transfers == 1, "Second transfer tracked");
        mgr.OnTransferDestroyed(kKey + 1u);
        CHECK(mgr.GetStats().active_send_transfers == 0, "OnTransferDestroyed cleans up slot");
    }

    std::printf("[PASS] clausewitz_kit::mp (FastBase64Encode + AdaptiveChunk + TransferWindowManager) verified\n");
}

bool __fastcall DummyBool2Trig(void* arg1, void* scope) {
    const int32_t expected = static_cast<int32_t>(reinterpret_cast<uintptr_t>(arg1));
    const int32_t actual   = *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(scope) + 0x28);
    return actual == expected;
}

void TestWave1Avx2Mt19937AndJitV3() {
    {
        auto ref_next = [](int32_t st[624], int32_t* idx) -> uint32_t {
            int32_t ci = *idx;
            if (ci == 0) {
                for (int i = 0; i < 624; ++i) {
                    int32_t y = (st[i] & static_cast<int32_t>(0x80000000u)) | (st[(i + 1) % 624] & 0x7FFFFFFF);
                    int32_t v = (y >> 1) ^ st[(i + 397) % 624];
                    if ((y % 2) == 1) v ^= static_cast<int32_t>(0x9908B0DFu);
                    st[i] = v;
                }
            }
            int32_t y = st[ci];
            y ^= (y >> 11);
            y ^= (y << 7) & static_cast<int32_t>(0x9D2C5680u);
            y ^= (y << 15) & static_cast<int32_t>(0xEFC60000u);
            y ^= (y >> 18);
            *idx = (ci + 1) % 624;
            return static_cast<uint32_t>(y);
        };

        const uint32_t seeds[5] = { 0u, 1u, 1444u, 0xDEADBEEFu, 0x80000001u };
        bool mt_ok = true;
        for (uint32_t seed : seeds) {
            int32_t s_ref[624], s_sca[624], s_avx[624];
            uint32_t cur = seed;
            for (int i = 0; i < 624; ++i) {
                cur = cur * 1812433253u + static_cast<uint32_t>(i);
                s_ref[i] = s_sca[i] = s_avx[i] = static_cast<int32_t>(cur);
            }
            int32_t idx_ref = 0, idx_sca = 0, idx_avx = 0;
            for (int step = 0; step < 2000; ++step) {
                const uint32_t r0 = ref_next(s_ref, &idx_ref);
                const uint32_t r1 = algo::bitset_simd::Mt19937NextClausewitzScalar(s_sca, &idx_sca);
                const uint32_t r2 = algo::bitset_simd::HasVarSimdAvx2()
                    ? algo::bitset_simd::Mt19937NextClausewitzAvx2(s_avx, &idx_avx)
                    : r1;
                if (r0 != r1 || r0 != r2 || idx_ref != idx_sca || idx_ref != idx_avx) {
                    mt_ok = false;
                    break;
                }
            }
        }
        CHECK(mt_ok, "MT19937 Clausewitz signed-shift AVX2 == Scalar == Reference across 10,000 steps");
    }

    {
        bool pair_ok = true;
        std::vector<int32_t> pairs;
        std::vector<int32_t> idx_sca, idx_avx;
        uint32_t rng = 0x13579BDFu;
        auto next_u32 = [&]() -> uint32_t {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            return rng;
        };
        for (int32_t len = 0; len <= 660; len += (len < 32 ? 1 : 37)) {
            pairs.resize(static_cast<size_t>(len) * 2u);
            for (int32_t i = 0; i < len; ++i) {
                pairs[static_cast<size_t>(i) * 2u]      = ((next_u32() & 7u) == 0u) ? static_cast<int32_t>(next_u32() % 700u) : 0x286;
                pairs[static_cast<size_t>(i) * 2u + 1u] = static_cast<int32_t>(next_u32());
            }
            for (int32_t q = 0; q < 16; ++q) {
                const int32_t needle = (q < len) ? pairs[static_cast<size_t>(q) * 2u] : static_cast<int32_t>(q * 17 + 3);
                const int32_t p_sca = algo::bitset_simd::FindPairI32KeyScalar(pairs.data(), len, needle);
                const int32_t p_avx = algo::bitset_simd::HasVarSimdAvx2()
                    ? algo::bitset_simd::FindPairI32KeyAvx2(pairs.data(), len, needle)
                    : p_sca;
                if (p_sca != p_avx) pair_ok = false;
            }
            idx_sca.resize(static_cast<size_t>(len));
            idx_avx.resize(static_cast<size_t>(len));
            const int32_t n_sca = algo::bitset_simd::ExtractNonSentinelPairIndicesScalar(pairs.data(), len, 0x286, idx_sca.data());
            const int32_t n_avx = algo::bitset_simd::HasVarSimdAvx2()
                ? algo::bitset_simd::ExtractNonSentinelPairIndicesAvx2(pairs.data(), len, 0x286, idx_avx.data())
                : n_sca;
            if (n_sca != n_avx || std::memcmp(idx_sca.data(), idx_avx.data(), static_cast<size_t>(n_sca) * sizeof(int32_t)) != 0) {
                pair_ok = false;
            }
        }
        CHECK(pair_ok, "CModifier AVX2 FindPairI32Key & ExtractNonSentinelPairIndices exact across all lengths/tails");
    }

    {
        int32_t global_year = 1500;
        ckit::ir::MicroOp ops[3]{};
        ops[0].op        = ckit::ir::MOP_JZ_MEM_I32_EQ;
        ops[0].lhs_id    = 0x28u;
        ops[0].direct_fn = nullptr;
        ops[0].imm       = 42;
        ops[0].target_ip = 4;
        ops[1].op        = ckit::ir::MOP_JZ_MEM_I32_GE;
        ops[1].lhs_id    = 0u;
        ops[1].direct_fn = &global_year;
        ops[1].imm       = 1450;
        ops[1].target_ip = 4;
        ops[2].op         = ckit::ir::MOP_JZ_DIRECT_BOOL2;
        ops[2].native_ptr = reinterpret_cast<void*>(static_cast<uintptr_t>(42));
        ops[2].direct_fn  = reinterpret_cast<void*>(&DummyBool2Trig);
        ops[2].target_ip  = 4;

        ckit::ir::JitTrigFn jfn = ckit::jit::CompileTriggerToX64(ops, 3, false);
        CHECK(jfn != nullptr, "JIT v3.0 CompileTriggerToX64 emits valid machine code");
        if (jfn) {
            alignas(16) uint8_t scope[0x60]{};
            ckit::ir::JitRuntime rt{};
            *reinterpret_cast<int32_t*>(scope + 0x28) = 42;
            CHECK(jfn(nullptr, scope, &rt) == true, "JIT v3.0 trigger true when scope==42 && year>=1450");
            *reinterpret_cast<int32_t*>(scope + 0x28) = 41;
            CHECK(jfn(nullptr, scope, &rt) == false, "JIT v3.0 trigger false when scope!=42");
            *reinterpret_cast<int32_t*>(scope + 0x28) = 42;
            global_year = 1444;
            CHECK(jfn(nullptr, scope, &rt) == false, "JIT v3.0 trigger false when global_year<1450");
        }
    }

    std::printf("[PASS] v3.0.2 Wave-1 (AVX2 MT19937 + AVX2 CModifier + JIT v3.0 opcodes) verified\n");
}

void TestV304AppendedEngineComponents() {
    {
        static eng::algo::StaticPtrCache<1024u, 8u> cache{};
        int dummy_targets[64]{};
        std::atomic<int> resolve_cnt{0};
        std::vector<std::thread> ths;
        for (int t = 0; t < 4; ++t) {
            ths.emplace_back([&]() {
                for (int r = 0; r < 200; ++r) {
                    for (int k = 0; k < 64; ++k) {
                        const uintptr_t key = 0x10000ULL + static_cast<uintptr_t>(k) * 64ULL;
                        const void* v = cache.GetOrResolve(key, 0xABCULL, 0xDEFULL, 100ULL, 1ULL, [&]() -> const void* {
                            resolve_cnt.fetch_add(1, std::memory_order_relaxed);
                            return &dummy_targets[k];
                        });
                        if (v != &dummy_targets[k]) ++g_failures;
                    }
                }
            });
        }
        for (auto& th : ths) th.join();
        const void* out = nullptr;
        CHECK(cache.Lookup(0x10000ULL, 0xABCULL, 0xDEFULL, 100ULL, 1ULL, out) && out == &dummy_targets[0],
              "StaticPtrCache hit on matching stamp");
        CHECK(!cache.Lookup(0x10000ULL, 0xABCULL, 0xDEFULL, 100ULL, 2ULL, out),
              "StaticPtrCache rejects stale session epoch");
        const void* v2 = cache.GetOrResolve(0x10000ULL, 0xABCULL, 0xDEFULL, 100ULL, 2ULL, [&]() -> const void* {
            return &dummy_targets[1];
        });
        CHECK(v2 == &dummy_targets[1] &&
              cache.Lookup(0x10000ULL, 0xABCULL, 0xDEFULL, 100ULL, 2ULL, out) && out == &dummy_targets[1],
              "StaticPtrCache updates stale entry in-place after session reload");
    }

    {
        const char* samples[] = { "A", "TradePower", "china_superregion_01", "MixedCase_Long_Key_Name_1234567890" };
        for (const char* s : samples) {
            const uint32_t n = static_cast<uint32_t>(std::strlen(s));
            char lower_buf[128]{};
            bool non_ascii = false;
            const uint64_t h2 = eng::algo::HashLowerAscii64(s, n);
            const uint64_t h4 = eng::algo::HashLowerAscii64(s, n, lower_buf, non_ascii);
            CHECK(!non_ascii && h2 == h4, "HashLowerAscii64 2-arg and 4-arg overloads match identically");
        }
    }

    {
        ckit::ir::FlatTable tbl{};
        ckit::ir::VarChunk chunk{};
        tbl.chunks[0].store(&chunk, std::memory_order_release);
        ckit::ir::MicroOp ops[3]{};
        ops[0].op     = ckit::ir::MOP_SET_IMM;
        ops[0].lhs_id = 1;
        ops[0].imm    = 10000;
        ops[1].op        = ckit::ir::MOP_JZ_MEM_I32_EQ;
        ops[1].lhs_id    = 0x28u;
        ops[1].imm       = 42;
        ops[1].target_ip = 3;
        ops[2].op     = ckit::ir::MOP_ADD_IMM;
        ops[2].lhs_id = 1;
        ops[2].imm    = 5000;

        ckit::ir::JitBlockFn bfn = ckit::jit::CompileBlockToX64(ops, 3);
        CHECK(bfn != nullptr, "JIT block with MOP_JZ_MEM_I32_EQ compiles cleanly");
        if (bfn) {
            alignas(16) uint8_t scope[0x60]{};
            *reinterpret_cast<int32_t*>(scope + 0x28) = 42;
            ckit::ir::JitRuntime rt{};
            bfn(&tbl, &tbl, scope, 0, &rt);
            CHECK(chunk.val[1] == 15000, "JIT MOP_JZ_MEM_I32_EQ clears live_dst_var_id (no eax clobber corruption)");
        }
    }

    {
        std::unordered_map<std::string, void*> host_map;
        int vals[4]{10, 20, 30, 40};
        host_map["short"] = &vals[0];
        host_map["china_superregion"] = &vals[1];
        host_map["very_long_modifier_key_name_exceeding_sso_16b"] = &vals[2];

        eng::algo::MsvcStringMapMirror mirror;
        void* out = nullptr;
        std::string k1 = "short";
        std::string k2 = "china_superregion";
        std::string k3 = "very_long_modifier_key_name_exceeding_sso_16b";
        std::string kmiss = "nonexistent_key_name";

        CHECK(mirror.TryFind(&host_map, &k1, out) && out == &vals[0], "MsvcStringMapMirror SSO string hit");
        CHECK(mirror.TryFind(&host_map, &k2, out) && out == &vals[1], "MsvcStringMapMirror heap string hit #1");
        CHECK(mirror.TryFind(&host_map, &k3, out) && out == &vals[2], "MsvcStringMapMirror heap string hit #2");
        CHECK(mirror.TryFind(&host_map, &kmiss, out) && out == nullptr, "MsvcStringMapMirror miss returns nullptr");

        host_map["new_dynamic_region_key"] = &vals[3];
        std::string k4 = "new_dynamic_region_key";
        CHECK(mirror.TryFind(&host_map, &k4, out) && out == &vals[3], "MsvcStringMapMirror auto-rebuilds on size change");

        std::string reused_trig_key = "short";
        CHECK(mirror.TryFind(&host_map, &reused_trig_key, out) && out == &vals[0], "trigger_switch branch 0 resolves");
        reused_trig_key = "china_superregion";
        CHECK(mirror.TryFind(&host_map, &reused_trig_key, out) && out == &vals[1], "trigger_switch branch 1 mutated in-place resolves");
        reused_trig_key = "very_long_modifier_key_name_exceeding_sso_16b";
        CHECK(mirror.TryFind(&host_map, &reused_trig_key, out) && out == &vals[2], "trigger_switch branch 2 mutated in-place resolves");
        reused_trig_key = "nonexistent_key_name";
        CHECK(mirror.TryFind(&host_map, &reused_trig_key, out) && out == nullptr, "trigger_switch branch 3 miss resolves nullptr");
        mirror.Reset();
    }

    {
        struct FakeDef {
            std::unordered_set<int32_t> s1;
            std::unordered_set<int32_t> s2;
        } def;
        def.s1.insert(5);
        def.s1.insert(63);
        def.s2.insert(128);
        def.s2.insert(255);

        const auto* raw = reinterpret_cast<const uint8_t*>(&def);
        const size_t off1 = offsetof(FakeDef, s1);
        const size_t off2 = offsetof(FakeDef, s2);
        CHECK(eng::algo::ProbeMsvcUnorderedSetI32(raw, off1, 63, eng::algo::Fnv1aI32(63)), "ProbeMsvcUnorderedSetI32 hit s1");
        CHECK(!eng::algo::ProbeMsvcUnorderedSetI32(raw, off1, 64, eng::algo::Fnv1aI32(64)), "ProbeMsvcUnorderedSetI32 miss s1");
        CHECK(eng::algo::ProbeMsvcUnorderedSetI32(raw, off2, 255, eng::algo::Fnv1aI32(255)), "ProbeMsvcUnorderedSetI32 hit s2");

        static eng::algo::AttrBitset256Cache<256u, 8u> bcache{};
        const auto* ent = bcache.LookupOrBuildDualSet(raw, off1, off2, 0);
        CHECK(ent != nullptr && !ent->incomplete && ent->TestBit(5) && ent->TestBit(63) &&
              ent->TestBit(128) && ent->TestBit(255) && !ent->TestBit(64) && !ent->TestBit(0),
              "AttrBitset256Cache builds exact 256-bit mask from dual MSVC unordered_sets");
    }

    {
        int32_t s_sca[624]{}, s_avx[624]{};
        int32_t i_sca = 0, i_avx = 0;
        for (int i = 0; i < 624; ++i) {
            s_sca[i] = static_cast<int32_t>(i * 1664525u + 1013904223u);
            s_avx[i] = s_sca[i];
        }
        bool rng_ok = true;
        const bool has_avx2 = algo::bitset_simd::HasVarSimdAvx2();
        for (int n = 0; n < 1500; ++n) {
            if (eng::cw::Mt19937NextFast(s_sca, &i_sca, false) != eng::cw::Mt19937NextFast(s_avx, &i_avx, has_avx2)) {
                rng_ok = false;
                break;
            }
        }
        CHECK(rng_ok && i_sca == i_avx, "clausewitz_kit::Mt19937NextFast 1500 draws bit-exact");
    }

    {
        eng::cw::GeoSemiJoinIndex<4u, 256u> geo;
        int g_a1 = 1, g_a2 = 2, g_sr = 3;
        auto* snap = geo.GetOrBuild(1ULL, 0x100ULL, 0x200ULL, 5, [&](auto& s) {
            s.AddEntry(3u, &g_a1, 10);
            s.AddEntry(3u, &g_a1, 11);
            s.AddEntry(3u, &g_a2, 12);
            s.AddEntry(0u, &g_sr, 10);
            s.AddEntry(0u, &g_sr, 11);
            s.AddEntry(0u, &g_sr, 12);
            s.total_valid_cnt = 5;
        });
        CHECK(snap != nullptr && snap->total_valid_cnt == 5, "GeoSemiJoinIndex builds snapshot");
        const auto* a1_list = snap->CacheLeafResult(0x5000ULL, 3u, &g_a1);
        CHECK(a1_list && a1_list->size() == 2 && (*a1_list)[0] == 10 && (*a1_list)[1] == 11, "GeoSemiJoinIndex leaf cache exact");
        bool exact = false;
        std::vector<int32_t> merged = {10, 11, 12};
        const auto* u_list = snap->CacheUnionResult(0x6000ULL, std::move(merged), 1u, exact);
        CHECK(exact && u_list && u_list->size() == 3, "GeoSemiJoinIndex OR-union cache exact");
        const std::vector<int32_t>* c_ptr = nullptr;
        uint8_t c_st = 0;
        CHECK(snap->LookupCached(0x6000ULL, c_ptr, c_st) && c_ptr == u_list && c_st == 1u, "GeoSemiJoinIndex wait-free lookup exact");
        geo.Reset();
    }

    {
        const uintptr_t self_base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
        sig_engine::PeView pe_live{}, pe_off{};
        CHECK(pe_live.InitFromMappedImage(self_base, true) && !pe_live.allow_parallel,
              "PeView(is_live_relocated=true) disables parallel std::thread for DllMain Loader Lock safety");
        CHECK(pe_off.InitFromMappedImage(self_base, false) && pe_off.allow_parallel,
              "PeView(is_live_relocated=false) enables parallel scanning for offline tooling");
    }

    std::printf("[PASS] v3.0.4 Appended 5-Engine Components (StaticPtrCache + MsvcStringMapMirror + AttrBitset256 + ClausewitzRNG + GeoSemiJoin + PeView LoaderLock Guard) verified\n");
}

void TestAtomicEpochBitCacheMultiThread() {
    auto cache = std::make_unique<eng::algo::AtomicEpochBitCache<10u, 37u>>();
    cache->Reset(10u);

    {
        auto bad_k = cache->Prepare(10u, (1ULL << 37) | 1ULL);
        auto bad_e = cache->Prepare(9u, 1ULL);
        auto bad_w = cache->Prepare(10u + eng::algo::AtomicEpochBitCache<10u, 37u>::kMaxEpochOff, 1ULL);
        CHECK(!bad_k.valid, "AtomicEpochBitCache rejects key exceeding kKeyBits");
        CHECK(!bad_e.valid, "AtomicEpochBitCache rejects raw_ep < base_ep");
        CHECK(!bad_w.valid, "AtomicEpochBitCache rejects ep_off >= kMaxEpochOff");
    }

    {
        auto pre_snap = cache->Prepare(10u, 0x12345ULL);
        CHECK(pre_snap.valid, "AtomicEpochBitCache valid pre-reset snap");
        cache->Reset(100u);
        cache->Store(pre_snap, 1u);
        auto post_snap = cache->Prepare(100u, 0x12345ULL);
        uint8_t bit = 9u;
        CHECK(!cache->TryLookup(post_snap, bit), "AtomicEpochBitCache salt blocks stale pre-reset Store");
        cache->Store(post_snap, 0u);
        CHECK(cache->TryLookup(post_snap, bit) && bit == 0u, "AtomicEpochBitCache post-reset Store/Lookup exact");
    }

    std::atomic<uint64_t> epoch{200u};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> hits{0};
    std::atomic<uint64_t> mismatches{0};
    cache->Reset(200u);

    auto writer = [&](uint32_t wid) {
        for (uint32_t i = 0; i < 40000; ++i) {
            if (wid == 0 && (i % 5000u) == 4999u) {
                uint64_t next_ep = epoch.fetch_add(1u, std::memory_order_acq_rel) + 1u;
                if ((i % 15000u) == 14999u) {
                    cache->Reset(next_ep);
                }
            }
            const uint64_t ep = epoch.load(std::memory_order_acquire);
            const uint64_t k  = (static_cast<uint64_t>((i + wid * 31u) & 511u) << 5) | (i & 31u);
            const uint8_t  v  = static_cast<uint8_t>((k ^ ep) & 1ULL);
            auto snap = cache->Prepare(ep, k);
            if (snap.valid && epoch.load(std::memory_order_acquire) == ep) {
                cache->Store(snap, v);
            }
        }
    };

    auto reader = [&]() {
        while (!stop.load(std::memory_order_acquire)) {
            const uint64_t ep = epoch.load(std::memory_order_acquire);
            for (uint64_t k = 0; k < 256; ++k) {
                auto snap = cache->Prepare(ep, k);
                uint8_t bit = 0;
                if (cache->TryLookup(snap, bit) && epoch.load(std::memory_order_acquire) == ep) {
                    hits.fetch_add(1u, std::memory_order_relaxed);
                    const uint8_t expected = static_cast<uint8_t>((k ^ ep) & 1ULL);
                    if (bit != expected) {
                        mismatches.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            }
        }
    };

    std::thread r1(reader), r2(reader);
    std::thread w1(writer, 0u), w2(writer, 1u);
    w1.join(); w2.join();
    stop.store(true, std::memory_order_release);
    r1.join(); r2.join();

    CHECK(mismatches.load() == 0 && hits.load() > 0, "AtomicEpochBitCache 4-thread stress 0 mismatches");
    std::printf("[PASS] algo_core::AtomicEpochBitCache 4-thread stress + Reset salt verified (hits=%llu, mm=%llu)\n",
                static_cast<unsigned long long>(hits.load()),
                static_cast<unsigned long long>(mismatches.load()));
}

void TestSixEngineNextGenPrimitives() {
    {
        algo::WitnessCache<uint32_t, uint32_t, 256u> wc;
        uint32_t active_witness = 77u;
        const bool ok1 = wc.query(10u,
            [&](uint32_t w) { return w == active_witness; },
            [&]() -> std::optional<uint32_t> { return active_witness; });
        const bool ok2 = wc.query_verified(10u,
            [&](uint32_t w) { return w == active_witness; },
            [&]() -> std::optional<uint32_t> { return active_witness; });
        CHECK(ok1 && ok2 && wc.stats().hits >= 1 && wc.stats().verify_mismatches == 0,
              "WitnessCache positive hit & double-blind zero-mismatch");

        algo::IntervalBoundPruner pruner;
        const algo::BoundInterval bounds{ -100, 50 };
        bool called = false;
        CHECK(pruner.decide_ge(200, bounds, 100, [&]() { called = true; return 0LL; }) == true && !called,
              "IntervalBoundPruner exact accept skips expensive eval");
        CHECK(pruner.decide_ge(40, bounds, 100, [&]() { called = true; return 0LL; }) == false && !called,
              "IntervalBoundPruner exact reject skips expensive eval");
        CHECK(pruner.decide_ge_verified(80, bounds, 100, [&]() { return 25LL; }) == true &&
              pruner.stats().verify_mismatches == 0,
              "IntervalBoundPruner double-blind verifier exact");
    }

    {
        auto serialize_ent = [](uint32_t id, eng::save::ShardByteWriter& w) {
            w.write_str("E=");
            w.write_dec_u64(id);
            w.write_char('\n');
        };
        auto p1 = eng::save::ParallelSaveArena::serialize_entities(1000u, 1u, serialize_ent);
        auto p4 = eng::save::ParallelSaveArena::serialize_entities(1000u, 4u, serialize_ent);
        std::vector<uint8_t> b1, b4;
        p1.flatten_into(b1);
        p4.flatten_into(b4);
        CHECK(b1 == b4 && !b1.empty(), "ParallelSaveArena 1-thread vs 4-thread 100% byte-identical");

        ckit::SavePipelineBridge bridge;
        ckit::save::SaveZipOptions zopts{};
        zopts.entry_name        = "gamestate";
        zopts.serialize_threads = 4u;
        zopts.compression_level = 3;
        std::vector<uint8_t> hotjoin_zip;
        const bool hj_ok = bridge.commit_sharded_zip(
            ckit::save::SaveContext::MultiplayerHotjoin,
            L"", 256u, serialize_ent, zopts,
            [&](bool ok, uint64_t bytes) { CHECK(ok && bytes > 0, "Hotjoin SyncDirect callback ok"); },
            [&](const std::vector<uint8_t>& buf) { hotjoin_zip = buf; return !buf.empty(); });
        CHECK(hj_ok && !hotjoin_zip.empty() && !bridge.is_worker_running(),
              "MultiplayerHotjoin uses SyncDirect without spawning async worker");

        wchar_t tmp_dir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp_dir);
        std::wstring save_path = std::wstring(tmp_dir) + L"ckit_standalone_test.eu4";
        const bool sp_ok = bridge.commit_sharded_zip(
            ckit::save::SaveContext::MultiplayerLocal,
            save_path, 256u, serialize_ent, zopts);
        bridge.barrier_flush();
        bridge.shutdown();
        CHECK(sp_ok && GetFileAttributesW(save_path.c_str()) != INVALID_FILE_ATTRIBUTES,
              "MultiplayerLocal AsyncBackground atomic zip commit verified");
        DeleteFileW(save_path.c_str());
    }

    {
        ckit::EpochReadSnapshot<uint32_t> snap;
        snap.rebuild(32u, [](size_t i) { return static_cast<uint32_t>(i * 7u); });
        CHECK(snap.is_fresh() && snap.at(5u) == 35u &&
              (reinterpret_cast<uintptr_t>(snap.data()) % 64u) == 0u,
              "EpochReadSnapshot 64B aligned & deterministic");
        snap.bump_epoch();
        CHECK(!snap.is_fresh(), "EpochReadSnapshot invalidates on bump_epoch");

        ckit::LocDedupIndex loc;
        loc.register_candidate("l_english/core.yml", "base/core.yml", 0u, 100u, 1u);
        loc.register_candidate("l_english/core.yml", "mod/core.yml", 5u, 200u, 2u);
        const auto winners = loc.finalize_winning_set();
        CHECK(winners.files.size() == 1u && winners.duplicate_count_skipped == 1u &&
              loc.should_parse("l_english/core.yml", "mod/core.yml") &&
              !loc.should_parse("l_english/core.yml", "base/core.yml"),
              "LocDedupIndex picks winning load order cleanly");

        ckit::gfx_dx9::TextureDescCache tcache;
        tcache.store(0x1000u, 0x2000u, { 512u, 512u, 21u, 1u });
        ckit::gfx_dx9::TextureLevel0Desc td{};
        CHECK(tcache.lookup(0x1000u, 0x2000u, td) && td.width == 512u, "TextureDescCache hit");
        tcache.on_device_reset();
        CHECK(!tcache.lookup(0x1000u, 0x2000u, td), "TextureDescCache clears on device reset");

        ckit::gfx_dx9::GfxUploadCoalescer coal;
        uint8_t px[16]{};
        for (int i = 0; i < 5; ++i) { px[0] = static_cast<uint8_t>(i); coal.stage(0xABCDu, px, sizeof(px), 2u, 2u); }
        uint32_t dispatches = 0;
        coal.flush([&](const ckit::gfx_dx9::GfxUploadRegion& r) { ++dispatches; CHECK(r.pixels[0] == 4u, "Coalesced latest bytes"); });
        CHECK(dispatches == 1u && coal.stats().coalesced_overwrites == 4u, "GfxUploadCoalescer collapses 5 writes to 1");

        ckit::frame::GovernorCore gov;
        gov.notify_camera_input(1'000'000ULL);
        CHECK(gov.is_camera_interactive(1'100'000ULL) &&
              gov.recommended_present_interval_ms(1'100'000ULL, 66u, 16u) == 16u &&
              gov.recommended_present_interval_ms(1'500'000ULL, 66u, 16u) == 66u,
              "FrameGovernor v2 Input-First Pacing verified");
    }

    {
        const sig_engine::AnchorContract contracts[] = {
            { "save_shard",  sig_engine::EngineCapability::SaveParallelShard, sig_engine::DeterminismProof::BitExact,                true,  true, false },
            { "ai_prune",    sig_engine::EngineCapability::AiExactPrune,      sig_engine::DeterminismProof::BitExact,                true,  true, false },
            { "vfs_meta",    sig_engine::EngineCapability::VfsAssetMeta,      sig_engine::DeterminismProof::IoOnlyChecksumNeutral,   true,  true, false },
            { "gfx_coal",    sig_engine::EngineCapability::GfxUploadCoalesce, sig_engine::DeterminismProof::VisualOnlyRenderIsolated,true,  true, false },
        };
        const uint32_t rvas[] = { 0x1000u, 0x2000u, 0x3000u, 0x4000u };
        const auto summary = sig_engine::CapabilityAuditSummary::AuditFromRvas(contracts, rvas, 4u);
        CHECK(summary.IsAllRequiredResolved() &&
              summary.IsCapabilityMpReady(sig_engine::EngineCapability::SaveParallelShard) &&
              summary.IsCapabilityMpReady(sig_engine::EngineCapability::AiExactPrune) &&
              summary.IsCapabilityMpReady(sig_engine::EngineCapability::VfsAssetMeta) &&
              summary.IsCapabilityMpReady(sig_engine::EngineCapability::GfxUploadCoalesce),
              "sig_engine CapabilityAuditSummary MP-ready across all 4 new capabilities");
    }

    {
        algo::PathMemoCache<uint64_t, int64_t, 256u> pm;
        const int64_t d0 = algo::ExactGridDistance::dist_fixed_1e3(0, 0, 3, 4);
        CHECK(d0 == 5000LL && algo::ExactGridDistance::isqrt64(1000000ULL) == 1000ULL,
              "ExactGridDistance pure-integer isqrt64 & dist_fixed_1e3 exact");
        int calls = 0;
        const int64_t v1 = pm.lookup_or_compute(42ULL, [&]() { ++calls; return d0; });
        const int64_t v2 = pm.lookup_or_compute_verified(42ULL, [&]() { return d0; });
        CHECK(v1 == 5000LL && v2 == 5000LL && calls == 1 && pm.stats().verify_mismatches == 0,
              "PathMemoCache hit & double-blind zero-mismatch");

        ckit::ModifierResetBuffer<int32_t> mrb(128u);
        mrb.touch(5u) = 123;
        mrb.touch(99u) = -45;
        mrb.reset_in_place();
        CHECK(mrb[5u] == 0 && mrb[99u] == 0, "ModifierResetBuffer O(active) in-place reset exact");

        ckit::SharedModifierTable<std::string, int32_t> smt;
        smt.insert("marketplace", 500);
        smt.freeze();
        const int32_t* mv = smt.get(std::string_view("marketplace"));
        CHECK(mv != nullptr && *mv == 500, "SharedModifierTable zero-copy frozen lookup");

        ckit::DeferredChecksumPipeline dcp;
        for (uint32_t i = 0; i < 16u; ++i) {
            std::vector<uint8_t> buf(64u, static_cast<uint8_t>(i + 1u));
            dcp.enqueue_buffer(15u - i, std::move(buf));
        }
        auto fnv_hash = [](uint32_t, const uint8_t* p, size_t n, uint8_t out32[32], uint32_t& out_len) -> bool {
            uint64_t h = 14695981039346656037ULL;
            for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
            std::memcpy(out32, &h, 8);
            out_len = 8u;
            return true;
        };
        CHECK(dcp.start_async(fnv_hash, 4u), "DeferredChecksumPipeline start_async ok");
        uint32_t seen = 0;
        CHECK(dcp.finalize_ordered([&](uint32_t idx, const uint8_t*, uint32_t len) {
            CHECK(idx == seen && len == 8u, "DeferredChecksumPipeline strict ascending order");
            ++seen;
        }) && seen == 16u, "DeferredChecksumPipeline finalized all 16 entries in exact order");

        eng::io::StartupPrefetchEngine sp(64u);
        CHECK(sp.record_access(L"common\\defines.lua", 1024u) &&
              !sp.record_access(L"save games\\ironman.eu4", 4096u) &&
              sp.recorded_count() == 1u,
              "StartupPrefetchEngine records static files & filters dynamic save paths");

        ckit::VfsDirectoryIndex vdi;
        vdi.freeze();
        ckit::vfs::VfsEntryMeta vm{};
        CHECK(vdi.query("save games/test.eu4", vm) == ckit::vfs::VfsLookupResult::BypassDynamic,
              "VfsDirectoryIndex bypasses mutable save games subtree");
    }

    std::printf("[PASS] 6-Engine Next-Gen Primitives (WitnessCache + IntervalBoundPruner + ParallelSaveArena + SavePipelineBridge + EpochReadSnapshot + LocDedupIndex + GfxUploadCoalescer + FrameGovernorV2 + CapabilityAudit + StartupPrefetch + PathMemo + VfsDirIndex + DeferredChecksum + ModifierReuse) verified\n");
}

static std::atomic<int> g_lifecycle_ro_hits{0};
static std::atomic<int> g_lifecycle_wb_hits{0};
static void OnTestRoReset() noexcept { g_lifecycle_ro_hits.fetch_add(1, std::memory_order_relaxed); }
static void OnTestWbReset() noexcept { g_lifecycle_wb_hits.fetch_add(1, std::memory_order_relaxed); }

void TestStructOffsetExtractorAndSessionLifecycleBus() {
    {
        const uint8_t fn_disp1[] = { 0x55, 0x48, 0x8B, 0x81, 0x38, 0x13, 0x00, 0x00, 0xC3 };
        const uint8_t fn_disp2[] = { 0x48, 0x8B, 0x96, 0x38, 0x13, 0x00, 0x00, 0xC3 };
        const uint8_t fn_disp_bad[] = { 0x48, 0x8B, 0x96, 0x40, 0x13, 0x00, 0x00, 0xC3 };
        const uint8_t fn_neg_disp8[] = { 0x48, 0x8B, 0x45, 0xF0, 0xC3 };
        const uint8_t fn_stride[] = { 0x48, 0x69, 0xC2, 0x10, 0x2E, 0x00, 0x00, 0xC3 };
        const uint8_t fn_bittest[] = { 0xF6, 0x81, 0x58, 0x09, 0x00, 0x00, 0x10, 0xC3 };
        const uint8_t fn_bittest_bad_aux[] = { 0xF6, 0x81, 0x58, 0x09, 0x00, 0x00, 0x20, 0xC3 };
        const uint8_t fn_ambig[] = {
            0x48, 0x8B, 0x81, 0x38, 0x13, 0x00, 0x00,
            0x48, 0x8B, 0x81, 0x48, 0x13, 0x00, 0x00
        };

        sig_engine::StructFieldSpec spec{};
        spec.name = "CCountry::owned_provs";
        spec.min_valid = 0x100u;
        spec.max_valid = 0x8000u;
        spec.required = true;
        spec.anchor_count = 2u;
        spec.anchors[0] = { {0x48, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00},
                            {0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00},
                            7u, 3u, 4u, 0u, 0u, sig_engine::FieldExtractKind::Disp8Or32, 256u };
        spec.anchors[1] = { {0x48, 0x8B, 0x96, 0x00, 0x00, 0x00, 0x00},
                            {0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00},
                            7u, 3u, 4u, 0u, 0u, sig_engine::FieldExtractKind::Disp8Or32, 256u };

        const uint8_t* ptrs_ok[2] = { fn_disp1, fn_disp2 };
        const size_t   lens_ok[2] = { sizeof(fn_disp1), sizeof(fn_disp2) };
        uint32_t out_off = 0u;
        bool conflict = false;
        CHECK(sig_engine::ResolveStructFieldConsensusFromBuffers(spec, ptrs_ok, lens_ok, out_off, &conflict) &&
              out_off == 0x1338u && !conflict,
              "StructFieldExtractor multi-anchor Disp32 consensus exact");

        const uint8_t* ptrs_quorum_miss[2] = { fn_disp1, nullptr };
        const size_t   lens_quorum_miss[2] = { sizeof(fn_disp1), 0u };
        out_off = 0u;
        conflict = false;
        CHECK(!sig_engine::ResolveStructFieldConsensusFromBuffers(spec, ptrs_quorum_miss, lens_quorum_miss, out_off, &conflict) &&
              !conflict && out_off == 0u,
              "StructFieldExtractor enforces 2-of-2 quorum fail-closed");

        const uint8_t* ptrs_bad[2] = { fn_disp1, fn_disp_bad };
        const size_t   lens_bad[2] = { sizeof(fn_disp1), sizeof(fn_disp_bad) };
        out_off = 0u;
        conflict = false;
        CHECK(!sig_engine::ResolveStructFieldConsensusFromBuffers(spec, ptrs_bad, lens_bad, out_off, &conflict) &&
              conflict && out_off == 0u,
              "StructFieldExtractor rejects anchor disagreement fail-closed");

        sig_engine::StructFieldAnchor neg_anc = {
            {0x48, 0x8B, 0x45, 0x00},
            {0xFF, 0xFF, 0xFF, 0x00},
            4u, 3u, 1u, 0u, 0u, sig_engine::FieldExtractKind::Disp8Or32, 64u
        };
        uint32_t neg_off = 0u;
        CHECK(!sig_engine::ExtractFieldFromBytes(fn_neg_disp8, sizeof(fn_neg_disp8), neg_anc, neg_off),
              "StructFieldExtractor rejects signed negative disp8");

        uint32_t ambig_off = 0u;
        CHECK(sig_engine::ExtractFieldStatusFromBytes(fn_ambig, sizeof(fn_ambig), spec.anchors[0], ambig_off) ==
                  sig_engine::ExtractStatus::Ambiguous,
              "StructFieldExtractor flags ambiguous duplicate matches as ExtractStatus::Ambiguous");

        sig_engine::StructFieldAnchor stride_anc = {
            {0x48, 0x69, 0xC2, 0x00, 0x00, 0x00, 0x00},
            {0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00},
            7u, 3u, 4u, 0u, 0u, sig_engine::FieldExtractKind::ImulStride, 256u
        };
        uint32_t stride_val = 0u;
        CHECK(sig_engine::ExtractFieldFromBytes(fn_stride, sizeof(fn_stride), stride_anc, stride_val) &&
              stride_val == 0x2E10u,
              "StructFieldExtractor extracts ImulStride 0x2E10 exact");

        sig_engine::StructFieldAnchor bit_anc = {
            {0xF6, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00},
            {0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00},
            7u, 2u, 4u, 6u, 1u, sig_engine::FieldExtractKind::BitTestMask, 256u
        };
        uint32_t bit_off = 0u, bit_mask = 0u;
        CHECK(sig_engine::ExtractFieldFromBytes(fn_bittest, sizeof(fn_bittest), bit_anc, bit_off, &bit_mask) &&
              bit_off == 0x958u && bit_mask == 0x10u,
              "StructFieldExtractor extracts BitTestMask offset & bitmask exact");

        sig_engine::StructFieldSpec bit_spec{};
        bit_spec.name = "flags_bit";
        bit_spec.anchor_count = 2u;
        bit_spec.anchors[0] = bit_anc;
        bit_spec.anchors[1] = bit_anc;
        const uint8_t* bit_ptrs_bad[2] = { fn_bittest, fn_bittest_bad_aux };
        const size_t   bit_lens_bad[2] = { sizeof(fn_bittest), sizeof(fn_bittest_bad_aux) };
        uint32_t bit_c_off = 0u, bit_c_aux = 0u;
        bool bit_conflict = false;
        CHECK(!sig_engine::ResolveStructFieldConsensusFromBuffers(
                  bit_spec, bit_ptrs_bad, bit_lens_bad, bit_c_off, &bit_conflict, &bit_c_aux) &&
              bit_conflict,
              "StructFieldExtractor rejects BitTestMask aux bitmask disagreement fail-closed");

        const sig_engine::StructFieldSpec specs[2] = { spec, spec };
        const bool resolved[2] = { true, false };
        const bool conflicts[2] = { false, true };
        const auto audit = sig_engine::AuditStructLayout(specs, resolved, conflicts, 2u);
        CHECK(audit.total == 2u && audit.resolved == 1u &&
              audit.required_missing == 1u && audit.consensus_conflicts == 1u &&
              !audit.all_required_ok,
              "AuditStructLayout accurately flags required missing & consensus conflict");
        CHECK(!sig_engine::AuditStructLayout(nullptr, resolved, conflicts, 2u).all_required_ok &&
              !sig_engine::AuditStructLayout(specs, resolved, conflicts, 0u).all_required_ok,
              "AuditStructLayout fails closed on null specs or zero count");
    }

    {
        g_lifecycle_ro_hits.store(0, std::memory_order_relaxed);
        g_lifecycle_wb_hits.store(0, std::memory_order_relaxed);

        ckit::lifecycle::SessionLifecycleBus<8u> bus;
        CHECK(bus.RegisterReadOnlyCache(&OnTestRoReset) &&
              bus.RegisterReadOnlyCache(&OnTestRoReset) &&
              bus.RegisterWriteBackStore(&OnTestWbReset) &&
              bus.read_only_count() == 1u && bus.write_back_count() == 1u,
              "SessionLifecycleBus registers ReadOnlyCache & WriteBackStore idempotently");

        bus.NotifyWorldInitBegin(0x1000u);
        uintptr_t prev = 0u;
        CHECK(!bus.PollWorldPointer(0x1000u, &prev) &&
              g_lifecycle_ro_hits.load() == 0 && g_lifecycle_wb_hits.load() == 0,
              "SessionLifecycleBus NotifyWorldInitBegin prevents spurious PollWorldPointer trigger");

        const uint64_t re0 = bus.read_epoch();
        const uint64_t we0 = bus.writeback_epoch();
        bus.NotifyPostSaveLoad(0x1000u);
        CHECK(g_lifecycle_ro_hits.load() == 1 && g_lifecycle_wb_hits.load() == 0 &&
              bus.read_epoch() == re0 + 2u && (bus.read_epoch() & 1u) == 0u &&
              bus.writeback_epoch() == we0,
              "SessionLifecycleBus PostSaveLoad invalidates ReadOnlyCache ONLY (WriteBackStore preserved)");

        bus.NotifyWorldInitBegin(0x2000u);
        CHECK(g_lifecycle_ro_hits.load() == 2 && g_lifecycle_wb_hits.load() == 0,
              "SessionLifecycleBus NotifyWorldInitBegin(W2) clears stale W1 ReadOnlyCaches immediately");

        std::atomic<int> winners{0};
        std::vector<std::thread> racers;
        for (int t = 0; t < 4; ++t) {
            racers.emplace_back([&]() {
                uintptr_t p = 0u;
                if (bus.PollWorldPointer(0x3000u, &p)) {
                    if (p == 0x2000u) winners.fetch_add(1, std::memory_order_relaxed);
                }
                CHECK((bus.read_epoch() & 1u) == 0u && g_lifecycle_ro_hits.load() >= 3,
                      "PollWorldPointer racing thread only proceeds after invalidation completes");
            });
        }
        for (auto& th : racers) th.join();
        CHECK(winners.load() == 1 && g_lifecycle_ro_hits.load() == 3 && g_lifecycle_wb_hits.load() == 0,
              "SessionLifecycleBus concurrent PollWorldPointer serializes invalidation cleanly");

        bus.NotifyPreWorldDestroy();
        CHECK(bus.observed_world() == 0u &&
              g_lifecycle_ro_hits.load() == 4 && g_lifecycle_wb_hits.load() == 1 &&
              bus.writeback_epoch() == we0 + 2u,
              "SessionLifecycleBus PreWorldDestroy clears observed_world_ & invalidates BOTH stores");
    }

    std::printf("[PASS] StructOffsetExtractor (signed disp + quorum + aux consensus) & SessionLifecycleBus (ABA-safe + concurrent serialization) verified\n");
}

void TestNewSharedSdkPrimitives() {
    {
        struct alignas(8) MockFlag { uint8_t raw[0x30]{}; };
        std::vector<MockFlag> arr(32);
        for (uint32_t i = 0u; i < 32u; ++i) {
            const uint32_t fid = (i == 5u || i == 20u) ? 777u : (1000u + i * 7u);
            std::memcpy(arr[i].raw + 0x08, &fid, 4u);
        }
        eng::algo::FlagContainerSlot slot{};
        eng::algo::RebuildFlagSlot(slot, 0x1234u, arr[0].raw, 32, 1u);
        CHECK(eng::algo::ProbeFlagSlot(slot, arr[0].raw, 32, 777u) == arr[5].raw,
              "FlagContainerIndex preserves first-match on duplicate IDs");
        CHECK(eng::algo::ProbeFlagSlot(slot, arr[0].raw, 32, 1000u + 31u * 7u) == arr[31].raw,
              "FlagContainerIndex finds last entry");
        CHECK(eng::algo::ProbeFlagSlot(slot, arr[0].raw, 32, 999999u) == nullptr,
              "FlagContainerIndex rejects missing key");
    }

    {
        std::mt19937_64 rng(0x5A17D00Du);
        std::vector<eng::algo::KeyVal16> a(512), ref(512), tmp;
        for (size_t i = 0u; i < a.size(); ++i) {
            const int32_t k = static_cast<int32_t>(static_cast<int32_t>(rng() % 21u) - 10);
            a[i] = eng::algo::KeyVal16{k, 0u, rng()};
        }
        ref = a;
        std::sort(ref.begin(), ref.end(), eng::algo::KeyVal16Less);
        eng::algo::RadixSortKeyVal16Sequential(a.data(), a.size(), tmp);
        CHECK(std::memcmp(a.data(), ref.data(), a.size() * sizeof(eng::algo::KeyVal16)) == 0,
              "RadixSortKeyVal16Sequential matches std::sort bit-exactly (signed keys + val tie-break)");

        std::vector<int32_t> heap = { 50, 30, 20, 10, 40, 15, 5, 25, 35, 1 };
        const int32_t n = static_cast<int32_t>(heap.size());
        auto min_prior = [](int32_t lhs, int32_t rhs) noexcept { return lhs < rhs; };
        for (int32_t i = (n >> 1) - 1; i >= 0; --i) {
            eng::algo::FloydBinaryHeapSiftDown(heap.data(), n, i, min_prior);
        }
        bool heap_ok = (heap[0] == 1);
        for (int32_t i = 0; i < n; ++i) {
            const int32_t l = i * 2 + 1;
            const int32_t r = l + 1;
            if (l < n && heap[l] < heap[i]) heap_ok = false;
            if (r < n && heap[r] < heap[i]) heap_ok = false;
        }
        CHECK(heap_ok, "FloydBinaryHeapSiftDown builds valid min-heap");
    }

    {
        ckit::jit::CompactX64Asm a;
        const uint32_t lbl_done = a.NewLabel();
        a.B(0xF3u, 0x0Fu, 0x1Eu, 0xFAu);
        a.B(0xB8u); a.I32(42);
        a.EmitJmp(lbl_done);
        a.B(0x31u, 0xC0u);
        a.Bind(lbl_done);
        a.B(0xC3u);
        CHECK(a.ResolveFixups(), "CompactX64Asm ResolveFixups succeeded");

        ckit::jit::DualMapWxCodeSlabPool pool;
        using FnRetU32 = uint32_t(__fastcall*)();
        auto fn = reinterpret_cast<FnRetU32>(pool.Commit(a.code.data(), a.code.size(), true));
        CHECK(fn != nullptr && pool.VerifyCurrentSlabRxProtection(),
              "DualMapWxCodeSlabPool commits PAGE_EXECUTE_READ W^X code");
        if (fn) {
            CHECK(fn() == 42u, "DualMapWxCodeSlabPool executed CompactX64Asm stub accurately");
        }
        pool.ReleaseAll();
    }

    {
        const char text_pool[] = "alpha\0beta\0gamma\0";
        alignas(8) uint8_t loc_mgr[0x40]{};
        const char* text_ptr = text_pool;
        std::memcpy(loc_mgr + 0x20, &text_ptr, sizeof(text_ptr));
        const uint8_t* mgr_ptr = loc_mgr;

        ckit::loc::LocHashEntry entries[3]{
            { 100ULL, 0, 0 },
            { 100ULL, 6, 0 },
            { 200ULL, 11, 0 },
        };
        alignas(8) uint8_t loc_obj[0x40]{};
        const ckit::loc::LocHashEntry* data_p = entries;
        const int32_t cnt = 3;
        std::memcpy(loc_obj + 0x20, &data_p, sizeof(data_p));
        std::memcpy(loc_obj + 0x2C, &cnt, sizeof(cnt));

        ckit::loc::LocHashTableCache cache;
        std::atomic<uint32_t> mutating{0u};
        std::atomic<uint32_t> epoch{1u};
        bool handled = false;
        auto fallback = [](const uint8_t*, uint64_t) noexcept -> const char* { return "FALLBACK"; };

        const char* r1 = ckit::loc::LocFindByHashFast(loc_obj, 100ULL, cache, &mgr_ptr, 0x20u, mutating, epoch, 0u, fallback, handled, 1u);
        CHECK(handled && r1 && std::strcmp(r1, "alpha") == 0, "LocFindByHashFast preserves first-entry semantics");
        const char* r2 = ckit::loc::LocFindByHashFast(loc_obj, 200ULL, cache, &mgr_ptr, 0x20u, mutating, epoch, 0u, fallback, handled, 1u);
        CHECK(handled && r2 && std::strcmp(r2, "gamma") == 0, "LocFindByHashFast resolves second hash");
        const char* r3 = ckit::loc::LocFindByHashFast(loc_obj, 999ULL, cache, &mgr_ptr, 0x20u, mutating, epoch, 0u, fallback, handled, 1u);
        CHECK(handled && r3 == nullptr, "LocFindByHashFast returns nullptr on miss");
    }

    {
        alignas(16) uint8_t gfx[0x200]{};
        const int32_t vp[2] = { 1920, 1080 };
        const float   gs[2] = { 1.0f, 1.0f };
        const float   mp[2] = { 0.0f, 0.0f };
        std::memcpy(gfx + 0x178, vp, sizeof(vp));
        std::memcpy(gfx + 0x1D8, gs, sizeof(gs));
        std::memcpy(gfx + 0x40, mp, sizeof(mp));

        alignas(16) uint8_t root[0x180]{};
        alignas(16) uint8_t child_vis[0x180]{};
        alignas(16) uint8_t child_invis[0x180]{};
        uint8_t* kids[2] = { child_invis, child_vis };

        root[0x154] = 1u;
        root[0x138] = 1u;
        const int32_t ccnt = 2;
        uint8_t* const* kids_p = kids;
        std::memcpy(root + 0xD0, &kids_p, sizeof(kids_p));
        std::memcpy(root + 0xDC, &ccnt, sizeof(ccnt));
        const float rx = 10.0f, ry = 20.0f;
        std::memcpy(root + 0x80, &rx, 4u);
        std::memcpy(root + 0x84, &ry, 4u);

        child_invis[0x154] = 0u;
        child_vis[0x154]   = 1u;
        const float cx = 5.0f, cy = 7.0f;
        std::memcpy(child_vis + 0x80, &cx, 4u);
        std::memcpy(child_vis + 0x84, &cy, 4u);

        void* out_buf[8]{};
        ckit::gui::PdxPtrArray out_render{ out_buf, 8, 0 };
        const float init_pos[2] = { 1.0f, 2.0f };
        uint64_t skips = 0u;
        ckit::gui::Render2dTreeIterative(gfx, init_pos, root, nullptr, &out_render, nullptr, nullptr, 1.0f, 0u, nullptr, skips);
        float final_x = 0.0f, final_y = 0.0f;
        std::memcpy(&final_x, child_vis + 0xC0, 4u);
        std::memcpy(&final_y, child_vis + 0xC4, 4u);
        CHECK(out_render.size == 2 && out_buf[0] == root && out_buf[1] == child_vis &&
              skips == 1u && final_x == 16.0f && final_y == 29.0f,
              "Render2dTreeIterative skips invisible leaf and accumulates transforms accurately");
    }

    {
        static int s_div0_calls = 0;
        s_div0_calls = 0;
        ckit::ir::JitRuntime rt{};
        rt.alloc_chunk = [](ckit::ir::FlatTable* tbl, uint32_t ci) -> ckit::ir::VarChunk* {
            if (ci >= ckit::ir::kMaxChunks) return nullptr;
            ckit::ir::VarChunk* c = tbl->chunks[ci].load(std::memory_order_relaxed);
            if (!c) {
                c = new ckit::ir::VarChunk{};
                tbl->chunks[ci].store(c, std::memory_order_relaxed);
            }
            return c;
        };
        rt.div_zero_cb = [](void*, void*, uint64_t, ckit::ir::FlatTable*, ckit::ir::FlatTable*) {
            ++s_div0_calls;
        };

        ckit::ir::MicroOp div_ops[3]{};
        div_ops[0].op = ckit::ir::MOP_SET_IMM; div_ops[0].lhs_id = 1; div_ops[0].imm = 1000;
        div_ops[1].op = ckit::ir::MOP_SET_IMM; div_ops[1].lhs_id = 2; div_ops[1].imm = 0;
        div_ops[2].op = ckit::ir::MOP_DIV_VAR; div_ops[2].lhs_id = 1; div_ops[2].rhs_id = 2;
        int dummy_eff = 1;
        div_ops[2].div_fallback_eff = &dummy_eff;
        auto fn_div = ckit::jit::CompileBlockToX64(div_ops, 3u, true);
        CHECK(fn_div != nullptr, "P0-2 JIT compiles div-by-0 with fallback");
        if (fn_div) {
            ckit::ir::FlatTable tbl{};
            fn_div(&tbl, &tbl, nullptr, 0, &rt);
            CHECK(s_div0_calls == 1, "P0-2 div_fallback_eff must fire when rhs folds to 0");
            for (auto& cp : tbl.chunks) delete cp.load(std::memory_order_relaxed);
        }

        ckit::ir::MicroOp id_ops[2]{};
        id_ops[0].op = ckit::ir::MOP_SET_IMM; id_ops[0].lhs_id = 2; id_ops[0].imm = 0;
        id_ops[1].op = ckit::ir::MOP_ADD_VAR; id_ops[1].lhs_id = 3; id_ops[1].rhs_id = 2;
        auto fn_id = ckit::jit::CompileBlockToX64(id_ops, 2u, true);
        CHECK(fn_id != nullptr, "P0-2 JIT compiles non-present identity add-0");
        if (fn_id) {
            ckit::ir::FlatTable tbl{};
            fn_id(&tbl, &tbl, nullptr, 0, &rt);
            ckit::ir::VarChunk* c0 = tbl.chunks[0].load(std::memory_order_relaxed);
            CHECK(c0 != nullptr && ((c0->present[0] >> 3) & 1ULL) != 0ULL,
                  "P0-2 identity op on non-present var must preserve FlatTable::present bit");
            for (auto& cp : tbl.chunks) delete cp.load(std::memory_order_relaxed);
        }
    }

    {
        ckit::frame::GovernorCore gov;
        ckit::frame::GovernorPolicy pol{};
        pol.fg_speed5_render_ms = 100.0;
        gov.Init(pol);
        for (uint32_t i = 0u; i < 1500u; ++i) gov.RecordFrameRenderUs(i * 50000ULL, 40000ULL);
        for (uint32_t i = 1500u; i < 3000u; ++i) gov.RecordFrameRenderUs(i * 50000ULL, 8000ULL);
        CHECK(gov.RenderP95Us() < 25000ULL, "P0-6 P2Quantile95 forgets ancient early-game spikes");

        gov.ResetRenderThrottle();
        gov.reset_pacing_telemetry();
        uint64_t ts = 1000000ULL;
        for (uint32_t i = 0u; i < 40u; ++i) {
            ts += 40000ULL;
            gov.RecordFrameRenderUs(ts, 8000ULL);
        }
        const uint32_t m0 = gov.ComputeAdaptiveIntervalMs(ts, 16u, 100u, 16u, 250000ULL, 500000ULL, 20u);
        ts += 40000ULL;
        gov.RecordFrameRenderUs(ts, 8150ULL);
        const uint32_t m1 = gov.ComputeAdaptiveIntervalMs(ts, 16u, 100u, 16u, 250000ULL, 500000ULL, 20u);
        CHECK(m0 == m1, "P0-6 Schmitt deadband suppresses steady-state +/-1ms jitter");

        ckit::sched::EwmaCostTable<256u> tab{};
        const uintptr_t k = 0x12340ULL;
        for (int i = 0; i < 16; ++i) tab.Update(k, 1000u);
        tab.Update(k, 16000u);
        const uint32_t after_spike = tab.Lookup(k);
        CHECK(after_spike < 4000u, "P0-6 CompactCusumQ4 rejects 1-tick spike");
        tab.Update(k, 1000u);
        tab.Update(k, 16000u);
        tab.Update(k, 16000u);
        tab.Update(k, 16000u);
        CHECK(tab.Lookup(k) >= 12000u, "P0-6 CompactCusumQ4 tracks 3-tick 16x regime shift");
    }

    std::printf("[PASS] Shared SDK primitives (FlagContainerIndex + RadixSortKeyVal16 + DualMapWxCodeSlabPool/CompactX64Asm + LocHashTableCache + Render2dTreeIterative + P0-2/P0-6) verified\n");
}

void TestWaveBPrimitives() {
    {
        using DeltaA = ckit::dbsp::ZDelta<uint32_t, uint32_t>;
        using DeltaB = ckit::dbsp::ZDelta<uint32_t, uint32_t>;
        static ckit::dbsp::TlsDeltaBumpLog<DeltaA, 256u> log_a;
        static ckit::dbsp::TlsDeltaBumpLog<DeltaB, 256u> log_b;
        static ckit::dbsp::FlatIndexedZSet<uint32_t, uint32_t, 64u, 512u> idx_a;
        static ckit::dbsp::FlatIndexedZSet<uint32_t, uint32_t, 64u, 512u> idx_b;
        idx_a.Clear();
        idx_b.Clear();

        std::map<std::pair<uint32_t, uint32_t>, int64_t> ref_a, ref_b;
        std::map<std::tuple<uint32_t, uint32_t, uint32_t>, int64_t> inc_join;
        std::mt19937 rng(0xDB590007u);

        for (int round = 0; round < 40; ++round) {
            log_a.Clear();
            log_b.Clear();
            const int na = 1 + static_cast<int>(rng() % 12u);
            const int nb = 1 + static_cast<int>(rng() % 12u);
            for (int i = 0; i < na; ++i) {
                const uint32_t k = rng() % 8u;
                const uint32_t v = rng() % 6u;
                const int32_t  w = (rng() & 1u) ? 1 : -1;
                CHECK(log_a.Push(DeltaA{ k, v, w }), "DBSP log_a push");
                ref_a[{ k, v }] += w;
                if (ref_a[{ k, v }] == 0) ref_a.erase({ k, v });
            }
            for (int i = 0; i < nb; ++i) {
                const uint32_t k = rng() % 8u;
                const uint32_t v = rng() % 6u;
                const int32_t  w = (rng() & 1u) ? 1 : -1;
                CHECK(log_b.Push(DeltaB{ k, v, w }), "DBSP log_b push");
                ref_b[{ k, v }] += w;
                if (ref_b[{ k, v }] == 0) ref_b.erase({ k, v });
            }
            const uint32_t ca = log_a.ConsolidateInPlace();
            const uint32_t cb = log_b.ConsolidateInPlace();
            const bool ok = ckit::dbsp::DbspBilinearJoinZeroAlloc(
                idx_a, idx_b, log_a.Data(), ca, log_b.Data(), cb,
                [&](uint32_t k, uint32_t va, uint32_t vb, int32_t dw) noexcept {
                    auto key = std::make_tuple(k, va, vb);
                    inc_join[key] += dw;
                    if (inc_join[key] == 0) inc_join.erase(key);
                });
            CHECK(ok, "DBSP bilinear join succeeded without overflow");

            std::map<std::tuple<uint32_t, uint32_t, uint32_t>, int64_t> oracle;
            for (const auto& [ka, wa] : ref_a) {
                for (const auto& [kb, wb] : ref_b) {
                    if (ka.first == kb.first) {
                        const int64_t p = wa * wb;
                        if (p != 0) oracle[{ ka.first, ka.second, kb.second }] += p;
                    }
                }
            }
            CHECK(inc_join == oracle, "DBSP zero-alloc bilinear join exact parity");
        }

        uint64_t arr[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };
        ckit::dbsp::ClosedSourceIvmGuard guard{};
        guard.Capture(arr, 8u, sizeof(uint64_t), 1u);
        CHECK(guard.Matches(arr, 8u, sizeof(uint64_t), 1u), "ClosedSourceIvmGuard matches unchanged container");
        arr[4] = 999;
        CHECK(!guard.Matches(arr, 8u, sizeof(uint64_t), 1u), "ClosedSourceIvmGuard detects silent mid-element mutation");

        static ckit::dbsp::DbspBitMatrix3And<128u> bm;
        bm.Clear();
        bm.SetPlaneBit(0u, 3u, 70u, true);
        bm.SetPlaneBit(1u, 3u, 70u, true);
        CHECK(!bm.IsEligible(3u, 70u), "BitMatrix3And requires all 3 planes");
        bm.SetPlaneBit(2u, 3u, 70u, true);
        CHECK(bm.IsEligible(3u, 70u), "BitMatrix3And sets output bit when all 3 planes true");
        bm.SetPlaneBit(0u, 3u, 5u, true);
        bm.SetPlaneBit(1u, 3u, 5u, true);
        bm.SetPlaneBit(2u, 3u, 5u, true);
        uint32_t cols[4]{};
        uint32_t n_cols = 0u;
        bm.ForEachEligibleInRow(3u, 128u, [&](uint32_t c) noexcept { if (n_cols < 4u) cols[n_cols++] = c; });
        CHECK(n_cols == 2u && cols[0] == 5u && cols[1] == 70u, "BitMatrix3And TZCNT sparse scan order");
        bm.SetPlaneBit(1u, 3u, 5u, false);
        CHECK(!bm.IsEligible(3u, 5u) && bm.IsEligible(3u, 70u), "BitMatrix3And incremental clear");
    }

    {
        const algo_core::PredicatePurity pur[4] = {
            algo_core::PredicatePurity::P0_StrictPure,
            algo_core::PredicatePurity::P1_GuardDep,
            algo_core::PredicatePurity::P2_TempWriteBarrier,
            algo_core::PredicatePurity::P0_StrictPure
        };
        const uint64_t prereq[4] = { 0ULL, 1ULL << 0u, 0ULL, 0ULL };
        const uint32_t weights[4] = { 500u, 10u, 100u, 10u };
        uint64_t samples[16]{};
        for (uint32_t i = 0u; i < 16u; ++i) {
            samples[i] = 0b1101ULL;
        }
        uint32_t ord[4]{};
        const bool ok = algo_core::ScheduleConjunctionWithPurityLattice(4u, pur, prereq, samples, 16u, weights, ord, 0u);
        CHECK(ok && ord[0] == 0u && ord[1] == 1u && ord[2] == 2u && ord[3] == 3u,
              "PurityLattice enforces p0 < p1 prerequisite and P2 barrier");

        const uint64_t no_prereq[4] = { 0ULL, 0ULL, 0ULL, 0ULL };
        const bool ok2 = algo_core::ScheduleConjunctionWithPurityLattice(4u, pur, no_prereq, samples, 16u, weights, ord, 0u);
        CHECK(ok2 && ord[0] == 1u && ord[1] == 0u && ord[2] == 2u && ord[3] == 3u,
              "PurityLattice reorders within P0/P1 segment while respecting P2 barrier");

        const uint32_t cyc_prereq[2] = { 1u << 1u, 1u << 0u };
        uint32_t cyc_ord[2]{};
        CHECK(!algo_core::SolvePartialOrderConjunctionDP(2u, samples, 16u, weights, cyc_prereq, cyc_ord, 0u),
              "SolvePartialOrderConjunctionDP fails closed on cyclic prereq");
    }

    {
        std::vector<uint8_t> buf(4096u);
        std::mt19937 rng(0xC32C2026u);
        for (size_t i = 0u; i < buf.size(); ++i) buf[i] = static_cast<uint8_t>(rng() & 0xFFu);

        const size_t test_lens[] = {
            0u, 1u, 2u, 3u, 4u, 7u, 8u, 15u, 16u, 31u, 32u, 63u, 64u, 127u, 128u,
            255u, 256u, 511u, 512u, 767u, 768u, 769u, 1023u, 1024u, 1536u, 2496u, 3072u, 4095u, 4096u
        };
        for (size_t len : test_lens) {
            const uint32_t sw = ckit::oos::Crc32cSoftSlice8(0x12345678u, buf.data(), len);
            const uint32_t hw = ckit::oos::Crc32cHardware(0x12345678u, buf.data(), len);
            const uint32_t au = ckit::oos::Crc32cAuto(0x12345678u, buf.data(), len);
            if (!(sw == hw && sw == au)) {
                std::printf("[FAIL] CRC32C HW/SW mismatch len=%zu sw=0x%08X hw=0x%08X\n", len, sw, hw);
                ++g_failures;
            }
        }

        auto host   = std::make_unique<ckit::oos::MerkleOosLocator>();
        auto client = std::make_unique<ckit::oos::MerkleOosLocator>();
        host->Reset();
        client->Reset();
        for (int32_t day = 1; day <= 70; ++day) {
            uint64_t val = static_cast<uint64_t>(day) * 1000ULL + 7ULL;
            host->UpdateEntity(ckit::oos::SubsysId::CountryEcon, 42u, &val, sizeof(val));
            client->UpdateEntity(ckit::oos::SubsysId::CountryEcon, 42u, &val, sizeof(val));

            uint64_t pop = static_cast<uint64_t>(day) * 55ULL;
            host->UpdateEntity(ckit::oos::SubsysId::PopJobs, 1337u, &pop, sizeof(pop));
            uint64_t pop_c = (day >= 53) ? (pop ^ 1ULL) : pop;
            client->UpdateEntity(ckit::oos::SubsysId::PopJobs, 1337u, &pop_c, sizeof(pop_c));

            host->CommitDay(day);
            client->CommitDay(day);
        }
        int32_t div_day = -1;
        ckit::oos::SubsysId div_sub = ckit::oos::SubsysId::Count;
        uint32_t div_ent = 0xFFFFFFFFu;
        const int32_t idx = host->FindFirstDivergingDay(*client, div_day, div_sub, div_ent);
        const uint32_t cur_ent = host->SubsysTree(ckit::oos::SubsysId::PopJobs)
                                     .FindFirstDivergingEntity(client->SubsysTree(ckit::oos::SubsysId::PopJobs));
        if (!(idx >= 0 && div_day == 53 && div_sub == ckit::oos::SubsysId::PopJobs && cur_ent == 1337u)) {
            std::printf("[FAIL] MerkleOosLocator pinpoints exact OOS (day=%d subsys=%u entity=%u)\n",
                        div_day, static_cast<unsigned>(div_sub), cur_ent);
            ++g_failures;
        }
    }

    std::printf("[PASS] Wave B primitives (Zero-Alloc DBSP + Purity-Lattice DP + Hardware CRC32C/PCLMULQDQ Merkle OOS Locator) verified\n");
}

void TestWaveCPrimitives() {
    std::mt19937 rng(0xC001CAFEu);

    {
        constexpr int32_t kN = 128;
        std::vector<std::vector<std::pair<int32_t, int64_t>>> adj(kN);
        auto add_edge = [&](int32_t u, int32_t v, int64_t w) {
            if (u == v) return;
            for (const auto& e : adj[u]) if (e.first == v) return;
            adj[u].push_back({ v, w });
            adj[v].push_back({ u, w });
        };
        for (int32_t i = 0; i + 1 < kN; ++i) add_edge(i, i + 1, 100000LL + static_cast<int64_t>(rng() % 50000u));
        for (int32_t e = 0; e < 200; ++e) {
            add_edge(static_cast<int32_t>(rng() % kN), static_cast<int32_t>(rng() % kN),
                     80000LL + static_cast<int64_t>(rng() % 120000u));
        }
        adj[111].erase(std::remove_if(adj[111].begin(), adj[111].end(), [](auto& p) { return p.first == 112; }), adj[111].end());
        adj[112].erase(std::remove_if(adj[112].begin(), adj[112].end(), [](auto& p) { return p.first == 111; }), adj[112].end());

        std::vector<int32_t> off(kN + 1, 0);
        std::vector<uint16_t> dst;
        std::vector<algo_core::PrunedLandmarkLabeling2Hop::WeightedEdge> wedges;
        for (int32_t u = 0; u < kN; ++u) {
            off[u] = static_cast<int32_t>(dst.size());
            for (const auto& e : adj[u]) {
                dst.push_back(static_cast<uint16_t>(e.first));
                wedges.push_back(algo_core::PrunedLandmarkLabeling2Hop::WeightedEdge{ e.first, e.second });
            }
        }
        off[kN] = static_cast<int32_t>(dst.size());

        algo_core::SupernodeBitsetConnectivity sbc;
        sbc.BuildFromCsr(kN, off.data(), dst.data());
        uint8_t pass[kN]{};
        uint64_t pass_bits[2]{};
        for (int32_t i = 0; i < kN; ++i) {
            pass[i] = ((rng() % 10u) < 7u) ? 1u : 0u;
            if (pass[i]) pass_bits[i >> 6] |= (1ULL << (i & 63));
        }
        uint16_t comp[kN]{};
        sbc.LabelComponents(kN, true, pass, comp, [](int32_t, auto&&) noexcept {});

        int32_t uf[kN];
        for (int32_t i = 0; i < kN; ++i) uf[i] = i;
        auto find_uf = [&](int32_t x) {
            while (uf[x] != x) x = uf[x] = uf[uf[x]];
            return x;
        };
        for (int32_t u = 0; u < kN; ++u) {
            if (!pass[u]) continue;
            for (const auto& e : adj[u]) {
                if (pass[e.first]) {
                    const int32_t ra = find_uf(u), rb = find_uf(e.first);
                    if (ra != rb) uf[rb] = ra;
                }
            }
        }
        for (int32_t u = 0; u < kN; ++u) {
            for (int32_t v = u; v < kN; ++v) {
                const bool ref_same = (pass[u] && pass[v] && find_uf(u) == find_uf(v));
                const bool got_same = (pass[u] && pass[v] && comp[u] == comp[v]);
                CHECK(ref_same == got_same, "SupernodeBitsetConnectivity component parity mismatch");
                if (((u * 131 + v) & 31) == 0) {
                    const bool reach = sbc.IsReachableBitset(u, v, pass_bits);
                    CHECK(reach == ref_same, "SupernodeBitsetConnectivity IsReachableBitset parity mismatch");
                }
            }
        }

        algo_core::PrunedLandmarkLabeling2Hop pll;
        pll.BuildUndirected(kN, off, wedges);
        CHECK(pll.Ready() && pll.TotalLabelEntries() > 0u, "PLL built successfully");
        for (int32_t s = 0; s < kN; ++s) {
            std::vector<int64_t> d(kN, algo_core::PrunedLandmarkLabeling2Hop::kInf);
            std::vector<uint8_t> vis(kN, 0u);
            d[s] = 0LL;
            for (int32_t it = 0; it < kN; ++it) {
                int32_t u = -1;
                for (int32_t i = 0; i < kN; ++i) {
                    if (!vis[i] && (u < 0 || d[i] < d[u])) u = i;
                }
                if (u < 0 || d[u] >= algo_core::PrunedLandmarkLabeling2Hop::kInf) break;
                vis[u] = 1u;
                for (const auto& e : adj[u]) {
                    if (d[u] + e.second < d[e.first]) d[e.first] = d[u] + e.second;
                }
            }
            for (int32_t t = 0; t < kN; ++t) {
                const int64_t got = pll.Query(s, t);
                CHECK(got == d[t], "PrunedLandmarkLabeling2Hop exact shortest-path parity mismatch");
            }
        }
    }

    {
        algo_core::ProvAttrShadowSoa soa;
        soa.Resize(64u);
        soa.epoch = 42ULL;
        for (uint32_t i = 0u; i < 64u; ++i) {
            soa.owner_cid[i] = static_cast<int16_t>(i & 3u);
            soa.flags[i]     = (i & 1u) ? 0x1u : 0x0u;
            soa.dev_total[i] = static_cast<int32_t>(i + 1u);
        }
        CHECK(soa.IsValidFor(42ULL, 64u) && soa.CountOwnedBy(1) == 16u && soa.SumDevOwnedBy(1, 0x1u) > 0LL,
              "ProvAttrShadowSoa contiguous columnar queries");

        algo_core::OnlineTierSpeedModel tm;
        CHECK(tm.SpeedQ8(algo_core::CoreTier::PPhysPrimary) == 256u, "P-core base speed == 256");
        for (int i = 0; i < 64; ++i) {
            tm.Observe(algo_core::CoreTier::ECoreL3, 10000ULL, 20000ULL);
        }
        const uint32_t e_spd = tm.SpeedQ8(algo_core::CoreTier::ECoreL3);
        CHECK(e_spd >= 120u && e_spd <= 136u, "OnlineTierSpeedModel converges E-core Q8 to ~128 (0.5x)");

        algo_core::AdaptiveSpinController spin{};
        const uint64_t tsc_per_us = 3500ULL;
        const uint64_t cap_tsc    = 350ULL * tsc_per_us;
        for (int i = 0; i < 32; ++i) {
            const uint64_t b_wp = spin.NextBudgetTsc(tsc_per_us, cap_tsc, true);
            const uint64_t b_nw = spin.NextBudgetTsc(tsc_per_us, cap_tsc, false);
            CHECK(b_wp <= cap_tsc && b_nw <= cap_tsc && b_wp > 0ULL,
                  "AdaptiveSpinController enforces hard_cap_tsc on BOTH WAITPKG and non-WAITPKG");
            spin.RecordTimeout();
        }
        const uint64_t decayed = spin.NextBudgetTsc(tsc_per_us, cap_tsc, false);
        for (int i = 0; i < 32; ++i) spin.RecordSuccess(200ULL * tsc_per_us);
        const uint64_t raised = spin.NextBudgetTsc(tsc_per_us, cap_tsc, false);
        CHECK(raised > decayed, "AdaptiveSpinController adapts budget upward on short-wait hits");
    }

    std::printf("[PASS] Wave C primitives (SupernodeBitsetConnectivity + 16384-pair exact 2-Hop PLL + Shadow-SoA + OnlineTierSpeedModel + AdaptiveSpinController) verified\n");
}

void TestCombinatorialAlgoCore() {
    auto build_csr = [](int32_t n, const std::vector<std::pair<int32_t, int32_t>>& edges,
                        std::vector<int32_t>& row_ptr, std::vector<int32_t>& col_idx) {
        std::vector<std::vector<int32_t>> adj(static_cast<size_t>(n));
        for (const auto& [u, v] : edges) {
            if (u == v || u < 0 || v < 0 || u >= n || v >= n) continue;
            if (std::find(adj[u].begin(), adj[u].end(), v) == adj[u].end()) {
                adj[u].push_back(v);
                adj[v].push_back(u);
            }
        }
        row_ptr.assign(static_cast<size_t>(n) + 1u, 0);
        col_idx.clear();
        for (int32_t u = 0; u < n; ++u) {
            std::sort(adj[u].begin(), adj[u].end());
            row_ptr[static_cast<size_t>(u)] = static_cast<int32_t>(col_idx.size());
            for (int32_t v : adj[u]) col_idx.push_back(v);
        }
        row_ptr[static_cast<size_t>(n)] = static_cast<int32_t>(col_idx.size());
    };

    auto bfs_dist = [](int32_t n, const std::vector<int32_t>& row_ptr, const std::vector<int32_t>& col_idx,
                       int32_t src, int32_t skip_u, int32_t skip_v, const std::vector<uint8_t>* blocked_v,
                       std::vector<int32_t>& dist) {
        dist.assign(static_cast<size_t>(n), -1);
        if (src < 0 || src >= n) return;
        if (blocked_v && (*blocked_v)[static_cast<size_t>(src)]) return;
        std::vector<int32_t> q;
        q.reserve(static_cast<size_t>(n));
        dist[static_cast<size_t>(src)] = 0;
        q.push_back(src);
        for (size_t head = 0u; head < q.size(); ++head) {
            const int32_t u = q[head];
            for (int32_t e = row_ptr[u]; e < row_ptr[u + 1]; ++e) {
                const int32_t v = col_idx[e];
                if ((u == skip_u && v == skip_v) || (u == skip_v && v == skip_u)) continue;
                if (blocked_v && (*blocked_v)[static_cast<size_t>(v)]) continue;
                if (dist[static_cast<size_t>(v)] == -1) {
                    dist[static_cast<size_t>(v)] = dist[static_cast<size_t>(u)] + 1;
                    q.push_back(v);
                }
            }
        }
    };

    {
        constexpr int32_t kN = 20;
        const std::vector<std::pair<int32_t, int32_t>> edges = {
            {0, 1}, {1, 2}, {2, 0},
            {2, 3}, {3, 4}, {4, 5}, {5, 2},
            {5, 6},
            {6, 7}, {7, 8}, {8, 6}, {6, 9}, {7, 9}, {8, 9},
            {0, 10}, {10, 11}, {10, 12}, {12, 13},
            {9, 14}, {14, 15},
            {16, 17}, {17, 18}, {18, 16}, {18, 19}
        };
        std::vector<int32_t> row_ptr, col_idx;
        build_csr(kN, edges, row_ptr, col_idx);

        algo_core::BlockCutTree<4u> bct;
        bct.Reserve(kN, static_cast<int32_t>(col_idx.size()));
        bct.Build(kN, row_ptr.data(), col_idx.data());

        CHECK(bct.NumNodes() == kN, "BlockCutTree NumNodes exact");
        CHECK(bct.NumComponents() == 2, "BlockCutTree detects 2 connected components");
        CHECK(bct.SameComponent(0, 15) && bct.SameComponent(16, 19) && !bct.SameComponent(0, 16),
              "BlockCutTree component membership exact");

        auto count_components_without = [&](int32_t rem_v) -> int32_t {
            std::vector<uint8_t> blocked(static_cast<size_t>(kN), 0u);
            if (rem_v >= 0) blocked[static_cast<size_t>(rem_v)] = 1u;
            std::vector<uint8_t> vis(static_cast<size_t>(kN), 0u);
            std::vector<int32_t> d;
            int32_t comps = 0;
            for (int32_t s = 0; s < kN; ++s) {
                if (blocked[static_cast<size_t>(s)] || vis[static_cast<size_t>(s)]) continue;
                ++comps;
                bfs_dist(kN, row_ptr, col_idx, s, -1, -1, &blocked, d);
                for (int32_t v = 0; v < kN; ++v) {
                    if (d[static_cast<size_t>(v)] >= 0) vis[static_cast<size_t>(v)] = 1u;
                }
            }
            return comps;
        };
        const int32_t base_comps = count_components_without(-1);
        for (int32_t u = 0; u < kN; ++u) {
            const bool oracle_art = (count_components_without(u) > base_comps);
            CHECK(bct.IsArticulation(u) == oracle_art, "BlockCutTree articulation point matches BFS oracle");
        }

        std::vector<int32_t> d;
        for (int32_t u = 0; u < kN; ++u) {
            for (int32_t e = row_ptr[u]; e < row_ptr[u + 1]; ++e) {
                const int32_t v = col_idx[e];
                bfs_dist(kN, row_ptr, col_idx, u, u, v, nullptr, d);
                const bool oracle_bridge = (d[static_cast<size_t>(v)] < 0);
                CHECK(bct.IsBridge(e) == oracle_bridge, "BlockCutTree bridge matches BFS oracle");
                CHECK(bct.EdgeBcc(e) >= 0 && bct.EdgeBcc(e) < bct.NumBcc(), "BlockCutTree EdgeBcc in range");
            }
        }

        std::mt19937 rng(0xBC712026u);
        const int32_t n_art = bct.NumArticulations();
        for (int trial = 0; trial < 32; ++trial) {
            algo_core::BlockCutTree<4u>::ArtBitMask bmask{};
            std::vector<uint8_t> blocked(static_cast<size_t>(kN), 0u);
            for (int32_t aid = 0; aid < n_art; ++aid) {
                if ((rng() % 3u) == 0u) {
                    bmask.Set(static_cast<uint32_t>(aid));
                    blocked[static_cast<size_t>(bct.ArtVertex(aid))] = 1u;
                }
            }
            for (int32_t u = 0; u < kN; ++u) {
                for (int32_t v = u; v < kN; ++v) {
                    std::vector<uint8_t> blocked_excl = blocked;
                    blocked_excl[static_cast<size_t>(u)] = 0u;
                    blocked_excl[static_cast<size_t>(v)] = 0u;
                    bfs_dist(kN, row_ptr, col_idx, u, -1, -1, &blocked_excl, d);
                    const bool oracle_sep_excl = (d[static_cast<size_t>(v)] < 0);
                    CHECK(bct.IsSeparatedByBlockedArts(u, v, bmask, false) == oracle_sep_excl,
                          "BlockCutTree IsSeparatedByBlockedArts(excl) matches BFS");

                    bfs_dist(kN, row_ptr, col_idx, u, -1, -1, &blocked, d);
                    const bool oracle_sep_incl = (d[static_cast<size_t>(v)] < 0);
                    CHECK(bct.IsSeparatedByBlockedArts(u, v, bmask, true) == oracle_sep_incl,
                          "BlockCutTree IsSeparatedByBlockedArts(incl) matches BFS");
                }
            }
        }

        uint8_t is_core[kN]{};
        int32_t core_root[kN]{};
        int32_t pdist[kN]{};
        int32_t pparent[kN]{};
        int32_t c_cnt = 0, p_cnt = 0;
        algo_core::BlockCutTree<4u>::PeelBridgePendants(
            kN, row_ptr.data(), col_idx.data(), is_core, core_root, pdist, pparent, &c_cnt, &p_cnt);
        const auto cti = bct.GetCoreTreeInfo();
        CHECK(c_cnt == cti.core_count && p_cnt == cti.pendant_count && c_cnt + p_cnt == kN,
              "PeelBridgePendants counts match CoreTreeInfo");
        CHECK(p_cnt == 7 && c_cnt == 13, "PeelBridgePendants exact pendant/core partition");
        for (int32_t u = 0; u < kN; ++u) {
            CHECK(is_core[u] == cti.is_core[u] && core_root[u] == cti.core_root[u] &&
                  pdist[u] == cti.pendant_dist[u] && pparent[u] == cti.pendant_parent[u],
                  "PeelBridgePendants static matches member BuildCoreTree");
            bfs_dist(kN, row_ptr, col_idx, u, -1, -1, nullptr, d);
            CHECK(d[static_cast<size_t>(core_root[u])] == pdist[u],
                  "PeelBridgePendants pendant_dist matches BFS distance to core_root");
            if (!is_core[u]) {
                CHECK(pparent[u] >= 0 && is_core[core_root[u]] == 1u, "Pendant attaches to valid core root");
                bfs_dist(kN, row_ptr, col_idx, u, u, pparent[u], nullptr, d);
                CHECK(d[static_cast<size_t>(core_root[u])] < 0,
                      "Removing pendant_parent edge disconnects pendant from core_root");
            } else {
                CHECK(core_root[u] == u && pdist[u] == 0, "Core vertex has self root and dist 0");
            }
        }
        bfs_dist(kN, row_ptr, col_idx, 11, -1, -1, nullptr, d);
        CHECK(bct.PendantTreeDist(11, 13) == d[13], "BlockCutTree PendantTreeDist matches BFS");
    }

    {
        auto verify_graph_coloring = [&](int32_t n, const std::vector<int32_t>& row_ptr,
                                         const std::vector<int32_t>& col_idx, bool is_grid) {
            algo_core::GraphColoringWorkspace ws;
            ws.Reserve(n, static_cast<int32_t>(col_idx.size()));
            algo_core::GraphColoringResult d1_a, d1_b, d2_a, d2_b;
            algo_core::ComputeDistance1Coloring(n, row_ptr.data(), col_idx.data(), d1_a, ws);
            algo_core::ComputeDistance1Coloring(n, row_ptr.data(), col_idx.data(), d1_b);
            algo_core::ComputeDistance2Coloring(n, row_ptr.data(), col_idx.data(), d2_a, ws);
            algo_core::ComputeDistance2Coloring(n, row_ptr.data(), col_idx.data(), d2_b);

            CHECK(algo_core::VerifyDistance1Valid(n, row_ptr.data(), col_idx.data(), d1_a),
                  "ComputeDistance1Coloring valid");
            CHECK(algo_core::VerifyDistance2Valid(n, row_ptr.data(), col_idx.data(), d2_a),
                  "ComputeDistance2Coloring valid");
            CHECK(d1_a.num_colors == d1_b.num_colors && d1_a.vertex_color == d1_b.vertex_color &&
                  d1_a.color_offsets == d1_b.color_offsets && d1_a.color_vertices == d1_b.color_vertices,
                  "ComputeDistance1Coloring canonical determinism");
            CHECK(d2_a.num_colors == d2_b.num_colors && d2_a.vertex_color == d2_b.vertex_color &&
                  d2_a.color_offsets == d2_b.color_offsets && d2_a.color_vertices == d2_b.color_vertices,
                  "ComputeDistance2Coloring canonical determinism");
            if (is_grid) {
                CHECK(d1_a.num_colors >= 2 && d1_a.num_colors <= 4, "8x8 grid D1 chromatic bound");
                CHECK(d2_a.num_colors >= 5 && d2_a.num_colors <= 8, "8x8 grid D2 chromatic bound");
            }
            if (col_idx.size() >= 2u) {
                auto bad_d1 = d1_a.vertex_color;
                bad_d1[col_idx[0]] = bad_d1[0];
                CHECK(!algo_core::VerifyDistance1Valid(n, row_ptr.data(), col_idx.data(), bad_d1.data(), d1_a.num_colors),
                      "VerifyDistance1Valid rejects adjacent collision");
                if (row_ptr[1] - row_ptr[0] >= 2) {
                    auto bad_d2 = d2_a.vertex_color;
                    bad_d2[col_idx[1]] = bad_d2[col_idx[0]];
                    CHECK(!algo_core::VerifyDistance2Valid(n, row_ptr.data(), col_idx.data(), bad_d2.data(), d2_a.num_colors),
                          "VerifyDistance2Valid rejects distance-2 collision");
                }
            }
        };

        std::vector<std::pair<int32_t, int32_t>> grid_edges;
        for (int32_t r = 0; r < 8; ++r) {
            for (int32_t c = 0; c < 8; ++c) {
                const int32_t u = r * 8 + c;
                if (c + 1 < 8) grid_edges.push_back({u, u + 1});
                if (r + 1 < 8) grid_edges.push_back({u, u + 8});
            }
        }
        std::vector<int32_t> g_rp, g_ci;
        build_csr(64, grid_edges, g_rp, g_ci);
        verify_graph_coloring(64, g_rp, g_ci, true);

        std::mt19937 rng(0xC0104202u);
        std::vector<std::pair<int32_t, int32_t>> sp_edges;
        for (int32_t i = 0; i < 320; ++i) {
            sp_edges.push_back({static_cast<int32_t>(rng() % 128u), static_cast<int32_t>(rng() % 128u)});
        }
        std::vector<int32_t> s_rp, s_ci;
        build_csr(128, sp_edges, s_rp, s_ci);
        verify_graph_coloring(128, s_rp, s_ci, false);
    }

    {
        std::mt19937 rng(0xB001EA41u);
        for (uint32_t d : {0u, 1u, 4u, 8u}) {
            const size_t n = size_t{1} << d;
            std::vector<int64_t> orig(n);
            for (size_t i = 0u; i < n; ++i) orig[i] = static_cast<int64_t>(rng() % 201u) - 100LL;

            std::vector<int64_t> sub = orig;
            CHECK(algo_core::FastZetaSubset(std::span<int64_t>(sub)), "FastZetaSubset succeeds");
            for (size_t mask = 0u; mask < n; ++mask) {
                int64_t sum = 0;
                for (size_t j = 0u; j < n; ++j) {
                    if ((j & mask) == j) sum += orig[j];
                }
                CHECK(sub[mask] == sum, "FastZetaSubset exact parity vs brute force");
            }
            CHECK(algo_core::FastMobiusSubset(std::span<int64_t>(sub)), "FastMobiusSubset succeeds");
            CHECK(sub == orig, "FastZetaSubset + FastMobiusSubset exact round-trip");

            std::vector<int64_t> sup = orig;
            CHECK(algo_core::FastZetaSuperset(std::span<int64_t>(sup)), "FastZetaSuperset succeeds");
            for (size_t mask = 0u; mask < n; ++mask) {
                int64_t sum = 0;
                for (size_t j = 0u; j < n; ++j) {
                    if ((j & mask) == mask) sum += orig[j];
                }
                CHECK(sup[mask] == sum, "FastZetaSuperset exact parity vs brute force");
            }
            CHECK(algo_core::FastMobiusSuperset(std::span<int64_t>(sup)), "FastMobiusSuperset succeeds");
            CHECK(sup == orig, "FastZetaSuperset + FastMobiusSuperset exact round-trip");
        }

        constexpr uint32_t kConvDim = 6u;
        constexpr size_t kConvN = size_t{1} << kConvDim;
        std::vector<int64_t> a(kConvN), b(kConvN), out_or(kConvN), out_and(kConvN), scratch(kConvN);
        std::vector<int64_t> exp_or(kConvN, 0), exp_and(kConvN, 0), out_self_or(kConvN), exp_self_or(kConvN, 0);
        for (size_t i = 0u; i < kConvN; ++i) {
            a[i] = static_cast<int64_t>(rng() % 31u) - 15LL;
            b[i] = static_cast<int64_t>(rng() % 31u) - 15LL;
        }
        for (size_t i = 0u; i < kConvN; ++i) {
            for (size_t j = 0u; j < kConvN; ++j) {
                exp_or[i | j]      += a[i] * b[j];
                exp_and[i & j]     += a[i] * b[j];
                exp_self_or[i | j] += a[i] * a[j];
            }
        }
        CHECK(algo_core::OrConvolution(std::span<const int64_t>(a), std::span<const int64_t>(b),
                                       std::span<int64_t>(out_or), std::span<int64_t>(scratch)),
              "OrConvolution(span+scratch) succeeds");
        CHECK(out_or == exp_or, "OrConvolution exact parity vs brute force");
        CHECK(algo_core::OrConvolution(a.data(), a.data(), out_self_or.data(), kConvDim),
              "OrConvolution(self) succeeds");
        CHECK(out_self_or == exp_self_or, "OrConvolution(self) exact parity vs brute force");
        CHECK(algo_core::AndConvolution(std::span<const int64_t>(a), std::span<const int64_t>(b),
                                        std::span<int64_t>(out_and)),
              "AndConvolution(span) succeeds");
        CHECK(out_and == exp_and, "AndConvolution exact parity vs brute force");

        int64_t bad3[3] = {1, 2, 3};
        CHECK(!algo_core::FastZetaSubset(std::span<int64_t>(bad3)), "Boolean lattice rejects non-pow2 span");
        CHECK(!algo_core::FastZetaSubset(bad3, algo_core::kMaxLatticeDim + 1u), "Boolean lattice rejects d > kMaxLatticeDim");
    }

    {
        std::mt19937_64 rng(0x5AE17E01ULL);

        algo_core::SpernerAntichainPruner<64u, 16u> sp;
        sp.Reset();
        CHECK(sp.AddFailingCore(0b10110ULL), "AddFailingCore multi-core 1");
        CHECK(sp.AddFailingCore(0b11000ULL), "AddFailingCore multi-core 2");
        CHECK(!sp.AddFailingCore(0b11110ULL), "Superset core rejected by antichain");
        CHECK(sp.AddFailingCore(0b00110ULL), "Stricter subset core subsumes superset");
        CHECK(sp.VerifyAntichainInvariant(), "SpernerAntichainPruner invariant after multi-core subsumption");
        CHECK(sp.IsPruned(0b00111ULL) && sp.IsPruned(0b11001ULL) && !sp.IsPruned(0b01011ULL),
              "SpernerAntichainPruner multi-core IsPruned exact");
        CHECK(sp.RecordFailedAtom(1u), "RecordFailedAtom(1) succeeds");
        CHECK(sp.VerifyAntichainInvariant() && sp.MultiCoreCount() == 1u,
              "RecordFailedAtom drops subsumed multi-core");

        std::vector<uint64_t> rule_masks(256u, 0ULL);
        for (uint32_t r = 0u; r < 256u; ++r) {
            const uint32_t k = 2u + static_cast<uint32_t>(rng() % 5u);
            uint64_t m = 0ULL;
            for (uint32_t j = 0u; j < k; ++j) m |= (1ULL << (rng() % 32u));
            rule_masks[r] = m;
        }
        uint64_t sp_evals = 0u, sp_brute_evals = 0u;
        for (int trial = 0; trial < 64; ++trial) {
            const uint64_t entity = rng() & 0xFFFFFFFFULL;
            sp.Reset();
            for (uint32_t r = 0u; r < 256u; ++r) {
                const uint64_t rm = rule_masks[r];
                bool brute_ok = true;
                uint64_t tmp = rm;
                while (tmp) {
                    const uint32_t bit = eng::algo::bits::Ctz64(tmp);
                    tmp &= (tmp - 1ULL);
                    ++sp_brute_evals;
                    if (((entity >> bit) & 1ULL) == 0ULL) { brute_ok = false; break; }
                }

                bool pruned_ok = true;
                if (sp.IsPruned(rm)) {
                    pruned_ok = false;
                } else {
                    uint64_t t2 = rm;
                    while (t2) {
                        const uint32_t bit = eng::algo::bits::Ctz64(t2);
                        t2 &= (t2 - 1ULL);
                        ++sp_evals;
                        if (((entity >> bit) & 1ULL) == 0ULL) {
                            sp.RecordFailedAtom(bit);
                            pruned_ok = false;
                            break;
                        }
                    }
                }
                CHECK(pruned_ok == brute_ok, "SpernerAntichainPruner sweep exact parity vs brute force");
            }
            CHECK(sp.VerifyAntichainInvariant(), "SpernerAntichainPruner invariant after sweep");
        }
        CHECK(sp_evals * 4u < sp_brute_evals, "SpernerAntichainPruner achieves >4x atom eval reduction");

        constexpr uint32_t kNumAtoms = 48u;
        constexpr uint32_t kNumRules = 512u;
        algo_core::PrefixFactoredRuleTrie trie;
        algo_core::VerticalBitsetIndex vbi;
        std::vector<std::vector<uint32_t>> raw_rules(kNumRules);
        for (uint32_t a = 0u; a < kNumAtoms; ++a) {
            trie.SetAtomCost(a, 1u + (a % 7u));
        }
        for (uint32_t r = 0u; r < kNumRules; ++r) {
            if (r == 0u) {
                raw_rules[r] = {};
            } else {
                const uint32_t k = 2u + static_cast<uint32_t>(rng() % 5u);
                std::vector<uint32_t> reqs;
                reqs.push_back(static_cast<uint32_t>(rng() % 8u));
                for (uint32_t j = 1u; j < k; ++j) {
                    reqs.push_back(static_cast<uint32_t>(rng() % kNumAtoms));
                }
                std::sort(reqs.begin(), reqs.end());
                reqs.erase(std::unique(reqs.begin(), reqs.end()), reqs.end());
                raw_rules[r] = std::move(reqs);
            }
            CHECK(trie.AddRule(raw_rules[r]) == r, "PrefixFactoredRuleTrie rule ID sequential");
            CHECK(vbi.AddRule(raw_rules[r]) == r, "VerticalBitsetIndex rule ID sequential");
        }
        trie.Finalize();
        vbi.Finalize();

        algo_core::PrefixFactoredRuleTrie::EvalScratch scratch;
        scratch.Reserve(trie.ActiveAtomCount(), trie.MaxDepth());
        uint64_t trie_evals = 0u, brute_evals = 0u;
        for (int trial = 0; trial < 100; ++trial) {
            const uint64_t entity_bits = rng() & ((1ULL << kNumAtoms) - 1ULL);
            uint32_t atom_hits[kNumAtoms]{};
            std::vector<uint32_t> got_trie, got_scratch, got_vbi, exp_rules;
            trie.EvaluateEach(
                [&](uint32_t aid) noexcept -> bool {
                    ++atom_hits[aid];
                    ++trie_evals;
                    return ((entity_bits >> aid) & 1ULL) != 0ULL;
                },
                [&](uint32_t rid) { got_trie.push_back(rid); });
            for (uint32_t a = 0u; a < kNumAtoms; ++a) {
                CHECK(atom_hits[a] <= 1u, "PrefixFactoredRuleTrie evaluates every atom at most once");
            }
            trie.EvaluateEachWithScratch(
                [&](uint32_t aid) noexcept -> bool { return ((entity_bits >> aid) & 1ULL) != 0ULL; },
                [&](uint32_t rid) { got_scratch.push_back(rid); },
                scratch);
            vbi.QuerySatisfied(&entity_bits, 1u, got_vbi);

            for (uint32_t r = 0u; r < kNumRules; ++r) {
                bool ok = true;
                for (uint32_t aid : raw_rules[r]) {
                    ++brute_evals;
                    if (((entity_bits >> aid) & 1ULL) == 0ULL) { ok = false; break; }
                }
                if (ok) exp_rules.push_back(r);
            }
            std::sort(got_trie.begin(), got_trie.end());
            std::sort(got_scratch.begin(), got_scratch.end());
            std::sort(got_vbi.begin(), got_vbi.end());
            CHECK(got_trie == exp_rules, "PrefixFactoredRuleTrie EvaluateEach exact parity vs brute force");
            CHECK(got_scratch == exp_rules, "PrefixFactoredRuleTrie EvaluateEachWithScratch exact parity");
            CHECK(got_vbi == exp_rules, "VerticalBitsetIndex exact parity vs brute force");
        }
        CHECK(trie_evals * 5u < brute_evals, "PrefixFactoredRuleTrie achieves >5x eval cut vs brute force");
    }

    std::printf("[PASS] algo_core combinatorial primitives (BlockCutTree + GraphColoring D1/D2 + BooleanLattice Zeta/Mobius/Conv + SpernerAntichainPruner/PrefixFactoredRuleTrie) verified\n");
}

void TestLargePageIoRingAndBoolFold() {
    {
        engine_core::LargePageBuffer buf;
        CHECK(!buf && buf.data() == nullptr && buf.size() == 0u && buf.alloc_size() == 0u && !buf.used_large_pages(),
              "LargePageBuffer default state empty");
        CHECK(!buf.Alloc(0u), "LargePageBuffer rejects zero-byte alloc");

        constexpr size_t kBytes = 512u * 1024u + 137u;
        CHECK(buf.Alloc(kBytes), "LargePageBuffer::Alloc succeeded");
        CHECK(static_cast<bool>(buf) && buf.data() != nullptr && buf.size() == kBytes && buf.alloc_size() >= kBytes,
              "LargePageBuffer alloc invariants");
        if (buf.used_large_pages()) {
            CHECK(buf.alloc_size() >= 2u * 1024u * 1024u, "LargePageBuffer large-page alloc_size >= 2MB");
        } else {
            CHECK((buf.alloc_size() & 4095u) == 0u, "LargePageBuffer fallback alloc_size 4KB-aligned");
        }

        auto* bytes = static_cast<uint8_t*>(buf.data());
        for (size_t i = 0u; i < kBytes; ++i) {
            bytes[i] = static_cast<uint8_t>((i * 73u + (i >> 7) + 19u) & 0xFFu);
        }
        bool integrity_ok = true;
        for (size_t i = 0u; i < kBytes; ++i) {
            if (bytes[i] != static_cast<uint8_t>((i * 73u + (i >> 7) + 19u) & 0xFFu)) {
                integrity_ok = false;
                break;
            }
        }
        CHECK(integrity_ok, "LargePageBuffer write/read integrity");

        void* const  orig_ptr   = buf.data();
        const size_t orig_alloc = buf.alloc_size();
        const bool   orig_lp    = buf.used_large_pages();

        engine_core::LargePageBuffer moved(std::move(buf));
        CHECK(!buf && buf.data() == nullptr && buf.size() == 0u && buf.alloc_size() == 0u && !buf.used_large_pages(),
              "LargePageBuffer move-ctor empties source");
        CHECK(moved.data() == orig_ptr && moved.size() == kBytes && moved.alloc_size() == orig_alloc &&
                  moved.used_large_pages() == orig_lp,
              "LargePageBuffer move-ctor preserves state");

        engine_core::LargePageBuffer assigned;
        CHECK(assigned.Alloc(8192u), "LargePageBuffer target pre-alloc");
        assigned = std::move(moved);
        CHECK(!moved && moved.data() == nullptr && moved.size() == 0u, "LargePageBuffer move-assign empties source");
        CHECK(assigned.data() == orig_ptr && assigned.size() == kBytes && assigned.alloc_size() == orig_alloc,
              "LargePageBuffer move-assign transfers ownership");

        const auto* moved_bytes = static_cast<const uint8_t*>(assigned.data());
        bool moved_ok = true;
        for (size_t i = 0u; i < kBytes; ++i) {
            if (moved_bytes[i] != static_cast<uint8_t>((i * 73u + (i >> 7) + 19u) & 0xFFu)) {
                moved_ok = false;
                break;
            }
        }
        CHECK(moved_ok, "LargePageBuffer data intact after moves");

        assigned.Release();
        CHECK(!assigned && assigned.data() == nullptr && assigned.size() == 0u && assigned.alloc_size() == 0u &&
                  !assigned.used_large_pages(),
              "LargePageBuffer::Release clears state");
        assigned.Release();
    }

    {
        wchar_t tmp_dir[MAX_PATH] = {};
        const DWORD tmp_len = GetTempPathW(MAX_PATH, tmp_dir);
        CHECK(tmp_len > 0u && tmp_len < MAX_PATH, "IoRing test GetTempPathW succeeded");

        constexpr size_t kFiles = 4u;
        const size_t     kSizes[kFiles]   = { 4096u, 17321u, 65536u, 131583u };
        const uint64_t   kOffsets[kFiles] = { 0u, 123u, 4096u, 777u };
        const uint32_t   kReadLen[kFiles] = { 4096u, 10000u, 32768u, 65536u };

        wchar_t paths[kFiles][MAX_PATH]{};
        HANDLE  handles[kFiles] = {
            INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE
        };
        std::vector<uint8_t> ref_bufs[kFiles];
        const DWORD pid = GetCurrentProcessId();

        for (size_t i = 0u; i < kFiles; ++i) {
            _snwprintf_s(paths[i], MAX_PATH, _TRUNCATE, L"%stest_eu4_ioring_%lu_%zu.bin", tmp_dir, pid, i);
            std::vector<uint8_t> payload(kSizes[i]);
            for (size_t b = 0u; b < kSizes[i]; ++b) {
                payload[b] = static_cast<uint8_t>(((b * 131u) ^ (i * 53u) ^ (b >> 5)) & 0xFFu);
            }

            HANDLE wf = CreateFileW(paths[i], GENERIC_WRITE, 0u, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(wf != INVALID_HANDLE_VALUE, "IoRing test temp file created");
            if (wf != INVALID_HANDLE_VALUE) {
                DWORD written = 0u;
                BOOL  wok     = WriteFile(wf, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
                CHECK(wok && written == payload.size(), "IoRing test temp file written");
                CloseHandle(wf);
            }

            handles[i] = CreateFileW(paths[i], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(handles[i] != INVALID_HANDLE_VALUE, "IoRing test temp file opened for read");

            ref_bufs[i].assign(kReadLen[i], 0u);
            if (handles[i] != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER li{};
                li.QuadPart = static_cast<LONGLONG>(kOffsets[i]);
                CHECK(SetFilePointerEx(handles[i], li, nullptr, FILE_BEGIN) != 0, "ReadFile reference seek");
                DWORD got = 0u;
                CHECK(ReadFile(handles[i], ref_bufs[i].data(), kReadLen[i], &got, nullptr) && got == kReadLen[i],
                      "ReadFile reference read exact");
            }
        }

        auto run_batch_check = [&](bool allow_ioring, const char* label) {
            engine_core::IoRingBatchReader reader;
            CHECK(reader.Init(64u, allow_ioring), label);
            if (!allow_ioring) {
                CHECK(!reader.IsUsingIoRing(), "IoRingBatchReader forced fallback disables IoRing");
            }
            CHECK(reader.ReadBatch(nullptr, 0u), "IoRingBatchReader empty batch succeeds");

            std::vector<uint8_t>                       out_bufs[kFiles];
            engine_core::IoRingBatchReader::ReadRequest reqs[kFiles]{};
            for (size_t i = 0u; i < kFiles; ++i) {
                out_bufs[i].assign(kReadLen[i], 0xCCu);
                reqs[i].file_handle = handles[i];
                reqs[i].offset      = kOffsets[i];
                reqs[i].dst         = out_bufs[i].data();
                reqs[i].num_bytes   = kReadLen[i];
            }

            CHECK(reader.ReadBatch(reqs, kFiles), "IoRingBatchReader::ReadBatch succeeded");
            for (size_t i = 0u; i < kFiles; ++i) {
                CHECK(reqs[i].ok && reqs[i].bytes_read == kReadLen[i], "IoRingBatchReader item bytes_read exact");
                CHECK(out_bufs[i] == ref_bufs[i], "IoRingBatchReader item matches ReadFile bit-exact");
            }
            reader.Shutdown();
        };

        run_batch_check(true, "IoRingBatchReader::Init(default)");
        run_batch_check(false, "IoRingBatchReader::Init(forced fallback)");

        for (size_t i = 0u; i < kFiles; ++i) {
            if (handles[i] != INVALID_HANDLE_VALUE) {
                CloseHandle(handles[i]);
                handles[i] = INVALID_HANDLE_VALUE;
            }
            DeleteFileW(paths[i]);
        }
    }

    {
        using namespace ckit::jit;

        {
            BoolExprTree t;
            const uint16_t a   = t.AddLeaf(0u, 101u);
            const uint16_t b   = t.AddLeaf(1u, 102u);
            const uint16_t c   = t.AddLeaf(2u, 103u);
            const uint16_t d   = t.AddLeaf(3u, 104u);
            const uint16_t cd  = t.AddAnd({ c, d });
            const uint16_t bcd = t.AddAnd({ b, cd });
            const uint16_t root = t.AddAnd({ a, bcd });

            const FoldedBoolPlan plan = FlattenAndFoldBoolExpr(t, root);
            CHECK(!plan.overflowed && plan.kind == FoldResultKind::kEvalList && plan.eval_op == BoolOp::kAnd &&
                      plan.count == 4u,
                  "FlattenAndFoldBoolExpr associative AND flattening");
            CHECK(plan.items[0].leaf_id == 0u && plan.items[1].leaf_id == 1u &&
                      plan.items[2].leaf_id == 2u && plan.items[3].leaf_id == 3u,
                  "FlattenAndFoldBoolExpr AND flattened order");
            for (uint32_t m = 0u; m < 16u; ++m) {
                auto eval = [m](uint32_t id) noexcept { return ((m >> id) & 1u) != 0u; };
                CHECK(EvaluateFoldedBoolPlan(plan, t, eval) == EvaluateBoolExprTree(t, root, eval),
                      "FlattenAndFoldBoolExpr AND parity");
            }
        }

        {
            BoolExprTree t;
            const uint16_t a    = t.AddLeaf(0u, 201u);
            const uint16_t b    = t.AddLeaf(1u, 202u);
            const uint16_t c    = t.AddLeaf(2u, 203u);
            const uint16_t d    = t.AddLeaf(3u, 204u);
            const uint16_t cd   = t.AddOr({ c, d });
            const uint16_t bcd  = t.AddOr({ b, cd });
            const uint16_t root = t.AddOr({ a, bcd });

            const FoldedBoolPlan plan = FlattenAndFoldBoolExpr(t, root);
            CHECK(!plan.overflowed && plan.kind == FoldResultKind::kEvalList && plan.eval_op == BoolOp::kOr &&
                      plan.count == 4u,
                  "FlattenAndFoldBoolExpr associative OR flattening");
            CHECK(plan.items[0].leaf_id == 0u && plan.items[1].leaf_id == 1u &&
                      plan.items[2].leaf_id == 2u && plan.items[3].leaf_id == 3u,
                  "FlattenAndFoldBoolExpr OR flattened order");
            for (uint32_t m = 0u; m < 16u; ++m) {
                auto eval = [m](uint32_t id) noexcept { return ((m >> id) & 1u) != 0u; };
                CHECK(EvaluateFoldedBoolPlan(plan, t, eval) == EvaluateBoolExprTree(t, root, eval),
                      "FlattenAndFoldBoolExpr OR parity");
            }
        }

        {
            BoolExprTree t;
            const uint16_t x     = t.AddLeaf(0u, 301u);
            const uint16_t n1    = t.AddNot(x);
            const uint16_t n2    = t.AddNot(n1);
            const uint16_t n3    = t.AddNot(n2);

            const FoldedBoolPlan p2 = FlattenAndFoldBoolExpr(t, n2);
            CHECK(!p2.overflowed && p2.kind == FoldResultKind::kEvalList && p2.count == 1u &&
                      p2.items[0].leaf_id == 0u && !p2.items[0].invert,
                  "FlattenAndFoldBoolExpr NOT(NOT(x)) cancels");

            const FoldedBoolPlan p3 = FlattenAndFoldBoolExpr(t, n3);
            CHECK(!p3.overflowed && p3.kind == FoldResultKind::kEvalList && p3.count == 1u &&
                      p3.items[0].leaf_id == 0u && p3.items[0].invert,
                  "FlattenAndFoldBoolExpr triple NOT keeps single inversion");

            for (uint32_t m = 0u; m < 2u; ++m) {
                auto eval = [m](uint32_t id) noexcept { return ((m >> id) & 1u) != 0u; };
                CHECK(EvaluateFoldedBoolPlan(p2, t, eval) == EvaluateBoolExprTree(t, n2, eval),
                      "NOT(NOT(x)) eval parity");
                CHECK(EvaluateFoldedBoolPlan(p3, t, eval) == EvaluateBoolExprTree(t, n3, eval),
                      "NOT(NOT(NOT(x))) eval parity");
            }
        }

        {
            BoolExprTree t;
            const uint16_t a1   = t.AddLeaf(0u, 401u, 1u, true);
            const uint16_t b1   = t.AddLeaf(1u, 402u, 1u, true);
            const uint16_t a2   = t.AddLeaf(0u, 401u, 1u, true);
            const uint16_t bar  = t.AddLeaf(2u, 403u, 1u, false);
            const uint16_t a3   = t.AddLeaf(0u, 401u, 1u, true);
            const uint16_t a4   = t.AddLeaf(0u, 401u, 1u, true);
            const uint16_t root = t.AddAnd({ a1, b1, a2, bar, a3, a4 });

            const FoldedBoolPlan plan = FlattenAndFoldBoolExpr(t, root);
            CHECK(!plan.overflowed && plan.kind == FoldResultKind::kEvalList && plan.eval_op == BoolOp::kAnd &&
                      plan.has_barrier && plan.count == 4u,
                  "FlattenAndFoldBoolExpr pure-segment dedup stops at barrier");
            CHECK(plan.items[0].leaf_id == 0u && plan.items[1].leaf_id == 1u &&
                      plan.items[2].leaf_id == 2u && !plan.items[2].is_pure && plan.items[3].leaf_id == 0u,
                  "FlattenAndFoldBoolExpr pure-segment dedup preserves post-barrier copy");

            BoolExprTree t_contra;
            const uint16_t p  = t_contra.AddLeaf(0u, 501u);
            const uint16_t np = t_contra.AddNot(t_contra.AddLeaf(0u, 501u));
            const uint16_t r_and = t_contra.AddAnd({ p, np });
            const FoldedBoolPlan p_contra = FlattenAndFoldBoolExpr(t_contra, r_and);
            CHECK(p_contra.kind == FoldResultKind::kConstFalse && p_contra.count == 0u,
                  "FlattenAndFoldBoolExpr pure AND(x, NOT(x)) folds to ConstFalse");
        }

        {
            BoolExprTree t_and;
            const uint16_t a    = t_and.AddLeaf(0u, 601u, 1u, true);
            const uint16_t bar  = t_and.AddLeaf(1u, 602u, 1u, false);
            const uint16_t b    = t_and.AddLeaf(2u, 603u, 1u, true);
            const uint16_t cf   = t_and.AddConstFalse();
            const uint16_t c    = t_and.AddLeaf(3u, 604u, 1u, true);
            const uint16_t root = t_and.AddAnd({ a, bar, b, cf, c });

            const FoldedBoolPlan plan = FlattenAndFoldBoolExpr(t_and, root);
            CHECK(!plan.overflowed && plan.kind == FoldResultKind::kEvalList && plan.eval_op == BoolOp::kAnd &&
                      plan.has_barrier && plan.force_short_circuit_tail && !plan.DefaultReturnValue() &&
                      plan.count == 2u && plan.items[0].leaf_id == 0u && plan.items[1].leaf_id == 1u,
                  "FlattenAndFoldBoolExpr AND absorbing ConstFalse preserves barrier prefix");
            for (uint32_t m = 0u; m < 16u; ++m) {
                uint32_t ref_bar = 0u, fold_bar = 0u;
                const bool ref_res = EvaluateBoolExprTree(t_and, root, [&](uint32_t id) noexcept {
                    if (id == 1u) ++ref_bar;
                    return ((m >> id) & 1u) != 0u;
                });
                const bool fold_res = EvaluateFoldedBoolPlan(plan, t_and, [&](uint32_t id) noexcept {
                    if (id == 1u) ++fold_bar;
                    return ((m >> id) & 1u) != 0u;
                });
                CHECK(fold_res == ref_res && fold_bar == ref_bar,
                      "FlattenAndFoldBoolExpr AND barrier-preserving absorbing fold exact parity");
            }

            BoolExprTree t_or;
            const uint16_t oa    = t_or.AddLeaf(0u, 701u, 1u, true);
            const uint16_t obar  = t_or.AddLeaf(1u, 702u, 1u, false);
            const uint16_t ob    = t_or.AddLeaf(2u, 703u, 1u, true);
            const uint16_t ct    = t_or.AddConstTrue();
            const uint16_t oc    = t_or.AddLeaf(3u, 704u, 1u, true);
            const uint16_t oroot = t_or.AddOr({ oa, obar, ob, ct, oc });

            const FoldedBoolPlan oplan = FlattenAndFoldBoolExpr(t_or, oroot);
            CHECK(!oplan.overflowed && oplan.kind == FoldResultKind::kEvalList && oplan.eval_op == BoolOp::kOr &&
                      oplan.has_barrier && oplan.force_short_circuit_tail && oplan.DefaultReturnValue() &&
                      oplan.count == 2u && oplan.items[0].leaf_id == 0u && oplan.items[1].leaf_id == 1u,
                  "FlattenAndFoldBoolExpr OR absorbing ConstTrue preserves barrier prefix");
            for (uint32_t m = 0u; m < 16u; ++m) {
                uint32_t ref_bar = 0u, fold_bar = 0u;
                const bool ref_res = EvaluateBoolExprTree(t_or, oroot, [&](uint32_t id) noexcept {
                    if (id == 1u) ++ref_bar;
                    return ((m >> id) & 1u) != 0u;
                });
                const bool fold_res = EvaluateFoldedBoolPlan(oplan, t_or, [&](uint32_t id) noexcept {
                    if (id == 1u) ++fold_bar;
                    return ((m >> id) & 1u) != 0u;
                });
                CHECK(fold_res == ref_res && fold_bar == ref_bar,
                      "FlattenAndFoldBoolExpr OR barrier-preserving absorbing fold exact parity");
            }
        }
    }

    std::printf("[PASS] engine_core::(LargePageBuffer + IoRingBatchReader) + clausewitz_kit::FlattenAndFoldBoolExpr verified\n");
}

void TestSdkHardeningRegressions() {
    {
        using namespace algo_core;
        std::mt19937 rng(20261217u);
        for (int trial = 0; trial < 20; ++trial) {
            const int32_t n = 14 + (trial % 7);
            std::vector<CchUndirectedEdge> edges;
            std::vector<int64_t> weights;
            edges.push_back({ 0, 0 });
            weights.push_back(7LL);
            for (int32_t i = 0; i < n - 1; ++i) {
                edges.push_back({ i, i + 1 });
                weights.push_back((trial % 3 == 0) ? static_cast<int64_t>(rng() % 5u) : static_cast<int64_t>(1u + (rng() % 20u)));
            }
            for (int k = 0; k < n * 2; ++k) {
                int32_t u = static_cast<int32_t>(rng() % static_cast<uint32_t>(n));
                int32_t v = static_cast<int32_t>(rng() % static_cast<uint32_t>(n));
                edges.push_back({ u, v });
                weights.push_back((trial % 3 == 0) ? static_cast<int64_t>(rng() % 6u) : static_cast<int64_t>(1u + (rng() % 30u)));
            }

            auto floyd_all_pairs = [&](const std::vector<int64_t>& wv) {
                std::vector<std::vector<int64_t>> d(static_cast<size_t>(n), std::vector<int64_t>(static_cast<size_t>(n), CchMetric::kInf));
                for (int32_t i = 0; i < n; ++i) d[static_cast<size_t>(i)][static_cast<size_t>(i)] = 0LL;
                for (size_t i = 0; i < edges.size(); ++i) {
                    if (edges[i].u == edges[i].v) continue;
                    const size_t u = static_cast<size_t>(edges[i].u), v = static_cast<size_t>(edges[i].v);
                    if (wv[i] < d[u][v]) { d[u][v] = wv[i]; d[v][u] = wv[i]; }
                }
                for (int32_t k = 0; k < n; ++k)
                    for (int32_t i = 0; i < n; ++i)
                        for (int32_t j = 0; j < n; ++j)
                            if (d[static_cast<size_t>(i)][static_cast<size_t>(k)] < CchMetric::kInf &&
                                d[static_cast<size_t>(k)][static_cast<size_t>(j)] < CchMetric::kInf) {
                                int64_t cand = d[static_cast<size_t>(i)][static_cast<size_t>(k)] + d[static_cast<size_t>(k)][static_cast<size_t>(j)];
                                if (cand < d[static_cast<size_t>(i)][static_cast<size_t>(j)]) d[static_cast<size_t>(i)][static_cast<size_t>(j)] = cand;
                            }
                return d;
            };

            CchHierarchy h;
            CHECK(h.BuildFromUndirectedGraph(n, edges), "CchHierarchy builds random graph");
            CchMetric m_basic(h), m_perf(h);
            CHECK(m_basic.Customize(weights), "CchMetric basic Customize succeeds");
            CHECK(m_perf.Customize(weights) && m_perf.CustomizePerfect(trial % 3 != 0), "CchMetric CustomizePerfect succeeds");

            CchQueryScratch sc;
            auto ref = floyd_all_pairs(weights);
            for (int32_t u = 0; u < n; ++u) {
                for (int32_t v = 0; v < n; ++v) {
                    const int64_t db = m_basic.Query(u, v, sc);
                    const int64_t dp = m_perf.Query(u, v, sc);
                    const int64_t dr = ref[static_cast<size_t>(u)][static_cast<size_t>(v)];
                    CHECK(db == dr && dp == dr, "CchMetric basic & perfect match all-pairs shortest path");
                }
            }

            std::vector<CchEdgeDelta> batch;
            for (int d = 0; d < 4; ++d) {
                size_t ei = 1u + (rng() % (edges.size() - 1u));
                int64_t nw = (trial % 3 == 0) ? static_cast<int64_t>(rng() % 8u) : static_cast<int64_t>(1u + (rng() % 40u));
                weights[ei] = nw;
                CHECK(m_basic.CustomizeEdgeDelta(ei, nw), "CchMetric CustomizeEdgeDelta succeeds");
                batch.push_back({ ei, nw });
            }
            CHECK(m_perf.CustomizeBatchDelta(batch), "CchMetric CustomizeBatchDelta succeeds");
            auto ref2 = floyd_all_pairs(weights);
            for (int32_t u = 0; u < n; ++u) {
                for (int32_t v = 0; v < n; ++v) {
                    const int64_t db = m_basic.Query(u, v, sc);
                    const int64_t dp = m_perf.Query(u, v, sc);
                    const int64_t dr = ref2[static_cast<size_t>(u)][static_cast<size_t>(v)];
                    CHECK(db == dr && dp == dr, "CchMetric delta & batch-delta match all-pairs shortest path");
                }
            }

            CchMultiMetric8 m8(h);
            std::vector<CchEdgeWeights8> packed(edges.size());
            for (size_t i = 0; i < edges.size(); ++i)
                for (int k = 0; k < 8; ++k) packed[i].w[k] = static_cast<int32_t>(weights[i] + k);
            CHECK(m8.CustomizeFromPacked(packed.data(), packed.size()) && m8.CustomizePerfect(), "CchMultiMetric8 CustomizeFromPacked succeeds");
            packed[0].w[3] = -1;
            CHECK(!m8.CustomizeFromPacked(packed.data(), packed.size()), "CchMultiMetric8 CustomizeFromPacked rejects negative ignored self-loop");
        }
    }

    {
        std::vector<uint32_t> k1 = { 1, 2, 10, 10, 10, 10, 10, 10, 10, 20, 30, 40, 50 };
        eng::algo::PgmIndexU32<4u> pgm1;
        pgm1.Build(k1.data(), k1.size());
        for (uint32_t q : { 0u, 1u, 2u, 9u, 10u, 11u, 20u, 35u, 50u, 100u }) {
            const size_t got = pgm1.LowerBound(k1.data(), k1.size(), q);
            const size_t exp = static_cast<size_t>(std::lower_bound(k1.begin(), k1.end(), q) - k1.begin());
            CHECK(got == exp, "PgmIndexU32 exact on duplicate run length 2*eps+1");
        }

        std::vector<uint32_t> k2(50u, 10u);
        eng::algo::PgmIndexU32<4u> pgm2;
        pgm2.Build(k2.data(), k2.size());
        for (uint32_t q : { 0u, 9u, 10u, 11u, 100u, 0xFFFFFFFFu }) {
            const size_t got = pgm2.LowerBound(k2.data(), k2.size(), q);
            const size_t exp = static_cast<size_t>(std::lower_bound(k2.begin(), k2.end(), q) - k2.begin());
            CHECK(got == exp, "PgmIndexU32 exact on trailing giant duplicate run");
        }
    }

    {
        using namespace algo_core;
        PredicatePurity cyc_p[2] = { PredicatePurity::P0_StrictPure, PredicatePurity::P0_StrictPure };
        uint64_t cyc_pre[2] = { 2ULL, 1ULL };
        uint64_t cyc_pass[2] = { 0xFULL, 0xFULL };
        uint32_t cyc_w[2] = { 10u, 10u };
        uint32_t cyc_out[2]{};
        CHECK(!ScheduleConjunctionWithPurityLattice(2u, cyc_p, cyc_pre, cyc_pass, 4u, cyc_w, cyc_out),
              "ScheduleConjunctionWithPurityLattice rejects cyclic prereq_masks");

        PredicatePurity big_p[14]{};
        uint64_t big_pre[14]{};
        uint64_t big_pass[14]{};
        uint32_t big_w[14]{};
        for (uint32_t i = 0; i < 14u; ++i) {
            big_p[i] = PredicatePurity::P0_StrictPure;
            big_pass[i] = 0xFFULL;
            big_w[i] = 10u;
        }
        big_pre[0] = (1ULL << 13);
        uint32_t big_out[14]{};
        CHECK(ScheduleConjunctionWithPurityLattice(14u, big_p, big_pre, big_pass, 8u, big_w, big_out),
              "ScheduleConjunctionWithPurityLattice topologically orders seg_len > 12");
        uint32_t pos0 = 99u, pos13 = 99u;
        for (uint32_t i = 0; i < 14u; ++i) {
            if (big_out[i] == 0u) pos0 = i;
            if (big_out[i] == 13u) pos13 = i;
        }
        CHECK(pos13 < pos0, "ScheduleConjunctionWithPurityLattice respects forward prereq in seg_len > 12");

        eng::algo::MultiPlaneBitMatrix mp;
        mp.Resize(4u, 0u);
        mp.ValidateRow(0u);
        eng::algo::HierBitset hb(64u);
        hb.Set(0u);
        uint32_t hits[4]{};
        CHECK(mp.RowAny(0u, 0u) == 0 && mp.QueryRowAnd(0u, 0u, 1u, 0u) == 0 &&
                  mp.QueryRowAnd(0u, 0u, hb) == 0 && mp.QueryRowAndCollect(0u, 0u, 1u, 0u, hits, 4u) == 0,
              "MultiPlaneBitMatrix safe when rows > 0 && cols == 0");

        algo_core::PrunedLandmarkLabeling2Hop pll;
        CHECK(pll.Query(-1, -1) == algo_core::PrunedLandmarkLabeling2Hop::kInf &&
                  pll.Query(0, 0) == algo_core::PrunedLandmarkLabeling2Hop::kInf,
              "PrunedLandmarkLabeling2Hop rejects invalid/unbuilt Query(u, u)");

        eng::algo::IwcojAttrBitplanes bp;
        bp.Initialize(8u, 4u);
        bp.Set(0u, 0u);
        CHECK(!bp.MatchesMask(0u, (1ULL << 10), 0ULL) && bp.MatchesMask(0u, 1ULL, (1ULL << 10)),
              "IwcojAttrBitplanes guards out-of-range plane masks");
    }

    {
        wchar_t tmp_dir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp_dir);
        std::wstring p_async = std::wstring(tmp_dir) + L"pdx_spool_async_test.bin";
        std::wstring p_sync  = std::wstring(tmp_dir) + L"pdx_spool_sync_test.bin";
        DeleteFileW(p_async.c_str());
        DeleteFileW(p_sync.c_str());

        eng::save::AsyncCommitSpool spool;
        std::atomic<bool> gate{ false };
        eng::save::SaveCommitRequest r1{};
        r1.target_path = p_async;
        r1.mode = eng::save::SaveCommitMode::AsyncBackground;
        r1.transform_fn = [&](const eng::save::ShardedSavePayload&, std::vector<uint8_t>& buf) {
            while (!gate.load(std::memory_order_acquire)) Sleep(1);
            buf = { 'A', 'B', 'C', '!' };
            return true;
        };
        CHECK(spool.submit(std::move(r1)), "AsyncCommitSpool async submit");
        std::thread releaser([&]() { Sleep(25); gate.store(true, std::memory_order_release); });
        eng::save::SaveCommitRequest r2{};
        r2.target_path = p_sync;
        r2.mode = eng::save::SaveCommitMode::SyncDirect;
        r2.transform_fn = [](const eng::save::ShardedSavePayload&, std::vector<uint8_t>& buf) {
            buf = { 'X', 'Y', 'Z' };
            return true;
        };
        CHECK(spool.submit(std::move(r2)), "AsyncCommitSpool SyncDirect while async pending does not self-deadlock");
        releaser.join();
        CHECK(spool.barrier_flush_timeout(5000u), "AsyncCommitSpool barrier_flush_timeout succeeds");
        spool.shutdown(false);
        DeleteFileW(p_async.c_str());
        DeleteFileW(p_sync.c_str());
    }

    {
        struct CascadeCtx {
            ckit::TemporalCascadeCoalescer* tc;
            uint32_t cnt[4]{};
        };
        ckit::TemporalCascadeCoalescer tc;
        CascadeCtx ctx{ &tc, {} };
        tc.AddDependency(0u, 1u);
        tc.AddDependency(1u, 2u);
        tc.RegisterGlobalDomain(0u, [](void* p) {
            auto* c = static_cast<CascadeCtx*>(p);
            ++c->cnt[0];
            c->tc->TryCoalesce(1u);
        }, &ctx);
        tc.RegisterGlobalDomain(1u, [](void* p) { ++static_cast<CascadeCtx*>(p)->cnt[1]; }, &ctx);
        tc.RegisterGlobalDomain(2u, [](void* p) { ++static_cast<CascadeCtx*>(p)->cnt[2]; }, &ctx);
        tc.Enter();
        tc.TryCoalesce(0u);
        tc.ReadBarrier(2u);
        CHECK(ctx.cnt[0] == 1u && ctx.cnt[1] == 1u && (tc.DirtyDomainsMask() & (1ULL << 1u)) == 0ULL,
              "TemporalCascadeCoalescer flushes cascaded dirty ancestor during ReadBarrier");
        tc.Leave();

        ckit::frame::TickCadenceConfig bad_cfg{};
        bad_cfg.ema_alpha = -5.0;
        bad_cfg.fast_streak_activate = 0;
        bad_cfg.slow_streak_deactivate = 0;
        ckit::frame::TickCadenceTracker tracker(bad_cfg);
        CHECK(tracker.Config().ema_alpha > 0.0 && tracker.Config().fast_streak_activate >= 1 &&
                  tracker.Config().slow_streak_deactivate >= 1,
              "TickCadenceTracker ctor sanitizes config identically to Configure()");
    }

    {
        ckit::ir::JitRuntime rt{};
        rt.alloc_chunk = [](ckit::ir::FlatTable* tbl, uint32_t ci) -> ckit::ir::VarChunk* {
            if (ci >= ckit::ir::kMaxChunks) return nullptr;
            ckit::ir::VarChunk* c = tbl->chunks[ci].load(std::memory_order_relaxed);
            if (!c) {
                c = new ckit::ir::VarChunk{};
                tbl->chunks[ci].store(c, std::memory_order_relaxed);
            }
            return c;
        };

        ckit::ir::MicroOp skip_ops[5]{};
        skip_ops[0].op = ckit::ir::MOP_JZ_CHECK_IMM; skip_ops[0].lhs_id = 1; skip_ops[0].imm = 5000; skip_ops[0].target_ip = 4;
        skip_ops[1].op = ckit::ir::MOP_LOOP_INIT;    skip_ops[1].imm = 10;
        skip_ops[2].op = ckit::ir::MOP_ADD_IMM;      skip_ops[2].lhs_id = 0; skip_ops[2].imm = 1000;
        skip_ops[3].op = ckit::ir::MOP_LOOP_DEC_JNZ; skip_ops[3].target_ip = 2;
        skip_ops[4].op = ckit::ir::MOP_SET_IMM;      skip_ops[4].lhs_id = 2; skip_ops[4].imm = 1000;
        auto fn_skip = ckit::jit::CompileBlockToX64Ex(skip_ops, 5u, false, ckit::jit::BlockOptTier::SsaGvnLinearScan);
        CHECK(fn_skip != nullptr, "JIT compiles skipped promoted loop");
        if (fn_skip) {
            ckit::ir::FlatTable tbl{};
            auto* c0 = rt.alloc_chunk(&tbl, 0u);
            c0->val[0] = 42000; c0->val[1] = 0; c0->val[2] = 0;
            c0->present[0] = 0x7ULL;
            fn_skip(&tbl, &tbl, nullptr, 0, &rt);
            CHECK(c0->val[0] == 42000 && c0->val[2] == 1000, "JIT skipped promoted loop preserves v0 without flushing garbage GPR");
            c0->val[1] = 6000;
            fn_skip(&tbl, &tbl, nullptr, 0, &rt);
            CHECK(c0->val[0] == 52000, "JIT taken promoted loop accumulates v0 accurately");
            for (auto& cp : tbl.chunks) delete cp.load(std::memory_order_relaxed);
        }

        ckit::ir::MicroOp wrap_ops[3]{};
        wrap_ops[0].op = ckit::ir::MOP_SUB_IMM; wrap_ops[0].lhs_id = 0; wrap_ops[0].imm = INT32_MIN;
        wrap_ops[1].op = ckit::ir::MOP_SUB_IMM; wrap_ops[1].lhs_id = 0; wrap_ops[1].imm = 1;
        wrap_ops[2].op = ckit::ir::MOP_ADD_IMM; wrap_ops[2].lhs_id = 0; wrap_ops[2].imm = 1;
        auto fn_wrap = ckit::jit::CompileBlockToX64Ex(wrap_ops, 3u, false, ckit::jit::BlockOptTier::BoundedEGraph);
        CHECK(fn_wrap != nullptr, "JIT BoundedEGraph compiles INT32_MIN wrap sequence");
        if (fn_wrap) {
            ckit::ir::FlatTable tbl{};
            auto* c0 = rt.alloc_chunk(&tbl, 0u);
            c0->val[0] = 0; c0->present[0] = 1ULL;
            fn_wrap(&tbl, &tbl, nullptr, 0, &rt);
            CHECK(c0->val[0] == -2147483647, "JIT BoundedEGraph preserves legacy INT32_MIN wrap semantics");
            for (auto& cp : tbl.chunks) delete cp.load(std::memory_order_relaxed);
        }

        sig_engine::PeView pv{};
        pv.valid = true;
        pv.size_of_image = 0x10000u;
        pv.base = 0x10000000ULL;
        CHECK(pv.RvaToPtr(0x1000u, static_cast<size_t>(0xFFFFFFFFFFFFF000ULL)) == nullptr,
              "PeView::RvaToPtr rejects 64-bit wraparound min_bytes");
        sig_engine::PeSection ps{};
        ps.is_mapped = false; ps.vsize = 0u; ps.raw_size = 512u;
        CHECK(ps.SpanSize() == 512u, "PeSection::SpanSize returns raw_size when unmapped and vsize == 0");

        sig_engine::PeFingerprint fp{};
        fp.size_of_image = 0x10000u;
        fp.header_sha256 = sig_engine::Sha256("test_hdr", 8u);
        char fp_hex[65]{};
        fp.header_sha256.ToHexLower(fp_hex);
        std::string hdr = std::string("{\"status\":\"VERIFIED\",\"size_of_image\":\"0x10000\",\"pe_sha256\":\"") + fp_hex + "\",\"note\":\"";
        std::string bad_surr = hdr + "\\uD800\"}";
        std::string ok_surr  = hdr + "\\uD83D\\uDE00\"}";
        sig_engine::OverrideTable ot_bad{};
        CHECK(!ot_bad.ParseFromString(bad_surr.data(), bad_surr.size(), fp), "HardenedJsonParser rejects lone UTF-16 surrogate");
        sig_engine::OverrideTable ot_ok{};
        CHECK(ot_ok.ParseFromString(ok_surr.data(), ok_surr.size(), fp), "HardenedJsonParser accepts valid UTF-16 surrogate pair");
    }

    std::printf("[PASS] SDK Hardening Regressions (CCH random+delta+packed, PGM dup+tail, PurityLattice cycle+topo, KSWI2 cols=0, PLL/IWCOJ bounds, Spool SyncDirect, Coalescer re-entrancy, JIT skip-loop/INT32_MIN, SigEngine wrap/UTF16) verified\n");
}

void TestNextGenJominiAndClangFoundation() {
    // 1. Clang/LLVM BodyContract resilience (multi-byte NOPs + UD2 pass-through).
    {
        static constexpr uint8_t kFnClean[] = {
            0x48, 0x8B, 0x81, 0x20, 0x01, 0x00, 0x00, // mov rax, [rcx+0x120]
            0x0F, 0x0B,                               // ud2
            0xC3                                      // ret
        };
        static constexpr uint8_t kFnWithClangNopPad[] = {
            0x48, 0x8B, 0x81, 0x20, 0x01, 0x00, 0x00,
            0x0F, 0x0B,
            0xC3,
            0x66, 0x0F, 0x1F, 0x44, 0x00, 0x00,       // 6-byte Clang NOP pad
            0x0F, 0x1F, 0x40, 0x00                    // 4-byte Clang NOP pad
        };
        const auto d0 = sig_engine::ComputeNormalizedBodyContract(kFnClean, sizeof(kFnClean));
        const auto d1 = sig_engine::ComputeNormalizedBodyContract(kFnWithClangNopPad, sizeof(kFnWithClangNopPad));
        CHECK(d0.disp_hash != 0ULL && d0.disp_hash == d1.disp_hash && d0.body_hash == d1.body_hash,
              "Clang multi-byte NOP tail padding produces identical BodyContract hash");
    }

    // 2. Dynamic CFG target registration (no-op on non-CFG process, zero static IAT).
    {
        CHECK(eng::mem::RegisterCfgValidCallTarget(reinterpret_cast<void*>(&TestNextGenJominiAndClangFoundation)),
              "RegisterCfgValidCallTarget succeeds cleanly");
    }

    // 3. DXGI Flip-Model ALLOW_TEARING & Vulkan dynamic dispatch adapter.
    {
        eng::gfx::ResetPresentAdapterForTest();
        eng::gfx::PresentPolicy pol{};
        pol.allow_tearing   = true;
        pol.force_vsync_off = true;
        pol.is_flip_model   = true;
        pol.is_windowed     = true;
        const auto p_ok = eng::gfx::NormalizeDxgiPresentParams(1u, 0u, pol, true);
        CHECK(p_ok.sync_interval == 0u && (p_ok.flags & 0x200u) == 0x200u,
              "NormalizeDxgiPresentParams enables ALLOW_TEARING on flip-model windowed interval=0");
        const auto p_test = eng::gfx::NormalizeDxgiPresentParams(1u, 0x1u, pol, true);
        CHECK(p_test.sync_interval == 1u && (p_test.flags & 0x200u) == 0u,
              "NormalizeDxgiPresentParams preserves DXGI_PRESENT_TEST untouched");
        pol.force_vsync_off = false;
        const auto p_vsync = eng::gfx::NormalizeDxgiPresentParams(1u, 0x200u, pol, true);
        CHECK(p_vsync.sync_interval == 1u && (p_vsync.flags & 0x200u) == 0u,
              "NormalizeDxgiPresentParams strips ALLOW_TEARING when sync_interval != 0");

        static int s_vk_orig_calls = 0;
        s_vk_orig_calls = 0;
        auto mock_vk_present = +[](void*, const void*) noexcept -> int32_t {
            ++s_vk_orig_calls;
            return 0;
        };
        static auto s_mock_vk_present = mock_vk_present;
        auto mock_gdpa = +[](void*, const char* name) noexcept -> void* {
            if (name && std::strcmp(name, "vkQueuePresentKHR") == 0) {
                return reinterpret_cast<void*>(s_mock_vk_present);
            }
            return nullptr;
        };
        static int s_vk_obs_calls = 0;
        s_vk_obs_calls = 0;
        auto vk_obs = +[](void*, const void*, void*) noexcept -> bool {
            return (++s_vk_obs_calls) == 1; // pass 1st, skip 2nd
        };
        eng::gfx::FnVkGetDeviceProcAddr wrapped_gdpa = nullptr;
        CHECK(eng::gfx::InstallVulkanPresentDispatchHook(mock_gdpa, vk_obs, nullptr, &wrapped_gdpa) && wrapped_gdpa != nullptr,
              "InstallVulkanPresentDispatchHook installs wrapper");
        auto wrapped_present = reinterpret_cast<eng::gfx::FnVkQueuePresentKHR>(wrapped_gdpa(nullptr, "vkQueuePresentKHR"));
        CHECK(wrapped_present != nullptr, "Wrapped vkGetDeviceProcAddr returns intercepted vkQueuePresentKHR");
        CHECK(wrapped_present(nullptr, nullptr) == 0 && s_vk_orig_calls == 1, "Vulkan present pass-through");
        CHECK(wrapped_present(nullptr, nullptr) == 0 && s_vk_orig_calls == 1, "Vulkan present observer skip");
        const auto st = eng::gfx::GetPresentAdapterStats();
        CHECK(st.vk_present_calls == 2u && st.vk_present_skipped == 1u && st.vk_hook_installed,
              "PresentAdapterStats tracks Vulkan calls/skips");
        eng::gfx::ResetPresentAdapterForTest();
    }

    // 4. DX12 DXC shader cache key domain separation.
    {
        const char src[] = "float4 main() : SV_TARGET { return 1; }";
        eng::gfx::DxcBufferView buf{ src, sizeof(src) - 1u, 0u };
        const wchar_t* args_a[] = { L"-T", L"ps_6_0", L"-E", L"main" };
        const wchar_t* args_b[] = { L"-T", L"ps_6_6", L"-E", L"main" };
        const auto ka = eng::gfx::ComputeDxcCompileCacheKey(buf, args_a, 4u);
        const auto kb = eng::gfx::ComputeDxcCompileCacheKey(buf, args_b, 4u);
        CHECK(ka.h1 != 0ULL && !(ka == kb), "ComputeDxcCompileCacheKey distinguishes shader profile args");
    }

    // 5. ABI LayoutTraits (MSVC vs Itanium libstdc++ vs libc++).
    {
        alignas(8) uint8_t msvc_sso[32]{};
        std::memcpy(msvc_sso, "eu4_ok", 6u);
        *reinterpret_cast<size_t*>(msvc_sso + 0x10) = 6u;
        *reinterpret_cast<size_t*>(msvc_sso + 0x18) = 15u;
        CHECK(eng::abi::ReadStdStringView<eng::abi::AbiKind::MsvcX64>(msvc_sso) == "eu4_ok",
              "AbiKind::MsvcX64 SSO read");

        alignas(8) uint8_t libcxx_sso[24]{};
        libcxx_sso[0] = static_cast<uint8_t>(6u << 1);
        std::memcpy(libcxx_sso + 1, "jomini", 6u);
        CHECK(eng::abi::ReadStdStringView<eng::abi::AbiKind::ItaniumLibCxx>(libcxx_sso) == "jomini",
              "AbiKind::ItaniumLibCxx SSO read");
        CHECK(eng::abi::AdjustVTableSlotAfterDtor<eng::abi::AbiKind::MsvcX64>(4u) == 4u &&
              eng::abi::AdjustVTableSlotAfterDtor<eng::abi::AbiKind::ItaniumLibCxx>(4u) == 5u,
              "AdjustVTableSlotAfterDtor accounts for dual Itanium dtor slots");
    }

    // 6. Jomini Paradox Launcher v2 content_load.json parser.
    {
        std::vector<std::string> mods;
        const std::string cjson =
            "{\"enabledMods\":[{\"path\":\"mod/ugc_12345.mod\",\"nested\":{\"path\":\"ignored\"}},\"mod/local_pack.mod\"]}";
        ckit::mod::ParseContentLoadJson(cjson, mods);
        CHECK(mods.size() == 2u && mods[0] == "mod/ugc_12345.mod" && mods[1] == "mod/local_pack.mod",
              "ParseContentLoadJson extracts object-array and string-array mods while ignoring nested keys");
    }

    std::printf("[PASS] Next-Gen Jomini & Clang/LLVM Foundation (Clang NOP/UD2 BodyContract, CFG target reg, DX12/Vulkan PresentAdapter, DXC cache key, MSVC/Itanium AbiLayout, content_load.json) verified\n");
}

}

int main() {
    eng::os::InitOsTune();
    TestFixedPointAndJominiScale();
    TestUmbraAndBloom();
    TestSeqlockRingMultiThread();
    TestAtomicEpochBitCacheMultiThread();
    TestKSwiIndexAvx2VsScalar();
    TestDeterministicCommitBuffer();
    TestEngineCorePrimitives();
    TestSigEngineAndClausewitzKit();
    TestZipCoreRoundtrip();
    TestMpTransferEngine();
    TestWave1Avx2Mt19937AndJitV3();
    TestV304AppendedEngineComponents();
    TestSixEngineNextGenPrimitives();
    TestStructOffsetExtractorAndSessionLifecycleBus();
    TestNewSharedSdkPrimitives();
    TestWaveBPrimitives();
    TestWaveCPrimitives();
    TestCombinatorialAlgoCore();
    TestLargePageIoRingAndBoolFold();
    TestSdkHardeningRegressions();
    TestNextGenJominiAndClangFoundation();

    if (g_failures > 0) {
        std::printf("[FAILED] test_engines_standalone: %d failures!\n", g_failures);
        return 1;
    }
    std::printf("[ALL PASS] Standalone 4-engine suite (algo_core + engine_core + sig_engine + clausewitz_kit, 0 EU4 deps) passed!\n");
    return 0;
}
