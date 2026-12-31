// The scopes of a program that no text has whole: a type with what it is built on, a namespace with
// every place that opens it. Who asks what a bare name means in the code of one asks here for the
// rest (index/far_names.hpp), and who asks which types would share a method of a name
// (index/taken_beside.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_TYPE_SCOPES_HPP
#define ULSP_ENGINE_SRC_INDEX_TYPE_SCOPES_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// What a file has at its top, every other one of its package there sees.
bool shares_packages(std::string_view language);

/// "" for one of the root, else with the last `/`.
std::string_view directory_of(std::string_view path);

/// The type or the namespace that `row` is a member of; kNoRow for none.
analysis::index::Row container_of(const IndexSnapshot& snap, analysis::index::Row row);

/// Of one thread. Borrows the snapshot.
class TypeScopes {
public:
    explicit TypeScopes(const IndexSnapshot& snap) : snap_(snap) {}

    /// Types by their canonical node, and whether each is proven to be one.
    using Types = std::map<std::uint32_t, bool>;

    /// What `node`, canonical, is built on, itself left out; not where no more is known than what
    /// an alias or a name may stand for (BaseNames).
    const Types& above(std::uint32_t node);

    /// The types that are proven to be built on it, by their canonical nodes.
    std::vector<std::uint32_t> below(std::uint32_t node) const;

    /// Whether it, or what it is built on, has a base that the workspace has not: what that one has
    /// nobody can say.
    bool open_ended(std::uint32_t node);

    /// One for every place that opens a namespace, a class of Ruby or a `partial` one of C#, and
    /// one for each other type.
    std::string key(analysis::index::Row row) const;

    /// A type or a namespace that some code is in, and what of its file is.
    struct Around {
        std::string key;
        analysis::index::Row row = analysis::index::SymbolTable::kNoRow; // none for `Shop` of C#'s
                                                                         // `namespace Shop.Desk`
        analysis::extract::Span within;
        bool type = false;
    };

    /// Those around byte `at` of `file`, whose facts those are, the innermost first. A method that
    /// stands outside its type is in it, `int Till::load() {}`, and so is Kotlin's `fun
    /// Till.load()`.
    std::vector<Around> around(std::uint32_t file, const analysis::extract::FileFacts& facts,
                               std::uint32_t at) const;

private:
    void add(analysis::index::Row row, const analysis::extract::Span& within,
             std::vector<Around>& out) const;

    const IndexSnapshot& snap_;
    std::map<std::uint32_t, Types> above_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TYPE_SCOPES_HPP
