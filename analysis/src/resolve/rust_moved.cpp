// The files of Rust modules that are not where the layout has them: `#[path = "x.rs"]`
// names one, and what that file declares lies beside it, as beside a mod.rs.
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_paths.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;

void RustPaths::moves(FileId file, bool some) {
    if (some) {
        movers_.insert(file);
    } else {
        movers_.erase(file);
    }
}

std::optional<std::string> RustPaths::path_of(const RustSpace& in, std::uint32_t row) {
    const auto written = ws_.records[in.file].rust_path_of(row);
    if (written.empty()) {
        return std::nullopt;
    }
    // From the directory of the file, or of the inline module around it.
    return paths::join(in.inner.empty() ? std::string(paths::dirname(ws_.files.path(in.file)))
                                        : layout_.module_dir(in),
                       written);
}

std::vector<FileId> RustPaths::module_files(const RustSpace& in, std::string_view name) {
    std::vector<FileId> out;
    FlatSet<FileId> known;
    for (const auto& one : module_rows(in, name)) {
        if (known.insert(one.file).second) {
            out.push_back(one.file);
        }
    }
    return out;
}

std::vector<RustPaths::ModuleFile> RustPaths::module_rows(const RustSpace& in,
                                                          std::string_view name) {
    const auto& record = ws_.records[in.file];
    const auto rows = [&](std::string_view module) {
        const auto sid = ws_.strings.find(module);
        return sid ? record.rust_qualified.find(*sid) : std::span<const std::uint32_t>{};
    };
    const auto module = [&](std::uint32_t row) {
        ++ws_.candidates_examined;
        return record.surface().defs.kind[row] == DefKind::module;
    };
    // `#[path = "dir"] mod a { mod b; }` moves the files of the modules in it.
    const auto own = rust_joined(in.inner, name);
    for (auto cut = own.find("::"); cut != std::string::npos; cut = own.find("::", cut + 2)) {
        const auto around = rows(std::string_view(own).substr(0, cut));
        if (!around.empty() && std::ranges::all_of(around, [&](std::uint32_t row) {
                return !module(row) || record.rust_relocated(row);
            })) {
            return {};
        }
    }
    std::vector<ModuleFile> out;
    const auto add = [&](std::optional<FileId> file, std::uint32_t row) {
        if (file) {
            out.push_back({*file, row});
        }
    };
    bool declared = false;
    for (const auto row : rows(own)) {
        if (!module(row) || !rust_out_of_line(record, row)) {
            continue;
        }
        declared = true;
        if (!record.rust_relocated(row)) {
            add(layout_.child(in, name), row);
            add(layout_.child_beside(in, name), row);
        } else if (const auto path = path_of(in, row)) {
            add(ws_.files.find(*path), row);
        }
    }
    if (!declared) {
        add(layout_.child(in, name), kNone);
    }
    return out;
}

void RustPaths::note_below(FileId top, std::string top_dir, Elsewhere& out) {
    // A list, not recursion: a chain of `mod` is as long as the workspace makes it. Each
    // file is on it once.
    std::vector<std::pair<FileId, std::string>> open;
    open.emplace_back(top, std::move(top_dir));
    while (!open.empty()) {
        const auto [file, dir] = std::move(open.back());
        open.pop_back();
        const auto& record = ws_.records[file];
        const auto& facts = record.surface();
        for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
            ++ws_.candidates_examined;
            if (facts.defs.kind[row] != DefKind::module || !rust_out_of_line(record, row) ||
                record.rust_relocated(row)) {
                continue;
            }
            const auto parent = facts.defs.parent[row];
            const RustSpace in{
                file, parent == kNone ? std::string{}
                                      : std::string(facts.str(facts.defs.qualified_name[parent]))};
            auto base = dir;
            for (std::string_view rest = facts.str(facts.defs.qualified_name[row]);
                 !rest.empty();) {
                const auto cut = rest.find("::");
                base += (base.empty() ? "" : "/") + std::string(rest.substr(0, cut));
                rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 2);
            }
            auto child = ws_.files.find(base + ".rs");
            child = child ? child : ws_.files.find(base + "/mod.rs");
            if (!child || out.contains(*child)) {
                continue; // declared already: a file that names one above it ends here too
            }
            out[*child].push_back({in, std::string(facts.str(facts.defs.name[row])), false});
            open.emplace_back(*child, std::move(base));
        }
    }
}

std::span<const RustDeclared> RustPaths::elsewhere(FileId file) {
    if (!elsewhere_) {
        auto& all = elsewhere_.emplace();
        std::vector<std::pair<FileId, RustDeclared>> found;
        for (const auto holder : movers_) {
            const auto& record = ws_.records[holder];
            const RustSpace in{holder, {}};
            for (const auto row : record.rust_moved) {
                const auto path = path_of(in, row);
                if (const auto to = path ? ws_.files.find(*path) : std::nullopt;
                    to && *to != holder) {
                    found.emplace_back(*to, RustDeclared{in,
                                                         std::string(record.surface().str(
                                                             record.surface().defs.name[row])),
                                                         true});
                }
            }
        }
        // By file, whatever order the set gives them in.
        std::ranges::sort(found, {}, [](const auto& f) {
            return std::tuple{f.first, f.second.in, f.second.name};
        });
        for (auto& [to, declared] : found) {
            all[to].push_back(std::move(declared));
        }
        for (const auto& [to, declared] : found) {
            note_below(to, std::string(paths::dirname(ws_.files.path(to))), all);
        }
    }
    const auto known = elsewhere_->find(file);
    return known == elsewhere_->end() ? std::span<const RustDeclared>{} : known->second;
}

} // namespace ulsp::analysis::resolve
