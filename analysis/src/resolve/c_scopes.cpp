// C name lookup: the blocks around a use, then one file scope for everything
// else, which shows what the unit read before it. A struct, union or enum tag is
// in a name space of its own: `struct stat` and the function `stat` are two names.
#include "cpp_entities.hpp"
#include "cpp_lookup.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "paths.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

CNames c_names(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto kind = defs.kind[def];
    if (!extract::names_type(kind) || kind == DefKind::type) {
        return {.tag = false, .ordinary = true};
    }
    const bool alias = (defs.modifiers[def] & extract::modifier::typedef_) != 0;
    // `typedef struct { ... } pair;` has no tag: its name comes after what it holds.
    const auto first = def + 1;
    const bool last = alias && first < defs.size() && defs.parent[first] == def &&
                      defs.range[first].bytes.begin < defs.name_range[def].bytes.begin;
    return {.tag = !last, .ordinary = alias};
}

std::optional<std::uint32_t> c_struct_in(const extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto next = def + 1;
    const bool held = defs.kind[def] == DefKind::type && next < defs.size() &&
                      extract::names_type(defs.kind[next]) &&
                      defs.range[next].bytes.end <= defs.range[def].bytes.end;
    return held ? std::optional(next) : std::nullopt;
}

namespace {

/// A bare C name used as `context`, or a tag, can mean `def`.
bool names(const extract::FileFacts& facts, std::uint32_t def, RefContext context, bool tag) {
    const auto kind = facts.defs.kind[def];
    const auto named = c_names(facts, def);
    if (tag) {
        return named.tag;
    }
    const bool called_type = context == RefContext::call && extract::names_type(kind);
    return named.ordinary && !is_member(facts, def) && !called_type && cpp_accepts(context, kind);
}

} // namespace

Outcome CppLookup::c_name(std::string_view name, RefContext context, Site site, bool tag) {
    const auto sid = lookup_.consult(name);
    const auto at = from(site);
    const auto& record = rec(root_);
    const auto& facts = record.surface();
    bool sure = unit_->tu.complete();
    std::vector<SymRef> found;
    std::uint32_t opens = 0; // the innermost block that has one
    bool outer = true;       // it may be one further out that is meant
    for (const auto& local : local_definitions(sid, at, 0, extract::kNone)) {
        if (!names(facts, local.def, context, tag)) {
            continue;
        }
        if (!outer && local.opens < opens) {
            break; // hidden by those further in
        }
        opens = std::max(opens, local.opens);
        outer = outer && in_conditional(root_, facts.defs.range[local.def].bytes.begin, at);
        found.push_back({root_, local.def});
    }
    if (!tag && site.offset != extract::kNone) {
        const auto variable = variable_level(sid, at, opens);
        if (variable.hidden && !variable.conditional) {
            return Outcome::park(); // a parameter or a local variable, nearer than those
        }
        sure = sure && !variable.hidden;
    }
    if (outer) {
        const auto family = record.family;
        const auto add = [&](SymRef ref) {
            ++ws_.candidates_examined;
            const auto& there = rec(ref.file).surface();
            if (names(there, ref.def, context, tag) &&
                shown(ref.file, there.defs.name_range[ref.def].bytes.end, at)) {
                found.push_back(ref);
            }
        };
        for (const auto& e : ws_.names.by_qname(sid)) {
            if (e.family == family && e.global) {
                add(e.ref);
            }
        }
        for (const auto constant : ws_.names.global_constants(family, sid)) {
            add(constant); // an enumerator, whatever encloses its enum
        }
        const auto all = ws_.names.by_name(sid);
        if (found.empty() && all.size() <= std::size_t{4} * kCandidateCap) {
            for (const auto& e : all) { // a struct declared in another
                if (e.family == family && e.global) {
                    add(e.ref);
                }
            }
        }
    }
    prefer_own(found);
    merge_cpp_entities(ws_, root_, found);
    auto out = Outcome::of(std::move(found), graph::Provenance::resolved);
    if (!sure) {
        out.demote();
    }
    return out.kind == Outcome::Kind::none && context == RefContext::type
               ? of_absent_header(sid, tag)
               : out;
}

bool CppLookup::starts_outside(std::string_view receiver, std::uint32_t offset) const {
    const auto& facts = lookup_.facts_; // the record may have a surface, which holds no read
    const auto& refs = facts.refs;
    const auto begin = [](const extract::Range& range) { return range.bytes.begin; };
    const auto member = std::ranges::lower_bound(refs.range, offset, {}, begin);
    // Every name of it but a variable of the function has a row, right in front of the member's.
    for (auto row = member - refs.range.begin(); row-- > 0;) {
        const auto cut = receiver.find_last_of(".>") + 1; // npos + 1 is 0
        const auto name = receiver.substr(cut);
        receiver = receiver.substr(0, cut);
        receiver = receiver.substr(0, receiver.find_last_not_of(".->") + 1);
        const auto at = static_cast<std::size_t>(row);
        if (facts.str(refs.name[at]) != name || facts.str(refs.receiver[at]) != receiver) {
            return false;
        }
        if (receiver.empty()) {
            // Or this one is of `use(it)`, and the function's `it` stands in between.
            return offset - begin(refs.range[at]) < 2 * (name.size() + 1);
        }
        offset = begin(refs.range[at]);
    }
    return false;
}

