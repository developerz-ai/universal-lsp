#include "analysis/resolve/rust_taken.hpp"

#include "kept_answers.hpp"
#include "rust_tree.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <functional>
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
    /// With whether some way there has them by the name they were asked for all along
    /// (RustTaken::renamed).
    std::map<RustItem, bool> defs;
    std::set<RustItem> spaces; // RustTaken::spaces
    bool outside = false;      // RustTaken::outside
    bool untold = false;       // RustTaken::untold
    /// A `use` gives the name to one thing, found or not: nothing further out is meant by it.
    bool bound = false;

    void add(const Items& other) {
        outside = outside || other.outside;
        untold = untold || other.untold;
        bound = bound || other.bound;
        for (const auto& [item, by_name] : other.defs) {
            const auto [at, fresh] = defs.try_emplace(item, by_name);
            at->second = at->second || by_name;
        }
        spaces.insert(other.spaces.begin(), other.spaces.end());
    }
};

Items whole(const std::set<RustItem>& modules) {
    Items out;
    for (const auto& module : modules) {
        out.defs.emplace(module, true);
    }
    out.spaces = modules;
    return out;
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

/// Where a path is written.
struct Where {
    RustItem module;
    /// The byte, where blocks may be around it; else kNone.
    std::uint32_t at = kNone;
    /// In a `use`, which 2015 reads from the root of the crate.
    bool use = true;
};

/// What is asked of a module, an enum, or a block of a function.
struct Question {
    RustItem in;
    std::uint32_t block; // where it begins; kNone: of `in` itself
    std::string name;
    bool way;     // for what has items in turn
    bool outside; // by who is not in there, and sees what is public alone

    friend auto operator<=>(const Question&, const Question&) = default;
};

} // namespace

class RustLinks::Walk {
public:
    explicit Walk(RustFiles& files) : files_(files), tree_(files) {}

    std::size_t kept() const noexcept { return known_.size(); }

    /// By each `name` on the way, or, `bound`, by what is bound to it. `place`: by the one that
    /// stands there in the tree.
    RustTaken taken(FileId file, std::uint32_t row, std::string_view name, bool bound,
                    std::optional<std::uint32_t> place = std::nullopt) {
        const auto* const facts = files_.facts(file);
        if (facts == nullptr) {
            return told({});
        }
        Items all;
        std::vector<std::vector<std::uint32_t>> places;
        const auto uses = read_rust_import(*facts, row, &places);
        const RustItem in{file, tree_.modules_of(file)[row]};
        const auto add = [&](const RustUse& use, std::size_t segments) {
            all.add(as(name, use.path[segments - 1],
                       follow(of_use(*facts, in, row), std::span(use.path).first(segments), 0,
                              segments < use.path.size())));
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
            if (!use.glob && use.bound == name && !use.path.empty() && (bound || !written) &&
                !(place && on_the_way)) {
                add(use, use.path.size());
            }
        }
        return told(all);
    }

    RustTaken reached(const Where& from, std::string_view path) {
        std::vector<std::string> segments;
        for (std::size_t begin = 0; begin <= path.size();) {
            const auto end = std::min(path.find("::", begin), path.size());
            segments.emplace_back(path.substr(begin, end - begin));
            begin = end + 2;
        }
        return files_.facts(from.module.first) == nullptr ? told({})
                                                          : told(follow(from, segments, 0));
    }

private:
    static constexpr int most = 24; // `use`s on the way

    static RustTaken told(const Items& all) {
        RustTaken out;
        for (const auto& [item, by_name] : all.defs) {
            out.defs.push_back({item.first, item.second});
            if (!by_name) {
                out.renamed.push_back(out.defs.back());
            }
        }
        for (const auto& [of, def] : all.spaces) {
            out.spaces.push_back({of, def});
        }
        out.outside = all.outside;
        out.untold = all.untold || (all.defs.empty() && !all.outside);
        return out;
    }

    /// `those`, which are called `there`, by the name a `use` gives them.
    static Items as(std::string_view name, std::string_view there, Items those) {
        for (auto& [_, by_name] : those.defs) {
            by_name = by_name && name == there;
        }
        return those;
    }

    static Where of_use(const FileFacts& facts, RustItem in, std::uint32_t row) {
        return {.module = in,
                .at = RustTree::in_a_block(facts, in, row) ? facts.imports.range[row].bytes.begin
                                                           : kNone};
    }

