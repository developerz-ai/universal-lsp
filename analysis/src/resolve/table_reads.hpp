// Debug builds: every name a file's resolution looks up in the tables (QualifiedNames) is one it
// has noted as asked for (FileRecord::consulted). A rule that reads a table and forgets the note
// answers right today, and not when a definition of that name comes or goes: nobody tells the file,
// and an index updated in place is another than a fresh one. That takes one save in a thousand to
// show (tests/analysis/random_saves_test.cpp); here the rule stops the first time it runs.
//
// It sees who asks, not who tells: what a file shows by no name of a definition is
// dependents_of_change's to say. Nor does it see what is asked beside the name: in which order the
// statements of a Python module stand is read of that file and in no table, and whoever reads it
// notes it where it is given out (PythonModules::bindings_at, arms, halts). Not held to it: C and
// C++, whose files resolve again with what they include, a package (told by the names in it), and a
// name that no text of the workspace has.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_TABLE_READS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_TABLE_READS_HPP

#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <map>
#include <span>
#include <string_view>

namespace ulsp::analysis::resolve {

class TableReads {
public:
#if defined(NDEBUG)
    static constexpr bool on = false;
#else
    static constexpr bool on = true;
#endif

    /// Notes for `file` while it lives. A file's imports are resolved before any file's names are:
    /// what they read is held until then.
    class For {
    public:
        For(TableReads& reads, FileId file);
        ~For();
        For(const For&) = delete;
        For& operator=(const For&) = delete;
        For(For&&) = delete;
        For& operator=(For&&) = delete;

    private:
        TableReads& reads_;
    };

    /// `table`: the question, for the message; a literal.
    void note(Sid name, std::string_view table) {
        if constexpr (on) {
            if (now_ != nullptr) {
                now_->try_emplace(name, table);
            }
        }
    }

    /// Throws InvariantError for a name read for `file`, at `path`, that is not among those it
    /// `consulted`, sorted. A whole name is asked for by its last part too.
    void check(FileId file, std::string_view path, std::span<const Sid> consulted,
               StringPool& strings);

    /// Forgets what was read for `file`, and notes no more for it: it is gone, was cut short, or
    /// is of a language that is not held to this.
    void drop(FileId file) {
        of_.erase(file);
        now_ = nullptr;
    }

private:
    using Read = FlatMap<Sid, std::string_view>; // each with the first table it was looked up in

    std::map<FileId, Read> of_;
    Read* now_ = nullptr;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_TABLE_READS_HPP
