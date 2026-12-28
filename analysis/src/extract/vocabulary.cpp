#include "analysis/extract/vocabulary.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

constexpr std::array kRefContexts{
    std::pair{RefContext::call, std::string_view{"call"}},
    std::pair{RefContext::read, std::string_view{"read"}},
    std::pair{RefContext::write, std::string_view{"write"}},
    std::pair{RefContext::type, std::string_view{"type"}},
    std::pair{RefContext::import, std::string_view{"import"}},
    std::pair{RefContext::inherit, std::string_view{"inherit"}},
    std::pair{RefContext::instantiate, std::string_view{"instantiate"}},
    std::pair{RefContext::decorate, std::string_view{"decorate"}},
    std::pair{RefContext::constant, std::string_view{"constant"}},
    std::pair{RefContext::macro, std::string_view{"macro"}},
    std::pair{RefContext::association, std::string_view{"association"}},
};

constexpr std::array kModifiers{
    std::pair{modifier::static_, std::string_view{"static"}},
    std::pair{modifier::async_, std::string_view{"async"}},
    std::pair{modifier::abstract_, std::string_view{"abstract"}},
    std::pair{modifier::const_, std::string_view{"const"}},
    std::pair{modifier::exported, std::string_view{"export"}},
    std::pair{modifier::override_, std::string_view{"override"}},
    std::pair{modifier::virtual_, std::string_view{"virtual"}},
    std::pair{modifier::final_, std::string_view{"final"}},
    std::pair{modifier::readonly_, std::string_view{"readonly"}},
    std::pair{modifier::partial, std::string_view{"partial"}},
    std::pair{modifier::getter, std::string_view{"getter"}},
    std::pair{modifier::conditional, std::string_view{"cfg"}},
    std::pair{modifier::relocated, std::string_view{"path"}},
    std::pair{modifier::receiver, std::string_view{"receiver"}},
    std::pair{modifier::inert, std::string_view{"inert"}},
    std::pair{modifier::handed, std::string_view{"handed"}},
    std::pair{modifier::typedef_, std::string_view{"typedef"}},
    std::pair{modifier::given, std::string_view{"given"}},
    std::pair{modifier::rebinds, std::string_view{"rebinds"}},
    std::pair{modifier::mixin, std::string_view{"mixin"}},
    std::pair{modifier::implicit, std::string_view{"implicit"}},
    std::pair{modifier::narrowed, std::string_view{"narrowed"}},
};
/// Each bit once and none left out: two branches that both add "the next one" meet here.
static_assert(kModifiers.size() == modifier::last + 1U);
static_assert([] {
    for (std::size_t bit = 0; bit < kModifiers.size(); ++bit) {
        if (kModifiers[bit].first != Modifiers{1} << bit) {
            return false;
        }
    }
    return true;
}());

} // namespace

std::string_view to_string(DefKind kind) noexcept {
    return plugin::definition_kind_names.at(static_cast<std::size_t>(kind));
}

int def_kind_rank(DefKind kind) noexcept {
    switch (kind) {
    case DefKind::enum_member: // Python's `RED = 1` in an enum is spelled as a constant is
        return 2;
    case DefKind::struct_:
    case DefKind::interface:
    case DefKind::enum_:
    case DefKind::constant:
    case DefKind::method:
        return 1;
    case DefKind::module:
    case DefKind::class_:
    case DefKind::type:
    case DefKind::function:
    case DefKind::variable:
    case DefKind::field:
    case DefKind::macro:
    case DefKind::section:
    case DefKind::route:
        return 0;
    }
    return 0;
}

std::string_view to_string(RefContext context) noexcept {
    for (const auto& [c, name] : kRefContexts) {
        if (c == context) {
            return name;
        }
    }
    return "?";
}

std::string_view to_string(Visibility visibility) noexcept {
    switch (visibility) {
    case Visibility::public_:
        return "public";
    case Visibility::protected_:
        return "protected";
    case Visibility::private_:
        return "private";
    case Visibility::internal:
        return "internal";
    case Visibility::package:
        return "package";
    case Visibility::file:
        return "file";
    case Visibility::global:
        return "global";
    case Visibility::unspecified:
        break;
    }
    return "-";
}

std::string_view to_string(TestKind kind) noexcept {
    switch (kind) {
    case TestKind::test:
        return "test";
    case TestKind::suite:
        return "suite";
    case TestKind::named:
        return "named";
    case TestKind::provider:
        return "provider";
    case TestKind::everywhere:
        return "everywhere";
    case TestKind::titled:
        return "titled";
    }
    return "";
}

std::string_view modifier_name(Modifiers bit) noexcept {
    for (const auto& [b, name] : kModifiers) {
        if (b == bit) {
            return name;
        }
    }
    return {};
}

std::optional<DefKind> def_kind_named(std::string_view name) noexcept {
    const auto& names = plugin::definition_kind_names;
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? std::nullopt
                             : std::optional(static_cast<DefKind>(it - names.begin()));
}

std::optional<DefKind> def_kind_from_capture(std::string_view suffix) noexcept {
    if (suffix == "module.section") {
        return DefKind::module;
    }
    for (const std::string_view label : {".member", ".until"}) {
        if (suffix.ends_with(label)) {
            suffix.remove_suffix(label.size());
            break;
        }
    }
    if (suffix == "section.title") {
        return DefKind::section;
    }
    if (suffix == "method.setter" || suffix == "method.static" || suffix == "method.delegated") {
        return DefKind::method;
    }
    return def_kind_named(suffix);
}

std::optional<RefContext> ref_context_from_capture(std::string_view suffix) noexcept {
    if (suffix == "class") {
        return RefContext::type;
    }
    if (suffix == "implementation" || suffix == "inherit.unnamed" || suffix == "inherit.guarded" ||
        suffix == "inherit.singleton" || suffix == "inherit.singleton.guarded") {
        return RefContext::inherit;
    }
    if (suffix == "send" || suffix == "provided") {
        return RefContext::call;
    }
    if (suffix == "parameter_read") {
        return RefContext::read;
    }
    if (suffix == "write.also" || suffix == "write.key") {
        return RefContext::write;
    }
    if (suffix == "association.many") {
        return RefContext::association;
    }
    if (suffix == "read.key") {
        return RefContext::read;
    }
    for (const auto& [c, name] : kRefContexts) {
        if (name == suffix) {
            return c;
        }
    }
    return std::nullopt;
}

int ref_context_rank(RefContext context) noexcept {
    switch (context) {
    case RefContext::import:
    case RefContext::inherit:
    case RefContext::instantiate:
    case RefContext::decorate:
    case RefContext::association:
        return 4;
    case RefContext::write: // an assignment's target is written, not called
    case RefContext::macro:
        return 3;
    case RefContext::call:
        return 2;
    case RefContext::type:
    case RefContext::constant:
        return 1;
    case RefContext::read:
        break;
    }
    return 0;
}

} // namespace ulsp::analysis::extract
