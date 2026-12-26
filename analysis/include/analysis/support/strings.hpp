// Interned strings and the flat-map hashing every analysis table uses.
// XXH3 (engine/core/hash) is the one hash family in the engine; ankerl's
// flat maps take it as an avalanching hash, so they skip their own mixing.
#ifndef ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
#define ULSP_ANALYSIS_SUPPORT_STRINGS_HPP

#include "engine/core/hash.hpp"

#include <ankerl/unordered_dense.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis {

/// An interned string's id: stable for the pool's lifetime.
using Sid = std::uint32_t;

struct XxHash {
    using is_transparent = void;
    using is_avalanching = void;

    std::uint64_t operator()(std::string_view s) const noexcept { return core::hash64(s); }
};

/// Integer-keyed flat containers (ankerl's own mixer).
template <class T>
using FlatSet = ankerl::unordered_dense::set<T>;
template <class K, class V>
using FlatMap = ankerl::unordered_dense::map<K, V>;
/// String-keyed: XXH3, transparent lookup by string_view.
template <class V>
using StringMap = ankerl::unordered_dense::map<std::string, V, XxHash, std::equal_to<>>;

/// Interned strings: dense ids from 0, each string stored once. A string is
/// its bytes behind a 4-byte length in a chunk that never moves, a pointer
/// and a slot in a set of ids hashed by content — not a std::string, a map
/// entry holding a second view of it, and a heap block for anything past 15
/// characters (9.5 MB of the resolver's memory on django, now under half).
class StringPool {
public:
    StringPool() : ids_(0, Hash{this}, Equal{this}) {}

    StringPool(const StringPool&) = delete;
    StringPool& operator=(const StringPool&) = delete;
    StringPool(StringPool&&) = delete;
    StringPool& operator=(StringPool&&) = delete;
    ~StringPool() = default;

    Sid intern(std::string_view s);
    std::optional<Sid> find(std::string_view s);

    /// From now on find() also finds what `known` says there is: a string of a table that is
    /// not read into the pool, and is looked up in by the id it gets here.
    void also_finds(std::function<bool(std::string_view)> known) { known_ = std::move(known); }

    /// Valid for the pool's lifetime. Throws InvariantError for an id this
    /// pool never issued.
    std::string_view str(Sid id) const;

    std::size_t size() const noexcept { return at_.size(); }

    /// Heap bytes held: characters, pointers and the id set.
    std::size_t memory_bytes() const noexcept;

private:
    struct Hash {
        using is_transparent = void;
        using is_avalanching = void;

        std::uint64_t operator()(std::string_view s) const noexcept { return core::hash64(s); }

        std::uint64_t operator()(Sid id) const noexcept { return core::hash64(pool->view(id)); }

        const StringPool* pool;
    };

    struct Equal {
        using is_transparent = void;

        bool operator()(Sid a, Sid b) const noexcept { return a == b; }

        bool operator()(std::string_view a, Sid b) const noexcept { return a == pool->view(b); }

        bool operator()(Sid a, std::string_view b) const noexcept { return pool->view(a) == b; }

        const StringPool* pool;
    };

    /// String `id`, which was issued.
    std::string_view view(Sid id) const noexcept;
    /// `bytes` of storage that never moves.
    char* allocate(std::size_t bytes);

    std::vector<std::unique_ptr<char[]>> chunks_;
    /// The chunk short strings are appended to (a long one gets its own).
    char* open_ = nullptr;
    std::size_t room_ = 0;
    std::size_t chunk_bytes_ = 0;
    /// Each string's length prefix.
    std::vector<const char*> at_;
    ankerl::unordered_dense::set<Sid, Hash, Equal> ids_;
    std::function<bool(std::string_view)> known_;
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
