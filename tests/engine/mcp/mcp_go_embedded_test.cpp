// A struct of Go that embeds a type has a field of its name: a rename of the type writes the keys
// and the members that name the field too, or nothing compiles. The field that another struct calls
// so stays. It was told of none of them.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::test {
namespace {

class EngineMcpGoEmbedded : public McpFixture {
protected:
    void write_types() {
        spit(repo() / "go.mod", "module shop\n");
        spit(repo() / "meta/meta.go", "package meta\n\ntype Meta struct {\n\tName string\n}\n");
        spit(repo() / "api/types.go", "package api\n\nimport \"shop/meta\"\n\n"
                                      "type Pod struct {\n\tmeta.Meta\n\tSpec string\n}\n\n"
                                      "type Node struct {\n\t*meta.Meta\n}\n\n"
                                      "type Outer struct {\n\tPod\n}\n\n"
                                      "type Plain struct {\n\tMeta string\n}\n");
    }

    std::string rename(const std::string& more) {
        return call("rename", R"({"handle":"meta/meta.go:Meta","new_name":"Info")" + more + "}")
            .text;
    }
};

TEST_F(EngineMcpGoEmbedded, TheFieldIsRenamedWithTheType) {
    write_types();
    const auto use = [](const std::string& name) {
        return "package use\n\nimport (\n\t\"shop/api\"\n\t\"shop/meta\"\n)\n\n"
               "func Run() string {\n"
               "\tpod := api.Pod{\n\t\t" +
               name + ": meta." + name + "{Name: \"a\"},\n\t\tSpec: \"b\",\n\t}\n" +
               "\tnode := &api.Node{" + name + ": &meta." + name + "{Name: \"a\"}}\n" +
               "\tpods := []api.Pod{{" + name + ": meta." + name + "{Name: \"c\"}}}\n" +
               "\tby := map[string][]*api.Pod{\"a\": {{" + name + ": meta." + name + "{}}}}\n" +
               "\tat := map[api.Pod]int{{" + name + ": meta." + name + "{}}: 1}\n" +
               "\tplain := api.Plain{Meta: \"x\"}\n"
               "\tpod." +
               name + ".Name = \"d\"\n" + "\tpods = append(pods, pod)\n\t_, _ = by, at\n" +
               "\treturn pod." + name + ".Name + node." + name + ".Name + plain.Meta\n}\n\n" +
               "func Of(o api.Outer, p *api.Plain) string {\n\treturn o." + name +
               ".Name + p.Meta\n}\n";
    };
    spit(repo() / "use/use.go", use("Meta"));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
    EXPECT_EQ(slurp(repo() / "api/types.go"), "package api\n\nimport \"shop/meta\"\n\n"
                                              "type Pod struct {\n\tmeta.Info\n\tSpec string\n}\n\n"
                                              "type Node struct {\n\t*meta.Info\n}\n\n"
                                              "type Outer struct {\n\tPod\n}\n\n"
                                              "type Plain struct {\n\tMeta string\n}\n");
}

// Since Go 1.27 a literal names a field that it has from further down. One of a package that is not
// here may have whatever there is.
TEST_F(EngineMcpGoEmbedded, TheKeyOfAFieldFromFurtherDown) {
    write_types();
    spit(repo() / "use/use.go", "package use\n\nimport \"shop/api\"\n\n"
                                "var A = api.Outer{Meta: make()}\n");
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(slurp(repo() / "use/use.go").find("api.Outer{Info: make()}"), std::string::npos)
        << done;
}

TEST_F(EngineMcpGoEmbedded, WhatIsNotHereMayHaveTheField) {
    write_types();
    spit(repo() / "use/use.go", "package use\n\nimport \"gone.dev/kit\"\n\n"
                                "type Shelf struct {\n\tkit.Box\n}\n\n"
                                "var A = Shelf{Meta: 1}\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/use.go:9"), std::string::npos) << said;
}

// Another package calls a struct of its own the same, and this one has one too.
TEST_F(EngineMcpGoEmbedded, WhichStructIsMeantSaysTheImport) {
    write_types();
    spit(repo() / "graph/graph.go", "package graph\n\ntype Node struct {\n\tMeta string\n}\n");
    const auto use = [](const std::string& name) {
        return "package use\n\nimport (\n\t\"shop/api\"\n\tg \"shop/graph\"\n)\n\n"
               "type Pod struct {\n\tMeta int\n}\n\n"
               "func Run(a *api.Node, b *g.Node, c *Pod) {\n"
               "\t_, _, _ = a." +
               name + ", b.Meta, c.Meta\n\t_, _, _ = api.Pod{" + name + ": a." + name +
               "}, g.Node{Meta: b.Meta}, Pod{Meta: 1}\n}\n";
    };
    spit(repo() / "use/use.go", use("Meta"));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
}

