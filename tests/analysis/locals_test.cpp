// What a name means by its language's locals query (parse::LocalsIndex), through
// the captures docs/plugins/authoring.md lists under "`locals` captures".
#include "analysis/parse/local_names.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/error.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

struct Meaning {
    /// LocalsIndex::inner_definition, what extraction asks.
    bool inner = false;
    /// LocalsIndex::definition_site, what navigation asks.
    bool site = false;

    friend bool operator==(const Meaning&, const Meaning&) = default;
};

constexpr Meaning kMarked{.inner = true, .site = true};
constexpr Meaning kAnother{};

/// Whether the name after `@` in `text` means the local after `$`. Neither mark is in the source.
Meaning meaning(std::string_view language, std::string text) {
    const auto take = [&text](char mark) {
        const auto at = text.find(mark);
        EXPECT_NE(at, std::string::npos) << text;
        text.erase(at, 1);
        return static_cast<std::uint32_t>(at);
    };
    auto use = take('@');
    const auto local = take('$');
    use -= local < use ? 1 : 0;
    const auto& spec = test::language(language);
    const auto tree = parse::parse({.language = spec.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    EXPECT_FALSE(ts_node_has_error(root)) << text;
    parse::RunResult run;
    const auto queries = spec.queries();
    const auto index = parse::LocalsIndex::build(*queries.scope_query(), root, text, {}, run);
    const TSNode node = ts_node_descendant_for_byte_range(root, use, use + 1);
    const auto* inner = index.inner_definition(node, text);
    const auto site = index.definition_site(node, text);
    return {.inner = inner != nullptr && inner->position == local,
            .site = site && site->position == local};
}

TEST(LuaLocals, AnInitializerMeansTheOuterName) {
    EXPECT_EQ(meaning("lua", "local $x = 1\ndo local x = @x end\n").site, true);
    EXPECT_EQ(meaning("lua", "function f() local $x = 1; do local x = @x end end\n"), kMarked);
    EXPECT_EQ(meaning("lua", "function f() local x = 1; do local $x = 2; y(@x) end end\n"),
              kMarked);
}

TEST(LuaLocals, TheLastDeclarationWins) {
    EXPECT_EQ(meaning("lua", "local x = 1; local $x = 2; print(@x)\n").site, true);
    EXPECT_EQ(meaning("lua", "local x = 1; local $x; print(@x)\n").site, true);
    EXPECT_EQ(meaning("lua", "local $x = 1; print(@x); local x = 2\n").site, true);
    EXPECT_EQ(meaning("lua", "print(@x); local $x = 1\n").site, false);
    EXPECT_TRUE(
        meaning("lua", "function f() local x = 1; local $x = 2; y(@x); local x = 3 end\n").inner);
}

std::string java(const std::string& body) {
    return "class A { void use(Object o) { " + body + " } }\n";
}

TEST(JavaLocals, AResourceEndsWithTheTrysBody) {
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { @r.read(); }")), kMarked);
    EXPECT_EQ(meaning("java", java("try (R $r = open(); S s = of(@r)) { }")), kMarked);
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { } finally { @r.close(); }")), kAnother);
    EXPECT_EQ(meaning("java", java("try (R $r = open()) { } catch (E e) { @r.close(); }")),
              kAnother);
}

TEST(JavaLocals, APatternIsSeenWhereItMatched) {
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { use(@x); }")), kMarked);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x && @x.isEmpty()) { }")), kMarked);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { } else { use(@x); }")), kAnother);
    EXPECT_EQ(meaning("java", java("if (o instanceof String $x) { } use(@x);")), kAnother);
    EXPECT_EQ(meaning("java", java("if (!(o instanceof String $x)) { return; } use(@x);")),
              kMarked);
    EXPECT_EQ(meaning("java", java("if (!(o instanceof String $x)) { } else { use(@x); }")),
              kMarked);
    EXPECT_EQ(meaning("java", java("use(o instanceof String $x ? @x : y);")), kMarked);
    EXPECT_EQ(meaning("java", java("use(o instanceof String $x ? y : @x);")), kAnother);
}

TEST(KotlinLocals, APlainConstructorParameterIsForInitializers) {
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val twice = @n * 2 }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { init { use(@n) } }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) : Base(@n)\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val f = { @n } }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val o = object : I { fun f() = @n } }\n"),
              kMarked);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { fun read() = @n }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { val m: Int get() = @n }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) {\n  val m: Int\n    get() { return @n }\n}\n"),
              kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { class D { val m = @n } }\n"), kAnother);
    EXPECT_EQ(meaning("kotlin", "class C($n: Int) { companion object { val m = @n } }\n"),
              kAnother);
    EXPECT_EQ(meaning("kotlin", "enum class E($n: Int) { A(1) { override fun f() = @n }; }\n"),
              kAnother);
}

