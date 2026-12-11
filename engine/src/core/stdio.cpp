#include "engine/core/stdio.hpp"

#include "engine/core/error.hpp"

#include <array>
#include <istream>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <string>
#include <utility>
#endif

namespace ulsp::core {

std::optional<std::string> read_stream(std::istream& in) {
    std::array<char, 8192> buffer{};
    std::string text;
    do {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        text.append(buffer.data(), static_cast<std::size_t>(in.gcount()));
    } while (in);
    if (in.bad() || !in.eof()) {
        return std::nullopt;
    }
    return text;
}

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
