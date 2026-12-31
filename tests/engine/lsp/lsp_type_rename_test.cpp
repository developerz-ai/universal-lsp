// A rename of a type in an editor takes what other definitions call the same: its
// constructors, its destructor, what stands outside the class (indexer::NameUses::along),
// from the class and from any of them alike.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <ostream>
#include <utility>

namespace ulsp::test {
namespace {

struct TypeRename {
    std::string test;
    std::string language;
    std::string path;
    std::string text; // `Till` in it is the type; `|` before each place asked from
    std::string other;
    std::string uses;
};

std::ostream& operator<<(std::ostream& out, const TypeRename& c) {
    return out << c.test;
}

const std::vector<TypeRename>& type_renames() {
    static const std::vector<TypeRename> kCases{
        {"Java", "java", "till/Till.java", "class |Till {\n  |Till() {}\n  |Till(int n) {}\n}\n",
         "till/Use.java", "class Use {\n  Till run() { return new Till(3); }\n}\n"},
        {"Csharp", "csharp", "till/Till.cs",
         "class |Till {\n  public |Till(int n) {}\n  ~|Till() {}\n}\n", "till/Use.cs",
         "class Use {\n  Till Run() { return new Till(3); }\n}\n"},
        {"Cpp", "cpp", "till/till.hpp",
         "#pragma once\nclass |Till {\npublic:\n  explicit |Till(int n);\n  ~Till();\n"
         "  int count() const;\n};\n",
         "till/till.cpp",
         "#include \"till.hpp\"\nTill::Till(int n) {}\nTill::~Till() {}\n"
         "int Till::count() const { return 1; }\n"},
        {"CppConversion", "cpp", "till/till.hpp",
         "#pragma once\nstruct |Till {};\nstruct Row {\n  operator |Till() const;\n"
         "  operator const |Till&() const;\n};\n",
         "till/row.cpp", "#include \"till.hpp\"\nRow::operator Till() const { return Till(); }\n"},
        {"CsharpConversion", "csharp", "till/Row.cs",
         "class |Till { }\nclass Row {\n"
         "  public static explicit operator |Till(Row row) => null;\n}\n",
         "till/Use.cs", "class Use {\n  Till Run(Row row) { return (Till)row; }\n}\n"},
        {"CppInItsClass", "cpp", "till/till.hpp",
         "#pragma once\nstruct |Till {\n  ~|Till() { shut(); }\n  void shut() {}\n"
         "  |Till& operator=(const Till& other) { return *this; }\n};\n",
         "till/use.cpp", "#include \"till.hpp\"\nvoid run() { Till till; }\n"},
        {"CppInitializer", "cpp", "till/till.hpp",
         "#pragma once\nstruct |Till {\n  Till(int n) {}\n  Till() : |Till(1) {}\n};\n"
         "struct Low : Till {\n  Low() : |Till(2) {}\n};\n",
         "till/use.cpp",
         "#include \"till.hpp\"\nstruct Use : Till {\n  Use();\n};\nUse::Use() : Till{3} {}\n"},
    };
    return kCases;
}

std::string without_marks(std::string text) {
    std::erase(text, '|');
    return text;
}

std::string renamed(std::string text) {
    for (auto at = text.find("Till"); at != std::string::npos; at = text.find("Till", at)) {
        text.replace(at, 4, "Drawer");
    }
    return text;
}

/// `text`, ASCII, with the edits of `reply` for `file`.
std::string edited(const Reply& reply, const std::string& file, const std::string& text) {
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> edits;
    const auto offset = [&](const rpc::JsonValue& position) {
        std::size_t at = 0;
        for (auto line = position.require("line").as_uint32(); line > 0; --line) {
            at = text.find('\n', at) + 1;
        }
        return at + position.require("character").as_uint32();
    };
    for (const auto& edit : reply.result().require("changes").require(file).elements()) {
        const auto range = edit.require("range");
        edits[offset(range.require("start"))] = {offset(range.require("end")),
                                                 std::string(edit.require("newText").as_string())};
    }
    std::string out = text;
    for (const auto& [begin, edit] : edits) {
        out.replace(begin, edit.first - begin, edit.second);
    }
    return out;
}

class LspTypeRename : public LspNavigation, public testing::WithParamInterface<TypeRename> {
protected:
    void SetUp() override {
        spit(repo() / GetParam().path, without_marks(GetParam().text));
        spit(repo() / GetParam().other, GetParam().uses);
        LspNavigation::SetUp();
    }
};

TEST_P(LspTypeRename, TakesWhatIsCalledTheSameFromWhicheverIsAsked) {
    const TypeRename& c = GetParam();
    const std::string text = without_marks(c.text);
    const auto here = uri(c.path);
    open(here, text, c.language);
    std::size_t marks = 0;
    for (auto at = c.text.find('|'); at != std::string::npos; at = c.text.find('|', at + 1)) {
        const auto cursor = at - marks++;
        const auto line = cursor == 0 ? 0 : text.rfind('\n', cursor - 1) + 1;
        const auto row =
            static_cast<std::uint32_t>(std::ranges::count(text.substr(0, cursor), '\n'));
        const auto reply = request("textDocument/rename",
                                   R"({"textDocument":{"uri":")" + here + R"("},"position":)" +
                                       position(row, static_cast<std::uint32_t>(cursor - line)) +
                                       R"(,"newName":"Drawer"})");
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(changed(reply), (std::set{here, uri(c.other)}));
        EXPECT_EQ(edited(reply, here, text), renamed(text)) << "asked at line " << row + 1;
        EXPECT_EQ(edited(reply, uri(c.other), c.uses), renamed(c.uses));
    }
    EXPECT_GE(marks, 2U);
}

INSTANTIATE_TEST_SUITE_P(Languages, LspTypeRename, testing::ValuesIn(type_renames()),
                         [](const auto& test) { return test.param.test; });

/// The same of a symbol's other definitions: those in its scope go with it, those another
/// file may add to it stop the rename.
class LspSymbolParts : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/till.ts", merged_);
        spit(repo() / "till/a.cs", "namespace Shop;\npartial class Till {\n}\n");
        spit(repo() / "till/b.cs", "namespace Shop;\npartial class Till {\n}\n");
        LspNavigation::SetUp();
    }

