#include "engine/index/test_evidence.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/far_tests.hpp"
#include "index/innermost_rows.hpp"
#include "index/name_subject.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

/// Changed symbols whose names are looked for. A change with more is one to run every test for.
constexpr std::size_t most_names = 50;
/// Places of one name that are looked at.
constexpr std::size_t most_places = 200;
/// Test files with a guess whose lines are found: each is a file to read the references of, and
/// a name like `get` is guessed in thousands.
constexpr std::size_t most_with_lines = 50;
/// NameScan::most_parsed where nothing is proven: the answer is about to say that it does not
/// know, and that is worth more of a look than one more possible test beside the proven ones
/// (beside_parses).
constexpr std::size_t zero_parses = 4 * beside_parses;

/// The possible tests of one answer, a file once.
class Found {
public:
    Found(const IndexSnapshot& snap, const TestFiles& tests) : snap_(snap), tests_(tests) {}

    /// The files that proven edges reach are told of already.
    void leave_out(const std::vector<std::string>& paths) {
        for (const auto& path : paths) {
            if (const auto file = snap_.file_index(path)) {
                proven_.insert(*file);
            }
        }
    }

    void add(std::uint32_t file, std::optional<std::uint32_t> line, TestClue clue) {
        if (proven_.contains(file)) {
            return;
        }
        const auto [at, fresh] = files_.try_emplace(file, PossibleTest{file, {}, clue});
        at->second.clue = std::min(at->second.clue, clue);
        if (line) {
            at->second.lines.push_back(*line);
        }
    }

    /// The tests that may use `node` by a guessed edge of its own, with where they write its name.
    void add_guesses_of(std::uint32_t node) {
        const auto name = snap_.symbols().name(snap_.graph().ref(node).row);
        std::map<std::uint32_t, std::vector<std::uint32_t>> users; // by file
        for (const QueryEdge& e : uses_of(snap_, node)) {
            const NodeRef& user = snap_.graph().ref(e.node);
            if (is_dependency(e.kind) && !certain(e) && e.node != node &&
                !proven_.contains(user.file) && tests_.covers(user.file, user.row)) {
                users[user.file].push_back(e.node);
            }
        }
        for (const auto& [file, nodes] : users) {
            std::vector<ReferenceSite> sites;
            if (files_.size() < most_with_lines) {
                sites_in_sources(snap_, nodes, name, false, sites);
            }
            for (const auto& site : sites) {
                add(file, site.line, TestClue::guessed_edge);
            }
            if (sites.empty()) {
                add(file, std::nullopt, TestClue::guessed_edge);
            }
        }
    }

    /// Those of `places` that a test runs.
    void add_places(const std::vector<NameUse>& places, TestClue clue) {
        for (const auto& use : places) {
            const auto row = rows_in_.try_emplace(use.file, snap_, use.file)
                                 .first->second.at(use.begin)
                                 .value_or(kNoIndex);
            if (tests_.covers(use.file, row)) {
                add(use.file, use.line, clue);
            }
        }
    }

    void add_files(const std::vector<std::uint32_t>& files, TestClue clue) {
        for (const auto file : files) {
            add(file, std::nullopt, clue);
        }
    }

    bool empty() const noexcept { return files_.empty(); }

    std::vector<PossibleTest> take() {
        std::vector<PossibleTest> out;
        for (auto& [file, test] : files_) { // in the order of paths
            std::ranges::sort(test.lines);
            const auto same = std::ranges::unique(test.lines);
            test.lines.erase(same.begin(), same.end());
            out.push_back(std::move(test));
        }
        std::ranges::stable_sort(out, {}, [](const PossibleTest& test) {
            return std::pair(test.lines.empty(), test.clue);
        });
        return out;
    }

private:
    const IndexSnapshot& snap_;
    const TestFiles& tests_;
    std::set<std::uint32_t> proven_;
    std::map<std::uint32_t, PossibleTest> files_;
    std::map<std::uint32_t, InnermostRows> rows_in_; // by file asked of
};

/// The files to look for `nodes` in: the tests whose code had one of their names when it was
/// indexed. The disk is not asked of the others (index/known_words.hpp), which took most of the
/// time of an `impact`: this claims no zero, and what is not indexed yet every answer says of
/// itself.
std::vector<std::uint32_t> files_to_read(const IndexSnapshot& snap, const TestFiles& tests,
                                         std::span<const std::uint32_t> nodes) {
    std::vector<std::string_view> names;
    for (const auto node : nodes) {
        if (const Row row = snap.graph().ref(node).row; row != kNoIndex) {
            names.push_back(snap.symbols().name(row));
            if (const auto part = module_part(snap, row); !part.empty()) {
                names.push_back(part);
            }
        }
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (!record.is_config() &&
            std::ranges::any_of(names,
                                [&](std::string_view name) {
                                    return analysis::extract::may_have(
                                        record.extracted->beside().words, name);
                                }) &&
            tests.runs(file)) {
            out.push_back(file);
        }
    }
    return out;
}

