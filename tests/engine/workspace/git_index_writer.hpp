// A `.git/index` a test writes itself: which files git tracks is a fact the workspace
// reads, and no test runs git to state it. The reader is held against real git's files by
// git_index_test.cpp.
#ifndef ULSP_TESTS_ENGINE_WORKSPACE_GIT_INDEX_WRITER_HPP
#define ULSP_TESTS_ENGINE_WORKSPACE_GIT_INDEX_WRITER_HPP

#include "engine/workspace/git_index.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

/// Format 2, SHA-1: `files` as regular files, `submodules` as links to a commit.
inline std::string git_index_bytes(const std::vector<std::string>& files,
                                   const std::vector<std::string>& submodules = {}) {
    std::vector<std::pair<std::string, std::uint32_t>> entries;
    for (const std::string& path : files) {
        entries.emplace_back(path, 0100644U);
    }
    for (const std::string& path : submodules) {
        entries.emplace_back(path, 0160000U);
    }
    std::ranges::sort(entries);
    std::string out = "DIRC";
    const auto number = [&out](std::uint32_t n, int bytes) {
        for (int shift = 8 * (bytes - 1); shift >= 0; shift -= 8) {
            out += static_cast<char>((n >> static_cast<unsigned>(shift)) & 0xFFU);
        }
    };
    number(2, 4);
    number(static_cast<std::uint32_t>(entries.size()), 4);
    for (const auto& [path, mode] : entries) {
        const std::size_t start = out.size();
        out.append(24, '\0');
        number(mode, 4);
        out.append(12 + 20, '\0'); // uid, gid, size; the object id
        number(static_cast<std::uint32_t>(std::min<std::size_t>(path.size(), 0xFFF)), 2);
        out += path;
        do {
            out += '\0';
        } while ((out.size() - start) % 8 != 0);
    }
    return out.append(20, '\0'); // the checksum, which the reader does not verify
}

/// `git add` of exactly these: a new file renamed over the old one, as git does it.
inline void write_git_index(const std::filesystem::path& repo,
                            const std::vector<std::string>& files,
                            const std::vector<std::string>& submodules = {}) {
    std::filesystem::create_directories(repo / ".git");
    const auto next = repo / ".git" / "index.lock";
    std::ofstream(next, std::ios::binary) << git_index_bytes(files, submodules);
    std::filesystem::rename(next, repo / ".git" / "index");
}

inline workspace::TrackedFiles tracked(const std::vector<std::string>& files,
                                       const std::vector<std::string>& submodules = {}) {
    return workspace::parse_git_index(git_index_bytes(files, submodules),
                                      workspace::ObjectFormat::sha1);
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_WORKSPACE_GIT_INDEX_WRITER_HPP
