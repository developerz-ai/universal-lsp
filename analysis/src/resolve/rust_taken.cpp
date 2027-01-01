#include "analysis/resolve/rust_taken.hpp"

#include "kept_answers.hpp"
#include "rust_tree.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::FileFacts;
using extract::kNone;

/// Which builds have a name in some place: what an `#[cfg]` leaves out hides nothing in the others.
enum class Builds : std::uint8_t { none, some, all };

struct Items {
    /// With whether some way there has them by the name they were asked for all along
    /// (RustTaken::renamed).
    std::map<RustItem, bool> defs;
    std::set<RustItem> spaces; // RustTaken::spaces
    bool outside = false;      // RustTaken::outside
    bool untold = false;       // RustTaken::untold
    /// Which have the name there, by an item or a `use`, found or not: in those nothing further out
    /// is meant by it.
    Builds builds = Builds::none;

    bool found() const { return !defs.empty() || outside; }

    void add(const Items& other) {
        outside = outside || other.outside;
        untold = untold || other.untold;
        builds = std::max(builds, other.builds);
        for (const auto& [item, by_name] : other.defs) {
            const auto [at, fresh] = defs.try_emplace(item, by_name);
            at->second = at->second || by_name;
        }
        spaces.insert(other.spaces.begin(), other.spaces.end());
    }
};

