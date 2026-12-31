// Accumulates raw query matches (arena-allocated scratch) and finalizes them
// into a FileFacts: dedup, document order, outline parents, qualified names,
// ordinals, reference contexts and enclosing definitions.
//
// Raw records hold TSNodes: every tree they came from must outlive finalize().
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/prefix_macros.hpp"
#include "analysis/support/scoped_rows.hpp"
#include "csharp_records.hpp"
#include "doc_comments.hpp"
#include "routes.hpp"
#include "ruby_delegates.hpp"
#include "ruby_examples.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

class Interner;

/// A node's place, as one number: document order, then length.
inline std::uint64_t span_key(TSNode node) {
    return (std::uint64_t{ts_node_start_byte(node)} << 32U) | ts_node_end_byte(node);
}

enum class RoleKind : std::uint8_t {
    none,
    name,
    name_path,
    name_arguments,
    name_declarator,
    doc,
    doc_attribute,
    qualifier,
    receiver,
    def,
    def_skip,
    def_implicit,
    def_until,
    ref,
    ref_class,
    ref_parameter_read,
    ref_skip,
    ref_local,
    ref_tokens,
    ref_path,
    ref_not_provided,
    parameter,
    parameter_list,
    package,
    file_class,
    name_elsewhere,
    name_here,
    import,
    import_part,
    import_reexport,
    import_project,
    import_source,
    import_prefix,
    import_relative,
    import_name,
    import_names,
    import_wildcard,
    test,
    test_suite,
    test_named,
    test_title,
    test_fixture,
    provider,
    literal,
    file_scope,
    global_scope,
    other_self_scope,
    receiver_scope,
    pattern_scope,
    binding,
    binding_type,
    route,
};

/// A declared parameter, and whether its shape takes a keyword (`*args` and `**kwargs` do not).
struct RawParam {
    TSNode name{};
    TSNode list{};
    bool keyword_shape = false;
    bool called_on = false; // called_on.hpp
};

struct Role {
    RoleKind kind = RoleKind::none;
    DefKind def_kind = DefKind::function;
    RefContext context = RefContext::call;
    /// literal label, or ".absolute" on a qualifier (a view into the capture name).
    std::string_view label;
};

/// One role per capture id of `query`.
std::pmr::vector<Role> roles_for(const parse::CompiledQuery& query,
                                 std::pmr::memory_resource* scratch);

/// The match says what the file around it is (its package, an import, a test, a route), which
/// nothing quoted in a string of it can.
bool of_a_whole_file(const parse::Match& match, std::span<const Role> roles);

class Collector {
public:
    Collector(std::string_view source, std::pmr::memory_resource* scratch);

    /// `from_rules`: the match came from the language's facts query, which
    /// overrides tags.scm on the kind of a definition both report.
    void add(const parse::CompiledQuery& query, const parse::Match& match,
             std::span<const Role> roles, const ExtractionRules& rules, bool from_rules);

    /// Once a tree's matches are in: the names of each `@import.part` that is one of an
    /// import are its names, and so is the one at its place in `@import.names`. Before find_locals.
    void join_import_parts();

    /// A call of the macro `name` that the tree has not.
    void add_macro_call(TSNode name);
    void add_value(std::string_view label, TSNode name, std::string_view text); // PythonValue

    /// What is added from here on is of `language`, embedded in the file at `region`. A document
    /// keeps where each of its snippets is, a program where each that it quotes is.
    void enter(const parse::InjectionRegion& region, std::string_view language, bool document);

    /// A use added since find_locals may mean a local variable, or a router's name one of its own.
    bool asks_for_locals() const {
        return !maybe_local_.empty() || !bound_types_.empty() || routes_.names_routers();
    }

    /// Finds which `@reference.local` uses added since the last call mean a
    /// variable in `locals`, the index of their tree, and which @qualifier is a @binding.
    void find_locals(const parse::LocalsIndex& locals);

    /// Notes the type parameters `lists` declare (type_parameters.hpp).
    void find_type_parameters(std::span<const TSNode> lists, std::string_view language);

