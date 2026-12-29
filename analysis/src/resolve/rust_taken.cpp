#include "analysis/resolve/rust_taken.hpp"

#include "rust_tree.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::FileFacts;
using extract::kNone;

struct Items {
    std::set<RustItem> defs;
    std::set<RustItem> spaces; // RustTaken::spaces
    bool outside = false;      // RustTaken::outside

    void add(const Items& other) {
        outside = outside || other.outside;
        defs.insert(other.defs.begin(), other.defs.end());
        spaces.insert(other.spaces.begin(), other.spaces.end());
    }
};

Items whole(const std::set<RustItem>& modules) {
    return {.defs = modules, .spaces = modules};
}

std::set<RustItem> files(const std::vector<FileId>& those) {
    std::set<RustItem> out;
    for (const auto file : those) {
        out.emplace(file, kNone);
    }
    return out;
}

bool hidden(extract::Visibility visibility) {
    return visibility != extract::Visibility::public_ &&
           visibility != extract::Visibility::internal; // `pub(crate)`
}

bool from_here(std::string_view segment) {
    return segment == "self" || segment == "super";
}

class Walk {
public:
    explicit Walk(RustFiles& files) : files_(files), tree_(files) {}

    /// By each `name` on the way, or, `bound`, by what is bound to it. `place`: by the one that
    /// stands there in the tree.
    RustTaken taken(FileId file, std::uint32_t row, std::string_view name, bool bound,
                    std::optional<std::uint32_t> place = std::nullopt) {
        const auto* const facts = files_.facts(file);
        if (facts == nullptr) {
            return {.defs = {}, .spaces = {}, .outside = false, .untold = true};
        }
        Items all;
        std::vector<std::vector<std::uint32_t>> places;
        const auto uses = read(*facts, row, &places);
        const auto add = [&](const RustUse& use, std::size_t segments) {
            if (of_a_block(*facts, row, use.path.front())) {
                untold_ = true;
            } else {
                all.add(follow({file, tree_.modules_of(file)[row]},
                               std::span(use.path).first(segments), 0, segments < use.path.size()));
            }
        };
        bool on_the_way = false;
        for (std::size_t u = 0; !bound && u < uses.size(); ++u) {
            for (std::size_t i = 0; i < uses[u].path.size(); ++i) {
                if (uses[u].path[i] == name && (!place || places[u][i] == *place)) {
                    add(uses[u], i + 1);
                    on_the_way = true;
                }
            }
        }
        for (const auto& use : uses) {
            const bool written = !use.path.empty() && use.path.back() == name; // met above
            if (!use.glob && use.bound == name && (bound || !written) && !(place && on_the_way)) {
                add(use, use.path.size());
            }
        }
        RustTaken out;
        for (const auto [of, def] : all.defs) {
            out.defs.push_back({of, def});
        }
        for (const auto [of, def] : all.spaces) {
            out.spaces.push_back({of, def});
        }
        out.outside = all.outside;
        out.untold = untold_ || (all.defs.empty() && !all.outside);
        return out;
    }

private:
    static constexpr int most = 24; // `use`s on the way

