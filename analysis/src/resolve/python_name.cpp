#include "python_name.hpp"

#include "analysis/resolve/python_bound.hpp"
#include "outcome.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "records.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::TopBinding;

/// The statements at the top of `r` that bind the name, in order.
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

/// The package at `path` has a file that is called so.
bool names_a_file(Workspace& ws, std::string_view path, Sid sid) {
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

/// Where an annotation reads it between two statements that bind it.
std::vector<std::uint32_t> read_between(const FileRecord& r, Sid sid) {
    const auto& facts = r.surface();
    std::vector<std::uint32_t> out;
    for (const auto k : r.module_words->find(sid)) {
        if (facts.str(facts.literals.label[k]) == extract::kReadBetween) {
            out.push_back(facts.literals.range[k].bytes.begin);
        }
    }
    return out;
}

constexpr std::size_t most = std::size_t{4} * kCandidateCap; // as Lookup::global looks through

PythonName named(Workspace& ws, FileId file, Sid sid) {
    const auto& r = ws.records[file];
    const auto& facts = r.surface();
    const auto path = ws.files.path(file);
    const auto imports = r.bound.find(sid);
    PythonName out;
    out.all = top_bindings(r, sid);
    out.defined = !r.exports.find(sid).empty();
    out.given = given_a_value(r, sid);
    out.imported = !imports.empty();
    out.inside = std::ranges::any_of(
        imports, [&](std::uint32_t k) { return !extract::bound_at_top(facts, k); });
    out.of_package = paths::basename(path) == "__init__.py";
    out.a_file = out.of_package && names_a_file(ws, path, sid);
    out.crowded = out.all.size() > most + r.star_exports.size();
    out.only_defined = out.defined && !out.crowded && !out.a_file && extract::of_one_sort(out.all);
    out.again = out.crowded || differs(out.all) || (!out.all.empty() && out.a_file);
    if (out.again && !out.crowded && !path.ends_with(".pyi")) {
        out.between = extract::bound_above(read_between(r, sid), out.all);
    }
    if (out.all.size() > 1 && !out.crowded) {
        const auto& arms = python_arms(ws, file);
        out.in_arms = !arms.empty() && std::ranges::any_of(out.all, [&](const TopBinding& b) {
            return arms.around(b.begin);
        });
    }
    return out;
}

} // namespace

const extract::PythonArms& python_arms(Workspace& ws, FileId file) {
    static const extract::PythonArms kNoArms;
    const auto& r = ws.records[file];
    const auto name = ws.strings.find(extract::kArm);
    if (!name || r.module_words->find(*name).empty()) {
        return kNoArms;
    }
    return ws.python.arms.try_emplace(file, r.surface()).first->second;
}

std::uint32_t PythonClassBody::method_before(std::uint32_t def) const {
    const auto after = std::ranges::lower_bound(methods, def);
    return after == methods.begin() ? extract::kNone : *std::prev(after);
}

const PythonClassBody& python_class_body(Workspace& ws, SymRef cls) {
    const auto key = (std::uint64_t{cls.file} << 32U) | cls.def;
    const auto [at, fresh] = ws.python_class_bodies.try_emplace(key);
    auto& out = at->second;
    if (fresh) {
        const auto& defs = ws.records[cls.file].surface().defs;
        const auto end = defs.range[cls.def].bytes.end;
        out.column = extract::kNone;
        for (auto d = cls.def + 1; d < defs.size() && defs.range[d].bytes.begin < end; ++d) {
            if (defs.parent[d] != cls.def) {
                continue;
            }
            out.column = std::min(out.column, defs.range[d].start_col);
            if (extract::callable(defs.kind[d])) {
                out.methods.push_back(d);
            }
        }
    }
    return out;
}

PythonName& python_name(Workspace& ws, FileId file, Sid name) {
    const auto key = (std::uint64_t{file} << 32U) | name;
    const auto known = ws.python_names.find(key);
    return known != ws.python_names.end()
               ? known->second
               : ws.python_names.emplace(key, named(ws, file, name)).first->second;
}

std::span<const std::uint32_t> python_rows(Workspace& ws, FileId file, Sid name,
                                           extract::RefContext context) {
    const auto& r = ws.records[file];
    const auto all = r.by_name.find(name);
    if (all.size() <= most) {
        return all;
    }
    const auto [known, fresh] = python_name(ws, file, name).looked_through.try_emplace(context);
    if (fresh) {
        const auto& defs = r.surface().defs;
        std::size_t of_module = 0;
        std::ranges::copy_if(all, std::back_inserter(known->second), [&](std::uint32_t row) {
            ws.candidates_examined.step();
            return defs.parent[row] != extract::kNone ||
                   (accepts(context, defs.kind[row]) && of_module++ <= kCandidateCap);
        });
    }
    return known->second;
}

Sid python_binding(Workspace& ws, FileId file, Sid name) {
    auto& its = python_name(ws, file, name);
    if (!its.binding) {
        its.binding = ws.strings.intern(binding_of(ws.strings.str(name), ws.files.path(file)));
    }
    return *its.binding;
}

} // namespace ulsp::analysis::resolve
