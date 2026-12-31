// Whose member `x->f` is in C: the struct of its declared type, looked up as C
// spells it. `struct node` and the typedef `node` are two names, in the hint as in
// the source (extract::kTag).
#include "cpp_targets.hpp"
#include "edge_cases.hpp"
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::test;

/// `run` in main.c, the rest beside it.
Targets uses(const std::string& main, Files others = {}, const std::string& from = "run") {
    others["main.c"] = main;
    return targets(others, "main.c:" + from);
}

/// What `run` in main.c has to `member`: "certain", "candidate" or "none" (edge_cases.hpp). A file
/// that a cache gives has a surface without its reads (facts_source.hpp), and says the same.
std::string read_of(const Files& files, const std::string& member) {
    const EdgeCase asked{"", files, "main.c:run", member, "whatever it is"};
    ulsp::analysis::graph::CodeGraph cached{ulsp::analysis::parse::LanguageRegistry::builtin()};
    ExtractedFiles extracted;
    for (const auto& [path, text] : files) {
        auto facts = extracted.of(path, text, *detect(path, text));
        cached.upsert(path, std::make_shared<const CachedFacts>(std::move(facts)));
    }
    cached.settle();
    const auto out = edge(asked);
    EXPECT_EQ(edge(asked, cached), out) << member;
    return out;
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
    EXPECT_EQ(through("typedef struct { struct in *i; } out_t;\n"), (Targets{"a.h:2", "b.h:1"}));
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

    // Targets has no mark for a single guess.
    const auto proof = [&](const std::string& run, const std::string& field) {
        return read_of({{"main.c", types + run}}, "main.c:" + field);
    };
    EXPECT_EQ(proof(its_name, "node.n"), "certain");
    EXPECT_EQ(proof(local, "node.n"), "certain");
    EXPECT_EQ(proof(of_other, "other.n"), "certain");
    EXPECT_EQ(proof(of_other, "node.n"), "none");
}

// redis: `static struct config { int bigkeys; } config;`, and `parseOptions`, an `else if` for each
// of its sixty options.
TEST(CReceivers, AVariableDeclaredWithItsStructHasIt) {
    std::string branches;
    for (int option = 0; option < 60; ++option) {
        branches += "  else if (a == " + std::to_string(option) + ") { a = 0; }\n";
    }
    const auto chain = [&](const std::string& parameters, const std::string& last) {
        return "int run(" + parameters + ") {\n  if (a < 0) { a = 0; }\n" + branches +
               "  else { return " + last + "; }\n  return 0;\n}\n";
    };
    const std::string other = "struct other { int bigkeys; };\n";
    for (const std::string tag : {"config", "settings"}) {
        const auto of = other + "static struct " + tag + " {\n  int bigkeys;\n} config;\n";
        const Files near{{"main.c", of + "int run(void) { return config.bigkeys; }\n"}};
        const Files far{{"main.c", of + chain("int a", "config.bigkeys")}};
        EXPECT_EQ(read_of(near, "main.c:" + tag + ".bigkeys"), "certain") << tag;
        EXPECT_EQ(read_of(far, "main.c:" + tag + ".bigkeys"), "certain") << tag;
        EXPECT_EQ(read_of(far, "main.c:other.bigkeys"), "none") << tag;
    }
    // A parameter at the end of such a chain has its type as well.
    const Files given{{"main.c", other + "struct mine { int bigkeys; };\n" +
                                     chain("struct mine *m, int a", "m->bigkeys")}};
    EXPECT_EQ(read_of(given, "main.c:mine.bigkeys"), "certain");
}

