#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "mp_transfer_accel.h"
#include "eu4_rvas.h"
#include "eu4_version.h"
#include "hook_util.h"
#include "async_log.h"
#include "sig_engine.h"
#include "zip_core.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace eu4_mp {

namespace {

using FnLargeFileDtor     = void*(__fastcall*)(void* self, uint32_t flags);
using FnLargeFileStart    = void(__fastcall*)(void* self, void* send_data_sptr, uint8_t flush_session, uint8_t bChunkByPercent);
using FnLargeFileAccept   = void(__fastcall*)(void* self, void* chunk_vec, int32_t chunk_idx);
using FnLargeFileSendNext = void(__fastcall*)(void* self, int32_t acked_chunk);
using FnLargeFileUpdate   = void(__fastcall*)(void* self);
using FnNakamaSend        = uint8_t(__fastcall*)(void* self, void* peer, const void* data, int32_t len, uint8_t bReliable);
using FnNakamaSendInt     = uint8_t(__fastcall*)(void* self, void* peer, const void* data, int32_t len, uint8_t bReliable, uint8_t immediateFlush);
using FnSteamSendPacket   = uint8_t(__fastcall*)(void* self, void* steam_id_ptr, const void* data, int32_t len, uint8_t channel);
using FnReaderReadBlob    = void(__fastcall*)(void* reader, void* out_vec);
using FnLexerGetNextToken = int32_t(__fastcall*)(void* lexer);
using FnReaderMacro       = void*(__fastcall*)(void* reader, void* tmp_tok_out);
using FnBase64Decode      = int32_t(__fastcall*)(void* dst, const char* src, int32_t src_len);
using FnVecCharInsert     = void(__fastcall*)(void* vec, void* pos, const void* beg, const void* end);
using FnWriterWriteBlob   = void(__fastcall*)(void* writer, const char* key, const void* src_vec, int32_t start_off, int32_t end_off);
using FnWriterWriteKey    = void(__fastcall*)(void* writer, const char* key);
using FnWriterWriteBrace  = void(__fastcall*)(void* writer);
using FnWriterWriteString = void(__fastcall*)(void* writer, const char* cstr);

FnLargeFileDtor     g_orig_dtor       = nullptr;
FnLargeFileStart    g_orig_start      = nullptr;
FnLargeFileAccept   g_orig_accept     = nullptr;
FnLargeFileSendNext g_orig_send_next  = nullptr;
FnLargeFileUpdate   g_orig_update     = nullptr;
FnNakamaSend        g_orig_nakama     = nullptr;
FnSteamSendPacket   g_orig_steam_send = nullptr;
FnReaderReadBlob    g_orig_read_blob  = nullptr;
FnWriterWriteBlob   g_orig_write_blob = nullptr;

FnNakamaSendInt     g_fn_nakama_int      = nullptr;
FnReaderMacro       g_fn_reader_macro    = nullptr;
FnBase64Decode      g_fn_base64_decode   = nullptr;
FnVecCharInsert     g_fn_vec_char_insert = nullptr;
FnWriterWriteKey    g_fn_writer_key      = nullptr;
FnWriterWriteBrace  g_fn_writer_open     = nullptr;
FnWriterWriteBrace  g_fn_writer_close    = nullptr;
FnWriterWriteString g_fn_writer_str      = nullptr;

ckit::mp::TransferWindowManager g_mgr{};
ckit::mp::MpTransferPolicy      g_policy{};
std::atomic<uint8_t>            g_transport_kind{static_cast<uint8_t>(ckit::mp::TransportKind::Unknown)};
bool                            g_steam_backend_present = false;
bool                            g_active                = false;
double                          g_qpc_to_sec            = 0.0;
char                            g_log_path[512]         = {};

thread_local bool t_send_backpressure = false;

inline double NowSec() noexcept {
    LARGE_INTEGER q{};
    QueryPerformanceCounter(&q);
    return static_cast<double>(q.QuadPart) * g_qpc_to_sec;
}

inline void LogMp(const char* msg) {
    if (g_log_path[0]) eng::log::AppendLinePath(g_log_path, msg);
}

struct MsvcRefCountBase {
    void* const*  vtable;
    volatile LONG uses;
    volatile LONG weaks;
};
static_assert(offsetof(MsvcRefCountBase, vtable) == 0, "MsvcRefCountBase vtable offset");
static_assert(offsetof(MsvcRefCountBase, uses) == 8, "MsvcRefCountBase uses offset");
static_assert(offsetof(MsvcRefCountBase, weaks) == 12, "MsvcRefCountBase weaks offset");

struct MsvcVecChar {
    char* beg;
    char* end;
    char* cap;
};
static_assert(sizeof(MsvcVecChar) == 24, "MsvcVecChar size");

struct MsvcSharedPtrVec {
    MsvcVecChar*      ptr;
    MsvcRefCountBase* ctrl;
};
static_assert(sizeof(MsvcSharedPtrVec) == 16, "MsvcSharedPtrVec size");

struct SelfOwnedZipBlock {
    MsvcRefCountBase     cb;
    MsvcVecChar          vec_view;
    std::vector<uint8_t> storage;

