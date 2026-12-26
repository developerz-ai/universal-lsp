#include "lsp/owners.hpp"

#include "engine/index/queries.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::UnseenNames;
using analysis::graph::EdgeKind;

constexpr std::string_view kSeparators = ".:\\";

bool function_kind(DefKind kind) {
    return analysis::extract::callable(kind);
}

/// The last name of `path`, which loses it: `Store` of `shop::Store`.
std::string_view take_last(std::string_view& path) {
    const auto at = path.find_last_of(kSeparators); // npos + 1 is 0
    const auto name = path.substr(at + 1);
    path = at == std::string_view::npos ? std::string_view{} : path.substr(0, at);
    while (!path.empty() && kSeparators.find(path.back()) != std::string_view::npos) {
        path.remove_suffix(1);
    }
    return name;
}

/// `path` is how `qualified` may be spelled from a scope around it:
/// `shop.Store` and `Store` of `acme.shop.Store`.
bool names(std::string_view path, std::string_view qualified) {
    while (!path.empty()) {
        if (qualified.empty() || take_last(path) != take_last(qualified)) {
            return false;
        }
    }
    return true;
}

std::string_view directory(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// The name of a module's file, or of its directory where the file only stands for it.
bool module_file(std::string_view path, std::string_view name) {
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    return file.substr(0, file.find('.')) == name ||
           directory(path).substr(directory(path).rfind('/') + 1) == name;
}

/// Import `i` of `facts` that binds `name`, and what its module calls it (empty: the
/// name is the module). nullopt: none does.
struct Bound {
    std::uint32_t import = 0;
    std::string_view original;
};

std::optional<Bound> binding(const FileFacts& facts, std::string_view name) {
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.spec.size(); ++i) {
        for (auto b = imports.first_bound[i]; b < imports.first_bound[i] + imports.bound_count[i];
             ++b) {
            if (facts.str(imports.bound_names[b]) == name) {
                const auto original = b < imports.exported_names.size()
                                          ? facts.str(imports.exported_names[b])
                                          : std::string_view{};
                return Bound{i, original == analysis::extract::kWholeModule ? std::string_view{}
                                                                            : original};
            }
        }
    }
    return std::nullopt;
}

} // namespace

bool Owners::type_kind(DefKind kind) noexcept {
    return analysis::extract::owns_members(kind);
}

Owners::Owners(Service& service, ViewPtr view, std::stop_token stop)
    : service_(service), ctx_(context_of(service, *view, stop)), stop_(std::move(stop)),
      here_{&view->facts(stop_), ctx_.file, std::move(view)} {}

const analysis::extract::ExtractionRules* Owners::rules(const Source& in) const {
    const auto* language = here_.view->registry().find(in.facts->language);
    return language == nullptr ? nullptr : &language->rules();
}

Source Owners::source(std::uint32_t file) {
    if (here_.file == file) {
        return here_;
    }
    if (const auto known = sources_.find(file); known != sources_.end()) {
        return known->second;
    }
    const auto& record = ctx_.snap->files()[file];
    Source out{&record->extracted->facts(), file, nullptr};
    if (auto open = open_view(service_, *ctx_.folder, record->path);
        open != nullptr && open->language() != nullptr) {
        out = {&open->facts(stop_), file, open};
    }
    return sources_.emplace(file, std::move(out)).first->second;
}

std::optional<Declared> Owners::declared(Row row) {
    const Source in = source(ctx_.snap->row_file(row));
    const auto def =
        in.view == nullptr ? ctx_.snap->row_def(row) : live_def(*ctx_.snap, row, *in.facts);
    return def == kNone ? std::nullopt : std::optional(Declared{in, def});
}

std::optional<Declared> Owners::around(const Source& in, std::uint32_t def) {
    while (def != kNone && !type_kind(in.facts->defs.kind[def])) {
        def = in.facts->defs.parent[def];
    }
    return def == kNone ? std::nullopt : std::optional(Declared{in, def});
}

std::optional<Declared> Owners::lookup(std::string_view path, const Source& from, Wanted wanted) {
    auto rest = path;
    auto name = take_last(rest);
    if (name.empty()) {
        return std::nullopt;
    }
    const FileFacts& facts = *from.facts;
    std::optional<std::uint32_t> own;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == name && wanted(facts.defs.kind[d]) &&
            names(path, facts.str(facts.defs.qualified_name[d]))) {
            if (own) {
                return std::nullopt;
            }
            own = d;
        }
    }
    if (own) {
        return Declared{from, *own};
    }
    const auto bound = binding(facts, name);
    if (bound && !bound->original.empty() && bound->original != "default") {
        name = bound->original;
    }
    if (!ctx_.snap) {
        return std::nullopt;
    }
    // What the index proved the name means in that file.
    const auto& snap = *ctx_.snap;
    const auto& graph = snap.graph();
    std::set<Row> rows;
    const auto collect = [&](std::uint32_t node) {
        if (node == indexer::kNoIndex) {
            return;
        }
        for (const auto& edge : graph.out(node)) {
            const auto row = graph.ref(edge.node).row;
            const auto kind = row == indexer::kNoIndex
                                  ? std::nullopt
                                  : analysis::graph::def_kind(snap.symbols().kind[row]);
            if (kind && wanted(*kind) && edge.kind != EdgeKind::contains &&
                indexer::certain(edge) && snap.symbols().name(row) == name) {
                rows.insert(row);
            }
        }
    };
    if (from.file) {
        collect(snap.file_node(*from.file));
        for (const Row row : snap.rows_of_file(*from.file)) {
            collect(snap.row_node(row));
        }
    }
    // A name the file has not used yet: the only one of the workspace, where a name of
    // another file can be seen without an import.
    const auto* language_rules = rules(from);
    const auto unseen =
        language_rules == nullptr ? UnseenNames::es_module : language_rules->receivers.unseen_names;
    if (rows.empty() && !bound && unseen != UnseenNames::es_module &&
        unseen != UnseenNames::module) {
        for_same_name_rows(snap, name, facts.language, [&](Row row) {
            const auto kind = analysis::graph::def_kind(snap.symbols().kind[row]);
            if (kind && wanted(*kind)) {
                rows.insert(row);
            }
            return rows.size() < 2;
        });
    }
    return rows.size() == 1 ? declared(*rows.begin()) : std::nullopt;
}