// redis: `client->user->name`, where `user` is a struct without a tag.
TEST(CReceivers, AFieldNamedAsItsTypeHasIt) {
    const auto with = [](const std::string& type, const std::string& run) {
        return Files{{"server.h", "typedef struct {\n  int name;\n} " + type +
                                      ";\ntypedef struct client {\n  int id;\n  " + type +
                                      " *user;\n} client;\nstruct other { int name; };\n"},
                     {"main.c", "#include \"server.h\"\nint run(" + run + "\n"}};
    };
    for (const std::string type : {"user", "account"}) {
        for (const std::string run :
             {"int id) { client *client = find(id); return client->user->name; }",
              "client *c) { return c->user->name; }"}) {
            const auto files = with(type, run);
            EXPECT_EQ(read_of(files, "server.h:" + type + ".name"), "certain") << type << run;
            EXPECT_EQ(read_of(files, "server.h:other.name"), "none") << type << run;
        }
    }
}

// neovim: `typedef struct proc Proc;` and a `Proc *proc`, called as the tag.
TEST(CReceivers, AVariableNamedAsTheTagHasItsTypedef) {
    const std::string header = "typedef struct proc Proc;\nstruct proc {\n  int argv;\n};\n"
                               "typedef struct {\n  int argv;\n} other;\n";
    const auto of = [&](const std::string& run) {
        return Files{{"defs.h", header}, {"main.c", "#include \"defs.h\"\nint run(" + run + "\n"}};
    };
    for (const std::string run : {"Proc *proc) { return proc->argv; }",
                                  "void *data) { Proc *proc = data; return proc->argv; }"}) {
        EXPECT_EQ(read_of(of(run), "defs.h:proc.argv"), "certain") << run;
    }
    const auto unlike = of("other *proc) { return proc->argv; }");
    EXPECT_EQ(read_of(unlike, "defs.h:other.argv"), "certain");
    EXPECT_EQ(read_of(unlike, "defs.h:proc.argv"), "none");
}

// neovim: `chan->stream.proc.in`, where `stream` is a union that is written out as the field's
// type. It is no `struct stream`, whose `uv` is another one.
TEST(CReceivers, AStructWrittenInPlaceHasItsOwnMembers) {
    const std::string types = "struct stream { int uv; };\n"
                              "typedef struct proc { int in; } Proc;\n"
                              "struct other { int in; int deep; int an; int (*go)(int); };\n"
                              "struct chan {\n"
                              "  union {\n    Proc proc;\n    int uv;\n"
                              "    struct { int deep; } far;\n  } stream;\n"
                              "  union { int an; struct { int deep; } un; };\n"
                              "  struct { int (*go)(int); } ops;\n};\n";

    struct Read {
        const char* what;
        const char* member;
        const char* unlike;
    };

    for (const auto& [what, member, unlike] :
         {Read{"c->stream.proc.in", "proc.in", "other.in"},
          Read{"c->stream.proc", "chan.stream.proc", "proc"},
          Read{"c->stream.uv", "chan.stream.uv", "stream.uv"},
          Read{"c->stream.far.deep", "chan.stream.far.deep", "chan.un.deep"},
          Read{"c->un.deep", "chan.un.deep", "chan.stream.far.deep"},
          Read{"c->an", "chan.an", "other.an"}, Read{"c->ops.go(1)", "chan.ops.go", "other.go"}}) {
        const auto run = std::string("int run(struct chan *c) { return ") + what + "; }\n";
        const Files own{{"main.c", types + run}};
        const Files read{{"chan.h", types}, {"main.c", "#include \"chan.h\"\n" + run}};
        EXPECT_EQ(read_of(own, std::string("main.c:") + member), "certain") << what;
        EXPECT_EQ(read_of(own, std::string("main.c:") + unlike), "none") << what;
        EXPECT_EQ(read_of(read, std::string("chan.h:") + member), "certain") << what;
        EXPECT_EQ(read_of(read, std::string("chan.h:") + unlike), "none") << what;
    }
}

