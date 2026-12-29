#include "python_exports.hpp"

#include "analysis/resolve/python_bound.hpp"
#include "imports.hpp"
#include "records.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::TopBinding;

/// What who takes `name` from a module where it may be one asks for, beside the name: `import json`
/// comes and goes in a file, and thousands use the `json` of their own.
std::string as_module(std::string_view name) {
    return "import " + std::string(name);
}

/// The modules as the files of a workspace are now. What the answers depend on goes into a walk.
class LiveModules final : public PythonModules {
public:
    LiveModules(Workspace& ws, Workspace::ExportWalk& walk) : ws_(ws), walk_(walk) {}

    const extract::FileFacts* facts(FileId file) override {
        const auto& r = ws_.records[file];
        return r.live && r.language == "python" ? &r.surface() : nullptr;
    }

    std::vector<TopBinding> bindings(FileId file, std::string_view name) override {
        const auto sid = ws_.strings.intern(name);
        walk_.names.push_back(sid);
        auto out = top_bindings(ws_.records[file], sid);
        ws_.candidates_examined.step();
        // One that comes below a statement that runs for sure has a line for the name.
        const auto& facts = ws_.records[file].surface();
        const bool sure = std::ranges::any_of(
            out, [](const TopBinding& b) { return b.sure && b.by != TopBinding::By::star; });
        if (!sure || !ws_.records[file].star_exports.empty()) {
            walk_.names.push_back(ws_.strings.intern("*"));
        }
        if (!sure || std::ranges::any_of(out, [&](const TopBinding& b) {
                return b.by == TopBinding::By::import &&
                       facts.imports.exported_names[b.name].length == 0;
            })) {
            walk_.names.push_back(ws_.strings.intern(as_module(name)));
        }
        return out;
    }

    Named named(FileId file, std::uint32_t row, std::string_view item) override {
        ws_.candidates_examined.step();
        const auto& r = ws_.records[file];
        const auto& facts = r.surface();
        const auto spec = facts.str(facts.imports.spec[row]);
        const auto key = (std::uint64_t{file} << 32U) | row;
        auto it = ws_.reexport_targets.find(key);
        if (it == ws_.reexport_targets.end()) {
            auto found = resolve_import({.language = r.language,
                                         .importer = ws_.files.path(file),
                                         .spec = spec,
                                         .bound = python_members(facts, row)},
                                        ws_);
            it = ws_.reexport_targets.emplace(key, std::move(found.targets)).first;
        }
        std::optional<FileId> beside;
        Named out;
        out.module = module_exporters(ws_.files, r.language, spec, it->second, item, &beside);
        if (beside) {
            out.beside.push_back(*beside);
        }
        return out;
    }

private:
    Workspace& ws_;
    Workspace::ExportWalk& walk_;
};

} // namespace

std::vector<TopBinding> top_bindings(const FileRecord& r, Sid sid) {
    const auto& facts = r.surface();
    std::vector<TopBinding> out;
    for (const auto d : r.exports.find(sid)) {
        out.push_back(extract::bound_by_definition(facts, d));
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

bool only_defined(const FileRecord& r, Sid sid) {
    return r.star_exports.empty() && !r.exports.find(sid).empty() &&
           std::ranges::none_of(r.bound.find(sid), [&](std::uint32_t k) {
               return extract::bound_at_top(r.surface(), k);
           });
}

bool bound_once(const FileRecord& r, Sid sid) {
    return only_defined(r, sid) ||
           r.exports.find(sid).size() + r.bound.find(sid).size() + r.star_exports.size() < 2;
}

std::vector<std::string> bound_lines(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    for (const auto& [name, how] : extract::names_bound_again(facts)) {
        out.push_back(std::string(name) + '\x1f' + how);
    }
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; facts.language == "python" && i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto name = facts.str(im.bound_names[k]);
            if (im.exported_names[k].length == 0 && name != "*" &&
                extract::bound_at_top(facts, k)) {
                out.push_back(as_module(name) + '\x1f' + std::string(facts.str(im.spec[i])));
            }
        }
    }
    return out;
}

Workspace::ExportWalk python_exports(Workspace& ws, std::span<const FileId> files, Sid sid,
                                     std::uint32_t at) {
    Workspace::ExportWalk out;
    LiveModules modules(ws, out);
    auto bound = python_bound(modules, files, ws.strings.str(sid), at);
    out.defs = std::move(bound.defs);
    out.modules = std::move(bound.modules);
    out.guessed = bound.unseen;
    out.several = bound.things > 1;
    out.sure = bound.sure;
    for (const auto& [file, import] : bound.open) {
        out.missing.push_back((std::uint64_t{file} << 32U) | import);
    }
    return out;
}

} // namespace ulsp::analysis::resolve
