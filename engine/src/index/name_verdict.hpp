// Whether one occurrence of a name in one file can mean a given symbol, once everything the index
// knows is taken into account (index/name_uses.hpp).
//
// "Explained" is a proof of absence and each rule below is one: another definition, a scope the
// graph shows reaches only others, a local variable, a name imported from outside the workspace, a
// place the language cannot mean the symbol by. What no rule covers is open.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_VERDICT_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_VERDICT_HPP

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/definitions_around.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/python_files.hpp"
#include "index/asked_name.hpp"
#include "index/file_tables.hpp"
#include "index/name_pages.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/named_files.hpp"
#include "index/parse_budget.hpp"
#include "index/place_verdict.hpp"
#include "index/script_exports.hpp"
#include "index/spans_at.hpp"
#include "index/types_meant.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
struct RustTaken;
}

namespace ulsp::indexer {

class IndexedRust;
class ModuleMeanings;

class FileNames {
public:
    /// `text`: what the file holds now. When it is not what was indexed its facts are those that
    /// `scan.buffer_facts` has, or it is extracted again; its definitions are matched by key.
    FileNames(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
              WorkspaceWords& words, const NameScan& scan);

    /// What `judge` says of a place in this file; `unknown` when nothing is known of the
    /// file, whose extraction failed, or once its time is spent: what was read half way
    /// proves nothing.
    template <class Verdict, class Judge>
    Verdict in_time(Verdict unknown, const Judge& judge) const {
        if (!unread()) {
            const Verdict said = judge();
            if (!unread()) {
                return said;
            }
        }
        return unknown;
    }

    bool unread() const noexcept { return unread_ || analysis::parse::TimeLimit::reached(); }

    /// What the place at bytes [begin, end) means, whatever has to be read to tell.
    NameVerdict of(const NameSubject& subject, std::uint32_t begin, std::uint32_t end) {
        const auto told = by_facts(subject, begin);
        return told ? *told : by_syntax(subject, begin, end);
    }

    /// The definitions of `name` that the place at `begin` is or means, where the index proves it
    /// and they are all it can mean: whom they do not concern (AskedName) by_facts() says
    /// `explained` to. Nothing where each symbol has to ask.
    std::optional<ProvenPlace> proven(const AskedName& name, std::uint32_t begin);
    /// The same by what is indexed of the file; nothing where only its syntax tells.
    std::optional<NameVerdict> by_facts(const NameSubject& subject, std::uint32_t begin);
    /// The same for a place by_facts() says nothing of. Parses the file, once.
    NameVerdict by_syntax(const NameSubject& subject, std::uint32_t begin, std::uint32_t end);

    /// Whether the place at `begin` spells NameSubject::attribute, not the whole name.
    bool is_attribute(const NameSubject& subject, std::uint32_t begin);

    /// The same of a place that spells one of run_words(); nothing where `budget` ran out before.
    std::optional<NameVerdict> by_run(const NameSubject& subject, std::uint32_t begin,
                                      ParseBudget& budget); // name_runs.cpp

    /// What the directive says that names a module of Elixir up to `end`, `alias Shop.Till`;
    /// nothing of any other place.
    std::optional<NameVerdict> by_directive(const NameSubject& subject, std::uint32_t end);

    /// NameScan::imports_told of the place at `begin`.
    bool told_by_a_use(const NameSubject& subject, std::uint32_t begin, std::uint32_t end);

    /// Whether by_syntax() may be asked of the place at `begin`: something is known of it
    /// (ReadPlaces), or `budget` has had enough left to parse the file. What costs nothing is
    /// not counted, so a question asked again gets to the files that were left.
    bool may_ask(std::uint32_t begin, ParseBudget& budget);

    /// What the listed reference spelled at `begin` means; `certain`: by its edge. Nothing
    /// where the syntax has to tell and `budget` has not enough left to parse the file.
    std::optional<SiteMeaning> meaning(const NameSubject& subject, std::uint32_t begin,
                                       bool certain, ParseBudget& budget);

