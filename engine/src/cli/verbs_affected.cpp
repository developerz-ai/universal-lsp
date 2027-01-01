// `ulsp affected`: the test files to run for a change. What it prints is a list that is safe to
// run (engine/index/affected.hpp), so a pipeline needs no case for "it does not know". Exit 1 says
// that a test may be missing all the same. A test that reads a document is the one kind that no
// code ties to the change: a line on stderr says so when a document is what changed.
//
// `--sure` prints another list: the tests that proven edges tie to the change, which are few, and
// not all that may break.
#include "analysis/index/beside_code.hpp"
#include "cli/changed_input.hpp"
#include "cli/verbs.hpp"
#include "engine/core/count.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/affected.hpp"
#include "engine/index/queries.hpp"
#include "engine/render/affected.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/gone.hpp"
#include "engine/workspace/config.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <span>

namespace ulsp::cli {
namespace {

using indexer::IndexSnapshot;

/// What a reader of every test file, or of most, may want instead: both numbers, and how to get the
/// few.
std::string fewer(const indexer::AffectedTests& tests) {
    return tests.sure.empty()
               ? "no proven edge ties one of them to the change"
               : "--sure lists the " + std::to_string(tests.sure.size()) + " of " +
                     std::to_string(tests.files.size()) + " that proven edges tie to the change";
}

/// The changed documents. A test may read one, and nothing the index has says which test.
std::vector<std::string> documents(const IndexSnapshot& snap,
                                   std::span<const std::uint32_t> changed) {
    std::set<std::string> out;
    for (const auto node : changed) {
        const auto file = node == indexer::kNoIndex ? node : snap.graph().ref(node).file;
        if (file != indexer::kNoIndex &&
            analysis::index::is_document(snap.files()[file]->language())) {
            out.emplace(snap.files()[file]->path);
        }
    }
    return {out.begin(), out.end()};
}

/// `README.md or 2 other changed documents`: the first of `paths`, and how many more there are.
std::string others(const std::vector<std::string>& paths, std::string_view what) {
    return paths.front() +
           (paths.size() == 1 ? "" : " or " + core::counted(paths.size() - 1, what));
}

/// What `--sure` leaves out on purpose, by AffectedTests::holders.
std::string left_out(const IndexSnapshot& snap, const std::vector<std::uint32_t>& holders) {
    const bool one = holders.size() == 1;
    return "only an association ties " + indexer::view(snap, holders.front()).name +
           (one ? ""
                : " and " + core::counted(holders.size() - 1, "other class", "other classes")) +
           " to the change: a test that names " + (one ? "it" : "one") + " is not listed for that";
}

rpc::MutVal strings(rpc::MutDoc& d, const std::vector<std::string>& all) {
    const auto arr = d.array();
    for (const auto& each : all) {
        d.push(arr, d.string(each));
    }
    return arr;
}

/// The fields of `--json` beside those of the list.
void set_fields(Session& s, const IndexSnapshot& snap, const indexer::AffectedTests& tests,
                const std::vector<std::string>& unknown, const std::vector<std::string>& unseen,
                const std::vector<std::string>& read) {
    auto& d = s.doc();
    d.set(s.data(), "all", d.boolean(tests.all));
    d.set(s.data(), "sure", strings(d, tests.sure));
    const auto holders = d.array();
    for (const auto node : tests.holders) {
        d.push(holders, render::node_json(d, snap, node));
    }
    d.set(s.data(), "by_association", holders);
    d.set(s.data(), "deeper", d.boolean(tests.deeper));
    d.set(s.data(), "not_indexed", strings(d, unknown));
    d.set(s.data(), "tests_not_indexed", strings(d, unseen));
    d.set(s.data(), "too_large", strings(d, tests.too_large));
    d.set(s.data(), "test_files_over_limit", strings(d, tests.over_limit));
    d.set(s.data(), "unlisted", strings(d, tests.unlisted));
    d.set(s.data(), "documents", strings(d, read));
    const auto doubts = d.array();
    for (const auto& doubt : tests.doubts) {
        const auto item = render::node_json(d, snap, doubt.node);
        d.set(item, "why", d.string(indexer::to_string(doubt.kind)));
        d.set(item, "proven", d.boolean(render::proven(doubt)));
        if (const auto by = render::guessed(snap, doubt); !by.empty()) {
            d.set(item, "guessed", d.string(by));
        }
        d.push(doubts, item);
    }
    d.set(s.data(), "doubts", doubts);
    d.set(s.data(), "no_test_rule",
          strings(d, indexer::TestFiles(snap).languages_without_a_rule()));
}

} // namespace

Answer verb_affected(Session& s) {
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto& args = s.args();
    std::vector<std::string> files = workspace_paths(s, args.positional);
    if (args.has("--stdin")) {
        const auto listed = read_paths(s, *snap);
        files.insert(files.end(), listed.begin(), listed.end());
    }
    const auto diff = args.value("--diff");
    auto changed = diff ? read_diff(s, *snap, *diff) : indexer::DiffSeeds{};
    auto& seeds = changed.nodes;
    auto& unknown = changed.unknown;
    const auto more = indexer::seeds_for_files(*snap, files, unknown);
    seeds.insert(seeds.end(), more.begin(), more.end());

    indexer::AffectedAsk ask;
    if (args.has("--depth")) {
        ask.depth = static_cast<std::uint32_t>(args.number("--depth"));
    }
    ask.unknown = !unknown.empty() || !changed.cut.empty();
    ask.gone = changed.gone;
    ask.changed_unindexed = unknown;
    ask.threads = core::default_thread_count();
    ask.outside = indexer::outside_tests(*snap, workspace::Config::load(s.root(), ""));
    const bool sure = args.has("--sure");
    const auto tests = indexer::affected_tests(*snap, seeds, s.root(), ask);
    const std::size_t limit = args.number("--limit");
    Answer a;
    a.raw = true;
    const auto list =
        render::path_list(sure        ? "tests that proven edges tie to the change"
                          : tests.all ? "test files, every one the index knows"
                                      : "affected tests",
                          sure ? tests.sure : tests.files, limit, {s.doc(), s.data()});
    a.text = list.text;
    a.summary = list.summary;
    auto& err = s.env().err;
    if (const auto wide = note_taken_whole(s, changed.taken_whole); !wide.empty()) {
        err << "ulsp: " << wide;
    }
    const auto read = documents(*snap, seeds);
    if (sure) {
        const auto whole = std::to_string(tests.files.size()) + (tests.all ? ", every one" : "");
        a.summary += "; more may depend on it: the list without --sure has " + whole;
        err << "ulsp: a test may break that no proven edge ties to the change: the list without "
               "--sure has "
            << whole << '\n';
        if (!tests.holders.empty()) {
            err << "ulsp: " << left_out(*snap, tests.holders) << '\n';
        }
    } else {
        if (tests.all) {
            const auto because = render::why_every_test(*snap, unknown, changed, tests.doubts,
                                                        ask.outside.has_value());
            a.summary += ": " + because;
            err << "ulsp: every test file is "
                << (tests.files.size() > limit ? "selected" : "listed") << ": " << because << "; "
                << fewer(tests) << '\n';
        } else if (!read.empty()) {
            err << "ulsp: a test that reads " << others(read, "other changed document")
                << " is not looked for\n";
        }
        if (const auto most = render::most_tests(tests); !most.empty()) {
            a.summary += "; " + most;
            err << "ulsp: " << most << "; " << fewer(tests) << '\n';
        }
        if (!tests.unlisted.empty()) {
            err << "ulsp: no test runner is given " << others(tests.unlisted, "other such program")
                << ": not listed\n";
        }
    }

    // What even that list may miss. A changed file that is not indexed yet may be a test, or lead
    // to one: the note on those is Session's.
    a.exit = snap->status().pending == 0 ? Exit::ok : Exit::verdict_false;
    const auto misses = [&](const std::string& what) {
        err << "ulsp: " << what << '\n';
        a.exit = Exit::verdict_false;
    };
    std::vector<std::string> unseen;
    const indexer::TestFiles test_paths(*snap);
    std::ranges::copy_if(unknown, std::back_inserter(unseen), [&](const std::string& path) {
        const auto& skipped = snap->status().over_limit;
        return (!skipped || !std::ranges::binary_search(*skipped, path, std::ranges::less{},
                                                        &indexer::OverLimitFile::path)) &&
               test_paths.may_be_unseen(s.root(), path);
    });
    if (!tests.over_limit.empty()) {
        a.summary += "; incomplete test coverage: " + std::to_string(tests.over_limit.size()) +
                     " candidates over the 4 MiB index limit";
        for (const auto& path : tests.over_limit) {
            misses("incomplete test coverage: over the 4 MiB index limit: " + path);
        }
    }
    for (const auto& path : unseen) {
        misses("not listed, for the index does not have it: " + path +
               " was changed and may be a test");
    }
    if (tests.all && tests.files.empty()) {
        misses("the index knows no test file here");
    }
    if (snap->status().unreadable != nullptr) { // the note on those is Session's too
        misses("a test in what could not be read is not listed");
    }
    if (const auto found = (sure ? tests.sure : tests.files).size(); found > limit) {
        misses(std::to_string(limit) + " of " + std::to_string(found) +
               " test files are listed: --limit cut the others");
    }
    if (tests.deeper && !tests.all) {
        misses("more depends on the change beyond --depth " + args.text("--depth") +
               ": a test there is not listed");
    }
    if (const auto large = render::too_large(tests); !large.empty()) {
        misses(large);
    }
    if (const auto cut = note_cut(s, changed.cut); !cut.empty()) {
        misses(cut);
    }
    render::add_gone(*snap, changed.gone, {s.doc(), s.data()});
    set_fields(s, *snap, tests, unknown, unseen, read);
    return a;
}

} // namespace ulsp::cli
