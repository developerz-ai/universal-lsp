#include "parameter_list.hpp"

#include "analysis/extract/type_hints.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// What each of a `list` is, as one_of() reads it.
std::string element(std::string_view list) {
    const auto [name, each] = wrapped(list);
    return name == "Array" ? std::string(each) : std::string{};
}

/// The list of what `each` is.
std::string list_of(const std::string& each) {
    return each.empty() ? each : "Array<" + each + ">";
}

} // namespace

std::string one_of(std::span<const std::string> said) {
    constexpr std::size_t kMost = 8;
    std::vector<std::string_view> each;
    const auto add = [&](std::string_view type) {
        if (std::ranges::find(each, type) == each.end()) {
            each.push_back(type);
        }
    };
    for (const std::string_view type : said) {
        if (type.empty()) {
            return {};
        }
        const auto [name, parts] = wrapped(type);
        if (name != kOneOf) {
            add(type);
            continue;
        }
        for (auto rest = parts; !rest.empty();) {
            const auto end = first_step(rest);
            add(rest.substr(0, end));
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
    }
    if (each.size() > 1) { // which of several is written in place, nobody asks
        for (const auto type : std::exchange(each, {})) {
            add(type.starts_with(kInPlace) ? kNoFunction : type);
        }
    }
    if (each.size() < 2 || each.size() > kMost) {
        return each.size() == 1 ? std::string(each.front()) : std::string{};
    }
    std::string out(kOneOf);
    for (const auto type : each) {
        out += out.size() == kOneOf.size() ? '<' : ',';
        out += type;
    }
    return out + '>';
}

void ParameterList::add(std::string said, bool any) {
    if (more) { // `[...Handler[], Auth]`: from there on each may be either
        rest = list_of(one_of(std::array{element(rest), any ? element(said) : said}));
        return;
    }
    (any ? rest : places.emplace_back()) = std::move(said);
    more = any;
}

std::optional<std::string> ParameterList::place(std::size_t at) const {
    if (at < places.size()) {
        return places[at];
    }
    return more ? std::optional(element(rest)) : std::nullopt;
}

std::string ParameterList::text() const {
    std::string out;
    bool said = false;
    for (std::size_t i = 0; i < places.size(); ++i) {
        out += i == 0 ? "" : ",";
        if (places[i] != kNoFunction) {
            out += places[i];
            said = said || !places[i].empty();
        }
    }
    if (more) {
        const bool told = !rest.empty() && rest != kNoFunction;
        out += places.empty() ? "" : ",";
        out += kRestOf;
        out += told ? rest : std::string{};
        said = said || told;
    }
    return said ? out : std::string{};
}

ParameterList merged(const std::vector<ParameterList>& all) {
    ParameterList out;
    std::size_t longest = 0;
    for (const auto& each : all) {
        longest = std::max(longest, each.places.size());
        out.more = out.more || each.more;
    }
    for (std::size_t at = 0; at < longest + (out.more ? 1U : 0U); ++at) {
        std::vector<std::string> said;
        for (const auto& each : all) {
            if (auto place = each.place(at)) {
                said.push_back(*std::move(place));
            }
        }
        out.places.push_back(one_of(said));
    }
    if (out.more) {
        const auto rest = std::move(out.places.back());
        out.places.pop_back();
        while (!out.places.empty() && out.places.back() == rest) {
            out.places.pop_back();
        }
        out.rest = list_of(rest);
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
