// The workspace's source files as resolution sees them: workspace-relative
// path <-> FileId, plus the two indexes import resolution probes (files per
// directory, files per base name). FileIds are never reused: a removed file's
// id stays dead, so a stale id can only miss, never alias another file.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_FILE_SET_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_FILE_SET_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// A SwiftPM target whose manifest says which files it has: `.target(name: "Shapes", path:
/// "Source", exclude: ["Old"])`.
struct SwiftTarget {
    std::string name;
    std::string dir;     // from the workspace's root
    bool placed = false; // the manifest says `dir`; else the default layout does
    /// What is not of it below that directory (`exclude:`), and what alone is (`sources:`).
    std::vector<std::string> without;
    std::optional<std::vector<std::string>> only;

    /// Whether it has what is `file` from its directory.
    bool has(std::string_view file) const;

    friend bool operator==(const SwiftTarget&, const SwiftTarget&) = default;
};

/// Where a Swift file is. Nothing in the file says so: its package's manifest does, and the default
/// layout.
struct SwiftHome {
    /// Its target: the directory (`lib/Sources/Geometry`, or what the manifest says, `.` for all of
    /// the workspace) and the name, for two may share a directory. Both empty: in none.
    std::string root;
    std::string name;
    /// Every target that has it, by name: more than one where two have the same files.
    std::vector<std::string> names;
    /// The directory of its package. Nothing here says what a package depends on, so a name found
    /// in another one is never certain.
    std::optional<std::string> package;

    bool in_target() const { return !root.empty(); }

    bool same_target(const SwiftHome& other) const {
        return root == other.root && name == other.name;
    }
};

class FileSet {
public:
    /// Room for `files` that are about to be added.
    void expect(std::size_t files);

    /// The id of `path`, adding it when absent.
    FileId add(std::string_view path);
    void remove(FileId id);

    std::optional<FileId> find(std::string_view path) const;

    bool contains(std::string_view path) const { return find(path).has_value(); }

    /// Throws InvariantError for an id never issued.
    std::string_view path(FileId id) const;

    bool live(FileId id) const noexcept { return id < live_.size() && live_[id]; }

    /// One past the largest id issued.
    FileId end() const noexcept { return static_cast<FileId>(paths_.size()); }

    std::span<const FileId> in_dir(std::string_view dir) const;
    std::span<const FileId> by_basename(std::string_view base) const;
    /// The Swift files that can be in a target called `module`, by
    /// swift_target_names and `declared`; swift_home says which one each is in.
    std::span<const FileId> in_module(std::string_view module) const;

    /// `dir` has a Package.swift: a SwiftPM package starts there.
    bool swift_package(std::string_view dir) const { return packages_.contains(dir); }

    /// The manifest in `dir` says which files `targets` have. Whether it said another thing
    /// before: every file below `dir` may be in another module then.
    bool declare(std::string_view dir, std::vector<SwiftTarget> targets);

    /// The declared targets `path` is in, by the innermost directory of any. No more than one
    /// but where a package has two targets of the same files.
    std::vector<const SwiftTarget*> declared(std::string_view path) const;

    /// The manifest says that `path`, which it declares for no target, is not of the one that the
    /// default layout has in `root` either.
    bool left_out(std::string_view path, std::string_view root) const;

    /// Where `file` is, worked out once: it is asked of every declaration that a name may mean. It
    /// stays until a manifest comes, goes or says another thing.
    const SwiftHome& swift_home(FileId file);

private:
    /// What the nearest manifest around `path` declares.
    std::span<const SwiftTarget> targets_around(std::string_view path) const;
    void index_modules(FileId id);
    void drop_modules(FileId id);
    /// Makes `change`, by which files below `dir` may move to other modules.
    template <class Change>
    void move_modules(std::string_view dir, const Change& change);

    std::vector<std::string> paths_;
    std::vector<bool> live_;
    StringMap<FileId> ids_;
    StringMap<std::vector<FileId>> dirs_;
    StringMap<std::vector<FileId>> bases_;
    StringMap<std::vector<FileId>> modules_;
    StringMap<FileId> packages_;                          // directory -> its Package.swift
    StringMap<std::vector<SwiftTarget>> declared_;        // the same -> declare()
    std::vector<std::unique_ptr<const SwiftHome>> homes_; // by file; null: not asked yet
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_FILE_SET_HPP
