// libFuzzer for Tier 3. The first byte picks a mode:
//   even: the rest is a random constraint set (terms and constraints decoded
//         from the bytes) solved under a small budget;
//   odd:  the rest is a TypeScript (or Lua) file, inferred end to end.
// Neither may crash, trip a sanitizer, or run past its budget: the occurs
// check and the step budget are what keep a hostile input finite.
// Build like fuzz_extract (tests/analysis/fuzz_extract.cpp), target fuzz_types:
//   build/fuzz/tests/analysis/fuzz_types -max_total_time=120 -timeout=10 <corpus-dir>
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/types/infer.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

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

void source(std::uint8_t mode, const std::uint8_t* data, std::size_t size) {
    const auto* id = (mode & 2U) != 0 ? "lua" : "typescript";
    const auto* language = parse::LanguageRegistry::builtin().find(id);
    const auto* rules = builtin_type_rules(id);
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    auto tree = parse::parse({.language = language->ts_language(),
                              .bytes = text,
                              .old_tree = nullptr,
                              .included_ranges = {}},
                             {})
                    .value();
    const auto types =
        infer(*rules, ts_tree_root_node(tree.get()), text, {.budget = kBudget, .stop = {}});
    (void)types->dump(text);
    for (const auto& s : types->sites()) {
        if (s.span.end > text.size() || s.span.begin > s.span.end) {
            std::abort();
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    if ((data[0] & 1U) == 0) {
        constraints(data + 1, size - 1);
    } else {
        source(data[0], data + 1, size - 1);
    }
    return 0;
}