// Nobody says what an iterator gives. A file that names a struct with a field of its own that is
// called so, and none that embeds the type, means that one: it is left as it is, and told. 1.6.0
// left it too.
TEST_F(EngineMcpGoEmbedded, WhoNamesAnotherStructAloneMeansItsField) {
    write_types();
    spit(repo() / "watch/watch.go", "package watch\n\ntype Event struct {\n\tMeta string\n}\n");
    spit(repo() / "api/t.go",
         "package api\n\nimport \"shop/meta\"\n\ntype T struct {\n\tmeta.Meta\n}\n");
    const std::string loop = "\tfor e := range all {\n\t\t_ = e.Meta\n\t}\n}\n";
    const auto plain = "package use\n\nimport (\n\t\"shop/watch\"\n\t\"testing\"\n)\n\n"
                       "func Run(t *testing.T, all func(func(watch.Event) bool)) {\n" +
                       loop; // and no api.T
    spit(repo() / "use/use.go", plain);
    start();
    const auto done = rename(R"(,"allow_heuristic":true,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), plain) << done;
    EXPECT_NE(done.find("left as they are"), std::string::npos) << done;
    EXPECT_NE(done.find("use/use.go"), std::string::npos) << done;
}

TEST_F(EngineMcpGoEmbedded, WhoNamesBothIsAskedAbout) {
    write_types();
    spit(repo() / "watch/watch.go", "package watch\n\ntype Event struct {\n\tMeta string\n}\n");
    spit(repo() / "use/use.go", "package use\n\nimport (\n\t\"shop/api\"\n\t\"shop/watch\"\n)\n\n"
                                "func Run(all func(func(watch.Event) bool), pods chan api.Pod) {\n"
                                "\tfor e := range all {\n\t\t_ = e.Meta\n\t}\n}\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/use.go:10"), std::string::npos) << said;
}

// kubernetes asked this hundreds of times: a channel says what it gives, a list of structs without
// a name what each has, and an alias what it stands for.
TEST_F(EngineMcpGoEmbedded, WhatSaysItsTypeIsNotAskedAbout) {
    write_types();
    spit(repo() / "watch/watch.go", "package watch\n\ntype Event struct {\n\tMeta string\n}\n\n"
                                    "type Interface interface {\n"
                                    "\tResultChan() <-chan Event\n}\n");
    const auto use = [](const std::string& name) {
        return "package use\n\nimport (\n\t\"shop/api\"\n\t\"shop/watch\"\n)\n\n"
               "type Case = api.Pod\n\n"
               "func Run(w watch.Interface, pods <-chan *api.Pod, by map[string]api.Node) {\n"
               "\tfor e := range w.ResultChan() {\n\t\t_ = e.Meta\n\t}\n"
               "\te := <-w.ResultChan()\n\t_ = e.Meta\n"
               "\tpod := <-pods\n\t_ = pod." +
               name + "\n\tfor _, node := range by {\n\t\t_ = node." + name +
               "\n\t}\n\tfor _, tc := range []struct{ Meta string }{} {\n\t\t_ = tc.Meta\n\t}\n"
               "\tc := Case{}\n\t_ = c." +
               name + "\n}\n";
    };
    spit(repo() / "use/use.go", use("Meta"));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
}

// Of a package that is not here nobody knows what its struct has, whatever one here is called.
TEST_F(EngineMcpGoEmbedded, APackageThatIsNotHereIsNotTheOneThatIs) {
    write_types();
    spit(repo() / "use/use.go", "package use\n\nimport (\n\t\"shop/api\"\n\tgone \"gone.dev/api\"\n"
                                ")\n\nvar A = gone.Pod{Meta: 1}\n\nvar _ api.Plain\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/use.go:8"), std::string::npos) << said;
}

TEST_F(EngineMcpGoEmbedded, AStructWithoutANameSaysItsFieldsItself) {
    write_types();
    const auto use = [](const std::string& type) {
        return "package use\n\nimport \"shop/meta\"\n\nvar All = []struct {\n\tName, Meta string\n"
               "\tOf         meta." +
               type + "\n}{{Meta: \"a\", Of: meta." + type + "{}}}\n";
    };
    spit(repo() / "use/use.go", use("Meta"));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
}

// A function may be embedded too, and then the field is called.
TEST_F(EngineMcpGoEmbedded, AFieldThatIsAFunctionIsCalled) {
    write_types();
    spit(repo() / "meta/meta.go", "package meta\n\ntype Meta func() string\n");
    const auto use = [](const std::string& name, const std::string& more) {
        return "package use\n\nimport (\n\t\"gone.dev/kit\"\n\t\"shop/api\"\n)\n\n"
               "func Run(p api.Pod, n api.Named) string {\n\treturn p." +
               name + "() + n.Meta()" + more + "\n}\n\nvar _ = kit.Make\n";
    };
    spit(repo() / "api/named.go",
         "package api\n\ntype Named struct{}\n\nfunc (n Named) Meta() string { return \"n\" }\n");
    spit(repo() / "use/use.go", use("Meta", ""));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info", "")) << done;
}

