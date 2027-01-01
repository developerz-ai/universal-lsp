#include "lsp/members.hpp"

#include "analysis/extract/type_hints.hpp"
#include "engine/core/hash.hpp"
#include "lsp/features.hpp"
#include "lsp/owners.hpp"
#include "lsp/receivers.hpp"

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
            (on != analysis::extract::kOwnAttribute &&
             ((on != "self" && on != "this") || !own_word(on, facts.language))) ||
            std::ranges::find(declared, name, &Declared::name) != declared.end()) {
            continue;
        }
        const auto around = Owners::around(type.in, facts.refs.enclosing[r]);
        if (around && around->def == type.def &&
            !own_word_declared(facts, on, facts.refs.enclosing[r],
                               facts.refs.range[r].bytes.begin)) {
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

/// `found` as an answer has it. `view`: the document that was asked about, where the reader has a
/// copy of it.
std::optional<Symbol> symbol_of(const ViewPtr& view, Reader& reader, const Declared& found,
                                const std::stop_token& stop) {
    Symbol out = reader.owners().symbol(found);
    if (out.row == kNoRow && found.in.facts == &reader.facts()) {
        out.view = view; // not the copy that was asked
        out.def = def_like(*found.in.facts, found.def, view->facts(stop));
    }
    return out.row == kNoRow && (out.view == nullptr || out.def == kNone)
               ? std::nullopt
               : std::optional(std::move(out));
}

} // namespace

std::vector<Member> members_at(Service& service, const ViewPtr& view, std::uint32_t begin,
                               std::uint32_t end, const std::stop_token& stop) {
    std::vector<Member> out;
    const auto there = probe(*view, begin, end, stop);
    if (!there) {
        return out;
    }
    const Context ctx = context_of(service, *there->view, stop);
    Reader reader(service, there->view, there->ref, ctx, stop);
    const Receiver receiver = reader.receiver();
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
    Reader reader(service, there->view, there->ref, context_of(service, *there->view, stop), stop);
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
    return symbol_of(view, reader, *found, stop);
}

std::optional<TypedMember> member_meant(Asked& ask, const Cursor& cursor) {
    if (cursor.kind != Cursor::Kind::reference || ask.view->language() == nullptr) {
        return std::nullopt;
    }
    const bool bare = ask.facts.refs.receiver[cursor.index].length == 0;
    Reader reader(ask.service, ask.view, cursor.index, ask.ctx, ask.stop);
    Receiver on;
    if (!bare) {
        on = reader.receiver();
    } else if (ask.view->language()->rules().receivers.implicit_self) {
        if (auto around = Owners::around(reader.owners().here(), reader.enclosing())) {
            on.types.push_back(std::move(*around));
            on.instance = asked_of_instance(ask, cursor).value_or(true);
        }
    }
    const auto exported = std::ranges::find(on.exported, cursor.name, &Declared::name);
    const auto found =
        exported != on.exported.end()
            ? std::optional(*exported)
            : reader.member(on, cursor.name, means_a_method(ask.facts, cursor.index));
    auto symbol = found ? symbol_of(ask.view, reader, *found, ask.stop) : std::nullopt;
    if (!symbol) {
        return std::nullopt;
    }
    const bool fresh = std::ranges::any_of(
        on.types, [&](const Declared& type) { return reader.owners().symbol(type).row == kNoRow; });
    return TypedMember{std::move(*symbol), fresh};
}

} // namespace ulsp::lsp::detail