// redis: `server.port` of a header's `extern struct server server;`.
TEST(CReceivers, AVariableOfAHeaderHasTheTypeItIsDeclaredWith) {
    const std::string types = "struct unit { int port; };\nstruct other { int port; };\n"
                              "struct main { struct unit *unit; int port; };\n";
    const auto files = [&](const std::string& declared, const std::string& run) {
        return Files{{"it.h", types + declared + "\n"},
                     {"main.c", "#include \"it.h\"\nint run(" + run + "\n"}};
    };
    const std::string it = "extern struct main it;";
    EXPECT_EQ(read_of(files(it, "void) { return it.port; }"), "it.h:main.port"), "certain");
    EXPECT_EQ(read_of(files(it, "void) { return it.unit->port; }"), "it.h:unit.port"), "certain");
    EXPECT_EQ(read_of(files(it, "void) { return it.unit->port; }"), "it.h:other.port"), "none");
    EXPECT_EQ(read_of(files("extern struct { struct unit u; } it;", "void) { return it.u.port; }"),
                      "it.h:unit.port"),
              "certain");
    // neovim: what a macro of its own starts it with.
    EXPECT_EQ(read_of(files("#define INIT(...)\nextern struct main it INIT( = { 0, 0 });",
                            "void) { return it.port; }"),
                      "it.h:main.port"),
              "certain");
    // Another variable of the name, one that a macro makes, and one of two that the build chooses.
    for (const auto& [declared, run] : std::map<std::string, std::string>{
             {it, "struct far *it) { return it->port; }"},
             {it + "\n#define it (*far())", "void) { return it.port; }"},
             {"#ifdef A\n" + it + "\n#else\nextern struct other it;\n#endif",
              "void) { return it.port; }"}}) {
        EXPECT_NE(read_of(files(declared, run), "it.h:main.port"), "certain") << declared << run;
        EXPECT_NE(read_of(files(declared, run), "it.h:other.port"), "certain") << declared << run;
    }
}

/// `run` in main.c with `it`, a `struct main`, that a header declares, and one that main.c does:
/// what it has to a `member` of the first, then of the second.
std::vector<std::string> with_it(const std::string& run, const std::string& member) {
    const std::string types = "struct unit { int port; };\n"
                              "struct main { struct unit *unit; int port; };\n"
                              "#define EACH(v, l) for (struct far *v = l; v; v = v->next)\n";
    return {read_of({{"it.h", types + "extern struct main it;\n"},
                     {"main.c", "#include \"it.h\"\nint run(" + run + "\n"}},
                    "it.h:" + member),
            read_of({{"main.c", types + "struct main it;\nint run(" + run + "\n"}},
                    "main.c:" + member)};
}

// enet writes `peer -> state` all through, and a long line is broken before its `.`.
TEST(CReceivers, BlanksAroundADotLeaveTheVariable) {
    const std::vector<std::string> both{"certain", "certain"};
    for (const std::string run :
         {"void) { return it.  port; }", "void) { return it . port; }",
          "void) { return it\n.port; }", "void) { return it.unit->port + it .port; }"}) {
        EXPECT_EQ(with_it(run, "main.port"), both) << run;
    }
    for (const std::string run :
         {"void) { return it.unit  ->  port; }", "void) { return it.unit\n->port; }"}) {
        EXPECT_EQ(with_it(run, "unit.port"), both) << run;
    }
    // The name right before is the file's, and this one the function's. Known limit: as far away
    // as another one of it can stand, nobody says that it is none; nor is a chain read past blanks.
    for (const std::string run :
         {"void) { use(it);void*it;it->port = 1; }", "void) { use(it.unit);void*it;it->port = 1; }",
          "void) { return it .unit->port; }"}) {
        for (const auto& said : with_it(run, "main.port")) {
            EXPECT_NE(said, "certain") << run;
        }
    }
    // Of a variable that the same file declares its text says the type.
    const auto far = with_it("void) { return it    ->port; }", "main.port");
    EXPECT_NE(far.front(), "certain");
    EXPECT_EQ(far.back(), "certain");
}

