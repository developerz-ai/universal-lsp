#include "daemon/relay.hpp"

#include "engine/mcp/server.hpp"
#include "engine/rpc/dispatcher.hpp"
#include "engine/rpc/json.hpp"
#include "engine/transport/framing.hpp"
#include "rpc/envelope.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::daemon {
namespace {

constexpr std::size_t read_size = std::size_t{64} << 10U;
/// A buffer that grew over this for one long answer is let go after it.
constexpr std::size_t kept_buffer = std::size_t{1} << 20U;
/// The id of the `initialize` the relay sends for itself: no client of ours counts in words.
constexpr std::string_view resume_id = "ulsp-shim-resume";
constexpr std::string_view initialized_line =
    R"({"jsonrpc":"2.0","method":"notifications/initialized"})"
    "\n";
constexpr std::string_view spaces = " \t\r\n";
/// So many daemons may be gone before a request has reached one, or none can start.
constexpr int most_missed = 5;

core::IoError session_over(const std::string& problem) {
    return core::IoError("daemon shim", problem, "restart the client: it begins a new session");
}

/// Past the string that opens at `at`.
std::size_t past_string(std::string_view json, std::size_t at) {
    for (at = json.find_first_of("\"\\", at + 1); at != std::string_view::npos;
         at = json.find_first_of("\"\\", at)) {
        if (json[at] == '"') {
            return at + 1;
        }
        at += 2; // a backslash and what it escapes
    }
    return json.size();
}

/// Past the value that begins at `at`.
std::size_t past_value(std::string_view json, std::size_t at) {
    std::size_t depth = 0;
    while (at < json.size()) {
        const char c = json[at];
        if (c == '"') {
            at = past_string(json, at);
        } else if (c == '{' || c == '[') {
            ++depth;
            ++at;
            continue;
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                return at; // the end of what the value is in
            }
            --depth;
            ++at;
        } else if (depth == 0) {
            return std::min(json.find_first_of(",]} \t\r\n", at), json.size());
        } else {
            at = std::min(json.find_first_of("\"{}[]", at), json.size());
            continue;
        }
        if (depth == 0) {
            return at;
        }
    }
    return json.size();
}

/// The id of the request that `line` answers, as JSON; "" when it answers none: it is a
/// notification, or a request of the daemon's own. It reads no further than it must, for an
/// answer can have 60 MB: ours have the id before the result.
std::string_view answered_id(std::string_view line) {
    std::string_view id;
    bool answers = false;
    std::size_t at = line.find_first_not_of(spaces);
    if (at == std::string_view::npos || line[at] != '{') {
        return {};
    }
    while (!answers || id.empty()) {
        const std::size_t key = line.find_first_not_of(", \t\r\n", at + 1);
        if (key == std::string_view::npos || line[key] != '"') {
            return {};
        }
        const std::size_t after = past_string(line, key);
        const std::string_view name = line.substr(key, after - key);
        const std::size_t colon = line.find_first_not_of(spaces, after);
        if (colon == std::string_view::npos || line[colon] != ':' || name == R"("method")") {
            return {};
        }
        const std::size_t value = line.find_first_not_of(spaces, colon + 1);
        if (value == std::string_view::npos) {
            return {};
        }
        answers = answers || name == R"("result")" || name == R"("error")";
        if (answers && !id.empty()) {
            break;
        }
        const std::size_t end = past_value(line, value);
        if (name == R"("id")") {
            id = line.substr(value, end - value);
        }
        at = end - 1;
    }
    return id;
}

/// The ids of the requests that `line` answers: several when it answers a batch.
std::vector<rpc::RequestId> answered(std::string_view line) {
    std::vector<rpc::RequestId> ids;
    const auto add = [&](const rpc::JsonValue& value) {
        if (auto id = rpc::detail::parse_request_id(value)) {
            ids.push_back(std::move(*id));
        }
    };
    try {
        if (line.starts_with('[')) {
            const auto doc = rpc::JsonDoc::parse(line);
            for (const auto& element : doc.root().elements()) {
                if (element.is_object() && !element.field("method").present()) {
                    add(element.field("id"));
                }
            }
        } else if (const auto id = answered_id(line); !id.empty()) {
            add(rpc::JsonDoc::parse(id).root());
        }
    } catch (const core::ProtocolError&) {
        ids.clear(); // no JSON: whatever it is, it is the client's to read
    }
    return ids;
}

/// Whether a `tools/call` may have changed a file: no tool does without `apply`
/// (mcp_conformance_test.cpp holds them to it). What is no `false` counts as true, whether the
/// tool would take it or not.
bool may_write(const rpc::JsonValue& params) {
    const auto arguments = params.is_object() ? params.field("arguments") : rpc::JsonValue{};
    const auto apply = arguments.is_object() ? arguments.field("apply") : rpc::JsonValue{};
    return apply.present() && !apply.is_null() && !yyjson_is_false(apply.raw());
}

std::string_view text_of(const rpc::JsonValue& object, std::string_view key) {
    const auto value = object.is_object() ? object.field(key) : rpc::JsonValue{};
    return value.is_string() ? value.as_string() : std::string_view{};
}

} // namespace

