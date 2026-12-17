#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include "parser_accel.h"
#include "parser_simd_avx2.h"
#include "umbra_map.h"
#include "fixed_point.h"
#include "physfs_vfs_cache.h"
#include "startup_prefetch.h"
#include "metascript_expander.h"
#include "eu4_rvas.h"
#include "eu4_version.h"
#include "hook_util.h"
#include "async_log.h"
#include "compat_shield.h"
#include "sim_cache.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace eu4_parser {

namespace {

ParserConfig g_cfg{};
uintptr_t    g_eu4_base = 0;
bool         g_lexer_installed = false;
bool         g_fixed_installed = false;
bool         g_vfs_installed   = false;
bool         g_vfs_open_installed = false;
bool         g_vfs_exists_installed = false;
bool         g_checksum_installed = false;
bool         g_checksum_defer_installed = false;
bool         g_meta_installed  = false;
bool         g_isspace_is_ascii_std = false;
algo::text_simd::SimdLevel g_simd_level = algo::text_simd::SimdLevel::Scalar;

using PhysfsStat     = ckit::vfs::PhysfsStat;
using MetaCondEntry  = ckit::meta::MetaCondEntry;
using MetaParamEntry = ckit::meta::MetaParamEntry;
using MetaArgPair    = ckit::meta::MetaArgPair;

using FnLexerGnt        = int32_t(__fastcall*)(void* lexer);
using FnQuotedStr       = void(__fastcall*)(void* stream, void* tok_field);
using FnTokenLookup     = void*(__fastcall*)(void* token_map, const char* key);
using FnReadFixed       = bool(__fastcall*)(const void* token, int32_t* out_val);
using FnCrtIsspace      = int(__cdecl*)(int ch);
using FnPhysfsStat      = int(__fastcall*)(const char* fname, PhysfsStat* st, int follow_sym);
using FnPhysfsOpenRead  = HANDLE(__fastcall*)(const char* fname, DWORD access, DWORD creation);
using FnPhysfsExists    = int(__fastcall*)(const char* fname);
using FnPhysfsReadBytes = int64_t(__fastcall*)(void* physfs_file, void* buf, uint32_t obj_sz, uint32_t obj_cnt);
using FnMd5Update       = void(__fastcall*)(void* md5_ctx, const void* data, uint32_t len);
using FnChecksumHash    = int64_t(__fastcall*)(void** file_ptr, void* hasher);
using FnChecksumInvoke  = void(__fastcall*)(void* buffer);
using FnDatabaseLoad    = void(__fastcall*)(void* app);
using FnMenuChecksumPoll = bool(__fastcall*)(void* app);
using FnPhysfsFtToUnix  = int64_t(__fastcall*)(const FILETIME* ft);
using FnPhysfsSetErr    = void(__fastcall*)(int32_t err);
using FnPhysfsWinErrMap = int32_t(__fastcall*)(uint32_t win_err);
using FnMsvcStrAssign   = eu4::MsvcString*(__fastcall*)(eu4::MsvcString* dst, const char* src, size_t len);
using FnMetaCond        = void(__fastcall*)(const void* meta, eu4::MsvcString* out_str, const void* args_vec);
using FnMetaParam       = void(__fastcall*)(const void* meta, eu4::MsvcString* out_str, const void* args_vec, const void* params_vec);

FnLexerGnt        g_orig_lexer_gnt       = nullptr;
FnQuotedStr       g_fn_quoted_str        = nullptr;
FnTokenLookup     g_fn_token_lookup      = nullptr;
FnReadFixed       g_orig_read_fixed      = nullptr;
FnCrtIsspace      g_fn_crt_isspace       = nullptr;
FnPhysfsStat      g_orig_physfs_stat     = nullptr;
FnPhysfsOpenRead  g_orig_physfs_open     = nullptr;
FnChecksumInvoke  g_orig_checksum_invoke = nullptr;
FnDatabaseLoad    g_orig_database_load   = nullptr;
FnMenuChecksumPoll g_orig_menu_checksum  = nullptr;
HANDLE            g_db_load_done_evt     = nullptr;
std::atomic<uint32_t> g_checksum_inflight{0};
std::atomic<bool> g_menu_checksum_logged{false};
LARGE_INTEGER     g_checksum_qpc_freq{};

void __fastcall DetourChecksumTaskInvoke(void* buffer) {
    g_checksum_inflight.fetch_add(1u, std::memory_order_acq_rel);
    struct InflightGuard {
        ~InflightGuard() noexcept { g_checksum_inflight.fetch_sub(1u, std::memory_order_release); }
    } inflight_guard;
    LARGE_INTEGER t0{}, t1{}, t2{};
    QueryPerformanceCounter(&t0);
    DWORD wait_res = WAIT_OBJECT_0;
    if (g_db_load_done_evt) {
        wait_res = WaitForSingleObject(g_db_load_done_evt, 120000u);
    }
    QueryPerformanceCounter(&t1);
    g_orig_checksum_invoke(buffer);
    QueryPerformanceCounter(&t2);
    if (g_checksum_qpc_freq.QuadPart > 0) {
        const double inv_ms = 1000.0 / static_cast<double>(g_checksum_qpc_freq.QuadPart);
        const double wait_ms = static_cast<double>(t1.QuadPart - t0.QuadPart) * inv_ms;
        const double run_ms  = static_cast<double>(t2.QuadPart - t1.QuadPart) * inv_ms;
        char msg[192];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "  [ChecksumDefer] waited=%.1f ms%s, hashed=%.1f ms",
                    wait_ms, (wait_res == WAIT_TIMEOUT) ? " (TIMEOUT)" : "", run_ms);
        eng::log::AppendLinePath(g_cfg.log_path, msg);
    }
}

void __fastcall DetourDatabaseLoad(void* app) {
    g_orig_database_load(app);
    if (g_db_load_done_evt) {
        SetEvent(g_db_load_done_evt);
    }
}

bool __fastcall DetourMenuChecksumPoll(void* app) {
    const bool ready = g_orig_menu_checksum(app);
    if (ready && !g_menu_checksum_logged.exchange(true, std::memory_order_acq_rel)) {
        eng::log::AppendLinePath(g_cfg.log_path, "  [ChecksumDefer] Main menu acquired startup checksum.");
    }
    return ready;
}
FnPhysfsExists    g_orig_physfs_exists   = nullptr;
FnChecksumHash    g_orig_checksum_hash   = nullptr;
FnPhysfsReadBytes g_fn_physfs_read_bytes = nullptr;
FnMd5Update       g_fn_md5_update        = nullptr;
FnPhysfsFtToUnix  g_fn_physfs_ft_to_unix = nullptr;
FnPhysfsSetErr    g_fn_physfs_set_err    = nullptr;
FnPhysfsWinErrMap g_fn_physfs_win_err    = nullptr;
FnMsvcStrAssign   g_fn_str_assign        = nullptr;
FnMetaCond        g_orig_meta_cond       = nullptr;
FnMetaParam       g_orig_meta_param      = nullptr;

uint8_t g_isspace_lut[256]{};
uint8_t g_stop_lut[256]{};
uint8_t g_punct_tok[256]{};

using eng::algo::RapidMix;
using eng::algo::HashLowerAscii64;
using eng::algo::HashStringView64;

constexpr uint32_t kTokHashSize   = 524288u;
constexpr uint32_t kTokHashMask   = kTokHashSize - 1u;
constexpr size_t   kTokArenaBytes = 16u * 1024u * 1024u;

using TokHashSlot = eng::algo::AtomicUmbraSlot;

struct TokTable {
    TokHashSlot*          slots = nullptr;
    char*                 arena = nullptr;
    size_t                arena_used = 1;
    std::atomic<uint32_t> entries{0};
    std::atomic<bool>     incomplete{false};

    TokTable() {
        slots = new TokHashSlot[kTokHashSize]();
        arena = new char[kTokArenaBytes];
        arena[0] = '\0';
        arena_used = 1;
    }
    ~TokTable() {
        delete[] slots;
        delete[] arena;
    }
};

SRWLOCK                 g_tok_build_lock = SRWLOCK_INIT;
std::atomic<TokTable*>  g_active_tok_tbl{nullptr};
std::atomic<uint32_t>   g_tok_synced_dyn{0};
std::atomic<uintptr_t>  g_tok_synced_beg{0};
std::atomic<uint64_t>   g_tok_synced_ses{0};
const void*             g_tok_synced_first    = nullptr;
const void*             g_tok_synced_last     = nullptr;
uint64_t                g_tok_synced_first_fp = 0;
uint64_t                g_tok_synced_last_fp  = 0;
std::vector<TokTable*>  g_retired_tok_tbls;

inline uint64_t ComputeCTokenFp(const void* ctok_void) {
    if (!ctok_void) return 0;
    const auto* ctok = reinterpret_cast<const uint8_t*>(ctok_void);
    int32_t tid = *reinterpret_cast<const int32_t*>(ctok);
    const char* nm = reinterpret_cast<const char*>(ctok + 4);
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < 64 && nm[i] != '\0'; ++i) {
        h ^= static_cast<uint8_t>(nm[i]);
        h *= 1099511628211ULL;
    }
    return (h ^ (static_cast<uint64_t>(static_cast<uint32_t>(tid)) << 32)) | 1ULL;
}

std::atomic<uint32_t>   g_last_probed_dll_epoch{0};

std::atomic<uint64_t> g_lexer_calls{0};
std::atomic<uint64_t> g_lexer_fast_hits{0};
std::atomic<uint64_t> g_lexer_qstr_hits{0};
std::atomic<uint64_t> g_lexer_unicode_fallbacks{0};
std::atomic<uint64_t> g_lexer_tok_lookups{0};
std::atomic<uint64_t> g_fixed_calls{0};
std::atomic<uint64_t> g_fixed_fast_hits{0};
std::atomic<uint64_t> g_tok_verified{0};
std::atomic<uint64_t> g_tok_mismatches{0};
std::atomic<uint32_t> g_tok_mismatch_logged{0};
std::atomic<uint64_t> g_fixed_verified{0};
std::atomic<uint64_t> g_fixed_mismatches{0};
std::atomic<uint32_t> g_fixed_mismatch_logged{0};
std::atomic<uint64_t> g_vfs_calls{0};
std::atomic<uint64_t> g_vfs_fast_hits{0};
std::atomic<uint64_t> g_vfs_neg_hits{0};
std::atomic<uint64_t> g_vfs_verified{0};
std::atomic<uint64_t> g_vfs_mismatches{0};
std::atomic<uint32_t> g_vfs_mismatch_logged{0};
std::atomic<uint64_t> g_meta_calls{0};
std::string g_eu4_dir_lower;
std::string g_userdir_lower;
eng::io::StartupPrefetchEngine g_startup_prefetch{16384u};
std::wstring                   g_prefetch_manifest_path;
uint64_t                       g_prefetch_playset_hash = 0u;
std::vector<std::wstring>      g_prefetch_pending_paths;
std::atomic<bool>              g_prefetch_launch_armed{false};
std::atomic<bool>              g_prefetch_learning{false};

uint64_t ComputePlaysetManifestHash() {
    uint64_t h = 14695981039346656037ULL;
    auto feed = [&](const void* ptr, size_t len) {
        const auto* b = static_cast<const uint8_t*>(ptr);
        for (size_t i = 0; i < len; ++i) {
            h ^= b[i];
            h *= 1099511628211ULL;
        }
    };
    if (!g_eu4_dir_lower.empty()) feed(g_eu4_dir_lower.data(), g_eu4_dir_lower.size());
    if (!g_userdir_lower.empty()) {
        std::string dlc_path = g_userdir_lower + "dlc_load.json";
        HANDLE hf = CreateFileA(dlc_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            char buf[4096];
            DWORD rd = 0;
            while (ReadFile(hf, buf, sizeof(buf), &rd, nullptr) && rd > 0) {
                feed(buf, rd);
            }
            CloseHandle(hf);
        }
    }
    return h ? h : 1ULL;
}

