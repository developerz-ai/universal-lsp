// The `ulsp` binary. Wiring only: the command line and `serve` live in
// engine/daemon/entry, `update` in engine/update (the one module allowed the network,
// ADR 0016), `install`, `uninstall` and `plugin` in engine/install.
#include "allocator.hpp"
#include "engine/core/stdio.hpp"
#include "engine/daemon/entry.hpp"
#include "engine/install/command.hpp"
#include "engine/install/plugin_command.hpp"
#include "engine/update/command.hpp"

#include <span>
#include <string_view>
#include <utility>
#include <vector>

int main(int argc, char** argv) {
    ulsp::core::use_binary_stdio();
#if defined(ULSP_MIMALLOC)
    ulsp::cli::set_up_allocator();
#endif
    ulsp::daemon::record_crashes();
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    const std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    ulsp::cli::Outside outside;
    outside.clients = [] { return ulsp::install::client_setups(); };
    outside.handlers.emplace("install", ulsp::install::run_install);
    outside.handlers.emplace("uninstall", ulsp::install::run_install);
    outside.handlers.emplace("plugin", ulsp::install::run_plugin_command);
    outside.handlers.emplace("update", [](const auto& parsed, auto& out) {
        return ulsp::update::run_update(
            parsed, out,
            {ulsp::install::entries_after_update, ulsp::install::settle_before_rollback});
    });
    const int code = ulsp::daemon::run_main(args, std::move(outside));
    // Returns at once for `serve` and every non-interactive invocation.
    ulsp::update::maybe_print_notice(args);
    return code;
}
