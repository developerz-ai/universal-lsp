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
#include "cpp_paths.hpp"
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
    bool comma_uncertain(CppFound& candidates, CppFound& members, bool uncertain);
    bool cpp_undeducible_template(SymRef candidate);
    std::optional<std::string> comma_template_result(SymRef candidate, std::string_view left,
                                                     std::string_view right, std::uint8_t left_cv,
                                                     std::uint8_t right_cv);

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
    extract::VisibleBinding local_binding(std::string_view name, const From& at) const;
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
    bool possible_function_type(std::string_view text, const From& at);
    void associated_spaces(SymRef type, std::vector<std::string>& spaces, bool& unknown, int depth,
                           CppFound& friends, std::string_view name, const From& at);
    void associated_friends(CppFound& found, SymRef type, std::string_view name, const From& at);
    void template_defaults(SymRef symbol, std::size_t parameter, const From& at,
                           const std::function<void(std::string_view, const From&)>& visit) const;
    std::optional<std::string> comma_type(std::string_view expression, std::size_t comma,
                                          const From& at);
    std::optional<std::string> parameter_alias(std::string_view name, SymRef candidate,
                                               std::uint32_t offset, const From& at);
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

inline std::optional<std::string>
cpp_substitute_comma_result(std::string_view spelling, const std::vector<std::string_view>& names,
                            const std::vector<std::string>& deduced) {
    const auto open = spelling.find('<');
    if (open != spelling.npos && spelling.ends_with('>')) {
        std::string substituted;
        bool replaced = false;
        for (std::size_t i = 0; i < spelling.size();) {
            const auto c = static_cast<unsigned char>(spelling[i]);
            if (std::isalpha(c) || c == '_') {
                const auto start = i++;
                while (
                    i < spelling.size() &&
                    (std::isalnum(static_cast<unsigned char>(spelling[i])) || spelling[i] == '_'))
                    ++i;
                const auto token = spelling.substr(start, i - start);
                const auto parameter = std::ranges::find(names, token);
                if (parameter == names.end())
                    substituted += token;
                else {
                    auto before = start;
                    while (before > 0 &&
                           std::isspace(static_cast<unsigned char>(spelling[before - 1])))
                        --before;
                    auto after = i;
                    while (after < spelling.size() &&
                           std::isspace(static_cast<unsigned char>(spelling[after])))
                        ++after;
                    if ((before > 0 && spelling[before - 1] == ':') ||
                        (after < spelling.size() && spelling[after] == ':'))
                        return {};
                    const auto& actual =
                        deduced[static_cast<std::size_t>(parameter - names.begin())];
                    substituted += actual;
                    if (actual.ends_with('&') && after < spelling.size() &&
                        spelling[after] == '&') {
                        i = after + 1;
                        if (i < spelling.size() && spelling[i] == '&')
                            ++i;
                    }
                    replaced = true;
                }
            } else if (std::isspace(c) || c == ':' || c == '<' || c == '>' || c == ',' ||
                       c == '&') {
                substituted += spelling[i++];
            } else {
                return {};
            }
        }
        if (replaced)
            return substituted;
    }
    return {};
}

inline std::optional<std::string>
CppLookup::comma_template_result(SymRef candidate, std::string_view left, std::string_view right,
                                 std::uint8_t left_cv, std::uint8_t right_cv) {
    const auto& facts = rec(candidate.file).surface();
    const auto& cpp = *facts.cpp;
    const auto arity = std::ranges::lower_bound(cpp.arity.function, candidate.def);
    const auto head = std::ranges::lower_bound(cpp.template_definition, candidate.def);
    if (arity == cpp.arity.function.end() || *arity != candidate.def ||
        head == cpp.template_definition.end() || *head != candidate.def)
        return {};
    const auto a = static_cast<std::size_t>(arity - cpp.arity.function.begin());
    const auto row = static_cast<std::size_t>(head - cpp.template_definition.begin());
    const auto kinds = facts.str(cpp.template_kinds[row]);
    if (!(cpp.arity.shape[a] & extract::cpp_shape::simple_template) || cpp.arity.most[a] != 2 ||
        kinds.empty() || kinds.size() > 2 || kinds.find_first_not_of('t') != kinds.npos)
        return {};
    std::vector<std::string_view> names(kinds.size());
    for (std::size_t i = 0; i < cpp.template_parameter_owner.size(); ++i)
        if (cpp.template_parameter_owner[i] == row &&
            cpp.template_parameter_index[i] < names.size())
            names[cpp.template_parameter_index[i]] = facts.str(cpp.template_parameter_name[i]);
    if (std::ranges::any_of(names, [](auto name) { return name.empty(); }))
        return {};
    std::vector<std::string> deduced(names.size());
    std::size_t index = 0;
    for (std::size_t i = 0; i < cpp.parameter_owner.size(); ++i) {
        if (cpp.parameter_owner[i] != candidate.def)
            continue;
        if (index >= 2)
            return {};
        std::string parameter;
        for (char c : facts.str(cpp.parameter_type[i]))
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
                parameter += c;
        const bool rvalue = parameter.ends_with("&&");
        if (rvalue)
            parameter.resize(parameter.size() - 2);
        const bool reference = rvalue || parameter.ends_with('&');
        if (!rvalue && reference)
            parameter.pop_back();
        bool is_const = false;
        if (parameter.starts_with("const"))
            parameter.erase(0, 5), is_const = true;
        if (parameter.ends_with("const"))
            parameter.resize(parameter.size() - 5), is_const = true;
        bool is_volatile = false;
        if (parameter.starts_with("volatile"))
            parameter.erase(0, 8), is_volatile = true;
        if (parameter.ends_with("volatile"))
            parameter.resize(parameter.size() - 8), is_volatile = true;
        const auto argument = index++ == 0 ? left : right;
        const auto cv = index == 1 ? left_cv : right_cv;
        const auto name = std::ranges::find(names, parameter);
        if (cv & 4U)
            return {};
        if (name != names.end()) {
            if (rvalue && (is_const || is_volatile))
                return {};
            std::string actual;
            if (reference && (cv & 1U) && !is_const)
                actual += "const ";
            if (reference && (cv & 2U) && !is_volatile)
                actual += "volatile ";
            actual += argument;
            if (rvalue)
                actual += '&';
            auto& value = deduced[static_cast<std::size_t>(name - names.begin())];
            if (!value.empty() && value != actual)
                return {};
            value = std::move(actual);
        } else if (rvalue || (reference && (cv & 2U) && !is_volatile) ||
                   (reference && (cv & 1U) && !is_const) || parameter != argument) {
            return {};
        }
    }
    if (index != 2 || std::ranges::any_of(deduced, [](const auto& value) { return value.empty(); }))
        return {};
    const auto spelling = facts.str(facts.defs.type[candidate.def]);
    const auto result = std::ranges::find(names, spelling);
    if (result != names.end())
        return deduced[static_cast<std::size_t>(result - names.begin())];
    if (auto substituted = cpp_substitute_comma_result(spelling, names, deduced))
        return substituted;
    // Only reuse a concrete result whose identity is already established by an operand.
    if (spelling == left || spelling == right)
        return std::string(spelling);
    return {};
}

