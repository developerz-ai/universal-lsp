// The install record as the ulsp before entry updates reads it (main before
// PR #347): one object per config with exactly these keys, nothing about a second
// generation. A rollback hands the record to that binary, so after one the record
// must read this way, and say what each config holds.
#ifndef ULSP_TESTS_INSTALL_PREVIOUS_RECORD_HPP
#define ULSP_TESTS_INSTALL_PREVIOUS_RECORD_HPP

#include "engine/core/handles.hpp"
#include "engine/update/verify.hpp"

#include <yyjson.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace ulsp::test::install_fixture {

/// "" when `text` is a record that ulsp reads whole and as it is now on disk;
/// else what it would misread.
inline std::string previous_format_problem(const std::string& text) {
    constexpr std::array<std::string_view, 10> keys{
        "path",    "existed",          "applied",           "operation",  "identity",
        "staging", "installed_sha256", "created_container", "raw_sha256", "created_dirs"};
    const ulsp::core::YyjsonDoc doc(yyjson_read(text.data(), text.size(), 0));
    yyjson_val* files = doc ? yyjson_obj_get(yyjson_doc_get_root(doc.get()), "files") : nullptr;
    if (!yyjson_is_arr(files) || yyjson_obj_size(yyjson_doc_get_root(doc.get())) != 1) {
        return "not {\"files\":[...]}";
    }
    std::size_t at = 0;
    std::size_t count = 0;
    yyjson_val* entry = nullptr;
    yyjson_arr_foreach(files, at, count, entry) {
        if (!yyjson_is_obj(entry) || yyjson_obj_size(entry) != keys.size()) {
            return "entry " + std::to_string(at) + " has other keys than the previous format's";
        }
        for (const std::string_view key : keys) {
            if (yyjson_obj_getn(entry, key.data(), key.size()) == nullptr) {
                return "entry " + std::to_string(at) + " lacks " + std::string(key);
            }
        }
        const char* path = yyjson_get_str(yyjson_obj_get(entry, "path"));
        const char* installed = yyjson_get_str(yyjson_obj_get(entry, "installed_sha256"));
        if (path == nullptr || installed == nullptr ||
            !yyjson_is_bool(yyjson_obj_get(entry, "applied"))) {
            return "entry " + std::to_string(at) + " has a field of another type";
        }
        // Applied: the previous binary takes the config for the bytes recorded.
        if (yyjson_get_bool(yyjson_obj_get(entry, "applied")) && std::filesystem::exists(path)) {
            std::ifstream in(path, std::ios::binary);
            const std::string bytes{std::istreambuf_iterator<char>(in), {}};
            if (ulsp::update::sha256_hex(bytes) != installed) {
                return std::string(path) + " is not what its entry says was installed";
            }
        }
    }
    return {};
}

} // namespace ulsp::test::install_fixture

#endif // ULSP_TESTS_INSTALL_PREVIOUS_RECORD_HPP
