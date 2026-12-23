#include "engine/core/stdio.hpp"

#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <array>
#include <cstdio>
#include <istream>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>

#include <string>
#include <utility>
#else
#include <unistd.h>
#endif

namespace ulsp::core {
namespace {

// A function of ours: std::fclose itself, imported from a DLL on Windows, is no
// constant a template can take.
void close_file(std::FILE* file) noexcept {
    (void)std::fclose(file);
}

} // namespace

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

// Not through an ifstream: libc++'s (macOS) takes a failed read for the end of
// the file, so a directory, or a disk that gives up half way, reads as whole.
std::optional<std::string> read_file(const std::filesystem::path& file) {
#ifdef _WIN32
    const Handle<std::FILE, close_file> in(::_wfsopen(file.c_str(), L"rb", _SH_DENYNO));
#else
    const Handle<std::FILE, close_file> in(std::fopen(file.c_str(), "rb"));
#endif
    if (!in) {
        return std::nullopt;
    }
    std::array<char, 8192> buffer{};
    std::string text;
    while (const auto got = std::fread(buffer.data(), 1, buffer.size(), in.get())) {
        text.append(buffer.data(), got);
    }
    if (std::ferror(in.get()) != 0) {
        return std::nullopt;
    }
    return text;
}

bool stderr_is_terminal() noexcept {
#ifdef _WIN32
    return ::_isatty(_fileno(stderr)) != 0;
#else
    return ::isatty(STDERR_FILENO) != 0;
#endif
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
