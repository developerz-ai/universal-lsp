#include "rust_paths.hpp"

#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_query.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;
using extract::Visibility;

/// What a path goes on from: `module::f`, `Enum::Variant`, `Type::new`.
bool goes_on(DefKind kind) {
    return accepts(RefContext::type, kind);
}

} // namespace

RustSees RustPaths::Query::seen(Visibility visibility, const Asker& asker) {
    if (visibility == Visibility::public_) {
        return RustSees::yes;
    }
    if (asker.glob && visibility != Visibility::internal) {
        return asker.inside;
    }
    return asker.crate == RustSees::no ? RustSees::no : RustSees::yes;
}

void RustPaths::Query::declared(const RustSpace& in, std::string_view name, RustNeed need,
                                const Asker& asker, bool& conditional, RustFound& out) {
    const auto& record = rec(in.file);
    const auto& facts = record.surface();
    if (!need) {
        trace_->stems.insert(ws_.strings.intern(name));
    }
    const auto sid = ws_.strings.find(rust_joined(in.inner, name));
    const auto rows = sid ? record.rust_qualified.find(*sid) : std::span<const std::uint32_t>{};
    // The file of `mod name;`, or of no `mod` at all (a crate may be meant); never
    // that of a `mod name { ... }` alone, beside which a file of its name is stray.
    // `#[cfg]` may keep both forms: then both are answers.
    bool inline_module = false;
    bool file_module = false;
    bool conditional_file = false; // `#[cfg(..)] mod name;`
    // A file with no `mod` for it is seen as what its crate alone has.
    auto file_seen = seen(Visibility::internal, asker);
    for (const auto row : rows) {
        if (facts.defs.kind[row] == DefKind::module) {
            const bool file = rust_out_of_line(record, row);
            (file ? file_module : inline_module) = true;
            conditional_file = conditional_file || (file && this->conditional(in.file, row));
            file_seen = file ? seen(facts.defs.visibility[row], asker) : file_seen;
            if (const auto path = file ? paths_.path_of(in, row) : std::nullopt) {
                trace_->stems.insert(ws_.strings.intern(paths::stem(*path))); // it may appear
            }
        }
    }
    const auto files = need || (inline_module && !file_module) ? std::vector<FileId>{}
                                                               : paths_.module_files(in, name);
    if (!files.empty() && file_seen != RustSees::no) {
        for (const auto file : files) {
            out.refs.push_back({file, kNone});
        }
        // With no `mod name;` here the file is no module of this one: a crate may be meant.
        conditional =
            conditional || conditional_file || !file_module || file_seen == RustSees::maybe;
    }
    const auto add = [&](const auto& wanted) {
        for (const auto row : rows) {
            ++ws_.candidates_examined;
            const auto kind = facts.defs.kind[row];
            const auto around = facts.defs.parent[row];
            if (is_member(facts, row) || !wanted(kind) || rust_associated(record, row) ||
                (!files.empty() && kind == DefKind::module && rust_out_of_line(record, row))) {
                continue;
            }
            const bool variant = around != kNone && facts.defs.kind[around] != DefKind::module;
            const auto shown = variant ? RustSees::yes : seen(facts.defs.visibility[row], asker);
            if (shown == RustSees::no) {
                continue;
            }
            out.refs.push_back({in.file, row});
            conditional =
                conditional || shown == RustSees::maybe || this->conditional(in.file, row);
        }
    };
    const bool macros = need && rust_macro_name(*need) && ws_.cargo.proc_macros(in.file);
    add([&](DefKind kind) {
        return need ? rust_accepts(*need, kind) || (macros && kind == DefKind::function)
                    : goes_on(kind);
    });
    if (need && out.refs.empty()) {
        add([&](DefKind kind) { return rust_value_as_type(*need, kind); });
    }
}

RustFound RustPaths::Query::through(FileId file, const RustUse& use, std::string_view name,
                                    RustNeed need) {
    const RustSpace here{file, use.space};
    const auto shown = used(here, use, std::nullopt);
    RustFound out{.refs = {}, .external = shown.external, .doubt = false};
    for (const auto ref : shown.refs) {
        out.add(item(space_of(ref), name, need, here, true));
    }
    out.doubt = out.doubt || (shown.doubt && !out.refs.empty());
    return out;
}

RustSees RustPaths::Query::sees(const RustSpace& from, const RustSpace& in,
                                std::string_view restriction) {
    depend_on_place(from.file);
    depend_on_place(in.file);
    return paths_.layout_.sees(from, in, restriction);
}

