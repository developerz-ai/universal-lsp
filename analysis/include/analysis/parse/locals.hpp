// Local-variable scopes from a locals query (its captures: "`locals` captures" in
// docs/plugins/authoring.md), the data behind `#is-not? local` in tags queries:
// a name is local at a node when a definition of the same text precedes it
// inside a scope that also contains the node. parse/local_names.hpp has every
// use of every local beside it, for an editor.
//
// Borrows the source text: the index must not outlive the buffer it was built from.
#ifndef ULSP_ANALYSIS_PARSE_LOCALS_HPP
#define ULSP_ANALYSIS_PARSE_LOCALS_HPP

#include "analysis/parse/query_runner.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct LocalCaptures;

class LocalsIndex {
public:
    /// Runs `locals_query` over `root`. `result` reports a hit match limit or a
    /// cancellation, which the caller folds into its own partial/cancelled state;
    /// cancelled, the index is empty.
    static LocalsIndex build(const CompiledQuery& locals_query, TSNode root,
                             std::string_view source, const RunOptions& options, RunResult& result);

    /// Takes the scopes and definitions of `captures` (src/parse/local_captures.hpp).
    explicit LocalsIndex(LocalCaptures& captures);

    /// True when `node`'s text names a local definition visible at `node`.
    bool is_local(TSNode node, std::string_view source) const;

    struct Scope {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t parent = 0; // scope 0, the whole text, is its own
        bool file_scope = false;
        bool function = false; // `@local.scope.function`: has what a `@local.hoisted` in it binds
        bool member = false;   // `@local.scope.member`: sees no initializer name around it
        bool whole = false;    // `@local.scope.whole`: its names are seen before their place too
        bool own = false;      // `@local.scope.class`: no scope inside it sees its names
        bool closed = false;   // `@local.scope.closed`: sees no name around it
        /// Where its own name stands, which the scope around has (`@local.definition.outside`):
        /// `run` of `def run():`.
        std::uint32_t name = std::numeric_limits<std::uint32_t>::max();
    };

    struct Definition {
        std::string_view name;
        std::uint32_t position = 0;
        /// Index into scopes() of the scope that has it.
        std::uint32_t scope = 0;
        /// The first offset that sees it.
        std::uint32_t from = 0;
        bool fresh = false;       // `@local.after`: a variable of its own, whatever has its name
        bool initializer = false; // `@local.definition.initializer`
        bool assigned = false;    // `@local.definition.assigned`: none when a scope around has it
        bool outside = false;     // `@local.definition.outside`: the scope around its own has it
        /// `local.member_of`: no variable, but a member of the type so named, whatever the
        /// scopes around call it: JSX's `<p>` is `p` of `IntrinsicElements`. Seen by itself only.
        std::string_view member_of{};
    };

    /// Parents before children. Scope 0 is the whole text.
    std::span<const Scope> scopes() const { return scopes_; }

    /// By scope, name, then the offset that first sees each. One position is
    /// here twice when the scope around has the name too (`@local.leak`).
    std::span<const Definition> definitions() const { return definitions_; }

    /// What `name` read at `at` means: the last visible definition of the
    /// innermost scope that has one; null when none does. A name that its scope says is
    /// another's (`@local.outer`, `@local.file`) and that one does not have is null too:
    /// Python's `global conn` where the module binds no `conn`.
    const Definition* definition(std::string_view name, std::uint32_t at) const;

    /// definition(), and for such a name what its scope binds after all: extraction
    /// leaves it to the resolver, an editor has nothing better to go to.
    const Definition* followed(std::string_view name, std::uint32_t at) const;

    /// The same for `node`'s text, short of the file's own names.
    const Definition* inner_definition(TSNode node, std::string_view source) const;

    /// The innermost scope around `node`, not one that `node` opens.
    std::uint32_t scope_around(TSNode node) const;

    /// The innermost scope at `position`.
    std::uint32_t scope_at(std::uint32_t position) const;

    /// Whether what stands at `at`, in `scope`, is read in the scope around that
    /// (`@local.outside`, and the name of a function).
    bool outside(std::uint32_t scope, std::uint32_t at) const;

    struct Site {
        std::uint32_t position;
        bool file_scope;

        friend bool operator==(const Site&, const Site&) = default;
    };

    /// Where the variable `definition` is one of is declared: its first
    /// definition, or the one of its own where each makes a new variable.
    Site declaration(const Definition& definition) const;

    /// declaration() of each of definitions().
    std::vector<Site> declarations() const;

    /// Where the variable `node`'s text means is declared.
    std::optional<Site> definition_site(TSNode node, std::string_view source) const;

private:
    /// `@local.outer`, `@local.file`: in `scope`, `name` is another scope's.
    struct Link {
        std::uint32_t scope = 0;
        std::string_view name;
        bool file = false;
    };

    /// `@local.outside`: text of `scope` that is read in the scope around it.
    struct Outside {
        std::uint32_t scope = 0;
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    std::uint32_t scope_around(std::uint32_t begin, std::uint32_t end) const;
    void place(const LocalCaptures& captures);
    void leak(const LocalCaptures& captures);
    void sort_definitions();
    /// Drops the assignments to a name that a scope around already has.
    void drop_assignments();

    std::span<const Definition> named(std::uint32_t scope, std::string_view name) const;
    const Link* link(std::uint32_t scope, std::string_view name) const;
    /// The last definition of `name` in `scope` that `at` sees, or null. `from_member`: there
    /// is a member scope between the two.
    const Definition* visible(std::uint32_t scope, std::string_view name, std::uint32_t at,
                              bool from_member) const;

    struct Found {
        const Definition* definition = nullptr;
        bool another = false; // its scope says it is another's, which does not have it
    };

    /// followed() from `scope` out; `inner`: `at` is in a scope inside `scope`.
    Found search(std::uint32_t scope, std::string_view name, std::uint32_t at, bool inner) const;
    const Definition* in_file(std::string_view name, std::uint32_t at) const;

    std::vector<Scope> scopes_;
    std::vector<Definition> definitions_;
    std::vector<Link> links_;       // by scope, name
    std::vector<Outside> outsides_; // by scope, begin
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LOCALS_HPP
