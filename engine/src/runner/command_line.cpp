#include "engine/runner/command_line.hpp"

#include <optional>
#include <string>

namespace ulsp::runner {
namespace {

core::ConfigError bad_usage(const std::string& problem) {
    return core::ConfigError("ulsp command line", problem, "run `ulsp --help` for usage");
}

core::Result<Command> parse_serve(std::span<const std::string_view> args) {
    Command command{Command::Kind::serve, rpc::Protocol::lsp, false};
    std::optional<rpc::Protocol> protocol;
    for (const std::string_view arg : args) {
        std::optional<rpc::Protocol> chosen;
        if (arg == "--lsp") {
            chosen = rpc::Protocol::lsp;
        } else if (arg == "--mcp") {
            chosen = rpc::Protocol::mcp;
        } else if (arg == "--no-daemon") {
            command.no_daemon = true;
            continue;
        } else {
            return core::fail(bad_usage("unknown serve option '" + std::string(arg) + "'"));
        }
        if (protocol && *protocol != *chosen) {
            return core::fail(bad_usage("serve takes one of --lsp or --mcp, not both"));
        }
        protocol = chosen;
    }
    if (!protocol) {
        return core::fail(bad_usage("serve needs --lsp or --mcp"));
    }
    command.protocol = *protocol;
    return command;
}

} // namespace

core::Result<Command> parse_command_line(std::span<const std::string_view> args) {
    if (args.empty()) {
        return core::fail(bad_usage("no command given"));
    }
    const std::string_view first = args.front();
    if (first == "--version" || first == "-V") {
        if (args.size() > 1) {
            return core::fail(bad_usage("--version takes no arguments"));
        }
        return Command{Command::Kind::version};
    }
    if (first == "--help" || first == "-h" || first == "help") {
        return Command{Command::Kind::help};
    }
    if (first == "serve") {
        return parse_serve(args.subspan(1));
    }
    return core::fail(bad_usage("unknown command '" + std::string(first) + "'"));
}

std::string_view usage() noexcept {
    return "usage: ulsp <command>\n"
           "\n"
           "  ulsp --version                 print the version (X.Y.Z)\n"
           "  ulsp serve --lsp               LSP over stdio, through the shared daemon\n"
           "  ulsp serve --mcp               MCP over stdio, through the shared daemon\n"
           "  ulsp serve --mcp --no-daemon   in this process (runner mode)\n"
           "  ulsp install --client <name>   register the MCP server with an agent/editor\n"
           "  ulsp uninstall --client <name> take it out again, byte for byte\n"
           "  ulsp update [--check]          verified update from GitHub releases\n"
           "  ulsp plugin install|update|remove|list|check\n"
           "                                 community plugins pinned in ulsp.lock\n"
           "\n"
           "--no-daemon is runner mode: exits on stdin EOF or parent death, leaves only the "
           "cache.\n";
}

} // namespace ulsp::runner
