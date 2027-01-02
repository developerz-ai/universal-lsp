#include "lsp/may_mean.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/place_verdict.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/module_exports.hpp"
#include "lsp/receivers.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::Imports;
using analysis::extract::UnseenNames;

/// The statements of a text that bind a name, or all that a module has.
struct Bound {
    bool star = false;
    std::vector<std::string_view> from;  // the modules
    std::vector<std::string_view> taken; // those of them that have it by that name themselves
};

/// What the module calls the name that `bound_names[at]` is, "" where that is the module whole.
std::string_view exported_as(const FileFacts& facts, std::size_t at) {
    const auto& imports = facts.imports;
    return at < imports.exported_names.size() ? facts.str(imports.exported_names[at])
                                              : std::string_view{};
}

Bound bound_in(const FileFacts& facts, std::string_view name) {
    Bound out;
    const auto& imports = facts.imports;
    // Of these a name with none beside it is a module, or what it hands out by default.
    const bool told = script(facts.language) || facts.language == "python";
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto spec = facts.str(imports.spec[i]);
        out.star = out.star || spec.ends_with('*');
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto bound = facts.str(imports.bound_names[at]);
            out.star = out.star || bound == "*" || bound == ".";
            if (bound == name) {
                out.from.push_back(spec);
                if (!told || exported_as(facts, at) == name) {
                    out.taken.push_back(spec);
                }
            }
        }
    }
    return out;
}

std::string_view directory(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// What an import calls the file `path` by: `new` for `bay/new.ts`, `bay` for `bay/index.ts`.
std::string module_name(std::string_view path) {
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    const auto stem = file.substr(0, file.find('.'));
    const bool whole = stem == "index" || stem == "__init__" || stem == "mod";
    const auto around = directory(path);
    return std::string(whole ? around.substr(around.rfind('/') + 1) : stem);
}

/// Whether `receiver` is the module of OCaml that the file `path` is, `Desk` of `desk.ml`, which no
/// import says, or one that `in` makes of it: `module D = Desk`.
bool ocaml_module(const Writer& in, std::string_view receiver, std::string_view path) {
    auto module = module_name(path);
    if (!module.empty() && module.front() >= 'a' && module.front() <= 'z') {
        module.front() = static_cast<char>(module.front() - 'a' + 'A');
    }
    if (module.empty() || indexer::has_word(receiver, module)) {
        return !module.empty();
    }
    const auto& defs = in.facts.defs;
    const auto root = indexer::first_part(receiver);
    bool made = false;
    for (std::uint32_t d = 0; !made && d < defs.size(); ++d) {
        made = defs.kind[d] == analysis::extract::DefKind::module &&
               in.facts.str(defs.name[d]) == root;
    }
    return made && indexer::has_word(in.text, module);
}

} // namespace

std::vector<std::string_view> modules_of(const FileFacts& facts, std::string_view name) {
    return bound_in(facts, name).from;
}

MayMean::MayMean(Service& service, const Symbol& symbol, const indexer::IndexSnapshot& snap,
                 const std::stop_token& stop)
    : service_(service), symbol_(symbol), snap_(snap), stop_(stop) {
    const FileFacts* facts = nullptr;
    std::uint32_t def = symbol.def;
    if (symbol.view && def != kNone) {
        facts = &symbol.view->facts(stop);
        const auto& path = symbol.view->path();
        const auto hit = path ? service.folders().locate(*path) : std::nullopt;
        path_ = hit ? hit->relative : std::string();
    } else if (symbol.snap && symbol.row != kNoRow) {
        const auto& record = *symbol.snap->files()[symbol.snap->row_file(symbol.row)];
        facts = &record.extracted->facts();
        def = symbol.snap->row_def(symbol.row);
        path_ = record.path;
    }
    if (facts != nullptr) {
        const auto kind = facts->defs.kind[def];
        facts_ = facts;
        def_ = def;
        language_ = facts->language;
        package_ = facts->package;
        member_ = analysis::extract::is_member(*facts, def);
        nested_ = facts->defs.parent[def] != kNone;
        type_ = analysis::extract::names_type(kind);
        of_values_ = indexer::had_by_values(language_, analysis::graph::node_kind(kind));
    }
    words_ = std::make_unique<indexer::WorkspaceWords>(
        snap, symbol.folder ? symbol.folder->root : std::filesystem::path{}, language_);
}

