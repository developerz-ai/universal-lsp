#include "rust_tree.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::FileFacts;
using extract::kNone;

namespace {

/// Modules in one another, and folders: nobody nests so many.
constexpr int most = 64;

bool root_name(std::string_view base) {
    return base == "lib.rs" || base == "main.rs";
}

/// The innermost module around each place of a file, given in the order they stand in.
class ModulesAround {
public:
    explicit ModulesAround(const extract::Defs& defs) : defs_(defs) {}

    std::uint32_t at(std::uint32_t place) {
        for (; next_ < defs_.size() && defs_.range[next_].bytes.begin <= place; ++next_) {
            if (defs_.kind[next_] == DefKind::module) {
                open_.push_back(next_);
            }
        }
        while (!open_.empty() && defs_.range[open_.back()].bytes.end <= place) {
            open_.pop_back();
        }
        return open_.empty() ? kNone : open_.back();
    }

private:
    const extract::Defs& defs_; // in document order too
    std::vector<std::uint32_t> open_;
    std::uint32_t next_ = 0;
};

} // namespace

bool rust_out_of_line(const FileFacts& facts, std::uint32_t def) {
    return facts.defs.kind[def] == DefKind::module &&
           facts.defs.signature[def].end == facts.defs.range[def].bytes.end;
}

std::optional<FileId> RustTree::at(std::string_view dir, std::string_view base) {
    const auto path = paths::join(dir, base);
    return path ? files_.file(*path) : std::nullopt;
}

bool RustTree::is_root(FileId file) const {
    const auto path = files_.path(file);
    return files_.crates().packaged(path) ? files_.crates().is_root(file)
                                          : root_name(paths::basename(path));
}

/// The files whose modules lie in `dir`.
std::vector<FileId> RustTree::owners_in(std::string_view dir) {
    auto out = files_.crates().roots_in(dir);
    for (const std::string_view base : {"mod.rs", "lib.rs", "main.rs"}) {
        const auto file = at(dir, base);
        if (file && std::ranges::find(out, *file) == out.end()) {
            out.push_back(*file);
        }
    }
    if (const auto file = dir.empty() ? std::nullopt : files_.file(std::string(dir) + ".rs")) {
        out.push_back(*file);
    }
    return out;
}

const std::vector<FileId>& RustTree::roots(FileId file) {
    const auto [known, fresh] = roots_.try_emplace(file);
    if (!fresh) {
        return known->second;
    }
    // Up from `mod` to `mod`, and not by the folders: lib.rs and main.rs lie in one.
    std::set<FileId> out;
    std::set<RustItem> seen{{file, kNone}};
    for (auto next = seen; !next.empty() && seen.size() < most;) {
        std::set<RustItem> up;
        for (const auto [each, def] : next) {
            if (is_root(each)) {
                out.insert(each);
                continue;
            }
            for (const auto parent : parents_of(each)) {
                if (seen.insert({parent.first, kNone}).second) {
                    up.emplace(parent.first, kNone);
                }
            }
        }
        next = std::move(up);
    }
    return known->second = {out.begin(), out.end()};
}

std::set<RustItem> RustTree::above(const std::set<RustItem>& modules) {
    std::set<RustItem> out;
    for (const auto [file, def] : modules) {
        const auto* const facts = files_.facts(file);
        if (def == kNone) {
            const auto& parents = parents_of(file);
            out.insert(parents.begin(), parents.end());
        } else if (facts != nullptr) {
            auto up = facts->defs.parent[def];
            while (up != kNone && facts->defs.kind[up] != DefKind::module) {
                up = facts->defs.parent[up];
            }
            out.emplace(file, up);
        }
    }
    return out;
}

bool RustTree::inside(RustItem module, RustItem around) {
    std::set<RustItem> at{module};
    for (int i = 0; i < most && !at.empty(); ++i) {
        if (at.contains(around)) {
            return true;
        }
        at = above(at);
    }
    return false;
}

const RustTree::Declared& RustTree::declared_in(FileId file) {
    const auto [known, fresh] = declared_.try_emplace(file);
    const auto* const facts = fresh ? files_.facts(file) : nullptr;
    for (std::uint32_t d = 0; facts != nullptr && d < facts->defs.size(); ++d) {
        if (!rust_out_of_line(*facts, d)) {
            continue;
        }
        for (const auto [each, _] : files_of(file, d)) {
            if (each != file) {
                known->second[each].emplace(file, facts->defs.parent[d]);
            }
        }
    }
    return known->second;
}

const RustTree::Declared& RustTree::declared_for(std::string_view dir, bool beside) {
    const auto [known, fresh] = folders_.try_emplace({std::string(dir), beside});
    if (fresh) {
        for (const auto by : beside ? files_.crates().sources_in(dir) : owners_in(dir)) {
            for (const auto& [file, modules] : declared_in(by)) {
                known->second[file].insert(modules.begin(), modules.end());
            }
        }
    }
    return known->second;
}

/// The modules that a `mod till;` for the file is in.
const std::set<RustItem>& RustTree::parents_of(FileId file) {
    const auto [known, fresh] = parents_.try_emplace(file);
    if (!fresh || is_root(file)) {
        return known->second;
    }
    auto& out = known->second;
    const auto look = [&](const Declared& declared) {
        if (const auto found = declared.find(file); found != declared.end()) {
            out = found->second;
        }
    };
    const auto path = files_.path(file);
    const auto here = paths::dirname(path);
    auto dir = paths::basename(path) == "mod.rs" ? paths::dirname(here) : here;
    for (int i = 0; i < most && out.empty(); ++i) { // `mod a { mod till; }` is in a/till.rs
        look(declared_for(dir, false));
        if (dir.empty()) {
            break;
        }
        dir = paths::dirname(dir);
    }
    if (out.empty()) { // `#[path = "till_tests.rs"] mod tests;`
        look(declared_for(here, true));
    }
    return out;
}

std::set<RustItem> RustTree::files_of(FileId file, std::uint32_t def) {
    const FileFacts& facts = *files_.facts(file);
    const auto path = files_.path(file);
    const auto here = paths::dirname(path);
    std::set<RustItem> out;
    const auto add = [&](std::string_view dir, std::string_view relative) {
        if (const auto found = at(dir, relative)) {
            out.emplace(*found, kNone);
        }
    };
    if ((facts.defs.modifiers[def] & extract::modifier::relocated) != 0) {
        if (facts.defs.parent[def] == kNone) { // else it is beside the folder of its module
            add(here, facts.receiver_of(def));
        }
        return out;
    }
    std::string below(facts.str(facts.defs.qualified_name[def])); // `a::till`
    for (auto cut = below.find("::"); cut != std::string::npos; cut = below.find("::")) {
        below.replace(cut, 2, "/");
    }
    const auto dir =
        is_root(file) || paths::basename(path) == "mod.rs" ? here : paths::without_extension(path);
    add(dir, below + ".rs");
    add(dir, below + "/mod.rs");
    return out;
}

const std::vector<std::uint32_t>& RustTree::modules_of(FileId file) {
    const auto [known, fresh] = around_.try_emplace(file);
    const auto* const facts = fresh ? files_.facts(file) : nullptr;
    if (facts == nullptr) {
        return known->second;
    }
    ModulesAround modules(facts->defs);
    for (const auto& range : facts->imports.range) {
        known->second.push_back(modules.at(range.bytes.begin));
    }
    return known->second;
}

bool RustTree::in_a_block(const FileFacts& facts, RustItem in, std::uint32_t row) {
    const auto seen = facts.imports.visible[row];
    return !seen.empty() &&
           seen.end != (in.second == kNone ? 0 : facts.defs.range[in.second].bytes.end);
}

std::vector<std::uint32_t> RustTree::uses_in(RustItem in, bool outside) {
    std::vector<std::uint32_t> out;
    const auto& modules = modules_of(in.first);
    const auto* const facts = files_.facts(in.first);
    for (std::uint32_t i = 0; facts != nullptr && i < modules.size(); ++i) {
        if (modules[i] == in.second && !in_a_block(*facts, in, i) &&
            (!outside || facts->imports.reexport[i] != 0 ||
             facts->imports.restriction[i].length != 0)) {
            out.push_back(i);
        }
    }
    return out;
}

bool RustTree::writes_items(RustItem module) {
    const auto [known, fresh] = writers_.try_emplace(module.first);
    const auto* const facts = fresh ? files_.facts(module.first) : nullptr;
    if (facts != nullptr) {
        // As every one of its name in the project does, or nearly every crate's.
        const auto inert = [&](std::string_view name) {
            const auto macros = files_.macros(name);
            return std::ranges::all_of(macros,
                                       [&](const SymRef& macro) {
                                           const auto how =
                                               files_.facts(macro.file)->defs.modifiers[macro.def];
                                           return (how & extract::modifier::inert) != 0;
                                       }) &&
                   (!macros.empty() || extract::rust_known_macro(name));
        };
        ModulesAround modules(facts->defs);
        for (std::size_t i = 0; i < facts->macro_blocks.size(); ++i) {
            const auto at = facts->macro_blocks[i];
            const auto in = at.empty() ? modules.at(at.begin) : kNone; // else in a function
            if (at.empty() && !known->second.contains(in) &&
                !inert(facts->str(facts->macro_names[i]))) {
                known->second.insert(in);
            }
        }
    }
    return known->second.contains(module.second);
}

} // namespace ulsp::analysis::resolve