    /// Ruby: the example groups so far that describe a class. Before finalize().
    std::vector<Described> described() const; // ruby_examples.cpp
    /// `receivers`: the host language's, for receivers and bindings.
    /// `macros`: C, C++: those the tree has not (parse/prefix_macros.hpp).
    /// `extents`: ExtractContext's; may be null.
    /// (collector_finish.cpp)
    FileFacts finalize(std::string language, const ReceiverRules& receivers,
                       std::span<const parse::MacroSpan> macros, DefExtents* extents) &&;

private:
    struct Rows;

    // collector_locals.cpp
    void find_bound_types(const parse::LocalsIndex& locals, std::size_t first);

    // collector_snippets.cpp
    /// FileFacts::snippets, before anything asks for them.
    void add_snippets(FileFacts& f);

    // collector_attributes.cpp
    /// Python: of the `self.side = ...` of a class, the one that is the definition of `side`.
    /// None where its body or a base may declare it.
    void keep_attributes();
    // collector_tests.cpp
    /// Makes a definition of each test that is one by its title: those of a plugin's
    /// @test.title in place of what else is at the node, and any test at no definition.
    void title_tests();
    static std::string title(TSNode first, TSNode last, std::string_view source);
    void add_tests(FileFacts& f, Interner& intern, const Rows& rows);
    /// Leaves out the names that something else hands to a test than what provides them
    /// (@reference.provided.not).
    void keep_provided();
    /// The definition whose decorator `node` stands in, or null.
    static TSNode decorated_by(TSNode node);
    // ruby_factories.cpp
    /// Ruby: what the calls say of factories: the names each has, who names one, and which class.
    void find_factories(const FileFacts& f);
    /// What names a factory for an instance.
    FactoryNames factory_names() const;
    // collector_defs.cpp
    void keep_defs(Rows& rows, bool c_family);
    // collector_routes.cpp
    void find_routes();
    /// Emits the rows of `kept[i]`, a route; they are what `around` holds.
    void add_route(FileFacts& f, Interner& intern, Rows& rows, std::uint32_t i,
                   std::uint32_t around) const;
    /// Once every definition has its row: which one each route decorates.
    void link_routes(FileFacts& f, const Rows& rows);
    void add_defs(FileFacts& f, Interner& intern, Rows& rows) const;
    DocContext doc_context(const Rows& rows) const;
    void add_extents(const FileFacts& f, const Rows& rows, DefExtents& out) const;
    // collector_refs.cpp
    void add_refs(FileFacts& f, Interner& intern, const ReceiverRules& receivers, Rows& rows);

    /// The definition rows a reference belongs to: `kept[row]`'s, or a run.
    struct Owning {
        std::uint32_t row = kNone; // in `kept`
        std::uint32_t first = kNone;
        std::uint32_t count = 0;
    };

    /// Runs of `kept` rows one node declares several names in (`var a = f(), b
    /// = g()`), each run's names by where they start: indexed once, so finding
    /// a reference's owner is a binary search, not a scan of the run.
    struct NameRuns {
        struct Run {
            std::uint32_t names_begin = 0; // in `names`
            std::uint32_t names_end = 0;
            std::uint32_t last = kNone;  // in `kept`
            std::uint32_t first = kNone; // its first emitted row; the run's rows are one run
            std::uint32_t count = 0;
        };

        explicit NameRuns(std::pmr::memory_resource* scratch)
            : run(scratch), runs(scratch), names(scratch) {}

        std::pmr::vector<std::uint32_t> run; // per `kept`: its run, or kNone
        std::pmr::vector<Run> runs;
        std::pmr::vector<std::pair<std::uint32_t, std::uint32_t>> names; // (start, `kept`)
    };

