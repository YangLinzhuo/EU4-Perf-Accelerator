#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace eu4_simcache {

struct AiFmAction {
    uint64_t actor_tag;
    uint64_t target_tag;
    uint64_t third_tag;
    int32_t  field_18;
    int32_t  action_type;
    int32_t  extra_val;
    uint8_t  active;
    uint8_t  pad25[3];
    int32_t  score;
    int32_t  field_2c;
};

static_assert(sizeof(AiFmAction) == 0x30, "AiFmAction must be 48 bytes");
static_assert(offsetof(AiFmAction, actor_tag)   == 0x00, "actor_tag offset");
static_assert(offsetof(AiFmAction, target_tag)  == 0x08, "target_tag offset");
static_assert(offsetof(AiFmAction, third_tag)   == 0x10, "third_tag offset");
static_assert(offsetof(AiFmAction, field_18)    == 0x18, "field_18 offset");
static_assert(offsetof(AiFmAction, action_type) == 0x1C, "action_type offset");
static_assert(offsetof(AiFmAction, extra_val)   == 0x20, "extra_val offset");
static_assert(offsetof(AiFmAction, active)      == 0x24, "active offset");
static_assert(offsetof(AiFmAction, score)       == 0x28, "score offset");
static_assert(offsetof(AiFmAction, field_2c)    == 0x2C, "field_2c offset");

struct AiFmActionKey {
    uint64_t lo    = 0;
    uint16_t third = 0;

    bool operator==(const AiFmActionKey& o) const noexcept {
        return lo == o.lo && third == o.third;
    }

    static __forceinline AiFmActionKey Make(int32_t action_type,
                                            uint64_t actor_tag,
                                            uint64_t target_tag,
                                            uint64_t third_tag) noexcept {
        const uint64_t a = static_cast<uint16_t>(actor_tag >> 32);
        const uint64_t t = static_cast<uint16_t>(target_tag >> 32);
        const uint16_t h = static_cast<uint16_t>(third_tag >> 32);
        return AiFmActionKey{
            (static_cast<uint64_t>(static_cast<uint32_t>(action_type)) << 32) | (a << 16) | t,
            h
        };
    }

    static __forceinline AiFmActionKey FromAction(const AiFmAction& e) noexcept {
        return Make(e.action_type, e.actor_tag, e.target_tag, e.third_tag);
    }

    __forceinline uint32_t Hash() const noexcept {
        uint64_t x = lo ^ (static_cast<uint64_t>(third) * 0x9E3779B97F4A7C15ULL);
        x ^= x >> 33;
        x *= 0xFF51AFD7ED558CCDULL;
        x ^= x >> 33;
        return static_cast<uint32_t>(x);
    }
};

enum class AiFmLookupState : uint8_t {
    NotFound       = 0,
    Unique         = 1,
    MultiDuplicate = 2,
};

struct AiFmLookupResult {
    AiFmLookupState state = AiFmLookupState::NotFound;
    AiFmAction*     ptr   = nullptr;
};

class AiFmActionHashTable {
public:
    struct Slot {
        uint64_t    key_lo    = 0;
        AiFmAction* ptr       = nullptr;
        uint16_t    key_third = 0;
        uint8_t     state     = 0;
        uint8_t     pad[5]{};
    };

    void Invalidate() noexcept {
        fm_ptr_       = nullptr;
        seq_          = 0;
        synced_data_  = nullptr;
        synced_count_ = -1;
    }

    __forceinline bool IsSynced(const void* fm_ptr,
                                uint64_t seq,
                                AiFmAction* const* data,
                                int32_t count) const noexcept {
        return fm_ptr_ == fm_ptr && seq_ == seq &&
               synced_data_ == data && synced_count_ == count;
    }

    __forceinline void UpdateSync(AiFmAction* const* data, int32_t count) noexcept {
        synced_data_  = data;
        synced_count_ = count;
    }

