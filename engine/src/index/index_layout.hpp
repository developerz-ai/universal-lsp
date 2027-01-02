// What the paths, the languages and the config documents of an index's files say, whatever is in
// the files: what every question asks of all of them. Each version of the index has the layout of
// the one before until a file comes or goes or a config document changes, so a save costs the next
// question nothing. Worked out for each question it was most of a typical one's time: on django
// 3 ms of the 13 of an `explore` went into the segments of 3,500 paths.
#ifndef ULSP_ENGINE_SRC_INDEX_INDEX_LAYOUT_HPP
#define ULSP_ENGINE_SRC_INDEX_INDEX_LAYOUT_HPP

#include "analysis/resolve/project_config.hpp"
#include "analysis/resolve/rust_crates.hpp"
#include "analysis/support/strings.hpp"
#include "engine/core/once.hpp"
#include "engine/index/file_record.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The components of an import's spec or a package's name, whatever a language joins them with.
std::vector<std::string_view> spec_components(std::string_view spec);

/// The language of every file, as a number: what follows from a language is worked out once for
/// each of `names`.
struct FileLanguages {
    std::vector<std::uint16_t> of;  // by file
    std::vector<std::string> names; // the first is empty: a config document's
};

/// What the files that share names call things, normalized. Names are kept as their hashes: two of
/// one hash could only make a spec the workspace's that is not, and of such a one nothing is said.
struct PathWords {
    static std::uint64_t key(std::string_view normalized) noexcept {
        return core::hash64(normalized);
    }

    /// `word` without what separates its parts: the crate `shop-kit` is `shop_kit` in code.
    static std::string letters(std::string_view word);

    analysis::FlatSet<std::uint64_t> stems;
    analysis::FlatSet<std::uint64_t> dirs;
    analysis::FlatSet<std::uint64_t> pairs; // `a/b`: b directly in the directory a
    /// Python: the folders that hold a file, at whatever depth, by their whole paths as they are.
    analysis::FlatSet<std::uint64_t> folders;
    /// Names config documents give: npm packages, tsconfig aliases, crates.
    analysis::FlatSet<std::uint64_t> declared;
    /// What code may call any of these, in letters(): the names of files and folders in the case
    /// they have, and those that a framework makes of a script's.
    analysis::FlatSet<std::uint64_t> spelled;
    std::vector<std::string> go_modules;
};

/// Thread-safe: each part is made for the first who asks, and others wait for it. It is given the
/// `files` of whichever version asks and keeps none: those of the first would stay for good.
class IndexLayout {
public:
    /// Whether two versions of an index have the same.
    static bool same(std::span<const RecordPtr> a, std::span<const RecordPtr> b);

    const FileLanguages& languages(std::span<const RecordPtr> files);

    /// The words of the files whose languages speech() puts in `group`.
    const PathWords& words(std::span<const RecordPtr> files, std::string_view group);

    /// What the config documents say of where a script's modules are; `root`: the workspace's.
    const analysis::resolve::ProjectConfig& project(std::span<const RecordPtr> files,
                                                    const std::filesystem::path& root);

    /// The crates that its Cargo.toml files make.
    const analysis::resolve::RustCrates& rust_crates(std::span<const RecordPtr> files);

private:
    struct Words {
        core::Once read;
        PathWords words;
    };

    core::Once languages_read_;
    FileLanguages languages_;
    std::mutex mutex_;
    std::map<std::string, Words> words_; // by group; where each is, it stays
    core::Once project_read_;
    std::unique_ptr<const analysis::resolve::ProjectConfig> project_;
    core::Once rust_crates_read_;
    std::unique_ptr<const analysis::resolve::RustCrates> rust_crates_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_INDEX_LAYOUT_HPP
