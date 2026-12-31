// Python's imports of a moved module. The name of a module is its path below a directory that
// Python searches, and which directories those are no file says: an import that is found below
// one is only ever written as another path below the same.
#include "analysis/parse/local_names.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "edit/move_spelling.hpp"
#include "edit/python_items.hpp"
#include "edit/python_roots.hpp"
#include "edit/python_statement.hpp"

#include <algorithm>
#include <set>

namespace ulsp::edit::detail {
namespace {

using analysis::extract::Span;

std::string slashed(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

std::string dotted(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '/', '.');
    return out;
}

std::string under(std::string_view dir, std::string_view path) {
    return dir.empty() || path.empty() ? std::string(dir) + std::string(path)
                                       : std::string(dir) + "/" + std::string(path);
}

class PythonImport {
public:
    PythonImport(const analysis::extract::FileFacts& facts, std::uint32_t row,
                 std::string_view text, std::string_view importer, std::string_view after,
                 const Layouts& layouts)
        : facts_(facts), text_(text), importer_(importer), importer_after_(after),
          layouts_(layouts), spec_(facts.str(facts.imports.spec[row])),
          range_(facts.imports.range[row].bytes),
          taken_(analysis::resolve::taken_names(facts, row)),
          statement_(StatementReader(text, facts.imports.range[row].bytes).read()) {}

    PythonEdit run() {
        if (said(statement_.module) != spec_ || !find_base()) {
            out_.why = out_.why.empty() ? "it is written in a way that is not read here" : out_.why;
            return out_;
        }
        if (statement_.from) {
            from();
        } else {
            import();
        }
        if (!out_.why.empty()) {
            out_.edits.clear();
        }
        return out_;
    }

private:
    std::string_view said(Span span) const {
        return text_.substr(span.begin, span.end - span.begin);
    }

    bool relative() const { return spec_.starts_with('.'); }

    /// The file of module `path` in a layout, a package before a file of its name, as Python has
    /// it; empty: it has none.
    static std::string file_of(const analysis::resolve::ImportFiles& files, std::string_view path) {
        auto package = under(path, "__init__.py");
        if (files.has(package)) {
            return package;
        }
        auto module = std::string(path) + ".py";
        return !path.empty() && files.has(module) ? module : std::string{};
    }

    /// The files that an absolute `spec` names.
    std::vector<std::string> named(std::string_view spec,
                                   std::span<const std::string_view> taken) const {
        auto files = layouts_.before.named({.language = "python",
                                            .importer = importer_,
                                            .spec = spec,
                                            .taken = taken,
                                            .facts = &facts_});
        if (is_own_name(spec, importer_)) {
            std::erase(files, importer_);
        }
        return files;
    }

    /// Where the module of the statement is, and below which directory its name is read.
    bool find_base() {
        if (relative()) {
            auto dir = std::string(directory_of(importer_));
            auto dots = std::min(spec_.find_first_not_of('.'), spec_.size());
            const auto rest = slashed(spec_.substr(dots));
            for (; dots > 1; --dots) {
                if (dir.empty()) {
                    return false;
                }
                dir = directory_of(dir);
            }
            climbed_ = dir;
            base_ = under(dir, rest);
            return true;
        }
        const auto files = named(spec_, taken_);
        if (python_roots(files, spec_, taken_).size() > 1) {
            out_.why = "it may be of " + files.front() + " or of " + files.back() +
                       ", by where the program is started";
            return false;
        }
        for (const auto& file : files) {
            if (auto place = python_place(file, spec_, taken_)) {
                base_ = std::move(place->module);
                root_ = std::move(place->root);
                return true;
            }
        }
        return false;
    }