void PrepareStartupPrefetchManifest() {
    if (!g_cfg.log_path[0]) return;
    std::string log_str(g_cfg.log_path);
    const size_t slash = log_str.find_last_of("\\/");
    std::string dir_a = (slash != std::string::npos) ? log_str.substr(0, slash + 1) : std::string();
    std::string mpath_a = dir_a + "eu4_startup_manifest.bin";
    int wlen = MultiByteToWideChar(CP_ACP, 0, mpath_a.c_str(), -1, nullptr, 0);
    if (wlen <= 1) return;
    g_prefetch_manifest_path.assign(static_cast<size_t>(wlen - 1), L'\0');
    MultiByteToWideChar(CP_ACP, 0, mpath_a.c_str(), -1, g_prefetch_manifest_path.data(), wlen);

    g_prefetch_playset_hash = ComputePlaysetManifestHash();
    g_prefetch_pending_paths.clear();
    if (eng::io::StartupPrefetchEngine::load_manifest(
            g_prefetch_manifest_path, g_prefetch_playset_hash, g_prefetch_pending_paths) &&
        !g_prefetch_pending_paths.empty()) {
        g_startup_prefetch.stop_recording();
        g_prefetch_learning.store(false, std::memory_order_release);
        g_prefetch_launch_armed.store(true, std::memory_order_release);
    } else {
        g_startup_prefetch.reset_recording(true);
        g_prefetch_learning.store(true, std::memory_order_release);
        g_prefetch_launch_armed.store(false, std::memory_order_release);
    }
}

void MaybeLaunchDeferredPrefetch() {
    if (g_prefetch_launch_armed.exchange(false, std::memory_order_acq_rel)) {
        // Launches outside DllMain Loader Lock on the first post-attach VFS call.
        g_startup_prefetch.launch_prefetch(
            std::move(g_prefetch_pending_paths), 4u, 512ULL * 1024ULL * 1024ULL, nullptr);
    }
}
std::atomic<uint64_t> g_meta_fast_hits{0};
std::atomic<uint64_t> g_meta_verified{0};
std::atomic<uint64_t> g_meta_mismatches{0};
std::atomic<uint32_t> g_meta_mismatch_logged{0};
thread_local int32_t  t_in_lex_verify = 0;

ckit::vfs::PhysfsVfsCache g_vfs_cache;

#define PARSER_HOT_INC(atom_var) do { \
    thread_local uint32_t tl_p_ = 0; \
    if ((++tl_p_ & 255u) == 0u) (atom_var).fetch_add(256u, std::memory_order_relaxed); \
} while (0)

void AppendLog(const char* line) {
    eng::log::AppendLinePath(g_cfg.log_path, line);
}

void InitCharTables() {
    memset(g_isspace_lut, 0, sizeof(g_isspace_lut));
    memset(g_stop_lut, 0, sizeof(g_stop_lut));
    memset(g_punct_tok, 0, sizeof(g_punct_tok));

    bool all_ascii_std = true;
    for (int i = 0; i < 256; ++i) {
        int signed_c = static_cast<int>(static_cast<int8_t>(static_cast<uint8_t>(i)));
        uint8_t std_ws = (i == ' ' || (i >= 0x09 && i <= 0x0D)) ? 1u : 0u;
        if (g_fn_crt_isspace) {
            g_isspace_lut[i] = (g_fn_crt_isspace(signed_c) != 0) ? 1u : 0u;
        } else {
            g_isspace_lut[i] = std_ws;
        }
        if (g_isspace_lut[i] != std_ws) all_ascii_std = false;
    }
    g_isspace_is_ascii_std = all_ascii_std;

    static constexpr uint8_t kStops[12] = {'!', '"', '#', '(', ')', ',', ';', '<', '=', '>', '{', '}'};
    for (uint8_t c : kStops) g_stop_lut[c] = 1u;

    g_punct_tok['='] = 1u;
    g_punct_tok['"'] = 0xFFu;
    g_punct_tok['{'] = 3u;
    g_punct_tok['}'] = 4u;
    g_punct_tok['('] = 5u;
    g_punct_tok[')'] = 6u;
    g_punct_tok[','] = 8u;
    g_punct_tok['!'] = 0xFEu;
    g_punct_tok['#'] = 0xFEu;
    g_punct_tok[';'] = 0xFEu;
    g_punct_tok['>'] = 0xFDu;
    g_punct_tok['<'] = 0xFCu;
}

struct TstNode {
    void*    val;
    int8_t   ch;
    uint8_t  pad[7];
    TstNode* left;
    TstNode* right;
    TstNode* mid;
};

void WalkTst(const TstNode* node, std::string& prefix,
             std::vector<std::pair<std::string, int32_t>>& out) {
    if (!node) return;
    WalkTst(node->left, prefix, out);
    prefix.push_back(static_cast<char>(node->ch));
    if (node->val) {
        int32_t tid = *reinterpret_cast<const int32_t*>(node->val);
        if (tid > 0) out.emplace_back(prefix, tid);
    }
    WalkTst(node->mid, prefix, out);
    prefix.pop_back();
    WalkTst(node->right, prefix, out);
}

// Caller must hold g_tok_build_lock exclusively.
bool InsertTokenLocked(TokTable* tbl, const char* s, size_t len, int32_t tid) {
    if (!tbl || !s || len == 0 || tid <= 0) return false;
    if (len > 511) return false;
    if (tbl->entries.load(std::memory_order_relaxed) >= (kTokHashSize * 3u) / 4u ||
        tbl->arena_used + len + 1 >= kTokArenaBytes) {
        tbl->incomplete.store(true, std::memory_order_release);
        return false;
    }

    char lower_buf[512];
    bool has_non_ascii = false;
    uint64_t h = HashLowerAscii64(s, static_cast<uint32_t>(len), lower_buf, has_non_ascii);
    if (has_non_ascii) return false;

    uint32_t idx = static_cast<uint32_t>(h ^ (h >> 32)) & kTokHashMask;
    for (;;) {
        TokHashSlot& sl = tbl->slots[idx];
        int32_t cur = sl.tok_id.load(std::memory_order_relaxed);
        if (cur == 0) break;
        if (sl.hash == h && sl.len == len) {
            size_t plen = (len < 12u) ? len : 12u;
            if (memcmp(sl.prefix, lower_buf, plen) == 0 &&
                (len <= 12u || memcmp(tbl->arena + sl.str_off, lower_buf, len) == 0)) {
                sl.tok_id.store(tid, std::memory_order_release);
                return true;
            }
        }
        idx = (idx + 1u) & kTokHashMask;
    }

    uint32_t soff = 0;
    if (len > 12u) {
        soff = static_cast<uint32_t>(tbl->arena_used);
        memcpy(tbl->arena + tbl->arena_used, lower_buf, len);
        tbl->arena[tbl->arena_used + len] = '\0';
        tbl->arena_used += len + 1;
    }

    TokHashSlot& sl = tbl->slots[idx];
    sl.hash = h;
    memset(sl.prefix, 0, sizeof(sl.prefix));
    memcpy(sl.prefix, lower_buf, (len < 12u) ? len : 12u);
    sl.str_off = soff;
    sl.len     = static_cast<uint16_t>(len);
    sl.tok_id.store(tid, std::memory_order_release);
    tbl->entries.fetch_add(1u, std::memory_order_relaxed);
    return true;
}

__forceinline bool ReadDynTokensFast(uintptr_t& out_beg, uint32_t& out_cnt) {
    const auto* p_beg = reinterpret_cast<const volatile uintptr_t*>(g_eu4_base + eu4::RVA_g_DynTokensBeg);
    const auto* p_end = reinterpret_cast<const volatile uintptr_t*>(g_eu4_base + eu4::RVA_g_DynTokensEnd);
    uintptr_t b1 = *p_beg;
    uintptr_t e1 = *p_end;
    if (b1 == 0 && e1 == 0) {
        out_beg = 0;
        out_cnt = 0;
        return true;
    }
    if (!b1 || e1 < b1 || ((e1 - b1) & 7u) != 0u) return false;
    uintptr_t cnt = (e1 - b1) >> 3;
    if (cnt > 4000000u) return false;
    out_beg = b1;
    out_cnt = static_cast<uint32_t>(cnt);
    return true;
}

bool ReadDynTokensConsistent(uintptr_t& out_beg, uint32_t& out_cnt) {
    const auto* p_beg = reinterpret_cast<const volatile uintptr_t*>(g_eu4_base + eu4::RVA_g_DynTokensBeg);
    const auto* p_end = reinterpret_cast<const volatile uintptr_t*>(g_eu4_base + eu4::RVA_g_DynTokensEnd);
    uintptr_t b1 = *p_beg;
    _ReadBarrier();
    uintptr_t e1 = *p_end;
    _ReadBarrier();
    uintptr_t b2 = *p_beg;
    if (b1 != b2) return false;
    if (b1 == 0 && e1 == 0) {
        out_beg = 0;
        out_cnt = 0;
        return true;
    }
    if (!b1 || e1 < b1 || ((e1 - b1) & 7u) != 0u) return false;
    uintptr_t cnt = (e1 - b1) >> 3;
    if (cnt > 4000000u) return false;
    out_beg = b1;
    out_cnt = static_cast<uint32_t>(cnt);
    return true;
}

TokTable* BuildFreshTokenTableLocked(uintptr_t dbeg, uint32_t dcnt) {
    const auto* root = *reinterpret_cast<const TstNode* const*>(g_eu4_base + eu4::RVA_g_TokenMap + 8);
    if (!root) return nullptr;

    auto* tbl = new TokTable();
    std::vector<std::pair<std::string, int32_t>> entries;
    entries.reserve(8192);
    std::string prefix;
    prefix.reserve(128);
    WalkTst(root, prefix, entries);
    for (const auto& kv : entries) {
        InsertTokenLocked(tbl, kv.first.data(), kv.first.size(), kv.second);
    }
    if (dbeg && dcnt > 0) {
        const auto* arr = reinterpret_cast<const uint8_t* const*>(dbeg);
        for (uint32_t i = 0; i < dcnt; ++i) {
            const uint8_t* ctok = arr[i];
            if (!ctok) continue;
            int32_t tid = *reinterpret_cast<const int32_t*>(ctok);
            const char* nm = reinterpret_cast<const char*>(ctok + 4);
            InsertTokenLocked(tbl, nm, strlen(nm), tid);
        }
    }
    return tbl;
}

