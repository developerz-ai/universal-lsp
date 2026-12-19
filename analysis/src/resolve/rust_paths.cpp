#include "rust_paths.hpp"

#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "rust_uses.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;

/// What a path goes on from: `module::f`, `Enum::Variant`, `Type::new`.
bool goes_on(DefKind kind) {
    return accepts(extract::RefContext::type, kind);
}

} // namespace

/// One question and the ones it asks in turn. A re-export that leads back to a
/// question still open adds nothing to it.
class RustPaths::Query {
public:
    Query(RustPaths& paths, RustTrace& trace) : paths_(paths), ws_(paths.ws_), trace_(&trace) {}

    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   bool glob = false);
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   std::string_view binds);
    RustFound walk(std::vector<SymRef> at, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from);
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need);
    RustFound files(FileId file, const RustUse& use);

    RustFound spaces(FileId file, const RustUse& use) {
        return path({file, use.space}, use.path, std::nullopt, {});
    }

    /// Keeps the answers for later questions; not those a cycle or the limit cut
    /// short, which are this question's alone.
    void keep();

private:
    const FileRecord& rec(FileId file) const { return ws_.records[file]; }

    RustSpace space_of(SymRef ref) const {
        const auto& facts = rec(ref.file).surface();
        return {ref.file, ref.def == kNone
                              ? std::string{}
                              : std::string(facts.str(facts.defs.qualified_name[ref.def]))};
    }

    SymRef ref_of(const RustSpace& space) const;
    /// `from`: the module asking; `inside`: RustLayout::inside(from, in).
    RustFound look(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   bool inside, bool glob);
    /// `conditional`: some of what it adds is under an `#[cfg]`.
    void declared(const RustSpace& in, std::string_view name, RustNeed need, bool hidden,
                  bool& conditional, RustFound& out);
    RustFound imported(const RustSpace& in, std::string_view name, RustNeed need,
                       const RustSpace& from, bool inside, bool through_globs);
    /// RustLayout::sees, and what it read: the modules that declare either file.
    RustSees sees(const RustSpace& from, const RustSpace& in, std::string_view restriction);
    RustFound root(const RustSpace& from);
    std::vector<SymRef> parent(const RustSpace& space);
    std::vector<SymRef> module_at(std::string_view dir, const std::optional<RustCrate>& crate,
                                  std::string_view name);

    RustPaths& paths_;
    Workspace& ws_;
    RustTrace* trace_;                          // of the innermost question being answered
    std::map<Key, std::optional<Answer>> open_; // nullopt: being answered
    int depth_ = 0;
    bool cut_ = false;
};

SymRef RustPaths::Query::ref_of(const RustSpace& space) const {
    if (space.inner.empty()) {
        return {space.file, kNone};
    }
    const auto cut = space.inner.rfind("::");
    const auto row = paths_.module_row(
        {space.file, cut == std::string::npos ? std::string{} : space.inner.substr(0, cut)},
        std::string_view(space.inner).substr(cut == std::string::npos ? 0 : cut + 2));
    return {space.file, row.value_or(kNone)};
}

void RustPaths::Query::declared(const RustSpace& in, std::string_view name, RustNeed need,
                                bool hidden, bool& conditional, RustFound& out) {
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
    for (const auto row : rows) {
        if (facts.defs.kind[row] == DefKind::module) {
            const bool file = rust_out_of_line(record, row);
            (file ? file_module : inline_module) = true;
            conditional_file = conditional_file || (file && record.rust_conditional(row));
        }
    }
    const auto child =
        need || (inline_module && !file_module) ? std::nullopt : paths_.layout_.child(in, name);
    if (child) {
        out.refs.push_back({*child, kNone});
        conditional = conditional || conditional_file;
    }
    for (const auto row : rows) {
        ++ws_.candidates_examined;
        const auto kind = facts.defs.kind[row];
        const auto around = facts.defs.parent[row];
        if (member_kind(kind) || !(need ? accepts(*need, kind) : goes_on(kind)) ||
            rust_associated(record, row) ||
            (child && kind == DefKind::module && rust_out_of_line(record, row))) {
            continue;
        }
        const bool variant = around != kNone && facts.defs.kind[around] != DefKind::module;
        if (hidden && !variant && facts.defs.visibility[row] == extract::Visibility::unspecified) {
            continue; // a glob shows what is public alone
        }
        out.refs.push_back({in.file, row});
        conditional = conditional || record.rust_conditional(row);
    }
}