    /// Whether a function around byte `at` has a `name` of its own.
    static bool of_a_function(const FileFacts& facts, std::uint32_t at, std::string_view name) {
        const auto& defs = facts.defs;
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

    /// The items that `path` leads to from there. `way`: that have items in turn, as each has on
    /// the way: of `use copy::copy` the first is the module.
    Items follow(const Where& from, std::span<const std::string> path, int depth,
                 bool way = false) {
        auto at = start(from, path, depth, way);
        for (; !path.empty() && !at.defs.empty(); path = path.subspan(1)) {
            Items next;
            next.outside = at.outside;
            next.untold = at.untold;
            for (const auto& space : at.spaces) {
                next.add(item(space, path.front(), depth, way || path.size() > 1,
                              !tree_.inside(from.module, space)));
            }
            at = std::move(next);
        }
        at.untold = at.untold || (at.defs.empty() && !at.outside);
        at.bound = false; // which the first of the path was
        return at;
    }

    /// Takes the segments off `path` that say where it begins.
    Items start(const Where& from, std::span<const std::string>& path, int depth, bool way) {
        const auto next = [&] { path = path.subspan(std::min<std::size_t>(1, path.size())); };
        const auto file = from.module.first;
        if (path.empty()) {
            return {};
        }
        const auto& roots = tree_.roots(file);
        if (path.front() == "crate") {
            next();
            return whole(files(roots));
        }
        if (from_here(path.front())) {
            std::set<RustItem> at{from.module};
            for (; !path.empty() && from_here(path.front()); next()) {
                if (path.front() == "super") {
                    at = tree_.above(at);
                }
            }
            return whole(at);
        }
        const bool of_a_crate = path.size() > 1 && path.front().empty(); // `::kit::Till`
        if (of_a_crate) {
            next();
        }
        const std::string& name = path.front();
        way = way || path.size() > 1;
        next();
        const auto at_root = [&] {
            Items out;
            for (const auto& root : files(roots)) {
                out.add(item(root, name, depth, way));
            }
            return out;
        };
        const auto place = files_.path(file);
        if (!of_a_crate) {
            const bool from_root = from.use && files_.crates().paths_from_root(place, roots);
            Items out = from_root ? at_root() : around(from, name, depth, way);
            if (!out.defs.empty() || out.bound) {
                return out;
            }
        }
        const auto crate = files_.crates().named(place, roots, name);
        Items out = whole(files(crate.roots));
        // With no manifest the edition is not known, which says where a path starts.
        const bool here_too =
            crate.roots.empty() && (files_.crates().packaged(place) ? crate_of_root(roots, name)
                                                                    : !at_root().defs.empty());
        // What nobody knows to be a crate may be a module of a macro's, or of a glob's.
        out.outside =
            crate.roots.empty() && !here_too && !crate.doubt && (crate.known || rust_sysroot(name));
        out.untold = crate.doubt || (crate.roots.empty() && !out.outside);
        return out;
    }

    /// Whether a root has `extern crate kit as name;`, which names it for all of the crate.
    bool crate_of_root(const std::vector<FileId>& roots, std::string_view name) {
        for (const auto root : roots) {
            const auto* const facts = files_.facts(root);
            for (std::uint32_t i = 0; facts != nullptr && i < facts->imports.size(); ++i) {
                if (facts->imports.project_wide[i] != 0 &&
                    std::ranges::any_of(read_rust_import(*facts, i),
                                        [&](const RustUse& use) { return use.bound == name; })) {
                    return true;
                }
            }
        }
        return false;
    }

    template <class Work>
    Items ask(Question question, int depth, const Work& work) {
        return known_.once(std::move(question), [&] {
            if (depth > most) {
                known_.cut();
                return Items{};
            }
            return work();
        });
    }

    /// What `name` is where that is written: in the blocks around, the nearest first, or else in
    /// its module.
    Items around(const Where& from, const std::string& name, int depth, bool way) {
        const auto& facts = *files_.facts(from.module.first);
        if (from.at != kNone && of_a_function(facts, from.at, name)) {
            Items out;
            out.bound = true;
            out.untold = true; // from where in it, and which of two
            return out;
        }
        std::map<std::uint32_t, std::vector<std::uint32_t>, std::greater<>> blocks; // by begin
        const auto& modules = tree_.modules_of(from.module.first);
        for (std::uint32_t i = 0; from.at != kNone && i < facts.imports.size(); ++i) {
            const auto seen = facts.imports.visible[i];
            if (seen.begin <= from.at && from.at < seen.end && modules[i] == from.module.second &&
                RustTree::in_a_block(facts, from.module, i)) {
                blocks[seen.begin].push_back(i);
            }
        }
        for (const auto& [begin, rows] : blocks) {
            Items out = ask({from.module, begin, name, way, false}, depth, [&, &uses = rows] {
                Items found;
                const auto globs = add_named(found, facts, from.module, uses, name, depth, way);
                if (found.defs.empty() && !found.bound) {
                    add_globs(found, facts, from.module, globs, name, depth, way);
                }
                return found;
            });
            if (!out.defs.empty() || out.bound) {
                return out;
            }
        }
        return item(from.module, name, depth, way);
    }

    /// What `name` is among the items of `in`, a module or an enum. `outside`: for who is not
    /// inside that, and sees what is public alone.
    Items item(RustItem in, const std::string& name, int depth, bool way, bool outside = false) {
        return ask({in, kNone, name, way, outside}, depth, [&] {
            const auto* const facts = files_.facts(in.first);
            return facts == nullptr ? Items{} : look(*facts, in, name, depth, way, outside);
        });
    }

    Items look(const FileFacts& facts, RustItem in, const std::string& name, int depth, bool way,
               bool outside) {
        Items out = declared(facts, in, name, way, outside);
        if (!out.defs.empty() && way) { // no other module or type has the name
            return out;
        }
        const auto globs = add_named(out, facts, in, tree_.uses_in(in, outside), name, depth, way);
        const bool root = in.second == kNone && tree_.is_root(in.first);
        for (const auto& macro :
             out.defs.empty() && !way && root ? files_.macros(name) : std::vector<SymRef>{}) {
            const auto how = files_.facts(macro.file)->defs.modifiers[macro.def];
            const auto& roots = tree_.roots(macro.file);
            if ((how & extract::modifier::exported) != 0 &&
                std::ranges::find(roots, in.first) != roots.end()) {
                out.add(whole({{macro.file, macro.def}}));
            }
        }
        if (out.defs.empty() && !out.bound) { // what a module names goes before what its globs have
            add_globs(out, facts, in, globs, name, depth, way);
            if (out.defs.empty() && tree_.writes_items(in)) {
                out.untold = true;
            }
        }
        if (out.defs.empty() && in.second == kNone && files_.crates().proc_macros(in.first)) {
            out.outside = true; // `#[proc_macro_derive(Till)] pub fn derive_till`: no item here
            out.untold = false;
        }
        out.outside = out.outside && !(out.defs.empty() && out.untold);
        return out;
    }

    /// Adds what the `use`s `rows` of `in`, or of a block there, give the name. Their globs.
    std::vector<std::pair<RustUse, std::uint32_t>> add_named(Items& out, const FileFacts& facts,
                                                             RustItem in,
                                                             const std::vector<std::uint32_t>& rows,
                                                             const std::string& name, int depth,
                                                             bool way) {
        const bool own = !out.defs.empty();
        std::vector<std::pair<RustUse, std::uint32_t>> globs;
        for (const auto row : rows) {
            for (auto& use : read_rust_import(facts, row)) {
                if (use.glob) {
                    globs.emplace_back(std::move(use), row);
                    continue;
                }
                const bool itself = !use.path.empty() && use.path.front() == name;
                if (use.bound != name || use.path.empty() ||
                    (own && itself && use.path.size() == 1)) { // `use till;`, a macro here
                    continue;
                }
                auto those = follow(of_use(facts, in, row), use.path, depth + 1, way);
                if (those.defs.empty() && !those.outside && itself && way) {
                    continue; // `use till::till` of a function: `till` is what it starts from
                }
                out.add(as(name, use.path.back(), std::move(those)));
                // An `#[cfg]` may leave it out, and what a glob brings is meant.
                out.bound = out.bound || facts.imports.conditional[row] == 0;
            }
        }
        return globs;
    }

    void add_globs(Items& out, const FileFacts& facts, RustItem in,
                   const std::vector<std::pair<RustUse, std::uint32_t>>& globs,
                   const std::string& name, int depth, bool way) {
        Items all;
        for (const auto& [use, row] : globs) {
            const auto those = follow(of_use(facts, in, row), use.path, depth + 1, true);
            all.outside = all.outside || those.outside;
            all.untold = all.untold || those.untold;
            for (const auto& from : those.spaces) {
                all.add(item(from, name, depth + 1, way, !tree_.inside(in, from)));
            }
        }
        if (!all.defs.empty()) { // rustc refuses a name that two of them have
            all.outside = false;
            all.untold = false;
        }
        all.bound = false; // in there, and not here
        out.add(all);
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
            out.defs.emplace(RustItem{in.first, d}, true);
            if (rust_out_of_line(facts, d)) {
                auto its = tree_.files_of(in.first, d);
                out.untold = out.untold || (way && its.empty()); // generated, or left out
                out.spaces.merge(its);
            } else {
                out.spaces.emplace(in.first, d);
            }
        }
        return out;
    }

    RustFiles& files_;
    RustTree tree_;
    KeptAnswers<Question, Items> known_;
};

RustLinks::RustLinks(RustFiles& files) : walk_(std::make_unique<Walk>(files)) {}

RustLinks::~RustLinks() = default;

RustTaken RustLinks::taken(FileId file, std::uint32_t row, std::string_view name,
                           std::optional<std::uint32_t> place) {
    return walk_->taken(file, row, name, false, place);
}

RustTaken RustLinks::bound(FileId file, std::uint32_t row, std::string_view name) {
    return walk_->taken(file, row, name, true);
}

RustTaken RustLinks::reached(FileId file, std::uint32_t module, std::uint32_t at,
                             std::string_view path) {
    return walk_->reached({.module = {file, module}, .at = at, .use = false}, path);
}

std::size_t RustLinks::kept() const noexcept {
    return walk_->kept();
}

} // namespace ulsp::analysis::resolve
