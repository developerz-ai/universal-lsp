// Where the imports of Python modules lead, and which of two that import each other may be taken
// from before it is read to its end.
#include "analysis/resolve/python_bound.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "paths.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

std::uint64_t key(FileId file, std::uint32_t row) {
    return (std::uint64_t{file} << 32U) | row;
}

void add_once(std::vector<FileId>& out, FileId file) {
    if (std::ranges::find(out, file) == out.end()) {
        out.push_back(file);
    }
}

/// Whether `whole`, `backend.app.store`, is what `said`, `app.store`, names.
bool names_it(std::string_view whole, std::string_view said) {
    return whole.ends_with(said) &&
           (whole.size() == said.size() || whole[whole.size() - said.size() - 1] == '.');
}

/// `app.store` of `..store` in a file of the folder `app.api`.
std::string from_the_root(std::string_view folder, std::string_view spec) {
    const auto dots = std::min(spec.find_first_not_of('.'), spec.size());
    for (std::size_t up = 1; up < dots; ++up) {
        const auto cut = folder.rfind('.');
        folder = folder.substr(0, cut == std::string_view::npos ? 0 : cut);
    }
    const auto rest = spec.substr(dots);
    return std::string(folder) + (folder.empty() || rest.empty() ? "" : ".") + std::string(rest);
}

} // namespace

bool called_by_folder(const extract::FileFacts& facts, std::string_view importer,
                      std::string_view first) {
    std::string own(paths::dirname(importer));
    std::ranges::replace(own, '/', '.');
    const auto whole = own + "." + std::string(first);
    const auto behind = "." + std::string(first);
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto written = facts.str(im.spec[i]);
        const bool relative = written.starts_with('.');
        const auto spec = relative ? from_the_root(own, written) : std::string(written);
        const auto names = [relative](std::string_view module, std::string_view said) {
            return relative ? module == said : names_it(module, said);
        };
        // `from .store import Till`, `from app.store import Till`, `import app.store.tills`. In
        // app/json/ the second `json` of `app.json.json` is the one.
        for (auto cut = spec.find(behind); cut != std::string::npos;
             cut = spec.find(behind, cut + 1)) {
            const auto end = cut + behind.size();
            if ((end == spec.size() || spec[end] == '.') && names(whole, spec.substr(0, end))) {
                return true;
            }
        }
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (facts.str(im.exported_names[k]) == first && names(own, spec)) {
                return true; // `from . import store`
            }
        }
    }
    return false;
}

const extract::TopNames* PythonModules::names_of(FileId file) {
    const auto* its = facts(file);
    return its == nullptr ? nullptr : &known_.names.try_emplace(file, *its).first->second;
}

PythonModules::Called PythonModules::lead(FileId file, std::string_view spec) {
    Called out;
    const auto* its = facts(file);
    if (its == nullptr) {
        out.outside = true;
        return out;
    }
    const auto found =
        python_lead(path(file), *its, spec, {}, [this](std::string_view each) { return at(each); });
    for (const auto& place : found.places) {
        add_once(out.modules, place.back()); // `run.py` beside `run/__init__.py`: the package
    }
    out.outside = found.outside;
    return out;
}

PythonModules::Called PythonModules::lead(FileId file, std::uint32_t row) {
    if (const auto known = known_.named.find(key(file, row)); known != known_.named.end()) {
        return known->second;
    }
    const auto* its = facts(file);
    auto out = lead(file, its == nullptr ? std::string_view{} : its->str(its->imports.spec[row]));
    known_.named.emplace(key(file, row), out);
    return out;
}

std::vector<extract::TopBinding> PythonModules::bindings_at(FileId file, std::string_view name,
                                                            std::uint32_t at) {
    auto out = bindings(file, name);
    if (at == extract::kNone) {
        return out;
    }
    if (out.size() > 1) { // a second one that comes has a line for the name (bound_lines)
        depends(On::order, file, name);
    }
    std::erase_if(out, [at](const extract::TopBinding& by) {
        return by.end != extract::kNone && by.end > at;
    });
    return out;
}

const extract::PythonArms& PythonModules::arms(FileId file, std::string_view name) {
    const auto known = known_.arms.find(file);
    if (known != known_.arms.end() && known->second.empty()) {
        return known->second;
    }
    depends(On::order, file, name);
    const auto* its = facts(file);
    return known != known_.arms.end()
               ? known->second
               : known_.arms
                     .emplace(file,
                              its == nullptr ? extract::PythonArms() : extract::PythonArms(*its))
                     .first->second;
}

