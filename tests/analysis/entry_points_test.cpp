// What starts a program, by the rule of each language: it runs without anybody writing its name, so
// it is marked `implicit` and a rename refuses it. Any other `main` is a function like all others.
#include "analysis/extract/vocabulary.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

struct Main {
    std::string_view language;
    std::string_view source; // which has one `main`
    bool starts;

    friend void PrintTo(const Main& main, std::ostream* out) {
        *out << main.language << ": " << main.source;
    }
};

class EntryPoints : public ::testing::TestWithParam<Main> {};

TEST_P(EntryPoints, StartAProgram) {
    const auto facts = test::extract(GetParam().language, GetParam().source);
    int mains = 0;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto name = facts.str(facts.defs.name[d]);
        if (name == "main" || name == "Main") {
            ++mains;
            EXPECT_EQ((facts.defs.modifiers[d] & extract::modifier::implicit) != 0,
                      GetParam().starts);
        }
    }
    EXPECT_EQ(mains, 1);
}

// "The function shall not be a member function": [basic.start.main].
INSTANTIATE_TEST_SUITE_P(
    Cpp, EntryPoints,
    ::testing::Values(Main{"cpp", "int main();\n", true},
                      Main{"cpp", "extern \"C\" {\nint main(int c, char** v) { return 0; }\n}\n",
                           true},
                      Main{"cpp", "struct Worker { void main(); };\n", false},
                      Main{"cpp", "template <class T> class Worker { void main() {} };\n", false},
                      Main{"cpp", "union Worker { void main(); };\n", false},
                      Main{"cpp", "void Worker::main() {}\n", false}));

// "A `void` result, and `public`, `protected` or package access": JLS 25, 12.1.4.
INSTANTIATE_TEST_SUITE_P(
    Java, EntryPoints,
    ::testing::Values(
        Main{"java", "class A { public static void main(String[] args) {} }\n", true},
        Main{"java", "class A { @Deprecated protected static void main(String args[]) {} }\n",
             true},
        Main{"java", "class A { static void main(final java.lang.String... args) {} }\n", true},
        Main{"java", "class A { void main() {} }\n", true},
        Main{"java", "class A { @Note(\"private\") public void main() {} }\n", true},
        Main{"java", "class A { @Note(\"not private here\") public void main() {} }\n", true},
        Main{"java", "class A { @Note(\"a \\\" private\") public void main() {} }\n", true},
        Main{"java", "class A { @Note(\"here\") @Note(\"\") private void main() {} }\n", false},
        Main{"java", "class A { public /* private */ static void main() {} }\n", true},
        Main{"java", "class A { public // private\n static void main() {} }\n", true},
        Main{"java", "class A { public /** * private **/ static void main() {} }\n", true},
        Main{"java", "class A { @Note(4 / 2) /* here */ private void main() {} }\n", false},
        Main{"java", "class A { @Note(\"/*\") private /* */ void main() {} }\n", false},
        Main{"java", "interface A { default void main() {} }\n", true},
        Main{"java", "class A { private static void main(String[] args) {} }\n", false},
        Main{"java", "class A { private void main() {} }\n", false},
        Main{"java", "class A { @Deprecated private @Note static void main() {} }\n", false},
        Main{"java", "class A { static int main(String[] args) { return 1; } }\n", false},
        Main{"java", "class A { static void main(String arg) {} }\n", false},
        Main{"java", "class A { static void main(String[] args, int n) {} }\n", false},
        Main{"java", "class A { static void main(String[ ] args) {} }\n", true},
        Main{"java", "class A { static void main(String[][] args) {} }\n", false},
        Main{"java", "class A { static void main(String args[][]) {} }\n", false},
        Main{"java", "class A { static void main(String[] args[]) {} }\n", false},
        Main{"java", "class A { static void main(String[]... args) {} }\n", false}));

INSTANTIATE_TEST_SUITE_P(
    Kotlin, EntryPoints,
    ::testing::Values(
        Main{"kotlin", "fun main() {}\n", true},
        Main{"kotlin", "fun main() = runBlocking { }\n", true},
        Main{"kotlin", "fun main(): Unit = runBlocking { }\n", true},
        Main{"kotlin", "fun main(): kotlin.Unit {}\n", true},
        Main{"kotlin", "suspend fun main(args: Array<String>) {}\n", true},
        Main{"kotlin", "fun main(args: kotlin.Array<out String>,) {}\n", true},
        Main{"kotlin", "fun main(args: Array<String> = arrayOf()) {}\n", true},
        Main{"kotlin", "fun main(vararg args: String) {}\n", true},
        Main{"kotlin", "object A { @JvmStatic fun main() {} }\n", true},
        Main{"kotlin", "fun main(args: Array< kotlin.String >) {}\n", true},
        Main{"kotlin", "fun main(args: Array <String>) {}\n", true},
        Main{"kotlin", "object A { @JvmStatic fun main(a: Array <String>) {} }\n", true},
        Main{"kotlin", "object A { @JvmStatic fun main(): Unit {} }\n", true},
        Main{"kotlin", "fun main(): Int = 1\n", false},
        Main{"kotlin", "object A { @JvmStatic fun main(): Int = 1 }\n", false},
        Main{"kotlin", "fun main(n: Int) {}\n", false},
        Main{"kotlin", "fun main(args: Array<NotString>) {}\n", false},
        Main{"kotlin", "fun main(args: Array<List<String>>) {}\n", false},
        Main{"kotlin", "object A { @JvmStatic fun main(a: Array<MyString>) {} }\n", false},
        Main{"kotlin", "fun main(args: Array<Int>) {}\n", false},
        Main{"kotlin", "fun main(args: List<String>) {}\n", false},
        Main{"kotlin", "fun main(args: Array<String>, n: Int) {}\n", false},
        Main{"kotlin", "object A { @JvmStatic fun main(n: Int) {} }\n", false},
        Main{"kotlin", "object A { @Test fun main() {} }\n", false}));