Items whole(const std::set<RustItem>& modules) {
    Items out{.defs = {}, .spaces = modules};
    for (const auto& module : modules) {
        out.defs.emplace(module, true);
    }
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
    std::uint32_t block; // of RustTree::blocks_of(); kNone: of `in` itself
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

    std::uint16_t edition(FileId file) {
        return files_.crates().edition(files_.path(file), tree_.roots(file));
    }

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
        for (std::size_t u = 0; !bound && u < uses.size(); ++u) {
            for (std::size_t i = 0; i < uses[u].path.size(); ++i) {
                if (uses[u].path[i] == name && (!place || places[u][i] == *place)) {
                    add(uses[u], i + 1);
                }
            }
        }
        for (const auto& use : uses) {
            const bool written = !use.path.empty() && use.path.back() == name; // met above
            if (!use.glob && use.bound == name && !use.path.empty() &&
                (place ? use.bound_at == *place : bound || !written)) {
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

    /// Whether a function around byte `at` of a file has a `name` of its own.
    bool of_a_function(FileId file, std::uint32_t at, std::string_view name) {
        const auto& defs = files_.facts(file)->defs;
        return std::ranges::any_of(tree_.called(file, name), [&](std::uint32_t d) {
            const auto up = defs.parent[d];
            return up != kNone && extract::callable(defs.kind[up]) &&
                   defs.range[up].bytes.begin <= at && at < defs.range[up].bytes.end;
        });
    }

    /// The items that `path` leads to from there. `way`: that have items in turn, as each has on
    /// the way: of `use copy::copy` the first is the module.
    Items follow(const Where& from, std::span<const std::string> path, int depth,
                 bool way = false) {
        auto at = start(from, path, depth, way);
        for (; !path.empty() && !at.defs.empty(); path = path.subspan(1)) {
            Items next{.defs = {}, .spaces = {}, .outside = at.outside, .untold = at.untold};
            for (const auto& space : at.spaces) {
                next.add(item(space, path.front(), depth, way || path.size() > 1,
                              !tree_.inside(from.module, space)));
            }
            at = std::move(next);
        }
        at.untold = at.untold || (at.defs.empty() && !at.outside);
        at.builds = Builds::none; // which the first of the path had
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
        Items out;
        if (!of_a_crate) {
            const bool from_root = from.use && files_.crates().paths_from_root(place, roots);
            out = from_root ? at_root() : around(from, name, depth, way);
            if (out.builds == Builds::all) {
                return out;
            }
        }
        const bool packaged = files_.crates().packaged(place);
        auto crate = crate_called(place, roots, name);
        // With no manifest the edition is not known, which says where a path starts.
        if (crate.defs.empty() && !packaged && !at_root().defs.empty()) {
            crate.outside = false;
            crate.untold = true;
        }
        if (out.builds == Builds::none) {
            return crate;
        }
        if (crate.found() || !packaged) { // it is meant where an `#[cfg]` leaves the other out
            out.add(crate);
        }
        return out;
    }

    /// The crate that `name` is to a file at `place`, in the crates of `roots`: by an `extern crate
    /// kit as name;` of the root, or else by the manifest.
    Items crate_called(std::string_view place, const std::vector<FileId>& roots,
                       std::string_view name) {
        const auto by_manifest = [&](std::string_view called) {
            const auto crate = files_.crates().named(place, roots, called);
            Items out = whole(files(crate.roots));
            out.outside =
                crate.roots.empty() && !crate.doubt && (crate.known || rust_sysroot(called));
            // What nobody knows to be a crate may be a module of a macro's, or of a glob's.
            out.untold = crate.doubt || (crate.roots.empty() && !out.outside);
            return out;
        };
        Items out;
        for (const auto root : roots) {
            for (const auto& [use, _] : tree_.crates_called(root, name)) {
                const bool itself = use.path.front() == "crate"; // `extern crate self as name;`
                out.add(itself ? whole({{root, kNone}}) : by_manifest(use.path.back()));
                const bool some = use.conditional || roots.size() > 1;
                out.builds = std::max(out.builds, some ? Builds::some : Builds::all);
            }
        }
        const auto other = out.builds == Builds::all ? Items{} : by_manifest(name);
        if (out.builds == Builds::none || other.found()) {
            out.add(other);
        }
        return out;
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
        if (from.at == kNone) {
            return item(from.module, name, depth, way);
        }
        const auto& facts = *files_.facts(from.module.first);
        if (of_a_function(from.module.first, from.at, name)) {
            // The name is local; which binding it means depends on where it is used.
            return {.defs = {}, .spaces = {}, .untold = true, .builds = Builds::all};
        }
        const auto& blocks = tree_.blocks_of(from.module.first);
        Items out;
        for (const auto block : tree_.blocks_around(from.module, from.at)) {
            const auto& uses = blocks[block].uses;
            const Items its = ask({from.module, block, name, way, false}, depth, [&] {
                Items found;
                add_named(found, facts, from.module, uses.of(name), depth, way);
                if (found.builds != Builds::all) {
                    add_globs(found, facts, from.module, uses.globs, name, depth, way);
                }
                return found;
            });
            if (its.builds != Builds::none) {
                out.add(its);
            }
            if (out.builds == Builds::all) {
                return out;
            }
        }
        out.add(item(from.module, name, depth, way));
        return out;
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
        if (out.builds == Builds::all && way) { // no other module or type has the name
            return out;
        }
        const auto& uses = tree_.uses_in(in, outside);
        add_named(out, facts, in, uses.of(name), depth, way);
        const bool exported = !way && (out.defs.empty() || out.builds != Builds::all) &&
                              in.second == kNone && tree_.is_root(in.first);
        for (const auto& macro : exported ? files_.macros(name) : std::vector<SymRef>{}) {
            const auto& its = *files_.facts(macro.file);
            const auto& roots = tree_.roots(macro.file);
            if ((its.defs.modifiers[macro.def] & extract::modifier::exported) != 0 &&
                std::ranges::find(roots, in.first) != roots.end()) {
                out.add(whole({{macro.file, macro.def}}));
                out.builds = std::max(out.builds, builds(its, macro.def));
            }
        }
        if (out.builds != Builds::all) { // what a module names goes before what its globs have
            add_globs(out, facts, in, uses.globs, name, depth, way);
            if (out.builds != Builds::all && tree_.writes_items(in)) {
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

    /// Adds what `uses` of `in`, or of a block there, give the name that they all bind.
    void add_named(Items& out, const FileFacts& facts, RustItem in,
                   std::span<const RustTree::Use> uses, int depth, bool way) {
        const bool own = !out.defs.empty();
        for (const auto& [use, row] : uses) {
            const bool itself = !use.path.empty() && use.path.front() == use.bound;
            if (use.path.empty() ||
                (own && itself && use.path.size() == 1)) { // `use till;`, a macro here
                continue;
            }
            auto those = follow(of_use(facts, in, row), use.path, depth + 1, way);
            if (those.defs.empty() && !those.outside && itself && way) {
                continue; // `use till::till` of a function: `till` is what it starts from
            }
            out.add(as(use.bound, use.path.back(), std::move(those)));
            out.builds = std::max(out.builds, use.conditional ? Builds::some : Builds::all);
        }
    }

    void add_globs(Items& out, const FileFacts& facts, RustItem in,
                   std::span<const RustTree::Use> globs, const std::string& name, int depth,
                   bool way) {
        Items may_have; // the name, and do not say so
        Items have;
        for (const auto& [use, row] : globs) {
            const auto those = follow(of_use(facts, in, row), use.path, depth + 1, true);
            may_have.outside = may_have.outside || those.outside;
            may_have.untold = may_have.untold || those.untold;
            // Of two modules of one name a build has one, and the other may be of a crate.
            const bool always =
                !use.conditional && those.spaces.size() == 1 && !those.outside && !those.untold;
            for (const auto& from : those.spaces) {
                auto its = item(from, name, depth + 1, way, !tree_.inside(in, from));
                its.builds = always ? its.builds : std::min(its.builds, Builds::some);
                (its.builds == Builds::none ? may_have : have).add(its);
            }
        }
        out.add(have);
        if (have.builds != Builds::all) { // rustc refuses a name that two of them have
            out.add(may_have);
        }
    }

    Builds builds(const FileFacts& facts, std::uint32_t def) {
        return tree_.always(facts, def) ? Builds::all : Builds::some;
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
        for (const auto d : tree_.called(in.first, name)) {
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
            out.builds = std::max(out.builds, builds(facts, d));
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

std::uint16_t RustLinks::edition(FileId file) {
    return walk_->edition(file);
}

std::size_t RustLinks::kept() const noexcept {
    return walk_->kept();
}

} // namespace ulsp::analysis::resolve