    Reply rename(const std::string& file, std::uint32_t line, std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + file +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":"Drawer"})");
    }

    std::string merged_ = "export interface Till {\n  a: number;\n}\n"
                          "export interface Till {\n  b: number;\n}\n"
                          "export const open = (till: Till) => till.a;\n";
};

TEST_F(LspSymbolParts, OfOneScopeAreRenamedTogether) {
    const auto here = uri("till/till.ts");
    open(here, merged_, "typescript");
    for (const std::uint32_t line : {0U, 3U}) {
        const auto reply = rename(here, line, 17);
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(changed(reply), std::set{here});
        EXPECT_EQ(edited(reply, here, merged_), renamed(merged_)) << "asked at line " << line + 1;
    }
}

TEST_F(LspSymbolParts, OfAnotherFileStopTheRename) {
    const auto here = uri("till/a.cs");
    open(here, slurp(repo() / "till/a.cs"), "csharp");
    const auto reply = rename(here, 1, 14);
    EXPECT_NE(reply.error(), 0);
    EXPECT_NE(std::string(reply.message()).find("may be this symbol's (till/b.cs:2)"),
              std::string::npos)
        << reply.message();
}

/// Two modules may each have a class of one name with a method of one name.
class LspRivalRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/a.ts", till_);
        spit(repo() / "till/b.ts", till_);
        spit(repo() / "till/use.ts", use_);
        LspNavigation::SetUp();
    }

    std::string till_ = "export class Till { shut() {} }\n";
    std::string use_ = "import * as A from './a';\nimport * as B from './b';\n"
                       "export function go(a: A.Till, b: B.Till) {\n  a.shut();\n  b.shut();\n}\n";
};

TEST_F(LspRivalRename, LeavesWhatIsProvenToBeTheOthers) {
    const auto here = uri("till/a.ts");
    open(here, till_, "typescript");
    const auto reply =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + here + R"("},"position":)" +
                                           position(0, 20) + R"(,"newName":"dock"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    std::string used = use_;
    used.replace(used.find("a.shut"), 6, "a.dock");
    EXPECT_EQ(edited(reply, uri("till/use.ts"), use_), used);
    EXPECT_EQ(changed(reply), (std::set{here, uri("till/use.ts")}));
}

/// What runs an operator is not found, so a rename of one would leave it behind.
class LspOperatorRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/till.hpp", text_);
        LspNavigation::SetUp();
    }

    std::string text_ = "struct Till {\n  bool operator==(int) const { return true; }\n};\n";
};

TEST_F(LspOperatorRename, IsRefused) {
    const auto here = uri("till/till.hpp");
    open(here, text_, "cpp");
    const auto reply =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + here + R"("},"position":)" +
                                           position(1, 9) + R"(,"newName":"same"})");
    EXPECT_NE(reply.error(), 0);
}

