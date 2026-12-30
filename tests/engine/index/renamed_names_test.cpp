// A module may call what it hands on otherwise, and a later one call it as before: `export { open
// as low }`, `export { low as open }`. That is a use of `open` by a name somebody chose, which a
// rename of it leaves, and with it all who have it from there: written, they took a name that
// nobody exports.
#include "engine/index/name_family.hpp"
#include "name_uses_fixture.hpp"

#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class RenamedNames : public NameUses {
protected:
    /// The lines that a rename of `spec` writes beside its definition, with a `?` where it asks.
    Lines written(const std::string& spec) const {
        const indexer::NameScan scan{.root = repo()};
        const auto family = indexer::name_family(*snap_, node(spec), scan);
        Lines out;
        for (const auto& site : indexer::family_sites(*snap_, family, scan)) {
            out.insert(at(site.file, site.line) + (site.certain ? "" : "?"));
        }
        const auto uses = indexer::family_uses(*snap_, family, scan);
        for (const auto& use : uses.taken) {
            out.insert(at(use.file, use.line));
        }
        for (const auto& use : uses.unexplained) {
            out.insert(at(use.file, use.line) + "?");
        }
        return out;
    }
};

struct Handed {
    std::string what;
    Files files; // beside the one of `open`
    Lines written;

    friend void PrintTo(const Handed& c, std::ostream* out) { *out << c.what; }
};

class ScriptNames : public RenamedNames, public testing::WithParamInterface<Handed> {};

TEST_P(ScriptNames, ThatAModuleGivesAreLeft) {
    auto files = GetParam().files;
    files.emplace_back("a.ts", "export function open() {}\nexport default open;\n");
    load(files);
    auto expected = GetParam().written;
    expected.insert("a.ts:2");
    EXPECT_EQ(written("a.ts:open"), expected);
}

const std::string kUses = "export const one = () => open();\n";
const std::pair<std::string, std::string> kLow{"low.ts", "export { open as low } from './a';\n"};

INSTANTIATE_TEST_SUITE_P(
    EachWay, ScriptNames,
    testing::Values(
        Handed{"by a clause",
               {{"hub.ts", "import { open as inner } from './a';\nexport { inner as open };\n"},
                {"use.ts", "import { open } from './hub';\n" + kUses}},
               {"hub.ts:1"}},
        Handed{"by two statements",
               {kLow,
                {"hub.ts", "export { low as open } from './low';\n"},
                {"use.ts", "import { open } from './hub';\n" + kUses}},
               {"low.ts:1"}},
        Handed{"and handed on by a star",
               {kLow,
                {"hub.ts", "export { low as open } from './low';\n"},
                {"far.ts", "export * from './hub';\n"},
                {"use.ts", "import { open } from './far';\n" + kUses}},
               {"low.ts:1"}},
        Handed{
            "to who imports all of it",
            {kLow,
             {"hub.ts", "export { low as open } from './low';\n"},
             {"use.ts", "import * as hub from './hub';\nexport const one = () => hub.open();\n"}},
            {"low.ts:1"}},
        Handed{"to who calls it otherwise",
               {kLow,
                {"hub.ts", "export { low as open } from './low';\n"},
                {"use.ts",
                 "import { open as start } from './hub';\nexport const one = () => start();\n"}},
               {"low.ts:1"}},
        Handed{"in the file that uses it",
               {kLow, {"use.ts", "import { low as open } from './low';\n" + kUses}},
               {"low.ts:1"}},
        Handed{"in the file that uses it, behind a comment",
               {kLow, {"use.ts", "import { low as /* keep */ open } from './low';\n" + kUses}},
               {"low.ts:1"}},
        Handed{
            "in the file that uses it, on a line of its own",
            {kLow, {"use.ts", "import {\n  low as // keep\n    open,\n} from './low';\n" + kUses}},
            {"low.ts:1"}},
        Handed{"in the file that loads it, behind a comment",
               {kLow, {"use.ts", "const { low: /* keep */ open } = require('./low');\n" + kUses}},
               {"low.ts:1"}},
        // Nobody says the name of a default, and who gives it one says the definition's.
        Handed{"but not to a default",
               {{"hub.ts", "export { default as open } from './a';\n"},
                {"use.ts", "import { open } from './hub';\n" + kUses}},
               {"hub.ts:1", "use.ts:1", "use.ts:2"}},
        Handed{"and to another file by its own",
               {kLow,
                {"hub.ts", "export { low as open } from './low';\n"},
                {"left.ts", "import { open } from './hub';\n" + kUses},
                {"star.ts", "export * from './a';\n"},
                {"use.ts", "import { open } from './star';\n" + kUses}},
               {"low.ts:1", "use.ts:1", "use.ts:2"}}));

class RustNames : public RenamedNames, public testing::WithParamInterface<Handed> {};

TEST_P(RustNames, ThatAModuleGivesAreLeft) {
    auto files = GetParam().files;
    files.insert(
        files.end(),
        {{"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n"},
         {"src/lib.rs", "pub mod a;\npub mod low;\npub mod hub;\npub mod user;\n"},
         {"src/a.rs", "pub fn open() {}\n"},
         {"src/low.rs", "pub use crate::a::open as low;\n"}});
    load(files);
    auto expected = GetParam().written;
    expected.insert("src/low.rs:1");
    EXPECT_EQ(written("src/a.rs:open"), expected);
}

const std::pair<std::string, std::string> kHub{"src/hub.rs", "pub use crate::low::low as open;\n"};

INSTANTIATE_TEST_SUITE_P(
    EachWay, RustNames,
    testing::Values(
        Handed{"by two statements",
               {kHub, {"src/user.rs", "use crate::hub::open;\n\npub fn one() {\n    open();\n}\n"}},
               {}},
        Handed{"in one file",
               {{"src/hub.rs", "use crate::a::open as inner;\npub use inner as open;\n"},
                {"src/user.rs", "use crate::hub::open;\n\npub fn one() {\n    open();\n}\n"}},
               {"src/hub.rs:1"}},
        Handed{"to who writes the path",
               {kHub, {"src/user.rs", "pub fn one() {\n    crate::hub::open();\n}\n"}},
               {}},
        Handed{"to who takes all of it",
               {kHub, {"src/user.rs", "use crate::hub::*;\n\npub fn one() {\n    open();\n}\n"}},
               {}},
        Handed{"and to another file by its own",
               {{"src/hub.rs", "pub use crate::a::open;\n"},
                {"src/user.rs", "use crate::hub::open;\n\npub fn one() {\n    open();\n}\n\n"
                                "mod two {\n    use crate::low::low as open;\n\n"
                                "    pub fn one() {\n        open();\n    }\n}\n"}},
               {"src/hub.rs:1", "src/user.rs:1", "src/user.rs:4"}}));

} // namespace
} // namespace ulsp::test
