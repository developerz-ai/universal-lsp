// C++ name lookup as the standard orders it: block scopes, class scopes with
// their bases, the enclosing namespaces outward with the using-directives in
// effect, then argument-dependent lookup. It sees what the translation unit
// shows before the reference (translation_unit.hpp) and nothing else.
//
// The answer is certain only when that evidence decides it. What cannot be
// decided — a macro of that name, a statement inside an `#if`, an include
// closure over budget — comes back `uncertain`, and its targets are candidates.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_LOOKUP_HPP

#include "cpp_names.hpp"
#include "translation_unit.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::resolve {

class Lookup;
struct Outcome;

struct CppFound {
    std::vector<SymRef> targets;
    /// Bound to a declaration that is no definition row (a local variable, a
    /// type alias, a name brought in from outside the workspace).
    bool hidden = false;
    bool uncertain = false;
    /// Everything found sits in an `#if` region: it may not hide what is further out.
    bool conditional = true;
    /// The outermost scope search reached: functions found there are open to ADL.
    bool in_namespace = false;

    /// A class with no such member of its own and a base that may have one.
    bool inherited = false;

    bool any() const noexcept { return hidden || !targets.empty(); }
};

/// What the preprocessor makes of a name.
struct CppMacros {
    /// The definitions that may be in effect.
    std::vector<SymRef> targets;
    /// Their `#define` lines, and whether one is in effect whatever the `#if`s say.
    std::vector<CppName> lines;
    bool defined = false;
    /// There is one, and it is in effect: no scope has a say.
    bool decided = false;
    /// The name as it is used is replaced by one of them.
    bool expands = false;
    /// A directive nobody can read comes after them, and may be about any name.
    bool unread = false;
};

/// One using-directive of a translation unit, its nominated namespace resolved
/// where the directive stands.
struct CppDirective {
    FileId file = 0;
    extract::Span scope;
    extract::CppScope kind = extract::CppScope::file;
    TuPoint point;
    std::uint32_t statement = 0;
    std::string owner;
    std::string target;
    /// What it names is. An `#if` around it is for each lookup to weigh.
    bool uncertain = false;
};

/// What the #includes of a unit name that is not in the workspace.
struct AbsentHeaders {
    bool any = false;
    /// As written, but for the way up in front and the headers the system has.
    std::vector<std::string> specs;
};

/// A translation unit with what lookups in it share; one per root file and
/// Resolver::resolve() batch.
struct CppUnit {
    explicit CppUnit(Workspace& ws, FileId root) : tu(ws, root) {}

    TranslationUnit tu;
    /// Complete once read; while that runs, the ones so far.
    std::vector<CppDirective> directives;
    bool directives_read = false;
    /// Their rows: by the namespace each stands in, those in no block, and by the one
    /// what it nominates shows in for a lookup that comes by.
    StringMap<std::vector<std::uint32_t>> directives_in;
    StringMap<std::vector<std::uint32_t>> directives_showing;
    /// Parent namespace -> its inline children, by qualified name.
    StringMap<std::vector<std::string>> inlined;
    /// A file whose preprocessing cannot be read: nothing is certain.
    bool opaque = false;
    /// Empty until asked.
    std::optional<AbsentHeaders> absent;
};

class CppLookup {
public:
    /// The place a name is looked up from.
    struct Site {
        std::uint32_t offset = extract::kNone;
        std::uint32_t enclosing = extract::kNone;
    };

    explicit CppLookup(Lookup& lookup);

    /// A bare name. `call`: the reference row of an unqualified call, whose
    /// arguments' namespaces are searched too.
    CppFound unqualified(std::string_view name, extract::RefContext context, Site site,
                         std::uint32_t call = extract::kNone);

    /// `path::name`. `canonical`: set to the namespace `path` proved to name,
    /// when it did, whether or not it shows a `name`.
    CppFound qualified(std::string_view path, std::string_view name, extract::RefContext context,
                       Site site, std::string* canonical = nullptr);

    /// `cls` re-declares an inherited `name` (`using Base::f;`).
    bool member_using(SymRef cls, std::string_view name);

    /// The type name `name` is bound, at `offset`, to a declaration that is no
    /// definition row: a template parameter, a type alias.
    bool hides(std::string_view name, std::uint32_t offset, std::uint32_t enclosing) {
        const auto found = unqualified(name, extract::RefContext::type,
                                       {.offset = offset, .enclosing = enclosing});
        return found.hidden && found.targets.empty();
    }

    bool visible(FileId file, std::uint32_t offset, std::uint32_t from) const;
    /// `def` is in another branch of an `#if` than offset `at`.
    bool excluded(SymRef def, std::uint32_t at) const;
    bool excluded(FileId file, std::uint32_t offset, std::uint32_t at) const;
    /// An `#if` around `offset` that does not hold `at` too decides whether it is read.
    bool conditional(FileId file, std::uint32_t offset, std::uint32_t at) const;

    /// An alias in this unit gives a namespace the name.
    bool names_space(Sid name) const;

    /// `path` leads to `target` at `site`, and to nothing else.
    bool leads_to(std::string_view path, SymRef target, Site site);

    /// `std` means the standard library's namespace at `site`, not one of its own.
    bool standard(Site site) { return standard(from(site)); }

    const TranslationUnit& unit() const { return unit_->tu; }

    /// `found` as a resolver outcome; kind `none` when nothing was found.
    Outcome outcome(CppFound found, extract::RefContext context) const;

    // cpp_fixtures.cpp
    /// The fixture of `test`, whose members `this` has in its body; empty when it is not
    /// certain which class that is.
    std::optional<SymRef> fixture_class(std::uint32_t test);

    // cpp_macros.cpp
    CppMacros macros(Sid name, extract::RefContext context, Site site) const {
        return macros_at(name, context, from(site));
    }

    // c_scopes.cpp
    /// A bare name in C, or with `tag` the `node` of `struct node`; kind `none` when
    /// the unit does not show it.
    Outcome c_name(std::string_view name, extract::RefContext context, Site site, bool tag = false);
    /// The `node` of `struct node`; not in the unit, those the workspace has.
    Outcome c_tag(std::string_view name, Site site);
    /// `x->name` in C, by what the declaration of `x` says that it is, and those of the fields in
    /// `receiver`, `x` or `x.y->z`: `server.port` of a header's `extern struct server server;`.
    /// Kind `none` where they do not say.
    Outcome c_member(std::string_view receiver, std::string_view name, extract::RefContext context,
                     Site site);
    /// The function `name`, which the unit does not declare, may be a library's: a header that
    /// is not in the workspace may declare it, and none is called as a file here that has it.
    bool may_be_a_librarys(Sid name);
    /// What the headers here that an #include without a file may mean have of the name for
    /// their includers alone.
    std::vector<SymRef> in_absent_headers(Sid name);

private:
    /// A place in any file of the unit a path can be read from.
    struct From {
        FileId file = 0;
        std::uint32_t offset = 0;
        TuPoint point;
        /// Innermost namespace or class around it.
        std::string owner;
        int depth = 0;
    };

    /// A namespace (`type` empty) or a class.
    struct Scope {
        std::string space;
        std::vector<SymRef> type;
        /// `#LIB_BEGIN` for a namespace a macro opens: what is in it is filed as if in none,
        /// so of `space` only what stands behind that macro is meant (cpp_opened.cpp).
        std::optional<Sid> opener;

        friend bool operator==(const Scope&, const Scope&) = default;
    };

    struct Scopes {
        std::vector<Scope> found;
        bool uncertain = false;
        /// Every block of the namespace found is in an `#if`: without it the
        /// name may mean one further out.
        bool conditional = false;

        void add(Scope scope);
        void add(Scopes other);
        /// Two scopes a name may mean; one namespace, written out and by a macro, is not two.
        bool several() const;
    };

    /// A namespace to search.
    struct Nominated {
        std::string space;
        /// A directive on the way to it may name another, or not be read.
        bool unsure = false;
    };

    using Spaces = std::unordered_set<std::string>;

    // cpp_lookup.cpp
    static void merge(CppFound& into, CppFound from);

    const FileRecord& rec(FileId file) const;
    const AbsentHeaders& absent();
    /// The first name of `receiver`, which the member at `offset` of the looking file is read from,
    /// is no variable of a function: the facts have a read of it there.
    bool starts_outside(std::string_view receiver, std::uint32_t offset) const;
    /// The type `name` in C, or with `tag` the one of that tag, where the workspace has one alone
    /// and an #include names the header that it is in, but no directory is known to have it.
    Outcome of_absent_header(Sid name, bool tag);

