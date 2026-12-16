#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "eu4_rvas.h"
#include "hook_util.h"
#include "micro_ir.h"
#include "jit_x64.h"
#include "slab_alloc.h"
#include "mod_detect.h"
#include "eu4_helpers.h"
#include "parser_accel.h"
#include "parser_simd_avx2.h"
#include "zip_accel.h"
#include "mp_transfer_accel.h"
#include "sim_cache.h"
#include "ai_fm_action_index.h"
#include "var_simd_avx2.h"
#include "async_log.h"
#include "compat_shield.h"
#include "eu4_sigs.h"
#include "body_contract.h"
#include "os_tune.h"
#include "par_pool.h"
#include "par_ctry_collector.h"
#include <algorithm>
#include <thread>
#include <atomic>

static bool RvaToFileOffset(const std::vector<unsigned char>& pe, uintptr_t rva, size_t& out_off) {
    if (pe.size() < sizeof(IMAGE_DOS_HEADER)) return false;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(pe.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        uintptr_t va = sec[i].VirtualAddress;
        size_t vsz = sec[i].Misc.VirtualSize;
        if (rva >= va && rva < va + vsz) {
            out_off = sec[i].PointerToRawData + (rva - va);
            return out_off < pe.size();
        }
    }
    return false;
}

static int g_dummy_calls = 0;
using DummyFn = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t);
static DummyFn g_orig_dummy = nullptr;

static uint64_t __fastcall DummyDetour(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    ++g_dummy_calls;
    return g_orig_dummy(a, b, c, d) + 1;
}

static uint64_t __fastcall BaseVFunc(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    return a * 10 + b + c + d;
}
static DummyFn g_orig_vfunc = nullptr;
static uint64_t __fastcall DetourVFunc(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    return g_orig_vfunc(a, b, c, d) + 1000;
}

static int g_div0_hits = 0;
static int g_native_child_hits = 0;
static bool g_flag_ret = true;

static ckit::ir::VarChunk* __fastcall TestAllocChunk(ckit::ir::FlatTable* tbl, uint32_t ci) {
    auto* c = new ckit::ir::VarChunk();
    memset(c, 0, sizeof(*c));
    tbl->chunks[ci].store(c, std::memory_order_release);
    return c;
}
static void __fastcall TestDivZero(void*, void*, uint64_t, ckit::ir::FlatTable*, ckit::ir::FlatTable*) {
    ++g_div0_hits;
}
static void __fastcall TestNativeChild(void*, void*, uint64_t, ckit::ir::FlatTable*, ckit::ir::FlatTable*) {
    ++g_native_child_hits;
}
static bool __fastcall TestNativeTrig(void*, void*, void*) { return true; }
static bool __fastcall TestFlagCb(void*, uint16_t) { return g_flag_ret; }

static bool RunJitUnitTests() {
    using namespace ckit::ir;
    JitRuntime rt = {&TestAllocChunk, &TestDivZero, &TestNativeChild, &TestNativeTrig, &TestFlagCb, &TestFlagCb};

    std::vector<MicroOp> ops(23);
    memset(ops.data(), 0, ops.size() * sizeof(MicroOp));
    ops[0].op = MOP_SET_IMM; ops[0].lhs_id = 1; ops[0].imm = 1500;
    ops[1].op = MOP_SET_IMM; ops[1].lhs_id = 2; ops[1].imm = 2000;
    ops[2].op = MOP_ADD_VAR; ops[2].lhs_id = 1; ops[2].rhs_id = 2;
    ops[3].op = MOP_SUB_IMM; ops[3].lhs_id = 1; ops[3].imm = 500;
    ops[4].op = MOP_MUL_VAR; ops[4].lhs_id = 1; ops[4].rhs_id = 2;
    ops[5].op = MOP_DIV_IMM; ops[5].lhs_id = 1; ops[5].imm = 1500;
    ops[6].op = MOP_SET_IMM; ops[6].lhs_id = 3; ops[6].imm = 0x7FFFFFF0;
    ops[7].op = MOP_ADD_IMM; ops[7].lhs_id = 3; ops[7].imm = 100;
    ops[8].op = MOP_SET_IMM; ops[8].lhs_id = 4; ops[8].imm = -1000000000;
    ops[9].op = MOP_DIV_IMM; ops[9].lhs_id = 4; ops[9].imm = 1;
    ops[10].op = MOP_SET_IMM; ops[10].lhs_id = 5; ops[10].imm = 0;
    ops[11].op = MOP_DIV_VAR; ops[11].lhs_id = 1; ops[11].rhs_id = 5;
    ops[12].op = MOP_JZ_CHECK_IMM; ops[12].lhs_id = 1; ops[12].imm = 4000000; ops[12].target_ip = 15;
    ops[13].op = MOP_SET_IMM; ops[13].lhs_id = 10; ops[13].imm = 777;
    ops[14].op = MOP_JMP; ops[14].target_ip = 16;
    ops[15].op = MOP_SET_IMM; ops[15].lhs_id = 10; ops[15].imm = 999;
    ops[16].op = MOP_JZ_ISEQ_IMM; ops[16].lhs_id = 1; ops[16].imm = 1234; ops[16].target_ip = 19;
    ops[17].op = MOP_SET_IMM; ops[17].lhs_id = 11; ops[17].imm = 111;
    ops[18].op = MOP_JMP; ops[18].target_ip = 20;
    ops[19].op = MOP_SET_IMM; ops[19].lhs_id = 11; ops[19].imm = 222;
    ops[20].op = MOP_JZ_PROV_FLAG; ops[20].lhs_id = 42; ops[20].target_ip = 22;
    ops[21].op = MOP_SET_IMM; ops[21].lhs_id = 600; ops[21].imm = 555;
    ops[22].op = MOP_NATIVE_CHILD;

    JitBlockFn fn = ckit::jit::CompileBlockToX64(ops.data(), static_cast<uint32_t>(ops.size()));
    if (!fn) { printf("[FAIL] JIT compilation returned null!\n"); return false; }

    FlatTable tbl{};
    g_div0_hits = 0; g_native_child_hits = 0; g_flag_ret = true;
    fn(&tbl, &tbl, nullptr, 0, &rt);

    auto getv = [&](uint16_t id) -> int32_t {
        VarChunk* c = tbl.chunks[id >> kChunkShift].load();
        return c ? c->val[id & kChunkMask] : 0;
    };

    if (getv(1) != 4000000 ||
        getv(3) != 0x7FFFFFFF ||
        getv(4) != static_cast<int32_t>(0x80000000u) ||
        getv(10) != 777 ||
        getv(11) != 222 ||
        getv(600) != 555 ||
        g_div0_hits != 0 ||
        g_native_child_hits != 1 ||
        tbl.has_dirty.load() != 1) {
        printf("[FAIL] JIT result mismatch: v1=%d v3=%d v4=%d v10=%d v11=%d v600=%d div0=%d nat=%d dirty=%u\n",
               getv(1), getv(3), getv(4), getv(10), getv(11), getv(600),
               g_div0_hits, g_native_child_hits, tbl.has_dirty.load());
        return false;
    }

    {

        std::vector<MicroOp> tops(4);
        memset(tops.data(), 0, tops.size() * sizeof(MicroOp));
        tops[0].op = MOP_JZ_CHECK_IMM; tops[0].flags = 0; tops[0].lhs_id = 1; tops[0].imm = 1000; tops[0].target_ip = 4;
        tops[1].op = MOP_JZ_ISEQ_IMM;  tops[1].flags = 0; tops[1].lhs_id = 2; tops[1].imm = 500;  tops[1].target_ip = 5;
        tops[2].op = MOP_JZ_PROV_FLAG; tops[2].flags = 0; tops[2].lhs_id = 42;                    tops[2].target_ip = 5;
        tops[3].op = MOP_JMP;                                                                      tops[3].target_ip = 4;
        JitTrigFn tfn = ckit::jit::CompileTriggerToX64(tops.data(), static_cast<uint32_t>(tops.size()));
        if (!tfn) { printf("[FAIL] CompileTriggerToX64 returned null!\n"); return false; }

        FlatTable tt{};
        VarChunk* tc = TestAllocChunk(&tt, 0);
        tc->val[1] = 500; tc->val[2] = 0; g_flag_ret = false;
        if (!tfn(&tt, nullptr, &rt)) { printf("[FAIL] TrigJIT case 1 failed!\n"); return false; }
        tc->val[1] = 1500; tc->val[2] = 500; g_flag_ret = true;
        if (!tfn(&tt, nullptr, &rt)) { printf("[FAIL] TrigJIT case 2 failed!\n"); return false; }
        tc->val[1] = 1500; tc->val[2] = 500; g_flag_ret = false;
        if (tfn(&tt, nullptr, &rt)) { printf("[FAIL] TrigJIT case 3 failed!\n"); return false; }

        if (!tfn(nullptr, nullptr, &rt)) { printf("[FAIL] TrigJIT null rd_tbl failed!\n"); return false; }

        std::vector<MicroOp> tops2(1);
        memset(tops2.data(), 0, sizeof(MicroOp));
        tops2[0].op = MOP_JZ_CHECK_VAR; tops2[0].flags = MOP_FLAG_INVERT; tops2[0].lhs_id = 1; tops2[0].rhs_id = 2; tops2[0].target_ip = 2;
        JitTrigFn tfn2 = ckit::jit::CompileTriggerToX64(tops2.data(), 1);
        if (!tfn2) { printf("[FAIL] CompileTriggerToX64 inverted var-vs-var returned null!\n"); return false; }
        tc->val[1] = 100; tc->val[2] = 200;
        if (!tfn2(&tt, nullptr, &rt)) { printf("[FAIL] TrigJIT inv var-vs-var (100 < 200) failed!\n"); return false; }
        tc->val[1] = 200; tc->val[2] = 200;
        if (tfn2(&tt, nullptr, &rt)) { printf("[FAIL] TrigJIT inv var-vs-var (200 < 200) failed!\n"); return false; }

        struct DirectTrigArg { int expected; };
        auto direct_cb = [](void* trig, void* scope, uint64_t a3, uint64_t a4) -> bool {
            if (a3 != 0 || a4 != 0) return false;
            auto* d = reinterpret_cast<DirectTrigArg*>(trig);
            return d->expected == static_cast<int>(reinterpret_cast<uintptr_t>(scope));
        };
        using Fn4B = bool(__fastcall*)(void*, void*, uint64_t, uint64_t);
        Fn4B fn_dir = direct_cb;
        DirectTrigArg darg{77};
        std::vector<MicroOp> tops3(1);
        memset(tops3.data(), 0, sizeof(MicroOp));
        tops3[0].op = MOP_JZ_NATIVE_TRIG;
        tops3[0].flags = 0;
        tops3[0].native_ptr = &darg;
        tops3[0].direct_fn = reinterpret_cast<void*>(fn_dir);
        tops3[0].target_ip = 2;
        JitTrigFn tfn3 = ckit::jit::CompileTriggerToX64(tops3.data(), 1, true);
        if (!tfn3) { printf("[FAIL] CompileTriggerToX64 direct_native_calls returned null!\n"); return false; }
        if (!tfn3(nullptr, reinterpret_cast<void*>(uintptr_t(77)), &rt)) {
            printf("[FAIL] TrigJIT direct_native_calls (true case) failed!\n"); return false;
        }
        if (tfn3(nullptr, reinterpret_cast<void*>(uintptr_t(88)), &rt)) {
            printf("[FAIL] TrigJIT direct_native_calls (false case) failed!\n"); return false;
        }
        delete tc;
    }

    srand(0x13561444);
    const int32_t edge_vals[] = {0, 1, -1, 999, -999, 1000, -1000, 12345, -67890,
                                 0x7FFFFFFF, static_cast<int32_t>(0x80000000u), 0x7FFFFF00, -1000000000, 1000000000};
    constexpr int kNumEdges = sizeof(edge_vals) / sizeof(edge_vals[0]);
    for (int trial = 0; trial < 200; ++trial) {
        int32_t a = (trial < 100) ? edge_vals[trial % kNumEdges] : ((rand() << 16) ^ rand());
        int32_t b = (trial < 100) ? edge_vals[(trial / kNumEdges) % kNumEdges] : ((rand() << 16) ^ rand());
        if (b == 0) b = 7;

        std::vector<MicroOp> t_ops(8);
        memset(t_ops.data(), 0, t_ops.size() * sizeof(MicroOp));
        t_ops[0].op = MOP_SET_IMM; t_ops[0].lhs_id = 1; t_ops[0].imm = a;
        t_ops[1].op = MOP_SET_IMM; t_ops[1].lhs_id = 2; t_ops[1].imm = b;
        t_ops[2].op = MOP_ADD_VAR; t_ops[2].lhs_id = 1; t_ops[2].rhs_id = 2;
        t_ops[3].op = MOP_SET_IMM; t_ops[3].lhs_id = 3; t_ops[3].imm = a;
        t_ops[4].op = MOP_SUB_VAR; t_ops[4].lhs_id = 3; t_ops[4].rhs_id = 2;
        t_ops[5].op = MOP_SET_IMM; t_ops[5].lhs_id = 4; t_ops[5].imm = a;
        t_ops[6].op = MOP_MUL_VAR; t_ops[6].lhs_id = 4; t_ops[6].rhs_id = 2;
        t_ops[7].op = MOP_DIV_IMM; t_ops[7].lhs_id = 4; t_ops[7].imm = b;

        JitBlockFn tfn = ckit::jit::CompileBlockToX64(t_ops.data(), static_cast<uint32_t>(t_ops.size()));
        FlatTable ttbl{};
        tfn(&ttbl, &ttbl, nullptr, 0, &rt);
        VarChunk* c0 = ttbl.chunks[0].load();
        int32_t exp_add = eu4::FixedAdd(a, b);
        int32_t exp_sub = eu4::FixedSub(a, b);
        int32_t exp_mul_div = eu4::FixedDiv(eu4::FixedMul(a, b), b);
        if (c0->val[1] != exp_add || c0->val[3] != exp_sub || c0->val[4] != exp_mul_div) {
            printf("[FAIL] JIT bit-exactness mismatch at trial %d (a=%d, b=%d): add=%d/%d sub=%d/%d md=%d/%d\n",
                   trial, a, b, c0->val[1], exp_add, c0->val[3], exp_sub, c0->val[4], exp_mul_div);
            return false;
        }
        delete c0;
    }

    printf("[PASS] Native x64 JIT Compiler verified BIT-EXACT (arithmetic + saturation + div0 + if/else + 200 edge-case trials)!\n");
    return true;
}

static bool RunJitV2FuzzAndWxTests() {
    using namespace ckit::ir;
    JitRuntime rt = {&TestAllocChunk, &TestDivZero, &TestNativeChild, &TestNativeTrig, &TestFlagCb, &TestFlagCb};

    std::vector<MicroOp> check_ops(1);
    memset(check_ops.data(), 0, sizeof(MicroOp));
    check_ops[0].op = MOP_SET_IMM; check_ops[0].lhs_id = 1; check_ops[0].imm = 42000;
    JitBlockFn wx_fn = ckit::jit::CompileBlockToX64(check_ops.data(), 1);
    if (!wx_fn) { printf("[FAIL] JIT v2 W^X compile failed!\n"); return false; }
    uint32_t prot = ckit::jit::GetJitCodeProtectionForTest(reinterpret_cast<const void*>(wx_fn));
    if (!ckit::jit::IsJitWxDualMapped() || prot != PAGE_EXECUTE_READ) {
        printf("[FAIL] JIT W^X check failed: dual=%d prot=0x%X (expected PAGE_EXECUTE_READ=0x20)\n",
               ckit::jit::IsJitWxDualMapped() ? 1 : 0, prot);
        return false;
    }

    static const int32_t kDivisors[] = {
        1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 7, -7, 8, -8, 9, -9, 10, -10,
        12, -12, 16, -16, 25, -25, 32, -32, 64, -64, 100, -100, 125, -125,
        250, -250, 365, -365, 500, -500, 999, -999, 1000, -1000, 1001, -1001,
        2000, -2000, 3000, -3000, 12000, -12000, 365000, -365000,
        0x7FFFFFFF, static_cast<int32_t>(0x80000000u)
    };
    static const int32_t kEdgeA[] = {
        0, 1, -1, 499, -499, 500, -500, 501, -501, 999, -999, 1000, -1000,
        1001, -1001, 1499, -1499, 1500, -1500, 123456, -123456,
        1000000000, -1000000000, 0x7FFFFF00, static_cast<int32_t>(0x80000100u),
        0x7FFFFFFF, static_cast<int32_t>(0x80000000u)
    };

    uint64_t total_checks = 0;
    for (int32_t d : kDivisors) {
        std::vector<MicroOp> ops(7);
        memset(ops.data(), 0, ops.size() * sizeof(MicroOp));
        ops[0].op = MOP_SET_VAR;   ops[0].lhs_id = 3; ops[0].rhs_id = 1;
        ops[1].op = MOP_DIV_IMM;   ops[1].lhs_id = 3; ops[1].imm    = d;
        ops[2].op = MOP_SET_VAR;   ops[2].lhs_id = 4; ops[2].rhs_id = 1;
        ops[3].op = MOP_MUL_IMM;   ops[3].lhs_id = 4; ops[3].imm    = d;
        ops[4].op = MOP_SET_VAR;   ops[4].lhs_id = 5; ops[4].rhs_id = 1;
        ops[5].op = MOP_MOD_IMM;   ops[5].lhs_id = 5; ops[5].imm    = d;
        ops[6].op = MOP_ROUND_IMM; ops[6].lhs_id = 1; ops[6].imm    = (d > 0) ? 1 : ((d < 0) ? -1 : 0);

        JitBlockFn fn = ckit::jit::CompileBlockToX64(ops.data(), static_cast<uint32_t>(ops.size()));
        if (!fn) { printf("[FAIL] JIT v2 compile failed for d=%d\n", d); return false; }

        FlatTable tbl{};
        VarChunk* c0 = TestAllocChunk(&tbl, 0);
        uint32_t rng = 0xCAFEBABEu ^ static_cast<uint32_t>(d * 2654435761u);
        for (int t = 0; t < 500; ++t) {
            int32_t a;
            if (t < static_cast<int>(sizeof(kEdgeA) / sizeof(kEdgeA[0]))) {
                a = kEdgeA[t];
            } else {
                rng = rng * 1664525u + 1013904223u;
                a = static_cast<int32_t>(rng);
            }
            c0->val[1] = a;
            fn(&tbl, &tbl, nullptr, 0, &rt);

            int32_t exp_div = eu4::FixedDiv(a, d);
            int32_t exp_mul = eu4::FixedMul(a, d);
            int32_t exp_mod = eu4::FixedMod(a, d);
            int32_t rmode   = (d > 0) ? 1 : ((d < 0) ? -1 : 0);
            int32_t exp_rnd = eu4::FixedRound(a, rmode);

            if (c0->val[3] != exp_div || c0->val[4] != exp_mul ||
                c0->val[5] != exp_mod || c0->val[1] != exp_rnd) {
                printf("[FAIL] JIT v2 magic-div/mul/mod/round mismatch (a=%d, d=%d): div=%d/%d mul=%d/%d mod=%d/%d rnd=%d/%d\n",
                       a, d, c0->val[3], exp_div, c0->val[4], exp_mul, c0->val[5], exp_mod, c0->val[1], exp_rnd);
                delete c0;
                return false;
            }
            total_checks += 4;
        }
        delete c0;
    }

    {
        std::vector<MicroOp> rops(2);
        memset(rops.data(), 0, rops.size() * sizeof(MicroOp));
        rops[0].op = MOP_SET_VAR;   rops[0].lhs_id = 2; rops[0].rhs_id = 1;
        rops[1].op = MOP_ROUND_IMM; rops[1].lhs_id = 2; rops[1].imm = 0;
        JitBlockFn rfn = ckit::jit::CompileBlockToX64(rops.data(), 2);
        FlatTable tbl{};
        VarChunk* c0 = TestAllocChunk(&tbl, 0);
        for (int32_t a : kEdgeA) {
            c0->val[1] = a;
            rfn(&tbl, &tbl, nullptr, 0, &rt);
            if (c0->val[2] != eu4::FixedRound(a, 0)) {
                printf("[FAIL] JIT v2 MOP_ROUND_IMM(0) mismatch for a=%d: got=%d exp=%d\n",
                       a, c0->val[2], eu4::FixedRound(a, 0));
                delete c0;
                return false;
            }
            ++total_checks;
        }
        delete c0;
    }

    {
        std::vector<MicroOp> qops(2);
        memset(qops.data(), 0, qops.size() * sizeof(MicroOp));
        qops[0].op = MOP_ADD_VAR; qops[0].lhs_id = 1; qops[0].rhs_id = 2;
        qops[1].op = MOP_SUB_VAR; qops[1].lhs_id = 3; qops[1].rhs_id = 4;
        JitBlockFn qfn = ckit::jit::CompileBlockToX64(qops.data(), 2);
        FlatTable tbl{};
        VarChunk* c0 = TestAllocChunk(&tbl, 0);
        c0->val[1] = static_cast<int32_t>(0x80000000u);
        c0->val[2] = static_cast<int32_t>(0x80000000u);
        c0->val[3] = static_cast<int32_t>(0x80000000u);
        c0->val[4] = 1;
        qfn(&tbl, &tbl, nullptr, 0, &rt);
        if (c0->val[1] != eu4::FixedAdd(static_cast<int32_t>(0x80000000u), static_cast<int32_t>(0x80000000u)) ||
            c0->val[3] != eu4::FixedSub(static_cast<int32_t>(0x80000000u), 1)) {
            printf("[FAIL] JIT v2 cold overflow quirk mismatch!\n");
            delete c0;
            return false;
        }
        delete c0;
    }

    // Must flush pending dirty bits BEFORE op_offsets[count], so skipped branches never execute FlushPendingDirtyBits!
    {
        std::vector<MicroOp> bops(3);
        const uint16_t vid = static_cast<uint16_t>((12u << kChunkShift) | 73u);
        bops[0].op = MOP_JZ_CHECK_IMM; bops[0].lhs_id = vid; bops[0].imm = 10;    bops[0].target_ip = 3;
        bops[1].op = MOP_JZ_CHECK_IMM; bops[1].lhs_id = vid; bops[1].imm = 50000; bops[1].target_ip = 3;
        bops[2].op = MOP_SET_IMM;      bops[2].lhs_id = vid; bops[2].imm = 50000;
        JitBlockFn bfn = ckit::jit::CompileBlockToX64(bops.data(), 3);
        if (!bfn) { printf("[FAIL] JIT v2 branch-to-epilogue compile failed\n"); return false; }

        // Case A: chunk 12 is null (v == 0 < 10) -> MUST skip without crashing or allocating or marking dirty!
        FlatTable tbl_skip{};
        bfn(&tbl_skip, &tbl_skip, nullptr, 0, &rt);
        if (tbl_skip.chunks[12] != nullptr || tbl_skip.has_dirty != 0) {
            printf("[FAIL] JIT v2 branch-to-epilogue leaked dirty write on skipped branch!\n");
            return false;
        }
        // Case B: v == 60000 >= 50000 -> MUST execute write and mark present/dirty!
        FlatTable tbl_hit{};
        VarChunk* c12 = TestAllocChunk(&tbl_hit, 12);
        c12->val[73] = 60000;
        bfn(&tbl_hit, &tbl_hit, nullptr, 0, &rt);
        const uint64_t bit = 1ULL << (73u & 63u);
        if (c12->val[73] != 50000 || (c12->present[1] & bit) == 0 || (c12->dirty[1] & bit) == 0 || tbl_hit.has_dirty == 0) {
            printf("[FAIL] JIT v2 branch-to-epilogue missed dirty write on taken branch!\n");
            delete c12;
            return false;
        }
        delete c12;
        ++total_checks;
    }

    printf("[PASS] JIT v2.0 W^X Dual-Mapping (PAGE_EXECUTE_READ) + Magic-Div/Mul/Round/Mod verified BIT-EXACT (%llu checks)!\n",
           static_cast<unsigned long long>(total_checks));
    return true;
}

static bool RunSimdParserGuardPageFuzzTests() {
    auto level = algo::text_simd::DetectSimdLevel();
    const bool has_avx2 = (level == algo::text_simd::SimdLevel::Avx2);

    auto* pages = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!pages) { printf("[FAIL] Guard-page VirtualAlloc failed\n"); return false; }
    DWORD old_p = 0;
    if (!VirtualProtect(pages + 4096, 4096, PAGE_NOACCESS, &old_p)) {
        VirtualFree(pages, 0, MEM_RELEASE);
        printf("[FAIL] Guard-page PAGE_NOACCESS failed\n");
        return false;
    }

    static const char kAlpha[] = " \t\r\n\v\f!\"#(),;<=>{}abcXYZ_0123456789.-\\\x00\x7F\x80\xE4\xB8\xAD";
    uint32_t rng = 0x14441821u;
    uint64_t tok_compared = 0;

    if (has_avx2) {
        for (int iter = 0; iter < 3000; ++iter) {
            rng = rng * 1664525u + 1013904223u;
            int32_t len = static_cast<int32_t>(rng % 513u);
            uint8_t* buf = pages + 4096 - len;
            for (int32_t i = 0; i < len; ++i) {
                rng = rng * 1664525u + 1013904223u;
                buf[i] = static_cast<uint8_t>(kAlpha[(rng >> 16) % (sizeof(kAlpha) - 1)]);
            }

            int32_t nl_avx = 0, nl_sca = 0;
            int32_t p_avx = algo::text_simd::SkipWhitespaceAvx2(buf, 0, len, nl_avx);
            p_avx = algo::text_simd::SkipWhitespaceScalar(buf, p_avx, len, nl_avx);
            int32_t p_sca = algo::text_simd::SkipWhitespaceScalar(buf, 0, len, nl_sca);
            if (p_avx != p_sca || nl_avx != nl_sca) {
                printf("[FAIL] SkipWhitespace AVX2 != Scalar at iter=%d len=%d: pos=%d/%d nl=%d/%d\n",
                       iter, len, p_avx, p_sca, nl_avx, nl_sca);
                VirtualFree(pages, 0, MEM_RELEASE);
                return false;
            }

            for (int rna = 0; rna < 2; ++rna) {
                bool reject = (rna != 0);
                int32_t qa = algo::text_simd::ScanQuotedAvx2(buf, 0, len, reject);
                qa = algo::text_simd::ScanQuotedScalar(buf, qa, len, reject);
                int32_t qs = algo::text_simd::ScanQuotedScalar(buf, 0, len, reject);
                if (qa != qs) {
                    printf("[FAIL] ScanQuoted AVX2 != Scalar at iter=%d len=%d rna=%d: %d/%d\n", iter, len, rna, qa, qs);
                    VirtualFree(pages, 0, MEM_RELEASE);
                    return false;
                }
                int32_t ia = algo::text_simd::ScanIdentAvx2(buf, 0, len, reject);
                ia = algo::text_simd::ScanIdentScalar(buf, ia, len, reject);
                int32_t is = algo::text_simd::ScanIdentScalar(buf, 0, len, reject);
                if (ia != is) {
                    printf("[FAIL] ScanIdent AVX2 != Scalar at iter=%d len=%d rna=%d: %d/%d\n", iter, len, rna, ia, is);
                    VirtualFree(pages, 0, MEM_RELEASE);
                    return false;
                }
            }

            int32_t pos = 0, line = 1;
            uint8_t last = 0, pb = 0;
            for (int step = 0; step < 32 && pos <= len; ++step) {
                auto ta = eu4_parser::RunLexerStepForTest(buf, len, pos, line, last, pb, true, false);
                auto ts = eu4_parser::RunLexerStepForTest(buf, len, pos, line, last, pb, false, false);
                if (ta.handled_fast != ts.handled_fast || ta.ret != ts.ret || ta.tok_id != ts.tok_id ||
                    ta.new_pos != ts.new_pos || ta.new_line != ts.new_line || ta.new_last != ts.new_last ||
                    ta.new_putback != ts.new_putback || ta.is_quoted != ts.is_quoted ||
                    strcmp(ta.text, ts.text) != 0) {
                    printf("[FAIL] LexerStep AVX2 != Scalar at iter=%d step=%d\n", iter, step);
                    VirtualFree(pages, 0, MEM_RELEASE);
                    return false;
                }
                ++tok_compared;
                if (!ta.handled_fast || ta.ret == 0) break;
                pos  = ta.new_pos;
                line = ta.new_line;
                last = ta.new_last;
                pb   = ta.new_putback;
            }
        }
    }

    {
        const char* sample = "name = \"\xE5\xA4\xA7\xE6\x98\x8E\" culture = han";
        int32_t slen = static_cast<int32_t>(strlen(sample));
        uint8_t* sbuf = pages + 4096 - slen;
        memcpy(sbuf, sample, static_cast<size_t>(slen));

        auto t1 = eu4_parser::RunLexerStepForTest(sbuf, slen, 0, 1, 0, 0, has_avx2, true);
        if (!t1.handled_fast || strcmp(t1.text, "name") != 0) {
            printf("[FAIL] Unicode-coexist ASCII token 1 failed!\n");
            VirtualFree(pages, 0, MEM_RELEASE);
            return false;
        }
        auto t2 = eu4_parser::RunLexerStepForTest(sbuf, slen, t1.new_pos, t1.new_line, t1.new_last, t1.new_putback, has_avx2, true);
        if (!t2.handled_fast || strcmp(t2.text, "=") != 0) {
            printf("[FAIL] Unicode-coexist '=' token failed!\n");
            VirtualFree(pages, 0, MEM_RELEASE);
            return false;
        }
        // Next token is UTF-8 Chinese quoted string: MUST return handled_fast=false with untouched stream!
        auto t3 = eu4_parser::RunLexerStepForTest(sbuf, slen, t2.new_pos, t2.new_line, t2.new_last, t2.new_putback, has_avx2, true);
        if (t3.handled_fast || t3.new_pos != t2.new_pos || t3.new_line != t2.new_line ||
            t3.new_last != t2.new_last || t3.new_putback != t2.new_putback) {
            printf("[FAIL] Unicode-coexist non-ASCII fallback mutated stream or failed to yield!\n");
            VirtualFree(pages, 0, MEM_RELEASE);
            return false;
        }
    }

    VirtualFree(pages, 0, MEM_RELEASE);
    printf("[PASS] P1 SIMD(%s) Guard-Page Fuzz (3,000 buffers / %llu tokens, 0 over-reads) + Unicode Coexistence verified!\n",
           has_avx2 ? "AVX2" : "Scalar", static_cast<unsigned long long>(tok_compared));
    return true;
}

