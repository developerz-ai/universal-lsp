// Interned strings and the flat-map hashing every analysis table uses.
// XXH3 (engine/core/hash) is the one hash family in the engine; ankerl's
// flat maps take it as an avalanching hash, so they skip their own mixing.
#ifndef ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
#define ULSP_ANALYSIS_SUPPORT_STRINGS_HPP

#include "engine/core/hash.hpp"

#include <ankerl/unordered_dense.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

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

class StringPool {
public:
    StringPool() = default;
    StringPool(const StringPool&) = delete;
    StringPool& operator=(const StringPool&) = delete;
    StringPool(StringPool&&) = delete;
    StringPool& operator=(StringPool&&) = delete;
    ~StringPool() = default;

    Sid intern(std::string_view s);
    std::optional<Sid> find(std::string_view s) const;
    /// Throws InvariantError for an id this pool never issued.
    std::string_view str(Sid id) const;

    std::size_t size() const noexcept { return strings_.size(); }

private:
    // A deque never moves its elements, so the map's views stay valid.
    std::deque<std::string> strings_;
    ankerl::unordered_dense::map<std::string_view, Sid, XxHash, std::equal_to<>> ids_;
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