/// The uses in test files that no edge explains, of each of `nodes`.
std::vector<NameUses> uses_in_tests(const IndexSnapshot& snap, const TestFiles& tests,
                                    std::span<const std::uint32_t> nodes, NameScan scan,
                                    std::size_t parses) {
    const auto read = files_to_read(snap, tests, nodes);
    scan.limit = most_places;
    scan.most_parsed = std::min(scan.most_parsed, parses);
    scan.progress = nullptr;
    scan.only = read;
    return unexplained_uses(snap, nodes, scan);
}

/// `proven`, and after them those that are further away.
void add_far(const IndexSnapshot& snap, const FarTests& far, TestEvidence& out) {
    const std::set<std::string_view> near(out.proven.begin(), out.proven.end());
    std::vector<std::string> further;
    for (const auto file : far.proven) {
        if (const std::string& path = snap.files()[file]->path; !near.contains(path)) {
            further.push_back(path);
        }
    }
    std::ranges::move(further, std::back_inserter(out.proven));
    out.cut = out.cut || far.cut;
    out.bounded = far.bounded;
}

void add_uses(const NameUses& uses, Found& found, TestEvidence& out) {
    found.add_places(uses.unexplained, TestClue::unexplained_use);
    found.add_places(uses.aliases, TestClue::unexplained_use);
    found.add_places(uses.elsewhere, TestClue::unexplained_use);
    found.add_places(uses.taken, TestClue::unexplained_use);
    out.unread = std::max(out.unread, uses.unread + uses.passed_over.size());
    out.more = out.more || uses.more;
}

void add_over_limit(const IndexSnapshot& snap, std::span<const TestFiles::Candidate> candidates,
                    std::span<const std::uint32_t> nodes, TestEvidence& out) {
    std::vector<std::string_view> names;
    for (const auto node : nodes) {
        if (const auto row = snap.graph().ref(node).row; row != kNoIndex) {
            names.push_back(snap.symbols().name(row));
        }
    }
    for (const auto& candidate : candidates) {
        if (candidate.excluded || (candidate.non_test && !candidate.mentions(names))) {
            continue;
        }
        if (candidate.runnable && candidate.mentions(names)) {
            out.possible.push_back(
                {kNoIndex, {}, TestClue::bounded_prefix, std::string(candidate.path)});
        } else {
            out.over_limit.emplace_back(candidate.path);
        }
    }
}

} // namespace

std::string_view to_string(TestClue clue) noexcept {
    switch (clue) {
    case TestClue::unexplained_use:
        return "unexplained_use";
    case TestClue::guessed_edge:
        return "guessed_edge";
    case TestClue::instance:
        return "instance";
    case TestClue::string:
        return "string";
    case TestClue::bounded_prefix:
        return "bounded_prefix";
    }
    return "";
}

std::string_view to_string(TestsKnown known) noexcept {
    switch (known) {
    case TestsKnown::proven:
        return "proven";
    case TestsKnown::possible:
        return "possible";
    case TestsKnown::unknown:
        return "unknown";
    case TestsKnown::none_indexed:
        return "none_indexed";
    }
    return "";
}

TestsKnown TestEvidence::known() const noexcept {
    return !proven.empty()                      ? TestsKnown::proven
           : !possible.empty()                  ? TestsKnown::possible
           : any_indexed || !over_limit.empty() ? TestsKnown::unknown
                                                : TestsKnown::none_indexed;
}

std::string TestEvidence::describe() const {
    const auto known = this->known();
    if (known == TestsKnown::none_indexed) {
        return "none in the index";
    }
    if (known == TestsKnown::unknown) {
        return "unknown";
    }
    const std::string sure =
        proven.empty() ? "none proven" : std::to_string(proven.size()) + " proven";
    if (possible.empty()) {
        return sure + (complete() ? "" : ", maybe more");
    }
    return sure + (complete() ? ", " : ", at least ") + std::to_string(possible.size()) +
           " possible";
}