__declspec(noinline) void SyncTokenHashTable() {
    if (*reinterpret_cast<const uint8_t*>(g_eu4_base + eu4::RVA_g_TokenTableInit) == 0) return;

    AcquireSRWLockExclusive(&g_tok_build_lock);
    uintptr_t dbeg = 0;
    uint32_t  dcnt = 0;
    if (!ReadDynTokensConsistent(dbeg, dcnt)) {
        ReleaseSRWLockExclusive(&g_tok_build_lock);
        return;
    }

    const uint64_t cur_ses = eu4_simcache::GetSessionEpoch();
    TokTable* cur_tbl = g_active_tok_tbl.load(std::memory_order_relaxed);
    if (!cur_tbl) {
        TokTable* fresh = BuildFreshTokenTableLocked(dbeg, dcnt);
        if (fresh) {
            const auto* arr = dbeg ? reinterpret_cast<const void* const*>(dbeg) : nullptr;
            g_tok_synced_first    = (arr && dcnt > 0) ? arr[0] : nullptr;
            g_tok_synced_last     = (arr && dcnt > 0) ? arr[dcnt - 1] : nullptr;
            g_tok_synced_first_fp = ComputeCTokenFp(g_tok_synced_first);
            g_tok_synced_last_fp  = ComputeCTokenFp(g_tok_synced_last);
            g_active_tok_tbl.store(fresh, std::memory_order_release);
            g_tok_synced_beg.store(dbeg, std::memory_order_release);
            g_tok_synced_dyn.store(dcnt, std::memory_order_release);
            g_tok_synced_ses.store(cur_ses, std::memory_order_release);
            char buf[180];
            sprintf_s(buf, "  [Parser " EU4_PERF_VERSION_TAG "] Built Umbra-12B O(1) TokenMap: %u keywords (dyn=%u) in %u slots",
                      fresh->entries.load(std::memory_order_relaxed), dcnt, kTokHashSize);
            AppendLog(buf);
        }
    } else {
        uint32_t  synced     = g_tok_synced_dyn.load(std::memory_order_relaxed);
        uintptr_t synced_beg = g_tok_synced_beg.load(std::memory_order_relaxed);
        uint64_t  synced_ses = g_tok_synced_ses.load(std::memory_order_relaxed);
        const auto* arr_v = dbeg ? reinterpret_cast<const void* const*>(dbeg) : nullptr;
        bool same_prefix = (cur_ses == synced_ses) && (dcnt >= synced) && (synced == 0 ||
            (arr_v != nullptr && arr_v[0] != nullptr && arr_v[synced - 1] != nullptr &&
             arr_v[0] == g_tok_synced_first && arr_v[synced - 1] == g_tok_synced_last &&
             ComputeCTokenFp(arr_v[0]) == g_tok_synced_first_fp &&
             ComputeCTokenFp(arr_v[synced - 1]) == g_tok_synced_last_fp));
        if (same_prefix && dcnt > synced) {
            const auto* arr = reinterpret_cast<const uint8_t* const*>(dbeg);
            for (uint32_t i = synced; i < dcnt; ++i) {
                const uint8_t* ctok = arr[i];
                if (!ctok) continue;
                int32_t tid = *reinterpret_cast<const int32_t*>(ctok);
                const char* nm = reinterpret_cast<const char*>(ctok + 4);
                InsertTokenLocked(cur_tbl, nm, strlen(nm), tid);
            }
            if (arr_v && dcnt > 0) {
                g_tok_synced_first    = arr_v[0];
                g_tok_synced_last     = arr_v[dcnt - 1];
                g_tok_synced_first_fp = ComputeCTokenFp(g_tok_synced_first);
                g_tok_synced_last_fp  = ComputeCTokenFp(g_tok_synced_last);
            }
            g_tok_synced_beg.store(dbeg, std::memory_order_release);
            g_tok_synced_dyn.store(dcnt, std::memory_order_release);
            g_tok_synced_ses.store(cur_ses, std::memory_order_release);
        } else if (same_prefix && dcnt == synced && dbeg != synced_beg) {
            g_tok_synced_beg.store(dbeg, std::memory_order_release);
        } else if (!same_prefix) {
            TokTable* fresh = BuildFreshTokenTableLocked(dbeg, dcnt);
            if (fresh) {
                g_tok_synced_first    = (arr_v && dcnt > 0) ? arr_v[0] : nullptr;
                g_tok_synced_last     = (arr_v && dcnt > 0) ? arr_v[dcnt - 1] : nullptr;
                g_tok_synced_first_fp = ComputeCTokenFp(g_tok_synced_first);
                g_tok_synced_last_fp  = ComputeCTokenFp(g_tok_synced_last);
                g_active_tok_tbl.store(fresh, std::memory_order_release);
                g_tok_synced_beg.store(dbeg, std::memory_order_release);
                g_tok_synced_dyn.store(dcnt, std::memory_order_release);
                g_tok_synced_ses.store(cur_ses, std::memory_order_release);
                g_retired_tok_tbls.push_back(cur_tbl);
                char buf[180];
                sprintf_s(buf, "  [Parser " EU4_PERF_VERSION_TAG "] Dynamic tokens reset (%u -> %u); rebuilt TokenMap (%u entries) cleanly!",
                          synced, dcnt, fresh->entries.load(std::memory_order_relaxed));
                AppendLog(buf);
            }
        }
    }
    ReleaseSRWLockExclusive(&g_tok_build_lock);
}

__forceinline int32_t FastTokenLookupId(const char* key, uint32_t len) {
    uintptr_t dbeg = 0;
    uint32_t  dcnt = 0;
    if (!ReadDynTokensFast(dbeg, dcnt)) {
        void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), key);
        return p ? *reinterpret_cast<const int32_t*>(p) : 0;
    }

    uint32_t  synced     = g_tok_synced_dyn.load(std::memory_order_acquire);
    uintptr_t synced_beg = g_tok_synced_beg.load(std::memory_order_acquire);
    uint64_t  synced_ses = g_tok_synced_ses.load(std::memory_order_acquire);
    uint64_t  cur_ses    = eu4_simcache::GetSessionEpoch();
    TokTable* tbl = g_active_tok_tbl.load(std::memory_order_acquire);
    if (!tbl || dcnt != synced || dbeg != synced_beg || cur_ses != synced_ses) {
        SyncTokenHashTable();
        synced     = g_tok_synced_dyn.load(std::memory_order_acquire);
        synced_beg = g_tok_synced_beg.load(std::memory_order_acquire);
        synced_ses = g_tok_synced_ses.load(std::memory_order_acquire);
        tbl = g_active_tok_tbl.load(std::memory_order_acquire);
        if (!tbl || dcnt != synced || dbeg != synced_beg || cur_ses != synced_ses) {
            void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), key);
            return p ? *reinterpret_cast<const int32_t*>(p) : 0;
        }
    }
    PARSER_HOT_INC(g_lexer_tok_lookups);

    if (len == 0u || len >= 512u) {
        void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), key);
        return p ? *reinterpret_cast<const int32_t*>(p) : 0;
    }

    char lower_buf[512];
    bool has_non_ascii = false;
    uint64_t h = HashLowerAscii64(key, len, lower_buf, has_non_ascii);
    if (has_non_ascii) {
        void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), key);
        return p ? *reinterpret_cast<const int32_t*>(p) : 0;
    }

    const TokHashSlot* slots = tbl->slots;
    const char* arena = tbl->arena;
    uint32_t idx = static_cast<uint32_t>(h ^ (h >> 32)) & kTokHashMask;
    const size_t plen = (len < 12u) ? len : 12u;

    for (;;) {
        const TokHashSlot& sl = slots[idx];
        int32_t tid = sl.tok_id.load(std::memory_order_acquire);
        if (tid == 0) {
            if (tbl->incomplete.load(std::memory_order_acquire)) {
                void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), key);
                return p ? *reinterpret_cast<const int32_t*>(p) : 0;
            }
            return 0;
        }
        if (sl.hash == h && sl.len == len && memcmp(sl.prefix, lower_buf, plen) == 0) {
            if (len <= 12u || memcmp(arena + sl.str_off, lower_buf, len) == 0) {
                return tid;
            }
        }
        idx = (idx + 1u) & kTokHashMask;
    }
}

__forceinline uint8_t MemStreamReadByte(const uint8_t* data, int32_t total,
                                        int32_t& pos, int32_t& line_num,
                                        uint8_t& last_char, uint8_t& put_back,
                                        bool& is_good) {
    if (last_char == 0x0Au) ++line_num;
    if (put_back != 0u) {
        put_back = 0u;
        is_good = (pos <= total);
        return last_char;
    }
    if (pos < total) {
        uint8_t c = data[pos++];
        last_char = c;
        is_good = true;
        return c;
    }
    ++pos;
    last_char = 0xFFu;
    is_good = false;
    return 0xFFu;
}

