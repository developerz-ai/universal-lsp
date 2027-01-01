#include "mcp/tools/bounded_lists.hpp"

#include <charconv>
#include <system_error>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

/// How many a last line `- +12 more` stands for, 1 for any other.
std::size_t stands_for(std::string_view line) {
    std::size_t count = 0;
    constexpr std::string_view before = "- +";
    if (!line.starts_with(before)) {
        return 1;
    }
    const auto digits = line.substr(before.size());
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), count);
    const auto after = digits.substr(static_cast<std::size_t>(end - digits.data()));
    return error == std::errc{} && after.starts_with(" more") ? count : 1;
}

/// `notes` with at most `most` lines of each list.
std::string with_at_most(std::string_view notes, std::size_t most) {
    std::string out;
    std::vector<std::string_view> list;
    const auto end_list = [&] {
        std::size_t left = 0;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i < most || list.size() == most + 1) { // `+1 more` takes a line as well
                out += list[i];
            } else {
                left += stands_for(list[i]);
            }
        }
        out += left == 0 ? "" : "- +" + std::to_string(left) + " more\n";
        list.clear();
    };
    while (!notes.empty()) {
        const auto line = notes.substr(0, std::min(notes.find('\n'), notes.size() - 1) + 1);
        notes.remove_prefix(line.size());
        if (line.starts_with("- ")) {
            list.push_back(line);
            continue;
        }
        end_list();
        out += line;
    }
    end_list();
    return out;
}

} // namespace

std::string within(const std::string& notes, std::size_t room) {
    std::string out = notes;
    for (std::size_t most = most_listed; out.size() > room; most /= 2) {
        out = with_at_most(notes, most);
        if (most == 0) {
            break;
        }
    }
    return out;
}

} // namespace ulsp::mcp::detail