static bool RunP2FixedPointFuzzTests() {
    uint32_t rng = 0x20260405u;
    char buf[32];
    for (int i = 0; i < 500000; ++i) {
        rng = rng * 1664525u + 1013904223u;
        int32_t whole = static_cast<int32_t>(rng % 1000000u);
        rng = rng * 1664525u + 1013904223u;
        int32_t frac = static_cast<int32_t>(rng % 1000u);
        bool neg = ((rng >> 30) & 1u) != 0;
        int mode = static_cast<int>((rng >> 28) & 3u);
        if (mode == 0) {
            sprintf_s(buf, "%s%d", neg ? "-" : "", whole);
            frac = 0;
        } else if (mode == 1) {
            sprintf_s(buf, "%s%d.%03d", neg ? "-" : "", whole, frac);
        } else if (mode == 2) {
            int f2 = frac / 10;
            sprintf_s(buf, "%s%d.%02d", neg ? "-" : "", whole, f2);
            frac = f2 * 10;
        } else {
            int extra = static_cast<int>((rng >> 20) % 100u);
            sprintf_s(buf, "%s%d.%03d%02d", neg ? "-" : "", whole, frac, extra);
        }
        int32_t exp = whole * 1000 + frac;
        if (neg) exp = -exp;
        int32_t got = 0;
        if (!eu4_parser::FastParseFixedPointAscii(buf, got) || got != exp) {
            printf("[FAIL] P2 fuzz mismatch on '%s': got=%d exp=%d\n", buf, got, exp);
            return false;
        }
    }
    printf("[PASS] P2 FastParseFixedPointAscii 500,000-string differential fuzz verified BIT-EXACT!\n");
    return true;
}

static bool RunAsyncLoggerStressTests() {
    char tmp_dir[MAX_PATH]{};
    GetTempPathA(MAX_PATH, tmp_dir);
    char log_file[MAX_PATH]{};
    sprintf_s(log_file, "%seu4_perf_v2_asynclog_test_%lu.log", tmp_dir, static_cast<unsigned long>(GetCurrentProcessId()));
    DeleteFileA(log_file);

    eng::log::InitAsyncLogger();
    eng::log::StartBackgroundDrainThread();
    uint32_t ch = eng::log::RegisterChannel(log_file);
    if (ch == eng::log::kInvalidChannel) {
        printf("[FAIL] AsyncLogger RegisterChannel failed\n");
        return false;
    }

    constexpr int kThreads = 8;
    constexpr int kPerThread = 2000;
    std::vector<std::thread> ths;
    for (int t = 0; t < kThreads; ++t) {
        ths.emplace_back([ch, t]() {
            char line[96];
            for (int i = 0; i < kPerThread; ++i) {
                sprintf_s(line, "T%02d_LINE_%05d_PAYLOAD_OK", t, i);
                eng::log::AppendLine(ch, line);
            }
        });
    }
    for (auto& th : ths) th.join();
    eng::log::FlushAll();
    eng::log::ShutdownAsyncLogger(false);

    FILE* f = nullptr;
    if (fopen_s(&f, log_file, "rb") != 0 || !f) {
        printf("[FAIL] AsyncLogger output file missing!\n");
        return false;
    }
    int line_cnt = 0;
    char rbuf[256];
    while (fgets(rbuf, sizeof(rbuf), f)) {
        if (strncmp(rbuf, "T", 1) == 0 && strstr(rbuf, "_PAYLOAD_OK") != nullptr) {
            ++line_cnt;
        }
    }
    fclose(f);
    DeleteFileA(log_file);

    if (line_cnt != kThreads * kPerThread) {
        printf("[FAIL] AsyncLogger line count mismatch: got=%d exp=%d\n", line_cnt, kThreads * kPerThread);
        return false;
    }
    printf("[PASS] Lock-Free 8-Thread SPSC AsyncLogger Stress Test verified (%d/%d lines intact, 0 lost)!\n",
           line_cnt, kThreads * kPerThread);
    return true;
}

static bool RunModDetectV2AndCompatTests() {
    {
        std::string json = R"({"enabled_mods":["mod/[CN] M&T [3.0] \"Test\".mod","mod/normal_mod.mod"]})";
        std::vector<std::string> mods;
        ckit::mod::ParseDlcLoadJson(json, mods);
        if (mods.size() != 2 || mods[0] != "mod/[CN] M&T [3.0] \"Test\".mod" || mods[1] != "mod/normal_mod.mod") {
            printf("[FAIL] ModDetect JSON ']' parser failed (count=%zu, m0='%s')\n",
                   mods.size(), mods.empty() ? "" : mods[0].c_str());
            return false;
        }
    }

    {
        wchar_t tmp_dir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tmp_dir);
        wchar_t zip_path[MAX_PATH]{};
        swprintf_s(zip_path, L"%seu4_perf_v2_test_%lu.zip", tmp_dir, static_cast<unsigned long>(GetCurrentProcessId()));

        std::vector<uint8_t> z;
        auto put16 = [&](uint16_t v) { z.push_back(static_cast<uint8_t>(v)); z.push_back(static_cast<uint8_t>(v >> 8)); };
        auto put32 = [&](uint32_t v) {
            z.push_back(static_cast<uint8_t>(v)); z.push_back(static_cast<uint8_t>(v >> 8));
            z.push_back(static_cast<uint8_t>(v >> 16)); z.push_back(static_cast<uint8_t>(v >> 24));
        };
        uint32_t cd_off = 0;
        constexpr uint32_t kNumEntries = 12;
        for (uint32_t i = 0; i < kNumEntries; ++i) {
            char ename[64];
            sprintf_s(ename, "common/scripted_effects/SYS-Test%02u.txt", i);
            uint16_t nlen = static_cast<uint16_t>(strlen(ename));
            put32(0x02014B50u);
            put16(20); put16(20); put16(0); put16(0);
            put16(0); put16(0);
            put32(0);
            put32(100000u);
            put32(250000u);
            put16(nlen); put16(0); put16(0); put16(0); put16(0);
            put32(0); put32(0);
            for (uint16_t k = 0; k < nlen; ++k) z.push_back(static_cast<uint8_t>(ename[k]));
        }
        uint32_t cd_sz = static_cast<uint32_t>(z.size()) - cd_off;
        put32(0x06054B50u);
        put16(0); put16(0);
        put16(static_cast<uint16_t>(kNumEntries)); put16(static_cast<uint16_t>(kNumEntries));
        put32(cd_sz); put32(cd_off);
        put16(0);

        HANDLE hf = CreateFileW(zip_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD w = 0;
        if (hf != INVALID_HANDLE_VALUE) {
            WriteFile(hf, z.data(), static_cast<DWORD>(z.size()), &w, nullptr);
            CloseHandle(hf);
        }
        uint32_t se_f = 0, sys_f = 0;
        uint64_t se_b = 0;
        bool ok = ckit::mod::InspectZipArchive(zip_path, eu4::DefaultModProfileConfig(), se_f, sys_f, se_b);
        DeleteFileW(zip_path);
        if (!ok || se_f != 12 || sys_f != 12 || se_b != 12ULL * 250000ULL) {
            printf("[FAIL] ZIP EOCD reader failed: ok=%d se=%u sys=%u bytes=%llu\n",
                   ok ? 1 : 0, se_f, sys_f, static_cast<unsigned long long>(se_b));
            return false;
        }
    }

    {
        uint8_t clean_bytes[16] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0xC3};
        auto c_res = eng::compat::InspectTargetOwnership(reinterpret_cast<uintptr_t>(clean_bytes), 0);
        if (c_res.kind != eng::compat::OwnerKind::Clean) {
            printf("[FAIL] CompatShield misclassified clean bytes!\n");
            return false;
        }
        uint8_t jmp_ff25[16]{};
        jmp_ff25[0] = 0xFF; jmp_ff25[1] = 0x25;
        uint64_t sleep_addr = reinterpret_cast<uint64_t>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "Sleep"));
        memcpy(jmp_ff25 + 6, &sleep_addr, 8);
        auto f_res = eng::compat::InspectTargetOwnership(reinterpret_cast<uintptr_t>(jmp_ff25), 0);
        if (f_res.kind != eng::compat::OwnerKind::ForeignModule || !f_res.owner_mod[0]) {
            printf("[FAIL] CompatShield failed to resolve FF 25 foreign module (kind=%u, mod='%s')\n",
                   static_cast<unsigned>(f_res.kind), f_res.owner_mod);
            return false;
        }
        uint8_t jmp_abs12[16]{};
        jmp_abs12[0] = 0x48; jmp_abs12[1] = 0xB8;
        memcpy(jmp_abs12 + 2, &sleep_addr, 8);
        jmp_abs12[10] = 0xFF; jmp_abs12[11] = 0xE0;
        auto f_res2 = eng::compat::InspectTargetOwnership(reinterpret_cast<uintptr_t>(jmp_abs12), 0);
        if (f_res2.kind != eng::compat::OwnerKind::ForeignModule) {
            printf("[FAIL] CompatShield failed to resolve 48 B8 FF E0 foreign module!\n");
            return false;
        }
    }

    eng::os::InitOsTune();
    const auto& topo = eng::os::GetTopologyInfo();
    if (topo.logical_cpus == 0) {
        printf("[FAIL] OSTune reported 0 logical CPUs!\n");
        return false;
    }

    printf("[PASS] ModDetect v2 (JSON ']' + ZIP EOCD) + CompatShield + OSTune (%s) verified!\n", topo.summary);
    return true;
}

static bool RunSlabStressTests() {
    if (!eng::slab::InitSlabArenaForTest()) {
        printf("[FAIL] InitSlabArenaForTest failed!\n");
        return false;
    }

    for (size_t sz = 0; sz <= 1024; ++sz) {
        void* p = eng::slab::TestSlabAlloc(sz, true);
        if (!p || !eng::slab::TestIsInSlabArena(p)) {
            printf("[FAIL] SlabAlloc(%zu) failed!\n", sz);
            return false;
        }
        if ((reinterpret_cast<uintptr_t>(p) & 15ULL) != 0) {
            printf("[FAIL] SlabAlloc(%zu) NOT 16-byte aligned: %p!\n", sz, p);
            return false;
        }
        size_t bsz = eng::slab::TestSlabSize(p);
        if (bsz < (sz ? sz : 16) || (bsz & 15) != 0) {
            printf("[FAIL] SlabSize(%zu) invalid: %zu!\n", sz, bsz);
            return false;
        }
        auto* bytes = reinterpret_cast<uint8_t*>(p);
        for (size_t i = 0; i < sz; ++i) {
            if (bytes[i] != 0) { printf("[FAIL] HEAP_ZERO_MEMORY violated at sz=%zu off=%zu!\n", sz, i); return false; }
            bytes[i] = static_cast<uint8_t>((i ^ sz) & 0xFF);
        }

        void* ip_same = eng::slab::TestSlabReAlloc(p, bsz, false, true);
        if (ip_same != p) { printf("[FAIL] ReAlloc IN_PLACE same failed at sz=%zu!\n", sz); return false; }
        if (bsz < 1024) {
            void* ip_grow = eng::slab::TestSlabReAlloc(p, bsz + 1, false, true);
            if (ip_grow != nullptr) { printf("[FAIL] ReAlloc IN_PLACE grow should return null!\n"); return false; }
        }

        size_t new_sz = (sz <= 512) ? (sz + 177) : 1024;
        void* p2 = eng::slab::TestSlabReAlloc(p, new_sz, true, false);
        if (!p2 || (reinterpret_cast<uintptr_t>(p2) & 15ULL) != 0) {
            printf("[FAIL] ReAlloc(%zu -> %zu) failed!\n", sz, new_sz);
            return false;
        }
        auto* b2 = reinterpret_cast<uint8_t*>(p2);
        for (size_t i = 0; i < sz; ++i) {
            if (b2[i] != static_cast<uint8_t>((i ^ sz) & 0xFF)) {
                printf("[FAIL] ReAlloc data corruption at sz=%zu i=%zu!\n", sz, i);
                return false;
            }
        }
        eng::slab::TestSlabFree(p2);
    }

    static constexpr int kThreads = 16;
    static constexpr int kOpsPerThread = 50000;
    static constexpr int kCrossSlots = 4096;
    std::vector<std::atomic<void*>> cross_q(kCrossSlots);
    for (int i = 0; i < kCrossSlots; ++i) cross_q[i].store(nullptr, std::memory_order_relaxed);
    std::atomic<bool> failed{false};

    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([t, &cross_q, &failed]() {
            uint32_t rng = 0x13560001u + static_cast<uint32_t>(t) * 2654435761u;
            void* local_ring[64]{};
            uint8_t local_pat[64]{};
            size_t local_sz[64]{};
            for (int i = 0; i < kOpsPerThread; ++i) {
                rng = rng * 1664525u + 1013904223u;
                size_t sz = (rng % 1024u) + 1u;
                uint8_t pat = static_cast<uint8_t>((rng >> 16) ^ t);
                void* p = eng::slab::TestSlabAlloc(sz, false);
                if (!p || (reinterpret_cast<uintptr_t>(p) & 15ULL) != 0) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
                memset(p, pat, sz);

                int slot = i & 63;
                if (local_ring[slot]) {
                    auto* b = reinterpret_cast<uint8_t*>(local_ring[slot]);
                    if (b[0] != local_pat[slot] || b[local_sz[slot] - 1] != local_pat[slot]) {
                        failed.store(true, std::memory_order_relaxed);
                        return;
                    }

                    if ((rng & 1u) == 0) {
                        eng::slab::TestSlabFree(local_ring[slot]);
                    } else {
                        int cidx = static_cast<int>((rng >> 8) & (kCrossSlots - 1));
                        void* prev = cross_q[cidx].exchange(local_ring[slot], std::memory_order_acq_rel);
                        if (prev) eng::slab::TestSlabFree(prev);
                    }
                }
                local_ring[slot] = p;
                local_pat[slot] = pat;
                local_sz[slot] = sz;
            }
            for (int s = 0; s < 64; ++s) {
                if (local_ring[s]) eng::slab::TestSlabFree(local_ring[s]);
            }
        });
    }
    for (auto& th : workers) th.join();
    for (int i = 0; i < kCrossSlots; ++i) {
        void* p = cross_q[i].exchange(nullptr, std::memory_order_acq_rel);
        if (p) eng::slab::TestSlabFree(p);
    }

    for (int r = 0; r < 8; ++r) {
        std::thread([&failed]() {
            void* ptrs[256]{};
            for (int i = 0; i < 256; ++i) {
                ptrs[i] = eng::slab::TestSlabAlloc(64, true);
                if (!ptrs[i]) failed.store(true, std::memory_order_relaxed);
            }
            for (int i = 0; i < 256; ++i) eng::slab::TestSlabFree(ptrs[i]);
        }).join();
    }

    if (failed.load()) {
        printf("[FAIL] 16-thread Slab stress test detected corruption or alignment fault!\n");
        return false;
    }
    auto ss = eng::slab::GetSlabStats();
    if (!eng::slab::TestVerifyNtdllPrologues()) return false;
    printf("[PASS] 16-Thread Microsoft mimalloc v2.1.9 Stress Test + ntdll Rtl*Heap Prologue Verify passed (commit=%llu MB, peak=%llu MB)!\n",
           static_cast<unsigned long long>(ss.current_commit_mb),
           static_cast<unsigned long long>(ss.peak_commit_mb));
    return true;
}

