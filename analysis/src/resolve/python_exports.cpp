#include "python_exports.hpp"

#include "analysis/resolve/python_bound.hpp"
#include "paths.hpp"
#include "python_name.hpp"
#include "records.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::Listed;
using extract::TopBinding;

constexpr std::string_view kList = "__all__";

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
        auto out = python_name(ws_, file, sid).all;
        ws_.candidates_examined.step();
        // What is there by the last that binds it for sure: nothing above that is read, and it is
        // no news (bound_lines). One that comes below a definition has a line for the name, whoever
        // asks for it; an import comes and goes, and thousands use the `json` of their own.
        const auto star = [](const TopBinding& b) { return b.by == TopBinding::By::star; };
        const auto last = std::ranges::find_if(
            out.rbegin(), out.rend(), [&](const TopBinding& b) { return b.sure && !star(b); });
        const bool sure = last != out.rend();
        if (!sure || std::any_of(out.rbegin(), last, star)) {
            asks_order(file, ws_.strings.intern("*"));
        }
        if (!sure || is_package(file) ||
            std::any_of(out.rbegin(), std::next(last), [](const TopBinding& b) {
                return b.by == TopBinding::By::import || b.by == TopBinding::By::package ||
                       b.by == TopBinding::By::value;
            })) {
            asks_order(file, sid);
        }
        return out;
    }

    Listed lists(FileId file, std::string_view name) override {
        const auto& r = ws_.records[file];
        const auto sid = ws_.strings.intern(name);
        const auto list = ws_.strings.intern(kList);
        asks_order(file, list);
        asks_order(file, sid);
        const auto& all = python_name(ws_, file, list).all;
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
            walk_.circles.push_back(circle_of(file).front());
            break;
        case On::circle:
            consult(circle_with(path(file)));
            break;
        case On::order:
            asks_order(file, ws_.strings.intern(name));
            break;
        }
    }

private:
    Sid consult(std::string_view name) {
        const auto sid = ws_.strings.intern(name);
        walk_.names.push_back(sid);
        return sid;
    }

    void asks_order(FileId file, Sid name) {
        walk_.names.push_back(python_binding(ws_, file, name));
    }

    Workspace& ws_;
    Workspace::ExportWalk& walk_;
};

void take(Workspace& ws, const PythonBound& bound, Workspace::ExportWalk& out) {
    constexpr std::size_t most = std::size_t{4} * kCandidateCap; // of more none is listed
    const auto taken = bound.defs | std::views::take(most + 1);
    out.defs.insert(out.defs.end(), taken.begin(), taken.end());
    out.modules.insert(out.modules.end(), bound.modules.begin(), bound.modules.end());
    out.guessed = out.guessed || bound.other();
    out.handed = out.handed || bound.valued;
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

void once(std::vector<std::uint32_t>& all) {
    std::ranges::sort(all);
    const auto again = std::ranges::unique(all);
    all.erase(again.begin(), again.end());
}

void once(Workspace::ExportWalk& out) {
    once(out.names);
    once(out.circles);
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
    once(out.modules);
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

const std::vector<Sid>& python_circle(Workspace& ws, FileId file) {
    auto& known = ws.python_circles[file];
    if (known.empty()) {
        Workspace::ExportWalk asked;
        for (const auto each : LiveModules(ws, asked).circle_of(file)) {
            known.push_back(ws.strings.intern(runs_of(ws.files.path(each))));
        }
    }
    return known;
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
