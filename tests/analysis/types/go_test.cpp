// Go (plugins/go/plugin.lua `types`): declared types, `:=` from literals,
// composite literals and calls, methods through their receiver, a
// multi-value result's first value, what channels and maps hand on — and what must stay unknown:
// untyped constants, embedded fields, a channel by another name.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

const std::string kRepo = "package shop\n"
                          "\n"
                          "type Store struct {\n"
                          "\tname string\n"
                          "\tnext *Store\n"
                          "}\n"
                          "\n"
                          "func (s *Store) Get(key string) string { return key }\n"
                          "func (s Store) Next() *Store { return s.next }\n"
                          "\n"
                          "type Repo struct {\n"
                          "\tstore Store\n"
                          "\tcount int\n"
                          "}\n"
                          "\n"
                          "func NewRepo(s Store) (*Repo, error) { return &Repo{store: s}, nil }\n"
                          "func (r *Repo) Find(id string) Store { return r.store }\n"
                          "\n"
                          "func main() {\n"
                          "\trepo, err := NewRepo(Store{})\n"
                          "\tfound := repo.Find(\"a\")\n"
                          "\tvalue := found.Get(\"k\")\n"
                          "\tn := repo.count\n"
                          "\tmade := &Store{name: \"m\"}\n"
                          "\tvar declared Store\n"
                          "\tvar pointed *Store = made\n"
                          "\tchained := found.Next().Get(\"x\")\n"
                          "\t_ = err\n"
                          "}\n";

TEST(TypesGo, DeclaredTypesReceiversAndFirstResults) {
    const auto in = test::infer_text("go", kRepo);
    EXPECT_EQ(test::type_at(in, kRepo, "repo, err"), "Repo");
    EXPECT_EQ(test::type_at(in, kRepo, "err :="), "<none>");
    EXPECT_EQ(test::type_at(in, kRepo, "found :="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "value :="), "string");
    EXPECT_EQ(test::type_at(in, kRepo, "n :="), "int");
    EXPECT_EQ(test::type_at(in, kRepo, "made :="), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "declared Store"), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "pointed *Store"), "Store");
    EXPECT_EQ(test::type_at(in, kRepo, "chained :="), "string");
    EXPECT_EQ(test::type_at(in, kRepo, "r.store }", 0), "Repo"); // the receiver
    EXPECT_EQ(test::type_at(in, kRepo, "r.store }", 2), "Store");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGo, LiteralsConversionsAndAssertions) {
    const std::string text = "package p\n"
                             "type Celsius float64\n"
                             "type Shape interface { Area(scale int) float64 }\n"
                             "func f(shape Shape, any interface{}) {\n"
                             "\ta := 1\n\tb := 1.5\n\tc := \"s\"\n\td := true\n\te := 'x'\n"
                             "\tg := a < 2\n"
                             "\th := Celsius(b)\n"
                             "\tarea := shape.Area(2)\n"
                             "\tasserted, ok := any.(Celsius)\n"
                             "\tvar ratio float64 = 1\n"
                             "\tneg := -a\n"
                             "\t_ = ok\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "a :="), "int");
    EXPECT_EQ(test::type_at(in, text, "b :="), "float64");
    EXPECT_EQ(test::type_at(in, text, "c :="), "string");
    EXPECT_EQ(test::type_at(in, text, "d :="), "bool");
    EXPECT_EQ(test::type_at(in, text, "e :="), "rune");
    EXPECT_EQ(test::type_at(in, text, "g :="), "bool");
    EXPECT_EQ(test::type_at(in, text, "h :="), "Celsius"); // a type of its own, not float64
    EXPECT_EQ(test::type_at(in, text, "area :="), "float64");
    EXPECT_EQ(test::type_at(in, text, "asserted, ok"), "Celsius");
    EXPECT_EQ(test::type_at(in, text, "ratio float64"), "float64");
    EXPECT_EQ(test::type_at(in, text, "neg :="), "int");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGo, SeveralNamesShareOneDeclaredType) {
    const std::string text = "package p\n"
                             "type Store struct{}\n"
                             "func add(a, b Store, n int) Store {\n"
                             "\tvar x, y Store\n"
                             "\tleft := a\n\tright := b\n\tcount := n\n\tsecond := y\n"
                             "\treturn x\n"
                             "}\n"
                             "func use() { got := add(Store{}, Store{}, 1); _ = got }\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "left :="), "Store");
    EXPECT_EQ(test::type_at(in, text, "right :="), "Store");
    EXPECT_EQ(test::type_at(in, text, "count :="), "int");
    EXPECT_EQ(test::type_at(in, text, "second :="), "Store");
    EXPECT_EQ(test::type_at(in, text, "got :="), "Store");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGo, UnsupportedConstructsAreUnknown) {
    const std::string text = "package p\n"
                             "type Store struct{ Base }\n"
                             "type Queue chan Store\n"
                             "type Box[T any] struct{ value T }\n"
                             "func (b *Box[T]) Get() T { return b.value }\n"
                             "const limit = 10\n"
                             "func f(byName map[string]Store, q Queue, s Store) {\n"
                             "\tqueued := <-q\n"
                             "\tpromoted := s.Promoted()\n"
                             "\tcapped := limit\n"
                             "\tboxed := Box[Store]{}\n"
                             "\tinner := boxed.Get()\n"
                             "\tfor i := range byName { key := i; _ = key }\n"
                             "\tnothing := nil\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    for (const auto* name :
         {"queued :=", "promoted :=", "capped :=", "inner :=", "key :=", "nothing :="}) {
        EXPECT_EQ(test::type_at(in, text, name), "<none>") << name;
    }
}

TEST(TypesGo, ChannelsMapsAndStructsWithoutANameHandOnWhatTheyHold) {
    const std::string text =
        "package p\n"
        "type Store struct{ size int }\n"
        "func f(byName map[string]Store, events <-chan *Store) (given Store, err error) {\n"
        "\tfromMap, ok := byName[\"a\"]\n"
        "\treceived := <-events\n"
        "\tfor i, each := range byName { _ = i; seen := each; _ = seen }\n"
        "\tfor each := range events { heard := each; _ = heard }\n"
        "\tmade := make(chan Store)\n"
        "\ttests := []struct{ store Store }{}\n"
        "\tfor _, tc := range tests { held := tc.store.size; _ = held }\n"
        "\tresult := given\n"
        "}\n";
    const auto in = test::infer_text("go", text);
    for (const auto* name : {"fromMap, ok", "received :=", "seen :=", "heard :=", "result :="}) {
        EXPECT_EQ(test::type_at(in, text, name), "Store") << name;
    }
    EXPECT_EQ(test::type_at(in, text, "held :="), "int");
    EXPECT_EQ(test::type_at(in, text, "byName map"), "map[string]Store");
    EXPECT_EQ(test::type_at(in, text, "events <-chan"), "chan Store");
    EXPECT_EQ(test::type_at(in, text, "made :="), "chan Store");
    EXPECT_EQ(test::type_at(in, text, "tests :="), "[]{ store: Store }");
    EXPECT_EQ(in.types->error_count(), 0U);
}

TEST(TypesGo, ATypeParameterIsNeverTheTypeOfItsName) {
    // A real type named T (and V) is declared: a parameter of that name hides it.
    const std::string text =
        "package p\n"
        "type T struct{}\nfunc (T) Run() int { return 1 }\n"
        "type V struct{}\nfunc (V) Run() int { return 1 }\n"
        "type Shape interface{ Run() int }\n"
        "type Box[T any] struct{ held T }\n"
        "func (b *Box[T]) Get(given T) T { viaReceiver := given.Run(); return b.held }\n"
        "func Bounded[T Shape](one T) { bounded := one.Run() }\n"
        "func Two[K, V any](two V) { second := two.Run() }\n"
        "func Real(real T) { concrete := real.Run() }\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "given T"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "viaReceiver :="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "one T"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "bounded :="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "two V"), "<none>");
    EXPECT_EQ(test::type_at(in, text, "second :="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "real T"), "T");
    EXPECT_EQ(test::type_at(in, text, "concrete :="), "int");
}

