// A name another language's file uses: a class of a style sheet, a script's function, a method
// a template calls. No edge says so, and "none found" would be wrong.
#include "index/name_pages.hpp"
#include "name_uses_fixture.hpp"

#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Places = std::set<std::string>;

struct Page {
    std::string name;
    Files files;
    std::string symbol;
    /// `path:line`, 1-based: every use of the symbol but its definition.
    Places uses;
};

void PrintTo(const Page& p, std::ostream* out) {
    *out << p.name;
}

class NamePages : public NameUses, public testing::WithParamInterface<Page> {};

TEST_P(NamePages, AUseInAnotherLanguageIsReported) {
    const Page& p = GetParam();
    load(p.files);
    auto found = listed(p.symbol);
    found.merge(unexplained(p.symbol));
    EXPECT_EQ(found, p.uses);
}

const std::string sheet = ".btn { color: red }\n";
const std::string script = "function go() {}\n";
const std::string counter = "class Counter {\n  total() { return 1; }\n}\n";

const std::vector<Page> css{
    {"Html",
     {{"a.css", sheet},
      {"index.html", "<a class=\"btn x\">y</a>\n<p>the btn</p>\n<!-- btn -->\n"
                     "<a class=\"btn-wide\">y</a>\n<b title=\"btn\">z</b>\n"
                     "<i data-target=\".btn\">z</i>\n"}},
     "a.css:btn",
     {"index.html:1", "index.html:6"}},
    {"Scss",
     {{"a.scss", sheet}, {"index.html", "<a class='x btn'>y</a>\n"}},
     "btn",
     {"index.html:1"}},
    {"Jsx",
     {{"a.css", sheet},
      {"c.jsx", "// btn\nexport const A = (btn) => <a className=\"btn x\">btn</a>;\n"
                "export const B = () => <a className={`x ${1} btn`} />;\n"
                "export const C = () => <a className={clsx({ btn: true })} />;\n"
                "export const D = { btn: 1 };\n"}},
     "a.css:btn",
     {"c.jsx:2", "c.jsx:3", "c.jsx:4"}},
    {"CssModule",
     {{"card.module.css", sheet},
      {"c.tsx", "import styles from './card.module.css';\n"
                "export const A = () => <a className={styles.btn} />;\n"}},
     "card.module.css:btn",
     {"c.tsx:2"}},
    {"Script",
     {{"a.css", sheet}, {"a.js", "document.body.classList.add('btn');\nconst btn = 1;\n"}},
     "a.css:btn",
     {"a.js:1"}},
    {"Vue",
     {{"a.css", sheet},
      {"V.vue", "<template>\n  <a class=\"btn\" />\n  <a :class=\"{ btn: on }\" />\n  <p>btn</p>\n"
                "</template>\n<script>\nexport default { btn: 1 };\n</script>\n"}},
     "a.css:btn",
     {"V.vue:2", "V.vue:3"}},
    {"VuesOwnStyle",
     {{"V.vue", "<template>\n  <a class=\"btn x\" />\n</template>\n"
                "<style>\n.btn { color: red }\n</style>\n"}},
     "btn",
     {"V.vue:2"}},
    {"VuesOwnVariable",
     {{"V.vue", "<template>\n  <a style=\"margin: var(--gap)\" />\n</template>\n"
                "<style>\n:root { --gap: 1px }\na { margin: var(--gap) }\n</style>\n"}},
     "--gap",
     {"V.vue:2", "V.vue:6"}},
    {"Svelte",
     {{"a.css", sheet},
      {"S.svelte", "<a class=\"btn\">x</a>\n<a class:btn={on}>x</a>\n<p>btn</p>\n"}},
     "a.css:btn",
     {"S.svelte:1", "S.svelte:2"}},
    {"Astro",
     {{"a.css", sheet}, {"A.astro", "---\nconst x = 1;\n---\n<a class=\"btn\">x</a>\n"}},
     "a.css:btn",
     {"A.astro:4"}},
    {"Erb",
     {{"a.css", sheet},
      {"v.html.erb", "<a class=\"btn <%= x %>\">x</a>\n"
                     "<%= link_to \"x\", \"#\", class: \"x btn\" %>\n<%= btn %>\n<p>btn</p>\n"}},
     "a.css:btn",
     {"v.html.erb:1", "v.html.erb:2"}},
    {"ScriptOfAView",
     {{"a.css", sheet},
      {"v.html.erb",
       "<script>\n  document.querySelector('.btn').focus();\n</script>\n<p>btn</p>\n"},
      {"p.php", "<script>\n  document.querySelector('.btn').focus();\n</script>\n<p>btn</p>\n"}},
     "a.css:btn",
     {"p.php:2", "v.html.erb:2"}},
    {"RubyHelper",
     {{"a.css", sheet},
      {"h.rb", "def link\n  tag.a class: \"x btn\"\nend\n\ndef btn\n  btn_of # btn\nend\n"}},
     "a.css:btn",
     {"h.rb:2"}},
    {"Php",
     {{"a.css", sheet},
      {"p.php",
       "<?php $a = 1; ?>\n<a class=\"btn x\">btn</a>\n<?php echo '<a class=\"btn\">'; ?>\n"}},
     "a.css:btn",
     {"p.php:2", "p.php:3"}},
    {"Python",
     {{"a.css", sheet}, {"f.py", "def btn():\n    return dict(attrs={\"class\": \"btn wide\"})\n"}},
     "a.css:btn",
     {"f.py:2"}},
    {"AnId",
     {{"a.css", "#main { color: red }\n"}, {"index.html", "<div id=\"main\"></div>\n"}},
     "a.css:main",
     {"index.html:1"}},
    {"AnElementsId",
     {{"a.css", "#main { color: red }\n.main { color: red }\n"},
      {"a.js", "document.getElementById('main');\n"},
      {"index.html", "<div id=\"main\"></div>\n<a href=\"#main\">main</a>\n"},
      {"other.html", "<div id=\"main\"></div>\n"}},
     "index.html:main",
     {"a.css:1", "a.js:1", "index.html:2"}},
    // Data names no class, and says so to nobody.
    {"NotData", {{"a.css", sheet}, {"a.json", "{\"btn\": \"btn\"}\n"}}, "a.css:btn", {}},
};