    NameRuns name_runs(const Rows& rows) const;
    /// Which rows own what is at `at` inside `kept[around]`: its own, or in a
    /// run the last name before `at`'s; before every name, all of the run's.
    static Owning name_owning(const Rows& rows, const NameRuns& runs, std::uint32_t around,
                              std::uint32_t at);
    /// Once the bindings are read: the writes of a local (`@reference.local`)
    /// leave, so none resolves to an outer name the local hides.
    static void drop_local_writes(FileFacts& f, const Rows& rows);
    /// Go, Java, Scala: `row.id` of a variable `row` that no binding tells the type of reads no
    /// field of a type `row`, here or elsewhere: its receiver becomes `?row`, which names nothing.
    void hide_untyped_locals(FileFacts& f, Interner& intern, const Rows& rows) const;
    /// Python: adds to those `self.side` in a class that has no base and assigns it, for it
    /// is the instance's own and no other class's `side`; with a base it is a kOwnAttribute.
    static void own_attributes(FileFacts& f, Interner& intern, Rows& rows);
    /// `name` at `at` is a type parameter of a declaration around it.
    bool type_parameter(std::string_view name, TSNode at) const;
    /// `fun <T> T.same()` is called on any value: T is the receiver of nothing.
    void drop_free_receivers();
    void add_receiver_scopes(FileFacts& f, Interner& intern);
    // bound_imports.cpp
    /// The names imports bind, when a local of the file may hide one.
    std::pmr::unordered_set<std::string_view> shadowed_imports(std::string_view language) const;
    /// Every name a bare read can mean where a file sees what it defines and imports
    /// (Python); none where another file may add one (`from m import *`). A name that
    /// `import m` binds is a module's: a member of it is meant, never `m`.
    std::optional<std::pmr::unordered_set<std::string_view>> nameable(std::string_view language,
                                                                      const Rows& rows) const;
    std::uint32_t extended_type(const FileFacts& f, TSNode owner, TSNode more,
                                std::uint32_t around) const; // own_block_heads.cpp
    // collector_imports.cpp
    std::string import_spec(TSNode prefix, TSNode source) const;
    void add_imports(FileFacts& f, Interner& intern);
    void part_imports();
    /// `export { make as open };`, a statement of ECMAScript that names no other module.
    static bool exports_own(TSNode statement);
    static void exported_aliases(FileFacts& f, TSNode statement, std::uint32_t first);

    struct RawDef {
        const ExtractionRules* rules;
        const RawRoute* route = nullptr; // what a definition of kind `route` is made from
        TSNode node;
        TSNode name;
        TSNode qualifier;                // may be null
        TSNode qualifier_more;           // a second @qualifier, joined after the first; may be null
        TSNode arguments{};              // @name.arguments: end the qualified name; may be null
        TSNode receiver{};               // @receiver: the one name of that value's type
        TSNode title{};                  // the first of its titles, `name` the last; may be null
        std::uint32_t qualifier_end = 0; // past its node: `a::B` of `int a::B::run() {}`
        Span doc;
        parse::Cut name_cut{};      // `#strip! @name "^:"`
        parse::Cut qualifier_cut{}; // `#strip! @qualifier.absolute "^::"`
        DefKind kind;
        bool from_rules;
        bool absolute = false;  // @qualifier.absolute: the qualifier is not under the enclosing def
        bool prefix = false;    // @qualifier.prefix: it goes before the enclosing def's name
        bool targets = false;   // @qualifier.targets: emit one definition per list element
        bool section = false;   // @definition.module.section: following siblings are in the module
        bool member = false;    // @definition.<kind>.member: the class around owns it
        bool path = false;      // a segment of @name.path: nested in the one before
        bool setter = false;    // @definition.method.setter: the name gets `setter_suffix`
        bool extension = false; // @receiver[.unnamed]: called on a value
        bool handed = false;    // a base may have it: modifier::handed
        bool positional = false; // a C# record parameter: its public property
        bool until = false;      // @definition.<kind>.until: none after `until_`
        bool assigned = false;   // keep_attributes(): its name is a write of it too
        bool titled = false;     // title_tests(): TestKind::titled
        bool on_class = false;   // @definition.method.static: modifier::static_
        bool heading = false;    // @definition.section.title: nothing is written in it
        /// @definition.method.delegated: what stands before the name, `cart` of `cart_total`.
        std::string_view lead{};
        bool hidden = false; // `private: true` of that call
    };

