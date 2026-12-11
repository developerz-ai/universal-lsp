#include "analysis/resolve/jvm_source_roots.hpp"
#include "lsp/type_imports.hpp"

#include <set>
#include <utility>

namespace ulsp::lsp::detail {

using analysis::resolve::FileId;
using analysis::resolve::FileSet;

TypeImport jvm_import(Service& service, const Context& ctx, std::string_view spec, std::string_view,
                      const std::stop_token& stop) {
    TypeImport found;
    if (!ctx.snap || !ctx.folder) {
        return found;
    }
    const auto name = spec.substr(spec.rfind('.') + 1);

    struct Match {
        std::string path;
        std::vector<Symbol> symbols;
    };

    std::vector<Match> matches;
    const auto append = [&](const ViewPtr& view, std::optional<FileId> file,
                            std::string_view path) {
        const auto& facts = view->facts(stop);
        Match match{.path = std::string(path), .symbols = {}};
        for (std::uint32_t def = 0; def < facts.defs.size() && !stop.stop_requested(); ++def) {
            if (facts.str(facts.defs.name[def]) == name &&
                indexer::qualified_jvm_type(facts, def) == spec) {
                const auto row = file ? indexed_row(*ctx.snap, *file, facts, def) : kNoRow;
                match.symbols.push_back(
                    {ctx.folder, ctx.snap, row, view, def, true, std::string(name)});
            }
        }
        if (!match.symbols.empty()) {
            matches.push_back(std::move(match));
        }
    };
    std::set<FileId> visited;
    for (const auto& view : service.documents().all()) {
        const auto& path = view->path();
        if (!path || !view->language() || !jvm(view->language()->id())) {
            continue;
        }
        const auto target = service.folders().locate(*path);
        if (target && target->folder == ctx.folder) {
            const auto file = ctx.snap->file_index(target->relative);
            if (file) {
                visited.insert(*file);
            }
            append(view, file, target->relative);
        }
    }
    for (const auto row : ctx.snap->exact_jvm_type(spec)) {
        if (stop.stop_requested()) {
            break;
        }
        const auto file = ctx.snap->row_file(row);
        if (visited.insert(file).second) {
            const auto& path = ctx.snap->files()[file]->path;
            if (const auto view = source_view(service, ctx, path)) {
                append(view, file, path);
            }
        }
    }

    // Skip jvm_source_roots restriction for now - requires FileSet from analysis
    // analysis::resolve::jvm_source_roots(FileId{0}, FileSet{})
    //     .restrict(
    //         matches, [](const Match& match) -> std::string_view { return match.path; },
    //         language == "java");
    for (auto& match : matches) {
        for (auto& symbol : match.symbols) {
            found.targets.push_back(std::move(symbol));
        }
    }
    return found;
}

} // namespace ulsp::lsp::detail