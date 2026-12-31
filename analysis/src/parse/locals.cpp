#include "analysis/parse/locals.hpp"

#include "local_captures.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <ranges>
#include <tuple>
#include <utility>

namespace ulsp::analysis::parse {

namespace {

using Scope = LocalsIndex::Scope;
using Definition = LocalsIndex::Definition;

/// Parent links for `scopes`, ancestors ordered before descendants, so lookups
/// can skip entire sibling scopes: AST ranges are disjoint or nested. One range
/// captured twice is one scope.
void nest(std::vector<Scope>& scopes) {
    std::ranges::sort(scopes, [](const Scope& a, const Scope& b) {
        return std::tuple{a.begin, ~a.end, !a.file_scope} <
               std::tuple{b.begin, ~b.end, !b.file_scope};
    });
    std::size_t kept = 0;
    for (std::size_t i = 1; i < scopes.size(); ++i) {
        auto& last = scopes[kept];
        const auto& s = scopes[i];
        if (s.begin == last.begin && s.end == last.end && s.file_scope == last.file_scope) {
            last.function = last.function || s.function;
            last.member = last.member || s.member;
            last.whole = last.whole || s.whole;
            last.own = last.own || s.own;
            last.closed = last.closed || s.closed;
        } else {
            scopes[++kept] = s;
        }
    }
    scopes.resize(kept + 1);
    std::uint32_t enclosing = 0;
    for (std::uint32_t i = 1; i < scopes.size(); ++i) {
        while (enclosing != 0 && scopes[enclosing].end <= scopes[i].begin) {
            enclosing = scopes[enclosing].parent;
        }
        scopes[i].parent = enclosing;
        enclosing = i;
    }
}

/// The regions around each of a file's definitions, asked in their order:
/// `regions` sorted as they start, from the outside in.
template <class R, class RegionOf>
class Around {
public:
    Around(const std::vector<R>& regions, RegionOf region) : regions_(regions), region_(region) {}