    struct RawRef {
        RefContext context;
        TSNode name;
        /// `@qualifier`(s) of an inherit: the type that has the base when the
        /// clause is nested in none (Swift `extension Outer.Inner: Base`).
        TSNode owner{};
        TSNode owner_more{};
        bool unnamed = false; // @reference.inherit.unnamed: no definition here has the base
        /// @reference.inherit.singleton: the singleton class of the class around has it
        bool singleton = false;
        bool also = false;     // @reference.<context>.also: beside another use of the name
        bool guarded = false;  // @reference.inherit.guarded: the body may not run it
        bool bare = false;     // a read that @reference.local asks about
        bool provided = false; // @reference.provided: what a framework hands, no code calls
        /// @reference.association.many: how a name of several reads for one.
        const std::vector<plugin::SingularEnding>* many = nullptr;
        parse::Cut cut{}; // `#strip! @name`
        /// `#set! reference.receiver`: what it hangs off, that no node of the match spells.
        std::string_view receiver{};
        TSNode type{};    // @binding.type of the local `owner` is; may be null
        bool key = false; // @reference.<context>.key: `also`, of an object nothing spells
        /// What the method around it, a @definition.method.delegated, calls.
        std::optional<RubyDelegate> delegate{};
    };

    struct RawImportPiece {
        TSNode statement;
        TSNode source; // null when the piece only carries a name
        TSNode name;   // null when the piece only carries the spec
        TSNode prefix; // `@import.prefix`, before the source; may be null
        bool reexport = false;
        bool wildcard = false; // `a.b.*`: the spec gets `.*`
        parse::Cut name_cut{}; // `#strip! @import.name`
        bool project = false;  // @import.project: holds in every file of the project
        TSNode of{};           // the source its match, or its part, has; may be null
        TSNode part{};         // what its row is about: @import.part, else as part_imports() says
        std::string_view exported{}; // what the module calls `name`: the @name beside it, if any
        bool relative = false;       // @import.relative: from the file's own directory alone
    };

    /// A name in an `@import.part`.
    struct RawPartName {
        const void* part; // its node's id
        TSNode name;
        parse::Cut name_cut;
    };

    /// `@reference.skip`: nothing in it is a use; `unowned`: but what has a @qualifier.
    struct Skip {
        Span at;
        bool unowned = false;
    };

    struct RawTest {
        TestKind kind;
        TSNode node;
        TSNode name; // may be null
        const ExtractionRules* rules;
        TSNode title{};      // @test.title, the first one, and the last in `name`; may be null
        TSNode fixture{};    // @test.fixture; may be null
        bool titled = false; // @test.title: it says which definition the test is
    };

    /// @provider: a function a framework calls, and the string that names what it gives.
    struct RawProvider {
        TSNode node;
        TSNode name; // may be null: its own
        bool everywhere;
    };

    struct RawLiteral {
        std::string_view label;
        TSNode node;
        std::string text; // what `#strip!` leaves of it
    };

    /// What finalize()'s steps know of the definitions and references so far.
    struct Rows {
        std::span<const parse::MacroSpan> macros; // finalize()'s

        explicit Rows(std::pmr::memory_resource* scratch)
            : by_name_span(scratch), by_node_span(scratch), kept(scratch), ranges(scratch),
              own(scratch), emitted(scratch), emitted_count(scratch), member_rows(scratch),
              def_nodes(scratch), ref_nodes(scratch), receivers_at(scratch), of_locals(scratch),
              local_writes(scratch), ordinals(scratch), line_starts(scratch), line_spans(scratch) {}

        std::pmr::unordered_map<std::uint64_t, std::uint32_t> by_name_span; // span_key -> `kept`
        std::pmr::unordered_map<std::uint64_t, std::uint32_t> by_node_span;
        std::pmr::vector<RawDef*> kept;
        std::pmr::vector<Range> ranges; // per `kept`
        // Per `kept`: the first row it made itself; kNone where it made none, as of a name
        // that is too long to give.
        std::pmr::vector<std::uint32_t> own;
        // A declaration may emit several symbols sharing one body. Keep their
        // contiguous rows for reference ownership and use the first for lexical nesting.
        std::pmr::vector<std::uint32_t> emitted; // per `kept`: its first row, or the one around it
        std::pmr::vector<std::uint32_t> emitted_count;
        std::pmr::vector<std::uint32_t> member_rows;
        std::pmr::vector<TSNode> def_nodes; // per row
        std::pmr::vector<TSNode> ref_nodes; // per row
        // Per row: where its receiver is spelled, as read; the name's start when
        // the receiver is not text of the source (`?`, a type parameter's `?T`).
        std::pmr::vector<std::uint32_t> receivers_at;
        // Go: rows with a local variable for a receiver, which is no type called the same.
        std::pmr::vector<std::uint32_t> of_locals;
        // Rows writing a local: what they assign types it, then they leave.
        std::pmr::vector<std::uint32_t> local_writes;
        std::pmr::unordered_map<std::uint64_t, std::uint32_t> ordinals; // by definition_key
        std::pmr::vector<std::uint32_t> line_starts;             // of the source, once a route asks
        std::pmr::unordered_map<std::uint32_t, Span> line_spans; // by a line's start: trimmed
    };