    /// Whether `use` row `row` stands in a function that has a `name` of its own.
    static bool of_a_block(const FileFacts& facts, std::uint32_t row, std::string_view name) {
        const auto& defs = facts.defs;
        const auto at = facts.imports.range[row].bytes.begin;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto up = defs.parent[d];
            if (up != kNone && extract::callable(defs.kind[up]) &&
                facts.str(defs.name[d]) == name && defs.range[up].bytes.begin <= at &&
                at < defs.range[up].bytes.end) {
                return true;
            }
        }
        return false;
    }

    /// The items that `path` leads to from module `here`. `way`: that have items in turn, as each
    /// has on the way: of `use copy::copy` the first is the module.
    Items follow(RustItem here, std::span<const std::string> path, int depth, bool way = false) {
        auto at = start(here, path, depth, way);
        for (; !path.empty() && !at.defs.empty(); path = path.subspan(1)) {
            Items next;
            for (const auto space : at.spaces) {
                next.add(item(space, path.front(), depth, way || path.size() > 1,
                              !tree_.inside(here, space)));
            }
            at = std::move(next);
        }
        untold_ = untold_ || (at.defs.empty() && !at.outside);
        return at;
    }

    /// Takes the segments off `path` that say where it begins.
    Items start(RustItem here, std::span<const std::string>& path, int depth, bool way) {
        const auto next = [&] { path = path.subspan(std::min<std::size_t>(1, path.size())); };
        if (path.empty()) {
            return {};
        }
        if (path.front() == "crate") {
            next();
            return whole(files(tree_.roots(here.first)));
        }
        if (from_here(path.front())) {
            std::set<RustItem> at{here};
            for (; !path.empty() && from_here(path.front()); next()) {
                if (path.front() == "super") {
                    at = tree_.above(at);
                }
            }
            return whole(at);
        }
        const auto& roots = tree_.roots(here.first);
        const auto place = files_.path(here.first);
        const auto at_root = [&] {
            Items out;
            for (const auto root : files(roots)) {
                out.add(item(root, path.front(), depth, way || path.size() > 1));
            }
            return out;
        };
        const bool of_a_crate = path.size() > 1 && path.front().empty(); // `::kit::Till`
        const bool from_root = !of_a_crate && files_.crates().paths_from_root(place, roots);
        if (of_a_crate) {
            next();
        }
        const bool before = untold_;
        auto out = of_a_crate  ? Items{}
                   : from_root ? at_root()
                               : item(here, path.front(), depth, way || path.size() > 1);
        if (out.defs.empty()) { // also where the glob of a crate that is not here may have it
            const auto crate = files_.crates().named(place, roots, path.front());
            const bool here_too =
                crate.roots.empty() && !out.outside &&
                (files_.crates().packaged(place) ? crate_of_root(roots, path.front())
                                                 : !at_root().defs.empty());
            out = whole(files(crate.roots));
            // With no manifest the edition is not known, which says where a path starts.
            untold_ = before || crate.doubt || here_too;
            out.outside = crate.roots.empty() && !crate.doubt && !here_too;
        }
        next();
        return out;
    }

    /// Whether a root has `extern crate kit as name;`, which names it for all of the crate.
    bool crate_of_root(const std::vector<FileId>& roots, std::string_view name) {
        for (const auto root : roots) {
            const auto* const facts = files_.facts(root);
            for (std::uint32_t i = 0; facts != nullptr && i < facts->imports.size(); ++i) {
                if (facts->imports.project_wide[i] != 0 &&
                    std::ranges::any_of(read(*facts, i),
                                        [&](const RustUse& use) { return use.bound == name; })) {
                    return true;
                }
            }
        }
        return false;
    }

    /// What `name` is among the items of `in`, a module or an enum. `outside`: for who is not
    /// inside that, and sees what is public alone.
    Items item(RustItem in, const std::string& name, int depth, bool way, bool outside = false) {
        const auto* const facts = files_.facts(in.first);
        const auto [known, fresh] = known_.try_emplace({in, name, way, outside});
        if (facts == nullptr || !fresh || depth > most) {
            return known->second; // nothing yet: a `use` may lead to itself
        }
        Items out = declared(*facts, in, name, way, outside);
        const bool own = !out.defs.empty();
        if (own && way) { // no other module or type has the name
            return known->second = std::move(out);
        }
        std::vector<RustUse> globs;
        for (const auto row : uses_in(*facts, in, outside)) {
            for (auto& use : read(*facts, row)) {
                if (use.glob) {
                    globs.push_back(std::move(use));
                } else if (use.bound == name && !(own && use.path == std::vector{name})) {
                    out.add(follow(in, use.path, depth + 1, way)); // else `use till;`, a macro here
                }
            }
        }
        if (out.defs.empty() && !way && in.second == kNone && tree_.is_root(in.first)) {
            for (const auto macro : files_.exported_macros(name)) {
                if (std::ranges::find(tree_.roots(macro.file), in.first) !=
                    tree_.roots(macro.file).end()) {
                    out.add(whole({{macro.file, macro.def}}));
                }
            }
        }
        if (out.defs.empty()) { // what a module names goes before what its globs bring
            const bool before = untold_;
            for (const auto& use : globs) {
                const auto those = follow(in, use.path, depth + 1, true);
                out.outside = out.outside || those.outside;
                for (const auto from : those.spaces) {
                    out.add(item(from, name, depth + 1, way, !tree_.inside(in, from)));
                }
            }
            out.outside = out.outside && out.defs.empty();
            untold_ = before; // rustc refuses a name that two of them have
        }
        if (out.defs.empty() && in.second == kNone && files_.crates().proc_macros(in.first)) {
            out.outside = true; // `#[proc_macro_derive(Till)] pub fn derive_till`: no item here
        }
        return known_[{in, name, way, outside}] = std::move(out);
    }

    Items declared(const FileFacts& facts, RustItem in, std::string_view name, bool way,
                   bool outside) {
        const auto& defs = facts.defs;
        const bool of_enum = in.second != kNone && defs.kind[in.second] == DefKind::enum_;
        Items out;
        if (in.second != kNone && !of_enum && defs.kind[in.second] != DefKind::module) {
            return out; // `Till::new` is no item
        }
        const auto whole_name =
            in.second == kNone
                ? std::string(name)
                : std::string(facts.str(defs.qualified_name[in.second])).append("::").append(name);
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            // An `impl` is no definition: what it has is qualified by the type, `impl T for &U` by
            // nothing.
            const bool of_an_impl =
                defs.kind[d] != DefKind::module && !facts.receiver_of(d).empty();
            if (defs.parent[d] != in.second || facts.str(defs.qualified_name[d]) != whole_name ||
                of_an_impl || (way && !extract::owns_members(defs.kind[d])) ||
                (outside && !of_enum && hidden(defs.visibility[d]))) {
                continue;
            }
            out.defs.emplace(in.first, d);
            if (rust_out_of_line(facts, d)) {
                out.spaces.merge(tree_.files_of(in.first, d));
            } else {
                out.spaces.emplace(in.first, d);
            }
        }
        return out;
    }

    /// The `use`s among the items of module `in`, not those in a block.
    std::vector<std::uint32_t> uses_in(const FileFacts& facts, RustItem in, bool outside) {
        const auto& imports = facts.imports;
        const auto& around = tree_.modules_of(in.first);
        const auto end = in.second == kNone ? 0 : facts.defs.range[in.second].bytes.end;
        std::vector<std::uint32_t> out;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const auto seen = imports.visible[i];
            if (around[i] == in.second && (seen.empty() || seen.end == end) &&
                (!outside || imports.reexport[i] != 0 || imports.restriction[i].length != 0)) {
                out.push_back(i);
            }
        }
        return out;
    }

    static std::vector<RustUse> read(const FileFacts& facts, std::uint32_t row,
                                     std::vector<std::vector<std::uint32_t>>* places = nullptr) {
        const auto& imports = facts.imports;
        auto out = read_rust_use(facts.str(imports.spec[row]), places);
        for (auto& use : out) {
            if (imports.project_wide[row] != 0) { // `extern crate a as b;`, of a crate as `::a` is
                use.bound =
                    imports.bound_count[row] == 0
                        ? std::string{}
                        : std::string(facts.str(imports.bound_names[imports.first_bound[row]]));
                if (use.path != std::vector<std::string>{"self"}) { // which is this crate
                    use.path.insert(use.path.begin(), std::string{});
                    if (places != nullptr) {
                        places->front().insert(places->front().begin(), 0);
                    }
                } else {
                    use.path.front() = "crate";
                }
            }
        }
        return out;
    }

    RustFiles& files_;
    RustTree tree_;
    bool untold_ = false;
    std::map<std::tuple<RustItem, std::string, bool, bool>, Items> known_;
};

} // namespace

RustTaken rust_taken(RustFiles& files, FileId file, std::uint32_t row, std::string_view name,
                     std::optional<std::uint32_t> place) {
    return Walk(files).taken(file, row, name, false, place);
}

RustTaken rust_bound(RustFiles& files, FileId file, std::uint32_t row, std::string_view name) {
    return Walk(files).taken(file, row, name, true);
}

} // namespace ulsp::analysis::resolve
