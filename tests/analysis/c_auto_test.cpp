// C23's `auto it = get();` is a declaration as any other to the parser (parse/c_auto.hpp).
#include "analysis/grammars.hpp"
#include "analysis/parse/c_auto.hpp"
#include "analysis/parse/interactive_tree.hpp"
#include "analysis/parse/parser_pool.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

parse::TreeHandle tree_of(const std::string& source) {
    return parse::parse({.language = find_grammar("c")->language,
                         .bytes = source,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

std::string in_a_function(const std::string& body) {
    return "struct main it;\nint run(int n) { " + body + " return it->port; }\n";
}

// What the value is decided what the grammar made of it: `get()` a function, `all[0]` an array and
// `(far_t *) p` a macro's argument, and of `&all` a variable without a name.
TEST(CAuto, ReadsAsADeclarationWithAType) {
    for (const std::string body : {"auto it = get();",
                                   "auto it = get(n);",
                                   "auto it = get(&n, 1);",
                                   "auto it = get()->next;",
                                   "auto it = all;",
                                   "auto it = all[0];",
                                   "auto it = *all;",
                                   "auto it = &all;",
                                   "auto it = (all);",
                                   "auto it = (far_t *) p;",
                                   "auto it = (struct far *) get(n);",
                                   "auto it = 1;",
                                   "auto it = { 1 };",
                                   "auto it = n ? get() : all;",
                                   "const auto it = get();",
                                   "auto const it = get();",
                                   "static auto it = get();",
                                   "auto *it = get();",
                                   "auto it /* far */ = /* = */ get();",
                                   "auto it [[maybe_unused]] = get();",
                                   "auto it = get(), more = 2;",
                                   "for (auto it = get(); it; it = it->next)",
                                   "auto it;",
                                   "auto it, more;"}) {
        const auto source = in_a_function(body);
        auto typed = source;
        typed.replace(typed.find("auto"), 4, "char");
        EXPECT_EQ(parse::c_autos(source).size(), 1U) << body;
        const auto tree = tree_of(source);
        const auto root = ts_tree_root_node(tree.get());
        EXPECT_FALSE(ts_node_has_error(root)) << body;
        EXPECT_TRUE(parse::trees_equal(root, ts_tree_root_node(tree_of(typed).get()))) << body;
    }
}

TEST(CAuto, IsLeftWhereATypeFollows) {
    for (const std::string body :
         {"auto int it = 1;", "auto unsigned it, more;", "auto struct far *it = get();",
          "auto far_t it = get();", "auto far_t *it;", "auto far_t (*it)(void) = get;"}) {
        const auto source = in_a_function(body);
        EXPECT_EQ(parse::c_autos(source).size(), 0U) << body;
        EXPECT_FALSE(ts_node_has_error(ts_tree_root_node(tree_of(source).get()))) << body;
    }
}

TEST(CAuto, IsNoWordOfAnotherThing) {
    for (const std::string text :
         {"// auto it = 1;\n/* auto it = 1; */\n", "char *s = \"auto it = 1;\";\n",
          "#define ONE auto it = 1;\n", "automatic it = 1;\n", "auto", "auto it", "auto it[",
          "auto it[1", "auto (", "auto = 1;"}) {
        EXPECT_EQ(parse::c_autos(text).size(), 0U) << text;
    }
    // In C++ the grammar knows it.
    const auto unseen = [](const char* language) {
        return parse::unseen_macros(find_grammar(language)->language, "auto it = get();").size();
    };
    EXPECT_EQ(unseen("c"), 1U);
    EXPECT_EQ(unseen("cpp"), 0U);
}

} // namespace