    struct Snippet {
        Span span;
        std::string_view language;
        std::uint32_t program; // those of one share it
    };

    std::vector<Snippet> snippets_;
    bool quoted_ = false;    // what add() is given is of a program quoted in a string
    bool postponed_ = false; // Python: add_value() was given a kPostponed
    TSNode package_{};
    TSNode file_class_{};
    /// What other languages call a definition, and its name here (@name.elsewhere).
    std::vector<std::pair<TSNode, TSNode>> elsewhere_;
    std::string_view source_;
    std::pmr::memory_resource* scratch_;
    std::pmr::vector<RawDef> defs_;
    std::pmr::vector<RawRef> refs_;
    std::pmr::vector<RawParam> params_; // @parameter + @parameter.list
    std::pmr::vector<RawImportPiece> imports_;
    /// By node id: its statement, and the source there.
    std::pmr::unordered_map<const void*, std::pair<TSNode, TSNode>> import_parts_;
    std::pmr::vector<RawPartName> part_names_;
    std::pmr::vector<RawImportPiece> listed_imports_; // `name` is the list its name is in
    std::pmr::unordered_set<const void*> no_defs_;    // `@definition.skip`, by node id
    std::pmr::unordered_set<const void*> implicit_;   // `@definition.implicit`: names, by node id
    std::pmr::vector<RawTest> tests_;
    std::pmr::vector<RawProvider> providers_;
    std::pmr::vector<TSNode> not_provided_; // @reference.provided.not
    std::pmr::vector<RawLiteral> literals_;
    Routes routes_;                // what the matches say
    std::vector<RawRoute> served_; // the routes that makes
    bool routes_partial_ = false;  // a bound left some of them out
    std::pmr::vector<Skip> skips_;
    std::pmr::vector<Span> patterns_; // `@scope.pattern`: a write in one is a read
    std::pmr::unordered_map<std::uint32_t, TSNode> bound_types_; // `@binding`: by where its name is
    std::pmr::vector<Span> other_self_; // `@scope.other_self`: `self` is not the class around

    /// `@scope.receiver`, and what says the object its bare names are called on.
    struct RawReceiverScope {
        TSNode block{};
        TSNode said{};       // the call it is given to, or
        bool called = false; // no call: the type of the object
    };

    std::pmr::vector<RawReceiverScope> receiver_scopes_;

    /// `@reference.local`; `read`: on a read, which means a parameter too.
    struct MaybeLocal {
        TSNode node;
        bool read = false;
    };

    std::pmr::vector<MaybeLocal> maybe_local_;
    std::pmr::unordered_set<std::uint64_t> hidden_;          // span_key of the uses that are one
    std::pmr::unordered_set<std::uint64_t> hidden_reads_;    // of the reads that are one
    std::pmr::unordered_set<std::uint64_t> parameter_reads_; // of those, a parameter's
    std::pmr::unordered_set<std::uint64_t> reassigned_;      // of a function that is a local too
    std::pmr::unordered_map<std::uint64_t, Span> doc_attributes_; // span_key -> DocContext
    CsharpRecords csharp_records_; // which record parameters are properties

    /// Name -> the declarations that have a type parameter of that name.
    ScopedRows<std::string_view> type_parameters_;

    struct {
        std::size_t defs = 0;
        std::size_t params = 0;
        std::size_t imports = 0;
        std::size_t refs = 0;
    } located_; // how many of each find_locals has seen: the earlier trees' own

    /// `@scope.file` regions: definitions inside them get Visibility::file.
    /// Where the first `@definition.until` starts.
    std::uint32_t until_ = std::numeric_limits<std::uint32_t>::max();
    std::pmr::vector<Span> file_scopes_;
    std::pmr::vector<Span> global_scopes_; // `@scope.global`: Visibility::global
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP
