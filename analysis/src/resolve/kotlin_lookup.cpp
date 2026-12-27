#include "kotlin_lookup.hpp"

#include "lookup.hpp"
#include "overloads.hpp"
#include "override_types.hpp"
#include "package_paths.hpp"
#include "quoted_programs.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::RefContext;
using graph::Provenance;
namespace modifier = extract::modifier;

/// Bases above a class, aliases of an alias: no deeper than anybody writes.
constexpr std::size_t kMostClasses = 16;
constexpr int kMostAliases = 4;

std::string_view last_name(std::string_view path) {
    return path.substr(path.rfind('.') + 1); // npos + 1 is 0
}

/// `T`, `TConfig`: whatever the call gives for it.
bool type_parameter(std::string_view name) {
    const auto upper = [](char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; };
    return !name.empty() && upper(name[0]) &&
           (name.size() == 1 || (name[0] == 'T' && upper(name[1])));
}

/// Where the bracket that opens `text` is closed; its end when it is not.
std::size_t closed_at(std::string_view text) {
    int depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        depth += text[i] == '(' ? 1 : text[i] == ')' ? -1 : 0;
        if (depth == 0) {
            return i;
        }
    }
    return text.size();
}

/// `text` without the words in front of a type, the brackets around it and the `?` behind it:
/// `Box.()->Unit` of `(@Dsl suspend Box.()->Unit)?`.
std::string_view plain(std::string_view text) {
    for (bool cut = true; cut && !text.empty();) {
        cut = false;
        if (text.starts_with("suspend ") || text.starts_with('@') || text.starts_with(' ')) {
            const auto blank = text.find(' ');
            text.remove_prefix(std::min(blank, text.size() - 1) + 1);
            cut = true;
        } else if (text.ends_with('?')) {
            text.remove_suffix(1);
            cut = true;
        } else if (text.starts_with('(') && closed_at(text) + 1 == text.size()) {
            text = text.substr(1, text.size() - 2);
            cut = true;
        }
    }
    return text;
}

/// Where the parameters of the function type `type` begin, `(Int)->Unit` of `Box.(Int)->Unit`;
/// its end where it is no function's.
std::size_t parameters_at(std::string_view type) {
    int depth = 0;
    for (std::size_t i = 0; i < type.size(); ++i) {
        const char c = type[i];
        if (c == '(' && depth == 0) {
            const auto end = i + closed_at(type.substr(i)) + 1;
            return end < type.size() && type.substr(end).starts_with("->") ? i : type.size();
        }
        depth += c == '<' ? 1 : c == '>' && i > 0 && type[i - 1] != '-' ? -1 : 0;
    }
    return type.size();
}

bool lists(const std::vector<std::string>& names, std::string_view name) {
    return std::ranges::find(names, name) != names.end();
}

} // namespace

KotlinLookup::KotlinLookup(Lookup& lookup) : in_(lookup) {
    const auto& scopes = in_.facts_.namespace_directives->scope;
    std::vector<std::uint32_t> open;
    for (std::uint32_t i = 0; i < scopes.size(); ++i) {
        while (!open.empty() && scopes[open.back()].end <= scopes[i].begin) {
            open.pop_back();
        }
        parents_.push_back(open.empty() ? kNone : open.back());
        open.push_back(i);
    }
    receivers_.resize(scopes.size());
}

std::uint32_t KotlinLookup::block_at(std::uint32_t at) const {
    const auto& scopes = in_.facts_.namespace_directives->scope;
    const auto after = std::ranges::upper_bound(scopes, at, {}, &extract::Span::begin);
    auto block =
        after == scopes.begin() ? kNone : static_cast<std::uint32_t>(after - scopes.begin()) - 1U;
    while (block != kNone && scopes[block].end <= at) {
        block = parents_[block];
    }
    return block;
}

const KotlinLookup::Receiver& KotlinLookup::receiver(std::uint32_t block) {
    // What a block runs on is asked of those around it: the outermost first, one step each
    // however deep they nest.
    std::vector<std::uint32_t> unknown;
    for (auto b = block; b != kNone && !receivers_[b]; b = parents_[b]) {
        unknown.push_back(b);
    }
    const auto& blocks = *in_.facts_.namespace_directives;
    while (!unknown.empty()) {
        const auto b = unknown.back();
        unknown.pop_back();
        receivers_[b] = Receiver{};
        const auto begin = blocks.scope[b].begin;
        receivers_[b] =
            blocks.scope_kind[b] == extract::CppScope::type
                ? of_type(Wrappers::read(in_.facts_.str(blocks.name[b]),
                                         {.type = {},
                                          .file = in_.file_,
                                          .enclosing = extract::definition_at(in_.facts_, begin),
                                          .at = begin}))
                : given_to(blocks.statement[b].begin);
    }
    return *receivers_[block];
}

KotlinLookup::Receiver KotlinLookup::given_to(std::uint32_t callee) {
    // The name that is asked for stays the one being resolved, and what its call passes is
    // passed to none of those on the way.
    const auto from = in_.at_;
    auto* const call = std::exchange(in_.call_, nullptr);
    auto out = taken_by(callee);
    in_.at_ = from;
    in_.call_ = call;
    return out;
}

KotlinLookup::Receiver KotlinLookup::taken_by(std::uint32_t callee) {
    const auto& refs = in_.facts_.refs;
    const auto begin = [&](const extract::Range& range) { return range.bytes.begin; };
    auto at = std::ranges::lower_bound(refs.range, callee, {}, begin);
    while (at != refs.range.end() && begin(*at) == callee &&
           refs.context[static_cast<std::size_t>(at - refs.range.begin())] != RefContext::call) {
        ++at;
    }
    if (at == refs.range.end() || begin(*at) != callee) {
        return {}; // a local function
    }
    const auto ref = static_cast<std::uint32_t>(at - refs.range.begin());
    const auto o = in_.resolve(ref);
    const auto name = in_.facts_.str(refs.name[ref]);
    const bool on_value = refs.receiver[ref].length != 0;
    const auto* rules = in_.self_.type_rules;
    if (rules != nullptr && !o.certain()) {
        if (lists(rules->rebinds_self, name)) {
            // `box.apply { }`: the value it is called on.
            const auto hint = extract::held(in_.facts_.str(refs.receiver_type[ref])).type;
            const auto via = refs.receiver_via[ref];
            if (!on_value || via == extract::TypeVia::none || hint == extract::kUndecided) {
                return {.kind = Receiver::Kind::unknown};
            }
            const TypeIn here{.type = {},
                              .file = in_.file_,
                              .enclosing = scope_of(in_.facts_, ref),
                              .at = callee};
            in_.at_ = callee;
            const auto type = via == extract::TypeVia::type
                                  ? std::optional(Wrappers::read(hint, here))
                                  : in_.follow(hint, here, via == extract::TypeVia::call_result);
            return type ? of_type(*type) : Receiver{.kind = Receiver::Kind::unknown};
        }
        if (const auto type = on_value ? std::nullopt : rules->library_block(name)) {
            return type->empty()
                       ? Receiver{.kind = Receiver::Kind::unknown}
                       : Receiver{.kind = Receiver::Kind::type,
                                  .type = {.type = *type, .file = in_.file_, .at = callee},
                                  .spelled = false};
        }
    }
    Receiver all;
    bool none = true;
    for (const auto target : o.targets) {
        if (target.def == kNone) {
            continue;
        }
        const auto each = last_parameter(target);
        const bool same = none || (all.kind == each.kind && all.cls == each.cls &&
                                   (all.cls || all.type.type == each.type.type));
        all = same ? each : Receiver{.kind = Receiver::Kind::unknown};
        none = false;
    }
    if (none) {
        return {};
    }
    all.sure = o.certain() || (!on_value && !o.in_doubt);
    return all;
}

KotlinLookup::Receiver KotlinLookup::last_parameter(SymRef function) {
    auto list = in_.rec(function.file).surface().parameters_of(function.def);
    if (list.size() <= 2) {
        return {};
    }
    list = list.substr(1, list.size() - 2);
    std::string_view last;
    while (!list.empty()) {
        last = take_type(list);
    }
    return function_type({.type = last, .file = function.file, .enclosing = function.def});
}

