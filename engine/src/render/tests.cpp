#include "engine/render/tests.hpp"

#include "engine/core/count.hpp"

#include <algorithm>

namespace ulsp::render {
namespace {

/// Lines named of one file.
constexpr std::size_t lines_shown = 5;

std::string_view because(indexer::TestClue clue) {
    switch (clue) {
    case indexer::TestClue::unexplained_use:
        return "";
    case indexer::TestClue::guessed_edge:
        return " (a guessed edge)";
    case indexer::TestClue::instance:
        return " (makes an instance of a class that leads there)";
    case indexer::TestClue::string:
        return " (a string)";
    case indexer::TestClue::bounded_prefix:
        return " (writes the name, too large to be indexed)";
    }
    return "";
}

} // namespace

std::string possible_test(const indexer::IndexSnapshot& snap, const indexer::PossibleTest& test) {
    std::string out(test.path(snap));
    for (std::size_t i = 0; i < std::min(test.lines.size(), lines_shown); ++i) {
        out += (i == 0 ? ":" : ", ") + std::to_string(test.lines[i] + 1);
    }
    if (test.lines.size() > lines_shown) {
        out += ", +" + std::to_string(test.lines.size() - lines_shown) + " more";
    }
    return out;
}

std::string tests_open(const indexer::TestEvidence& tests) {
    std::string out;
    const auto add = [&](const std::string& text) { out += (out.empty() ? "" : "; ") + text; };
    if (!tests.over_limit.empty()) {
        add("incomplete test coverage, over the 4 MiB index limit: " + tests.over_limit.front());
        for (std::size_t i = 1; i < std::min(tests.over_limit.size(), lines_shown); ++i) {
            out += ", " + tests.over_limit[i];
        }
        if (tests.over_limit.size() > lines_shown) {
            out += ", +" + std::to_string(tests.over_limit.size() - lines_shown) + " more";
        }
    }
    if (!tests.any_indexed) {
        return out;
    }
    if (tests.cut) {
        add("the deadline stopped the walk to them");
    }
    if (tests.bounded) {
        add("more depends on this than the walk to its tests looks at: `ulsp affected` does");
    }
    if (tests.unread != 0) {
        add("not read: " + core::counted(tests.unread, "test file") + " that may write the name");
    }
    if (tests.names_left != 0) {
        add("not looked for: the names of " + std::to_string(tests.names_left) +
            " more changed symbols");
    }
    if (tests.more) {
        add("a name stands in more places than are looked at");
    }
    if (out.empty() && tests.known() == indexer::TestsKnown::unknown) {
        out = "no edge leads to a test, and no code of a test file in the index writes a changed "
              "name. A test of what depends on it may still run it";
    }
    return out;
}

std::string test_lines(const indexer::IndexSnapshot& snap, const indexer::TestEvidence& tests,
                       std::string_view indent, std::size_t shown, std::string_view wider) {
    std::string out;
    const auto line = [&](const std::string& text) { out.append(indent).append(text) += "\n"; };
    for (std::size_t i = 0; i < std::min(tests.possible.size(), shown); ++i) {
        const auto& test = tests.possible[i];
        // The one reason that is longer than most paths is the reason for a whole list.
        const bool said = i != 0 && test.clue == indexer::TestClue::instance &&
                          tests.possible[i - 1].clue == test.clue;
        line("possible: " + possible_test(snap, test) +
             (said ? " (as above)" : std::string(because(test.clue))));
    }
    if (tests.possible.size() > shown) {
        line("+" + std::to_string(tests.possible.size() - shown) + " more possible");
    }
    if (const std::string open = tests_open(tests); !open.empty()) {
        line(open);
    }
    if (tests.any_indexed && !wider.empty()) {
        line("a wider list of tests to run: " + std::string(wider));
    }
    return out;
}

void add_tests(const indexer::IndexSnapshot& snap, const indexer::TestEvidence& tests,
               JsonOut out) {
    auto& doc = out.doc;
    const auto possible = doc.array();
    for (const auto& test : tests.possible) {
        const auto item = doc.object();
        doc.set(item, "path", doc.string(test.path(snap)));
        const auto lines = doc.array();
        for (const auto at : test.lines) {
            doc.push(lines, doc.integer(at + 1));
        }
        doc.set(item, "lines", lines);
        doc.set(item, "why", doc.string(indexer::to_string(test.clue)));
        doc.push(possible, item);
    }
    doc.set(out.data, "tests_known", doc.string(indexer::to_string(tests.known())));
    doc.set(out.data, "possible_tests", possible);
    doc.set(out.data, "test_files_unread", doc.integer(static_cast<std::int64_t>(tests.unread)));
    const auto gaps = doc.array();
    for (const auto& path : tests.over_limit) {
        doc.push(gaps, doc.string(path));
    }
    doc.set(out.data, "test_files_over_limit", gaps);
    doc.set(out.data, "test_walk_cut", doc.boolean(tests.cut || tests.bounded));
    doc.set(out.data, "test_names_not_checked",
            doc.integer(static_cast<std::int64_t>(tests.names_left)));
}

} // namespace ulsp::render
