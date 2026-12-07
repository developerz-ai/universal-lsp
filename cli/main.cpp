// The `ulsp` binary. Wiring only: everything it does lives in engine/cli.
#include "engine/cli/cli.hpp"

#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    const std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    return ulsp::cli::run_main(args);
}