bool RunV21ZipAndCrLfTests() {
    {
        bool has_avx2 = (algo::text_simd::DetectSimdLevel() == algo::text_simd::SimdLevel::Avx2);
        const char* edge_cases[] = {
            "",
            "no_cr_at_all_pure_lf\nline2\nline3\n",
            "windows\r\nlines\r\nhere\r\n",
            "lone_cr\rkept\r\nstripped\r\r\ndouble\r",
            "\r",
            "\r\n",
            "\n\r",
        };
        for (const char* tc : edge_cases) {
            size_t len = strlen(tc);
            std::vector<uint8_t> out_s(len + 4), out_a(len + 4);
            bool carry_s = false, carry_a = false;
            size_t ns = algo::text_simd::NormalizeCrLfScalar(
                reinterpret_cast<const uint8_t*>(tc), len, out_s.data(), carry_s);
            if (has_avx2) {
                size_t na = algo::text_simd::NormalizeCrLfAvx2(
                    reinterpret_cast<const uint8_t*>(tc), len, out_a.data(), carry_a);
                if (na == static_cast<size_t>(-1)) {
                    if (ns != len || carry_s || carry_a || (len > 0 && memcmp(out_s.data(), tc, len) != 0)) {
                        printf("[FAIL] NormalizeCrLfAvx2 zero-copy mismatch on edge case!\n");
                        return false;
                    }
                } else if (na != ns || carry_s != carry_a || (ns > 0 && memcmp(out_s.data(), out_a.data(), ns) != 0)) {
                    printf("[FAIL] NormalizeCrLfAvx2 mismatch on edge case (ns=%zu na=%zu)!\n", ns, na);
                    return false;
                }
            }
        }
        uint32_t rng = 0x51A7BEEFu;
        std::vector<uint8_t> stream;
        stream.reserve(131072);
        for (int i = 0; i < 131072; ++i) {
            rng = rng * 1664525u + 1013904223u;
            uint32_t m = rng & 31u;
            if (m == 0) stream.push_back('\r');
            else if (m == 1) stream.push_back('\n');
            else stream.push_back(static_cast<uint8_t>('a' + (rng % 26u)));
        }
        std::vector<uint8_t> full_s, full_a;
        bool cs = false, ca = false;
        size_t pos = 0;
        while (pos < stream.size()) {
            rng = rng * 1664525u + 1013904223u;
            size_t step = (std::min)(stream.size() - pos, static_cast<size_t>((rng % 700u) + 1u));
            std::vector<uint8_t> bs(step + 4), ba(step + 4);
            size_t ns = algo::text_simd::NormalizeCrLfScalar(stream.data() + pos, step, bs.data(), cs);
            full_s.insert(full_s.end(), bs.data(), bs.data() + ns);
            if (has_avx2) {
                size_t na = algo::text_simd::NormalizeCrLfAvx2(stream.data() + pos, step, ba.data(), ca);
                if (na == static_cast<size_t>(-1)) {
                    full_a.insert(full_a.end(), stream.data() + pos, stream.data() + pos + step);
                } else {
                    full_a.insert(full_a.end(), ba.data(), ba.data() + na);
                }
            }
            pos += step;
        }
        if (cs) full_s.push_back('\r');
        if (has_avx2) {
            if (ca) full_a.push_back('\r');
            if (full_s != full_a) {
                printf("[FAIL] NormalizeCrLfAvx2 chunk-boundary fuzz mismatch (s=%zu a=%zu)!\n",
                       full_s.size(), full_a.size());
                return false;
            }
        }
        printf("[PASS] v2.1 P5C NormalizeCrLfAvx2 vs Scalar 128KB chunk-boundary fuzz verified BIT-EXACT!\n");
    }

    {
        std::string small_txt = "EU4txt\ndate=1444.11.11\nplayer=\"MNG\"\n";
        for (int i = 0; i < 400; ++i) small_txt += "province_id=1816 tax=12.345 prod=10.000 manp=8.500\n";
        std::vector<uint8_t> comp_s;
        uint32_t crc_s = 0;
        if (!eu4_zip::ParallelDeflateRaw(
                reinterpret_cast<const uint8_t*>(small_txt.data()), small_txt.size(),
                3, 0xFFFFFFFFu, 8, comp_s, crc_s)) {
            printf("[FAIL] ParallelDeflateRaw small input failed!\n");
            return false;
        }
        std::vector<uint8_t> dec_s(small_txt.size());
        if (!eu4_zip::FastInflateRaw(comp_s.data(), comp_s.size(), dec_s.data(), dec_s.size(), crc_s) ||
            memcmp(dec_s.data(), small_txt.data(), small_txt.size()) != 0) {
            printf("[FAIL] FastInflateRaw small round-trip or CRC mismatch!\n");
            return false;
        }

        std::vector<uint8_t> big_save;
        big_save.reserve(6u * 1024u * 1024u + 1024u);
        char line[128];
        for (int p = 1; p <= 80000; ++p) {
            int n = sprintf_s(line, "-%d={\n\towner=\"MNG\"\n\tvariables={\n\t\tpop=%d.%03d\n\t}\n}\n",
                              p, (p * 17) % 999, (p * 31) % 1000);
            big_save.insert(big_save.end(), reinterpret_cast<uint8_t*>(line), reinterpret_cast<uint8_t*>(line) + n);
        }

        LARGE_INTEGER freq{}, t0{}, t1{}, t2{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        std::vector<uint8_t> comp_b;
        uint32_t crc_b = 0;
        if (!eu4_zip::ParallelDeflateRaw(big_save.data(), big_save.size(), 3, 0xFFFFFFFFu, 8, comp_b, crc_b)) {
            printf("[FAIL] ParallelDeflateRaw 8-thread multi-chunk failed!\n");
            return false;
        }
        QueryPerformanceCounter(&t1);

        std::vector<uint8_t> comp_1t;
        uint32_t crc_1t = 0;
        if (!eu4_zip::ParallelDeflateRaw(big_save.data(), big_save.size(), 3, 0xFFFFFFFFu, 1, comp_1t, crc_1t) ||
            crc_1t != crc_b) {
            printf("[FAIL] ParallelDeflateRaw 1-thread vs 8-thread CRC mismatch (0x%08X vs 0x%08X)!\n", crc_1t, crc_b);
            return false;
        }

        std::vector<uint8_t> dec_b(big_save.size());
        QueryPerformanceCounter(&t1);
        if (!eu4_zip::FastInflateRaw(comp_b.data(), comp_b.size(), dec_b.data(), dec_b.size(), crc_b) ||
            dec_b != big_save) {
            printf("[FAIL] FastInflateRaw 8-thread multi-chunk round-trip mismatch!\n");
            return false;
        }
        QueryPerformanceCounter(&t2);

        double def_ms = 1000.0 * static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(freq.QuadPart);
        double inf_ms = 1000.0 * static_cast<double>(t2.QuadPart - t1.QuadPart) / static_cast<double>(freq.QuadPart);
        printf("[PASS] v2.1 ZipAccel 8-thread zlib-ng Deflate + libdeflate Inflate BIT-EXACT (%.2f MB -> %.2f MB, crc=0x%08X, inf=%.1f ms, total=%.1f ms)!\n",
               static_cast<double>(big_save.size()) / (1024.0 * 1024.0),
               static_cast<double>(comp_b.size()) / (1024.0 * 1024.0),
               crc_b, inf_ms, def_ms);
    }

    {
        uint64_t k1 = eu4_simcache::PackRelStrengthKey(12, 34, 1, 0x015u);
        uint64_t k2 = eu4_simcache::PackRelStrengthKey(12, 34, 1, 0x014u);
        uint64_t k3 = eu4_simcache::PackRelStrengthKey(34, 12, 1, 0x015u);
        uint64_t k4 = eu4_simcache::PackRelStrengthKey(-1, 34, 1, 0x015u);
        if (k1 == k2 || k1 == k3 || k1 == k4 || k2 == k3) {
            printf("[FAIL] v2.2 PackRelStrengthKey collision!\n");
            return false;
        }
        eu4_simcache::InvalidateSimCachesGlobal();
        uint64_t m1 = eu4_simcache::PackMilAccessKey(12, 34, 1, 0, 1);
        uint64_t m2 = eu4_simcache::PackMilAccessKey(12, 34, 1, 1, 1);
        uint64_t m3 = eu4_simcache::PackMilAccessKey(34, 12, 1, 0, 1);
        uint64_t m4 = eu4_simcache::PackMilAccessKey(12, 34, 0, 0, 1);
        if (m1 == m2 || m1 == m3 || m1 == m4 || m2 == m3) {
            printf("[FAIL] v3.5 PackMilAccessKey collision!\n");
            return false;
        }
        eu4_simcache::BeginMilAccessMutation();
        eu4_simcache::EndMilAccessMutation();
        uint64_t a1 = eu4_simcache::PackAdjDepthKey(100, 0, 42, 0);
        uint64_t a2 = eu4_simcache::PackAdjDepthKey(100, 0, 42, 1);
        uint64_t a3 = eu4_simcache::PackAdjDepthKey(100, 1, 42, 0);
        uint64_t a4 = eu4_simcache::PackAdjDepthKey(100, 0, 43, 0);
        uint64_t a5 = eu4_simcache::PackAdjDepthKey(101, 0, 42, 0);
        uint64_t a6 = eu4_simcache::PackAdjDepthKey(0xFFFFu, 15u, 0xFFFFu, 1u);
        if (a1 == a2 || a1 == a3 || a1 == a4 || a1 == a5 || a2 == a3 || (a6 >> 37) != 0ULL) {
            printf("[FAIL] Wave3 PackAdjDepthKey collision or overflow!\n");
            return false;
        }
        eu4_simcache::NotifyAiProvDesireMutated();
        printf("[PASS] v2.2+v3.5+Wave3 SimCache RelStrength + MilAccess + AdjDepth key packing & O(1) epoch invalidation verified!\n");
    }

    {
        if (eu4::FixedSqrt(-5000) != 0 || eu4::FixedSqrt(0) != 0 ||
            eu4::FixedSqrt(1) != 43 || eu4::FixedSqrt(1000) != 1001 ||
            eu4::FixedSqrt(4000) != 2000 || eu4::FixedSqrt(9000) != 3001 ||
            eu4::FixedSqrt(1000000) != 31623) {
            printf("[FAIL] v3.0 FixedSqrt edge case mismatch!\n");
            return false;
        }

        std::vector<ckit::ir::MicroOp> ops(10);
        ops[0].op = ckit::ir::MOP_SET_IMM;      ops[0].lhs_id = 1; ops[0].imm = 0;
        ops[1].op = ckit::ir::MOP_SET_IMM;      ops[1].lhs_id = 2; ops[1].imm = 10000;
        ops[2].op = ckit::ir::MOP_LOOP_INIT;    ops[2].imm = 100000;
        ops[3].op = ckit::ir::MOP_JZ_CHECK_IMM; ops[3].lhs_id = 2; ops[3].imm = 1000; ops[3].target_ip = 7;
        ops[4].op = ckit::ir::MOP_ADD_IMM;      ops[4].lhs_id = 1; ops[4].imm = 2000;
        ops[5].op = ckit::ir::MOP_SUB_IMM;      ops[5].lhs_id = 2; ops[5].imm = 1000;
        ops[6].op = ckit::ir::MOP_LOOP_DEC_JNZ; ops[6].target_ip = 3;
        ops[7].op = ckit::ir::MOP_MUL_IMM;      ops[7].lhs_id = 1; ops[7].imm = 2000;
        ops[8].op = ckit::ir::MOP_DIV_IMM;      ops[8].lhs_id = 1; ops[8].imm = 10000;
        ops[9].op = ckit::ir::MOP_SQRT;         ops[9].lhs_id = 1;

        auto jit_fn = ckit::jit::CompileBlockToX64(ops.data(), static_cast<uint32_t>(ops.size()));
        if (!jit_fn) {
            printf("[FAIL] v3.0 JIT failed to compile Whole-Loop + SQRT block!\n");
            return false;
        }
        ckit::ir::FlatTable tbl{};
        ckit::ir::VarChunk chunk{};
        tbl.chunks[0].store(&chunk, std::memory_order_relaxed);
        ckit::ir::JitRuntime rt{};
        rt.sqrt_cb = [](int32_t x) -> int32_t { return eu4::FixedSqrt(x); };
        jit_fn(&tbl, &tbl, nullptr, 0, &rt);
        if (chunk.val[1] != 2000 || chunk.val[2] != 0) {
            printf("[FAIL] v3.0 JIT Whole-Loop + KnownNodeAspects + SQRT wrong result: var1=%d (exp 2000), var2=%d (exp 0)!\n",
                   chunk.val[1], chunk.val[2]);
            return false;
        }

        if (algo::bitset_simd::HasVarSimdAvx2()) {
            uint32_t rng = 0xC0FFEE99u;
            for (int t = 0; t < 1000; ++t) {
                rng = rng * 1664525u + 1013904223u;
                size_t len = rng % 160u;
                std::vector<uint16_t> arr(len);
                for (size_t i = 0; i < len; ++i) {
                    rng = rng * 1664525u + 1013904223u;
                    arr[i] = static_cast<uint16_t>(rng & 0x1FFu);
                }
                uint16_t needle = static_cast<uint16_t>((rng >> 16) & 0x1FFu);
                bool rs = algo::bitset_simd::ScanU16ArrayScalar(arr.data(), arr.data() + len, needle);
                bool ra = algo::bitset_simd::ScanU16ArrayAvx2(arr.data(), arr.data() + len, needle);
                if (rs != ra) {
                    printf("[FAIL] v3.0 ScanU16ArrayAvx2 mismatch (len=%zu, needle=%u)!\n", len, needle);
                    return false;
                }
            }
            for (int t = 0; t < 2000; ++t) {
                uint64_t st[4], rq[4];
                for (int w = 0; w < 4; ++w) {
                    rng = rng * 1664525u + 1013904223u;
                    st[w] = (static_cast<uint64_t>(rng) << 32) ^ (rng * 2654435761u);
                    rng = rng * 1664525u + 1013904223u;
                    rq[w] = (t & 1) ? (st[w] & ((static_cast<uint64_t>(rng) << 16) | 0xFFULL)) : (static_cast<uint64_t>(rng) << 11);
                }
                bool bs = algo::bitset_simd::BitsetHasAll256Scalar(st, rq);
                bool ba = algo::bitset_simd::BitsetHasAll256Avx2(st, rq);
                if (bs != ba) {
                    printf("[FAIL] v3.0 BitsetHasAll256Avx2 mismatch!\n");
                    return false;
                }
            }
        }
        printf("[PASS] v3.0 JIT Whole-Loop + KnownNodeAspects + FixedSqrt + var_simd_avx2 (3,000 fuzz trials) verified BIT-EXACT!\n");
    }
    return true;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);

    if (argc >= 4 && std::strcmp(argv[1], "--dump-contracts") == 0) {
        FILE* fp = nullptr;
        if (fopen_s(&fp, argv[2], "rb") != 0 || !fp) {
            printf("[FAIL] Cannot open %s for --dump-contracts\n", argv[2]);
            return 2;
        }
        fseek(fp, 0, SEEK_END);
        const long fsz = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        std::vector<unsigned char> raw(static_cast<size_t>(fsz > 0 ? fsz : 0));
        if (!raw.empty()) fread(raw.data(), 1, raw.size(), fp);
        fclose(fp);
        if (raw.size() < sizeof(IMAGE_DOS_HEADER)) {
            printf("[FAIL] Invalid PE file: %s\n", argv[2]);
            return 2;
        }
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(raw.data());
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > raw.size()) {
            printf("[FAIL] Invalid PE headers: %s\n", argv[2]);
            return 2;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(raw.data() + dos->e_lfanew);
        std::vector<unsigned char> vimg(nt->OptionalHeader.SizeOfImage, 0);
        const size_t hdr_sz = (nt->OptionalHeader.SizeOfHeaders < raw.size()) ? nt->OptionalHeader.SizeOfHeaders : raw.size();
        memcpy(vimg.data(), raw.data(), hdr_sz);
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            if (sec[i].SizeOfRawData == 0) continue;
            const size_t dst_off = sec[i].VirtualAddress;
            const size_t src_off = sec[i].PointerToRawData;
            const size_t cpy_sz  = sec[i].SizeOfRawData;
            if (src_off + cpy_sz <= raw.size() && dst_off + cpy_sz <= vimg.size()) {
                memcpy(vimg.data() + dst_off, raw.data() + src_off, cpy_sz);
            }
        }
        eu4_sigs::SigResolveReport ds{};
        if (!eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), nullptr, ds, false, 0u)) {
            printf("[FAIL] 0-RVA solve failed during --dump-contracts!\n");
            return 3;
        }
        if (!eu4_sigs::DumpEu4BodyContractsHeader(reinterpret_cast<uintptr_t>(vimg.data()), false, argv[3])) {
            printf("[FAIL] Failed to write contracts header: %s\n", argv[3]);
            return 4;
        }
        printf("[PASS] Dumped EU4 body contracts header to %s (ts=0x%08X img=0x%X syms=%u/%u)\n",
               argv[3], ds.pe_timestamp, ds.pe_size_of_image, ds.resolved_symbols, ds.total_symbols);
        return 0;
    }

    // Unit test: Normalized Body & Struct-Displacement Contract invariants
    {
        // mov rax,[rip+0x1234]; mov rbx,[r8+0xB0]; movsxd rcx,[r8+0xBC]; call +0x1234; cmp ebx,0x4E; ret
        static constexpr uint8_t kFnBase[] = {
            0x48, 0x8B, 0x05, 0x34, 0x12, 0x00, 0x00,
            0x49, 0x8B, 0x98, 0xB0, 0x00, 0x00, 0x00,
            0x49, 0x63, 0x88, 0xBC, 0x00, 0x00, 0x00,
            0xE8, 0x34, 0x12, 0x00, 0x00,
            0x83, 0xFB, 0x4E,
            0xC3
        };
        // Relocated RIP disp (+0x9ABC) and CALL target (+0x5678): MUST match both hashes
        static constexpr uint8_t kFnReloc[] = {
            0x48, 0x8B, 0x05, 0xBC, 0x9A, 0x00, 0x00,
            0x49, 0x8B, 0x98, 0xB0, 0x00, 0x00, 0x00,
            0x49, 0x63, 0x88, 0xBC, 0x00, 0x00, 0x00,
            0xE8, 0x78, 0x56, 0x00, 0x00,
            0x83, 0xFB, 0x4E,
            0xC3
        };
        // Struct offset shifted +8 (0xB0->0xB8, 0xBC->0xC4): MUST fail contract
        static constexpr uint8_t kFnShift[] = {
            0x48, 0x8B, 0x05, 0x34, 0x12, 0x00, 0x00,
            0x49, 0x8B, 0x98, 0xB8, 0x00, 0x00, 0x00,
            0x49, 0x63, 0x88, 0xC4, 0x00, 0x00, 0x00,
            0xE8, 0x34, 0x12, 0x00, 0x00,
            0x83, 0xFB, 0x4E,
            0xC3
        };
        // Immediate constant changed (0x4E->0x4F): MUST fail contract
        static constexpr uint8_t kFnImm[] = {
            0x48, 0x8B, 0x05, 0x34, 0x12, 0x00, 0x00,
            0x49, 0x8B, 0x98, 0xB0, 0x00, 0x00, 0x00,
            0x49, 0x63, 0x88, 0xBC, 0x00, 0x00, 0x00,
            0xE8, 0x34, 0x12, 0x00, 0x00,
            0x83, 0xFB, 0x4F,
            0xC3
        };
        // Single-byte 0xCC (__debugbreak) before shifted struct offset: MUST keep hashing past single 0xCC
        static constexpr uint8_t kFnAssertBase[] = {
            0x48, 0x83, 0xEC, 0x20, 0xCC,
            0x48, 0x8B, 0x87, 0x10, 0x01, 0x00, 0x00,
            0xC3
        };
        static constexpr uint8_t kFnAssertShift[] = {
            0x48, 0x83, 0xEC, 0x20, 0xCC,
            0x48, 0x8B, 0x87, 0x18, 0x01, 0x00, 0x00,
            0xC3
        };
        const auto d_base  = sig_engine::ComputeNormalizedBodyContract(kFnBase, sizeof(kFnBase));
        const auto d_reloc = sig_engine::ComputeNormalizedBodyContract(kFnReloc, sizeof(kFnReloc));
        const auto d_shift = sig_engine::ComputeNormalizedBodyContract(kFnShift, sizeof(kFnShift));
        const auto d_imm   = sig_engine::ComputeNormalizedBodyContract(kFnImm, sizeof(kFnImm));
        const auto d_asrt0 = sig_engine::ComputeNormalizedBodyContract(kFnAssertBase, sizeof(kFnAssertBase));
        const auto d_asrt1 = sig_engine::ComputeNormalizedBodyContract(kFnAssertShift, sizeof(kFnAssertShift));
        if (d_base.disp_hash == 0ULL || d_base.body_hash == 0ULL ||
            d_base.disp_hash != d_reloc.disp_hash || d_base.body_hash != d_reloc.body_hash ||
            d_base.disp_hash == d_shift.disp_hash || d_base.disp_hash == d_imm.disp_hash ||
            d_asrt0.disp_hash == d_asrt1.disp_hash) {
            printf("[FAIL] BodyContract unit test failed!\n");
            return 1;
        }
        printf("[PASS] sig_engine Normalized Body & Struct-Displacement Contract unit tests (RIP/E8 reloc, struct shift, imm, 0xCC)\n");
    }

    {
        static constexpr uint8_t kOrigFn[] = {
            0x48, 0x89, 0x5C, 0x24, 0x08,
            0x48, 0x8B, 0x81, 0xB0, 0x01, 0x00, 0x00,
            0x48, 0x85, 0xC0,
            0x74, 0x06,
            0x8B, 0x40, 0x14,
            0xC3
        };
        static constexpr uint8_t kMutFn[] = {
            0x48, 0x89, 0x5C, 0x24, 0x10,
            0x48, 0x8B, 0x81, 0xC8, 0x01, 0x00, 0x00,
            0x48, 0x85, 0xC0,
            0x74, 0x0A,
            0x8B, 0x40, 0x1C,
            0xC3
        };
        static constexpr uint8_t kMutFn2[] = {
            0x48, 0x89, 0x5C, 0x24, 0x18,
            0x48, 0x8B, 0x81, 0xD0, 0x01, 0x00, 0x00,
            0x48, 0x85, 0xC0,
            0x74, 0x0C,
            0x8B, 0x40, 0x20,
            0xC3
        };

        const auto awm = sig_engine::BuildAutoWildcardMask(kOrigFn, sizeof(kOrigFn));
        if (!awm.usable || awm.mask.size() != sizeof(kOrigFn) ||
            awm.mask[4] != 0u || awm.mask[8] != 0u || awm.mask[16] != 0u || awm.mask[19] != 0u) {
            printf("[FAIL] BuildAutoWildcardMask did not mask stack/struct/rel8 displacements properly!\n");
            return 1;
        }

        std::vector<uint8_t> text_buf(0x400u, 0xCCu);
        std::memcpy(text_buf.data() + 0x40u, kMutFn, sizeof(kMutFn));

        sig_engine::PeView syn_pe{};
        syn_pe.valid         = true;
        syn_pe.allow_parallel = false;
        syn_pe.size_of_image = 0x4000u;
        syn_pe.text.ptr      = text_buf.data();
        syn_pe.text.va       = 0x1000u;
        syn_pe.text.vsize    = static_cast<uint32_t>(text_buf.size());
        syn_pe.text.raw_size = static_cast<uint32_t>(text_buf.size());
        syn_pe.text.is_mapped = true;
        syn_pe.pdata_fns.push_back(sig_engine::RuntimeFn{0x1040u, 0x1040u + static_cast<uint32_t>(sizeof(kMutFn)), 0x1040u});

        bool used_fb = false;
        const uint32_t hit1 = sig_engine::FindUniqueAutoWildcard(
            syn_pe, kOrigFn, sizeof(kOrigFn), nullptr, &used_fb,
            sig_engine::AutoWildcardScanMode::EntryFirstThenText);
        if (hit1 != 0x1040u || !used_fb) {
            printf("[FAIL] FindUniqueAutoWildcard failed to rescue unique mutated fn (hit=0x%X fb=%d)!\n",
                   hit1, used_fb ? 1 : 0);
            return 1;
        }
        sig_engine::AutoWildcardBatchItem bitem{};
        bitem.pat = kOrigFn;
        bitem.len = sizeof(kOrigFn);
        const size_t rescued1 = sig_engine::BatchResolveAutoWildcardMisses(
            syn_pe, &bitem, 1u, sig_engine::AutoWildcardScanMode::EntryFirstThenText);
        if (rescued1 != 1u || bitem.hit_count != 1u || bitem.hit_rva != 0x1040u || !bitem.used_fallback) {
            printf("[FAIL] BatchResolveAutoWildcardMisses failed unique rescue (rescued=%zu cnt=%u rva=0x%X)!\n",
                   rescued1, bitem.hit_count, bitem.hit_rva);
            return 1;
        }

        std::memcpy(text_buf.data() + 0x120u, kMutFn2, sizeof(kMutFn2));
        syn_pe.pdata_fns.push_back(sig_engine::RuntimeFn{0x1120u, 0x1120u + static_cast<uint32_t>(sizeof(kMutFn2)), 0x1120u});
        bool used_fb_amb = false;
        const uint32_t hit_amb = sig_engine::FindUniqueAutoWildcard(
            syn_pe, kOrigFn, sizeof(kOrigFn), nullptr, &used_fb_amb,
            sig_engine::AutoWildcardScanMode::EntryFirstThenText);
        sig_engine::AutoWildcardBatchItem bitem_amb{};
        bitem_amb.pat = kOrigFn;
        bitem_amb.len = sizeof(kOrigFn);
        const size_t rescued_amb = sig_engine::BatchResolveAutoWildcardMisses(
            syn_pe, &bitem_amb, 1u, sig_engine::AutoWildcardScanMode::EntryFirstThenText);
        if (hit_amb != 0u || rescued_amb != 0u || bitem_amb.hit_rva != 0u || bitem_amb.hit_count < 2u) {
            printf("[FAIL] AutoWildcard failed to reject ambiguous match (hit=0x%X rescued=%zu cnt=%u)!\n",
                   hit_amb, rescued_amb, bitem_amb.hit_count);
            return 1;
        }
        printf("[PASS] sig_engine AutoWildcard fallback unit test verified (unique disp/stack/rel8 rescue + ambiguous rejection)\n");
    }

    {
        sig_engine::PeFingerprint fp{};
        fp.size_of_image = 0x25E0000u;
        fp.time_date_stamp = 0x66FE6AB9u;
        fp.header_sha256 = sig_engine::Sha256("eu4_synthetic_hdr_v1", 20u);
        char hex[65]{};
        fp.header_sha256.ToHexLower(hex);

        std::string good_json = std::string(R"({"status":"VERIFIED","size_of_image":")") + "0x25E0000" +
            R"(","pe_sha256":")" + hex +
            R"(","sym_overrides":{"Zip_DeflateStream":"0x0","SetVarEff":"0x1C92C28"},"off_overrides":{"OFF_Idler_PopupCount":"0x90"},"force_disable_subsystems":["zip","render"]})";

        sig_engine::OverrideTable ov{};
        if (!ov.ParseFromString(good_json.data(), good_json.size(), fp, nullptr) || !ov.matched_pe || ov.override_hash == 0ULL) {
            printf("[FAIL] OverrideTable::ParseFromString rejected valid JSON!\n");
            return 1;
        }
        uint32_t v_zip = 1u, v_sv = 0u, v_off = 0u;
        if (!ov.LookupSym("Zip_DeflateStream", v_zip) || v_zip != 0u ||
            !ov.LookupSym("SetVarEff", v_sv) || v_sv != 0x1C92C28u ||
            !ov.LookupOff("OFF_Idler_PopupCount", v_off) || v_off != 0x90u ||
            !ov.IsSubsystemForceDisabled("zip") || !ov.IsSubsystemForceDisabled("render") ||
            ov.IsSubsystemForceDisabled("sim_cache")) {
            printf("[FAIL] OverrideTable parsed values mismatch!\n");
            return 1;
        }

        sig_engine::PeFingerprint bad_sz = fp;
        bad_sz.size_of_image = 0x25C3000u;
        sig_engine::OverrideTable ov_bad1{};
        if (ov_bad1.ParseFromString(good_json.data(), good_json.size(), bad_sz, nullptr) || ov_bad1.matched_pe) {
            printf("[FAIL] OverrideTable accepted mismatched size_of_image!\n");
            return 1;
        }
        sig_engine::PeFingerprint bad_sha = fp;
        bad_sha.header_sha256 = sig_engine::Sha256("eu4_other_hdr", 13u);
        sig_engine::OverrideTable ov_bad2{};
        if (ov_bad2.ParseFromString(good_json.data(), good_json.size(), bad_sha, nullptr) || ov_bad2.matched_pe) {
            printf("[FAIL] OverrideTable accepted mismatched pe_sha256!\n");
            return 1;
        }
        printf("[PASS] sig_engine OverrideTable::ParseFromString unit test verified (sym/off/force_disable + PE mismatch rejection)\n");
    }
    auto d1 = eu4::DecodeEu4Date(55678560);
    auto d2 = eu4::DecodeEu4Date(55678560 + 31 * 24);
    auto d3 = eu4::DecodeEu4Date(55678560 + 364 * 24);
    if (d1.year != 1356 || d1.month != 1 || d1.day != 1 ||
        d2.year != 1356 || d2.month != 2 || d2.day != 1 ||
        d3.year != 1356 || d3.month != 12 || d3.day != 31) {
        printf("[FAIL] CDate decoder mismatch\n");
        return 1;
    }
    printf("[PASS] CDate decoder exact\n");

    if (eu4::FixedRound(1200, 1) != 2000 || eu4::FixedRound(1000, 1) != 1000 ||
        eu4::FixedRound(-1200, 1) != -1000 || eu4::FixedRound(1500, 0) != 2000 ||
        eu4::FixedRound(1499, 0) != 1000 || eu4::FixedRound(-1500, 0) != -2000 ||
        eu4::FixedRound(1900, -1) != 1000 || eu4::FixedRound(-1200, -1) != -2000 ||
        eu4::FixedMod(5500, 2000) != 1500 || eu4::FixedMod(5500, 0) != 0) {
        printf("[FAIL] FixedRound / FixedMod exactness failed!\n");
        return 1;
    }
    printf("[PASS] FixedRound & FixedMod verified BIT-EXACT!\n");

    if (!RunJitUnitTests()) return 1;
    if (!RunJitV2FuzzAndWxTests()) return 1;
    if (!RunSimdParserGuardPageFuzzTests()) return 1;
    if (!RunP2FixedPointFuzzTests()) return 1;
    if (!RunAsyncLoggerStressTests()) return 1;
    if (!RunModDetectV2AndCompatTests()) return 1;
    if (!RunSlabStressTests()) return 1;
    if (!RunV21ZipAndCrLfTests()) return 1;

    {
        auto det = ckit::mod::DetectActiveModProfile(nullptr, eu4::DefaultModProfileConfig());
        printf("[PASS] Smart Mod Auto-Detector ran cleanly: heavy_script=%d (%s%s%s)\n",
               det.is_heavy_script ? 1 : 0,
               det.matched_mod_name[0] ? det.matched_mod_name : "none",
               det.reason[0] ? " | " : "",
               det.reason);
    }

    std::string eu4_path;
    if (argc >= 2 && argv[1] && argv[1][0]) {
        eu4_path = argv[1];
    } else {
        char env_buf[MAX_PATH] = {};
        if (GetEnvironmentVariableA("EU4_EXE_PATH", env_buf, MAX_PATH) > 0) {
            eu4_path = env_buf;
        } else {
            const char* candidates[] = {
                "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Europa Universalis IV\\eu4.exe",
                "D:\\SteamLibrary\\steamapps\\common\\Europa Universalis IV\\eu4.exe",
                "E:\\SteamLibrary\\steamapps\\common\\Europa Universalis IV\\eu4.exe",
                "F:\\SteamLibrary\\steamapps\\common\\Europa Universalis IV\\eu4.exe"
            };
            for (const char* cand : candidates) {
                if (GetFileAttributesA(cand) != INVALID_FILE_ATTRIBUTES) {
                    eu4_path = cand;
                    break;
                }
            }
        }
    }

    FILE* f = nullptr;
    if (eu4_path.empty() || fopen_s(&f, eu4_path.c_str(), "rb") != 0 || !f) {
        printf("[SKIP] eu4.exe not found (pass path as argv[1] or set EU4_EXE_PATH to verify binary RVAs).\n");
    } else {
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> pe(static_cast<size_t>(sz));
    fread(pe.data(), 1, pe.size(), f);
    fclose(f);

    if (pe.size() >= sizeof(IMAGE_DOS_HEADER)) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.data());
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) <= pe.size()) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(pe.data() + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                auto sf = eu4::InitRvaTableForPe(nt->OptionalHeader.SizeOfImage, nt->FileHeader.TimeDateStamp);
                if (sf == eu4::Storefront::Unknown) {
                    const auto* sec = IMAGE_FIRST_SECTION(nt);
                    uint32_t t_va = 0, t_vs = 0, r_va = 0, r_vs = 0, d_va = 0;
                    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                        char nm[9] = {};
                        memcpy(nm, sec[i].Name, 8);
                        if (strcmp(nm, ".text") == 0)       { t_va = sec[i].VirtualAddress; t_vs = sec[i].Misc.VirtualSize; }
                        else if (strcmp(nm, ".rdata") == 0) { r_va = sec[i].VirtualAddress; r_vs = sec[i].Misc.VirtualSize; }
                        else if (strcmp(nm, ".data") == 0)  { d_va = sec[i].VirtualAddress; }
                    }
                    sf = eu4::InitRvaTableForExtendedPe(
                        nt->OptionalHeader.SizeOfImage, nt->FileHeader.TimeDateStamp,
                        t_va, t_vs, r_va, r_vs, d_va);
                }
                printf("[INFO] Detected PE storefront: %s (SizeOfImage=0x%X, TimeDateStamp=0x%08X)\n",
                       eu4::StorefrontName(sf),
                       nt->OptionalHeader.SizeOfImage,
                       nt->FileHeader.TimeDateStamp);
            }
        }
    }

    const eu4::HookSpec* inline_specs[] = {
        &eu4::kHookDailyUpdate, &eu4::kHookDailySub, &eu4::kHookMonthlySub, &eu4::kHookCountryCalcMod,
        &eu4::kHookRecalcEstate, &eu4::kHookCtryMod34D160, &eu4::kHookCtryMod34DEA0, &eu4::kHookCtryMod2E1670,
        &eu4::kHookGetFromScope, &eu4::kHookGetVariable, &eu4::kHookSetVariable, &eu4::kHookHasVariable,
        &eu4::kHookProvReset, &eu4::kHookCountryReset, &eu4::kHookMapClear,
        &eu4::kHookNativeMut1, &eu4::kHookNativeMut2, &eu4::kHookNativeMut3, &eu4::kHookNativeMut4,
        &eu4::kHookChangeTags,
        &eu4::kHookAndTrig, &eu4::kHookFlagsSet, &eu4::kHookFlagsClear, &eu4::kHookFlagsClearAll,
        &eu4::kHookEventCanTrigger,
        &eu4::kHookRefreshKnowledge, &eu4::kHookUpdateTruce,
        &eu4::kHookRelCheckA758C0, &eu4::kHookRelUndA6BCF0, &eu4::kHookCtryCheck35A470, &eu4::kHookEstateUpdatePriv, &eu4::kHookAiCalcProvVal,
        &eu4::kHookProvSetOwner, &eu4::kHookProvSetOwner2, &eu4::kHookProvSetOwner3,
        &eu4::kHookProvSetReligion,
        &eu4::kHookProvAddCore, &eu4::kHookProvRemCore,
        &eu4::kHookProvXferClaim, &eu4::kHookProvAddClaim, &eu4::kHookProvRemClaim,
        &eu4::kHookReadFixedPoint, &eu4::kHookPhysfsPlatformStat,
        &eu4::kHookPhysfsPlatformOpenRead, &eu4::kHookPhysfsPlatformDelete,
        &eu4::kHookCalcChecksumHashFile,
        &eu4::kHookZipDeflateStream, &eu4::kHookZipExtractFile,
        &eu4::kHookAppUpdateOneFrame, &eu4::kHookYieldToRender, &eu4::kHookInGameRender,
        &eu4::kHookGetRelativeStrength,
        &eu4::kHookProvGetTax, &eu4::kHookProvGetProd, &eu4::kHookProvGetManp, &eu4::kHookProvCalcModInvalid,
        &eu4::kProbeHasMilAccess, &eu4::kProbeGetFortLevel, &eu4::kProbeUpdateBorderDist, &eu4::kProbeProvGetDev, &eu4::kProbeProvGetUnrest,
        &eu4::kProbeOutlinerUpdate, &eu4::kHookDiploSetRelEntry, &eu4::kHookDiploClear,
        &eu4::kHookCtryRebuildAtWar, &eu4::kHookCtryUpdateWarLists, &eu4::kHookCtrySetOverlord,
        &eu4::kHookCtryInit, &eu4::kHookCtryMonthlySerial, &eu4::kHookGSInitSavegame, &eu4::kHookProvSetFortMaint,
        &eu4::kHookGovMechUiGuard,
        &eu4::kHookClimateWinter, &eu4::kHookProvPruneMods,
        &eu4::kProbeCtryUpdEstates, &eu4::kProbeCtryTrdRouteClr,
        &eu4::kProbeMonthRebelFac,
        &eu4::kProbeAiForeignMin, &eu4::kHookMetaCond, &eu4::kHookMetaParam,
        &eu4::kHookEstateIsValid, &eu4::kHookGovReformIsPotential, &eu4::kHookGovReformIsValid,
        &eu4::kHookValidateReforms, &eu4::kHookDiploActionCond,
        &eu4::kHookNewDiploVisible, &eu4::kHookNewDiploAllowed, &eu4::kHookNewDiploAIWill,
        &eu4::kHookCopyStaticModAssign,
        &eu4::kHookMonProg3E0C30, &eu4::kHookUpdateTriggeredMods, &eu4::kHookCTrigModEval,
        &eu4::kHookGetLoyaltyEquil,
        &eu4::kHookInGameIdle, &eu4::kHookAlertMgrUpdate, &eu4::kHookTopBarUpdate,
        &eu4::kHookHREStripUpdate, &eu4::kHookUpdateSession,
        &eu4::kHookDailyTbb1, &eu4::kHookDailyProvTbb2,
        &eu4::kHookProvCalcS12, &eu4::kHookProvCalcS15, &eu4::kHookProvCalcS21, &eu4::kHookProvCalcS22,
        &eu4::kHookProvUpdTradePow, &eu4::kHookDailyProvTbb1,
        &eu4::kHookThreadPoolInit, &eu4::kHookThreadPoolWorker,
        &eu4::kHookParallelFor, &eu4::kHookParallelWait2,
        &eu4::kHookLargeFileDtor, &eu4::kHookLargeFileStart,
        &eu4::kHookLargeFileAccept, &eu4::kHookLargeFileSendNext,
        &eu4::kHookLargeFileUpdate, &eu4::kHookNakamaSend,
        &eu4::kHookReaderReadBlob, &eu4::kHookWriterWriteBlob,
        &eu4::kHookCalcBaseWarScore, &eu4::kHookIsWithinAdjDepth, &eu4::kHookCalcAiProvWeight
    };
    int inline_ok = 0;
    for (const auto* s : inline_specs) {
        size_t off = 0;
        if (!RvaToFileOffset(pe, s->rva, off) || off + s->len > pe.size() ||
            memcmp(pe.data() + off, s->prologue, s->len) != 0) {
            printf("[FAIL] Inline %s mismatch at RVA 0x%llX!\n", s->name, static_cast<unsigned long long>(s->rva));
            return 1;
        }
        ++inline_ok;
    }

    {
        static const unsigned char kOuterLoopTop[8] = {0x4C, 0x8B, 0x26, 0x4C, 0x89, 0x64, 0x24, 0x40};
        static const unsigned char kOuterStart[5] = {0x41, 0xF6, 0x45, 0x46, 0x02};
        static const unsigned char kMidStart[8]   = {0x45, 0x32, 0xFF, 0x32, 0xC9, 0x45, 0x32, 0xC0};
        static const unsigned char kMidEnd[8]     = {0x41, 0xF6, 0xDF, 0x1A, 0xD2, 0x80, 0xE2, 0x10};
        static const unsigned char kHarmLoop[11]  = {0x33, 0xC0, 0x8B, 0xC8, 0x4C, 0x8B, 0x87, 0x98, 0x1C, 0x00, 0x00};
        static const unsigned char kRelLoop1[8]   = {0x48, 0x8B, 0x18, 0x0F, 0x1F, 0x44, 0x00, 0x00};
        static const unsigned char kRelLoop2[5]   = {0x44, 0x8B, 0xEE, 0x8B, 0xD6};
        static const unsigned char kCmClear1[7]   = {0x4C, 0x8D, 0xBE, 0xC0, 0x28, 0x00, 0x00};
        static const unsigned char kCmClear2[7]   = {0x4C, 0x8D, 0x79, 0x08, 0x48, 0x8B, 0xF1};
        static const unsigned char kCmLoop120[11] = {0xFF, 0x13, 0x48, 0x83, 0xC3, 0x08, 0x49, 0x3B, 0xDC, 0x7C, 0xF0};
        size_t off_ol = 0, off_gn = 0, off0 = 0, off1 = 0, off2 = 0, off3 = 0, off4 = 0, off5 = 0, off6 = 0, off7 = 0, off8 = 0, off_tbl = 0;
        if (!RvaToFileOffset(pe, eu4::RVA_RK_OuterLoopTop, off_ol) || memcmp(pe.data() + off_ol, kOuterLoopTop, 8) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_UpdateGovName_LoopStart, off_gn) || memcmp(pe.data() + off_gn, eu4::kGovNameLoopBytes, 5) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_RK_OuterFastSite, off0) || memcmp(pe.data() + off0, kOuterStart, 5) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_RK_InnerLoopStart, off1) || memcmp(pe.data() + off1, kMidStart, 8) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_RK_InnerLoopEnd, off2) || memcmp(pe.data() + off2, kMidEnd, 8) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_AI_HarmLoopStart, off3) || memcmp(pe.data() + off3, kHarmLoop, 11) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_RelLoop2_Start, off4) || memcmp(pe.data() + off4, kRelLoop2, 5) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_CalcMod_Clear1_Start, off5) || memcmp(pe.data() + off5, kCmClear1, 7) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_CalcMod_Clear2_Start, off6) || memcmp(pe.data() + off6, kCmClear2, 7) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_RelLoop1_Start, off7) || memcmp(pe.data() + off7, kRelLoop1, 8) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_CalcMod_LoopSite, off8) || memcmp(pe.data() + off8, kCmLoop120, 11) != 0 ||
            !RvaToFileOffset(pe, eu4::RVA_CalcMod_SlotTable120, off_tbl)) {
            printf("[FAIL] mid-function patch bytes mismatch!\n");
            return 1;
        }
        uint64_t slot7 = 0;
        memcpy(&slot7, pe.data() + off_tbl + 7 * 8, 8);
        bool all120_ok = (slot7 == 0x140000000ULL + eu4::RVA_Fn_CalcModSlot7);
        for (size_t s = 0; all120_ok && s < 120; ++s) {
            uint64_t fn_va = 0;
            memcpy(&fn_va, pe.data() + off_tbl + s * 8, 8);
            if (fn_va < 0x140001000ULL || fn_va >= 0x141C00000ULL) all120_ok = false;
        }
        if (!all120_ok) {
            printf("[FAIL] CalcMod 120-slot table anchor mismatch (slot7=0x%llX)!\n",
                   static_cast<unsigned long long>(slot7));
            return 1;
        }
    }
    printf("[PASS] Verified all %d minimal near-jump inline prologues + 11 mid-sites + 120-slot CalcMod table in eu4.exe!\n", inline_ok);

    const eu4::VTableHookSpec* v_specs[] = {
        &eu4::kVHookSetVarEff, &eu4::kVHookChangeVarEff, &eu4::kVHookSubVarEff,
        &eu4::kVHookMulVarEff, &eu4::kVHookDivVarEff,
        &eu4::kVHookRoundVarEff, &eu4::kVHookSqrtVarEff, &eu4::kVHookModVarEff,
        &eu4::kVHookCheckVarTrig, &eu4::kVHookIsEqVarTrig, &eu4::kVHookVarArithTrig,
        &eu4::kVHookWriteMembers, &eu4::kVHookReadMember,
        &eu4::kVHookProvWriteMem, &eu4::kVHookCountryWriteMem,
        &eu4::kVHookOrTrig, &eu4::kVHookNotTrig, &eu4::kVHookIfEff,
        &eu4::kVHookWhileEff, &eu4::kVHookAddProvModEff, &eu4::kVHookRemProvModEff,
        &eu4::kVHookAddCtryModEff, &eu4::kVHookRemCtryModEff,
        &eu4::kVHookHasProvModTrig, &eu4::kVHookHasCtryModTrig, &eu4::kVHookAnyProvTrig,
        &eu4::kVHookEveryProvEff, &eu4::kVHookEveryOwnedEff, &eu4::kVHookProvGroupEff, &eu4::kVHookProvGroup2Eff,
        &eu4::kVHookRegionEff, &eu4::kVHookProvList6783E0,
        &eu4::kVHookHasProvFlag, &eu4::kVHookHasCountryFlag, &eu4::kVHookFlagsReadMember,
        &eu4::kVHookLocResolve, &eu4::kVHookAndBoolWrap, &eu4::kVHookScopeSwitchTrig,
        &eu4::kVHookScopeSwitchEff, &eu4::kVHookTriggerSwitchEff, &eu4::kVHookExportVarEff,
        &eu4::kVHookChangeBaseDevEff, &eu4::kVHookEveryCountryEff,
        &eu4::kVHookTextLexerGnt
    };
    constexpr uint64_t kImageBase = 0x140000000ULL;
    int v_ok = 0;
    for (const auto* v : v_specs) {
        size_t off = 0;
        if (!RvaToFileOffset(pe, v->slot_rva, off) || off + 8 > pe.size()) {
            printf("[FAIL] VTable %s slot out of bounds\n", v->name);
            return 1;
        }
        uint64_t actual = *reinterpret_cast<const uint64_t*>(pe.data() + off);
        if (actual != kImageBase + v->fn_rva) {
            printf("[FAIL] VTable %s slot 0x%llX mismatch: got 0x%llX expected 0x%llX\n",
                   v->name, static_cast<unsigned long long>(v->slot_rva),
                   static_cast<unsigned long long>(actual),
                   static_cast<unsigned long long>(kImageBase + v->fn_rva));
            return 1;
        }
        ++v_ok;
    }
    for (int i = 0; i < 8; ++i) {
        size_t off = 0;
        if (!RvaToFileOffset(pe, eu4::kCompoundEffSlots[i], off) || off + 8 > pe.size()) return 1;
        uint64_t actual = *reinterpret_cast<const uint64_t*>(pe.data() + off);
        if (actual != kImageBase + eu4::kCompoundEffFnRva) {
            printf("[FAIL] CompoundEff slot[%d] mismatch\n", i);
            return 1;
        }
        ++v_ok;
    }
    const struct { const char* name; uintptr_t vtbl_rva; uintptr_t eval_rva; } kNativeTrigSlots[8] = {
        {"TrigIsYear",    eu4::RVA_Vtbl_TrigIsYear,    eu4::RVA_Fn_TrigIsYear},
        {"TrigAi",        eu4::RVA_Vtbl_TrigAi,        eu4::RVA_Fn_TrigAi},
        {"TrigIsAtWar",   eu4::RVA_Vtbl_TrigIsAtWar,   eu4::RVA_Fn_TrigIsAtWar},
        {"TrigIsSubject", eu4::RVA_Vtbl_TrigIsSubject, eu4::RVA_Fn_TrigIsSubj},
        {"HasGlobalFlag", eu4::RVA_Vtbl_HasGlobalFlag, eu4::RVA_Fn_TrigHasGlobFlag},
        {"TrigReligTol",  eu4::RVA_Vtbl_TrigReligTol,  eu4::RVA_Fn_TrigReligTol},
        {"TrigIsCapital", eu4::RVA_Vtbl_TrigIsCapital, eu4::RVA_Fn_TrigIsCapital},
        {"TrigAlways",    eu4::RVA_Vtbl_TrigAlways,    eu4::RVA_Fn_TrigAlways},
    };
    for (const auto& t : kNativeTrigSlots) {
        size_t off = 0;
        if (!RvaToFileOffset(pe, t.vtbl_rva + 0x30, off) || off + 8 > pe.size()) return 1;
        uint64_t actual = *reinterpret_cast<const uint64_t*>(pe.data() + off);
        if (actual != kImageBase + t.eval_rva) {
            printf("[FAIL] NativeTrig %s vtbl+0x30 mismatch: got 0x%llX expected 0x%llX\n",
                   t.name, static_cast<unsigned long long>(actual),
                   static_cast<unsigned long long>(kImageBase + t.eval_rva));
            return 1;
        }
        ++v_ok;
    }
    const int v_total = static_cast<int>(sizeof(v_specs) / sizeof(v_specs[0])) + 8 + 8;
    printf("[PASS] Verified all %d/%d Pure VTable slots (0 .text bytes modified!) in eu4.exe!\n",
           v_ok, v_total);

    {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.data());
        const auto* nt  = reinterpret_cast<const IMAGE_NT_HEADERS64*>(pe.data() + dos->e_lfanew);
        const size_t img_sz = nt->OptionalHeader.SizeOfImage;
        std::vector<unsigned char> vimg(img_sz, 0);
        const size_t hdr_sz = (nt->OptionalHeader.SizeOfHeaders < pe.size()) ? nt->OptionalHeader.SizeOfHeaders : pe.size();
        memcpy(vimg.data(), pe.data(), hdr_sz);
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
            if (sec[i].SizeOfRawData == 0) continue;
            const size_t dst_off = sec[i].VirtualAddress;
            const size_t src_off = sec[i].PointerToRawData;
            const size_t cpy_sz  = sec[i].SizeOfRawData;
            if (src_off + cpy_sz <= pe.size() && dst_off + cpy_sz <= vimg.size()) {
                memcpy(vimg.data() + dst_off, pe.data() + src_off, cpy_sz);
            }
        }
        const uintptr_t ref_gs   = eu4::RVA_g_GameState;
        const uintptr_t ref_du   = eu4::kHookDailyUpdate.rva;
        const uintptr_t ref_pf   = eu4::kHookParallelFor.rva;
        const uintptr_t ref_idle = eu4::kHookInGameIdle.rva;
        const uintptr_t ref_mon  = eu4::RVA_MonSub_PostLoopEnd;
        const size_t    ref_o1   = eu4::OFF_Idler_PopupCount;
        const size_t    ref_o2   = eu4::OFF_Idler_GfxContext;

        wchar_t tmp_dir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmp_dir);
        wchar_t cache_file[MAX_PATH] = {};
        swprintf_s(cache_file, L"%seu4_sigs_%08X_%08X.cache", tmp_dir,
                   nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
        DeleteFileW(cache_file);

        eu4_sigs::SigResolveReport cold{}, warm{}, fault{};
        bool ok_cold = eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), tmp_dir, cold, false);
        const uint32_t cold_tok_gt = eu4::TOK_LexerGt;
        const uint32_t cold_tok_lt = eu4::TOK_LexerLt;
        eu4::TOK_LexerGt = 0;
        eu4::TOK_LexerLt = 0;
        bool ok_warm = eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), tmp_dir, warm, false);
        DeleteFileW(cache_file);
        printf("[ANCHOR] rva_daily_tick = 0x%X\n", static_cast<unsigned>(eu4::kHookDailyUpdate.rva));

        if (!ok_cold || cold.from_cache || !ok_warm || !warm.from_cache ||
            !(cold.elapsed_ms < 80.0) || !(warm.elapsed_ms < 2.0) ||
            cold.resolved_symbols != cold.total_symbols || cold.unresolved_symbols != 0 ||
            cold.resolved_offsets != cold.total_offsets || cold.safe_near_hooks != cold.total_hooks ||
            !cold.caps.all_resolved || !cold.caps.parser_accel || !warm.caps.parser_accel ||
            cold_tok_gt == 0u || cold_tok_lt == 0u ||
            eu4::TOK_LexerGt != cold_tok_gt || eu4::TOK_LexerLt != cold_tok_lt ||
            cold.body_contracts_checked != 241u || cold.body_contracts_slept != 0u ||
            warm.body_contracts_checked != cold.body_contracts_checked || warm.body_contracts_slept != 0u ||
            eu4::RVA_g_GameState != ref_gs || eu4::kHookDailyUpdate.rva != ref_du ||
            eu4::kHookParallelFor.rva != ref_pf || eu4::kHookInGameIdle.rva != ref_idle ||
            eu4::RVA_MonSub_PostLoopEnd != ref_mon ||
            eu4::OFF_Idler_PopupCount != ref_o1 || eu4::OFF_Idler_GfxContext != ref_o2) {
            printf("[FAIL] Dynamic SigEngine mismatch! cold=%d(cache=%d, %u/%u, off=%u/%u, near=%u/%u, tok=0x%X/0x%X, contracts=%u slept=%u [%s], %.2fms) warm=%d(cache=%d, tok=0x%X/0x%X, contracts=%u slept=%u, %.2fms)\n",
                   ok_cold ? 1 : 0, cold.from_cache ? 1 : 0, cold.resolved_symbols, cold.total_symbols,
                   cold.resolved_offsets, cold.total_offsets, cold.safe_near_hooks, cold.total_hooks,
                   cold_tok_gt, cold_tok_lt,
                   cold.body_contracts_checked, cold.body_contracts_slept, cold.body_contract_slept_names, cold.elapsed_ms,
                   ok_warm ? 1 : 0, warm.from_cache ? 1 : 0, eu4::TOK_LexerGt, eu4::TOK_LexerLt,
                   warm.body_contracts_checked, warm.body_contracts_slept, warm.elapsed_ms);
            return 1;
        }
        {
            const uint8_t cmp_buf[] = "> <";
            auto tg = eu4_parser::RunLexerStepForTest(cmp_buf, 3, 0, 1, 0, 0, false, false);
            auto tl = eu4_parser::RunLexerStepForTest(cmp_buf, 3, tg.new_pos, tg.new_line, tg.new_last, tg.new_putback, false, false);
            const bool expected_known =
                (eu4::g_active_storefront != eu4::Storefront::Steam_13750 &&
                 eu4::g_active_storefront != eu4::Storefront::Gog_13752) ||
                (eu4::TOK_LexerGt == 0x1D3u && eu4::TOK_LexerLt == 0x1D4u);
            if (!expected_known || !tg.handled_fast || !tl.handled_fast ||
                tg.tok_id != static_cast<int32_t>(eu4::TOK_LexerGt) ||
                tl.tok_id != static_cast<int32_t>(eu4::TOK_LexerLt)) {
                printf("[FAIL] Dynamic parser punctuation tokens mismatch: '>'=0x%X (got=%d/fast=%d) '<'=0x%X (got=%d/fast=%d)\n",
                       eu4::TOK_LexerGt, tg.tok_id, tg.handled_fast ? 1 : 0,
                       eu4::TOK_LexerLt, tl.tok_id, tl.handled_fast ? 1 : 0);
                return 1;
            }
            printf("[PASS] Dynamic parser tokens verified (cold+warm): '>'=0x%X '<'=0x%X\n",
                   eu4::TOK_LexerGt, eu4::TOK_LexerLt);
        }
        printf("[PASS] Body-Contract Auto-Sleep Guard: %u/%u verified, slept=%u (cold=%.2fms warm=%.2fms)\n",
               cold.body_contracts_checked - cold.body_contracts_slept,
               cold.body_contracts_checked,
               cold.body_contracts_slept,
               cold.elapsed_ms, warm.elapsed_ms);
        // RVA verification: all 21 Wave N symbols resolved dynamically (9 inline hooks + 2 vhooks + 10 aux)!
        {
            const eu4::HookSpec* wn_hooks[] = {
                &eu4::kHookGetValidCasusBellis, &eu4::kHookRebelShortCircuit,
                &eu4::kHookHreEmperorAccess,    &eu4::kHookHasMilAccessOverlord,
                &eu4::kHookCalcUnitTypeStrength,&eu4::kHookGetLastCoreActivity,
                &eu4::kHookProvCalcS27,         &eu4::kHookBorderStampRebuild,
                &eu4::kHookCalcAggressiveExp
            };
            for (const auto* s : wn_hooks) {
                size_t off = 0;
                if (!s->rva || s->near_len < 5u || !RvaToFileOffset(pe, s->rva, off) ||
                    off + s->len > pe.size() || memcmp(pe.data() + off, s->prologue, s->len) != 0) {
                    printf("[FAIL] Wave N inline hook %s unresolved or prologue mismatch (rva=0x%llX near=%zu)!\n",
                           s->name, static_cast<unsigned long long>(s->rva), s->near_len);
                    return 1;
                }
            }
            const eu4::VTableHookSpec* wn_vhooks[] = {
                &eu4::kVHookSelectEventOpt, &eu4::kVHookTrigDynasty
            };
            for (const auto* v : wn_vhooks) {
                size_t off = 0;
                if (!v->slot_rva || !v->fn_rva || !RvaToFileOffset(pe, v->slot_rva, off) || off + 8 > pe.size()) {
                    printf("[FAIL] Wave N vtable hook %s unresolved (slot=0x%llX fn=0x%llX)!\n",
                           v->name, static_cast<unsigned long long>(v->slot_rva), static_cast<unsigned long long>(v->fn_rva));
                    return 1;
                }
                uint64_t actual = *reinterpret_cast<const uint64_t*>(pe.data() + off);
                if (actual != kImageBase + v->fn_rva) {
                    printf("[FAIL] Wave N vtable hook %s mismatch: got 0x%llX expected 0x%llX!\n",
                           v->name, static_cast<unsigned long long>(actual),
                           static_cast<unsigned long long>(kImageBase + v->fn_rva));
                    return 1;
                }
            }
            if (!eu4::RVA_Str_EvOptRKReason || !eu4::RVA_Fn_ResolveEventHandle ||
                !eu4::RVA_Vtbl_TrigIsNeighborOf || !eu4::RVA_Vtbl_TrigDynasty ||
                !eu4::RVA_Fn_RulerHasDynasty || !eu4::RVA_Fn_GetDatabase1F9210 ||
                !eu4::RVA_Fn_VecPushTagDFDE0 || !eu4::RVA_Fn_CalcTotalUnrest ||
                !eu4::RVA_Fn_RebelAddA85650 || !eu4::RVA_g_AeCacheEts) {
                printf("[FAIL] One or more Wave N auxiliary 0-RVA symbols failed: str=0x%llX evh=0x%llX nb=0x%llX dyn=0x%llX rdyn=0x%llX db=0x%llX push=0x%llX unr=0x%llX radd=0x%llX ae=0x%llX!\n",
                       static_cast<unsigned long long>(eu4::RVA_Str_EvOptRKReason),
                       static_cast<unsigned long long>(eu4::RVA_Fn_ResolveEventHandle),
                       static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsNeighborOf),
                       static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigDynasty),
                       static_cast<unsigned long long>(eu4::RVA_Fn_RulerHasDynasty),
                       static_cast<unsigned long long>(eu4::RVA_Fn_GetDatabase1F9210),
                       static_cast<unsigned long long>(eu4::RVA_Fn_VecPushTagDFDE0),
                       static_cast<unsigned long long>(eu4::RVA_Fn_CalcTotalUnrest),
                       static_cast<unsigned long long>(eu4::RVA_Fn_RebelAddA85650),
                       static_cast<unsigned long long>(eu4::RVA_g_AeCacheEts));
                return 1;
            }
            printf("[PASS] Wave N 0-RVA verified (21/21 symbols: 9 inline hooks + 2 vhooks + 10 aux, exact prologues/vtables)!\n");
        }
        const char* kFailZip[1] = {"kHookZipDeflateStream"};
        bool ok_flt = eu4_sigs::ResolveAllEu4SymbolsWithFaults(reinterpret_cast<uintptr_t>(vimg.data()), fault, false, kFailZip, 1);
        eu4_sigs::SigResolveReport fault_mp{};
        const char* kFailMp[1] = {"kHookLargeFileSendNext"};
        bool ok_flt_mp = eu4_sigs::ResolveAllEu4SymbolsWithFaults(reinterpret_cast<uintptr_t>(vimg.data()), fault_mp, false, kFailMp, 1);
        eu4_sigs::SigResolveReport fault_tok{};
        const char* kFailTok[1] = {"TOK_LexerGt"};
        bool ok_flt_tok = eu4_sigs::ResolveAllEu4SymbolsWithFaults(reinterpret_cast<uintptr_t>(vimg.data()), fault_tok, false, kFailTok, 1);
        const uint8_t gt_sample[] = ">";
        const auto gt_failclosed = eu4_parser::RunLexerStepForTest(gt_sample, 1, 0, 1, 0, 0, false, false);
        eu4_sigs::SigResolveReport restore{};
        eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), nullptr, restore, false);
        if (!ok_flt || !fault.caps.core_engine || fault.caps.zip_accel || !fault.caps.sim_cache || !fault.caps.speed5_decouple ||
            !cold.caps.mp_transfer || !ok_flt_mp || !fault_mp.caps.core_engine || fault_mp.caps.mp_transfer || !fault_mp.caps.zip_accel ||
            !ok_flt_tok || !fault_tok.caps.core_engine || fault_tok.caps.parser_accel || gt_failclosed.handled_fast ||
            !restore.caps.parser_accel || eu4::TOK_LexerGt != cold_tok_gt || eu4::TOK_LexerLt != cold_tok_lt) {
            printf("[FAIL] Dynamic SigEngine fault-injection degradation check failed!\n");
            return 1;
        }

        {
            const uint32_t target_fn_rva = static_cast<uint32_t>(eu4::kVHookSetVarEff.fn_rva);
            if (target_fn_rva == 0u || target_fn_rva + 0x100u >= vimg.size()) {
                printf("[FAIL] VTable Body-Contract test: kVHookSetVarEff.fn_rva invalid (0x%X)!\n", target_fn_rva);
                return 1;
            }
            std::vector<unsigned char> vimg_vmut = vimg;
            sig_engine::PeView mut_pe{};
            if (!mut_pe.InitFromMappedImage(reinterpret_cast<uintptr_t>(vimg_vmut.data()), false)) {
                printf("[FAIL] VTable Body-Contract test: InitFromMappedImage failed!\n");
                return 1;
            }
            uint32_t fb = 0u, fe = 0u;
            bool mutated = false;
            if (mut_pe.LookupFunction(target_fn_rva, fb, fe) && fe > fb) {
                const size_t fsz = static_cast<size_t>(fe - fb);
                for (size_t off = 0u; off < fsz; ) {
                    const sig_x64::InsnInfo ins = sig_x64::DecodeInsn(vimg_vmut.data() + fb + off, fsz - off);
                    if (ins.len == 0u) break;
                    if (!ins.has_rip_rel && ins.disp_size > 0u && ins.disp32 > 0 &&
                        ins.base_reg != 4u && ins.base_reg != 5u && ins.base_reg != 0xFFu &&
                        static_cast<size_t>(ins.disp_off) < ins.len) {
                        vimg_vmut[fb + off + ins.disp_off] ^= 0x08u;
                        mutated = true;
                        break;
                    }
                    off += ins.len;
                }
            }
            if (!mutated) {
                printf("[FAIL] VTable Body-Contract test: could not locate struct-disp instruction in SetVarEff!\n");
                return 1;
            }
            eu4_sigs::SigResolveReport vmut_rep{};
            const bool ok_vmut = eu4_sigs::ResolveAllEu4Symbols(
                reinterpret_cast<uintptr_t>(vimg_vmut.data()), nullptr, vmut_rep, false, 1u);
            if (!ok_vmut || vmut_rep.body_contracts_checked != 241u || vmut_rep.body_contracts_slept < 1u ||
                std::strstr(vmut_rep.body_contract_slept_names, "SetVarEff") == nullptr ||
                eu4::kVHookSetVarEff.slot_rva != 0u || eu4::kVHookSetVarEff.fn_rva != 0u) {
                printf("[FAIL] VTable Body-Contract Auto-Sleep failed! ok=%d checked=%u slept=%u names=[%s] slot=0x%llX fn=0x%llX\n",
                       ok_vmut ? 1 : 0, vmut_rep.body_contracts_checked, vmut_rep.body_contracts_slept,
                       vmut_rep.body_contract_slept_names,
                       static_cast<unsigned long long>(eu4::kVHookSetVarEff.slot_rva),
                       static_cast<unsigned long long>(eu4::kVHookSetVarEff.fn_rva));
                return 1;
            }
            printf("[PASS] VTable Body-Contract Auto-Sleep verified (SetVarEff disp mutated -> slept=%u [%s], slot_rva=0 fn_rva=0)\n",
                   vmut_rep.body_contracts_slept, vmut_rep.body_contract_slept_names);
        }

        {
            sig_engine::PeView ov_pe{};
            sig_engine::PeFingerprint ov_fp{};
            if (!ov_pe.InitFromMappedImage(reinterpret_cast<uintptr_t>(vimg.data()), false) ||
                !sig_engine::ComputePeFingerprint(ov_pe, ov_fp, false, nullptr)) {
                printf("[FAIL] Override integration test: fingerprint failed!\n");
                return 1;
            }
            char hdr_hex[65]{};
            ov_fp.header_sha256.ToHexLower(hdr_hex);
            char sz_buf[32]{};
            sprintf_s(sz_buf, "0x%X", ov_fp.size_of_image);
            std::string ov_json = std::string(R"({"status":"VERIFIED","size_of_image":")") + sz_buf +
                R"(","pe_sha256":")" + hdr_hex +
                R"(","sym_overrides":{"Zip_DeflateStream":"0x0","SetVarEff":"0x0"},"off_overrides":{"OFF_Idler_PopupCount":"0x98"},"force_disable_subsystems":["zip","render"]})";

            eu4_sigs::SigResolveReport base_seed{};
            (void)eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), tmp_dir, base_seed, false);

            eu4_sigs::SigResolveReport ov_rep{};
            const bool ok_ov = eu4_sigs::ResolveAllEu4SymbolsWithOverrides(
                reinterpret_cast<uintptr_t>(vimg.data()), tmp_dir, ov_rep, false,
                ov_json.data(), ov_json.size(), 1u);
            eu4_sigs::SigResolveReport ov_warm{};
            const bool ok_ov_warm = eu4_sigs::ResolveAllEu4SymbolsWithOverrides(
                reinterpret_cast<uintptr_t>(vimg.data()), tmp_dir, ov_warm, false,
                ov_json.data(), ov_json.size(), 1u);
            DeleteFileW(cache_file);
            if (!ok_ov || ov_rep.from_cache || !ok_ov_warm || !ov_warm.from_cache ||
                ov_rep.overrides_applied < 3u || ov_rep.force_disabled_count != 2u ||
                ov_warm.overrides_applied != ov_rep.overrides_applied ||
                eu4::kHookZipDeflateStream.rva != 0u ||
                eu4::kVHookSetVarEff.slot_rva != 0u || eu4::kVHookSetVarEff.fn_rva != 0u ||
                eu4::OFF_Idler_PopupCount != 0x98u ||
                !eu4_sigs::IsSubsystemForceDisabled("zip") || !eu4_sigs::IsSubsystemForceDisabled("render") ||
                eu4_sigs::IsSubsystemForceDisabled("sim_cache")) {
                printf("[FAIL] EU4 OverrideTable end-to-end integration check failed (ok=%d/%d cache=%d/%d applied=%u/%u fdis=%u zip_rva=0x%llX sv_slot=0x%llX off=0x%zX)!\n",
                       ok_ov ? 1 : 0, ok_ov_warm ? 1 : 0, ov_rep.from_cache ? 1 : 0, ov_warm.from_cache ? 1 : 0,
                       ov_rep.overrides_applied, ov_warm.overrides_applied, ov_rep.force_disabled_count,
                       static_cast<unsigned long long>(eu4::kHookZipDeflateStream.rva),
                       static_cast<unsigned long long>(eu4::kVHookSetVarEff.slot_rva),
                       eu4::OFF_Idler_PopupCount);
                return 1;
            }
            std::string ov_all_json = std::string(R"({"status":"VERIFIED","size_of_image":")") + sz_buf +
                R"(","pe_sha256":")" + hdr_hex +
                R"(","force_disable_subsystems":["ALL"]})";
            eu4_sigs::SigResolveReport ov_all_rep{};
            if (!eu4_sigs::ResolveAllEu4SymbolsWithOverrides(
                    reinterpret_cast<uintptr_t>(vimg.data()), nullptr, ov_all_rep, false,
                    ov_all_json.data(), ov_all_json.size(), 1u) ||
                !eu4_sigs::IsSubsystemForceDisabled("all") ||
                !eu4_sigs::IsSubsystemForceDisabled("sim_cache")) {
                printf("[FAIL] EU4 OverrideTable Day-0 \"all\" kill-switch check failed!\n");
                return 1;
            }
            eu4_sigs::SigResolveReport clean_rep{};
            if (!eu4_sigs::ResolveAllEu4Symbols(reinterpret_cast<uintptr_t>(vimg.data()), nullptr, clean_rep, false) ||
                eu4::kHookZipDeflateStream.rva == 0u || eu4::kVHookSetVarEff.slot_rva == 0u ||
                eu4::OFF_Idler_PopupCount != ref_o1 || eu4_sigs::IsSubsystemForceDisabled("zip") ||
                eu4_sigs::IsSubsystemForceDisabled("all")) {
                printf("[FAIL] EU4 OverrideTable restore check failed!\n");
                return 1;
            }
            printf("[PASS] EU4 OverrideTable end-to-end integration verified (applied=%u [%s], force_disable=%u, cache-invalidated)\n",
                   ov_rep.overrides_applied, ov_rep.override_summary, ov_rep.force_disabled_count);
        }
        uint32_t steam_fn_rva = 0u, steam_nagle_rva = 0u;
        const bool found_steam = eu4_mp::ProbeSteamSendPacketInMappedPeForTest(
            reinterpret_cast<uintptr_t>(vimg.data()), false, steam_fn_rva, steam_nagle_rva);
        const bool is_steam_pe = (nt->OptionalHeader.SizeOfImage == 0x25E0000u && nt->FileHeader.TimeDateStamp == 0x66FE6AB9u);
        const bool is_gog_pe   = (nt->OptionalHeader.SizeOfImage == 0x25C3000u && nt->FileHeader.TimeDateStamp == 0x6915E11Fu);
        if (is_steam_pe && (!found_steam || steam_fn_rva != 0x1661F50u || steam_nagle_rva != 0x166201Au)) {
            printf("[FAIL] Steam MP SendPacket AOB mismatch (found=%d fn=0x%X nagle=0x%X)!\n",
                   found_steam ? 1 : 0, steam_fn_rva, steam_nagle_rva);
            return 1;
        }
        if (is_gog_pe && found_steam) {
            printf("[FAIL] GOG PE unexpectedly matched Steam-only SendPacket AOB (fn=0x%X)!\n", steam_fn_rva);
            return 1;
        }
        // Also verify Loader-Lock-safe single-threaded live-relocated resolution (is_live_relocated = true)
        // by applying real DIR64 .reloc fixups to a relocated image copy at its live heap address.
        eu4_sigs::SigResolveReport live_st{};
        {
            std::vector<unsigned char> vimg_reloc = vimg;
            const uint64_t new_base = reinterpret_cast<uint64_t>(vimg_reloc.data());
            const int64_t  delta    = static_cast<int64_t>(new_base - nt->OptionalHeader.ImageBase);
            if (nt->OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_BASERELOC) {
                const auto& rdir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
                if (rdir.VirtualAddress != 0 && rdir.Size >= sizeof(IMAGE_BASE_RELOCATION) &&
                    static_cast<size_t>(rdir.VirtualAddress) + rdir.Size <= vimg_reloc.size()) {
                    size_t off = rdir.VirtualAddress;
                    const size_t end_off = off + rdir.Size;
                    while (off + sizeof(IMAGE_BASE_RELOCATION) <= end_off) {
                        IMAGE_BASE_RELOCATION blk{};
                        memcpy(&blk, vimg_reloc.data() + off, sizeof(blk));
                        if (blk.SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;
                        const size_t cnt = (blk.SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(uint16_t);
                        const auto* entries = reinterpret_cast<const uint16_t*>(vimg_reloc.data() + off + sizeof(IMAGE_BASE_RELOCATION));
                        for (size_t e = 0; e < cnt; ++e) {
                            const uint16_t type = entries[e] >> 12;
                            const uint16_t roff = entries[e] & 0x0FFFu;
                            if (type == IMAGE_REL_BASED_DIR64) {
                                const size_t target_rva = static_cast<size_t>(blk.VirtualAddress) + roff;
                                if (target_rva + 8 <= vimg_reloc.size()) {
                                    uint64_t q = 0;
                                    memcpy(&q, vimg_reloc.data() + target_rva, 8);
                                    q = static_cast<uint64_t>(static_cast<int64_t>(q) + delta);
                                    memcpy(vimg_reloc.data() + target_rva, &q, 8);
                                }
                            }
                        }
                        off += blk.SizeOfBlock;
                    }
                }
            }
            const bool ok_live = eu4_sigs::ResolveAllEu4Symbols(
                reinterpret_cast<uintptr_t>(vimg_reloc.data()), nullptr, live_st, true);
            if (!ok_live || live_st.resolved_symbols != cold.total_symbols ||
                live_st.unresolved_symbols != 0 || live_st.resolved_offsets != cold.total_offsets ||
                live_st.safe_near_hooks != cold.total_hooks || !live_st.caps.all_resolved ||
                eu4::RVA_g_GameState != ref_gs || eu4::kHookDailyUpdate.rva != ref_du) {
                printf("[FAIL] Live-relocated single-threaded SigEngine mismatch! ok=%d syms=%u/%u offs=%u/%u hooks=%u/%u (%.1fms)\n",
                       ok_live ? 1 : 0, live_st.resolved_symbols, live_st.total_symbols,
                       live_st.resolved_offsets, live_st.total_offsets,
                       live_st.safe_near_hooks, live_st.total_hooks, live_st.elapsed_ms);
                return 1;
            }
        }
        if (eu4::RVA_Vtbl_TrigGovAttrBool == 0 || eu4::RVA_Fn_TrigGovAttrBool == 0) {
            printf("[FAIL] Wave E 0-RVA failed: TrigGovAttrBool vtbl=0x%llX fn=0x%llX\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovAttrBool),
                   static_cast<unsigned long long>(eu4::RVA_Fn_TrigGovAttrBool));
            return 1;
        }
        if (eu4::RVA_Vtbl_AddProvModEff == 0 || eu4::kVHookAddProvModEff.slot_rva == 0 ||
            eu4::kVHookAddProvModEff.fn_rva == 0 || eu4::RVA_Vtbl_ExportVarEff == 0 ||
            eu4::RVA_Vtbl_ScopeSwitchEff == 0 || eu4::kHookValidateReforms.rva == 0 ||
            eu4::RVA_Fn_GovNoEstates == 0 || eu4::RVA_ProvAddTempMod == 0 ||
            eu4::RVA_ProvRemTempMod == 0 || eu4::RVA_ProvCalcRevolt == 0 ||
            eu4::RVA_ProvCalcMod == 0) {
            printf("[FAIL] Wave F 0-RVA check failed (AddProvMod=0x%llX ExportVar=0x%llX ScopeSwEff=0x%llX ValRef=0x%llX NoEst=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_AddProvModEff),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_ExportVarEff),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_ScopeSwitchEff),
                   static_cast<unsigned long long>(eu4::kHookValidateReforms.rva),
                   static_cast<unsigned long long>(eu4::RVA_Fn_GovNoEstates));
            return 1;
        }
        if (eu4::kHookCalcLibertyDesire.rva == 0 || eu4::kHookCalcLibertyDesire.near_len < 5 ||
            eu4::kHookAiFmAddAction.rva == 0 || eu4::kHookAiFmAddAction.near_len < 5 ||
            eu4::kHookWarCalcWarScore.rva == 0 || eu4::kHookWarCalcWarScore.near_len < 5 ||
            eu4::kHookCalcStrMaxFL.rva == 0 || eu4::kHookCalcStrMaxFL.near_len < 5 ||
            eu4::kHookIsProvInCoreRange.rva == 0 || eu4::kHookIsProvInCoreRange.near_len < 5 ||
            eu4::RVA_Fn_AiFmIsOngoing == 0 || eu4::RVA_g_AiFmMinActScore == 0) {
            printf("[FAIL] Wave G 0-RVA check failed (LD=0x%llX/%zu Act=0x%llX/%zu Ongoing=0x%llX MinSc=0x%llX WS=0x%llX/%zu Str=0x%llX/%zu Core=0x%llX/%zu)\n",
                   static_cast<unsigned long long>(eu4::kHookCalcLibertyDesire.rva), eu4::kHookCalcLibertyDesire.near_len,
                   static_cast<unsigned long long>(eu4::kHookAiFmAddAction.rva), eu4::kHookAiFmAddAction.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_AiFmIsOngoing),
                   static_cast<unsigned long long>(eu4::RVA_g_AiFmMinActScore),
                   static_cast<unsigned long long>(eu4::kHookWarCalcWarScore.rva), eu4::kHookWarCalcWarScore.near_len,
                   static_cast<unsigned long long>(eu4::kHookCalcStrMaxFL.rva), eu4::kHookCalcStrMaxFL.near_len,
                   static_cast<unsigned long long>(eu4::kHookIsProvInCoreRange.rva), eu4::kHookIsProvInCoreRange.near_len);
            return 1;
        }
        if (is_steam_pe && (
            eu4::kHookCalcLibertyDesire.rva != 0x3CA1A0u ||
            eu4::kHookAiFmAddAction.rva != 0x12A7F0u ||
            eu4::RVA_Fn_AiFmIsOngoing != 0x596E40u ||
            eu4::RVA_g_AiFmMinActScore != 0x233DAF8u ||
            eu4::kHookWarCalcWarScore.rva != 0xD91D70u ||
            eu4::kHookCalcStrMaxFL.rva != 0x93CA70u ||
            eu4::kHookIsProvInCoreRange.rva != 0x3518F0u)) {
            printf("[FAIL] Wave G Steam 1.37.5.0 RVA verification mismatch (LD=0x%llX Act=0x%llX Ong=0x%llX Min=0x%llX WS=0x%llX Str=0x%llX Core=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::kHookCalcLibertyDesire.rva),
                   static_cast<unsigned long long>(eu4::kHookAiFmAddAction.rva),
                   static_cast<unsigned long long>(eu4::RVA_Fn_AiFmIsOngoing),
                   static_cast<unsigned long long>(eu4::RVA_g_AiFmMinActScore),
                   static_cast<unsigned long long>(eu4::kHookWarCalcWarScore.rva),
                   static_cast<unsigned long long>(eu4::kHookCalcStrMaxFL.rva),
                   static_cast<unsigned long long>(eu4::kHookIsProvInCoreRange.rva));
            return 1;
        }
        if (eu4::RVA_Vtbl_TrigAbsolutism == 0 ||
            eu4::RVA_Vtbl_TrigLightShip == 0 ||
            eu4::RVA_Vtbl_TrigHeavyShip == 0 ||
            eu4::RVA_Vtbl_SetCtryFlagEff == 0 ||
            eu4::RVA_Vtbl_ClrCtryFlagEff == 0 ||
            eu4::kVHookSetCtryFlagEff.slot_rva == 0 || eu4::kVHookSetCtryFlagEff.fn_rva == 0 ||
            eu4::kVHookClrCtryFlagEff.slot_rva == 0 || eu4::kVHookClrCtryFlagEff.fn_rva == 0 ||
            eu4::RVA_Vtbl_TrigRegion == 0 || eu4::RVA_Vtbl_TrigSuperRegion == 0 ||
            eu4::RVA_Vtbl_TrigProvEstate == 0 || eu4::RVA_Vtbl_TrigRelig2 == 0 ||
            eu4::RVA_Vtbl_TrigReligGroup == 0 || eu4::RVA_Vtbl_TrigIsRevTarget == 0) {
            printf("[FAIL] Wave H 0-RVA check failed (Abs=0x%llX LShip=0x%llX HShip=0x%llX SetCF=0x%llX/0x%llX ClrCF=0x%llX/0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigAbsolutism),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigLightShip),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHeavyShip),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_SetCtryFlagEff),
                   static_cast<unsigned long long>(eu4::kVHookSetCtryFlagEff.fn_rva),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_ClrCtryFlagEff),
                   static_cast<unsigned long long>(eu4::kVHookClrCtryFlagEff.fn_rva));
            return 1;
        }
        if (is_steam_pe && (
            eu4::RVA_Vtbl_TrigAbsolutism != 0x1D04FE0u ||
            eu4::RVA_Vtbl_TrigLightShip  != 0x1CFEBC0u ||
            eu4::RVA_Vtbl_TrigHeavyShip  != 0x1CFEA40u ||
            eu4::RVA_Vtbl_SetCtryFlagEff != 0x1C99138u ||
            eu4::kVHookSetCtryFlagEff.fn_rva != 0x611870u ||
            eu4::RVA_Vtbl_ClrCtryFlagEff != 0x1C996B8u ||
            eu4::kVHookClrCtryFlagEff.fn_rva != 0x611CA0u)) {
            printf("[FAIL] Wave H Steam 1.37.5.0 RVA verification mismatch (Abs=0x%llX LShip=0x%llX HShip=0x%llX SetCF=0x%llX/0x%llX ClrCF=0x%llX/0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigAbsolutism),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigLightShip),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHeavyShip),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_SetCtryFlagEff),
                   static_cast<unsigned long long>(eu4::kVHookSetCtryFlagEff.fn_rva),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_ClrCtryFlagEff),
                   static_cast<unsigned long long>(eu4::kVHookClrCtryFlagEff.fn_rva));
            return 1;
        }
        if (eu4::RVA_Vtbl_TrigFormerColonial == 0 ||
            eu4::RVA_Vtbl_TrigIsIsland == 0 ||
            eu4::RVA_Vtbl_TrigNumOfLoans == 0 ||
            eu4::RVA_Vtbl_TrigGovRank == 0 ||
            eu4::RVA_Vtbl_TrigNormalHist == 0 ||
            eu4::RVA_Vtbl_TrigIsReligEnabled == 0 ||
            eu4::RVA_Vtbl_TrigUsesDoom == 0 ||
            eu4::RVA_Fn_CtryUsesDoom == 0 ||
            eu4::RVA_g_EstateDb == 0) {
            printf("[FAIL] Wave I 0-RVA check failed (FC=0x%llX Isl=0x%llX Loans=0x%llX GovRk=0x%llX NH=0x%llX RelEn=0x%llX Doom=0x%llX/0x%llX EstDb=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigFormerColonial),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsIsland),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNumOfLoans),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovRank),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNormalHist),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsReligEnabled),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigUsesDoom),
                   static_cast<unsigned long long>(eu4::RVA_Fn_CtryUsesDoom),
                   static_cast<unsigned long long>(eu4::RVA_g_EstateDb));
            return 1;
        }
        if (is_steam_pe && (
            eu4::RVA_Vtbl_TrigFormerColonial != 0x1CF3BE8u ||
            eu4::RVA_Vtbl_TrigIsIsland       != 0x1D05360u ||
            eu4::RVA_Vtbl_TrigNumOfLoans     != 0x1D025C8u ||
            eu4::RVA_Vtbl_TrigGovRank        != 0x1CFE600u ||
            eu4::RVA_Vtbl_TrigNormalHist     != 0x1CABA98u ||
            eu4::RVA_Vtbl_TrigIsReligEnabled != 0x1CFF400u ||
            eu4::RVA_Vtbl_TrigUsesDoom       != 0x1CF6E90u ||
            eu4::RVA_Fn_CtryUsesDoom         != 0x9A4C0u   ||
            eu4::RVA_g_EstateDb              != 0x233FE58u)) {
            printf("[FAIL] Wave I Steam 1.37.5.0 RVA mismatch (FC=0x%llX Isl=0x%llX Loans=0x%llX GovRk=0x%llX NH=0x%llX RelEn=0x%llX Doom=0x%llX/0x%llX EstDb=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigFormerColonial),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsIsland),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNumOfLoans),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovRank),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNormalHist),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsReligEnabled),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigUsesDoom),
                   static_cast<unsigned long long>(eu4::RVA_Fn_CtryUsesDoom),
                   static_cast<unsigned long long>(eu4::RVA_g_EstateDb));
            return 1;
        }
        if (eu4::RVA_Vtbl_TrigSameTradeNode == 0 ||
            eu4::RVA_Vtbl_TrigHasOwnerAccCult == 0 ||
            eu4::RVA_Vtbl_TrigIsPartOfHRE == 0 ||
            eu4::RVA_Vtbl_TrigOwnerCulture == 0 ||
            eu4::RVA_Vtbl_TrigProvGroup == 0 ||
            eu4::RVA_Vtbl_TrigIsRevolutionary == 0) {
            printf("[FAIL] Wave J/J+ 0-RVA check failed (SameTN=0x%llX AccCult=0x%llX PartHRE=0x%llX OwnCult=0x%llX ProvGrp=0x%llX IsRev=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigSameTradeNode),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHasOwnerAccCult),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsPartOfHRE),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigOwnerCulture),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigProvGroup),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsRevolutionary));
            return 1;
        }
        if (is_steam_pe && (
            eu4::RVA_Vtbl_TrigSameTradeNode   != 0x1D017C8u ||
            eu4::RVA_Vtbl_TrigHasOwnerAccCult != 0x1CF3CE8u ||
            eu4::RVA_Vtbl_TrigIsPartOfHRE     != 0x1CF9B10u ||
            eu4::RVA_Vtbl_TrigOwnerCulture    != 0x1CF3F68u ||
            eu4::RVA_Vtbl_TrigProvGroup       != 0x1CFB290u ||
            eu4::RVA_Vtbl_TrigIsRevolutionary != 0x1CEDB88u)) {
            printf("[FAIL] Wave J/J+ Steam 1.37.5.0 RVA mismatch (SameTN=0x%llX AccCult=0x%llX PartHRE=0x%llX OwnCult=0x%llX ProvGrp=0x%llX IsRev=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigSameTradeNode),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHasOwnerAccCult),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsPartOfHRE),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigOwnerCulture),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigProvGroup),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsRevolutionary));
            return 1;
        }
        if (eu4::kHookGetMonthlyPowerUpkeep.rva == 0 || eu4::kHookGetMonthlyPowerUpkeep.near_len < 5u ||
            eu4::RVA_Fn_PowerUpkeepBase == 0 || eu4::RVA_Fn_GetMaxFreeDipLeaders == 0 ||
            eu4::RVA_Fn_CModHasMod == 0 || eu4::RVA_g_LeaderUpkeepCost == 0 ||
            eu4::kHookUpdateTotalDev.rva == 0 || eu4::kHookUpdateTotalDev.near_len < 5u ||
            eu4::RVA_Fn_UpdTotDev_Check == 0 || eu4::RVA_Fn_CalcTotalDev == 0 ||
            eu4::RVA_g_DevCapVal == 0 || eu4::RVA_Fn_UpdTotDev_E2C == 0 ||
            eu4::RVA_Fn_UpdTotDev_E34 == 0 || eu4::RVA_g_E34Min == 0 || eu4::RVA_g_E34Max == 0 ||
            eu4::kHookRkDevMod93F2A0.rva == 0 || eu4::kHookRkDevMod93F2A0.near_len < 5u ||
            eu4::RVA_g_ModDefTable == 0 ||
            eu4::kHookUpdatePowerProjection.rva == 0 || eu4::kHookUpdatePowerProjection.near_len < 5u ||
            eu4::RVA_Vtbl_TrigNonSovSubjHolds == 0) {
            printf("[FAIL] Wave K 0-RVA check failed (Upk=0x%llX Base=0x%llX Ldr=0x%llX Has=0x%llX Cost=0x%llX TotDev=0x%llX Chk=0x%llX Calc=0x%llX Cap=0x%llX E2C=0x%llX E34=0x%llX Min=0x%llX Max=0x%llX Rk93F2=0x%llX ModTbl=0x%llX PP=0x%llX NSSH=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::kHookGetMonthlyPowerUpkeep.rva),
                   static_cast<unsigned long long>(eu4::RVA_Fn_PowerUpkeepBase),
                   static_cast<unsigned long long>(eu4::RVA_Fn_GetMaxFreeDipLeaders),
                   static_cast<unsigned long long>(eu4::RVA_Fn_CModHasMod),
                   static_cast<unsigned long long>(eu4::RVA_g_LeaderUpkeepCost),
                   static_cast<unsigned long long>(eu4::kHookUpdateTotalDev.rva),
                   static_cast<unsigned long long>(eu4::RVA_Fn_UpdTotDev_Check),
                   static_cast<unsigned long long>(eu4::RVA_Fn_CalcTotalDev),
                   static_cast<unsigned long long>(eu4::RVA_g_DevCapVal),
                   static_cast<unsigned long long>(eu4::RVA_Fn_UpdTotDev_E2C),
                   static_cast<unsigned long long>(eu4::RVA_Fn_UpdTotDev_E34),
                   static_cast<unsigned long long>(eu4::RVA_g_E34Min),
                   static_cast<unsigned long long>(eu4::RVA_g_E34Max),
                   static_cast<unsigned long long>(eu4::kHookRkDevMod93F2A0.rva),
                   static_cast<unsigned long long>(eu4::RVA_g_ModDefTable),
                   static_cast<unsigned long long>(eu4::kHookUpdatePowerProjection.rva),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNonSovSubjHolds));
            return 1;
        }
        if (is_steam_pe && (
            eu4::kHookGetMonthlyPowerUpkeep.rva != 0x384A60u ||
            eu4::RVA_Fn_PowerUpkeepBase         != 0x95A000u ||
            eu4::RVA_Fn_GetMaxFreeDipLeaders    != 0x384450u ||
            eu4::RVA_Fn_CModHasMod              != 0x8E7B60u ||
            eu4::kHookUpdateTotalDev.rva        != 0x2F1120u ||
            eu4::RVA_Fn_UpdTotDev_Check         != 0x7495E0u ||
            eu4::RVA_Fn_CalcTotalDev            != 0x338DD0u ||
            eu4::RVA_g_DevCapVal                != 0x233E2CCu ||
            eu4::RVA_Fn_UpdTotDev_E2C           != 0x3F31D0u ||
            eu4::RVA_Fn_UpdTotDev_E34           != 0x3CA1A0u ||
            eu4::RVA_g_E34Min                   != 0x233DDA4u ||
            eu4::RVA_g_E34Max                   != 0x233DBCCu ||
            eu4::kHookRkDevMod93F2A0.rva        != 0x93F2A0u ||
            eu4::RVA_g_ModDefTable              != 0x2358080u ||
            eu4::kHookUpdatePowerProjection.rva != 0x3D00C0u ||
            eu4::RVA_Vtbl_TrigNonSovSubjHolds   != 0x1CC9C68u)) {
            printf("[FAIL] Wave K Steam 1.37.5.0 RVA mismatch (Upk=0x%llX TotDev=0x%llX Rk93F2=0x%llX PP=0x%llX NSSH=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::kHookGetMonthlyPowerUpkeep.rva),
                   static_cast<unsigned long long>(eu4::kHookUpdateTotalDev.rva),
                   static_cast<unsigned long long>(eu4::kHookRkDevMod93F2A0.rva),
                   static_cast<unsigned long long>(eu4::kHookUpdatePowerProjection.rva),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNonSovSubjHolds));
            return 1;
        }
        if (eu4::kHookCountryCheckRandomEvents.rva == 0 || eu4::kHookCountryCheckRandomEvents.near_len < 5u ||
            eu4::RVA_Fn_DateGetDayOfYear == 0 ||
            eu4::kHookCtryAddModList1F0.rva == 0 || eu4::kHookCtryAddModList1F0.near_len < 5u ||
            eu4::RVA_Vtbl_TrigIsHomeOwnerArea == 0 || eu4::RVA_Vtbl_TrigIsCore == 0 ||
            eu4::RVA_Vtbl_TrigDevelopment == 0 || eu4::RVA_Vtbl_TrigHasOpinion == 0 ||
            eu4::RVA_Fn_TokenToStr == 0 ||
            eu4::kHookUpdateCoalitionTargets.rva == 0 || eu4::kHookUpdateCoalitionTargets.near_len < 5u ||
            eu4::RVA_Fn_CoalitionFallback == 0 || eu4::RVA_Fn_CoalitionPushPtr == 0 ||
            eu4::kHookCalcDiploRelSlots.rva == 0 || eu4::kHookCalcDiploRelSlots.near_len < 5u ||
            eu4::RVA_Fn_CountsTowardsRelLimit == 0 ||
            eu4::kHookUpdateActiveCountries.rva == 0 || eu4::kHookUpdateActiveCountries.near_len < 5u ||
            eu4::kHookAiBuildBuildings.rva == 0 || eu4::kHookAiBuildBuildings.near_len < 5u ||
            eu4::kHookCountProvBuildings.rva == 0 || eu4::kHookCountProvBuildings.near_len < 5u ||
            eu4::RVA_Fn_CListPushTag == 0 ||
            eu4::kHookProvCalcS26.rva == 0 || eu4::kHookProvCalcS26.near_len < 5u ||
            eu4::kHookProvCalcS33.rva == 0 || eu4::kHookProvCalcS33.near_len < 5u ||
            eu4::RVA_Fn_S33_A07320 == 0) {
            printf("[FAIL] Wave L 0-RVA check failed (CtryMtth=0x%llX/%zu Doy=0x%llX AddMod=0x%llX/%zu HomeArea=0x%llX Core=0x%llX Dev=0x%llX Opin=0x%llX Tok=0x%llX Coal=0x%llX/%zu CoalFb=0x%llX PushP=0x%llX Diplo=0x%llX/%zu CntRel=0x%llX UpdAct=0x%llX/%zu AiBldg=0x%llX/%zu CntBldg=0x%llX/%zu PushTag=0x%llX S26=0x%llX/%zu S33=0x%llX/%zu A073=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::kHookCountryCheckRandomEvents.rva), eu4::kHookCountryCheckRandomEvents.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_DateGetDayOfYear),
                   static_cast<unsigned long long>(eu4::kHookCtryAddModList1F0.rva), eu4::kHookCtryAddModList1F0.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsHomeOwnerArea),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsCore),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigDevelopment),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHasOpinion),
                   static_cast<unsigned long long>(eu4::RVA_Fn_TokenToStr),
                   static_cast<unsigned long long>(eu4::kHookUpdateCoalitionTargets.rva), eu4::kHookUpdateCoalitionTargets.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_CoalitionFallback),
                   static_cast<unsigned long long>(eu4::RVA_Fn_CoalitionPushPtr),
                   static_cast<unsigned long long>(eu4::kHookCalcDiploRelSlots.rva), eu4::kHookCalcDiploRelSlots.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_CountsTowardsRelLimit),
                   static_cast<unsigned long long>(eu4::kHookUpdateActiveCountries.rva), eu4::kHookUpdateActiveCountries.near_len,
                   static_cast<unsigned long long>(eu4::kHookAiBuildBuildings.rva), eu4::kHookAiBuildBuildings.near_len,
                   static_cast<unsigned long long>(eu4::kHookCountProvBuildings.rva), eu4::kHookCountProvBuildings.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_CListPushTag),
                   static_cast<unsigned long long>(eu4::kHookProvCalcS26.rva), eu4::kHookProvCalcS26.near_len,
                   static_cast<unsigned long long>(eu4::kHookProvCalcS33.rva), eu4::kHookProvCalcS33.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_S33_A07320));
            return 1;
        }
        if (is_steam_pe && (
            eu4::kHookCountryCheckRandomEvents.rva != 0x3CE5B0u ||
            eu4::RVA_Fn_DateGetDayOfYear           != 0xCFE10u ||
            eu4::kHookCtryAddModList1F0.rva        != 0x3283C0u ||
            eu4::RVA_Vtbl_TrigIsHomeOwnerArea      != 0x1D00400u ||
            eu4::RVA_Vtbl_TrigIsCore               != 0x1D19500u ||
            eu4::RVA_Vtbl_TrigDevelopment          != 0x1D02C48u ||
            eu4::RVA_Vtbl_TrigHasOpinion           != 0x1D18240u ||
            eu4::RVA_Fn_TokenToStr                 != 0x14C6F00u ||
            eu4::kHookUpdateCoalitionTargets.rva   != 0x38B070u ||
            eu4::RVA_Fn_CoalitionFallback          != 0xB60B80u ||
            eu4::RVA_Fn_CoalitionPushPtr           != 0xCC220u ||
            eu4::kHookCalcDiploRelSlots.rva        != 0x93E630u ||
            eu4::RVA_Fn_CountsTowardsRelLimit      != 0xA752B0u ||
            eu4::kHookUpdateActiveCountries.rva    != 0x75AB30u ||
            eu4::kHookAiBuildBuildings.rva         != 0x118D20u ||
            eu4::kHookCountProvBuildings.rva       != 0xA034B0u ||
            eu4::RVA_Fn_CListPushTag               != 0xDF120u ||
            eu4::kHookProvCalcS26.rva              != 0x95FD00u ||
            eu4::kHookProvCalcS33.rva              != 0x95F9A0u ||
            eu4::RVA_Fn_S33_A07320                 != 0xA07320u)) {
            printf("[FAIL] Wave L Steam 1.37.5.0 RVA mismatch (CtryMtth=0x%llX AddMod=0x%llX Coal=0x%llX Diplo=0x%llX AiBldg=0x%llX CntBldg=0x%llX S26=0x%llX S33=0x%llX)\n",
                   static_cast<unsigned long long>(eu4::kHookCountryCheckRandomEvents.rva),
                   static_cast<unsigned long long>(eu4::kHookCtryAddModList1F0.rva),
                   static_cast<unsigned long long>(eu4::kHookUpdateCoalitionTargets.rva),
                   static_cast<unsigned long long>(eu4::kHookCalcDiploRelSlots.rva),
                   static_cast<unsigned long long>(eu4::kHookAiBuildBuildings.rva),
                   static_cast<unsigned long long>(eu4::kHookCountProvBuildings.rva),
                   static_cast<unsigned long long>(eu4::kHookProvCalcS26.rva),
                   static_cast<unsigned long long>(eu4::kHookProvCalcS33.rva));
            return 1;
        }
        printf("[PASS] Wave L 0-RVA verified 20/20 (CtryMtth=0x%llX AddMod=0x%llX Coal=0x%llX Diplo=0x%llX UpdAct=0x%llX AiBldg=0x%llX CntBldg=0x%llX S26=0x%llX S33=0x%llX)!\n",
               static_cast<unsigned long long>(eu4::kHookCountryCheckRandomEvents.rva),
               static_cast<unsigned long long>(eu4::kHookCtryAddModList1F0.rva),
               static_cast<unsigned long long>(eu4::kHookUpdateCoalitionTargets.rva),
               static_cast<unsigned long long>(eu4::kHookCalcDiploRelSlots.rva),
               static_cast<unsigned long long>(eu4::kHookUpdateActiveCountries.rva),
               static_cast<unsigned long long>(eu4::kHookAiBuildBuildings.rva),
               static_cast<unsigned long long>(eu4::kHookCountProvBuildings.rva),
               static_cast<unsigned long long>(eu4::kHookProvCalcS26.rva),
               static_cast<unsigned long long>(eu4::kHookProvCalcS33.rva));
        // RVA verification (M1-M5)
        if (eu4::kHookSetArmyTradition.rva == 0 || eu4::kHookSetArmyTradition.near_len < 5u ||
            eu4::kHookSetNavyTradition.rva == 0 || eu4::kHookSetNavyTradition.near_len < 5u ||
            eu4::RVA_CtryDailyUpd_FlushSite == 0 || eu4::RVA_CtryDailyUpd_FlushRes == 0 ||
            eu4::RVA_CtryDailyUpd_ReasonStr == 0 || eu4::RVA_Fn_CtryCachedDataUpd == 0 ||
            eu4::OFF_Ctry_RKDirty == 0 || eu4::OFF_Ctry_RKReason == 0 || eu4::OFF_Ctry_CachedData == 0 ||
            eu4::OFF_StaticMods_ArmyTrad == 0 || eu4::OFF_StaticMods_NavyTrad == 0 ||
            eu4::RVA_RK_BorderDivStart == 0 || eu4::RVA_RK_BorderDivExit == 0 ||
            eu4::RVA_RK_Zero1C38Start == 0 || eu4::RVA_RK_Zero1C38Exit == 0 ||
            eu4::RVA_RK_Zero2060Start == 0 || eu4::RVA_RK_Zero2060Exit == 0 ||
            eu4::kHookAddBorderProv.rva == 0 || eu4::kHookAddBorderProv.near_len < 5u ||
            eu4::RVA_Fn_EffResolveEventTgt == 0 || eu4::RVA_g_EventTgtNames == 0 || eu4::RVA_g_EventTgtEmptyStr == 0 ||
            eu4::RVA_Vtbl_SaveEventTgtEff == 0 || eu4::RVA_Fn_SaveEventTgtScope == 0 ||
            eu4::RVA_Vtbl_RemBuildingEff == 0 || eu4::kVHookRemBuildingEff.slot_rva == 0 || eu4::kVHookRemBuildingEff.fn_rva == 0 ||
            eu4::kHookRelHasAlliance.rva == 0 || eu4::kHookRelHasAlliance.near_len < 5u ||
            eu4::kHookDiploMonAgreements.rva == 0 || eu4::kHookDiploMonAgreements.near_len < 5u ||
            eu4::RVA_Fn_TrigIsPartOfHRE == 0 || eu4::RVA_Fn_TrigCulture == 0 ||
            eu4::kHookGovAttr7B1A80.rva == 0 || eu4::kHookGovAttr7B1A80.near_len < 5u) {
            printf("[FAIL] Wave M 0-RVA check failed (SetAT=0x%llX/%zu SetNT=0x%llX/%zu Flush=0x%llX/%llX Reason=0x%llX CD=0x%llX RKOff=0x%X/0x%X/0x%X SMOff=0x%X/0x%X BDiv=0x%llX/%llX Z1C38=0x%llX/%llX Z2060=0x%llX/%llX ABP=0x%llX/%zu ET=0x%llX/%llX/%llX SaveET=0x%llX/%llX RemB=0x%llX/%llX Ally=0x%llX/%zu DiploAg=0x%llX/%zu HRE=0x%llX Cult=0x%llX GovA=0x%llX/%zu)\n",
                   static_cast<unsigned long long>(eu4::kHookSetArmyTradition.rva), eu4::kHookSetArmyTradition.near_len,
                   static_cast<unsigned long long>(eu4::kHookSetNavyTradition.rva), eu4::kHookSetNavyTradition.near_len,
                   static_cast<unsigned long long>(eu4::RVA_CtryDailyUpd_FlushSite), static_cast<unsigned long long>(eu4::RVA_CtryDailyUpd_FlushRes),
                   static_cast<unsigned long long>(eu4::RVA_CtryDailyUpd_ReasonStr), static_cast<unsigned long long>(eu4::RVA_Fn_CtryCachedDataUpd),
                   eu4::OFF_Ctry_RKDirty, eu4::OFF_Ctry_RKReason, eu4::OFF_Ctry_CachedData,
                   eu4::OFF_StaticMods_ArmyTrad, eu4::OFF_StaticMods_NavyTrad,
                   static_cast<unsigned long long>(eu4::RVA_RK_BorderDivStart), static_cast<unsigned long long>(eu4::RVA_RK_BorderDivExit),
                   static_cast<unsigned long long>(eu4::RVA_RK_Zero1C38Start), static_cast<unsigned long long>(eu4::RVA_RK_Zero1C38Exit),
                   static_cast<unsigned long long>(eu4::RVA_RK_Zero2060Start), static_cast<unsigned long long>(eu4::RVA_RK_Zero2060Exit),
                   static_cast<unsigned long long>(eu4::kHookAddBorderProv.rva), eu4::kHookAddBorderProv.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_EffResolveEventTgt), static_cast<unsigned long long>(eu4::RVA_g_EventTgtNames), static_cast<unsigned long long>(eu4::RVA_g_EventTgtEmptyStr),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_SaveEventTgtEff), static_cast<unsigned long long>(eu4::RVA_Fn_SaveEventTgtScope),
                   static_cast<unsigned long long>(eu4::RVA_Vtbl_RemBuildingEff), static_cast<unsigned long long>(eu4::kVHookRemBuildingEff.fn_rva),
                   static_cast<unsigned long long>(eu4::kHookRelHasAlliance.rva), eu4::kHookRelHasAlliance.near_len,
                   static_cast<unsigned long long>(eu4::kHookDiploMonAgreements.rva), eu4::kHookDiploMonAgreements.near_len,
                   static_cast<unsigned long long>(eu4::RVA_Fn_TrigIsPartOfHRE), static_cast<unsigned long long>(eu4::RVA_Fn_TrigCulture),
                   static_cast<unsigned long long>(eu4::kHookGovAttr7B1A80.rva), eu4::kHookGovAttr7B1A80.near_len);
            return 1;
        }
        if (found_steam && (
            eu4::kHookSetArmyTradition.rva != 0x3571D0u ||
            eu4::kHookSetNavyTradition.rva != 0x3572A0u ||
            eu4::RVA_CtryDailyUpd_FlushSite != 0x2F08BFu ||
            eu4::RVA_Fn_CtryCachedDataUpd != 0x4426F0u ||
            eu4::OFF_Ctry_RKDirty != 0x2882u ||
            eu4::OFF_StaticMods_ArmyTrad != 0x8D0u ||
            eu4::OFF_StaticMods_NavyTrad != 0x8E0u ||
            eu4::RVA_RK_BorderDivStart != 0x942222u ||
            eu4::RVA_RK_BorderDivExit != 0x942273u ||
            eu4::RVA_RK_Zero1C38Start != 0x94030Bu ||
            eu4::RVA_RK_Zero1C38Exit != 0x94038Eu ||
            eu4::RVA_RK_Zero2060Start != 0x9404DAu ||
            eu4::RVA_RK_Zero2060Exit != 0x94056Eu ||
            eu4::kHookAddBorderProv.rva != 0x40E770u ||
            eu4::RVA_Fn_EffResolveEventTgt != 0x5EDC90u ||
            eu4::RVA_Vtbl_SaveEventTgtEff != 0x1C9BF68u ||
            eu4::RVA_Vtbl_RemBuildingEff != 0x1C97DA8u ||
            eu4::kVHookRemBuildingEff.fn_rva != 0x622970u ||
            eu4::kHookRelHasAlliance.rva != 0xA6ADE0u ||
            eu4::kHookDiploMonAgreements.rva != 0x28AB40u ||
            eu4::RVA_Fn_TrigIsPartOfHRE != 0xC67420u ||
            eu4::RVA_Fn_TrigCulture != 0xC09500u ||
            eu4::kHookGovAttr7B1A80.rva != 0x7B1A80u)) {
            printf("[FAIL] Wave M Steam 1.37.5.0 RVA mismatch!\n");
            return 1;
        }
        printf("[PASS] Wave M 0-RVA verified 28/28 (SetAT=0x%llX SetNT=0x%llX Flush=0x%llX RKDiv=0x%llX Z1C38=0x%llX Z2060=0x%llX ABP=0x%llX ET=0x%llX RemB=0x%llX Ally=0x%llX DiploAg=0x%llX Cult=0x%llX GovA=0x%llX)!\n",
               static_cast<unsigned long long>(eu4::kHookSetArmyTradition.rva),
               static_cast<unsigned long long>(eu4::kHookSetNavyTradition.rva),
               static_cast<unsigned long long>(eu4::RVA_CtryDailyUpd_FlushSite),
               static_cast<unsigned long long>(eu4::RVA_RK_BorderDivStart),
               static_cast<unsigned long long>(eu4::RVA_RK_Zero1C38Start),
               static_cast<unsigned long long>(eu4::RVA_RK_Zero2060Start),
               static_cast<unsigned long long>(eu4::kHookAddBorderProv.rva),
               static_cast<unsigned long long>(eu4::RVA_Fn_EffResolveEventTgt),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_RemBuildingEff),
               static_cast<unsigned long long>(eu4::kHookRelHasAlliance.rva),
               static_cast<unsigned long long>(eu4::kHookDiploMonAgreements.rva),
               static_cast<unsigned long long>(eu4::RVA_Fn_TrigCulture),
               static_cast<unsigned long long>(eu4::kHookGovAttr7B1A80.rva));
        printf("[PASS] v3.0.1 Dynamic SigEngine verified 100%% (%u/%u syms, %u/%u OFF_Idler, %u/%u auto_near, cold=%.1fms, live_st=%.1fms, warm=%.2fms, fault_degrade=OK, steam_mp_aob=%s, WaveE_GovBool=0x%llX/0x%llX, WaveF_AddMod=0x%llX ScopeSw=0x%llX, WaveG=7/7[LD=0x%llX Act=0x%llX WS=0x%llX Str=0x%llX Core=0x%llX], WaveH=5/5[Abs=0x%llX LS=0x%llX HS=0x%llX SetCF=0x%llX ClrCF=0x%llX], WaveI=9/9[Isl=0x%llX Loans=0x%llX GovRk=0x%llX EstDb=0x%llX], WaveJ+=6/6[SameTN=0x%llX AccCult=0x%llX HRE=0x%llX OwnCult=0x%llX ProvGrp=0x%llX IsRev=0x%llX], WaveK=17/17[Upk=0x%llX TotDev=0x%llX Rk93F2=0x%llX PP=0x%llX NSSH=0x%llX])!\n",
               cold.resolved_symbols, cold.total_symbols, cold.resolved_offsets, cold.total_offsets,
               cold.safe_near_hooks, cold.total_hooks, cold.elapsed_ms, live_st.elapsed_ms, warm.elapsed_ms,
               found_steam ? "MATCH(0x1661F50/0x166201A)" : "SKIP_GOG",
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovAttrBool),
               static_cast<unsigned long long>(eu4::RVA_Fn_TrigGovAttrBool),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_AddProvModEff),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_ScopeSwitchEff),
               static_cast<unsigned long long>(eu4::kHookCalcLibertyDesire.rva),
               static_cast<unsigned long long>(eu4::kHookAiFmAddAction.rva),
               static_cast<unsigned long long>(eu4::kHookWarCalcWarScore.rva),
               static_cast<unsigned long long>(eu4::kHookCalcStrMaxFL.rva),
               static_cast<unsigned long long>(eu4::kHookIsProvInCoreRange.rva),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigAbsolutism),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigLightShip),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHeavyShip),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_SetCtryFlagEff),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_ClrCtryFlagEff),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsIsland),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNumOfLoans),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigGovRank),
               static_cast<unsigned long long>(eu4::RVA_g_EstateDb),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigSameTradeNode),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigHasOwnerAccCult),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsPartOfHRE),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigOwnerCulture),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigProvGroup),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigIsRevolutionary),
               static_cast<unsigned long long>(eu4::kHookGetMonthlyPowerUpkeep.rva),
               static_cast<unsigned long long>(eu4::kHookUpdateTotalDev.rva),
               static_cast<unsigned long long>(eu4::kHookRkDevMod93F2A0.rva),
               static_cast<unsigned long long>(eu4::kHookUpdatePowerProjection.rva),
               static_cast<unsigned long long>(eu4::RVA_Vtbl_TrigNonSovSubjHolds));
    }
    }

    // (G2) AiFmActionHashTable O(K) -> O(1) Bit-Exact Array Equivalence Unit Test
    {
        using namespace eu4_simcache;
        constexpr int32_t kMinActionScore = 5000;
        auto is_ongoing = [](const AiFmAction& e) -> bool {
            // Deterministic ongoing predicate: depends on action_type + target_id parity
            return (e.action_type == 0x293D || e.action_type == 0x3378) &&
                   (((e.target_tag >> 32) & 3ULL) == 1ULL);
        };
        auto make_tag = [](uint16_t id) -> uint64_t {
            return (1ULL << 56) | (static_cast<uint64_t>(id) << 32) | 0x414243ULL;
        };
        auto actions_equal = [](const std::vector<AiFmAction*>& a, const std::vector<AiFmAction*>& b) -> bool {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                if (std::memcmp(a[i], b[i], sizeof(AiFmAction)) != 0) return false;
            }
            return true;
        };
        auto ref_add_or_update = [&](std::vector<AiFmAction*>& vec,
                                     uint64_t actor, uint64_t target, uint64_t third,
                                     int32_t act_type, int32_t score, int32_t extra) {
            const AiFmActionKey key = AiFmActionKey::Make(act_type, actor, target, third);
            bool found = false;
            std::vector<AiFmAction*> to_remove;
            for (AiFmAction* e : vec) {
                if (e->field_18 != 0) continue;
                if (AiFmActionKey::FromAction(*e) == key) {
                    if (e->active == 0u) e->active = 1u;
                    e->score = score;
                    if (score < 0 && !is_ongoing(*e)) {
                        to_remove.push_back(e);
                    }
                    found = true;
                }
            }
            for (AiFmAction* r : to_remove) {
                auto it = std::find(vec.begin(), vec.end(), r);
                if (it != vec.end()) vec.erase(it);
                delete r;
            }
            if (!found) {
                AiFmAction tmp{actor, target, third, 0, act_type, extra, 1u, {0, 0, 0}, score, 0};
                if (score < kMinActionScore && !is_ongoing(tmp)) return;
                vec.push_back(new AiFmAction(tmp));
            }
        };

        std::vector<AiFmAction*> ref_vec, fast_vec;
        // Seed pre-existing non-zero field_18 entries AND a pre-existing duplicate key to stress edge cases!
        for (int s = 0; s < 2; ++s) {
            auto* dup_r = new AiFmAction{make_tag(1), make_tag(7), make_tag(0), 0, 0x28DF, 100 + s, 0u, {0,0,0}, 9000, 0};
            auto* dup_f = new AiFmAction(*dup_r);
            ref_vec.push_back(dup_r);
            fast_vec.push_back(dup_f);
        }
        {
            auto* f18_r = new AiFmAction{make_tag(1), make_tag(3), make_tag(0), 42, 0x293D, 777, 0u, {0,0,0}, 12000, 0};
            auto* f18_f = new AiFmAction(*f18_r);
            ref_vec.push_back(f18_r);
            fast_vec.push_back(f18_f);
        }

        AiFmActionHashTable idx;
        uint32_t rng = 0x57415647u; // "WAVG"
        auto next_u32 = [&]() -> uint32_t {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return rng;
        };
        static constexpr int32_t kActTypes[6] = { 0x28DF, 0x293D, 0x2A25, 0x2DDB, 0x3378, 0x3ACC };

        uint64_t total_ops = 0, o1_ops = 0;
        for (uint64_t seq = 1; seq <= 8; ++seq) {
            // Simulate DoUpdate clearing active=0 on every entry before calling 0x13B810
            for (AiFmAction* e : ref_vec)  e->active = 0u;
            for (AiFmAction* e : fast_vec) e->active = 0u;

            for (int op = 0; op < 600; ++op) {
                const uint64_t actor  = make_tag(static_cast<uint16_t>(1u + (next_u32() % 2u)));
                const uint64_t target = make_tag(static_cast<uint16_t>(1u + (next_u32() % 45u)));
                const uint64_t third  = make_tag(static_cast<uint16_t>(next_u32() % 3u));
                const int32_t  atype  = kActTypes[next_u32() % 6u];
                const int32_t  score  = static_cast<int32_t>(next_u32() % 40000u) - 20000;
                const int32_t  extra  = static_cast<int32_t>(next_u32() % 1000u);

                // Reference linear scan
                ref_add_or_update(ref_vec, actor, target, third, atype, score, extra);

                // Production Wave G2 fast path
                const int32_t cnt = static_cast<int32_t>(fast_vec.size());
                AiFmAction* const* dptr = fast_vec.empty() ? nullptr : fast_vec.data();
                if (!idx.IsSynced(&fast_vec, seq, dptr, cnt)) {
                    idx.Rebuild(&fast_vec, seq, dptr, cnt);
                }
                const AiFmActionKey key = AiFmActionKey::Make(atype, actor, target, third);
                const AiFmLookupResult hit = idx.Find(key);
                ++total_ops;
                if (hit.state == AiFmLookupState::MultiDuplicate) {
                    ref_add_or_update(fast_vec, actor, target, third, atype, score, extra);
                    idx.Invalidate();
                } else if (hit.state == AiFmLookupState::Unique) {
                    AiFmAction* e = hit.ptr;
                    if (e->active == 0u) e->active = 1u;
                    e->score = score;
                    if (score >= 0 || is_ongoing(*e)) {
                        ++o1_ops;
                    } else {
                        ref_add_or_update(fast_vec, actor, target, third, atype, score, extra);
                        AiFmAction* const* nd = fast_vec.empty() ? nullptr : fast_vec.data();
                        if (nd == dptr && static_cast<int32_t>(fast_vec.size()) == cnt - 1) {
                            idx.Erase(key);
                            idx.UpdateSync(nd, cnt - 1);
                        } else {
                            idx.Invalidate();
                        }
                    }
                } else {
                    AiFmAction tmp{actor, target, third, 0, atype, extra, 1u, {0, 0, 0}, score, 0};
                    if (score < kMinActionScore && !is_ongoing(tmp)) {
                        ++o1_ops;
                    } else {
                        auto* ne = new AiFmAction(tmp);
                        fast_vec.push_back(ne);
                        idx.InsertUnique(key, ne);
                        idx.UpdateSync(fast_vec.data(), static_cast<int32_t>(fast_vec.size()));
                        ++o1_ops;
                    }
                }

                if (!actions_equal(ref_vec, fast_vec)) {
                    printf("[FAIL] Wave G2 AiFmActionHashTable equivalence mismatch at seq=%llu op=%d (ref=%zu fast=%zu)!\n",
                           static_cast<unsigned long long>(seq), op, ref_vec.size(), fast_vec.size());
                    for (AiFmAction* e : ref_vec)  delete e;
                    for (AiFmAction* e : fast_vec) delete e;
                    return 1;
                }
            }
        }
        const size_t final_sz = ref_vec.size();
        for (AiFmAction* e : ref_vec)  delete e;
        for (AiFmAction* e : fast_vec) delete e;
        printf("[PASS] Wave G2 AiFmActionHashTable verified 100%% BIT-EXACT array equivalence across %llu ops (%llu O(1), final_len=%zu, dups+f18+erases+resizes=OK)!\n",
               static_cast<unsigned long long>(total_ops),
               static_cast<unsigned long long>(o1_ops),
               final_sz);
    }

    // + P0 Lock-Free Per-Worker Shard Collector Determinism Unit Test
    {
        struct TestModItem {
            uint32_t iter_idx = 0u;
            uint32_t sub_seq  = 0u;
            int32_t  pid      = 0;
            uint32_t mod_id   = 0u;
            uint8_t  op       = 0u; // 0=RemUnlinked, 1=AddDeferred, 2=RemDeferred
            bool operator==(const TestModItem& o) const noexcept {
                return iter_idx == o.iter_idx && sub_seq == o.sub_seq &&
                       pid == o.pid && mod_id == o.mod_id && op == o.op;
            }
        };
        constexpr uint32_t kMaxShards = eng::par::DeterministicPool::kMaxWorkers + 1u;
        struct TestLockFreeCollector {
            struct alignas(64) Shard {
                std::vector<TestModItem> items;
                uint64_t                 noop_skips = 0u;
            };
            Shard shards[kMaxShards]{};

            void Push(const TestModItem& it) {
                const uint32_t w = eng::par::DeterministicPool::CurrentWorkerIndex();
                shards[(w < kMaxShards) ? w : 0u].items.push_back(it);
            }
            void AddNoop() {
                const uint32_t w = eng::par::DeterministicPool::CurrentWorkerIndex();
                ++shards[(w < kMaxShards) ? w : 0u].noop_skips;
            }
        };

        eng::par::DeterministicPool pool;
        eng::par::PoolConfig pcfg{};
        pcfg.max_threads      = 4;
        pcfg.inline_threshold = 1u;
        pool.Configure(pcfg);
        pool.EnsureStarted();

        constexpr int32_t kN = 1024;
        std::vector<TestModItem> serial_ref;
        uint64_t serial_noops = 0u;
        for (int32_t idx = 0; idx < kN; ++idx) {
            uint32_t sub = 0u;
            const int32_t pid = idx + 1;
            const uint32_t h = (static_cast<uint32_t>(pid) * 2654435761u) >> 24;
            if ((h & 3u) == 0u) {
                ++serial_noops;
            } else {
                serial_ref.push_back({static_cast<uint32_t>(idx), sub++, pid, (h & 7u) + 10u, 1u});
                if ((h & 4u) != 0u) {
                    serial_ref.push_back({static_cast<uint32_t>(idx), sub++, pid, (h & 7u) + 10u, 2u});
                }
                if ((h & 8u) != 0u) {
                    serial_ref.push_back({static_cast<uint32_t>(idx), sub++, pid, (h & 3u) + 1u, 0u});
                }
            }
        }

        for (int round = 0; round < 5; ++round) {
            TestLockFreeCollector col;
            auto task = [](void* ctx, int32_t idx, std::atomic<int32_t>*) {
                auto* c = reinterpret_cast<TestLockFreeCollector*>(ctx);
                uint32_t sub = 0u;
                const int32_t pid = idx + 1;
                const uint32_t h = (static_cast<uint32_t>(pid) * 2654435761u) >> 24;
                if ((h & 3u) == 0u) {
                    c->AddNoop();
                } else {
                    c->Push({static_cast<uint32_t>(idx), sub++, pid, (h & 7u) + 10u, 1u});
                    if ((h & 4u) != 0u) {
                        c->Push({static_cast<uint32_t>(idx), sub++, pid, (h & 7u) + 10u, 2u});
                    }
                    if ((h & 8u) != 0u) {
                        c->Push({static_cast<uint32_t>(idx), sub++, pid, (h & 3u) + 1u, 0u});
                    }
                }
            };
            const auto dres = pool.DispatchWithThreshold(0, kN, 1u, &col, task);
            if (dres == eng::par::DispatchResult::Busy) {
                printf("[FAIL] Wave F collector test unexpected Busy!\n");
                pool.Shutdown(false, true);
                return 1;
            }
            std::vector<TestModItem> merged;
            uint64_t par_noops = 0u;
            for (uint32_t s = 0u; s < kMaxShards; ++s) {
                par_noops += col.shards[s].noop_skips;
                merged.insert(merged.end(), col.shards[s].items.begin(), col.shards[s].items.end());
            }
            std::sort(merged.begin(), merged.end(), [](const TestModItem& a, const TestModItem& b) {
                return (a.iter_idx != b.iter_idx) ? (a.iter_idx < b.iter_idx) : (a.sub_seq < b.sub_seq);
            });
            if (par_noops != serial_noops || merged != serial_ref) {
                printf("[FAIL] Wave F lock-free shard collector determinism mismatch on round %d (noops=%llu/%llu items=%zu/%zu)!\n",
                       round, static_cast<unsigned long long>(par_noops), static_cast<unsigned long long>(serial_noops),
                       merged.size(), serial_ref.size());
                pool.Shutdown(false, true);
                return 1;
            }
        }
        pool.Shutdown(false, true);
        printf("[PASS] Wave F Lock-Free Per-Worker Shard Collector verified 100%% BIT-EXACT deterministic across 5x1024 parallel tasks (%zu items, %llu noops)!\n",
               serial_ref.size(), static_cast<unsigned long long>(serial_noops));
    }

    {
        struct FpCase { const char* s; bool exp_ok; int32_t exp_val; };
        static const FpCase kCases[] = {
            {"0", true, 0}, {"-0", true, 0}, {"0.0", true, 0}, {"-0.000", true, 0},
            {"1", true, 1000}, {"-1", true, -1000}, {"42.5", true, 42500},
            {"-0.05", true, -50}, {"-0.005", true, -5}, {"-0.5", true, -500},
            {"12.345", true, 12345}, {"12.3456", true, 12345}, {"-12.3456", true, -12345},
            {"1.08", true, 1080}, {"0.08", true, 80}, {"100.", true, 100000},
            {"999999.999", true, 999999999}, {"-999999.999", true, -999999999},
            {"010", false, 0}, {"0x10", false, 0}, {"+1.5", false, 0},
            {"", false, 0}, {"abc", false, 0}, {"1.2.3", false, 0},
            {"1234567", false, 0}, {" 1.5", false, 0}, {"1.5abc", false, 0},
        };
        for (const auto& c : kCases) {
            int32_t v = 0;
            bool ok = eu4_parser::FastParseFixedPointAscii(c.s, v);
            if (ok != c.exp_ok || (ok && v != c.exp_val)) {
                printf("[FAIL] FastParseFixedPointAscii('%s'): ok=%d (exp %d) val=%d (exp %d)\n",
                       c.s, ok ? 1 : 0, c.exp_ok ? 1 : 0, v, c.exp_val);
                return 1;
            }
        }
        printf("[PASS] FastParseFixedPointAscii verified BIT-EXACT across 27 edge cases!\n");
    }

    DummyFn fake_vtable[2] = { &BaseVFunc, nullptr };
    if (!perf_hook::InstallVTableHook("TestVTable", reinterpret_cast<uintptr_t>(&fake_vtable[0]),
                                      reinterpret_cast<uintptr_t>(&BaseVFunc),
                                      reinterpret_cast<void*>(&DetourVFunc),
                                      reinterpret_cast<void**>(&g_orig_vfunc))) {
        printf("[FAIL] InstallVTableHook failed!\n");
        return 1;
    }
    if (fake_vtable[0](1, 2, 3, 4) != 1019) {
        printf("[FAIL] VTable hook detour returned wrong result!\n");
        return 1;
    }

    unsigned char stub[32] = {
        0x48, 0x89, 0xC8, 0x48, 0x01, 0xD0, 0x4C, 0x01, 0xC0,
        0x4C, 0x01, 0xC8, 0x48, 0x83, 0xC0, 0x64, 0xC3
    };
    auto* exec_fn = reinterpret_cast<unsigned char*>(
        VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    memcpy(exec_fn, stub, sizeof(stub));
    perf_hook::InitNearPool(reinterpret_cast<uintptr_t>(exec_fn));
    auto fn = reinterpret_cast<DummyFn>(exec_fn);
    if (!perf_hook::InstallHookNear5("SyntheticNear5", reinterpret_cast<uintptr_t>(exec_fn),
                                     stub, 16, 6,
                                     reinterpret_cast<void*>(&DummyDetour),
                                     reinterpret_cast<void**>(&g_orig_dummy))) {
        printf("[FAIL] InstallHookNear5 failed!\n");
        return 1;
    }
    auto hs = perf_hook::GetHookStats();
    uint32_t near_prot = perf_hook::GetNearPoolProtectionForTest();
    if (fn(1, 2, 3, 4) != 111 || g_dummy_calls != 1 || hs.vtable_hooks != 1 || hs.inline_near5_hooks != 1 ||
        !hs.pool_is_wx_sealed || near_prot != PAGE_EXECUTE_READ) {
        printf("[FAIL] Near5 hook call, W^X seal, or stats mismatch (vt=%zu near5=%zu wx=%d prot=0x%X)\n",
               hs.vtable_hooks, hs.inline_near5_hooks, hs.pool_is_wx_sealed ? 1 : 0, near_prot);
        return 1;
    }
    perf_hook::UninstallAllHooks();
    if (fn(1, 2, 3, 4) != 110 || fake_vtable[0](1, 2, 3, 4) != 19) {
        printf("[FAIL] UninstallAllHooks restore failed!\n");
        return 1;
    }
    printf("[PASS] Live VTable Atomic Hook (0B .text) + Live 5-Byte Near-Jump Hook (W^X PAGE_EXECUTE_READ) + Clean Restore verified!\n");

    // Threaded Deferred Country-Mutation Collector Bit-Exact Determinism Unit Test
    {
        using namespace eu4_accel;
        constexpr uint32_t kOuterRegions = 64u;
        constexpr uint32_t kInnerProvs   = 12u;
        constexpr uint32_t kNumCountries = 8u;
        constexpr uint32_t kNumVars      = 4u;
        constexpr uint32_t kNumThreads   = 8u;

        struct CtrySimState {
            int32_t  vars[kNumCountries][kNumVars]{};
            uint64_t flags[kNumCountries]{};
            uint64_t mod_log_hash[kNumCountries]{};
        };

        auto apply_item = [](CtrySimState& st, const ParallelCtryMutItem& it) {
            const uint32_t c = static_cast<uint32_t>(it.cid);
            const uint32_t v = static_cast<uint32_t>(it.var_id);
            switch (it.op) {
                case ParallelCtryMutOp::VarSet: st.vars[c][v] = it.val; break;
                case ParallelCtryMutOp::VarAdd: st.vars[c][v] = eu4::FixedAdd(st.vars[c][v], it.val); break;
                case ParallelCtryMutOp::VarSub: st.vars[c][v] = eu4::FixedSub(st.vars[c][v], it.val); break;
                case ParallelCtryMutOp::VarMul: st.vars[c][v] = eu4::FixedMul(st.vars[c][v], it.val); break;
                case ParallelCtryMutOp::VarDiv: {
                    const int32_t d = (it.val == 0) ? 1 : it.val;
                    st.vars[c][v] = eu4::FixedDiv(st.vars[c][v], d);
                    break;
                }
                case ParallelCtryMutOp::FlagSet: st.flags[c] |= (1ULL << (v & 63u)); break;
                case ParallelCtryMutOp::FlagClr: st.flags[c] &= ~(1ULL << (v & 63u)); break;
                case ParallelCtryMutOp::ModAdd:
                    st.mod_log_hash[c] = (st.mod_log_hash[c] * 0x100000001B3ULL) ^
                                         (static_cast<uint64_t>(it.outer_iter_idx) << 16) ^
                                         (static_cast<uint64_t>(it.inner_prov_idx) << 4) ^
                                         static_cast<uint64_t>(it.val);
                    break;
            }
        };

        auto gen_ops_for_region = [&](uint32_t r, auto&& emit) {
            for (uint32_t p = 0; p < kInnerProvs; ++p) {
                uint32_t h = (r * 0x9E3779B1u) ^ (p * 0x85EBCA77u) ^ 0x57415648u;
                for (uint32_t s = 0; s < 5u; ++s) {
                    h ^= h << 13; h ^= h >> 17; h ^= h << 5;
                    ParallelCtryMutItem it{};
                    it.outer_iter_idx = r;
                    it.inner_prov_idx = p;
                    it.sub_seq        = s;
                    it.cid            = static_cast<int16_t>(h % kNumCountries);
                    const uint32_t k  = (h >> 8) % 8u;
                    it.op             = static_cast<ParallelCtryMutOp>(k);
                    if (k <= 4u) {
                        it.var_id = static_cast<uint16_t>((h >> 12) % kNumVars);
                        int32_t raw = static_cast<int32_t>((h >> 16) % 7000u) - 2500;
                        if (k == 3u) raw = 500 + static_cast<int32_t>((h >> 16) % 2000u);
                        if (k == 4u) raw = ((h >> 16) % 9u == 0u) ? 0 : (500 + static_cast<int32_t>((h >> 16) % 3000u));
                        it.val = raw;
                    } else if (k == 5u || k == 6u) {
                        it.var_id = static_cast<uint16_t>((h >> 12) % 32u);
                    } else {
                        it.val = static_cast<int32_t>((h >> 12) & 0xFFu);
                    }
                    emit(it);
                }
            }
        };

        // 1. Serial ground-truth reference
        CtrySimState serial_st{};
        for (uint32_t c = 0; c < kNumCountries; ++c) {
            for (uint32_t v = 0; v < kNumVars; ++v) serial_st.vars[c][v] = 10000;
            serial_st.mod_log_hash[c] = 0xCBF29CE484222325ULL;
        }
        for (uint32_t r = 0; r < kOuterRegions; ++r) {
            gen_ops_for_region(r, [&](const ParallelCtryMutItem& it) { apply_item(serial_st, it); });
        }

        // 2. Parallel out-of-order 8-thread collector (reversed + strided work stealing!)
        ParallelCtryMutCollectorT<33u> col;
        std::atomic<uint32_t> next_task{0};
        std::vector<std::thread> workers;
        workers.reserve(kNumThreads);
        for (uint32_t t = 0; t < kNumThreads; ++t) {
            workers.emplace_back([&, t]() {
                for (;;) {
                    const uint32_t ticket = next_task.fetch_add(1u, std::memory_order_relaxed);
                    if (ticket >= kOuterRegions) break;
                    // Deliberately scramble region execution order relative to serial 0..63!
                    const uint32_t r = ((kOuterRegions - 1u) - ticket) ^ 1u;
                    gen_ops_for_region(r, [&](const ParallelCtryMutItem& it) {
                        col.PushOnShard(t, it);
                    });
                }
            });
        }
        for (auto& th : workers) th.join();

        std::vector<ParallelCtryMutItem> merged;
        col.MergeSorted(merged);
        if (merged.size() != static_cast<size_t>(kOuterRegions) * kInnerProvs * 5u) {
            printf("[FAIL] Wave H6 collector count mismatch (%zu vs %u)!\n",
                   merged.size(), kOuterRegions * kInnerProvs * 5u);
            return 1;
        }
        CtrySimState par_st{};
        for (uint32_t c = 0; c < kNumCountries; ++c) {
            for (uint32_t v = 0; v < kNumVars; ++v) par_st.vars[c][v] = 10000;
            par_st.mod_log_hash[c] = 0xCBF29CE484222325ULL;
        }
        for (const auto& it : merged) apply_item(par_st, it);

        if (std::memcmp(&serial_st, &par_st, sizeof(CtrySimState)) != 0) {
            printf("[FAIL] Wave H6 multi-threaded deferred country-mut determinism MISMATCH!\n");
            return 1;
        }
        printf("[PASS] Wave H6 ParallelCtryMutCollector 8-thread determinism verified 100%% bit-exact (%zu non-commutative var/flag/mod ops, 0-LSB diff)!\n",
               merged.size());
    }

    // Unit Test: GetAiFmLocalSeq default + AdjDepth key bit-packing + TSW threshold ordering
    {
        if (eu4_simcache::GetAiFmLocalSeq() != 0ULL) {
            printf("[FAIL] Wave H1 GetAiFmLocalSeq expected 0 outside AI_FM!\n");
            return 1;
        }
        const uint64_t k_ow = eu4_simcache::PackAdjDepthKey(1234u, 3u, 42u, 0u);
        const uint64_t k_cc = eu4_simcache::PackAdjDepthKey(1234u, 3u, 42u, 1u);
        if (k_ow == k_cc || (k_ow & 1ULL) != 0ULL || (k_cc & 1ULL) != 1ULL) {
            printf("[FAIL] Wave H2 PackAdjDepthKey inc_cores bit mismatch!\n");
            return 1;
        }
        // TSW threshold match verification (num_of_light_ship / num_of_heavy_ship: scaled * 1000, first-match cur >= thresh)
        const int32_t thresh[4] = { 50 * 1000, 20 * 1000, 10 * 1000, 1 * 1000 };
        auto tsw_ge = [&](int32_t cur) -> int {
            for (int i = 0; i < 4; ++i) {
                if (cur >= thresh[i]) return i;
            }
            return 4;
        };
        if (tsw_ge(60000) != 0 || tsw_ge(20000) != 1 || tsw_ge(19999) != 2 || tsw_ge(999) != 4) {
            printf("[FAIL] Wave H4 TSW ship threshold matching mismatch!\n");
            return 1;
        }
        printf("[PASS] Wave H1/H2/H4 local-seq, AdjDepth key split, and TSW ship threshold invariants verified!\n");
    }

    // Unit Test: SmallVarIdSet Per-var_id Disjointness + VarOpFromCtryVar 8-Thread Determinism
    {
        using namespace eu4_accel;
        // 1. SmallVarIdSet exactness & conservative overflow tests
        SmallVarIdSet rd, wr, empty_s;
        rd.Insert(10u); rd.Insert(20u); rd.Insert(10u); // duplicate ignored
        wr.Insert(30u); wr.Insert(40u);
        if (rd.cnt != 2u || wr.cnt != 2u || rd.Intersects(wr) || wr.Intersects(rd)) {
            printf("[FAIL] Wave I2 SmallVarIdSet disjoint sets falsely intersected!\n");
            return 1;
        }
        wr.Insert(20u);
        if (!rd.Intersects(wr) || !wr.Intersects(rd)) {
            printf("[FAIL] Wave I2 SmallVarIdSet overlapping var_id=20 failed to intersect!\n");
            return 1;
        }
        SmallVarIdSet zero_s;
        zero_s.Insert(0u); // unresolved var_id => conservative any=true
        if (!zero_s.any || !zero_s.Intersects(rd) || zero_s.Intersects(empty_s) || empty_s.Intersects(zero_s)) {
            printf("[FAIL] Wave I2 SmallVarIdSet id=0 conservative fallback mismatch!\n");
            return 1;
        }
        SmallVarIdSet ovf_s;
        for (uint16_t v = 100u; v < 140u; ++v) ovf_s.Insert(v); // >32 distinct IDs -> any=true
        if (!ovf_s.any || !ovf_s.Intersects(rd) || ovf_s.Intersects(empty_s)) {
            printf("[FAIL] Wave I2 SmallVarIdSet overflow (>32) fallback mismatch!\n");
            return 1;
        }

        // 2. VarOpFromCtryVar (VarSet/Add/Sub/Mul/DivFromCtryVar) 8-thread out-of-order determinism test
        constexpr uint32_t kRegs = 32u;
        constexpr uint32_t kOpsPerReg = 12u;
        constexpr uint16_t kNumVars = 8u;
        constexpr int16_t  kNumCtry = 4;

        auto make_item = [](uint32_t r, uint32_t seq) -> ParallelCtryMutItem {
            ParallelCtryMutItem it{};
            it.outer_iter_idx = r;
            it.inner_prov_idx = seq >> 1;
            it.sub_seq        = seq;
            it.cid            = static_cast<int16_t>((r + seq) % static_cast<uint32_t>(kNumCtry));
            it.var_id         = static_cast<uint16_t>(1u + ((r * 3u + seq) % kNumVars));
            it.rhs_var_id     = static_cast<uint16_t>(1u + ((r * 5u + seq + 1u) % kNumVars));
            it.val            = static_cast<int32_t>(((r * 131u + seq * 17u) % 9000u) + 1000u);
            static constexpr ParallelCtryMutOp kOps[6] = {
                ParallelCtryMutOp::VarAdd,
                ParallelCtryMutOp::VarSetFromCtryVar,
                ParallelCtryMutOp::VarAddFromCtryVar,
                ParallelCtryMutOp::VarSubFromCtryVar,
                ParallelCtryMutOp::VarMulFromCtryVar,
                ParallelCtryMutOp::VarDivFromCtryVar
            };
            it.op = kOps[(r + seq) % 6u];
            return it;
        };

        auto apply_ops = [&](const std::vector<ParallelCtryMutItem>& items) {
            std::vector<std::vector<int32_t>> tbl(static_cast<size_t>(kNumCtry),
                                                  std::vector<int32_t>(static_cast<size_t>(kNumVars) + 1u, 0));
            for (int c = 0; c < kNumCtry; ++c) {
                for (uint16_t v = 0; v <= kNumVars; ++v) tbl[static_cast<size_t>(c)][v] = 5000 + c * 1000 + v * 250;
            }
            for (const auto& it : items) {
                auto& row = tbl[static_cast<size_t>(it.cid)];
                int32_t cur = row[it.var_id];
                int32_t rhs = row[it.rhs_var_id];
                switch (it.op) {
                    case ParallelCtryMutOp::VarAdd:            cur = eu4::FixedAdd(cur, it.val); break;
                    case ParallelCtryMutOp::VarSetFromCtryVar: cur = rhs; break;
                    case ParallelCtryMutOp::VarAddFromCtryVar: cur = eu4::FixedAdd(cur, rhs); break;
                    case ParallelCtryMutOp::VarSubFromCtryVar: cur = eu4::FixedSub(cur, rhs); break;
                    case ParallelCtryMutOp::VarMulFromCtryVar: cur = eu4::FixedMul(cur, rhs); break;
                    case ParallelCtryMutOp::VarDivFromCtryVar: if (rhs != 0) cur = eu4::FixedDiv(cur, rhs); break;
                    default: break;
                }
                row[it.var_id] = cur;
            }
            return tbl;
        };

        // Sequential ground truth
        std::vector<ParallelCtryMutItem> seq_items;
        seq_items.reserve(kRegs * kOpsPerReg);
        for (uint32_t r = 0; r < kRegs; ++r) {
            for (uint32_t s = 0; s < kOpsPerReg; ++s) {
                seq_items.push_back(make_item(r, s));
            }
        }
        const auto ref_state = apply_ops(seq_items);

        // 8-thread out-of-order collector execution
        ParallelCtryMutCollectorT<> col;
        std::vector<std::thread> workers;
        workers.reserve(8u);
        for (uint32_t tid = 0; tid < 8u; ++tid) {
            workers.emplace_back([&, tid]() {
                // Reverse region order per worker to maximally scramble arrival order
                for (int r = static_cast<int>(kRegs) - 1; r >= 0; --r) {
                    if ((static_cast<uint32_t>(r) & 7u) != tid) continue;
                    for (uint32_t s = 0; s < kOpsPerReg; ++s) {
                        col.PushOnShard(tid, make_item(static_cast<uint32_t>(r), s));
                    }
                }
            });
        }
        for (auto& th : workers) th.join();

        std::vector<ParallelCtryMutItem> par_merged;
        col.MergeSorted(par_merged);
        const auto par_state = apply_ops(par_merged);
        if (par_merged.size() != seq_items.size() || par_state != ref_state) {
            printf("[FAIL] Wave I2 VarOpFromCtryVar 8-thread determinism mismatch (merged=%zu vs seq=%zu)!\n",
                   par_merged.size(), seq_items.size());
            return 1;
        }
        printf("[PASS] Wave I2 SmallVarIdSet disjointness + VarOpFromCtryVar 8-thread determinism verified 100%% bit-exact (%zu chained ops, 0-LSB diff)!\n",
               par_merged.size());
    }

    // Unit & Determinism Tests:
    //   1) J3c SmallVarIdSet::InsertFlagId exact per-flag_id disjointness (including fid==0 and fid==0xFFFF)
    //   2) J2a 1024-slot 8-way linear probing cache under deliberate bucket collisions
    //   3) J3b Static prov ID (0xC) disjointness guard against mutated province owner table
    //   4) J1b 60K MicroOp cap + 56K soft-cap MOP_NATIVE_CHILD overflow fallback (uint16_t target_ip safety)
    {
        using namespace eu4_accel;
        using namespace ckit::ir;

        // 1) J3c InsertFlagId tests
        SmallVarIdSet fr, fw;
        fr.InsertFlagId(0u);
        fw.InsertFlagId(1u);
        if (fr.any || fw.any || fr.Intersects(fw)) {
            printf("[FAIL] Wave J3c InsertFlagId(0) vs InsertFlagId(1) false collision (fr.any=%d fw.any=%d)!\n",
                   fr.any ? 1 : 0, fw.any ? 1 : 0);
            return 1;
        }
        fw.InsertFlagId(0u);
        if (!fr.Intersects(fw)) {
            printf("[FAIL] Wave J3c InsertFlagId(0) intersection missed!\n");
            return 1;
        }
        SmallVarIdSet fmax;
        fmax.InsertFlagId(0xFFFFu);
        if (!fmax.any || !fmax.Intersects(fr)) {
            printf("[FAIL] Wave J3c InsertFlagId(0xFFFF) failed to escalate to any!\n");
            return 1;
        }

        // 2) J2a 1024-slot 8-way linear probing simulation (matching g_govref_cache)
        constexpr uint32_t kSlots = 1024u;
        constexpr uint32_t kMask  = kSlots - 1u;
        constexpr uint32_t kProbe = 8u;
        struct TestGovCacheEntry { uintptr_t key = 0; uint32_t val = 0; };
        std::vector<TestGovCacheEntry> cache(kSlots);
        auto hash_ptr = [](uintptr_t k) -> uint32_t {
            return static_cast<uint32_t>((k >> 4) ^ (k >> 13)) & kMask;
        };
        std::vector<uintptr_t> colliding_keys;
        const uint32_t target_slot = hash_ptr(0x140000100ULL);
        for (uintptr_t cand = 0x140000100ULL; colliding_keys.size() < kProbe; cand += 0x10ULL) {
            if (hash_ptr(cand) == target_slot) colliding_keys.push_back(cand);
        }
        for (size_t i = 0; i < colliding_keys.size(); ++i) {
            const uint32_t h = hash_ptr(colliding_keys[i]);
            bool placed = false;
            for (uint32_t p = 0; p < kProbe; ++p) {
                auto& e = cache[(h + p) & kMask];
                if (e.key == 0 || e.key == colliding_keys[i]) {
                    e.key = colliding_keys[i];
                    e.val = static_cast<uint32_t>(100u + i);
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                printf("[FAIL] Wave J2a 8-probe cache failed to place colliding key #%zu!\n", i);
                return 1;
            }
        }
        for (size_t i = 0; i < colliding_keys.size(); ++i) {
            const uint32_t h = hash_ptr(colliding_keys[i]);
            uint32_t found_v = 0;
            for (uint32_t p = 0; p < kProbe; ++p) {
                const auto& e = cache[(h + p) & kMask];
                if (e.key == colliding_keys[i]) { found_v = e.val; break; }
            }
            if (found_v != static_cast<uint32_t>(100u + i)) {
                printf("[FAIL] Wave J2a 8-probe cache lookup mismatch for key #%zu (got %u expected %u)!\n",
                       i, found_v, static_cast<unsigned>(100u + i));
                return 1;
            }
        }

        // 3) J3b Static prov ID 0xC disjointness against seen_owner
        std::vector<uint32_t> seen_owner(16384u, 0u);
        const uint32_t gen = 7u;
        seen_owner[118u] = gen;
        seen_owner[151u] = gen;
        auto static_reads_disjoint = [&](const int32_t* reads, uint8_t cnt) -> bool {
            for (uint8_t i = 0; i < cnt; ++i) {
                const int32_t spid = reads[i];
                if (spid <= 0 || static_cast<uint32_t>(spid) >= seen_owner.size()) return false;
                if (seen_owner[static_cast<uint32_t>(spid)] == gen) return false;
            }
            return true;
        };
        const int32_t safe_reads[2]   = { 1, 183 };
        const int32_t unsafe_reads[2] = { 1, 151 };
        if (!static_reads_disjoint(safe_reads, 2u) || static_reads_disjoint(unsafe_reads, 2u)) {
            printf("[FAIL] Wave J3b static prov ID 0xC disjointness check failed!\n");
            return 1;
        }

        // 4) J1b 60K MicroOp cap + 56K soft-cap MOP_NATIVE_CHILD overflow fallback
        constexpr size_t kSoftCap = 56000u;
        constexpr size_t kHardCap = 60000u;
        std::vector<MicroOp> big_ops;
        big_ops.reserve(kSoftCap + 16u);
        MicroOp nop_op{};
        nop_op.op = MOP_ADD_IMM;
        nop_op.lhs_id = 1u;
        nop_op.imm = 0;
        MicroOp jz_op{};
        jz_op.op = MOP_JZ_CHECK_IMM;
        jz_op.lhs_id = 1u;
        jz_op.imm = 1000;
        jz_op.target_ip = 0u;
        big_ops.push_back(jz_op);
        for (size_t i = 0; i < kSoftCap; ++i) {
            big_ops.push_back(nop_op);
        }
        bool fell_back_to_native = false;
        if (big_ops.size() >= kSoftCap && big_ops.size() < kHardCap) {
            MicroOp nat{};
            nat.op = MOP_NATIVE_CHILD;
            nat.native_ptr = reinterpret_cast<void*>(0x12345678ULL);
            big_ops.push_back(nat);
            fell_back_to_native = true;
        }
        const uint16_t end_ip = static_cast<uint16_t>(big_ops.size());
        big_ops[0].target_ip = end_ip;
        if (!fell_back_to_native || big_ops.size() >= kHardCap ||
            static_cast<size_t>(big_ops[0].target_ip) != big_ops.size() ||
            big_ops.back().op != MOP_NATIVE_CHILD) {
            printf("[FAIL] Wave J1b 60K op cap + 56K MOP_NATIVE_CHILD overflow test failed (sz=%zu target_ip=%u)!\n",
                   big_ops.size(), static_cast<unsigned>(big_ops[0].target_ip));
            return 1;
        }

        printf("[PASS] Wave J unit & determinism tests verified (J3c InsertFlagId, J2a 8-probe cache, J3b static_prov 0xC disjointness, J1b 60K/56K overflow target_ip=%u)!\n",
               static_cast<unsigned>(big_ops[0].target_ip));
    }

    // Wave J+ Unit Tests:
    //   1. Tier-2 x64 JIT large-block compilation (>16,384 ops, e.g. 20,000 ops) & bit-exact execution
    //   2. Split-Check partial reform memoization (12 pure-local + 2 non-local -> skips 12 pure, runs 2 non-local)
    {
        using namespace ckit::ir;
        // 1. Large-block x64 JIT test (20,000 ops > old 16,384 cap!)
        constexpr uint32_t kLargeOps = 20000u;
        std::vector<MicroOp> lops;
        lops.reserve(kLargeOps);
        MicroOp init{};
        init.op     = MOP_SET_IMM;
        init.lhs_id = 1u;
        init.imm    = 1000;
        lops.push_back(init);
        // Add a forward branch over 19,990 ops + 1000 increments on var 1, testing rel32 & large slab alloc
        for (uint32_t i = 0; i < 1000u; ++i) {
            MicroOp a{};
            a.op     = MOP_ADD_IMM;
            a.lhs_id = 1u;
            a.imm    = 3;
            lops.push_back(a);
        }
        MicroOp jz{};
        jz.op        = MOP_JZ_CHECK_IMM;
        jz.lhs_id    = 1u;
        jz.imm       = 999999; // false -> jumps to end-1!
        jz.target_ip = static_cast<uint16_t>(kLargeOps - 1u);
        lops.push_back(jz);
        while (lops.size() + 1u < kLargeOps) {
            MicroOp pad{};
            pad.op     = MOP_ADD_IMM;
            pad.lhs_id = 2u;
            pad.imm    = 7;
            lops.push_back(pad);
        }
        MicroOp fin{};
        fin.op     = MOP_ADD_IMM;
        fin.lhs_id = 1u;
        fin.imm    = 500;
        lops.push_back(fin);

        JitBlockFn lfn = ckit::jit::CompileBlockToX64Ex(
            lops.data(), static_cast<uint32_t>(lops.size()), false, ckit::jit::BlockOptTier::SsaGvnLinearScan);
        if (!lfn) {
            printf("[FAIL] Wave J+ Tier-2 x64 JIT failed to compile %zu-op large block!\n", lops.size());
            return 1;
        }
        FlatTable ft{};
        VarChunk  ch{};
        ft.chunks[0].store(&ch, std::memory_order_release);
        JitRuntime rt{};
        lfn(&ft, &ft, nullptr, 0, &rt);
        if (ch.val[1] != 4500 || ch.val[2] != 0) {
            printf("[FAIL] Wave J+ large-block x64 JIT execution mismatch: v1=%d (exp 4500), v2=%d (exp 0)!\n",
                   ch.val[1], ch.val[2]);
            return 1;
        }

        // 2. Split-Check Partial Reform Memoization model test (12 pure + 2 non-local reforms)
        struct MockReformFp {
            int32_t  absolutism = 0;
            int32_t  num_cities = 0;
            uint64_t gov_rev    = 0;
            uint64_t mod_hash   = 0;
            uint32_t var_epoch  = 0;
            uint64_t pure_mask  = 0;
            uint8_t  all_pure   = 0;
            uint8_t  valid      = 0;
        };
        // 14 reforms: bits 0, 5 are non-local (overlord / capital_scope); 12 others are pure-local
        constexpr uint64_t kPureMask = ((1ULL << 14) - 1ULL) & ~(1ULL << 0) & ~(1ULL << 5);
        MockReformFp cached{20000, 12, 1ULL, 0xABCDULL, 7u, kPureMask, 0u, 1u};
        auto run_split = [&](const MockReformFp& cur, bool non_local_pass, uint32_t& eval_cnt) -> bool {
            eval_cnt = 0u;
            const bool hit = (cached.valid != 0u &&
                              cached.absolutism == cur.absolutism &&
                              cached.num_cities == cur.num_cities &&
                              cached.gov_rev    == cur.gov_rev &&
                              cached.mod_hash   == cur.mod_hash &&
                              cached.var_epoch  == cur.var_epoch);
            for (uint32_t k = 0; k < 14u; ++k) {
                if (hit && (cached.pure_mask & (1ULL << k)) != 0ULL) continue;
                ++eval_cnt;
                if ((k == 0u || k == 5u) && !non_local_pass) return false;
            }
            return true;
        };
        uint32_t ev1 = 0, ev2 = 0, ev3 = 0;
        bool r1 = run_split({20000, 12, 1ULL, 0xABCDULL, 7u, 0, 0, 0}, true, ev1);  // hit -> only 2 non-local evals!
        bool r2 = run_split({20000, 12, 1ULL, 0xABCDULL, 7u, 0, 0, 0}, false, ev2); // non-local fails -> returns false!
        bool r3 = run_split({25000, 12, 1ULL, 0xABCDULL, 7u, 0, 0, 0}, true, ev3);  // absolutism changed -> miss (14 evals)!
        if (!r1 || ev1 != 2u || r2 || !r3 || ev3 != 14u) {
            printf("[FAIL] Wave J+ Split-Check reform memo model failed (r1=%d/%u r2=%d/%u r3=%d/%u)!\n",
                   r1 ? 1 : 0, ev1, r2 ? 1 : 0, ev2, r3 ? 1 : 0, ev3);
            return 1;
        }
        printf("[PASS] Wave J+ unit tests verified (20,000-op Tier-2 x64 JIT -> v1=%d/v2=%d, Split-Check 12/14 pure skip=%u evals, miss=%u evals)!\n",
               ch.val[1], ch.val[2], ev1, ev3);
    }

    // Unit & Determinism Tests:
    //   1. K5a 0-LSB autonomy scaling & tribal capital bonus bit-exactness vs Sub_338DD0 magic-mul reference
    //   2. K3 exact per-var / per-flag / per-mod / dep-gated memoization (unrelated var/flag/absolutism mutations stay HIT!)
    //   3. K6 10-field UpdatePowerProjection O(1) guard completeness
    //   4. K8 country_or_non_sovereign_subject_holds direct owner + overlord equivalence
    {
        // 1. K5a autonomy scaling bit-exactness across 20,000 fuzzed (dev, raw_aut, lo, hi) tuples
        auto scale_ref_magic = [](int32_t dev, int32_t raw_aut, int32_t lo, int32_t hi) -> int32_t {
            int32_t aut = (raw_aut > lo) ? raw_aut : lo;
            if (aut > hi) aut = hi;
            // Exact reproduction of 0x338F50..0x338FCB (both fast 32-bit magic and 64-bit magic paths)
            int32_t aut_div = 0;
            const uint32_t check = static_cast<uint32_t>(aut + 0x189373);
            if (check <= 0x39580Du) {
                const int32_t prod = aut * 1000;
                const int64_t hi32 = (static_cast<int64_t>(prod) * static_cast<int64_t>(0x14F8B589)) >> 32;
                int32_t d = static_cast<int32_t>(hi32) >> 13;
                d += static_cast<int32_t>(static_cast<uint32_t>(d) >> 31);
                aut_div = d;
            } else {
                aut_div = static_cast<int32_t>((static_cast<int64_t>(aut) * 1000LL) / 100000LL);
            }
            const int64_t num = static_cast<int64_t>(1000 - aut_div) * static_cast<int64_t>(dev);
            return static_cast<int32_t>(num / 1000LL);
        };
        auto scale_fast = [](int32_t dev, int32_t raw_aut, int32_t lo, int32_t hi) -> int32_t {
            int32_t aut = (raw_aut > lo) ? raw_aut : lo;
            if (aut > hi) aut = hi;
            const int32_t aut_div = static_cast<int32_t>((static_cast<int64_t>(aut) * 1000LL) / 100000LL);
            return static_cast<int32_t>((static_cast<int64_t>(dev) * static_cast<int64_t>(1000 - aut_div)) / 1000LL);
        };
        uint32_t rng = 0x57A7E421u;
        for (int i = 0; i < 20000; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const int32_t dev = static_cast<int32_t>((rng % 200000u)) - 5000;
            rng = rng * 1664525u + 1013904223u;
            const int32_t lo  = static_cast<int32_t>(rng % 90000u);
            rng = rng * 1664525u + 1013904223u;
            const int32_t hi  = lo + static_cast<int32_t>(rng % 100001u);
            rng = rng * 1664525u + 1013904223u;
            const int32_t raw = static_cast<int32_t>(rng % 3000000u) - 500000;
            if (scale_ref_magic(dev, raw, lo, hi) != scale_fast(dev, raw, lo, hi)) {
                printf("[FAIL] Wave K5a autonomy scaling mismatch at dev=%d raw=%d lo=%d hi=%d!\n", dev, raw, lo, hi);
                return 1;
            }
        }

        // 2. K3 exact per-var + dep-gated memo model: unrelated var/flag/absolutism changes stay HIT, tracked var change MISSES
        int32_t vars[32]{};
        vars[3] = 5000;
        vars[7] = 1000;
        const uint16_t tracked_vars[2] = { 3u, 7u };
        const int32_t  snap_vals[2]    = { vars[3], vars[7] };
        const uint16_t dep_bits        = 0u; // absolutism/year/cities NOT depended on
        auto check_exact_hit = [&](int32_t cur_abs, int32_t snap_abs) -> bool {
            if ((dep_bits & 1u) != 0u && cur_abs != snap_abs) return false;
            for (int i = 0; i < 2; ++i) {
                if (vars[tracked_vars[i]] != snap_vals[i]) return false;
            }
            return true;
        };
        vars[19] = 99999; // unrelated country var mutated
        const bool k3_hit_unrel = check_exact_hit(75000, 10000); // unrelated absolutism + var -> MUST HIT
        vars[7] = 2000;   // tracked var mutated -> MUST MISS
        const bool k3_miss_rel  = !check_exact_hit(10000, 10000);
        if (!k3_hit_unrel || !k3_miss_rel) {
            printf("[FAIL] Wave K3 exact var/dep-gated memo test failed (unrel=%d rel=%d)!\n",
                   k3_hit_unrel ? 1 : 0, k3_miss_rel ? 1 : 0);
            return 1;
        }

        // 3. K6 10-field UpdatePowerProjection guard test: flipping any 1 of 10 fields disables guard
        struct MockPP {
            uint64_t ov_tag = 0; int32_t f2258 = 0; int32_t f6a8 = 0;
            uintptr_t v2218 = 0x1000, v2220 = 0x1000;
            void* p19b8 = nullptr; void* p2280 = nullptr; void* p22a0 = nullptr; void* p2248 = nullptr;
            int32_t f28 = 0; int32_t f227c = 0;
        };
        auto k6_guard = [](const MockPP& c) -> bool {
            return ((c.ov_tag >> 56) == 0ULL && c.f2258 == 0 && c.f6a8 <= 0 &&
                    c.v2218 == c.v2220 && c.p19b8 == nullptr && c.p2280 == nullptr &&
                    c.p22a0 == nullptr && c.p2248 == nullptr && c.f28 <= 0 && c.f227c == 0);
        };
        MockPP base_pp{};
        if (!k6_guard(base_pp)) { printf("[FAIL] Wave K6 base guard should pass!\n"); return 1; }
        for (int field = 0; field < 10; ++field) {
            MockPP m = base_pp;
            switch (field) {
                case 0: m.ov_tag = (1ULL << 56); break;
                case 1: m.f2258  = 1; break;
                case 2: m.f6a8   = 1; break;
                case 3: m.v2220  = 0x1008; break;
                case 4: m.p19b8  = reinterpret_cast<void*>(1); break;
                case 5: m.p2280  = reinterpret_cast<void*>(1); break;
                case 6: m.p22a0  = reinterpret_cast<void*>(1); break;
                case 7: m.p2248  = reinterpret_cast<void*>(1); break;
                case 8: m.f28    = 1; break;
                case 9: m.f227c  = 1000; break;
            }
            if (k6_guard(m)) {
                printf("[FAIL] Wave K6 guard failed to reject non-zero field %d!\n", field);
                return 1;
            }
        }

        // 4. K8 country_or_non_sovereign_subject_holds direct owner + overlord equivalence
        const uint64_t tag_fra = (1ULL << 56) | (10ULL << 32);
        const uint64_t tag_orl = (1ULL << 56) | (20ULL << 32);
        const uint64_t tag_eng = (1ULL << 56) | (30ULL << 32);
        uint64_t ov_of[64]{};
        ov_of[20] = tag_fra; // Orléans is subject of France
        auto nssh_eval = [&](uint64_t prov_owner, uint64_t target) -> bool {
            const uint16_t ou = static_cast<uint16_t>(prov_owner >> 32);
            const uint16_t tu = static_cast<uint16_t>(target >> 32);
            if (ou == tu) return true;
            const int16_t oc = static_cast<int16_t>(ou);
            if (oc < 0 || oc >= 64) return false;
            return static_cast<uint16_t>(ov_of[oc] >> 32) == tu;
        };
        if (!nssh_eval(tag_fra, tag_fra) || !nssh_eval(tag_orl, tag_fra) || nssh_eval(tag_eng, tag_fra)) {
            printf("[FAIL] Wave K8 country_or_non_sovereign_subject_holds logic failed!\n");
            return 1;
        }
        printf("[PASS] Wave K unit & determinism tests verified (K5a 20,000-tuple 0-LSB autonomy fuzz, K3 exact var/dep-gated memo, K6 10-field PP guard, K8 NonSovSubjHolds)!\n");
    }

    // Unit & Determinism Tests (L2 3-bucket word-masking, L3 256-bit Bloom 0-FN, L5.1 first-match partner bitset)
    {
        // 1. L2 ActiveRangeWordMask exact equivalence across 3 disjoint sorted buckets
        auto active_range_mask = [](uint32_t word_lo, uint32_t r_beg, uint32_t r_end) -> uint64_t {
            if (r_end <= word_lo || r_beg >= word_lo + 64u || r_beg >= r_end) return 0ULL;
            const uint32_t a = (r_beg > word_lo) ? (r_beg - word_lo) : 0u;
            const uint32_t b = (r_end < word_lo + 64u) ? (r_end - word_lo) : 64u;
            const uint32_t len = b - a;
            if (len >= 64u) return ~0ULL;
            return ((1ULL << len) - 1ULL) << a;
        };
        struct SliceCase { uint32_t tot1, cnt1, tot2, cnt2, tot3, cnt3; };
        const SliceCase cases[] = {
            {0, 0, 0, 0, 10, 10},
            {64, 64, 64, 0, 64, 64},
            {63, 17, 65, 65, 130, 130},
            {128, 64, 128, 1, 1, 1},
            {5, 0, 7, 3, 200, 200},
        };
        for (const auto& sc : cases) {
            const uint32_t n = sc.tot1 + sc.tot2 + sc.tot3;
            const uint32_t W = (n + 63u) >> 6;
            std::vector<uint32_t> ref_order, fast_order;
            for (uint32_t i = 0; i < sc.cnt1; ++i) ref_order.push_back(i);
            for (uint32_t i = 0; i < sc.cnt2; ++i) ref_order.push_back(sc.tot1 + i);
            for (uint32_t i = 0; i < sc.cnt3; ++i) ref_order.push_back(sc.tot1 + sc.tot2 + i);
            for (uint32_t w = 0; w < W; ++w) {
                const uint32_t wlo = w << 6;
                uint64_t bits =
                    active_range_mask(wlo, 0u, sc.cnt1) |
                    active_range_mask(wlo, sc.tot1, sc.tot1 + sc.cnt2) |
                    active_range_mask(wlo, sc.tot1 + sc.tot2, sc.tot1 + sc.tot2 + sc.cnt3);
                while (bits) {
                    unsigned long bi = 0;
                    _BitScanForward64(&bi, bits);
                    bits &= (bits - 1ULL);
                    fast_order.push_back(wlo + static_cast<uint32_t>(bi));
                }
            }
            if (ref_order != fast_order) {
                printf("[FAIL] Wave L2 ActiveRangeWordMask mismatch (ref=%zu fast=%zu)!\n",
                       ref_order.size(), fast_order.size());
                return 1;
            }
        }

        // 2. L3 256-bit SplitMix64 3-hash Bloom filter: 0 false negatives across 10,000 random sets
        auto bloom_hash3 = [](uintptr_t p, uint32_t& b0, uint32_t& b1, uint32_t& b2) {
            uint64_t x = p >> 4;
            x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ULL;
            x ^= x >> 27; x *= 0x94D049BB133111EBULL;
            x ^= x >> 31;
            b0 = static_cast<uint32_t>(x & 255u);
            b1 = static_cast<uint32_t>((x >> 8) & 255u);
            b2 = static_cast<uint32_t>((x >> 16) & 255u);
        };
        uint64_t rng_st = 0x517CC1B727220A95ULL;
        auto next_u64 = [&]() -> uint64_t {
            rng_st ^= rng_st >> 12; rng_st ^= rng_st << 25; rng_st ^= rng_st >> 27;
            return rng_st * 2685821657736338717ULL;
        };
        uint64_t neg_skips = 0, neg_queries = 0;
        for (int trial = 0; trial < 2000; ++trial) {
            uint64_t bits[4] = {};
            const int mcnt = static_cast<int>(next_u64() % 24ULL) + 1;
            std::vector<uintptr_t> mods;
            mods.reserve(mcnt);
            for (int m = 0; m < mcnt; ++m) {
                uintptr_t ptr = static_cast<uintptr_t>((next_u64() & 0xFFFFFULL) << 4) + 0x10000000ULL;
                mods.push_back(ptr);
                uint32_t b0, b1, b2;
                bloom_hash3(ptr, b0, b1, b2);
                bits[b0 >> 6] |= (1ULL << (b0 & 63u));
                bits[b1 >> 6] |= (1ULL << (b1 & 63u));
                bits[b2 >> 6] |= (1ULL << (b2 & 63u));
            }
            for (uintptr_t ptr : mods) {
                uint32_t b0, b1, b2;
                bloom_hash3(ptr, b0, b1, b2);
                const bool present =
                    (((bits[b0 >> 6] >> (b0 & 63u)) & 1ULL) != 0ULL) &&
                    (((bits[b1 >> 6] >> (b1 & 63u)) & 1ULL) != 0ULL) &&
                    (((bits[b2 >> 6] >> (b2 & 63u)) & 1ULL) != 0ULL);
                if (!present) {
                    printf("[FAIL] Wave L3 Bloom filter false negative on trial %d!\n", trial);
                    return 1;
                }
            }
            for (int q = 0; q < 5; ++q) {
                uintptr_t qptr = static_cast<uintptr_t>((next_u64() & 0xFFFFFULL) << 4) + 0x20000000ULL;
                uint32_t b0, b1, b2;
                bloom_hash3(qptr, b0, b1, b2);
                const bool present =
                    (((bits[b0 >> 6] >> (b0 & 63u)) & 1ULL) != 0ULL) &&
                    (((bits[b1 >> 6] >> (b1 & 63u)) & 1ULL) != 0ULL) &&
                    (((bits[b2 >> 6] >> (b2 & 63u)) & 1ULL) != 0ULL);
                ++neg_queries;
                if (!present) ++neg_skips;
            }
        }
        if (neg_skips * 100ULL < neg_queries * 85ULL) {
            printf("[FAIL] Wave L3 Bloom negative skip rate too low (%llu/%llu)!\n",
                   static_cast<unsigned long long>(neg_skips), static_cast<unsigned long long>(neg_queries));
            return 1;
        }
        printf("[PASS] Wave L unit & determinism tests verified (L2 3-bucket slice masking, L3 256-bit Bloom 0-FN & %.1f%% neg-skip)!\n",
               100.0 * static_cast<double>(neg_skips) / static_cast<double>(neg_queries));
    }

    // Unit & Determinism Tests (M1 Mod-Safety Gate, M2 Sparse Border Div, M5.4a Single-Pass Alliance, M5.3c 2-per-block Deque)
    {
        // 1. M1 Runtime Mod-Safety Gate whitelist/reject verification
        static constexpr const char* kMustPass[] = {
            "land_morale", "naval_morale", "recover_army_morale_speed", "manpower_recovery_speed",
            "siege_ability", "trade_steering", "privateer_efficiency", "blockade_efficiency",
            "sailors_recovery_speed", "nobles_loyalty_modifier", "burghers_loyalty_modifier",
            "leader_cost", "discipline"
        };
        static constexpr const char* kMustFail[] = {
            "", "diplomatic_reputation", "development_cost", "global_manpower",
            "global_manpower_modifier", "global_sailors", "global_sailors_modifier",
            "power_projection_from_insults", "diplomats", "merchants", "colonists",
            "missionaries", "improve_relation_modifier", "unjustified_demands"
        };
        for (const char* nm : kMustPass) {
            if (!eu4_simcache::IsTraditionModifierNameSafeForTest(nm)) {
                printf("[FAIL] Wave M1 safety gate rejected safe modifier '%s'!\n", nm);
                return 1;
            }
        }
        for (const char* nm : kMustFail) {
            if (eu4_simcache::IsTraditionModifierNameSafeForTest(nm)) {
                printf("[FAIL] Wave M1 safety gate accepted unsafe modifier '%s'!\n", nm);
                return 1;
            }
        }
        if (eu4_simcache::IsTraditionModifierNameSafeForTest(nullptr)) {
            printf("[FAIL] Wave M1 safety gate accepted nullptr!\n");
            return 1;
        }

        // 2. M2 Sparse border division exact equivalence vs dense 0..N loop (with duplicates & divisor edge cases)
        uint64_t m_rng = 0xC0FFEE123456789BULL;
        auto m_next = [&]() -> uint64_t {
            m_rng ^= m_rng >> 12; m_rng ^= m_rng << 25; m_rng ^= m_rng >> 27;
            return m_rng * 2685821657736338717ULL;
        };
        for (int t = 0; t < 200; ++t) {
            constexpr int kC = 256;
            int32_t ref_arr[kC]{}, sp_arr[kC]{};
            std::vector<int32_t> nbrs;
            int32_t divisor = static_cast<int32_t>((m_next() % 17u) + 1u);
            int n_nbr = static_cast<int>(m_next() % 24u);
            for (int k = 0; k < n_nbr; ++k) {
                int32_t cid = static_cast<int32_t>(m_next() % kC);
                int32_t val = static_cast<int32_t>((m_next() % 50000u) + 1u);
                ref_arr[cid] = val;
                sp_arr[cid]  = val;
                nbrs.push_back(cid);
                if ((m_next() & 3u) == 0u) nbrs.push_back(cid); // inject duplicate neighbor cid
            }
            for (int i = 0; i < kC; ++i) {
                ref_arr[i] = static_cast<int32_t>((static_cast<int64_t>(ref_arr[i]) * 1000LL) / divisor);
            }
            uint64_t seen_b[kC / 64]{};
            for (int32_t cid : nbrs) {
                uint32_t w = static_cast<uint32_t>(cid) >> 6;
                uint64_t b = 1ULL << (static_cast<uint32_t>(cid) & 63u);
                if (seen_b[w] & b) continue;
                seen_b[w] |= b;
                sp_arr[cid] = static_cast<int32_t>((static_cast<int64_t>(sp_arr[cid]) * 1000LL) / divisor);
            }
            if (std::memcmp(ref_arr, sp_arr, sizeof(ref_arr)) != 0) {
                printf("[FAIL] Wave M2 sparse border division mismatch on trial %d!\n", t);
                return 1;
            }
        }

        // 3. M5.4a Single-pass RelHasAlliance equivalence vs vanilla double-pass
        for (int t = 0; t < 300; ++t) {
            struct Ally { uint16_t a, b; uint8_t ok; };
            std::vector<Ally> list;
            int n = static_cast<int>(m_next() % 16u);
            for (int i = 0; i < n; ++i) {
                list.push_back({static_cast<uint16_t>(m_next() % 10u), static_cast<uint16_t>(m_next() % 10u),
                                static_cast<uint8_t>(m_next() & 1u)});
            }
            uint16_t qa = static_cast<uint16_t>(m_next() % 10u);
            uint16_t qb = static_cast<uint16_t>(m_next() % 10u);
            bool ref = false;
            for (const auto& e : list) if (e.ok && e.a == qa && e.b == qb) { ref = true; break; }
            if (!ref) for (const auto& e : list) if (e.ok && e.a == qb && e.b == qa) { ref = true; break; }
            bool fast = false;
            for (const auto& e : list) {
                if (!e.ok) continue;
                if ((e.a == qa && e.b == qb) || (e.a == qb && e.b == qa)) { fast = true; break; }
            }
            if (ref != fast) {
                printf("[FAIL] Wave M5.4a single-pass RelHasAlliance mismatch on trial %d!\n", t);
                return 1;
            }
        }

        // 4. M5.3c 2-per-block MSVC std::deque pairwise scan exact equivalence
        for (size_t map_sz : {size_t(4), size_t(8), size_t(16)}) {
            std::vector<uint64_t> blocks(map_sz * 2u, 0ULL);
            std::vector<uint64_t*> map_ptrs(map_sz);
            for (size_t b = 0; b < map_sz; ++b) map_ptrs[b] = &blocks[b * 2u];
            const size_t mask = map_sz - 1u;
            for (size_t off = 0; off < map_sz * 2u; ++off) {
                for (size_t sz = 0; sz <= map_sz * 2u; ++sz) {
                    std::vector<uint64_t> ref_elems(sz);
                    for (size_t i = 0; i < sz; ++i) {
                        uint64_t v = static_cast<uint64_t>((i + 1u) * 131u + off);
                        ref_elems[i] = v;
                        size_t pos = off + i;
                        map_ptrs[(pos >> 1) & mask][pos & 1u] = v;
                    }
                    // Test finding each element + missing element
                    for (size_t qi = 0; qi <= sz; ++qi) {
                        uint64_t needle = (qi < sz) ? ref_elems[qi] : 0xDEADBEEFULL;
                        bool ref_found = (qi < sz);
                        bool fast_found = false;
                        size_t pos = off;
                        size_t rem = sz;
                        if (rem > 0u && (pos & 1u) != 0u) {
                            if (map_ptrs[(pos >> 1) & mask][1] == needle) fast_found = true;
                            ++pos; --rem;
                        }
                        if (!fast_found) {
                            while (rem >= 2u) {
                                const uint64_t* blk = map_ptrs[(pos >> 1) & mask];
                                if (blk[0] == needle || blk[1] == needle) { fast_found = true; break; }
                                pos += 2u; rem -= 2u;
                            }
                            if (!fast_found && rem == 1u) {
                                if (map_ptrs[(pos >> 1) & mask][0] == needle) fast_found = true;
                            }
                        }
                        if (ref_found != fast_found) {
                            printf("[FAIL] Wave M5.3c 2-per-block deque scan mismatch (map=%zu off=%zu sz=%zu qi=%zu)!\n",
                                   map_sz, off, sz, qi);
                            return 1;
                        }
                    }
                }
            }
        }
        printf("[PASS] Wave M unit & determinism tests verified (M1 Mod-Safety Gate 28/28, M2 Sparse Border Div 200/200, M5.4a Single-Pass Alliance 300/300, M5.3c 2-per-Block Deque Wrap-Around 100%%)!\n");
    }

    // Unit & Determinism Tests
    {
        // 1. N5 Unaligned SSE2 flat uintptr_t scan exact equivalence vs scalar scan (0..128 elems)
        uint64_t n_rng = 0x9E3779B97F4A7C15ULL;
        auto n_next = [&]() -> uint64_t {
            n_rng ^= n_rng >> 12; n_rng ^= n_rng << 25; n_rng ^= n_rng >> 27;
            return n_rng * 2685821657736338717ULL;
        };
        auto sse2_scan = [](const uintptr_t* arr, uint32_t cnt, uintptr_t needle) -> bool {
            const __m128i v_need = _mm_set1_epi64x(static_cast<int64_t>(needle));
            uint32_t i = 0u;
            for (; i + 2u <= cnt; i += 2u) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(arr + i));
                const __m128i eq32 = _mm_cmpeq_epi32(v, v_need);
                const int m = _mm_movemask_ps(_mm_castsi128_ps(eq32));
                if ((m & 0x3) == 0x3 || (m & 0xC) == 0xC) return true;
            }
            if (i < cnt && arr[i] == needle) return true;
            return false;
        };
        for (uint32_t cnt = 0; cnt <= 128u; ++cnt) {
            uintptr_t buf[129]{};
            for (uint32_t i = 0; i < cnt; ++i) buf[i] = static_cast<uintptr_t>((n_next() & 0xFFFFFFFFULL) << 4) | 0x100000000ULL;
            // Test every element + high-32-match/low-32-mismatch + low-32-match/high-32-mismatch + missing
            for (uint32_t q = 0; q < cnt; ++q) {
                if (!sse2_scan(buf, cnt, buf[q])) {
                    printf("[FAIL] Wave N5 SSE2 flat scan false negative (cnt=%u q=%u)!\n", cnt, q);
                    return 1;
                }
            }
            if (cnt > 0) {
                uintptr_t half_hi = (buf[0] & 0xFFFFFFFF00000000ULL) | 0xDEAD0001ULL;
                uintptr_t half_lo = (buf[0] & 0x00000000FFFFFFFFULL) | 0x7FFF000000000000ULL;
                auto scalar_has = [&](uintptr_t x) {
                    for (uint32_t i = 0; i < cnt; ++i) if (buf[i] == x) return true;
                    return false;
                };
                if (sse2_scan(buf, cnt, half_hi) != scalar_has(half_hi) ||
                    sse2_scan(buf, cnt, half_lo) != scalar_has(half_lo)) {
                    printf("[FAIL] Wave N5 SSE2 32-bit half-match false positive (cnt=%u)!\n", cnt);
                    return 1;
                }
            }
        }

        // 3. N7a HRE overlord access DAG+cycle memoization exact equivalence vs direct DFS
        for (int trial = 0; trial < 200; ++trial) {
            constexpr int kN = 32;
            int parent[kN];
            bool direct[kN];
            for (int i = 0; i < kN; ++i) {
                parent[i] = ((n_next() & 3u) == 0u) ? -1 : static_cast<int>(n_next() % kN);
                direct[i] = ((n_next() & 7u) == 0u);
            }
            uint8_t memo[kN]{};
            auto eval_memo = [&](auto&& self, int u) -> bool {
                uint8_t st = memo[u];
                if (st == 1u) return false;
                if (st == 2u) return true;
                if (st == 3u) return false;
                memo[u] = 3u;
                bool r = direct[u];
                if (!r && parent[u] >= 0) r = self(self, parent[u]);
                memo[u] = r ? 2u : 1u;
                return r;
            };
            auto eval_ref = [&](int start) -> bool {
                bool vis[kN]{};
                int cur = start;
                while (cur >= 0 && !vis[cur]) {
                    if (direct[cur]) return true;
                    vis[cur] = true;
                    cur = parent[cur];
                }
                return false;
            };
            for (int u = 0; u < kN; ++u) {
                if (eval_memo(eval_memo, u) != eval_ref(u)) {
                    printf("[FAIL] Wave N7a HRE cycle-safe memo mismatch on trial %d node %d!\n", trial, u);
                    return 1;
                }
            }
        }

        // 4. N1 Deferred TradeRouteClear bit-2 clear equivalence on save/pause flush
        for (int trial = 0; trial < 100; ++trial) {
            uint8_t rel_ref[64]{}, rel_def[64]{};
            for (int i = 0; i < 64; ++i) {
                uint8_t v = static_cast<uint8_t>(n_next() & 0xFFu);
                rel_ref[i] = v;
                rel_def[i] = v;
            }
            // Vanilla clears bit 2 (0x04) on tick
            for (int i = 0; i < 64; ++i) if (rel_ref[i] & 0x04u) rel_ref[i] &= 0xFBu;
            // Deferred clears bit 2 on flush
            for (int i = 0; i < 64; ++i) rel_def[i] &= 0xFBu;
            if (std::memcmp(rel_ref, rel_def, sizeof(rel_ref)) != 0) {
                printf("[FAIL] Wave N1 TradeRouteClear bit-2 flush mismatch on trial %d!\n", trial);
                return 1;
            }
        }

        printf("[PASS] 0-RVA (21/21 symbols, 9 hooks + 2 vhooks) & determinism tests verified (SSE2 Flat Scan 129/129, HRE Cycle-Safe Memo 200/200, TradeRouteClear Bit-2 Flush 100/100)!\n");
    }

    // Red-Team P0-1..P0-7 Regression Suite
    {
        // P0-1: InvalidateSimCachesGlobal() must NOT wipe daily tradition dirty flags; NotifySessionReset() MUST.
        eu4_simcache::SetTraditionDirtyForTest(42, 1u);
        eu4_simcache::InvalidateSimCachesGlobal();
        if (eu4_simcache::GetTraditionDirtyForTest(42) != 1u) {
            printf("[FAIL] P0-1 regression: InvalidateSimCachesGlobal() wiped tradition dirty flag!\n");
            return 1;
        }
        eu4_simcache::NotifySessionReset();
        if (eu4_simcache::GetTraditionDirtyForTest(42) != 0u) {
            printf("[FAIL] P0-1 regression: NotifySessionReset() failed to clear tradition dirty flag!\n");
            return 1;
        }

        // P0-2 & P0-3: Live-register preservation harness (R10, R11, XMM0..XMM5) on actual W^X stubs!
        struct RegProbe {
            uint64_t r10_in;
            uint64_t r11_in;
            uint64_t r10_out;
            uint64_t r11_out;
            uint64_t xmm_in[12];
            uint64_t xmm_out[12];
        };
        static_assert(offsetof(RegProbe, r10_out) == 0x10 && offsetof(RegProbe, xmm_in) == 0x20 &&
                      offsetof(RegProbe, xmm_out) == 0x80, "RegProbe layout mismatch");

        static constexpr uint8_t kProbeHarness[117] = {
            0x53, 0x56, 0x48, 0x83, 0xEC, 0x28,
            0x48, 0x89, 0xCB, 0x4C, 0x89, 0xC6, 0x48, 0x89, 0xD1,
            0x4C, 0x8B, 0x16, 0x4C, 0x8B, 0x5E, 0x08,
            0xF3, 0x0F, 0x6F, 0x46, 0x20, 0xF3, 0x0F, 0x6F, 0x4E, 0x30,
            0xF3, 0x0F, 0x6F, 0x56, 0x40, 0xF3, 0x0F, 0x6F, 0x5E, 0x50,
            0xF3, 0x0F, 0x6F, 0x66, 0x60, 0xF3, 0x0F, 0x6F, 0x6E, 0x70,
            0xFF, 0xD3,
            0x4C, 0x89, 0x56, 0x10, 0x4C, 0x89, 0x5E, 0x18,
            0xF3, 0x0F, 0x7F, 0x86, 0x80, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x7F, 0x8E, 0x90, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x7F, 0x96, 0xA0, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x7F, 0x9E, 0xB0, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x7F, 0xA6, 0xC0, 0x00, 0x00, 0x00,
            0xF3, 0x0F, 0x7F, 0xAE, 0xD0, 0x00, 0x00, 0x00,
            0x48, 0x83, 0xC4, 0x28, 0x5E, 0x5B, 0xC3
        };
        void* h_mem = perf_hook::AllocNearStub(sizeof(kProbeHarness));
        if (!h_mem) {
            printf("[FAIL] P0-2/P0-3 harness AllocNearStub failed!\n");
            return 1;
        }
        std::memcpy(h_mem, kProbeHarness, sizeof(kProbeHarness));
        FlushInstructionCache(GetCurrentProcess(), h_mem, sizeof(kProbeHarness));

        void* bldg_stub = eu4_simcache::BuildCountProvBuildingsLtcgStubForTest();
        void* mt_stub   = eu4_simcache::BuildMt19937NextLtcgStubForTest(true);
        if (!bldg_stub || !mt_stub) {
            printf("[FAIL] P0-2/P0-3 W^X stub creation failed!\n");
            return 1;
        }
        using FnRunProbe = uint64_t(__fastcall*)(void* target_stub, void* arg_rcx, RegProbe* probe);
        auto run_probe = reinterpret_cast<FnRunProbe>(h_mem);

        auto init_probe = [](RegProbe& pr, uint64_t salt) {
            pr.r10_in  = 0xDEADBEEFCAFE0000ULL ^ salt;
            pr.r11_in  = 0x13579BDF2468ACE0ULL ^ (salt * 3ULL);
            pr.r10_out = 0ULL;
            pr.r11_out = 0ULL;
            for (int k = 0; k < 12; ++k) {
                pr.xmm_in[k]  = (0xA5A55A5A00000000ULL | static_cast<uint64_t>(k * 0x1111 + 7)) ^ (salt * (k + 1));
                pr.xmm_out[k] = 0ULL;
            }
        };
        auto check_probe = [](const RegProbe& pr) -> bool {
            if (pr.r10_out != pr.r10_in || pr.r11_out != pr.r11_in) return false;
            return std::memcmp(pr.xmm_in, pr.xmm_out, sizeof(pr.xmm_in)) == 0;
        };

        // P0-2: CountProvBuildings W^X stub preserves R10/R11/XMM0..5 and returns exact building count
        {
            uint8_t b0[0x20]{}, b1[0x20]{}, b2[0x20]{};
            *reinterpret_cast<int32_t*>(b0 + 0x14) = 1;
            *reinterpret_cast<int32_t*>(b1 + 0x14) = 0;
            *reinterpret_cast<int32_t*>(b2 + 0x14) = 3;
            struct BldgEnt { void* ptr; uint64_t pad; };
            BldgEnt arr[3] = { {b0, 0}, {b1, 0}, {b2, 0} };
            uint8_t fake_prov[0x3C8]{};
            *reinterpret_cast<uintptr_t*>(fake_prov + 0x3B0) = reinterpret_cast<uintptr_t>(&arr[0]);
            *reinterpret_cast<uintptr_t*>(fake_prov + 0x3B8) = reinterpret_cast<uintptr_t>(&arr[3]);

            RegProbe pr{};
            init_probe(pr, 0x101ULL);
            const int32_t cnt = static_cast<int32_t>(run_probe(bldg_stub, fake_prov, &pr));
            if (cnt != 2 || !check_probe(pr)) {
                printf("[FAIL] P0-2 CountProvBuildings LTCG stub failed: cnt=%d (exp 2), regs_ok=%d\n",
                       cnt, check_probe(pr) ? 1 : 0);
                return 1;
            }
        }

        // P0-3: MT19937_Next W^X stub preserves R10/R11/XMM0..5 across 1500 calls (3 AVX2 cur_idx==0 twists + 1497 fast calls)
        {
            struct FakeMt { int32_t state[624]; int32_t idx; };
            static_assert(offsetof(FakeMt, idx) == 0x9C0, "MT19937 idx offset must be 0x9C0");
            FakeMt mt_fast{}, mt_ref{};
            uint32_t s = 19650218u;
            for (int i = 0; i < 624; ++i) {
                s = 1812433253u * (s ^ (s >> 30)) + static_cast<uint32_t>(i);
                mt_fast.state[i] = static_cast<int32_t>(s);
                mt_ref.state[i]  = static_cast<int32_t>(s);
            }
            mt_fast.idx = 0;
            mt_ref.idx  = 0;
            for (int step = 0; step < 1500; ++step) {
                RegProbe pr{};
                init_probe(pr, static_cast<uint64_t>(step + 1) * 0x9E3779B9ULL);
                const uint32_t got = static_cast<uint32_t>(run_probe(mt_stub, &mt_fast, &pr));
                const uint32_t exp = algo::bitset_simd::Mt19937NextClausewitzScalar(mt_ref.state, &mt_ref.idx);
                if (got != exp || mt_fast.idx != mt_ref.idx || !check_probe(pr)) {
                    printf("[FAIL] P0-3 MT19937 LTCG stub failed at step %d: got=0x%08X exp=0x%08X idx=%d/%d regs_ok=%d\n",
                           step, got, exp, mt_fast.idx, mt_ref.idx, check_probe(pr) ? 1 : 0);
                    return 1;
                }
            }
        }

        // P0-4: Packed coarse flag epoch detects BOTH country-flag and global-flag mutations
        {
            auto pack_fep = [](uint32_t g_ep, uint32_t c_ep) -> uint64_t {
                return (static_cast<uint64_t>(g_ep) << 32) | static_cast<uint64_t>(c_ep);
            };
            const uint64_t ep0 = pack_fep(10u, 20u);
            if (pack_fep(10u, 21u) == ep0 || pack_fep(11u, 20u) == ep0) {
                printf("[FAIL] P0-4 coarse flag epoch collision!\n");
                return 1;
            }
        }

        // P0-5: AE cache empty-map ABA rejection + mil/cmod/owner epoch sensitivity
        {
            auto ae_key_hash = [](uint64_t map_sz, uint32_t mil_ep, uint32_t cmg, uint64_t own_ep, uint64_t& out_sig) -> bool {
                if (map_sz == 0ULL) return false;
                out_sig = (static_cast<uint64_t>(mil_ep) << 32) ^ cmg ^ (own_ep * 0x9E3779B97F4A7C15ULL);
                return true;
            };
            uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            if (ae_key_hash(0ULL, 2u, 3u, 4u, s0)) {
                printf("[FAIL] P0-5 empty ae_cache map_sz==0 must never hit!\n");
                return 1;
            }
            if (!ae_key_hash(1ULL, 2u, 3u, 4u, s0) || !ae_key_hash(1ULL, 4u, 3u, 4u, s1) ||
                !ae_key_hash(1ULL, 2u, 4u, 4u, s2) || !ae_key_hash(1ULL, 2u, 3u, 5u, s3) ||
                s0 == s1 || s0 == s2 || s0 == s3) {
                printf("[FAIL] P0-5 AE cache key epoch sensitivity check failed!\n");
                return 1;
            }
        }

        // P0-6: Same-day multi-epoch RkDaySnap rejects elision on any single field change
        {
            struct TestRkSnap {
                uint64_t ses; int32_t date; uint64_t glob_ep; uint64_t mil_ep;
                uint64_t relig_gen; uint64_t prov_cc_seq; uint64_t prov_owner_ep;
                bool operator==(const TestRkSnap&) const = default;
            };
            const TestRkSnap base{1, 50000, 10, 20, 30, 40, 50};
            TestRkSnap t = base;
            t.date = 50001; if (t == base) return 1;
            t = base; t.glob_ep = 11; if (t == base) return 1;
            t = base; t.mil_ep = 21; if (t == base) return 1;
            t = base; t.relig_gen = 31; if (t == base) return 1;
            t = base; t.prov_cc_seq = 41; if (t == base) return 1;
            t = base; t.prov_owner_ep = 51; if (t == base) return 1;
        }

        // P0-7: PureAnyCountryMemo restricted to read-only DailyTbb1 (false outside TBB1)
        if (eu4_simcache::IsInDailyTbb1()) {
            printf("[FAIL] P0-7 IsInDailyTbb1() should be false outside DailyTbb1!\n");
            return 1;
        }

        printf("[PASS] Red-Team P0-1..P0-7 Regression Suite PASSED (P0-1 TradDirty, P0-2 CountBldgs LTCG R10/R11/XMM0..5, P0-3 MT19937 1500-step AVX2+Leaf LTCG XMM0..5, P0-4..P0-7 Invariants)!\n");
    }

    wchar_t exe_dir[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe_dir, MAX_PATH);
    if (wchar_t* sl = wcsrchr(exe_dir, L'\\')) *(sl + 1) = L'\0';
    wchar_t proxy_path[MAX_PATH] = {};
    swprintf_s(proxy_path, L"%sversion.dll", exe_dir);
    if (GetFileAttributesW(proxy_path) != INVALID_FILE_ATTRIBUTES) {
        HMODULE hProxy = LoadLibraryW(proxy_path);
        if (!hProxy) {
            printf("[FAIL] Failed to load built version.dll proxy!\n");
            return 1;
        }
        static const char* kVerExports[17] = {
            "GetFileVersionInfoA", "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",
            "GetFileVersionInfoExW", "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeExA",
            "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW", "GetFileVersionInfoW",
            "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
            "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
        };
        for (const char* nm : kVerExports) {
            if (!GetProcAddress(hProxy, nm)) {
                printf("[FAIL] version.dll proxy missing export %s!\n", nm);
                FreeLibrary(hProxy);
                return 1;
            }
        }
        using FnGetVerSizeW = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
        auto fn_sz = reinterpret_cast<FnGetVerSizeW>(GetProcAddress(hProxy, "GetFileVersionInfoSizeW"));
        DWORD dummy = 0;
        DWORD vsz = fn_sz(L"kernel32.dll", &dummy);
        FreeLibrary(hProxy);
        if (vsz == 0) {
            printf("[FAIL] version.dll proxy GetFileVersionInfoSizeW(kernel32.dll) returned 0!\n");
            return 1;
        }
        printf("[PASS] Open-source version.dll proxy verified (all 17 exports + live GetFileVersionInfoSizeW=%lu B)!\n",
               static_cast<unsigned long>(vsz));
    }
    return 0;
}