    /// Whether the name at `begin`, which means the subject, is another name of it that is spelled
    /// like its own (by_another_name, name_uses.hpp): by the imports alone, no syntax is read.
    bool by_another_name(const NameSubject& subject, std::uint32_t begin); // name_renamed.cpp
    /// Whether Rust's `title` of `title::text()` at `begin` is the subject; nothing if not told.
    std::optional<bool> by_module_path(const NameSubject& subject, std::uint32_t begin);

    /// What a rename writes for the name at `begin`.
    RenamedSpelling renamed(const NameSubject& subject, std::uint32_t begin,
                            const std::string& new_name);

    /// The names this file hands the subject, which it declares, out by, its own left out
    /// (NameSyntax::exported_as).
    std::vector<std::string> exported_as(const NameSubject& subject);

    /// Where the file writes the subject's name as what something is handed out by.
    std::map<std::uint32_t, HandOut> hand_outs(const NameSubject& subject);

    /// Where the statements begin that import `file` whole or take one of `names` from it.
    std::vector<std::uint32_t> imports_of(std::uint32_t file,
                                          const std::vector<std::string>& names);

    /// Whether `type`, as this file writes it, is the one that has the subject or of its kin: one
    /// is built on the other. True too where that is not told.
    bool related(std::string_view type, const NameSubject& subject) const;

private:
    friend class GivenMethods; // name_given.hpp
    using Row = analysis::index::Row;
    using Place = NamePlace;
    using Reach = ScopeReach;

    void extract();

    /// Whether the text is what was indexed: its references are those that the index has.
    bool as_indexed() const { return content_ == snap_.files()[file_]->content; }

    NameSyntax& syntax();
    /// What the file has, by name and by place: of facts_, which was read.
    FileTables& tables() const;
    std::uint32_t node_of(std::uint32_t def) const;
    std::uint32_t enclosing(std::uint32_t offset) const;
    // name_proven.cpp
    /// By the edges of `scope`, which say it of all its references of the name together.
    const Reach& reach(const NameSubject& subject, std::uint32_t scope);
    /// The same for reference `ref` alone, where the index keeps what that is proven to mean.
    Reach reach_of(const NameSubject& subject, std::uint32_t ref);
    /// Adds to `out` an edge to definition `to`, which has the subject's name, and to `others` what
    /// it is called where that is no part of the subject.
    void add_edge(Reach& out, std::set<std::string_view>& others, const NameSubject& subject,
                  Row to, bool sure) const;
    /// The definitions that reference `ref` is proven to mean, none where nothing is; nullopt
    /// where the edges of its scope say it, or the file is not what was indexed.
    std::optional<std::vector<Row>> proven_alone(std::uint32_t ref) const;
    /// In how many ways the code of `scope` writes `name` (written_way).
    std::size_t ways(const std::string& name, std::uint32_t scope, bool apart);
    /// The definitions of `name` that the references of `scope` mean, by certain edges alone and
    /// at least one for each way it is written; none where an edge is a guess.
    const std::vector<Row>& meant(const AskedName& name, std::uint32_t scope);
    /// The definitions whose name holds `offset`.
    std::vector<std::uint32_t> named_at(std::uint32_t offset);
    std::vector<std::uint32_t> heads_at(std::uint32_t offset);
    std::vector<std::uint32_t> parameters_at(std::uint32_t offset);

    /// The references that spell one name, looked for once: a file may have as many places as it
    /// has functions, and each is asked of.
    struct Spelled {
        std::map<std::uint32_t, std::uint32_t> at; // the first at each place, by where it begins
        std::map<std::uint32_t, std::vector<std::uint32_t>> in; // by the definition around it
    };

    const Spelled& references(const std::string& name);
    /// Fills in first_ and next_.
    void chain_references();
    std::optional<std::uint32_t> reference(const std::string& name, std::uint32_t begin);