    /// Whether anything says that Python searches `root`, where this file's own package is: the
    /// package may be a part of a directory without an `__init__.py`, which is searched further up.
    bool is_searched(std::string_view root) const {
        return root.empty() || root == "src" ||
               std::ranges::any_of(facts_.imports.spec, [&](const auto& ref) {
                   const auto spec = facts_.str(ref);
                   const auto roots = spec.starts_with('.')
                                          ? std::vector<std::string>{}
                                          : python_roots(named(spec, {}), spec, {});
                   return roots.size() == 1 &&
                          (roots.front() == root || now(roots.front()) == root);
               });
    }

    /// The directory that holds this file's outermost package, if Python searches it.
    std::optional<std::string> searched(const analysis::resolve::ImportFiles& files,
                                        std::string_view path) const {
        auto root = package_holder(files, path);
        return root && is_searched(*root) ? root : std::nullopt;
    }

    /// Whether an import can write `path`, a part of a module's; else `why` has it.
    bool can_say(std::string_view path) {
        if (importable(path)) {
            return true;
        }
        out_.why = "`" + std::string(path) + "` is no name that Python can import";
        return false;
    }

    /// `path`, a module's, as this file says it from where it will be: like the statement does,
    /// else as Python allows. Empty: in no way that is certain, and `why` has it.
    std::string spelled(std::string_view path) {
        const auto own = directory_of(importer_after_);
        if (relative()) {
            const auto way = relative_to(own, path);
            std::size_t up = 0;
            std::string_view rest = way;
            while (rest == ".." || rest.starts_with("../")) {
                rest.remove_prefix(std::min<std::size_t>(rest.size(), 3));
                ++up;
            }
            std::string top(own);
            for (std::size_t i = 0; i < up; ++i) {
                top = directory_of(top);
            }
            // No relative import leaves the outermost package. The one there is says that it does
            // not start below the directory that its dots lead to.
            const auto climbed = path_after(layouts_.moves, climbed_);
            if (top == climbed || climbed.empty() || top.starts_with(climbed + "/") ||
                layouts_.after.has(under(top, "__init__.py"))) {
                return can_say(rest) ? std::string(up + 1, '.') + dotted(rest) : std::string{};
            }
        }
        const auto is_below = [&](const std::optional<std::string>& root) {
            return root && (root->empty() || path.starts_with(*root + "/"));
        };
        auto found = relative() ? searched(layouts_.after, importer_after_) : std::optional(root_);
        if (relative() && !is_below(found)) {
            found = searched(layouts_.before, importer_);
        }
        if (!is_below(found)) {
            out_.why = "`" + std::string(path) +
                       "` is not below a directory that this file is known to import from";
            return {};
        }
        const auto root = found.value_or("");
        if (path.empty()) {
            out_.why = "it is in no package there, and is imported by itself";
            return {};
        }
        // `import till` in a script is found beside it.
        if (!relative() && !root_.empty() && root_ == directory_of(importer_) && root_ != own) {
            out_.why = "it was found beside the file it is in, which stands elsewhere now";
            return {};
        }
        const auto below = path.substr(root.empty() ? 0 : root.size() + 1);
        if (!can_say(below)) {
            return {};
        }
        auto name = dotted(below);
        const auto first = name.substr(0, name.find('.'));
        if (analysis::resolve::of_pythons_library(first) &&
            first != spec_.substr(0, spec_.find('.'))) {
            out_.why = "`" + first + "` is a module of Python's own library";
            return {};
        }
        return name;
    }

    std::string now(std::string_view path) const { return path_after(layouts_.moves, path); }

    void replace(Span at, std::string with) {
        if (said(at) != with) {
            out_.edits.push_back({at.begin, at.end, std::move(with)});
        }
    }

