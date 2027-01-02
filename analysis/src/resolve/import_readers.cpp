// Who resolves again when what a file's imports bind has changed.
//
// A lookup made for one file gets into the scope of another at a definition there, which it
// found by its name: it then asks for what that definition's type or a base of that class is
// called. A name that only bodies there use is asked for by nobody else: thousands of files
// call a `join`, and `import { join } from 'node:path'` in one of them is no news to the others.
//
// An import that does not say what it brings may bring any of those: all are asked for.
#include "analysis/extract/type_hints.hpp"
#include "definition_readers.hpp"
#include "imports.hpp"
#include "invalidation.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <cctype>
#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// Words of a text: `Map<string, Item[]>` has three.
template <class F>
void each_word(std::string_view text, F&& f) {
    const auto word = [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return c == '_' || c == '$' || byte >= 0x80 || std::isalnum(byte) != 0;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto from = i;
        while (i < text.size() && word(text[i])) {
            ++i;
        }
        if (i != from) {
            f(text.substr(from, i - from));
        }
    }
}

/// Every word another file may look up in the scope of `facts`, with the definition it got there
/// by: of the type that declares, of what its parameters take (Lookup::taken), of a base of the
/// class.
template <class F>
void each_mention(const extract::FileFacts& facts, F&& f) {
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        each_word(facts.str(defs.type[d]), [&](std::string_view word) { f(word, d); });
        each_word(facts.parameters_of(d), [&](std::string_view word) { f(word, d); });
    }
    const auto& refs = facts.refs;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (const auto cls = refs.enclosing[r];
            refs.context[r] == extract::RefContext::inherit && cls != extract::kNone) {
            each_word(facts.str(refs.name[r]), [&](std::string_view word) { f(word, cls); });
            each_word(facts.str(refs.receiver[r]), [&](std::string_view word) { f(word, cls); });
        }
    }
}

/// What an import says, and the namespace or class it says it in: its name, and which of those of
/// that name. C# opens a namespace as often as it wants, and `using X;` holds in its own block.
struct OpenImport {
    std::string_view spec;
    std::string_view scope;
    std::uint32_t block = 0;

    auto operator<=>(const OpenImport&) const = default;
};

/// The imports that name nothing they bring, each with its first row: C#'s `using X;`,
/// `import x.*`, `require 'x'`, a package's path in Go.
using OpenImports = std::map<OpenImport, std::uint32_t>;

OpenImports open_imports(const extract::FileFacts& facts) {
    OpenImports out;
    const auto& imports = facts.imports;
    const auto& defs = facts.defs;
    std::vector<std::uint32_t> blocks; // of each definition, how many in front of it are called so
    const auto block_of = [&](std::uint32_t def) {
        if (blocks.empty()) {
            FlatMap<std::string_view, std::uint32_t> seen;
            for (std::uint32_t d = 0; d < defs.size(); ++d) {
                blocks.push_back(seen[facts.str(defs.qualified_name[d])]++);
            }
        }
        return blocks[def];
    };
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto count = imports.bound_count[i];
        const auto bound = count == 0 ? std::string_view{}
                                      : facts.str(imports.bound_names[imports.first_bound[i]]);
        if (count != 0 && bound != "." && bound != "*") {
            continue;
        }
        const auto around = extract::definition_at(facts, imports.range[i].bytes.begin);
        OpenImport import{.spec = facts.str(imports.spec[i]), .scope = {}};
        if (around != extract::kNone) {
            import.scope = facts.str(defs.qualified_name[around]);
            import.block = block_of(around);
        }
        out.emplace(import, i);
    }
    return out;
}

/// Whether a declared `type` names something that is defined here.
bool names_ours(Workspace& ws, std::string_view type) {
    bool ours = false;
    each_word(type, [&](std::string_view word) {
        const auto sid = ours ? std::nullopt : ws.strings.find(word);
        ours = ours || (sid && !ws.names.by_name(*sid).empty());
    });
    return ours;
}

/// Whether two of those that both have trade places, and bring something under one name: Go's do,
/// each its package's, and a use means the first.
bool trade_places(Workspace& ws, FileId id, const OpenImports& was, const OpenImports& now) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> both; // where it was, and is
    for (const auto& [import, row] : was) {
        if (const auto at = now.find(import); at != now.end()) {
            both.emplace_back(row, at->second);
        }
    }
    std::ranges::sort(both);
    if (std::ranges::is_sorted(both, {}, &std::pair<std::uint32_t, std::uint32_t>::second)) {
        return false;
    }
    std::map<std::string, std::uint32_t> last; // of each name, where the one before it is now
    return std::ranges::any_of(both, [&](const auto& each) {
        const auto row = each.second;
        const auto brings =
            resolve_statement(ws, ws.records[id], ws.files.path(id), row, nullptr).implicit_binding;
        const auto [at, first] = last.try_emplace(brings, row);
        return !brings.empty() && !first && row < std::exchange(at->second, row);
    });
}

