// What a repository holds that ulsp does not read. Of one in a language it has no grammar for,
// every answer is empty: the front ends say why.
#ifndef ULSP_ENGINE_INDEX_UNREAD_FILES_HPP
#define ULSP_ENGINE_INDEX_UNREAD_FILES_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/index/file_record.hpp"
#include "engine/workspace/file_table.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// Whether a file of this language can hold a caller: JSON cannot, whatever it names.
bool records_calls(const analysis::parse::Language& language);

/// Whether one of `indexed` is in a language that records calls.
bool holds_code(std::span<const RecordPtr> indexed,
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