Outcome CppLookup::c_member(std::string_view receiver, std::string_view name, RefContext context,
                            Site site) {
    // Of a parameter or a variable of the function, whoever knows its type or not, the facts have
    // no read (extract/cpp_locals.cpp): `it` of `it->port` is that one, whatever a header calls so.
    if (!starts_outside(receiver, site.offset)) {
        return {};
    }
    const auto next = [&receiver] {
        const auto end = std::min(receiver.find_first_of(".-"), receiver.size());
        const auto out = receiver.substr(0, end);
        receiver.remove_prefix(std::min(receiver.find_first_not_of(".->", end), receiver.size()));
        return out;
    };
    const auto first = next();
    if (macros(lookup_.consult(first), RefContext::read, site).expands) {
        return {}; // `#define server (*srv)`: another expression stands there
    }
    const auto value = c_name(first, RefContext::read, site);
    if (!value.certain()) {
        return {};
    }
    const auto variable = value.targets.front();
    if (!extract::holds_value(rec(variable.file).surface().defs.kind[variable.def])) {
        return {}; // a function: `index` is another one here, that no declaration in view says
    }
    auto type = lookup_.type_of(variable);
    while (type && !receiver.empty()) {
        type = lookup_.step(*type, next());
    }
    if (!type) {
        return {};
    }
    Lookup there(ws_, type->file, rec(type->file).surface(), lookup_.consulted_, lookup_.stems_);
    there.at_ = type->at;
    return there.member_of_type(*type, name, context);
}

Outcome CppLookup::c_tag(std::string_view name, Site site) {
    auto o = c_name(name, RefContext::type, site, true);
    const auto all = ws_.names.by_name(lookup_.consult(name));
    if (o.kind != Outcome::Kind::none || all.size() > std::size_t{4} * kCandidateCap) {
        return o;
    }
    // Named before it is defined, as `struct node;` and `struct node *next(struct node *);`
    // are: what the unit defines further down, or what `struct node;` hides, another
    // file's or the system's.
    std::vector<SymRef> later;
    std::vector<SymRef> hidden;
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        if (e.family != rec(root_).family || !e.global ||
            !c_names(rec(e.ref.file).surface(), e.ref.def).tag) {
            continue;
        }
        if (e.ref.file == root_ || unit_->tu.first(e.ref.file, 0)) {
            later.push_back(e.ref);
        } else if (!ws_.file_local(e)) {
            hidden.push_back(e.ref);
        }
    }
    if (!later.empty()) {
        o = Outcome::of(std::move(later), graph::Provenance::resolved);
        if (!unit_->tu.complete()) {
            o.demote();
        }
        return o;
    }
    o = Outcome::of(std::move(hidden), graph::Provenance::heuristic);
    o.demote();
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

namespace {

/// `path` ends in the file `spec`, its directories too.
bool ends_in(std::string_view path, std::string_view spec) {
    return path.ends_with(spec) &&
           (path.size() == spec.size() || path[path.size() - spec.size() - 1] == '/');
}

/// `nvim/buffer` of `nvim/buffer.h.generated.h`.
std::string_view without_endings(std::string_view path) {
    return path.substr(0, path.find('.', path.rfind('/') + 1)); // npos + 1 is 0
}

} // namespace

const AbsentHeaders& CppLookup::absent() {
    auto& out = unit_->absent;
    if (out) {
        return *out;
    }
    out.emplace();
    std::set<std::string_view> specs;
    for (const auto file : unit_->tu.files()) {
        const auto& record = rec(file);
        const auto& facts = record.surface();
        for (std::size_t i = 0; i < record.imports.size(); ++i) {
            if (!record.imports[i].external) {
                continue;
            }
            out->any = true;
            auto spec = facts.str(facts.imports.spec[i]);
            while (spec.starts_with("./") || spec.starts_with("../")) {
                spec.remove_prefix(spec.find('/') + 1);
            }
            if (!spec.empty() && !detail::system_header(spec)) {
                specs.insert(spec);
            }
        }
    }
    out->specs.assign(specs.begin(), specs.end());
    return *out;
}

bool CppLookup::may_be_a_librarys(Sid name) {
    return absent().any && std::ranges::none_of(ws_.names.by_name(name), [&](const NameEntry& e) {
               ++ws_.candidates_examined;
               const auto path = without_endings(ws_.files.path(e.ref.file));
               return e.family == rec(root_).family && e.global && !ws_.file_local(e) &&
                      std::ranges::any_of(absent().specs, [&](const std::string& spec) {
                          return ends_in(path, without_endings(spec));
                      });
           });
}

Outcome CppLookup::of_absent_header(Sid name, bool tag) {
    const auto all = ws_.names.by_name(name);
    if (all.size() > std::size_t{4} * kCandidateCap) {
        return {};
    }
    std::vector<SymRef> types;
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        if (e.family == rec(root_).family && e.global &&
            names(rec(e.ref.file).surface(), e.ref.def, RefContext::type, tag)) {
            types.push_back(e.ref);
        }
    }
    const auto included = [&](SymRef type) {
        return std::ranges::any_of(absent().specs, [&](const std::string& spec) {
            return ends_in(ws_.files.path(type.file), spec);
        });
    };
    if (types.size() != 1 || !included(types.front())) {
        return {};
    }
    auto out = Outcome::of(std::move(types), graph::Provenance::name_unique);
    if (ws_.config.compiled(ws_.files.path(root_))) {
        out.demote(); // its command says where a compiler finds the header, and that is not here
    }
    return out;
}

std::vector<SymRef> CppLookup::in_absent_headers(Sid name) {
    std::vector<SymRef> out;
    const auto all = ws_.names.by_name(name);
    if (all.size() > std::size_t{4} * kCandidateCap) {
        return out;
    }
    for (const auto& e : all) {
        ++ws_.candidates_examined;
        const auto path = ws_.files.path(e.ref.file);
        if (e.family == rec(root_).family && e.global && ws_.file_local(e) &&
            std::ranges::any_of(absent().specs,
                                [&](const std::string& spec) { return ends_in(path, spec); })) {
            out.push_back(e.ref);
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
