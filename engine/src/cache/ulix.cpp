#include "engine/cache/ulix.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <system_error>
#include <utility>

#if defined(_WIN32)
#include <chrono>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr std::array<char, 8> magic{'U', 'L', 'I', 'X', '\0', '\r', '\n', '\x1a'};
constexpr std::size_t header_size = 64;
constexpr std::size_t entry_size = 32;
constexpr std::size_t header_checked = 32; // bytes covered by the header checksum

struct Header {
    std::array<char, 8> magic{};
    std::uint32_t format = 0;
    std::uint32_t sections = 0;
    std::uint64_t file_size = 0;
    std::uint64_t table_xxh3 = 0;
    std::uint64_t header_xxh3 = 0;
    std::array<std::uint64_t, 3> reserved{};
};

static_assert(sizeof(Header) == header_size);

struct DiskEntry {
    std::uint32_t id = 0;
    std::uint32_t zero = 0;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    std::uint64_t xxh3 = 0;
};

static_assert(sizeof(DiskEntry) == entry_size);

std::size_t align8(std::size_t n) {
    return (n + 7U) & ~std::size_t{7};
}

[[noreturn]] void reject(const fs::path& path, const std::string& problem) {
    throw CacheRejected("cache::UlixFile::open", "'" + path.string() + "': " + problem);
}

} // namespace

void UlixWriter::add(std::uint32_t id, std::string payload) {
    if (std::any_of(sections_.begin(), sections_.end(),
                    [id](const auto& s) { return s.first == id; })) {
        throw core::InvariantError("cache::UlixWriter::add",
                                   "section " + std::to_string(id) + " added twice",
                                   "add each section once");
    }
    sections_.emplace_back(id, std::move(payload));
}

std::string UlixWriter::bytes() const {
    std::vector<DiskEntry> table;
    std::size_t at = align8(header_size + entry_size * sections_.size());
    for (const auto& [id, payload] : sections_) {
        table.push_back({id, 0, at, payload.size(), core::hash64(payload)});
        at = align8(at + payload.size());
    }
    std::string out(at, '\0');
    for (std::size_t i = 0; i < sections_.size(); ++i) {
        std::memcpy(out.data() + table[i].offset, sections_[i].second.data(),
                    sections_[i].second.size());
    }
    const std::string_view table_bytes(reinterpret_cast<const char*>(table.data()),
                                       table.size() * entry_size);
    std::memcpy(out.data() + header_size, table_bytes.data(), table_bytes.size());
    Header header;
    header.magic = magic;
    header.format = ulix_format;
    header.sections = static_cast<std::uint32_t>(sections_.size());
    header.file_size = out.size();
    header.table_xxh3 = core::hash64(table_bytes);
    std::memcpy(out.data(), &header, sizeof(header));
    header.header_xxh3 = core::hash64(std::string_view(out.data(), header_checked));
    std::memcpy(out.data(), &header, sizeof(header));
    return out;
}

core::Hash128 ulix_fingerprint(std::string_view bytes) {
    return core::hash128(bytes.substr(0, header_size));
}

UlixFile UlixFile::open(const fs::path& path) {
    auto mapped = core::MappedFile::open(path);
    if (!mapped) {
        throw CacheRejected("cache::UlixFile::open", mapped.error().problem());
    }
    UlixFile file(std::move(mapped).value());
    const std::string_view bytes = file.file_.view();
    if (bytes.size() < header_size) {
        reject(path, "shorter than the header (" + std::to_string(bytes.size()) + " bytes)");
    }
    Header header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.magic != magic) {
        reject(path, "not a ulix file (bad magic)");
    }
    if (header.header_xxh3 != core::hash64(bytes.substr(0, header_checked))) {
        reject(path, "header checksum mismatch");
    }
    if (header.format != ulix_format) {
        reject(path, "format " + std::to_string(header.format) + ", this binary reads " +
                         std::to_string(ulix_format));
    }
    if (header.file_size != bytes.size()) {
        reject(path, "size " + std::to_string(bytes.size()) + ", header says " +
                         std::to_string(header.file_size) + " (truncated or appended)");
    }
    if (header.sections > (bytes.size() - header_size) / entry_size) {
        reject(path, "section count " + std::to_string(header.sections) + " overruns the file");
    }
    const auto table_bytes = bytes.substr(header_size, header.sections * entry_size);
    if (header.table_xxh3 != core::hash64(table_bytes)) {
        reject(path, "section table checksum mismatch");
    }
    std::size_t end_of_previous = header_size + table_bytes.size();
    for (std::uint32_t i = 0; i < header.sections; ++i) {
        DiskEntry e;
        std::memcpy(&e, table_bytes.data() + i * entry_size, sizeof(e));
        if (e.offset < end_of_previous || e.offset > bytes.size() ||
            e.length > bytes.size() - e.offset) {
            reject(path, "section " + std::to_string(e.id) + " out of bounds or overlapping");
        }
        if (core::hash64(bytes.substr(e.offset, e.length)) != e.xxh3) {
            reject(path, "section " + std::to_string(e.id) + " checksum mismatch");
        }
        file.sections_.push_back(
            {e.id, static_cast<std::size_t>(e.offset), static_cast<std::size_t>(e.length)});
        end_of_previous = e.offset + e.length;
    }
    return file;
}

