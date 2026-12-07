// The `ulsp` binary. Wiring only: everything it does lives in engine/daemon/entry.
#include "engine/daemon/entry.hpp"

#include <span>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    const std::span<char*> raw(argv, static_cast<std::size_t>(argc));
    const std::vector<std::string_view> args(raw.begin() + 1, raw.end());
    return ulsp::daemon::run_main(args);
}
