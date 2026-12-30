// A place that is proven to mean one definition is asked about by the few symbols that have to do
// with it (engine/src/index/asked_name.hpp). To each of the others the rules say what the scan
// takes for granted, that it means something else: here they are asked, about every place of every
// name, in a repository made of the ways definitions of one name hang together and in one of the
// samples of every language.
#include "index/asked_name.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::index::Row;
using indexer::NameVerdict;

class AskedName : public NameUses {
protected:
    struct Checked {
        std::size_t places = 0;  // that are proven, and some symbol is not asked about
        std::size_t skipped = 0; // symbols, over all of them
        std::size_t asked = 0;
    };

    /// The symbols of one name, as a scan for all of them has them.
    struct Name {
        std::deque<indexer::NameSubject> subjects;
        std::optional<indexer::AskedName> asked;
    };

    Checked check_every_place() const {
        const auto& t = snap_->symbols();
        const indexer::NameScan scan{.root = repo()};
        indexer::NamesakeLists lists;
        indexer::SymbolParts parts(*snap_, scan);
        std::map<std::pair<std::string_view, std::string>, Name> names;
        for (Row row = 0; row < t.size(); ++row) {
            if (t.live(row)) {
                names[{indexer::speech(t.language(row)), std::string(t.name(row))}]
                    .subjects.emplace_back(*snap_, snap_->row_node(row), lists, parts);
            }
        }
        for (auto& [key, name] : names) {
            name.asked.emplace(*snap_, key.second);
            for (std::size_t i = 0; i < name.subjects.size(); ++i) {
                name.asked->add(i, name.subjects[i]);
            }
        }
        Checked checked;
        for (std::uint32_t file = 0; file < snap_->files().size(); ++file) {
            const auto& record = *snap_->files()[file];
            if (record.is_config() || !record.extracted->failure.empty()) {
                continue;
            }
            const auto group = indexer::speech(record.language());
            const indexer::FileText text(scan, record.path);
            indexer::WorkspaceWords words(*snap_, repo(), group);
            indexer::FileNames in_file(*snap_, file, text.view(), words, {});
            for (auto& [key, name] : names) {
                if (key.first == group && name.subjects.size() > 1) {
                    check(name, in_file, text.view(), record.path, checked);
                }
            }
        }
        return checked;
    }

private:
    static void check(Name& name, indexer::FileNames& in_file, std::string_view text,
                      const std::string& path, Checked& checked) {
        const auto word = name.asked->text();
        for (auto at = text.find(word); at != std::string_view::npos;
             at = text.find(word, at + 1)) {
            if (!indexer::whole_word(text, at, at + word.size())) {
                continue;
            }
            const auto begin = static_cast<std::uint32_t>(at);
            const auto place = in_file.proven(*name.asked, begin);
            const auto concerned = place ? name.asked->concerned(*place) : std::nullopt;
            if (!concerned) {
                continue;
            }
            checked.asked += concerned->size();
            checked.skipped += name.subjects.size() - concerned->size();
            checked.places += concerned->size() < name.subjects.size() ? 1U : 0U;
            for (std::size_t i = 0; i < name.subjects.size(); ++i) {
                if (!std::ranges::binary_search(*concerned, i)) {
                    EXPECT_EQ(in_file.by_facts(name.subjects[i], begin), NameVerdict::explained)
                        << path << " at byte " << begin << ": " << name.subjects[i].qualified
                        << " was not asked";
                }
            }
        }
    }
};

