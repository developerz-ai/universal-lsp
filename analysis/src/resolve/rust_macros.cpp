// Where a Rust macro name leads. `macro_rules! m` is in scope by its place in the text:
// below it, in the modules declared below it, and past the end of a `#[macro_use]`
// module. `#[macro_export]` puts one at the root of its crate too, where paths find it.
#include "paths.hpp"
#include "records.hpp"
#include "rust_query.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;

void RustPaths::Query::exported(FileId root, std::string_view name, RustFound& out) {
    const auto sid = ws_.strings.intern(name);
    trace_->names.insert(sid);
    for (const auto& e : ws_.names.by_name(sid)) {
        ++ws_.candidates_examined;
        const auto& record = rec(e.ref.file);
        if (e.kind != DefKind::macro || !record.rust_exported(e.ref.def) ||
            std::ranges::find(out.refs, e.ref) != out.refs.end()) {
            continue;
        }
        depend_on_place(e.ref.file);
        const auto same = paths_.layout_.same_crate(e.ref.file, root);
        if (same != RustSees::no) {
            out.refs.push_back(e.ref);
            out.doubt = out.doubt || same == RustSees::maybe ||
                        built(e.ref.file, e.ref.def) != RustHands::on;
        }
    }
}

RustFound RustPaths::Query::written(FileId file, std::string_view name, std::uint32_t at,
                                    ModWalk& walk) {
    const auto& record = rec(file);
    const auto& defs = record.surface().defs;
    trace_->names.insert(ws_.strings.intern(rust_uses_of(ws_.files.path(file)))); // the order
    // In scope at `at`: every function and module around it is around `at` too, but for
    // the `#[macro_use]` ones, and it is written above.
    const auto in_scope = [&](std::uint32_t row) {
        const auto block = record.surface().block_of(row);
        bool out = defs.range[row].bytes.begin < at &&
                   (block.empty() || (block.begin <= at && at < block.end));
        for (auto up = defs.parent[row]; out && up != kNone; up = defs.parent[up]) {
            const auto around = defs.range[up].bytes;
            out = (around.begin <= at && at < around.end) ||
                  (defs.kind[up] == DefKind::module && record.rust_exported(up));
        }
        return out;
    };
    std::vector<std::uint32_t> rows;
    if (const auto sid = ws_.strings.find(name)) {
        for (const auto row : record.by_name.find(*sid)) {
            ++ws_.candidates_examined;
            if (defs.kind[row] == DefKind::macro && in_scope(row)) {
                rows.push_back(row);
            }
        }
    }
    for (const auto row : record.rust_macro_modules) {
        ++ws_.candidates_examined;
        if (rust_out_of_line(record, row) && in_scope(row)) {
            rows.push_back(row);
        }
    }
    std::ranges::sort(rows, std::greater{});
    RustFound out;
    for (const auto row : rows) {
        RustFound one{.refs = {{file, row}}, .external = false, .doubt = false};
        if (defs.kind[row] == DefKind::module) {
            const auto space = space_of({file, defs.parent[row]});
            // Its file may come: a macro there is one of those above.
            trace_->stems.insert(
                ws_.strings.intern(rust_unescaped(record.surface().str(defs.name[row]))));
            if (const auto path = paths_.path_of(space, row)) {
                trace_->stems.insert(ws_.strings.intern(paths::stem(*path)));
            }
            one = {};
            for (const auto child :
                 paths_.module_files(space, record.surface().str(defs.name[row]))) {
                if (!walk.read.emplace(child, kNone).second) {
                    continue;
                }
                if (walk.depth == ModWalk::max_depth) {
                    one.doubt = true;
                    continue;
                }
                ++walk.depth;
                one.add(written(child, name, kNone, walk));
                --walk.depth;
            }
            if (one.refs.empty()) {
                out.doubt = out.doubt || one.doubt;
                continue;
            }
        }
        const bool conditional = one.doubt || built(file, row) != RustHands::on;
        out.add(one);
        out.doubt = out.doubt || conditional;
        if (!conditional) {
            break; // it hides those above it
        }
    }
    return out;
}

RustFound RustPaths::Query::textual(FileId file, std::string_view name, std::uint32_t at,
                                    ModWalk& walk) {
    const auto sid = ws_.strings.intern(name);
    trace_->names.insert(sid);
    const auto entries = ws_.names.by_name(sid);
    if (std::ranges::none_of(entries, [](const auto& e) { return e.kind == DefKind::macro; })) {
        return {};
    }
    ModWalk below;
    below.read.emplace(file, kNone); // a module of its own is no macro module of it
    auto out = written(file, name, at, below);
    if (!out.refs.empty() && !out.doubt) {
        return out;
    }
    depend_on_place(file);
    // Each `mod` that declares the file, once: modules by several paths share them.
    std::vector<std::pair<FileId, std::uint32_t>> declared;
    for (const auto& own : paths_.layout_.modules_of({file, {}})) {
        if (own.path.empty()) { // a crate's root, or a file nobody is known to declare
            continue;
        }
        const auto above = std::span(own.path).first(own.path.size() - 1);
        for (const auto root : own.roots) {
            for (const auto& module : paths_.modules_at({root, {}}, above)) {
                if (const auto row = paths_.module_row(module, own.path.back())) {
                    declared.emplace_back(module.file, *row);
                }
            }
        }
    }
    std::ranges::sort(declared);
    declared.erase(std::ranges::unique(declared).begin(), declared.end());
    for (const auto& [by, row] : declared) {
        const auto begin = rec(by).surface().defs.range[row].bytes.begin;
        if (walk.depth == ModWalk::max_depth) {
            out.doubt = true;
        } else if (walk.read.emplace(by, begin).second) {
            ++walk.depth;
            out.add(textual(by, name, begin, walk));
            --walk.depth;
        }
    }
    out.doubt = out.doubt || out.refs.size() > 1;
    return out;
}

RustFound RustPaths::Query::macros_of_crates(FileId file, std::string_view name) {
    RustFound out;
    depend_on_place(file);
    for (const auto root : paths_.layout_.roots_of(file)) {
        trace_->names.insert(ws_.strings.intern(rust_uses_of(ws_.files.path(root))));
        for (const auto& use : paths_.uses(root).all) {
            if (use.of_crate) {
                for (const auto crate : extern_crate({root, {}}, use).refs) {
                    exported(crate.file, name, out);
                }
            }
        }
    }
    out.doubt = !out.refs.empty();
    return out;
}

} // namespace ulsp::analysis::resolve