inline extract::VisibleBinding CppLookup::local_binding(std::string_view name,
                                                        const From& at) const {
    const auto& facts = rec(at.file).surface();
    std::uint32_t enclosing = extract::kNone;
    for (std::uint32_t i = 0; i < facts.defs.size(); ++i) {
        const auto range = facts.defs.range[i].bytes;
        if (range.begin <= at.offset && at.offset < range.end &&
            (enclosing == extract::kNone ||
             range.end - range.begin <
                 facts.defs.range[enclosing].bytes.end - facts.defs.range[enclosing].bytes.begin)) {
            enclosing = i;
        }
    }
    std::vector<std::uint32_t> rows;
    for (std::uint32_t i = 0; i < facts.bindings.size(); ++i) {
        const auto scope = facts.bindings.scope[i];
        if (scope != extract::kNone && scope < facts.defs.size() &&
            facts.defs.kind[scope] != extract::DefKind::module &&
            facts.defs.kind[scope] != extract::DefKind::class_ &&
            facts.defs.kind[scope] != extract::DefKind::interface &&
            facts.defs.kind[scope] != extract::DefKind::type &&
            facts.str(facts.bindings.name[i]) == name && i < facts.bindings.at.size() &&
            facts.bindings.at[i] < at.offset) {
            rows.push_back(i);
        }
    }
    return facts.binding_at(rows, enclosing, at.offset);
}

inline std::optional<std::string> CppLookup::parameter_alias(std::string_view name,
                                                             SymRef candidate, std::uint32_t offset,
                                                             const From& at) {
    const auto& facts = rec(candidate.file).surface();
    From site{.file = candidate.file,
              .offset = offset,
              .point = unit_->tu.last_in(candidate.file, offset, at.point),
              .owner =
                  std::string(cpp_parent(facts.str(facts.defs.qualified_name[candidate.def])))};
    std::string current(name);
    std::vector<SymRef> seen;
    for (int depth = 0; depth < 16; ++depth) {
        const auto found = resolve_path(current, site);
        if (found.uncertain || found.found.size() != 1 || found.found[0].type.size() != 1)
            return {};
        const auto symbol = found.found[0].type[0];
        if (std::ranges::find(seen, symbol) != seen.end())
            return {};
        seen.push_back(symbol);
        const auto& source = rec(symbol.file).surface();
        bool alias = false;
        for (std::size_t i = 0; i < source.cpp->member_alias_owner.size(); ++i) {
            if (source.cpp->member_alias_owner[i] != symbol.def ||
                source.str(source.cpp->member_alias_name[i]) !=
                    source.str(source.defs.name[symbol.def]))
                continue;
            current = source.str(source.cpp->member_alias_target[i]);
            const auto start = source.defs.range[symbol.def].bytes.begin;
            site = {.file = symbol.file,
                    .offset = start,
                    .point = unit_->tu.last_in(symbol.file, start, site.point),
                    .owner = std::string(
                        cpp_parent(source.str(source.defs.qualified_name[symbol.def])))};
            alias = true;
            break;
        }
        if (!alias)
            return std::string(source.str(source.defs.qualified_name[symbol.def]));
    }
    return {};
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_LOOKUP_HPP