RustFound RustPaths::Query::imported(const RustSpace& in, std::string_view name, RustNeed need,
                                     const RustSpace& from, RustSees inside, bool through_globs) {
    trace_->names.insert(ws_.strings.intern(rust_uses_of(ws_.files.path(in.file))));
    const auto& uses = paths_.uses(in.file);
    const auto module = ref_of(in);
    if (!in.inner.empty() && module.def == kNone) {
        return {}; // an enum: no `use` in it
    }
    // The last byte of a module is in none of those inside it.
    const auto at = module.def == kNone
                        ? ScopedRows<Sid>::kOpen
                        : rec(in.file).surface().defs.range[module.def].bytes.end - 1;
    // A restricted re-export is seen in the module it names and those inside it;
    // where that is not known, it may be: an answer in doubt.
    const auto shown = [&](const RustUse& use) {
        ++ws_.candidates_examined;
        if (use.in_block || use.space != in.inner) {
            return RustSees::no;
        }
        if (use.reexport || inside == RustSees::yes) {
            return RustSees::yes;
        }
        return use.restriction.empty() ? inside : sees(from, in, use.restriction);
    };
    RustFound out;
    bool missed = false;
    // An answer of a `use` an `#[cfg]` may leave out: what it hides may be meant.
    bool conditional = false;
    if (const auto sid = ws_.strings.find(name)) {
        uses.named.around(*sid, at, [&](const auto& entry) {
            const auto& use = uses.all[entry.row];
            if (const auto seen = shown(use); seen != RustSees::no) {
                const auto one = used(in, use, need);
                missed = missed || one.refs.empty();
                // Whatever it leads to, a crate not indexed too, the build may leave it out.
                conditional =
                    conditional || seen == RustSees::maybe || this->conditional(in.file, use);
                out.add(one);
            }
            return true;
        });
    }
    if (!through_globs || ((!out.refs.empty() || out.external) && !conditional)) {
        out.doubt = out.doubt || missed || conditional; // another `use` is meant elsewhere
        return out;
    }
    std::vector<std::pair<const RustUse*, bool>> globs; // and whether it may be unseen
    uses.globs.around(0, at, [&](const auto& entry) {
        const auto& use = uses.all[entry.row];
        if (const auto seen = shown(use); seen != RustSees::no) {
            globs.emplace_back(&use, seen == RustSees::maybe);
        }
        return true;
    });
    for (const auto& [use, unseen] : globs) {
        auto one = through(in.file, *use, name, need);
        one.external = false; // a crate's glob says nothing about this name
        conditional =
            conditional || (!one.refs.empty() && (unseen || this->conditional(in.file, *use)));
        out.add(one);
    }
    out.doubt = out.doubt || conditional;
    return out;
}

bool RustPaths::Query::bound_as_other(const RustSpace& in, std::string_view name, RustNeed need,
                                      const RustSpace& from, const Asker& asker) {
    constexpr std::array<RustNeed, 3> kinds{std::nullopt, RefContext::read, RefContext::macro};
    return std::ranges::any_of(kinds, [&](RustNeed other) {
        return other != need && !imported(in, name, other, from, asker.inside, false).refs.empty();
    });
}

RustFound RustPaths::Query::look(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, const Asker& asker, Open& open) {
    RustFound out;
    bool conditional = false;
    declared(in, name, need, asker, conditional, out);
    if (need == RefContext::macro && in.inner.empty() && paths_.layout_.is_root(in.file)) {
        exported(in.file, name, conditional, out); // `#[macro_export]`: at the crate's root
    }
    if (out.refs.empty()) {
        return imported(in, name, need, from, asker.inside, true);
    }
    if (!conditional) {
        open.declared = out;
    }
    // A name both declared and imported by a `use` compiles only when an `#[cfg]`
    // keeps one of them out: which one is the build's to say. A glob is shadowed,
    // unless the declaration is under an `#[cfg]` that may leave it out.
    const auto also = imported(in, name, need, from, asker.inside, conditional);
    const bool outside = also.external && !bound_as_other(in, name, need, from, asker);
    if (conditional || outside || std::ranges::any_of(also.refs, [&](SymRef ref) {
            return std::ranges::find(out.refs, ref) == out.refs.end();
        })) {
        out.add(also);
        out.doubt = true;
    }
    return out;
}

