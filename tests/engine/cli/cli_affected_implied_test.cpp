// `ulsp affected` where the text of the code does not say who runs a definition, or names one that
// it does not run.
#include "cli_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;

class CliAffectedImplied : public CliFixture {
protected:
    void index(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    /// The tests to run once the first line of `path` changed.
    std::string affected(const std::string& path) {
        const std::string text = slurp(repo() / path);
        const auto r = run({"affected", "--diff", "-"}, "--- a/" + path + "\n+++ b/" + path +
                                                            "\n@@ -1,1 +1,1 @@\n-x\n+" +
                                                            text.substr(0, text.find('\n')) + "\n");
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
        return r.out;
    }

    static std::string test_of(const std::string& what) {
        return "test(\"it\", () => {\n  expect(" + what + ").toBeTruthy();\n});\n";
    }
};

// The compiler calls `jsxDEV` for `<p />`, and imports it by the `jsxImportSource`: a test that has
// an element, and one of a component that has, run it. A proven use elsewhere is not all there is.
TEST_F(CliAffectedImplied, AnElementRunsTheRuntimeOfTheProject) {
    index({{"src/jsx/jsx-dev-runtime.ts",
            "export function jsxDEV(tag: string, props: object) {\n  return [tag, props];\n}\n"},
           {"src/jsx/runtime.test.ts",
            "import { jsxDEV } from \"./jsx-dev-runtime\";\n\n" + test_of("jsxDEV(\"p\", {})")},
           {"src/card.tsx", "export const Card = () => <p />;\n"},
           {"src/card.test.ts", "import { Card } from \"./card\";\n\n" + test_of("Card()")},
           {"src/page.test.tsx", test_of("<p />")},
           {"src/sum.test.ts", test_of("1 + 1")}});
    EXPECT_EQ(affected("src/jsx/jsx-dev-runtime.ts"),
              "src/jsx/runtime.test.ts\nsrc/card.test.ts\nsrc/page.test.tsx\n");
}

// Preact's is `createVNode as jsx`, and its elements stand in `.js` files too.
TEST_F(CliAffectedImplied, ARuntimeMayExportItsFunctionByAnotherName) {
    index({{"jsx-runtime/src/index.js",
            "function createVNode(type, props) {\n  return { type, props };\n}\n\n"
            "export { createVNode as jsx, createVNode as jsxs, createVNode as jsxDEV };\n"},
           {"test/runtime.test.js",
            "import { jsx } from \"../jsx-runtime/src/index.js\";\n\n" + test_of("jsx(\"p\", {})")},
           {"test/browser.test.jsx", test_of("<p />")},
           {"test/keys.test.js", test_of("<p key=\"1\"></p>")},
           {"test/sum.test.js", test_of("1 + 1")}});
    EXPECT_EQ(affected("jsx-runtime/src/index.js"),
              "test/runtime.test.js\ntest/browser.test.jsx\ntest/keys.test.js\n");
}

// React's `jsx` is a constant in a file of another name, over the function that does the work. And
// what the classic transform calls, `React.createElement`, is had through the import of React.
TEST_F(CliAffectedImplied, WhatTheRuntimeIsMadeOfIsRunToo) {
    const std::pair<std::string, std::string> page{"src/__tests__/Page-test.js", test_of("<p />")};
    const std::pair<std::string, std::string> sum{"src/__tests__/Sum-test.js", test_of("1 + 1")};
    index({{"src/ReactElement.js", "export function jsxProd(type) {\n  return { type };\n}\n"},
           {"src/ReactJSX.js", "import { jsxProd } from \"./ReactElement.js\";\n\n"
                               "const jsx = jsxProd;\nexport { jsx };\n"},
           {"src/__tests__/Runtime-test.js",
            "import { jsx } from \"../ReactJSX.js\";\n\n" + test_of("jsx(\"p\")")},
           page,
           sum});
    EXPECT_EQ(affected("src/ReactElement.js"),
              "src/__tests__/Runtime-test.js\nsrc/__tests__/Page-test.js\n");

    index(
        {{"src/ReactElement.js", "export function createElement(type) {\n  return { type };\n}\n"},
         {"src/React.js", "import { createElement } from \"./ReactElement.js\";\n\n"
                          "export default { createElement };\n"},
         {"src/__tests__/Element-test.js",
          "import { createElement } from \"../ReactElement.js\";\n\n" +
              test_of("createElement(\"p\")")},
         {page.first, "import React from \"../React.js\";\n\n" + page.second},
         sum});
    EXPECT_EQ(affected("src/ReactElement.js"),
              "src/__tests__/Element-test.js\nsrc/__tests__/Page-test.js\n");
}

// `autoload :Till` says where a constant is once somebody names it. The module that says so of
// each of its classes runs none of them, and every test names the module.
TEST_F(CliAffectedImplied, AnAutoloadRunsNothing) {
    const auto shop = [](const std::string& name) {
        return "module Shop\n  class " + name + "\n    def shut\n      1\n    end\n  end\nend\n";
    };
    const auto test = [](const std::string& name) {
        return "class " + name + "Test < Minitest::Test\n  def test_it\n    assert Shop::" + name +
               ".new\n  end\nend\n";
    };
    index({{"lib/shop.rb", "module Shop\n  autoload :Till, \"shop/till\"\n"
                           "  autoload(:Door, \"shop/door\")\nend\n"},
           {"lib/shop/till.rb", shop("Till")},
           {"lib/shop/door.rb", shop("Door")},
           {"test/till_test.rb", test("Till")},
           {"test/door_test.rb", test("Door")}});
    EXPECT_EQ(run({"affected", "lib/shop/till.rb"}).out, "test/till_test.rb\n");
    EXPECT_EQ(run({"affected", "lib/shop/door.rb"}).out, "test/door_test.rb\n");
}

} // namespace
} // namespace ulsp::test
