#include "rust_paths.hpp"

#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"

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

std::string joined(std::string_view inner, std::string_view name) {
    return inner.empty() ? std::string(name) : std::string(inner) + "::" + std::string(name);
}

} // namespace

void RustFound::add(const RustFound& other) {
    for (const auto ref : other.refs) {
        if (std::ranges::find(refs, ref) == refs.end()) {
            refs.push_back(ref);
        }
    }
    external = external || other.external;
    doubt = doubt || other.doubt;
}

void RustTrace::add(const RustTrace& other) {
    names.insert(other.names.begin(), other.names.end());
    stems.insert(other.stems.begin(), other.stems.end());
}

/// One question and the ones it asks in turn. A re-export that leads back to a
/// question still open adds nothing to it.
class RustPaths::Query {
public:
    Query(RustPaths& paths, RustTrace& trace) : paths_(paths), ws_(paths.ws_), trace_(&trace) {}

    RustFound item(const RustSpace& in, std::string_view name, RustNeed need, const RustSpace& from,
                   bool glob = false);
    RustFound path(const RustSpace& from, std::span<const std::string> path, RustNeed need,
                   bool binds);
    RustFound walk(std::vector<SymRef> at, std::span<const std::string> rest, RustNeed need,
                   const RustSpace& from);
    RustFound through(FileId file, const RustUse& use, std::string_view name, RustNeed need);
    RustFound files(FileId file, const RustUse& use);

