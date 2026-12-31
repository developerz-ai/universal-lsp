// What a file holds now, for a scan of the workspace's text (NameScan).
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_TEXT_HPP

#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/name_uses.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {

/// `scan.buffer`'s text, else the disk's.
class FileText {
public:
    FileText(const NameScan& scan, const std::string& path)
        : held_(scan.buffer ? scan.buffer(path) : std::nullopt) {
        if (!held_) {
            if (auto file = core::MappedFile::open_beneath(scan.root, core::path_from_utf8(path))) {
                mapped_.emplace(std::move(file.value()));
            }
        }
    }

    /// False: gone from the disk since it was indexed, or unreadable.
    bool present() const noexcept { return held_ || mapped_; }

    /// It is `scan.buffer`'s.
    bool shown() const noexcept { return held_.has_value(); }

    /// Empty when it is not present.
    std::string_view view() const noexcept {
        if (held_) {
            return *held_;
        }
        return mapped_ ? mapped_->view() : std::string_view{};
    }

private:
    std::optional<std::string> held_;
    std::optional<core::MappedFile> mapped_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_TEXT_HPP
