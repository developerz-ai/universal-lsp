#include "rust_tree.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "paths.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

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

/// Whether module `def` has a `#[path]`.
bool moved(const FileFacts& facts, std::uint32_t def) {
    return (facts.defs.modifiers[def] & extract::modifier::relocated) != 0;
}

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
    std::set<FileId> out;
    std::set<RustItem> seen{{file, kNone}};
    for (auto next = seen; !next.empty() && seen.size() < most;) {
        std::set<RustItem> up;
        for (const auto& [each, def] : next) {
            if (is_root(each)) {
                out.insert(each);
                continue;
            }
            for (const auto& parent : parents_of(each)) {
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
    for (const auto& [file, def] : modules) {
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
        for (const auto& [each, _] : files_of(file, d)) {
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

bool RustTree::named_by_path(FileId file) {
    for (auto dir = paths::dirname(files_.path(file));; dir = paths::dirname(dir)) {
        const auto [known, fresh] = by_path_.try_emplace(std::string(dir));
        for (const auto by : fresh ? files_.crates().sources_in(dir) : std::vector<FileId>{}) {
            const auto* const facts = files_.facts(by);
            for (std::uint32_t d = 0; facts != nullptr && d < facts->defs.size(); ++d) {
                if (facts->defs.parent[d] == kNone && moved(*facts, d) &&
                    rust_out_of_line(*facts, d)) {
                    if (const auto to = at(dir, facts->receiver_of(d))) {
                        known->second.insert(*to);
                    }
                }
            }
        }
        if (known->second.contains(file)) {
            return true;
        }
        if (dir.empty()) {
            return false;
        }
    }
}

std::set<RustItem> RustTree::files_of(FileId file, std::uint32_t def) {
    const FileFacts& facts = *files_.facts(file);
    const auto& defs = facts.defs;
    const auto path = files_.path(file);
    std::vector<std::uint32_t> modules{def}; // and those around it
    for (auto up = defs.parent[def]; up != kNone; up = defs.parent[up])
        modules.push_back(up);
    const bool beside =
        is_root(file) || paths::basename(path) == "mod.rs" || moved(facts, modules.back());
    std::set<RustItem> out;
    const auto add = [&](const std::string& its) {
        if (const auto found = files_.file(its))
            out.emplace(*found, kNone);
    };
    const auto look = [&](std::string_view from) {
        std::string place(from);
        for (auto at = modules.rbegin(); at != modules.rend(); ++at) {
            const auto name =
                moved(facts, *at) ? facts.receiver_of(*at) : facts.str(defs.name[*at]);
            auto below = paths::join(place, name);
            if (defs.kind[*at] != DefKind::module || name.empty() || !below) {
                return; // which is not told, or out of the workspace
            }
            place = *std::move(below);
        }
        if (moved(facts, def))
            add(place);
        else {
            add(place + ".rs");
            add(place + "/mod.rs");
        }
    };
    const bool relocated = !beside && named_by_path(file);
    // Follow plain mounts iteratively: path-only owners and cycles prove no default layout.
    const auto plain_mount = [&] {
        std::set<FileId> seen{file};
        std::vector<FileId> pending{file};
        while (!pending.empty()) {
            const auto wanted = files_.path(pending.back());
            pending.pop_back();
            for (auto dir = paths::dirname(wanted);; dir = paths::dirname(dir)) {
                for (const auto owner : files_.crates().sources_in(dir)) {
                    const auto* parent = files_.facts(owner);
                    for (std::uint32_t d = 0; parent != nullptr && d < parent->defs.size(); ++d) {
                        if (!rust_out_of_line(*parent, d) || moved(*parent, d))
                            continue;
                        std::string name;
                        auto outer = d;
                        for (auto up = d; up != kNone; up = parent->defs.parent[up]) {
                            outer = up;
                            if (!name.empty())
                                name.insert(0, "/");
                            name.insert(0, moved(*parent, up) ? parent->receiver_of(up)
                                                              : parent->str(parent->defs.name[up]));
                        }
                        const auto from = files_.path(owner);
                        const auto matches = [&](std::string_view at) {
                            const auto target = paths::join(at, name);
                            return target &&
                                   (*target + ".rs" == wanted || *target + "/mod.rs" == wanted);
                        };
                        const bool beside_owner = is_root(owner) ||
                                                  paths::basename(from) == "mod.rs" ||
                                                  moved(*parent, outer);
                        if (matches(paths::dirname(from)) &&
                            (beside_owner || named_by_path(owner)) && !roots(owner).empty())
                            return true;
                        if (!beside_owner && matches(paths::without_extension(from))) {
                            if (!named_by_path(owner) && !roots(owner).empty())
                                return true;
                            if (seen.insert(owner).second)
                                pending.push_back(owner);
                        }
                    }
                }
                if (dir.empty())
                    break;
            }
        }
        return false;
    };
    if (!relocated || plain_mount())
        look(beside ? paths::dirname(path) : paths::without_extension(path));
    if (relocated)
        look(paths::dirname(path));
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

std::span<const std::uint32_t> RustTree::called(FileId file, std::string_view name) {
    const auto* const facts = files_.facts(file);
    if (facts == nullptr) {
        return {};
    }
    const auto its_name = [&](std::uint32_t def) { return facts->str(facts->defs.name[def]); };
    const auto [known, fresh] = by_name_.try_emplace(file);
    auto& rows = known->second;
    if (fresh) {
        rows.resize(facts->defs.size());
        std::iota(rows.begin(), rows.end(), 0U);
        std::ranges::stable_sort(rows, {}, its_name);
    }
    const auto [first, last] = std::ranges::equal_range(rows, name, {}, its_name);
    return {first, last};
}

std::span<const RustTree::Use> RustTree::Uses::of(std::string_view name) const {
    const auto [first, last] = std::ranges::equal_range(
        named, name, {}, [](const Use& use) { return std::string_view(use.first.bound); });
    return {first, last};
}

bool RustTree::handed_on(const FileFacts& facts, std::uint32_t at) {
    const auto& given = *facts.given;
    for (auto call = given.around(at); call != kNone; call = given.outer[call]) {
        const auto path = facts.str(given.macro[call]);
        const auto cut = path.rfind("::");
        const auto crate = cut == std::string_view::npos ? std::string_view{} : path.substr(0, cut);
        const auto name = cut == std::string_view::npos ? path : path.substr(cut + 2);
        const auto macros = files_.macros(name); // as every one of its name in the project does
        if (macros.empty() ? !extract::rust_hands_on_macro(crate, name)
                           : !std::ranges::all_of(macros, [&](const SymRef& macro) {
                                 return files_.facts(macro.file)->called_with(macro.def) ==
                                        extract::kRustHandsOn;
                             })) {
            return false;
        }
    }
    return true;
}

bool RustTree::always(const FileFacts& facts, std::uint32_t def) {
    const auto how = facts.defs.modifiers[def];
    return (how & extract::modifier::conditional) == 0 &&
           ((how & extract::modifier::given) == 0 ||
            handed_on(facts, facts.defs.range[def].bytes.begin));
}

RustTree::Uses RustTree::read(const FileFacts& facts, std::span<const std::uint32_t> rows) {
    Uses out;
    for (const auto row : rows) {
        const auto how = facts.imports.conditional[row];
        const bool conditional =
            how != 0 && (how != extract::Imports::kGiven ||
                         !handed_on(facts, facts.imports.range[row].bytes.begin));
        for (auto& use : read_rust_import(facts, row)) {
            use.conditional = conditional;
            (use.glob ? out.globs : out.named).emplace_back(std::move(use), row);
        }
    }
    std::ranges::stable_sort(out.named, {},
                             [](const Use& use) { return std::string_view(use.first.bound); });
    return out;
}

const RustTree::Uses& RustTree::uses_in(RustItem in, bool outside) {
    const auto [known, fresh] = uses_.try_emplace({in, outside});
    const auto* const facts = fresh ? files_.facts(in.first) : nullptr;
    if (facts != nullptr) {
        const auto& modules = modules_of(in.first);
        std::vector<std::uint32_t> rows;
        for (std::uint32_t i = 0; i < modules.size(); ++i) {
            if (modules[i] == in.second && !in_a_block(*facts, in, i) &&
                (!outside || facts->imports.reexport[i] != 0 ||
                 facts->imports.restriction[i].length != 0)) {
                rows.push_back(i);
            }
        }
        known->second = read(*facts, rows);
    }
    return known->second;
}

const std::vector<RustTree::Block>& RustTree::blocks_of(FileId file) {
    const auto [known, fresh] = blocks_.try_emplace(file);
    const auto* const facts = fresh ? files_.facts(file) : nullptr;
    if (facts == nullptr) {
        return known->second;
    }
    const auto& modules = modules_of(file);
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> rows;
    for (std::uint32_t i = 0; i < modules.size(); ++i) {
        if (in_a_block(*facts, {file, modules[i]}, i)) {
            const auto seen = facts->imports.visible[i];
            rows[{seen.begin, ~seen.end}].push_back(i); // an outer one first
        }
    }
    auto& out = known->second;
    auto around = kNone;
    for (const auto& [at, uses] : rows) {
        const extract::Span span{at.first, ~at.second};
        while (around != kNone && out[around].span.end <= span.begin) {
            around = out[around].outer;
        }
        out.push_back({.span = span,
                       .module = modules[uses.front()],
                       .outer = around,
                       .uses = read(*facts, uses)});
        around = static_cast<std::uint32_t>(out.size() - 1);
    }
    return out;
}

std::vector<std::uint32_t> RustTree::blocks_around(RustItem in, std::uint32_t at) {
    std::vector<std::uint32_t> out;
    const auto& blocks = blocks_of(in.first);
    const auto after = std::ranges::upper_bound(
        blocks, at, {}, [](const Block& block) { return block.span.begin; });
    auto each =
        after == blocks.begin() ? kNone : static_cast<std::uint32_t>(after - blocks.begin()) - 1U;
    for (; each != kNone; each = blocks[each].outer) {
        if (at < blocks[each].span.end && blocks[each].module == in.second) {
            out.push_back(each);
        }
    }
    return out;
}

std::span<const RustTree::Use> RustTree::crates_called(FileId root, std::string_view name) {
    const auto [known, fresh] = crates_.try_emplace(root);
    const auto* const facts = fresh ? files_.facts(root) : nullptr;
    if (facts != nullptr) {
        const auto& modules = modules_of(root);
        std::vector<std::uint32_t> rows;
        for (std::uint32_t i = 0; i < modules.size(); ++i) {
            if (facts->imports.project_wide[i] != 0 && modules[i] == kNone &&
                !in_a_block(*facts, {root, kNone}, i)) { // any other is an item where it stands
                rows.push_back(i);
            }
        }
        known->second = read(*facts, rows);
    }
    return known->second.of(name);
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