bool TryFastLexerGetNextToken(void* lexer_void, int32_t& out_ret, bool foreign_lex) {
    auto* lex = reinterpret_cast<uint8_t*>(lexer_void);
    if (lex[0x21C] == 1u) {
        lex[0x21C] = 0u;
        out_ret = *reinterpret_cast<int32_t*>(lex + 0x10);
        return true;
    }

    auto* stream = *reinterpret_cast<uint8_t**>(lex + 0x08);
    if (!stream) return false;
    if (*reinterpret_cast<const uintptr_t*>(stream) != (g_eu4_base + eu4::RVA_Vtbl_MemoryStream)) return false;
    if (stream[0x54] != 0u) return false;
    if (*reinterpret_cast<const int32_t*>(stream + 0x48) != 0) return false;
    if (*reinterpret_cast<const int32_t*>(stream + 0x50) != 0) return false;

    const auto* vec = *reinterpret_cast<const uint8_t* const* const*>(stream + 0x38);
    if (!vec) return false;
    const uint8_t* data = vec[0];
    const uint8_t* end  = vec[1];
    if (!data || end < data) return false;
    size_t span = static_cast<size_t>(end - data);
    if (span > 0x7FFFFFFFu) return false;
    int32_t total = static_cast<int32_t>(span);

    int32_t line_num  = *reinterpret_cast<int32_t*>(stream + 0x08);
    uint8_t last_char = stream[0x0C];
    uint8_t put_back  = stream[0x0D];
    int32_t pos       = *reinterpret_cast<int32_t*>(stream + 0x4C);
    if (pos < 0) return false;

    const bool use_avx2 = (g_isspace_is_ascii_std && g_simd_level == algo::text_simd::SimdLevel::Avx2);

    auto sync_stream = [&]() {
        *reinterpret_cast<int32_t*>(stream + 0x08) = line_num;
        stream[0x0C] = last_char;
        stream[0x0D] = put_back;
        *reinterpret_cast<int32_t*>(stream + 0x4C) = pos;
    };

    bool saw_comment = false;
    uint8_t comment_ch = '#';
restart_token:
    bool is_good = false;
    uint8_t c = MemStreamReadByte(data, total, pos, line_num, last_char, put_back, is_good);

    if (is_good && g_isspace_lut[c]) {
        if (use_avx2 && pos + 32 <= total) {
            if (last_char == 0x0Au) ++line_num;
            int32_t nl_add = 0;
            pos = algo::text_simd::SkipWhitespaceAvx2(data, pos, total, nl_add);
            line_num += nl_add;
            if (pos < total) {
                c = data[pos++];
                last_char = c;
                is_good = true;
                if (g_isspace_lut[c]) {
                    for (;;) {
                        if (last_char == 0x0Au) ++line_num;
                        if (pos < total) {
                            c = data[pos++];
                            last_char = c;
                            if (!g_isspace_lut[c]) { is_good = true; break; }
                        } else {
                            ++pos;
                            last_char = 0xFFu;
                            c = 0xFFu;
                            is_good = false;
                            break;
                        }
                    }
                }
            } else {
                ++pos;
                last_char = 0xFFu;
                c = 0xFFu;
                is_good = false;
            }
        } else {
            for (;;) {
                if (last_char == 0x0Au) ++line_num;
                if (pos < total) {
                    c = data[pos++];
                    last_char = c;
                    if (!g_isspace_lut[c]) { is_good = true; break; }
                } else {
                    ++pos;
                    last_char = 0xFFu;
                    c = 0xFFu;
                    is_good = false;
                    break;
                }
            }
        }
    }

    if (!is_good && c == 0xFFu) {
        if (saw_comment) {
            *reinterpret_cast<int32_t*>(lex + 0x14) = 9;
            lex[0x218] = 0u;
            reinterpret_cast<char*>(lex + 0x18)[0] = static_cast<char>(comment_ch);
            reinterpret_cast<char*>(lex + 0x18)[1] = '\0';
        }
        sync_stream();
        out_ret = 0;
        return true;
    }

    if (c < 0x20u || c >= 0x7Fu) {
        PARSER_HOT_INC(g_lexer_unicode_fallbacks);
        return false;
    }

    char* tok_buf = reinterpret_cast<char*>(lex + 0x18);
    uint8_t pt = g_punct_tok[c];
    if (pt != 0u) {
        if (pt == 0xFEu) {
            saw_comment = true;
            comment_ch  = c;
            if (pos < total) {
                int32_t nl_idx = -1;
                if (use_avx2 && pos + 32 <= total) {
                    nl_idx = algo::text_simd::FindNewlineAvx2(data, pos, total);
                } else {
                    const void* nl = memchr(data + pos, '\n', static_cast<size_t>(total - pos));
                    if (nl) nl_idx = static_cast<int32_t>(reinterpret_cast<const uint8_t*>(nl) - data);
                }
                if (nl_idx >= 0) {
                    pos = nl_idx + 1;
                    last_char = 0x0Au;
                } else {
                    pos = total + 1;
                    last_char = 0xFFu;
                }
            } else {
                ++pos;
                last_char = 0xFFu;
            }
            goto restart_token;
        }
        if (pt == 0xFFu) {
            int32_t start = pos;
            int32_t lim = (total < start + 511) ? total : (start + 511);
            int32_t p = start;
            if (use_avx2 && p + 32 <= lim) {
                p = algo::text_simd::ScanQuotedAvx2(data, p, lim, true);
            }
            while (p < lim) {
                uint8_t ch = data[p];
                if (ch == '"' || ch == '\\' || ch == '\n' || ch == 0u) break;
                if (ch < 0x20u || ch >= 0x7Fu) {
                    PARSER_HOT_INC(g_lexer_unicode_fallbacks);
                    return false;
                }
                ++p;
            }
            if (p < lim && (data[p] < 0x20u || data[p] >= 0x7Fu)) {
                PARSER_HOT_INC(g_lexer_unicode_fallbacks);
                return false;
            }
            if (p < lim && data[p] == '"') {
                int32_t slen = p - start;
                if (slen > 0) memcpy(tok_buf, data + start, static_cast<size_t>(slen));
                tok_buf[slen] = '\0';
                *reinterpret_cast<int32_t*>(lex + 0x14) = 0x0F;
                lex[0x218] = 1u;
                pos = p + 1;
                last_char = '"';
                put_back = 0u;
                sync_stream();
                PARSER_HOT_INC(g_lexer_qstr_hits);
                out_ret = 1;
                return true;
            }
            if (foreign_lex) {
                PARSER_HOT_INC(g_lexer_unicode_fallbacks);
                return false;
            }
            tok_buf[0] = static_cast<char>(c);
            tok_buf[1] = '\0';
            *reinterpret_cast<int32_t*>(lex + 0x14) = 2;
            lex[0x218] = 0u;
            sync_stream();
            g_fn_quoted_str(stream, lex + 0x14);
            out_ret = 1;
            return true;
        }
        int32_t tok_id = static_cast<int32_t>(pt);
        if (pt == 0xFDu) {
            if (eu4::TOK_LexerGt == 0u) return false;
            tok_id = static_cast<int32_t>(eu4::TOK_LexerGt);
        } else if (pt == 0xFCu) {
            if (eu4::TOK_LexerLt == 0u) return false;
            tok_id = static_cast<int32_t>(eu4::TOK_LexerLt);
        }
        tok_buf[0] = static_cast<char>(c);
        tok_buf[1] = '\0';
        *reinterpret_cast<int32_t*>(lex + 0x14) = tok_id;
        lex[0x218] = 0u;
        sync_stream();
        out_ret = 1;
        return true;
    }

    int32_t id_start = pos;
    int32_t id_p = pos;
    bool has_nul = (c == 0x00u);
    uint8_t stop_c = 0u;

    if (use_avx2) {
        int32_t scan_lim = total;
        id_p = algo::text_simd::ScanIdentAvx2(data, id_p, scan_lim, true);
    }
    while (id_p < total) {
        uint8_t ch = data[id_p];
        if (g_isspace_lut[ch] || g_stop_lut[ch]) {
            stop_c = ch;
            break;
        }
        if (ch < 0x20u || ch >= 0x7Fu) {
            PARSER_HOT_INC(g_lexer_unicode_fallbacks);
            return false;
        }
        if (ch == 0x00u) has_nul = true;
        ++id_p;
    }

    if (id_p < total) {
        pos = id_p + 1;
        last_char = stop_c;
        if (g_stop_lut[stop_c]) {
            put_back = 1u;
        }
    } else {
        pos = total + 1;
        last_char = 0xFFu;
        stop_c = 0xFFu;
    }

    tok_buf[0] = static_cast<char>(c);
    uint32_t tail_len = static_cast<uint32_t>(id_p - id_start);
    uint32_t copy_len = (tail_len > 510u) ? 510u : tail_len;
    if (copy_len > 0) {
        memcpy(tok_buf + 1, data + id_start, copy_len);
    }
    uint32_t eff_len = 1u + copy_len;
    tok_buf[eff_len] = '\0';

    *reinterpret_cast<int32_t*>(lex + 0x14) = 0;
    lex[0x218] = 0u;
    sync_stream();

    uint32_t cstr_len = has_nul ? static_cast<uint32_t>(strlen(tok_buf)) : eff_len;
    uint8_t c0 = static_cast<uint8_t>(tok_buf[0]);
    int32_t tok_id = 0x0C;
    if ((c0 >= '0' && c0 <= '9') || c0 == '-') {
        tok_id = 0x0C;
    } else {
        int32_t found = 0;
        if (has_nul) {
            void* p = g_fn_token_lookup(reinterpret_cast<void*>(g_eu4_base + eu4::RVA_g_TokenMap), tok_buf);
            found = p ? *reinterpret_cast<const int32_t*>(p) : 0;
        } else {
            found = FastTokenLookupId(tok_buf, eff_len);
        }
        if (found != 0) {
            tok_id = found;
        } else {
            bool all_num = true;
            for (uint32_t i = 0; i < cstr_len; ++i) {
                uint8_t ch = static_cast<uint8_t>(tok_buf[i]);
                if (!((ch >= '0' && ch <= '9') || ch == '-' || ch == '.')) {
                    all_num = false;
                    break;
                }
            }
            tok_id = all_num ? 0x0C : 0x0F;
        }
    }

    *reinterpret_cast<int32_t*>(lex + 0x14) = tok_id;
    out_ret = (stop_c == 0xFFu) ? 0 : 1;
    return true;
}

struct LexVerifyGuard {
    LexVerifyGuard() { ++t_in_lex_verify; }
    ~LexVerifyGuard() { --t_in_lex_verify; }
};

__forceinline bool CheckForeignLexerActiveLazy() {
    uint32_t ep = eng::compat::g_dll_load_epoch.load(std::memory_order_acquire);
    if (ep != g_last_probed_dll_epoch.load(std::memory_order_relaxed)) {
        eng::compat::ProbeForeignLexerHooks(g_eu4_base, eu4::RVA_Fn_LexerGetNextToken, eu4::RVA_Fn_LexerQuotedStr);
        g_last_probed_dll_epoch.store(ep, std::memory_order_release);
    }
    return eng::compat::g_foreign_lexer_hooked.load(std::memory_order_relaxed) ||
           eng::compat::g_foreign_qstr_hooked.load(std::memory_order_relaxed);
}

__declspec(noinline) int32_t VerifyTextLexerGnt(void* lexer_void) {
    PARSER_HOT_INC(g_lexer_calls);
    if (!lexer_void) return g_orig_lexer_gnt(lexer_void);

    auto* lex = reinterpret_cast<uint8_t*>(lexer_void);
    auto* stream = *reinterpret_cast<uint8_t**>(lex + 0x08);
    if (!stream || *reinterpret_cast<const uintptr_t*>(stream) != (g_eu4_base + eu4::RVA_Vtbl_MemoryStream)) {
        LexVerifyGuard g;
        return g_orig_lexer_gnt(lexer_void);
    }

    int32_t s_line = *reinterpret_cast<int32_t*>(stream + 0x08);
    uint8_t s_last = stream[0x0C];
    uint8_t s_pb   = stream[0x0D];
    int32_t s_pos  = *reinterpret_cast<int32_t*>(stream + 0x4C);
    int32_t l_t10  = *reinterpret_cast<int32_t*>(lex + 0x10);
    int32_t l_t14  = *reinterpret_cast<int32_t*>(lex + 0x14);
    uint8_t l_218  = lex[0x218];
    uint8_t l_21c  = lex[0x21C];
    char    l_buf_save[512];
    memcpy(l_buf_save, lex + 0x18, 512);

    bool foreign_lex = CheckForeignLexerActiveLazy();
    int32_t fast_ret = 0;
    if (!TryFastLexerGetNextToken(lexer_void, fast_ret, foreign_lex)) {
        LexVerifyGuard g;
        return g_orig_lexer_gnt(lexer_void);
    }
    PARSER_HOT_INC(g_lexer_fast_hits);

    int32_t f_line = *reinterpret_cast<int32_t*>(stream + 0x08);
    uint8_t f_last = stream[0x0C];
    uint8_t f_pb   = stream[0x0D];
    int32_t f_pos  = *reinterpret_cast<int32_t*>(stream + 0x4C);
    int32_t f_t14  = *reinterpret_cast<int32_t*>(lex + 0x14);
    uint8_t f_218  = lex[0x218];
    uint8_t f_21c  = lex[0x21C];
    char    f_buf[512];
    memcpy(f_buf, lex + 0x18, 512);

    *reinterpret_cast<int32_t*>(stream + 0x08) = s_line;
    stream[0x0C] = s_last;
    stream[0x0D] = s_pb;
    *reinterpret_cast<int32_t*>(stream + 0x4C) = s_pos;
    *reinterpret_cast<int32_t*>(lex + 0x10) = l_t10;
    *reinterpret_cast<int32_t*>(lex + 0x14) = l_t14;
    lex[0x218] = l_218;
    lex[0x21C] = l_21c;
    memcpy(lex + 0x18, l_buf_save, 512);

    int32_t orig_ret = 0;
    {
        LexVerifyGuard g;
        orig_ret = g_orig_lexer_gnt(lexer_void);
    }

    int32_t o_line = *reinterpret_cast<int32_t*>(stream + 0x08);
    uint8_t o_last = stream[0x0C];
    uint8_t o_pb   = stream[0x0D];
    int32_t o_pos  = *reinterpret_cast<int32_t*>(stream + 0x4C);
    int32_t o_t14  = *reinterpret_cast<int32_t*>(lex + 0x14);
    uint8_t o_218  = lex[0x218];
    uint8_t o_21c  = lex[0x21C];
    const char* o_buf = reinterpret_cast<const char*>(lex + 0x18);

    PARSER_HOT_INC(g_tok_verified);
    bool buf_ok = (orig_ret == 0 && o_t14 == l_t14) || (strcmp(f_buf, o_buf) == 0);
    bool last_ok = (f_last == o_last) || (f_pb == 0 && o_pb == 0 && f_last != 0x0A && o_last != 0x0A);
    if (fast_ret != orig_ret || f_t14 != o_t14 || f_pos != o_pos ||
        f_line != o_line || f_pb != o_pb || !last_ok || f_218 != o_218 || f_21c != o_21c || !buf_ok) {
        g_tok_mismatches.fetch_add(1, std::memory_order_relaxed);
        uint32_t n = g_tok_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 32) {
            const auto* vec = *reinterpret_cast<const uint8_t* const* const*>(stream + 0x38);
            unsigned b0 = 0x100u;
            int32_t tot = -1;
            if (vec && vec[0] && vec[1] >= vec[0]) {
                tot = static_cast<int32_t>(vec[1] - vec[0]);
                if (s_pos >= 0 && s_pos < tot) b0 = static_cast<unsigned>(vec[0][s_pos]);
            }
            char msg[360];
            sprintf_s(msg, "[LEXER_VERIFY MISMATCH #%u] ret=%d/%d tok=%d/%d spos=%d/%d pos=%d/%d b0=%02X line=%d/%d pb=%u/%u last=%02X/%02X q=%u/%u f='%.*s' o='%.*s'",
                      n, fast_ret, orig_ret, f_t14, o_t14, s_pos, tot, f_pos, o_pos, b0, f_line, o_line,
                      static_cast<unsigned>(f_pb), static_cast<unsigned>(o_pb),
                      static_cast<unsigned>(f_last), static_cast<unsigned>(o_last),
                      static_cast<unsigned>(f_218), static_cast<unsigned>(o_218),
                      24, f_buf, 24, o_buf);
            AppendLog(msg);
        }
    }
    return orig_ret;
}

