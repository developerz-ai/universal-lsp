// Who resolves again when a definition of an ECMAScript file comes, goes or changes, or a member of
// a Python class.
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
#include "edited_files.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>

namespace ulsp::analysis::resolve {

struct Workspace;

class DefinitionReaders {
public:
    /// Whether the rules here hold of files of `language`: ECMAScript's.
    static bool of(const Workspace& ws, std::string_view language);

    /// Whether they hold of a crowded member of a class there, at least: Python's too. What its
    /// modules have is found where no import names the module, `pkg.mod.name` after `import pkg`.
    static bool of_members(const Workspace& ws, std::string_view language);

    /// `file` goes from `before` to `after`, one of them null when it is new or goes.
    DefinitionReaders(Workspace& ws, FileId file, const extract::FileFacts* before,
                      const extract::FileFacts* after)
        : ws_(ws), file_(file), before_(before), after_(after) {}

    /// Adds the files that definition `def` of `facts`, one of the two, may concern. False,
    /// with none added, when that is whoever asked for its name.
    bool add(const extract::FileFacts& facts, std::uint32_t def, bool script,
             FlatSet<FileId>& dirty);

    /// Adds the files that `name` may concern as an export of this file, its own or handed on:
    /// those with an import of it. False, with none added, when others may look through one of
    /// those: then it is whoever asked for the name.
    bool add_importing(Sid name, FlatSet<FileId>& dirty);

    /// Whether it is news to nobody that this file writes a member called `name`: none asked, or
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

    Others& others(Sid name);
    const FlatSet<FileId>& asked(Sid name);
    /// The other files where the qualified name `whole` is of something with members.
    const FlatSet<FileId>& alike(Sid whole);
    /// Whether kin_in_doubt() says so of a class called `owner`.
    bool doubted(Sid owner);
    /// Whether one more name may be looked for in every file: a saved workspace has no list of
    /// who writes or inherits it.
    bool may_seek();
    /// The files with an import of this one; found on the first call, with what they pass on.
    const FlatSet<FileId>& importers();
    FlatSet<FileId> find_importers();

    Workspace& ws_;
    FileId file_;
    const extract::FileFacts* before_;
    const extract::FileFacts* after_;
    /// How often this file has a name, before or after, whichever is more.
    std::optional<FlatMap<std::string_view, std::size_t>> here_;
    FlatMap<Sid, Others> others_;
    std::map<Sid, FlatSet<FileId>> asked_;
    std::map<Sid, FlatSet<FileId>> alike_;
    std::map<Sid, bool> doubted_;
    std::size_t sought_ = 0;
    std::optional<FlatSet<FileId>> importers_;
    PassedOn passed_on_; // by importers_
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_DEFINITION_READERS_HPP
