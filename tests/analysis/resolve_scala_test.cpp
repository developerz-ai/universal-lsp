// What a name means in Scala: by the package a file is in and what it imports, never by a
// class called the same elsewhere. Each case stands for a place in apache/spark.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

/// The edges out of the file `from` that are of code, as `Use.run -calls[resolved]-> a.scala:f`.
Lines out_of(const Files& files, const std::string& from) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Lines out;
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(from) && e.find("-contains[") == std::string::npos) {
            const auto rest = e.substr(from.size());
            out.push_back(rest.starts_with(':') ? rest.substr(1) : rest);
        }
    }
    return out;
}

// ml/param/params.scala: a class whose only other constructor calls that of its head.
TEST(ResolveScala, ThisCallsAnotherConstructor) {
    EXPECT_EQ(out_of({{"a.scala", "class Param(val name: String, val low: Int) {\n"
                                  "  def this(name: String) = this(name, 0)\n}\n"}},
                     "a.scala"),
              Lines{"Param.this -calls[resolved]-> a.scala:Param"});
    const auto three =
        out_of({{"a.scala", "class Param(name: String, doc: String, low: Int) {\n"
                            "  def this(name: String, doc: String) = this(name, doc, 0)\n"
                            "  def this(name: String) = this(name, \"\")\n}\n"
                            "class Plain {\n  def this(name: String) = { this(); run() }\n"
                            "  def run(): Unit = {}\n}\n"}},
               "a.scala");
    EXPECT_EQ(three, (Lines{"Param.this -calls[resolved]-> a.scala:Param",
                            "Param.this -calls[resolved]-> a.scala:Param.this",
                            "Plain.this -calls[resolved]-> a.scala:Plain",
                            "Plain.this -calls[resolved]-> a.scala:Plain.run"}));
}

} // namespace
