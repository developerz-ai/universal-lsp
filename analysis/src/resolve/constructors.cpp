#include "constructors.hpp"

#include "analysis/parse/language_registry.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;

std::optional<unsigned> number(std::string_view digits) {
    unsigned value = 0;
    const auto* end = digits.data() + digits.size();
    const auto [stopped, error] = std::from_chars(digits.data(), end, value);
    return error == std::errc{} && stopped == end ? std::optional(value) : std::nullopt;
}

/// What takes `range` arguments (FileFacts::arguments_of: `1-2`, `1-`) can be given
/// `passed`; true when either is not told.
bool can_take(std::string_view range, std::optional<unsigned> passed) {
    const auto dash = range.find('-');
    if (!passed || dash == std::string_view::npos) {
        return true;
    }
    const auto least = number(range.substr(0, dash));
    const auto most = number(range.substr(dash + 1));
    return *passed >= least.value_or(0) && (!most || *passed <= *most);
}

/// The constructor around a use and its type; the constructor is kNone in a class's head.
struct Around {
    std::uint32_t constructor = kNone;
    std::uint32_t type = kNone;
};

std::optional<Around> around(const extract::FileFacts& facts, const parse::Language& language,
                             std::uint32_t enclosing) {
    const auto& defs = facts.defs;
    if (enclosing != kNone && extract::names_type(defs.kind[enclosing])) {
        return Around{.type = enclosing};
    }
    for (auto d = enclosing; d != kNone && !extract::names_type(defs.kind[d]); d = defs.parent[d]) {
        const auto type = defs.parent[d];
        if (type != kNone && extract::names_type(defs.kind[type])) {
            return Around{.constructor = d, .type = type};
        }
        if (language.constructs(facts.str(defs.name[d]), {})) {
            return std::nullopt; // `return class extends Base { constructor() { .. } }`: no name
        }
    }
    return std::nullopt;
}

/// In these a constructor that names no other runs its base's all the same.
bool runs_base_unsaid(std::string_view language) {
    return language == "java" || language == "csharp" || language == "kotlin";
}

} // namespace

std::vector<SymRef> Constructors::declared(SymRef cls) {
    const auto& o = in_.rec(cls.file);
    const auto& facts = o.surface();
    const auto* language = in_.ws_.languages.find(o.language);
    std::vector<SymRef> out;
    if (language == nullptr) {
        return out;
    }
    const auto type = facts.str(facts.defs.name[cls.def]);
    for (const auto& each : language->constructors()) {
        const auto name = each == "@type" ? type : std::string_view(each);
        for (const auto row : o.named_beside(cls.def, in_.consult(name))) {
            ++in_.ws_.candidates_examined;
            if (facts.defs.parent[row] == cls.def && extract::callable(facts.defs.kind[row]) &&
                !o.is_static(row)) { // C#'s `static Base()` is called by nobody
                out.push_back({cls.file, row});
            }
        }
        if (o.language != "csharp") {
            continue;
        }
        // `partial class`: the rest of it may stand in another file.
        std::string whole(facts.str(facts.defs.qualified_name[cls.def]));
        whole += o.sep;
        whole += name;
        const auto sid = in_.ws_.strings.find(whole);
        for (const auto& e : sid ? in_.ws_.names.by_qname(*sid) : std::span<const NameEntry>{}) {
            ++in_.ws_.candidates_examined;
            if (e.ref.file != cls.file && e.family == o.family && extract::callable(e.kind) &&
                in_.csharp_same_owner(cls, e.ref) && !in_.rec(e.ref.file).is_static(e.ref.def)) {
                out.push_back(e.ref);
            }
        }
    }
    return out;
}