bool MayMean::is_as_meant(std::optional<bool> method) const {
    return facts_ == nullptr || detail::is_as_meant(*facts_, def_, method);
}

bool MayMean::names_its_file(const std::vector<std::string_view>& modules) const {
    const auto file = module_name(path_);
    return std::ranges::any_of(modules, [&](std::string_view module) {
        return !file.empty() && indexer::has_word(module, file);
    });
}

bool MayMean::here(const Writer& in, const std::vector<std::string_view>& modules) {
    const auto& language = in.facts.language;
    return std::ranges::any_of(modules, [&](std::string_view module) {
        // `java.util.Till` is no `shop.Till`, though it ends in what the file is called.
        const bool whole = !package_.empty() && indexer::says_whole_names(language);
        if (whole ? in_its_package(module) : names_its_file({module})) {
            return true;
        }
        const bool outside = words_->outside(module, language);
        if (outside || !script(language)) {
            return !outside;
        }
        const auto [known, fresh] = found_.try_emplace(
            {std::string(directory(in.ctx.relative)), std::string(module)}, false);
        if (fresh) { // `./till.css` is no module, and may not be there
            const std::array<std::string_view, 1> one{module};
            known->second = !module_files(service_, in.ctx, one, stop_).front().empty();
        }
        return known->second;
    });
}

bool MayMean::bare(const Writer& in) {
    const auto& receivers = in.rules.receivers;
    if (member_) {
        return receivers.implicit_self; // of a base that is not known
    }
    const auto bound = bound_in(in.facts, symbol_.name);
    const auto unseen = receivers.unseen_names;
    if (!script(in.facts.language) && unseen != UnseenNames::es_module &&
        unseen != UnseenNames::module) {
        return bound.star || bound.from.empty() || here(in, bound.from);
    }
    return bound.star || names_its_file(bound.from) || here(in, bound.taken) ||
           (receivers.directory_package && directory(in.ctx.relative) == directory(path_));
}

bool MayMean::names_a_root(std::string_view root, const Behind& what, std::string_view language) {
    if (what.path) { // `::run()`, `crate::shop::run()`
        return root.empty() ||
               (language == "rust" && (root == "self" || root == "super" || root == "crate"));
    }
    // What `exports.run` is given is the text's own.
    return (script(language) || language == "python") && indexer::module_word(root) &&
           root != "exports" && root != "module";
}

bool MayMean::behind(const Writer& in, const Behind& what) {
    const auto& language = in.facts.language;
    const auto root = indexer::first_part(what.receiver);
    if (of_values_ || names_a_root(root, what, language)) {
        return true;
    }
    if (nested_) {
        return true;
    }
    if (own_word(what.receiver, language) || indexer::base_word(what.receiver, language)) {
        return false; // a member, of the type there
    }
    if (const auto bound = bound_in(in.facts, root); !bound.from.empty()) {
        return here(in, bound.from);
    }
    if (calls_a_module(in, root) || in_its_package(what.receiver)) {
        return true;
    }
    if (what.path) {
        // `std::run()` is not, but for what a std.rs has.
        return names_its_file({root}) ||
               (!words_->outside_name(root, language) && here(in, {root}));
    }
    if (scope_named(indexer::last_part(what.receiver))) {
        return true;
    }
    if (script(language)) {
        return holds_the_module(in);
    }
    if (indexer::module_is_value(language)) {
        return (!in.before && !of_a_type_too(in.facts)) || holds_the_module(in);
    }
    return language == "ocaml" && ocaml_module(in, what.receiver, path_);
}

