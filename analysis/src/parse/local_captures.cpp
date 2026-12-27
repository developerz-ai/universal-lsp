#include "local_captures.hpp"

#include "analysis/parse/format_names.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <limits>
#include <tuple>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

using Region = LocalCaptures::Region;
using Use = LocalCaptures::Use;

// `reference` and what follows it says where names are used, the rest what they are.
enum class Role : std::uint8_t {
    none,
    scope,
    scope_function,
    scope_member,
    scope_whole,
    scope_class,
    scope_closed,
    scope_from,
    scope_to,
    leak,
    definition,
    initializer,
    assigned,
    definition_outside,
    free,
    after,
    after_same,
    declared,
    hoisted,
    outside,
    pattern,
    pinned,
    outer,
    file,
    reference,
    write,
    interpolated,
    interpolated_unsure,
    member,
    label,
    unsure,
    field,
    field_in,
    fields,
    fields_of,
    fields_type,
    fields_key,
    type,
    type_reference,
    type_scope,
    type_scope_from,
    type_scope_to,
};

constexpr std::array<std::pair<std::string_view, Role>, 41> kRoles{{
    {"local.scope", Role::scope},
    {"local.scope.function", Role::scope_function},
    {"local.scope.member", Role::scope_member},
    {"local.scope.whole", Role::scope_whole},
    {"local.scope.class", Role::scope_class},
    {"local.scope.closed", Role::scope_closed},
    {"local.scope.from", Role::scope_from},
    {"local.scope.to", Role::scope_to},
    {"local.leak", Role::leak},
    {"local.definition", Role::definition},
    {"local.definition.initializer", Role::initializer},
    {"local.definition.assigned", Role::assigned},
    {"local.definition.outside", Role::definition_outside},
    {"local.free", Role::free},
    {"local.after", Role::after},
    {"local.after.same", Role::after_same},
    {"local.declared", Role::declared},
    {"local.hoisted", Role::hoisted},
    {"local.outside", Role::outside},
    {"local.pattern", Role::pattern},
    {"local.pinned", Role::pinned},
    {"local.outer", Role::outer},
    {"local.file", Role::file},
    {"local.reference", Role::reference},
    {"local.reference.write", Role::write},
    {"local.interpolated", Role::interpolated},
    {"local.interpolated.unsure", Role::interpolated_unsure},
    {"local.member", Role::member},
    {"local.label", Role::label},
    {"local.unsure", Role::unsure},
    {"local.field", Role::field},
    {"local.field.in", Role::field_in},
    {"local.fields", Role::fields},
    {"local.fields.of", Role::fields_of},
    {"local.fields.type", Role::fields_type},
    {"local.fields.key", Role::fields_key},
    {"local.type", Role::type},
    {"local.type.reference", Role::type_reference},
    {"local.type.scope", Role::type_scope},
    {"local.type.scope.from", Role::type_scope_from},
    {"local.type.scope.to", Role::type_scope_to},
}};

Role role_of(std::string_view capture) {
    const auto found =
        std::ranges::find(kRoles, capture, &std::pair<std::string_view, Role>::first);
    return found == kRoles.end() ? Role::none : found->second;
}

bool contains(const Region& r, std::uint32_t at) {
    return r.begin <= at && at < r.end;
}

/// The names the format string `text` reads.
void interpolated(std::string_view text, std::uint32_t at, std::vector<Use>& out) {
    for (const auto& read : format_names(text)) {
        out.push_back({.name = read.name, .position = at + read.begin});
    }
}

/// One entry for each position, what its captures said of it put together.
void merge(std::vector<Use>& uses) {
    std::ranges::stable_sort(uses, {}, &Use::position);
    std::size_t kept = 0;
    for (std::size_t i = 1; i < uses.size(); ++i) {
        auto& last = uses[kept];
        const auto& u = uses[i];
        if (u.position != last.position) {
            uses[++kept] = u;
            continue;
        }
        last.name = u.name.size() < last.name.size() ? u.name : last.name; // `x` of `x.y`
        last.write = last.write || u.write;
        last.definition = last.definition || u.definition;
        last.traits.member = last.traits.member || u.traits.member;
        last.traits.labelled = last.traits.labelled || u.traits.labelled;
        last.traits.from_outer = last.traits.from_outer || u.traits.from_outer;
        last.traits.rename = u.traits.rename.empty() ? last.traits.rename : u.traits.rename;
    }
    uses.resize(uses.empty() ? 0 : kept + 1);
}

