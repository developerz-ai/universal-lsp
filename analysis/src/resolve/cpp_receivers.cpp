// C++ receivers: the class a member is called on, from the expression in front
// of it (extract/cpp_types.hpp has its form). Every name in one is looked up
// like any other; a step that is not certain leaves the whole unknown.
#include "cpp_entities.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

/// A value's type, spelled where `file`, `at` and `enclosing` say. `cls`: the
/// class itself, when it is known already; `text` then holds only the `*`s.
struct Lookup::CppValue {
    std::string text;
    FileId file = 0;
    std::uint32_t at = extract::kNone;
    std::uint32_t enclosing = extract::kNone;
    std::optional<SymRef> cls;

    CppValue spelled(std::string_view type) const {
        return {std::string(type), file, at, enclosing, {}};
    }
};

namespace {

using Text = std::string_view;

/// `std::map` and `K`, `V` of `std::map<K,V>`.
struct Template {
    Text name;
    std::vector<Text> arguments;
};

Template template_of(Text type) {
    const auto open = type.find('<');
    if (open == Text::npos || !type.ends_with('>')) {
        return {type, {}};
    }
    Template out{type.substr(0, open), {}};
    int depth = 0;
    auto from = open + 1;
    for (auto i = from; i < type.size(); ++i) {
        depth += type[i] == '<' ? 1 : 0;
        if ((type[i] == ',' && depth == 0) || i + 1 == type.size()) {
            out.arguments.push_back(type.substr(from, i - from));
            from = i + 1;
        }
        depth -= type[i] == '>' ? 1 : 0;
    }
    return out;
}

template <std::size_t N>
bool one_of(Text word, const std::array<Text, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

constexpr std::array<Text, 3> kPointers{"std::unique_ptr", "std::shared_ptr", "std::optional"};
constexpr std::array<Text, 4> kIndexed{"std::vector", "std::array", "std::deque", "std::span"};
constexpr std::array<Text, 4> kOrdered{"std::list", "std::set", "std::unordered_set",
                                       "std::initializer_list"};
constexpr std::array<Text, 2> kMaps{"std::map", "std::unordered_map"};

/// What `step` makes of a value of the standard type `type`; empty when that is
/// not told here.
std::string standard(Text type, Text step) {
    const auto [name, arguments] = template_of(type);
    if (arguments.empty()) {
        return {};
    }
    const std::string first(arguments.front());
    const bool pointer = one_of(name, kPointers) && !first.ends_with(']');
    const bool indexed = one_of(name, kIndexed);
    if (pointer && step == "*") {
        return first;
    }
    if (pointer && step == ".get()" && name != "std::optional") {
        return first + "*";
    }
    if (name == "std::optional" && step == ".value()") {
        return first;
    }
    if (name == "std::weak_ptr" && step == ".lock()") {
        return "std::shared_ptr<" + first + ">";
    }
    constexpr std::array<Text, 4> element{"[]", ".at()", ".front()", ".back()"};
    if (indexed && (step == "each" || one_of(step, element))) {
        return first;
    }
    if (one_of(name, kOrdered) && step == "each") {
        return first;
    }
    if (one_of(name, kMaps) && arguments.size() > 1 && (step == "[]" || step == ".at()")) {
        return std::string(arguments[1]);
    }
    return {};
}

} // namespace

/// `value` with the alias its type is spelled by replaced: `SnapshotPtr` by
/// `std::shared_ptr<Snapshot>`. Only an alias no other hidden name is called like.
Lookup::CppValue Lookup::cpp_unaliased(CppValue value) {
    constexpr int max_depth = 4;
    for (int depth = 0; depth < max_depth && !value.cls; ++depth) {
        const auto stars = value.text.substr(std::min(value.text.find('*'), value.text.size()));
        const auto type = value.text.substr(0, value.text.size() - stars.size());
        if (type.empty() || type.find('<') != std::string::npos || type.starts_with("std::")) {
            break;
        }
        const CppName* alias = nullptr;
        bool several = false;
        for (const auto& e : ws_.cpp_names.by_name(consult(cpp_last(type)))) {
            several = several || (e.kind == CppName::Kind::hidden && alias != nullptr);
            alias = e.kind == CppName::Kind::hidden ? &e : alias;
        }
        if (alias == nullptr || several) {
            break;
        }
        const CppName found = *alias;
        const auto& facts = rec(found.file).surface();
        const auto target = facts.str(facts.cpp->hidden.type[found.row]);
        Lookup there(ws_, value.file, rec(value.file).surface(), consulted_, stems_);
        const auto path = cpp_parent(type);
        const CppLookup::Site site{.offset = value.at, .enclosing = value.enclosing};
        const auto seen =
            path.empty() ? there.cpp().unqualified(type, RefContext::type, site, extract::kNone)
                         : there.cpp().qualified(path, cpp_last(type), RefContext::type, site);
        // An alias is a definition too: the name may mean no other.
        const bool bound = seen.hidden && std::ranges::all_of(seen.targets, [&](SymRef t) {
                               const auto range = facts.defs.range[t.def].bytes;
                               return t.file == found.file &&
                                      range.begin < facts.cpp->hidden.at[found.row] &&
                                      facts.cpp->hidden.at[found.row] <= range.end + 1;
                           });
        if (!target.starts_with('=') || !bound) {
            break;
        }
        value.text = std::string(target.substr(1)) + stars;
        value.file = found.file;
        value.at = facts.cpp->hidden.at[found.row];
        value.enclosing = extract::kNone;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) { // the innermost is the last
            const auto range = facts.defs.range[d].bytes;
            value.enclosing = range.begin <= value.at && value.at < range.end ? d : value.enclosing;
        }
    }
    return value;
}