    static void __fastcall Destroy(void* raw) {
        auto* b = reinterpret_cast<SelfOwnedZipBlock*>(raw);
        b->vec_view = {nullptr, nullptr, nullptr};
        std::vector<uint8_t>().swap(b->storage);
    }
    static void __fastcall DeleteThis(void* raw) {
        delete reinterpret_cast<SelfOwnedZipBlock*>(raw);
    }
};
static_assert(offsetof(SelfOwnedZipBlock, cb) == 0, "SelfOwnedZipBlock cb must be at offset 0");

void* const kSelfOwnedZipVtbl[2] = {
    reinterpret_cast<void*>(&SelfOwnedZipBlock::Destroy),
    reinterpret_cast<void*>(&SelfOwnedZipBlock::DeleteThis)
};

void ReleaseMsvcSharedPtr(void* sptr) {
    if (!sptr) return;
    auto* sp = reinterpret_cast<MsvcSharedPtrVec*>(sptr);
    MsvcRefCountBase* cb = sp->ctrl;
    if (!cb) return;
    if (InterlockedDecrement(&cb->uses) == 0) {
        using FnVirtual0 = void(__fastcall*)(void*);
        reinterpret_cast<FnVirtual0>(cb->vtable[0])(cb);
        if (InterlockedDecrement(&cb->weaks) == 0) {
            reinterpret_cast<FnVirtual0>(cb->vtable[1])(cb);
        }
    }
}

bool SafeReadSendVecSpan(void* send_data_sptr, const uint8_t*& out_beg, size_t& out_bytes) {
    out_beg   = nullptr;
    out_bytes = 0u;
    if (!send_data_sptr) return false;
    __try {
        const auto* vec_ptr = *reinterpret_cast<const uint8_t* const*>(send_data_sptr);
        if (!vec_ptr) return false;
        const uintptr_t beg = *reinterpret_cast<const uintptr_t*>(vec_ptr + 0);
        const uintptr_t end = *reinterpret_cast<const uintptr_t*>(vec_ptr + 8);
        if (beg == 0u || end < beg || (end - beg) > (1024ULL * 1024ULL * 1024ULL)) return false;
        out_beg   = reinterpret_cast<const uint8_t*>(beg);
        out_bytes = static_cast<size_t>(end - beg);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool IsHotJoinDataFileName(const uint8_t* largefile_bytes) {
    if (!largefile_bytes) return false;
    __try {
        const auto* s = reinterpret_cast<const eu4::MsvcString*>(largefile_bytes + 0x68);
        if (s->size != 11u) return false;
        const char* p = s->c_str();
        return p && std::memcmp(p, "HotJoinData", 11u) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void PumpWindowLocked(void* self, const ckit::mp::PumpPlan& plan) {
    if (plan.start_chunk >= plan.end_chunk_excl) return;
    auto* bytes = reinterpret_cast<uint8_t*>(self);
    for (int32_t c = plan.start_chunk; c < plan.end_chunk_excl; ++c) {
        if (bytes[0x54] == 0u) break;
        const int32_t total_chunks = *reinterpret_cast<const int32_t*>(bytes + 0x48);
        const int32_t rx_chunks    = *reinterpret_cast<const int32_t*>(bytes + 0x4C);
        if (rx_chunks >= total_chunks || c >= total_chunks) break;

        *reinterpret_cast<int32_t*>(bytes + 0x90) = c - 1;
        t_send_backpressure = false;
        g_orig_send_next(self, c - 1);

        const int32_t after_sent = *reinterpret_cast<const int32_t*>(bytes + 0x90);
        const bool send_ok = (after_sent == c) && !t_send_backpressure;
        if (!g_mgr.OnChunkSendResult(reinterpret_cast<uintptr_t>(self), c, send_ok, NowSec())) {
            break;
        }
    }
}

void* __fastcall DetourLargeFileDtor(void* self, uint32_t flags) {
    g_mgr.OnTransferDestroyed(reinterpret_cast<uintptr_t>(self));
    return g_orig_dtor(self, flags);
}

void __fastcall DetourLargeFileStart(void* self, void* send_data_sptr, uint8_t flush_session, uint8_t bChunkByPercent) {
    const uint8_t* raw_beg = nullptr;
    size_t total_bytes = 0u;
    if (SafeReadSendVecSpan(send_data_sptr, raw_beg, total_bytes) && total_bytes > 0u) {
        auto tk = static_cast<ckit::mp::TransportKind>(g_transport_kind.load(std::memory_order_relaxed));
        if (tk == ckit::mp::TransportKind::Unknown) {
            tk = g_steam_backend_present ? ckit::mp::TransportKind::SteamP2P : ckit::mp::TransportKind::Nakama;
        }
        auto* bytes = reinterpret_cast<uint8_t*>(self);

        MsvcSharedPtrVec zip_sptr{};
        bool used_hotjoin_zip = false;
        constexpr size_t kMinHotjoinZipBytes = 256u * 1024u;
        constexpr size_t kMaxHotjoinZipBytes = 512u * 1024u * 1024u;
        const bool already_zip = (total_bytes >= 4u &&
                                  raw_beg[0] == 'P' && raw_beg[1] == 'K' && raw_beg[2] == 3u && raw_beg[3] == 4u);
        if (g_policy.compress_hotjoin && bytes[0x8C] == 0u && !already_zip &&
            total_bytes >= kMinHotjoinZipBytes && total_bytes <= kMaxHotjoinZipBytes &&
            IsHotJoinDataFileName(bytes)) {
            const double t0 = NowSec();
            std::vector<uint8_t> zip_buf;
            if (eng::zip::BuildSingleEntryZip(raw_beg, total_bytes, "data",
                                              g_policy.hotjoin_zip_level, g_policy.hotjoin_zip_threads, zip_buf) &&
                !zip_buf.empty() && zip_buf.size() < (total_bytes * 85u) / 100u) {
                const size_t raw_orig_bytes = total_bytes;
                const size_t zip_size       = zip_buf.size();
                auto* blk = new (std::nothrow) SelfOwnedZipBlock{};
                if (blk) {
                    blk->cb.vtable = kSelfOwnedZipVtbl;
                    blk->cb.uses   = 1;
                    blk->cb.weaks  = 1;
                    blk->storage   = std::move(zip_buf);
                    char* zptr     = reinterpret_cast<char*>(blk->storage.data());
                    blk->vec_view  = {zptr, zptr + blk->storage.size(), zptr + blk->storage.capacity()};
                    zip_sptr.ptr   = &blk->vec_view;
                    zip_sptr.ctrl  = &blk->cb;

                    bytes[0x8C]      = 1u;
                    total_bytes      = zip_size;
                    used_hotjoin_zip = true;
                    g_mgr.RecordHotjoinCompressed(raw_orig_bytes, zip_size);

                    const double ms = (NowSec() - t0) * 1000.0;
                    char msg[256];
                    _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                                EU4_PERF_LOG_PREFIX " [MpTransfer] M5 Hotjoin ZIP: %.2f MB -> %.2f MB (%.1f%%) in %.1f ms (vanilla-compat _bCompressed=1)",
                                static_cast<double>(raw_orig_bytes) / (1024.0 * 1024.0),
                                static_cast<double>(zip_size) / (1024.0 * 1024.0),
                                100.0 * static_cast<double>(zip_size) / static_cast<double>(raw_orig_bytes),
                                ms);
                    LogMp(msg);
                }
            }
        }

        const int32_t chunk_sz = ckit::mp::ComputeAdaptiveChunkSize(total_bytes, tk, g_policy);
        const int32_t expected_chunks = static_cast<int32_t>(
            (total_bytes + static_cast<size_t>(chunk_sz) - 1u) / static_cast<size_t>(chunk_sz));
        *reinterpret_cast<int32_t*>(bytes + 0x50) = chunk_sz;

        g_mgr.OnStartTransfer(reinterpret_cast<uintptr_t>(self), total_bytes, expected_chunks, chunk_sz, tk, NowSec());

        if (used_hotjoin_zip) {
            g_orig_start(self, &zip_sptr, flush_session, 0u);
            ReleaseMsvcSharedPtr(send_data_sptr);
        } else {
            g_orig_start(self, send_data_sptr, flush_session, 0u);
        }
        return;
    }
    g_orig_start(self, send_data_sptr, flush_session, bChunkByPercent);
}

void __fastcall DetourLargeFileAccept(void* self, void* chunk_vec, int32_t chunk_idx) {
    g_mgr.NotifyChunkReceived(NowSec());
    g_orig_accept(self, chunk_vec, chunk_idx);
}

void __fastcall DetourLargeFileSendNext(void* self, int32_t acked_chunk) {
    const ckit::mp::PumpPlan plan = g_mgr.OnAckReceived(reinterpret_cast<uintptr_t>(self), acked_chunk, NowSec());
    if (!plan.handled) {
        g_orig_send_next(self, acked_chunk);
        return;
    }
    PumpWindowLocked(self, plan);
}

void __fastcall DetourLargeFileUpdate(void* self) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(self);
    if (bytes[0x54] != 0u) {
        const ckit::mp::PumpPlan plan = g_mgr.OnUpdateTick(reinterpret_cast<uintptr_t>(self), NowSec());
        if (plan.handled) {
            if (plan.start_chunk < plan.end_chunk_excl) {
                PumpWindowLocked(self, plan);
            }
            return;
        }
    }
    g_orig_update(self);
}

uint8_t __fastcall DetourNakamaSend(void* self, void* peer, const void* data, int32_t len, uint8_t bReliable) {
    g_transport_kind.store(static_cast<uint8_t>(ckit::mp::TransportKind::Nakama), std::memory_order_relaxed);
    uint8_t ok = 0u;
    const auto* bytes = reinterpret_cast<const uint8_t*>(self);
    if (g_fn_nakama_int && *reinterpret_cast<const int32_t*>(bytes + 0x24) != 0 &&
        g_mgr.IsFlushBoostActive(NowSec())) {
        ok = g_fn_nakama_int(self, peer, data, len, bReliable, 1u);
        g_mgr.RecordFlushBoost();
    } else {
        ok = g_orig_nakama(self, peer, data, len, bReliable);
    }
    if (!ok) t_send_backpressure = true;
    return ok;
}

uint8_t __fastcall DetourSteamSendPacket(void* self, void* steam_id_ptr, const void* data, int32_t len, uint8_t channel) {
    g_transport_kind.store(static_cast<uint8_t>(ckit::mp::TransportKind::SteamP2P), std::memory_order_relaxed);
    const uint8_t ok = g_orig_steam_send(self, steam_id_ptr, data, len, channel);
    if (!ok) t_send_backpressure = true;
    return ok;
}

void __fastcall DetourReaderReadBlob(void* reader, void* out_vec) {
    if (!reader || !out_vec || !g_fn_base64_decode || !g_fn_vec_char_insert || !g_fn_reader_macro) {
        g_orig_read_blob(reader, out_vec);
        return;
    }

    auto* rbytes = reinterpret_cast<uint8_t*>(reader);
    thread_local std::string       tls_b64;
    thread_local std::vector<char> tls_dec;
    tls_b64.clear();
    if (tls_b64.capacity() < 128u * 1024u) {
        tls_b64.reserve(128u * 1024u);
    }

    alignas(16) uint8_t macro_tok_buf[528]{};

    for (;;) {
        auto* lexer = *reinterpret_cast<uint8_t**>(rbytes + 0x28);
        if (!lexer) break;
        auto** lex_vtbl = *reinterpret_cast<void***>(lexer);
        auto get_next_tok = reinterpret_cast<FnLexerGetNextToken>(lex_vtbl[1]);

        if (lexer[0x21C] == 0u) {
            const int32_t tok_ok = get_next_tok(lexer);
            *reinterpret_cast<int32_t*>(lexer + 0x10) = tok_ok;
            if (tok_ok == 0) {
                *reinterpret_cast<int32_t*>(lexer + 0x14) = 0x13;
            }
            lexer[0x21C] = 1u;
        }

        const int32_t tok_type = *reinterpret_cast<const int32_t*>(lexer + 0x14);
        if (tok_type == 4 || tok_type == 0x13) {
            get_next_tok(lexer);
            lexer = *reinterpret_cast<uint8_t**>(rbytes + 0x28);
            if (lexer && lexer[0x18] == '@') {
                void* resolved = g_fn_reader_macro(reader, macro_tok_buf);
                if (resolved) std::memcpy(lexer + 0x14, resolved, 520u);
            }
            break;
        }

        get_next_tok(lexer);
        lexer = *reinterpret_cast<uint8_t**>(rbytes + 0x28);
        if (!lexer) break;
        if (lexer[0x18] == '@') {
            void* resolved = g_fn_reader_macro(reader, macro_tok_buf);
            if (resolved) std::memcpy(lexer + 0x14, resolved, 520u);
            lexer = *reinterpret_cast<uint8_t**>(rbytes + 0x28);
            if (!lexer) break;
        }

        std::memcpy(rbytes + 0x440, lexer + 0x14, 520u);
        const char* piece_txt = reinterpret_cast<const char*>(rbytes + 0x444);
        const size_t piece_len = strnlen(piece_txt, 515u);
        if (piece_len > 0u) {
            tls_b64.append(piece_txt, piece_len);
        }
    }

    const int32_t b64_len = static_cast<int32_t>(tls_b64.size());
    const size_t max_dec  = static_cast<size_t>((b64_len / 4) * 3) + 16u;
    if (tls_dec.size() < max_dec) {
        tls_dec.resize(max_dec);
    }

    const int32_t dec_len = g_fn_base64_decode(tls_dec.data(), tls_b64.data(), b64_len);
    if (dec_len > 0) {
        void* vec_end = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(out_vec) + 8);
        g_fn_vec_char_insert(out_vec, vec_end, tls_dec.data(), tls_dec.data() + dec_len);
        g_mgr.RecordReadBlob(static_cast<size_t>(dec_len));
    }
}

void __fastcall DetourWriterWriteBlob(void* writer, const char* key, const void* src_vec, int32_t start_off, int32_t end_off) {
    if (!writer || !src_vec || start_off < 0 || !g_fn_writer_key || !g_fn_writer_open ||
        !g_fn_writer_close || !g_fn_writer_str) {
        g_orig_write_blob(writer, key, src_vec, start_off, end_off);
        return;
    }

    const auto* beg = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(src_vec) + 0);
    const auto* end = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(src_vec) + 8);
    if (!beg || end < beg) {
        g_orig_write_blob(writer, key, src_vec, start_off, end_off);
        return;
    }

    const int32_t vec_len = static_cast<int32_t>(end - beg);
    const int32_t eff_end = (end_off < vec_len) ? end_off : vec_len;
    const int32_t raw_len = eff_end - start_off;
    if (raw_len < 0) {
        g_orig_write_blob(writer, key, src_vec, start_off, end_off);
        return;
    }

    g_fn_writer_key(writer, key);
    g_fn_writer_open(writer);

    if (raw_len > 0) {
        thread_local std::string tls_b64;
        ckit::mp::FastBase64Encode(beg + start_off, static_cast<size_t>(raw_len), tls_b64);

        char slice[512];
        const size_t total_b64 = tls_b64.size();
        for (size_t off = 0u; off < total_b64; off += 0x1FEu) {
            const size_t n = (std::min)(static_cast<size_t>(0x1FEu), total_b64 - off);
            std::memcpy(slice, tls_b64.data() + off, n);
            slice[n] = '\0';
            g_fn_writer_str(writer, slice);
        }
        g_mgr.RecordWriteBlob(static_cast<size_t>(raw_len));
    }

    g_fn_writer_close(writer);
}

bool FindSteamSendPacketSites(uintptr_t mapped_base,
                              bool is_live_relocated,
                              uint32_t& out_fn_rva,
                              uint32_t& out_nagle_imm_rva) {
    out_fn_rva = 0u;
    out_nagle_imm_rva = 0u;
    sig_engine::PeView pe{};
    if (!pe.InitFromMappedImage(mapped_base, is_live_relocated)) return false;

    static constexpr uint8_t kSteamSendPat[32] = {
        0x40, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56,
        0x41, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8D,
        0x6C, 0x24, 0x30, 0x48, 0x89, 0x5D, 0x30, 0x4C,
        0x8B, 0xF1, 0x48, 0x89, 0x75, 0x38, 0x48, 0x8B
    };
    static constexpr uint8_t kSteamSendMask[32] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF
    };

    sig_engine::MultiAobScanner sc;
    sc.AddPattern(0, kSteamSendPat, kSteamSendMask, sizeof(kSteamSendPat));
    std::vector<sig_engine::AobHitList> hits;
    sc.ScanEntryPatterns(pe, hits);
    if (hits.empty() || hits[0].hit_count != 1u) return false;

    const uint32_t fn_rva = hits[0].first_rva;
    uint32_t fn_beg = 0, fn_end = 0;
    if (!pe.LookupFunction(fn_rva, fn_beg, fn_end) || fn_end <= fn_beg) return false;
    out_fn_rva = fn_rva;

    static constexpr uint8_t kUnicastNaglePat[11] = {
        0xC7, 0x44, 0x24, 0x20, 0x03, 0x00, 0x00, 0x00, 0x41, 0xFF, 0xD2
    };
    static constexpr uint8_t kUnicastNagleMask[11] = {
        0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF
    };
    uint32_t site_hits[4]{};
    const size_t nh = sig_engine::ScanScopedAob(pe, fn_beg, fn_end, kUnicastNaglePat, kUnicastNagleMask, 11u, site_hits, 4u);
    if (nh == 1u) {
        out_nagle_imm_rva = site_hits[0] + 4u;
    }
    return true;
}

