#ifndef ULSP_ENGINE_SRC_CORE_PRIVATE_DIR_SECURITY_WIN_HPP
#define ULSP_ENGINE_SRC_CORE_PRIVATE_DIR_SECURITY_WIN_HPP

#if defined(_WIN32)

#include <windows.h>

#include <cstddef>
#include <filesystem>
#include <vector>

namespace ulsp::core::detail {

inline bool same_named_file(HANDLE held, const std::filesystem::path& path) {
    const HANDLE named = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (named == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION held_info{};
    BY_HANDLE_FILE_INFORMATION named_info{};
    const bool same = GetFileInformationByHandle(held, &held_info) != 0 &&
                      GetFileInformationByHandle(named, &named_info) != 0 &&
                      held_info.dwVolumeSerialNumber == named_info.dwVolumeSerialNumber &&
                      held_info.nFileIndexHigh == named_info.nFileIndexHigh &&
                      held_info.nFileIndexLow == named_info.nFileIndexLow;
    CloseHandle(named);
    return same;
}

inline bool enabled_administrator_owner(PSID owner) {
    BOOL enabled = FALSE;
    return ::IsWellKnownSid(owner, WinBuiltinAdministratorsSid) != 0 &&
           ::CheckTokenMembership(nullptr, owner, &enabled) != 0 && enabled != FALSE;
}

inline std::vector<std::byte> file_security(const std::filesystem::path& path,
                                            SECURITY_INFORMATION flags) {
    DWORD size = 0;
    (void)::GetFileSecurityW(path.c_str(), flags, nullptr, 0, &size);
    std::vector<std::byte> descriptor(size);
    if (descriptor.empty() ||
        !::GetFileSecurityW(path.c_str(), flags, descriptor.data(), size, &size)) {
        return {};
    }
    return descriptor;
}

inline bool grants_only_owner_writes(ACL* dacl, PSID user) {
    if (dacl == nullptr) {
        return false;
    }
    constexpr DWORD writes = GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA |
                             FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD | DELETE |
                             WRITE_DAC | WRITE_OWNER;
    for (DWORD i = 0; i < dacl->AceCount; ++i) {
        void* raw = nullptr;
        if (::GetAce(dacl, i, &raw) == 0) {
            return false;
        }
        const auto& header = *static_cast<ACE_HEADER*>(raw);
        if ((header.AceFlags & INHERIT_ONLY_ACE) != 0 || header.AceType == ACCESS_DENIED_ACE_TYPE) {
            continue;
        }
        if (header.AceType != ACCESS_ALLOWED_ACE_TYPE) {
            return false;
        }
        auto& ace = *static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if ((ace.Mask & writes) != 0 && ::EqualSid(&ace.SidStart, user) == 0 &&
            ::IsWellKnownSid(&ace.SidStart, WinLocalSystemSid) == 0 &&
            ::IsWellKnownSid(&ace.SidStart, WinBuiltinAdministratorsSid) == 0 &&
            ::IsWellKnownSid(&ace.SidStart, WinCreatorOwnerRightsSid) == 0) {
            return false;
        }
    }
    return true;
}

} // namespace ulsp::core::detail

#endif // _WIN32

#endif // ULSP_ENGINE_SRC_CORE_PRIVATE_DIR_SECURITY_WIN_HPP
