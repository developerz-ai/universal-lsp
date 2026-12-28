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
            auto file = core::MappedFile::read_source_beneath(scan.root, core::path_from_utf8(path),
                                                              {.stop = scan.stop});
            if (file) {
                disk_.emplace(std::move(file.value()));
            } else {
                const auto code = file.error().code();
                interrupted_ =
                    code == core::ErrorCode::source_changed || code == core::ErrorCode::cancelled;
            }
        }
    }

    /// False: gone from the disk since it was indexed, or unreadable.
    bool present() const noexcept { return held_ || disk_; }

    /// The file was not absent: the read collided with a save or was stopped.
    bool interrupted() const noexcept { return interrupted_; }

    /// Empty when it is not present.
    std::string_view view() const noexcept {
        if (held_) {
            return *held_;
        }
        return disk_ ? disk_->view() : std::string_view{};
    }

private:
    std::optional<std::string> held_;
    std::optional<core::MappedFile> disk_;
    bool interrupted_ = false;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_TEXT_HPP
