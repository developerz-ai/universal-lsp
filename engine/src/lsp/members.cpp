#include "lsp/members.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/types/rules.hpp"
#include "engine/core/hash.hpp"
#include "lsp/features.hpp"
#include "lsp/owners.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::TypeVia;
using analysis::extract::Visibility;
namespace modifier = analysis::extract::modifier;

/// A name no source has, in every language's spelling of a member.
constexpr std::string_view kProbe = "ulsp_member_here";

bool word(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' ||
           static_cast<unsigned char>(c) >= 0x80U;
}

/// The document with a member's name at the cursor, and the reference it is.
struct Probe {
    ViewPtr view;
    std::uint32_t ref = kNone;
};

/// What is typed is half a statement: `repo.` before `}`. A name there makes it
/// whole, as a call or a read, ended or not: the reading with the fewest errors
/// that has a member reference in it.
std::optional<Probe> probe(const DocView& view, std::uint32_t begin, std::uint32_t end,
                           const std::stop_token& stop, std::string_view before = {}) {
    const std::string_view text = view.text();
    while (end < text.size() && word(text[end])) {
        ++end;
    }

    struct Reading {
        ViewPtr view;
        std::size_t errors = 0;
    };

    std::vector<Reading> readings;
    const bool called = end < text.size() && text[end] == '(';
    constexpr std::array<std::string_view, 4> kEndings{"()", "();", "", ";"};
    for (const std::string_view ending : kEndings) {
        if (called && !ending.empty()) {
            continue;
        }
        std::string whole(text.substr(0, begin));
        whole.append(before).append(kProbe).append(ending).append(text.substr(end));
        auto read = edited(view, std::move(whole), stop);
        const auto errors = syntax_errors(*read).size();
        readings.push_back({std::move(read), errors});
        if (errors == 0) {
            break;
        }
    }
    std::ranges::stable_sort(readings, {}, &Reading::errors);
    for (const auto& reading : readings) {
        const FileFacts& facts = reading.view->facts(stop);
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.str(facts.refs.name[r]) == kProbe) {
                return Probe{reading.view, r};
            }
        }
    }
    return std::nullopt;
}

/// What a member is asked of.
struct Receiver {
    std::vector<Declared> types; // one; the bases for `super`
    std::vector<Declared> exported;
    bool instance = true; // of the type, or the type itself
};

class Reader {
public:
    Reader(Service& service, const Probe& probe, const std::stop_token& stop)
        : owners_(service, probe.view, stop), facts_(*owners_.here().facts), ref_(probe.ref),
          at_(probe.ref == kNone ? 0 : facts_.refs.range[probe.ref].bytes.begin) {}

    /// An instance of the type that the document spells `spelled`.
    Receiver typed(std::string_view spelled) { return value(spelled, owners_.here(), {}); }

    Receiver receiver() {
        const auto text = facts_.str(facts_.refs.receiver[ref_]);
        const auto type = analysis::extract::held(facts_.str(facts_.refs.receiver_type[ref_])).type;
        const auto enclosing = Owners::around(owners_.here(), facts_.refs.enclosing[ref_]);
        if (own_name(text)) {
            return enclosing ? of(*enclosing, !in_static() && text != "Self" && text != "static")
                             : Receiver{};
        }
        if (text == "super" || text == "base" || text == "parent" || text == "super()") {
            return enclosing ? Receiver{owners_.bases(*enclosing), {}, !in_static()} : Receiver{};
        }
        switch (facts_.refs.receiver_via[ref_]) {
        case TypeVia::type:
            return value(type, owners_.here(), enclosing);
        case TypeVia::call_result:
            return result(owners_.function(analysis::extract::called(type).name, owners_.here()));
        case TypeVia::member_path:
            return along(type);
        case TypeVia::none:
            break;
        }
        if (text.empty() || text == "?") {
            return {};
        }
        // A variable of the type its declaration spells, else a type or a module.
        std::vector<std::uint32_t> rows;
        for (std::uint32_t b = 0; b < facts_.bindings.size(); ++b) {
            if (facts_.str(facts_.bindings.name[b]) == text) {
                rows.push_back(b);
            }
        }
        const auto seen = facts_.binding_at(rows, facts_.refs.enclosing[ref_], at_);
        if (seen.row) {
            return value(facts_.str(facts_.bindings.type[*seen.row]), owners_.here(), enclosing);
        }
        if (seen.visible || variable(text)) {
            return {}; // of a type nothing says
        }
        if (auto exported = owners_.exported(text, owners_.here()); !exported.empty()) {
            return {{}, std::move(exported), false};
        }
        auto named = owners_.named(text, owners_.here());
        return named ? of(std::move(*named), false) : Receiver{};
    }

