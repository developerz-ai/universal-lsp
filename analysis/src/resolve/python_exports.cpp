#include "python_exports.hpp"

#include "analysis/resolve/python_bound.hpp"
#include "paths.hpp"
#include "records.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::Listed;
using extract::TopBinding;

constexpr std::string_view kList = "__all__";

/// As many as Lookup::global looks through.
constexpr std::size_t kMostStatements = std::size_t{4} * kCandidateCap;

/// The modules as the files of a workspace are now. What the answers depend on goes into a walk.
class LiveModules final : public PythonModules {
public:
    LiveModules(Workspace& ws, Workspace::ExportWalk& walk)
        : PythonModules(ws.python), ws_(ws), walk_(walk) {}

    const extract::FileFacts* facts(FileId file) override {
        const auto& r = ws_.records[file];
        return r.live && r.language == "python" ? &r.surface() : nullptr;
    }

    std::string_view path(FileId file) override { return ws_.files.path(file); }

    std::optional<FileId> at(std::string_view path) override { return ws_.files.find(path); }

    std::vector<TopBinding> bindings(FileId file, std::string_view name) override {
        const auto sid = consult(name);
        auto out = top_bindings(ws_.records[file], sid);
        ws_.candidates_examined.step();
        // One that comes below a definition has a line for the name (bound_lines), whoever asks for
        // it; an import comes and goes, and thousands use the `json` of their own.
        const auto star = [](const TopBinding& b) { return b.by == TopBinding::By::star; };
        const auto last = std::ranges::find_if(
            out.rbegin(), out.rend(), [&](const TopBinding& b) { return b.sure && !star(b); });
        const bool sure = last != out.rend();
        if (!sure || std::any_of(out.rbegin(), last, star)) {
            depends(On::order, file, "*");
        }
        if (!sure || is_package(file) || std::ranges::any_of(out, [](const TopBinding& b) {
                return b.by == TopBinding::By::import || b.by == TopBinding::By::package ||
                       b.by == TopBinding::By::value;
            })) {
            depends(On::order, file, name);
        }
        return out;
    }

    Listed lists(FileId file, std::string_view name) override {
        const auto& r = ws_.records[file];
        depends(On::order, file, kList);
        depends(On::order, file, name);
        const auto sid = ws_.strings.intern(name);
        const auto all = top_bindings(r, ws_.strings.intern(kList));
        if (!extract::plainly_listed(all)) {
            return all.size() == r.star_exports.size() ? Listed::nothing : Listed::untold;
        }
        const auto rows = r.module_words->find(sid);
        const bool listed = std::ranges::any_of(rows, [&](std::uint32_t k) {
            const auto& literals = r.surface().literals;
            return r.surface().str(literals.label[k]) == extract::kListedName;
        });
        return listed ? Listed::yes : Listed::no;
    }

protected:
    void depends(On what, FileId file, std::string_view name) override {
        switch (what) {
        case On::runs:
            consult(runs_of(path(file)));
            break;
        case On::circle:
            consult(circle_with(path(file)));
            break;
        case On::order:
            consult(binding_of(name, path(file)));
            break;
        }
    }

private:
    Sid consult(std::string_view name) {
        const auto sid = ws_.strings.intern(name);
        walk_.names.push_back(sid);
        return sid;
    }

    Workspace& ws_;
    Workspace::ExportWalk& walk_;
};

void take(Workspace& ws, const PythonBound& bound, Workspace::ExportWalk& out) {
    const auto more = std::min(bound.defs.size(), kMostStatements + 1); // of more none is listed
    out.defs.insert(out.defs.end(), bound.defs.begin(),
                    bound.defs.begin() + static_cast<std::ptrdiff_t>(more));
    out.modules.insert(out.modules.end(), bound.modules.begin(), bound.modules.end());
    out.guessed = out.guessed || bound.other();
    out.valued = out.valued || bound.valued || bound.given;
    out.given = bound.given && !bound.valued && !bound.unseen;
    out.folders += bound.folders;
    out.sure = out.sure || bound.sure;
    for (const auto& [file, import] : bound.open) {
        out.names.push_back(ws.strings.intern(imports_of(ws.files.path(file))));
    }
}

/// `store` and `tills` of `from app.store import tills`: what an import may be another one for.
FlatSet<std::string_view> named_behind_a_dot(const extract::FileFacts& facts) {
    FlatSet<std::string_view> out;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        auto rest = facts.str(im.spec[i]);
        for (auto dot = rest.find('.'); dot != std::string_view::npos; dot = rest.find('.')) {
            rest.remove_prefix(dot + 1);
            out.insert(rest.substr(0, rest.find('.')));
        }
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            out.insert(facts.str(im.exported_names[k]));
        }
    }
    out.erase(std::string_view{});
    return out;
}

void once(Workspace::ExportWalk& out) {
    std::ranges::sort(out.names);
    const auto again = std::ranges::unique(out.names);
    out.names.erase(again.begin(), again.end());
}

} // namespace

std::string imports_of(std::string_view path) {
    return "?imports of " + std::string(path);
}

std::string runs_of(std::string_view path) {
    return "?run by " + std::string(path);
}

std::string circle_with(std::string_view path) {
    return "?in a circle with " + std::string(path);
}

std::string binding_of(std::string_view name, std::string_view path) {
    return "?" + std::string(name) + " of " + std::string(path);
}