TEST(TypesGo, ShadowsNeverReadTheOuterName) {
    const std::string text = "package p\n"
                             "type A struct{}\n"
                             "type B struct{}\n"
                             "type Shape interface{}\n"
                             "func f(v Shape, ok bool) {\n"
                             "\tz := A{}\n"
                             "\tif z := (B{}); ok { inner := z; _ = inner }\n"
                             "\tafter := z\n"
                             "\tswitch v := v.(type) {\n"
                             "\tcase A:\n"
                             "\t\tnarrowed := v\n"
                             "\t\t_ = narrowed\n"
                             "\tcase B, Shape:\n"
                             "\t\teither := v\n"
                             "\t\t_ = either\n"
                             "\t}\n"
                             "\tafterSwitch := v\n"
                             "\tg := func(z B) { param := z; _ = param }\n"
                             "\t_, _ = after, g\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "inner :="), "B");
    EXPECT_EQ(test::type_at(in, text, "after :="), "A");
    EXPECT_EQ(test::type_at(in, text, "narrowed :="), "A");
    EXPECT_EQ(test::type_at(in, text, "either :="), "<none>");
    EXPECT_EQ(test::type_at(in, text, "v.(type)"), "Shape");       // the guard reads the parameter
    EXPECT_EQ(test::type_at(in, text, "afterSwitch :="), "Shape"); // the alias ended
    EXPECT_EQ(test::type_at(in, text, "param :="), "B");
}

TEST(TypesGo, ATypeSwitchGuardSeesItsInitializer) {
    const std::string text = "package p\n"
                             "type A struct{}\ntype B struct{}\n"
                             "func makeB() B { return B{} }\n"
                             "func f(v A) {\n"
                             "\tswitch v := makeB(); x := v.(type) {\n"
                             "\tcase B:\n"
                             "\t\tinCase := v\n"
                             "\t\tnarrowed := x\n"
                             "\t\t_, _ = inCase, narrowed\n"
                             "\t}\n"
                             "\tafter := v\n"
                             "\t_ = after\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "v.(type)"), "B"); // the initializer's v, not the parameter
    EXPECT_EQ(test::type_at(in, text, "inCase :="), "B");
    EXPECT_EQ(test::type_at(in, text, "narrowed :="), "B");
    EXPECT_EQ(test::type_at(in, text, "after :="), "A");
}

TEST(TypesGo, ARangesIterableIsReadBeforeItsNamesExist) {
    const std::string text = "package p\n"
                             "type Store struct{}\n"
                             "func (s Store) All() []Store { return nil }\n"
                             "func f(x Store) {\n"
                             "\tfor _, x := range x.All() {\n"
                             "\t\tinLoop := x\n"
                             "\t\t_ = inLoop\n"
                             "\t}\n"
                             "\tafterLoop := x\n"
                             "\t_ = afterLoop\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "x.All() {"), "Store"); // the parameter, not the loop's x
    EXPECT_EQ(test::type_at(in, text, "inLoop :="), "Store"); // one of them
    EXPECT_EQ(test::type_at(in, text, "afterLoop :="), "Store");
}

TEST(TypesGo, AStructKeyIsNeverReadAsAVariable) {
    const std::string text = "package p\n"
                             "type Store struct{ name string }\n"
                             "func f() {\n"
                             "\tname := 1\n"
                             "\ts := Store{name: \"a\"}\n"
                             "\t_, _ = name, s\n"
                             "}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "name: \"a\""), "<none>"); // the field, not the int
    EXPECT_EQ(test::type_at(in, text, "s :="), "Store");
}

TEST(TypesGo, HoverIsSpelledAsTheLanguageIs) {
    const std::string text = "package p\n"
                             "type Store struct{}\n"
                             "func (s Store) Get(key string) string { return key }\n"
                             "func All(n int) []Store { return nil }\n"
                             "func f() {\n\tall := All(1)\n\t_ = all\n}\n";
    const auto in = test::infer_text("go", text);
    EXPECT_EQ(test::type_at(in, text, "Store struct"), "Store");
    EXPECT_EQ(test::type_at(in, text, "Get(key"), "func(string) string");
    EXPECT_EQ(test::type_at(in, text, "All(n"), "func(int) []Store");
    EXPECT_EQ(test::type_at(in, text, "all :="), "[]Store");
}

} // namespace