std::optional<std::string_view> UlixFile::section(std::uint32_t id) const {
    for (const auto& e : sections_) {
        if (e.id == id) {
            return file_.view().substr(e.offset, e.length);
        }
    }
    return std::nullopt;
}

std::string_view UlixFile::require(std::uint32_t id, std::string_view name) const {
    const auto found = section(id);
    if (!found) {
        throw CacheRejected("cache::UlixFile::require", "missing section " + std::string(name) +
                                                            " (" + std::to_string(id) + ")");
    }
    return *found;
}

AtomicWriter::AtomicWriter(fs::path path) : path_(std::move(path)), tmp_(path_.string() + ".tmp") {
#if !defined(_WIN32)
    fd_ = ::open(tmp_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd_ < 0) {
        fail("open");
    }
#else
    file_ = std::fopen(tmp_.string().c_str(), "wb");
    if (file_ == nullptr) {
        fail("open");
    }
#endif
}

AtomicWriter::~AtomicWriter() {
#if !defined(_WIN32)
    if (fd_ >= 0) {
        ::close(fd_);
    }
#else
    if (file_ != nullptr) {
        std::fclose(file_);
    }
#endif
    if (!committed_) {
        std::error_code ignored; // best effort: a leftover .tmp is swept by the next cleanup
        fs::remove(tmp_, ignored);
    }
}

void AtomicWriter::fail(const std::string& call) const {
    throw core::IoError("cache::AtomicWriter",
                        call + " '" + tmp_.string() +
                            "' failed: " + std::system_category().message(errno),
                        "check free space and permissions of the cache directory");
}

void AtomicWriter::write(std::string_view bytes) {
#if !defined(_WIN32)
    for (std::size_t written = 0; written < bytes.size();) {
        const auto n = ::write(fd_, bytes.data() + written, bytes.size() - written);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            fail("write");
        }
        written += static_cast<std::size_t>(n);
    }
#else
    if (!bytes.empty() && std::fwrite(bytes.data(), 1, bytes.size(), file_) != bytes.size()) {
        fail("write");
    }
#endif
    size_ += bytes.size();
}

void AtomicWriter::commit(const FaultHook& fault) {
    const auto step = [&](std::string_view name) {
        if (fault) {
            fault(name);
        }
    };
    step("fsync");
#if !defined(_WIN32)
    if (::fsync(fd_) != 0) {
        fail("fsync");
    }
    // A network filesystem may report a lost write only here. The descriptor is
    // gone either way, so the destructor must not close it again.
    if (::close(std::exchange(fd_, -1)) != 0) {
        fail("close");
    }
#else
    if (std::fflush(file_) != 0) {
        fail("flush");
    }
    if (std::fclose(std::exchange(file_, nullptr)) != 0) {
        fail("close");
    }
#endif
    step("rename");
    std::error_code ec;
    fs::rename(tmp_, path_, ec);
#if defined(_WIN32)
    // A reader, or a virus scanner, that has the old file open forbids this for a moment.
    const auto in_use = [&] {
        return ec.value() == ERROR_ACCESS_DENIED || ec.value() == ERROR_SHARING_VIOLATION;
    };
    for (auto wait = std::chrono::milliseconds{1}; in_use() && wait.count() <= 512; wait *= 2) {
        step("rename blocked");
        std::this_thread::sleep_for(wait);
        fs::rename(tmp_, path_, ec);
    }
#endif
    if (ec) {
        throw core::IoError("cache::AtomicWriter",
                            "rename '" + tmp_.string() + "' -> '" + path_.string() +
                                "' failed: " + ec.message(),
                            "check permissions of the cache directory");
    }
    committed_ = true;
#if !defined(_WIN32)
    // Makes the rename durable across power loss. A failure here leaves a
    // visible, complete file; it is not worth failing the checkpoint over.
    const core::UniqueFd dir(
        ::open(path_.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dir.valid()) {
        static_cast<void>(::fsync(dir.get()));
    }
#endif
}

void write_atomic(const fs::path& path, std::string_view bytes, const FaultHook& fault) {
    if (fault) {
        fault("write");
    }
    AtomicWriter out(path);
    // Two halves, so a test can crash between them and leave a torn temp file.
    const std::size_t half = bytes.size() / 2;
    out.write(bytes.substr(0, half));
    if (fault) {
        fault("write-half");
    }
    out.write(bytes.substr(half));
    out.commit(fault);
}

} // namespace ulsp::cache