std::optional<Declared> Owners::named(std::string_view path, const Source& from) {
    return lookup(path, from, type_kind);
}

std::optional<Declared> Owners::function(std::string_view name, const Source& from) {
    return lookup(name, from, function_kind);
}

std::vector<Declared> Owners::members(const Declared& owner) {
    std::vector<Declared> out;
    const auto* language_rules = rules(owner.in);
    const std::string prefix = std::string(owner.qualified()) +
                               (language_rules == nullptr ? "." : language_rules->qualifier);
    const auto add = [&](const Source& in) {
        const auto& defs = in.facts->defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto qualified = in.facts->str(defs.qualified_name[d]);
            const bool own = defs.kind[d] != DefKind::section && defs.kind[d] != DefKind::route;
            if (own && qualified.starts_with(prefix) &&
                qualified.substr(prefix.size()) == in.facts->str(defs.name[d])) {
                out.push_back({in, d});
            }
        }
    };
    add(owner.in);
    // `func (s *Store) Get()` may be in any file of the package; a C# class and a Swift
    // type have parts and extensions.
    const auto unseen = language_rules == nullptr ? UnseenNames::candidates
                                                  : language_rules->receivers.unseen_names;
    const bool spread = language_rules != nullptr && (language_rules->receivers.directory_package ||
                                                      unseen == UnseenNames::namespace_);
    if (!spread || !ctx_.snap || !owner.in.file) {
        return out;
    }
    const auto& files = ctx_.snap->files();
    const auto package = directory(files[*owner.in.file]->path);
    for (std::uint32_t f = 0; f < files.size(); ++f) {
        if (f != *owner.in.file && !files[f]->is_config() && directory(files[f]->path) == package &&
            files[f]->extracted->summary().language == owner.in.facts->language) {
            add(source(f));
        }
    }
    return out;
}

std::vector<Declared> Owners::bases(const Declared& owner) {
    std::vector<Declared> out;
    const auto& refs = owner.in.facts->refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (refs.context[r] != analysis::extract::RefContext::inherit ||
            refs.enclosing[r] != owner.def) {
            continue;
        }
        const auto receiver = owner.in.facts->str(refs.receiver[r]);
        const auto name = owner.in.facts->str(refs.name[r]);
        const std::string path =
            receiver.empty() ? std::string(name) : std::string(receiver) + "." + std::string(name);
        if (auto base = named(path, owner.in)) {
            out.push_back(std::move(*base));
        }
    }
    return out;
}

std::vector<Declared> Owners::exported(std::string_view name, const Source& from) {
    std::vector<Declared> out;
    const auto bound = binding(*from.facts, name);
    if (!bound || !bound->original.empty() || !ctx_.snap || !from.file) {
        return out;
    }
    // The files that import reaches: `store.py`, `store/index.ts`, `store/*.go`.
    const auto& snap = *ctx_.snap;
    std::string_view spec = from.facts->str(from.facts->imports.spec[bound->import]);
    const auto dot = spec.rfind('.');
    if (const auto slash = spec.rfind('/');
        slash != std::string_view::npos && dot != std::string_view::npos && dot > slash + 1) {
        spec = spec.substr(0, dot); // `./store.js`
    }
    const auto module = spec.substr(spec.find_last_of("/.:\\") + 1); // npos + 1 is 0
    std::set<std::uint32_t> files;
    std::set<std::string_view> directories;
    for (const auto& edge : snap.graph().out(snap.file_node(*from.file))) {
        const auto file = snap.graph().ref(edge.node).file;
        const std::string_view path = snap.files()[file]->path;
        if (edge.kind == EdgeKind::imports && indexer::certain(edge) && module_file(path, module)) {
            files.insert(file);
            directories.insert(directory(path));
        }
    }
    const auto* language_rules = rules(from);
    const bool package = language_rules != nullptr && language_rules->receivers.directory_package;
    if (files.empty() || directories.size() > 1 || (files.size() > 1 && !package)) {
        return out;
    }
    for (const auto file : files) {
        const Source in = source(file);
        for (std::uint32_t d = 0; d < in.facts->defs.size(); ++d) {
            const auto kind = in.facts->defs.kind[d];
            if (in.facts->defs.parent[d] == kNone && kind != DefKind::section &&
                kind != DefKind::route && kind != DefKind::method) {
                out.push_back({in, d});
            }
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