    /// What a call of `function` returns, a read of a field gives; `on`: the object it is of.
    Receiver result(const std::optional<Declared>& function,
                    const std::optional<Declared>& on = {}) {
        if (!function || ++results_ > kMostResults) {
            return {};
        }
        const auto& there = *function->in.facts;
        const auto type = analysis::extract::held(there.str(there.defs.type[function->def])).type;
        return value(type, function->in, on ? on : Owners::around(function->in, function->def));
    }

    /// The member of `on` or of a base of it that a path step names; none when a type
    /// has two of the name.
    std::optional<Declared> member(const Receiver& on, std::string_view name) {
        std::vector<Declared> level = on.types;
        for (int depth = 0; depth < 32 && !level.empty(); ++depth) {
            std::vector<Declared> found;
            std::vector<Declared> next;
            for (const auto& type : level) {
                std::ranges::copy_if(owners_.members(type), std::back_inserter(found),
                                     [&](const Declared& m) { return m.name() == name; });
                std::ranges::move(owners_.bases(type), std::back_inserter(next));
            }
            if (!found.empty()) {
                return found.size() == 1 ? std::optional(std::move(found.front())) : std::nullopt;
            }
            level = std::move(next);
        }
        return std::nullopt;
    }

    Owners& owners() { return owners_; }

    const FileFacts& facts() const { return facts_; }

    std::uint32_t enclosing() const { return facts_.refs.enclosing[ref_]; }

private:
    static bool own_name(std::string_view text) {
        return text == "self" || text == "this" || text == "$this" || text == "@" ||
               text == "Self" || text == "static";
    }

    static Receiver of(Declared type, bool instance) { return {{std::move(type)}, {}, instance}; }

    bool in_static() const {
        const auto def = facts_.refs.enclosing[ref_];
        return def != kNone && (facts_.defs.modifiers[def] & modifier::static_) != 0;
    }

    /// Whether `name` is a local there, of whatever type.
    bool variable(std::string_view name) const {
        const auto* names = owners_.here().view->names({});
        const auto* local = names == nullptr ? nullptr : names->index().definition(name, at_);
        return local != nullptr && !names->index().scopes()[local->scope].file_scope;
    }

    /// An instance of the type that `spelled` names in `from`: `Store`, `*Store`,
    /// `Store<T>`, `Store?`; `itself`, or what `self me()` gives of it.
    Receiver value(std::string_view spelled, const Source& from,
                   const std::optional<Declared>& itself) {
        if (const auto end = std::min(spelled.find(' '), spelled.size());
            spelled.substr(0, end) == analysis::extract::kSelfType) {
            return itself ? along(spelled.substr(end), of(*itself, true)) : Receiver{};
        }
        spelled = analysis::extract::untagged(spelled);
        constexpr std::string_view kMarks = "&*?! ";
        while (!spelled.empty() && kMarks.find(spelled.front()) != std::string_view::npos) {
            spelled.remove_prefix(1);
        }
        spelled = spelled.substr(0, spelled.find_first_of("<[({&*?! |"));
        auto named = spelled.empty() || spelled == analysis::extract::kUndecided
                         ? std::nullopt
                         : owners_.named(spelled, from);
        return named ? of(std::move(*named), true) : Receiver{};
    }

    /// TypeVia::member_path: `Repo find()`, `Repo . build()`; C++: `s * .m()`. Or its steps
    /// alone, from `at`.
    Receiver along(std::string_view path, std::optional<Receiver> at = {}) {
        path.remove_prefix(at && !path.empty() ? 1 : 0); // the space before them
        while (!path.empty()) {
            const auto space = path.find(' ');
            std::string_view step = path.substr(0, space);
            path = space == std::string_view::npos ? std::string_view{} : path.substr(space + 1);
            if (step.starts_with('@') && step.size() > 1) {
                continue; // where C++ looks the base up: here, or near enough
            }
            if (!at) {
                at = base(step);
            } else if (step == analysis::extract::kClassItself) {
                at->instance = false;
            } else if (step != "*" && step != "&") {
                if (step.size() > 1 && step.starts_with('.')) {
                    step.remove_prefix(1);
                }
                const bool instance = step.ends_with("()~.");
                const auto name = step.substr(0, step.find_first_of("(;~"));
                const auto found = member(*at, name);
                // `new()~.`: an instance of the class, unless it has its own `new`.
                at = found ? result(found, at->types.front()) : instance ? of(*at) : Receiver{};
            }
            if (at->types.size() != 1) {
                return {};
            }
        }
        return at.value_or(Receiver{});
    }

    static Receiver of(const Receiver& type) { return {type.types, {}, true}; }

