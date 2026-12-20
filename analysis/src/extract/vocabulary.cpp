#include "analysis/extract/vocabulary.hpp"

#include <array>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

constexpr std::array kDefKinds{
    std::pair{DefKind::function, std::string_view{"function"}},
    std::pair{DefKind::method, std::string_view{"method"}},
    std::pair{DefKind::class_, std::string_view{"class"}},
    std::pair{DefKind::interface, std::string_view{"interface"}},
    std::pair{DefKind::module, std::string_view{"module"}},
    std::pair{DefKind::type, std::string_view{"type"}},
    std::pair{DefKind::constant, std::string_view{"constant"}},
    std::pair{DefKind::macro, std::string_view{"macro"}},
    std::pair{DefKind::variable, std::string_view{"variable"}},
    std::pair{DefKind::field, std::string_view{"field"}},
    std::pair{DefKind::section, std::string_view{"section"}},
    std::pair{DefKind::route, std::string_view{"route"}},
};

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
    std::pair{modifier::conditional, std::string_view{"cfg"}},
    std::pair{modifier::relocated, std::string_view{"path"}},
    std::pair{modifier::receiver, std::string_view{"receiver"}},
    std::pair{modifier::beside, std::string_view{"beside"}},
    std::pair{modifier::handed, std::string_view{"handed"}},
};

} // namespace

std::string_view to_string(DefKind kind) noexcept {
    for (const auto& [k, name] : kDefKinds) {
        if (k == kind) {
            return name;
        }
    }
    return "?";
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
    return kind == TestKind::suite ? "suite" : "test";
}

std::string_view modifier_name(std::uint16_t bit) noexcept {
    for (const auto& [b, name] : kModifiers) {
        if (b == bit) {
            return name;
        }
    }
    return {};
}

std::optional<DefKind> def_kind_from_capture(std::string_view suffix) noexcept {
    if (suffix == "module.section") {
        return DefKind::module;
    }
    if (constexpr std::string_view member = ".member"; suffix.ends_with(member)) {
        suffix.remove_suffix(member.size());
    }
    if (suffix == "method.setter") {
        return DefKind::method;
    }
    for (const auto& [k, name] : kDefKinds) {
        if (name == suffix) {
            return k;
        }
    }
    return std::nullopt;
}

std::optional<RefContext> ref_context_from_capture(std::string_view suffix) noexcept {
    if (suffix == "class") {
        return RefContext::type;
    }
    if (suffix == "implementation" || suffix == "inherit.unnamed" || suffix == "inherit.guarded" ||
        suffix == "inherit.singleton" || suffix == "inherit.singleton.guarded") {
        return RefContext::inherit;
    }
    if (suffix == "send") {
        return RefContext::call;
    }
    if (suffix == "parameter_read") {
        return RefContext::read;
    }
    if (suffix == "write.also") {
        return RefContext::write;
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
        return 4;
    case RefContext::write: // an assignment's target is written, not called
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
