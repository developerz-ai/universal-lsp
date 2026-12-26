// Where a Rust macro name leads. `macro_rules! m` is in scope by its place in the text:
// below it, in the modules declared below it, and past the end of a `#[macro_use]`
// module. `#[macro_export]` puts one at the root of its crate too, where paths find it.
#include "records.hpp"
#include "rust_query.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;

void RustPaths::Query::exported(FileId root, std::string_view name, bool& conditional,
                                RustFound& out) {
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
            conditional = conditional || same == RustSees::maybe ||
                          record.rust_conditional(e.ref.def) ||
                          paths_.macro_uncertain(e.ref, *trace_);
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
        const bool conditional = record.rust_conditional(row) || one.doubt ||
                                 paths_.macro_uncertain({file, row}, *trace_);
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
                for (const auto crate : crate_named({root, {}}, use.path.front()).refs) {
                    exported(crate.file, name, out.doubt, out);
                }
            }
        }
    }
    out.doubt = !out.refs.empty();
    return out;
}

bool RustPaths::macro_uncertain(SymRef item, RustTrace& trace) {
    const auto& facts = ws_.records[item.file].surface();
    const auto at = facts.defs.range[item.def].bytes.begin;
    constexpr std::size_t max_proof_depth = 32;
    if (proving_payloads_.size() >= max_proof_depth ||
        !proving_payloads_.emplace(item.file, item.def).second) {
        return true; // a payload cannot prove the macro that would emit itself
    }

    struct Proof {
        std::set<std::pair<FileId, std::uint32_t>>& active;
        SymRef item;

        ~Proof() { active.erase({item.file, item.def}); }
    } proof{proving_payloads_, item};

    auto [held, added] = macro_payloads_.try_emplace(item.file);
    if (added) {
        for (std::uint32_t i = 0; i < facts.macro_items.size(); ++i) {
            held->second.add(0, facts.macro_items[i].begin, facts.macro_items[i].end, i);
        }
        held->second.index();
    }
    // Copy enclosing rows before resolving names, which may grow the cache.
    std::vector<std::uint32_t> enclosing;
    ws_.candidates_examined += held->second.around(0, at, [&](const auto& entry) {
        enclosing.push_back(entry.row);
        return true;
    });
    for (const auto i : enclosing) {
        const auto invocation = facts.macro_item_at[i];
        const auto name = facts.str(facts.macro_item_names[i]);
        auto owner = extract::definition_at(facts, invocation);
        while (owner != kNone && facts.defs.kind[owner] != DefKind::module) {
            owner = facts.defs.parent[owner];
        }
        const RustSpace here{
            item.file, owner == kNone ? std::string{}
                                      : std::string(facts.str(facts.defs.qualified_name[owner]))};
        std::vector<std::string> segments;
        for (auto rest = name;;) {
            const auto cut = rest.find("::");
            segments.emplace_back(rest.substr(0, cut));
            if (cut == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(cut + 2);
        }
        RustFound binding;
        if (segments.size() > 1) {
            binding = path(here, segments, extract::RefContext::macro, {}, trace);
        } else {
            binding = textual(item.file, name, invocation, trace);
            if (binding.refs.empty()) {
                const auto& imports = uses(item.file);
                if (const auto sid = ws_.strings.find(name)) {
                    imports.named.around(*sid, invocation, [&](const auto& entry) {
                        const auto& use = imports.all[entry.row];
                        if (use.space == here.inner) {
                            binding.add(used(here, use, extract::RefContext::macro, trace));
                            binding.doubt = binding.doubt || use.conditional;
                        }
                        return true;
                    });
                }
                if (binding.refs.empty() && !binding.external) {
                    imports.globs.around(0, invocation, [&](const auto& entry) {
                        const auto& use = imports.all[entry.row];
                        if (use.space == here.inner) {
                            binding.add(
                                through(item.file, use, name, extract::RefContext::macro, trace));
                            binding.doubt = binding.doubt || use.conditional;
                        }
                        return true;
                    });
                }
                if (binding.refs.empty() && !binding.external) {
                    binding = this->item(here, name, extract::RefContext::macro, here, trace);
                }
            }
        }
        if (binding.doubt || binding.external || binding.refs.size() != 1) {
            return true;
        }
        const auto ref = binding.refs.front();
        const auto& record = ws_.records[ref.file];
        // Binding lookup has already proved its payload ancestry. Asking it again
        // here duplicates the predecessor chain on every level.
        if (record.rust_conditional(ref.def) ||
            (record.surface().defs.modifiers[ref.def] & extract::modifier::passes_items) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve
