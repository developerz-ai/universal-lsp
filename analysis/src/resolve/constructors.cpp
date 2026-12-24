// Which constructor runs where another one, or a class's head, runs its base's: `super(1)`,
// C#'s `: base(1)`, `class Sub : Base(1)`, `: this()`. And where no word says so.
//
// A constructor that a class's head declares is no definition: there, as in `Item(1)`, the
// class stands for it. A class that declares none has one that runs its base's.
#include "analysis/parse/language_registry.hpp"
#include "lookup.hpp"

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

/// What takes `range` arguments (Defs::static_parameters: `1-2`, `1-`) can be given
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

std::vector<SymRef> Lookup::declared_constructors(SymRef cls) {
    const auto& o = rec(cls.file);
    const auto& facts = o.surface();
    const auto* language = ws_.languages.find(o.language);
    std::vector<SymRef> out;
    if (language == nullptr) {
        return out;
    }
    const auto type = facts.str(facts.defs.name[cls.def]);
    for (const auto& each : language->constructors()) {
        const auto name = each == "@type" ? type : std::string_view(each);
        for (const auto row : o.by_name.find(consult(name))) {
            ++ws_.candidates_examined;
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
        const auto sid = ws_.strings.find(whole);
        for (const auto& e : sid ? ws_.names.by_qname(*sid) : std::span<const NameEntry>{}) {
            ++ws_.candidates_examined;
            if (e.ref.file != cls.file && e.family == o.family && extract::callable(e.kind) &&
                !rec(e.ref.file).is_static(e.ref.def)) {
                out.push_back(e.ref);
            }
        }
    }
    return out;
}

Outcome Lookup::constructor_of(SymRef cls, std::optional<unsigned> passed, SymRef except) {
    const auto& facts = rec(cls.file).surface();
    auto all = declared_constructors(cls);
    // Kotlin's class has one in its head when it writes none.
    if (!facts.static_parameters(cls.def).empty() ||
        (facts.language == "kotlin" && all.empty() &&
         facts.defs.kind[cls.def] == DefKind::class_)) {
        all.push_back(cls);
    }
    if (all.empty()) {
        // The one it has all the same hands on what it is given in ECMAScript, nothing in
        // Java and C#. Of another language not every constructor is a definition.
        return rec(cls.file).unseen_names == extract::UnseenNames::es_module
                   ? base_constructor(cls, passed)
               : runs_base_unsaid(facts.language) ? base_constructor(cls, 0U)
                                                  : Outcome::park();
    }
    std::erase(all, except);
    auto fit = all;
    std::erase_if(fit, [&](SymRef c) {
        return !can_take(rec(c.file).surface().static_parameters(c.def), passed);
    });
    const bool none = fit.empty();
    auto o = Outcome::of(std::move(none ? all : fit), graph::Provenance::resolved);
    if (none) {
        o.demote(); // none takes that many: the code is being written, or read wrong
    }
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

Outcome Lookup::base_constructor(SymRef cls, std::optional<unsigned> passed) {
    constexpr int kMaxDepth = 32; // classes that declare none, one above the other; no cycle
    if (member_depth_ > kMaxDepth) {
        return Outcome::park();
    }
    const auto& o = rec(cls.file);
    Lookup there(ws_, cls.file, o.surface(), consulted_, stems_);
    const auto is_class = [&](SymRef base) {
        return rec(base.file).surface().defs.kind[base.def] != DefKind::interface;
    };
    const auto of_base = [&](SymRef base) {
        there.member_depth_ = member_depth_ + 1;
        auto found = there.constructor_of(base, passed, {});
        there.member_depth_ = 0;
        return found;
    };
    std::vector<SymRef> maybe;
    for (const auto row : o.bases.find(cls.def)) {
        if (const auto base = there.proven_base(row)) {
            if (is_class(*base)) {
                return of_base(*base);
            }
            continue;
        }
        // Not proven: of each class it may be, the constructor may be the one.
        const auto written = o.base(row);
        if (written.receiver.empty()) {
            there.at_ = written.begin;
            for (const auto base : there.types_named(written.name, written.enclosing).targets) {
                if (!declared_constructors(base).empty()) { // no further up a guess
                    const auto found = of_base(base);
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

Outcome Lookup::constructor_call(std::string_view how, std::uint32_t enclosing) {
    const auto* language = ws_.languages.find(self_.language);
    const auto place = language == nullptr ? std::nullopt : around(facts_, *language, enclosing);
    if (!place) {
        return Outcome::park();
    }
    const auto slash = how.find('/');
    const auto passed =
        slash == std::string_view::npos ? std::nullopt : number(how.substr(slash + 1));
    const SymRef type{file_, place->type};
    if (how.starts_with(extract::kOwnConstructor)) {
        return constructor_of(type, passed, {file_, place->constructor});
    }
    auto o = base_constructor(type, passed);
    if (place->constructor == kNone && o.certain() &&
        extract::names_type(
            rec(o.targets.front().file).surface().defs.kind[o.targets.front().def])) {
        return Outcome::park(); // the head has said it: `class Sub : Base(1)` extends Base
    }
    return o;
}

std::vector<std::pair<std::uint32_t, Outcome>> Lookup::implied_constructors() {
    std::vector<std::pair<std::uint32_t, Outcome>> out;
    const auto* language = ws_.languages.find(self_.language);
    if (language == nullptr || !runs_base_unsaid(self_.language)) {
        return out;
    }
    const auto& defs = facts_.defs;
    std::vector<bool> says; // which definitions name one, read when the first is asked about
    const auto names_one = [&](std::uint32_t def) {
        if (says.empty()) {
            says.resize(defs.size());
            for (std::uint32_t r = 0; r < facts_.refs.size(); ++r) {
                if (facts_.refs.enclosing[r] != kNone &&
                    extract::runs_constructor(facts_.str(facts_.refs.receiver[r]))) {
                    says[facts_.refs.enclosing[r]] = true;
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
        const SymRef owner{file_, type};
        if (self_.language == "java" && defs.kind[d] == DefKind::enum_member && type != plain) {
            if (declared_constructors(owner).empty()) {
                plain = type;
            } else { // `RED(1)` of `enum Color`
                out.emplace_back(d, constructor_of(owner, number(facts_.static_parameters(d)), {}));
            }
        } else if (defs.kind[d] == DefKind::method && !self_.is_static(d) &&
                   !self_.bases.find(type).empty() &&
                   language->constructs(facts_.str(defs.name[d]), facts_.str(defs.name[type])) &&
                   !names_one(d)) {
            auto o = base_constructor(owner, 0);
            std::erase_if(o.targets, [&](SymRef c) {
                return extract::names_type(rec(c.file).surface().defs.kind[c.def]);
            });
            o = o.certain() ? Outcome::of(std::move(o.targets), o.provenance) : o;
            out.emplace_back(d, std::move(o));
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
