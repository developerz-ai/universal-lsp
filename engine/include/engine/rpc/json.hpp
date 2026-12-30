// Thin RAII over yyjson for one JSON-RPC message.
//
// Every message — a parsed request, or a response being built — allocates its
// JSON nodes from its own `MessageArena` and frees them all at once when the
// message dies. Not the thread's `core::JobArena`: a request is decoded on the
// I/O thread and handled on a worker, so its memory must travel with it.
//
// Reading is typed and path-aware: `params.textDocument.uri: expected string,
// got number` is a `ProtocolError` the dispatcher answers as `invalid_params`.
#ifndef ULSP_ENGINE_RPC_JSON_HPP
#define ULSP_ENGINE_RPC_JSON_HPP

#include "engine/core/handles.hpp"

#include <yyjson.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::rpc {

class MessageArena {
public:
    /// One small message fits without touching the upstream allocator.
    static constexpr std::size_t initial_bytes = 4096;

    MessageArena();
    ~MessageArena() = default;
    // yyjson keeps a pointer to `this` in the allocator it was handed.
    MessageArena(const MessageArena&) = delete;
    MessageArena& operator=(const MessageArena&) = delete;
    MessageArena(MessageArena&&) = delete;
    MessageArena& operator=(MessageArena&&) = delete;

    const yyjson_alc* allocator() const noexcept { return &alc_; }

private:
    static void* allocate(void* ctx, std::size_t size);
    static void* reallocate(void* ctx, void* ptr, std::size_t old_size, std::size_t size);
    static void release(void* ctx, void* ptr) noexcept;

    std::unique_ptr<std::byte[]> initial_;
    std::pmr::monotonic_buffer_resource resource_;
    yyjson_alc alc_{};
};

class JsonDoc;

namespace detail {

/// The arena and the yyjson document travel together: yyjson nodes are allocated
/// from the arena, and the allocator holds a pointer back to it.
struct JsonState {
    MessageArena arena; // declared first: outlives doc
    core::YyjsonDoc doc;
};

} // namespace detail

/// A read-only JSON value plus the path that reached it, for errors.
/// The value keeps its source document alive, so it stays valid when the
/// `JsonDoc` it came from is destroyed. Absent (a missing field) is a state of
/// its own, distinct from `null`.
class JsonValue {
public:
    JsonValue() = default;

    JsonValue(const JsonValue&) = default;
    JsonValue& operator=(const JsonValue&) = default;
    JsonValue(JsonValue&& other) noexcept;
    JsonValue& operator=(JsonValue&& other) noexcept;

    bool present() const noexcept { return value_ != nullptr; }

    bool is_null() const noexcept { return yyjson_is_null(value_); }

    bool is_object() const noexcept { return yyjson_is_obj(value_); }

    bool is_array() const noexcept { return yyjson_is_arr(value_); }

    bool is_string() const noexcept { return yyjson_is_str(value_); }

    /// "object", "string", ..., or "absent".
    std::string_view type_name() const noexcept;

    const std::string& path() const noexcept { return path_; }

    yyjson_val* raw() const noexcept { return value_; }

    /// The member `key`; absent when missing. Throws when this is not an object.
    JsonValue field(std::string_view key) const;
    /// The member `key`; throws when missing.
    JsonValue require(std::string_view key) const;

    /// Elements of an array. Throws when this is not an array.
    std::vector<JsonValue> elements() const;

    std::string_view as_string() const;
    bool as_bool() const;
    std::int64_t as_int() const;
    /// LSP's `uinteger`: 0 .. 2^31 - 1 per spec, accepted up to 2^32 - 1.
    std::uint32_t as_uint32() const;

private:
    friend class JsonDoc;

    JsonValue(yyjson_val* value, std::string path, std::shared_ptr<const detail::JsonState> owner)
        : value_(value), path_(std::move(path)), owner_(std::move(owner)) {}

    [[noreturn]] void mismatch(std::string_view expected) const;

    yyjson_val* value_ = nullptr;
    std::string path_;
    /// Keeps the arena and the yyjson document alive while this value is held.
    std::shared_ptr<const detail::JsonState> owner_;
};

/// A parsed message: owns its arena and its document. Move-only.
class JsonDoc {
public:
    /// Throws `ProtocolError` naming the byte position and yyjson's reason.
    static JsonDoc parse(std::string_view text);

    JsonValue root() const;

private:
    explicit JsonDoc(std::shared_ptr<detail::JsonState> state) : state_(std::move(state)) {}

    /// Shared with every JsonValue read from this document; its state lives
    /// until the last such value is gone.
    std::shared_ptr<detail::JsonState> state_;
};

using MutVal = yyjson_mut_val*;

/// A document under construction: a response, a notification, a tool result.
/// Every value it creates belongs to it; strings are copied in.
class MutDoc {
public:
    MutDoc();

    MutVal object();
    MutVal array();
    MutVal string(std::string_view text);
    /// A path of this machine as it writes them, in UTF-8 whatever the code page is.
    MutVal path(const std::filesystem::path& path);
    MutVal integer(std::int64_t number);
    MutVal number(double number);
    MutVal boolean(bool value);
    MutVal null();
    /// Deep copy of a parsed value into this document.
    MutVal copy(const JsonValue& value);

    /// Adds `key: value` to `object` (the key is copied).
    void set(MutVal object, std::string_view key, MutVal value);
    /// What `set` gave `object` under `key`; null: nothing.
    static MutVal field(MutVal object, std::string_view key);
    void push(MutVal array, MutVal value);

    /// Compact JSON of `root` — one line, no raw newline anywhere.
    std::string write(MutVal root) const;

private:
    std::unique_ptr<MessageArena> arena_; // declared first: outlives doc_
    core::YyjsonMutDoc doc_;
};

} // namespace ulsp::rpc

#endif // ULSP_ENGINE_RPC_JSON_HPP
