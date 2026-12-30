// Whose member `x->f` is in C: the struct of its declared type, looked up as C
// spells it. `struct node` and the typedef `node` are two names, in the hint as in
// the source (extract::kTag).
#include "cpp_targets.hpp"
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::test;

/// `run` in main.c, the rest beside it.
Targets uses(const std::string& main, Files others = {}, const std::string& from = "run") {
    others["main.c"] = main;
    return targets(others, "main.c:" + from);
}

const std::string kRun = "void run(vt *v) { v->go(v->n); }\n";

struct Case {
    const char* name;
    std::string declared;
    Targets want; // of kRun: the typedef, `go`, `n`
};

// Every way C code declares one struct and its typedef, in the file and in a header.
TEST(CReceivers, AStructIsFoundThroughItsTypedef) {
    const std::vector<Case> cases{
        {"typedef first",
         "typedef struct vt vt;\nstruct vt {\n  void (*go)(int);\n  int n;\n};\n",
         {"1", "3", "4"}},
        {"struct first",
         "struct vt {\n  void (*go)(int);\n  int n;\n};\ntypedef struct vt vt;\n",
         {"2", "3", "5"}},
        {"one statement, another tag",
         "typedef struct vt_s {\n  void (*go)(int);\n  int n;\n} vt;\n",
         {"2", "3", "4"}},
        {"one statement, the same tag",
         "typedef struct vt {\n  void (*go)(int);\n  int n;\n} vt;\n",
         {"1", "2", "3"}},
        {"another tag, apart",
         "struct vt_s {\n  void (*go)(int);\n  int n;\n};\ntypedef struct vt_s vt;\n",
         {"2", "3", "5"}},
        {"no tag", "typedef struct {\n  void (*go)(int);\n  int n;\n} vt;\n", {"2", "3", "4"}},
        {"a typedef of a typedef",
         "typedef struct vt_s {\n  void (*go)(int);\n  int n;\n} vt_t;\ntypedef vt_t vt;\n",
         {"2", "3", "5"}},
    };
    const auto in = [](const std::string& file, const Targets& lines) {
        Targets out;
        for (const auto& line : lines) {
            out.push_back(file + ":" + line);
        }
        return out;
    };
    for (const auto& c : cases) {
        EXPECT_EQ(uses(c.declared + kRun), in("main.c", c.want)) << c.name;
        EXPECT_EQ(uses("#include \"vt.h\"\n" + kRun, {{"vt.h", c.declared}}), in("vt.h", c.want))
            << c.name << ", in a header";
    }
}

TEST(CReceivers, ATagAndATypedefOfOneNameAreTwoTypes) {
    const std::string both = "struct T { int n; };\nstruct U { int n; };\ntypedef struct U T;\n";
    EXPECT_EQ(uses(both + "int run(struct T *x) { return x->n; }\n"), Targets{"main.c:1"});
    EXPECT_EQ(uses(both + "int run(T *x) { return x->n; }\n"), (Targets{"main.c:2", "main.c:3"}));
}

// Another file's struct of the same tag is another struct.
TEST(CReceivers, ATagIsTheUnitsOwn) {
    const Files others{{"vt.h", "struct vt { int n; };\ntypedef struct vt vt_t;\n"},
                       {"tool/b.c", "struct vt { int n; };\n"}};
    EXPECT_EQ(uses("#include \"vt.h\"\nint run(struct vt *v) { return v->n; }\n", others),
              Targets{"vt.h:1"});
    EXPECT_EQ(uses("#include \"vt.h\"\nint run(vt_t *v) { return v->n; }\n", others),
              (Targets{"vt.h:1", "vt.h:2"}));
}

// The unit is one scope: what a header only names, another header of it completes.
TEST(CReceivers, AStructAnotherHeaderCompletesIsFound) {
    const auto through = [](const std::string& out) {
        return uses("#include \"a.h\"\n#include \"b.h\"\nint run(out_t *q) { return q->i->n; }\n",
                    {{"a.h", "struct in;\n" + out}, {"b.h", "struct in { int n; };\n"}});
    };
    EXPECT_EQ(through("typedef struct out { struct in *i; } out_t;\n"),
              (Targets{"a.h:2", "b.h:1"}));
    // Known limit: the fields of a struct with no tag have no type (plugins/c/plugin.lua).
    EXPECT_EQ(through("typedef struct { struct in *i; } out_t;\n"), (Targets{"? b.h:1", "a.h:2"}));
}

TEST(CReceivers, AChainOfMembersIsFollowed) {
    EXPECT_EQ(uses("typedef struct ops_s { void (*go)(int); } ops_t;\n"
                   "typedef struct dev_s { ops_t *ops; int id; } dev_t;\n"
                   "void run(dev_t *d) { d->ops->go(d->id); }\n"),
              (Targets{"main.c:1", "main.c:2"}));
}