/// A class whose member is used is defined, also when all a file shows of it is
/// `class X;`: the one definition with that name.
SymRef Lookup::cpp_definition(SymRef cls) const {
    if (cpp_has_body(rec(cls.file).surface(), cls.def)) {
        return cls;
    }
    std::optional<SymRef> only;
    for (const auto& e : ws_.names.by_qname(rec(cls.file).def_qname[cls.def])) {
        if (!accepts(RefContext::type, e.kind) || !e.global ||
            (e.file_local && e.ref.file != file_) ||
            !cpp_has_body(rec(e.ref.file).surface(), e.ref.def)) {
            continue;
        }
        if (only) {
            return cls;
        }
        only = e.ref;
    }
    return only.value_or(cls);
}

std::optional<SymRef> Lookup::cpp_class(const CppValue& value, bool& doubt) {
    if (value.cls) {
        return value.text.empty() ? value.cls : std::nullopt;
    }
    if (value.text.empty() || value.text.ends_with('*') || value.text.ends_with(']')) {
        return std::nullopt;
    }
    const auto plain = cpp_untemplated(value.text);
    Lookup there(ws_, value.file, rec(value.file).surface(), consulted_, stems_);
    there.at_ = value.at;
    auto provenance = Provenance::resolved;
    auto cls = there.type_named(plain, value.enclosing, provenance);
    if (!cls || provenance != Provenance::resolved) {
        return std::nullopt;
    }
    cls = cpp_definition(*cls);
    // `Box<int>` may be the one `template <> class Box<int>` writes out.
    const auto whole = rec(cls->file).def_qname[cls->def];
    doubt =
        plain != value.text &&
        std::ranges::any_of(ws_.cpp_names.by_name(consult(cpp_last(plain))), [&](const CppName& e) {
            return e.kind == CppName::Kind::specialization && e.owner == whole;
        });
    return cls;
}

/// The field `name` of `cls` or of its first base that has one.
std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name, int depth) {
    constexpr int max_depth = 4;
    const auto& record = rec(cls.file);
    const auto& facts = record.surface();
    const auto& hidden = facts.cpp->hidden;
    const auto body = facts.defs.range[cls.def].bytes;
    std::optional<CppValue> out;
    for (const auto& e : ws_.cpp_names.by_name(consult(name))) {
        if (e.kind != CppName::Kind::hidden || e.file != cls.file ||
            e.owner != record.def_qname[cls.def] ||
            hidden.scope_kind[e.row] != extract::CppScope::type || hidden.at[e.row] < body.begin ||
            hidden.at[e.row] > body.end) {
            continue;
        }
        const auto type = facts.str(hidden.type[e.row]);
        if (out && out->text != type) {
            out->text.clear(); // an `#if` has two
            return out;
        }
        out = CppValue{.text = std::string(type),
                       .file = cls.file,
                       .at = hidden.at[e.row],
                       .enclosing = cls.def,
                       .cls = std::nullopt};
    }
    if (out || depth > max_depth) {
        return out;
    }
    Lookup there(ws_, cls.file, facts, consulted_, stems_);
    const auto parents = record.bases.find(cls.def);
    for (const auto r : parents) {
        const auto base = there.proven_base(r);
        if (!base || *base == cls) {
            return std::nullopt; // what it has is not known
        }
        if (auto found = cpp_field(*base, name, depth + 1)) {
            return found;
        }
    }
    return std::nullopt;
}

