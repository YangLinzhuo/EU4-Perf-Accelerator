#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "zip_accel.h"
#include "zip_core.h"
#include "eu4_rvas.h"
#include "eu4_version.h"
#include "cpu_features.h"
#include "hook_util.h"
#include "async_log.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace eu4_zip {

namespace {

using FnDeflateStream = int32_t(__fastcall*)(
    void* this_zip, void* in_stream, uint8_t* scratch, uint64_t scratch_sz,
    uint32_t* out_crc32, int32_t level);
using FnExtractFile = bool(__fastcall*)(
    void* this_zip, void* out_stream, const eu4::MsvcString* entry_name);

using FnStreamRead    = bool(__fastcall*)(void* stream, void* dst, int32_t len);
using FnStreamWrite   = void(__fastcall*)(void* stream, const void* src, int64_t len);
using FnStreamSeek    = void(__fastcall*)(void* stream, int32_t pos);
using FnStreamGetSize = int32_t(__fastcall*)(void* stream);

ZipAccelConfig  g_cfg{};
uintptr_t       g_eu4_base = 0;
bool            g_installed_deflate = false;
bool            g_installed_extract = false;
FnDeflateStream g_orig_deflate = nullptr;
FnExtractFile   g_orig_extract = nullptr;

std::mutex    g_stats_mtx;
ZipAccelStats g_stats{};
double        g_qpc_to_ms = 0.0;

inline double NowMs() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return static_cast<double>(li.QuadPart) * g_qpc_to_ms;
}

inline int32_t StreamGetSize(void* stream) {
    auto** vt = *reinterpret_cast<void***>(stream);
    auto fn = reinterpret_cast<FnStreamGetSize>(vt[0x88 / sizeof(void*)]);
    return fn(stream);
}

inline void StreamSeek(void* stream, int32_t pos) {
    auto** vt = *reinterpret_cast<void***>(stream);
    auto fn = reinterpret_cast<FnStreamSeek>(vt[0x60 / sizeof(void*)]);
    fn(stream, pos);
}

