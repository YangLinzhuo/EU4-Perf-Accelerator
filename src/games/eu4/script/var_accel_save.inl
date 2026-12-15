bool FlatHasAnyPresent(FlatTable* tbl) {
    if (!tbl || tbl->state.load(std::memory_order_acquire) != 2) return false;
    uint16_t mc = tbl->max_chunk.load(std::memory_order_acquire);
    const uint32_t limit_mc = (mc <= kMaxChunks) ? mc : kMaxChunks;
    for (uint32_t ci = 0; ci < limit_mc; ++ci) {
        VarChunk* c = tbl->chunks[ci].load(std::memory_order_acquire);
        if (!c) continue;
        for (uint32_t w = 0; w < kChunkWords; ++w) {
            if (c->present[w] != 0) return true;
        }
    }
    return false;
}

static constexpr char kDigits200[201] =
    "0001020304050607080910111213141516171819"
    "2021222324252627282930313233343536373839"
    "4041424344454647484950515253545556575859"
    "6061626364656667686970717273747576777879"
    "8081828384858687888990919293949596979899";

inline char* AppendFixedPointFast(char* p, int32_t val) {
    uint32_t uval;
    if (val < 0) {
        *p++ = '-';
        uval = static_cast<uint32_t>(-static_cast<int64_t>(val));
    } else {
        uval = static_cast<uint32_t>(val);
    }
    uint32_t uwhole = static_cast<uint32_t>((static_cast<uint64_t>(uval) * 0x10624DD3ULL) >> 38);
    uint32_t ufrac  = uval - uwhole * 1000u;

    char tmp[12];
    char* t = tmp + 12;
    while (uwhole >= 100u) {
        uint32_t q = static_cast<uint32_t>((static_cast<uint64_t>(uwhole) * 0x51EB851FULL) >> 37);
        uint32_t r = uwhole - q * 100u;
        uwhole = q;
        t -= 2;
        t[0] = kDigits200[r * 2];
        t[1] = kDigits200[r * 2 + 1];
    }
    if (uwhole >= 10u) {
        t -= 2;
        t[0] = kDigits200[uwhole * 2];
        t[1] = kDigits200[uwhole * 2 + 1];
    } else {
        *--t = static_cast<char>('0' + uwhole);
    }
    size_t wlen = static_cast<size_t>((tmp + 12) - t);
    memcpy(p, t, wlen);
    p += wlen;

    *p++ = '.';
    uint32_t f_hi = (ufrac * 0x51EB851FULL) >> 37;
    uint32_t f_lo = ufrac - f_hi * 100u;
    p[0] = static_cast<char>('0' + f_hi);
    p[1] = kDigits200[f_lo * 2];
    p[2] = kDigits200[f_lo * 2 + 1];
    return p + 3;
}

void EnsureSortedVarIds() {
    uint32_t cur_next = g_next_var_id.load(std::memory_order_acquire);
    if (cur_next <= 1) return;
    if (g_sorted_var_gen.load(std::memory_order_acquire) == cur_next) return;
    AcquireSRWLockExclusive(&g_sorted_var_lock);
    AcquireSRWLockShared(&g_intern_lock);
    cur_next = g_next_var_id.load(std::memory_order_acquire);
    if (g_sorted_var_gen.load(std::memory_order_relaxed) != cur_next) {
        g_sorted_var_ids.resize(cur_next - 1);
        for (uint32_t i = 1; i < cur_next; ++i) {
            g_sorted_var_ids[i - 1] = static_cast<uint16_t>(i);
        }
        std::sort(g_sorted_var_ids.begin(), g_sorted_var_ids.end(), [](uint16_t a, uint16_t b) {
            return g_id_to_str[a].storage < g_id_to_str[b].storage;
        });
        if (g_var_sort_rank) {
            for (size_t r = 0; r < g_sorted_var_ids.size(); ++r) {
                g_var_sort_rank[g_sorted_var_ids[r]] = static_cast<uint16_t>(r);
            }
        }
        g_sorted_var_gen.store(cur_next, std::memory_order_release);
    }
    ReleaseSRWLockShared(&g_intern_lock);
    ReleaseSRWLockExclusive(&g_sorted_var_lock);
}

using FnStreamWriteCstr = void(__fastcall*)(void* stream, const char* cstr);

