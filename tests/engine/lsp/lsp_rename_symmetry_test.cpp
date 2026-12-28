// A rename writes one set of places, and asked from any of these it writes the same set: what it
// leaves out from one of them breaks the code. A place may refuse. Asked over LSP of every
// definition of a language's fixtures, so that a new kind of definition is asked too.
#include "lsp_navigation_fixture.hpp"

#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// What Python and Ruby know of an attribute: assigned, declared, in a class and its base.
const std::map<std::string, std::string>& attributes() {
    static const std::map<std::string, std::string> kFiles{
        {"shared/base.py",
         "class Request:\n    kind: str\n\n    def __init__(self):\n"
         "        self.meta = {}\n        self.__own = 1\n\n"
         "    def host(self):\n        return self.meta, self.kind, self.__own\n"},
        {"shared/wsgi.py",
         "from shared.base import Request\n\n\nclass Wsgi(Request):\n"
         "    def __init__(self, environ):\n        self.meta = environ\n"
         "        self.kind = \"wsgi\"\n        self.__own = 2\n        self.late = None\n\n"
         "    def again(self):\n        self.meta = None\n        self.late = 1\n\n"
         "    def path(self):\n        return self.meta, self.kind, self.__own, self.late\n\n\n"
         "class Plain(Wsgi):\n    pass\n\n\nclass Last(Plain):\n    def go(self):\n"
         "        self.meta = self.late\n        self.late = 3\n"},
        {"shared/fields.py",
         "from dataclasses import dataclass\n\n\n@dataclass\nclass Item:\n    price: int\n"
         "    room = 1\n\n\n@dataclass\nclass Sold(Item):\n    price: int = 2\n    room = 2\n\n"
         "    def total(self):\n        return self.price + self.room\n\n\n"
         "def make():\n    return Item(price=1).price + Sold(price=3).price\n"},
        {"shared/gauge.py",
         "class Gauge:\n    def __init__(self):\n        self._level = 0\n\n    @property\n"
         "    def depth(self):\n        return self._level\n\n    @depth.setter\n"
         "    def depth(self, value):\n        self._level = value\n"},
        {"shared/several.py",
         "class Left:\n    def __init__(self):\n        self.width = 1\n\n\n"
         "class Right:\n    def __init__(self):\n        self.width = 2\n\n\n"
         "class Both(Left, Right):\n    def go(self):\n        self.width = 3\n"
         "        return self.width\n"},
        {"shared/app.rb",
         "class Base\n  def initialize\n    @app = 1\n  end\n\n  def host\n    @app\n  end\nend\n\n"
         "class Sub < Base\n  def go\n    @app = 2\n  end\nend\n"}};
    return kFiles;
}

struct Fixtures {
    std::string language;
    std::string extension;
    std::vector<std::string> directories;
    /// The definitions that do not keep to it, by name and line. Each is a bug.
    std::set<std::string> known;
};

void PrintTo(const Fixtures& f, std::ostream* out) {
    *out << f.language;
}

class LspRenameSymmetry : public LspNavigation, public testing::WithParamInterface<Fixtures> {
protected:
    void SetUp() override {
        const auto& p = GetParam();
        for (const auto& directory : p.directories) {
            const fs::path from(directory);
            for (const auto& entry : fs::recursive_directory_iterator(from)) {
                if (entry.path().extension() == p.extension) {
                    add(fs::relative(entry.path(), from).generic_string(), slurp(entry.path()));
                }
            }
        }
        for (const auto& [path, text] : attributes()) {
            if (path.ends_with(p.extension)) {
                add(path, text);
            }
        }
        LspNavigation::SetUp();
        for (const auto& path : files_) {
            open(uri(path), slurp(repo() / path), p.language);
        }
    }

    void add(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        files_.insert(path);
    }

    /// Where the definitions of `file` have their names.
    void names_of(const std::string& file, const rpc::JsonValue& symbols, std::set<Loc>& out) {
        for (const auto& symbol : symbols.elements()) {
            const auto start = symbol.require("selectionRange").require("start");
            out.emplace(file, start.require("line").as_uint32(),
                        start.require("character").as_uint32());
            if (const auto children = symbol.field("children"); children.present()) {
                names_of(file, children, out);
            }
        }
    }

