// What a walk through the exports of files is kept under (Workspace::export_walks).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_WALK_KEY_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_WALK_KEY_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

/// A key to look for, with no copy of the files.
struct WalkAsked {
    std::span<const FileId> files;
    Sid name = 0;
    /// The place of a Python module that asks, else kNone.
    std::uint32_t at = 0;
    /// The arm of an `if` there that asks (python_bound()), else kNone.
    std::uint32_t from = extract::kNone;
};

struct WalkKey {
    explicit WalkKey(const WalkAsked& asked)
        : files(asked.files.begin(), asked.files.end()), name(asked.name), at(asked.at),
          from(asked.from) {}

    std::vector<FileId> files;
    Sid name;
    std::uint32_t at;
    std::uint32_t from;
};

/// Of either.
struct WalkHash {
    using is_transparent = void;

    std::size_t operator()(const auto& key) const noexcept {
        const ankerl::unordered_dense::hash<std::uint64_t> mixed;
        auto out = mixed((std::uint64_t{key.name} << 32U) | key.at);
        for (const auto file : key.files) {
            out = mixed(out ^ file);
        }
        out = key.from == extract::kNone ? out : mixed(out ^ key.from);
        return static_cast<std::size_t>(out);
    }
};

struct WalkEqual {
    using is_transparent = void;

    bool operator()(const auto& a, const auto& b) const noexcept {
        return a.name == b.name && a.at == b.at && a.from == b.from &&
               std::ranges::equal(a.files, b.files);
    }
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_WALK_KEY_HPP
