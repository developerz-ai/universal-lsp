// A text parsed for a scan (index/name_syntax.hpp), shared by the requests that read it at the
// same time (engine/index/read_places.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP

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
/// local scopes, which the first who asks makes. The languages must outlive it.
class SyntaxText {
public:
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
    };

    /// Parses on the calling thread. Stopped, or out of time
    /// (parse::TimeLimit), it has the trees that were read until then and is not whole().
    SyntaxText(const analysis::parse::Language& language,
               const analysis::parse::LanguageRegistry& languages, std::string_view text,
               const std::stop_token& stop);
    ~SyntaxText() = default;
    SyntaxText(const SyntaxText&) = delete;
    SyntaxText& operator=(const SyntaxText&) = delete;
    SyntaxText(SyntaxText&&) = delete;
    SyntaxText& operator=(SyntaxText&&) = delete;

    /// The text's own first; its `tree` is null when that was not read.
    const std::deque<Tree>& trees() const noexcept { return trees_; }

    bool whole() const noexcept { return whole_; }

    /// The local scopes of one of trees(); null for a language that has no query for them, and
    /// when `stop` or the time ran out first.
    const analysis::parse::LocalsIndex* locals(const Tree& tree, const std::stop_token& stop) const;

private:
    void embed(const analysis::parse::LanguageRegistry& languages, const std::stop_token& stop);

    std::string text_; // LocalsIndex borrows it
    std::deque<Tree> trees_;
    bool whole_ = false;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SYNTAX_TEXT_HPP