/// What the definitions `targets`, one entity or overloads, all say: a
/// variable's type, or with `call` what calling them gives.
std::optional<Lookup::CppValue> Lookup::cpp_value_of(std::span<const SymRef> targets, bool call) {
    std::optional<CppValue> out;
    for (const auto target : targets) {
        const auto& facts = rec(target.file).surface();
        const auto kind = facts.defs.kind[target.def];
        const bool callable = kind == DefKind::function || kind == DefKind::method;
        const bool type = kind == DefKind::class_ || kind == DefKind::interface;
        const auto text = facts.str(facts.defs.type[target.def]);
        if (call && type && targets.size() == 1) { // `S()`
            return CppValue{
                .text = {}, .file = file_, .at = at_, .enclosing = extract::kNone, .cls = target};
        }
        if (type || callable != call || text.empty() || (out && out->text != text)) {
            return std::nullopt;
        }
        if (!out) {
            out = CppValue{.text = std::string(text),
                           .file = target.file,
                           .at = facts.defs.name_range[target.def].bytes.begin,
                           .enclosing = target.def,
                           .cls = std::nullopt};
        }
    }
    return out;
}

std::optional<Lookup::CppValue> Lookup::cpp_step(const CppValue& on, std::string_view step) {
    if (step == "&") {
        auto out = on;
        out.text += '*';
        return out;
    }
    if (on.text.ends_with('*') && (step == "*" || step == "[]" || step == "each")) {
        auto out = on;
        out.text.pop_back();
        return out;
    }
    if (auto type = standard(on.text, step); !type.empty()) {
        return on.spelled(type);
    }
    if (!step.starts_with('.')) {
        return std::nullopt; // the class's own operator
    }
    bool doubt = false;
    const auto cls = cpp_class(on, doubt);
    if (!cls || doubt) {
        return std::nullopt;
    }
    const bool call = step.ends_with("()");
    const auto name = step.substr(1, step.size() - (call ? 3 : 1));
    consult(name);
    if (!call) {
        return cpp_field(*cls, name, 0);
    }
    return cpp_value_of(member_of(*cls, name, RefContext::call, 0), true);
}

std::optional<Lookup::CppValue> Lookup::cpp_base(std::string_view base, std::uint32_t enclosing) {
    const CppValue here{
        .text = {}, .file = file_, .at = at_, .enclosing = enclosing, .cls = std::nullopt};
    if (base == "this") {
        auto out = here;
        out.text = "*";
        out.cls = owner_of(enclosing);
        return out.cls ? std::optional(out) : std::nullopt;
    }
    if (base.ends_with("{}")) {
        return here.spelled(base.substr(0, base.size() - 2));
    }
    const bool call = base.ends_with("()");
    const auto spelled = cpp_untemplated(call ? base.substr(0, base.size() - 2) : base);
    const auto context = call ? RefContext::call : RefContext::read;
    const auto path = cpp_parent(spelled);
    if (const auto owner = owner_of(enclosing);
        owner && !call && path.empty() && !spelled.starts_with("::")) {
        if (auto field = cpp_field(*owner, spelled, 0)) {
            return field;
        }
    }
    const auto name = cpp_last(spelled);
    const auto o = path.empty() && !spelled.starts_with("::")
                       ? by_name(spelled, context, enclosing)
                       : cpp_path(path.empty() ? Text("::") : path, name, context, enclosing);
    if (!o.certain() || o.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    return cpp_value_of(o.targets, call);
}

Outcome Lookup::cpp_typed(std::string_view expression, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    // `passed_` is what the call itself passes, not the ones in front of it.
    const auto passed = std::exchange(passed_, std::nullopt);
    auto end = expression.find(' ');
    const auto plain = [&](std::optional<CppValue> of) {
        return of ? std::optional(cpp_unaliased(std::move(*of))) : of;
    };
    auto value = plain(cpp_base(expression.substr(0, end), enclosing));
    while (value && end != Text::npos) {
        const auto from = end + 1;
        end = expression.find(' ', from);
        value = plain(cpp_step(*value, expression.substr(from, end - from)));
    }
    bool doubt = false;
    const auto cls = value ? cpp_class(*value, doubt) : std::nullopt;
    passed_ = passed;
    Outcome out;
    if (cls) {
        // A member and its body outside the class are one function.
        auto members = member_of(*cls, name, context, 0);
        merge_cpp_entities(ws_, file_, members);
        out = Outcome::of(std::move(members), Provenance::resolved);
        if (doubt) {
            out.demote();
        }
        return out;
    }
    if (value && value->text.starts_with("std::") && !value->text.ends_with('*')) {
        out.kind = Outcome::Kind::parked; // the library's own member
    }
    return out;
}

} // namespace ulsp::analysis::resolve
