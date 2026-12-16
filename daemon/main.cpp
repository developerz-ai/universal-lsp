// `universal-lsp`: the shared daemon. Wiring only — no arguments means
// `daemon run`; anything else is the `ulsp` command line (engine/daemon/entry).
#include "engine/core/stdio.hpp"
#include "engine/daemon/entry.hpp"

#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    ulsp::core::use_binary_stdio();
    ulsp::daemon::record_crashes();
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    if (args.empty()) {
        args = {"daemon", "run"};
    }
    return ulsp::daemon::run_main(args);
}