/// A property that a file of another language uses by its getter.
class LspAccessorRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "till/Cart.kt", cart_);
        spit(repo() / "till/Use.java", "package till;\nclass Use {\n"
                                       "  int a(Cart c) { return c.getSize(); }\n}\n");
        LspNavigation::SetUp();
    }

    std::string cart_ = "package till\nclass Cart(val size: Int, val name: String)\n";
};

TEST_F(LspAccessorRename, IsRefusedAndNamesThePlace) {
    const auto here = uri("till/Cart.kt");
    open(here, cart_, "kotlin");
    const auto rename = [&](std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + here +
                                                  R"("},"position":)" + position(1, character) +
                                                  R"(,"newName":"count"})");
    };
    const auto refused = rename(15);
    EXPECT_NE(refused.error(), 0);
    EXPECT_NE(std::string(refused.message()).find("accessor of another language (till/Use.java:3)"),
              std::string::npos)
        << refused.message();
    const auto unused = rename(30); // `name`, which nothing there reads
    EXPECT_EQ(unused.error(), 0) << unused.message();
}

/// A method and what overrides it have one name, and so has what a file hands on.
class LspFamilyRename : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "gate/port.ts", port_);
        spit(repo() / "gate/fake.ts", fake_);
        spit(repo() / "gate/index.ts", index_);
        spit(repo() / "gate/pick.ts", pick_);
        spit(repo() / "gate/Heard.java", heard_);
        LspNavigation::SetUp();
    }

    Reply rename(const std::string& path, const std::string& text, std::string_view language,
                 std::string_view name) {
        const auto file = uri(path);
        open(file, text, std::string(language));
        const auto at = text.find(name);
        const auto line = static_cast<std::uint32_t>(
            std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
        const auto start = at == 0 ? 0 : text.rfind('\n', at - 1) + 1; // npos + 1 is 0
        return request("textDocument/rename",
                       R"({"textDocument":{"uri":")" + file + R"("},"position":)" +
                           position(line, static_cast<std::uint32_t>(at - start)) +
                           R"(,"newName":"Fresh"})");
    }

    std::string port_ = "export interface Port {\n  step(): void;\n}\n"
                        "export function drive(p: Port) {\n  p.step();\n}\n";
    std::string fake_ = "import { Port } from './port';\nexport class Fake implements Port {\n"
                        "  step() {}\n}\nexport function solo(f: Fake) {\n  f.step();\n}\n";
    std::string index_ = "export { Fake } from './fake';\n";
    std::string pick_ = "export function pick(a: string): string;\n"
                        "export function pick(a: number): number;\n"
                        "export function pick(a: any): any {\n  return a;\n}\n"
                        "export function picks() {\n  return pick(1);\n}\n";
    std::string heard_ = "package gate;\n\nimport org.other.Source;\n\n"
                         "class Heard implements Source {\n  @Override public void told() {}\n"
                         "  public void spare() {}\n}\n";
};

std::string with(std::string text, std::string_view name, std::string_view now) {
    for (auto at = text.find(name); at != std::string::npos;
         at = text.find(name, at + now.size())) {
        text.replace(at, name.size(), now);
    }
    return text;
}

TEST_F(LspFamilyRename, AnOverrideAndItsBaseAreRenamedFromEither) {
    for (const auto& [path, text] : {std::pair{"gate/port.ts", port_}, {"gate/fake.ts", fake_}}) {
        const auto reply = rename(path, text, "typescript", "step");
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(changed(reply), (std::set{uri("gate/port.ts"), uri("gate/fake.ts")}));
        EXPECT_EQ(edited(reply, uri("gate/port.ts"), port_), with(port_, "step", "Fresh"));
        EXPECT_EQ(edited(reply, uri("gate/fake.ts"), fake_), with(fake_, "step", "Fresh"));
    }
}

// The places of all of them are read in one go: what is beside one of them is still another's.
TEST_F(LspFamilyRename, ACallOfAnotherMethodBesideEachOfThemStays) {
    const std::string shapes = "package gate;\n\nclass Base {\n  void draw() {}\n}\n\nclass Other "
                               "{\n  void draw() {}\n}\n\n"
                               "class One extends Base {\n  @Override void draw() {}\n"
                               "  static void go(One a, Other o) { a.draw(); o.draw(); }\n}\n\n"
                               "class Two extends Base {\n  @Override void draw() {}\n"
                               "  static void go(Two b, Other o) { o.draw(); b.draw(); }\n}\n";
    spit(repo() / "gate/Base.java", shapes);
    settle_index();
    const auto reply = rename("gate/Base.java", shapes, "java", "draw");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    auto now = with(shapes, "draw", "Fresh");
    now = with(now, "o.Fresh", "o.draw");
    now = with(now, "class Other {\n  void Fresh", "class Other {\n  void draw");
    EXPECT_EQ(changed(reply), std::set{uri("gate/Base.java")});
    EXPECT_EQ(edited(reply, uri("gate/Base.java"), shapes), now);
}

