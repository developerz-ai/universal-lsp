// The C ABI seam for persistence. Exactly what the public header promises:
// validate arguments, catch every exception, and never publish a partial graph.
#include "persistence.hpp"

#include "graph-lite.h"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

extern "C" {

uint16_t graph_lite_format_version(void) {
    return graph_lite::internal::kFormatVersion;
}

graph_lite_status graph_lite_save(const graph_lite_graph* g, const char* path,
                                  uint64_t* error_offset) {
    if (!g || !path || *path == '\0') {
        if (error_offset)
            *error_offset = 0;
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    }
    try {
        const std::vector<unsigned char> bytes = graph_lite::internal::encode(*g);
        const int error = graph_lite::internal::replace_file_atomically(path, bytes);
        if (error != 0) {
            if (error_offset)
                *error_offset = 0;
            return GRAPH_LITE_ERR_IO;
        }
        if (error_offset)
            *error_offset = bytes.size();
        return GRAPH_LITE_OK;
    } catch (...) {
        if (error_offset)
            *error_offset = 0;
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

graph_lite_status graph_lite_load(const char* path, graph_lite_graph** out,
                                  uint64_t* error_offset) {
    if (!out)
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!path || *path == '\0') {
        if (error_offset)
            *error_offset = 0;
        return GRAPH_LITE_ERR_INVALID_ARGUMENT;
    }

    try {
        std::vector<unsigned char> bytes;
        auto close_file = [](FILE* stream) { std::fclose(stream); };
#ifndef _WIN32
        const int fd = ::open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

        struct stat info {};

        if (fd < 0 || ::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
            if (fd >= 0)
                ::close(fd);
            if (error_offset)
                *error_offset = 0;
            return GRAPH_LITE_ERR_IO;
        }
        FILE* stream = ::fdopen(fd, "rb");
        if (!stream)
            ::close(fd);
#else
        FILE* stream = std::fopen(path, "rb");
#endif
        std::unique_ptr<FILE, decltype(close_file)> file(stream, close_file);
        if (!file) {
            if (error_offset)
                *error_offset = 0;
            return GRAPH_LITE_ERR_IO;
        }
        // Read from the start so one failing read always ends the loop: a short
        // read after EOF would otherwise loop forever on the failed stream.
        char buffer[8192];
        const size_t prefix = std::fread(buffer, 1, 10, file.get());
        bytes.insert(bytes.end(), buffer, buffer + prefix);
        if (prefix == 10 && std::string(buffer, 8) == "GLGFGLGF" &&
            (static_cast<unsigned char>(buffer[8]) != graph_lite::internal::kFormatVersion ||
             buffer[9] != 0)) {
            if (error_offset)
                *error_offset = graph_lite::internal::kVersionOffset;
            return GRAPH_LITE_ERR_VERSION_MISMATCH;
        }
#ifndef _WIN32
        if (prefix == 10 && std::string(buffer, 8) == "GLGFGLGF" && info.st_size >= 24) {
            const size_t n = std::fread(buffer, 1, 14, file.get());
            bytes.insert(bytes.end(), buffer, buffer + n);
            if (n == 14) {
                uint64_t declared = 0;
                for (unsigned i = 0; i < 8; ++i)
                    declared |= static_cast<uint64_t>(bytes[16 + i]) << (8 * i);
                if (declared != static_cast<uint64_t>(info.st_size)) {
                    if (error_offset)
                        *error_offset = graph_lite::internal::kTotalSizeOffset;
                    return GRAPH_LITE_ERR_CORRUPT;
                }
            }
        }
#endif
        for (;;) {
            if (std::feof(file.get()) || std::ferror(file.get()))
                break;
            const size_t read_bytes = std::fread(buffer, 1, sizeof(buffer), file.get());
            bytes.insert(bytes.end(), buffer, buffer + read_bytes);
            if (read_bytes < sizeof(buffer))
                break;
        }
        if (std::ferror(file.get())) {
            if (error_offset)
                *error_offset = bytes.size();
            return GRAPH_LITE_ERR_IO;
        }
        return graph_lite::internal::decode(bytes, out, error_offset);
    } catch (...) {
        if (*out) {
            graph_lite_graph_destroy(*out);
            *out = nullptr;
        }
        if (error_offset)
            *error_offset = 0;
        return GRAPH_LITE_ERR_OUT_OF_MEMORY;
    }
}

} // extern "C"