void merge(std::vector<LocalsIndex::Definition>& definitions) {
    std::ranges::stable_sort(definitions, {}, &LocalsIndex::Definition::position);
    std::size_t kept = 0;
    for (std::size_t i = 1; i < definitions.size(); ++i) {
        auto& last = definitions[kept];
        const auto& d = definitions[i];
        if (d.position != last.position) {
            definitions[++kept] = d;
            continue;
        }
        last.from = std::max(last.from, d.from);
        last.fresh = last.fresh || d.fresh;
        last.initializer = last.initializer && d.initializer;
        last.assigned = last.assigned && d.assigned;
        last.outside = last.outside || d.outside;
        last.member_of = last.member_of.empty() ? d.member_of : last.member_of;
    }
    definitions.resize(definitions.empty() ? 0 : kept + 1);
}

/// What the captures of one match say together.
struct Whole {
    std::uint32_t from = 0;
    std::uint32_t after = 0;
    std::uint32_t leak = 0;
    bool fresh = false;
    bool declares = false;                             // it names what `@local.after` is about
    std::uint32_t pattern = PatternFields::kNoPattern; // where the pattern of a field starts
    std::string_view member_of;
    LocalCaptures::Traits traits;
};

class Collector {
public:
    Collector(const CompiledQuery& query, TSNode root, std::string_view source, LocalUses uses)
        : query_(query), root_(root), source_(source),
          // What a pattern binds is told by the uses in it.
          uses_(uses == LocalUses::collected || query.capture_id("local.pattern") != kNoCapture) {
        roles_.reserve(query.capture_count());
        for (std::uint32_t id = 0; id < query.capture_count(); ++id) {
            roles_.push_back(role_of(query.capture_name(id)));
        }
    }

    void add(const Match& match) {
        Whole whole;
        whole.traits = {.member = query_.property(match.pattern, "local.member").has_value(),
                        .labelled = query_.property(match.pattern, "local.labelled").has_value(),
                        .from_outer =
                            query_.property(match.pattern, "local.from_outer").has_value(),
                        .rename = query_.property(match.pattern, "local.rename").value_or("")};
        whole.member_of = query_.property(match.pattern, "local.member_of").value_or("");
        for (const auto& c : match.captures) {
            const Role role = roles_[c.id];
            if (role == Role::scope_from || role == Role::type_scope_from) {
                whole.from = ts_node_start_byte(c.node);
            } else if (role == Role::after || role == Role::after_same) {
                whole.after = ts_node_end_byte(c.node);
                whole.fresh = role == Role::after;
            } else if (role == Role::leak) {
                whole.leak = ts_node_end_byte(c.node);
            } else if (role == Role::field_in || role == Role::fields) {
                whole.pattern = ts_node_start_byte(c.node);
            } else if (role == Role::declared || role == Role::definition ||
                       role == Role::definition_outside) {
                whole.declares = true;
            }
        }
        for (const auto& c : match.captures) {
            add(roles_[c.id], c.node, whole);
        }
    }