TEST(KotlinLocals, APropertyParameterIsAMember) {
    EXPECT_EQ(meaning("kotlin", "class C(val $n: Int) { fun read() = @n }\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "class C(private var $n: Int) { fun read() = @n }\n"), kMarked);
}

TEST(KotlinLocals, AFunctionInAFunctionIsTheOuterOnes) {
    EXPECT_EQ(meaning("kotlin", "fun f() {\n  fun $g() = 1\n  @g()\n}\n"), kMarked);
    EXPECT_EQ(meaning("kotlin", "fun f() {\n  fun $g() = 1\n}\nfun h() { @g() }\n"), kAnother);
}

TEST(PythonLocals, AFunctionHasWhatItBindsThroughout) {
    EXPECT_EQ(meaning("python", "def f():\n    use(@x)\n    $x = 1\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f():\n    if a:\n        $x = 1\n    use(@x)\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f():\n    ($x, y) = p\n    use(@x)\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f():\n    def $g(): pass\n    @g()\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f():\n    $x = 1\ndef g(): use(@x)\n"), kAnother);
    EXPECT_EQ(meaning("python", "def f():\n    $x = 1\n    def g(): use(@x)\n"), kMarked);
}

TEST(PythonLocals, AComprehensionHasItsVariable) {
    EXPECT_EQ(meaning("python", "def f(): return [@x for $x in xs]\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f(): return {k: @v for k, $v in xs}\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f(): return [x for $x in xs] + @x\n"), kAnother);
    EXPECT_EQ(meaning("python", "def f(): return map(lambda $x: @x, xs)\n"), kMarked);
}

TEST(PythonLocals, AClassBodysNamesAreNotItsMethods) {
    EXPECT_EQ(meaning("python", "def f():\n  class C:\n    $n = 1\n    m = @n\n"), kMarked);
    EXPECT_EQ(meaning("python", "def f():\n  class C:\n    $n = 1\n    def g(self): use(@n)\n"),
              kAnother);
    EXPECT_EQ(meaning("python", "def f():\n  $n = 1\n  class C:\n    def g(self): use(@n)\n"),
              kMarked);
}

TEST(PythonLocals, GlobalAndNonlocalNameAnOuterOnes) {
    EXPECT_EQ(meaning("python", "def f():\n    global x\n    $x = 1\n    use(@x)\n"), kAnother);
    EXPECT_EQ(meaning("python", "def f():\n    $x = 1\n    def g():\n        nonlocal x\n"
                                "        x = 2\n        use(@x)\n"),
              kMarked);
}

class ScriptLocals : public testing::TestWithParam<std::string> {
protected:
    static Meaning in(const std::string& text) { return meaning(GetParam(), text); }
};

TEST_P(ScriptLocals, AVarBelongsToItsFunction) {
    EXPECT_EQ(in("function f() { if (a) { var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) var $x = 1; g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { do var $x = 1; while (a); g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { var { $x } = b; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (var $x of b) { } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (var $x = 0; ; ) { } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { g(@x); { var $x = 1; } }\n"), kMarked) << "hoisted";
    EXPECT_EQ(in("const f = () => { { var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { h(() => { var $x = 1; }); g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { { var h = ($x) => 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f(a = @x) { var $x = 1; }\n"), kAnother);
}

TEST_P(ScriptLocals, ALetBelongsToItsBlock) {
    EXPECT_EQ(in("function f() { switch (a) { case 0: let $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { switch (a) { case 0: let $x = 1; default: g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { switch (a) { case 0: var $x = 1; } g(@x); }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { let $x = 1; g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { if (a) { let $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { if (a) { const $x = 1; } g(@x); }\n"), kAnother);
    EXPECT_EQ(in("function f() { for (const $x of b) { } g(@x); }\n"), kAnother);
}

TEST_P(ScriptLocals, ALoopTargetWithoutAKeywordIsTheOuterVariable) {
    EXPECT_EQ(in("function f() { let $x; for (x of b) { g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (const $x of b) { g(@x); } }\n"), kMarked);
    EXPECT_EQ(in("function f() { for (let $x in b) { g(@x); } }\n"), kMarked);
}

INSTANTIATE_TEST_SUITE_P(Languages, ScriptLocals,
                         testing::Values("javascript", "typescript", "tsx"),
                         [](const auto& param) { return param.param; });

TEST(PythonLocals, GlobalMeansTheModulesNameAndNoFunctionsBetween) {
    EXPECT_EQ(meaning("python", "LIMIT = 1\ndef run():\n    $LIMIT = 2\n    def inner():\n"
                                "        global LIMIT\n        return @LIMIT\n"),
              kAnother);
    // The module binds no `conn`: the resolver's to answer, never the function's local.
    EXPECT_EQ(meaning("python", "def run():\n    global conn\n    $conn = 1\n    use(@conn)\n"),
              kAnother);
}

// Of the file already: it was followed to itself until the stack was full, and the editor's
// session ended at the first question about any name. WordPress has it in many of its files.
TEST(FileLocals, AGlobalOutsideEveryFunctionIsTheFilesOwn) {
    const std::vector<std::pair<std::string_view, std::string>> programs{
        {"python", "global conn\nconn = 1\nuse(conn)\n"},
        {"python", "conn = 1\nif conn:\n    global conn\n    use(conn)\n"},
        {"php", "<?php\nglobal $conn;\nuse($conn);\n"},
        {"php", "<?php\n$conn = 1;\nglobal $conn;\nuse($conn);\n"},
    };
    for (const auto& [language, text] : programs) {
        SCOPED_TRACE(text);
        const auto& spec = test::language(language);
        const auto tree = parse::parse({.language = spec.ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {})
                              .value();
        parse::RunResult run;
        const auto query = spec.names_query();
        const auto names =
            parse::LocalNames::build(*query, ts_tree_root_node(tree.get()), text, {}, run);
        const auto* use = names.at(static_cast<std::uint32_t>(text.rfind("conn")));
        ASSERT_NE(use, nullptr);
        ASSERT_NE(use->variable, parse::LocalNames::kNoVariable);
        EXPECT_TRUE(names.variables()[use->variable].file_scope);
    }
}

TEST(PythonLocals, AnEditorFollowsAGlobalThatTheModuleDoesNotBind) {
    const std::string text = "def run():\n    global conn\n    conn = 1\n    use(conn)\n";
    const auto& python = test::language("python");
    const auto tree = parse::parse({.language = python.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::RunResult run;
    const auto query = python.names_query();
    const auto names =
        parse::LocalNames::build(*query, ts_tree_root_node(tree.get()), text, {}, run);
    const auto* use = names.at(static_cast<std::uint32_t>(text.rfind("conn")));
    ASSERT_NE(use, nullptr);
    ASSERT_NE(use->variable, parse::LocalNames::kNoVariable);
    const auto& conn = names.variables()[use->variable];
    EXPECT_EQ(conn.position, text.find("conn = 1"));
    EXPECT_TRUE(conn.file_scope) << "another function may name it: no rename of a local";
}

// Read as another capture, or as none, a misspelled one gives names wrong scopes, and
// nothing says so.
/// Whether the name after `@` in `text` is a definition of a local.
bool defined(std::string_view language, std::string text) {
    const auto at = text.find('@');
    text.erase(at, 1);
    const auto& spec = test::language(language);
    const auto tree = parse::parse({.language = spec.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::RunResult run;
    const auto queries = spec.queries();
    const auto index = parse::LocalsIndex::build(*queries.scope_query(),
                                                 ts_tree_root_node(tree.get()), text, {}, run);
    return std::ranges::any_of(index.definitions(),
                               [&](const auto& d) { return d.position == at; });
}

TEST(ScriptLocals, AnExportedNameIsANameOfItsOwnOnlyInAReExport) {
    for (const std::string_view language : {"javascript", "typescript", "tsx"}) {
        EXPECT_FALSE(defined(language, "export { @a, b as c };\n")) << language;
        EXPECT_FALSE(defined(language, "export { a, @b as c };\n")) << language;
        EXPECT_TRUE(defined(language, "export { @a, b as c } from './x';\n")) << language;
        EXPECT_TRUE(defined(language, "export { a, @b as c } from './x';\n")) << language;
        EXPECT_TRUE(defined(language, "export { a, b as @c };\n")) << language;
    }
}

/// What an editor's names of `text` are, asked at the one `@` in it.
template <class Ask>
auto asked(std::string_view language, std::string text, const Ask& ask) {
    const auto at = static_cast<std::uint32_t>(text.find('@'));
    text.erase(at, 1);
    const auto& spec = test::language(language);
    const auto tree = parse::parse({.language = spec.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::RunResult run;
    const auto query = spec.names_query();
    const auto names =
        parse::LocalNames::build(*query, ts_tree_root_node(tree.get()), text, {}, run);
    return ask(names, at, std::string_view(text));
}

/// `<value or type> . <name> . <name>` of the field at `@`; `-` when it is none.
std::string field(std::string_view language, const std::string& text) {
    return asked(language, text, [](const auto& names, std::uint32_t at, std::string_view source) {
        const auto path = names.fields().at(at);
        if (!path) {
            return std::string("-");
        }
        std::string out = path->from == parse::FieldPath::From::nothing ? "?"
                          : path->from == parse::FieldPath::From::type  ? ":"
                                                                        : "";
        out += source.substr(path->begin, path->end - path->begin);
        for (const auto name : path->names) {
            out += "." + std::string(name);
        }
        return out;
    });
}

TEST(PatternFields, AreReadFromWhatThePatternTakesApart) {
    for (const std::string_view language : {"javascript", "typescript", "tsx"}) {
        SCOPED_TRACE(language);
        EXPECT_EQ(field(language, "function f() { const { @a, b: c } = make() }"), "make().a");
        EXPECT_EQ(field(language, "function f() { const { a, @b: c } = x.y }"), "x.y.b");
        EXPECT_EQ(field(language, "function f() { const { a, b: @c } = x.y }"), "-");
        EXPECT_EQ(field(language, "function f() { const { @a = 1 } = this }"), "this.a");
        EXPECT_EQ(field(language, "function f() { const { a: { b: { @c } } } = x }"), "x.a.b.c");
        EXPECT_EQ(field(language, "function f() { const { a: [{ @b }] } = x }"), "?.b");
        EXPECT_EQ(field(language, "function f() { const { @a } = await x }"), "?.a");
        EXPECT_EQ(field(language, "function f() { ({ @a } = x) }"), "x.a");
        EXPECT_EQ(field(language, "function f() { return { @a } }"), "-");
    }
    EXPECT_EQ(field("typescript", "function f({ @a }: Props) {}"), ":Props.a");
    EXPECT_EQ(field("typescript", "const f = ({ a: { @b } }: Props) => b"), ":Props.a.b");
    EXPECT_EQ(field("typescript", "const { @a }: Props = make()"), ":Props.a");
    EXPECT_EQ(field("rust", "fn f(p: P) { let P { @x, y: z } = p; }"), "?.x");
}

TEST(ScriptLocals, ATagIsAMemberOfTheElementsAndHidesNothing) {
    const auto tag = [](const auto& names, std::uint32_t at, std::string_view) {
        const auto* member = names.member_at(at);
        const auto* use = names.at(at);
        return (member == nullptr ? ""
                                  : std::string(member->of) + "." + std::string(member->name)) +
               (use == nullptr ? "" : "/use");
    };
    for (const std::string_view language : {"javascript", "tsx"}) {
        SCOPED_TRACE(language);
        EXPECT_EQ(asked(language, "const f = () => <@p>x</p>;", tag), "IntrinsicElements.p");
        EXPECT_EQ(asked(language, "const f = () => <p>x</@p>;", tag), "IntrinsicElements.p");
        EXPECT_EQ(asked(language, "const f = () => <@hr />;", tag), "IntrinsicElements.hr");
        EXPECT_EQ(asked(language, "const f = () => <@Card />;", tag), "/use");
        const std::string attribute = "const f = (@option) => <option value={option} />;";
        EXPECT_EQ(asked(language, attribute,
                        [](const auto& names, std::uint32_t at, std::string_view source) {
                            const auto* use =
                                names.at(static_cast<std::uint32_t>(source.rfind("option")));
                            return use != nullptr && use->variable != names.kNoVariable &&
                                   names.variables()[use->variable].position == at;
                        }),
                  true);
    }
}

TEST(ScriptLocals, APatternThatAssignsDeclaresNothing) {
    for (const std::string_view language : {"javascript", "typescript", "tsx"}) {
        SCOPED_TRACE(language);
        for (const std::string text :
             {"let a; function f(o) { ({ @a } = o) }", "let a; function f(o) { ({ b: @a } = o) }",
              "let a; function f(o) { ({ @a = 1 } = o) }", "let a; function f(o) { [@a] = o }",
              "let a; function f(o) { [, ...@a] = o }"}) {
            EXPECT_FALSE(defined(language, text)) << text;
        }
        EXPECT_TRUE(defined(language, "function f(o) { const { @a } = o }"));
        EXPECT_TRUE(defined(language, "function f(o) { const [@a] = o }"));
    }
}

// tree-sitter compares each match it has not finished with all the others at every node:
// one for each name of a list is a cube. Past the limit it drops the oldest.
TEST(ScriptLocals, AListOfExportsLeavesNoMatchUnfinished) {
    std::string names;
    for (int i = 0; i < 300; ++i) {
        names += "a" + std::to_string(i) + ", ";
    }
    for (const std::string_view language : {"javascript", "typescript", "tsx"}) {
        for (const std::string_view end : {"};\n", "} from './x';\n"}) {
            const std::string text = "export { " + names + std::string(end);
            const auto& spec = test::language(language);
            const auto tree = parse::parse({.language = spec.ts_language(),
                                            .bytes = text,
                                            .old_tree = nullptr,
                                            .included_ranges = {}},
                                           {})
                                  .value();
            const auto queries = spec.queries();
            const parse::QueryCursorHandle cursor(ts_query_cursor_new());
            ts_query_cursor_set_match_limit(cursor.get(), 64);
            ts_query_cursor_exec(cursor.get(), queries.scope_query()->get(),
                                 ts_tree_root_node(tree.get()));
            TSQueryMatch match{};
            while (ts_query_cursor_next_match(cursor.get(), &match)) {
            }
            EXPECT_FALSE(ts_query_cursor_did_exceed_match_limit(cursor.get()))
                << language << " " << end;
        }
    }
}

TEST(LocalsQuery, ACaptureThatMeansNothingIsRefusedByName) {
    for (const std::string capture :
         {"local.definition.outsid", "local.definition.var", "local.scop", "local.scope.klass"}) {
        auto spec = test::language("lua").spec();
        const std::string text = "(chunk) @local.scope\n(identifier) @" + capture + "\n";
        spec.rules.locals_query = text;
        const parse::Language lua(spec);
        for (const auto& load : {std::function<void()>([&] { (void)lua.queries(); }),
                                 std::function<void()>([&] { (void)lua.names_query(); })}) {
            try {
                load();
                ADD_FAILURE() << capture << " was taken";
            } catch (const ulsp::core::ConfigError& error) {
                const std::string said = error.what();
                EXPECT_NE(said.find("`@" + capture + "`"), std::string::npos) << said;
                EXPECT_NE(said.find("lua"), std::string::npos) << said;
            }
        }
    }
}

// Extraction asks what a name means, never for every name: its query runs no pattern
// that only says where one is used. An editor's runs them all.
TEST(LocalNames, OnlyTheNamesQueryRunsThePatternsOfUses) {
    const std::string text = "package p\n\nfunc f(a int) int {\n\tb := a\n\treturn b\n}\n";
    const auto& go = test::language("go");
    const auto tree = parse::parse({.language = go.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const TSNode root = ts_tree_root_node(tree.get());
    const auto reads = [&](const parse::CompiledQuery& query) {
        std::size_t count = 0;
        (void)parse::run_query(query, root, text, {}, [&](const parse::Match& match) {
            for (const auto& capture : match.captures) {
                count += query.capture_name(capture.id) == "local.reference" ? 1U : 0U;
            }
        });
        return count;
    };
    const auto queries = go.queries();
    const auto names_query = go.names_query();
    EXPECT_EQ(reads(*queries.scope_query()), 0U);
    EXPECT_GT(reads(*names_query), 0U);

    parse::RunResult run;
    const auto names = parse::LocalNames::build(*names_query, root, text, {}, run);
    const auto* use = names.at(static_cast<std::uint32_t>(text.rfind('b')));
    ASSERT_NE(use, nullptr);
    ASSERT_NE(use->variable, parse::LocalNames::kNoVariable);
    EXPECT_EQ(names.variables()[use->variable].position, text.find("b :="));
}

TEST(LocalNames, WhatIsVisibleIsNearestFirstAndHidesTheRest) {
    const std::string text = "package p\n\nfunc f(a int) {\n\tb := a\n\t{\n\t\ta := b\n\t\t_ = a\n"
                             "\t}\n\tc := 1\n}\n";
    const auto& go = test::language("go");
    const auto tree = parse::parse({.language = go.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    parse::RunResult run;
    const auto names_query = go.names_query();
    const auto names =
        parse::LocalNames::build(*names_query, ts_tree_root_node(tree.get()), text, {}, run);
    std::vector<std::uint32_t> places;
    for (const auto variable : names.visible(static_cast<std::uint32_t>(text.find("_ = a")))) {
        places.push_back(names.variables()[variable].position);
    }
    EXPECT_EQ(places,
              (std::vector<std::uint32_t>{static_cast<std::uint32_t>(text.find("a := b")),
                                          static_cast<std::uint32_t>(text.find("b := a"))}));
}

} // namespace
