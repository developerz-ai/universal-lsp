#include "engine/index/disk_looks.hpp"

#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/file_table.hpp"
#include "workspace/dir_reader.hpp"

#include <optional>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct DiskLooks::State {
    const IndexSnapshot* of = nullptr;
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
    if (!state_ || state_->of != &snap) {
        state_ = std::make_unique<State>();
        state_->of = &snap;
        state_->same.resize(snap.files().size());
        if (auto opened = workspace::detail::RootHandle::open(root)) {
            state_->root.emplace(std::move(opened.value()));
        }
    }
    if (!state_->root) {
        return false;
    }
    auto& same = state_->same[file];
    if (!same) {
        ++state_->taken;
        const auto found = workspace::detail::stat_in(*state_->root, snap.files()[file]->path);
        // One that cannot be looked at is the reader's to find out about.
        same = found && found.value() && workspace::signature_of(found.value()->stat) == indexed;
    }
    return *same;
}

std::size_t DiskLooks::taken() const noexcept {
    return state_ ? state_->taken : 0;
}

} // namespace ulsp::indexer
