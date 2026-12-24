// What starts code from outside of it: a route, the `main` of a program, a script that is run, a
// decorator that hands a function to a framework. It is the same whatever else is known.
#ifndef ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP
#define ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/entrypoints.hpp"

#include <cstdint>

namespace ulsp::indexer {

class ProgramStarts {
public:
    using Row = analysis::index::Row;

    explicit ProgramStarts(const IndexSnapshot& snap)
        : snap_(snap), entrypoints_(snap.languages()) {}

    /// Whether it is a route, or the `main` of a program.
    bool at(Row row);

    /// Whether the file is a program by itself: a route or a `main` is in it, or it is a script,
    /// which nothing imports. The code in a README is a sample.
    bool at_file(std::uint32_t file);

    /// Whether another file imports it.
    bool loaded(std::uint32_t file) const;

    /// Whether a decorator is on it: `@fixture`, `@shared_task`, `@Component`.
    bool decorated(Row row) const;

    /// Whether a framework finds the file by its place: `app/controllers/`.
    bool found_by_place(Row row);

private:
    const IndexSnapshot& snap_;
    Entrypoints entrypoints_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP
