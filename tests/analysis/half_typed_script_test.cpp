// What an editor sends of TypeScript while it is typed: a sample with every form that the readers
// of types and of parameters know (extract/typescript_signatures.cpp, types/expected.cpp,
// types/unnamed_types.cpp), cut off at every byte, and without each of its words and signs. A field
// that is always there in whole code is missing in one of these, and tree-sitter reads through a
// missing node: the test is that the facts are extracted, whatever they are.
#include "support.hpp"

#include <gtest/gtest.h>

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

constexpr std::string_view kSample = R"(import { make, type Row } from './make';
export type Run<T extends Row = Row> = (this: App, row: T, ...rest: [Row, Run]) => void;
type Either = Run | { at: Row; go?(n: number): void } | readonly Row[] | undefined;
type Of = App['rows'][number];
type Both = Row & { by: ReturnType<typeof make> };
interface Listen<E> { (one: (e: E) => void, all?: any[]): Off; (...all: E[]): void; [k: string]: E }
export const plain: Run = (...args) => { args[0]; };
export const { rows, by: put = 1, ...others } = window;
function pick(name: 'a', h: Run): void;
function pick(name: any, { at, go = 2 }: { at: Row; go: Off } = make(), ...rest) { return [name]; }
export class App extends Base<Row> implements Run {
  static made = make();
  run?: Run | ((e: Row, ...n: number[]) => void) = (...args) => {};
  readonly rows!: Array<InstanceType<typeof App>>;
  constructor(private one: Row, two?: Partial<Row>) { super(); this.run = (e) => e.go(); }
  get off(): Listen<Row> { return ((x) => x) as Off; }
  on<K extends keyof Row>(this: App, k: K, f: (r: Row[K]) => void): asserts k is K;
  on(k, f) { this.rows!.map((r, i) => r.run({ go: (n) => n, go2(m) {} }, ...[k])); }
}
declare global { interface Window { h: { app: App; row: Row } } }
const taken = { run: async (e) => (await e).at } satisfies Partial<App>;
)";

/// A test for each: one alone is seconds of work in a dev build.
constexpr std::size_t kHands = 4;

class HalfTypedScript : public ::testing::TestWithParam<std::size_t> {};

TEST_P(HalfTypedScript, IsReadWhereverItIsCutOff) {
    for (auto end = GetParam(); end <= kSample.size(); end += kHands) {
        SCOPED_TRACE("the first " + std::to_string(end) + " bytes");
        EXPECT_EQ(test::extract("typescript", kSample.substr(0, end)).language, "typescript");
    }
}

TEST_P(HalfTypedScript, IsReadWithoutAnyOneOfItsWordsAndSigns) {
    const auto word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    std::size_t nth = 0;
    for (std::size_t at = 0; at < kSample.size();) {
        auto end = at + 1;
        while (word(kSample[at]) && end < kSample.size() && word(kSample[end])) {
            ++end;
        }
        const bool space = std::isspace(static_cast<unsigned char>(kSample[at])) != 0;
        if (!space && nth++ % kHands == GetParam()) {
            SCOPED_TRACE("without '" + std::string(kSample.substr(at, end - at)) + "' at byte " +
                         std::to_string(at));
            const auto text = std::string(kSample.substr(0, at)) + std::string(kSample.substr(end));
            EXPECT_EQ(test::extract("typescript", text).language, "typescript");
        }
        at = end;
    }
}

INSTANTIATE_TEST_SUITE_P(Hands, HalfTypedScript, ::testing::Range(std::size_t{0}, kHands));

} // namespace