void Relay::from_client(std::string_view bytes) {
    if (!mcp_) {
        auto as_it_is = std::make_shared<Message>();
        as_it_is->text = bytes;
        enqueue(std::move(as_it_is));
        return;
    }
    for (auto eol = bytes.find('\n'); eol != std::string_view::npos; eol = bytes.find('\n')) {
        half_ += bytes.substr(0, eol + 1);
        bytes.remove_prefix(eol + 1);
        take_message(std::exchange(half_, {}));
    }
    half_ += bytes;
    if (half_.size() > transport::FrameDecoder::default_max_frame_bytes) {
        auto refused = std::make_shared<Message>(); // the daemon ends the session over it
        refused->text = std::exchange(half_, {});
        enqueue(std::move(refused));
    }
}

void Relay::client_ended() {
    client_ended_ = true;
    half_.clear();
}

void Relay::take_message(std::string text) {
    if (text.find_first_not_of(spaces) == std::string::npos) {
        return;
    }
    auto message = std::make_shared<Message>();
    bool only_tells = true; // notifications, and answers to requests we never make
    const auto take = [&](const rpc::JsonValue& root) {
        const std::string_view method = text_of(root, "method");
        const auto id = root.is_object() ? root.field("id") : rpc::JsonValue{};
        if (method.empty() || id.present()) {
            auto request = rpc::detail::parse_request_id(id);
            if (method.empty() || !request) {
                only_tells = only_tells && request.has_value();
                return;
            }
            only_tells = false;
            const auto params = root.field("params");
            const bool calls = method == "tools/call";
            if (method == "initialize" && protocol_version_.empty()) {
                initialize_id_ = *request;
                rpc::MutDoc doc;
                initialize_params_ = params.present() ? doc.write(doc.copy(params)) : "{}";
            }
            message->may_write = message->may_write || (calls && may_write(params));
            message->asked.push_back(
                {std::move(*request), calls ? std::string(text_of(params, "name")) : ""});
        } else if (method == "notifications/initialized") {
            initialized_ = true;
        } else if (method == "notifications/cancelled") {
            const auto params = root.field("params");
            if (const auto cancelled = rpc::detail::parse_request_id(
                    params.is_object() ? params.field("requestId") : rpc::JsonValue{})) {
                drop(*cancelled);
            }
        }
    };
    try {
        const auto doc = rpc::JsonDoc::parse(text);
        const auto root = doc.root();
        message->batch = root.is_array();
        if (!message->batch) {
            take(root);
        } else {
            const auto elements = root.elements();
            // One that is too large the daemon refuses as a whole, and by no id: nothing in it
            // happens, and no answer to any of it comes.
            const bool runs = elements.size() <= rpc::max_batch;
            only_tells = runs && !elements.empty();
            if (runs) {
                std::ranges::for_each(elements, take);
            }
        }
    } catch (const core::ProtocolError&) {
        only_tells = false; // no JSON: the daemon says so
    }
    if (!up_ && only_tells) {
        return; // the next daemon has nothing it could be about
    }
    message->text = std::move(text);
    if (!message->asked.empty()) {
        owed_.push_back(message);
        if (!up_) {
            return; // `resumed` sends what is owed
        }
    }
    enqueue(std::move(message));
}

void Relay::enqueue(MessagePtr message) {
    waiting_ += message->text.size();
    queue_.push_back(std::move(message));
}

void Relay::drop(const rpc::RequestId& cancelled) {
    std::erase_if(owed_, [&](const MessagePtr& message) {
        std::erase_if(message->asked, [&](const Asked& asked) { return asked.id == cancelled; });
        return message->asked.empty();
    });
}

std::string_view Relay::for_daemon() const {
    return queue_.empty() ? std::string_view{} : std::string_view(queue_.front()->text);
}

void Relay::sent() {
    queue_.front()->sent = true;
    waiting_ -= queue_.front()->text.size();
    queue_.pop_front();
}

std::span<char> Relay::room() {
    if (given_ != 0) { // what is left is the start of a line
        std::copy(buffer_.get() + given_, buffer_.get() + filled_, buffer_.get());
        filled_ -= given_;
        given_ = 0;
    }
    if (filled_ + read_size > size_) {
        resize_buffer(std::max(2 * size_, filled_ + read_size));
    } else if (size_ > kept_buffer && filled_ + read_size <= kept_buffer) {
        resize_buffer(filled_ + read_size);
    }
    return std::span(buffer_.get(), size_).subspan(filled_);
}

/// Not a vector: that would write zeros over all of it before a byte is read.
void Relay::resize_buffer(std::size_t size) {
    auto larger = std::make_unique_for_overwrite<char[]>(size);
    std::copy_n(buffer_.get(), filled_, larger.get());
    buffer_ = std::move(larger);
    size_ = size;
}

