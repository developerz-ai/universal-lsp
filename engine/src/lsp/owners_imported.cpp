// What the imports of a file bring to the names in it (owners.hpp): of a buffer by its own text,
// and else by the edges that the index has of them.
#include "analysis/extract/block_scopes.hpp"
#include "engine/index/queries.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "lsp/files_now.hpp"
#include "lsp/import_names.hpp"
#include "lsp/imported.hpp"
#include "lsp/module_exports.hpp"
#include "lsp/owners.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

using analysis::extract::DefKind;
using analysis::graph::EdgeKind;
namespace modifier = analysis::extract::modifier;

namespace {

/// The name of a module's file, or of its directory where the file only stands for it.
bool is_module_file(std::string_view path, std::string_view name) {
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    return file.substr(0, file.find('.')) == name ||
           directory_of(path).substr(directory_of(path).rfind('/') + 1) == name;
}

/// Whether the script of `facts` says what it exports, as ECMAScript has it. CommonJS may hand out
/// any of its own: `module.exports = { open }`.
bool says_exports(const FileFacts& facts) {
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.parent[d] == kNone && (defs.modifiers[d] & modifier::exported) != 0 &&
            analysis::extract::given_to(facts, d).empty()) {
            return true;
        }
    }
    return std::ranges::any_of(facts.imports.reexport, [](auto each) { return each != 0; }) ||
           std::ranges::any_of(facts.namespace_aliases->name, [&](const auto& name) {
               return facts.str(name) != analysis::extract::kExports;
           });
}

/// Whether the script `text`, which says `facts`, takes from others as ECMAScript has it: then it
/// is a module, which hands out nothing where it exports nothing. Not beside `module.exports = {
/// open }` or `export = open`, which a compiler makes of the one what the other has.
bool takes_as_a_module(const FileFacts& facts, std::string_view text) {
    if (indexer::has_word(text, "exports") || text.find("export =") != std::string_view::npos) {
        return false;
    }
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto begin = imports.range[i].bytes.begin;
        if ((imports.conditional[i] & analysis::extract::Imports::kCalled) == 0 &&
            begin < text.size() && text.substr(begin).starts_with("import")) { // no `require()`
            return true;
        }
    }
    return false;
}

/// Whether `import * as shop` has `def` of such a one by its own name; `defaults`: what
/// `export default` declares there, which it has as `shop.default`.
bool exports(const FileFacts& facts, std::uint32_t def,
             const std::vector<std::uint32_t>& defaults) {
    if ((facts.defs.modifiers[def] & modifier::exported) != 0) {
        return !std::ranges::binary_search(defaults, def);
    }
    const auto& clauses = *facts.namespace_aliases; // `export { open }`
    const auto name = facts.str(facts.defs.name[def]);
    for (std::size_t c = 0; c < clauses.size(); ++c) {
        if (facts.str(clauses.name[c]) == name && facts.str(clauses.target[c]) == name) {
            return true;
        }
    }
    return false;
}

} // namespace

std::optional<Context> Owners::written_in(const Source& from) const {
    if (from.view == here_.view) {
        return ctx_;
    }
    Context out = ctx_;
    out.file = from.file;
    if (from.file) {
        out.relative = ctx_.snap->files()[*from.file]->path;
        return out;
    }
    const auto& path = from.view->path();
    const auto hit = path ? service_.folders().locate(*path) : std::nullopt;
    if (!hit || hit->folder != ctx_.folder) {
        return std::nullopt;
    }
    out.relative = hit->relative;
    return out;
}

std::vector<Symbol> Owners::taken(const Source& from, std::uint32_t import, std::string_view name) {
    const FileFacts& facts = *from.facts;
    const auto there = written_in(from);
    std::vector<Symbol> out;
    if (!there) {
        return out;
    }
    const Context& ctx = *there;
    if (indexer::says_whole_names(facts.language)) {
        for (const Row row : indexer::named_whole(*ctx.snap, name, facts.language,
                                                  facts.str(facts.imports.spec[import]))) {
            out.push_back(symbol_for_row(service_, ctx.folder, ctx.snap, row, true, stop_));
        }
        return out;
    }
    // Where the statement writes the name; the module may be called so too.
    const std::string_view text = from.view->text();
    const auto range = facts.imports.range[import].bytes;
    for (auto at = text.find(name, range.begin); at < range.end && out.empty();
         at = text.find(name, at + 1)) {
        const auto begin = static_cast<std::uint32_t>(at);
        const Cursor cursor{Cursor::Kind::word,
                            kNone,
                            std::string(name),
                            begin,
                            begin + static_cast<std::uint32_t>(name.size()),
                            kNone};
        out = imported(service_, ctx, *from.view, cursor, stop_).value_or(std::vector<Symbol>{});
    }
    return out;
}