const std::vector<Page> scripts{
    {"Html",
     {{"a.js", script},
      {"index.html", "<b onclick=\"go()\">go</b>\n<a href=\"javascript:go()\">x</a>\n"
                     "<a class=\"go\" href=\"/go\">x</a>\n<!-- go -->\n"
                     "<b data-action=\"click->x#go\">x</b>\n"}},
     "a.js:go",
     {"index.html:1", "index.html:2", "index.html:5"}},
    {"Erb",
     {{"a.js", script},
      {"v.html.erb", "<b onclick=\"go()\">go</b>\n<script>\n  go();\n</script>\n<%= go %>\n"
                     "<%= button_tag \"go\", onclick: \"go()\" %>\n"}},
     "a.js:go",
     {"v.html.erb:1", "v.html.erb:3", "v.html.erb:6"}},
    {"Php",
     {{"a.js", script},
      {"p.php", "<?php function go() {} go(); ?>\n<b title=\"go\" onclick=\"go()\">go</b>\n"
                "<script>\n  go();\n</script>\n<p>go</p>\n"}},
     "a.js:go",
     {"p.php:2", "p.php:4"}},
    {"Heex",
     {{"a.js", script}, {"p.html.heex", "<b onclick=\"go()\">go</b>\n<b>{go()}</b>\n"}},
     "a.js:go",
     {"p.html.heex:1"}},
    {"ElixirSigil",
     {{"a.js", script},
      {"p.ex", "defmodule P do\n  def go(assigns) do\n    ~H\"\"\"\n    <b onclick=\"go()\">x</b>\n"
               "    \"\"\"\n  end\nend\n"}},
     "a.js:go",
     {"p.ex:4"}},
    {"HeexComponent",
     {{"lib/core.ex", "defmodule Shop.Core do\n  def card(assigns), do: assigns\n"
                      "  def other(assigns), do: assigns\nend\n"},
      {"lib/home.html.heex", "<.card title=\"card\" />\n<Core.card />\n<b class=\"card\">card</b>\n"
                             "<%= card(assigns) %>\n<Other.card />\n"}},
     "Shop.Core.card",
     {"lib/home.html.heex:1", "lib/home.html.heex:2", "lib/home.html.heex:4",
      "lib/home.html.heex:5"}},
    {"ElixirThroughAnUnseenAlias",
     {{"lib/core.ex", "defmodule Shop.Core do\n  def card(assigns), do: assigns\nend\n"},
      {"lib/a.ex", "defmodule Shop.A do\n  use Shop, :html\n\n  def show(a), do: Core.card(a)\n\n"
                   "  def none(a), do: Map.card(a)\nend\n"}},
     "Shop.Core.card",
     {"lib/a.ex:4"}},
    {"AngularTemplate",
     {{"c.ts", "export class Cart {\n  total = 1;\n  step = 2;\n  save() {}\n}\n"},
      {"c.html", "<b (click)=\"save()\">save</b>\n<p>save</p>\n"}},
     "Cart.save",
     {"c.html:1"}},
    {"AngularInterpolation",
     {{"c.ts", "export class Cart {\n  total = 1;\n}\n"},
      {"c.html", "<p>{{ total }}</p>\n<p>total</p>\n@if (total > 1) {\n  <b>x</b>\n}\n"
                 "<app-cart [total]=\"1\"></app-cart>\n"}},
     "Cart.total",
     {"c.html:1", "c.html:3", "c.html:6"}},
    {"VueOptions",
     {{"V.vue",
       "<template>\n  <a @click=\"save\" :title=\"save()\">save</a>\n  <p>{{ save() }}</p>\n"
       "  <li v-for=\"i in save()\">x</li>\n</template>\n<script>\n"
       "export default { methods: { save() {} } };\n</script>\n"}},
     "save",
     {"V.vue:2", "V.vue:3", "V.vue:4"}},
    {"VueSetup",
     {{"V.vue", "<template>\n  <li v-for=\"i in items()\">items</li>\n</template>\n"
                "<script setup>\nfunction items() {}\n</script>\n"}},
     "items",
     {"V.vue:2"}},
};

