#include "index/mutation_safety.hpp"
#include "mutation_safety.hpp"

namespace ulsp::test {
namespace {

TEST_F(MutationSafety, GodotReady) {
    check({{"panel.gd", "extends Node\nfunc _ready():\n\tpass\n"}}, "_ready", "panel.gd:2",
          "runtime hook");
}

TEST_F(MutationSafety, GodotReadyDestination) {
    check({{"panel.gd", "extends Node\nfunc setup():\n\tpass\n"}}, "setup", "panel.gd:2",
          "runtime hook", "_ready", {}, false);
}

TEST_F(MutationSafety, GodotOrdinaryReady) {
    check({{"panel.gd", "extends Node\nstatic func _ready(x):\n\treturn x\n"}}, "_ready",
          "panel.gd:2", {}, "setup",
          {{"panel.gd", "extends Node\nstatic func setup(x):\n\treturn x\n"}}, false);
}

TEST_F(MutationSafety, ElixirInit) {
    check(
        {{"server.ex", "defmodule Server do\n  use GenServer\n  def init(x), do: {:ok, x}\nend\n"}},
        "init", "server.ex:3", "runtime hook");
}

TEST_F(MutationSafety, ElixirHandleCall) {
    check({{"server.ex", "defmodule Server do\n  @behaviour GenServer\n"
                         "  def handle_call(x, _from, s), do: {:reply, x, s}\nend\n"}},
          "handle_call", "server.ex:3", "runtime hook");
}

// A text that gives the function another name takes this one away, as a deletion does.
TEST_F(MutationSafety, ATextOfAnotherNameTakesTheHookAway) {
    const Files files{
        {"server.ex", "defmodule Server do\n  use GenServer\n  def init(x), do: {:ok, x}\nend\n"}};
    ASSERT_NO_FATAL_FAILURE(prepare(files));
    for (const std::string op : {"replace_body", "replace_signature"}) {
        for (const std::string apply : {"", R"(,"apply":true)"}) {
            const auto text = op == "replace_body" ? "def setup(x), do: {:ok, x}" : "def setup(x)";
            const auto r = call("edit_symbol", R"({"handle":"server.ex:Server.init","op":")" + op +
                                                   R"(","text":")" + text + "\"" + apply + "}");
            EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
            EXPECT_NE(r.text.find("runtime hook"), std::string::npos) << r.text;
            EXPECT_EQ(bytes(), files);
        }
    }
    const auto kept =
        call("edit_symbol", R"({"handle":"server.ex:Server.init","op":"replace_body",)"
                            R"("text":"def init(x), do: {:ok, [x]}","apply":true})");
    EXPECT_TRUE(kept.text.starts_with("status: applied\n")) << kept.text;
}

TEST_F(MutationSafety, ElixirOrdinaryInit) {
    check({{"helper.ex", "defmodule Helper do\n  def init(x), do: x\nend\n"}}, "init",
          "helper.ex:2", {}, "setup",
          {{"helper.ex", "defmodule Helper do\n  def setup(x), do: x\nend\n"}}, false);
}

TEST_F(MutationSafety, ElixirInitDestination) {
    check({{"server.ex", "defmodule Server do\n  use GenServer\n"
                         "  def setup({x, y}), do: {:ok, {x, y}}\nend\n"}},
          "setup", "server.ex:3", "runtime hook", "init", {}, false);
}

TEST_F(MutationSafety, ErlangInit) {
    check({{"server.erl", "-module(server).\n-behaviour(gen_server).\ninit(X) -> {ok, X}.\n"}},
          "init", "server.erl:3", "runtime hook");
}

TEST_F(MutationSafety, ErlangHandleCall) {
    check({{"server.erl", "-module(server).\n-behavior(gen_server).\n"
                          "handle_call(X, _From, S) -> {reply, X, S}.\n"}},
          "handle_call", "server.erl:3", "runtime hook");
}

TEST_F(MutationSafety, ErlangOrdinaryHandleCall) {
    check({{"helper.erl", "-module(helper).\nhandle_call(X) -> X.\n"}}, "handle_call",
          "helper.erl:2", {}, "setup", {{"helper.erl", "-module(helper).\nsetup(X) -> X.\n"}},
          false);
}

TEST_F(MutationSafety, ErlangHandleCallDestination) {
    check({{"server.erl", "-module(server).\n-behaviour(gen_server).\n"
                          "setup({X, Y}, _From, S) -> {reply, {X, Y}, S}.\n"}},
          "setup", "server.erl:3", "runtime hook", "handle_call", {}, false);
}

TEST_F(MutationSafety, HaskellInstanceMethod) {
    check({{"Till.hs", "module Till where\ndata Till = Till\ninstance Show Till where\n"
                       "    show Till = \"till\"\n"}},
          "show", "Till.hs:4", "runtime hook");
}

TEST_F(MutationSafety, HaskellOrdinaryShow) {
    check({{"Till.hs", "module Till where\nshow x = x\n"}}, "show", "Till.hs:2", {}, "display",
          {{"Till.hs", "module Till where\ndisplay x = x\n"}}, false);
}

TEST_F(MutationSafety, SwiftDescription) {
    check({{"Till.swift", "struct Till: CustomStringConvertible {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftInheritedDescription) {
    check({{"Till.swift", "protocol Named: CustomStringConvertible {}\n"
                          "struct Till: Named {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:3", "runtime hook");
}

TEST_F(MutationSafety, SwiftCrossFileInheritedDescription) {
    check({{"Named.swift", "protocol Named: CustomStringConvertible {}\n"},
           {"Till.swift", "struct Till: Named {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftInheritedDescriptionDestination) {
    check({{"Named.swift", "protocol Named: CustomStringConvertible {}\n"},
           {"Till.swift", "struct Till: Named {\n"
                          "    var detail: String { \"till\" }\n}\n"}},
          "detail", "Till.swift:2", "runtime hook", "description", {}, false);
}

TEST_F(MutationSafety, SwiftUnknownSupertypeDescription) {
    check({{"Till.swift", "struct Till: ExternalProtocol {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftIndirectExtensionDescription) {
    check({{"Named.swift", "protocol Named: CustomStringConvertible {}\n"
                           "extension Till: Named {}\n"},
           {"Till.swift", "struct Till {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftIndirectExtensionDescriptionDestination) {
    check({{"Named.swift", "protocol Named: CustomStringConvertible {}\n"
                           "extension Till: Named {}\n"},
           {"Till.swift", "struct Till {\n"
                          "    var detail: String { \"till\" }\n}\n"}},
          "detail", "Till.swift:2", "runtime hook", "description", {}, false);
}

TEST_F(MutationSafety, SwiftUnrelatedInheritedDescription) {
    const std::string prefix = "protocol Named: CustomStringConvertible {}\n"
                               "struct Other: Named {}\nstruct Till {\n";
    check({{"Till.swift", prefix + "    var description = 0\n}\n"}}, "description", "Till.swift:4",
          {}, "detail", {{"Till.swift", prefix + "    var detail = 0\n}\n"}}, false);
}

TEST_F(MutationSafety, SwiftOrdinaryDescription) {
    check({{"Till.swift", "struct Till {\n    var description = 0\n}\n"}}, "description",
          "Till.swift:2", {}, "detail", {{"Till.swift", "struct Till {\n    var detail = 0\n}\n"}},
          false);
}

TEST_F(MutationSafety, SwiftInitDestination) {
    check({{"Till.swift", "struct Till {\n    func setup() {}\n}\n"}}, "setup", "Till.swift:2",
          "a word of the language itself", "init", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, RPrintMethod) {
    check({{"till.R", "print.till <- function(x, ...) { invisible(x) }\n"}}, "print.till",
          "till.R:1", "runtime hook");
}

TEST_F(MutationSafety, ROrdinaryPrintSpelling) {
    check({{"till.R", "print.till <- 1\n"}}, "print.till", "till.R:1", {}, "detail",
          {{"till.R", "detail <- 1\n"}}, false);
}

TEST_F(MutationSafety, ZigBuild) {
    check({{"build.zig", "const std = @import(\"std\");\n"
                         "pub fn build(b: *std.Build) void { _ = b; }\n"}},
          "build", "build.zig:2", "runtime hook");
}

TEST_F(MutationSafety, ZigOrdinaryBuild) {
    check({{"till.zig", "pub fn build() void {}\n"}}, "build", "till.zig:1", {}, "setup",
          {{"till.zig", "pub fn setup() void {}\n"}}, false);
}

TEST_F(MutationSafety, JavaReadObject) {
    check({{"Till.java", "class Till implements java.io.Serializable {\n"
                         "    private void readObject(java.io.ObjectInputStream in) {}\n}\n"}},
          "readObject", "Till.java:2", "runtime hook");
}

TEST_F(MutationSafety, JavaIndirectSerializable) {
    check({{"Till.java", "class Till implements Snapshot {\n"
                         "    private void readObject(java.io.ObjectInputStream in) {}\n}\n"},
           {"Snapshot.java", "interface Snapshot extends java.io.Serializable {}\n"}},
          "readObject", "Till.java:2", "runtime hook");
}

TEST_F(MutationSafety, JavaIndirectSerializableDestination) {
    check({{"Till.java", "class Till implements Snapshot {\n"
                         "    private void load(java.io.ObjectInputStream in) {}\n}\n"},
           {"Snapshot.java", "interface Snapshot extends java.io.Serializable {}\n"}},
          "load", "Till.java:2", "runtime hook", "readObject", {}, false);
}

TEST_F(MutationSafety, SwiftExtensionConformance) {
    check({{"Till.swift", "struct Till {\n    var description: String { \"till\" }\n}\n"
                          "extension Till: CustomStringConvertible {}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftCrossFileConformance) {
    check({{"Till.swift", "struct Till {\n    var description: String { \"till\" }\n}\n"},
           {"Display.swift", "extension Till: CustomStringConvertible {}\n"}},
          "description", "Till.swift:2", "runtime hook");
}

TEST_F(MutationSafety, SwiftCrossFileConformanceDestination) {
    check({{"Till.swift", "struct Till {\n    var detail: String { \"till\" }\n}\n"},
           {"Display.swift", "extension Till: CustomStringConvertible {}\n"}},
          "detail", "Till.swift:2", "runtime hook", "description", {}, false);
}

TEST_F(MutationSafety, JavaOrdinaryReadObject) {
    check({{"Till.java", "class Till {\n    void readObject(int x) {}\n}\n"}}, "readObject",
          "Till.java:2", {}, "load", {{"Till.java", "class Till {\n    void load(int x) {}\n}\n"}},
          false);
}

TEST_F(MutationSafety, JavaReadObjectDestination) {
    check({{"Till.java", "class Till implements java.io.Serializable {\n"
                         "    private void load(java.io.ObjectInputStream in) {}\n}\n"}},
          "load", "Till.java:2", "runtime hook", "readObject", {}, false);
}

TEST_F(MutationSafety, TypescriptConstructorDestination) {
    check({{"till.ts", "export class Till {\n    setup() {}\n}\n"}}, "setup", "till.ts:2",
          "constructor of Till", "constructor", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, TypescriptOrdinaryConstructorDestination) {
    check({{"till.ts", "export function setup() {}\n"}}, "setup", "till.ts:1", {}, "constructor",
          {{"till.ts", "export function constructor() {}\n"}}, false);
}

TEST_F(MutationSafety, GodotSpacedReady) {
    check({{"panel.gd", "extends Node\nfunc _ready ( ):\n\tpass\n"}}, "_ready", "panel.gd:2",
          "runtime hook");
}

TEST_F(MutationSafety, GodotSpacedReadyDestination) {
    check({{"panel.gd", "extends Node\nfunc setup ( ):\n\tpass\n"}}, "setup", "panel.gd:2",
          "runtime hook", "_ready", {}, false);
}

TEST_F(MutationSafety, GodotSpacedOrdinaryReadyDestination) {
    check({{"panel.gd", "extends Node\nfunc setup (x):\n\treturn x\n"}}, "setup", "panel.gd:2", {},
          "_ready", {{"panel.gd", "extends Node\nfunc _ready (x):\n\treturn x\n"}}, false);
}

TEST_F(MutationSafety, SwiftMultilineDescription) {
    check({{"Till.swift", "struct Till:\n    CustomStringConvertible {\n"
                          "    var description: String { \"till\" }\n}\n"}},
          "description", "Till.swift:3", "runtime hook");
}

TEST_F(MutationSafety, SwiftMultilineDescriptionDestination) {
    check({{"Till.swift", "struct Till:\n    CustomStringConvertible {\n"
                          "    var detail: String { \"till\" }\n}\n"}},
          "detail", "Till.swift:3", "runtime hook", "description", {}, false);
}

TEST_F(MutationSafety, SwiftOrdinaryDescriptionDestination) {
    check({{"Till.swift", "struct Till {\n    var detail = 0\n}\n"}}, "detail", "Till.swift:2", {},
          "description", {{"Till.swift", "struct Till {\n    var description = 0\n}\n"}}, false);
}

TEST_F(MutationSafety, RSpacedPrintMethod) {
    check({{"till.R", "print.till <- function (x, ...) { invisible(x) }\n"}}, "print.till",
          "till.R:1", "runtime hook");
}

TEST_F(MutationSafety, RMultilinePrintMethod) {
    check({{"till.R", "print.till <-\n    function (x, ...) { invisible(x) }\n"}}, "print.till",
          "till.R:1", "runtime hook");
}

TEST_F(MutationSafety, RSpacedPrintMethodDestination) {
    const std::string text = "detail <- function (x, ...) { invisible(x) }\n";
    fs::remove_all(repo());
    spit(repo() / "till.R", text);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    const auto& facts = snap->files().front()->extracted->facts();
    const auto* language = snap->languages().find("r");
    ASSERT_NE(language, nullptr);
    ASSERT_EQ(facts.defs.size(), 1U);
    const auto reason =
        indexer::mutation_hook(*language, {facts, 0, "till.R", text}, "print.till", {});
    ASSERT_TRUE(reason);
    EXPECT_NE(reason->reason.find("runtime hook"), std::string::npos);
}

TEST_F(MutationSafety, ROrdinaryPrintSpellingDestination) {
    const std::string text = "detail <- 1\n";
    fs::remove_all(repo());
    spit(repo() / "till.R", text);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    const auto& facts = snap->files().front()->extracted->facts();
    const auto* language = snap->languages().find("r");
    ASSERT_NE(language, nullptr);
    ASSERT_EQ(facts.defs.size(), 1U);
    EXPECT_FALSE(indexer::mutation_hook(*language, {facts, 0, "till.R", text}, "print.till", {}));
}

TEST_F(MutationSafety, JavaMultilineReadObject) {
    check({{"Till.java", "class Till implements\n    java.io.Serializable {\n"
                         "    private void readObject(\n        java.io.ObjectInputStream in\n"
                         "    ) {}\n}\n"}},
          "readObject", "Till.java:3", "runtime hook");
}

TEST_F(MutationSafety, JavaMultilineReadObjectDestination) {
    check({{"Till.java", "class Till implements\n    java.io.Serializable {\n"
                         "    private void load(\n        java.io.ObjectInputStream in\n"
                         "    ) {}\n}\n"}},
          "load", "Till.java:3", "runtime hook", "readObject", {}, false);
}

TEST_F(MutationSafety, JavaInheritedReadObject) {
    check({{"Till.java", "class Base implements java.io.Serializable {}\n"
                         "class Till extends Base {\n"
                         "    private void readObject(java.io.ObjectInputStream in) {}\n}\n"}},
          "readObject", "Till.java:3", "runtime hook");
}

TEST_F(MutationSafety, JavaInheritedReadObjectDestination) {
    check({{"Till.java", "class Base implements java.io.Serializable {}\n"
                         "class Till extends Base {\n"
                         "    private void load(java.io.ObjectInputStream in) {}\n}\n"}},
          "load", "Till.java:3", "runtime hook", "readObject", {}, false);
}

TEST_F(MutationSafety, JavaOrdinaryReadObjectDestination) {
    check({{"Till.java",
            "class Till {\n    private void load(java.io.ObjectInputStream in) {}\n}\n"}},
          "load", "Till.java:2", {}, "readObject",
          {{"Till.java",
            "class Till {\n    private void readObject(java.io.ObjectInputStream in) {}\n}\n"}},
          false);
}

TEST_F(MutationSafety, CancelledJavaHookParseRefuses) {
    const std::string text = "class Till {\n    private void load(int x) {}\n}\n";
    fs::remove_all(repo());
    spit(repo() / "Till.java", text);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    const auto& facts = snap->files().front()->extracted->facts();
    const auto* language = snap->languages().find("java");
    ASSERT_NE(language, nullptr);
    std::stop_source cancelled;
    cancelled.request_stop();
    bool checked = false;
    for (std::uint32_t def = 0; def < facts.defs.size(); ++def) {
        if (facts.str(facts.defs.name[def]) == "load") {
            const auto reason = indexer::mutation_hook(*language, {facts, def, "Till.java", text},
                                                       "readObject", cancelled.get_token());
            ASSERT_TRUE(reason);
            EXPECT_NE(reason->reason.find("runtime hook"), std::string::npos);
            checked = true;
        }
    }
    EXPECT_TRUE(checked);
}

// `@available` is the language's own, and makes no `_shown`.
TEST_F(MutationSafety, SwiftAttributeThatIsNoWrapper) {
    const auto with = [](const std::string& name) {
        return "struct Shelf {\n    @available(*, deprecated, message: \"use @State\") var " +
               name + " = false\n    @objc(was) @MainActor var far = 1\n    var _shown = true\n}\n";
    };
    check({{"A.swift", with("old")}}, "old", "A.swift:2", {}, "shown", {{"A.swift", with("shown")}},
          false);
    check(
        {{"A.swift", "struct Shelf {\n    @objc @Clamped var old = 1\n    var _shown = true\n}\n"}},
        "old", "A.swift:2", "a property wrapper would declare", "shown", {}, false);
}

// What a type has and what each value of it has are two names in Swift.
TEST_F(MutationSafety, SwiftStaticBesideWhatAWrapperMakes) {
    const auto made = [](const std::string& name) {
        return "struct Shelf {\n    @State var " + name +
               " = false\n    static var _isShown = true\n}\n";
    };
    check({{"A.swift", made("isOpen")}}, "isOpen", "A.swift:2", {}, "isShown",
          {{"A.swift", made("isShown")}}, false);
    const auto backed = [](const std::string& name) {
        return "struct Shelf {\n    @State var isShown = false\n    static var " + name +
               " = true\n}\n";
    };
    check({{"A.swift", backed("till")}}, "till", "A.swift:3", {}, "_isShown",
          {{"A.swift", backed("_isShown")}}, false);
    check({{"A.swift", "struct Shelf {\n    @State static var isOpen = false\n"
                       "    static var _isShown = true\n}\n"}},
          "isOpen", "A.swift:2", "a property wrapper would declare", "isShown", {}, false);
}

TEST_F(MutationSafety, SwiftStaticBesideAMemberOfTheName) {
    const auto property = [](const std::string& name) {
        return "struct Shelf {\n    var " + name +
               " = 1\n    static var shown = 2\n    func run() -> Int { " + name + " }\n}\n";
    };
    check({{"A.swift", property("old")}}, "old", "A.swift:2", {}, "shown",
          {{"A.swift", property("shown")}}, false);
    const auto method = [](const std::string& name) {
        return "class Desk {\n    func " + name +
               "() -> Int { 1 }\n    class func shut() -> Int { 2 }\n}\n";
    };
    check({{"A.swift", method("open")}}, "open", "A.swift:2", {}, "shut",
          {{"A.swift", method("shut")}}, false);
    check({{"A.swift", "struct Shelf {\n    static var old = 1\n    static var shown = 2\n}\n"}},
          "old", "A.swift:2", "`shown` is something else there too", "shown", {}, false,
          std::nullopt, {}, false, false);
}

// In a method the static one is found first, and no value has it.
TEST_F(MutationSafety, SwiftFunctionBesideAStaticOfTheTypeThatCallsIt) {
    check(
        {{"A.swift", "func open() -> Int { 1 }\nclass Desk {\n    class func shut() -> Int { 2 }\n"
                     "    func run() -> Int { open() }\n}\n"}},
        "open", "A.swift:1", "`shut` is something else there too", "shut", {}, false, std::nullopt,
        {}, false, false);
}

TEST_F(MutationSafety, JavaInheritedOrdinaryReadObjectDestination) {
    check({{"Till.java", "class Till extends Base {\n    private void load(int x) {}\n}\n"}},
          "load", "Till.java:2", {}, "readObject",
          {{"Till.java", "class Till extends Base {\n    private void readObject(int x) {}\n}\n"}},
          false);
}

} // namespace
} // namespace ulsp::test
