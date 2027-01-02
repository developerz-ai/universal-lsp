#include "lsp/other_names.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "lsp/ends.hpp"
#include "lsp/files_now.hpp"
#include "lsp/imported.hpp"
#include "lsp/led_files.hpp"
#include "lsp/owners.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::Imports;

/// Whether a module has `symbol` as its own, for an import to take: no member, and nothing that a
/// function declares for itself.
bool of_a_module(const Symbol& symbol, const std::stop_token& stop) {
    if (symbol.row != kNoRow) {
        const auto& table = symbol.snap->symbols();
        const auto up = table.parent[symbol.row];
        return up == kNoRow || table.kind[up] == analysis::graph::NodeKind::module;
    }
    if (!symbol.view || symbol.def == kNone) {
        return false;
    }
    const auto& defs = symbol.view->facts(stop).defs;
    const auto up = defs.parent[symbol.def];
    return up == kNone || defs.kind[up] == DefKind::module;
}

/// Whether module `path` may hand on what is called `name` as its `exported`, another name: a cheap
/// look before its tree is read. What it declares by that name itself is something else. Either it
/// writes `name`, or it has what it hands on from another module. An open text is read as it is.
bool may_hand_on(FilesNow& files, const std::string& path, std::string_view exported,
                 std::string_view name) {
    const auto file = files.at(path);
    if (!file || files.view(*file) != nullptr) {
        return file.has_value();
    }
    const auto& record = *files.snap().files()[*file];
    if (record.is_config()) {
        return false;
    }
    const auto from = handed_on(record.extracted->surface(), exported, true);
    if (from == From{kItself}) {
        return false;
    }
    return !from.empty() || analysis::extract::may_have(record.extracted->beside().words, name);
}

} // namespace

std::string_view spelling(std::string_view name, std::string_view language) {
    constexpr std::string_view sigil = "sigil_";
    if (language == "elixir" && name.starts_with(sigil) && name.size() > sigil.size()) {
        return name.substr(sigil.size());
    }
    return language == "ruby" && name.size() > 1 && name.ends_with('=')
               ? name.substr(0, name.size() - 1)
               : name;
}

bool may_use(std::string_view text, std::string_view name, std::string_view language) {
    return text.find(spelling(name, language)) != std::string_view::npos;
}

bool sets(const FileFacts& facts, std::uint32_t ref) {
    return facts.language == "ruby" &&
           facts.refs.context[ref] == analysis::extract::RefContext::write &&
           facts.refs.receiver[ref].length != 0;
}

bool writes(const FileFacts& facts, std::uint32_t ref, std::string_view name) {
    const auto written = facts.written(ref);
    return written == name || (name.ends_with('=') && name.size() == written.size() + 1 &&
                               name.starts_with(written) && sets(facts, ref));
}

std::set<std::string_view> names_in(const FileFacts& facts, std::string_view name) {
    std::set<std::string_view> out{name};
    const auto& imports = facts.imports;
    const auto count = std::min(imports.bound_names.size(), imports.exported_names.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (facts.str(imports.exported_names[i]) == name) {
            out.insert(facts.str(imports.bound_names[i]));
        }
    }
    return out;
}

std::set<std::string_view> names_of(Asked& ask, const Symbol& symbol,
                                    const std::set<std::string_view>& used) {
    const FileFacts& facts = ask.facts;
    const bool spelled = may_use(ask.view->text(), symbol.name, facts.language);
    auto out = spelled ? names_in(facts, symbol.name) : std::set<std::string_view>{};
    const bool followed = script(facts.language) || facts.language == "python";
    if (used.empty() || !followed || !ask.ctx.snap || !ask.ctx.folder ||
        !of_a_module(symbol, ask.stop)) {
        return out;
    }

    // Those alone whose name is used: a file imports more, and to follow each of them takes as long
    // as the rest of the answer.
    struct Bound {
        std::uint32_t import;
        std::size_t module; // into `rows`
        std::string_view name;
        std::string_view exported;
    };

    const auto& imports = facts.imports;
    std::vector<Bound> asked;
    std::vector<std::uint32_t> rows; // their imports
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i] && imports.reexport[i] == 0; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto bound = facts.str(imports.bound_names[at]);
            const auto said = facts.str(imports.exported_names[at]);
            const bool by_default = (imports.conditional[i] & Imports::kDefault) != 0;
            const auto exported = said.empty() && by_default ? std::string_view("default") : said;
            if (used.contains(bound) && !out.contains(bound) && !exported.empty() &&
                exported != analysis::extract::kWholeModule) {
                if (rows.empty() || rows.back() != i) {
                    rows.push_back(i);
                }
                asked.push_back({i, rows.size() - 1, bound, exported});
            }
        }
    }
    if (asked.empty()) {
        return out;
    }
    const auto modules = imported_files(ask.service, ask.ctx, *ask.view, rows, ask.stop)
                             .value_or(std::vector<std::string>(rows.size()));
    FilesNow files(ask.service, ask.ctx, ask.stop);
    Owners owners(ask.service, ask.view, ask.ctx, ask.stop);
    for (const auto& [import, module, bound, exported] : asked) {
        const auto& path = modules[module];
        if (out.contains(bound) || path.empty() ||
            !may_hand_on(files, path, exported, symbol.name)) {
            continue;
        }
        const auto taken = owners.taken(owners.here(), import, bound);
        if (std::ranges::any_of(
                taken, [&](const Symbol& each) { return same_definition(each, symbol); })) {
            out.insert(bound);
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
