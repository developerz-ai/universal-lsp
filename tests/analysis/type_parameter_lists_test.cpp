// The extraction query brings the type parameter lists (parse/extraction_query.cpp).
// They must be the ones a plain walk over the whole tree finds, with the same
// names and scopes: in every language's samples, and in broken and oddly spaced
// text, where error recovery decides what is a list.
#include "../../analysis/src/extract/type_parameters.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory_resource>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Text = std::string_view;
using Declared = std::vector<std::tuple<std::uint32_t, std::uint32_t, std::string>>;

Declared sorted(Declared all) {
    std::ranges::sort(all);
    return all;
}

/// What the extraction query and declared_type_parameters() find.
Declared queried(const parse::Language& language, TSNode root, Text source) {
    const auto queries = language.queries();
    std::vector<TSNode> lists;
    parse::RunOptions options;
    options.match_limit = 1U << 20U;
    (void)parse::run_query(queries.extraction(), root, source, options, [&](const parse::Match& m) {
        if (m.pattern != queries.root_sentinel() && queries.type_parameters(m.pattern)) {
            lists.push_back(m.captures.front().node);
        }
    });
    parse::ParentCache parents; // as during an extraction
    Declared out;
    for (const auto& p : extract::detail::declared_type_parameters(
             lists, language.id(), source, std::pmr::get_default_resource())) {
        out.emplace_back(p.scope.begin, p.scope.end, p.name);
    }
    return sorted(std::move(out));
}

/// Every list by its type alone, node by node: slow, and nothing to get wrong.
void walk(TSNode node, TSNode parent, Text language, Text source, Declared& out) {
    const Text type = ts_node_type(node);
    const auto add = [&](TSNode name, TSNode scope) {
        out.emplace_back(ts_node_start_byte(scope), ts_node_end_byte(scope),
                         parse::node_text(name, source));
    };
    const auto identifier = [](TSNode n) {
        const Text kind = ts_node_type(n);
        return kind == "identifier" || kind == "type_identifier";
    };
    const auto first = [](TSNode n) { // a comment is none: `(/* receiver */ b B[T])`
        for (std::uint32_t i = 0; i < ts_node_named_child_count(n); ++i) {
            if (Text(ts_node_type(ts_node_named_child(n, i))) != "comment") {
                return ts_node_named_child(n, i);
            }
        }
        return TSNode{};
    };
    if (language == "go" && type == "method_declaration") {
        auto base = first(ts_node_child_by_field_name(node, "receiver", 8));
        base = ts_node_is_null(base) ? base : ts_node_child_by_field_name(base, "type", 4);
        while (!ts_node_is_null(base) && (Text(ts_node_type(base)) == "pointer_type" ||
                                          Text(ts_node_type(base)) == "parenthesized_type")) {
            base = first(base);
        }
        if (!ts_node_is_null(base) && Text(ts_node_type(base)) == "generic_type") {
            const auto arguments = ts_node_child_by_field_name(base, "type_arguments", 14);
            for (std::uint32_t i = 0; i < ts_node_named_child_count(arguments); ++i) {
                auto name = ts_node_named_child(arguments, i);
                name = Text(ts_node_type(name)) == "type_elem" ? first(name) : name;
                if (Text(ts_node_type(name)) == "type_identifier") {
                    add(name, node);
                }
            }
        }
    }
    const bool python = language == "python";
    const bool list =
        ts_node_is_named(node) &&
        (type == (python ? "type_parameter" : "type_parameters") || type == "type_parameter_list");
    // `type Box[T] = ...`: the alias's left declares over the alias.
    auto scope = parent;
    if (!ts_node_is_null(scope) && Text(ts_node_type(scope)) == "generic_type") {
        auto left = scope;
        auto statement = ts_node_parent(left);
        if (!ts_node_is_null(statement) && Text(ts_node_type(statement)) == "type") {
            left = statement;
            statement = ts_node_parent(statement);
        }
        const bool alias = !ts_node_is_null(statement) &&
                           Text(ts_node_type(statement)) == "type_alias_statement" &&
                           ts_node_eq(ts_node_child_by_field_name(statement, "left", 4), left);
        scope = alias ? statement : TSNode{};
    }
    if (list && !ts_node_is_null(scope)) {
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            const auto item = ts_node_named_child(node, i);
            const Text kind = ts_node_type(item);
            if (!kind.starts_with(python ? "type" : "type_parameter") &&
                kind != "const_parameter") { // Rust's `const N: usize`
                continue;
            }
            std::vector<TSNode> names;
            for (std::uint32_t k = 0; k < ts_node_named_child_count(item); ++k) {
                const auto* field = ts_node_field_name_for_named_child(item, k);
                if (field != nullptr && Text(field) == "name" &&
                    identifier(ts_node_named_child(item, k))) {
                    names.push_back(ts_node_named_child(item, k));
                }
            }
            for (std::uint32_t k = 0; k < ts_node_named_child_count(item) && names.empty(); ++k) {
                if (identifier(ts_node_named_child(item, k))) {
                    names.push_back(ts_node_named_child(item, k));
                }
            }
            if (names.empty() && identifier(item)) {
                names.push_back(item);
            }
            for (const auto name : names) {
                add(name, scope);
            }
        }
        // A list inside this one (in a bound) declares its own, over what it is in.
    }
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        walk(ts_node_child(node, i), node, language, source, out);
    }
}