    LocalCaptures take() {
        std::ranges::sort(free_);
        const auto freed = [&](std::uint32_t at) { return std::ranges::binary_search(free_, at); };
        std::erase_if(out_.definitions, [&](const auto& d) { return freed(d.position); });
        std::erase_if(out_.uses, [&](const Use& u) { return u.definition && freed(u.position); });
        merge(out_.uses);
        merge(out_.labels);
        merge(out_.unsure);
        merge(out_.type_names);
        merge(out_.type_uses);
        out_.fields.sort();
        // A definition may stand where its name is also another's (Swift's `if let x {`), or
        // where the name is a member's in general (Kotlin's `fun g()`, written in a function).
        std::ranges::sort(members_);
        const auto named = [&](const Use& u) {
            return !u.definition &&
                   (std::ranges::binary_search(members_, u.position) ||
                    std::ranges::binary_search(out_.labels, u.position, {}, &Use::position) ||
                    std::ranges::binary_search(out_.unsure, u.position, {}, &Use::position));
        };
        // An interpolated string that is known to be one is not unsure as well.
        std::ranges::sort(sure_);
        std::erase_if(out_.unsure,
                      [&](const Use& u) { return std::ranges::binary_search(sure_, u.position); });
        std::erase_if(out_.uses, named);
        std::erase_if(out_.type_uses, named);
        bind_patterns();
        merge(out_.definitions);
        const auto by_region = [](const Region& r) { return std::tuple(r.begin, ~r.end); };
        std::ranges::sort(out_.hoisted, {}, by_region);
        std::ranges::sort(out_.afters, {}, [&](const auto& a) { return by_region(a.region); });
        return std::move(out_);
    }

private:
    void add(Role role, TSNode node, const Whole& match) {
        const auto begin = ts_node_start_byte(node);
        const auto end = ts_node_end_byte(node);
        const auto scope = [&](bool LocalsIndex::Scope::*flag) {
            LocalsIndex::Scope s{.begin = begin, .end = end, .file_scope = ts_node_eq(node, root_)};
            if (flag != nullptr) {
                s.*flag = true;
            }
            out_.scopes.push_back(s);
        };
        const auto text = [&] { return node_text(node, source_); };
        const auto define = [&] {
            out_.definitions.push_back({.name = text(),
                                        .position = begin,
                                        .from = std::max(begin, match.after),
                                        .fresh = match.fresh,
                                        .initializer = role == Role::initializer,
                                        .assigned = role == Role::assigned,
                                        .outside = role == Role::definition_outside,
                                        .member_of = match.member_of});
            if (uses_) {
                out_.uses.push_back({text(), begin, true, true, match.traits});
            }
        };
        if (!uses_ && role >= Role::reference) {
            return;
        }
        switch (role) {
        case Role::none:
        case Role::scope_from:
        case Role::leak:
            return;
        case Role::scope:
            return scope(nullptr);
        case Role::scope_function:
            return scope(&LocalsIndex::Scope::function);
        case Role::scope_member:
            return scope(&LocalsIndex::Scope::member);
        case Role::scope_whole:
            return scope(&LocalsIndex::Scope::whole);
        case Role::scope_class: // what is hoisted in it is its own, as a function's is
            scope(&LocalsIndex::Scope::function);
            return scope(&LocalsIndex::Scope::own);
        case Role::scope_closed:
            return scope(&LocalsIndex::Scope::closed);
        case Role::scope_to:
            out_.scopes.push_back({.begin = match.from, .end = end});
            if (match.leak != 0) {
                out_.leaks.push_back({{match.from, end}, match.leak});
            }
            return;
        case Role::definition:
        case Role::initializer:
        case Role::assigned:
        case Role::definition_outside:
            return define();
        case Role::free:
            free_.push_back(begin);
            return;
        case Role::after:
        case Role::after_same:
            if (!match.declares) {
                out_.afters.push_back({{begin, end}, end, match.fresh});
            }
            return;
        case Role::declared:
            out_.afters.push_back({{begin, end}, match.after, match.fresh});
            return;
        case Role::hoisted:
            out_.hoisted.push_back({begin, end});
            return;
        case Role::outside:
            out_.outsides.push_back({begin, end});
            return;
        case Role::pattern:
            patterns_.push_back({begin, end});
            return;
        case Role::pinned:
            pinned_.push_back({begin, end});
            return;
        case Role::outer:
        case Role::file:
            out_.links.push_back({text(), begin, role == Role::file});
            return;
        case Role::reference:
        case Role::write:
            out_.uses.push_back({text(), begin, role == Role::write, false, match.traits});
            return;
        case Role::interpolated: {
            const auto before = out_.uses.size();
            interpolated(text(), begin, out_.uses);
            for (auto i = before; i < out_.uses.size(); ++i) {
                sure_.push_back(out_.uses[i].position);
            }
            return;
        }
        case Role::interpolated_unsure:
            return interpolated(text(), begin, out_.unsure);
        case Role::member:
            members_.push_back(begin);
            return;
        case Role::label:
            out_.labels.push_back({.name = text(), .position = begin});
            return;
        case Role::unsure:
            out_.unsure.push_back({.name = text(), .position = begin});
            return;
        case Role::field:
            return out_.fields.add_field(text(), begin, match.pattern);
        case Role::fields_of:
            return out_.fields.add_source(match.pattern, FieldPath::From::value, begin, end);
        case Role::fields_type:
            return out_.fields.add_source(match.pattern, FieldPath::From::type, begin, end);
        case Role::fields_key:
            return out_.fields.add_nested(match.pattern, begin);
        case Role::type:
            out_.type_names.push_back({.name = text(), .position = begin, .from = begin});
            out_.type_uses.push_back({text(), begin, true, true, match.traits});
            return;
        case Role::type_reference:
            out_.type_uses.push_back({text(), begin, false, false, match.traits});
            return;
        case Role::type_scope: // `<A extends B, B>`
            out_.type_scopes.push_back({.begin = begin, .end = end, .whole = true});
            return;
        case Role::type_scope_to:
            out_.type_scopes.push_back({.begin = match.from, .end = end, .whole = true});
            return;
        case Role::type_scope_from:
        case Role::field_in:
        case Role::fields:
            return;
        }
    }

