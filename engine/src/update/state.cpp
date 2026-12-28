#include "engine/update/state.hpp"

#include "engine/core/file_lock.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/move_file.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"

#include <yyjson.h>

#include <cstdint>
#include <cstdlib>
#include <format>
#include <system_error>
#include <utility>

namespace ulsp::update {
namespace fs = std::filesystem;

namespace {

/// Some hundred bytes; more is another file.
constexpr std::size_t kMaxState = std::size_t{64} << 10U;

/// A time this file may hold, in seconds: until 2255, which the clock of every platform has.
constexpr std::int64_t kMaxTime = 9'000'000'000;

core::IoError state_error(const fs::path& path, const std::string& problem) {
    return core::IoError("update::state", path.string() + ": " + problem,
                         "fix or delete the file: it holds what you chose with `ulsp update "
                         "--auto`, `--notice` and `--version`");
}

std::int64_t seconds_of(WallTime time) {
    return std::chrono::floor<std::chrono::seconds>(time).time_since_epoch().count();
}

using Bytes = core::Handle<char, std::free>;

/// One JSON object, read key by key. The first that is not what it should be is `problem`.
class Reader {
public:
    explicit Reader(yyjson_val* object) : object_(object) {}

    void read(const char* key, bool& into) {
        if (yyjson_val* value = find(key); value != nullptr) {
            check(key, yyjson_is_bool(value), "is neither true nor false");
            into = yyjson_get_bool(value);
        }
    }

    void read(const char* key, std::string& into) {
        if (yyjson_val* value = find(key); value != nullptr) {
            check(key, yyjson_is_str(value), "is no text");
            into = text_of(value);
        }
    }

    void read(const char* key, std::uint32_t& into) {
        if (yyjson_val* value = find(key); value != nullptr) {
            const std::uint64_t count = yyjson_get_uint(value);
            const bool good = yyjson_is_uint(value) && std::in_range<std::uint32_t>(count);
            check(key, good, "is no count");
            into = good ? static_cast<std::uint32_t>(count) : 0;
        }
    }

    void read(const char* key, std::optional<Version>& into) {
        if (yyjson_val* value = find(key); value != nullptr) {
            into = parse_version(text_of(value));
            check(key, into.has_value(), "is no version");
        }
    }

    void read(const char* key, std::optional<WallTime>& into) {
        if (yyjson_val* value = find(key); value != nullptr) {
            const std::int64_t at = yyjson_is_int(value) ? yyjson_get_sint(value) : -1;
            const bool good = at >= 0 && at <= kMaxTime;
            check(key, good, "is no time");
            into = WallTime{std::chrono::seconds{good ? at : 0}};
        }
    }

    void read(const char* key, std::optional<UpdateState::Update>& into) {
        yyjson_val* value = find(key);
        if (value == nullptr) {
            return;
        }
        Reader update(value);
        std::optional<Version> from;
        std::optional<Version> to;
        std::optional<WallTime> at;
        update.read("from", from);
        update.read("to", to);
        update.read("at", at);
        check(key, update.problem.empty() && from && to && at, "is no update");
        if (from && to && at) {
            into = UpdateState::Update{*from, *to, *at};
        }
    }

    std::string problem;

private:
    yyjson_val* find(const char* key) const { return yyjson_obj_get(object_, key); }

    static std::string text_of(yyjson_val* value) {
        return yyjson_is_str(value) ? std::string(yyjson_get_str(value), yyjson_get_len(value))
                                    : std::string();
    }

    void check(const char* key, bool good, const char* wrong) {
        if (!good && problem.empty()) {
            problem = "\"" + std::string(key) + "\" " + wrong;
        }
    }

    yyjson_val* object_;
};

/// The file, and what it says.
struct Stored {
    core::YyjsonDoc doc; // empty: there is no file
    UpdateState state;
};

Stored read_stored(const fs::path& path) {
    std::error_code error;
    const auto kind = fs::symlink_status(path, error).type();
    if (kind == fs::file_type::not_found) {
        return Stored{};
    }
    // Of a regular file alone: a FIFO there would hold up the session that looks.
    const std::optional<std::string> text = core::read_regular_file(path, kMaxState + 1);
    if (!text) {
        throw state_error(path, "cannot be read as a regular file");
    }
    Stored stored{core::YyjsonDoc(text->size() > kMaxState
                                      ? nullptr
                                      : yyjson_read(text->data(), text->size(), 0)),
                  {}};
    yyjson_val* root = stored.doc ? yyjson_doc_get_root(stored.doc.get()) : nullptr;
    if (!yyjson_is_obj(root)) {
        throw state_error(path, "not a JSON object");
    }
    UpdateState& state = stored.state;
    Reader reader(root);
    reader.read("notice", state.notice);
    reader.read("last_check", state.last_check);
    reader.read("failures", state.failures);
    reader.read("auto", state.automatic);
    reader.read("pinned", state.pinned);
    reader.read("skipped", state.skipped);
    reader.read("last_result", state.last_result);
    reader.read("next_major", state.next_major);
    reader.read("last_update", state.last_update);
    if (!reader.problem.empty()) {
        throw state_error(path, reader.problem);
    }
    return stored;
}

/// Sets keys of one object, or takes them out again.
class Writer {
public:
    Writer(yyjson_mut_doc* doc, yyjson_mut_val* object) : doc_(doc), object_(object) {}

