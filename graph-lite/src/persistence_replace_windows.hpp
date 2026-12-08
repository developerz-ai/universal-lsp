// Win32 primitives for publishing a snapshot with one same-directory rename. Private
// to the replacement: included by persistence_replace.cpp only, and only on Windows.
//
// Everything here addresses the destination directory through one pinned handle, so a
// junction or other reparse point retargeted inside the path cannot move the staged
// file or redirect the rename.
#pragma once

#ifdef _WIN32

#include <aclapi.h>
#include <windows.h>
#include <winternl.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <string>
#include <vector>

// The Windows SDK's winternl.h declares NtCreateFile but not NtSetInformationFile;
// ntdll exports it, with this signature (documented in the WDK's wdm.h, which
// cannot be included from user-mode C++).
extern "C" NTSTATUS NTAPI NtSetInformationFile(HANDLE file, PIO_STATUS_BLOCK io_status,
                                               PVOID information, ULONG length,
                                               FILE_INFORMATION_CLASS information_class);

namespace graph_lite::internal {
namespace {

// A handle that closes itself. A failure path that forgets CloseHandle leaves the
// snapshot locked, and the next save then fails for no visible reason.
struct HandleOwner {
    HANDLE handle = INVALID_HANDLE_VALUE;

    HandleOwner() = default;
    HandleOwner(const HandleOwner&) = delete;
    HandleOwner& operator=(const HandleOwner&) = delete;

    ~HandleOwner() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
};

// Owns the LocalAlloc block returned by SetEntriesInAcl.
struct LocalBlock {
    PSECURITY_DESCRIPTOR block = nullptr;

    LocalBlock() = default;
    LocalBlock(const LocalBlock&) = delete;
    LocalBlock& operator=(const LocalBlock&) = delete;

    ~LocalBlock() {
        if (block)
            LocalFree(block);
    }
};

// Creates or opens `name` as a child of an open directory handle. This is the only
// create path in the replacement on purpose: resolving the directory path again would
// let a retargeted junction redirect the operation after the directory was pinned.
inline NTSTATUS open_beneath(HANDLE directory, const std::wstring& name, ACCESS_MASK access,
                             ULONG share, ULONG disposition, ULONG options, HANDLE* out,
                             PSECURITY_DESCRIPTOR security = nullptr) {
    UNICODE_STRING object{};
    object.Buffer = const_cast<PWSTR>(name.c_str());
    object.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    object.MaximumLength = static_cast<USHORT>(object.Length + sizeof(wchar_t));
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &object, OBJ_CASE_INSENSITIVE, directory, security);
    IO_STATUS_BLOCK status{};
    return NtCreateFile(out, access, &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, share,
                        disposition, options, nullptr, 0);
}

// An owner-only, inheritance-proof DACL: what the POSIX path gets from a 0700
// staging directory and a 0600 file.
inline int owner_only_dacl(LocalBlock* owner, PACL* out) {
    HandleOwner token;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token.handle)) {
        if (GetLastError() != ERROR_NO_TOKEN ||
            !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.handle))
            return EPERM;
    }
    DWORD size = 0;
    (void)GetTokenInformation(token.handle, TokenUser, nullptr, 0, &size);
    if (size == 0)
        return EPERM;
    std::vector<unsigned char> buffer(size);
    if (!GetTokenInformation(token.handle, TokenUser, buffer.data(), size, &size))
        return EPERM;
    const PSID user = reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid;
    EXPLICIT_ACCESSW entry{};
    entry.grfAccessPermissions = GENERIC_ALL;
    entry.grfAccessMode = SET_ACCESS;
    entry.grfInheritance = NO_INHERITANCE;
    entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entry.Trustee.TrusteeType = TRUSTEE_IS_USER;
    entry.Trustee.ptstrName = reinterpret_cast<LPWSTR>(user);
    PACL acl = nullptr;
    if (SetEntriesInAclW(1, &entry, nullptr, &acl) != ERROR_SUCCESS)
        return EPERM;
    owner->block = reinterpret_cast<PSECURITY_DESCRIPTOR>(acl);
    *out = acl;
    return 0;
}

// MS-FSCC FILE_RENAME_INFORMATION_EX. Spelled out here because the SDK structs for
// this class are gated behind a newer SDK than the build may see, and because the
// classic class shares no layout with it (a one-byte ReplaceIfExists).
struct RenameInformationEx {
    ULONG flags;
    HANDLE root_directory;
    ULONG name_length;
    wchar_t name[1];
};

// The wire layout is the contract: a field out of place renames the wrong name or
// reads a garbage length, and the save corrupts a directory entry.
static_assert(offsetof(RenameInformationEx, flags) == 0);
static_assert(offsetof(RenameInformationEx, root_directory) == sizeof(HANDLE));
static_assert(offsetof(RenameInformationEx, name_length) == 2 * sizeof(HANDLE));
static_assert(offsetof(RenameInformationEx, name) == 2 * sizeof(HANDLE) + 4);
static_assert(sizeof(RenameInformationEx) == (sizeof(HANDLE) == 8 ? 24 : 16));

// Published through NtSetInformationFile rather than SetFileInformationByHandle:
// the Win32 wrapper refuses a non-null RootDirectory with ERROR_INVALID_PARAMETER
// for both rename classes, so a rooted relative name is only honoured here.
//
// Value 65 is the FILE_INFORMATION_CLASS ordinal of FileRenameInformationEx, checked
// against this toolchain's ddk/wdm.h, which cannot be included from C++ (it redeclares
// InterlockedBitTestAndSet), so the check is a C static assertion, not one here:
//   _Static_assert((int)FileRenameInformationEx == 65, "");
constexpr ULONG rename_information_ex_class = 65;
// No REPLACE_IF_EXISTS: the kernel must refuse any concurrent destination,
// regardless of its identity or a permission revocation during staging.
constexpr ULONG rename_flags = 0;

// Renames `staged` to an absent `name` inside the pinned directory.
inline bool publish_beneath(HANDLE staged, HANDLE directory, const std::wstring& name) {
    const ULONG name_bytes = static_cast<ULONG>(name.size() * sizeof(wchar_t));
    // MS-FSCC: the element MUST be at least 24 bytes, so a short leaf gets padding.
    const size_t needed = std::max<size_t>(sizeof(RenameInformationEx) + name_bytes, 24);
    std::vector<unsigned char> storage(needed, 0);
    auto* rename = reinterpret_cast<RenameInformationEx*>(storage.data());
    rename->flags = rename_flags;
    rename->root_directory = directory;
    rename->name_length = name_bytes;
    std::copy_n(name.c_str(), name.size(), rename->name);
    IO_STATUS_BLOCK status{};
    const NTSTATUS renamed =
        NtSetInformationFile(staged, &status, rename, static_cast<ULONG>(storage.size()),
                             static_cast<FILE_INFORMATION_CLASS>(rename_information_ex_class));
    return NT_SUCCESS(renamed);
}
} // namespace
} // namespace graph_lite::internal

#endif // _WIN32