    RustFound spaces(FileId file, const RustUse& use) {
        return path({file, use.space}, use.path, std::nullopt, false);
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
    RustFound look(const RustSpace& in, std::string_view name, RustNeed need, bool inside,
                   bool glob);
    void declared(const RustSpace& in, std::string_view name, RustNeed need, bool hidden,
                  RustFound& out);
    RustFound imported(const RustSpace& in, std::string_view name, RustNeed need, bool inside);
    RustFound root(const RustSpace& from);
    std::vector<SymRef> parent(const RustSpace& space);
    std::vector<SymRef> module_at(std::string_view dir, const std::optional<RustCrate>& crate);

    RustPaths& paths_;
    Workspace& ws_;
    RustTrace* trace_;                          // of the innermost question being answered
    std::map<Key, std::optional<Answer>> open_; // nullopt: being answered
    int depth_ = 0;
    bool cut_ = false;
};

SymRef RustPaths::Query::ref_of(const RustSpace& space) const {
    if (!space.inner.empty()) {
        const auto& record = rec(space.file);
        const auto& facts = record.surface();
        const auto last = space.inner.rfind("::");
        const auto name = ws_.strings.find(
            std::string_view(space.inner).substr(last == std::string::npos ? 0 : last + 2));
        if (name) {
            for (const auto row : record.by_name.find(*name)) {
                if (facts.defs.kind[row] == DefKind::module &&
                    facts.str(facts.defs.qualified_name[row]) == space.inner) {
                    return {space.file, row};
                }
            }
        }
    }
    return {space.file, kNone};
}

void RustPaths::Query::declared(const RustSpace& in, std::string_view name, RustNeed need,
                                bool hidden, RustFound& out) {
    const auto& record = rec(in.file);
    const auto& facts = record.surface();
    if (!need) {
        trace_->stems.insert(ws_.strings.intern(name));
    }
    const auto child = need ? std::nullopt : paths_.layout_.child(in, name);
    if (child) {
        out.refs.push_back({*child, kNone});
    }
    const auto sid = ws_.strings.find(name);
    if (!sid) {
        return;
    }
    const auto whole = joined(in.inner, name);
    for (const auto row : record.by_name.find(*sid)) {
        ++ws_.candidates_examined;
        const auto kind = facts.defs.kind[row];
        const auto around = facts.defs.parent[row];
        if (facts.str(facts.defs.qualified_name[row]) != whole || member_kind(kind) ||
            !(need ? accepts(*need, kind) : goes_on(kind)) || rust_associated(record, row) ||
            (child && kind == DefKind::module)) {
            continue;
        }
        const bool variant = around != kNone && facts.defs.kind[around] != DefKind::module;
        if (hidden && !variant && facts.defs.visibility[row] == extract::Visibility::unspecified) {
            continue; // a glob shows what is public alone
        }
        out.refs.push_back({in.file, row});
    }
}

RustFound RustPaths::Query::through(FileId file, const RustUse& use, std::string_view name,
                                    RustNeed need) {
    const RustSpace here{file, use.space};
    const auto shown = path(here, use.path, std::nullopt, false);
    RustFound out{.refs = {}, .external = shown.external, .doubt = false};
    for (const auto ref : shown.refs) {
        out.add(item(space_of(ref), name, need, here, true));
    }
    out.doubt = out.doubt || (shown.doubt && !out.refs.empty());
    return out;
}

RustFound RustPaths::Query::imported(const RustSpace& in, std::string_view name, RustNeed need,
                                     bool inside) {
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
    const auto shown = [&](const RustUse& use) {
        ++ws_.candidates_examined;
        return !use.in_block && use.space == in.inner && (use.reexport || inside);
    };
    RustFound out;
    bool missed = false;
    if (const auto sid = ws_.strings.find(name)) {
        uses.named.around(*sid, at, [&](const auto& entry) {
            if (const auto& use = uses.all[entry.row]; shown(use)) {
                const auto one = path(in, use.path, need, true);
                missed = missed || one.refs.empty();
                out.add(one);
            }
            return true;
        });
    }
    if (!out.refs.empty() || out.external) {
        out.doubt = out.doubt || missed; // `#[cfg]`: another `use` is meant elsewhere
        return out;
    }
    std::vector<const RustUse*> globs;
    uses.globs.around(0, at, [&](const auto& entry) {
        if (const auto& use = uses.all[entry.row]; shown(use)) {
            globs.push_back(&use);
        }
        return true;
    });
    for (const auto* use : globs) {
        auto one = through(in.file, *use, name, need);
        one.external = false; // a crate's glob says nothing about this name
        out.add(one);
    }
    return out;
}

RustFound RustPaths::Query::look(const RustSpace& in, std::string_view name, RustNeed need,
                                 bool inside, bool glob) {
    RustFound out;
    declared(in, name, need, glob && !inside, out);
    return out.refs.empty() ? imported(in, name, need, inside) : out;
}

RustFound RustPaths::Query::item(const RustSpace& in, std::string_view name, RustNeed need,
                                 const RustSpace& from, bool glob) {
    constexpr int max_depth = 128; // a chain of re-exports, each with its path
    const auto sid = ws_.strings.intern(name);
    const bool inside = paths_.layout_.inside(from, in);
    const Key key{in, sid, need ? static_cast<int>(*need) : -1, inside, glob};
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
    answer.found = look(in, name, need, inside, glob);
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

std::vector<SymRef> RustPaths::Query::module_at(std::string_view dir,
                                                const std::optional<RustCrate>& crate) {
    if (crate && dir == crate->dir) {
        std::vector<SymRef> out;
        for (const auto file : crate->roots) {
            out.push_back({file, kNone});
        }
        return out;
    }
    for (const auto& file : {std::string(dir) + ".rs", std::string(dir) + "/mod.rs"}) {
        if (const auto id = ws_.files.find(file)) {
            return {{*id, kNone}};
        }
    }
    if (dir.empty()) {
        return {};
    }
    // `mod a { mod b; }`: src/a/b.rs is in a module that has no file.
    auto out = module_at(paths::dirname(dir), crate);
    for (auto& ref : out) {
        ref = ref_of({ref.file, joined(space_of(ref).inner, paths::basename(dir))});
    }
    std::erase_if(out, [](SymRef ref) { return ref.def == kNone; });
    return out;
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
    return module_at(paths::dirname(paths_.layout_.module_dir(space)), crate);
}

RustFound RustPaths::Query::path(const RustSpace& from, std::span<const std::string> path,
                                 RustNeed need, bool binds) {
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
    if ((path.size() > 1 || !binds) && !first.empty()) { // `use a;` is no `a` of this module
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
        out = path(from, std::span(use.path).first(length), std::nullopt,
                   length == use.path.size() && !use.glob);
    }
    for (auto& ref : out.refs) {
        ref.def = kNone;
    }
    const auto again = std::ranges::unique(out.refs);
    out.refs.erase(again.begin(), again.end());
    return out;
}

RustPaths::RustPaths(Workspace& ws) : ws_(ws), layout_(ws.files) {}

std::string rust_uses_of(std::string_view path) {
    return "use " + std::string(path);
}

void RustPaths::clear() {
    layout_.clear();
    uses_.clear();
    answers_.clear();
}

const RustUses& RustPaths::uses(FileId file) {
    auto& held = uses_[file];
    if (held == nullptr) {
        held = std::make_shared<const RustUses>(ws_.strings, ws_.records[file].surface());
        ws_.candidates_examined += held->all.size();
    }
    return *held;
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
                          bool binds, RustTrace& trace) {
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

bool RustPaths::undeclared(const RustSpace& in, std::string_view name) {
    return layout_.child(in, name) && !declares(in, name);
}

bool RustPaths::declares(const RustSpace& in, std::string_view name) const {
    const auto& record = ws_.records[in.file];
    const auto& facts = record.surface();
    const auto sid = ws_.strings.find(name);
    return sid && std::ranges::any_of(record.by_name.find(*sid), [&](std::uint32_t row) {
               return facts.defs.kind[row] == DefKind::module &&
                      facts.str(facts.defs.qualified_name[row]) == joined(in.inner, name);
           });
}

} // namespace ulsp::analysis::resolve