const std::vector<Page> programs{
    {"DjangoTemplate",
     {{"app/user.py", "class User:\n    def full_name(self):\n        return 1\n"},
      {"app/templates/u.html", "<p>{{ user.full_name }}</p>\n<p>full_name</p>\n"
                               "{% if user.full_name %}x{% endif %}\n{# full_name #}\n"
                               "<a href=\"{{ user.full_name }}\">x</a>\n"}},
     "User.full_name",
     {"app/templates/u.html:1", "app/templates/u.html:3", "app/templates/u.html:5"}},
    {"GoTemplate",
     {{"go.mod", "module x\n"},
      {"p.go", "package x\n\ntype Page struct {\n\tTitle string\n}\n"},
      {"t.html", "<p>{{ .Title }}</p>\n<p>Title</p>\n"}},
     "Page.Title",
     {"t.html:1"}},
    {"Thymeleaf",
     {{"Order.java", "class Order {\n  String label() { return \"\"; }\n}\n"},
      {"t.html", "<b th:text=\"${order.label()}\">label</b>\n"}},
     "Order.label",
     {"t.html:1"}},
    {"JavaScriptInAPageIsNoPython",
     {{"a.py", "def go():\n    return 1\n"},
      {"t.html", "<script>\n  go();\n  let x = `${go}`;\n  let y = {{ go }};\n</script>\n"}},
     "a.py:go",
     {"t.html:4"}},
    {"Blade",
     {{"app/U.php", "<?php\nclass U {\n  function label() {}\n}\n"},
      {"v.blade.php", "<p>{{ $u->label() }}</p>\n@if ($u->label()) label @endif\n"
                      "<b wire:click=\"label\">label</b>\n{{-- label --}}\n"
                      "<b class=\"label\">x</b>\n"}},
     "U::label",
     {"v.blade.php:1", "v.blade.php:2", "v.blade.php:3"}},
};

std::string name_of(const testing::TestParamInfo<Page>& test) {
    return test.param.name;
}

INSTANTIATE_TEST_SUITE_P(Css, NamePages, testing::ValuesIn(css), name_of);
INSTANTIATE_TEST_SUITE_P(Scripts, NamePages, testing::ValuesIn(scripts), name_of);
INSTANTIATE_TEST_SUITE_P(Programs, NamePages, testing::ValuesIn(programs), name_of);

class NamePagesScan : public NameUses {};

// What the answers build on: a zero is one only where nothing names it.
TEST_F(NamePagesScan, AClassNobodyNamesIsStillAZero) {
    load({{"a.css", ".btn { color: red }\n.unused { color: red }\n"},
          {"index.html", "<a class=\"btn\">unused</a>\n"},
          {"a.js", "function unused() {}\nunused();\n"}});
    EXPECT_FALSE(scan("a.css:btn").none());
    EXPECT_TRUE(scan("a.css:unused").none());
    EXPECT_TRUE(scan("a.css:unused").complete);
}

// A use an edge has is not one nobody explained: a rename would stop at it.
TEST_F(NamePagesScan, ItsOwnUseIsNoneToExplain) {
    load({{"V.vue", "<style>\n:root { --gap: 1px }\na { margin: var(--gap) }\n</style>\n"}});
    EXPECT_EQ(listed("--gap"), Places{"V.vue:3"});
    EXPECT_EQ(unexplained("--gap"), Places{});
}