    /// What a rename from there writes; nullopt where it refuses.
    const std::optional<std::set<Loc>>& written(const Loc& from) {
        const auto [at, fresh] = written_.try_emplace(from);
        if (!fresh) {
            return at->second;
        }
        const auto& [file, line, character] = from;
        const auto reply = request("textDocument/rename",
                                   R"({"textDocument":{"uri":")" + uri(file) + R"("},"position":)" +
                                       position(line, character) + R"(,"newName":"Fresh"})");
        if (reply.error() != 0) {
            return at->second;
        }
        std::set<Loc> places;
        for (const auto& path : files_) {
            const auto edits = reply.result().require("changes").field(uri(path));
            if (!edits.present()) {
                continue;
            }
            for (const auto& edit : edits.elements()) {
                const auto start = edit.require("range").require("start");
                places.emplace(path, start.require("line").as_uint32(),
                               start.require("character").as_uint32());
            }
        }
        at->second = std::move(places);
        return at->second;
    }

    std::set<std::string> files_;
    std::map<Loc, std::optional<std::set<Loc>>> written_;
};

std::string told(const std::set<Loc>& places) {
    std::string out;
    for (const auto& [file, line, character] : places) {
        out += " " + file + ":" + std::to_string(line + 1) + ":" + std::to_string(character);
    }
    return out;
}

TEST_P(LspRenameSymmetry, EachPlaceThatARenameWritesWritesTheSame) {
    std::set<Loc> definitions;
    for (const auto& path : files_) {
        names_of(path,
                 request("textDocument/documentSymbol",
                         R"({"textDocument":{"uri":")" + uri(path) + R"("}})")
                     .result(),
                 definitions);
    }
    std::set<std::string> wrong;
    std::string why;
    std::size_t renamed = 0;
    for (const Loc& definition : definitions) {
        const auto places = written(definition);
        renamed += places ? 1U : 0U;
        for (const Loc& place : places.value_or(std::set<Loc>{})) {
            if (const auto& from = written(place); from && *from != *places) {
                wrong.insert(std::get<0>(definition) + ":" +
                             std::to_string(std::get<1>(definition) + 1));
                why += told({definition}) + " writes" + told(*places) + "\n  but" + told({place}) +
                       " writes" + told(*from) + "\n";
            }
        }
    }
    EXPECT_GT(renamed, definitions.size() / 2) << "it asks little: most are refused";
    EXPECT_EQ(wrong, GetParam().known) << why;
}

class LspInstanceVariable : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "one/till.rb", "class Till\n  attr_reader :sum\n\n  def initialize\n"
                                     "    @sum = 1\n  end\nend\n");
        LspNavigation::SetUp();
    }
};

// `fresh` in its place was a local variable, and `@fresh` no identifier. An editor asks first
// whether there is something to rename, and offers it where nothing refuses.
TEST_F(LspInstanceVariable, IsNotRenamed) {
    const auto till = uri("one/till.rb");
    open(till, slurp(repo() / "one/till.rb"), "ruby");
    for (const std::string name : {"fresh", "@fresh"}) {
        const auto reply = request("textDocument/rename", R"({"textDocument":{"uri":")" + till +
                                                              R"("},"position":)" + position(4, 5) +
                                                              R"(,"newName":")" + name + R"("})");
        EXPECT_NE(reply.error(), 0) << dump(reply);
        EXPECT_NE(reply.message().find("attr_reader"), std::string::npos) << reply.message();
    }
    const auto prepared = request("textDocument/prepareRename", at(till, 4, 5));
    EXPECT_NE(prepared.error(), 0) << dump(prepared);
    EXPECT_NE(prepared.message().find("attr_reader"), std::string::npos) << prepared.message();
}

INSTANTIATE_TEST_SUITE_P(
    Languages, LspRenameSymmetry,
    testing::Values(
        // A property with a setter: from the setter `@depth.setter` is left as it is, in 1.4.0 too.
        Fixtures{"python",
                 ".py",
                 {ULSP_PLUGIN_SAMPLES "/python", ULSP_ANALYSIS_FIXTURES "/python/resolve"},
                 {"shared/gauge.py:10", "shared/gauge.py:6"}},
        Fixtures{"ruby",
                 ".rb",
                 {ULSP_PLUGIN_SAMPLES "/ruby", ULSP_ANALYSIS_FIXTURES "/ruby/resolve"},
                 {}}),
    [](const auto& test) { return test.param.language; });

} // namespace
} // namespace ulsp::test
