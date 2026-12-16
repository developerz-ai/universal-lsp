// The retained tree of one open document: edits reparse incrementally, and a
// full reparse runs every `full_reparse_every` edits and on save.
//
// Why the full reparse: an incremental tree-sitter reparse is not guaranteed
// to equal a fresh parse of the same text (CLAUDE.md, preventive rules). Where
// the two differ, it is in how they recovered from an error — reproduced in 13
// of 16 languages by incremental_facts_test — so a reparse whose tree holds an
// error is done again from the text alone and reports ReparseKind::full: a
// broken file costs a whole parse per edit, and what is extracted from a text
// never depends on the edits that led to it. Debug builds also parse fresh
// after every error-free incremental reparse and compare; a difference adopts
// the fresh tree and counts a divergence, which the property tests assert
// never happens. The cadence is the net under both.
//
// Owned by the document's sticky worker; not thread-safe. Another thread gets
// its own tree via copy_tree() (ts_tree_copy is cheap and thread-safe).
#ifndef ULSP_ANALYSIS_PARSE_INTERACTIVE_TREE_HPP
#define ULSP_ANALYSIS_PARSE_INTERACTIVE_TREE_HPP

#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"

#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {

/// Replace bytes [begin, end) of the current text with `replacement`.
/// Internal byte offsets: wire positions are converted before they get here.
struct TextEdit {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string_view replacement;
};

enum class ReparseKind : std::uint8_t { incremental, full };

/// Structural equality: same node types, byte ranges, missing/error flags.
bool trees_equal(TSNode a, TSNode b);

class InteractiveTree {
public:
    static constexpr std::uint32_t kDefaultFullReparseEvery = 50;

    /// Parses `text`. Fails with Cancelled on stop.
    static core::Result<InteractiveTree>
    open(const TSLanguage* language, std::string text, const std::stop_token& stop,
         std::uint32_t full_reparse_every = kDefaultFullReparseEvery);

    /// Applies `edit` and reparses. Throws InvariantError for an edit outside
    /// the text or with begin > end. On Cancelled the text is already edited
    /// and the next apply/save reparses in full.
    core::Result<ReparseKind> apply(const TextEdit& edit, const std::stop_token& stop);

    /// Full reparse (the editor saved). Fails with Cancelled on stop.
    core::Result<ReparseKind> save(const std::stop_token& stop);

    const TSTree* tree() const noexcept { return tree_.get(); }

    /// An independent tree for another thread.
    TreeHandle copy_tree() const { return TreeHandle{ts_tree_copy(tree_.get())}; }

    std::string_view text() const noexcept { return text_; }

    std::uint32_t edits_since_full() const noexcept { return edits_since_full_; }

    /// Debug builds: incremental reparses that differed from a fresh parse.
    std::uint32_t divergences() const noexcept { return divergences_; }

    /// Extraction found that this incremental tree disagrees with the
    /// full-parse snapshot. The next apply/save reparses in full.
    void force_full_reparse() noexcept { needs_full_ = true; }

private:
    InteractiveTree(const TSLanguage* language, std::string text, std::uint32_t every);

    core::Result<ReparseKind> reparse(bool full, const std::stop_token& stop);

    const TSLanguage* language_;
    std::string text_;
    TreeHandle tree_;
    std::uint32_t full_every_;
    std::uint32_t edits_since_full_ = 0;
    std::uint32_t divergences_ = 0;
    bool needs_full_ = false;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_INTERACTIVE_TREE_HPP