    // name_runs.cpp
    /// The call of a method called `name` that definition `def` makes by its own name, which stands
    /// at `begin` (hands_on).
    std::optional<std::uint32_t> handed_on(std::uint32_t def, std::string_view name,
                                           std::uint32_t begin);
    /// Reference `ref` is written as no call of the name is, so its syntax does not say what it
    /// means: what a framework runs for another word, or whom a `delegate :total` calls.
    bool unspelled(std::uint32_t ref) const;

    bool reads_variable(const NameSubject& subject, std::uint32_t def) const;
    bool given_anew(const NameSubject& subject, Row row) const;
    std::optional<NameVerdict> by_definition(const NameSubject& subject, std::uint32_t begin);
    bool may_take_a_member(std::uint32_t begin);
    bool of_unnamed_object(const NameSubject& subject, std::uint32_t def);
    /// The name of a constructor or destructor, and the types before that of a member
    /// defined outside them: `ns::Gate::Gate(int n)`.
    std::optional<NameVerdict> by_head(const NameSubject& subject, std::uint32_t begin);
    std::optional<NameVerdict> by_reference(const NameSubject& subject, std::uint32_t ref);
    // name_bodies.cpp
    /// What the parameter or string at `begin` means, by which a framework hands on what a
    /// function gives (`def test_total(store)`); nothing where none does.
    std::optional<NameVerdict> by_provided(const NameSubject& subject, std::uint32_t begin);
    NameVerdict by_place(const NameSubject& subject, const Place& place, std::uint32_t begin,
                         std::uint32_t end);
    /// Whether no fact of this file is about the subject: it is of another language, or a
    /// class or an id, which code names in strings (index/name_pages.cpp).
    bool apart(const NameSubject& subject) const;
    /// The verdict for such a subject.
    NameVerdict by_page(const NameSubject& subject, std::uint32_t begin, std::uint32_t end);
    NameVerdict class_or_id(const NameSubject& subject, std::uint32_t begin, std::uint32_t end);
    NameVerdict guest(std::string_view language, std::uint32_t begin, std::uint32_t end);
    bool reads_a_sheet(std::uint32_t begin) const;
    /// What markup makes of a place in a page of the subject's own languages: nothing where
    /// the rules for code tell.
    std::optional<NameVerdict> in_markup(const NameSubject& subject, const Place& place,
                                         std::uint32_t begin, std::uint32_t end);
    bool imports_a_file_of(const NameSubject& subject) const;

    // name_abroad.cpp
    /// Whether the file is of another language than the subject, and its code may use that by its
    /// bare name.
    bool abroad(const NameSubject& subject) const {
        return subject.abroad && apart(subject) &&
               !uses_names_of(language_->id(), speech(subject.language));
    }