    /// Every use in a `@local.pattern` is a definition, but for what is `@local.pinned`,
    /// and one bound with the pattern around it when there are several (Elixir's
    /// `def f(%{} = options)`: the parameter is seen where the others are).
    void bind_patterns() {
        if (patterns_.empty()) {
            return;
        }
        const auto outermost = [](std::vector<Region>& regions) {
            std::ranges::sort(regions, {},
                              [](const Region& r) { return std::tuple(r.begin, ~r.end); });
            std::size_t kept = 0;
            for (std::size_t i = 1; i < regions.size(); ++i) {
                if (regions[i].begin >= regions[kept].end) {
                    regions[++kept] = regions[i];
                }
            }
            regions.resize(regions.empty() ? 0 : kept + 1);
        };
        const auto around = [](const std::vector<Region>& regions, std::uint32_t at) {
            const auto next = std::ranges::upper_bound(regions, at, {}, &Region::begin);
            return next != regions.begin() && contains(*std::prev(next), at) ? &*std::prev(next)
                                                                             : nullptr;
        };
        outermost(patterns_);
        outermost(pinned_);
        for (auto& u : out_.uses) {
            if (!u.definition && u.name != "_" && around(patterns_, u.position) != nullptr &&
                around(pinned_, u.position) == nullptr) {
                u.definition = u.write = true;
                out_.definitions.push_back(
                    {.name = u.name, .position = u.position, .from = u.position});
            }
        }
        std::erase_if(out_.afters, [&](const LocalCaptures::After& a) {
            const auto* pattern = around(patterns_, a.region.begin);
            return pattern != nullptr && a.region.end <= pattern->end;
        });
    }

    const CompiledQuery& query_;
    TSNode root_;
    std::string_view source_;
    bool uses_;
    std::vector<Role> roles_;
    std::vector<Region> patterns_;
    std::vector<Region> pinned_;
    std::vector<std::uint32_t> members_;
    std::vector<std::uint32_t> free_;
    std::vector<std::uint32_t> sure_; // names in an interpolated string
    LocalCaptures out_;
};

} // namespace

std::span<const std::string_view> editor_captures() {
    static constexpr std::array<std::string_view, 18> names{"local.reference",
                                                            "local.reference.write",
                                                            "local.member",
                                                            "local.label",
                                                            "local.unsure",
                                                            "local.interpolated",
                                                            "local.interpolated.unsure",
                                                            "local.field",
                                                            "local.field.in",
                                                            "local.fields",
                                                            "local.fields.of",
                                                            "local.fields.type",
                                                            "local.fields.key",
                                                            "local.type",
                                                            "local.type.reference",
                                                            "local.type.scope",
                                                            "local.type.scope.from",
                                                            "local.type.scope.to"};
    return names;
}

void check_locals_captures(const CompiledQuery& query, std::string_view what) {
    for (std::uint32_t id = 0; id < query.capture_count(); ++id) {
        const auto name = query.capture_name(id);
        if (name.starts_with("local.") && role_of(name) == Role::none) {
            throw core::ConfigError(std::string(what),
                                    "`@" + std::string(name) + "` is no capture of a locals query",
                                    "use one that docs/plugins/authoring.md lists under "
                                    "\"`locals` captures\"");
        }
    }
}

LocalCaptures collect_locals(const CompiledQuery& query, TSNode root, std::string_view source,
                             const RunOptions& options, LocalUses uses, RunResult& result) {
    Collector collector(query, root, source, uses);
    RunOptions run = options;
    run.locals = nullptr;
    result = run_query(query, root, source, run, [&](const Match& match) { collector.add(match); });
    return collector.take();
}

} // namespace ulsp::analysis::parse