TEST_F(LspFamilyRename, WhatHandsTheNameOnIsWritten) {
    const auto reply = rename("gate/fake.ts", fake_, "typescript", "Fake");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited(reply, uri("gate/index.ts"), index_), "export { Fresh } from './fake';\n");
}

// `export { low as Fake }` is a name that the hub chose: it stays, and so does who has it from
// there.
TEST_F(LspFamilyRename, WhatAModuleCallsSoAgainStays) {
    const std::string hub = "import { Fake as low } from './fake';\nexport { low as Fake };\n";
    const std::string use = "import { Fake } from './hub';\nexport const one = () => new Fake();\n";
    spit(repo() / "gate/hub.ts", hub);
    spit(repo() / "gate/use.ts", use);
    settle_index();
    const auto reply = rename("gate/fake.ts", fake_, "typescript", "Fake");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited(reply, uri("gate/hub.ts"), hub), with(hub, "Fake as", "Fresh as"));
    EXPECT_FALSE(changed(reply).contains(uri("gate/use.ts")));
}

TEST_F(LspFamilyRename, ACallOfAnyOverloadIsProven) {
    const auto reply = rename("gate/pick.ts", pick_, "typescript", "pick(");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("gate/pick.ts")});
    EXPECT_EQ(edited(reply, uri("gate/pick.ts"), pick_), with(pick_, "pick(", "Fresh("));
}

// The key is what an importer calls it by: `{ price: Fresh }` beside `m.Fresh()` was the edit.
TEST_F(LspFamilyRename, WhatAFileHandsItOutByGoesAlong) {
    const std::string price = "function price(n) { return n; }\n";
    const std::string use = "const m = require('./till');\nfunction two() { return m.price(1); }\n";
    const std::vector<std::string> hands{"module.exports = { price };\n",
                                         "exports.price = price;\n",
                                         "const api = { price };\nmodule.exports = api;\n"};
    const auto directory = [](std::size_t i) { return "hand" + std::to_string(i); };
    for (std::size_t i = 0; i < hands.size(); ++i) {
        spit(repo() / directory(i) / "till.js", price + hands[i]);
        spit(repo() / directory(i) / "use.js", use);
    }
    settle_index();
    for (std::size_t i = 0; i < hands.size(); ++i) {
        const std::string text = price + hands[i];
        const auto till = directory(i) + "/till.js";
        const auto reply = rename(till, text, "javascript", "price");
        ASSERT_EQ(reply.error(), 0) << hands[i] << reply.message();
        EXPECT_EQ(changed(reply), (std::set{uri(till), uri(directory(i) + "/use.js")}));
        EXPECT_EQ(edited(reply, uri(till), text), with(text, "price", "Fresh"));
        EXPECT_EQ(edited(reply, uri(directory(i) + "/use.js"), use), with(use, "price", "Fresh"));
    }
}

TEST_F(LspFamilyRename, AnAssociationStopsItAndABareSuperDoesNot) {
    const std::string model = "class Customer < ApplicationRecord\nend\n";
    const std::string payer = "class Payer < ApplicationRecord\nend\n";
    const std::string order = "class Order < ApplicationRecord\n"
                              "  belongs_to :buyer, class_name: \"Customer\"\n"
                              "  belongs_to :payer\nend\n";
    const std::string port = "class Port\n  def pace(n)\n    n\n  end\nend\n\n"
                             "class Low < Port\n  def pace(n)\n    super\n  end\nend\n";
    spit(repo() / "app/models/application_record.rb",
         "class ApplicationRecord < ActiveRecord::Base\nend\n");
    spit(repo() / "app/models/customer.rb", model);
    spit(repo() / "app/models/payer.rb", payer);
    spit(repo() / "app/models/order.rb", order);
    spit(repo() / "lib/port.rb", port);
    settle_index();
    const auto refused = rename("app/models/payer.rb", payer, "ruby", "Payer");
    EXPECT_NE(refused.error(), 0);
    const std::string why(refused.message());
    EXPECT_NE(why.find("1 place(s) name it in another spelling"), std::string::npos) << why;
    EXPECT_NE(why.find("app/models/order.rb:3"), std::string::npos) << why;

    const auto written = rename("app/models/customer.rb", model, "ruby", "Customer");
    ASSERT_EQ(written.error(), 0) << written.message();
    EXPECT_EQ(changed(written),
              (std::set{uri("app/models/customer.rb"), uri("app/models/order.rb")}));
    EXPECT_EQ(edited(written, uri("app/models/order.rb"), order), with(order, "Customer", "Fresh"));
    const auto along = rename("lib/port.rb", port, "ruby", "pace");
    ASSERT_EQ(along.error(), 0) << along.message();
    EXPECT_EQ(changed(along), std::set{uri("lib/port.rb")});
    EXPECT_EQ(edited(along, uri("lib/port.rb"), port), with(port, "pace", "Fresh"));
}

