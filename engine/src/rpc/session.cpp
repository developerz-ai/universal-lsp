#include "engine/rpc/session.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <string>

namespace ulsp::rpc {
namespace {

bool is_initialize(std::string_view method) noexcept {
    return method == "initialize";
}

Admission admit_lsp(Phase phase, std::string_view method, bool is_request) noexcept {
    switch (phase) {
    case Phase::uninitialized:
        if (is_request) {
            return is_initialize(method) ? Admission::dispatch : Admission::not_initialized;
        }
        return method == "exit" ? Admission::dispatch : Admission::drop;
    case Phase::initializing:
    case Phase::running:
        return is_request && is_initialize(method) ? Admission::already_initialized
                                                   : Admission::dispatch;
    case Phase::shut_down:
        if (is_request) {
            return Admission::after_shutdown;
        }
        return method == "exit" ? Admission::dispatch : Admission::drop;
    case Phase::exited:
        return Admission::drop;
    }
    return Admission::drop;
}

Admission admit_mcp(Phase phase, std::string_view method, bool is_request) noexcept {
    switch (phase) {
    case Phase::uninitialized:
        if (is_request) {
            return is_initialize(method) || method == "ping" ? Admission::dispatch
                                                             : Admission::not_initialized;
        }
        return Admission::drop;
    case Phase::initializing:
    case Phase::running:
        return is_request && is_initialize(method) ? Admission::already_initialized
                                                   : Admission::dispatch;
    case Phase::shut_down:
    case Phase::exited:
        return Admission::drop;
    }
    return Admission::drop;
}

} // namespace

std::string_view to_string(Protocol protocol) noexcept {
    switch (protocol) {
    case Protocol::lsp:
        return "lsp";
    case Protocol::mcp:
        return "mcp";
    }
    return "unknown";
}

std::string_view to_string(Phase phase) noexcept {
    switch (phase) {
    case Phase::uninitialized:
        return "uninitialized";
    case Phase::initializing:
        return "initializing";
    case Phase::running:
        return "running";
    case Phase::shut_down:
        return "shut_down";
    case Phase::exited:
        return "exited";
    }
    return "unknown";
}

Admission Lifecycle::admit(std::string_view method, bool is_request) const noexcept {
    switch (protocol_) {
    case Protocol::lsp:
        return admit_lsp(phase_, method, is_request);
    case Protocol::mcp:
        return admit_mcp(phase_, method, is_request);
    }
    return Admission::drop;
}

void Lifecycle::initialize_answered() {
    if (phase_ != Phase::uninitialized) {
        throw core::InvariantError("rpc::Lifecycle::initialize_answered",
                                   "initialize answered in phase " + std::string(to_string(phase_)),
                                   "admission must reject a second initialize before dispatch");
    }
    phase_ = Phase::initializing;
}

void Lifecycle::initialized() noexcept {
    if (phase_ == Phase::initializing) {
        phase_ = Phase::running;
    }
}

void Lifecycle::shutdown() {
    if (protocol_ != Protocol::lsp) {
        throw core::InvariantError("rpc::Lifecycle::shutdown", "shutdown on an MCP session",
                                   "MCP has no shutdown request; only LSP registers one");
    }
    shutdown_requested_ = true;
    phase_ = Phase::shut_down;
}

void Lifecycle::exit() noexcept {
    phase_ = Phase::exited;
}

int Lifecycle::exit_code() const noexcept {
    switch (protocol_) {
    case Protocol::lsp:
        return shutdown_requested_ ? 0 : 1;
    case Protocol::mcp:
        return 0;
    }
    return 1;
}

std::string_view negotiate_mcp_version(std::string_view requested) noexcept {
    const auto* match = std::ranges::find(mcp_protocol_versions, requested);
    return match != mcp_protocol_versions.end() ? *match : mcp_protocol_versions.front();
}

} // namespace ulsp::rpc