    Receiver base(std::string_view step) {
        const auto enclosing = Owners::around(owners_.here(), facts_.refs.enclosing[ref_]);
        if (step == "this") {
            return enclosing ? of(*enclosing, true) : Receiver{};
        }
        if (step.ends_with("{}")) {
            return value(step.substr(0, step.size() - 2), owners_.here(), enclosing);
        }
        if (step.ends_with("()")) {
            return result(owners_.function(analysis::extract::called(step).name, owners_.here()));
        }
        std::vector<std::uint32_t> rows;
        for (std::uint32_t b = 0; b < facts_.bindings.size(); ++b) {
            if (facts_.str(facts_.bindings.name[b]) == step) {
                rows.push_back(b);
            }
        }
        const auto seen = facts_.binding_at(rows, facts_.refs.enclosing[ref_], at_);
        if (seen.row) {
            return value(facts_.str(facts_.bindings.type[*seen.row]), owners_.here(), enclosing);
        }
        return seen.visible ? Receiver{} : value(step, owners_.here(), enclosing);
    }

    Owners owners_;
    const FileFacts& facts_;
    std::uint32_t ref_;
    std::uint32_t at_;
    /// Types lead to others, and round: `a() { return this.b(); }`, whose `b` gives `this.a()`.
    static constexpr int kMostResults = 32;
    int results_ = 0;
};

std::string_view directory(std::string_view path) {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

/// Belongs to the type itself, not to an instance of it.
bool of_the_type(const Declared& member) {
    return (member.in.facts->defs.modifiers[member.def] & modifier::static_) != 0 ||
           member.kind() == DefKind::constant || member.kind() == DefKind::enum_member ||
           Owners::type_kind(member.kind());
}

/// What makes an instance, which nothing calls on one: `constructor` in a script, Ruby's
/// `initialize`, and in Java, C# and C++ the method with the name of its type.
bool makes_instances(const Declared& type, const Declared& member) {
    if (member.kind() != DefKind::method) {
        return false;
    }
    const auto name = member.name();
    const std::string_view language = member.in.facts->language;
    return name == "constructor" || (name == "initialize" && language == "ruby") ||
           (name == type.name() &&
            (language == "java" || language == "csharp" || language == "cpp"));
}

/// The fields that `type`'s methods give its instances and no definition of `declared`
/// declares: `self.repo = repo`.
std::vector<std::string_view> assigned(const Declared& type,
                                       const std::vector<Declared>& declared) {
    std::vector<std::string_view> out;
    const FileFacts& facts = *type.in.facts;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto name = facts.str(facts.refs.name[r]);
        const auto on = facts.str(facts.refs.receiver[r]);
        if (facts.refs.context[r] != analysis::extract::RefContext::write ||
            (on != "self" && on != "this" && on != analysis::extract::kOwnAttribute) ||
            std::ranges::find(declared, name, &Declared::name) != declared.end()) {
            continue;
        }
        const auto around = Owners::around(type.in, facts.refs.enclosing[r]);
        if (around && around->def == type.def) {
            out.push_back(name);
        }
    }
    return out;
}

/// Whether the plugin's keywords say `static`, so that a member without it is an instance's.
bool marks_static(const DocView& view) {
    return std::ranges::any_of(view.language()->rules().keywords, [](const auto& k) {
        return (k.modifiers & modifier::static_) != 0;
    });
}

/// `def`'s signature on one line, from its file's text; empty when the text is not the
/// one the facts were read from.
std::string signature(Places& places, const Context& ctx, const Declared& def) {
    std::optional<Places::Text> text;
    if (def.in.view) {
        text = places.doc(def.in.view);
    } else if (!def.in.file) {
        return {};
    } else {
        const auto& record = ctx.snap->files()[*def.in.file];
        text = places.file(*ctx.folder, record->path);
        if (!text || core::hash128(text->locator->text()) != record->content) {
            return {};
        }
    }
    const auto range = def.in.facts->defs.range[def.def].bytes;
    return signature_of(
        {*text, def.in.facts->defs.name_range[def.def].bytes, range, def.in.facts, def.def});
}

} // namespace

