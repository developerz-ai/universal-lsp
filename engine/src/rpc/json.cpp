#include "engine/rpc/json.hpp"

#include "engine/core/error.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>

namespace ulsp::rpc {
namespace {

constexpr std::size_t alignment = alignof(std::max_align_t);

MutVal checked(MutVal value) {
    if (value == nullptr) {
        throw std::bad_alloc();
    }
    return value;
}

std::string member_path(const std::string& parent, std::string_view key) {
    return parent + "." + std::string(key);
}

} // namespace

// ---- MessageArena -------------------------------------------------------

MessageArena::MessageArena()
    : initial_(std::make_unique_for_overwrite<std::byte[]>(initial_bytes)),
      resource_(initial_.get(), initial_bytes) {
    alc_.malloc = &MessageArena::allocate;
    alc_.realloc = &MessageArena::reallocate;
    alc_.free = &MessageArena::release;
    alc_.ctx = this;
}

// yyjson is C: an exception must not unwind through it. A null return is its
// out-of-memory signal, which it turns into a read/write error.
void* MessageArena::allocate(void* ctx, std::size_t size) {
    try {
        return static_cast<MessageArena*>(ctx)->resource_.allocate(std::max<std::size_t>(size, 1),
                                                                   alignment);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void* MessageArena::reallocate(void* ctx, void* ptr, std::size_t old_size, std::size_t size) {
    void* grown = allocate(ctx, size);
    if (grown != nullptr && ptr != nullptr) {
        std::memcpy(grown, ptr, std::min(old_size, size));
    }
    return grown; // the old block is reclaimed with the arena
}

void MessageArena::release(void* /*ctx*/, void* /*ptr*/) noexcept {
    // Monotonic: everything is freed together when the message dies.
}

// ---- JsonValue ----------------------------------------------------------

JsonValue::JsonValue(JsonValue&& other) noexcept
    : value_(std::exchange(other.value_, nullptr)), path_(std::move(other.path_)),
      owner_(std::move(other.owner_)) {}

JsonValue& JsonValue::operator=(JsonValue&& other) noexcept {
    if (this != &other) {
        value_ = std::exchange(other.value_, nullptr);
        path_ = std::move(other.path_);
        owner_ = std::move(other.owner_);
    }
    return *this;
}

std::string_view JsonValue::type_name() const noexcept {
    switch (yyjson_get_type(value_)) {
    case YYJSON_TYPE_NULL:
        return "null";
    case YYJSON_TYPE_BOOL:
        return "boolean";
    case YYJSON_TYPE_NUM:
        return "number";
    case YYJSON_TYPE_STR:
        return "string";
    case YYJSON_TYPE_ARR:
        return "array";
    case YYJSON_TYPE_OBJ:
        return "object";
    case YYJSON_TYPE_RAW:
        return "raw";
    case YYJSON_TYPE_NONE:
    default:
        return "absent";
    }
}

void JsonValue::mismatch(std::string_view expected) const {
    throw core::ProtocolError("rpc::JsonValue",
                              path_ + ": expected " + std::string(expected) + ", got " +
                                  std::string(type_name()),
                              "send the field with the type the method's specification gives");
}

JsonValue JsonValue::field(std::string_view key) const {
    if (!present() || is_null()) {
        return {nullptr, member_path(path_, key), owner_};
    }
    if (!is_object()) {
        mismatch("object");
    }
    return {yyjson_obj_getn(value_, key.data(), key.size()), member_path(path_, key), owner_};
}

JsonValue JsonValue::require(std::string_view key) const {
    JsonValue member = field(key);
    if (!member.present()) {
        throw core::ProtocolError("rpc::JsonValue", member.path() + ": required field is missing",
                                  "send the field; the method's specification requires it");
    }
    return member;
}

std::vector<JsonValue> JsonValue::elements() const {
    if (!is_array()) {
        mismatch("array");
    }
    std::vector<JsonValue> out;
    out.reserve(yyjson_arr_size(value_));
    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* element = nullptr;
    yyjson_arr_foreach(value_, index, count, element) {
        out.push_back(JsonValue(element, path_ + "[" + std::to_string(index) + "]", owner_));
    }
    return out;
}

std::string_view JsonValue::as_string() const {
    if (!is_string()) {
        mismatch("string");
    }
    return {yyjson_get_str(value_), yyjson_get_len(value_)};
}

bool JsonValue::as_bool() const {
    if (!yyjson_is_bool(value_)) {
        mismatch("boolean");
    }
    return yyjson_get_bool(value_);
}

std::int64_t JsonValue::as_int() const {
    if (yyjson_is_sint(value_)) {
        return yyjson_get_sint(value_);
    }
    if (yyjson_is_uint(value_)) {
        const std::uint64_t value = yyjson_get_uint(value_);
        if (value <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return static_cast<std::int64_t>(value);
        }
    }
    mismatch("integer in the signed 64-bit range");
}

std::uint32_t JsonValue::as_uint32() const {
    if (yyjson_is_uint(value_)) {
        const std::uint64_t value = yyjson_get_uint(value_);
        if (value <= std::numeric_limits<std::uint32_t>::max()) {
            return static_cast<std::uint32_t>(value);
        }
    }
    mismatch("non-negative 32-bit integer");
}

// ---- JsonDoc ------------------------------------------------------------

JsonDoc JsonDoc::parse(std::string_view text) {
    auto state = std::make_shared<detail::JsonState>();
    yyjson_read_err err{};
    // Without YYJSON_READ_INSITU yyjson never writes to the input; the
    // parameter is non-const only because the in-situ mode shares it.
    char* input = const_cast<char*>(text.data());
    state->doc.reset(
        yyjson_read_opts(input, text.size(), YYJSON_READ_NOFLAG, state->arena.allocator(), &err));
    if (!state->doc) {
        throw core::ProtocolError("rpc::JsonDoc::parse",
                                  "invalid JSON at byte " + std::to_string(err.pos) + ": " +
                                      (err.msg != nullptr ? err.msg : "unknown error"),
                                  "send one complete RFC 8259 JSON value per message");
    }
    return JsonDoc(std::move(state));
}

JsonValue JsonDoc::root() const {
    return {state_ ? yyjson_doc_get_root(state_->doc.get()) : nullptr, "$", state_};
}

// ---- MutDoc -------------------------------------------------------------

MutDoc::MutDoc() : arena_(std::make_unique<MessageArena>()) {
    doc_.reset(yyjson_mut_doc_new(arena_->allocator()));
    if (!doc_) {
        throw std::bad_alloc();
    }
}

MutVal MutDoc::object() {
    return checked(yyjson_mut_obj(doc_.get()));
}

MutVal MutDoc::array() {
    return checked(yyjson_mut_arr(doc_.get()));
}

MutVal MutDoc::string(std::string_view text) {
    if (text.data() == nullptr) { // a default view is "", which yyjson takes for a failed call
        text = "";
    }
    // A Latin-1 source file, a file name: JSON cannot hold their bytes, and an answer
    // that quotes them must not fail over it.
    if (!core::utf8::valid(text)) {
        const std::string repaired = core::utf8::repaired(text);
        return checked(yyjson_mut_strncpy(doc_.get(), repaired.data(), repaired.size()));
    }
    return checked(yyjson_mut_strncpy(doc_.get(), text.data(), text.size()));
}

MutVal MutDoc::path(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return string({reinterpret_cast<const char*>(text.data()), text.size()});
}

MutVal MutDoc::integer(std::int64_t number) {
    return checked(yyjson_mut_sint(doc_.get(), number));
}

MutVal MutDoc::number(double number) {
    return checked(yyjson_mut_real(doc_.get(), number));
}

MutVal MutDoc::boolean(bool value) {
    return checked(yyjson_mut_bool(doc_.get(), value));
}

MutVal MutDoc::null() {
    return checked(yyjson_mut_null(doc_.get()));
}

MutVal MutDoc::copy(const JsonValue& value) {
    if (!value.present()) {
        throw core::InvariantError("rpc::MutDoc::copy", "copy of absent value " + value.path(),
                                   "check present() before copying an optional field");
    }
    return checked(yyjson_val_mut_copy(doc_.get(), value.raw()));
}

void MutDoc::set(MutVal object, std::string_view key, MutVal value) {
    if (!yyjson_mut_obj_add(object, string(key), value)) {
        throw core::InvariantError("rpc::MutDoc::set",
                                   "cannot add '" + std::string(key) + "' to a non-object",
                                   "set() only on values made by object()");
    }
}

MutVal MutDoc::field(MutVal object, std::string_view key) {
    return yyjson_mut_obj_getn(object, key.data(), key.size());
}

void MutDoc::push(MutVal array, MutVal value) {
    if (!yyjson_mut_arr_append(array, value)) {
        throw core::InvariantError("rpc::MutDoc::push", "cannot append to a non-array",
                                   "push() only on values made by array()");
    }
}

std::string MutDoc::write(MutVal root) const {
    std::size_t length = 0;
    yyjson_write_err err{};
    const char* json =
        yyjson_mut_val_write_opts(root, YYJSON_WRITE_NOFLAG, arena_->allocator(), &length, &err);
    if (json == nullptr) {
        throw core::InvariantError("rpc::MutDoc::write",
                                   std::string("yyjson cannot serialise the value: ") +
                                       (err.msg != nullptr ? err.msg : "unknown error"),
                                   "numbers put into a MutDoc must be finite");
    }
    return {json, length};
}

} // namespace ulsp::rpc
