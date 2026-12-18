// The `ulsp` binary. Wiring only: the verbs and `serve` live in engine/daemon/entry,
// `update` in engine/update (the one module allowed the network, ADR 0016),
// and `install` / `uninstall` in engine/install.
#include "engine/core/stdio.hpp"
#include "engine/daemon/entry.hpp"
#include "engine/install/command.hpp"
#include "engine/update/command.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    ulsp::core::use_binary_stdio();
    ulsp::daemon::record_crashes();
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    const std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    if (const std::optional<int> code = ulsp::update::run_update_command(
            args, {ulsp::install::entries_after_update, ulsp::install::settle_before_rollback})) {
        return *code;
    }
    std::optional<int> code = ulsp::install::run_install_command(args);
    if (!code) {
        code = ulsp::daemon::run_main(args);
    }
    // Returns at once for `serve` and every non-interactive invocation.
    ulsp::update::maybe_print_notice(args);
    return *code;
}
