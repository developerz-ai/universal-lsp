#include "engine/core/stdio.hpp"

#include "engine/core/error.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>

#include <array>
#include <cstdio>
#include <string>
#include <utility>
#endif

namespace ulsp::core {

void use_binary_stdio() {
#ifdef _WIN32
    const std::array<std::pair<std::FILE*, const char*>, 3> streams{{
        {stdin, "stdin"},
        {stdout, "stdout"},
        {stderr, "stderr"},
    }};
    for (const auto& [stream, name] : streams) {
        if (_setmode(_fileno(stream), _O_BINARY) == -1) {
            throw IoError("core::use_binary_stdio",
                          std::string("cannot put ") + name + " in binary mode",
                          "the stream is closed or not a file descriptor; start ulsp with all "
                          "three standard streams open");
        }
    }
#endif
}

} // namespace ulsp::core
