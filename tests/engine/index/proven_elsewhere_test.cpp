// The last word on what a rename writes: whoever found a place, one that is proven to mean a
// definition which is not renamed is not written.
#include "index/proven_elsewhere.hpp"
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class ProvenElsewhere : public NameUses {
protected:
    /// The first `name` behind `before` in `path`.
    indexer::SitePlace place(const std::string& path, const std::string& before,
                             const std::string& name) {
        const auto text = slurp(repo() / path);
        const auto from = text.find(before);
        EXPECT_NE(from, std::string::npos) << path << " has no " << before;
        const auto at = text.find(name, from);
        EXPECT_NE(at, std::string::npos) << path << " has no " << name;
        return {snap_->file_index(path).value(), static_cast<std::uint32_t>(at)};
    }

    using Places = std::vector<indexer::SitePlace>;
    using Left = std::vector<std::size_t>;

    Left left(const std::string& name, const Places& places,
              const std::set<std::uint32_t>& changed = {}) const {
        return indexer::proven_elsewhere(*snap_, name, places, changed);
    }
};

const std::string kTill = "export class Till { shut() {} }\n";
const Files kTwo{{"a.ts", kTill},
                 {"b.ts", kTill},
                 {"use.ts", "import * as A from './a';\nimport * as B from './b';\n"
                            "import { lib } from 'lib';\n"
                            "export function both(a: A.Till, b: B.Till) {\n  a.shut();\n"
                            "  b.shut();\n  lib().shut();\n}\n"
                            "export function other(b: B.Till) {\n  b.shut();\n}\n"}};

TEST_F(ProvenElsewhere, IsWhatMeansADefinitionThatStays) {
    load(kTwo);
    const auto own = place("a.ts", "Till", "shut");
    const auto its = place("b.ts", "Till", "shut");
    const auto ours = place("use.ts", "a.shut", "shut");
    const auto theirs = place("use.ts", "b.shut", "shut");
    const auto unknown = place("use.ts", "lib()", "shut");
    const auto alone = place("use.ts", "other", "shut"); // its scope has no other
    EXPECT_EQ(left("shut", {own, theirs, ours, unknown, alone}), (Left{1, 4}));
    EXPECT_EQ(left("shut", {own, theirs, ours, unknown, alone, its}), Left{}) << "both are renamed";
    EXPECT_EQ(left("shut", {own, theirs, alone}, {theirs.file}), Left{})
        << "the file is not what was indexed";
    EXPECT_EQ(left("shut", {own, theirs}, {its.file}), Left{})
        << "nobody knows where the definition is now";
}

// An object's key is a variable too: one of both is reason enough to write the word.
TEST_F(ProvenElsewhere, IsNoWordThatMeansASecondThing) {
    load({{"a.ts", "export interface Opts { depth: number }\n"
                   "export function take(o: Opts) { return o; }\n"},
          {"use.ts", "import { take } from './a';\nconst depth = 1;\n"
                     "export function go() {\n  take({ depth });\n}\n"}});
    const auto both = place("use.ts", "take({", "depth");
    EXPECT_EQ(left("depth", {place("use.ts", "const", "depth"), both}), Left{});
    EXPECT_EQ(left("depth", {place("a.ts", "Opts", "depth"), both}), Left{});
}

// `order.status = 1` calls `status=`, which the word that declares `status` declares with it.
TEST_F(ProvenElsewhere, IsNoSetterThatIsRenamedWithItsGetter) {
    load({{"a.rb", "class Order\n  attr_accessor :status\nend\n"
                   "class Bill\n  attr_accessor :status\nend\n"},
          {"use.rb", "def both\n  order = Order.new\n  bill = Bill.new\n"
                     "  order.status = 1\n  bill.status = 2\nend\n"}});
    EXPECT_EQ(left("status", {place("a.rb", "Order", "status"), place("use.rb", "order.", "status"),
                              place("use.rb", "bill.", "status")}),
              Left{2});
}

// A declaration in C++ that nobody put together with the code that is renamed.
TEST_F(ProvenElsewhere, IsNothingThatMayBeAPartOfTheSymbol) {
    load({{"a.hpp", "struct Till {\n  void shut();\n  void shut(int n);\n};\n"},
          {"use.cpp", "#include \"a.hpp\"\nvoid go(Till& t) {\n  t.shut();\n  t.shut(1);\n}\n"}});
    EXPECT_EQ(
        left("shut", {place("a.hpp", "shut(int", "shut"), place("use.cpp", "t.shut()", "shut"),
                      place("use.cpp", "t.shut(1)", "shut")}),
        Left{});
}

} // namespace
} // namespace ulsp::test