    /// by_facts() and by_syntax() of a place there.
    std::optional<NameVerdict> abroad_by_facts(const NameSubject& subject, std::uint32_t begin);
    NameVerdict abroad_by_syntax(std::uint32_t begin, std::uint32_t end);
    /// Whether `row` has no code of its own, as what is only declared here has none, or may have
    /// none: its file changed since it was indexed.
    bool stands_for_another(Row row);
    // name_attributes.cpp
    /// by_facts() and by_syntax() of a place that is_attribute().
    std::optional<NameVerdict> attribute_by_facts(const NameSubject& subject, std::uint32_t begin);
    NameVerdict attribute_by_syntax(std::uint32_t begin, std::uint32_t end);
    // name_bindings.cpp
    /// What `click->chat#send` says of a method `send` of a script; nothing for any other place.
    std::optional<NameVerdict> by_binding(const NameSubject& subject, std::uint32_t begin,
                                          std::uint32_t end);
    /// What a YAML file says of a class.
    NameVerdict by_setting(const NameSubject& subject, std::uint32_t begin, std::uint32_t end);
    bool out_of_scope(const NameSubject& subject, std::uint32_t begin);
    /// The same of a method of an example group (NameSubject::grouped).
    bool out_of_group(const NameSubject& subject, std::uint32_t begin);
    /// The subject is private to a type `begin` is not in.
    bool out_of_reach(const NameSubject& subject, const Place& place, std::uint32_t begin) const;
    bool proves(const NameSubject& subject, const Place& place, std::uint32_t begin);
    /// name_handed_on.cpp. Python: what `name` means at `begin` may be of no file of the subject,
    /// by what else the top of this module or of another binds it to.
    bool bound_elsewhere(const NameSubject& subject, std::string_view name, std::uint32_t begin);
    /// Null in another language.
    PythonFiles* python();
    /// PythonFiles::read_early() of reference `ref`; nothing in another language.
    std::optional<analysis::resolve::PythonBound> read_early(std::uint32_t ref);
    NameVerdict plain(const NameSubject& subject, const Place& place, std::uint32_t begin);
    // name_members.cpp
    /// What Elixir's `Shop.Front.open()` and `desk.open()` say by more than the name; nothing for
    /// any other place behind `receiver`.
    std::optional<NameVerdict> of_a_module(const NameSubject& subject, std::string_view receiver,
                                           std::uint32_t begin);
    /// Whether `name` at `at` may be a value that is called as something the file imports or a
    /// type.
    bool names_a_value(std::string_view name, std::uint32_t at);
    NameVerdict through(const NameSubject& subject, const Place& place, std::uint32_t begin);
    NameVerdict own(const NameSubject& subject, const Place& place, std::uint32_t begin);
    bool may_initialize(const NameSubject& subject, std::uint32_t begin);
    // name_prefixes.cpp
    bool behind_its_package(const NameSubject& subject, std::string_view path) const;
    bool import_writes(std::string_view name, const NameSubject& subject);
    /// The rows of the import statements that bind `name`; `at`: for code there, which
    /// an import in another function or module does not reach.
    std::vector<std::uint32_t> binding(std::string_view name,
                                       std::optional<std::uint32_t> at = std::nullopt) const;
    /// Whether what the imports bind the subject's name to at `begin` may be the subject;
    /// nothing where none binds it.
    std::optional<bool> imported(const NameSubject& subject, std::uint32_t begin);
    /// The first import statement around the place at bytes [begin, end).
    std::optional<std::uint32_t> import_at(std::uint32_t begin, std::uint32_t end) const;
    /// What the subject's name in import statement `import` means, where it stands for itself.
    NameVerdict by_import(const NameSubject& subject, std::uint32_t import);
    /// What the name at `begin` in an import statement means, in a file that is known to use the
    /// subject: by whatever way, so the statement may still take another of the name. `open` too
    /// where nobody knows of another.
    SiteMeaning listed_import(const NameSubject& subject, std::uint32_t begin);
    /// Whether the scope of import `import` has another way to the name: which runs is not told.
    bool either_of(const NameSubject& subject, std::uint32_t import);
    /// Whether the subject is declared in the scope that `import` stands in.
    bool declared_beside(const NameSubject& subject, std::uint32_t import);
    /// Whether code at `begin` finds the subject, declared around it, before any import.
    bool nearer(const NameSubject& subject, std::uint32_t begin);
    /// The definitions of the file that are the subject's.
    const std::vector<std::uint32_t>& own_defs(const NameSubject& subject);
    // name_linked.cpp
    class Tally;
    /// What import `import` binds to `imports.bound_names[at]`, in a language that
    /// links_exactly(); nothing found where that is not said.
    const Exports& exported(std::uint32_t import, std::uint32_t at);
    /// Whether the one import that binds `name` at `begin` takes what a file of the subject calls
    /// `there`; "": that file.
    bool from_its_file(const NameSubject& subject, std::string_view name, std::string_view there,
                       std::uint32_t begin);
    bool augments(Row row, const Exports& exports);
    bool holds(const Exported& each, const NameSubject& subject) const;
    /// The whole name that import `import` says; "" where that is not told.
    std::string whole_spec(std::uint32_t import) const;
    std::optional<Has> linked_as(const NameSubject& subject, std::uint32_t import,
                                 std::uint32_t at);
    /// What import `import` takes in a language that says_whole_names(), and in Rust.
    Has said_whole(const NameSubject& subject, std::uint32_t import);
    Has taken_by_path(const NameSubject& subject, std::uint32_t import,
                      std::optional<std::uint32_t> begin);
    /// What that finds in Rust; `begin`: by the name that stands there.
    analysis::resolve::RustTaken by_path(const NameSubject& subject, std::uint32_t import,
                                         std::optional<std::uint32_t> begin);
    IndexedRust& rust(); // of the index, or of this file as it is now
    /// What of `taken` is the subject.
    Has of_rust(const NameSubject& subject, const analysis::resolve::RustTaken& taken) const;
    /// What import statement `import` takes by the subject's name, or binds to it, where the
    /// language says which definition that is (links_exactly); of a script nothing where it does
    /// neither, or takes a value that has no name there.
    std::optional<Has> linked(const NameSubject& subject, std::uint32_t import);
    /// What the place at bytes [begin, end), of an import statement or `__all__`, takes.
    Has takes(const NameSubject&, const Place&, std::uint32_t begin, std::uint32_t end);
    /// Whether the name at bytes [begin, end) of a Rust `use`, also on the way of a path, is the
    /// subject; nothing for any other place, and where nobody says.
    std::optional<bool> by_use(const NameSubject& subject, const Place& place, std::uint32_t begin,
                               std::uint32_t end);
    /// What code means by the subject's name that import `import` binds: Rust's `use {a::Till,
    /// b::Till as Other}` takes two that are called so, and calls one so.
    std::optional<Has> called(const NameSubject& subject, std::uint32_t import);
    /// Whether that may be the subject. `stated`: what the statement itself means by the name.
    bool may_bind(const NameSubject& subject, std::uint32_t import, bool stated);
    /// Whether code that writes the bare name, which `import` alone binds there, is proven to mean
    /// the subject: then the statement takes it, by whatever way. `either`: it is known to take
    /// another too, which no code may use then.
    bool used_through(const NameSubject& subject, std::uint32_t import, bool either);
    /// The same where the language says it by its files (name_handed_on.cpp).
    Has handed(const NameSubject&, const Place&, std::uint32_t begin, std::uint32_t end);
    /// Whether import statement `import` may bring `subject` in.
    bool brings(const NameSubject& subject, std::uint32_t import);
    /// The files import statement `import` may name; `sure`: only those its spelling names.
    const std::vector<std::uint32_t>& targets(std::uint32_t import, bool sure = false);
    bool outside(std::string_view spec);
    bool outside_name(std::string_view name); // WorkspaceWords'
    std::optional<NameVerdict> embedded(const NameSubject&, const Place&, std::uint32_t begin);
    bool names_others_alone(const NameSubject& subject);
    std::set<std::string_view> packages(std::string_view qualifier, std::uint32_t begin);
    // name_bodies.cpp
    /// The types around `offset`, innermost first: a C++ out-of-line method's too, and the
    /// fixture of a test, whose members its body has.
    std::vector<std::string_view> types_around(std::uint32_t offset) const;
    /// `CASE(Till, opens) { ... }`: C++ has no function without a return type outside a class,
    /// so a macro writes the head, and the body may be a member of any class. `told`: also a
    /// test's, whose class the plugin tells.
    bool in_a_macros_body(std::uint32_t offset, bool told = false) const;
    /// The type the facts give a reference's receiver, "" for none.
    std::string_view receiver_type(std::uint32_t ref) const;
    /// The same where nothing says that the receiver may be something else too.
    std::string_view proven_type(const NameSubject& subject, std::uint32_t ref);
    /// `Kind` in `Kind.all`, where the name can be nothing but a type of the workspace; else "".
    std::string_view type_itself(std::uint32_t ref);
    /// `ID` in `Open.ID`, where `namespace Open` of TypeScript declares one and so may others.
    std::optional<SiteMeaning> by_namespace(const NameSubject& subject, std::uint32_t ref);

