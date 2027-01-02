// A call that says of which module or object the function is, `maps:get(K, M)`, is none of this
// file's own `get`; one that names the file's own module is.
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class CallsElsewhere : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(CallsElsewhere, AreNotOfThisFile) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase erlang(const char* what, const std::string& text, const std::string& from,
                const std::string& to, const std::string& expected) {
    return {what,
            {{"till.erl", "-module(till).\n-export([get/2]).\nget(K, _) -> K.\n" + text + "\n"}},
            "till.erl" + from,
            "till.erl:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Erlang, CallsElsewhere,
    ::testing::Values(
        erlang("of the library", "all(M) -> maps:get(1, M).", ":all", "get", "candidate"),
        erlang("of what a variable holds", "all(Mod) -> Mod:get(1, 2).", ":all", "get",
               "candidate"),
        erlang("of what a macro says", "all() -> ?STORE:get(1, 2).", ":all", "get", "candidate"),
        erlang("of this module, by its name", "all() -> till:get(1, 2).", ":all", "get", "certain"),
        erlang("of this module, by the macro", "all() -> ?MODULE:get(1, 2).", ":all", "get",
               "certain"),
        erlang("of nothing that is said", "all() -> get(1, 2).", ":all", "get", "certain")));

INSTANTIATE_TEST_SUITE_P(
    ErlangTypes, CallsElsewhere,
    ::testing::Values(
        erlang("in a -spec", "port() -> 1.\n-spec all(port()) -> ok.\nall(_) -> ok.", "", "port",
               "none"),
        erlang("in a -type", "port() -> 1.\n-type side() :: port().", ":side", "port", "none"),
        erlang("in a record", "port() -> 1.\n-record(row, {p :: [port()]}).", ":row.p", "port",
               "none"),
        erlang("what a field of it is at first", "port() -> 1.\n-record(row, {p = port()}).",
               ":row.p", "port", "certain"),
        erlang("the type itself", "-type side() :: integer().\n-type both() :: {side(), side()}.",
               ":both", "side", "certain"),
        erlang("a type of another module",
               "-type side() :: integer().\n-type both() :: desk:side().", ":both", "side",
               "none")));

EdgeCase clojure(const char* what, const std::string& call, const std::string& to,
                 const std::string& expected) {
    return {what,
            {{"src/repo.clj", "(ns repo)\n(defn open [x] x)\n"},
             {"src/till.clj", "(ns till (:require [repo :as repo] [desk.core :as desk-core]))\n"
                              "(defn open [x] x)\n(defn all [x] " +
                                  call + ")\n"}},
            "src/till.clj:all",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Clojure, CallsElsewhere,
    ::testing::Values(
        clojure("of a namespace", "(repo/open x)", "src/till.clj:open", "none"),
        clojure("which has it", "(repo/open x)", "src/repo.clj:open", "certain"),
        clojure("of one that is not here", "(desk-core/open x)", "src/till.clj:open", "candidate"),
        clojure("of this one, by its name", "(till/open x)", "src/till.clj:open", "certain"),
        clojure("of nothing that is said", "(open x)", "src/till.clj:open", "certain")));

EdgeCase perl(const char* what, const std::string& call, const std::string& expected,
              const std::string& before = "") {
    return {what,
            {{"Till.pm", before +
                             "package Shop::Till;\nsub shut { 1 }\nsub all {\n  my ($self, "
                             "$file) = @_;\n  my $class = shift;\n  " +
                             call + ";\n}\n1;\n"}},
            "Till.pm:all",
            "Till.pm:shut",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Perl, CallsElsewhere,
    ::testing::Values(perl("of an object", "$file->shut()", "candidate"),
                      perl("of a package", "File->shut()", "candidate"),
                      perl("of a field", "$self->{file}->shut()", "candidate"),
                      perl("of this package, by its name", "Shop::Till->shut()", "certain"),
                      perl("and by the word for it", "__PACKAGE__->shut()", "certain"),
                      perl("of its object", "$self->shut()", "certain"),
                      perl("of it as a class", "$class->shut()", "certain"),
                      perl("of one of two in the file", "Shop::Till->shut()", "candidate",
                           "package Shop::Desk;\nsub side { 1 }\n"),
                      perl("of nothing that is said", "shut()", "certain")));

EdgeCase ocaml(const char* what, const std::string& text, const std::string& from,
               const std::string& to, const std::string& expected) {
    return {what,
            {{"till.ml", "let shut x = x\n" + text + "\n"}},
            "till.ml:" + from,
            "till.ml:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OCaml, CallsElsewhere,
    ::testing::Values(
        ocaml("a method", "let all x = x#shut", "all", "shut", "candidate"),
        ocaml("with comments", "let all x = x (* of it *) # (* its *) shut", "all", "shut",
              "candidate"),
        ocaml("of what an expression gives", "let all () = (make ()) # shut", "all", "shut",
              "candidate"),
        ocaml("of the object itself",
              "class till = object (self)\n  method shut = 1\n  method all = self#shut\nend",
              "till.all", "till.shut", "certain"),
        ocaml("a function", "let all x = shut x", "all", "shut", "certain")));

} // namespace