// Whoever knows its type or not: from where it is declared to the end of its block, it is meant.
TEST(CReceivers, ANameThatTheFunctionBindsIsNoVariableOfTheFile) {
    for (const std::string run :
         {"struct far *it) { return it->port; }", "far_t *it) { return it->unit->port; }",
          "void *it) { return it->port; }", "int a, int it) { return it->port; }",
          "it) far_t *it; { return it->port; }",
          "void) { struct far *it = get(); return it->port; }",
          "void) { struct far a, *it = get(); return it->unit->port; }",
          "void) { typeof(get()) it = get(); return it->port; }",
          "void) { static struct far *it; it->port = 1; return 0; }",
          "void) { auto it = get(); return it->port; }",
          "void) { auto it = get(); return it->unit->port; }",
          "void) { for (struct far *it = get(); it; it = it->next) { use(it->port); } }",
          "int a) { if (a) { struct far *it = get(); use(it->port); } return 0; }",
          "void) { use(it); { void *it; it->port = 1; } return 0; }",
          "void) { return ({ struct far *it = get(); it->port; }); }"}) {
        for (const std::string member : {"main.port", "unit.port"}) {
            for (const auto& said : with_it(run, member)) {
                EXPECT_NE(said, "certain") << run << " " << member;
            }
        }
    }
    const std::vector<std::string> both{"certain", "certain"};
    const std::string past = "int a) { if (a) { struct far *it = get(); use(it->port); } ";
    EXPECT_EQ(with_it(past + "return it.port; }", "main.port"), both);
    EXPECT_EQ(with_it("void) { it.unit->port = 1; }", "unit.port"), both);
    // Known limits, all wrong: what a macro declares, what one stands behind, K&R's without a type.
    for (const std::string run : {"void) { EACH(it, get()) { use(it->port); } }",
                                  "void) { auto it UNUSED = get(); return it->port; }",
                                  "void) { static it = get(); return it->port; }"}) {
        EXPECT_EQ(with_it(run, "main.port"), both) << run;
    }
}

// redis: deps/tre/tests reads deps/tre/lib/tre-internal.h by an `-I` that only the Makefile says.
TEST(CReceivers, AHeaderNobodyFoundHasTheTypeThatNoOtherFileHas) {
    const std::string header = "typedef struct tnfa tre_t;\nstruct tnfa {\n  int literal;\n};\n";
    const std::string run = "int run(void) { tre_t *tnfa = get(); return tnfa->literal; }\n";
    const std::string included = "#include \"internal.h\"\n";
    const auto read = [&](const std::string& main, Files others) {
        others["lib/internal.h"] = header;
        others["tests/main.c"] = main;
        return edge(
            {"", others, "tests/main.c:run", "lib/internal.h:tnfa.literal", "whatever it is"});
    };
    EXPECT_EQ(read(included + run, {}), "certain");
    EXPECT_EQ(read(included + "int run(struct tnfa *t) { return t->literal; }\n", {}), "certain");
    EXPECT_NE(read(run, {}), "certain") << "nothing says that it is read";
    EXPECT_NE(read(included + run, {{"src/tre.h", "typedef struct far tre_t;\n"}}), "certain")
        << "one of two";
    // `tnfa` is the name of a variable, and says nothing of what it is.
    EXPECT_NE(read(included + "int run(void) { far_t *tnfa = get(); return tnfa->literal; }\n",
                   {{"src/far.h", "typedef struct { int literal; } far_t;\n"}}),
              "certain");
}

// Known limits: a typedef that a pointer alone has, read in another file, and an element of a
// pointer.
TEST(CReceivers, WhatNoFactSaysIsAGuess) {
    const Files pointer{{"it.h", "typedef struct {\n  int n;\n} *ref;\n"},
                        {"main.c", "#include \"it.h\"\nint run(ref r) { return r->n; }\n"}};
    EXPECT_EQ(read_of(pointer, "it.h:n"), "candidate");
    const Files element{{"main.c", "struct a { int n; };\nstruct b { int n; };\n"
                                   "int run(struct a **all) { return all[1]->n; }\n"}};
    EXPECT_EQ(read_of(element, "main.c:a.n"), "candidate");
}