std::vector<TopBinding> top_bindings(const FileRecord& r, Sid sid) {
    const auto& facts = r.surface();
    std::vector<TopBinding> out;
    auto variable = extract::kNone;
    for (const auto d : r.exports.find(sid)) {
        out.push_back(extract::bound_by_definition(facts, d));
        if (variable == extract::kNone && extract::keeps_its_values(facts.defs.kind[d])) {
            variable = d;
        }
    }
    for (const auto k : r.module_words->find(sid)) {
        if (extract::gives_a_value(facts.str(facts.literals.label[k]))) {
            out.push_back(extract::bound_by_value(facts, k, variable));
        }
    }
    const auto& im = facts.imports;
    for (const auto k : r.bound.find(sid)) {
        if (extract::bound_at_top(facts, k)) {
            out.push_back(extract::bound_by_import(facts, import_of(im, k), k));
        }
    }
    for (const auto i : r.star_exports) {
        out.push_back(extract::bound_by_import(facts, i, im.first_bound[i]));
    }
    extract::in_order(out);
    return out;
}

bool names_a_file(Workspace& ws, FileId file, Sid sid) {
    const auto path = ws.files.path(file);
    if (paths::basename(path) != "__init__.py") {
        return false;
    }
    const auto folder = paths::dirname(path);
    const auto name =
        (folder.empty() ? "" : std::string(folder) + "/") + std::string(ws.strings.str(sid));
    return ws.files.find(name + ".py") || ws.files.find(name + "/__init__.py");
}

bool given_a_value(const FileRecord& r, Sid sid) {
    const auto& facts = r.surface();
    return std::ranges::any_of(r.module_words->find(sid), [&](std::uint32_t k) {
        return extract::gives_a_value(facts.str(facts.literals.label[k]));
    });
}

bool crowded(const FileRecord& r, Sid sid) {
    return r.exports.find(sid).size() + r.module_words->find(sid).size() > kMostStatements;
}

bool only_defined(Workspace& ws, FileId file, Sid sid) {
    const auto& r = ws.records[file];
    const auto rows = r.exports.find(sid);
    if (!r.star_exports.empty() || rows.empty() || crowded(r, sid)) {
        return false;
    }
    if (rows.size() == 1 && r.bound.find(sid).empty() && !given_a_value(r, sid)) {
        return !names_a_file(ws, file, sid);
    }
    return extract::of_one_sort(top_bindings(r, sid)) && !names_a_file(ws, file, sid);
}

bool bound_again(Workspace& ws, FileId file, Sid sid) {
    if (crowded(ws.records[file], sid)) {
        return true;
    }
    const auto all = top_bindings(ws.records[file], sid);
    return differs(all) || (!all.empty() && names_a_file(ws, file, sid));
}

std::vector<std::string> bound_lines(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    if (facts.language != "python") {
        return out;
    }
    const extract::TopNames names(facts);
    for (const auto& [name, how] : extract::names_bound_again(facts, names)) {
        out.push_back(std::string(name) + '\x1f' + how);
    }
    const auto& im = facts.imports;
    const auto longer = named_behind_a_dot(facts);
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto spec = facts.str(im.spec[i]);
        const bool another = longer.contains(spec.substr(0, spec.find('.')));
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (another) { // the module is not the one of this folder (called_by_folder)
                out.push_back(std::string(extract::bound_name(facts, k)) + "\x1f"
                                                                           "by its folder");
            }
        }
    }
    return out;
}

Workspace::ExportWalk python_exports(Workspace& ws, std::span<const FileId> files, Sid sid,
                                     std::uint32_t at) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    const auto bound = python_bound(modules, files, ws.strings.str(sid), at);
    take(ws, bound, out);
    out.several = bound.things > 1;
    once(out);
    return out;
}

Workspace::ExportWalk python_imported(Workspace& ws, FileId file,
                                      std::span<const std::uint32_t> rows, Sid sid) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    for (const auto row : rows) {
        take(ws, python_taken(modules, file, row, exported_name(ws.records[file], row, sid)), out);
    }
    std::ranges::sort(out.defs, {}, [](SymRef d) { return std::pair(d.file, d.def); });
    const auto twice = std::ranges::unique(out.defs);
    out.defs.erase(twice.begin(), twice.end());
    std::ranges::sort(out.modules);
    const auto again = std::ranges::unique(out.modules);
    out.modules.erase(again.begin(), again.end());
    // Which of several statements ran is not told, but where they all give the one thing.
    out.several = out.defs.size() > 1;
    once(out);
    return out;
}

Workspace::ExportWalk python_attribute(Workspace& ws, FileId file, FileId module, Sid sid,
                                       std::uint32_t at) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    const auto bound = python_read(modules, file, module, ws.strings.str(sid), at);
    take(ws, bound, out);
    out.several = bound.things > 1;
    once(out);
    return out;
}

std::vector<FileId> python_module(Workspace& ws, FileId file, std::string_view spec) {
    Workspace::ExportWalk asked;
    return LiveModules(ws, asked).called(file, spec);
}

std::vector<FileId> python_named(Workspace& ws, FileId file, std::uint32_t row) {
    Workspace::ExportWalk asked;
    return LiveModules(ws, asked).named(file, row);
}

} // namespace ulsp::analysis::resolve