    From from(Site site) const;
    bool standard(const From& at);
    /// The one out-of-line definition in the looking file of what `members`
    /// declare once.
    std::optional<SymRef> defined_here(std::span<const SymRef> members) const;
    void prefer_own(std::vector<SymRef>& targets) const;
    /// A function's definition in a file outside the unit is the same entity
    /// as the declaration found: which of the two a call means is not known.
    void add_definitions(CppFound& found) const;
    /// `a` and `b` declare one function; empty: their parameters do not say.
    std::optional<bool> same_function(SymRef a, SymRef b) const;
    /// `dependent`, for a bare name: gets what only a base `B<T>` has, `T` a parameter of
    /// a template around the class.
    CppFound class_level(SymRef cls, std::string_view name, extract::RefContext context,
                         const From& at, CppFound* dependent = nullptr);
    CppFound named_level(const std::string& owner, std::string_view name,
                         extract::RefContext context, const From& at, CppFound* dependent);
    CppFound namespace_level(const std::string& space, std::string_view name,
                             extract::RefContext context, const From& at);
    /// `space::name`: a member of `space`, or else of those its directives nominate.
    CppFound in_namespace(const std::string& space, std::string_view name,
                          extract::RefContext context, const From& at);
    /// `name` in each of `spaces` and what their directives nominate, `seen` excepted.
    /// `qualified`: not beyond one that has it.
    CppFound in_namespaces(std::vector<Nominated> spaces, Spaces seen, std::string_view name,
                           extract::RefContext context, const From& at, bool qualified);
    std::optional<SymRef> class_named(const std::string& qualified, const From& at) const;

    // cpp_declarations.cpp
    CppFound declared(const std::string& space, std::string_view name, extract::RefContext context,
                      const From& at);
    /// What `using a::f;` brings in. `bound`: scopes one read after it has bound the name of,
    /// which are not looked at again; gets this one's, when every build reads it.
    CppFound introduced(const CppName& entry, std::string_view name, extract::RefContext context,
                        const From& at, std::vector<Scope>* bound = nullptr);
    /// Enumerators named `name` that the `using enum` statements `in` accepts bring in.
    CppFound enumerators(Sid name, extract::RefContext context, const From& at,
                         const std::function<bool(const CppName&)>& in);
    Scopes resolve_path(std::string_view path, const From& at);
    Scopes first_segment(std::string_view name, const From& at);
    Scopes scope_in(const std::string& space, std::string_view name, const From& at,
                    bool through_directives);
    Scopes alias_target(const CppName& entry, const From& at);
    /// `name` in each of `spaces`, or else in those its directives nominate, `seen` excepted.
    Scopes member_scope(std::vector<Nominated> spaces, Spaces seen, std::string_view name,
                        const From& at);
    /// Whether the `using enum` statement `entry` (an unscoped enum is its own)
    /// names `type`, and if so whether for certain.
    std::optional<bool> names_enum(const CppName& entry, SymRef type, const From& at);
    std::optional<From> read_from(const CppName& entry, const From& at) const;
    extract::CppScope scope_kind(const CppName& entry) const;
    void add_target(CppFound& found, SymRef target, const From& at) const;

    // cpp_aliases.cpp
    /// The type an alias stands for, as written, and where it is.
    struct Spelled {
        std::string_view type;
        From at;
    };

    /// Empty when `alias` is none, or not told.
    std::optional<Spelled> spelled(SymRef alias, const From& at) const;
    /// The class or enum that an alias `type` stands for, itself when it is none; empty when
    /// that is not told. `name`: what is looked for in it.
    std::optional<SymRef> unaliased(SymRef type, std::string_view name, const From& at,
                                    bool& uncertain);
    /// `name` in it.
    CppFound in_type(SymRef type, std::string_view name, extract::RefContext context,
                     const From& at);

    // cpp_fixtures.cpp
    /// What the fixture of `test` (Defs::receiver) names where the test stands; none for most.
    Scopes fixture(std::uint32_t test);
    /// `name` in it: the body of `test` is a member function of a class derived from it.
    CppFound fixture_level(std::uint32_t test, std::string_view name, extract::RefContext context,
                           const From& at);