    void Rebuild(const void* fm_ptr,
                 uint64_t seq,
                 AiFmAction* const* data,
                 int32_t count) {
        const size_t min_cap = (count > 0) ? (static_cast<size_t>(count) * 2u) : 64u;
        size_t cap = 128u;
        while (cap < min_cap) cap <<= 1;

        if (slots_.size() < cap) {
            slots_.assign(cap, Slot{});
        } else {
            if (slots_.size() > 8192u && cap <= 512u) {
                slots_.assign(cap, Slot{});
            } else {
                std::memset(slots_.data(), 0, slots_.size() * sizeof(Slot));
            }
        }
        mask_     = static_cast<uint32_t>(slots_.size() - 1u);
        occupied_ = 0;

        if (data && count > 0) {
            for (int32_t i = 0; i < count; ++i) {
                AiFmAction* e = data[i];
                if (!e || e->field_18 != 0) continue;
                InsertOrMarkDup(AiFmActionKey::FromAction(*e), e);
            }
        }

        fm_ptr_       = fm_ptr;
        seq_          = seq;
        synced_data_  = data;
        synced_count_ = count;
    }

    __forceinline AiFmLookupResult Find(const AiFmActionKey& key) const noexcept {
        if (slots_.empty()) return {};
        uint32_t idx = key.Hash() & mask_;
        for (;;) {
            const Slot& s = slots_[idx];
            if (s.state == 0u) return {};
            if (s.key_lo == key.lo && s.key_third == key.third) {
                if (s.state == 1u) {
                    return {AiFmLookupState::Unique, s.ptr};
                }
                return {AiFmLookupState::MultiDuplicate, nullptr};
            }
            idx = (idx + 1u) & mask_;
        }
    }

    void InsertUnique(const AiFmActionKey& key, AiFmAction* ptr) {
        EnsureCapacityForInsert();
        InsertOrMarkDup(key, ptr);
    }

    bool Erase(const AiFmActionKey& key) noexcept {
        if (slots_.empty()) return false;
        uint32_t idx = key.Hash() & mask_;
        for (;;) {
            const Slot& s = slots_[idx];
            if (s.state == 0u) return false;
            if (s.key_lo == key.lo && s.key_third == key.third) {
                break;
            }
            idx = (idx + 1u) & mask_;
        }

        --occupied_;
        uint32_t hole = idx;
        uint32_t cur  = (hole + 1u) & mask_;
        for (;;) {
            Slot& cs = slots_[cur];
            if (cs.state == 0u) {
                slots_[hole] = Slot{};
                return true;
            }
            const AiFmActionKey ck{cs.key_lo, cs.key_third};
            const uint32_t home = ck.Hash() & mask_;
            const uint32_t dist_cur  = (cur - home) & mask_;
            const uint32_t dist_hole = (hole - home) & mask_;
            if (dist_hole < dist_cur) {
                slots_[hole] = cs;
                hole = cur;
            }
            cur = (cur + 1u) & mask_;
        }
    }

    size_t Size() const noexcept { return occupied_; }

private:
    void EnsureCapacityForInsert() {
        if (slots_.empty()) {
            slots_.assign(128u, Slot{});
            mask_ = 127u;
            return;
        }
        if ((occupied_ + 1u) * 5u > slots_.size() * 3u) {
            Grow(slots_.size() * 2u);
        }
    }

    void Grow(size_t new_cap) {
        std::vector<Slot> old = std::move(slots_);
        slots_.assign(new_cap, Slot{});
        mask_     = static_cast<uint32_t>(new_cap - 1u);
        occupied_ = 0;
        for (const Slot& os : old) {
            if (os.state == 0u) continue;
            const AiFmActionKey k{os.key_lo, os.key_third};
            uint32_t idx = k.Hash() & mask_;
            while (slots_[idx].state != 0u) {
                idx = (idx + 1u) & mask_;
            }
            slots_[idx] = os;
            ++occupied_;
        }
    }

    void InsertOrMarkDup(const AiFmActionKey& key, AiFmAction* ptr) {
        EnsureCapacityForInsert();
        uint32_t idx = key.Hash() & mask_;
        for (;;) {
            Slot& s = slots_[idx];
            if (s.state == 0u) {
                s.key_lo    = key.lo;
                s.key_third = key.third;
                s.ptr       = ptr;
                s.state     = 1u;
                ++occupied_;
                return;
            }
            if (s.key_lo == key.lo && s.key_third == key.third) {
                s.ptr   = nullptr;
                s.state = 2u;
                return;
            }
            idx = (idx + 1u) & mask_;
        }
    }

    std::vector<Slot>  slots_;
    uint32_t           mask_         = 0;
    size_t             occupied_     = 0;
    const void*        fm_ptr_       = nullptr;
    uint64_t           seq_          = 0;
    AiFmAction* const* synced_data_  = nullptr;
    int32_t            synced_count_ = -1;
};

}