bool PythonModules::is_package(FileId file) {
    return paths::basename(path(file)) == "__init__.py";
}

std::vector<FileId> PythonModules::beside(FileId file, std::string_view name) {
    if (!is_package(file)) {
        return {};
    }
    auto out = called(file, "." + std::string(name));
    std::erase(out, file);
    return out;
}

std::vector<std::uint32_t> PythonModules::stars_below_list(FileId file) {
    std::vector<std::uint32_t> out;
    const auto* its = facts(file);
    const auto star = [&](extract::StrRef name) { return its->str(name) == "*"; };
    if (its == nullptr || std::ranges::none_of(its->imports.bound_names, star)) {
        return out;
    }
    const auto all = names_of(file)->of("__all__");
    for (auto by = all.rbegin(); by != all.rend() && by->by == extract::TopBinding::By::star;
         ++by) {
        out.push_back(by->row);
    }
    return out;
}

bool PythonModules::has_itself(FileId file, std::string_view name, std::uint32_t above) {
    const auto* its = facts(file);
    if (its == nullptr) {
        return false;
    }
    if (above == extract::kNone && its->imports.size() != 0) {
        above = its->imports.range.front().bytes.begin;
    }
    bool has = false;
    for (const auto& by : names_of(file)->of(name)) {
        if (by.by == extract::TopBinding::By::star) {
            continue;
        }
        if (!by.sure) {
            return false; // `del name` may be one of these
        }
        has = has || by.end <= above;
    }
    return has;
}

std::vector<FileId> PythonModules::hidden(FileId file) {
    std::vector<FileId> out;
    const auto* names = is_package(file) ? names_of(file) : nullptr;
    if (names == nullptr) {
        return out;
    }
    std::string_view last;
    for (const auto& each : names->all()) { // by name
        if (std::exchange(last, each.name) == each.name) {
            continue;
        }
        const auto own = beside(file, each.name);
        if (!own.empty() && has_itself(file, each.name, extract::kNone)) {
            out.insert(out.end(), own.begin(), own.end());
        }
    }
    std::ranges::sort(out);
    return out;
}

std::vector<FileId> PythonModules::run_by(FileId file, std::uint32_t row) {
    if (const auto known = known_.run.find(key(file, row)); known != known_.run.end()) {
        return known->second;
    }
    const auto* its = facts(file);
    if (its == nullptr) {
        return {};
    }
    const auto& im = its->imports;
    std::vector<std::string_view> taken;
    bool star = false;
    for (auto k = im.first_bound[row]; k < im.first_bound[row] + im.bound_count[row]; ++k) {
        star = star || its->str(im.bound_names[k]) == "*";
        if (im.exported_names[k].length != 0) {
            taken.push_back(its->str(im.exported_names[k]));
        }
    }
    const auto files = [&] {
        return python_lead(path(file), *its, its->str(im.spec[row]), taken,
                           [this](std::string_view each) { return at(each); })
            .files();
    };
    auto out = files();
    const bool more = !taken.empty() && out.size() > 1; // than a package or a module
    const auto modules = star || more ? named(file, row) : std::vector<FileId>{};
    for (const auto each : modules) {
        const auto* names = is_package(each) ? names_of(each) : nullptr;
        if (names == nullptr) {
            continue;
        }
        const bool here = each == file && extract::runs_with_module(*its, row);
        const auto above = here ? im.range[row].bytes.begin : extract::kNone;
        const auto has = [&](std::string_view name) { return has_itself(each, name, above); };
        if (std::erase_if(taken, has) != 0) {
            out = files();
        }
        if (!star) {
            continue;
        }
        for (const auto listed : names->listed()) { // and the files that its `__all__` names
            for (const auto one : beside(each, listed)) {
                if (!has(listed)) {
                    add_once(out, one);
                }
            }
        }
    }
    for (std::size_t i = 0, found = out.size(); i < found; ++i) {
        for (auto folder = paths::dirname(path(out[i])); !folder.empty();
             folder = paths::dirname(folder)) {
            if (const auto package = at(std::string(folder) + "/__init__.py")) {
                add_once(out, *package);
            }
        }
    }
    known_.run.emplace(key(file, row), out);
    return out;
}