// `perform_later` runs `perform` and does not spell it: it is a reference, and no rename writes it.
TEST_F(LspFamilyRename, AnEnqueueStopsTheMethods) {
    const std::string job = "class Job\n  def perform\n  end\nend\n";
    spit(repo() / "lib/job.rb", job);
    spit(repo() / "lib/run.rb", "Job.perform_later\n");
    settle_index();
    const auto refused = rename("lib/job.rb", job, "ruby", "perform");
    EXPECT_NE(refused.error(), 0);
    const std::string why(refused.message());
    EXPECT_NE(why.find("1 place(s) name it in another spelling"), std::string::npos) << why;
    EXPECT_NE(why.find("lib/run.rb:1"), std::string::npos) << why;
    const auto refs =
        request("textDocument/references", R"({"textDocument":{"uri":")" + uri("lib/job.rb") +
                                               R"("},"position":)" + position(1, 7) +
                                               R"(,"context":{"includeDeclaration":false}})");
    ASSERT_EQ(refs.error(), 0) << refs.message();
    const auto locations = refs.result().elements();
    ASSERT_EQ(locations.size(), 1U);
    EXPECT_EQ(locations.front().require("uri").as_string(), uri("lib/run.rb"));
    const auto range = locations.front().require("range");
    EXPECT_EQ(range.require("start").require("character").as_uint32(), 4U);
    EXPECT_EQ(range.require("end").require("character").as_uint32(), 17U);
}

// The word of a `delegate` is the name of both methods: written for one, the other has none.
TEST_F(LspFamilyRename, ADelegateStopsBoth) {
    const std::string cart = "class Cart\n  def tally\n  end\nend\n";
    const std::string order = "class Order\n  def initialize\n    @cart = Cart.new\n  end\n"
                              "  delegate :tally, to: :@cart\nend\n";
    spit(repo() / "lib/cart.rb", cart);
    spit(repo() / "lib/order.rb", order);
    settle_index();
    for (const auto& [path, text] : {std::pair{"lib/cart.rb", cart}, {"lib/order.rb", order}}) {
        const auto refused = rename(path, text, "ruby", "tally");
        EXPECT_NE(refused.error(), 0) << path;
        EXPECT_NE(std::string(refused.message()).find("name another method by the same word"),
                  std::string::npos)
            << path << ": " << refused.message();
    }
}

// `Int` where its base says `T`: the override goes along, and neither's places are open for the
// other.
TEST_F(LspFamilyRename, ASwiftOverrideOfAGenericBasesMethodGoesAlong) {
    const std::string base = "class Base<T> { func put(_ x: T) {} }\n"
                             "class Own: Base<Int> { override func put(_ x: Int) {} }\n"
                             "func f(o: Own) { o.put(1) }\n";
    spit(repo() / "gate/Base.swift", base);
    settle_index();
    const auto reply = rename("gate/Base.swift", base, "swift", "put");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changed(reply), std::set{uri("gate/Base.swift")});
    EXPECT_EQ(edited(reply, uri("gate/Base.swift"), base),
              "class Base<T> { func Fresh(_ x: T) {} }\n"
              "class Own: Base<Int> { override func Fresh(_ x: Int) {} }\n"
              "func f(o: Own) { o.Fresh(1) }\n");
}

// A base that only may declare the method stops the MCP tool, which can be told to go on.
TEST_F(LspFamilyRename, ABaseThatIsNotIndexedStopsWhatSaysItOverrides) {
    const auto said = rename("gate/Heard.java", heard_, "java", "told");
    EXPECT_NE(said.error(), 0);
    EXPECT_NE(std::string(said.message())
                  .find("Heard.told (gate/Heard.java:6) overrides a method of `Source` that is not "
                        "indexed; nothing was changed"),
              std::string::npos)
        << said.message();
    EXPECT_EQ(rename("gate/Heard.java", heard_, "java", "spare").error(), 0);
}

} // namespace
} // namespace ulsp::test
