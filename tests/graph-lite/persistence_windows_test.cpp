// Windows replacement regressions: a save must not widen the destination's ACL, and
// it must not resolve the destination directory a second time.
#include "graph-lite.h"

#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <aclapi.h>
#include <gtest/gtest.h>
#include <sddl.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
std::mutex publication_mutex;
std::condition_variable publication_cv;
bool publication_enabled = false;
bool publication_reached = false;
bool publication_released = false;
bool volume_has_acls = true;
} // namespace

extern "C" void graph_lite_test_volume_flags(DWORD* flags) {
    if (!volume_has_acls)
        *flags &= ~DWORD{FILE_PERSISTENT_ACLS};
}

extern "C" void graph_lite_test_before_publication() {
    std::unique_lock lock(publication_mutex);
    if (!publication_enabled)
        return;
    publication_reached = true;
    publication_cv.notify_all();
    publication_cv.wait(lock, [] { return publication_released; });
}

namespace {
// The mount-point reparse point. Spelled out because the SDK header that declares it
// is not reachable from every supported Windows toolchain.
struct ReparseBuffer {
    ULONG tag;
    USHORT data_length;
    USHORT reserved;

    struct {
        USHORT substitute_offset;
        USHORT substitute_length;
        USHORT print_offset;
        USHORT print_length;
        wchar_t path[1];
    } mount_point;
};

struct LocalBlock {
    PSECURITY_DESCRIPTOR descriptor = nullptr;

    LocalBlock() = default;
    LocalBlock(const LocalBlock&) = delete;
    LocalBlock& operator=(const LocalBlock&) = delete;

