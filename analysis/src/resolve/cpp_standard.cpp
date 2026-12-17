#include "cpp_standard.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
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

} // namespace

std::string standard_step(Text type, Text step) {
    const auto [name, arguments] = template_of(type);
    if (arguments.empty()) {
        return {};
    }
    std::string first(arguments.front());
    // `std::unique_ptr<S, D>` holds what `D::pointer` says, not an `S*`.
    const bool pointer = one_of(name, kPointers) && arguments.size() == 1 && !first.ends_with(']');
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

std::string standard_made(Text maker) {
    constexpr std::array<std::pair<Text, Text>, 3> makers{
        {{"std::make_unique<", "std::unique_ptr<"},
         {"std::make_shared<", "std::shared_ptr<"},
         {"std::make_optional<", "std::optional<"}}};
    for (const auto& [name, made] : makers) {
        if (maker.starts_with(name)) {
            return std::string(made) + std::string(maker.substr(name.size()));
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
