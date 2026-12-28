// What starts code from outside of it: a route, the `main` of a program, a script that is run, a
// decorator that hands a function to a framework. It is the same whatever else is known.
#ifndef ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP
#define ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/entrypoints.hpp"

#include <cstdint>
#include <map>
#include <vector>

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

    /// Whether what starts it is somebody that runs the program: there is a route or a `main` in
    /// it, or the plugin of its language says that a program is there (`bin/`). Any other file that
    /// calls something may be one that a tool loads: `vite.config.ts`, `config/initializers/`.
    bool is_program(std::uint32_t file);

    /// Whether another file imports it.
    bool loaded(std::uint32_t file) const;

    /// Whether a decorator that may hand it to a framework is on it, or on its class: `@fixture`,
    /// `@shared_task`, `@Component`; any but the language's own (`entrypoints.private_decorators`).
    bool decorated(Row row);

    /// Whether byte `at` of its file is in a decorator on `row` itself: `@task(name="price")` in
    /// front of `price`.
    bool in_a_decorator(Row row, std::uint32_t at);

    /// Whether a framework finds the file by its place: `app/controllers/`.
    bool found_by_place(Row row);

private:
    /// By definition of a file.
    struct Decorators {
        std::vector<bool> on; // on it, or on its class
        /// Where the first one on it starts that stands before its name; kNoIndex: none does.
        std::vector<std::uint32_t> first;
    };

    const Decorators& decorators(std::uint32_t file);
    static Decorators decorators_in(const analysis::extract::FileFacts& facts,
                                    Entrypoints& entrypoints);

    const IndexSnapshot& snap_;
    Entrypoints entrypoints_;
    std::map<std::uint32_t, Decorators> decorators_; // by file asked of
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_PROGRAM_STARTS_HPP