/// Compares the two on `text`; how many type parameters it declares.
std::size_t same(const parse::Language& language, const std::string& text) {
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const auto root = ts_tree_root_node(tree.get());
    Declared walked;
    walk(root, TSNode{}, language.id(), text, walked);
    walked = sorted(std::move(walked));
    EXPECT_EQ(queried(language, root, text), walked) << language.id() << " in:\n" << text;
    return walked.size();
}

/// `text` with a byte or a few put in or taken out, as an edit leaves it.
std::string broken(std::string text, std::uint32_t seed) {
    std::mt19937 rng(seed);
    constexpr Text kBytes = "<>[](){}, \n";
    for (int i = 0; i < 6 && !text.empty(); ++i) {
        const auto at = rng() % text.size();
        if ((rng() & 1U) != 0) {
            text.insert(at, 1, kBytes[rng() % kBytes.size()]);
        } else {
            text.erase(at, 1 + (rng() % 8));
        }
    }
    return text;
}

/// Declarations in every form, with blanks, breaks and comments in odd places.
const std::map<std::string, std::vector<std::string>>& odd() {
    static const std::map<std::string, std::vector<std::string>> all{
        {"python",
         {"def f [T](x: T): ...\n", "def f\\\n  [ T ,\n U: int,*Ts, **P](x): ...\n",
          "class  Box [\n  T # the item\n](Base): ...\n", "type  A [T] = list[T]\n",
          "async def f[T](x: list[T]) -> dict[str, T]: ...\n", "class \u00e9t\u00e9[T]: ...\n",
          "x = f[T]\ny: list[T] = []\n", "def f[T](x):\n  def g[U](y: list[U]): ...\n"}},
        {"java",
         {"class A <\n T , @Ok U extends B<C> > {}", "class A { < T > void f() {} <T> A() {} }",
          "interface I/*a*/<T>{}", "record R<T>(T x) {}",
          "class A { List<T> x; boolean b = a<c; }"}},
        {"typescript",
         {"class A\n<T extends B<C>, U = T> {}", "const f = <T,>(x: T) => x;",
          "class A<T extends <U>(x: U) => void, V> {}",
          "type M<T> = { [K in keyof T]: <U>(x: U) => T };",
          "interface I { <T>(x: T): T; new <U>(): U }",
          "let a: new <T>() => T; foo<T>(x); a < b > c;"}},
        {"tsx",
         {"const f = <T,>(x: T) => <A<T> b={1}/>;", "function f <T> (x: T) { return <T/>; }"}},
        {"rust",
         {"fn f <'a, T : X<U>, const N: usize> () {}", "impl\n<T> A<T> { type B<U> = U; }",
          "struct S<T>(T); enum E<T> { A(T) } trait R<T> {} type Y<T> = T; union U<T> { a: T }",
          "fn f() where for<'a> T: X<'a> {} "}},
        {"go",
         {"package a\nfunc F[\n K comparable, V, W any,\n](x K) {}\n",
          "package a\ntype B [T any] struct{}\ntype C[T any] = B[T]\nvar x [N]int\n",
          "package a\nfunc (b * B[ K , _ ]) M() {}\nfunc (B[T]) N() {}\nfunc (b (*B[T])) O() "
          "{}\n",
          "package a\nfunc (/* r */ b * /* p */ ( /* q */ B[K])) P() {}\n"}},
        {"csharp",
         {"class A < in T , [X] U > where T : B<U> { void F < V > () {} }",
          "delegate T D<T>(T x); interface I<out T> {} record R<T>(T X); struct S<T> {}",
          "class A { int x = a < b ? 1 : 2; List<T> y; void M() { void L<T>() {} } }"}},
        {"kotlin",
         {"class A <\n in T : B<C> , out U > ", "fun < reified T > f(x: T) {}",
          "interface I<T>\ntypealias Y<T> = List<T>\nval <T> T.x: Int get() = 1\n"}},
        {"swift",
         {"class A < T : B , U > {}", "func f\n<T>(x: T) where T: B {}",
          "struct S<each T> {}\nenum E<T> { case a(T) }\ntypealias Y<T> = [T]\n"}},
        {"scala",
         {"class A [ +T <: B , F[_] ] ", "def f[ T : X , G[_[_]] ](x: T) = x",
          "trait I[T]\ntype Y[T] = List[T]\nval x: List[T] = a[T]\n"}},
    };
    return all;
}

