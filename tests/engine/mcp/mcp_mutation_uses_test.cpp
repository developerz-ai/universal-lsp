#include "mutation_safety.hpp"

namespace ulsp::test {
namespace {

TEST_F(MutationSafety, IncludedCStatic) {
    check({{"impl.c", "static int fetch(void) { return 1; }\n"},
           {"driver.c", "#include \"impl.c\"\nint run(void) { return fetch(); }\n"}},
          "fetch", "impl.c:1", "driver.c:", "renamed", {}, true, std::nullopt, {}, true);
}

TEST_F(MutationSafety, IncludedCStaticFromCpp) {
    check({{"impl.c", "static int fetch(void) { return 1; }\n"},
           {"driver.cpp", "#include \"impl.c\"\nint run() { return fetch(); }\n"}},
          "fetch", "impl.c:1", "driver.cpp:");
}

TEST_F(MutationSafety, TokenPaste) {
    check({{"macro.c", "int RM_StreamIteratorNextField(void) { return 1; }\n"
                       "#define RM_API(x) RM_ ## x\n"
                       "int run(void) { return RM_API ( StreamIteratorNextField )(); }\n"}},
          "RM_StreamIteratorNextField", "macro.c:1", "token paste");
}

TEST_F(MutationSafety, MacroMember) {
    check({{"macro.cpp", "#define MEMBERS int slot;\n"
                         "struct Till {\n#ifdef GENERATED\n    MEMBERS\n#else\n"
                         "    int slot;\n#endif\n};\nint get(Till& t) { return t.slot; }\n"}},
          "slot", "macro.cpp:6", "macro member");
}

TEST_F(MutationSafety, SwiftProjection) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n"
                          "    var copy: Bool { $isOpen }\n}\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

TEST_F(MutationSafety, SwiftBacking) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n"
                          "    var copy: Bool { _isOpen.wrappedValue }\n}\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

TEST_F(MutationSafety, SwiftState) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @State var isOpen = false\n}\n"}},
          "isOpen", "View.swift:3", "wrapped property");
}

TEST_F(MutationSafety, SwiftBinding) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @Binding var isOpen: Bool\n}\n"}},
          "isOpen", "View.swift:3", "wrapped property");
}

TEST_F(MutationSafety, PythonStub) {
    check({{"main.py", "def load():\n    return 1\n"}, {"main.pyi", "def load() -> int: ...\n"}},
          "load", "main.py:1", "main.pyi:1");
}

TEST_F(MutationSafety, PythonEntryPoint) {
    check({{"main.py", "def load():\n    return 1\n"},
           {"pyproject.toml", "[project.scripts]\nx = \"main:load\"\n"}},
          "load", "main.py:1", "pyproject.toml:2");
}

TEST_F(MutationSafety, PythonPatch) {
    check({{"app.py", "x = 1\n"},
           {"checks.py", "from unittest.mock import patch\n\nwith patch(\"app.x\"):\n    pass\n"}},
          "x", "app.py:1", "checks.py:3");
}

TEST_F(MutationSafety, PythonCast) {
    check({{"app.py", "from typing import cast\nclass Till:\n    pass\n"
                      "def run(x):\n    return cast(\"Till\", x)\n"}},
          "Till", "app.py:2", "app.py:5");
}

TEST_F(MutationSafety, PythonBound) {
    check({{"app.py", "from typing import TypeVar\nclass Till:\n    pass\n"
                      "T = TypeVar(\"T\", bound = \"Till\")\n"}},
          "Till", "app.py:2", "app.py:4");
}

TEST_F(MutationSafety, UnrelatedPythonStubAndString) {
    const Files input{{"app.py", "def load():\n    return 'load'\n"},
                      {"other.pyi", "def load() -> str: ...\n"},
                      {"pyproject.toml", "[project.scripts]\nx = \"other:load\"\n"}};
    auto after = input;
    after.at("app.py") = "def renamed():\n    return 'load'\n";
    auto deleted = input;
    deleted.at("app.py").clear();
    check(input, "load", "app.py:1", {}, "renamed", after, true, std::nullopt, deleted);
}

TEST_F(MutationSafety, UnrelatedTokenPaste) {
    const Files input{{"app.c", "#define OTHER(x) other_ ## x\n"
                                "int fetch(void) { return 1; }\n"}};
    check(input, "fetch", "app.c:2", {}, "renamed",
          {{"app.c", "#define OTHER(x) other_ ## x\nint renamed(void) { return 1; }\n"}}, false);
}

} // namespace
} // namespace ulsp::test