    // name_owners.cpp
    enum class Owner : std::uint8_t { the_subjects, another, untold, unwritten };
    Owner owner(const NameSubject& subject, Row own, std::string_view written);
    /// Whether the type called `written` at `begin` is the subject's, and has no other member of
    /// the name: no overload, no field beside a method.
    bool of_its_owner(const NameSubject& subject, std::string_view written, std::uint32_t begin);
    bool alone_in_its_type(const NameSubject& subject);
    /// Whether what `self.` before `begin` has can be nothing but the subject.
    bool in_its_type(const NameSubject& subject, std::uint32_t begin);

    // name_elixir.cpp
    ModuleMeanings& modules() const; // of the file as it is now
    /// The `import Shop.Till, only: [open: 1]` that takes, or leaves, the function at [begin, end).
    std::optional<std::uint32_t> import_of_key(std::uint32_t begin, std::uint32_t end);
    /// Whether what a statement says of the function at [begin, end), by its name and how many it
    /// takes, `@spec open(integer) :: atom`, is said of the subject; nothing for any other place.
    std::optional<bool> by_arity(const NameSubject& subject, std::uint32_t begin,
                                 std::uint32_t end);
    /// What a reference in an Elixir file means to the key of a struct, and one behind a module's
    /// name to a function; nothing of any other.
    std::optional<SiteMeaning> elixir_meaning(const NameSubject& subject, std::uint32_t ref) const;
    // name_modules.cpp
    /// What the name says that has the last part of the subject's, a module, up to `end`; nothing
    /// where `budget` ran out before.
    std::optional<NameVerdict> by_module(const NameSubject& subject, std::uint32_t end,
                                         ParseBudget& budget);
    std::optional<NameVerdict> by_module_part(const NameSubject& subject, std::uint32_t begin,
                                              ParseBudget& budget); // module_part()
    /// What the type `written` here, of a value, says of the member of it that is named so.
    ByType by_type(std::string_view written, const NameSubject& subject);
    /// Whether the module that has the subject is handed on as a value, whose members are then
    /// read from anything.
    bool handed_on_whole(const NameSubject& subject);
    /// What the subject is written on, where that is an extension: `IServices` of C#'s
    /// `this IServices services`, "" where no one name says it. Of Swift's, one whose type is not
    /// of this workspace. Nothing for any other.
    std::optional<std::string_view> written_on(const NameSubject& subject) const;
    /// Whether others of its name may stand beside the subject, a method: for other arguments.
    bool overloads(const NameSubject& subject) const;
    /// Whether `type`, which has a method of the name, inherits the subject beside it.
    bool beside_its_own(std::string_view type, const NameSubject& subject) const;
    /// Whether the subject's type inherits one beside the subject, which that does not override.
    bool inherits_another(const NameSubject& subject) const;
    /// Whether the resolver leaves reference `ref`, a bare name of Kotlin, between the subject and
    /// a member of some class: `with(x) { open() }`, where nobody says what `x` is.
    bool or_a_member(const NameSubject& subject, std::uint32_t ref) const;
    /// Whether PHP says of reference `ref`, whose name is at `begin`, that it is no symbol of the
    /// subject's kind: `->kind` is no constant, `::kind` no property, and `->kind()` neither.
    bool of_another_kind(const NameSubject& subject, std::uint32_t ref, std::uint32_t begin) const;
    /// Whether the labels of a Swift call at `begin` are none that the subject takes.
    bool other_labels(const NameSubject& subject, std::uint32_t begin);
    /// Whether `name` is Kotlin's `Companion`, or the `Factory` of a `companion object Factory`
    /// here: what that has is known as its class's.
    bool companion(std::string_view name) const;
    bool inherits_outside(std::string_view base, const NameSubject& subject) const;
    bool declares(std::string_view name);
    /// Whether the file defines a value of the subject's name at its top: what stands there bare
    /// is that one, whatever is global besides.
    bool has_its_own(const NameSubject& subject) const;
    /// The definition of facts_ that `row` is, kNone where it is none.
    std::uint32_t def_of(Row row);
    /// Whether definition `row` is proven to be the subject's.
    bool ours(const NameSubject& subject, Row row) const;
    /// Whether the code at `begin` is a member's of the subject itself, of a type nested
    /// in it not, in a language whose constructors are called what their type is: the bare
    /// name can mean nothing else there.
    bool in_own_body(const NameSubject& subject, std::uint32_t begin) const;
    /// Whether `name`, which nothing in this file declares or imports by that name, may
    /// come from elsewhere in the workspace all the same.
    bool brought_unseen(std::string_view name, const NameSubject& subject, bool path);
    /// Whether `qualified`, another symbol's, is a case of the subject's template.
    bool same_template(std::string_view qualified, const NameSubject& subject) const;

