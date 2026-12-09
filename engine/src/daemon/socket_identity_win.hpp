#ifndef ULSP_ENGINE_DAEMON_SOCKET_IDENTITY_WIN_HPP
#define ULSP_ENGINE_DAEMON_SOCKET_IDENTITY_WIN_HPP

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <aclapi.h>
#include <sddl.h>
#include <windows.h>

#include <memory>
#include <string>
#include <string_view>

namespace ulsp::daemon::detail {

inline bool owner_only_pipe(HANDLE pipe, const std::string& sid) {
    PSID expected = nullptr;
    if (::ConvertStringSidToSidA(sid.c_str(), &expected) == 0) {
        return false;
    }
    const std::unique_ptr<void, decltype(&::LocalFree)> owned_sid(expected, ::LocalFree);
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const auto error = ::GetSecurityInfo(pipe, SE_KERNEL_OBJECT,
                                         OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                         &owner, nullptr, &acl, nullptr, &descriptor);
    const std::unique_ptr<void, decltype(&::LocalFree)> owned_descriptor(descriptor, ::LocalFree);
    if (error != ERROR_SUCCESS || owner == nullptr || !::EqualSid(owner, expected) ||
        acl == nullptr || acl->AceCount != 1) {
        return false;
    }
    void* entry = nullptr;
    if (::GetAce(acl, 0, &entry) == 0 ||
        static_cast<const ACE_HEADER*>(entry)->AceType != ACCESS_ALLOWED_ACE_TYPE) {
        return false;
    }
    auto* allow = static_cast<ACCESS_ALLOWED_ACE*>(entry);
    return ::EqualSid(&allow->SidStart, expected) != 0;
}

} // namespace ulsp::daemon::detail
#endif // _WIN32
#endif // ULSP_ENGINE_DAEMON_SOCKET_IDENTITY_WIN_HPP
