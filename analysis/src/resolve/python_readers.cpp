// Who resolves again when the statements of a Python module, or the files it runs, are others.
//
// Thousands of files use a `run`, and a module that everybody imports is saved all day. So who
// asked says of which module (binding_of) and for what: where its imports lead, what it runs, or
// whether it is read in a circle, where a name may be taken from it before it has them all
// (PythonModules::halts). Of a name it asked too who asks for a class that has it as its base, by
// what stands above that class. An import of a library, and one more function anywhere in a file,
// are no news to any of these.
#include "analysis/extract/python_arms.hpp"
#include "analysis/resolve/python_bound.hpp"
#include "invalidation.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::TopBinding;
using By = extract::TopBinding::By;

constexpr std::string_view kList = "__all__";

/// The modules as the files are now, but for `file`, which says `facts`.
class WithText final : public PythonModules {
public:
    WithText(Workspace& ws, FileId file, const extract::FileFacts& facts)
        : ws_(ws), file_(file), facts_(&facts) {}

    /// With none that says another; with what the batch knows.
    explicit WithText(Workspace& ws) : PythonModules(ws.python), ws_(ws) {}

    const extract::FileFacts* facts(FileId file) override {
        if (file == file_) {
            return facts_;
        }
        const auto& r = ws_.records[file];
        return r.live && r.language == "python" ? &r.surface() : nullptr;
    }

    std::string_view path(FileId file) override { return ws_.files.path(file); }

    std::optional<FileId> at(std::string_view path) override { return ws_.files.find(path); }

private:
    Workspace& ws_;
    FileId file_ = kNoFile;
    const extract::FileFacts* facts_ = nullptr;
};

/// How the statements of one text of a module bind its names.
class Statements {
public:
    Statements(Workspace& ws, FileId file, const extract::FileFacts& facts)
        : modules_(ws, file, facts), file_(file), facts_(facts), arms_(facts) {
        const auto& im = facts.imports;
        const auto folder = paths::dirname(ws.files.path(file));
        const bool package = modules_.is_package(file);
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            auto run = modules_.run_by(file, i);
            for (const auto each : run) {
                const auto path = ws.files.path(each);
                const auto module = paths::stem(path) == "__init__" ? paths::dirname(path) : path;
                if (package && each != file && paths::dirname(module) == folder) {
                    beside_[std::string(paths::stem(module))].push_back(i);
                }
            }
            if (extract::runs_with_module(facts, i) && !run.empty()) {
                run_.push_back({im.range[i].bytes.begin, std::move(run)});
            }
        }
        const auto& said = facts.literals;
        for (std::uint32_t k = 0; k < said.size(); ++k) {
            if (facts.str(said.label[k]) == extract::kReadBetween) {
                annotated_[facts.str(said.value[k])].push_back(said.range[k].bytes.begin);
            }
        }
        read_above_all();
        read_in_arms();
    }

    /// The names that it says something of.
    void names(FlatSet<std::string>& out) const {
        const extract::TopNames all(facts_);
        for (const auto& each : all.all()) {
            out.emplace(each.name);
        }
        for (const auto name : all.listed()) {
            out.emplace(name);
        }
        for (const auto& [name, rows] : beside_) {
            out.insert(name);
        }
        for (const auto& [name, places] : annotated_) { // stars alone may bind it
            out.emplace(name);
        }
    }

    /// What gives it `name`, in its order, with the files that it runs in between, and what of the
    /// module reads it before the last of those; "*": its stars.
    std::string of(std::string_view name) {
        std::vector<std::pair<std::uint32_t, std::string>> all;
        const auto binds = modules_.bindings(file_, name);
        all.reserve(binds.size());
        for (const auto& by : binds) {
            all.emplace_back(by.end, in_words(by));
        }
        const auto& im = facts_.imports;
        if (const auto rows = beside_.find(name); rows != beside_.end()) {
            for (const auto row : rows->second) {
                const bool with_module = extract::runs_with_module(facts_, row);
                all.emplace_back(with_module ? im.range[row].bytes.end : kNone,
                                 im.range[row].start_col == 0 ? "runs it" : "may run it");
            }
        }
        std::ranges::stable_sort(all, {}, &std::pair<std::uint32_t, std::string>::first);
        auto out = std::to_string(static_cast<int>(modules_.lists(file_, name)));
        std::size_t from = 0;
        const auto until = [&](std::size_t to) {
            if (from < to) {
                out += run_between(from, to);
                from = to;
            }
        };
        for (const auto& [end, words] : all) {
            const auto next = std::ranges::lower_bound(run_, end, {}, &Run::at);
            until(static_cast<std::size_t>(next - run_.begin()));
            out += '\x1f' + words;
        }
        until(run_.size());
        if (const auto read = annotated_.find(name); read != annotated_.end()) {
            for (const auto place : extract::bound_above(read->second, binds)) {
                const auto above = std::ranges::upper_bound(binds, place, {}, &TopBinding::end);
                out += '\x1c' + std::to_string(above - binds.begin());
            }
        }
        if (const auto armed = armed_.find(name); armed != armed_.end() && binds.size() > 1) {
            out += '\x1b' + arms_.words(binds, armed->second.at, armed->second.by);
        }
        if (const auto early = early_.find(name); early != early_.end()) {
            const auto bound = std::views::keys(all);
            for (const auto& [at, by] : early->second) {
                const auto above = std::ranges::upper_bound(bound, at) - bound.begin();
                const auto below = std::ranges::lower_bound(bound, kNone) - bound.begin();
                if (above < below) { // what stands below them all has each, wherever that is
                    out += '\x1d' + std::to_string(above) + by;
                }
            }
        }
        return out;
    }

    /// The files that reading it runs.
    std::vector<FileId> run() { return modules_.run_with(file_); }

    /// The files that a star of the package runs.
    std::vector<FileId> starred() {
        std::vector<FileId> out;
        const extract::TopNames all(facts_);
        for (const auto name : all.listed()) {
            std::ranges::copy(modules_.beside(file_, name), std::back_inserter(out));
        }
        std::ranges::sort(out);
        return out;
    }

    /// The files that `from shop import tills` runs none of.
    std::vector<FileId> hidden() { return modules_.hidden(file_); }

    /// Where the imports that both texts have lead otherwise: what else a file says tells whether
    /// its folder is a root (PythonLead).
    bool lead_elsewhere(Statements& other) {
        auto now = other.leads();
        return std::ranges::any_of(leads(), [&](const auto& each) {
            const auto its = now.find(each.first);
            return its != now.end() && its->second != each.second;
        });
    }

