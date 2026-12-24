// `ulsp daemon status`, whole: what any process says of itself and its workspaces
// (session::render_status), and what is the daemon's own.
#ifndef ULSP_ENGINE_SRC_DAEMON_STATUS_HPP
#define ULSP_ENGINE_SRC_DAEMON_STATUS_HPP

#include "engine/core/log.hpp"
#include "engine/rpc/json.hpp"
#include "engine/session/session.hpp"

#include <cstdint>
#include <string>

namespace ulsp::daemon::detail {

inline std::string status_text(const session::WorkspaceRegistry& registry,
                               const session::ProcessInfo& process, const core::Logger& log) {
    const auto lost = log.lost();
    return session::render_status(registry, process) +
           (lost == 0 ? "" : "log_records_lost: " + std::to_string(lost) + "\n");
}

/// The same as JSON, into the object `data` (docs/engine/cli-json.md).
inline void set_status(const session::WorkspaceRegistry& registry,
                       const session::ProcessInfo& process, const core::Logger& log,
                       rpc::MutDoc& doc, rpc::MutVal data) {
    session::set_status(registry, process, doc, data);
    doc.set(data, "log_records_lost", doc.integer(static_cast<std::int64_t>(log.lost())));
}

} // namespace ulsp::daemon::detail

#endif // ULSP_ENGINE_SRC_DAEMON_STATUS_HPP