std::vector<FileId> PythonModules::run_with(FileId file) {
    std::vector<FileId> out;
    const auto* its = facts(file);
    for (std::uint32_t i = 0; its != nullptr && i < its->imports.size(); ++i) {
        if (extract::runs_with_module(*its, i)) {
            const auto run = run_by(file, i);
            out.insert(out.end(), run.begin(), run.end());
        }
    }
    for (auto folder = paths::dirname(path(file)); !folder.empty();
         folder = paths::dirname(folder)) {
        if (const auto package = at(std::string(folder) + "/__init__.py")) {
            out.push_back(*package);
        }
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

/// Tarjan's: each file that `file` runs, however far away, is gone through once a batch.
std::uint32_t PythonModules::circle(FileId file) {
    struct Open {
        FileId file = 0;
        std::uint32_t lowest = 0; // the first of those on the way that it leads back to
        std::vector<FileId> runs;
        std::size_t next = 0;
    };

    auto& circle = known_.circle;
    if (const auto its = circle.find(file); its != circle.end()) {
        return its->second;
    }
    FlatMap<FileId, std::uint32_t> places;
    std::vector<FileId> met; // and in no circle yet
    std::vector<Open> way;
    const auto enter = [&](FileId each) {
        const auto place = static_cast<std::uint32_t>(places.size());
        places.emplace(each, place);
        met.push_back(each);
        way.push_back({.file = each, .lowest = place, .runs = run_with(each)});
    };
    enter(file);
    while (!way.empty()) {
        auto& last = way.back();
        if (last.next < last.runs.size()) {
            const auto to = last.runs[last.next++];
            if (circle.contains(to)) {
                continue; // which does not lead back here
            }
            if (const auto place = places.find(to); place != places.end()) {
                last.lowest = std::min(last.lowest, place->second);
            } else {
                enter(to);
            }
            continue;
        }
        const auto [each, lowest] = std::pair(last.file, last.lowest);
        way.pop_back();
        if (!way.empty()) {
            way.back().lowest = std::min(way.back().lowest, lowest);
        }
        if (lowest == places.at(each)) {
            const auto number = static_cast<std::uint32_t>(known_.circles.size());
            auto& files = known_.circles.emplace_back();
            do {
                files.push_back(met.back());
                circle.emplace(met.back(), number);
                met.pop_back();
            } while (files.back() != each);
        }
    }
    return circle.at(file);
}

const std::vector<FileId>& PythonModules::circle_of(FileId file) {
    return known_.circles[circle(file)];
}

const std::vector<FileId>& PythonModules::run_beside(FileId file) {
    const auto [known, fresh] = known_.beside.try_emplace(file);
    auto& out = known->second;
    const auto* its = facts(file);
    for (std::uint32_t i = 0; fresh && its != nullptr && i < its->imports.size(); ++i) {
        if (extract::runs_with_module(*its, i)) {
            const auto run = run_by(file, i);
            out.insert(out.end(), run.begin(), run.end());
        }
    }
    if (fresh) {
        std::ranges::sort(out);
        const auto again = std::ranges::unique(out);
        out.erase(again.begin(), again.end());
        const auto own = circle(file);
        std::erase_if(out, [&](FileId each) { return each == file || circle(each) != own; });
    }
    return out;
}

const FlatSet<FileId>& PythonModules::within(FileId file, std::uint32_t row) {
    const auto [known, fresh] = known_.within.try_emplace(key(file, row));
    auto& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto own = circle(file);
    std::vector<FileId> found;
    for (const auto each : run_by(file, row)) {
        if (each != file && circle(each) == own && out.insert(each).second) {
            found.push_back(each);
        }
    }
    for (std::size_t next = 0; next < found.size(); ++next) {
        for (const auto each : run_beside(found[next])) {
            if (each != file && out.insert(each).second) {
                found.push_back(each);
            }
        }
    }
    return out;
}

std::vector<std::uint32_t> PythonModules::halts(FileId module, FileId reader,
                                                std::string_view name) {
    // A package is read before any file in it, and so is not read by one of those first.
    if (module != reader && is_package(reader) &&
        paths::within(path(module), paths::dirname(path(reader)))) {
        return {};
    }
    depends(On::circle, reader, {});
    const auto own = circle(module);
    const auto its_own = known_.circle.find(reader);
    if (its_own == known_.circle.end() || its_own->second != own) {
        return {};
    }
    depends(On::order, module, name);
    depends(On::runs, module, {});
    const auto [known, fresh] = known_.halts.try_emplace(key(module, reader));
    auto& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto* its = facts(module);
    for (std::uint32_t i = 0; its != nullptr && i < its->imports.size(); ++i) {
        if (extract::runs_with_module(*its, i) && within(module, i).contains(reader)) {
            out.push_back(its->imports.range[i].bytes.begin);
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
