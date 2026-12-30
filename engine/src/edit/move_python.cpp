// Python's imports of a moved module. The name of a module is its path below a directory that
// Python searches, and which directories those are no file says: an import that is found below
// one is only ever written as another path below the same.
#include "analysis/parse/local_names.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "edit/move_spelling.hpp"
#include "edit/python_statement.hpp"

#include <algorithm>

namespace ulsp::edit::detail {
namespace {

using analysis::extract::kNone;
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

/// The path that a module's name says: `app/till` for `app/till.py` and `app/till/__init__.py`.
std::string module_path(std::string_view file) {
    if (file.ends_with(".py")) {
        file.remove_suffix(3);
    }
    return std::string(name_of(file) == "__init__" ? directory_of(file) : file);
}

/// Whether every part of `path` is a name that an import can write.
bool importable(std::string_view path) {
    char before = '/';
    for (const char c : path) {
        if ((c != '/' && !name_char(c)) || (before == '/' && c >= '0' && c <= '9')) {
            return false;
        }
        before = c;
    }
    return true;
}

class PythonImport {
public:
    PythonImport(const analysis::extract::FileFacts& facts, std::uint32_t row,
                 std::string_view text, std::string_view importer, std::string_view after,
                 const Layouts& layouts)
        : facts_(facts), row_(row), text_(text), importer_(importer), importer_after_(after),
          layouts_(layouts), spec_(facts.str(facts.imports.spec[row])),
          range_(facts.imports.range[row].bytes),
          statement_(StatementReader(text, facts.imports.range[row].bytes).read()) {}

