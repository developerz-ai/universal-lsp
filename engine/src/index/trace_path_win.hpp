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

namespace ulsp::indexer::detail {

inline bool same_windows_spelling(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size() || a.size() > std::size_t{std::numeric_limits<int>::max()}) {
        return false;
    }
    const auto size = static_cast<int>(a.size());
    return ::CompareStringOrdinal(a.data(), size, b.data(), size, TRUE) == CSTR_EQUAL;
}

// FindFirstFile reports the final entry's stored name without traversing it.
inline bool names_same_entry(const std::filesystem::path& parent,
                             const std::filesystem::path& written,
                             const std::filesystem::path& trusted) {
    WIN32_FIND_DATAW found{};
    WIN32_FIND_DATAW expected{};
    const auto query = [&](const auto& component, auto& data) {
        const auto path = (parent / component).make_preferred();
        const auto search = ::FindFirstFileW(path.c_str(), &data);
        return search != INVALID_HANDLE_VALUE && ::FindClose(search) != 0;
    };
    return query(written, found) && query(trusted, expected) &&
           std::wstring_view(found.cFileName) == expected.cFileName;
}

inline std::filesystem::path relative_on_local_volume(const std::filesystem::path& written,
                                                      const std::filesystem::path& root) {
    const auto volume = root.root_name().native();
    if (volume.size() != 2 || volume.back() != L':' ||
        !same_windows_spelling(volume, written.root_name().native()) ||
        !written.has_root_directory()) {
        return {}; // UNC, device paths, and other drives need no filesystem access.
    }
    const auto drive = ::GetDriveTypeW(root.root_path().make_preferred().c_str());
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK &&
        drive != DRIVE_CDROM) {
        return {};
    }
    // Only the known workspace directory supplies intermediate path components.
    auto parent = root.root_path();
    const auto relative_written = written.relative_path();
    auto part = relative_written.begin();
    for (const auto& component : root.relative_path()) {
        if (component.empty()) {
            continue;
        }
        if (part == relative_written.end() ||
            (*part != component && (!same_windows_spelling(part->native(), component.native()) ||
                                    !names_same_entry(parent, *part, component)))) {
            return {};
        }
        parent /= component;
        ++part;
    }
    std::filesystem::path relative;
    for (; part != relative_written.end(); ++part) {
        relative /= *part;
    }
    return relative.empty() ? std::filesystem::path(".") : relative;
}

} // namespace ulsp::indexer::detail
#endif // _WIN32
#endif // ULSP_ENGINE_INDEX_TRACE_PATH_WIN_HPP