    void from() {
        const auto file = file_of(layouts_.before, base_);
        const auto base = file.empty() ? now(base_) : module_path(now(file));
        std::vector<std::string> named;
        if (!file.empty()) {
            named.push_back(now(file));
        }

        struct Gone {
            const ImportItem* item;
            std::string module; // where it is taken from now
            std::string name;
            std::string file;
        };

        std::vector<Gone> gone;
        std::vector<const ImportItem*> stay;
        for (const auto& item : statement_.items) {
            const auto name = said(item.name);
            const auto was = name == "*" || package_gives(layouts_, file, name)
                                 ? std::string{}
                                 : file_of(layouts_.before, under(base_, name));
            const auto is = module_path(now(was));
            if (was.empty() || is == under(base, name)) {
                stay.push_back(&item);
                // A name that no file was, for the package gives it or nobody did, has a file of
                // that name listed by the resolver all the same, once one goes there.
                if (auto listed =
                        was.empty() ? file_of(layouts_.after, under(base, name)) : now(was);
                    !listed.empty()) {
                    named.push_back(std::move(listed));
                }
            } else if (!can_say(name_of(is))) {
                return;
            } else {
                gone.push_back(
                    {&item, std::string(directory_of(is)), std::string(name_of(is)), now(was)});
            }
        }
        const auto as_before = [](const Gone& g) {
            return g.name == g.item->called ? g.name : g.name + " as " + g.item->called;
        };
        auto module = base;
        if (stay.empty() && !gone.empty()) { // the statement goes with the first of them
            module = gone.front().module;
            named.clear();
            if (auto package = file_of(layouts_.after, module); !package.empty()) {
                named.push_back(std::move(package));
            }
            const auto here = std::ranges::stable_partition(
                gone, [&](const Gone& g) { return g.module != module; });
            for (const auto& each : here) {
                replace(each.item->whole, as_before(each));
                named.push_back(each.file);
                stay.push_back(each.item);
            }
            gone.erase(here.begin(), here.end());
        }
        replace(statement_.module, spelled(module));
        say(std::move(named));
        if (!gone.empty() && out_.why.empty()) {
            const ItemLines lines(text_, range_, statement_.items);
            for (const auto& each : lines.taken_out(stay)) {
                out_.edits.push_back({each.begin, each.end, ""});
            }
            std::string below;
            for (const auto& each : gone) {
                below += end_of_statement() + "from " + spelled(each.module) + " import " +
                         as_before(each) + lines.of(*each.item).comment;
                std::vector<std::string> its{each.file};
                if (auto package = file_of(layouts_.after, each.module); !package.empty()) {
                    its.push_back(std::move(package));
                }
                say(std::move(its));
            }
            out_.edits.push_back({insert_at(), insert_at(), std::move(below)});
        }
    }

    void say(std::vector<std::string> named) {
        std::ranges::sort(named);
        named.erase(std::ranges::unique(named).begin(), named.end());
        out_.named.push_back(std::move(named));
    }

    /// The statement has its line for itself.
    bool alone() const {
        const auto begin = text_.rfind('\n', range_.begin) + 1; // npos + 1 is 0
        const auto line = text_.substr(range_.end, text_.find('\n', range_.end) - range_.end);
        const auto rest = line.find_first_not_of(" \t\r");
        return text_.substr(begin, range_.begin - begin).find_first_not_of(" \t") ==
                   std::string_view::npos &&
               (rest == std::string_view::npos || line[rest] == '#');
    }

    std::uint32_t insert_at() const {
        if (!alone()) {
            return range_.end;
        }
        const auto end = std::min(text_.find('\n', range_.end), text_.size());
        const bool wide = end > range_.end && end < text_.size() && text_[end - 1] == '\r';
        return static_cast<std::uint32_t>(wide ? end - 1 : end);
    }

    std::string end_of_statement() const {
        if (!alone()) {
            return "; ";
        }
        const auto begin = text_.rfind('\n', range_.begin) + 1;
        const auto at = insert_at();
        return (at < text_.size() && text_[at] == '\r' ? "\r\n" : "\n") +
               std::string(text_.substr(begin, range_.begin - begin));
    }