/// Whether an import of `id` that names nothing it brings came or went, and brings something
/// of the workspace's. Of C and C++ also whether one moved: it brings it to what is below.
bool brings_otherwise(Workspace& ws, FileId id, const FileSurface& before,
                      const FileSurface& after) {
    const auto& record = ws.records[id];
    if (before.source == nullptr) {
        return false; // new: every name in it is
    }
    if (c_family(record.language)) {
        return before.include_signature != after.include_signature;
    }
    const auto was = open_imports(before.source->surface());
    const auto now = open_imports(record.surface());
    // `record.imports` is still what the file's text before said (Resolver::upsert).
    const bool resolved = record.imports.size() == before.source->surface().imports.size();
    return std::ranges::any_of(was,
                               [&](const auto& each) {
                                   return !now.contains(each.first) &&
                                          (!resolved ||
                                           !record.imports[each.second].targets.empty());
                               }) ||
           std::ranges::any_of(now,
                               [&](const auto& each) {
                                   return !was.contains(each.first) &&
                                          !resolve_statement(ws, record, ws.files.path(id),
                                                             each.second, nullptr)
                                               .targets.empty();
                               }) ||
           trade_places(ws, id, was, now);
}

} // namespace

std::vector<bool> seen_from_outside(const extract::FileFacts& facts,
                                    std::span<const std::string_view> names) {
    std::vector<bool> out(names.size(), false);
    FlatMap<std::string_view, std::vector<std::size_t>> places;
    for (std::size_t i = 0; i < names.size(); ++i) {
        places[names[i]].push_back(i);
    }
    each_mention(facts, [&](std::string_view word, std::uint32_t) {
        if (const auto at = places.find(word); at != places.end()) {
            for (const auto place : at->second) {
                out[place] = true;
            }
        }
    });
    return out;
}

std::vector<std::uint32_t> module_holders(const extract::FileFacts& facts) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.type[d]).find(extract::kModuleType) != std::string_view::npos) {
            out.push_back(d);
        }
    }
    return out;
}

bool hands_on_module(const extract::FileFacts& facts, std::uint32_t def, std::string_view spec) {
    const auto type = facts.str(facts.defs.type[def]);
    const auto at = type.find(extract::kModuleType);
    return at != std::string_view::npos && type.substr(at).find(spec) != std::string_view::npos;
}

void dependents_of_bindings(Workspace& ws, const extract::FileFacts* before,
                            const extract::FileFacts& after,
                            const std::vector<ImportBinding>& bindings, bool handed_on,
                            FlatSet<FileId>& dirty) {
    const auto readers = [&](std::string_view name, FlatSet<FileId>& out) {
        if (const auto sid = ws.strings.find(name)) {
            ws.reverse.dependents_of_name(*sid, out);
        }
    };
    const auto told = [&](const extract::FileFacts& facts) {
        // What a namespace of Clojure requires is seen in it alone, and no definition has a type.
        return facts.language == "python" || facts.language == "clojure" ||
               DefinitionReaders::of(ws, facts.language);
    };
    if (handed_on || !told(after) || (before != nullptr && !told(*before))) {
        // Others show an import to more than that: C++ to whoever includes the file.
        for (const auto& binding : bindings) {
            readers(std::get<0>(binding), dirty);
            readers(std::get<1>(binding), dirty);
        }
        return;
    }
    /// The names, each with the definitions that have it in their type or bases.
    FlatMap<std::string_view, std::vector<std::string_view>> mentions;
    for (const auto& binding : bindings) {
        mentions.try_emplace(std::get<0>(binding));
    }
    for (const auto* facts : {before, &after}) {
        if (facts == nullptr) {
            continue;
        }
        each_mention(*facts, [&](std::string_view word, std::uint32_t def) {
            if (const auto at = mentions.find(word); at != mentions.end()) {
                at->second.push_back(facts->str(facts->defs.name[def]));
            }
        });
        // Which classes are built on `Till`, wherever they are, is asked by that name
        // (PythonSuper::selves). Of a new file that is told by the names of its bases.
        const auto& refs = facts->refs;
        const bool built = facts->language == "python" && before != nullptr;
        for (std::uint32_t r = 0; built && r < refs.size(); ++r) {
            const auto on = facts->str(refs.receiver[r]);
            if (refs.context[r] == extract::RefContext::inherit) {
                each_word(on.empty() ? facts->str(refs.name[r]) : on, [&](std::string_view word) {
                    if (mentions.contains(word)) {
                        readers(word, dirty);
                    }
                });
            }
        }
    }
    for (const auto& [name, by] : mentions) {
        if (by.empty()) {
            continue;
        }
        FlatSet<FileId> there; // got as far as one of those definitions
        for (const auto definition : by) {
            readers(definition, there);
        }
        FlatSet<FileId> asked;
        readers(name, asked);
        for (const auto file : asked) {
            if (there.contains(file)) {
                dirty.insert(file);
            }
        }
    }
}

/// What such an import brings is in this file's scope, and there its declarations have their
/// bases and their types. Who reads one from another file asked for it by its name, and for
/// what it brought: nobody saw that change.
void dependents_of_open_imports(Workspace& ws, FileId id, const FileSurface& before,
                                const FileSurface& after, FlatSet<FileId>& dirty) {
    if (!brings_otherwise(ws, id, before, after)) {
        return;
    }
    const auto& facts = ws.records[id].surface();
    const auto readers = [&](std::string_view name) {
        if (const auto sid = ws.strings.find(name)) {
            ws.reverse.dependents_of_name(*sid, dirty);
        }
    };
    for (const auto& base : after.bases) {
        readers(std::get<0>(base));
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (!names_ours(ws, facts.str(defs.type[d])) && !names_ours(ws, facts.parameters_of(d))) {
            continue;
        }
        if (defs.parent[d] == extract::kNone) {
            readers(facts.str(defs.name[d]));
        }
        for (auto p = defs.parent[d]; p != extract::kNone; p = defs.parent[p]) {
            readers(facts.str(defs.name[p]));
        }
    }
}

} // namespace ulsp::analysis::resolve
