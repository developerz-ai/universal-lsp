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

using extract::kNone;
using extract::RefContext;

RustFound RustPaths::Query::item(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, bool glob) {
    constexpr int max_depth = 128; // a chain of re-exports, each with its path
    name = rust_unescaped(name);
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
    auto& open = slot->second;
    if (!first) {
        cut_ = cut_ || open.cut || !open.answer;
        if (open.answer) {
            trace_->add(open.answer->trace);
            return open.answer->found;
        }
        return open.declared;
    }
    if (depth_ == max_depth) {
        cut_ = open.cut = true;
        open.answer = Answer{};
        return {};
    }
    Answer answer;
    answer.trace.names.insert(sid);
    auto* const around = std::exchange(trace_, &answer.trace);
    const bool cut = std::exchange(cut_, false);
    ++depth_;
    answer.found = look(in, name, need, from, asker, open);
    --depth_;
    open.cut = cut_;
    cut_ = cut_ || cut;
    trace_ = around;
    trace_->add(answer.trace);
    open.answer = answer;
    return answer.found;
}

void RustPaths::Query::keep() {
    for (auto& [key, open] : open_) {
        if (!open.cut && open.answer) {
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
        return walk(root(from), path.subspan(1), need, from);
    }
    if (first == "self" || first == "super") {
        RustFound at;
        at.refs.push_back(ref_of(from));
        std::size_t i = 0;
        for (; i < path.size() && (path[i] == "self" || path[i] == "super"); ++i) {
            if (path[i] == "super") {
                RustFound up; // each module once, however many of those below it are in it
                up.doubt = at.doubt;
                for (const auto ref : at.refs) {
                    up.add(parent(space_of(ref))); // in doubt above what no root declares
                }
                at = std::move(up);
            }
        }
        at.doubt = at.doubt || at.refs.size() > 1; // lib.rs and main.rs, for one
        return walk(std::move(at), path.subspan(i), need, from);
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
            here = or_crate(item(from, first, std::nullopt, from), from, first);
            here.doubt = here.doubt || paths_.undeclared(from, first);
            out = walk(here, rest, need, from);
        }
        // A module of the name hides the crate, and a file no `mod` declares is none.
        if ((here.refs.empty() && !here.external) || paths_.undeclared(from, first)) {
            const auto crate = crate_named(from, name);
            auto there = walk(crate, rest, need, from);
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
                               : walk(top, path.subspan(first.empty() ? 1 : 0), need, from);
        if (!there.refs.empty() && there.refs != out.refs) {
            out.add(there);
            out.doubt = out.doubt || edition == 0;
        }
    }
    out.external = out.external || out.refs.empty();
    return out;
}

RustFound RustPaths::Query::used(const RustSpace& from, const RustUse& use, RustNeed need) {
    if (use.of_crate && !use.path.empty()) {
        return need ? RustFound{.refs = {}, .external = true, .doubt = false}
                    : extern_crate(from, use);
    }
    if (need == RefContext::macro && use.path.size() == 1) { // `pub(crate) use m;`
        const auto at = rec(from.file).surface().imports.range[use.row].bytes.begin;
        if (auto above = textual(from.file, use.path.front(), at); !above.refs.empty()) {
            return above;
        }
    }
    return path(from, use.path, need, use.bound);
}

RustFound RustPaths::Query::walk(RustFound start, std::span<const std::string> rest, RustNeed need,
                                 const RustSpace& from) {
    auto now = std::move(start);
    now.external = false; // what it may be beside `refs` is the caller's to say
    now.doubt = now.doubt && !now.refs.empty();
    for (std::size_t i = 0; i < rest.size() && !now.refs.empty(); ++i) {
        const auto last = i + 1 == rest.size() ? need : std::nullopt;
        auto next = in_each(now.refs, now.refs.size() > 1, rest[i], last, from, false);
        next.follow(now);
        now = std::move(next);
    }
    return now;
}

RustFound RustPaths::Query::files(FileId file, const RustUse& use,
                                  const std::optional<RustFound>& start) {
    const RustSpace from{file, use.space};
    RustFound out;
    // Of `net::TcpStream`, under an `#[cfg]`, `net` is certain. The start of its own crate, the
    // `crate` of `crate::net`, says nothing of what it needs.
    const auto own = [&] {
        const auto& first = use.path.front();
        return first == "crate" || first == "self" || first == "super";
    };
    for (std::size_t length = use.path.size(); length > 0; --length) {
        if (length == 1 && !out.refs.empty() && own()) {
            break;
        }
        const bool whole = length == use.path.size() && !use.glob;
        const auto part = std::span(use.path).first(length);
        auto found = start   ? walk(*start, part.subspan(1), std::nullopt, from)
                     : whole ? used(from, use, std::nullopt)
                             : path(from, part, std::nullopt, {});
        if (!found.refs.empty() && (out.refs.empty() || found.sure())) {
            out = std::move(found);
        }
        if (!out.refs.empty() && out.sure()) {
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

RustFound RustPaths::one_of(const RustSpace& in, std::string_view name, RustNeed need,
                            const RustSpace& from, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.one_of(in, name, need, from, false, false); });
}

RustFound RustPaths::in_each(std::span<const SymRef> modules, bool others, std::string_view name,
                             RustNeed need, const RustSpace& from, RustTrace& trace) {
    return asked(trace,
                 [&](Query& q) { return q.in_each(modules, others, name, need, from, false); });
}

RustFound RustPaths::path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                          std::string_view binds, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.path(from, path, need, binds); });
}

RustFound RustPaths::walk(RustFound start, std::span<const std::string> rest, RustNeed need,
                          const RustSpace& from, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.walk(std::move(start), rest, need, from); });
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

RustFound RustPaths::or_crate(RustFound start, const RustSpace& from, std::string_view name,
                              RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.or_crate(std::move(start), from, name); });
}

RustFound RustPaths::shown(RustFound modules, const RustSpace& from, std::string_view name,
                           RustNeed need, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.shown(std::move(modules), from, name, need); });
}

RustFound RustPaths::files(FileId file, const RustUse& use, const std::optional<RustFound>& start,
                           RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.files(file, use, start); });
}

} // namespace ulsp::analysis::resolve
