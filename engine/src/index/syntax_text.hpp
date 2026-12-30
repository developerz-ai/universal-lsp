// A text parsed for a scan (index/name_syntax.hpp), shared by the requests that read it at the
// same time (engine/index/read_places.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP

#include "analysis/extract/prose.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/once.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// One text read as syntax: its own tree and one per run of an embedded language (a Vue
/// file's script). Any number of threads may read it at once; nothing in it changes but the
/// local scopes and what is embedded, which the first who asks makes: to look through a script for
/// templates costs a third of what its tree does, and hardly a name is asked about in one. The
/// languages must outlive it.
class SyntaxText {
public:
    /// Where a text is no code, in order.
    struct NoCode {
        /// Whole, whatever the grammar tells of what is in one.
        std::vector<analysis::extract::Span> comments;
        std::vector<analysis::extract::Prose> prose;
    };

    struct Tree {
        const analysis::parse::Language* language = nullptr;
        analysis::parse::TreeHandle tree;
        /// The host text it covers; empty: all of it.
        std::vector<TSRange> ranges;
        /// extract::quotes_lost_at() of it.
        std::uint32_t quotes_lost = 0;

    private:
        friend class SyntaxText;
        mutable core::Once asked;
        mutable std::optional<analysis::parse::LocalsIndex> locals;
        mutable core::Once walked;
        mutable NoCode no_code;
    };

    /// Parses on the calling thread. Stopped, or out of time (parse::TimeLimit), it has no tree
    /// and is not whole().
    SyntaxText(const analysis::parse::Language& language,
               const analysis::parse::LanguageRegistry& languages, std::string_view text,
               const std::stop_token& stop);
    ~SyntaxText() = default;
    SyntaxText(const SyntaxText&) = delete;
    SyntaxText& operator=(const SyntaxText&) = delete;
    SyntaxText(SyntaxText&&) = delete;
    SyntaxText& operator=(SyntaxText&&) = delete;

    bool whole() const noexcept { return own_.tree != nullptr; }

    /// The tree of what is embedded at `offset`, else the text's own; null when that was not read,
    /// or when `stop` or the time ran out first.
    const Tree* covering(std::uint32_t offset, const std::stop_token& stop) const;

    /// Of all the text, its own first. Fewer when `stop` or the time ran out first.
    std::vector<const Tree*> trees(const std::stop_token& stop) const;

    /// Where trees() has `tree`, one that covering() gave.
    std::uint32_t index_of(const Tree& tree) const;

    /// The local scopes of one of trees(); null for a language that has no query for them, and
    /// when `stop` or the time ran out first.
    const analysis::parse::LocalsIndex* locals(const Tree& tree, const std::stop_token& stop) const;

    /// Of one of trees(). The first who asks walks over all of it, which costs little beside its
    /// parse: from the root to one comment takes as long as there are nodes beside it.
    const NoCode& no_code(const Tree& tree) const;

private:
    /// Null when `stop` or the time ran out first.
    const std::deque<Tree>* embedded(const std::stop_token& stop) const;
    std::deque<Tree> embed(const std::stop_token& stop) const;
    /// Whether an injection covers `offset`, in whatever language: asked of what is around it.
    bool injected(std::uint32_t offset, const std::stop_token& stop) const;

    const analysis::parse::LanguageRegistry& languages_;
    std::string text_; // LocalsIndex borrows it
    Tree own_;
    mutable core::Once embedded_asked_;
    mutable std::deque<Tree> embedded_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP
