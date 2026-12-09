// C++ using-directives and using-declarations: names brought into scope from
// a namespace. Extraction reports them as imports with `using_` set
// (`@import.using`, `@import.using.namespace`), whose spec is the operand as
// written and whose `scope_end` is where the block, namespace body or file it
// is written in ends; the resolver never resolves them as files.
//
// They apply where C++ says, to the extent one file and its direct includes
// show it:
//   - a statement in a function: from it to the end of its block;
//   - a statement in a namespace (or the file): from it on, wherever that
//     namespace continues in the file, and in files that include this one;
//   - a directive brings in what the nominated namespace's own namespace-scope
//     using statements bring in (transitively, each namespace once);
//   - the operand is looked up from the namespace the statement is written in
//     outward, among what is declared there (`::a` is the global `a` only);
//   - a declaration introduces the overloads declared before it.
#include "lookup.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

namespace ulsp::analysis::resolve {
namespace {

std::string_view last_segment(std::string_view qualified) {
    const auto cut = qualified.rfind("::");
    return cut == std::string_view::npos ? qualified : qualified.substr(cut + 2);
}

// `a :: b` -> `a::b`: the segments, whatever the spacing.
std::string normalized(std::string_view spec) {
    std::string out;
    for (const char c : spec) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            out += c;
        }
    }
    return out;
}

std::uint64_t key(UsingRef u) {
    return (std::uint64_t{u.file} << 33U) | (std::uint64_t{u.directive} << 32U) | u.k;
}

std::string_view namespace_of(const FileRecord& r, const FileRecord::Using& u) {
    return u.name_space == extract::kNone
               ? std::string_view{}
               : r.facts().str(r.facts().defs.qualified_name[u.name_space]);
}

const FileRecord::Using& statement(const Workspace& ws, UsingRef u) {
    const auto& r = ws.records[u.file];
    return u.directive ? r.using_directives[u.k] : r.using_declarations[u.k];
}

// `inner` is `outer` or nested in it (`""` is the global namespace).
bool within(std::string_view inner, std::string_view outer) {
    return outer.empty() || inner == outer ||
           (inner.starts_with(outer) && inner.substr(outer.size(), 2) == "::");
}

} // namespace

void index_usings(StringPool& strings, FileRecord& record) {
    const auto& facts = record.facts();
    const auto& im = facts.imports;
    const auto& defs = facts.defs;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    // Imports and definitions are both in document order: one walk finds the
    // innermost definition each statement is written in.
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.using_[i] == extract::kNotUsing) {
            continue;
        }
        const auto at = im.range[i].bytes;
        while (next < defs.size() && defs.range[next].bytes.begin <= at.begin) {
            open.push_back(next++);
        }
        while (!open.empty() && defs.range[open.back()].bytes.end < at.end) {
            open.pop_back();
        }
        const auto innermost = open.empty() ? extract::kNone : open.back();
        auto name_space = innermost;
        while (name_space != extract::kNone && defs.kind[name_space] != extract::DefKind::module) {
            name_space = defs.parent[name_space];
        }
        FileRecord::Using u{.import = i,
                            .name_space = name_space,
                            .namespace_scope = innermost == name_space,
                            .operand = normalized(facts.str(im.spec[i]))};
        if (im.using_[i] == extract::kUsingDirective) {
            record.using_directives.push_back(std::move(u));
        } else {
            by_name.emplace_back(strings.intern(last_segment(u.operand)),
                                 static_cast<std::uint32_t>(record.using_declarations.size()));
            record.using_declarations.push_back(std::move(u));
        }
    }
    record.using_declarations_by_name = Index(std::move(by_name));
}

void add_usings(Workspace& ws, FileId file) {
    const auto& r = ws.records[file];
    if (r.using_directives.empty() && r.using_declarations.empty()) {
        return;
    }
    ws.using_files.insert(file);
    for (const bool directive : {true, false}) {
        const auto& list = directive ? r.using_directives : r.using_declarations;
        for (std::uint32_t k = 0; k < list.size(); ++k) {
            if (list[k].namespace_scope) {
                ws.namespace_usings[ws.strings.intern(namespace_of(r, list[k]))].push_back(
                    {file, directive, k});
            }
        }
    }
}

void remove_usings(Workspace& ws, FileId file) {
    if (!ws.using_files.contains(file)) {
        return;
    }
    ws.using_files.erase(file);
    std::vector<Sid> emptied;
    for (auto& [ns, refs] : ws.namespace_usings) {
        std::erase_if(refs, [file](UsingRef u) { return u.file == file; });
        if (refs.empty()) {
            emptied.push_back(ns);
        }
    }
    for (const auto ns : emptied) {
        ws.namespace_usings.erase(ns);
    }
}

std::vector<std::string> using_surface(const FileRecord& record) {
    const auto& facts = record.facts();
    std::vector<std::string> out;
    for (const bool directive : {true, false}) {
        for (const auto& u : directive ? record.using_directives : record.using_declarations) {
            // Its place among the file's definitions too: a declaration
            // introduces the overloads before it, so moving it past one moves
            // what it says. Definitions are in document order.
            const auto at = facts.imports.range[u.import].bytes.begin;
            const auto before = std::ranges::partition_point(
                facts.defs.range, [at](const extract::Range& r) { return r.bytes.begin < at; });
            out.push_back(std::string(directive ? "namespace " : "") + u.operand + " in " +
                          std::string(namespace_of(record, u)) + (u.namespace_scope ? "" : " {}") +
                          " after " + std::to_string(before - facts.defs.range.begin()));
        }
    }
    return out;
}