bool TryPatchSteamP2PSendPacket(uintptr_t eu4_base, bool& out_nagle_patched) {
    out_nagle_patched = false;
    uint32_t fn_rva = 0u, nagle_imm_rva = 0u;
    if (!FindSteamSendPacketSites(eu4_base, true, fn_rva, nagle_imm_rva)) return false;

    static constexpr uint8_t kSteamEntry6[6] = { 0x40, 0x55, 0x41, 0x54, 0x41, 0x55 };
    if (!perf_hook::InstallHookNear5("SteamNet_SendPacket", eu4_base + fn_rva,
                                     kSteamEntry6, 6u, 6u,
                                     reinterpret_cast<void*>(&DetourSteamSendPacket),
                                     reinterpret_cast<void**>(&g_orig_steam_send))) {
        return false;
    }

    if (nagle_imm_rva != 0u) {
        const uint8_t exp_b = 0x03u;
        const uint8_t new_b = 0x02u;
        out_nagle_patched = perf_hook::InstallCodeBytesPatch(
            "SteamNet_UnicastNoNagle", eu4_base + nagle_imm_rva, &exp_b, &new_b, 1u);
    }
    return true;
}

}

bool InitMpTransferAccel(uintptr_t eu4_base, const char* log_path, const ckit::mp::MpTransferPolicy& pol) {
    if (g_active || eu4_base == 0u) return g_active;

    if (log_path && log_path[0]) {
        strncpy_s(g_log_path, sizeof(g_log_path), log_path, _TRUNCATE);
    }

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    g_qpc_to_sec = (freq.QuadPart > 0) ? (1.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    g_policy = pol;
    g_mgr.Configure(g_policy);
    g_mgr.Reset();
    g_transport_kind.store(static_cast<uint8_t>(ckit::mp::TransportKind::Unknown), std::memory_order_relaxed);
    g_steam_backend_present = false;

    g_fn_nakama_int      = reinterpret_cast<FnNakamaSendInt>(eu4_base + eu4::RVA_Fn_NakamaSendInt);
    g_fn_reader_macro    = reinterpret_cast<FnReaderMacro>(eu4_base + eu4::RVA_Fn_ReaderMacro);
    g_fn_base64_decode   = reinterpret_cast<FnBase64Decode>(eu4_base + eu4::RVA_Fn_Base64Decode);
    g_fn_vec_char_insert = reinterpret_cast<FnVecCharInsert>(eu4_base + eu4::RVA_Fn_VecCharInsert);
    g_fn_writer_key      = reinterpret_cast<FnWriterWriteKey>(eu4_base + eu4::RVA_Fn_WriterWriteKey);
    g_fn_writer_open     = reinterpret_cast<FnWriterWriteBrace>(eu4_base + eu4::RVA_Fn_WriterOpenBrace);
    g_fn_writer_close    = reinterpret_cast<FnWriterWriteBrace>(eu4_base + eu4::RVA_Fn_WriterCloseBrace);
    g_fn_writer_str      = reinterpret_cast<FnWriterWriteString>(eu4_base + eu4::RVA_Fn_WriterWriteString);

    auto install_one = [eu4_base](const eu4::HookSpec& hs, void* detour, void** orig) -> bool {
        if (hs.rva == 0 || hs.near_len < 5u) return false;
        return perf_hook::InstallHookNear5(hs.name, eu4_base + hs.rva, hs.prologue, hs.len, hs.near_len, detour, orig);
    };

    bool ok_m12 = false;
    {
        perf_hook::PatchTransaction txn(false);
        ok_m12 = install_one(eu4::kHookLargeFileDtor,     reinterpret_cast<void*>(&DetourLargeFileDtor),     reinterpret_cast<void**>(&g_orig_dtor)) &&
                 install_one(eu4::kHookLargeFileStart,    reinterpret_cast<void*>(&DetourLargeFileStart),    reinterpret_cast<void**>(&g_orig_start)) &&
                 install_one(eu4::kHookLargeFileAccept,   reinterpret_cast<void*>(&DetourLargeFileAccept),   reinterpret_cast<void**>(&g_orig_accept)) &&
                 install_one(eu4::kHookLargeFileSendNext, reinterpret_cast<void*>(&DetourLargeFileSendNext), reinterpret_cast<void**>(&g_orig_send_next)) &&
                 install_one(eu4::kHookLargeFileUpdate,   reinterpret_cast<void*>(&DetourLargeFileUpdate),   reinterpret_cast<void**>(&g_orig_update));
        if (ok_m12) txn.Commit();
    }

    const bool ok_nakama = install_one(eu4::kHookNakamaSend,
                                       reinterpret_cast<void*>(&DetourNakamaSend),
                                       reinterpret_cast<void**>(&g_orig_nakama));
    bool ok_steam_nagle = false;
    g_steam_backend_present = TryPatchSteamP2PSendPacket(eu4_base, ok_steam_nagle);

    const bool ok_readblob  = install_one(eu4::kHookReaderReadBlob,
                                          reinterpret_cast<void*>(&DetourReaderReadBlob),
                                          reinterpret_cast<void**>(&g_orig_read_blob));
    const bool ok_writeblob = install_one(eu4::kHookWriterWriteBlob,
                                          reinterpret_cast<void*>(&DetourWriterWriteBlob),
                                          reinterpret_cast<void**>(&g_orig_write_blob));

    g_active = ok_m12 || ok_nakama || g_steam_backend_present || ok_readblob || ok_writeblob;

    char buf[448];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                EU4_PERF_LOG_PREFIX " [MpTransfer] Active=%d | M1+M2(Window+AdaptiveChunk)=%d (Steam=%uKB/W=%u, Nakama=%uKB/W=%u) | "
                "M3(NakamaFlush=%d, SteamNoNagle=%d) | M4(ReadBlobO(N)=%d, WriteBlobZeroAlloc=%d) | M5(HotjoinZip=%d, lvl=%d, thr=%d)",
                g_active ? 1 : 0, ok_m12 ? 1 : 0,
                g_policy.steam_chunk_bytes / 1024u, g_policy.steam_max_window,
                g_policy.nakama_chunk_bytes / 1024u, g_policy.nakama_max_window,
                ok_nakama ? 1 : 0, ok_steam_nagle ? 1 : 0,
                ok_readblob ? 1 : 0, ok_writeblob ? 1 : 0,
                g_policy.compress_hotjoin ? 1 : 0, g_policy.hotjoin_zip_level, g_policy.hotjoin_zip_threads);
    LogMp(buf);
    return g_active;
}