    // cpp_associated.cpp
    /// The namespaces the arguments of a call associate.
    struct Associated {
        std::vector<std::string> spaces;
        /// An argument's type, or a base of it, is not told.
        bool unknown = false;
        /// It is one of these files', or nobody knows whose.
        bool open = false;
        /// The (class, depth)s asked before.
        std::set<std::tuple<FileId, std::uint32_t, int>> asked;
        /// The aliases, and the templates with how many arguments they are given.
        std::set<std::tuple<FileId, std::uint32_t, std::uint32_t>> read;
    };

    /// Argument-dependent lookup of `name`, called by reference `call`.
    void associated(CppFound& found, std::uint32_t call, std::string_view name, const From& at);
    void associate(std::string_view type, const From& at, Associated& out);
    /// What the parameters of the template `cls` default to that `given` arguments leave out.
    void associate_defaults(SymRef cls, std::uint32_t given, const From& at, Associated& out);
    void associate_class(SymRef type, int depth, Associated& out);
    /// The functions `name` outside classes that take what the call passes, as far as `at` has
    /// read them. Empty when the name has too many definitions to look at.
    std::optional<std::vector<SymRef>> free_functions(std::string_view name, const From& at) const;

    // cpp_opened.cpp
    /// `name` in `scope`, a namespace or a class.
    CppFound in_scope(const Scope& scope, std::string_view name, extract::RefContext context,
                      const From& at);
    /// Of `scopes`, what stands behind `opener`.
    Scopes behind(Scopes scopes, Sid opener) const;
    bool behind(SymRef def, Sid opener) const;
    /// The macros whose namespaces are open at a place, the outermost first.
    std::vector<std::string_view> openers(FileId file, std::uint32_t at) const;
    /// Whether `def` and the place are in the same of them: `lib::view` behind `LIB_BEGIN` is
    /// filed as `view`, and is not the one of `int view::size() {` outside.
    bool together(SymRef def, const From& at) const;

    /// What another file says is asked of the unit's alone: whoever includes one is resolved
    /// again when it changes.
    bool in_unit(FileId file) const { return unit_->tu.first(file, 0).has_value(); }

    /// A `#define` of the macro `use` (`#X`) opens a namespace (`does`: `{`) or ends one (`}`).
    bool macro_does(std::string_view use, char does) const;

    // cpp_blocks.cpp
    /// A definition in a function's body, and where the scope it is seen in opens.
    struct Local {
        std::uint32_t opens;
        std::uint32_t def;
    };

    /// Those of the root file called `name` that `at` sees, whose scopes open in
    /// [begin, end), innermost first.
    std::vector<Local> local_definitions(Sid name, const From& at, std::uint32_t begin,
                                         std::uint32_t end) const;
    /// The variables among it, in the blocks that open from `begin` on.
    CppFound variable_level(Sid name, const From& at, std::uint32_t begin) const;
    CppFound block_level(std::string_view name, extract::RefContext context, const From& at,
                         std::uint32_t begin, std::uint32_t end);

    // cpp_directives.cpp
    const std::vector<CppDirective>& directives();
    /// What the directives in effect at `at` nominate that shows in `space`.
    std::vector<Nominated> shown_in(const std::string& space, const From& at);
    /// Calls `search` for each of `spaces`, once each, and where it says so for those the
    /// directives in it nominate, before the next: depth first. It may add to the doubt.
    void search_nominated(std::vector<Nominated> spaces, Spaces seen, const From& at,
                          const std::function<bool(Nominated&)>& search);
    bool applies(const CppDirective& directive, const From& at) const;
    /// It may name another namespace, or not be read at all.
    bool unsure(const CppDirective& directive, const From& at) const;

    // cpp_branches.cpp
    /// In an `#if` branch `at` is not in itself: read or not, no telling.
    /// `given`: conditions taken to hold.
    bool in_conditional(FileId file, std::uint32_t offset, const From& at,
                        std::span<const std::uint32_t> given = {}) const;
    /// In another branch of an `#if` than `at`: never read together.
    bool excluded(FileId file, std::uint32_t offset, const From& at) const;
    /// Read before `at`, unless an `#if` around it is false.
    bool shown(FileId file, std::uint32_t offset, const From& at) const;

    // cpp_macros.cpp
    CppMacros macros_at(Sid name, extract::RefContext context, const From& at) const;

    Lookup& lookup_;
    Workspace& ws_;
    FileId root_;
    std::shared_ptr<CppUnit> unit_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_LOOKUP_HPP