TestEvidence test_evidence(const IndexSnapshot& snap, const Impact& impact, const NameScan& scan) {
    const TestFiles tests(snap);
    TestEvidence out;
    out.proven = impact.proven_tests;
    out.cut = impact.cut;
    out.any_indexed = tests.any_runs();
    const auto candidates = tests.over_limit(scan.root, scan.expired, scan.stop);
    if (!out.any_indexed) {
        add_over_limit(snap, candidates, impact.seeds, out);
        return out;
    }
    const auto far = tests_to_the_end(snap, tests, impact.seeds, far_steps, scan.expired);
    add_far(snap, far, out);
    auto changed = by_symbol(snap, impact.seeds);
    std::set<std::uint32_t> seen;
    std::erase_if(changed, [&](const std::vector<std::uint32_t>& symbol) {
        return snap.graph().ref(symbol.front()).row == kNoIndex ||
               !seen.insert(snap.graph().canonical(symbol.front())).second;
    });
    out.names_left = changed.size() - std::min(changed.size(), most_names);
    changed.resize(changed.size() - out.names_left);
    Found found(snap, tests);
    found.leave_out(out.proven);
    std::vector<std::uint32_t> named; // one node of each: a scan knows the other places of it
    for (const auto& symbol : changed) {
        named.push_back(symbol.front());
        for (const auto node : symbol) {
            found.add_guesses_of(node);
        }
    }
    for (const GoneUse& use : impact.written) {
        if (tests.covers(use.file, snap.graph().ref(use.user).row)) {
            found.add(use.file, use.line, TestClue::unexplained_use);
        }
    }
    for (const auto user : impact.guesses) { // and of what depends on them
        if (const auto file = snap.graph().ref(user).file; tests.runs_by_path(file)) {
            found.add(file, std::nullopt, TestClue::guessed_edge);
        }
    }
    const auto uses =
        uses_in_tests(snap, tests, named, scan, out.proven.empty() ? zero_parses : beside_parses);
    for (const auto& each : uses) {
        add_uses(each, found, out);
    }
    if (out.proven.empty() && found.empty()) {
        for (const auto& each : uses) {
            found.add_places(each.quoted, TestClue::string);
        }
    }
    found.add_files(far.by_instance, TestClue::instance);
    out.possible = found.take();
    add_over_limit(snap, candidates, named, out);
    return out;
}

std::vector<TestEvidence> test_evidence(const IndexSnapshot& snap,
                                        std::span<const std::uint32_t> nodes, std::uint32_t depth,
                                        const NameScan& scan) {
    const TestFiles tests(snap);
    const bool any = tests.any_runs();
    std::vector<TestEvidence> out(nodes.size());
    const auto candidates = tests.over_limit(scan.root, scan.expired, scan.stop);
    if (!any) {
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            out[i].any_indexed = false;
            add_over_limit(snap, candidates, nodes.subspan(i, 1), out[i]);
        }
        return out;
    }
    const auto reached = tests_reaching(snap, nodes, depth, scan.expired);
    std::vector<FarTests> far;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        out[i].proven = reached[i].proven;
        out[i].cut = reached[i].cut;
        far.push_back(tests_to_the_end(snap, tests, nodes.subspan(i, 1), far_steps / nodes.size(),
                                       scan.expired));
        add_far(snap, far.back(), out[i]);
    }
    const bool zero =
        std::ranges::any_of(out, [](const TestEvidence& each) { return each.proven.empty(); });
    const auto uses = uses_in_tests(snap, tests, nodes, scan, zero ? zero_parses : beside_parses);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        Found found(snap, tests);
        found.leave_out(out[i].proven);
        if (snap.graph().ref(nodes[i]).row != kNoIndex) {
            found.add_guesses_of(nodes[i]);
        }
        for (const auto& path : reached[i].files) { // those further away
            if (const auto file = snap.file_index(path)) {
                found.add(*file, std::nullopt, TestClue::guessed_edge);
            }
        }
        add_uses(uses[i], found, out[i]);
        if (out[i].proven.empty() && found.empty()) {
            found.add_places(uses[i].quoted, TestClue::string);
        }
        found.add_files(far[i].by_instance, TestClue::instance);
        out[i].possible = found.take();
        add_over_limit(snap, candidates, nodes.subspan(i, 1), out[i]);
    }
    return out;
}

std::vector<std::string> tests_told(const Impact& impact, const TestEvidence& tests) {
    std::set<std::string> all(impact.tests.begin(), impact.tests.end());
    all.insert(tests.proven.begin(), tests.proven.end());
    return {all.begin(), all.end()};
}

} // namespace ulsp::indexer
