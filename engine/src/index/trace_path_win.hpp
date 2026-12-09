#ifndef ULSP_ENGINE_INDEX_TRACE_PATH_WIN_HPP
#define ULSP_ENGINE_INDEX_TRACE_PATH_WIN_HPP

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <limits>
#include <string_view>
#include <system_error>

namespace ulsp::indexer::detail {

inline bool same_windows_spelling(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size() || a.size() > std::size_t{std::numeric_limits<int>::max()}) {
        return false;
    }
    const auto size = static_cast<int>(a.size());
    return ::CompareStringOrdinal(a.data(), size, b.data(), size, TRUE) == CSTR_EQUAL;
}

inline std::filesystem::path relative_on_local_volume(const std::filesystem::path& written,
                                                      const std::filesystem::path& root) {
    const auto volume = root.root_name().native();
    if (volume.size() != 2 || volume.back() != L':' ||
        !same_windows_spelling(volume, written.root_name().native())) {
        return {}; // UNC, device paths, and other drives need no filesystem access.
    }
    std::filesystem::path prefix;
    auto part = written.begin();
    for (const auto& component : root) {
        if (component.empty()) {
            continue;
        }
        if (part == written.end() ||
            (*part != component && !same_windows_spelling(part->native(), component.native()))) {
            return {};
        }
        prefix /= *part++;
    }
    const auto drive = ::GetDriveTypeW(root.root_path().make_preferred().c_str());
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK &&
        drive != DRIVE_CDROM) {
        return {};
    }
    // Resolve case variants only for the workspace prefix. The traced file may be absent.
    std::error_code ec;
    if (!std::filesystem::equivalent(prefix, root, ec)) {
        return {};
    }
    std::filesystem::path relative;
    for (; part != written.end(); ++part) {
        relative /= *part;
    }
    return relative.empty() ? std::filesystem::path(".") : relative;
}

} // namespace ulsp::indexer::detail
#endif // _WIN32
#endif // ULSP_ENGINE_INDEX_TRACE_PATH_WIN_HPP
