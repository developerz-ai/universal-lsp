#ifndef ULSP_ENGINE_CORE_PATH_ENCODING_HPP
#define ULSP_ENGINE_CORE_PATH_ENCODING_HPP

#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::core {

// Workspace keys use slash-separated UTF-8 on Windows and native bytes on POSIX.
inline std::filesystem::path path_from_utf8(std::string_view bytes) {
#ifdef _WIN32
    return std::filesystem::path(std::u8string(bytes.begin(), bytes.end()));
#else
    return std::filesystem::path(bytes);
#endif
}

inline std::string path_to_utf8(const std::filesystem::path& path) {
    const auto bytes = path.generic_u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// `path`, which lies below `root`, as an answer says it: from there, with `/` on every system.
inline std::string path_beneath(const std::filesystem::path& root,
                                const std::filesystem::path& path) {
    return path_to_utf8(path.lexically_relative(root));
}

/// As the system writes it, in UTF-8: a root in an answer, for a person to read and for a
/// `projectPath` to say again. `path::string()` is in the code page on Windows.
inline std::string path_text(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_PATH_ENCODING_HPP