int32_t __fastcall DetourTextLexerGnt(void* lexer_void) {
    if (t_in_lex_verify > 0) return g_orig_lexer_gnt(lexer_void);
    if (g_cfg.verify_parser) return VerifyTextLexerGnt(lexer_void);

    PARSER_HOT_INC(g_lexer_calls);
    if (!lexer_void) return g_orig_lexer_gnt(lexer_void);
    bool foreign_lex = CheckForeignLexerActiveLazy();
    int32_t fast_ret = 0;
    if (TryFastLexerGetNextToken(lexer_void, fast_ret, foreign_lex)) {
        PARSER_HOT_INC(g_lexer_fast_hits);
        return fast_ret;
    }
    return g_orig_lexer_gnt(lexer_void);
}

bool __fastcall DetourReadFixedPoint(const void* token, int32_t* out_val) {
    PARSER_HOT_INC(g_fixed_calls);
    if (!token || !out_val) return g_orig_read_fixed(token, out_val);
    const char* s = reinterpret_cast<const char*>(token) + 4;

    int32_t fast_val = 0;
    bool fast_ok = FastParseFixedPointAscii(s, fast_val);

    if (g_cfg.verify_parser) {
        if (fast_ok) {
            PARSER_HOT_INC(g_fixed_fast_hits);
            int32_t orig_val = 0x5A5A5A5A;
            bool orig_ok = g_orig_read_fixed(token, &orig_val);
            PARSER_HOT_INC(g_fixed_verified);
            if (!orig_ok || fast_val != orig_val) {
                g_fixed_mismatches.fetch_add(1, std::memory_order_relaxed);
                uint32_t n = g_fixed_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 32) {
                    char msg[200];
                    sprintf_s(msg, "[FIXED_VERIFY MISMATCH #%u] s='%.*s' fast=%d orig_ok=%d orig=%d",
                              n, 32, s, fast_val, orig_ok ? 1 : 0, orig_val);
                    AppendLog(msg);
                }
            }
            if (orig_ok) *out_val = orig_val;
            return orig_ok;
        }
        return g_orig_read_fixed(token, out_val);
    }

    if (fast_ok) {
        PARSER_HOT_INC(g_fixed_fast_hits);
        *out_val = fast_val;
        return true;
    }
    return g_orig_read_fixed(token, out_val);
}

void InitEu4DirLower() {
    char path[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    char* slash = strrchr(path, '\\');
    if (!slash) return;
    *(slash + 1) = '\0';
    g_eu4_dir_lower.clear();
    g_eu4_dir_lower.reserve(strlen(path));
    for (const char* p = path; *p; ++p) {
        uint8_t c = static_cast<uint8_t>(*p);
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = static_cast<uint8_t>(c + 32);
        g_eu4_dir_lower.push_back(static_cast<char>(c));
    }

    g_userdir_lower.clear();
    std::string ud_txt = std::string(path) + "userdir.txt";
    HANDLE hf = CreateFileA(ud_txt.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        char raw[260]{};
        DWORD rd = 0;
        if (ReadFile(hf, raw, sizeof(raw) - 1, &rd, nullptr) && rd > 0) {
            raw[rd] = '\0';
            char* nl = strpbrk(raw, "\r\n");
            if (nl) *nl = '\0';
            const char* s = raw;
            if (static_cast<uint8_t>(s[0]) == 0xEF && static_cast<uint8_t>(s[1]) == 0xBB && static_cast<uint8_t>(s[2]) == 0xBF) {
                s += 3;
            }
            while (*s == ' ' || *s == '\t' || *s == '"') ++s;
            size_t slen = strlen(s);
            while (slen > 0 && (s[slen - 1] == ' ' || s[slen - 1] == '\t' || s[slen - 1] == '"' || s[slen - 1] == '/' || s[slen - 1] == '\\')) --slen;
            if (slen > 0) {
                std::string cand;
                if (slen >= 2 && s[1] == ':') {
                    cand.assign(s, slen);
                } else if (s[0] == '.' && (slen == 1 || s[1] == '/' || s[1] == '\\')) {
                    cand = g_eu4_dir_lower + (slen > 2 ? std::string(s + 2, slen - 2) : std::string());
                } else {
                    cand = g_eu4_dir_lower + std::string(s, slen);
                }
                bool prev_sep = false;
                for (char ch : cand) {
                    uint8_t c = static_cast<uint8_t>(ch);
                    if (c == '/' || c == '\\') {
                        if (prev_sep) continue;
                        c = '\\';
                        prev_sep = true;
                    } else {
                        prev_sep = false;
                        if (c >= 'A' && c <= 'Z') c = static_cast<uint8_t>(c + 32);
                    }
                    g_userdir_lower.push_back(static_cast<char>(c));
                }
                if (!g_userdir_lower.empty() && g_userdir_lower.back() != '\\') {
                    g_userdir_lower.push_back('\\');
                }
            }
        }
        CloseHandle(hf);
    }
    ckit::vfs::VfsPathPolicy vpol{};
    vpol.game_dir_lower        = g_eu4_dir_lower;
    vpol.user_dir_lower        = g_userdir_lower;
    vpol.workshop_marker       = "\\workshop\\content\\236850\\";
    vpol.user_mod_marker       = "\\europa universalis iv\\mod\\";
    vpol.user_root_marker      = "\\europa universalis iv\\";
    vpol.extra_deny_segments   = {"eu4-unicode"};
    vpol.extra_deny_substrings = {".eu4"};
    vpol.fallback_ft_to_unix   = reinterpret_cast<ckit::vfs::FallbackFileTimeFn>(g_fn_physfs_ft_to_unix);
    g_vfs_cache.Configure(vpol);
}

bool TryFastPhysfsStat(const char* fname, PhysfsStat* st, int& out_ret, bool& out_is_neg, uint32_t& out_win_err) {
    return g_vfs_cache.TryStat(fname, st, out_ret, out_is_neg, out_win_err);
}

int __fastcall DetourPhysfsPlatformStat(const char* fname, PhysfsStat* st, int follow_sym) {
    if (g_vfs_cache.IsStartupDone()) {
        return g_orig_physfs_stat(fname, st, follow_sym);
    }
    MaybeLaunchDeferredPrefetch();
    PARSER_HOT_INC(g_vfs_calls);

    PhysfsStat fast_st{};
    int fast_ret = 0;
    bool is_neg = false;
    uint32_t win_err = ERROR_FILE_NOT_FOUND;

    if (g_cfg.verify_parser) {
        if (TryFastPhysfsStat(fname, &fast_st, fast_ret, is_neg, win_err)) {
            PARSER_HOT_INC(g_vfs_fast_hits);
            if (is_neg) PARSER_HOT_INC(g_vfs_neg_hits);

            PhysfsStat orig_st{};
            int orig_ret = g_orig_physfs_stat(fname, &orig_st, follow_sym);
            PARSER_HOT_INC(g_vfs_verified);

            bool ok = (fast_ret == orig_ret);
            if (ok && orig_ret != 0) {
                ok = (fast_st.filesize   == orig_st.filesize &&
                      fast_st.modtime    == orig_st.modtime &&
                      fast_st.createtime == orig_st.createtime &&
                      fast_st.filetype   == orig_st.filetype &&
                      fast_st.readonly   == orig_st.readonly);
            }
            if (!ok) {
                g_vfs_mismatches.fetch_add(1, std::memory_order_relaxed);
                uint32_t n = g_vfs_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
                if (n <= 32) {
                    char msg[360];
                    sprintf_s(msg, "[VFS_VERIFY MISMATCH #%u] ret=%d/%d sz=%lld/%lld type=%d/%d ro=%d/%d mt=%lld/%lld p='%.*s'",
                              n, fast_ret, orig_ret,
                              static_cast<long long>(fast_st.filesize), static_cast<long long>(orig_st.filesize),
                              fast_st.filetype, orig_st.filetype,
                              fast_st.readonly, orig_st.readonly,
                              static_cast<long long>(fast_st.modtime), static_cast<long long>(orig_st.modtime),
                              120, fname ? fname : "");
                    AppendLog(msg);
                }
            }
            if (orig_ret != 0 && st) *st = orig_st;
            return orig_ret;
        }
        return g_orig_physfs_stat(fname, st, follow_sym);
    }

    if (TryFastPhysfsStat(fname, st, fast_ret, is_neg, win_err)) {
        PARSER_HOT_INC(g_vfs_fast_hits);
        if (is_neg) {
            PARSER_HOT_INC(g_vfs_neg_hits);
            SetLastError(win_err);
            int32_t perr = g_fn_physfs_win_err(win_err);
            if (perr != 0) g_fn_physfs_set_err(perr);
        }
        return fast_ret;
    }
    return g_orig_physfs_stat(fname, st, follow_sym);
}

void InvalidateVfsDirForPath(const char* fname) {
    g_vfs_cache.InvalidatePath(fname);
}

int __fastcall DetourPhysfsPlatformDelete(const char* fname) {
    InvalidateVfsDirForPath(fname);
    int r = g_orig_physfs_exists(fname);
    InvalidateVfsDirForPath(fname);
    return r;
}

HANDLE __fastcall DetourPhysfsPlatformOpenRead(const char* fname, DWORD access, DWORD creation) {
    if (fname && (access != GENERIC_READ || creation != OPEN_EXISTING)) {
        InvalidateVfsDirForPath(fname);
        HANDLE h = g_orig_physfs_open(fname, access, creation);
        InvalidateVfsDirForPath(fname);
        return h;
    }
    if (g_vfs_cache.IsStartupDone() || !fname) {
        return g_orig_physfs_open(fname, access, creation);
    }

    PhysfsStat fast_st{};
    int fast_ret = 0;
    bool is_neg = false;
    uint32_t win_err = ERROR_FILE_NOT_FOUND;
    if (TryFastPhysfsStat(fname, &fast_st, fast_ret, is_neg, win_err)) {
        PARSER_HOT_INC(g_vfs_fast_hits);
        if (is_neg) {
            PARSER_HOT_INC(g_vfs_neg_hits);
            SetLastError(win_err);
            int32_t perr = g_fn_physfs_win_err(win_err);
            if (perr != 0) g_fn_physfs_set_err(perr);
            return INVALID_HANDLE_VALUE;
        }
        if (fast_st.filetype == 0) {
            wchar_t wpath[280];
            size_t len = 0;
            bool ok_ascii = true;
            for (; fname[len] != '\0'; ++len) {
                uint8_t c = static_cast<uint8_t>(fname[len]);
                if (c >= 0x80u || len >= 255u) { ok_ascii = false; break; }
                wpath[len] = (c == '/') ? L'\\' : static_cast<wchar_t>(c);
            }
            if (ok_ascii && len > 0) {
                wpath[len] = L'\0';
                HANDLE h = CreateFileW(
                    wpath,
                    GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                    nullptr);
                if (h != INVALID_HANDLE_VALUE) {
                    if (g_prefetch_learning.load(std::memory_order_relaxed)) {
                        g_startup_prefetch.record_access(
                            std::wstring_view(wpath, len),
                            (fast_st.filesize > 0) ? static_cast<uint64_t>(fast_st.filesize) : 0ULL);
                    }
                    return h;
                }
            }
        }
    }
    return g_orig_physfs_open(fname, access, creation);
}

int64_t __fastcall DetourCalcChecksumHashFile(void** file_ptr, void* hasher) {
    if (!file_ptr || !*file_ptr || !hasher || !g_fn_physfs_read_bytes || !g_fn_md5_update) {
        return g_orig_checksum_hash(file_ptr, hasher);
    }

    void* physfs_file = *reinterpret_cast<void**>(*file_ptr);
    if (!physfs_file) {
        return g_orig_checksum_hash(file_ptr, hasher);
    }
    void* md5_ctx = reinterpret_cast<uint8_t*>(hasher) + 0x80;

    constexpr uint32_t kChunkBytes = 512u * 1024u;
    thread_local std::vector<uint8_t> raw_buf;
    thread_local std::vector<uint8_t> norm_buf;
    if (raw_buf.size() < kChunkBytes) {
        raw_buf.resize(kChunkBytes);
        norm_buf.resize(kChunkBytes + 4u);
    }

    const bool use_avx2 = (g_simd_level == algo::text_simd::SimdLevel::Avx2);
    int64_t total_bytes = 0;
    bool carry_cr = false;

    for (;;) {
        int64_t n = g_fn_physfs_read_bytes(physfs_file, raw_buf.data(), 1u, kChunkBytes);
        if (n <= 0) break;

        size_t chunk_len = static_cast<size_t>(n);
        if (use_avx2) {
            size_t out_len = algo::text_simd::NormalizeCrLfAvx2(raw_buf.data(), chunk_len, norm_buf.data(), carry_cr);
            if (out_len == static_cast<size_t>(-1)) {
                g_fn_md5_update(md5_ctx, raw_buf.data(), static_cast<uint32_t>(chunk_len));
                total_bytes += static_cast<int64_t>(chunk_len);
            } else if (out_len > 0) {
                g_fn_md5_update(md5_ctx, norm_buf.data(), static_cast<uint32_t>(out_len));
                total_bytes += static_cast<int64_t>(out_len);
            }
        } else {
            size_t out_len = algo::text_simd::NormalizeCrLfScalar(raw_buf.data(), chunk_len, norm_buf.data(), carry_cr);
            if (out_len > 0) {
                g_fn_md5_update(md5_ctx, norm_buf.data(), static_cast<uint32_t>(out_len));
                total_bytes += static_cast<int64_t>(out_len);
            }
        }
    }

    if (carry_cr) {
        const uint8_t cr = 0x0Du;
        g_fn_md5_update(md5_ctx, &cr, 1u);
        total_bytes += 1;
    }

    return total_bytes;
}

bool TryFastMetaCond(const void* meta_void, const eu4::MsvcString* src_str, const void* args_vec, std::string& out_buf) {
    if (!meta_void || !src_str || !args_vec) return false;
    const auto* meta = reinterpret_cast<const uint8_t*>(meta_void);
    int32_t count = *reinterpret_cast<const int32_t*>(meta + 0x84);
    const auto* entries = *reinterpret_cast<const MetaCondEntry* const*>(meta + 0x78);
    const auto* av = reinterpret_cast<const uint8_t*>(args_vec);
    int32_t arg_cnt = *reinterpret_cast<const int32_t*>(av + 0x14);
    const auto* args = (arg_cnt > 0) ? *reinterpret_cast<const MetaArgPair* const*>(av + 0x08) : nullptr;
    return ckit::meta::ExpandMetaConditionals(entries, count, src_str, args, arg_cnt, out_buf);
}

void __fastcall DetourMetaCond(const void* meta_void, eu4::MsvcString* out_str, const void* args_vec) {
    PARSER_HOT_INC(g_meta_calls);
    if (!meta_void || !out_str || !args_vec) {
        g_orig_meta_cond(meta_void, out_str, args_vec);
        return;
    }
    thread_local std::string tl_meta_buf;
    if (!TryFastMetaCond(meta_void, out_str, args_vec, tl_meta_buf)) {
        g_orig_meta_cond(meta_void, out_str, args_vec);
        return;
    }
    PARSER_HOT_INC(g_meta_fast_hits);

    if (g_cfg.verify_parser) {
        g_orig_meta_cond(meta_void, out_str, args_vec);
        PARSER_HOT_INC(g_meta_verified);
        if (out_str->size != tl_meta_buf.size() ||
            memcmp(out_str->c_str(), tl_meta_buf.data(), tl_meta_buf.size()) != 0) {
            g_meta_mismatches.fetch_add(1, std::memory_order_relaxed);
            uint32_t n = g_meta_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 16) {
                char msg[240];
                sprintf_s(msg, "[META_COND MISMATCH #%u] fast_len=%zu orig_len=%zu",
                          n, tl_meta_buf.size(), out_str->size);
                AppendLog(msg);
            }
        }
        return;
    }

    g_fn_str_assign(out_str, tl_meta_buf.data(), tl_meta_buf.size());
}