std::string_view Relay::from_daemon(std::size_t count) {
    const std::size_t had = filled_;
    filled_ += count;
    const std::string_view all(buffer_.get(), filled_);
    if (!mcp_) {
        given_ = filled_;
        return end_.take(all);
    }
    std::size_t kept = 0;
    // No line ends before `had`: that much was looked at when it came.
    for (auto eol = all.find('\n', had); eol != std::string_view::npos;
         eol = all.find('\n', given_)) {
        const std::string_view line = all.substr(given_, eol + 1 - given_);
        if (pass(line)) {
            if (kept != given_) {
                std::copy(line.begin(), line.end(), buffer_.get() + kept);
            }
            kept += line.size();
        }
        given_ = eol + 1;
    }
    return {buffer_.get(), kept};
}

bool Relay::pass(std::string_view line) {
    if (line.starts_with('\0')) {
        end_.take(line);
        return false;
    }
    const auto ids = answered(line);
    if (ids.empty()) {
        return true;
    }
    if (ids.front() == rpc::RequestId(std::string(resume_id))) {
        check_resumed(line);
        return false;
    }
    if (protocol_version_.empty() && ids.front() == initialize_id_) {
        const auto doc = rpc::JsonDoc::parse(line);
        protocol_version_ = text_of(doc.root().field("result"), "protocolVersion");
    }
    std::erase_if(owed_, [&](const MessagePtr& message) {
        return std::ranges::find(message->asked, ids.front(), &Asked::id) != message->asked.end();
    });
    return true;
}

void Relay::check_resumed(std::string_view answer) const {
    const auto doc = rpc::JsonDoc::parse(answer);
    if (const auto error = doc.root().field("error"); error.present()) {
        throw session_over("the next daemon refused the session: " +
                           std::string(text_of(error, "message")));
    }
    const std::string_view speaks = text_of(doc.root().field("result"), "protocolVersion");
    if (speaks != protocol_version_) {
        throw session_over("the next daemon speaks MCP '" + std::string(speaks) +
                           "' in a session begun with '" + protocol_version_ + "'");
    }
}

std::string Relay::lost() {
    up_ = false;
    given_ = 0;
    filled_ = 0;
    end_ = {};
    queue_.clear();
    waiting_ = 0;
    std::string told;
    std::erase_if(owed_, [&](const MessagePtr& message) {
        const auto why = why_not_again(*message);
        if (why) {
            told += refuse(*message, *why);
        }
        message->again = message->again || message->sent;
        message->sent = false;
        return why.has_value();
    });
    return told;
}

std::optional<core::IoError> Relay::why_not_again(Message& message) {
    if (!message.sent) { // no daemon has had the whole of it: whatever it asks, it is not done
        if (++message.missed < most_missed) {
            return std::nullopt;
        }
        return core::IoError("daemon shim",
                             std::to_string(most_missed) +
                                 " daemons in a row stopped before they took this call",
                             "`ulsp report` says why they stopped");
    }
    if (message.may_write) {
        const auto call =
            std::ranges::find_if(message.asked, [](const Asked& a) { return !a.tool.empty(); });
        return core::IoError(
            "daemon shim",
            "the daemon stopped before it answered " +
                (call == message.asked.end() ? "the call" : "`" + call->tool + "`") +
                ": the change may be on disk, in part or as a whole, or it may not",
            "look first, with `git diff` or in the files it names; make the call again only if "
            "nothing was written");
    }
    if (message.again) {
        return core::IoError("daemon shim",
                             "two daemons stopped before they answered this: it is not sent to a "
                             "third",
                             "ask for less at once; `ulsp report` says why they stopped");
    }
    return std::nullopt;
}

void Relay::resumed() {
    up_ = true;
    const std::deque<MessagePtr> arrived = std::exchange(queue_, {}); // while there was none
    waiting_ = 0;
    std::deque<MessagePtr> first(owed_.begin(), owed_.end());
    if (!protocol_version_.empty()) {
        auto replay = std::make_shared<Message>();
        replay->text = R"({"jsonrpc":"2.0","id":")" + std::string(resume_id) +
                       R"(","method":"initialize","params":)" + initialize_params_ + "}\n";
        first.push_front(std::move(replay));
    }
    if (initialized_ && !first.empty()) { // behind the `initialize`, the relay's or the client's
        auto line = std::make_shared<Message>();
        line->text = initialized_line;
        first.insert(first.begin() + 1, std::move(line));
    }
    std::ranges::for_each(first, [this](const MessagePtr& message) { enqueue(message); });
    std::ranges::for_each(arrived, [this](const MessagePtr& message) { enqueue(message); });
}

std::string Relay::give_up(const core::Error& why) {
    std::string told;
    for (const MessagePtr& message : std::exchange(owed_, {})) {
        told += refuse(*message, why);
    }
    return told;
}

std::string Relay::refuse(const Message& message, const core::Error& why) {
    std::string out;
    for (const Asked& asked : message.asked) {
        out += out.empty() ? "" : ",";
        if (asked.tool.empty()) {
            out += rpc::error_response(asked.id, rpc::ErrorCode::internal_error, why.what());
            continue;
        }
        rpc::MutDoc doc;
        const auto result = mcp::result_of(doc, {mcp::error_text(why), true});
        out += rpc::detail::result_response(doc, asked.id, result);
    }
    return (message.batch ? "[" + out + "]" : out) + "\n";
}

} // namespace ulsp::daemon
