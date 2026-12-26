// Private to the daemon: what the shim knows of the session it carries, so that the session
// outlives the daemon that serves it (docs/engine/daemon.md, "A session outlives its
// daemon"). Bytes in, bytes out: no descriptor, no thread, no clock. pump.cpp does the
// reading and writing around it, and locks.
//
// MCP passes in whole messages, both ways: a daemon that dies in the middle of one leaves
// half a line, which neither the client nor the next daemon may see. The relay remembers how
// the session began and each request until its answer has come. The next daemon is told of
// both, with three limits:
//
//   - a call that may have written is not sent again. Its client is told that nobody knows
//   - a request is sent again once: one that ends every daemon it reaches ends two
//   - what nobody waits for (a notification, a cancelled request) is not repeated
//
// LSP passes as it comes and ends with its daemon. An editor's unsaved text is in there: a
// daemon that does not have it would answer from the disk, and be wrong.
#ifndef ULSP_ENGINE_SRC_DAEMON_RELAY_HPP
#define ULSP_ENGINE_SRC_DAEMON_RELAY_HPP

#include "engine/core/error.hpp"
#include "engine/daemon/protocol.hpp"
#include "engine/rpc/message.hpp"
#include "engine/rpc/session.hpp"

#include <cstddef>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::daemon {

class Relay {
public:
    explicit Relay(rpc::Protocol protocol) : mcp_(protocol == rpc::Protocol::mcp) {}

    bool outlives_daemon() const noexcept { return mcp_; }

    /// The client wrote `bytes`.
    void from_client(std::string_view bytes);
    /// Its input ended: it asks nothing more, and still reads.
    void client_ended();

    /// The next message for the daemon, "" for none. It stays where it is until `sent` or
    /// `lost`, whatever either side says meanwhile.
    std::string_view for_daemon() const;
    /// The daemon has been given all of it.
    void sent();

    /// How many bytes wait to be given to it.
    std::size_t waiting() const noexcept { return waiting_; }

    /// The client's input ended, and the daemon has all that came before.
    bool nothing_more() const noexcept { return client_ended_ && queue_.empty(); }

    /// Where to read what the daemon says next: a call to `from_daemon` ends its use.
    std::span<char> room();
    /// The daemon wrote `count` bytes to `room()`. What the client gets of it: valid until
    /// the next `room()`. An IoError when the session cannot go on at this daemon.
    std::string_view from_daemon(std::size_t count);

    /// The code the daemon ended the session with; nullopt when it did not.
    std::optional<int> exit_code() const { return end_.exit_code(); }

    /// The daemon is gone, and with it what it had said of a message. What the client is
    /// told at once: the calls that nobody can repeat for it.
    std::string lost();

    /// Whether there is something to ask the next one.
    bool needs_daemon() const noexcept { return !owed_.empty() || !queue_.empty(); }

    /// Another daemon has taken the session: it is told what the last one knew.
    void resumed();

    /// No daemon will take it: the answers to whoever still waits for one.
    std::string give_up(const core::Error& why);

private:
    /// One request in a message: a batch has several.
    struct Asked {
        rpc::RequestId id;
        std::string tool; // it calls this one; "" for any other method
    };

    struct Message {
        std::string text; // with its newline
        std::vector<Asked> asked;
        bool batch = false;
        bool may_write = false;
        bool sent = false;  // to the daemon that is there, or was
        bool again = false; // it was sent to one that is gone
        int missed = 0;     // daemons that went before they had it
    };

    using MessagePtr = std::shared_ptr<Message>;

    void take_message(std::string text);
    void enqueue(MessagePtr message);
    void drop(const rpc::RequestId& cancelled);
    /// Whether the client gets `line`, which the daemon said.
    bool pass(std::string_view line);
    void check_resumed(std::string_view answer) const;
    /// Why the next daemon does not get `message`; nullopt when it does.
    static std::optional<core::IoError> why_not_again(Message& message);
    static std::string refuse(const Message& message, const core::Error& why);
    void resize_buffer(std::size_t size);

    bool mcp_;
    bool up_ = true; // there is a daemon
    bool client_ended_ = false;

    std::string half_;             // the client's message that has not ended yet
    std::deque<MessagePtr> queue_; // for the daemon; the first may be on its way
    std::size_t waiting_ = 0;      // the bytes in it
    std::vector<MessagePtr> owed_; // not answered, as they came

    /// How the session began: the client's `initialize`, and what came of it.
    std::string initialize_params_;
    std::optional<rpc::RequestId> initialize_id_;
    std::string protocol_version_; // as the first daemon answered; "" before it did
    bool initialized_ = false;

    std::unique_ptr<char[]> buffer_; // what the daemon said
    std::size_t size_ = 0;
    std::size_t filled_ = 0;
    std::size_t given_ = 0; // of it, what the client has
    SessionEnd end_;
};

} // namespace ulsp::daemon

#endif // ULSP_ENGINE_SRC_DAEMON_RELAY_HPP
