// What a bare name means by nothing that the scopes of its text declare: a member of what a type
// around it is built on, and one that another place that opens the namespace has. And the other way
// round: all the code that would see a renamed symbol by its bare name, where what had the new name
// until then is hidden.
#ifndef ULSP_ENGINE_SRC_INDEX_FAR_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_FAR_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/side_by_side.hpp"
#include "index/type_scopes.hpp"

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Of one thread. Borrows the snapshot and the name.
class FarNames {
public:
    using Row = analysis::index::Row;
    using Span = analysis::extract::Span;

    /// `nodes`: a symbol and what is renamed with it to `name`.
    FarNames(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
             std::string_view name);

    struct Member {
        Row row = analysis::index::SymbolTable::kNoRow;
        Span within; // the type or the namespace around, whose code sees it
        /// It hides the symbol, or that hides it. Else both may stand side by side, or it is not
        /// proven to be seen there.
        bool one = true;
        bool of_package = false; // no scope has it: who takes all of another package sees this one
    };

    /// What the new name means so at byte `at` of `file`, whose facts those are. Nothing where the
    /// symbol is a member of something nearer.
    std::optional<Member> member_at(std::uint32_t file, const analysis::extract::FileFacts& facts,
                                    std::uint32_t at);

    /// Some code, and whether it is proven to see the symbol.
    struct Region {
        Span within;
        bool proven = true;

        bool is_file() const { return within.end == std::numeric_limits<std::uint32_t>::max(); }
    };

    using Regions = std::map<std::uint32_t, std::vector<Region>>; // by file

    /// The code that sees the symbol by its bare name, but for who imports it by that: all of its
    /// file or of the scope it is in, the types that are built on its own, the other places that
    /// open its namespace, the files of its package, and those that take all that its file has. Of
    /// other files those that have the new name.
    Regions regions();

    /// Whether what byte `at` calls by its bare name, and nothing here declares, may be a member
    /// that a type around it inside `within` has from a base of another program.
    bool may_be_inherited(std::uint32_t file, const analysis::extract::FileFacts& facts,
                          std::uint32_t at, const Span& within);

private:
    struct Named {
        Row row = 0;
        Row in = 0; // the type or the namespace that has it
        bool of_type = false;
    };

    const analysis::extract::FileFacts& facts_of(Row row) const;

    DefinedIn defined(Row row) const { return {&facts_of(row), snap_.row_def(row)}; }

    bool implicit_self(std::string_view language) const;
    /// Whether what is in `scope` sees the symbol as a member of it.
    bool has_symbol(const TypeScopes::Around& scope);
    std::optional<Member> in_scope(const TypeScopes::Around& scope, std::uint32_t file,
                                   std::uint32_t at, bool members, bool own);
    /// What a file in a package without the symbol sees there: `import till.*` gives way to it.
    std::optional<Member> in_package(std::uint32_t file, const analysis::extract::FileFacts& facts);
    /// Whether `a` and `b`, two places of one full name, open one scope: code of `b` sees what is
    /// in `a`.
    bool joined(Row a, Row b);

    void add_members(Row row, Row in, Regions& out);
    void add_openings(Row in, bool proven, Regions& out);
    void add_files(Row row, Regions& out) const;

    const IndexSnapshot& snap_;
    std::string_view name_;
    TypeScopes scopes_;
    std::vector<Row> rows_;                           // the symbol's, the one asked about first
    std::set<std::string> own_;                       // TypeScopes::key of what has those
    std::map<std::string, std::vector<Named>> named_; // of the new name, by the same
    std::vector<Row> tops_; // of the new name, what stands at the top of a file in a package
    std::map<std::pair<Row, Row>, bool> joined_;
    std::map<std::uint32_t, std::optional<Member>> of_package_; // in_package(), by file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FAR_NAMES_HPP
