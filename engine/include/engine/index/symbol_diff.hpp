// Symbol-level structural diff (plan 101 slice 21, F5): what changed between
// two versions of the index, per definition, keyed by the stable symbol key
// (ADR 0009) — so a moved definition is not a change, and a signature change
// is told apart from a body change by each definition's signature and body
// hashes (`DefDigest`). No git, no text diff. A definition that left one key for another
// with its text intact (another file, another scope) is paired as a move, and
// one whose text is intact but for its own name as a rename (def_shape.hpp).
#ifndef ULSP_ENGINE_INDEX_SYMBOL_DIFF_HPP
#define ULSP_ENGINE_INDEX_SYMBOL_DIFF_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

enum class SymbolChangeKind : std::uint8_t { added, removed, signature, body };

std::string_view to_string(SymbolChangeKind kind) noexcept;

/// A definition's state in one version.
struct SymbolState {
    std::uint64_t signature = 0;
    std::uint64_t body = 0;
    std::uint32_t line = 0;  // 1-based
    std::uint64_t shape = 0; // DefDigest::shape

    friend bool operator==(const SymbolState&, const SymbolState&) = default;
};

/// One definition across two versions; `before` / `after` absent when it
/// did not exist then.
struct SymbolDelta {
    std::string key; // SymbolKey::canonical(); its handle is for an answer to say
    std::string path;
    std::string name; // qualified
    std::string kind;
    std::optional<SymbolState> before;
    std::optional<SymbolState> after;

    /// nullopt: nothing a reader would call a change (same hashes; a move).
    std::optional<SymbolChangeKind> change() const;
};

/// What a diff keeps: changes only (an answer), or moves too — a definition
/// whose hashes are equal but whose line moved — so that composing diffs
/// reports where a changed definition is NOW, not where an earlier step left it.
enum class Moves : std::uint8_t { drop, keep };

/// One file that two snapshots hold in different versions: its index in each,
/// nullopt in the one without it.
struct FileChange {
    std::optional<std::uint32_t> before;
    std::optional<std::uint32_t> after;
};

/// The files whose content differs, path order. What the snapshots share is a
/// pointer compare each: the walk is as short as a commit's own.
std::vector<FileChange> changed_files(const IndexSnapshot& before, const IndexSnapshot& after);

/// The definitions that differ between `before` and `after`, sorted by
/// path, then line, then key. Files whose content hash is equal in both are
/// skipped without looking at their rows.
std::vector<SymbolDelta> symbol_diff(const IndexSnapshot& before, const IndexSnapshot& after,
                                     Moves moves = Moves::drop);

/// `later` applied on top of `earlier`: per key the first `before` and the
/// last `after`. Keys whose result is identical drop out; move-only results
/// stay (compose again, and the line is right) — an answer filters them with
/// `change()`. Result sorted like symbol_diff.
std::vector<SymbolDelta> compose(std::vector<SymbolDelta> earlier,
                                 const std::vector<SymbolDelta>& later);

/// A `removed` and an `added` delta that are one definition, moved: indices
/// into the list they were paired in.
struct MovedPair {
    std::size_t removed = 0;
    std::size_t added = 0;
    /// Paired on the shape, not the text: the name changed.
    bool renamed = false;
};

/// Pairs each removed definition with the added one of the same kind whose
/// text is byte-identical (`DefDigest::body`, which covers the whole definition,
/// name included): a definition moved to another file or scope. Then, among
/// the rest, one whose text is identical but for its own name
/// (`DefDigest::shape`, 0 for a trivial body, which never pairs): a rename,
/// moved or not. A rename that also edited the text changes the shape and
/// is not paired. A hash that two removed or two added definitions share pairs
/// nothing — it cannot say which went where; for the shape, the definitions
/// paired on their text count too. An unread shape on any addition or removal
/// prevents shape-only matches of that kind, but exact moves remain eligible.
/// A hash join, linear in the list. Sorted by
/// `added`. A report only: the two keys, node ids and handles stay distinct
/// (ADR 0009).
std::vector<MovedPair> pair_moves(const std::vector<SymbolDelta>& deltas);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SYMBOL_DIFF_HPP
