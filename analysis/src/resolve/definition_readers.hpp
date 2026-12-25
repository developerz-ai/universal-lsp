// Who resolves again when a definition of an ECMAScript file comes, goes or changes.
//
// Whoever asked for its name, at most. Of `id` or `body` that is most of a large repository, and
// for nearly all of them nothing changed: a name with more definitions than are looked through
// (Lookup::global) is found by nobody who does not say where, and what a module or a function
// declares is seen through that alone. So it is those that got as far as the class, the object or
// the module it is in, which they asked for by its name or import. Where that is not certain, it
// is all of them.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_DEFINITION_READERS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_DEFINITION_READERS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

struct Workspace;

class DefinitionReaders {
public:
    /// Whether the rules here hold of files of `language`: ECMAScript's.
    static bool of(const Workspace& ws, std::string_view language);

    /// `file` goes from `before` to `after`, one of them null when it is new or goes.
    /// `edited`: the files given since the last batch was resolved; what those import is not
    /// known yet.
    DefinitionReaders(Workspace& ws, FileId file, const extract::FileFacts* before,
                      const extract::FileFacts* after, std::span<const FileId> edited)
        : ws_(ws), file_(file), before_(before), after_(after), edited_(edited) {}

    /// Adds the files that definition `def` of `facts`, one of the two, may concern. False,
    /// with none added, when that is whoever asked for its name.
    bool add(const extract::FileFacts& facts, std::uint32_t def, bool script,
             FlatSet<FileId>& dirty);

    /// Adds the files that `name` may concern as an export of this file, its own or handed on:
    /// those with an import of it. False, with none added, when others may look through one of
    /// those: then it is whoever asked for the name.
    bool add_importing(Sid name, FlatSet<FileId>& dirty);

    /// Whether who writes a member called `name` is answered already, whatever this file does:
    /// two others give it to an object they do not tell the class of (written_elsewhere).
    bool written_anyway(Sid name);

private:
    /// What other files have of a name.
    struct Others {
        std::size_t definitions = 0;
        std::size_t here = 0; // the most this file has, before or after
        /// Something of the family is called so that is a type or holds a value.
        bool type_or_value = false;
        std::optional<bool> written; // written_anyway(), once asked
    };

    /// What the files that import this one show of it to those that look through them.
    struct Passed {
        bool all = false;
        FlatSet<std::string_view> names;
    };

    Others& others(Sid name);
    const FlatSet<FileId>& asked(Sid name);
    void add_asked_both(Sid name, Sid owner, FlatSet<FileId>& dirty);
    /// The files with an import of this one; found on the first call, with what they pass on.
    const FlatSet<FileId>& importers();
    FlatSet<FileId> find_importers();
    void pass_on(FileId importer, bool edited);

    Workspace& ws_;
    FileId file_;
    const extract::FileFacts* before_;
    const extract::FileFacts* after_;
    std::span<const FileId> edited_;
    FlatMap<Sid, Others> others_;
    std::map<Sid, FlatSet<FileId>> asked_;
    std::map<Sid, bool> doubted_; // class -> kin_in_doubt()
    std::optional<FlatSet<FileId>> importers_;
    Passed passed_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_DEFINITION_READERS_HPP
