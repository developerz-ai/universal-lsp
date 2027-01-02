// libFuzzer for Tier 3. The first line of an input says what the rest is:
//   `constraints`: a random constraint set (terms and constraints decoded from
//                  the bytes) solved under a small budget;
//   a language id: a file of that language, inferred end to end. Every language
//                  whose plugin declares type rules is drawn, whoever added it.
// Neither may crash, trip a sanitizer, or run past its budget: the occurs
// check and the step budget are what keep a hostile input finite.
// The type fixtures are the seeds: the mutator starts from them, and takes out
// or repeats words and lines, which is what half-typed code looks like, and
// nests one construct in itself.
//   bin/dev fuzz fuzz_types [seconds]
// ULSP_FUZZ_LANGUAGE=php draws that one language only.
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/infer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <random>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

extern "C" std::size_t LLVMFuzzerMutate(std::uint8_t* data, std::size_t size, std::size_t max);

namespace {

using namespace ulsp::analysis;
using namespace ulsp::analysis::types;

constexpr std::uint64_t kBudget = 20'000;

void constraints(const std::uint8_t* data, std::size_t size) {
    TypeStore store;
    Solver solver(store, kBudget,
                  {.array = store.intern("Array"),
                   .promise = store.intern("Promise"),
                   .nullish = {store.prim("undefined")},
                   .javascript_await = true});
    std::vector<TermId> pool{store.unknown()};
    for (int i = 0; i < 8; ++i) {
        pool.push_back(store.fresh_var(static_cast<std::uint32_t>(i % 3)));
    }
    const Sym names[] = {store.intern("List"), store.intern("Pair"), store.intern("Array"),
                         store.intern("Promise")};
    auto at = [&](std::uint8_t b) { return pool[b % pool.size()]; };
    const Provenance why{.span = {}, .line = 0, .column = 0, .rule = "fuzz"};
    for (std::size_t i = 0; i + 3 < size; i += 4) {
        const auto op = data[i];
        const auto a = at(data[i + 1]);
        const auto b = at(data[i + 2]);
        const auto c = data[i + 3];
        switch (op % 12) {
        case 0:
            pool.push_back(store.prim((c & 1U) != 0 ? "number" : "string"));
            break;
        case 1: {
            const std::vector<TermId> args{a};
            pool.push_back(store.nominal(names[c % 4], args));
            break;
        }
        case 2: {
            const std::vector<TermId> args{a, b};
            pool.push_back(store.nominal(names[1], args));
            break;
        }
        case 3: {
            const std::vector<TermId> params{a};
            pool.push_back(store.function(params, b));
            break;
        }
        case 4: {
            const std::vector<Sym> labels{store.intern(std::string(1, char('a' + c % 3)))};
            const std::vector<TermId> types{a};
            pool.push_back(store.record(labels, types));
            break;
        }
        case 5:
            pool.push_back(solver.new_table());
            break;
        case 6: {
            const std::vector<TermId> members{a, b};
            pool.push_back(store.union_of(members));
            break;
        }
        case 7: {
            solver.enter();
            pool.push_back(store.fresh_var(solver.level()));
            solver.leave();
            const auto scheme = solver.generalize(pool.back());
            pool.push_back(solver.instantiate(scheme));
            break;
        }
        default: {
            const auto kind = static_cast<ConstraintKind>(op % 8);
            if (kind == ConstraintKind::call) {
                const std::vector<TermId> args{at(c)};
                solver.add_call(a, args, b, why);
            } else {
                solver.add({.kind = kind,
                            .a = a,
                            .b = b,
                            .member = names[c % 4],
                            .first = 0,
                            .count = 0,
                            .why = why});
            }
            break;
        }
        }
    }
    solver.solve();
    for (const auto t : pool) {
        (void)solver.zonk(t);
        (void)solver.explain(t);
    }
    if (solver.steps() > kBudget + 1) {
        std::abort(); // the budget is the bound
    }
}

constexpr std::size_t kMaxNesting = 32U << 10U;
constexpr std::string_view kConstraints = "constraints";

/// One thing to draw: its first line, and the files it starts from.
struct Subject {
    std::string id;
    std::vector<std::string> seeds;
};

std::vector<Subject> subjects() {
    const char* only = std::getenv("ULSP_FUZZ_LANGUAGE");
    std::vector<Subject> out;
    if (only == nullptr) {
        out.push_back({.id = std::string(kConstraints), .seeds = {}});
    }
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        const std::string id(language->id());
        if (!has_builtin_type_rules(id) || (only != nullptr && id != only)) {
            continue;
        }
        Subject subject{.id = id, .seeds = {}};
        // types_golden_test keeps a fixture for each of them.
        for (const auto& e :
             std::filesystem::directory_iterator(std::string(ULSP_TYPES_FIXTURES "/") + id)) {
            if (e.path().extension() != ".txt") {
                std::ifstream in(e.path(), std::ios::binary);
                subject.seeds.emplace_back(std::istreambuf_iterator<char>(in),
                                           std::istreambuf_iterator<char>());
            }
        }
        out.push_back(std::move(subject));
    }
    if (out.empty()) {
        std::cerr << "ULSP_FUZZ_LANGUAGE=" << only << " has no type rules: name a language whose "
                  << "plugin.lua declares `types`\n";
        std::exit(2);
    }
    return out;
}

const std::vector<Subject>& all_subjects() {
    static const auto all = subjects();
    return all;
}

