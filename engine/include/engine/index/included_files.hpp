// Files no plugin claims that others are compiled with: `#include "commands.def"`. Their name
// says no language and their text need not either: it is that of the file that includes them.
#ifndef ULSP_ENGINE_INDEX_INCLUDED_FILES_HPP
#define ULSP_ENGINE_INDEX_INCLUDED_FILES_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/index/file_record.hpp"
#include "engine/workspace/file_table.hpp"

#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {

/// What the files read since the index was opened include. One that no longer does is not
/// noticed: the file stays in that language until the index is rebuilt.
class IncludedFiles {
public:
    explicit IncludedFiles(std::shared_ptr<const analysis::parse::LanguageRegistry> registry)
        : registry_(std::move(registry)) {}

    /// The language `path` is included from; "" for none known.
    std::string language(std::string_view path) const;

    /// The language to go on reading `record` in, a held file with a name nobody claims.
    std::string kept(const FileRecord& record) const;

    /// Those of `files` that one of `records` includes. One that is not there yet is remembered.
    std::set<std::string> add(std::span<const RecordPtr> records,
                              const workspace::FileTable& files);

private:
    std::shared_ptr<const analysis::parse::LanguageRegistry> registry_;
    std::map<std::string, std::string, std::less<>> languages_; // by path
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_INCLUDED_FILES_HPP