bool TryFastMetaParam(const eu4::MsvcString* src_str, const void* args_vec, const void* params_vec, std::string& out_buf) {
    if (!src_str || !args_vec || !params_vec) return false;
    const auto* pv = reinterpret_cast<const uint8_t*>(params_vec);
    int32_t count = *reinterpret_cast<const int32_t*>(pv + 0x14);
    const auto* entries = *reinterpret_cast<const MetaParamEntry* const*>(pv + 0x08);
    const auto* av = reinterpret_cast<const uint8_t*>(args_vec);
    int32_t arg_cnt = *reinterpret_cast<const int32_t*>(av + 0x14);
    const auto* args = (arg_cnt > 0) ? *reinterpret_cast<const MetaArgPair* const*>(av + 0x08) : nullptr;
    return ckit::meta::ExpandMetaParams(entries, count, src_str, args, arg_cnt, out_buf);
}

void __fastcall DetourMetaParam(const void* meta_void, eu4::MsvcString* out_str,
                                const void* args_vec, const void* params_vec) {
    PARSER_HOT_INC(g_meta_calls);
    if (!out_str || !args_vec || !params_vec) {
        g_orig_meta_param(meta_void, out_str, args_vec, params_vec);
        return;
    }
    thread_local std::string tl_meta_buf;
    if (!TryFastMetaParam(out_str, args_vec, params_vec, tl_meta_buf)) {
        g_orig_meta_param(meta_void, out_str, args_vec, params_vec);
        return;
    }
    PARSER_HOT_INC(g_meta_fast_hits);

    if (g_cfg.verify_parser) {
        g_orig_meta_param(meta_void, out_str, args_vec, params_vec);
        PARSER_HOT_INC(g_meta_verified);
        if (out_str->size != tl_meta_buf.size() ||
            memcmp(out_str->c_str(), tl_meta_buf.data(), tl_meta_buf.size()) != 0) {
            g_meta_mismatches.fetch_add(1, std::memory_order_relaxed);
            uint32_t n = g_meta_mismatch_logged.fetch_add(1, std::memory_order_relaxed) + 1;
            if (n <= 16) {
                char msg[240];
                sprintf_s(msg, "[META_PARAM MISMATCH #%u] fast_len=%zu orig_len=%zu",
                          n, tl_meta_buf.size(), out_str->size);
                AppendLog(msg);
            }
        }
        return;
    }

    g_fn_str_assign(out_str, tl_meta_buf.data(), tl_meta_buf.size());
}

}

bool FastParseFixedPointAscii(const char* s, int32_t& out_val) {
    return eng::fixed::FastParseFixedPointAscii<3, 6, int32_t>(s, out_val);
}

LexerTestToken RunLexerStepForTest(const uint8_t* data, int32_t total,
                                   int32_t pos, int32_t line_num,
                                   uint8_t last_char, uint8_t put_back,
                                   bool use_avx2, bool foreign_unicode_hook) {
    static bool s_lut_init = false;
    if (!s_lut_init) {
        InitCharTables();
        s_lut_init = true;
    }

    LexerTestToken out{};
    out.new_pos     = pos;
    out.new_line    = line_num;
    out.new_last    = last_char;
    out.new_putback = put_back;

    int32_t cur_pos  = pos;
    int32_t cur_line = line_num;
    uint8_t cur_last = last_char;
    uint8_t cur_pb   = put_back;

    auto commit_state = [&]() {
        out.new_pos     = cur_pos;
        out.new_line    = cur_line;
        out.new_last    = cur_last;
        out.new_putback = cur_pb;
    };

restart_t:
    bool is_good = false;
    uint8_t c = MemStreamReadByte(data, total, cur_pos, cur_line, cur_last, cur_pb, is_good);

    if (is_good && g_isspace_lut[c]) {
        if (use_avx2 && cur_pos + 32 <= total) {
            if (cur_last == 0x0Au) ++cur_line;
            int32_t nl_add = 0;
            cur_pos = algo::text_simd::SkipWhitespaceAvx2(data, cur_pos, total, nl_add);
            cur_line += nl_add;
            if (cur_pos < total) {
                c = data[cur_pos++];
                cur_last = c;
                is_good = true;
                if (g_isspace_lut[c]) {
                    for (;;) {
                        if (cur_last == 0x0Au) ++cur_line;
                        if (cur_pos < total) {
                            c = data[cur_pos++];
                            cur_last = c;
                            if (!g_isspace_lut[c]) { is_good = true; break; }
                        } else {
                            ++cur_pos;
                            cur_last = 0xFFu;
                            c = 0xFFu;
                            is_good = false;
                            break;
                        }
                    }
                }
            } else {
                ++cur_pos;
                cur_last = 0xFFu;
                c = 0xFFu;
                is_good = false;
            }
        } else {
            for (;;) {
                if (cur_last == 0x0Au) ++cur_line;
                if (cur_pos < total) {
                    c = data[cur_pos++];
                    cur_last = c;
                    if (!g_isspace_lut[c]) { is_good = true; break; }
                } else {
                    ++cur_pos;
                    cur_last = 0xFFu;
                    c = 0xFFu;
                    is_good = false;
                    break;
                }
            }
        }
    }

    if (!is_good && c == 0xFFu) {
        commit_state();
        out.handled_fast = true;
        out.ret = 0;
        return out;
    }

    if (foreign_unicode_hook && (c < 0x20u || c >= 0x7Fu)) {
        out.handled_fast = false;
        return out;
    }

    uint8_t pt = g_punct_tok[c];
    if (pt != 0u) {
        if (pt == 0xFEu) {
            if (cur_pos < total) {
                int32_t nl_idx = use_avx2 ? algo::text_simd::FindNewlineAvx2(data, cur_pos, total) : -1;
                if (!use_avx2) {
                    const void* nl = memchr(data + cur_pos, '\n', static_cast<size_t>(total - cur_pos));
                    if (nl) nl_idx = static_cast<int32_t>(reinterpret_cast<const uint8_t*>(nl) - data);
                }
                if (nl_idx >= 0) {
                    cur_pos = nl_idx + 1;
                    cur_last = 0x0Au;
                } else {
                    cur_pos = total + 1;
                    cur_last = 0xFFu;
                }
            } else {
                ++cur_pos;
                cur_last = 0xFFu;
            }
            goto restart_t;
        }
        if (pt == 0xFFu) {
            int32_t start = cur_pos;
            int32_t lim = (total < start + 511) ? total : (start + 511);
            int32_t p = start;
            if (use_avx2 && p + 32 <= lim) {
                p = algo::text_simd::ScanQuotedAvx2(data, p, lim, foreign_unicode_hook);
            }
            while (p < lim) {
                uint8_t ch = data[p];
                if (ch == '"' || ch == '\\' || ch == '\n' || ch == 0u) break;
                if (foreign_unicode_hook && (ch < 0x20u || ch >= 0x7Fu)) {
                    out.handled_fast = false;
                    return out;
                }
                ++p;
            }
            if (p < lim && foreign_unicode_hook && (data[p] < 0x20u || data[p] >= 0x7Fu)) {
                out.handled_fast = false;
                return out;
            }
            if (p < lim && data[p] == '"') {
                int32_t slen = p - start;
                if (slen > 0) memcpy(out.text, data + start, static_cast<size_t>(slen));
                out.text[slen] = '\0';
                out.tok_id = 0x0F;
                out.is_quoted = 1;
                cur_pos = p + 1;
                cur_last = '"';
                cur_pb = 0;
                commit_state();
                out.handled_fast = true;
                out.ret = 1;
                return out;
            }
            out.handled_fast = false;
            return out;
        }
        int32_t tok_id = static_cast<int32_t>(pt);
        if (pt == 0xFDu) {
            if (eu4::TOK_LexerGt == 0u) {
                out.handled_fast = false;
                return out;
            }
            tok_id = static_cast<int32_t>(eu4::TOK_LexerGt);
        } else if (pt == 0xFCu) {
            if (eu4::TOK_LexerLt == 0u) {
                out.handled_fast = false;
                return out;
            }
            tok_id = static_cast<int32_t>(eu4::TOK_LexerLt);
        }
        out.text[0] = static_cast<char>(c);
        out.text[1] = '\0';
        out.tok_id = tok_id;
        commit_state();
        out.handled_fast = true;
        out.ret = 1;
        return out;
    }

    int32_t id_start = cur_pos;
    int32_t id_p = cur_pos;
    uint8_t stop_c = 0u;
    if (use_avx2) {
        id_p = algo::text_simd::ScanIdentAvx2(data, id_p, total, foreign_unicode_hook);
    }
    while (id_p < total) {
        uint8_t ch = data[id_p];
        if (g_isspace_lut[ch] || g_stop_lut[ch]) {
            stop_c = ch;
            break;
        }
        if (foreign_unicode_hook && (ch < 0x20u || ch >= 0x7Fu)) {
            out.handled_fast = false;
            return out;
        }
        ++id_p;
    }
    if (id_p < total) {
        cur_pos = id_p + 1;
        cur_last = stop_c;
        if (g_stop_lut[stop_c]) cur_pb = 1u;
    } else {
        cur_pos = total + 1;
        cur_last = 0xFFu;
        stop_c = 0xFFu;
    }
    out.text[0] = static_cast<char>(c);
    uint32_t tail_len = static_cast<uint32_t>(id_p - id_start);
    uint32_t copy_len = (tail_len > 510u) ? 510u : tail_len;
    if (copy_len > 0) memcpy(out.text + 1, data + id_start, copy_len);
    out.text[1u + copy_len] = '\0';
    out.tok_id = 0x0F;
    commit_state();
    out.handled_fast = true;
    out.ret = (stop_c == 0xFFu) ? 0 : 1;
    return out;
}

