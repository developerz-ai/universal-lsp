#include "lookup.hpp"

#include "imports.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

std::vector<std::string> reexports_of(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] == 0) {
            continue;
        }
        std::string line(facts.str(im.spec[i]));
        for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
            line += '';
            line += facts.str(im.bound_names[im.first_bound[i] + k]);
        }
        out.push_back(std::move(line));
    }
    return out;
}

void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out) {
    constexpr std::uint32_t max_reexport_depth = 8;
    std::vector<FileId> visited;
    const auto walk = [&](const auto& self, std::string_view path, std::string_view lang,
                          const extract::FileFacts& f, std::uint32_t depth) -> void {
        const auto& im = f.imports;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
                out.insert(ws.strings.intern(f.str(im.bound_names[im.first_bound[i] + k])));
            }
            if (im.bound_count[i] != 0 || depth == max_reexport_depth) {
                continue;
            }
            const auto res = resolve_import(
                {.language = lang, .importer = path, .spec = f.str(im.spec[i]), .bound = {}}, ws);
            for (const auto t : res.targets) {
                const auto& target = ws.records[t];
                if (!target.live || std::ranges::find(visited, t) != visited.end()) {
                    continue;
                }
                visited.push_back(t);
                target.exports.for_each_name([&](Sid name) { out.insert(name); });
                self(self, ws.files.path(t), target.language, target.surface(), depth + 1);
            }
        }
    };
    walk(walk, importer, language, facts, 0);
}

} // namespace ulsp::analysis::resolve