RustFound RustPaths::Query::through(FileId file, const RustUse& use, std::string_view name,
                                    RustNeed need) {
    const RustSpace here{file, use.space};
    const auto shown = path(here, use.path, std::nullopt, {});
    RustFound out{.refs = {}, .external = shown.external, .doubt = false};
    for (const auto ref : shown.refs) {
        out.add(item(space_of(ref), name, need, here, true));
    }
    out.doubt = out.doubt || (shown.doubt && !out.refs.empty());
    return out;
}

RustSees RustPaths::Query::sees(const RustSpace& from, const RustSpace& in,
                                std::string_view restriction) {
    for (const auto* space : {&from, &in}) {
        const auto dir = paths_.layout_.module_dir({space->file, {}});
        for (std::string_view rest = dir; !rest.empty();) {
            const auto cut = rest.find('/');
            trace_->names.insert(ws_.strings.intern(rest.substr(0, cut)));
            rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
        }
    }
    return paths_.layout_.sees(from, in, restriction);
}

RustFound RustPaths::Query::imported(const RustSpace& in, std::string_view name, RustNeed need,
                                     const RustSpace& from, bool inside, bool through_globs) {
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
        if (use.reexport || inside) {
            return RustSees::yes;
        }
        return use.restriction.empty() ? RustSees::no : sees(from, in, use.restriction);
    };
    RustFound out;
    bool missed = false;
    // An answer of a `use` an `#[cfg]` may leave out: what it hides may be meant.
    bool conditional = false;
    if (const auto sid = ws_.strings.find(name)) {
        uses.named.around(*sid, at, [&](const auto& entry) {
            const auto& use = uses.all[entry.row];
            if (const auto seen = shown(use); seen != RustSees::no) {
                const auto one = path(in, use.path, need, use.bound);
                missed = missed || one.refs.empty();
                // Whatever it leads to, a crate not indexed too, the build may leave it out.
                conditional = conditional || use.conditional || seen == RustSees::maybe;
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
        conditional = conditional || ((use->conditional || unseen) && !one.refs.empty());
        out.add(one);
    }
    out.doubt = out.doubt || conditional;
    return out;
}

RustFound RustPaths::Query::look(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, bool inside, bool glob) {
    RustFound out;
    bool conditional = false;
    declared(in, name, need, glob && !inside, conditional, out);
    if (out.refs.empty()) {
        return imported(in, name, need, from, inside, true);
    }
    // A name both declared and imported by a `use` compiles only when an `#[cfg]`
    // keeps one of them out: which one is the build's to say. A glob is shadowed,
    // unless the declaration is under an `#[cfg]` that may leave it out.
    const auto also = imported(in, name, need, from, inside, conditional);
    if (conditional || also.external || std::ranges::any_of(also.refs, [&](SymRef ref) {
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
    const bool inside = paths_.layout_.inside(from, in);
    const Key key{in,     sid,  need ? static_cast<int>(*need) : -1,
                  inside, glob, paths_.uses(in.file).restricted ? from : RustSpace{}};
    if (const auto known = paths_.answers_.find(key); known != paths_.answers_.end()) {
        trace_->add(known->second.trace);
        return known->second.found;
    }
    trace_->names.insert(sid);
    const auto [slot, first] = open_.try_emplace(key);
    if (!first) {
        if (const auto& answer = slot->second) {
            trace_->add(answer->trace);
            return answer->found;
        }
        cut_ = true;
        return {};
    }
    if (depth_ == max_depth) {
        cut_ = true;
        slot->second = Answer{};
        return {};
    }
    Answer answer;
    answer.trace.names.insert(sid);
    auto* const around = std::exchange(trace_, &answer.trace);
    ++depth_;
    answer.found = look(in, name, need, from, inside, glob);
    --depth_;
    trace_ = around;
    trace_->add(answer.trace);
    slot->second = answer;
    return answer.found;
}

void RustPaths::Query::keep() {
    for (auto& [key, answer] : open_) {
        if (!cut_ && answer) {
            paths_.answers_.emplace(key, std::move(*answer));
        }
    }
}

RustFound RustPaths::Query::root(const RustSpace& from) {
    RustFound out;
    const auto& crate = paths_.layout_.crate(from.file);
    if (!crate) {
        return out;
    }
    for (const auto file : crate->roots) {
        out.refs.push_back({file, kNone});
    }
    if (out.refs.size() > 1) {
        // lib.rs and main.rs are two crates: the one that declares the module is meant.
        std::string_view below = ws_.files.path(from.file);
        below.remove_prefix(crate->dir.empty() ? 0 : crate->dir.size() + 1);
        const auto module = paths::without_extension(below.substr(0, below.find('/')));
        trace_->names.insert(ws_.strings.intern(module));
        auto declaring = out.refs;
        std::erase_if(declaring,
                      [&](SymRef ref) { return !paths_.declares({ref.file, {}}, module); });
        out.doubt = declaring.size() != 1;
        out.refs = out.doubt ? out.refs : declaring;
    }
    return out;
}

/// The modules at `dir` that declare `mod name`: of a file there, or inline in one
/// above. Every one there when none declares it.
std::vector<SymRef> RustPaths::Query::module_at(std::string_view dir,
                                                const std::optional<RustCrate>& crate,
                                                std::string_view name) {
    std::vector<SymRef> out;
    if (crate && dir == crate->dir) {
        for (const auto file : crate->roots) {
            out.push_back({file, kNone});
        }
    } else {
        for (const auto& file : {std::string(dir) + ".rs", std::string(dir) + "/mod.rs"}) {
            if (const auto id = ws_.files.find(file)) {
                out.push_back({*id, kNone});
                break;
            }
        }
        // `mod a { mod b; }`: src/a/b.rs is in a module that has no file, and a
        // src/a.rs beside it is a stray one.
        const auto base = paths::basename(dir);
        for (auto ref :
             dir.empty() ? std::vector<SymRef>{} : module_at(paths::dirname(dir), crate, base)) {
            ref = ref_of({ref.file, rust_joined(space_of(ref).inner, base)});
            if (ref.def != kNone && !rust_out_of_line(rec(ref.file), ref.def)) {
                out.push_back(ref); // `mod a;` there is the file found above
            }
        }
    }
    auto declaring = out;
    std::erase_if(declaring, [&](SymRef ref) { return !paths_.declares(space_of(ref), name); });
    return declaring.empty() ? out : declaring;
}

std::vector<SymRef> RustPaths::Query::parent(const RustSpace& space) {
    if (!space.inner.empty()) {
        const auto cut = space.inner.rfind("::");
        return {ref_of({space.file, cut == std::string::npos ? "" : space.inner.substr(0, cut)})};
    }
    if (paths_.layout_.is_root(space.file)) {
        return {};
    }
    const auto& crate = paths_.layout_.crate(space.file);
    const auto dir = paths_.layout_.module_dir(space);
    return module_at(paths::dirname(dir), crate, paths::basename(dir));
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
        std::size_t i = 0;
        for (; i < path.size() && (path[i] == "self" || path[i] == "super"); ++i) {
            if (path[i] == "super") {
                std::vector<SymRef> up;
                for (const auto ref : at) {
                    for (const auto one : parent(space_of(ref))) {
                        up.push_back(one);
                    }
                }
                at = std::move(up);
            }
        }
        const bool several = at.size() > 1; // lib.rs and main.rs, for one
        auto out = walk(std::move(at), path.subspan(i), need, from);
        out.doubt = out.doubt || (several && !out.refs.empty());
        return out;
    }
    // Which crate `a::b` starts in is the edition's to say, and no source file does:
    // in this module or a crate called `a` (2018), or at this crate's root (2015).
    RustFound out;
    const bool at_root = from.inner.empty() && paths_.layout_.is_root(from.file);
    // `use a;` is no `a` of this module, which it binds; `use a as b;` is (2018).
    if ((path.size() > 1 || first != binds) && !first.empty()) {
        const auto here = item(from, first, std::nullopt, from);
        out = walk(here.refs, path.subspan(1), need, from);
        out.doubt = out.doubt || (here.doubt && !out.refs.empty());
        out.doubt = out.doubt || (!out.refs.empty() && paths_.undeclared(from, first));
    }
    if (!at_root || out.refs.empty()) {
        const auto top = root(from);
        const auto there = walk(top.refs, path.subspan(first.empty() ? 1 : 0), need, from);
        if (!there.refs.empty() && there.refs != out.refs) {
            out.add(there);
            out.doubt = true;
        }
    }
    out.external = out.external || out.refs.empty();
    return out;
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
    for (std::size_t length = use.path.size(); length > 0 && out.refs.empty(); --length) {
        const bool whole = length == use.path.size() && !use.glob;
        out = path(from, std::span(use.path).first(length), std::nullopt,
                   whole ? std::string_view(use.bound) : std::string_view{});
    }
    for (auto& ref : out.refs) {
        ref.def = kNone;
    }
    const auto again = std::ranges::unique(out.refs);
    out.refs.erase(again.begin(), again.end());
    return out;
}

template <class Ask>
RustFound RustPaths::asked(RustTrace& trace, const Ask& ask) {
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

RustFound RustPaths::files(FileId file, const RustUse& use, RustTrace& trace) {
    return asked(trace, [&](Query& q) { return q.files(file, use); });
}

} // namespace ulsp::analysis::resolve