bool InitParserAccel(uintptr_t eu4_base, const ParserConfig& cfg) {
    g_eu4_base = eu4_base;
    g_cfg = cfg;
    g_fn_quoted_str        = reinterpret_cast<FnQuotedStr>(eu4_base + eu4::RVA_Fn_LexerQuotedStr);
    g_fn_token_lookup      = reinterpret_cast<FnTokenLookup>(eu4_base + eu4::RVA_Fn_TokenMapLookup);
    const bool vtbl_ok = (eu4::kVHookTextLexerGnt.slot_rva != 0u && eu4::kVHookTextLexerGnt.fn_rva != 0u) &&
                         perf_hook::CheckVTableSlot(
                             eu4_base + eu4::kVHookTextLexerGnt.slot_rva,
                             eu4_base + eu4::kVHookTextLexerGnt.fn_rva);
    g_fn_crt_isspace       = vtbl_ok ? reinterpret_cast<FnCrtIsspace>(eu4_base + eu4::RVA_Fn_CrtIsspace) : nullptr;
    g_fn_physfs_ft_to_unix = reinterpret_cast<FnPhysfsFtToUnix>(eu4_base + eu4::RVA_Fn_PhysfsFileTimeToUnix);
    g_fn_physfs_set_err    = reinterpret_cast<FnPhysfsSetErr>(eu4_base + eu4::RVA_Fn_PhysfsSetErr);
    g_fn_physfs_win_err    = reinterpret_cast<FnPhysfsWinErrMap>(eu4_base + eu4::RVA_Fn_PhysfsWinErrMap);
    g_fn_str_assign        = reinterpret_cast<FnMsvcStrAssign>(eu4_base + eu4::RVA_Fn_MsvcStrAssign);
    g_simd_level           = algo::text_simd::DetectSimdLevel();
    InitCharTables();
    InitEu4DirLower();

    const char* simd_name = (g_simd_level == algo::text_simd::SimdLevel::Avx2)  ? "AVX2" :
                            (g_simd_level == algo::text_simd::SimdLevel::Ssse3) ? "SSSE3" : "Scalar";

    if (cfg.fast_lexer) {
        g_lexer_installed = (eu4::TOK_LexerGt != 0u && eu4::TOK_LexerLt != 0u) &&
                            (eu4::kVHookTextLexerGnt.slot_rva != 0u && eu4::kVHookTextLexerGnt.fn_rva != 0u) &&
                            perf_hook::InstallVTableHook(
                                eu4::kVHookTextLexerGnt.name,
                                eu4_base + eu4::kVHookTextLexerGnt.slot_rva,
                                eu4_base + eu4::kVHookTextLexerGnt.fn_rva,
                                reinterpret_cast<void*>(&DetourTextLexerGnt),
                                reinterpret_cast<void**>(&g_orig_lexer_gnt));
        char buf[220];
        sprintf_s(buf, "  [P1 v2.0] SIMD(%s) CTextLexer + Umbra TokenMap + Unicode-Coexist (%s, 0B .text): %s",
                  simd_name,
                  cfg.verify_parser ? "SHADOW_VERIFY" : "FAST_ACCEL",
                  g_lexer_installed ? "OK" : "FAILED");
        AppendLog(buf);
    }

    if (cfg.fast_fixedpoint) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookReadFixedPoint.rva,
                                     eu4::kHookReadFixedPoint.prologue,
                                     eu4::kHookReadFixedPoint.len)) {
            g_fixed_installed = perf_hook::InstallHookNear5(
                eu4::kHookReadFixedPoint.name,
                eu4_base + eu4::kHookReadFixedPoint.rva,
                eu4::kHookReadFixedPoint.prologue,
                eu4::kHookReadFixedPoint.len,
                eu4::kHookReadFixedPoint.near_len,
                reinterpret_cast<void*>(&DetourReadFixedPoint),
                reinterpret_cast<void**>(&g_orig_read_fixed));
        }
        char buf[180];
        sprintf_s(buf, "  [P2] Fast ReadFixedPoint ASCII Parser (%s): %s",
                  cfg.verify_parser ? "SHADOW_VERIFY" : "FAST_ACCEL",
                  g_fixed_installed ? "OK" : "FAILED");
        AppendLog(buf);
    }

    if (cfg.fast_vfs_stat) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookPhysfsPlatformStat.rva,
                                     eu4::kHookPhysfsPlatformStat.prologue,
                                     eu4::kHookPhysfsPlatformStat.len)) {
            g_vfs_installed = perf_hook::InstallHookNear5(
                eu4::kHookPhysfsPlatformStat.name,
                eu4_base + eu4::kHookPhysfsPlatformStat.rva,
                eu4::kHookPhysfsPlatformStat.prologue,
                eu4::kHookPhysfsPlatformStat.len,
                eu4::kHookPhysfsPlatformStat.near_len,
                reinterpret_cast<void*>(&DetourPhysfsPlatformStat),
                reinterpret_cast<void**>(&g_orig_physfs_stat));
        }
        if (g_vfs_installed && !cfg.verify_parser) {
            PrepareStartupPrefetchManifest();
            if (perf_hook::CheckPrologue(eu4_base + eu4::kHookPhysfsPlatformOpenRead.rva,
                                         eu4::kHookPhysfsPlatformOpenRead.prologue,
                                         eu4::kHookPhysfsPlatformOpenRead.len)) {
                g_vfs_open_installed = perf_hook::InstallHookNear5(
                    eu4::kHookPhysfsPlatformOpenRead.name,
                    eu4_base + eu4::kHookPhysfsPlatformOpenRead.rva,
                    eu4::kHookPhysfsPlatformOpenRead.prologue,
                    eu4::kHookPhysfsPlatformOpenRead.len,
                    eu4::kHookPhysfsPlatformOpenRead.near_len,
                    reinterpret_cast<void*>(&DetourPhysfsPlatformOpenRead),
                    reinterpret_cast<void**>(&g_orig_physfs_open));
            }
            if (perf_hook::CheckPrologue(eu4_base + eu4::kHookPhysfsPlatformDelete.rva,
                                         eu4::kHookPhysfsPlatformDelete.prologue,
                                         eu4::kHookPhysfsPlatformDelete.len)) {
                g_vfs_exists_installed = perf_hook::InstallHookNear5(
                    eu4::kHookPhysfsPlatformDelete.name,
                    eu4_base + eu4::kHookPhysfsPlatformDelete.rva,
                    eu4::kHookPhysfsPlatformDelete.prologue,
                    eu4::kHookPhysfsPlatformDelete.len,
                    eu4::kHookPhysfsPlatformDelete.near_len,
                    reinterpret_cast<void*>(&DetourPhysfsPlatformDelete),
                    reinterpret_cast<void**>(&g_orig_physfs_exists));
            }
        }
        char buf[220];
        sprintf_s(buf, "  [P3+P5A " EU4_PERF_VERSION_TAG "] VFS Cache Stat=%s OpenRead=%s DeleteInval=%s (SEQUENTIAL_SCAN, auto-reclaim): %s",
                  g_vfs_installed ? "OK" : "OFF",
                  g_vfs_open_installed ? "OK" : "OFF",
                  g_vfs_exists_installed ? "OK" : "OFF",
                  cfg.verify_parser ? "SHADOW_VERIFY" : "FAST_ACCEL");
        AppendLog(buf);

        if (!cfg.verify_parser) {
            g_fn_physfs_read_bytes = reinterpret_cast<FnPhysfsReadBytes>(eu4_base + eu4::RVA_Fn_PhysfsReadBytes);
            g_fn_md5_update        = reinterpret_cast<FnMd5Update>(eu4_base + eu4::RVA_Fn_Md5Update);
            if (perf_hook::CheckPrologue(eu4_base + eu4::kHookCalcChecksumHashFile.rva,
                                         eu4::kHookCalcChecksumHashFile.prologue,
                                         eu4::kHookCalcChecksumHashFile.len)) {
                g_checksum_installed = perf_hook::InstallHookNear5(
                    eu4::kHookCalcChecksumHashFile.name,
                    eu4_base + eu4::kHookCalcChecksumHashFile.rva,
                    eu4::kHookCalcChecksumHashFile.prologue,
                    eu4::kHookCalcChecksumHashFile.len,
                    eu4::kHookCalcChecksumHashFile.near_len,
                    reinterpret_cast<void*>(&DetourCalcChecksumHashFile),
                    reinterpret_cast<void**>(&g_orig_checksum_hash));
            }
            sprintf_s(buf, "  [P5C] AVX2 Zero-Copy CRLF CalcChecksum_HashFile (512KB chunk): %s",
                      g_checksum_installed ? "OK" : "OFF");
            AppendLog(buf);

            if (eu4::kHookChecksumTaskInvoke.rva && eu4::kHookDatabaseLoad.rva && eu4::kHookMenuChecksumPoll.rva) {
                QueryPerformanceFrequency(&g_checksum_qpc_freq);
                g_menu_checksum_logged.store(false, std::memory_order_relaxed);
                if (!g_db_load_done_evt) {
                    g_db_load_done_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                } else {
                    ResetEvent(g_db_load_done_evt);
                }
                if (g_db_load_done_evt &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookChecksumTaskInvoke.rva,
                                             eu4::kHookChecksumTaskInvoke.prologue,
                                             eu4::kHookChecksumTaskInvoke.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookDatabaseLoad.rva,
                                             eu4::kHookDatabaseLoad.prologue,
                                             eu4::kHookDatabaseLoad.len) &&
                    perf_hook::CheckPrologue(eu4_base + eu4::kHookMenuChecksumPoll.rva,
                                             eu4::kHookMenuChecksumPoll.prologue,
                                             eu4::kHookMenuChecksumPoll.len)) {
                    perf_hook::PatchTransaction txn(false);
                    const bool h1 = perf_hook::InstallHookNear5(
                        eu4::kHookChecksumTaskInvoke.name,
                        eu4_base + eu4::kHookChecksumTaskInvoke.rva,
                        eu4::kHookChecksumTaskInvoke.prologue,
                        eu4::kHookChecksumTaskInvoke.len,
                        eu4::kHookChecksumTaskInvoke.near_len,
                        reinterpret_cast<void*>(&DetourChecksumTaskInvoke),
                        reinterpret_cast<void**>(&g_orig_checksum_invoke));
                    const bool h2 = h1 && perf_hook::InstallHookNear5(
                        eu4::kHookDatabaseLoad.name,
                        eu4_base + eu4::kHookDatabaseLoad.rva,
                        eu4::kHookDatabaseLoad.prologue,
                        eu4::kHookDatabaseLoad.len,
                        eu4::kHookDatabaseLoad.near_len,
                        reinterpret_cast<void*>(&DetourDatabaseLoad),
                        reinterpret_cast<void**>(&g_orig_database_load));
                    const bool h3 = h2 && perf_hook::InstallHookNear5(
                        eu4::kHookMenuChecksumPoll.name,
                        eu4_base + eu4::kHookMenuChecksumPoll.rva,
                        eu4::kHookMenuChecksumPoll.prologue,
                        eu4::kHookMenuChecksumPoll.len,
                        eu4::kHookMenuChecksumPoll.near_len,
                        reinterpret_cast<void*>(&DetourMenuChecksumPoll),
                        reinterpret_cast<void**>(&g_orig_menu_checksum));
                    g_checksum_defer_installed = (h1 && h2 && h3);
                    if (g_checksum_defer_installed) {
                        txn.Commit();
                    } else {
                        SetEvent(g_db_load_done_evt);
                    }
                }
                sprintf_s(buf, "  [ChecksumDefer] Defer startup checksum until DB load completes: %s",
                          g_checksum_defer_installed ? "OK" : "OFF");
                AppendLog(buf);
            }
        }
    }

    if (cfg.fast_metascript) {
        bool mc_ok = false, mp_ok = false;
        if (eu4::kHookMetaCond.rva && eu4::kHookMetaCond.near_len >= 5u &&
            eu4::kHookMetaParam.rva && eu4::kHookMetaParam.near_len >= 5u &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookMetaCond.rva,
                                     eu4::kHookMetaCond.prologue,
                                     eu4::kHookMetaCond.len) &&
            perf_hook::CheckPrologue(eu4_base + eu4::kHookMetaParam.rva,
                                     eu4::kHookMetaParam.prologue,
                                     eu4::kHookMetaParam.len)) {
            perf_hook::PatchTransaction txn(false);
            mc_ok = perf_hook::InstallHookNear5(
                eu4::kHookMetaCond.name,
                eu4_base + eu4::kHookMetaCond.rva,
                eu4::kHookMetaCond.prologue,
                eu4::kHookMetaCond.len,
                eu4::kHookMetaCond.near_len,
                reinterpret_cast<void*>(&DetourMetaCond),
                reinterpret_cast<void**>(&g_orig_meta_cond));
            mp_ok = mc_ok && perf_hook::InstallHookNear5(
                eu4::kHookMetaParam.name,
                eu4_base + eu4::kHookMetaParam.rva,
                eu4::kHookMetaParam.prologue,
                eu4::kHookMetaParam.len,
                eu4::kHookMetaParam.near_len,
                reinterpret_cast<void*>(&DetourMetaParam),
                reinterpret_cast<void**>(&g_orig_meta_param));
            if (mc_ok && mp_ok) txn.Commit();
        }
        g_meta_installed = (mc_ok && mp_ok);
        char buf[180];
        sprintf_s(buf, "  [P4 v2.0] Pre-Hashed Linear O(L) Metascript Expander (%s): %s",
                  cfg.verify_parser ? "SHADOW_VERIFY" : "FAST_ACCEL",
                  g_meta_installed ? "OK" : "FAILED");
        AppendLog(buf);
    }

    return g_lexer_installed || g_fixed_installed || g_vfs_installed ||
           g_vfs_open_installed || g_vfs_exists_installed ||
           g_checksum_installed || g_checksum_defer_installed || g_meta_installed;
}