TEST(TypeParameterLists, OddlyWrittenListsAreThoseOfAPlainWalk) {
    for (const auto& [id, texts] : odd()) {
        SCOPED_TRACE(id);
        const auto& language = test::language(id);
        std::size_t found = 0;
        for (const auto& text : texts) {
            found += same(language, text);
            for (std::uint32_t seed = 1; seed <= 60; ++seed) {
                same(language, broken(text, seed));
            }
        }
        if (id != "scala") { // its lists hold bare names, which are not read
            EXPECT_GT(found, 0U) << "the samples must declare some";
        }
    }
}

TEST(TypeParameterLists, EveryLanguagesSamplesHaveThoseOfAPlainWalk) {
    namespace fs = std::filesystem;
    std::map<std::string, std::size_t> found;
    for (const Text dir : {ULSP_ANALYSIS_FIXTURES, ULSP_PLUGIN_SAMPLES}) {
        for (const auto& file : fs::recursive_directory_iterator(dir)) {
            const auto folder = fs::relative(file.path(), dir).begin()->string();
            const auto* language = parse::LanguageRegistry::builtin().find(folder);
            const auto extension = file.path().extension();
            if (!file.is_regular_file() || language == nullptr || extension == ".golden" ||
                extension == ".txt" || extension == ".edges") {
                continue;
            }
            SCOPED_TRACE(file.path().string());
            const auto text = test::read_file(file.path().string());
            found[folder] += same(*language, text);
            for (std::uint32_t seed = 1; seed <= 8; ++seed) {
                same(*language, broken(text, seed));
            }
        }
    }
    for (const auto* id : {"java", "typescript", "rust", "go", "csharp", "kotlin", "swift"}) {
        EXPECT_GT(found[id], 0U) << id;
    }
}

/// A plugin's query may end in a comment without a newline.
TEST(TypeParameterLists, AQueryEndingInACommentTakesNothingWithIt) {
    auto spec = test::language("python").spec();
    spec.rules.tags_query = "(identifier) @name";
    spec.rules.facts_query = "(call) @reference.call ; calls";
    const parse::Language language(std::move(spec));
    ASSERT_EQ(language.queries().rooted(), nullptr);
    EXPECT_EQ(same(language, "def f[T, U](x: T): ...\n"), 2U);
}

} // namespace
