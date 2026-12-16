#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace eu4_zip {

struct ZipAccelConfig {
    bool enabled = true;
    bool parallel_deflate = true;
    bool fast_inflate = true;
    int  max_threads = 8;
    char log_path[512] = {};
};

struct ZipAccelStats {
    uint64_t deflate_calls = 0;
    uint64_t deflate_parallel_calls = 0;
    uint64_t deflate_bytes_in = 0;
    uint64_t deflate_bytes_out = 0;
    double   deflate_total_ms = 0.0;

    uint64_t inflate_calls = 0;
    uint64_t inflate_fast_calls = 0;
    uint64_t inflate_bytes_in = 0;
    uint64_t inflate_bytes_out = 0;
    double   inflate_total_ms = 0.0;
};

bool ParallelDeflateRaw(
    const uint8_t* src,
    size_t src_len,
    int level,
    uint32_t init_crc_inv,
    int max_threads,
    std::vector<uint8_t>& out_deflate,
    uint32_t& out_final_crc);

bool FastInflateRaw(
    const uint8_t* comp,
    size_t comp_len,
    uint8_t* dst,
    size_t dst_len,
    uint32_t expected_crc);

bool InitZipAccel(uintptr_t eu4_base, const ZipAccelConfig& cfg);
void ShutdownZipAccel(bool process_terminating = false);

}
