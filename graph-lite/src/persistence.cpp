// The C ABI seam for persistence. Exactly what the public header promises:
// validate arguments, catch every exception, and never publish a partial graph.
#include "persistence.hpp"

#include "graph-lite.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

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

    std::vector<unsigned char> bytes;
    {
        FILE* file = std::fopen(path, "rb");
        if (!file) {
            if (error_offset)
                *error_offset = 0;
            return GRAPH_LITE_ERR_IO;
        }
        char buffer[8192];
        size_t read_bytes = 0;
        while ((read_bytes = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
            bytes.insert(bytes.end(), buffer, buffer + read_bytes);
        const bool failed = std::ferror(file) != 0;
        std::fclose(file);
        if (failed) {
            if (error_offset)
                *error_offset = bytes.size();
            return GRAPH_LITE_ERR_IO;
        }
    }
    try {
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