void OnStartupPhaseDone() {
    if (g_vfs_cache.IsStartupDone()) return;
    g_prefetch_launch_armed.store(false, std::memory_order_release);
    g_startup_prefetch.stop_recording();
    g_startup_prefetch.cancel_and_join();
    if (g_prefetch_learning.exchange(false, std::memory_order_acq_rel) &&
        !g_prefetch_manifest_path.empty() && g_startup_prefetch.recorded_count() >= 16u) {
        if (g_startup_prefetch.save_manifest(g_prefetch_manifest_path, g_prefetch_playset_hash)) {
            char pbuf[180];
            sprintf_s(pbuf, "  [Prefetch] Learned startup manifest: %zu files saved.",
                      g_startup_prefetch.recorded_count());
            AppendLog(pbuf);
        }
    } else {
        const auto pst = g_startup_prefetch.stats();
        if (pst.files_scheduled > 0) {
            char pbuf[200];
            sprintf_s(pbuf, "  [Prefetch] Warm OS page-cache prefetch: %llu/%llu files (%.1f MB, %.1f ms).",
                      static_cast<unsigned long long>(pst.files_prefetched),
                      static_cast<unsigned long long>(pst.files_scheduled),
                      static_cast<double>(pst.bytes_prefetched) / (1024.0 * 1024.0),
                      static_cast<double>(pst.elapsed_us) / 1000.0);
            AppendLog(pbuf);
        }
    }
    const uint32_t reclaimed = g_vfs_cache.CachedDirCount();
    g_vfs_cache.ReclaimAfterStartup();
    if (reclaimed > 0) {
        char buf[160];
        sprintf_s(buf, "  [P3] Startup phase complete: reclaimed %u cached VFS directories.", reclaimed);
        AppendLog(buf);
    }
}

void PreUnhookParserAccel(bool process_terminating) {
    (void)process_terminating;
    if (g_db_load_done_evt) {
        SetEvent(g_db_load_done_evt);
    }
}

void ShutdownParserAccel(bool process_terminating) {
    if (g_db_load_done_evt) {
        SetEvent(g_db_load_done_evt);
    }
    g_startup_prefetch.shutdown(process_terminating);
    if (!process_terminating) {
        for (uint32_t waited = 0; waited < 5000u && g_checksum_inflight.load(std::memory_order_acquire) != 0u; ++waited) {
            Sleep(1);
        }
        if (g_db_load_done_evt && g_checksum_inflight.load(std::memory_order_acquire) == 0u) {
            CloseHandle(g_db_load_done_evt);
            g_db_load_done_evt = nullptr;
        }
        g_checksum_defer_installed = false;
        OnStartupPhaseDone();
        AcquireSRWLockExclusive(&g_tok_build_lock);
        TokTable* cur = g_active_tok_tbl.exchange(nullptr, std::memory_order_acq_rel);
        delete cur;
        for (TokTable* t : g_retired_tok_tbls) {
            delete t;
        }
        g_retired_tok_tbls.clear();
        g_tok_synced_dyn.store(0u, std::memory_order_release);
        g_tok_synced_beg.store(0u, std::memory_order_release);
        g_tok_synced_ses.store(0u, std::memory_order_release);
        g_tok_synced_first    = nullptr;
        g_tok_synced_last     = nullptr;
        g_tok_synced_first_fp = 0;
        g_tok_synced_last_fp  = 0;
        ReleaseSRWLockExclusive(&g_tok_build_lock);
    }
    g_lexer_installed = false;
    g_fixed_installed = false;
    g_vfs_installed   = false;
    g_vfs_open_installed = false;
    g_vfs_exists_installed = false;
    g_checksum_installed = false;
    g_meta_installed  = false;
}

ParserStats GetParserStats() {
    ParserStats s{};
    s.lexer_active           = g_lexer_installed;
    s.fixed_active           = g_fixed_installed;
    s.vfs_active             = g_vfs_installed;
    s.meta_active            = g_meta_installed;
    s.verify_mode            = g_cfg.verify_parser;
    s.simd_level             = static_cast<uint8_t>(g_simd_level);
    s.unicode_coexist_active = eng::compat::g_foreign_lexer_hooked.load(std::memory_order_relaxed) ||
                               eng::compat::g_foreign_qstr_hooked.load(std::memory_order_relaxed);
    TokTable* tbl = g_active_tok_tbl.load(std::memory_order_acquire);
    s.tok_map_entries         = tbl ? tbl->entries.load(std::memory_order_relaxed) : 0;
    s.vfs_dirs_cached         = g_vfs_cache.CachedDirCount();
    s.lexer_calls             = g_lexer_calls.load(std::memory_order_relaxed);
    s.lexer_fast_hits         = g_lexer_fast_hits.load(std::memory_order_relaxed);
    s.lexer_qstr_hits         = g_lexer_qstr_hits.load(std::memory_order_relaxed);
    s.lexer_unicode_fallbacks = g_lexer_unicode_fallbacks.load(std::memory_order_relaxed);
    s.lexer_tok_lookups       = g_lexer_tok_lookups.load(std::memory_order_relaxed);
    s.fixed_calls             = g_fixed_calls.load(std::memory_order_relaxed);
    s.fixed_fast_hits         = g_fixed_fast_hits.load(std::memory_order_relaxed);
    s.vfs_calls               = g_vfs_calls.load(std::memory_order_relaxed);
    s.vfs_fast_hits           = g_vfs_fast_hits.load(std::memory_order_relaxed);
    s.vfs_neg_hits            = g_vfs_neg_hits.load(std::memory_order_relaxed);
    s.meta_calls              = g_meta_calls.load(std::memory_order_relaxed);
    s.meta_fast_hits          = g_meta_fast_hits.load(std::memory_order_relaxed);
    s.tok_verified            = g_tok_verified.load(std::memory_order_relaxed);
    s.tok_mismatches          = g_tok_mismatches.load(std::memory_order_relaxed);
    s.fixed_verified          = g_fixed_verified.load(std::memory_order_relaxed);
    s.fixed_mismatches        = g_fixed_mismatches.load(std::memory_order_relaxed);
    s.vfs_verified            = g_vfs_verified.load(std::memory_order_relaxed);
    s.vfs_mismatches          = g_vfs_mismatches.load(std::memory_order_relaxed);
    s.meta_verified           = g_meta_verified.load(std::memory_order_relaxed);
    s.meta_mismatches         = g_meta_mismatches.load(std::memory_order_relaxed);
    return s;
}

}