private:
    /// An import that runs files, and where it begins.
    struct Run {
        std::uint32_t at = 0;
        std::vector<FileId> files;
    };

    /// By module, but for the ones that are named from the file's own folder.
    std::map<std::string_view, PythonModules::Called> leads() {
        std::map<std::string_view, PythonModules::Called> out;
        const auto& spec = facts_.imports.spec;
        for (std::uint32_t i = 0; i < spec.size(); ++i) {
            if (const auto its = facts_.str(spec[i]); !its.starts_with('.')) {
                out.try_emplace(its, modules_.lead(file_, i));
            }
        }
        return out;
    }

    /// Who asks what `Box` of `class Box(lib.Base)` has asks for the `lib` of the place where that
    /// stands, and an import may be moved past it.
    void read_above_all() {
        const extract::TopNames all(facts_);
        std::uint32_t last = 0; // where the last statement ends that may bind a name
        const auto until = [&](const TopBinding& by) {
            last = by.end == kNone ? last : std::max(last, by.end);
        };
        for (const auto& each : all.all()) {
            until(each.by);
        }
        std::ranges::for_each(all.stars(), until);
        const auto& refs = facts_.refs;
        for (std::uint32_t r = 0; r < refs.size() && refs.range[r].bytes.begin < last; ++r) {
            const auto at = refs.range[r].bytes.begin;
            if (extract::runs_at(facts_, at, refs.enclosing[r]) == kNone) {
                continue;
            }
            const auto path = facts_.str(refs.receiver[r]);
            const auto name =
                path.empty() ? facts_.str(refs.name[r]) : path.substr(0, path.find('.'));
            const auto by = std::string(name) + ' ' + made_at(at);
            early_[std::string(name)].emplace_back(at, by);
            if (!all.stars().empty()) {
                early_["*"].emplace_back(at, by);
            }
        }
    }

    /// Who asks what `Box` of `if NEW: class Box(Base)` has asks for the `Base` of that arm.
    void read_in_arms() {
        const auto& refs = facts_.refs;
        const bool starred = !extract::TopNames(facts_).stars().empty();
        for (std::uint32_t r = 0; !arms_.empty() && r < refs.size(); ++r) {
            const auto at = refs.range[r].bytes.begin;
            if (!arms_.around(at)) {
                continue;
            }
            const auto path = facts_.str(refs.receiver[r]);
            const auto name =
                path.empty() ? facts_.str(refs.name[r]) : path.substr(0, path.find('.'));
            armed_[std::string(name)].add(at, made_at(at));
            if (starred) {
                armed_["*"].add(at, std::string(name) + ' ' + made_at(at));
            }
        }
    }

    /// The last definition that starts by `at`: in the module's own code, what a statement makes.
    std::string made_at(std::uint32_t at) const {
        const auto& defs = facts_.defs; // in the order of the text
        const auto next = std::ranges::upper_bound(
            defs.range, at, {}, [](const auto& range) { return range.bytes.begin; });
        return next == defs.range.begin()
                   ? std::string{}
                   : std::string(facts_.str(defs.qualified_name[static_cast<std::size_t>(
                         std::distance(defs.range.begin(), next) - 1)]));
    }

    std::string in_words(const TopBinding& by) const {
        auto out = std::to_string(static_cast<int>(by.by)) + (by.sure ? "!" : "?");
        out += by.end == 0 ? "typed" : by.end == kNone ? "later" : "";
        if (by.by == By::import || by.by == By::package || by.by == By::star) {
            out += facts_.str(facts_.imports.spec[by.row]);
            out += ' ';
            out += facts_.str(facts_.imports.exported_names[by.name]);
        }
        return out;
    }

    /// What the imports `from` to `to` run, each file once.
    const std::string& run_between(std::size_t from, std::size_t to) {
        const auto [known, fresh] = between_.try_emplace(std::pair(from, to));
        if (fresh) {
            std::vector<FileId> files;
            for (auto i = from; i < to; ++i) {
                files.insert(files.end(), run_[i].files.begin(), run_[i].files.end());
            }
            std::ranges::sort(files);
            const auto again = std::ranges::unique(files);
            files.erase(again.begin(), again.end());
            for (const auto file : files) {
                known->second += '\x1e' + std::to_string(file);
            }
        }
        return known->second;
    }

    WithText modules_;
    FileId file_;
    const extract::FileFacts& facts_;
    std::vector<Run> run_;
    /// By name, where an annotation means another than in the end (extract::kReadBetween).
    std::map<std::string_view, std::vector<std::uint32_t>> annotated_;
    /// The files of the package that it runs, by name, and by which imports.
    std::map<std::string, std::vector<std::uint32_t>, std::less<>> beside_;
    std::map<std::pair<std::size_t, std::size_t>, std::string> between_;
    /// By name, where what runs with the module reads it above some statement that binds one, and
    /// for what; "*": any name.
    std::map<std::string, std::vector<std::pair<std::uint32_t, std::string>>, std::less<>> early_;

    /// The same of what reads it in an arm of an `if` or a `try`, whenever that runs.
    struct Read {
        std::vector<std::uint32_t> at;
        std::vector<std::string> by;

        void add(std::uint32_t place, std::string in) {
            at.push_back(place);
            by.push_back(std::move(in));
        }
    };

    extract::PythonArms arms_;
    std::map<std::string, Read, std::less<>> armed_;
};

} // namespace

