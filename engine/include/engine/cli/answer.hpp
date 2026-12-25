// What a command answers and how it is printed: text for people, or the one
// `--json` envelope {status, summary, data, next} (docs/engine/cli-json.md).
#ifndef ULSP_ENGINE_CLI_ANSWER_HPP
#define ULSP_ENGINE_CLI_ANSWER_HPP

#include "engine/cli/command.hpp"
#include "engine/rpc/json.hpp"

#include <functional>
#include <iosfwd>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::cli {

struct Answer {
    Exit exit = Exit::ok;
    /// One line; what text mode prints when `text` is empty.
    std::string summary;
    std::string text;
    /// Print `text` exactly, even when empty (one path per line for a pipe, a
    /// command that wrote its output itself).
    bool raw = false;
    /// `text` names what the index leaves out: no note about it under the answer.
    bool lists_left_out = false;
    /// Commands worth running next, as they are: every value filled in and quoted for a
    /// shell. Advice that is no command goes into the summary.
    std::vector<std::string> next;
};

/// A command's way of saying "stop here with this exit code".
class VerbFailure final : public core::Error {
public:
    /// What the one line cannot hold: whole lines for a person, and the same as `data`.
    struct Details {
        std::string text;
        std::function<void(rpc::MutDoc&, rpc::MutVal)> fill;
    };

    /// `next`: as in Answer.
    VerbFailure(Exit exit, std::string problem, std::string fix, std::vector<std::string> next = {},
                Details details = {})
        : core::Error(core::ErrorCode::config, "ulsp", std::move(problem), std::move(fix)),
          exit_(exit), next_(std::move(next)), details_(std::move(details)) {}

    Exit exit() const noexcept { return exit_; }

    const std::vector<std::string>& next() const noexcept { return next_; }

    const Details& details() const noexcept { return details_; }

private:
    Exit exit_;
    std::vector<std::string> next_;
    Details details_;
};

/// Where a command writes while it runs, and the envelope's `data` it fills.
struct Output {
    /// stdout, or stderr under `--json`: only the envelope goes to stdout then.
    std::ostream& progress;
    rpc::MutDoc& doc;
    rpc::MutVal data;
};

/// Runs one parsed command. Throws a `core::Error`: a UsageError is exit 2, a
/// VerbFailure its own, a ConfigError 2 and any other 4.
using Handler = std::function<Answer(const Parsed&, Output&)>;

/// The commands of the libraries above this one, by verb: "serve", "update".
using Handlers = std::map<std::string, Handler, std::less<>>;

/// The envelope, on one line.
std::string envelope(rpc::MutDoc& doc, const Answer& answer, rpc::MutVal data);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_ANSWER_HPP