TEST_F(AskedName, WhoIsNotAskedHasNothingToSay) {
    load({
        // A class opened twice, one that inherits, one that does not, and a setter.
        {"lib/till.rb", "class Till\n  def run\n    total\n  end\n  def total\n    1\n  end\n"
                        "  def total=(v)\n    @v = v\n  end\nend\n"},
        {"lib/till_more.rb", "class Till\n  def shut\n    run\n    self.total = 2\n  end\nend\n"},
        {"lib/night.rb", "class Night < Till\n  def run\n    super\n  end\nend\n"},
        {"lib/late.rb", "class Late < Night\n  def total\n    run\n  end\nend\n"},
        {"lib/bus.rb", "class Bus\n  def run\n    Till.new.run\n  end\n  def total\n    run\n"
                       "  end\nend\n"},
        // An interface, what implements it, and overloads.
        {"src/shop/Port.java", "package shop;\ninterface Port { void run(int n); }\n"},
        {"src/shop/Gate.java",
         "package shop;\nclass Gate implements Port {\n  Gate(int n) {}\n  Gate() { this(1); }\n"
         "  public void run(int n) { run(); }\n  void run() {}\n"
         "  static class Till { Till() {} void run() { new Gate().run(1); } }\n}\n"},
        {"src/shop/Till.java", "package shop;\nclass Till extends Gate {\n  Till() { super(2); }\n"
                               "  public void run(int n) { super.run(n); }\n}\n"},
        // A declaration and its definition, a constructor outside its type, cases of a template.
        {"cpp/gate.h", "struct Gate {\n  Gate(int n);\n  ~Gate();\n  int run();\n};\n"
                       "template <class T> struct Ref { Ref(); int run(); };\n"
                       "template <class T> struct Ref<T&> { Ref(); int run(); };\n"},
        {"cpp/gate.cpp", "#include \"gate.h\"\nGate::Gate(int n) {}\nGate::~Gate() {}\n"
                         "int Gate::run() { return Gate(1).run(); }\nint run() { return 1; }\n"
                         "int go() { return run(); }\n"},
        // What a pattern takes out of an object, and two scripts with a name of their own.
        {"web/a.js", "export function run() {}\nexport class Till { run() { run(); } }\n"},
        {"web/b.js", "import { run, Till } from './a';\nconst till = new Till();\n"
                     "export const go = () => { run(); till.run(); };\n"},
        {"web/c.js", "const all = require('./a');\nconst { run } = all;\nrun();\n"},
        // Objects of no type of their own, which may be given as any that has a `run`.
        {"ts/d.ts", "export interface Clock { run(n: number): number }\n"
                    "export class Watch { run(n: number) { return n; } }\n"
                    "export const make = (): Clock => ({ run: (n) => n });\n"
                    "export const till = { run(n: number) { return n; } };\n"},
        {"src/shop/Use.java", "package shop;\nclass Use {\n  Object make() {\n"
                              "    return new Other() { public void run(int n) {} };\n  }\n}\n"},
        // Swift's overloads, one of them inherited: an edge goes to the nearest, whatever is given.
        {"swift/Till.swift",
         "class Till {\n  func run(with s: String) {}\n}\nclass Big: Till {\n"
         "  func run(by n: Int) {}\n  func go() { self.run(with: \"x\") }\n}\n"
         "class Bus {\n  func run() {}\n}\nfunc shut(b: Big) { b.run(with: \"k\") }\n"},
        // A field, a method and a function, by an interface nothing names.
        {"go/till.go", "package till\n\ntype Till struct{ total int }\n\n"
                       "func (t Till) run() int { return t.total }\n\nfunc run() int {\n"
                       "\tt := Till{}\n\treturn t.run()\n}\n"},
        {"py/till.py",
         "class Till:\n    def run(self, total):\n        return self.total(run=1)\n\n"
         "    def total(self):\n        return self.run(2)\n\n\n"
         "class Bus(Till):\n    def run(self, total):\n        return total\n\n\n"
         "def run(run):\n    return run\n"},
    });
    const auto checked = check_every_place();
    EXPECT_GT(checked.places, 30U);
    EXPECT_GT(checked.asked, checked.places) << "each such place is at least somebody's own";
}

TEST_F(AskedName, NorInTheSamplesOfAnyLanguage) {
    fs::remove_all(repo());
    for (const auto& entry : fs::recursive_directory_iterator(ULSP_PLUGIN_SAMPLES)) {
        const auto file = entry.path();
        if (entry.is_regular_file() && file.extension() != ".golden" &&
            file.filename() != "CMakeLists.txt") {
            spit(repo() / file.lexically_relative(ULSP_PLUGIN_SAMPLES), slurp(file));
        }
    }
    index_ = open();
    snap_ = index_->settle().snapshot;
    ASSERT_GT(snap_->files().size(), 50U);
    const auto checked = check_every_place();
    EXPECT_GT(checked.places, 800U);
    EXPECT_GT(checked.skipped, checked.places);
}

} // namespace
} // namespace ulsp::test
