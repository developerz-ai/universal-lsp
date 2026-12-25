// The ids of a table's strings by their text: four bytes a slot, and nothing of a string. For
// a table that lies mapped in a cache, where a map of views would weigh more than the table.
#ifndef ULSP_ENGINE_CORE_STRING_INDEX_HPP
#define ULSP_ENGINE_CORE_STRING_INDEX_HPP

#include "engine/core/hash.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::core {

class StringIndex {
public:
    /// Finds nothing.
    StringIndex() = default;

    /// Of the strings `text(0)` to `text(count - 1)`. Of two that are alike it finds the first.
    template <class Text>
    StringIndex(std::uint32_t count, Text&& text)
        : slots_(std::bit_ceil(std::size_t{count} + count / 2 + 1)) {
        for (std::uint32_t id = 0; id < count; ++id) {
            auto at = first_slot(text(id));
            while (slots_[at] != 0) {
                at = after(at);
            }
            slots_[at] = id + 1;
        }
    }

    /// `text`: what the index was made with.
    template <class Text>
    std::optional<std::uint32_t> find(std::string_view wanted, Text&& text) const {
        if (slots_.empty()) {
            return std::nullopt;
        }
        for (auto at = first_slot(wanted); slots_[at] != 0; at = after(at)) {
            if (const std::uint32_t id = slots_[at] - 1; text(id) == wanted) {
                return id;
            }
        }
        return std::nullopt;
    }

    std::size_t memory_bytes() const noexcept { return slots_.capacity() * sizeof(slots_[0]); }

private:
    std::size_t first_slot(std::string_view s) const noexcept {
        return static_cast<std::size_t>(hash64(s)) & (slots_.size() - 1);
    }

    std::size_t after(std::size_t at) const noexcept { return (at + 1) & (slots_.size() - 1); }

    std::vector<std::uint32_t> slots_; // id + 1; 0: empty. A third of them at least are.
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_STRING_INDEX_HPP
