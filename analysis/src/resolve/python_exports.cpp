#include "python_exports.hpp"

#include "analysis/resolve/python_bound.hpp"
#include "paths.hpp"
#include "provided_as.hpp"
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

/// What who takes `name` from a module where it may be one asks for, beside the name: `import json`
/// comes and goes in a file, and thousands use the `json` of their own.
std::string as_module(std::string_view name) {
    return "import " + std::string(name);
}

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
        // One that comes below a statement that runs for sure has a line for the name.
        const auto& facts = ws_.records[file].surface();
        const bool sure = std::ranges::any_of(
            out, [](const TopBinding& b) { return b.sure && b.by != TopBinding::By::star; });
        if (!sure || !ws_.records[file].star_exports.empty()) {
            consult("*");
        }
        if (!sure || std::ranges::any_of(out, [&](const TopBinding& b) {
                return b.name != extract::kNone && b.by != TopBinding::By::star &&
                       facts.imports.exported_names[b.name].length == 0;
            })) {
            consult(as_module(name));
        }
        return out;
    }

    Listed lists(FileId file, std::string_view name) override {
        const auto& r = ws_.records[file];
        const auto own = consult(kList);
        const auto sid = consult(name);
        const auto all = top_bindings(r, own);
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
    void imports_asked(const std::vector<FileId>& files) override {
        for (const auto file : files) {
            const auto [known, fresh] = ws_.brought_by.try_emplace(file);
            if (fresh) {
                known->second = ws_.strings.intern(brought_by(path(file)));
            }
            walk_.names.push_back(known->second);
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

void take(const PythonBound& bound, Workspace::ExportWalk& out) {
    out.defs.insert(out.defs.end(), bound.defs.begin(), bound.defs.end());
    out.modules.insert(out.modules.end(), bound.modules.begin(), bound.modules.end());
    out.guessed = out.guessed || bound.other();
    out.valued = out.valued || bound.valued || bound.given;
    out.given = bound.given && !bound.valued && !bound.unseen;
    out.folders += bound.folders;
    out.sure = out.sure || bound.sure;
    for (const auto& [file, import] : bound.open) {
        out.missing.push_back((std::uint64_t{file} << 32U) | import);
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
    const auto name = std::string(paths::dirname(path)) + "/" + std::string(ws.strings.str(sid));
    return ws.files.find(name + ".py") || ws.files.find(name + "/__init__.py");
}

bool given_a_value(const FileRecord& r, Sid sid) {
    const auto& facts = r.surface();
    return std::ranges::any_of(r.module_words->find(sid), [&](std::uint32_t k) {
        return extract::gives_a_value(facts.str(facts.literals.label[k]));
    });
}

bool only_defined(Workspace& ws, FileId file, Sid sid) {
    const auto& r = ws.records[file];
    const auto rows = r.exports.find(sid);
    if (!r.star_exports.empty() || rows.empty()) {
        return false;
    }
    if (rows.size() == 1 && r.bound.find(sid).empty() && !given_a_value(r, sid)) {
        return !names_a_file(ws, file, sid);
    }
    return extract::of_one_sort(top_bindings(r, sid)) && !names_a_file(ws, file, sid);
}

bool bound_again(Workspace& ws, FileId file, Sid sid) {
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
            if (im.exported_names[k].length == 0 && facts.str(im.bound_names[k]) != "*" &&
                extract::bound_at_top(facts, k)) {
                out.push_back(as_module(extract::bound_name(facts, k)) + '\x1f' +
                              std::string(facts.str(im.spec[i])));
            }
        }
    }
    const auto listed = names.lists({});
    if (listed != Listed::nothing) {
        out.push_back(std::string(kList) + '\x1f' + (listed == Listed::untold ? "?" : ""));
    }
    for (std::uint32_t k = 0; k < facts.literals.size(); ++k) {
        if (facts.str(facts.literals.label[k]) == extract::kListedName) {
            out.push_back(std::string(facts.str(facts.literals.value[k])) + '\x1f' +
                          std::string(kList));
        }
    }
    return out;
}

Workspace::ExportWalk python_exports(Workspace& ws, std::span<const FileId> files, Sid sid,
                                     std::uint32_t at) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    const auto bound = python_bound(modules, files, ws.strings.str(sid), at);
    take(bound, out);
    out.several = bound.things > 1;
    once(out);
    return out;
}

Workspace::ExportWalk python_imported(Workspace& ws, FileId file,
                                      std::span<const std::uint32_t> rows, Sid sid) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    for (const auto row : rows) {
        take(python_taken(modules, file, row, exported_name(ws.records[file], row, sid)), out);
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
    take(bound, out);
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
