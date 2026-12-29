// Who resolves again when what a file's imports bind has changed.
//
// A lookup made for one file gets into the scope of another at a definition there, which it
// found by its name: it then asks for what that definition's type or a base of that class is
// called. A name that only bodies there use is asked for by nobody else: thousands of files
// call a `join`, and `import { join } from 'node:path'` in one of them is no news to the others.
#include "analysis/extract/type_hints.hpp"
#include "definition_readers.hpp"
#include "invalidation.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <cctype>
#include <span>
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

std::vector<std::string> python_places(const extract::FileFacts& facts, std::string_view path) {
    std::vector<std::string> out;
    if (facts.language != "python") {
        return out;
    }
    const auto& im = facts.imports;
    const auto& said = facts.literals;
    std::uint32_t d = 0;
    std::uint32_t k = 0;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto begin = im.range[i].bytes.begin;
        std::string line;
        for (; d < facts.defs.size() && facts.defs.range[d].bytes.begin < begin; ++d) {
            if (facts.defs.parent[d] == extract::kNone) {
                line += std::string(facts.str(facts.defs.name[d])) + ' ';
            }
        }
        for (; k < said.size() && said.range[k].bytes.begin < begin; ++k) {
            if (facts.str(said.label[k]) == extract::kGivenValue) {
                line += std::string(facts.str(said.value[k])) + "= ";
            }
        }
        line += im.range[i].start_col == 0 ? "import " : "may import ";
        line += extract::runs_with_module(facts, i) ? "" : "later ";
        line += facts.str(im.spec[i]);
        for (auto name = im.first_bound[i]; name < im.first_bound[i] + im.bound_count[i]; ++name) {
            line += ' ';
            line += facts.str(im.exported_names[name]);
        }
        out.push_back(std::move(line));
    }
    for (std::uint32_t row = 0; paths::stem(path) == "__init__" && row < said.size(); ++row) {
        if (const auto value = facts.str(said.value[row]);
            facts.str(said.label[row]) == extract::kListedName || value == "__all__") {
            out.emplace_back(value); // a star runs the file of that name
        }
    }
    return out;
}

void dependents_of_bindings(Workspace& ws, const extract::FileFacts* before,
                            const extract::FileFacts& after,
                            const std::vector<ImportBinding>& bindings, FlatSet<FileId>& dirty) {
    const auto readers = [&](std::string_view name, FlatSet<FileId>& out) {
        if (const auto sid = ws.strings.find(name)) {
            ws.reverse.dependents_of_name(*sid, out);
        }
    };
    if (!DefinitionReaders::of(ws, after.language) ||
        (before != nullptr && !DefinitionReaders::of(ws, before->language))) {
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

} // namespace ulsp::analysis::resolve
