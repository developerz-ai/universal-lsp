// Runs one command's handler the way `cli::run` does: the parsed line in, its answer,
// what it wrote meanwhile and its `--json` data out.
#ifndef ULSP_TESTS_ENGINE_CLI_COMMAND_OUTPUT_HPP
#define ULSP_TESTS_ENGINE_CLI_COMMAND_OUTPUT_HPP

#include "engine/cli/answer.hpp"
#include "next_commands.hpp"

#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {

struct Ran {
    cli::Exit exit = cli::Exit::ok;
    std::string summary;
    std::string text;
    std::string progress;
    /// The envelope's `data`.
    std::string data;
};

/// `handler(Output&)` answers.
template <class F>
Ran run_handler(F&& handler) {
    std::ostringstream progress;
    rpc::MutDoc doc;
    cli::Output out{progress, doc, doc.object()};
    const cli::Answer answer = handler(out);
    for (const auto& next : answer.next) {
        expect_runnable(next);
    }
    return {answer.exit, answer.summary, answer.text, progress.str(), doc.write(out.data)};
}

inline cli::Parsed parse_line(const std::vector<std::string_view>& args) {
    return cli::parse(args);
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_CLI_COMMAND_OUTPUT_HPP
