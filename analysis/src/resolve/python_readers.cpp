// Who resolves again when the statements of a Python module, or the files it runs, are others.
//
// Thousands of files use a `run`, and a module that everybody imports is saved all day. So who
// asked says of which module (binding_of) and for what: where its imports lead, what it runs, or
// whether it is read in a circle, where a name may be taken from it before it has them all
// (PythonModules::halts). An import of a library, and one more function anywhere in a file, are no
// news to any of these.
#include "analysis/resolve/python_bound.hpp"
#include "invalidation.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <iterator>
#include <map>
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
        : modules_(ws, file, facts), file_(file), facts_(facts) {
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
    }

    /// What gives it `name`, in its order, with the files that it runs in between; "*": its stars.
    std::string of(std::string_view name) {
        std::vector<std::pair<std::uint32_t, std::string>> all;
        for (const auto& by : modules_.bindings(file_, name)) {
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

private:
    /// An import that runs files, and where it begins.
    struct Run {
        std::uint32_t at = 0;
        std::vector<FileId> files;
    };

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
    /// The files of the package that it runs, by name, and by which imports.
    std::map<std::string, std::vector<std::uint32_t>, std::less<>> beside_;
    std::map<std::pair<std::size_t, std::size_t>, std::string> between_;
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