    ~LocalBlock() {
        if (descriptor)
            LocalFree(descriptor);
    }
};

bool dacl_of(const std::string& path, LocalBlock* owner, PACL* dacl) {
    return GetNamedSecurityInfoA(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                 nullptr, dacl, nullptr, &owner->descriptor) == ERROR_SUCCESS;
}

bool grants_authenticated_users(PACL dacl) {
    if (!dacl)
        return false;
    for (DWORD index = 0; index < dacl->AceCount; ++index) {
        void* raw = nullptr;
        if (!GetAce(dacl, index, &raw))
            continue;
        if (static_cast<ACE_HEADER*>(raw)->AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if (!IsWellKnownSid(reinterpret_cast<PSID>(&allowed->SidStart), WinAuthenticatedUserSid))
            continue;
        if ((allowed->Mask & (GENERIC_READ | GENERIC_ALL | FILE_GENERIC_READ)) != 0)
            return true;
    }
    return false;
}

bool grants_sid(PACL dacl, PSID sid) {
    if (!dacl)
        return false;
    for (DWORD index = 0; index < dacl->AceCount; ++index) {
        void* raw = nullptr;
        if (!GetAce(dacl, index, &raw) ||
            static_cast<ACE_HEADER*>(raw)->AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if (EqualSid(&allowed->SidStart, sid) &&
            (allowed->Mask & (GENERIC_READ | FILE_GENERIC_READ)) != 0)
            return true;
    }
    return false;
}

// The owner's own SID, so a directory ACL can keep the test process able to write.
bool current_user(PSID* out, std::vector<unsigned char>* buffer) {
    HANDLE token = INVALID_HANDLE_VALUE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    DWORD size = 0;
    (void)GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        CloseHandle(token);
        return false;
    }
    buffer->resize(size);
    const bool read = GetTokenInformation(token, TokenUser, buffer->data(), size, &size) != 0;
    CloseHandle(token);
    if (!read)
        return false;
    *out = reinterpret_cast<const TOKEN_USER*>(buffer->data())->User.Sid;
    return true;
}

// A directory that grants inherited read to Authenticated Users while the owner keeps
// full control: the "directory that grants inherited read access" the finding names.
bool grant_inherited_read(const std::string& directory) {
    std::vector<unsigned char> owner;
    PSID user = nullptr;
    if (!current_user(&user, &owner))
        return false;
    PSID users = nullptr;
    if (!ConvertStringSidToSidW(L"AU", &users))
        return false;
    EXPLICIT_ACCESSW entries[2]{};
    entries[0].grfAccessPermissions = GENERIC_ALL;
    entries[0].grfAccessMode = SET_ACCESS;
    entries[0].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    entries[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entries[0].Trustee.TrusteeType = TRUSTEE_IS_USER;
    entries[0].Trustee.ptstrName = reinterpret_cast<LPWSTR>(user);
    entries[1].grfAccessPermissions = GENERIC_READ;
    entries[1].grfAccessMode = GRANT_ACCESS;
    entries[1].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    entries[1].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    entries[1].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    entries[1].Trustee.ptstrName = reinterpret_cast<LPWSTR>(users);
    PACL acl = nullptr;
    bool ok = SetEntriesInAclW(2, entries, nullptr, &acl) == ERROR_SUCCESS;
    if (ok)
        ok = SetNamedSecurityInfoA(const_cast<char*>(directory.c_str()), SE_FILE_OBJECT,
                                   DACL_SECURITY_INFORMATION, nullptr, nullptr, acl,
                                   nullptr) == ERROR_SUCCESS;
    if (acl)
        LocalFree(acl);
    LocalFree(users);
    return ok;
}

std::wstring widen(const std::string& narrow) {
    if (narrow.empty())
        return std::wstring();
    const int length = MultiByteToWideChar(CP_UTF8, 0, narrow.c_str(),
                                           static_cast<int>(narrow.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, narrow.c_str(), static_cast<int>(narrow.size()), wide.data(),
                        length);
    return wide;
}

// Writes one mount-point reparse point over `link`. A junction is the reparse point an
// unprivileged process can create, which is what the finding describes.
bool set_junction_target(const std::wstring& link, const std::wstring& target) {
    HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const std::wstring substitute = L"\\??\\" + target;
    const size_t characters = substitute.size() + 1 + target.size() + 1;
    const size_t bytes = sizeof(ULONG) * 2 + sizeof(WORD) * 4 + characters * sizeof(wchar_t);
    std::vector<unsigned char> buffer(sizeof(ReparseBuffer) + characters * sizeof(wchar_t));
    auto* data = reinterpret_cast<ReparseBuffer*>(buffer.data());
    data->tag = IO_REPARSE_TAG_MOUNT_POINT;
    data->data_length = static_cast<USHORT>(bytes - sizeof(ULONG) * 2);
    data->reserved = 0;
    data->mount_point.substitute_offset = 0;
    data->mount_point.substitute_length = static_cast<USHORT>(substitute.size() * sizeof(wchar_t));
    data->mount_point.print_offset = static_cast<USHORT>((substitute.size() + 1) * sizeof(wchar_t));
    data->mount_point.print_length = static_cast<USHORT>(target.size() * sizeof(wchar_t));
    std::copy(substitute.begin(), substitute.end(), data->mount_point.path);
    data->mount_point.path[substitute.size()] = L'\0';
    std::copy(target.begin(), target.end(), data->mount_point.path + substitute.size() + 1);
    data->mount_point.path[substitute.size() + 1 + target.size()] = L'\0';
    DWORD returned = 0;
    const BOOL applied =
        DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data,
                        data->data_length + sizeof(ULONG) * 2, nullptr, 0, &returned, nullptr);
    CloseHandle(handle);
    return applied != 0;
}

bool create_junction(const std::wstring& link, const std::wstring& target) {
    return CreateDirectoryW(link.c_str(), nullptr) != 0 && set_junction_target(link, target);
}

std::string read_file(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::string();
    std::string content;
    char chunk[4096];
    DWORD read = 0;
    while (ReadFile(handle, chunk, sizeof(chunk), &read, nullptr) && read != 0)
        content.append(chunk, read);
    CloseHandle(handle);
    return content;
}

bool exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}
} // namespace

TEST(GraphLitePersistenceWindows, LoadSharesDeleteWithAnotherHandle) {
    TempFile file("published.bin");
    GraphPtr graph = make_graph();
    const graph_lite_id node = add_node(graph.get(), 42);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    HANDLE remover = CreateFileA(file.path.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(remover, INVALID_HANDLE_VALUE);
    graph_lite_graph* raw = nullptr;
    const auto status = graph_lite_load(file.path.c_str(), &raw, nullptr);
    EXPECT_TRUE(CloseHandle(remover));
    ASSERT_EQ(status, GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(loaded.get(), node, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, 42U);
}

TEST(GraphLitePersistenceWindows, LoadRefusesAHandleThatCanWriteTheMappedBytes) {
    TempFile file("writable.bin");
    GraphPtr graph = make_graph();
    add_node(graph.get(), 42);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    HANDLE writer = CreateFileA(file.path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(writer, INVALID_HANDLE_VALUE);
    graph_lite_graph* raw = nullptr;
    const auto blocked = graph_lite_load(file.path.c_str(), &raw, nullptr);
    EXPECT_TRUE(CloseHandle(writer));
    EXPECT_EQ(blocked, GRAPH_LITE_ERR_IO);
    ASSERT_EQ(raw, nullptr);

    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    const GraphPtr loaded(raw);
}

// Existing names are refused even while another writer holds the snapshot.
TEST(GraphLitePersistenceWindows, SaveRefusesWhileAnotherHandleHoldsTheSnapshot) {
    TempFile file("held.bin");
    GraphPtr graph = make_graph();
    add_node(graph.get(), 3);
    ASSERT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    for (const DWORD access :
         {static_cast<DWORD>(GENERIC_READ), static_cast<DWORD>(GENERIC_WRITE)}) {
        HANDLE holder = CreateFileA(file.path.c_str(), access,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(holder, INVALID_HANDLE_VALUE);
        GraphPtr next = make_graph();
        add_node(next.get(), 4);
        EXPECT_EQ(graph_lite_save(next.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
        EXPECT_TRUE(CloseHandle(holder));
    }
}

// Finding PRRT_kwDOUAtytc7ALvKw: replacing a private snapshot in a directory that
// grants inherited read access must not publish the broader ACL.
TEST(GraphLitePersistenceWindows, RefusalKeepsAPrivateDestinationPrivate) {
    TempFile file("private.bin");
    ASSERT_TRUE(grant_inherited_read(file.directory.string()));

    GraphPtr first = make_graph();
    add_node(first.get(), 7);
    ASSERT_EQ(graph_lite_save(first.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);

    LocalBlock before;
    PACL before_dacl = nullptr;
    ASSERT_TRUE(dacl_of(file.path, &before, &before_dacl));
    ASSERT_FALSE(grants_authenticated_users(before_dacl))
        << "the first save published the directory's inherited read grant";

    PSID readers = nullptr;
    ASSERT_TRUE(ConvertStringSidToSidW(L"S-1-5-32-545", &readers));
    EXPLICIT_ACCESSW grant{};
    grant.grfAccessPermissions = GENERIC_READ;
    grant.grfAccessMode = GRANT_ACCESS;
    grant.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    grant.Trustee.ptstrName = reinterpret_cast<LPWSTR>(readers);
    PACL expanded = nullptr;
    ASSERT_EQ(SetEntriesInAclW(1, &grant, before_dacl, &expanded), ERROR_SUCCESS);
    ASSERT_EQ(SetNamedSecurityInfoA(file.path.data(), SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, expanded, nullptr),
              ERROR_SUCCESS);
    LocalFree(expanded);

    // Refuse an existing private snapshot: it must stay private.
    GraphPtr second = make_graph();
    add_node(second.get(), 8);
    ASSERT_EQ(graph_lite_save(second.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);

    LocalBlock after;
    PACL after_dacl = nullptr;
    ASSERT_TRUE(dacl_of(file.path, &after, &after_dacl));
    EXPECT_TRUE(grants_sid(after_dacl, readers))
        << "replacement lost the destination's explicit read grant";
    LocalFree(readers);
    EXPECT_FALSE(grants_authenticated_users(after_dacl))
        << "replacing the snapshot widened its ACL to Authenticated Users";

    // A fresh name in the same directory is the other half of the same defect.
    const std::string fresh = (file.directory / "fresh.bin").string();
    ASSERT_EQ(graph_lite_save(second.get(), fresh.c_str(), nullptr), GRAPH_LITE_OK);
    LocalBlock created;
    PACL created_dacl = nullptr;
    ASSERT_TRUE(dacl_of(fresh, &created, &created_dacl));
    EXPECT_FALSE(grants_authenticated_users(created_dacl))
        << "a new snapshot inherited the directory's read grant";
}

TEST(GraphLitePersistenceWindows, RefusesVolumesWithoutPersistentAclsBeforeStaging) {
    TempFile file("no-acls.bin");
    GraphPtr graph = make_graph();
    volume_has_acls = false;
    const auto status = graph_lite_save(graph.get(), file.path.c_str(), nullptr);
    volume_has_acls = true;
    EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
    EXPECT_TRUE(std::filesystem::is_empty(file.directory));
    EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
}

TEST(GraphLitePersistenceWindows, RefusedReplacementKeepsTheOldContent) {
    TempFile file("private.bin");
    GraphPtr first = make_graph(), second = make_graph();
    add_node(first.get(), 11);
    add_node(second.get(), 22);
    ASSERT_EQ(graph_lite_save(first.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    const auto before = read_file(widen(file.path));
    EXPECT_EQ(graph_lite_save(second.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
    EXPECT_EQ(read_file(widen(file.path)), before);
}

// Finding PRRT_kwDOUAtytc7ALvKx: retargeting a junction in the destination path while
// a save is in flight must not redirect that save into the newly targeted directory.
TEST(GraphLitePersistenceWindows, RetargetedJunctionCannotRedirectTheReplacement) {
    TempFile original("original");
    TempFile elsewhere("elsewhere");
    const std::wstring link = widen((original.directory / "link").string());
    const std::wstring first_target = widen((original.directory / "first").string());
    const std::wstring second_target = widen((elsewhere.directory / "second").string());
    ASSERT_TRUE(CreateDirectoryW(first_target.c_str(), nullptr));
    ASSERT_TRUE(CreateDirectoryW(second_target.c_str(), nullptr));
    ASSERT_TRUE(create_junction(link, first_target));

    // A decoy in the directory the junction will be pointed at. A publication that
    // resolves the path again would replace it.
    const std::wstring decoy = second_target + L"\\snapshot.bin";
    HANDLE handle = CreateFileW(decoy.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(handle, INVALID_HANDLE_VALUE);
    DWORD written = 0;
    const char decoy_bytes[] = "decoy";
    ASSERT_TRUE(WriteFile(handle, decoy_bytes, sizeof(decoy_bytes) - 1, &written, nullptr));
    ASSERT_TRUE(CloseHandle(handle));

    // Pause after staging and before publication, after the directory is pinned.
    GraphPtr graph = make_graph();
    for (graph_lite_id index = 0; index < 20000; ++index)
        add_node(graph.get(), index);
    const std::wstring reached = link + L"\\snapshot.bin";
    const std::string narrow(reached.begin(), reached.end());
    std::atomic<graph_lite_status> status{GRAPH_LITE_ERR_IO};
    {
        std::lock_guard lock(publication_mutex);
        publication_enabled = true;
        publication_reached = false;
        publication_released = false;
    }
    std::thread save([&] { status = graph_lite_save(graph.get(), narrow.c_str(), nullptr); });
    bool reached_stage = false;
    {
        std::unique_lock lock(publication_mutex);
        reached_stage = publication_cv.wait_for(lock, std::chrono::seconds(20),
                                                [] { return publication_reached; });
    }
    const bool retargeted = reached_stage && set_junction_target(link, second_target);
    {
        std::lock_guard lock(publication_mutex);
        publication_released = true;
        publication_enabled = false;
    }
    publication_cv.notify_all();
    save.join();
    ASSERT_TRUE(reached_stage) << "did not pause the save before publication";
    ASSERT_TRUE(retargeted) << "junction retarget failed before publication";
    ASSERT_EQ(status.load(), GRAPH_LITE_OK);

    EXPECT_EQ(read_file(decoy), "decoy")
        << "the in-flight save overwrote a file in the retargeted directory";
    const std::wstring published = first_target + L"\\snapshot.bin";
    ASSERT_TRUE(exists(published));
    graph_lite_graph* raw = nullptr;
    const std::string narrow_published(published.begin(), published.end());
    ASSERT_EQ(graph_lite_load(narrow_published.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(loaded.get(), 1, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, 0U);
}

// A destination created or tightened while staging must survive publication.
TEST(GraphLitePersistenceWindows, ConcurrentDestinationSecurityIsNeverOverwritten) {
    for (const bool tighten : {false, true}) {
        TempFile file("raced.bin");
        ASSERT_TRUE(grant_inherited_read(file.directory.string()));
        GraphPtr graph = make_graph();
        add_node(graph.get(), 99);
        {
            std::lock_guard lock(publication_mutex);
            publication_enabled = true;
            publication_reached = false;
            publication_released = false;
        }
        graph_lite_status status = GRAPH_LITE_OK;
        std::thread save(
            [&] { status = graph_lite_save(graph.get(), file.path.c_str(), nullptr); });
        bool reached = false;
        {
            std::unique_lock lock(publication_mutex);
            reached = publication_cv.wait_for(lock, std::chrono::seconds(20),
                                              [] { return publication_reached; });
        }
        HANDLE created = CreateFileA(file.path.c_str(), GENERIC_WRITE | READ_CONTROL | WRITE_DAC,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        bool written = false;
        DWORD secured = ERROR_SUCCESS;
        ACL empty{};
        InitializeAcl(&empty, sizeof(empty), ACL_REVISION);
        if (created != INVALID_HANDLE_VALUE) {
            DWORD count = 0;
            written = WriteFile(created, "private", 7, &count, nullptr) && count == 7;
            if (tighten)
                secured =
                    SetSecurityInfo(created, SE_FILE_OBJECT,
                                    DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, &empty, nullptr);
        }
        {
            std::lock_guard lock(publication_mutex);
            publication_released = true;
            publication_enabled = false;
        }
        publication_cv.notify_all();
        save.join();
        EXPECT_TRUE(reached);
        EXPECT_TRUE(written);
        EXPECT_EQ(secured, ERROR_SUCCESS);
        EXPECT_EQ(status, GRAPH_LITE_ERR_IO);
        if (created != INVALID_HANDLE_VALUE) {
            LocalBlock security;
            PACL acl = nullptr;
            EXPECT_EQ(GetSecurityInfo(created, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                      nullptr, &acl, nullptr, &security.descriptor),
                      ERROR_SUCCESS);
            if (tighten) {
                EXPECT_NE(acl, nullptr);
                if (acl) {
                    EXPECT_EQ(acl->AceCount, 0);
                }
                // Restore access through the granted handle for content checks and cleanup.
                EXPECT_EQ(SetSecurityInfo(created, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                          nullptr, nullptr, nullptr, nullptr),
                          ERROR_SUCCESS);
            }
            CloseHandle(created);
        }
        EXPECT_EQ(read_file(widen(file.path)), "private");
        for (const auto& entry : std::filesystem::directory_iterator(file.directory))
            EXPECT_EQ(entry.path(), std::filesystem::path(file.path));
    }
}

TEST(GraphLitePersistence, RefusesStagingAliasesBeforeCreatingEntries) {
    GraphPtr graph = make_graph();
    for (const char* alias : {"G123ABCD", "g123abcd", "G123ABCD."}) {
        SCOPED_TRACE(alias);
        TempFile file(alias);
        EXPECT_EQ(graph_lite_save(graph.get(), file.path.c_str(), nullptr), GRAPH_LITE_ERR_IO);
        EXPECT_TRUE(std::filesystem::is_empty(file.directory));
    }
}
