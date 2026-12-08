// The names `status` prints for a host's state and its cache role.
#include "engine/session/workspace_host.hpp"

namespace ulsp::session {

std::string_view to_string(HostState state) noexcept {
    switch (state) {
    case HostState::cold:
        return "cold";
    case HostState::indexing:
        return "indexing";
    case HostState::warm:
        return "warm";
    case HostState::evicted:
        return "evicted";
    }
    return "cold";
}

std::string_view to_string(CacheRole role) noexcept {
    switch (role) {
    case CacheRole::none:
        return "none";
    case CacheRole::writer:
        return "writer";
    case CacheRole::reader:
        return "reader";
    }
    return "none";
}

} // namespace ulsp::session
