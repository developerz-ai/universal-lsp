#include "engine/update/archive.hpp"

#include <tinf.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace ulsp::update {
namespace {

constexpr std::size_t kBlock = 512;

core::IntegrityError broken(const std::string& seam, const std::string& problem) {
    return core::IntegrityError(seam, problem,
                                "the release archive is malformed; report it with the version");
}

/// A NUL-terminated (or full-width) field.
std::string_view field(std::string_view block, std::size_t offset, std::size_t width) {
    const std::string_view raw = block.substr(offset, width);
    return raw.substr(0, raw.find('\0'));
}

std::optional<std::size_t> octal(std::string_view text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\0')) {
        text.remove_suffix(1);
    }
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    std::size_t value = 0;
    for (const char c : text) {
        // Also refuses GNU base-256 sizes: no release file is that big.
        if (c < '0' || c > '7' || value > (std::numeric_limits<std::size_t>::max() >> 3U)) {
            return std::nullopt;
        }
        value = (value << 3U) | static_cast<std::size_t>(c - '0');
    }
    return value;
}

std::string_view strip_dot(std::string_view name) {
    while (name.starts_with("./")) {
        name.remove_prefix(2);
    }
    return name;
}

/// The `path=` record of a pax extended header, if any.
std::optional<std::string> pax_path(std::string_view records) {
    while (!records.empty()) {
        const std::size_t space = records.find(' ');
        std::size_t length = 0;
        for (const char c : records.substr(0, space)) {
            if (c < '0' || c > '9' || length > records.size()) {
                return std::nullopt;
            }
            length = length * 10 + static_cast<std::size_t>(c - '0');
        }
        if (space == std::string_view::npos || length <= space + 1 || length > records.size()) {
            return std::nullopt;
        }
        // "<length> <key>=<value>\n", where <length> counts the whole record.
        const std::string_view record = records.substr(space + 1, length - space - 2);
        if (record.starts_with("path=")) {
            return std::string(record.substr(5));
        }
        records.remove_prefix(length);
    }
    return std::nullopt;
}

} // namespace

core::Result<std::string> gunzip(std::string_view gz, std::size_t max_size) {
    if (gz.size() < 18) {
        return core::fail(broken("update::gunzip", "the gzip stream is shorter than its header"));
    }
    if (gz.size() > std::numeric_limits<unsigned>::max()) {
        return core::fail(broken("update::gunzip", "the gzip stream is over 4 GiB"));
    }
    // ISIZE: the uncompressed size mod 2^32, little-endian, in the last 4 bytes.
    const auto* tail = reinterpret_cast<const std::uint8_t*>(gz.data() + gz.size() - 4);
    const std::uint32_t size =
        static_cast<std::uint32_t>(tail[0]) | (static_cast<std::uint32_t>(tail[1]) << 8U) |
        (static_cast<std::uint32_t>(tail[2]) << 16U) | (static_cast<std::uint32_t>(tail[3]) << 24U);
    if (size > max_size) {
        return core::fail(broken("update::gunzip", "inflates to " + std::to_string(size) +
                                                       " bytes, over the " +
                                                       std::to_string(max_size) + "-byte limit"));
    }
    std::string out(size, '\0');
    unsigned written = size;
    const int rc =
        tinf_gzip_uncompress(out.data(), &written, gz.data(), static_cast<unsigned>(gz.size()));
    if (rc != TINF_OK || written != size) {
        return core::fail(broken("update::gunzip", "inflate failed (tinf " + std::to_string(rc) +
                                                       ") or the size does not match ISIZE"));
    }
    return out;
}

core::Result<std::string> tar_member(std::string_view tar, std::string_view path) {
    const std::string seam = "update::tar_member";
    std::optional<std::string> found;
    std::optional<std::string> next_name; // from a preceding pax 'x' header
    std::size_t at = 0;
    while (tar.size() - at >= kBlock) {
        const std::string_view block = tar.substr(at, kBlock);
        if (std::ranges::all_of(block, [](char c) { return c == '\0'; })) {
            break; // end-of-archive marker
        }
        const std::optional<std::size_t> size = octal(field(block, 124, 12));
        if (!size) {
            return core::fail(broken(seam, "an entry's size field is not octal"));
        }
        const std::size_t data = at + kBlock;
        if (*size > tar.size() - data) {
            return core::fail(broken(seam, "an entry runs past the end of the archive"));
        }
        const char type = block[156];
        std::string name(field(block, 0, 100));
        if (field(block, 257, 5) == "ustar") {
            if (const std::string_view prefix = field(block, 345, 155); !prefix.empty()) {
                std::string full(prefix);
                full += '/';
                full += name;
                name = std::move(full);
            }
        }
        if (type == 'x') {
            next_name = pax_path(tar.substr(data, *size));
        } else if (type != 'g') {
            if (next_name.has_value()) {
                name = std::move(next_name.value());
                next_name.reset();
            }
            if (strip_dot(name) == path) {
                if (type != '0' && type != '\0') {
                    return core::fail(broken(seam, "'" + std::string(path) +
                                                       "' is not a regular file in the archive"));
                }
                if (found) {
                    return core::fail(
                        broken(seam, "'" + std::string(path) + "' appears twice in the archive"));
                }
                found = std::string(tar.substr(data, *size));
            }
        }
        const std::size_t padded = (*size + kBlock - 1) / kBlock * kBlock;
        at = std::min(data + padded, tar.size());
    }
    if (!found) {
        return core::fail(broken(seam, "'" + std::string(path) + "' is not in the archive"));
    }
    return std::move(*found);
}

} // namespace ulsp::update