bool TryFastWriteMembersFromFlat(FlatTable* tbl, void* cv, uint64_t writer_u) {
    if (!g_cfg.fast_save_load || g_cfg.verify_mode || !tbl || !cv || !writer_u) return false;
    auto* writer = reinterpret_cast<const uint8_t*>(writer_u);
    if (writer[0x18] != 0) return false;
    void* stream = *reinterpret_cast<void* const*>(writer + 0x10);
    if (!stream) return false;
    int32_t indent = *reinterpret_cast<const int32_t*>(writer + 0x08);
    if (indent < 0) indent = 0;
    if (indent > 511) indent = 511;

    if (!IsFlatTableBoundToCv(tbl, cv)) return false;

    EnsureSortedVarIds();
    AcquireSRWLockShared(&tbl->flush_lock);
    if (!IsFlatTableBoundToCv(tbl, cv)) {
        ReleaseSRWLockShared(&tbl->flush_lock);
        return false;
    }

    LARGE_INTEGER q0{}, q1{};
    QueryPerformanceCounter(&q0);

    const uint16_t mc = tbl->max_chunk.load(std::memory_order_acquire);
    const uint32_t limit_mc = (mc <= kMaxChunks) ? mc : kMaxChunks;
    VarChunk* chunks[kMaxChunks];
    for (uint32_t ci = 0; ci < limit_mc; ++ci) {
        chunks[ci] = tbl->chunks[ci].load(std::memory_order_acquire);
    }

    auto* vtbl = *reinterpret_cast<void* const* const*>(stream);
    auto fn_write_cstr = reinterpret_cast<FnStreamWriteCstr>(vtbl[0x38 / 8]);

    constexpr size_t kBufSize = 65536;
    thread_local char tl_buf[kBufSize];
    char* cur = tl_buf;
    char* const end = tl_buf + kBufSize - 1;
    uint64_t vars_written = 0;

    auto emit_var_line = [&](uint16_t id, int32_t val) {
        const std::string& name = g_id_to_str[id].storage;
        const size_t need = static_cast<size_t>(indent) + name.size() + 24;
        if (need >= kBufSize) {
            if (cur > tl_buf) {
                *cur = '\0';
                fn_write_cstr(stream, tl_buf);
                cur = tl_buf;
            }
            char num_buf[24];
            char* num_end = AppendFixedPointFast(num_buf, val);
            std::string big_line;
            big_line.reserve(need);
            if (indent > 0) big_line.append(static_cast<size_t>(indent), '\t');
            big_line.append(name);
            big_line.push_back('=');
            big_line.append(num_buf, static_cast<size_t>(num_end - num_buf));
            big_line.push_back('\n');
            fn_write_cstr(stream, big_line.c_str());
            ++vars_written;
            return;
        }
        if (static_cast<size_t>(end - cur) < need) {
            *cur = '\0';
            fn_write_cstr(stream, tl_buf);
            cur = tl_buf;
        }
        if (indent > 0) {
            memset(cur, '\t', static_cast<size_t>(indent));
            cur += indent;
        }
        memcpy(cur, name.data(), name.size());
        cur += name.size();
        *cur++ = '=';
        cur = AppendFixedPointFast(cur, val);
        *cur++ = '\n';
        ++vars_written;
    };

    AcquireSRWLockShared(&g_sorted_var_lock);
    uint32_t cur_next = g_next_var_id.load(std::memory_order_acquire);
    if (cur_next > 1 && g_sorted_var_gen != cur_next) {
        ReleaseSRWLockShared(&g_sorted_var_lock);
        ReleaseSRWLockShared(&tbl->flush_lock);
        return false;
    }

    struct ActiveVar { uint16_t rank; uint16_t id; int32_t val; };
    constexpr uint32_t kStackCap = 1024u;
    ActiveVar active[kStackCap];
    uint32_t active_cnt = 0;
    bool overflowed = false;

    if (g_var_sort_rank) {
        for (uint32_t ci = 0; ci < limit_mc && !overflowed; ++ci) {
            VarChunk* c = chunks[ci];
            if (!c) continue;
            for (uint32_t w = 0; w < kChunkWords; ++w) {
                uint64_t mask = c->present[w];
                while (mask) {
                    unsigned long bit = 0;
                    _BitScanForward64(&bit, mask);
                    mask &= (mask - 1);
                    uint32_t slot = (w << 6) | static_cast<uint32_t>(bit);
                    uint16_t id = static_cast<uint16_t>((ci << kChunkShift) | slot);
                    if (id == 0 || id >= cur_next) continue;
                    if (active_cnt >= kStackCap) {
                        overflowed = true;
                        break;
                    }
                    active[active_cnt++] = {g_var_sort_rank[id], id, c->val[slot]};
                }
            }
        }
    } else {
        overflowed = true;
    }

    if (!overflowed) {
        if (active_cnt > 1) {
            std::sort(active, active + active_cnt, [](const ActiveVar& a, const ActiveVar& b) {
                return a.rank < b.rank;
            });
        }
        for (uint32_t i = 0; i < active_cnt; ++i) {
            emit_var_line(active[i].id, active[i].val);
        }
    } else {
        const size_t n_sorted = g_sorted_var_ids.size();
        const uint16_t* sorted_ids = g_sorted_var_ids.data();
        for (size_t i = 0; i < n_sorted; ++i) {
            uint16_t id = sorted_ids[i];
            uint32_t ci = id >> kChunkShift;
            if (ci >= limit_mc) continue;
            VarChunk* c = chunks[ci];
            if (!c) continue;
            uint32_t slot = id & kChunkMask;
            if ((c->present[slot >> 6] & (1ULL << (slot & 63))) == 0) continue;
            emit_var_line(id, c->val[slot]);
        }
    }

    ReleaseSRWLockShared(&g_sorted_var_lock);
    ReleaseSRWLockShared(&tbl->flush_lock);

    if (cur > tl_buf) {
        *cur = '\0';
        fn_write_cstr(stream, tl_buf);
    }

    QueryPerformanceCounter(&q1);
    g_fast_savewrite_qpc += (q1.QuadPart - q0.QuadPart);
    ++g_fast_savewrite_calls;
    g_fast_savewrite_vars += vars_written;
    return true;
}