    void put(const char* key, yyjson_mut_val* value) {
        yyjson_mut_obj_remove_key(object_, key);
        if (value != nullptr) {
            yyjson_mut_obj_add(object_, yyjson_mut_str(doc_, key), value);
        }
    }

    void put(const char* key, bool value) { put(key, yyjson_mut_bool(doc_, value)); }

    void put(const char* key, const std::string& text) {
        put(key, text.empty() ? nullptr : yyjson_mut_strncpy(doc_, text.data(), text.size()));
    }

    void put(const char* key, std::uint32_t count) {
        put(key, count == 0 ? nullptr : yyjson_mut_uint(doc_, count));
    }

    void put(const char* key, const std::optional<Version>& version) {
        put(key, version ? version->to_string() : std::string());
    }

    void put(const char* key, const std::optional<WallTime>& time) {
        put(key, time ? yyjson_mut_sint(doc_, seconds_of(*time)) : nullptr);
    }

private:
    yyjson_mut_doc* doc_;
    yyjson_mut_val* object_;
};

/// `state` over what `stored` holds, so a key of a later version is still there.
std::string json_of(const UpdateState& state, const Stored& stored) {
    const core::YyjsonMutDoc doc(stored.doc ? yyjson_doc_mut_copy(stored.doc.get(), nullptr)
                                            : yyjson_mut_doc_new(nullptr));
    if (!stored.doc) {
        yyjson_mut_doc_set_root(doc.get(), yyjson_mut_obj(doc.get()));
    }
    Writer out(doc.get(), yyjson_mut_doc_get_root(doc.get()));
    out.put("notice", state.notice);
    out.put("last_check", state.last_check);
    out.put("failures", state.failures);
    out.put("auto", state.automatic);
    out.put("pinned", state.pinned);
    out.put("skipped", state.skipped);
    out.put("last_result", state.last_result);
    out.put("next_major", state.next_major);
    yyjson_mut_val* update = nullptr;
    if (state.last_update) {
        update = yyjson_mut_obj(doc.get());
        Writer last(doc.get(), update);
        last.put("from", state.last_update->from.to_string());
        last.put("to", state.last_update->to.to_string());
        last.put("at", std::optional(state.last_update->at));
    }
    out.put("last_update", update);
    std::size_t size = 0;
    const Bytes text(yyjson_mut_write(doc.get(), 0, &size));
    if (!text) {
        throw core::InvariantError("update::state", "cannot write the state as JSON",
                                   "every value of it is text, a number or an object of them");
    }
    return std::string(text.get(), size) + "\n";
}

void publish(const fs::path& path, const std::string& json) {
    fs::path staging = path;
    staging += ".next"; // the lock's holder alone writes it; one that was killed left it
    std::error_code error;
    fs::remove(staging, error);
    core::NewFile file(staging);
    file.write(json);
    file.sync();
    file.close();
    error = core::move_file(staging, path);
    if (error) {
        throw state_error(path, "cannot replace: " + error.message());
    }
}

} // namespace

core::Result<fs::path> state_dir() {
#if defined(_WIN32)
    if (const char* local = std::getenv("LOCALAPPDATA"); local != nullptr && *local != '\0') {
        return fs::path(local) / "ulsp";
    }
    return core::fail(core::ConfigError("update::state_dir", "LOCALAPPDATA is not set",
                                        "run ulsp from a normal user session"));
#else
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg != nullptr && *xdg == '/') {
        return fs::path(xdg) / "ulsp";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home == '/') {
        return fs::path(home) / ".local" / "state" / "ulsp";
    }
    return core::fail(core::ConfigError("update::state_dir",
                                        "neither XDG_STATE_HOME nor HOME is "
                                        "an absolute path",
                                        "set HOME"));
#endif
}

fs::path state_file(const fs::path& dir) {
    return dir / "update.json";
}

core::Result<UpdateState> load_state(const fs::path& dir) {
    try {
        return read_stored(state_file(dir)).state;
    } catch (const core::IoError& e) {
        return core::fail(e);
    }
}

core::Result<UpdateState> change_state(const fs::path& dir,
                                       const std::function<void(UpdateState&)>& change) {
    if (const auto error = core::create_private_directories(dir)) {
        return core::fail(state_error(dir, "cannot create: " + error.message()));
    }
    const fs::path path = state_file(dir);
    try {
        const core::FileLock alone = core::FileLock::lock(dir / "update.json.lock");
        const Stored stored = read_stored(path);
        UpdateState state = stored.state;
        change(state);
        if (state != stored.state) {
            publish(path, json_of(state, stored));
        }
        return state;
    } catch (const core::IoError& e) {
        return core::fail(e);
    }
}

std::string utc_text(WallTime time) {
    return std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::seconds>(time));
}

} // namespace ulsp::update
