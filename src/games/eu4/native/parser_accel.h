#pragma once
#include <cstdint>

namespace eu4_parser {

struct ParserConfig {
    bool fast_lexer      = true;
    bool fast_fixedpoint = true;
    bool fast_vfs_stat   = true;
    bool fast_metascript = true;
    bool verify_parser   = false;
    char log_path[512]   = {};
};

struct ParserStats {
    bool     lexer_active;
    bool     fixed_active;
    bool     vfs_active;
    bool     meta_active;
    bool     verify_mode;
    uint8_t  simd_level;
    bool     unicode_coexist_active;
    uint32_t tok_map_entries;
    uint32_t vfs_dirs_cached;
    uint64_t lexer_calls;
    uint64_t lexer_fast_hits;
    uint64_t lexer_qstr_hits;
    uint64_t lexer_unicode_fallbacks;
    uint64_t lexer_tok_lookups;
    uint64_t fixed_calls;
    uint64_t fixed_fast_hits;
    uint64_t vfs_calls;
    uint64_t vfs_fast_hits;
    uint64_t vfs_neg_hits;
    uint64_t meta_calls;
    uint64_t meta_fast_hits;
    uint64_t tok_verified;
    uint64_t tok_mismatches;
    uint64_t fixed_verified;
    uint64_t fixed_mismatches;
    uint64_t vfs_verified;
    uint64_t vfs_mismatches;
    uint64_t meta_verified;
    uint64_t meta_mismatches;
    double   lexer_total_ms;
};

bool InitParserAccel(uintptr_t eu4_base, const ParserConfig& cfg);
void OnStartupPhaseDone();
void PreUnhookParserAccel(bool process_terminating = false);
void ShutdownParserAccel(bool process_terminating = false);
ParserStats GetParserStats();

bool FastParseFixedPointAscii(const char* s, int32_t& out_val);

struct LexerTestToken {
    bool    handled_fast = false;
    int32_t ret          = 0;
    int32_t tok_id       = 0;
    int32_t new_pos      = 0;
    int32_t new_line     = 0;
    uint8_t new_last     = 0;
    uint8_t new_putback  = 0;
    uint8_t is_quoted    = 0;
    char    text[512]    = {};
};

LexerTestToken RunLexerStepForTest(const uint8_t* data, int32_t total,
                                   int32_t pos, int32_t line_num,
                                   uint8_t last_char, uint8_t put_back,
                                   bool use_avx2, bool foreign_unicode_hook);

}
