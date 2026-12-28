#include "engine/index/disk_looks.hpp"

#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/file_table.hpp"
#include "workspace/dir_reader.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct DiskLooks::State {
    /// Of the version that was asked about, which made it for its files alone. Held and not only
    /// compared: once it is gone the next version's may have its address.
    std::shared_ptr<const std::vector<std::uint64_t>> of;
    std::optional<workspace::detail::RootHandle> root;
    std::vector<std::optional<bool>> same; // by file
    std::size_t taken = 0;
};

DiskLooks::DiskLooks() noexcept = default;
DiskLooks::~DiskLooks() = default;
DiskLooks::DiskLooks(DiskLooks&& other) noexcept = default;
DiskLooks& DiskLooks::operator=(DiskLooks&& other) noexcept = default;

bool DiskLooks::as_indexed(const IndexSnapshot& snap, const std::filesystem::path& root,
                           std::uint32_t file) {
    const auto& signatures = snap.status().signatures;
    const auto indexed = signatures == nullptr ? 0U : (*signatures)[file];
    if (indexed == 0) {
        return false;
    }
    if (!state_ || state_->of != signatures) {
        state_ = std::make_unique<State>();
        state_->of = signatures;
        state_->same.resize(signatures->size());
        if (auto opened = workspace::detail::RootHandle::open(root)) {
            state_->root.emplace(std::move(opened.value()));
        }
    }
    const auto& opened = state_->root;
    if (!opened) {
        return false;
    }
    auto& known = state_->same[file];
    if (known) {
        return *known;
    }
    ++state_->taken;
    const auto found = workspace::detail::stat_in(*opened, snap.files()[file]->path);
    // One that cannot be looked at is the reader's to find out about.
    const auto entry = found ? found.value() : std::nullopt;
    const bool same = entry && workspace::signature_of(entry->stat) == indexed;
    known = same;
    return same;
}

std::size_t DiskLooks::taken() const noexcept {
    return state_ ? state_->taken : 0;
}

} // namespace ulsp::indexer
