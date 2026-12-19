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
#include <span>
#include <string>
#include <string_view>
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

/// A translation unit with what lookups in it share; one per root file and
/// Resolver::resolve() batch.
struct CppUnit {
    explicit CppUnit(const Workspace& ws, FileId root) : tu(ws, root) {}

    TranslationUnit tu;
    /// Complete once read; while that runs, the ones so far.
    std::vector<CppDirective> directives;
    bool directives_read = false;
    /// Parent namespace -> its inline children, by qualified name.
    StringMap<std::vector<std::string>> inlined;
    /// A file whose preprocessing cannot be read: nothing is certain.
    bool opaque = false;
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

    /// `std` means the standard library's namespace at `site`, not one of its own.
    bool standard(Site site) { return standard(from(site)); }

    const TranslationUnit& unit() const { return unit_->tu; }

    /// `found` as a resolver outcome; kind `none` when nothing was found.
    Outcome outcome(CppFound found, extract::RefContext context) const;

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
    };

    // cpp_lookup.cpp
    static void merge(CppFound& into, CppFound from);

    const FileRecord& rec(FileId file) const;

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
    CppFound class_level(SymRef cls, std::string_view name, extract::RefContext context,
                         const From& at);
    CppFound named_level(const std::string& owner, std::string_view name,
                         extract::RefContext context, const From& at);
    CppFound namespace_level(const std::string& space, std::string_view name,
                             extract::RefContext context, const From& at);
    CppFound in_namespace(const std::string& space, std::string_view name,
                          extract::RefContext context, const From& at, bool qualified,
                          std::vector<std::string>& seen);
    void associated(CppFound& found, std::uint32_t call, std::string_view name, const From& at);
    void associated_spaces(SymRef type, std::vector<std::string>& spaces, bool& unknown, int depth);
    std::optional<SymRef> class_named(const std::string& qualified, const From& at) const;

    // cpp_declarations.cpp
    CppFound declared(const std::string& space, std::string_view name, extract::RefContext context,
                      const From& at);
    CppFound introduced(const CppName& entry, std::string_view name, extract::RefContext context,
                        const From& at);
    /// Enumerators named `name` that the `using enum` statements `in` accepts bring in.
    CppFound enumerators(Sid name, extract::RefContext context, const From& at,
                         const std::function<bool(const CppName&)>& in);
    CppFound block_level(std::string_view name, extract::RefContext context, const From& at,
                         std::uint32_t begin, std::uint32_t end);
    Scopes resolve_path(std::string_view path, const From& at);
    Scopes first_segment(std::string_view name, const From& at);
    Scopes scope_in(const std::string& space, std::string_view name, const From& at,
                    bool through_directives);
    Scopes alias_target(const CppName& entry, const From& at);
    /// `name` in the namespace `space`, or else in those its directives nominate.
    Scopes member_scope(const std::string& space, std::string_view name, const From& at,
                        std::vector<std::string>& seen);
    /// Whether the `using enum` statement `entry` (an unscoped enum is its own)
    /// names `type`, and if so whether for certain.
    std::optional<bool> names_enum(const CppName& entry, SymRef type, const From& at);
    std::optional<From> read_from(const CppName& entry, const From& at) const;
    extract::CppScope scope_kind(const CppName& entry) const;
    void add_target(CppFound& found, SymRef target, const From& at) const;

    // cpp_directives.cpp
    const std::vector<CppDirective>& directives();
    bool applies(const CppDirective& directive, const From& at) const;
    /// It may name another namespace, or not be read at all.
    bool unsure(const CppDirective& directive, const From& at) const;

    // cpp_branches.cpp
    /// In an `#if` branch `at` is not in itself: read or not, no telling.
    bool in_conditional(FileId file, std::uint32_t offset, const From& at) const;
    /// In another branch of an `#if` than `at`: never read together.
    bool excluded(FileId file, std::uint32_t offset, const From& at) const;
    /// Read before `at`, unless an `#if` around it is false.
    bool shown(FileId file, std::uint32_t offset, const From& at) const;
    bool macro_before(Sid name, TuPoint limit) const;

    Lookup& lookup_;
    Workspace& ws_;
    FileId root_;
    std::shared_ptr<CppUnit> unit_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_LOOKUP_HPP