Outcome Constructors::made_by(SymRef cls, std::optional<unsigned> passed, SymRef except) {
    const auto& facts = in_.rec(cls.file).surface();
    auto all = declared(cls);
    // Kotlin's class has one in its head when it writes none.
    // Scala's always has one there.
    const bool in_head = facts.language == "scala" || (facts.language == "kotlin" && all.empty());
    if (!facts.arguments_of(cls.def).empty() ||
        (in_head && facts.defs.kind[cls.def] == DefKind::class_)) {
        all.push_back(cls);
    }
    if (all.empty()) {
        // The one it has all the same hands on what it is given in ECMAScript, nothing in
        // Java and C#. Of another language not every constructor is a definition.
        return in_.rec(cls.file).unseen_names == extract::UnseenNames::es_module
                   ? of_base(cls, passed)
               : runs_base_unsaid(facts.language) ? of_base(cls, 0U)
                                                  : Outcome::park();
    }
    std::erase(all, except);
    auto fit = all;
    std::erase_if(fit, [&](SymRef c) {
        return !can_take(in_.rec(c.file).surface().arguments_of(c.def), passed);
    });
    const bool none = fit.empty();
    auto o = Outcome::of(std::move(none ? all : fit), graph::Provenance::resolved);
    o.closed = o.kind == Outcome::Kind::candidates; // the class declares each one it has
    if (none) {
        o.demote(); // none takes that many: the code is being written, or read wrong
    }
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

Outcome Constructors::of_base(SymRef cls, std::optional<unsigned> passed) {
    constexpr int kMaxDepth = 32; // classes that declare none, one above the other; no cycle
    if (in_.member_depth_ > kMaxDepth) {
        return Outcome::park();
    }
    const auto& o = in_.rec(cls.file);
    Lookup there(in_.ws_, cls.file, o.surface(), in_.consulted_, in_.stems_);
    Constructors above(there);
    const auto is_class = [&](SymRef base) {
        return in_.rec(base.file).surface().defs.kind[base.def] != DefKind::interface;
    };
    const auto made = [&](SymRef base) {
        there.member_depth_ = in_.member_depth_ + 1;
        auto found = above.made_by(base, passed, {});
        there.member_depth_ = 0;
        return found;
    };
    std::vector<SymRef> maybe;
    for (const auto row : o.bases.find(cls.def)) {
        if (const auto base = there.proven_base(row)) {
            if (is_class(*base)) {
                return made(*base);
            }
            continue;
        }
        // Not proven: of each class it may be, the constructor may be the one.
        const auto written = o.base(row);
        if (o.language == "csharp" || written.receiver.empty()) {
            there.at_ = written.begin;
            const auto types =
                o.language == "csharp"
                    ? there.csharp_type_lookup(written.csharp_identity,
                                               extract::RefContext::inherit, written.enclosing)
                    : there.types_named(written.name, written.enclosing);
            for (const auto base : types.targets) {
                if (!declared(base).empty()) { // no further up a guess
                    const auto found = made(base);
                    maybe.insert(maybe.end(), found.targets.begin(), found.targets.end());
                }
            }
        }
        if (o.unseen_names == extract::UnseenNames::es_module) {
            break; // what `extends` names comes first: TypeScript may implement a class
        }
    }
    auto found = Outcome::of(std::move(maybe), graph::Provenance::heuristic);
    found.demote();
    return found.kind == Outcome::Kind::none ? Outcome::park() : found;
}

Outcome Constructors::call(std::string_view how, std::uint32_t enclosing) {
    const auto* language = in_.ws_.languages.find(in_.self_.language);
    const auto place =
        language == nullptr ? std::nullopt : around(in_.facts_, *language, enclosing);
    if (!place) {
        return Outcome::park();
    }
    const auto slash = how.find('/');
    const auto passed =
        slash == std::string_view::npos ? std::nullopt : number(how.substr(slash + 1));
    const SymRef type{in_.file_, place->type};
    if (how.starts_with(extract::kOwnConstructor)) {
        return made_by(type, passed, {in_.file_, place->constructor});
    }
    auto o = of_base(type, passed);
    if (place->constructor == kNone && o.certain() &&
        extract::names_type(
            in_.rec(o.targets.front().file).surface().defs.kind[o.targets.front().def])) {
        return Outcome::park(); // the head has said it: `class Sub : Base(1)` extends Base
    }
    return o;
}

std::vector<std::pair<std::uint32_t, Outcome>> Constructors::implied() {
    std::vector<std::pair<std::uint32_t, Outcome>> out;
    const auto* language = in_.ws_.languages.find(in_.self_.language);
    if (language == nullptr || !runs_base_unsaid(in_.self_.language)) {
        return out;
    }
    const auto& defs = in_.facts_.defs;
    std::vector<bool> says; // which definitions name one, read when the first is asked about
    const auto names_one = [&](std::uint32_t def) {
        if (says.empty()) {
            says.resize(defs.size());
            for (std::uint32_t r = 0; r < in_.facts_.refs.size(); ++r) {
                if (in_.facts_.refs.enclosing[r] != kNone &&
                    extract::runs_constructor(in_.facts_.str(in_.facts_.refs.receiver[r]))) {
                    says[in_.facts_.refs.enclosing[r]] = true;
                }
            }
        }
        return static_cast<bool>(says[def]);
    };
    auto plain = kNone; // the last enum seen to declare no constructor
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto type = defs.parent[d];
        if (type == kNone || !extract::names_type(defs.kind[type])) {
            continue;
        }
        const SymRef owner{in_.file_, type};
        if (in_.self_.language == "java" && defs.kind[d] == DefKind::enum_member && type != plain) {
            if (declared(owner).empty()) {
                plain = type;
            } else { // `RED(1)` of `enum Color`
                out.emplace_back(d, made_by(owner, number(in_.facts_.arguments_of(d)), {}));
            }
        } else if (defs.kind[d] == DefKind::method && !in_.self_.is_static(d) &&
                   !in_.self_.bases.find(type).empty() &&
                   language->constructs(in_.facts_.str(defs.name[d]),
                                        in_.facts_.str(defs.name[type])) &&
                   !names_one(d)) {
            auto o = of_base(owner, 0);
            std::erase_if(o.targets, [&](SymRef c) {
                return extract::names_type(in_.rec(c.file).surface().defs.kind[c.def]);
            });
            o = o.certain() ? Outcome::of(std::move(o.targets), o.provenance) : o;
            out.emplace_back(d, std::move(o));
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