std::vector<Member> members_at(Service& service, const ViewPtr& view, std::uint32_t begin,
                               std::uint32_t end, const std::stop_token& stop) {
    std::vector<Member> out;
    const auto there = probe(*view, begin, end, stop);
    if (!there) {
        return out;
    }
    Reader reader(service, *there, stop);
    const Receiver receiver = reader.receiver();
    const Context ctx = context_of(service, *there->view, stop);
    Places places(service);
    const auto inside = Owners::around(reader.owners().here(), reader.enclosing());
    std::set<std::string, std::less<>> taken{std::string(kProbe)};
    const auto offer = [&](const Declared& m, std::string_view owner, std::uint32_t distance) {
        const auto name = m.name();
        if (name.empty() || name.starts_with('@') || !taken.emplace(name).second) {
            return; // the nearest of a name is the one meant
        }
        std::string detail = signature(places, ctx, m);
        if (!owner.empty()) {
            detail += (detail.empty() ? "(" : " (") + std::string(owner) + ")";
        }
        out.push_back({std::string(name), m.kind(), std::move(detail), distance});
    };
    for (const auto& m : receiver.exported) {
        const auto visibility = m.in.facts->defs.visibility[m.def];
        if (visibility != Visibility::private_) {
            offer(m, {}, 0);
        }
    }
    const auto& rules = view->language()->rules();
    const bool statics = marks_static(*view);
    const bool ruby = view->language()->id() == "ruby";
    // Go: a lower-case name is its package's.
    const auto package_private = [&](const Declared& m) {
        return rules.name_visibility == analysis::extract::NameVisibility::capitalized_is_public &&
               m.in.file &&
               directory(ctx.snap->files()[*m.in.file]->path) == directory(ctx.relative);
    };
    std::set<std::pair<const FileFacts*, std::uint32_t>> walked;
    std::vector<Declared> level = receiver.types;
    // A class sees what it and its bases declare; any other place what is public.
    bool in_family = false;
    for (std::uint32_t distance = 0; !level.empty(); ++distance) {
        std::vector<Declared> next;
        for (const auto& type : level) {
            if (!walked.emplace(type.in.facts, type.def).second) {
                continue; // a base twice, or a cycle
            }
            const bool here =
                inside && inside->in.facts == type.in.facts && inside->def == type.def;
            in_family = in_family || here;
            const bool module = type.kind() == DefKind::module;
            const auto declared = reader.owners().members(type);
            for (const auto& m : declared) {
                const auto visibility = m.in.facts->defs.visibility[m.def];
                // Ruby: a subclass calls what is private in its class, as `self`.
                const bool of_family = visibility == Visibility::protected_ ||
                                       (visibility == Visibility::private_ && ruby);
                const bool visible = of_family ? in_family
                                     : visibility == Visibility::private_
                                         ? here || package_private(m)
                                         : true;
                const bool reached = module || receiver.instance != of_the_type(m) ||
                                     (!receiver.instance && !statics);
                if (visible && reached && !makes_instances(type, m)) {
                    offer(m, type.name(), distance);
                }
            }
            for (const auto name : assigned(type, declared)) {
                const bool own = rules.name_visibility ==
                                     analysis::extract::NameVisibility::underscore_is_private &&
                                 name.starts_with('_');
                if (receiver.instance && (here || !own) && taken.emplace(name).second) {
                    out.push_back({std::string(name), DefKind::field,
                                   "(" + std::string(type.name()) + ")", distance});
                }
            }
            std::ranges::move(reader.owners().bases(type), std::back_inserter(next));
        }
        level = std::move(next);
    }
    // `_own` and `__init__` behind what is meant for others.
    std::ranges::sort(out, {}, [](const Member& m) {
        return std::tuple(m.distance, m.name.starts_with('_'), std::string_view(m.name));
    });
    return out;
}

std::optional<Symbol> field_meant(Service& service, const ViewPtr& view,
                                  const analysis::parse::FieldPath& field,
                                  const std::stop_token& stop) {
    const bool value = field.from == analysis::parse::FieldPath::From::value;
    // `const { path } = route` reads `route.path`.
    const auto there =
        value ? probe(*view, field.end, field.end, stop, ".") : std::optional(Probe{view, kNone});
    if (!there) {
        return std::nullopt;
    }
    Reader reader(service, *there, stop);
    Receiver on = value ? reader.receiver()
                        : reader.typed(view->text().substr(field.begin, field.end - field.begin));
    std::optional<Declared> found;
    for (const auto name : field.names) {
        if (found) {
            on = reader.result(found);
        }
        const auto exported = std::ranges::find(on.exported, name, &Declared::name);
        found = exported != on.exported.end() ? std::optional(*exported) : reader.member(on, name);
        if (!found) {
            return std::nullopt;
        }
    }
    if (!found) {
        return std::nullopt; // a path of no names
    }
    const Context& ctx = reader.owners().context();
    const Source& in = found->in;
    Symbol symbol{
        ctx.folder, nullptr, kNoRow, in.view, found->def, true, std::string(found->name())};
    if (in.facts == &reader.facts()) {
        symbol.view = view; // not the copy that was asked
        symbol.def = def_like(*in.facts, found->def, view->facts(stop));
        return symbol.def == kNone ? std::nullopt : std::optional(std::move(symbol));
    }
    if (in.view) {
        return symbol;
    }
    const Row row =
        ctx.snap && in.file ? indexed_row(*ctx.snap, *in.file, *in.facts, found->def) : kNoRow;
    return row == kNoRow
               ? std::nullopt
               : std::optional(symbol_for_row(service, ctx.folder, ctx.snap, row, true, stop));
}

} // namespace ulsp::lsp::detail
