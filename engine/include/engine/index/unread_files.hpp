// What a repository holds that ulsp does not read. Of one in a language it has no grammar for,
// every answer is empty, and so is one about a file that is no source: the front ends say why.
#ifndef ULSP_ENGINE_INDEX_UNREAD_FILES_HPP
#define ULSP_ENGINE_INDEX_UNREAD_FILES_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/workspace/file_table.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::workspace {
class Workspace;
}

namespace ulsp::indexer {

/// Whether a file of this language can hold a caller: JSON cannot, whatever it names.
bool records_calls(const analysis::parse::Language& language);
/// The same of a file by its path; false for one in no language here. `set`: the language that the
/// settings of its workspace give it (workspace::Config::language), "" for none.
bool holds_calls(const analysis::parse::LanguageRegistry& languages, std::string_view path,
                 std::string_view set);

/// Whether one of `indexed` is in a language that records calls.
bool holds_code(std::span<const RecordPtr> indexed,
                const analysis::parse::LanguageRegistry& languages);

/// Why no symbol of `record`, a file in a language that ulsp reads, is in the index: `minified (its
/// lines are too long for source)`. "" for one that was read, whatever it defines.
std::string why_unread(const FileRecord& record);

struct UnreadFile {
    std::string path;
    std::string reason;
    /// That the index would read it in; "" for one that is no source, and where nobody knows: of a
    /// directory that cannot be read, and of a file whose text alone would say it.
    std::string language{};

    friend bool operator==(const UnreadFile&, const UnreadFile&) = default;
};

/// The files of `nodes` that why_unread() says something of, by path. That nothing depends on what
/// is in one is not known.
std::vector<UnreadFile> unread_among(const IndexSnapshot& snap,
                                     std::span<const std::uint32_t> nodes);

/// IndexStatus::too_large of what `workspace` holds.
std::shared_ptr<const std::vector<UnreadFile>>
source_too_large(const workspace::Workspace& workspace,
                 const analysis::parse::LanguageRegistry& languages);

/// IndexStatus::unreadable of what `workspace` could not look at.
std::shared_ptr<const std::vector<UnreadFile>>
source_unreadable(const workspace::Workspace& workspace,
                  const analysis::parse::LanguageRegistry& languages);

/// Whether `status` still says what source_unreadable() does.
bool says_unreadable(const IndexStatus& status, const workspace::Workspace& workspace,
                     const analysis::parse::LanguageRegistry& languages);

struct UnreadKind {
    /// ".zig", or the name of a file that has no extension: "Justfile".
    std::string name;
    std::size_t files = 0;

    friend bool operator==(const UnreadKind&, const UnreadKind&) = default;
};

/// The files of `files` that are none of `indexed`, by extension: the most first, then by name.
std::vector<UnreadKind> unread_kinds(const workspace::FileTable& files,
                                     std::span<const RecordPtr> indexed);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_UNREAD_FILES_HPP