void dependents_of_statements(Workspace& ws, FileId id, const extract::FileFacts* before,
                              const extract::FileFacts& after, FlatSet<FileId>& dirty) {
    if (after.language != "python") {
        return;
    }
    if (before == nullptr || before->language != "python") {
        return; // nobody asked this one yet
    }
    const auto path = std::string(ws.files.path(id));
    const auto readers = [&](const std::string& key) {
        if (const auto asked = ws.strings.find(key)) {
            ws.reverse.dependents_of_name(*asked, dirty);
        }
    };
    Statements was(ws, id, *before);
    Statements now(ws, id, after);
    FlatSet<std::string> names{"*", std::string(kList)};
    was.names(names);
    now.names(names);
    for (const auto& name : names) {
        const auto asked = ws.strings.find(binding_of(name, path));
        if (asked && was.of(name) != now.of(name)) {
            ws.reverse.dependents_of_name(*asked, dirty);
        }
    }
    const auto gone_and_new = [](const std::vector<FileId>& old, const std::vector<FileId>& all) {
        std::pair<std::vector<FileId>, std::vector<FileId>> out;
        std::ranges::set_difference(old, all, std::back_inserter(out.first));
        std::ranges::set_difference(all, old, std::back_inserter(out.second));
        return out;
    };
    if (was.lead_elsewhere(now)) {
        readers(imports_of(path));
    }
    auto ran = was.run();
    if (!gone_and_new(ran, now.run()).first.empty()) {
        readers(runs_of(path));
    }
    ws.python_ran.emplace_back(id, std::move(ran)); // it may run one that comes with this batch
    const auto others_run = [&](const std::vector<FileId>& less, const std::vector<FileId>& more) {
        for (const auto each : less) {
            readers(runs_of(ws.files.path(each)));
        }
        for (const auto each : more) {
            ws.python_ran.emplace_back(each, std::vector<FileId>{});
        }
    };
    // `from shop import *` anywhere runs the files that its `__all__` names.
    const auto [unlisted, listed] = gone_and_new(was.starred(), now.starred());
    others_run(unlisted, listed);
    // `from shop import tills` runs that one, unless the package has a `tills` of its own.
    const auto [shown, covered] = gone_and_new(was.hidden(), now.hidden());
    others_run(covered, shown);
}

void dependents_of_circles(Workspace& ws, FlatSet<FileId>& dirty) {
    WithText modules(ws);
    FlatSet<FileId> told; // the first of each circle
    for (const auto& [file, ran] : ws.python_ran) {
        if (!ws.files.live(file)) {
            continue;
        }
        std::vector<FileId> more;
        std::ranges::set_difference(modules.run_with(file), ran, std::back_inserter(more));
        if (more.empty()) {
            continue;
        }
        const auto& circle = modules.circle_of(file);
        const bool closes = std::ranges::any_of(
            more, [&](FileId each) { return std::ranges::find(circle, each) != circle.end(); });
        if (circle.size() < 2 || !closes || !told.insert(circle.front()).second) {
            continue;
        }
        for (const auto each : circle) {
            if (const auto asked = ws.strings.find(circle_with(ws.files.path(each)))) {
                ws.reverse.dependents_of_name(*asked, dirty);
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
