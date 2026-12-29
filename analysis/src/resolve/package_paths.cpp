#include "package_paths.hpp"

#include "analysis/resolve/jvm_source_roots.hpp"
#include "analysis/resolve/project_config.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::RefContext;
using graph::Provenance;

bool lower(char c) {
    return c >= 'a' && c <= 'z';
}

/// Where nothing but a type can stand, and no variable hides a package.
bool of_types(RefContext context) {
    return context == RefContext::type || context == RefContext::inherit ||
           context == RefContext::instantiate || context == RefContext::decorate;
}

std::string_view first_of(std::string_view path) {
    return path.substr(0, path.find('.'));
}

/// `path` without its first name; empty when it has one.
std::string_view after_first(std::string_view path) {
    const auto dot = path.find('.');
    return dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
}

/// `java.util.List`: written as packages are, and a type behind them, not a constant.
bool leads_to_type(std::string_view path) {
    for (auto rest = after_first(path); !rest.empty(); rest = after_first(rest)) {
        const auto each = first_of(rest);
        if (!each.empty() && each.front() >= 'A' && each.front() <= 'Z' &&
            std::ranges::any_of(each, lower)) {
            return true;
        }
    }
    return false;
}

} // namespace

Outcome PackagePaths::declared(std::string_view package, std::string_view name,
                               RefContext context) {
    // A file that gets the type, or whose package changes, makes all who asked for the name ask
    // again: the package needs no such note.
    const auto sid = in_.consult(name);
    auto& ws = in_.ws_;
    const auto space = ws.strings.find(package);
    const auto files = space ? ws.in_package(*space) : std::span<const FileId>{};
    if (files.empty()) {
        return {};
    }
    std::vector<SymRef> found;
    const auto take = [&](SymRef ref) {
        ++ws.candidates_examined;
        const auto& there = in_.rec(ref.file);
        const auto& defs = there.surface().defs;
        if (there.live && there.package == *space && there.family == in_.self_.family &&
            seen_bare(in_.self_, there, ref.def) && defs.parent[ref.def] == extract::kNone &&
            there.def_qname[ref.def] == sid && !is_member(there.surface(), ref.def) &&
            accepts(context, defs.kind[ref.def]) &&
            (defs.modifiers[ref.def] & extract::modifier::receiver) == 0 &&
            (defs.visibility[ref.def] != extract::Visibility::private_ || ref.file == in_.file_)) {
            found.push_back(ref);
        }
    };
    constexpr auto kLooked = std::size_t{4} * kCandidateCap;
    const auto entries = ws.names.by_qname(sid);
    if (entries.size() <= kLooked) {
        std::ranges::for_each(entries, take, &NameEntry::ref);
    } else if (files.size() <= kLooked) {
        for (const auto file : files) {
            for (const auto row : in_.rec(file).by_name.find(sid)) {
                take({file, row});
            }
        }
    } else {
        Outcome unknown;
        unknown.kind = Outcome::Kind::over_cap;
        return unknown;
    }
    ws.jvm_roots(ws.files.path(in_.file_), in_.self_.language)
        ->restrict(found, [&](SymRef ref) { return ws.files.path(ref.file); }, true);
    return Outcome::of(std::move(found), Provenance::resolved);
}

bool PackagePaths::read_here(std::string_view root) const {
    const auto& refs = in_.facts_.refs;
    const auto begin = [&](const extract::Range& range) { return range.bytes.begin; };
    const auto here = std::ranges::upper_bound(refs.range, in_.at_, {}, begin);
    // The names of the path stand between, each a reference or two.
    constexpr std::ptrdiff_t kNear = 32;
    const auto near = std::min(kNear, here - refs.range.begin());
    for (auto i = here - refs.range.begin(); i > here - refs.range.begin() - near; --i) {
        const auto row = static_cast<std::size_t>(i - 1);
        if (refs.receiver[row].length == 0 && in_.facts_.str(refs.name[row]) == root) {
            return true;
        }
    }
    return false;
}

