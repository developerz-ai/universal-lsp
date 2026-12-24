#include "engine/core/units.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <limits>
#include <optional>
#include <system_error>

namespace ulsp::core {
namespace {

struct Unit {
    std::string_view name;
    std::int64_t ms;
};

/// Longest first: the first exact one after the week, which is for reading only
/// ("7d", never "1w"), is the shortest text.
constexpr std::array<Unit, 6> units{{{"w", 604'800'000},
                                     {"d", 86'400'000},
                                     {"h", 3'600'000},
                                     {"m", 60'000},
                                     {"s", 1'000},
                                     {"ms", 1}}};

std::string named(std::string_view what, std::string_view text) {
    return std::string(what) + " is '" + std::string(text) + "', ";
}

/// The digits `text` starts with, and nothing else: no sign, no space.
std::optional<std::uint64_t> leading_number(std::string_view text, std::size_t& end) {
    std::uint64_t n = 0;
    const auto [at, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    end = static_cast<std::size_t>(at - text.data());
    return ec == std::errc{} ? std::optional(n) : std::nullopt;
}

} // namespace

std::chrono::milliseconds parse_duration(std::string_view text, std::string_view what,
                                         const DurationRange& range) {
    const std::string zero =
        range.zero.empty() ? std::string() : ", or 0 for " + std::string(range.zero);
    const auto fail = [&](const std::string& problem, const std::string& fix) {
        return ConfigError("a duration", named(what, text) + problem, fix + zero);
    };
    if (text == "0" && !range.zero.empty()) {
        return std::chrono::milliseconds{0};
    }
    std::size_t end = 0;
    const auto n = leading_number(text, end);
    const std::string_view unit = text.substr(end);
    if (n && unit.empty()) {
        const std::string number(text);
        throw fail("a number without a unit",
                   *n == 0 ? std::string("write a time such as 500ms, 30s or 1h")
                           : "write the unit: " + number + "ms, " + number + "s, " + number +
                                 "m, " + number + "h or " + number + "d");
    }
    const auto known = std::ranges::find(units, unit, &Unit::name);
    if (!n || known == units.end() || *n == 0) {
        throw fail("which is not a duration",
                   "write a whole number and a unit (ms, s, m, h, d, w), such as 500ms, 30s or 7d");
    }
    const auto most = static_cast<std::uint64_t>(range.max.count() / known->ms);
    if (*n > most) {
        throw fail("over the longest allowed", "use at most " + duration_text(range.max));
    }
    const std::chrono::milliseconds span{static_cast<std::int64_t>(*n) * known->ms};
    if (span < range.min) {
        throw fail("under the shortest allowed", "use at least " + duration_text(range.min));
    }
    return span;
}

std::string duration_text(std::chrono::milliseconds span) {
    if (span.count() == 0) {
        return "0";
    }
    const auto exact = std::find_if(units.begin() + 1, units.end(),
                                    [&](const Unit& u) { return span.count() % u.ms == 0; });
    return std::to_string(span.count() / exact->ms) + std::string(exact->name);
}

std::uint64_t parse_size(std::string_view text, std::string_view what) {
    const auto fail = [&](const std::string& problem) {
        return ConfigError("a size", named(what, text) + problem,
                           "write a positive size such as 512M or 2G");
    };
    std::size_t end = 0;
    const auto value = leading_number(text, end);
    if (!value) {
        throw fail(end == 0 ? "which does not start with a number" : "which overflows 64 bits");
    }
    std::string unit(text.substr(end));
    std::ranges::transform(unit, unit.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    unsigned shift = 0;
    if (!unit.empty() && (unit[0] == 'K' || unit[0] == 'M' || unit[0] == 'G')) {
        shift = unit[0] == 'K' ? 10U : unit[0] == 'M' ? 20U : 30U;
        unit.erase(0, 1);
    }
    if (!unit.empty() && unit != "B" && unit != "IB") {
        throw fail("which has an unknown unit");
    }
    if (*value == 0) {
        throw fail("which is zero");
    }
    if (*value > (std::numeric_limits<std::uint64_t>::max() >> shift)) {
        throw fail("which overflows 64 bits");
    }
    return *value << shift;
}

std::string size_text(std::uint64_t bytes) {
    constexpr std::array<const char*, 4> names{"B", "KiB", "MiB", "GiB"};
    auto value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < names.size()) {
        value /= 1024.0;
        ++unit;
    }
    std::array<char, 32> out{};
    std::snprintf(out.data(), out.size(), unit == 0 ? "%.0f %s" : "%.1f %s", value, names.at(unit));
    return out.data();
}

std::string elapsed_text(std::chrono::seconds span) {
    struct Step {
        std::int64_t seconds;
        const char* name;
    };

    constexpr std::array<Step, 4> steps{{{86'400, "d"}, {3'600, "h"}, {60, "m"}, {1, "s"}}};
    auto left = std::max<std::int64_t>(span.count(), 0);
    std::size_t at = 0;
    while (at + 1 < steps.size() && left < steps.at(at).seconds) {
        ++at;
    }
    std::string out = std::to_string(left / steps.at(at).seconds) + steps.at(at).name;
    left %= steps.at(at).seconds;
    if (at + 1 < steps.size() && left >= steps.at(at + 1).seconds) {
        out += " " + std::to_string(left / steps.at(at + 1).seconds) + steps.at(at + 1).name;
    }
    return out;
}

std::string count_text(std::uint64_t n) {
    std::string out = std::to_string(n);
    for (std::size_t at = out.size(); at > 3;) {
        at -= 3;
        out.insert(at, 1, ',');
    }
    return out;
}

} // namespace ulsp::core