bool MayMean::calls_a_module(const Writer& in, std::string_view root) {
    const auto& imports = in.facts.imports;
    // Of an `#include` nothing in the code has the name.
    if (root.empty() || root == "?" || script(in.facts.language) ||
        indexer::speech(in.facts.language) == indexer::speech("c")) {
        return false;
    }
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto span = imports.range[i].bytes;
        if (imports.bound_count[i] == 0 && imports.reexport[i] == 0 && span.end <= in.text.size() &&
            indexer::has_word(in.text.substr(span.begin, span.end - span.begin), root) &&
            here(in, {in.facts.str(imports.spec[i])})) {
            return true;
        }
    }
    return false;
}

bool MayMean::in_its_package(std::string_view path) const {
    if (package_.empty() || path.empty()) {
        return false;
    }
    const std::string_view package = package_;
    return path == package || (path.starts_with(package) && path[package.size()] == '.') ||
           (package.ends_with(path) && package[package.size() - path.size() - 1] == '.');
}

bool MayMean::scope_named(std::string_view name) const {
    const auto& t = snap_.symbols();
    bool found = false;
    for_same_name_rows(snap_, name, language_, [&](Row row) {
        found = t.kind[row] == analysis::graph::NodeKind::module ||
                analysis::graph::names_type(t.kind[row]);
        return !found;
    });
    return found;
}

bool MayMean::of_a_type_too(const FileFacts& facts) {
    bool any = indexed_member_.value_or(false);
    if (!indexed_member_) {
        const auto& t = snap_.symbols();
        for_same_name_rows(snap_, symbol_.name, language_, [&](Row row) {
            const Row type = t.parent[row];
            any = type != kNoRow && analysis::graph::names_type(t.kind[type]);
            return !any;
        });
        indexed_member_ = any;
    }
    for (std::uint32_t d = 0; !any && d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == symbol_.name &&
            analysis::extract::in_class(facts, d)) {
            return true;
        }
    }
    return any;
}

bool MayMean::holds_the_module(const Writer& in) {
    const auto& imports = in.facts.imports;
    // `(await import('./till')).run()`, `m = require('./till')`; of `import './till'` the code has
    // nothing.
    const auto loads = [&](std::uint32_t import) {
        const auto begin = std::min<std::size_t>(imports.range[import].bytes.begin, in.text.size());
        return imports.bound_count[import] == 0 && imports.reexport[import] == 0 &&
               ((imports.conditional[import] & Imports::kCalled) != 0 ||
                !in.text.substr(begin).starts_with("import"));
    };
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto spec = in.facts.str(imports.spec[i]);
        if (loads(i) && may_export(in, spec)) {
            return true;
        }
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto item = exported_as(in.facts, at);
            const bool whole =
                item.empty() || item == analysis::extract::kWholeModule || item == "default";
            // `from app import till` takes a file by its name.
            const bool its = whole ? names_its_file({spec})
                                   : in.facts.language == "python" && names_its_file({item});
            if (its && indexer::has_value(in.text, in.facts.str(imports.bound_names[at]),
                                          imports.range, in.facts.language)) {
                return true;
            }
        }
    }
    return false;
}

bool MayMean::held_by_a_file() {
    const auto file = snap_.file_index(path_);
    return file && words_->hands_on(*file);
}

bool MayMean::may_export(const Writer& in, std::string_view spec) {
    if (!script(in.facts.language)) {
        return names_its_file({spec});
    }
    const auto found = exported_by(service_, in.ctx, spec, symbol_.name, stop_);
    return found.targets.empty() ? !found.outside && names_its_file({spec})
                                 : std::ranges::any_of(found.targets, [&](const Symbol& each) {
                                       return same_definition(each, symbol_);
                                   });
}

} // namespace ulsp::lsp::detail