/// The end of the word at `at`, or of the one sign there.
std::size_t word_end(const std::string& text, std::size_t at) {
    const auto word = [&](std::size_t i) {
        return i < text.size() &&
               (std::isalnum(static_cast<unsigned char>(text[i])) != 0 || text[i] == '_');
    };
    auto end = at + 1;
    while (word(at) && word(end)) {
        ++end;
    }
    return end;
}

/// An edit as someone typing makes it.
void edit(std::string& text, std::minstd_rand& random) {
    if (text.empty()) {
        return;
    }
    const auto line_end = [&](std::size_t at) {
        return std::min(text.find('\n', at), text.size() - 1) + 1;
    };
    const auto at = random() % text.size();
    const auto to = random() % text.size();
    const auto word = text.substr(at, word_end(text, at) - at);
    const auto line = text.substr(at, line_end(at) - at);
    switch (random() % 7) {
    case 0:
        text.erase(at, word.size());
        break;
    case 1:
        text.erase(at, line.size());
        break;
    case 2:
        text.erase(at); // what is typed so far
        break;
    case 3:
        text.insert(to, line);
        break;
    case 4:
        text.insert(to, word);
        break;
    case 5: { // a line in itself, many times over: the walk has a limit for each way down
        std::string many;
        for (auto times = std::size_t{8} << (random() % 8); times > 0 && many.size() < kMaxNesting;
             --times) {
            many += line;
        }
        text.insert(at, many);
        break;
    }
    default:
        text.replace(to, word_end(text, to) - to, word); // one name for two things
        break;
    }
}

void source(std::string_view id, std::string_view text) {
    const auto* language = parse::LanguageRegistry::builtin().find(id);
    const auto* index = builtin_rule_index(id);
    // The grammars are not what is fuzzed here: on noise, their error recovery
    // can take a minute over 50 KB.
    std::stop_source stop;
    std::mutex mutex;
    std::condition_variable_any done;
    const std::jthread watchdog([&](const std::stop_token& parsed) {
        std::unique_lock lock(mutex);
        if (!done.wait_for(lock, parsed, std::chrono::seconds(2), [] { return false; }) &&
            !parsed.stop_requested()) {
            stop.request_stop();
        }
    });
    auto parsed = parse::parse({.language = language->ts_language(),
                                .bytes = text,
                                .old_tree = nullptr,
                                .included_ranges = {}},
                               stop.get_token());
    if (!parsed) {
        return;
    }
    const auto tree = std::move(parsed).value();
    const parse::ParentCache parents; // as during an extraction
    const auto types =
        infer(*index, ts_tree_root_node(tree.get()), text, {.budget = kBudget, .stop = {}});
    (void)types->dump(text);
    (void)types->hints(0, static_cast<std::uint32_t>(text.size()));
    for (const auto& s : types->sites()) {
        if (s.span.end > text.size() || s.span.begin > s.span.end) {
            std::abort();
        }
        (void)types->nominal_name(s.type);
        (void)types->external_callee(s.type);
        (void)types->foreign_path(s.type);
    }
}

} // namespace

extern "C" int LLVMFuzzerInitialize(int* argc, char*** argv) {
    // With no corpus libFuzzer cuts every input at 4 KiB: a fixture in half, and
    // no nesting to speak of. First, so that a flag given by hand wins.
    static std::string length = "-max_len=65536";
    static std::string control = "-len_control=0";
    static std::vector<char*> all(*argv, *argv + *argc);
    all.insert(all.begin() + 1, {length.data(), control.data()});
    *argc = static_cast<int>(all.size());
    all.push_back(nullptr);
    *argv = all.data();
    return 0;
}

extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data, std::size_t size,
                                               std::size_t max, unsigned int seed) {
    std::minstd_rand random(seed);
    const auto& all = all_subjects();
    std::string input(reinterpret_cast<const char*>(data), size);
    const auto known =
        std::ranges::find_if(all, [&](const Subject& s) { return input.starts_with(s.id + "\n"); });
    const bool fresh = known == all.end() || random() % 64 == 0;
    const auto& subject = fresh ? all[random() % all.size()] : *known;
    const auto header = subject.id + "\n";
    auto text = fresh ? std::string() : input.substr(header.size());
    if (fresh && !subject.seeds.empty()) {
        text = subject.seeds[random() % subject.seeds.size()];
    }
    if (max <= header.size()) {
        return 0;
    }
    const auto room = max - header.size();
    if (subject.id != kConstraints && random() % 4 != 0) {
        for (auto edits = 1 + random() % 4; edits > 0; --edits) {
            edit(text, random);
        }
        text.resize(std::min(text.size(), room));
    } else {
        const auto held = std::min(text.size(), room);
        text.resize(room);
        text.resize(LLVMFuzzerMutate(reinterpret_cast<std::uint8_t*>(text.data()), held, room));
    }
    std::ranges::copy(header + text, data);
    return header.size() + text.size();
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    const auto line = input.find('\n');
    if (line == std::string_view::npos) {
        return -1; // says nothing about itself: not for the corpus
    }
    const auto id = input.substr(0, line);
    const auto body = input.substr(line + 1);
    // ULSP_FUZZ_LANGUAGE holds for a replayed corpus too, not only for what
    // the mutator draws: an entry of another subject is not run.
    if (std::ranges::none_of(all_subjects(), [&](const Subject& s) { return s.id == id; })) {
        return -1;
    }
    if (id == kConstraints) {
        constraints(data + line + 1, body.size());
    } else if (has_builtin_type_rules(id)) {
        source(id, body);
    } else {
        return -1;
    }
    return 0;
}