std::optional<Declared> Owners::behind_import(std::string_view first, std::string_view path,
                                              const Source& from, Wanted wanted) {
    const auto bound = binding(*from.facts, first);
    if (!bound || givers(*from.facts, first).size() > 1) {
        return std::nullopt;
    }
    auto rest = path.substr(first.size());
    rest.remove_prefix(std::min(rest.find_first_not_of(kSeparators), rest.size()));
    std::vector<Declared> found;
    if (script(from.facts->language)) { // through whatever the module hands on
        const auto there = written_in(from);
        const auto original = bound->by_default ? std::string_view("default") : bound->original;
        const auto wants =
            original.empty() ? std::string(rest) : std::string(original) + "." + std::string(rest);
        const auto spec = from.facts->str(from.facts->imports.spec[bound->import]);
        for (const Symbol& each : there ? exported_by(service_, *there, spec, wants, stop_).targets
                                        : std::vector<Symbol>{}) {
            if (auto its = declared(each)) {
                found.push_back(std::move(*its));
            }
        }
    } else {
        auto around = path;
        const auto name = take_last(around);
        found = around == first ? exported(first, from) : std::vector<Declared>{};
        if (const auto owner = found.empty() ? named(around, from) : std::nullopt) {
            found = members(*owner);
        }
        std::erase_if(found, [&](const Declared& each) { return each.name() != name; });
    }
    std::erase_if(found, [&](const Declared& each) { return !wanted(each.kind()); });
    return found.size() == 1 ? std::optional(std::move(found.front())) : std::nullopt;
}

std::vector<Declared> Owners::exported(std::string_view name, const Source& from) {
    std::vector<Declared> out;
    const auto bound = binding(*from.facts, name);
    if (!bound || !bound->original.empty() || !ctx_.snap || (!from.file && !from.view)) {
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
    std::vector<ViewPtr> documents; // those that the index has not
    std::set<std::string, std::less<>> directories;
    const auto given = rewritten(from) ? givers(*from.facts, name) : std::vector<std::uint32_t>{};
    if (given.size() > 1 || (from.view != nullptr && !stands(snap, from, name, *bound))) {
        for (const auto import : given) {
            for (const Symbol& each : taken(from, import, name)) {
                if (each.module != kNone) {
                    files.insert(each.module);
                    directories.emplace(directory_of(snap.files()[each.module]->path));
                } else if (each.view != nullptr && is_whole(each) &&
                           std::ranges::find(documents, each.view) == documents.end()) {
                    const auto there = written_in({&each.view->facts(stop_), {}, each.view});
                    directories.emplace(there ? directory_of(there->relative) : "");
                    documents.push_back(each.view);
                }
            }
        }
    } else if (from.file) {
        for (const auto& edge : snap.graph().out(snap.file_node(*from.file))) {
            const auto file = snap.graph().ref(edge.node).file;
            const std::string_view path = snap.files()[file]->path;
            if (edge.kind == EdgeKind::imports && indexer::certain(edge) &&
                is_module_file(path, module)) {
                files.insert(file);
                directories.emplace(directory_of(path));
            }
        }
    }
    const auto* language_rules = rules(from);
    const bool package = language_rules != nullptr && language_rules->receivers.directory_package;
    std::vector<Source> modules;
    modules.reserve(files.size() + documents.size());
    for (const auto file : files) {
        modules.push_back(source(file));
    }
    for (const ViewPtr& document : documents) {
        modules.push_back({&document->facts(stop_), std::nullopt, document});
    }
    if (modules.empty() || directories.size() > 1 || (modules.size() > 1 && !package)) {
        return out;
    }
    const auto takes = [&](const Source& in) {
        const auto there = written_in(in);
        const auto view = in.view != nullptr ? in.view
                          : there            ? source_view(service_, *there, there->relative)
                                             : nullptr;
        // All that is at the top of a `kit.d.ts` is exported.
        return view && there && there->relative.find(".d.") == std::string::npos &&
               takes_as_a_module(view->facts(stop_), view->text());
    };
    for (const Source& in : modules) {
        const bool said = !bound->by_default && script(in.facts->language) &&
                          (says_exports(*in.facts) || takes(in));
        const auto defaults = said ? in.facts->declared_defaults() : std::vector<std::uint32_t>{};
        for (std::uint32_t d = 0; d < in.facts->defs.size(); ++d) {
            const auto kind = in.facts->defs.kind[d];
            if (in.facts->defs.parent[d] == kNone && kind != DefKind::section &&
                kind != DefKind::route && kind != DefKind::method &&
                (!said || exports(*in.facts, d, defaults))) {
                out.push_back({in, d});
            }
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