TEST_F(EngineMcpGoEmbedded, OfWhomNobodyKnowsACallMayBeOfAFunction) {
    write_types();
    spit(repo() / "meta/meta.go", "package meta\n\ntype Meta func() string\n");
    spit(repo() / "use/use.go", "package use\n\nimport \"gone.dev/kit\"\n\n"
                                "func Run() string {\n\treturn kit.Make().Meta()\n}\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/use.go:6"), std::string::npos) << said;
}

// A field that is a struct is not called: what is called so is a method, of whomever.
TEST_F(EngineMcpGoEmbedded, WhatIsCalledIsNoFieldOfAStruct) {
    write_types();
    const std::string text = "package use\n\nimport \"gone.dev/kit\"\n\n"
                             "func Run() string {\n\treturn kit.Make().Meta()\n}\n";
    spit(repo() / "use/use.go", text);
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), text) << done;
}

// Of whom nobody knows the type the rename asks.
TEST_F(EngineMcpGoEmbedded, AMemberOfWhoKnowsWhatIsAskedAbout) {
    write_types();
    spit(repo() / "use/use.go", "package use\n\nimport \"gone.dev/kit\"\n\n"
                                "func Run() string {\n\treturn kit.Make().Meta.Name\n}\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/use.go:6"), std::string::npos) << said;
}

// The function names the type too, in a struct without a name or beside the value. It was left out
// there, and nothing said so: what it is to a file that names another struct alone is a guess.
TEST_F(EngineMcpGoEmbedded, AStructWithoutANameHasTheFieldBesideAnother) {
    write_types();
    const std::string head = "package use\n\nimport (\n\t\"shop/api\"\n\t\"shop/meta\"\n)\n\n";
    spit(repo() / "use/row.go", head + "func Run(plain api.Plain) string {\n"
                                       "\trow := struct{ meta.Meta }{}\n"
                                       "\treturn row.Meta.Name + plain.Meta\n}\n");
    spit(repo() / "api/plains.go", "package api\n\ntype Plains chan Plain\n"); // told nobody
    spit(repo() / "use/use.go", head + "func Of(all api.Plains, m meta.Meta) string {\n"
                                       "\tfor each := range all {\n\t\treturn each.Meta\n\t}\n"
                                       "\treturn m.Name\n}\n");
    start();
    const auto said = rename(R"(,"apply":true)");
    EXPECT_TRUE(said.starts_with("status: refused\n")) << said;
    EXPECT_NE(said.find("use/row.go:10"), std::string::npos) << said;
    EXPECT_NE(said.find("use/use.go:10"), std::string::npos) << said;
}

// Where no struct embeds the type no value has a field of its name: `value.Interface()` of package
// reflect is no `kubernetes.Interface`. One that is not called is told, for a struct may embed it
// that nobody has read.
TEST_F(EngineMcpGoEmbedded, WhatNoStructEmbedsIsNobodysField) {
    spit(repo() / "go.mod", "module shop\n");
    spit(repo() / "meta/meta.go", "package meta\n\ntype Meta struct {\n\tName string\n}\n");
    const auto use = [](const std::string& name) {
        return "package use\n\nimport (\n\t\"gone.dev/kit\"\n\t\"shop/meta\"\n)\n\n"
               "func Run(v kit.Value, all []kit.Value, m meta." +
               name +
               ") any {\n\t_ = m.Name\n\tfor _, each := range all {\n\t\t_ = each.Meta()\n\t}\n"
               "\treturn v.Meta()\n}\n";
    };
    const std::string left = "package left\n\nimport \"gone.dev/kit\"\n\n"
                             "func Run(v kit.Value, all []kit.Value) any {\n"
                             "\tfor _, each := range all {\n\t\t_ = each.Meta\n\t}\n"
                             "\t_ = v.Meta()\n\treturn v.Meta\n}\n";
    spit(repo() / "use/use.go", use("Meta"));
    spit(repo() / "left/left.go", left);
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
    EXPECT_EQ(slurp(repo() / "left/left.go"), left) << done;
    EXPECT_NE(done.find("left as they are"), std::string::npos) << done;
    EXPECT_NE(done.find("left/left.go: 7, 10"), std::string::npos) << done;
}

// A variable may be called as the package of the type is, where nothing imports that.
TEST_F(EngineMcpGoEmbedded, AVariableCalledAsThePackageHasTheField) {
    write_types();
    const auto use = [](const std::string& name) {
        return "package use\n\nimport \"shop/api\"\n\nfunc Of(meta api.Pod) string {\n"
               "\treturn meta." +
               name + ".Name\n}\n";
    };
    spit(repo() / "use/use.go", use("Meta"));
    start();
    const auto done = rename(R"(,"apply":true)");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "use/use.go"), use("Info")) << done;
}

} // namespace
} // namespace ulsp::test