void ShutdownMpTransferAccel(bool process_terminating) {
    if (!g_active) return;
    const auto st = g_mgr.GetStats();
    if (!process_terminating && (st.transfers_started > 0 || st.readblob_calls > 0 || st.writeblob_calls > 0)) {
        char buf[448];
        _snprintf_s(buf, sizeof(buf), _TRUNCATE,
                    EU4_PERF_LOG_PREFIX " [MpTransfer] Summary: transfers=%llu/%llu, pipelined_chunks=%llu, "
                    "retransmits=%llu, backpressure=%llu, cliff_rescues=%llu, flush_boosts=%llu, "
                    "HotjoinZip=%llu (saved %.1fMB), ReadBlob=%llu (%.1fMB), WriteBlob=%llu (%.1fMB)",
                    static_cast<unsigned long long>(st.transfers_completed),
                    static_cast<unsigned long long>(st.transfers_started),
                    static_cast<unsigned long long>(st.chunks_pipelined),
                    static_cast<unsigned long long>(st.timeout_retransmits),
                    static_cast<unsigned long long>(st.backpressure_pauses),
                    static_cast<unsigned long long>(st.large_cliff_rescues),
                    static_cast<unsigned long long>(st.flush_boosts_applied),
                    static_cast<unsigned long long>(st.hotjoin_compressed),
                    static_cast<double>(st.hotjoin_bytes_saved) / (1024.0 * 1024.0),
                    static_cast<unsigned long long>(st.readblob_calls),
                    static_cast<double>(st.readblob_bytes) / (1024.0 * 1024.0),
                    static_cast<unsigned long long>(st.writeblob_calls),
                    static_cast<double>(st.writeblob_bytes) / (1024.0 * 1024.0));
        LogMp(buf);
    }
    if (!process_terminating) {
        g_mgr.Reset();
    }
    g_active = false;
}

ckit::mp::MpTransferStats GetMpTransferStats() {
    return g_mgr.GetStats();
}

bool ProbeSteamSendPacketInMappedPeForTest(uintptr_t mapped_base,
                                           bool is_live_relocated,
                                           uint32_t& out_fn_rva,
                                           uint32_t& out_nagle_imm_rva) {
    return FindSteamSendPacketSites(mapped_base, is_live_relocated, out_fn_rva, out_nagle_imm_rva);
}

}
