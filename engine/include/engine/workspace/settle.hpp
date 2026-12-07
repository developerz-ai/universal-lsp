// The epoch barrier behind LSP `$/ulsp/settle` and MCP `settle`
// (docs/engine/filesystem-changes.md "The settle request"). Every committed
// batch that changed something advances the epoch by one and records which
// files it touched; `settle` answers "what changed since epoch N" from that
// log. An agent sleeps for nothing: it settles, and the answer reflects every
// write it made before asking.
#ifndef ULSP_ENGINE_WORKSPACE_SETTLE_HPP
#define ULSP_ENGINE_WORKSPACE_SETTLE_HPP

#include "engine/core/strong_id.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::workspace {

using Epoch = core::StrongId<struct EpochTag, std::uint64_t>;

struct SettleResult {
    Epoch epoch;
    /// Workspace-relative paths changed in (since, epoch], sorted, unique —
    /// added, modified, removed, and both ends of a rename.
    std::vector<std::string> changed;
    /// False when `since` is older than the retained log: treat everything as changed.
    bool complete = true;
};

class EpochLog {
public:
    /// Epochs whose change lists are kept. Older `since` values get `complete = false`.
    static constexpr std::size_t retained = 1024;

    Epoch current() const noexcept { return current_; }

    /// Records one committed batch. An empty batch does not advance the epoch.
    Epoch commit(std::vector<std::string> changed);

    /// `since` from the future is a `ProtocolError`: the client invented it.
    SettleResult since(Epoch since) const;

private:
    Epoch current_{0};
    std::deque<std::vector<std::string>> log_; // log_.back() is epoch current_
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_SETTLE_HPP
