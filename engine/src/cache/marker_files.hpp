#ifndef ULSP_ENGINE_CACHE_MARKER_FILES_HPP
#define ULSP_ENGINE_CACHE_MARKER_FILES_HPP

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

namespace ulsp::cache::detail {

struct MarkerHooks {
    std::function<std::string()> next_temp_name;
    std::function<void(const std::filesystem::path&)> staged;
    std::function<int(int, const char*, int, const char*)> rename{};
    /// With the new marker directory open and its mode not yet mended.
    std::function<void()> preparing_directory{};
};

void write_marker_files(const std::filesystem::path& root, std::string_view json,
                        const MarkerHooks& hooks = {}, std::string_view index_cache = {});

std::string marker_temp_name(const std::filesystem::path& path, const MarkerHooks& hooks);
[[noreturn]] void marker_io_error(std::string_view action, const std::filesystem::path& path,
                                  std::error_code error);

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_CACHE_MARKER_FILES_HPP