// `node *node`: the variable hides the typedef from the line it is declared on, not in it. A type
// and its field stand on two lines, or an edge to the one would pass for the other's.
TEST(CReceivers, AVariableNamedAsItsTypeHasIt) {
    const std::string types = "typedef struct {\n  int n;\n} node;\n"
                              "typedef struct {\n  int n;\n} other;\n";
    const std::string its_name = "int run(node *node) { return node->n; }\n";
    const std::string local = "int run(void) { node *node = 0; return node->n; }\n";
    const std::string of_other = "int run(other *node) { return node->n; }\n";
    EXPECT_EQ(uses(types + its_name), (Targets{"main.c:2", "main.c:3"}));
    EXPECT_EQ(uses(types + local), (Targets{"main.c:2", "main.c:3"}));
    EXPECT_EQ(uses("struct node {\n  int n;\n};\nint run(struct node *node) { return node->n; }\n"),
              (Targets{"main.c:1", "main.c:2"}));
    // Of another type it has nothing of the one it is called as.
    EXPECT_EQ(uses(types + of_other), (Targets{"main.c:5", "main.c:6"}));

    // Targets has no mark for a single guess: a struct without a tag is found by what the
    // declaration spells (`other *v` as well), and only `node *node` by its own name, proven.
    const auto proof = [&](const std::string& run, const std::string& field) {
        return edge({"", {{"main.c", types + run}}, "main.c:run", "main.c:" + field, ""});
    };
    EXPECT_EQ(proof(its_name, "node.n"), "certain");
    EXPECT_EQ(proof(local, "node.n"), "certain");
    EXPECT_EQ(proof(of_other, "other.n"), "candidate");
    EXPECT_EQ(proof(of_other, "node.n"), "none");
}

// One that is declared elsewhere says nothing here: `node` is a tag, and no type of its own.
TEST(CReceivers, AVariableOfAHeaderIsNotTheStructOfItsName) {
    EXPECT_EQ(uses("#include \"vt.h\"\nint run(void) { return node->n; }\n",
                   {{"vt.h", "struct node {\n  int n;\n};\nextern struct far *node;\n"}}),
              (Targets{"? vt.h:2", "vt.h:4"}));
}

// A field's type is the file's, whatever the function that reads the field calls so too.
TEST(CReceivers, AStructOfTheFunctionIsNotTheFields) {
    const std::string head = "struct N { int v; };\nstruct Q { struct N *n; };\n";
    const std::string far = "int run(struct Q *q) { struct N { int v; } y; return q->n->v; }\n";
    EXPECT_EQ(uses(head + far), (Targets{"main.c:1", "main.c:2"}));
    EXPECT_EQ(uses("#include \"q.h\"\n" + far, {{"q.h", head}}), (Targets{"q.h:1", "q.h:2"}));
    // A typedef of the header is of its struct too.
    EXPECT_EQ(uses("#include \"q.h\"\nint run(N_t *n) { struct N { int v; } y; return n->v; }\n",
                   {{"q.h", head + "typedef struct N N_t;\n"}}),
              (Targets{"q.h:1", "q.h:3"}));
    // Nor is it the start of a path through members of another file.
    EXPECT_EQ(uses("#include \"m.h\"\n"
                   "int run(struct N *q) { struct N { int m; } y; return q->m->k; }\n",
                   {{"m.h", "struct M { int k; };\nstruct N { struct M *m; };\n"}}),
              (Targets{"m.h:1", "m.h:2"}));
    // Named by the function itself, it is what the name means there.
    for (const std::string own :
         {"struct N x = {.v = 1};", "use(offsetof(struct N, v));", "use((struct N){.v = 1});"}) {
        EXPECT_EQ(uses(head + "void run(void) {\nstruct N { int v; };\n" + own + " }\n"),
                  Targets{"main.c:4"})
            << own;
    }
    // The function's own, declared before its variable, with it, and as a typedef.
    for (const std::string own :
         {"struct N { int v; }; struct N y;", "struct N { int v; } y;",
          "typedef struct N { int v; } M; M y;", "struct N { int v; } x, *y;"}) {
        const auto found = uses(head + "int run(void) {\n" + own + "\nreturn y" +
                                (own.find('*') == std::string::npos ? "." : "->") + "v; }\n");
        EXPECT_NE(std::ranges::find(found, "main.c:4"), found.end())
            << own << ::testing::PrintToString(found);
        EXPECT_EQ(std::ranges::find(found, "main.c:1"), found.end())
            << own << ::testing::PrintToString(found);
    }
}

TEST(CReceivers, AnInitializerNamesTheTagsMember) {
    const std::string two = "struct a { int n; };\nstruct b { int n; };\ntypedef struct b a;\n";
    EXPECT_EQ(uses(two + "void run(void) { struct a x = {.n = 1}; }\n"), Targets{"main.c:1"});
    EXPECT_EQ(uses(two + "void run(void) { a x = {.n = 1}; }\n"),
              (Targets{"main.c:2", "main.c:3"}));
    EXPECT_EQ(uses(two + "int run(void) { return offsetof(struct a, n); }\n"), Targets{"main.c:1"});
    EXPECT_EQ(uses(two + "void run(void) { (void)(struct a){.n = 1}; }\n"), Targets{"main.c:1"});
}

// A pointer to a function that is a field, on something no type is known of, may be any's.
TEST(CReceivers, ACallThroughAFieldOfAnUnknownIsAGuess) {
    EXPECT_EQ(uses("struct a { int (*go)(int); };\nint run(void) { return get()->go(1); }\n"),
              Targets{"? main.c:1"});
}

TEST(CReceivers, AStructWithAVariableBehindItIsFoundByItsTag) {
    for (const std::string behind : {"", " box", " *box, boxes[2]", " MARK"}) {
        const Files header{{"a.h", "struct a { int n; }" + behind + ";\n"}};
        const std::string run = "#include \"a.h\"\nint run(struct a *v) { return v->n; }\n";
        EXPECT_EQ(uses(run, header), Targets{"a.h:1"}) << behind;
    }
}

} // namespace
