#include "associations.hpp"

#include "analysis/extract/association_class.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/plugin/compile_rules.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::extract {
namespace {

bool word(char c) {
    return c == '_' || std::isalnum(static_cast<unsigned char>(c)) != 0;
}

char upper(char c) {
    return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
}

/// `line_item` -> `LineItem`.
std::string camel(std::string_view snake) {
    std::string out;
    bool starts = true;
    for (const char c : snake) {
        if (c != '_') {
            out += starts ? upper(c) : c;
        }
        starts = c == '_';
    }
    return out;
}

} // namespace

std::string association_class(std::string_view member,
                              const std::vector<plugin::SingularEnding>* many) {
    std::string one(member);
    if (many != nullptr) {
        const auto ending = std::ranges::find_if(
            *many, [&](const plugin::SingularEnding& e) { return member.ends_with(e.many); });
        if (ending != many->end()) {
            one.replace(one.size() - ending->many.size(), std::string::npos, ending->one);
        }
    }
    return camel(one);
}

namespace detail {

AssociatedClass associated_class(TSNode node, std::string_view source,
                                 const std::vector<plugin::SingularEnding>* many) {
    constexpr std::string_view joint = "::";
    auto text = parse::node_text(node, source);
    const bool path = text.starts_with(joint);
    if (text.starts_with(':') && !path) {
        text.remove_prefix(1);
        if (text.empty() || !std::ranges::all_of(text, word)) {
            return {};
        }
        return {.name = association_class(text, many), .path = {}};
    }
    const auto colon = text.rfind(':'); // the last of the joint
    if (colon == std::string_view::npos) {
        return {.name = std::string(text), .path = {}};
    }
    const auto before = text.substr(0, colon + 1 - joint.size());
    return {.name = std::string(text.substr(colon + 1)),
            .path = std::string(before.empty() ? joint : before)};
}

} // namespace detail
} // namespace ulsp::analysis::extract