INSTANTIATE_TEST_SUITE_P(
    Scala, EntryPoints,
    ::testing::Values(
        Main{"scala", "object A { def main(args: Array[String]): Unit = {} }\n", true},
        Main{"scala", "object A { def main(a : Array [ java.lang.String ]) { } }\n", true},
        Main{"scala", "object A:\n  def main(args: Array[String]): Unit = ()\n", true},
        Main{"scala", "def main(args: Array[String]): Unit = ()\n", true},
        // `object B extends A`: the one that runs is A's.
        Main{"scala", "trait A { def main(args: Array[String]): Unit = {} }\n", true},
        Main{"scala", "abstract class A { def main(args: Array[String]): Unit = {} }\n", true},
        Main{"scala", "class A { def main(args: Array[String]): Unit = {} }\n", false},
        Main{"scala", "object A { class B { def main(args: Array[String]): Unit = {} } }\n", false},
        Main{"scala", "object A { def go() = { def main(args: Array[String]): Unit = {} } }\n",
             false},
        Main{"scala", "object A { def main(args: Array[Int]): Unit = {} }\n", false},
        Main{"scala", "object A { def main(args: Array[Array[String]]): Unit = {} }\n", false},
        Main{"scala", "object A { def main(args: List[String]): Unit = {} }\n", false}));

// "It must take no arguments". Whether the file is the root of a crate it does not say.
INSTANTIATE_TEST_SUITE_P(
    Rust, EntryPoints,
    ::testing::Values(Main{"rust", "pub fn main() {}\n", true},
                      Main{"rust", "pub(crate) async fn main() -> Result<()> { Ok(()) }\n", true},
                      Main{"rust", "pub fn main(args: TokenStream) -> TokenStream { args }\n",
                           false},
                      Main{"rust", "pub mod till { pub fn main() {} }\n", false}));

// "`Main` must be static", "can have any access modifier" and "can return `void`, `int`, `Task`, or
// `Task<int>`": learn.microsoft.com, Main() and command-line arguments.
INSTANTIATE_TEST_SUITE_P(
    CSharp, EntryPoints,
    ::testing::Values(
        Main{"csharp", "class A { private static int Main() { return 0; } }\n", true},
        Main{"csharp", "class A { static async Task<int> Main(string[] args) { } }\n", true},
        Main{"csharp", "class A { static async System.Threading.Tasks.Task Main() { } }\n", true},
        Main{"csharp", "class A { static async Task < int > Main() { } }\n", true},
        Main{"csharp",
             "class A { static async global::System.Threading.Tasks.Task<int> Main() { } }\n",
             true},
        Main{"csharp", "class A { static void Main(params string[] args) { } }\n", true},
        Main{"csharp", "class A { static void Main(string[ ] args) { } }\n", true},
        Main{"csharp", "class A { static void Main(System.String[] args) { } }\n", true},
        Main{"csharp", "class A { static void Main(global::System.String[] args) { } }\n", true},
        Main{"csharp", "class A { static void Main(Kit.String[] args) { } }\n", false},
        Main{"csharp", "class A { static void Main(int n) { } }\n", false},
        Main{"csharp", "class A { static void Main(string[,] args) { } }\n", false},
        Main{"csharp", "class A { static void Main(string[][] args) { } }\n", false},
        Main{"csharp", "class A { static void Main(string[] args, int n) { } }\n", false},
        Main{"csharp", "class A { static void Main<T>() { } }\n", false},
        Main{"csharp", "class A { static void Main<T>(string[] args) { } }\n", false},
        Main{"csharp", "class A { static bool Main() { return true; } }\n", false},
        Main{"csharp", "class A { void Main() { } }\n", false}));

INSTANTIATE_TEST_SUITE_P(
    Swift, EntryPoints,
    ::testing::Values(
        Main{"swift", "@main\nstruct A {\n  static func main() async throws {}\n}\n", true},
        Main{"swift", "@main\nenum A {\n  static func main() {}\n}\n", true},
        Main{"swift", "@main\nfinal class A {\n  public class func main() {}\n}\n", true},
        Main{"swift", "@main\nstruct A {}\nextension A {\n  static func main() {}\n}\n", true},
        Main{"swift", "extension A {\n  static func main() async {}\n}\n", true},
        Main{"swift", "extension A {\n  func main() {}\n}\n", false},
        Main{"swift", "extension A {\n  static func main(_ n: Int) {}\n}\n", false},
        Main{"swift", "@main\nstruct A {\n  func main() {}\n}\n", false},
        Main{"swift", "@main\nstruct A {\n  static func main(_ n: Int) {}\n}\n", false},
        Main{"swift", "struct A {\n  static func main() {}\n}\n", false}));

} // namespace
