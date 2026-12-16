// What this thread is doing, for a crash file (docs/engine/crash-reports.md).
//
// Two thread-local pointers and nothing else: entering a scope is four stores,
// so a request or a parse can afford one. A crash handler reads them from the
// thread that crashed.
//
// Only names this repository chose may be given here — a registered method or
// tool, a language id, a thread's role — never a path, a symbol or a query: what
// is here goes into a file people attach to public issues.
#ifndef ULSP_ENGINE_CRASH_ACTIVITY_HPP
#define ULSP_ENGINE_CRASH_ACTIVITY_HPP

#include <string_view>
#include <utility>

namespace ulsp::crash {

struct Activity {
    /// A registered LSP method or MCP method / tool: "textDocument/hover", "explore".
    std::string_view request;
    /// The id of the language whose file is being parsed or extracted.
    std::string_view language;
    /// The thread's role; "main" unless a ThreadScope named it.
    std::string_view thread = "main";
};

inline constinit thread_local Activity activity;

/// Sets one field of this thread's activity for a scope. `name` outlives it.
class Doing {
public:
    Doing(std::string_view Activity::*field, std::string_view name) noexcept
        : field_(field), before_(std::exchange(activity.*field, name)) {}

    ~Doing() { activity.*field_ = before_; }

    Doing(const Doing&) = delete;
    Doing& operator=(const Doing&) = delete;
    Doing(Doing&&) = delete;
    Doing& operator=(Doing&&) = delete;

private:
    std::string_view Activity::*field_;
    std::string_view before_;
};

} // namespace ulsp::crash

#endif // ULSP_ENGINE_CRASH_ACTIVITY_HPP