    /// `import app.till`: code below says `app.till.open()`, unless it is given another name.
    void import() {
        const auto file = file_of(layouts_.before, base_);
        const auto to = spelled(module_path(now(file)));
        if (file.empty() || !out_.why.empty()) {
            out_.why = out_.why.empty() ? "it names a directory" : out_.why;
            return;
        }
        say({now(file)});
        if (to == spec_) {
            return;
        }
        if (statement_.renamed) {
            replace(statement_.module, to);
        } else if (spec_.find('.') == std::string_view::npos) {
            replace(statement_.module, to + " as " + std::string(spec_));
        } else {
            replace(statement_.module, to);
            rename_uses(to);
        }
    }

    /// `text` has the dotted `name` at `at`, whole.
    bool has(std::size_t at, std::string_view name) const {
        const auto end = at + name.size();
        return text_.substr(at).starts_with(name) &&
               (end == text_.size() || !name_char(text_[end]));
    }

    /// Every `app.till` that is this import's is written as `to`. The rest of what the code says
    /// of `app` still has to find it.
    void rename_uses(const std::string& to) {
        const auto* language = layouts_.languages.find("python");
        const auto query = language == nullptr ? nullptr : language->names_query();
        if (query == nullptr) {
            out_.why = "its uses are not told apart";
            return;
        }
        auto tree = analysis::parse::parse({language->ts_language(), text_, nullptr, {}}, {});
        if (!tree) {
            out_.why = "its uses are not told apart";
            return;
        }
        analysis::parse::RunResult result;
        const auto names = analysis::parse::LocalNames::build(
            *query, ts_tree_root_node(tree.value().get()), text_,
            {.match_limit = 0xFFFF, .stop = {}, .locals = nullptr}, result);
        const auto* own = names.at(statement_.module.begin);
        if (own == nullptr || result.exceeded_match_limit) {
            out_.why = "its uses are not told apart";
            return;
        }
        const auto first = spec_.substr(0, spec_.find('.'));
        const bool same_first = to.substr(0, to.find('.')) == first;
        const auto& im = facts_.imports;
        std::vector<std::string_view> others;        // that `import app.lamp` gives `app` too
        std::set<std::uint32_t> held{own->variable}; // each variable that holds that `app`
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            const auto other = facts_.str(im.spec[i]);
            const auto read = StatementReader(text_, im.range[i].bytes).read();
            if (read.from || read.renamed || other == spec_ || // which says its own uses
                other.substr(0, other.find('.')) != first) {
                continue;
            }
            others.push_back(other);
            if (const auto* name = names.at(read.module.begin)) {
                held.insert(name->variable);
            }
        }
        for (const auto& use : names.uses()) {
            const auto at = use.position;
            const bool imports = std::ranges::any_of(im.range, [&](const auto& range) {
                return range.bytes.begin <= at && at < range.bytes.end;
            });
            if (!held.contains(use.variable) || use.name != first || imports) {
                continue;
            }
            const bool here = use.variable == own->variable;
            const bool another = std::ranges::any_of(others, [&](std::string_view other) {
                return other.size() > spec_.size() && has(at, other);
            });
            const bool module = has(at, spec_) && !another;
            if (module && (here || same_first)) {
                out_.edits.push_back({at, at + static_cast<std::uint32_t>(spec_.size()), to});
            } else if (module || (here && (use.write || (others.empty() && !same_first)))) {
                out_.why = "`" + std::string(first) + "` is used here for more than this module";
                return;
            }
        }
    }

    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::string_view importer_;
    std::string_view importer_after_;
    const Layouts& layouts_;
    std::string_view spec_;
    Span range_;
    std::vector<std::string_view> taken_;
    ImportStatement statement_;
    std::string base_;    // the module, as a path without an ending
    std::string root_;    // absolute: the directory it is read below
    std::string climbed_; // relative: the package its dots lead to
    PythonEdit out_;
};

} // namespace

PythonEdit python_edit(const analysis::extract::FileFacts& facts, std::uint32_t row,
                       std::string_view text, std::string_view importer, std::string_view after,
                       const Layouts& layouts) {
    return PythonImport(facts, row, text, importer, after, layouts).run();
}

} // namespace ulsp::edit::detail