    const IndexSnapshot& snap_;
    std::uint32_t file_;
    std::string_view text_;
    core::Hash128 content_;
    WorkspaceWords& words_;
    const analysis::parse::Language* language_ = nullptr;
    std::shared_ptr<const analysis::extract::FileFacts> facts_;
    std::vector<Row> rows_; // per definition of facts_, kNoIndex when not indexed
    std::optional<analysis::extract::DefinitionsAround> around_; // of facts_
    std::optional<analysis::extract::BlockScopes> blocks_;       // out_of_group()'s, once asked
    mutable std::unique_ptr<FileTables> tables_;                 // by tables()
    mutable std::shared_ptr<ModuleMeanings> modules_;            // by modules()
    std::map<Row, std::uint32_t> defs_of_;                       // def_of(), by row asked of
    std::stop_token stop_;
    bool unread_ = false;
    bool paid_ = false;                  // the budget has had its bytes
    std::unique_ptr<NameSyntax> syntax_; // by syntax()
    std::map<std::string, Spelled> references_;
    /// The first reference by each name, and by reference the next of its name, kNone for none: a
    /// lockfile is asked of as many names as it has references, and is gone through once for all.
    analysis::FlatMap<std::string_view, std::uint32_t> first_;
    std::vector<std::uint32_t> next_;
    std::optional<std::map<std::uint32_t, std::uint32_t>> handed_on_; // by where the name stands
    std::optional<std::set<std::string_view>> written_;               // the names assigned to, bare
    std::map<std::uint32_t, std::vector<std::uint32_t>> named_files_; // targets(), by import
    std::map<std::pair<bool, std::string>, bool> outside_;            // true: a name, else a spec
    NamedFiles files_;
    std::unique_ptr<PythonFiles> python_;
    std::shared_ptr<IndexedRust> rust_;         // rust(), where the file is not what was indexed
    std::map<std::uint32_t, Exports> exported_; // by the name that is bound
    std::map<const NameSubject*, std::vector<std::uint32_t>> own_defs_;
    std::map<std::pair<const NameSubject*, std::uint32_t>, std::optional<Has>> linked_;
    std::map<std::pair<const NameSubject*, std::uint32_t>, Has> called_;
    std::map<Row, bool> stand_ins_;     // stands_for_another(), by row asked of
    std::optional<SpansAt> names_;      // of the definitions
    std::vector<std::uint32_t> titles_; // of those, the tests by their titles
    std::optional<SpansAt> heads_;      // of the callable ones, to the end of the name
    std::optional<SpansAt> parameters_; // of FileFacts::params

    std::optional<GuestVerdict> guest_;       // what guest() said last
    mutable std::optional<TypesMeant> types_; // related()'s, of what was indexed
    std::map<std::pair<const NameSubject*, std::uint32_t>, Reach> reach_;
    std::map<std::pair<const AskedName*, std::uint32_t>, std::vector<Row>> meant_;
    std::map<std::pair<const NameSubject*, std::string>, ByType> typed_;
    std::map<std::pair<const NameSubject*, std::string>, Has> fields_; // embedded(), by type
    std::map<const NameSubject*, bool> alone_;                         // alone_in_its_type()
    std::map<std::pair<Row, std::string>, Owner> owners_; // by type and what is written
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_VERDICT_HPP
