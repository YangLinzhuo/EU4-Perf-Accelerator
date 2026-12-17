#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace eu4_accel {

enum class ParallelCtryMutOp : uint8_t {
    VarSet            = 0,
    VarAdd            = 1,
    VarSub            = 2,
    VarMul            = 3,
    VarDiv            = 4,
    FlagSet           = 5,
    FlagClr           = 6,
    ModAdd            = 7,
    VarSetFromCtryVar = 8,
    VarAddFromCtryVar = 9,
    VarSubFromCtryVar = 10,
    VarMulFromCtryVar = 11,
    VarDivFromCtryVar = 12,
};

struct SmallVarIdSet {
    static constexpr uint32_t kCap = 32u;
    uint16_t ids[kCap]{};
    uint8_t  cnt = 0u;
    bool     any = false;

    __forceinline void Insert(uint16_t id) noexcept {
        if (id == 0u) {
            any = true;
            return;
        }
        if (any) return;
        for (uint8_t i = 0; i < cnt; ++i) {
            if (ids[i] == id) return;
        }
        if (cnt < kCap) ids[cnt++] = id;
        else any = true;
    }

    __forceinline void InsertFlagId(uint16_t fid) noexcept {
        if (fid == 0xFFFFu) {
            any = true;
            return;
        }
        Insert(static_cast<uint16_t>(fid + 1u));
    }

    __forceinline bool Empty() const noexcept {
        return !any && cnt == 0u;
    }

    __forceinline bool Intersects(const SmallVarIdSet& other) const noexcept {
        if (Empty() || other.Empty()) return false;
        if (any || other.any) return true;
        for (uint8_t i = 0; i < cnt; ++i) {
            for (uint8_t j = 0; j < other.cnt; ++j) {
                if (ids[i] == other.ids[j]) return true;
            }
        }
        return false;
    }
};

struct ParallelCtryMutItem {
    uint32_t          outer_iter_idx = 0;
    uint32_t          inner_prov_idx = 0;
    uint32_t          sub_seq        = 0;
    int16_t           cid            = -1;
    uint16_t          var_id         = 0;
    uint16_t          rhs_var_id     = 0;
    int32_t           val            = 0;
    uint64_t          ctry_tag       = 0;
    void*             eff_ptr        = nullptr;
    uint64_t          arg3           = 0;
    ParallelCtryMutOp op             = ParallelCtryMutOp::VarSet;
};

template <uint32_t MaxShards = 33u>
struct ParallelCtryMutCollectorT {
    static constexpr uint32_t kMaxShards = MaxShards;

    struct alignas(64) Shard {
        std::vector<ParallelCtryMutItem> items;
    };

    Shard shards[kMaxShards]{};

    alignas(64) SRWLOCK              overflow_lock = SRWLOCK_INIT;
    std::vector<ParallelCtryMutItem> overflow_items;

    void PushOnShard(uint32_t worker_idx, const ParallelCtryMutItem& item) {
        if (worker_idx < kMaxShards) {
            shards[worker_idx].items.push_back(item);
            return;
        }
        AcquireSRWLockExclusive(&overflow_lock);
        overflow_items.push_back(item);
        ReleaseSRWLockExclusive(&overflow_lock);
    }

    size_t TotalCount() const noexcept {
        size_t total = overflow_items.size();
        for (uint32_t s = 0u; s < kMaxShards; ++s) {
            total += shards[s].items.size();
        }
        return total;
    }

    void MergeSorted(std::vector<ParallelCtryMutItem>& out) const {
        out.clear();
        const size_t total = TotalCount();
        if (total == 0u) return;
        out.reserve(total);
        for (uint32_t s = 0u; s < kMaxShards; ++s) {
            const auto& v = shards[s].items;
            if (!v.empty()) out.insert(out.end(), v.begin(), v.end());
        }
        if (!overflow_items.empty()) {
            out.insert(out.end(), overflow_items.begin(), overflow_items.end());
        }
        std::sort(out.begin(), out.end(),
                  [](const ParallelCtryMutItem& a, const ParallelCtryMutItem& b) {
                      if (a.outer_iter_idx != b.outer_iter_idx) return a.outer_iter_idx < b.outer_iter_idx;
                      if (a.inner_prov_idx != b.inner_prov_idx) return a.inner_prov_idx < b.inner_prov_idx;
                      return a.sub_seq < b.sub_seq;
                  });
    }
};

}