TEST(CReceivers, APrototypeLeavesTheParametersTheirTypes) {
    const std::string types = "typedef struct { int n; } mine;\nstruct other { int n; };\n";
    const Files files{{"main.c", types + "static int run(const mine *m);\n"
                                         "static int run(const mine *m) { return m->n; }\n"}};
    EXPECT_EQ(read_of(files, "main.c:mine.n"), "certain");
    EXPECT_EQ(read_of(files, "main.c:other.n"), "none");
}

// `self` is what somebody called a parameter, and `dims` a field of it.
TEST(CReceivers, AFieldOfSelfIsNoVariableOfTheFile) {
    const Files files{{"main.c", "struct size { int side; };\nstatic struct size dims;\n"
                                 "int run(struct far *self) { return self->dims.side; }\n"}};
    EXPECT_EQ(read_of(files, "main.c:size.side"), "candidate");
    EXPECT_EQ(read_of(files, "main.c:dims"), "none");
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

// What the edges of main.c rest on is written in files that it only includes.
TEST(CReceivers, ASaveOfTheHeaderIsSeen) {
    const std::string types = "struct a { int n; };\nstruct b { int n; };\n";
    const std::string read = "#include \"it.h\"\n";
    const std::string alone = "typedef struct { int n; } T;\n";
    for (const auto& save : std::vector<Save>{
             {"the type of a variable",
              {{"it.h", types + "extern struct a it;\n"},
               {"main.c", read + "int run(void) { return it.n; }\n"}},
              {{"it.h", types + "extern struct b it;\n"}}},
             {"the variable comes",
              {{"it.h", types}, {"main.c", read + "int run(void) { return it.n; }\n"}},
              {{"it.h", types + "extern struct b it;\n"}}},
             {"the variable goes",
              {{"it.h", types + "extern struct b it;\n"},
               {"main.c", read + "int run(void) { return it.n; }\n"}},
              {{"it.h", types}}},
             {"another header brings it",
              {{"it.h", types + "#include \"far.h\"\n"},
               {"far.h", "int far;\n"},
               {"main.c", read + "int run(void) { return it.n; }\n"}},
              {{"far.h", "extern struct b it;\n"}}},
             {"a macro takes its place",
              {{"it.h", types + "extern struct b it;\n"},
               {"main.c", read + "int run(void) { return it.n; }\n"}},
              {{"it.h", types + "extern struct b it;\n#define it (*far())\n"}}},
             {"the type of a field in a struct without a tag",
              {{"it.h", types + "struct s { struct { struct a *x; } in; };\n"},
               {"main.c", read + "int run(struct s *s) { return s->in.x->n; }\n"}},
              {{"it.h", types + "struct s { struct { struct b *x; } in; };\n"}}},
             {"a second type of a name",
              {{"lib/it.h", alone}, {"tests/main.c", read + "int run(T *t) { return t->n; }\n"}},
              {{"src/other.h", alone}}}}) {
        SCOPED_TRACE(save.name);
        leaves_what_a_fresh_graph_says(save, Start::extracted);
        leaves_what_a_fresh_graph_says(save, Start::restored);
    }
}

TEST(CReceivers, AStructWithAVariableBehindItIsFoundByItsTag) {
    for (const std::string behind : {"", " box", " *box, boxes[2]", " MARK"}) {
        const Files header{{"a.h", "struct a { int n; }" + behind + ";\n"}};
        const std::string run = "#include \"a.h\"\nint run(struct a *v) { return v->n; }\n";
        EXPECT_EQ(uses(run, header), Targets{"a.h:1"}) << behind;
    }
}

} // namespace
