#include "analysis/resolve/python_bound.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::TopBinding;

/// Whether a module, or a statement of it, binds a name.
enum class Binds : std::uint8_t {
    no,
    maybe, // an indented statement, a module that is not here
    surely,
};

class Walk {
public:
    Walk(PythonModules& modules, PythonBound& out) : modules_(modules), out_(out) {}

    Binds module(FileId file, std::string_view name, std::uint32_t at, int depth) {
        const auto* facts = modules_.facts(file);
        if (facts == nullptr || depth == kMost) {
            out_.unseen = true;
            return Binds::maybe;
        }
        // Two modules may hand on each other: what this one has is then on its way.
        const auto key = std::pair{file, std::string(name)};
        if (at == extract::kNone) {
            if (const auto [known, fresh] = asked_.try_emplace(key, Binds::maybe); !fresh) {
                return known->second;
            }
        }
        const auto all = modules_.bindings(file, name);
        const auto in_view = [at](const TopBinding& b) {
            return b.end == extract::kNone || b.end <= at;
        };
        auto has = Binds::no;
        bool defined = false;
        for (const auto& by : all | std::views::reverse | std::views::filter(in_view)) {
            auto binds = Binds::surely;
            if (by.by == TopBinding::By::star) {
                binds = star(file, by.row, name, depth);
            } else if (by.by == TopBinding::By::import) {
                take(file, by.row, facts->str(facts->imports.exported_names[by.name]), depth);
            } else if (!std::exchange(defined, true)) {
                for (const auto& each : all | std::views::filter(in_view)) {
                    if (each.by == TopBinding::By::definition) {
                        out_.defs.push_back({file, each.row});
                    }
                }
                ++out_.things;
            }
            has = std::max(has, by.sure ? binds : std::min(binds, Binds::maybe));
            if (has == Binds::surely) {
                break; // what stands above it was bound before
            }
        }
        if (at == extract::kNone) {
            asked_[key] = has;
        }
        return has;
    }

    void take(FileId file, std::uint32_t row, std::string_view item, int depth) {
        const auto named = modules_.named(file, row, item);
        if (item.empty()) {
            add(named.module);
            if (named.module.empty()) {
                out_.unseen = true;
                out_.open.emplace_back(file, row);
            }
            return;
        }
        auto has = Binds::no;
        for (const auto each : named.module) {
            has = std::max(has, module(each, item, extract::kNone, depth + 1));
        }
        if (has == Binds::surely) {
            return;
        }
        // Python takes the file of that name where the module has nothing by it.
        out_.open.emplace_back(file, row);
        add(named.beside);
        out_.unseen = out_.unseen || (has == Binds::no && named.beside.empty());
    }

private:
    static constexpr int kMost = 8; // modules on the way

    Binds star(FileId file, std::uint32_t row, std::string_view name, int depth) {
        const auto named = modules_.named(file, row, {});
        out_.open.emplace_back(file, row);
        if (named.module.empty()) {
            out_.unseen = true;
            return Binds::maybe;
        }
        auto has = Binds::no;
        for (const auto each : named.module) {
            const bool listed = lists(each);
            if (listed || !name.starts_with('_')) {
                const auto binds = module(each, name, extract::kNone, depth + 1);
                has = std::max(has, listed ? std::min(binds, Binds::maybe) : binds);
            }
        }
        return has;
    }

    /// Whether `file` says in an `__all__` which names a star takes, a `_name` too.
    bool lists(FileId file) {
        return modules_.facts(file) != nullptr &&
               std::ranges::any_of(modules_.bindings(file, "__all__"), [](const TopBinding& b) {
                   return b.by != TopBinding::By::star;
               });
    }

    void add(const std::vector<FileId>& files) {
        for (const auto file : files) {
            if (std::ranges::find(out_.modules, file) == out_.modules.end()) {
                out_.modules.push_back(file);
                ++out_.things;
            }
        }
    }

    PythonModules& modules_;
    PythonBound& out_;
    std::map<std::pair<FileId, std::string>, Binds> asked_;
};

void in_order(std::vector<SymRef>& defs) {
    std::ranges::sort(defs, {}, [](SymRef d) { return std::pair(d.file, d.def); });
    const auto twice = std::ranges::unique(defs);
    defs.erase(twice.begin(), twice.end());
}

} // namespace

std::vector<TopBinding> PythonModules::bindings(FileId file, std::string_view name) {
    return extract::top_bindings(*facts(file), name);
}

PythonBound python_bound(PythonModules& modules, std::span<const FileId> files,
                         std::string_view name, std::uint32_t at) {
    PythonBound out;
    Walk walk(modules, out);
    for (const auto file : files) {
        out.sure = walk.module(file, name, at, 0) == Binds::surely || out.sure;
    }
    in_order(out.defs);
    return out;
}

PythonBound python_taken(PythonModules& modules, FileId file, std::uint32_t row,
                         std::string_view item) {
    PythonBound out;
    Walk(modules, out).take(file, row, item, 0);
    out.sure = true;
    in_order(out.defs);
    return out;
}

} // namespace ulsp::analysis::resolve