uint64_t __fastcall DetourWriteMembers(uint64_t cv, uint64_t a2, uint64_t a3, uint64_t a4) {
    FlatTable* tbl = LookupTableForCVariables(reinterpret_cast<void*>(cv));
    if (tbl && TryFastWriteMembersFromFlat(tbl, reinterpret_cast<void*>(cv), a2)) {
        return 0;
    }
    if (tbl) {
        FlushTableToNative(tbl, reinterpret_cast<void*>(cv));
        // Unbind under flush_lock BEFORE vanilla iterates native std::map so UI SyncSingleVarIfDirty cannot race!
        InvalidateTable(tbl);
    }
    return g_orig_write_members(cv, a2, a3, a4);
}

uint64_t __fastcall DetourProvWriteMembers(uint64_t prov, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (prov) {
        void* cv = reinterpret_cast<void*>(prov + eu4::OFF_Province_Variables);
        FlatTable* tbl = LookupTableForCVariables(cv);
        if (tbl) {
            bool can_skip_flush = g_cfg.fast_save_load && !g_cfg.verify_mode && a2 != 0 &&
                                  (*reinterpret_cast<const uint8_t*>(a2 + 0x18) == 0) &&
                                  IsFlatTableBoundToCv(tbl, cv);
            if (can_skip_flush) {
                bool has_any = FlatHasAnyPresent(tbl);
                bool native_nonempty = (*reinterpret_cast<const uint64_t*>(reinterpret_cast<uintptr_t>(cv) + 0x20) != 0);
                if (has_any == native_nonempty) {
                    ++g_fast_savewrite_flushes_avoided;
                } else {
                    FlushTableToNative(tbl, cv);
                }
            } else {
                FlushTableToNative(tbl, cv);
            }
        }
    }
    return g_orig_prov_write_members(prov, a2, a3, a4);
}

