#ifndef ULSP_ENGINE_CACHE_MARKER_FILES_HPP
#define ULSP_ENGINE_CACHE_MARKER_FILES_HPP

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace ulsp::cache::detail {

void write_marker_files(const std::filesystem::path& root, std::string_view json);

std::string marker_temp_name(std::uint64_t process);
[[noreturn]] void marker_io_error(std::string_view action, const std::filesystem::path& path,
                                  std::error_code error);

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_CACHE_MARKER_FILES_HPP
