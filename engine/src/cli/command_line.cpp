#include "cli/command_line.hpp"

#include "engine/core/shell_word.hpp"
#include "engine/rpc/json.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::cli {
namespace {

/// The arguments of a tool that its command takes as operands.
bool is_operand(std::string_view argument) {
    constexpr std::array<std::string_view, 8> operands{"query", "handle", "handles", "from",
                                                       "to",    "focus",  "pattern", "paths"};
    return std::ranges::find(operands, argument) != operands.end();
}

/// `allow_heuristic` is `--allow-heuristic`.
std::string flag_of(std::string_view argument) {
    std::string flag = "--" + std::string(argument == "budget_chars" ? "budget" : argument);
    std::ranges::replace(flag, '_', '-');
    return flag;
}

/// The words of a JSON string, list of strings or number.
std::vector<std::string> words_of(const std::string& json) {
    const auto doc = rpc::JsonDoc::parse(json);
    const auto value = doc.root();
    std::vector<std::string> out;
    if (value.is_array()) {
        for (const auto& each : value.elements()) {
            out.emplace_back(each.as_string());
        }
    } else {
        out.emplace_back(value.is_string() ? value.as_string() : std::string_view(json));
    }
    return out;
}

} // namespace

std::string command_line(const Command& command, const Flags& flags,
                         const std::vector<std::string>& operands) {
    std::string out = "ulsp " + command.name();
    for (const auto& [flag, values] : flags) {
        if (values.empty()) {
            out += " " + flag;
        }
        for (const auto& value : values) {
            out += " " + flag + "=" + core::shell_word(value);
        }
    }
    if (std::ranges::any_of(operands, [](const auto& each) { return each.starts_with('-'); })) {
        out += " --";
    }
    for (const auto& operand : operands) {
        out += " " + core::shell_word(operand);
    }
    return out;
}

std::string asked_again(const Parsed& asked, std::size_t at, const std::string& operand) {
    auto operands = asked.positional;
    operands.at(at) = operand;
    return command_line(*asked.command, asked.flags, operands);
}

std::string as_command(const render::Call& call, const Parsed& asked) {
    const auto table = commands();
    const auto command = std::ranges::find(table, std::string_view(call.tool), &Command::tool);
    if (call.tool.empty() || command == table.end()) {
        return {};
    }
    Flags flags;
    std::vector<std::string> operands;
    for (const auto& [name, json] : call.arguments) {
        if (is_operand(name)) {
            std::ranges::move(words_of(json), std::back_inserter(operands));
            continue;
        }
        const std::string flag = flag_of(name);
        if (!command->takes(flag)) {
            return {};
        }
        if (json != "false") {
            flags[flag] = json == "true" ? std::vector<std::string>{} : words_of(json);
        }
    }
    if (const auto root = asked.value("--root"); root && command->takes("--root")) {
        flags["--root"] = {*root};
    }
    return command_line(*command, flags, operands);
}

} // namespace ulsp::cli
