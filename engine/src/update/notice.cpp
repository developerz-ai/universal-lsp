#include "engine/update/notice.hpp"

#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"

#include <yyjson.h>

#include <array>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace ulsp::update {
namespace fs = std::filesystem;

namespace {

constexpr std::chrono::hours kInterval{24};

/// The interactive commands a notice may follow. `serve` is absent by design:
/// a serving process never touches the network (ADR 0016).
constexpr std::array<std::string_view, 7> kInteractive{"--version", "-V",      "--help",   "-h",
                                                       "help",      "install", "uninstall"};

bool set(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0';
}

core::IoError state_error(const fs::path& path, const std::string& problem) {
    return core::IoError("update::state", path.string() + ": " + problem,
                         "fix or delete the file; it only holds the update-notice setting");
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

core::Result<UpdateState> load_state(const fs::path& dir) {
    const fs::path path = dir / "update.json";
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return UpdateState{};
    }
    std::stringstream text;
    text << in.rdbuf();
    const std::string json = text.str();
    const core::YyjsonDoc doc(yyjson_read(json.data(), json.size(), 0));
    yyjson_val* root = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    if (!yyjson_is_obj(root)) {
        return core::fail(state_error(path, "not a JSON object"));
    }
    UpdateState state;
    state.notice = yyjson_get_bool(yyjson_obj_get(root, "notice"));
    if (yyjson_val* last = yyjson_obj_get(root, "last_check"); yyjson_is_int(last)) {
        state.last_check =
            std::chrono::system_clock::time_point{std::chrono::seconds{yyjson_get_sint(last)}};
    }
    return state;
}

core::Result<std::monostate> save_state(const fs::path& dir, const UpdateState& state) {
    if (const auto error = core::create_private_directories(dir)) {
        return core::fail(state_error(dir, "cannot create: " + error.message()));
    }
    std::string json = std::string("{\"notice\":") + (state.notice ? "true" : "false");
    if (state.last_check) {
        json +=
            ",\"last_check\":" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                                    state.last_check->time_since_epoch())
                                                    .count());
    }
    json += "}\n";
    const fs::path path = dir / "update.json";
    const fs::path staging = dir / "update.json.new";
    {
        std::ofstream out(staging, std::ios::binary | std::ios::trunc);
        out << json;
        if (!out) {
            return core::fail(state_error(staging, "cannot write"));
        }
    }
    std::error_code error;
    fs::rename(staging, path, error);
    if (error) {
        return core::fail(state_error(path, "cannot replace: " + error.message()));
    }
    return std::monostate{};
}

bool notice_due(const NoticeInputs& inputs) {
    if (!inputs.state.notice || !inputs.stderr_is_terminal || inputs.environment_opted_out ||
        inputs.args.empty()) {
        return false;
    }
    bool interactive = false;
    for (const std::string_view command : kInteractive) {
        interactive = interactive || inputs.args.front() == command;
    }
    if (!interactive) {
        return false;
    }
    // A clock that went backwards counts as "checked recently", not "never".
    return !inputs.state.last_check || inputs.now - *inputs.state.last_check >= kInterval ||
           inputs.now < *inputs.state.last_check - kInterval;
}

bool environment_opted_out() {
    return set("CI") || set("DO_NOT_TRACK") || set("ULSP_NO_UPDATE_CHECK");
}

} // namespace ulsp::update
