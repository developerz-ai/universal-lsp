// The C ABI seam for persistence. Exactly what the public header promises:
// validate arguments, catch every exception, and never publish a partial graph.
#include "persistence.hpp"

#include "graph-lite.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <io.h>
#include <windows.h>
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
#ifdef _WIN32
    if (error_offset)
        *error_offset = 0;
    return GRAPH_LITE_ERR_UNSUPPORTED;
#else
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
#endif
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
        HANDLE handle =
            CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER size{};
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle == INVALID_HANDLE_VALUE || GetFileType(handle) != FILE_TYPE_DISK ||
            !GetFileInformationByHandle(handle, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
            !GetFileSizeEx(handle, &size) || size.QuadPart < 0) {
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
            if (error_offset)
                *error_offset = 0;
            return GRAPH_LITE_ERR_IO;
        }
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
        if (fd < 0)
            CloseHandle(handle);
        FILE* stream = fd < 0 ? nullptr : _fdopen(fd, "rb");
        if (!stream && fd >= 0)
            _close(fd);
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
        const uint64_t file_size =
#ifndef _WIN32
            static_cast<uint64_t>(info.st_size);
#else
            static_cast<uint64_t>(size.QuadPart);
#endif
        if (prefix == 10 && std::string(buffer, 8) != "GLGFGLGF")
            return graph_lite::internal::decode(bytes, out, error_offset);
        if (prefix == 10) {
            const size_t n =
                std::fread(buffer, 1, graph_lite::internal::kHeaderBytes - 10, file.get());
            bytes.insert(bytes.end(), buffer, buffer + n);
            if (n == graph_lite::internal::kHeaderBytes - 10) {
                uint64_t declared = 0;
                uint64_t header_hash = 0;
                for (unsigned i = 0; i < 8; ++i)
                    declared |= static_cast<uint64_t>(bytes[16 + i]) << (8 * i);
                for (unsigned i = 0; i < 8; ++i)
                    header_hash |= static_cast<uint64_t>(bytes[24 + i]) << (8 * i);
                if (header_hash != graph_lite::internal::hash_bytes(bytes.data(), 24)) {
                    if (error_offset)
                        *error_offset = 24;
                    return GRAPH_LITE_ERR_CORRUPT;
                }
                if (declared != file_size) {
                    if (error_offset)
                        *error_offset = declared > file_size
                                            ? file_size
                                            : graph_lite::internal::kTotalSizeOffset;
                    return GRAPH_LITE_ERR_CORRUPT;
                }
                using namespace graph_lite::internal;
                if (declared < kMinFileBytes)
                    return decode(bytes, out, error_offset);
                uint64_t remaining = declared - kMinFileBytes;
                for (const auto& section : {std::pair{kNodeCountOffset, kNodeRecordBytes},
                                            std::pair{kEdgeCountOffset, kEdgeRecordBytes},
                                            std::pair{kPropertyCountOffset, kPropertyRecordBytes},
                                            std::pair{kStringBytesOffset, size_t{1}}}) {
                    uint64_t count = 0;
                    for (unsigned i = 0; i < 8; ++i)
                        count |= static_cast<uint64_t>(bytes[section.first + i]) << (8 * i);
                    if (count > remaining / section.second) {
                        if (error_offset)
                            *error_offset = section.first;
                        return GRAPH_LITE_ERR_CORRUPT;
                    }
                    remaining -= count * section.second;
                }
                if (remaining != 0) {
                    if (error_offset)
                        *error_offset = kStringBytesOffset;
                    return GRAPH_LITE_ERR_CORRUPT;
                }
            }
        }
        while (bytes.size() < file_size) {
            if (std::feof(file.get()) || std::ferror(file.get()))
                break;
            const size_t wanted =
                static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), file_size - bytes.size()));
            const size_t read_bytes = std::fread(buffer, 1, wanted, file.get());
            bytes.insert(bytes.end(), buffer, buffer + read_bytes);
            if (read_bytes < wanted)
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
