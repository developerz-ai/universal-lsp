// `run("import { liveCounts } from './a'; liveCounts()")`: a string that is a program may use what
// it names, where the name is one that no sentence has by chance (extract::in_a_program).
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Places = std::set<std::string>;

class NameInPrograms : public NameUses {
protected:
    Places quoted(const std::string& spec) const {
        Places out;
        const auto uses = scan(spec);
        EXPECT_TRUE(uses.unexplained.empty()) << spec;
        for (const auto& use : uses.quoted) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }
};

TEST_F(NameInPrograms, AProgramInAStringMayUseTheName) {
    load({{"src/a.ts", "export function liveCounts() { return 1; }\nexport function stop() {}\n"},
          {"t/a.ts", "run(`import { liveCounts } from '../src/a';\n  liveCounts()`);\n"
                     "run('liveCounts(1)');\nrun(`const n = liveCounts(${1})`);\n"
                     "run('import { stop } from \"../src/a\"; stop()');\n"}});
    EXPECT_EQ(quoted("liveCounts"), (Places{"t/a.ts:1", "t/a.ts:2", "t/a.ts:3", "t/a.ts:4"}));
    EXPECT_EQ(quoted("stop"), Places{}) << "an ordinary word";
}

TEST_F(NameInPrograms, ASentenceUsesNothing) {
    load({{"src/a.ts", "export function liveCounts() { throw 'liveCounts: none'; }\n"},
          {"t/a.ts", "// run('liveCounts()');\ntest('liveCounts() is one', () => {});\n"
                     "test('that liveCounts counts', () => {});\n"},
          {"b.py", "def live_counts():\n    \"\"\"As in `n = live_counts()`.\"\"\"\n"
                   "    return 1\n"}});
    EXPECT_EQ(quoted("liveCounts"), Places{});
    EXPECT_EQ(quoted("live_counts"), Places{}) << "a docstring's example";
}

} // namespace
} // namespace ulsp::test
