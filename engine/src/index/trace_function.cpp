#include "trace_function.hpp"

#include "trace_location.hpp"

#include <algorithm>
#include <cctype>
#include <initializer_list>

namespace ulsp::indexer::trace_detail {
namespace {

constexpr auto npos = std::string_view::npos;

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    return first == npos ? std::string_view{}
                         : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

bool ends_in(std::string_view path, std::initializer_list<std::string_view> ends) {
    return std::ranges::any_of(ends, [&](std::string_view end) { return path.ends_with(end); });
}

bool of_the_jvm(std::string_view path) {
    return ends_in(path, {".java", ".kt", ".kts", ".scala", ".groovy"});
}

bool name_char(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || std::isalnum(byte) != 0 || c == '_' || c == '$' || c == '?' ||
           c == '!' || c == '=';
}

/// `open` of `Shop::Till#open` and `(*Till).open`, `~Till` of `Till::~Till`; "" where the text ends
/// in no name.
std::string_view last_name(std::string_view text) {
    auto begin = text.size();
    while (begin > 0 && name_char(text[begin - 1])) {
        --begin;
    }
    const auto name = text.substr(begin);
    if (name.empty() || digit(name.front())) {
        return {};
    }
    return begin > 0 && text[begin - 1] == '~' ? text.substr(begin - 1) : name;
}

/// What `text` has before `name`, a part of it.
std::string before_name(std::string_view text, std::string_view name) {
    return name.empty()
               ? std::string()
               : std::string(text.substr(0, static_cast<std::size_t>(name.data() - text.data())));
}

FrameFunction said_in(std::string_view text, std::string_view name) {
    return {std::string(name), {}, before_name(text, name)};
}

/// Behind `in`: Python's and pytest's `open`, Ruby's `block in Till#open'`, Lua's `function
/// 'open'`.
std::string_view behind_in(std::string_view said, std::string_view path) {
    const bool quoted = said.ends_with('\'');
    if (quoted) {
        said.remove_suffix(1);
    } else if (said.find(' ') != npos) {
        return {};
    }
    // Lua's `upvalue 'f'` and `local 'f'` are what the caller calls it.
    const bool lua = path.ends_with(".lua");
    return lua && !said.starts_with("function ") && !said.starts_with("method ")
               ? std::string_view{}
               : last_name(said);
}

/// As it stands in the source, where a compiler makes another of it: a property's `get_Total`.
std::string_view of_dotnet(std::string_view name) {
    for (const std::string_view accessor : {"get_", "set_", "add_", "remove_"}) {
        if (name.starts_with(accessor)) {
            return name.substr(accessor.size());
        }
    }
    return name == "ctor" || name == "cctor" ? std::string_view{} : name;
}

/// Whether `holder`, which stands before a name, is a class that a compiler makes for a lambda:
/// `shop.TillKt$open$1.`.
bool of_a_lambda(std::string_view holder) {
    if (holder.ends_with('.')) {
        holder.remove_suffix(1);
    }
    const auto number = holder.substr(holder.rfind('$') + 1); // npos + 1 is 0
    return !number.empty() && number.size() < holder.size() && std::ranges::all_of(number, digit);
}

/// The same of the JVM's languages: `lambda$open$0`; "" for what no source has, as Kotlin's
/// `getTotal` of a `total`. `holder`: what stands before the name.
std::string_view of_jvm(std::string_view name, std::string_view holder, std::string_view path) {
    constexpr std::string_view lambda = "lambda$";
    if (name.starts_with(lambda)) {
        const auto of = name.substr(lambda.size());
        return of.substr(0, of.find('$'));
    }
    const auto property = [&](std::string_view word) {
        return name.starts_with(word) && name.size() > word.size() &&
               std::isupper(static_cast<unsigned char>(name[word.size()])) != 0;
    };
    const bool made = name.find('$') != npos ||
                      (!path.ends_with(".java") &&
                       (property("get") || property("set") || property("is") ||
                        ((name == "invoke" || name == "invokeSuspend") && of_a_lambda(holder))));
    return made ? std::string_view{} : name;
}

/// `at Desk.open (..)`, `at shop.Till.open(Till.java:12)`, `at Shop.Till.Open(Int32 n) in ..`.
std::string_view behind_at(std::string_view said, std::string_view path) {
    said = trimmed(said.substr(0, said.find('(')));
    if (const auto as = said.rfind(" [as "); as != npos) {
        said = said.substr(0, as);
    }
    if (said == "eval" || said.find('<') != npos) {
        return {}; // text that is run, `Till.<init>`, `Object.<anonymous>`
    }
    const auto name = last_name(said);
    if (of_the_jvm(path)) { // `open-impl`
        return said.find('-') == npos
                   ? of_jvm(name, said.substr(0, said.size() - name.size()), path)
                   : std::string_view{};
    }
    if (name == "default") {
        return {}; // of `export default function () {}`
    }
    const auto before = said.substr(0, said.size() - name.size());
    // `Desk.#open`, which is another one than `Desk.open`.
    return !name.empty() && before.ends_with('#') ? said.substr(before.size() - 1) : name;
}

/// `at Shop.Till.get_Total() in ..`: the property, and what the compiler calls its accessor.
FrameFunction dotnet_function(std::string_view said, std::string_view path) {
    const auto compiled = behind_at(said, path);
    const auto name = of_dotnet(compiled);
    return {std::string(name),
            name.empty() || name == compiled ? std::string() : std::string(compiled),
            before_name(said, compiled)};
}

/// Whether `operator` is a word of `name`: `shop::Till::operator()`, and not `operator_count`.
bool names_an_operator(std::string_view name) {
    constexpr std::string_view word = "operator";
    const auto part = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    for (auto at = name.find(word); at != npos; at = name.find(word, at + 1)) {
        const auto end = at + word.size();
        if ((at == 0 || !part(name[at - 1])) && (end == name.size() || !part(name[end]))) {
            return true;
        }
    }
    return false;
}

/// ASan's `#1 0x55 in shop::open(int) /src/till.cc:4`, gdb's `#1  open (n=1) at till.c:4`.
std::string_view numbered(std::string_view line, std::string_view path) {
    auto said = line.substr(0, line.rfind(path)); // whose folders may be called anything
    const auto begin = said.find_first_not_of(' ', said.find(' '));
    if (begin == npos) {
        return {};
    }
    said.remove_prefix(begin);
    const auto in = said.find(" in ");
    const bool address = said.starts_with("0x");
    if (address ? in == npos : said.find(") at ") == npos) {
        return {}; // PHP's `#1 till.php(4): open()` says what is called there
    }
    said = address ? said.substr(in + 4) : said;
    const auto name = trimmed(said.substr(0, said.find('('))); // C's has none: `open /src/till.c:4`
    if (name.find_first_of(" <") != npos || names_an_operator(name)) {
        return {}; // `void shop::open(int)`: a type, and what else
    }
    return last_name(name);
}

/// `shop/till.(*Till).open(0xc0, 0x1)`, `created by shop/till.open in goroutine 1`; what a function
/// in `open` runs is `open.func1`.
std::string_view of_go(std::string_view said) {
    constexpr std::string_view created = "created by ";
    if (said.starts_with(created)) {
        said.remove_prefix(created.size());
        said = said.substr(0, said.find(" in goroutine "));
    } else if (const auto open = said.rfind('('); said.ends_with(')') && open != npos) {
        said = said.substr(0, open);
    } else {
        return {};
    }
    if (said.ends_with("[...]")) {
        said.remove_suffix(5);
    }
    if (said.ends_with("-fm")) {
        said.remove_suffix(3);
    }
    for (auto dot = said.rfind('.'); dot != npos; dot = said.rfind('.')) {
        auto part = said.substr(dot + 1);
        for (const std::string_view made : {"func", "gowrap", "deferwrap"}) {
            part.remove_prefix(part.starts_with(made) ? made.size() : 0);
        }
        if (!std::ranges::all_of(part, digit)) {
            break;
        }
        said = said.substr(0, dot);
    }
    return last_name(said);
}

/// `3: shop::Till::open::{{closure}}::h0123456789abcdef`.
std::string_view of_rust(std::string_view said) {
    const auto colon = said.find(": ");
    if (colon == npos || !std::ranges::all_of(said.substr(0, colon), digit)) {
        return {};
    }
    if (const auto hash = said.rfind("::h"); hash != npos && said.size() - hash == 19) {
        said = said.substr(0, hash);
    }
    constexpr std::string_view closure = "::{{closure}}";
    while (said.ends_with(closure)) {
        said.remove_suffix(closure.size());
    }
    return last_name(said);
}

/// `(shop 0.1.0) lib/till.ex:4: Shop.Till.open/1`, `anonymous fn/1 in Shop.Till.open/1`.
std::string_view of_elixir(std::string_view said) {
    const auto slash = said.rfind('/');
    return slash == npos || !std::ranges::all_of(said.substr(slash + 1), digit)
               ? std::string_view{}
               : last_name(said.substr(0, slash));
}

} // namespace

FrameFunction function_of(std::string_view line, std::string_view before, std::string_view path) {
    const auto text = trimmed(line);
    if (path.ends_with(".rs") && text.starts_with("at ")) {
        return said_in(before, of_rust(trimmed(before)));
    }
    if (path.ends_with(".go") && line.starts_with('\t')) {
        return said_in(before, of_go(trimmed(before)));
    }
    if (text.starts_with("at ")) {
        if (text.find('(') == npos) {
            return {};
        }
        const auto said = text.substr(3);
        if (ends_in(path, {".cs", ".fs", ".vb"})) {
            return dotnet_function(said, path);
        }
        const auto name = behind_at(said, path);
        // V8 says the class of the object, whose base may be what has the function.
        return of_the_jvm(path) ? said_in(said, name) : FrameFunction{std::string(name), {}, {}};
    }
    if (text.starts_with('#')) {
        return said_in(text, numbered(text, path));
    }
    const auto at = text.find(path);
    if (at == npos) {
        return {};
    }
    // `", line 3, in open`, `:3:in 'open'`, `:3: in open`, `:3: Till.open/1`
    auto behind = text.substr(at + path.size());
    const auto number = behind.find_first_of("0123456789");
    if (number == npos) {
        return {};
    }
    behind.remove_prefix(number);
    behind.remove_prefix(std::min(behind.find_first_not_of("0123456789"), behind.size()));
    const auto said = behind.find_first_not_of(":, ");
    if (said == npos) {
        return {};
    }
    behind.remove_prefix(said);
    if (ends_in(path, {".ex", ".exs"})) {
        return said_in(behind, of_elixir(behind));
    }
    return said_in(behind, behind.starts_with("in ") ? behind_in(behind.substr(3), path)
                                                     : std::string_view{});
}

} // namespace ulsp::indexer::trace_detail