RustFound RustPaths::Query::item(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, bool glob) {
    constexpr int max_depth = 128; // a chain of re-exports, each with its path
    const auto sid = ws_.strings.intern(name);
    depend_on_place(from.file);
    depend_on_place(in.file);
    const Asker asker{.inside = paths_.layout_.inside(from, in),
                      .crate = paths_.layout_.same_crate(from.file, in.file),
                      .glob = glob};
    const Key key{in,
                  sid,
                  need ? static_cast<int>(*need) : -1,
                  static_cast<int>(asker.inside),
                  static_cast<int>(asker.crate),
                  glob,
                  paths_.uses(in.file).restricted ? from : RustSpace{}};
    if (const auto known = paths_.answers_.find(key); known != paths_.answers_.end()) {
        trace_->add(known->second.trace);
        return known->second.found;
    }
    trace_->names.insert(sid);
    const auto [slot, first] = open_.try_emplace(key);
    if (!first) {
        if (const auto& answer = slot->second.answer) {
            trace_->add(answer->trace);
            return answer->found;
        }
        cut_ = true;
        return slot->second.declared;
    }
    if (depth_ == max_depth) {
        cut_ = true;
        slot->second.answer = Answer{};
        return {};
    }
    Answer answer;
    answer.trace.names.insert(sid);
    auto* const around = std::exchange(trace_, &answer.trace);
    ++depth_;
    answer.found = look(in, name, need, from, asker, slot->second);
    --depth_;
    trace_ = around;
    trace_->add(answer.trace);
    slot->second.answer = answer;
    return answer.found;
}

void RustPaths::Query::keep() {
    for (auto& [key, open] : open_) {
        if (!cut_ && open.answer) {
            paths_.answers_.emplace(key, std::move(*open.answer));
        }
    }
}

RustFound RustPaths::Query::path(const RustSpace& from, std::span<const std::string> path,
                                 RustNeed need, std::string_view binds) {
    if (path.empty()) {
        return {}; // `use *;`, half typed: no path, so nothing it leads to
    }
    const auto& first = path.front();
    if (first == "crate") {
        const auto start = root(from);
        auto out = walk(start.refs, path.subspan(1), need, from);
        out.doubt = out.doubt || (start.doubt && !out.refs.empty());
        return out;
    }
    if (first == "self" || first == "super") {
        std::vector<SymRef> at{ref_of(from)};
        bool guessed = false; // a module above no root is known to declare
        std::size_t i = 0;
        for (; i < path.size() && (path[i] == "self" || path[i] == "super"); ++i) {
            if (path[i] == "super") {
                RustFound up; // each module once, however many of those below it are in it
                for (const auto ref : at) {
                    up.add(parent(space_of(ref)));
                }
                guessed = guessed || up.doubt;
                at = std::move(up.refs);
            }
        }
        const bool several = at.size() > 1; // lib.rs and main.rs, for one
        auto out = walk(std::move(at), path.subspan(i), need, from);
        out.doubt = out.doubt || ((several || guessed) && !out.refs.empty());
        return out;
    }
    // Which crate `a::b` starts in is the edition's to say: in this module or a crate
    // called `a` (2018), or at this crate's root (2015). Where no manifest says which
    // one it is, both are read, and two answers are in doubt.
    const auto edition = paths_.layout_.edition(from.file);
    const auto name = first.empty() && path.size() > 1 ? std::string_view(path[1]) : first;
    const auto rest = path.subspan(first.empty() ? std::min<std::size_t>(path.size(), 2) : 1);
    RustFound out;
    if (edition != CargoManifest::kFirstEdition) {
        RustFound here;
        // `use a;` is no `a` of this module, which it binds; `use a as b;` is.
        if ((path.size() > 1 || first != binds) && !first.empty()) {
            here = item(from, first, std::nullopt, from);
            out = walk(here.refs, rest, need, from);
            out.doubt = out.doubt || (here.doubt && !out.refs.empty());
            out.doubt = out.doubt || (!out.refs.empty() && paths_.undeclared(from, first));
        }
        // A module of the name hides the crate, and a file no `mod` declares is none.
        if ((here.refs.empty() && !here.external) || paths_.undeclared(from, first)) {
            const auto crate = crate_named(from, name);
            auto there = walk(crate.refs, rest, need, from);
            there.doubt = there.doubt || (crate.doubt && !there.refs.empty());
            if (!there.refs.empty() || crate.external) {
                out = std::move(there);
            }
        }
    }
    if (edition == CargoManifest::kFirstEdition || edition == 0) {
        const bool at_root = from.inner.empty() && paths_.layout_.is_root(from.file);
        const auto top = root(from);
        const auto there = at_root && !out.refs.empty()
                               ? RustFound{}
                               : walk(top.refs, path.subspan(first.empty() ? 1 : 0), need, from);
        if (!there.refs.empty() && there.refs != out.refs) {
            out.add(there);
            out.doubt = out.doubt || edition == 0 || top.doubt;
        }
    }
    out.external = out.external || out.refs.empty();
    return out;
}

