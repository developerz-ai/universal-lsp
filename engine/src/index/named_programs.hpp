// Programs that nothing starts without writing their name: `python tools/show.py`, a hook with a
// `#!` line, `cargo run --example show`. Whoever starts one wrote the name of its file, or goes
// through its directory; so who that is can be looked for, where a `main`, which a build names as
// it likes, or a file a framework finds by itself, can be started by anybody.
#ifndef ULSP_ENGINE_SRC_INDEX_NAMED_PROGRAMS_HPP
#define ULSP_ENGINE_SRC_INDEX_NAMED_PROGRAMS_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/entrypoints.hpp"
#include "index/test_files.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <vector>

namespace ulsp::indexer {

class NamedPrograms {
public:
    /// `root` and `tests` have to outlive it.
    NamedPrograms(const IndexSnapshot& snap, const std::filesystem::path& root,
                  const TestFiles& tests)
        : snap_(snap), root_(root), tests_(tests), entrypoints_(snap.languages()) {}

    /// Whether `file` is one: its plugin says so by its path (`entrypoints.named`), or its text
    /// does (a `#!` line, `__main__`) and no convention gives it a place of its own (`bin/`).
    bool has(std::uint32_t file);

    struct Starts {
        struct Place {
            std::uint32_t file = 0;
            std::uint32_t begin = 0;
        };

        /// Where code writes the name.
        std::vector<Place> places;
        /// It may be started from where no walk goes on: a build or a package's list of programs
        /// names it, or more places write the name than are looked at.
        bool open = false;
        /// `expired` came before the last file: what else writes the name is not known.
        bool unread = false;
    };

    /// What may start each of `files`, in one pass over the workspace. `expired` stops it, and
    /// leaves them unread.
    std::vector<Starts> starts_of(std::span<const std::uint32_t> files,
                                  const std::function<bool()>& expired) const;

private:
    bool look(std::uint32_t file);

    /// Whether it is its directory that whoever starts it names: `cargo run --example show` for
    /// `examples/show/main.rs`, and `go run ./examples/show` for any file there.
    bool called_by_directory(std::uint32_t file) const;

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    const TestFiles& tests_;
    Entrypoints entrypoints_;
    std::map<std::uint32_t, bool> known_; // by file asked of
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAMED_PROGRAMS_HPP
