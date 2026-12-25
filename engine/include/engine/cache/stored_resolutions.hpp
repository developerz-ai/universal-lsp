// A RESOLVE section (resolve_codec.hpp) read where it is: opening it finds where each file's
// part begins and who asked for which name, and decodes no edge. A change of one file asks for
// the resolutions of a few hundred.
#ifndef ULSP_ENGINE_CACHE_STORED_RESOLUTIONS_HPP
#define ULSP_ENGINE_CACHE_STORED_RESOLUTIONS_HPP

#include "analysis/resolve/types.hpp"
#include "engine/core/string_index.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cache {

class StoredResolutions {
public:
    using FileId = analysis::resolve::FileId;

    /// `keep` keeps `section` alive. Throws CacheRejected for a section that is not whole;
    /// what is malformed inside a file's part, its resolution() finds.
    StoredResolutions(std::string_view section, std::shared_ptr<const void> keep);
    ~StoredResolutions() = default;
    StoredResolutions(const StoredResolutions&) = delete;
    StoredResolutions& operator=(const StoredResolutions&) = delete;
    StoredResolutions(StoredResolutions&&) = delete;
    StoredResolutions& operator=(StoredResolutions&&) = delete;

    FileId files() const noexcept { return static_cast<FileId>(body_at_.size() - 1); }

    /// Throws CacheRejected for anything malformed, including a FileId that is not one of
    /// files().
    analysis::resolve::FileResolution resolution(FileId file) const;

    /// The files whose resolution consulted `name`, and those that wait for `stem`, ascending.
    std::span<const FileId> consulting(std::string_view name) const;
    std::span<const FileId> waiting(std::string_view stem) const;

    // ---- for ResolutionEncoder, which keeps the parts of files that did not change

    /// The section's strings, and its encoded candidate sets, by number.
    std::span<const std::string_view> strings() const noexcept { return strings_; }

    std::span<const std::string_view> sets() const noexcept { return sets_; }

    std::optional<std::uint32_t> string(std::string_view s) const;

    /// What is written of one file.
    std::string_view body(FileId file) const {
        return bytes_.substr(body_at_.at(file), body_at_.at(file + 1) - body_at_[file]);
    }

    /// Of all files together.
    std::size_t body_bytes() const noexcept { return body_at_.back() - body_at_.front(); }

    /// The share of the strings and of the sets, whichever is larger, that no file names.
    double garbage() const noexcept { return garbage_; }

private:
    /// The files under each string, by its number.
    struct Files {
        std::vector<std::uint32_t> first;
        std::vector<FileId> files;

        std::span<const FileId> of(std::uint32_t string) const {
            return std::span(files).subspan(first[string], first[string + 1] - first[string]);
        }
    };

    static Files by_string(std::size_t strings,
                           std::span<const std::pair<std::uint32_t, FileId>> uses);

    std::shared_ptr<const void> keep_;
    std::string text_;       // when the section is compressed
    std::string_view bytes_; // of the parts
    std::vector<std::string_view> strings_;
    std::vector<std::string_view> sets_;
    std::vector<std::size_t> body_at_; // of each file, and where the last one ends
    core::StringIndex numbers_;
    Files consulting_;
    Files waiting_;
    double garbage_ = 0;
};

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_STORED_RESOLUTIONS_HPP