const std::string& Lookup::using_target(UsingRef u) {
    if (const auto it = using_targets_.find(key(u)); it != using_targets_.end()) {
        return it->second;
    }
    const auto& r = rec(u.file);
    const auto& s = statement(ws_, u);
    const auto written = r.facts().imports.range[s.import].bytes.begin;
    std::string_view operand = s.operand;
    const bool absolute = operand.starts_with("::");
    operand.remove_prefix(absolute ? 2 : 0);
    // Every spelling probed below ends in the operand's last name: a
    // definition of that name appearing or vanishing anywhere re-resolves
    // this file (ReverseNames), a nearer `outer::a` included.
    consult(last_segment(operand));
    // Declared where the statement is written: in another file (a header),
    // or earlier in its own.
    auto declared = [&](std::string_view qname) {
        const auto qsid = ws_.strings.find(qname);
        return qsid && std::ranges::any_of(ws_.names.by_qname(*qsid), [&](const NameEntry& e) {
                   return e.family == r.family &&
                          (!u.directive || e.kind == extract::DefKind::module) &&
                          (e.ref.file != u.file ||
                           r.facts().defs.range[e.ref.def].bytes.begin < written);
               });
    };
    std::string scope(absolute ? std::string_view{} : namespace_of(r, s));
    std::string found;
    for (;;) {
        auto q = scope.empty() ? std::string(operand) : scope + "::" + std::string(operand);
        if (declared(q)) {
            found = std::move(q);
            break;
        }
        if (scope.empty()) {
            break;
        }
        const auto cut = scope.rfind("::");
        scope.resize(cut == std::string::npos ? 0 : cut);
    }
    return using_targets_.emplace(key(u), std::move(found)).first->second;
}

Outcome Lookup::used(std::string_view text, extract::RefContext context, std::uint32_t enclosing) {
    const auto& facts = self_.facts();
    const auto& im = facts.imports;
    // The namespace the reference is written in (`""`: the global one).
    auto here = enclosing;
    while (here != extract::kNone && facts.defs.kind[here] != extract::DefKind::module) {
        here = facts.defs.parent[here];
    }
    const auto here_q =
        here == extract::kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[here]);

    // A file's statements that may bring `text` in: every directive, and the
    // declarations of that name only (found by it, never by a scan).
    const auto text_sid = ws_.strings.find(text);
    auto candidates = [&](const FileRecord& r, auto&& each) {
        for (std::uint32_t k = 0; k < r.using_directives.size(); ++k) {
            each(true, k);
        }
        if (text_sid) {
            for (const auto k : r.using_declarations_by_name.find(*text_sid)) {
                each(false, k);
            }
        }
    };
    // Every statement that reaches the reference: this file's, then the
    // namespace-scope ones of the files it includes before the reference.
    std::vector<UsingRef> reach;
    candidates(self_, [&](bool directive, std::uint32_t k) {
        const auto& u = statement(ws_, {file_, directive, k});
        if (at_ < im.range[u.import].bytes.end) {
            return; // never before it is written
        }
        if (u.namespace_scope ? within(here_q, namespace_of(self_, u))
                              : at_ < im.scope_end[u.import]) {
            reach.push_back({file_, directive, k});
        }
    });
    for (std::uint32_t i = 0; i < im.size() && i < self_.imports.size(); ++i) {
        if (im.using_[i] != extract::kNotUsing || at_ < im.range[i].bytes.end) {
            continue;
        }
        for (const auto t : self_.imports[i].targets) {
            const auto& h = rec(t);
            if (t == file_ || !h.live) {
                continue;
            }
            candidates(h, [&](bool directive, std::uint32_t k) {
                const auto& u = statement(ws_, {t, directive, k});
                if (u.namespace_scope && within(here_q, namespace_of(h, u))) {
                    reach.push_back({t, directive, k});
                }
            });
        }
    }
    if (reach.empty()) {
        return {};
    }

    std::vector<SymRef> found;
    // A declaration introduces the overloads declared before it; a
    // directive, everything the namespace has.
    auto collect = [&](std::string_view qname, const UsingRef* declaration) {
        const auto qsid = ws_.strings.find(qname);
        if (!qsid) {
            return;
        }
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family != self_.family || !e.global || !reachable(e) ||
                !accepts(context, e.kind)) {
                continue;
            }
            if (declaration != nullptr && e.ref.file == declaration->file &&
                rec(e.ref.file).facts().defs.range[e.ref.def].bytes.begin >=
                    rec(declaration->file)
                        .facts()
                        .imports.range[statement(ws_, *declaration).import]
                        .bytes.begin) {
                continue;
            }
            found.push_back(e.ref);
        }
    };
    std::vector<std::string> visited; // namespaces whose directives were followed
    std::vector<UsingRef> work = std::move(reach);
    std::string qname;
    while (!work.empty()) {
        const auto u = work.back();
        work.pop_back();
        const auto& target = using_target(u);
        if (target.empty()) {
            continue;
        }
        if (!u.directive) {
            if (last_segment(statement(ws_, u).operand) == text) {
                collect(target, &u); // `using a::b::T;`
            }
            continue;
        }
        if (std::ranges::find(visited, target) != visited.end()) {
            continue; // each namespace once: directives may form a cycle
        }
        visited.push_back(target);
        qname.assign(target);
        qname += "::";
        qname += text;
        collect(qname, nullptr); // `using namespace a::b;`
        // ...and what a::b's own namespace-scope using statements bring in.
        if (const auto ns = ws_.strings.find(target)) {
            if (const auto it = ws_.namespace_usings.find(*ns); it != ws_.namespace_usings.end()) {
                work.insert(work.end(), it->second.begin(), it->second.end());
            }
        }
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
