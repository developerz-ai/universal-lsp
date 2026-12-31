#include "paths.hpp"
#include "rust_tree.hpp"

#include <utility>

namespace ulsp::analysis::resolve {
using extract::DefKind;
using extract::FileFacts;
using extract::kNone;

namespace {

bool moved(const FileFacts& facts, std::uint32_t def) {
    return (facts.defs.modifiers[def] & extract::modifier::relocated) != 0;
}

/// One out-of-line declaration and the inline modules around it.
class Declaration {
public:
    Declaration(const FileFacts& facts, std::uint32_t def) : facts_(facts) {
        for (auto up = def; up != kNone; up = facts.defs.parent[up]) {
            modules_.push_back(up);
        }
    }

    bool relocated() const { return moved(facts_, modules_.front()); }

    bool beside(bool root, std::string_view path) const {
        return root || paths::basename(path) == "mod.rs" || moved(facts_, modules_.back());
    }

    void targets(std::string_view from, const auto& add) const {
        const auto& defs = facts_.defs;
        std::string place(from);
        for (auto at = modules_.rbegin(); at != modules_.rend(); ++at) {
            const auto name =
                moved(facts_, *at) ? facts_.receiver_of(*at) : facts_.str(defs.name[*at]);
            if (defs.kind[*at] != DefKind::module || name.empty()) {
                return;
            }
            const auto below = paths::join(place, name);
            if (!below) {
                return; // out of the workspace
            }
            place = *below;
        }
        if (relocated()) {
            add(place);
        } else {
            add(place + ".rs");
            add(place + "/mod.rs");
        }
    }

private:
    const FileFacts& facts_;
    std::vector<std::uint32_t> modules_;
};

enum class Mount : std::uint8_t { plain, path, either };
using Need = std::pair<FileId, Mount>;

struct Incoming {
    Mount mode;
    Need owner;
};

/// Prove the file-stem layout with a plain declaration on a chain from a root. An ordinary
/// owner's own layout in that chain depends on how it is mounted, not just on its filename.
bool has_plain_mount(RustTree& tree, RustFiles& files, FileId file) {
    std::map<FileId, std::vector<Incoming>> incoming;
    std::vector<std::string> directories;
    std::set<std::string> indexed;
    const auto discover = [&](std::string_view path) {
        for (auto dir = paths::dirname(path);; dir = paths::dirname(dir)) {
            if (!indexed.emplace(dir).second) {
                break;
            }
            directories.emplace_back(dir);
            if (dir.empty()) {
                break;
            }
        }
    };
    // A path declaration can leave its owner's directory. Follow those targets as well
    // as their ancestors, so a chain through a sibling directory is indexed too.
    discover(files.path(file));
    while (!directories.empty()) {
        const auto dir = std::move(directories.back());
        directories.pop_back();
        for (const auto owner : files.crates().sources_in(dir)) {
            const auto* const facts = files.facts(owner);
            const auto from = files.path(owner);
            const bool root = tree.is_root(owner);
            for (std::uint32_t d = 0; facts != nullptr && d < facts->defs.size(); ++d) {
                if (!rust_out_of_line(*facts, d)) {
                    continue;
                }
                const Declaration declaration(*facts, d);
                const auto mode = declaration.relocated() ? Mount::path : Mount::plain;
                const auto add = [&](std::string_view base, Mount need) {
                    declaration.targets(base, [&](const std::string& path) {
                        if (const auto child = files.file(path); child && *child != owner) {
                            incoming[*child].push_back({mode, {owner, need}});
                            discover(path);
                        }
                    });
                };
                const bool beside = declaration.beside(root, from);
                add(dir, beside ? Mount::either : Mount::path);
                if (!beside) {
                    add(paths::without_extension(from), Mount::plain);
                }
            }
        }
    }

    // Do not use roots() or parents_of(): the former is capped, and both can be in the
    // middle of filling their caches when files_of() is called.
    std::vector<Need> pending{{file, Mount::plain}};
    std::set<Need> seen{pending.back()};
    while (!pending.empty()) {
        const auto [child, mode] = pending.back();
        pending.pop_back();
        if (tree.is_root(child)) {
            if (mode == Mount::either) {
                return true;
            }
            continue;
        }
        if (const auto found = incoming.find(child); found != incoming.end()) {
            for (const auto& edge : found->second) {
                if ((mode == Mount::either || mode == edge.mode) &&
                    seen.insert(edge.owner).second) {
                    pending.push_back(edge.owner);
                }
            }
        }
    }
    return false;
}

} // namespace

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
    const Declaration declaration(*files_.facts(file), def);
    const auto path = files_.path(file);
    const bool beside = declaration.beside(is_root(file), path);
    const bool relocated = !beside && named_by_path(file);
    std::set<RustItem> out;
    const auto add = [&](const std::string& target) {
        if (const auto found = files_.file(target)) {
            out.emplace(*found, kNone);
        }
    };
    if (!relocated || has_plain_mount(*this, files_, file)) {
        declaration.targets(beside ? paths::dirname(path) : paths::without_extension(path), add);
    }
    if (relocated) {
        declaration.targets(paths::dirname(path), add);
    }
    return out;
}

} // namespace ulsp::analysis::resolve
