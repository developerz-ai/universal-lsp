// ADR 0009: a symbol's identity is `path ⟂ qualified-name ⟂ kind ⟂ ordinal` —
// no range, no line, no byte offset — so moving a definition keeps its key,
// its graph node and its wire handle. A one-way door: handles derived from
// this key are persisted by agents.
//
// `path` is the workspace-relative path with `/` separators (the same file has
// the same path on every platform and every run). The ordinal is
// FileFacts::defs.ordinal: declaration order among same-name, same-kind
// definitions under the same qualified parent.
#ifndef ULSP_ANALYSIS_EXTRACT_SYMBOL_KEY_HPP
#define ULSP_ANALYSIS_EXTRACT_SYMBOL_KEY_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/core/hash.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

class SymbolKey {
public:
    /// Throws InvariantError for an empty, absolute or backslash path, or an
    /// empty qualified name.
    static SymbolKey make(std::string_view path, std::string_view qualified_name, DefKind kind,
                          std::uint32_t ordinal);

    /// The canonical byte string; equal keys have equal strings.
    const std::string& canonical() const noexcept { return canonical_; }

    core::Hash128 hash() const noexcept { return core::hash128(canonical_); }

    /// `#` + the first `hex_digits` hex digits of the hash. How many tell the symbol from
    /// every other one is for the index to say (indexer::symbol_handle), so there is no
    /// default. Throws InvariantError outside [1, 32].
    std::string handle(unsigned hex_digits) const;

    friend bool operator==(const SymbolKey&, const SymbolKey&) = default;

private:
    explicit SymbolKey(std::string canonical) : canonical_(std::move(canonical)) {}

    std::string canonical_;
};

/// The key of every definition in `facts`, in defs order.
std::vector<SymbolKey> symbol_keys(std::string_view path, const FileFacts& facts);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_SYMBOL_KEY_HPP