bool PackagePaths::in_view(std::string_view root, RefContext context, std::uint32_t enclosing) {
    const auto seen = [&](RefContext as) {
        const auto o = in_.by_name(root, as, enclosing);
        return o.kind == Outcome::Kind::external ||
               (o.found() && o.provenance != Provenance::name_unique && o.certain()) ||
               (o.found() && o.count > 1);
    };
    if (of_types(context)) {
        return seen(RefContext::type);
    }
    // `conf.Till::open` reads a method, and what `conf` is does not hang on that.
    const auto reading = std::exchange(in_.reading_, Reading::either);
    const bool value = !read_here(root) || root == "it" || in_.variable_named(root, enclosing) ||
                       seen(RefContext::read);
    in_.reading_ = reading;
    return value;
}

Outcome PackagePaths::member(std::string_view path, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    if (in_.self_.unseen_names != extract::UnseenNames::package) {
        return {};
    }
    const auto root = first_of(path);
    // `com.acme.Base.make`: the package is the shortest that has the type behind it, for a type
    // is before a package of its name (JLS 6.4.2).
    for (auto cut = path.find('.');; cut = path.find('.', cut + 1)) {
        const bool whole = cut == std::string_view::npos;
        auto rest = whole ? std::string_view{} : path.substr(cut + 1);
        auto o = declared(path.substr(0, cut), whole ? name : first_of(rest),
                          whole ? context : RefContext::type);
        if (o.kind != Outcome::Kind::none) {
            if (in_view(root, context, enclosing)) {
                return {};
            }
            if (whole || !o.found()) {
                return o;
            }
            const bool one = o.certain();
            auto types = std::move(o.targets);
            const auto behind = [&](std::string_view next, RefContext as) {
                std::vector<SymRef> found;
                for (const auto type : types) {
                    const auto members = in_.member_of(type, next, as, 0);
                    found.insert(found.end(), members.begin(), members.end());
                }
                return found;
            };
            for (rest = after_first(rest); !rest.empty(); rest = after_first(rest)) {
                in_.consult(first_of(rest));
                types = behind(first_of(rest), RefContext::type);
                if (types.empty()) {
                    return {}; // `p1.Base.shared.go()`: a value's member
                }
            }
            auto found = Outcome::of(behind(name, context), Provenance::resolved);
            if (!one) {
                found.demote();
            }
            if (found.kind == Outcome::Kind::none) {
                found.kind = Outcome::Kind::parked; // that type's, or none
            }
            return found;
        }
        if (whole) {
            break;
        }
    }
    Outcome o;
    if (!root.empty() && lower(root.front()) && (of_types(context) || leads_to_type(path)) &&
        !in_view(root, context, enclosing)) {
        o.kind = Outcome::Kind::parked;
    }
    return o;
}

Outcome PackagePaths::type(std::string_view path, std::uint32_t enclosing) {
    const auto dot = path.rfind('.');
    return dot == std::string_view::npos
               ? Outcome{}
               : member(path.substr(0, dot), path.substr(dot + 1), RefContext::type, enclosing);
}

std::optional<SymRef> PackagePaths::base(std::string_view path, std::string_view name,
                                         std::uint32_t enclosing) {
    const auto o = member(path, name, RefContext::inherit, enclosing);
    if (o.kind != Outcome::Kind::none) {
        return o.definition();
    }
    const auto outer = in_.by_name(first_of(path), RefContext::type, enclosing);
    const auto first = outer.definition();
    if (!first || outer.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    auto at = *first;
    const auto step = [&](std::string_view next) {
        in_.consult(next);
        const auto found = in_.member_of(at, next, RefContext::type, 0);
        at = found.size() == 1 ? found.front() : at;
        return found.size() == 1;
    };
    for (auto rest = after_first(path); !rest.empty(); rest = after_first(rest)) {
        if (!step(first_of(rest))) {
            return std::nullopt;
        }
    }
    return step(name) ? std::optional(at) : std::nullopt;
}

} // namespace ulsp::analysis::resolve