uint64_t __fastcall DetourCountryWriteMembers(uint64_t country, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (country) {
        eu4_simcache::FlushDeferredTradeRouteClearForCountry(reinterpret_cast<void*>(country));
        if (g_cfg.fast_variables) {
            void* cv = reinterpret_cast<void*>(country + eu4::OFF_Country_Variables);
            FlatTable* tbl = LookupTableForCVariables(cv);
            if (tbl) {
                bool can_skip_flush = g_cfg.fast_save_load && !g_cfg.verify_mode && a2 != 0 &&
                                      (*reinterpret_cast<const uint8_t*>(a2 + 0x18) == 0) &&
                                      IsFlatTableBoundToCv(tbl, cv);
                if (can_skip_flush) {
                    bool has_any = FlatHasAnyPresent(tbl);
                    bool native_nonempty = (*reinterpret_cast<const uint64_t*>(reinterpret_cast<uintptr_t>(cv) + 0x20) != 0);
                    if (has_any == native_nonempty) {
                        ++g_fast_savewrite_flushes_avoided;
                    } else {
                        FlushTableToNative(tbl, cv);
                    }
                } else {
                    FlushTableToNative(tbl, cv);
                }
            }
        }
    }
    return g_orig_country_write_members(country, a2, a3, a4);
}

uint64_t __fastcall DetourReadMember(uint64_t cv_u, uint64_t reader_u, uint64_t a3, uint64_t a4) {
    void* cv = reinterpret_cast<void*>(cv_u);
    if (g_cfg.fast_save_load && !g_cfg.verify_mode && cv && reader_u) {
        FlatTable* tbl = LookupTableForCVariables(cv);
        if (tbl) {
            auto* reader = reinterpret_cast<uint8_t*>(reader_u);
            const char* key_cstr = reinterpret_cast<const char*>(reader + 0x34);
            size_t key_len = strlen(key_cstr);
            uint16_t id = InternSlice(key_cstr, key_len);
            if (id != 0) {
                int32_t val = 0;
                if (!g_fn_read_fixed(reader + 0x440, &val)) {
                    g_fn_read_error(reader);
                }
                FlatSet(tbl, cv, id, val);
                ++g_fast_readmember_cnt;
                return 0;
            }
        }
    }
    FlatTable* tbl = LookupTableForCVariables(cv);
    if (tbl && cv) {
        FlushTableToNative(tbl, cv);
        // Unbind under flush_lock BEFORE vanilla mutates native std::map so UI thread cannot race!
        InvalidateTable(tbl);
    }
    uint64_t r = g_orig_read_member(cv_u, reader_u, a3, a4);
    if (tbl) InvalidateTable(tbl);
    return r;
}

uint64_t __fastcall DetourProvReset(uint64_t prov, uint64_t a2, uint64_t a3, uint64_t a4) {
    if (t_dirty_prov_mod_cnt > 0 && t_dirty_prov_q && prov) {
        int32_t pid = *reinterpret_cast<const int32_t*>(prov + 0x20);
        if (pid > 0 && static_cast<uint32_t>(pid) < kMaxProvinces) {
            DirtyProvQueue* q = t_dirty_prov_q;
            uint32_t w = static_cast<uint32_t>(pid) >> 6;
            uint64_t b = 1ULL << (static_cast<uint32_t>(pid) & 63u);
            if (q->dirty_bits[w] & b) {
                q->dirty_bits[w]  &= ~b;
                q->revolt_bits[w] &= ~b;
                for (uint32_t i = 0; i < t_dirty_prov_mod_cnt; ++i) {
                    if (q->pids[i] == static_cast<uint16_t>(pid)) {
                        uint32_t last = --t_dirty_prov_mod_cnt;
                        q->pids[i]  = q->pids[last];
                        q->provs[i] = q->provs[last];
                        break;
                    }
                }
            }
        }
    }
    FlatTable* prov_tbl = (prov && g_prov_tables)
        ? LookupTableForCVariables(reinterpret_cast<void*>(prov + eu4::OFF_Province_Variables))
        : nullptr;
    if (prov_tbl) InvalidateTable(prov_tbl);
    uint64_t r = g_orig_prov_reset(prov, a2, a3, a4);
    eu4_simcache::NotifyProvOwnerMutated();
    eu4_simcache::InvalidateSimCachesGlobal();
    if (prov && *reinterpret_cast<const int32_t*>(prov + 0x20) == 1) {
        eu4_simcache::NotifySessionReset();
    }
    if (prov_tbl) InvalidateTable(prov_tbl);
    InvalidateProvFlagIndex();
    g_global_flag_epoch.fetch_add(1, std::memory_order_release);
    eu4_rk::InvalidateStaticMap();
    return r;
}