    PythonEdit run() {
        if (said(statement_.module) != spec_ || !find_base()) {
            out_.why = "it is written in a way that is not read here";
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

    /// The file of module `path` in a layout; empty: it has none.
    static std::string file_of(const analysis::resolve::ImportFiles& files, std::string_view path) {
        const std::string module(path);
        const auto package = under(module, "__init__.py");
        return !module.empty() && files.has(module + ".py") ? module + ".py"
               : files.has(package)                         ? package
                                                            : std::string{};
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
        const auto taken = analysis::resolve::taken_names(facts_, row_);
        const auto files = layouts_.before.named({.language = "python",
                                                  .importer = importer_,
                                                  .spec = spec_,
                                                  .taken = taken,
                                                  .facts = &facts_});
        const auto module = slashed(spec_);
        for (const auto& file : files) {
            for (auto path = module_path(file); !path.empty(); path = directory_of(path)) {
                if (path == module || path.ends_with("/" + module)) {
                    base_ = path;
                    root_ = path.substr(0, path.size() - module.size());
                    if (root_.ends_with('/')) {
                        root_.pop_back();
                    }
                    return true;
                }
            }
        }
        return false;
    }

    /// The directory that holds the outermost package around the file at `path`: who imports the
    /// file as a part of the package has Python search there. nullopt: it is in no package.
    static std::optional<std::string> searched(const analysis::resolve::ImportFiles& files,
                                               std::string_view path) {
        auto dir = std::string(directory_of(path));
        const auto packaged = [&] { return files.has(under(dir, "__init__.py")); };
        if (dir.empty() || !packaged()) {
            return std::nullopt;
        }
        while (!dir.empty() && packaged()) {
            dir = directory_of(dir);
        }
        return dir;
    }

    /// `path`, a module's, as this file says it from where it will be: like the statement does,
    /// else as Python allows. Empty: in no way that is certain, and `why` has it.
    std::string spelled(std::string_view path) {
        if (!importable(path)) {
            out_.why = "`" + std::string(path) + "` is no name that Python can import";
            return {};
        }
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
                return std::string(up + 1, '.') + dotted(rest);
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
        return dotted(path.substr(root.empty() ? 0 : root.size() + 1));
    }

    std::string now(std::string_view path) const { return path_after(layouts_.moves, path); }

    /// Whether the package whose `__init__.py` is `file` binds `name` itself: it is taken from
    /// there, and no module is looked for.
    bool gives(std::string_view file, std::string_view name) const {
        const auto* facts = name_of(file) == "__init__.py" ? layouts_.facts(file) : nullptr;
        if (facts == nullptr) {
            return false;
        }
        const auto is = [&](const auto& ref) { return facts->str(ref) == name; };
        const auto& defs = facts->defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (defs.parent[d] == kNone && is(defs.name[d])) {
                return true;
            }
        }
        return std::ranges::any_of(facts->imports.bound_names, is);
    }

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
            const auto was = name == "*" || gives(file, name)
                                 ? std::string{}
                                 : file_of(layouts_.before, under(base_, name));
            const auto is = module_path(now(was));
            if (was.empty() || is == under(base, name)) {
                stay.push_back(&item);
                if (!was.empty()) {
                    named.push_back(now(was));
                }
            } else {
                gone.push_back(
                    {&item, std::string(directory_of(is)), std::string(name_of(is)), now(was)});
            }
        }
        const auto as_before = [](const Gone& g) {
            return g.name == g.item->called ? g.name : g.name + " as " + g.item->called;
        };
        const bool together = stay.empty() && std::ranges::all_of(gone, [&](const Gone& g) {
                                  return g.module == gone.front().module;
                              });
        if (together && !gone.empty()) {
            replace(statement_.module, spelled(gone.front().module));
            named.clear();
            if (auto package = file_of(layouts_.after, gone.front().module); !package.empty()) {
                named.push_back(std::move(package));
            }
            for (const auto& each : gone) {
                replace(each.item->whole, as_before(each));
                named.push_back(each.file);
            }
            say(std::move(named));
            return;
        }
        replace(statement_.module, spelled(base));
        say(std::move(named));
        if (!gone.empty() && out_.why.empty()) {
            take_out(stay);
            std::string below;
            for (const auto& each : gone) {
                below += end_of_statement() + "from " + spelled(each.module) + " import " +
                         as_before(each) + line_of(*each.item).comment;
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

    /// The line of an item that has one for itself, as in a bracket that goes over several.
    struct OwnLine {
        Span whole; // empty: it shares its line
        std::string comment;
    };

    OwnLine line_of(const ImportItem& item) const {
        const auto begin = text_.rfind('\n', item.whole.begin) + 1; // npos + 1 is 0
        const auto end = text_.find('\n', item.whole.end);
        if (end == std::string_view::npos || begin <= range_.begin || end >= range_.end ||
            text_.substr(begin, item.whole.begin - begin).find_first_not_of(" \t") !=
                std::string_view::npos ||
            text_.substr(0, begin).ends_with("\\\n")) {
            return {};
        }
        auto rest = text_.substr(item.whole.end, end - item.whole.end);
        rest.remove_prefix(std::min(rest.find_first_not_of(" \t,"), rest.size()));
        while (rest.ends_with('\r') || rest.ends_with(' ')) {
            rest.remove_suffix(1);
        }
        if (!rest.empty() && rest.front() != '#') {
            return {};
        }
        return {{static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end + 1)},
                rest.empty() ? "" : "  " + std::string(rest)};
    }

    /// Removes the items that are not among `stay`, of which there is one.
    void take_out(const std::vector<const ImportItem*>& stay) {
        const auto& items = statement_.items;
        const auto stays = [&](std::size_t i) {
            return std::ranges::find(stay, &items[i]) != stay.end();
        };
        std::size_t last = 0;
        for (std::size_t i = 0; i < items.size(); ++i) {
            last = stays(i) ? i : last;
        }
        const auto erase = [&](std::uint32_t begin, std::uint32_t end) {
            out_.edits.push_back({begin, end, ""});
        };
        auto end = items[last].whole.end; // of what is left, behind the last that stays
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (stays(i)) {
                continue;
            }
            if (const auto own = line_of(items[i]).whole; own.begin != own.end) {
                erase(own.begin, own.end);
            } else if (i < last) {
                erase(items[i].whole.begin, items[i + 1].whole.begin);
            } else {
                erase(end, items[i].whole.end); // with the comma before it
                end = items[i].whole.end;
            }
        }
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
        const auto& im = facts_.imports;
        std::vector<std::string_view> others; // that `import app.lamp` gives `app` too
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            const auto other = facts_.str(im.spec[i]);
            const auto read = StatementReader(text_, im.range[i].bytes).read();
            if (other != spec_ && !read.from && !read.renamed &&
                other.substr(0, other.find('.')) == first) {
                others.push_back(other);
            }
        }
        for (const auto& use : names.uses()) {
            const auto at = use.position;
            const bool imports = std::ranges::any_of(im.range, [&](const auto& range) {
                return range.bytes.begin <= at && at < range.bytes.end;
            });
            if (use.variable != own->variable || use.name != first || imports) {
                continue;
            }
            const bool another = std::ranges::any_of(others, [&](std::string_view other) {
                return other.size() > spec_.size() && has(at, other);
            });
            if (has(at, spec_) && !another) {
                out_.edits.push_back({at, at + static_cast<std::uint32_t>(spec_.size()), to});
            } else if (use.write || (others.empty() && to.substr(0, to.find('.')) != first)) {
                out_.why = "`" + std::string(first) + "` is used here for more than this module";
                return;
            }
        }
    }

    const analysis::extract::FileFacts& facts_;
    std::uint32_t row_;
    std::string_view text_;
    std::string_view importer_;
    std::string_view importer_after_;
    const Layouts& layouts_;
    std::string_view spec_;
    Span range_;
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