KotlinLookup::Receiver KotlinLookup::function_type(TypeIn type, int aliases) {
    const auto text = plain(type.type);
    const auto parameters = parameters_at(text);
    if (parameters != text.size()) {
        if (parameters < 2 || text[parameters - 1] != '.') {
            return {}; // `(Box)->Unit`: it is given one, and runs on none
        }
        return of_type(Wrappers::read(plain(text.substr(0, parameters - 1)), type));
    }
    const auto name = text.substr(0, text.find('<'));
    if (name.empty() || aliases == kMostAliases) {
        return {};
    }
    Lookup there(in_.ws_, type.file, in_.rec(type.file).surface(), in_.consulted_, in_.stems_);
    auto provenance = Provenance::resolved;
    const auto alias = there.type_named(name, type.enclosing, provenance);
    if (!alias || provenance != Provenance::resolved) {
        return {};
    }
    const auto& facts = in_.rec(alias->file).surface();
    const auto held = facts.defs.kind[alias->def] == extract::DefKind::type
                          ? facts.parameters_of(alias->def)
                          : std::string_view{};
    return held.size() <= 2 ? Receiver{}
                            : function_type({.type = held.substr(1, held.size() - 2),
                                             .file = alias->file,
                                             .enclosing = alias->def},
                                            aliases + 1);
}

KotlinLookup::Receiver KotlinLookup::of_type(const TypeIn& type) {
    Lookup there(in_.ws_, type.file, in_.rec(type.file).surface(), in_.consulted_, in_.stems_);
    there.at_ = type.at;
    auto provenance = Provenance::resolved;
    const auto dot = type.type.rfind('.');
    const auto cls = dot == std::string_view::npos
                         ? there.type_named(type.type, type.enclosing, provenance)
                         : PackagePaths(there).base(type.type.substr(0, dot),
                                                    type.type.substr(dot + 1), type.enclosing);
    if (cls && provenance == Provenance::resolved) {
        return {.kind = Receiver::Kind::type, .type = type, .cls = cls};
    }
    if (type_parameter(type.type)) {
        return {.kind = Receiver::Kind::unknown};
    }
    return {.kind = Receiver::Kind::type, .type = type};
}

KotlinLookup::Receiver KotlinLookup::receiver_of(std::uint32_t def) {
    const auto spelled = in_.facts_.receiver_of(def);
    return spelled.empty() ? Receiver{.kind = Receiver::Kind::unknown}
                           : of_type({.type = spelled,
                                      .file = in_.file_,
                                      .enclosing = in_.facts_.defs.parent[def],
                                      .at = in_.facts_.defs.range[def].bytes.begin});
}

Outcome KotlinLookup::of_lambdas(std::string_view name, RefContext context) {
    if (in_.at_ == kNone || parents_.empty()) {
        return {};
    }
    int asked = 0;
    for (auto block = block_at(in_.at_); block != kNone && asked < kMostBlocks;
         block = parents_[block], ++asked) {
        const auto on = receiver(block);
        if (!on.cls) {
            continue;
        }
        Lookup there(in_.ws_, on.type.file, in_.rec(on.type.file).surface(), in_.consulted_,
                     in_.stems_);
        there.at_ = on.type.at;
        there.call_ = in_.call_;
        auto o = Outcome::of(there.member_of(*on.cls, name, context, 0), Provenance::resolved);
        // An extension of the name may be the one that takes these arguments, as in `box.put(1)`.
        if (auto all = o.targets;
            o.certain() && there.kotlin_extensions(on.type.type, on.type.enclosing, name, &all)) {
            o = Outcome::of(std::move(all), Provenance::resolved);
        }
        if (o.kind != Outcome::Kind::none && !Overloads(in_).refuses(o)) {
            if (!on.sure) {
                o.demote();
            }
            return o;
        }
    }
    return {};
}

const KotlinLookup::Hierarchy& KotlinLookup::hierarchy(SymRef cls) {
    const auto [at, fresh] = hierarchies_.try_emplace({cls.file, cls.def});
    auto& out = at->second;
    if (!fresh) {
        return out;
    }
    out.classes.push_back(cls);
    for (std::size_t i = 0; i < out.classes.size(); ++i) {
        const auto& record = in_.rec(out.classes[i].file);
        Lookup there(in_.ws_, out.classes[i].file, record.surface(), in_.consulted_, in_.stems_);
        for (const auto row : record.bases.find(out.classes[i].def)) {
            const auto base = there.proven_base(row);
            if (!base) {
                out.elsewhere.emplace_back(record.base(row).name);
            } else if (out.classes.size() < kMostClasses &&
                       std::ranges::find(out.classes, *base) == out.classes.end()) {
                out.classes.push_back(*base);
            }
        }
    }
    return out;
}

bool KotlinLookup::fits(const Receiver& on, SymRef of) {
    const auto& facts = in_.rec(of.file).surface();
    const auto spelled = facts.receiver_of(of.def);
    const auto name = last_name(spelled);
    if (name.empty() || name == "Any") {
        return true; // `fun <T> T.log()`
    }
    if (on.kind != Receiver::Kind::type) {
        return false;
    }
    Lookup there(in_.ws_, of.file, facts, in_.consulted_, in_.stems_);
    const auto written_on = there.extension_receiver(of.def);
    if (!on.cls) {
        return !written_on && last_name(on.type.type) == name &&
               (!on.spelled || may_be_one(on.type, of));
    }
    const auto& all = hierarchy(*on.cls);
    if (written_on) {
        return std::ranges::find(all.classes, *written_on) != all.classes.end();
    }
    return lists(all.elsewhere, name) || std::ranges::any_of(all.classes, [&](SymRef cls) {
               // An `expect class` and its `actual` ones: the name is of them all.
               const auto& defs = in_.rec(cls.file).surface().defs;
               return (defs.modifiers[cls.def] & modifier::partial) != 0 &&
                      in_.rec(cls.file).surface().str(defs.name[cls.def]) == name;
           });
}

std::optional<KotlinLookup::Receiver> KotlinLookup::called_bare(SymRef extension,
                                                                std::uint32_t enclosing) {
    // One of a class is found in it: that it is called on what is around is all it can mean.
    const bool of_class = in_.rec(extension.file).surface().defs.parent[extension.def] != kNone;
    const auto on_it = [&](const Receiver& on) { return of_class || fits(on, extension); };
    int asked = 0;
    for (auto block = in_.at_ == kNone ? kNone : block_at(in_.at_); block != kNone;
         block = parents_[block]) {
        const auto on = receiver(block);
        if (on.kind != Receiver::Kind::none && on_it(on)) {
            return on.sure ? std::optional(on) : std::nullopt;
        }
        if (on.kind == Receiver::Kind::unknown || ++asked == kMostBlocks) {
            return std::nullopt; // it may have one of the name
        }
    }
    const auto& defs = in_.facts_.defs;
    for (auto p = enclosing; p != kNone; p = defs.parent[p]) {
        if (const Receiver on{
                .kind = Receiver::Kind::type, .type = {}, .cls = SymRef{in_.file_, p}};
            extract::owns_members(defs.kind[p]) && on_it(on)) {
            return on;
        }
        if ((defs.modifiers[p] & modifier::receiver) == 0) {
            continue;
        }
        if (const auto on = receiver_of(p); on_it(on)) {
            return on;
        }
    }
    return std::nullopt;
}

bool KotlinLookup::unseen_extension(SymRef e, std::string_view called) {
    const auto& self = in_.self_;
    const auto& r = in_.rec(e.file);
    const auto& there = r.surface();
    if (r.language != "kotlin" || (there.defs.modifiers[e.def] & modifier::receiver) == 0 ||
        there.defs.parent[e.def] != kNone) {
        return false; // a member extension: its class's scope, not an import, shows it
    }
    // Seen: this file's package's, `import p.name`, called as that binds it, `import p.*`.
    // An explicit import binding the name otherwise (`import ext.foo as name`) outranks
    // the package and a star import: what it names may be meant instead.
    const auto package = std::string_view(there.package);
    const auto name = there.str(there.defs.name[e.def]);
    // Asked of the file's indexes (imports_by_name, star_packages): the rows that bind
    // this name, never every import per call.
    ++in_.ws_.candidates_examined;
    bool seen = e.file == in_.file_ || r.package == self.package ||
                std::ranges::binary_search(self.star_packages, r.package);
    bool hidden = false;
    for (const auto i : self.imports_by_name.find(in_.consult(called))) {
        ++in_.ws_.candidates_examined;
        if (in_.facts_.imports.bound_count[i] == 0) {
            continue; // bound implicitly, not written: no explicit import of the name
        }
        const auto spec = in_.facts_.str(in_.facts_.imports.spec[i]);
        const bool names_it = package.empty()
                                  ? spec == name
                                  : spec.size() == package.size() + 1 + name.size() &&
                                        spec.starts_with(package) && spec[package.size()] == '.' &&
                                        spec.ends_with(name);
        (names_it ? seen : hidden) = true;
    }
    return !seen || hidden; // no import shows it to this call, or one shows another by its name
}

bool KotlinLookup::never_written(SymRef ref, std::uint32_t enclosing) const {
    if (ref.def == kNone) {
        return false;
    }
    const auto& defs = in_.rec(ref.file).surface().defs;
    const auto parent = defs.parent[ref.def];
    return (defs.modifiers[ref.def] & modifier::readonly_) != 0 &&
           (parent == kNone || ref.file != in_.file_ || !in_.visible_from(parent, enclosing));
}

void KotlinLookup::limit(Outcome& o, std::uint32_t ref, Call* call) {
    if (!o.found()) {
        return;
    }
    const auto& refs = in_.facts_.refs;
    const auto enclosing = scope_of(in_.facts_, ref);
    const bool bare = refs.receiver[ref].length == 0;
    const auto called_as = in_.facts_.str(refs.name[ref]);
    const bool write = refs.context[ref] == RefContext::write;
    const auto dropped = std::erase_if(o.targets, [&](SymRef t) {
        return !kotlin_sees(in_.ws_, in_.file_, t) || (write && never_written(t, enclosing));
    });
    if (o.targets.empty()) {
        o = Outcome::park();
        return;
    }
    if (dropped != 0) {
        o.count = static_cast<std::uint32_t>(o.targets.size());
        if (bare && !o.in_doubt && o.targets.size() == 1) { // of what is in scope, the one left
            o = Outcome::of(std::move(o.targets), Provenance::resolved);
        }
    }
    const auto extension = [&](SymRef t) {
        return t.def != kNone && in_.rec(t.file).language == "kotlin" &&
               (in_.rec(t.file).surface().defs.modifiers[t.def] & modifier::receiver) != 0;
    };
    if (bare && !o.in_doubt && o.targets.size() > 1 && std::ranges::all_of(o.targets, extension)) {
        std::vector<SymRef> called; // `fun A.set()`, `fun B.set()`: the one for what is around
        std::ranges::copy_if(o.targets, std::back_inserter(called), [&](SymRef t) {
            return !unseen_extension(t, called_as) && called_bare(t, enclosing);
        });
        if (called.size() == 1) {
            o = Outcome::of(std::move(called), Provenance::resolved);
        }
    }
    o.demote_if([&](SymRef t) {
        return t.def != kNone && (unseen_extension(t, called_as) ||
                                  (bare && extension(t) && !called_bare(t, enclosing)));
    });
    if (bare && o.certain() && extension(o.targets.front())) {
        const auto t = o.targets.front();
        const auto on = called_bare(t, enclosing);
        in_.call_ = call;
        const bool other = on && may_have_other(*on, t, called_as);
        in_.call_ = nullptr;
        if (other) {
            o = Outcome::of({t}, Provenance::name_unique);
        }
    }
}

} // namespace ulsp::analysis::resolve