    /// The innermost region around `at`, or null.
    const R* innermost(std::uint32_t at) {
        const auto leave = [&](std::uint32_t begin) {
            while (!open_.empty() && region_(*open_.back()).end <= begin) {
                open_.pop_back();
            }
        };
        for (; next_ < regions_.size() && region_(regions_[next_]).begin <= at; ++next_) {
            leave(region_(regions_[next_]).begin);
            open_.push_back(&regions_[next_]);
        }
        leave(at);
        return open_.empty() ? nullptr : open_.back();
    }

private:
    const std::vector<R>& regions_;
    RegionOf region_;
    std::vector<const R*> open_;
    std::size_t next_ = 0;
};

} // namespace

LocalsIndex LocalsIndex::build(const CompiledQuery& locals_query, TSNode root,
                               std::string_view source, const RunOptions& options,
                               RunResult& result) {
    auto captures =
        collect_locals(locals_query, root, source, options, LocalUses::left_out, result);
    if (result.cancelled) {
        captures = {}; // nobody reads it: do not index what was found so far
    }
    return LocalsIndex(captures);
}

LocalsIndex::LocalsIndex(LocalCaptures& captures)
    : scopes_(std::move(captures.scopes)), definitions_(std::move(captures.definitions)) {
    // Scope 0 is the whole text: a definition outside every scope is file-local.
    scopes_.push_back(
        {.begin = 0, .end = std::numeric_limits<std::uint32_t>::max(), .file_scope = true});
    nest(scopes_);
    for (const auto& r : captures.outsides) {
        outsides_.push_back({scope_around(r.begin, r.end), r.begin, r.end});
    }
    std::ranges::sort(outsides_, {}, [](const Outside& o) { return std::tie(o.scope, o.begin); });
    for (const auto& n : captures.links) {
        // `global count` outside every function: the file's own name, which is no other's.
        if (const auto scope = scope_at(n.position); !scopes_[scope].file_scope) {
            links_.push_back({scope, n.name, n.file});
        }
    }
    std::ranges::sort(links_, {}, [](const Link& l) { return std::tie(l.scope, l.name); });
    place(captures);
    leak(captures);
    sort_definitions();
    drop_assignments();
}

/// Gives each definition its scope and the first offset that sees it: a sweep
/// over definitions and scopes together. What a `@local.hoisted` region binds is
/// the function scope's around it, and every offset there sees it — not what a
/// scope inside the region binds: `var f = (x) => x` hoists `f` alone. So with
/// `@local.after`.
void LocalsIndex::place(const LocalCaptures& captures) {
    using Region = LocalCaptures::Region;
    Around hoisted(captures.hoisted, [](const Region& r) { return r; });
    Around after(captures.afters, [](const LocalCaptures::After& a) { return a.region; });
    std::uint32_t enclosing = 0;
    std::uint32_t next = 1;
    for (auto& d : definitions_) {
        while (next < scopes_.size() && scopes_[next].begin <= d.position) {
            enclosing = next++;
        }
        while (enclosing != 0 && scopes_[enclosing].end <= d.position) {
            enclosing = scopes_[enclosing].parent;
        }
        d.scope = enclosing;
        if (d.outside && enclosing != 0) {
            scopes_[enclosing].name = d.position;
            d.scope = scopes_[enclosing].parent;
        }
        if (const auto* a = after.innermost(d.position);
            a != nullptr && scope_at(a->region.begin) == enclosing) {
            d.from = std::max(d.from, a->from);
            d.fresh = a->fresh;
        }
        const auto* moved = hoisted.innermost(d.position);
        if (moved == nullptr || scope_at(moved->begin) != enclosing) {
            continue;
        }
        while (d.scope != 0 && !scopes_[d.scope].function) {
            d.scope = scopes_[d.scope].parent;
        }
        d.from = 0;
        // `function f(a) { var a = 1; }` binds one `a`: the body's scope ends with the
        // function's, which has the parameters.
        const auto around = scopes_[d.scope].parent;
        if (d.scope != 0 && scopes_[around].end == scopes_[d.scope].end) {
            const auto parameters =
                std::ranges::subrange(std::ranges::lower_bound(definitions_, scopes_[around].begin,
                                                               {}, &Definition::position),
                                      std::ranges::lower_bound(definitions_, scopes_[d.scope].begin,
                                                               {}, &Definition::position));
            if (std::ranges::any_of(parameters, [&](const Definition& p) {
                    return p.scope == around && p.name == d.name;
                })) {
                d.scope = around;
            }
        }
    }
}

/// `guard let x = y else { }`: `x` is the guard's own up to its end, and then
/// the scope's around it. Definitions still by position.
void LocalsIndex::leak(const LocalCaptures& captures) {
    std::vector<Definition> leaked;
    for (const auto& l : captures.leaks) {
        const auto scope = scope_at(l.region.begin);
        auto d = std::ranges::lower_bound(definitions_, l.region.begin, {}, &Definition::position);
        for (; d != definitions_.end() && d->position < l.region.end; ++d) {
            if (d->scope == scope && scope != 0) {
                leaked.push_back(*d);
                leaked.back().scope = scopes_[scope].parent;
                leaked.back().from = l.from;
            }
        }
    }
    definitions_.insert(definitions_.end(), leaked.begin(), leaked.end());
}

void LocalsIndex::sort_definitions() {
    std::ranges::sort(definitions_, [](const Definition& a, const Definition& b) {
        return std::tie(a.scope, a.name, a.from, a.position) <
               std::tie(b.scope, b.name, b.from, b.position);
    });
}

void LocalsIndex::drop_assignments() {
    const auto has_outer = [&](const Definition& d) {
        const auto& scope = scopes_[d.scope];
        return d.assigned && d.scope != 0 && !scope.closed &&
               !search(scope.parent, d.name, d.position, true).another;
    };
    if (std::ranges::none_of(definitions_, &Definition::assigned)) {
        return;
    }
    // Judged against all of them: an outer assignment that goes is there because
    // of one further out, which this one sees too.
    std::vector<Definition> kept;
    std::ranges::remove_copy_if(definitions_, std::back_inserter(kept), has_outer);
    definitions_ = std::move(kept);
}

std::uint32_t LocalsIndex::scope_at(std::uint32_t position) const {
    const auto next = std::ranges::upper_bound(scopes_, position, {}, &Scope::begin);
    auto scope = static_cast<std::uint32_t>(std::prev(next) - scopes_.begin());
    while (scope != 0 && scopes_[scope].end <= position) {
        scope = scopes_[scope].parent;
    }
    return scope;
}

std::uint32_t LocalsIndex::scope_around(std::uint32_t begin, std::uint32_t end) const {
    auto scope = scope_at(begin);
    while (scope != 0 && scopes_[scope].begin >= begin && scopes_[scope].end <= end) {
        scope = scopes_[scope].parent;
    }
    return scope;
}

std::uint32_t LocalsIndex::scope_around(TSNode node) const {
    return scope_around(ts_node_start_byte(node), ts_node_end_byte(node));
}

std::span<const LocalsIndex::Definition> LocalsIndex::named(std::uint32_t scope,
                                                            std::string_view name) const {
    const auto same =
        std::ranges::equal_range(definitions_, std::pair{scope, name}, {},
                                 [](const Definition& d) { return std::pair{d.scope, d.name}; });
    return {same.begin(), same.end()};
}

const LocalsIndex::Link* LocalsIndex::link(std::uint32_t scope, std::string_view name) const {
    const auto key = [](const Link& l) { return std::pair{l.scope, l.name}; };
    const auto found = std::ranges::lower_bound(links_, std::pair{scope, name}, {}, key);
    return found != links_.end() && key(*found) == std::pair{scope, name} ? &*found : nullptr;
}

bool LocalsIndex::outside(std::uint32_t scope, std::uint32_t at) const {
    return at == scopes_[scope].name ||
           std::ranges::any_of(std::ranges::equal_range(outsides_, scope, {}, &Outside::scope),
                               [at](const Outside& o) { return o.begin <= at && at < o.end; });
}

const LocalsIndex::Definition* LocalsIndex::visible(std::uint32_t scope, std::string_view name,
                                                    std::uint32_t at, bool from_member) const {
    const auto same = named(scope, name);
    const auto seen = [&](const Definition& d) {
        return (!from_member || !d.initializer) && (d.member_of.empty() || d.position == at);
    };
    const auto ahead = std::ranges::upper_bound(same, at, {}, &Definition::from);
    // Its own name is the local already: the `x` of `local x = x()`, seen from the
    // end of a statement which binds a name a few times at most.
    constexpr std::ptrdiff_t kNested = 8;
    for (auto d = ahead; d != same.end() && d - ahead < kNested; ++d) {
        if (d->position == at && seen(*d)) {
            return &*d;
        }
    }
    for (auto d = ahead; d != same.begin();) {
        if (--d; seen(*d)) {
            return &*d;
        }
    }
    if (!scopes_[scope].whole) {
        return nullptr;
    }
    const auto later = std::find_if(ahead, same.end(), seen);
    return later == same.end() ? nullptr : &*later;
}

const LocalsIndex::Definition* LocalsIndex::in_file(std::string_view name, std::uint32_t at) const {
    for (std::uint32_t s = 0; s < scopes_.size() && scopes_[s].file_scope; ++s) {
        if (const auto* found = visible(s, name, at, false)) {
            return found;
        }
        if (const auto same = named(s, name); !same.empty()) {
            return &same.front(); // what runs later sees all of the file
        }
    }
    return nullptr;
}

LocalsIndex::Found LocalsIndex::search(std::uint32_t scope, std::string_view name, std::uint32_t at,
                                       bool inner) const {
    const Definition* own = nullptr; // what a scope binds of a name it says is another's
    bool from_member = false;
    for (;; scope = scopes_[scope].parent) {
        const Scope& s = scopes_[scope];
        // What is read before a function is entered is read by the code around it: the default in
        // `def close(self, n=size)` sees what the class's body binds, and the function does not.
        if (!outside(scope, at)) {
            const auto* found = inner && s.own ? nullptr : visible(scope, name, at, from_member);
            const Link* other = links_.empty() ? nullptr : link(scope, name);
            if (other != nullptr) {
                own = own == nullptr ? found : own;
                if (other->file) {
                    const auto* global = in_file(name, at);
                    return global == nullptr ? Found{own, true} : Found{global};
                }
            } else if (found != nullptr) {
                return {found};
            } else if (s.closed) {
                return {own, true};
            }
        }
        if (scope == 0) {
            return {own, true};
        }
        inner = inner || !outside(scope, at);
        from_member = from_member || s.member;
    }
}

const LocalsIndex::Definition* LocalsIndex::definition(std::string_view name,
                                                       std::uint32_t at) const {
    if (definitions_.empty()) {
        return nullptr;
    }
    const auto found = search(scope_at(at), name, at, false);
    return found.another ? nullptr : found.definition;
}

const LocalsIndex::Definition* LocalsIndex::followed(std::string_view name,
                                                     std::uint32_t at) const {
    return definitions_.empty() ? nullptr : search(scope_at(at), name, at, false).definition;
}

bool LocalsIndex::is_local(TSNode node, std::string_view source) const {
    return definition(node_text(node, source), ts_node_start_byte(node)) != nullptr;
}

const LocalsIndex::Definition* LocalsIndex::inner_definition(TSNode node,
                                                             std::string_view source) const {
    const auto* found = definition(node_text(node, source), ts_node_start_byte(node));
    return found == nullptr || scopes_[found->scope].file_scope ? nullptr : found;
}

LocalsIndex::Site LocalsIndex::declaration(const Definition& definition) const {
    const auto* other = links_.empty() ? nullptr : link(definition.scope, definition.name);
    if (other != nullptr) {
        // `global count; count = 1`: what the name means there.
        const auto meant = search(definition.scope, definition.name, definition.position, false);
        if (!meant.another) {
            return declaration(*meant.definition);
        }
    }
    // Of the file also where the file never binds it: another function may name it.
    const bool file_scope =
        scopes_[definition.scope].file_scope || (other != nullptr && other->file);
    const auto same = named(definition.scope, definition.name);
    std::uint32_t first = definition.position;
    for (const Definition& d : same) {
        // The names of one `let (A(x) | B(x)) = ...` are one variable's.
        if (d.fresh == definition.fresh && (!d.fresh || d.from == definition.from)) {
            first = std::min(first, d.position);
        }
    }
    return {first, file_scope};
}

std::vector<LocalsIndex::Site> LocalsIndex::declarations() const {
    std::vector<Site> out;
    out.reserve(definitions_.size());
    const auto same_name = [](const Definition& a, const Definition& b) {
        return a.scope == b.scope && a.name == b.name;
    };
    for (auto group = definitions_.begin(); group != definitions_.end();) {
        const auto end = std::find_if_not(
            group, definitions_.end(), [&](const Definition& d) { return same_name(d, *group); });
        const bool linked = !links_.empty() && link(group->scope, group->name) != nullptr;
        const bool file_scope = scopes_[group->scope].file_scope;
        std::uint32_t shared = std::numeric_limits<std::uint32_t>::max();
        for (auto d = group; d != end; ++d) {
            shared = d->fresh ? shared : std::min(shared, d->position);
        }
        auto together = group; // the first of those one statement binds: by position among them
        for (auto d = group; d != end; ++d) {
            together = d->from == together->from ? together : d;
            if (linked) {
                out.push_back(declaration(*d));
            } else {
                out.push_back({d->fresh ? together->position : shared, file_scope});
            }
        }
        group = end;
    }
    return out;
}

std::optional<LocalsIndex::Site> LocalsIndex::definition_site(TSNode node,
                                                              std::string_view source) const {
    const auto* found = definition(node_text(node, source), ts_node_start_byte(node));
    return found == nullptr ? std::nullopt : std::optional(declaration(*found));
}

} // namespace ulsp::analysis::parse