inline bool StreamReadExact(void* stream, uint8_t* dst, size_t len) {
    auto** vt = *reinterpret_cast<void***>(stream);
    auto fn = reinterpret_cast<FnStreamRead>(vt[0x20 / sizeof(void*)]);
    constexpr size_t kStep = 64u * 1024u * 1024u;
    size_t off = 0;
    while (off < len) {
        int32_t n = static_cast<int32_t>((std::min)(kStep, len - off));
        if (!fn(stream, dst + off, n)) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

inline bool StreamReadChecked(void* stream, uint8_t* dst, int32_t len) {
    auto** vt = *reinterpret_cast<void***>(stream);
    auto fn = reinterpret_cast<FnStreamRead>(vt[0x20 / sizeof(void*)]);
    return fn(stream, dst, len);
}

inline void StreamWriteChunked(void* stream, const uint8_t* src, size_t len) {
    auto** vt = *reinterpret_cast<void***>(stream);
    auto fn = reinterpret_cast<FnStreamWrite>(vt[0x50 / sizeof(void*)]);
    constexpr size_t kStep = 4u * 1024u * 1024u;
    size_t off = 0;
    while (off < len) {
        size_t n = (std::min)(kStep, len - off);
        fn(stream, src + off, static_cast<int64_t>(n));
        off += n;
    }
}

using eng::zip::ZipLocalHeader;

int32_t __fastcall Hook_DeflateStream(
    void* this_zip,
    void* in_stream,
    uint8_t* scratch,
    uint64_t scratch_sz,
    uint32_t* out_crc32,
    int32_t level) {

    if (!g_cfg.parallel_deflate || !this_zip || !in_stream || !out_crc32 || level < 1 || level > 9) {
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    void* out_stream = *reinterpret_cast<void**>(this_zip);
    if (!out_stream) {
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    int32_t total_size = StreamGetSize(in_stream);
    if (total_size <= 0 || total_size > 1024 * 1024 * 1024) {
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    double t0 = NowMs();

    std::vector<uint8_t> src_buf;
    std::vector<uint8_t> comp_buf;
    try {
        src_buf.resize(static_cast<size_t>(total_size));
    } catch (...) {
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    StreamSeek(in_stream, 0);
    if (!StreamReadExact(in_stream, src_buf.data(), src_buf.size())) {
        StreamSeek(in_stream, 0);
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    uint32_t final_crc = 0;
    bool ok = false;
    try {
        ok = ParallelDeflateRaw(
            src_buf.data(), src_buf.size(), level, *out_crc32,
            g_cfg.max_threads, comp_buf, final_crc);
    } catch (...) {
        ok = false;
    }

    if (!ok || comp_buf.empty() || comp_buf.size() > 0x7FFFFFFFu) {
        StreamSeek(in_stream, 0);
        return g_orig_deflate(this_zip, in_stream, scratch, scratch_sz, out_crc32, level);
    }

    StreamWriteChunked(out_stream, comp_buf.data(), comp_buf.size());
    *out_crc32 = final_crc;

    double dt_ms = NowMs() - t0;
    {
        std::lock_guard<std::mutex> lk(g_stats_mtx);
        g_stats.deflate_calls++;
        if (src_buf.size() >= 512u * 1024u) g_stats.deflate_parallel_calls++;
        g_stats.deflate_bytes_in += src_buf.size();
        g_stats.deflate_bytes_out += comp_buf.size();
        g_stats.deflate_total_ms += dt_ms;
    }

    if (g_cfg.log_path[0] && src_buf.size() >= 1024u * 1024u) {
        char buf[256];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            EU4_PERF_LOG_PREFIX " [ZipAccel] Deflate %.2f MB -> %.2f MB (%.1f%%) in %.1f ms (level=%d, crc=0x%08X)",
            static_cast<double>(src_buf.size()) / (1024.0 * 1024.0),
            static_cast<double>(comp_buf.size()) / (1024.0 * 1024.0),
            100.0 * static_cast<double>(comp_buf.size()) / static_cast<double>(src_buf.size()),
            dt_ms, level, final_crc);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }

    return static_cast<int32_t>(comp_buf.size());
}

bool __fastcall Hook_ExtractFile(
    void* this_zip,
    void* out_stream,
    const eu4::MsvcString* entry_name) {

    if (!g_cfg.fast_inflate || !this_zip || !out_stream || !entry_name) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    const auto* zip_bytes = reinterpret_cast<const uint8_t*>(this_zip);
    uint16_t num_entries = *reinterpret_cast<const uint16_t*>(zip_bytes + 0x32);
    auto* const* entries = *reinterpret_cast<uint8_t* const* const*>(zip_bytes + 0x10);
    if (num_entries == 0 || !entries) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    const char* target_name = entry_name->c_str();
    const uint8_t* entry = nullptr;
    for (uint16_t i = 0; i < num_entries; ++i) {
        const uint8_t* e = entries[i];
        if (!e) break;
        const char* ename = *reinterpret_cast<const char* const*>(e + 0x30);
        if (!ename) break;
        if (std::strcmp(ename, target_name) == 0) {
            entry = e;
            break;
        }
    }

    if (!entry) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    uint16_t version_needed = *reinterpret_cast<const uint16_t*>(entry + 0x06);
    uint16_t gp_flags       = *reinterpret_cast<const uint16_t*>(entry + 0x08);
    uint16_t method         = *reinterpret_cast<const uint16_t*>(entry + 0x0A);
    uint16_t mod_time       = *reinterpret_cast<const uint16_t*>(entry + 0x0C);
    uint16_t mod_date       = *reinterpret_cast<const uint16_t*>(entry + 0x0E);
    uint32_t expected_crc   = *reinterpret_cast<const uint32_t*>(entry + 0x10);
    uint32_t comp_size      = *reinterpret_cast<const uint32_t*>(entry + 0x14);
    uint32_t uncomp_size    = *reinterpret_cast<const uint32_t*>(entry + 0x18);
    uint16_t fname_len      = *reinterpret_cast<const uint16_t*>(entry + 0x1C);
    uint32_t local_hdr_off  = *reinterpret_cast<const uint32_t*>(entry + 0x2A);

    if (method != 8u || (gp_flags & 8u) != 0u ||
        comp_size < 65536u || uncomp_size < 65536u ||
        comp_size > 512u * 1024u * 1024u || uncomp_size > 1024u * 1024u * 1024u) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    void* in_stream = *reinterpret_cast<void**>(this_zip);
    if (!in_stream) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    double t0 = NowMs();

    if (local_hdr_off > 0x7FFFFFFFu) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }
    StreamSeek(in_stream, static_cast<int32_t>(local_hdr_off));
    ZipLocalHeader lfh{};
    if (!StreamReadChecked(in_stream, reinterpret_cast<uint8_t*>(&lfh), 30) ||
        lfh.signature != 0x04034B50u) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    if (lfh.version_needed != version_needed ||
        lfh.gp_flags != gp_flags ||
        lfh.method != method ||
        lfh.mod_time != mod_time ||
        lfh.mod_date != mod_date ||
        lfh.fname_len != fname_len ||
        lfh.crc32 != expected_crc ||
        lfh.comp_size != comp_size ||
        lfh.uncomp_size != uncomp_size) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    uint64_t data_pos = static_cast<uint64_t>(local_hdr_off) + 30u + lfh.fname_len + lfh.extra_len;
    if (data_pos > 0x7FFFFFFFu) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }
    StreamSeek(in_stream, static_cast<int32_t>(data_pos));

    std::vector<uint8_t> comp_buf;
    std::vector<uint8_t> out_buf;
    try {
        comp_buf.resize(comp_size);
        out_buf.resize(uncomp_size);
    } catch (...) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    if (!StreamReadExact(in_stream, comp_buf.data(), comp_buf.size())) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    if (!FastInflateRaw(comp_buf.data(), comp_buf.size(), out_buf.data(), out_buf.size(), expected_crc)) {
        return g_orig_extract(this_zip, out_stream, entry_name);
    }

    StreamWriteChunked(out_stream, out_buf.data(), out_buf.size());

    double dt_ms = NowMs() - t0;
    {
        std::lock_guard<std::mutex> lk(g_stats_mtx);
        g_stats.inflate_calls++;
        g_stats.inflate_fast_calls++;
        g_stats.inflate_bytes_in += comp_size;
        g_stats.inflate_bytes_out += uncomp_size;
        g_stats.inflate_total_ms += dt_ms;
    }

    if (g_cfg.log_path[0] && uncomp_size >= 1024u * 1024u) {
        char buf[256];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
            EU4_PERF_LOG_PREFIX " [ZipAccel] Inflate \"%s\" %.2f MB -> %.2f MB in %.1f ms (libdeflate, crc=0x%08X)",
            target_name,
            static_cast<double>(comp_size) / (1024.0 * 1024.0),
            static_cast<double>(uncomp_size) / (1024.0 * 1024.0),
            dt_ms, expected_crc);
        eng::log::AppendLinePath(g_cfg.log_path, buf);
    }

    return true;
}

}

bool ParallelDeflateRaw(
    const uint8_t* src,
    size_t src_len,
    int level,
    uint32_t init_crc_inv,
    int max_threads,
    std::vector<uint8_t>& out_deflate,
    uint32_t& out_final_crc) {
    return eng::zip::ParallelDeflateRaw(src, src_len, level, init_crc_inv, max_threads, out_deflate, out_final_crc);
}

bool FastInflateRaw(
    const uint8_t* comp,
    size_t comp_len,
    uint8_t* dst,
    size_t dst_len,
    uint32_t expected_crc) {
    return eng::zip::FastInflateRaw(comp, comp_len, dst, dst_len, expected_crc);
}

bool InitZipAccel(uintptr_t eu4_base, const ZipAccelConfig& cfg) {
    g_cfg = cfg;
    g_eu4_base = eu4_base;
    if (!cfg.enabled || !eu4_base) return false;

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    g_qpc_to_ms = (freq.QuadPart > 0) ? (1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    if (cfg.parallel_deflate) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookZipDeflateStream.rva,
                eu4::kHookZipDeflateStream.prologue, eu4::kHookZipDeflateStream.len)) {
            void* orig = nullptr;
            if (perf_hook::InstallHookNear5(
                    eu4::kHookZipDeflateStream.name,
                    eu4_base + eu4::kHookZipDeflateStream.rva,
                    eu4::kHookZipDeflateStream.prologue,
                    eu4::kHookZipDeflateStream.len,
                    eu4::kHookZipDeflateStream.near_len,
                    reinterpret_cast<void*>(&Hook_DeflateStream), &orig)) {
                g_orig_deflate = reinterpret_cast<FnDeflateStream>(orig);
                g_installed_deflate = true;
            }
        }
    }

    if (cfg.fast_inflate) {
        if (perf_hook::CheckPrologue(eu4_base + eu4::kHookZipExtractFile.rva,
                eu4::kHookZipExtractFile.prologue, eu4::kHookZipExtractFile.len)) {
            void* orig = nullptr;
            if (perf_hook::InstallHookNear5(
                    eu4::kHookZipExtractFile.name,
                    eu4_base + eu4::kHookZipExtractFile.rva,
                    eu4::kHookZipExtractFile.prologue,
                    eu4::kHookZipExtractFile.len,
                    eu4::kHookZipExtractFile.near_len,
                    reinterpret_cast<void*>(&Hook_ExtractFile), &orig)) {
                g_orig_extract = reinterpret_cast<FnExtractFile>(orig);
                g_installed_extract = true;
            }
        }
    }

    if (cfg.log_path[0]) {
        char buf[256];
        sprintf_s(buf, EU4_PERF_LOG_PREFIX " [ZipAccel] Deflate=%s (zlib-ng), Inflate=%s (libdeflate), max_threads=%d%s",
            g_installed_deflate ? "OK" : "OFF",
            g_installed_extract ? "OK" : "OFF",
            cfg.max_threads,
            eng::cpu::IsLowRamMachine() ? " (low-RAM cap=2)" : "");
        eng::log::AppendLinePath(cfg.log_path, buf);
    }

    return g_installed_deflate || g_installed_extract;
}

void ShutdownZipAccel(bool process_terminating) {
    (void)process_terminating;
    g_installed_deflate = false;
    g_installed_extract = false;
}

}