// A mixin is SCSS's own word: nothing outside it can include one.
TEST_F(NamePagesScan, AMixinIsNoClass) {
    load({{"a.scss", "@mixin card { color: red }\n"},
          {"index.html", "<a class=\"card\">x</a>\n"},
          {"a.js", "el.className = 'card';\n"}});
    EXPECT_TRUE(scan("a.scss:card").none());
}

// `@use` gives a sheet's names a prefix, and any word may be it.
TEST_F(NamePagesScan, ASheetsNamesBehindAModule) {
    load({{"_tokens.scss", "$gap: 8px;\n@mixin card { color: red }\n$unused: 1px;\n"},
          {"a.scss", "@use 'tokens' as t;\n@use 'tokens';\n.a {\n  padding: t.$gap;\n"
                     "  margin: tokens.$gap;\n  @include t.card;\n}\n"}});
    auto gap = listed("$gap");
    gap.merge(unexplained("$gap"));
    EXPECT_EQ(gap, (Places{"a.scss:4", "a.scss:5"}));
    auto card = listed("card");
    card.merge(unexplained("card"));
    EXPECT_EQ(card, Places{"a.scss:6"});
    EXPECT_TRUE(scan("$unused").none());
}

TEST(NamePagesText, TemplateCode) {
    const auto in = [](std::string_view text, bool in_script = false) {
        return indexer::in_template_code(text, text.find("run"), in_script);
    };
    EXPECT_TRUE(in("{{ run }}"));
    EXPECT_TRUE(in("{{ a.map({ b: 1 }).run }}"));
    EXPECT_TRUE(in("{{ {a: run} }}"));
    EXPECT_TRUE(in("{%- if run %}"));
    EXPECT_TRUE(in("{!! run !!}"));
    EXPECT_TRUE(in("<%= run %>"));
    EXPECT_TRUE(in("${run}"));
    EXPECT_TRUE(in("@if (a(1) && run)"));
    EXPECT_FALSE(in("{{ a }} run"));
    EXPECT_FALSE(in("<% a %> run"));
    EXPECT_FALSE(in("{# run #}"));
    EXPECT_FALSE(in("{{-- run --}}"));
    EXPECT_FALSE(in("me@if.de (run)"));
    EXPECT_FALSE(in("{ run }"));
    EXPECT_FALSE(in("`${run}`", true)) << "a script's own";
    EXPECT_TRUE(in("let a = {{ run }};", true));
    EXPECT_FALSE(in("run"));
}

TEST(NamePagesText, AttributesOfUnparsedMarkup) {
    const auto of = [](std::string_view text) {
        return indexer::attribute_of_text(text, text.find("run"));
    };
    EXPECT_EQ(of("<a class=\"run\">"), "class");
    EXPECT_EQ(of("<a b='1' wire:click = 'x run'>"), "wire:click");
    EXPECT_EQ(of("<a onclick=\"a('x', run)\">"), "onclick");
    EXPECT_EQ(of("<a onclick=\"b = 'x'; run()\">"), "onclick");
    EXPECT_EQ(of("<a class=\"b\">run</a>"), "");
    EXPECT_EQ(of("<a class=\"b\" run>"), "");
    EXPECT_EQ(of("run"), "");
    // Code of the template in a value, before the name.
    EXPECT_EQ(of("<a class=\"b <?= $x ?> run\">"), "class");
    EXPECT_EQ(of("<a class=\"<?php echo $x[\"a\"]->b ?> run\">"), "class");
    EXPECT_EQ(of("<a class=\"{{ $a > 1 ? 'x' : 'y' }} run\">"), "class");
    EXPECT_EQ(of("<a class=\"{!! $a < 1 !!} run\">"), "class");
    EXPECT_EQ(of("<a class=\"b\"><?= $x ?> run</a>"), "");
    EXPECT_EQ(of("<?= $x ?> run"), "");
    EXPECT_EQ(of("<a b=\"{{ x }}\" onclick=\"f({a:{b:1}}); run()\">"), "onclick");
}

// `<a class="btn <?= $x ?> active">`: the class is written there, whatever PHP adds to it.
TEST_F(NamePagesScan, AClassBesidePhpInOneValue) {
    load({{"a.css", ".active { color: red }\n"},
          {"page.php", "<a class=\"btn <?= $x ?> active\">x</a>\n<a class=\"b\">active</a>\n"},
          {"b.blade.php", "<a class=\"{{ $n > 1 ? 'x' : 'y' }} active\">x</a>\n"}});
    EXPECT_EQ(unexplained("a.css:active"), (Places{"b.blade.php:1", "page.php:1"}));
}

} // namespace
} // namespace ulsp::test
