// Where the imports of Python modules lead, and which of two that import each other may be taken
// from before it is read to its end.
#include "analysis/resolve/python_bound.hpp"
#include "analysis/resolve/python_modules.hpp"
#include "paths.hpp"

#include <algorithm>
#include <iterator>
#include <string>

namespace ulsp::analysis::resolve {
namespace {

/// Further than that nobody looks: a module that reads as many may read any.
constexpr std::size_t kMostRead = 500;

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

} // namespace

bool called_by_folder(const extract::FileFacts& facts, std::string_view importer,
                      std::string_view first) {
    std::string own(paths::dirname(importer));
    std::ranges::replace(own, '/', '.');
    const auto whole = own + "." + std::string(first);
    const auto behind = "." + std::string(first);
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto spec = facts.str(im.spec[i]);
        // `from .store import Till`, `from app.store import Till`, `import app.store.tills`.
        const auto cut = spec.find(behind);
        const auto end = cut + behind.size();
        const bool ends = cut != std::string_view::npos && (end == spec.size() || spec[end] == '.');
        if (ends && (cut == 0 || names_it(whole, spec.substr(0, end)))) {
            return true;
        }
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (facts.str(im.exported_names[k]) == first && // `from . import store`
                (spec == "." || names_it(own, spec))) {
                return true;
            }
        }
    }
    return false;
}

const extract::TopNames* PythonModules::names_of(FileId file) {
    const auto* its = facts(file);
    return its == nullptr ? nullptr : &known_.names.try_emplace(file, *its).first->second;
}

std::vector<FileId> PythonModules::called(FileId file, std::string_view spec) {
    const auto* its = facts(file);
    if (its == nullptr) {
        return {};
    }
    auto out = python_modules(path(file), *its, spec, {},
                              [this](std::string_view each) { return at(each); });
    if (out.size() > 1) { // `run.py` beside `run/__init__.py`: Python takes the package
        out.erase(out.begin(), std::prev(out.end()));
    }
    return out;
}

std::vector<FileId> PythonModules::named(FileId file, std::uint32_t row) {
    if (const auto known = known_.named.find(key(file, row)); known != known_.named.end()) {
        return known->second;
    }
    const auto* its = facts(file);
    if (its == nullptr) {
        return {};
    }
    auto out = called(file, its->str(its->imports.spec[row]));
    known_.named.emplace(key(file, row), out);
    return out;
}

bool PythonModules::is_package(FileId file) {
    return paths::basename(path(file)) == "__init__.py";
}

std::vector<FileId> PythonModules::files_beside(FileId file, std::string_view name) {
    if (!is_package(file)) {
        return {};
    }
    auto out = called(file, "." + std::string(name));
    std::erase(out, file);
    return out;
}

std::vector<FileId> PythonModules::beside(FileId file, std::string_view name) {
    auto out = files_beside(file, name);
    if (!out.empty()) {
        imports_asked({file}); // which of them runs it, and where
    }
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
    auto out = python_modules(path(file), *its, its->str(im.spec[row]), taken,
                              [this](std::string_view each) { return at(each); });
    const auto modules = star ? named(file, row) : std::vector<FileId>{};
    for (const auto each : modules) { // and the files that its `__all__` names
        const auto* names = is_package(each) ? names_of(each) : nullptr;
        if (names == nullptr) {
            continue;
        }
        for (const auto listed : names->listed()) {
            for (const auto one : files_beside(each, listed)) {
                add_once(out, one);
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

const PythonModules::Known::Reached& PythonModules::reached(FileId file, std::uint32_t row) {
    const auto [known, fresh] = known_.reached.try_emplace(key(file, row));
    auto& out = known->second;
    if (!fresh) {
        return out;
    }
    FlatSet<FileId> seen{file}; // which runs already, and is not run again
    const auto run = [&](const std::vector<FileId>& files) {
        for (const auto each : files) {
            if (seen.insert(each).second) {
                out.files.push_back(each);
            }
        }
        out.more = out.files.size() > kMostRead;
    };
    run(run_by(file, row));
    for (std::size_t next = 0; next < out.files.size() && !out.more; ++next) {
        const auto from = out.files[next];
        const auto* its = facts(from);
        for (std::uint32_t i = 0; its != nullptr && i < its->imports.size(); ++i) {
            if (extract::runs_with_module(*its, i)) {
                run(run_by(from, i));
            }
        }
    }
    std::ranges::sort(out.files);
    return out;
}

const std::vector<FileId>& PythonModules::around(FileId file) {
    const auto [known, fresh] = known_.around.try_emplace(file);
    if (fresh) {
        FlatSet<FileId> all{file};
        const auto* its = facts(file);
        for (std::uint32_t i = 0; its != nullptr && i < its->imports.size(); ++i) {
            if (extract::runs_with_module(*its, i)) {
                const auto& run = reached(file, i).files;
                all.insert(run.begin(), run.end());
            }
        }
        known->second.assign(all.begin(), all.end());
    }
    return known->second;
}

bool PythonModules::leads(FileId file, std::uint32_t row, FileId to) {
    const auto& all = reached(file, row);
    return all.more || std::ranges::binary_search(all.files, to);
}

std::vector<std::uint32_t> PythonModules::halts(FileId module, FileId reader) {
    // A package is read before any file in it, and so is not read by one of those first.
    if (module != reader && is_package(reader) &&
        paths::within(path(module), paths::dirname(path(reader)))) {
        return {};
    }
    imports_asked(around(module));
    std::vector<std::uint32_t> out;
    const auto* its = facts(module);
    for (std::uint32_t i = 0; its != nullptr && i < its->imports.size(); ++i) {
        if (extract::runs_with_module(*its, i) && leads(module, i, reader)) {
            out.push_back(its->imports.range[i].bytes.begin);
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