RustFound RustPaths::Query::used(const RustSpace& from, const RustUse& use, RustNeed need) {
    if (use.of_crate && !use.path.empty()) {
        return need ? RustFound{.refs = {}, .external = true, .doubt = false}
                    : crate_named(from, use.path.front());
    }
    if (need == RefContext::macro && use.path.size() == 1) { // `pub(crate) use m;`
        const auto at = rec(from.file).surface().imports.range[use.row].bytes.begin;
        if (auto above = textual(from.file, use.path.front(), at); !above.refs.empty()) {
            return above;
        }
    }
    return path(from, use.path, need, use.bound);
}

RustFound RustPaths::Query::walk(std::vector<SymRef> at, std::span<const std::string> rest,
                                 RustNeed need, const RustSpace& from) {
    RustFound now{.refs = std::move(at), .external = false, .doubt = false};
    for (std::size_t i = 0; i < rest.size() && !now.refs.empty(); ++i) {
        RustFound next;
        next.doubt = now.doubt;
        for (const auto ref : now.refs) {
            next.add(
                item(space_of(ref), rest[i], i + 1 == rest.size() ? need : std::nullopt, from));
        }
        now = std::move(next);
    }
    return now;
}

RustFound RustPaths::Query::files(FileId file, const RustUse& use) {
    const RustSpace from{file, use.space};
    RustFound out;
    // Of `net::TcpStream`, under an `#[cfg]`, `net` is certain. The start of its own crate, the
    // `crate` of `crate::net`, says nothing of what it needs.
    const auto own = [&] {
        const auto& start = use.path.front();
        return start == "crate" || start == "self" || start == "super";
    };
    for (std::size_t length = use.path.size(); length > 0; --length) {
        if (length == 1 && !out.refs.empty() && own()) {
            break;
        }
        const bool whole = length == use.path.size() && !use.glob;
        auto found = whole ? used(from, use, std::nullopt)
                           : path(from, std::span(use.path).first(length), std::nullopt, {});
        if (!found.refs.empty() && (out.refs.empty() || !found.doubt)) {
            out = std::move(found);
        }
        if (!out.refs.empty() && !out.doubt) {
            break;
        }
    }
    for (auto& ref : out.refs) {
        ref.def = kNone;
    }
    const auto again = std::ranges::unique(out.refs);
    out.refs.erase(again.begin(), again.end());
    return out;
}

template <class Ask>
auto RustPaths::asked(RustTrace& trace, const Ask& ask) {
    Query query(*this, trace);
    auto found = ask(query);
    query.keep();
    return found;
}

RustFound RustPaths::item(const RustSpace& in, std::string_view name, RustNeed need,
                          const RustSpace& from, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.item(in, name, need, from); });
}

RustFound RustPaths::path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                          std::string_view binds, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.path(from, path, need, binds); });
}

RustFound RustPaths::walk(std::vector<SymRef> at, std::span<const std::string> rest, RustNeed need,
                          const RustSpace& from, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.walk(std::move(at), rest, need, from); });
}

RustFound RustPaths::through(FileId file, const RustUse& use, std::string_view name, RustNeed need,
                             RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.through(file, use, name, need); });
}

RustFound RustPaths::used(const RustSpace& from, const RustUse& use, RustNeed need,
                          RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.used(from, use, need); });
}

RustFound RustPaths::textual(FileId file, std::string_view name, std::uint32_t at,
                             RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.textual(file, name, at); });
}

RustHands RustPaths::hands(FileId file, std::uint32_t call, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.hands(file, call); });
}

RustFound RustPaths::macros_of_crates(FileId file, std::string_view name, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.macros_of_crates(file, name); });
}

RustFound RustPaths::crate_named(const RustSpace& from, std::string_view name, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.crate_named(from, name); });
}

RustFound RustPaths::files(FileId file, const RustUse& use, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.files(file, use); });
}

} // namespace ulsp::analysis::resolve
