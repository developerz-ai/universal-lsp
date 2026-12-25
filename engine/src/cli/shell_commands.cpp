#include "cli/shell_commands.hpp"

#include "engine/core/error.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/rpc/json.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::cli {
namespace {

struct Verb {
    std::string_view tool;
    std::string_view verb;
    /// The one argument, which the verb takes as its operands; empty for none.
    std::string_view operands;
};

constexpr std::array verbs{Verb{"explore", "explore", "query"}, Verb{"impact", "impact", "handles"},
                           Verb{"search", "search", "query"},   Verb{"settle", "sync", ""},
                           Verb{"status", "status", ""},        Verb{"symbol", "symbol", "handle"}};

} // namespace

std::string shell_command(const render::Call& call, const std::optional<std::string>& root) {
    const auto verb = std::ranges::find(verbs, call.tool, &Verb::tool);
    if (verb == verbs.end()) {
        throw core::InvariantError("cli::shell_command",
                                   "no verb for the call " + render::to_string(call),
                                   "add the tool to `verbs` in cli/shell_commands.cpp");
    }
    std::string out = "ulsp " + std::string(verb->verb);
    if (root) {
        out += " --root=" + core::shell_word(*root);
    }
    std::string operands;
    for (const auto& [name, json] : call.arguments) {
        if (name != verb->operands) {
            throw core::InvariantError("cli::shell_command",
                                       "`" + std::string(verb->verb) + "` cannot say \"" + name +
                                           "\" of " + render::to_string(call),
                                       "offer a call the verb has the arguments of");
        }
        const auto doc = rpc::JsonDoc::parse(json);
        if (doc.root().is_array()) {
            for (const auto& each : doc.root().elements()) {
                operands += " " + core::shell_word(each.as_string());
            }
        } else {
            operands += " " + core::shell_word(doc.root().as_string());
        }
    }
    return operands.empty() ? out : out + " --" + operands;
}

} // namespace ulsp::cli
