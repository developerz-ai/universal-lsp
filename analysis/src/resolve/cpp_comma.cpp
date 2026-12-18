#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "file_record.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ulsp::analysis::resolve {

void CppLookup::associated_friends(CppFound& found, SymRef type, std::string_view name,
                                   const From& at) {
    const auto& facts = rec(type.file).surface();
    for (std::uint32_t row = 0; row < facts.defs.size(); ++row) {
        if (facts.defs.parent[row] == type.def &&
            (facts.defs.modifiers[row] & extract::kCppFriend) != 0 &&
            facts.str(facts.defs.name[row]) == name &&
            shown(type.file, facts.defs.name_range[row].bytes.end, at))
            add_target(found, {type.file, row}, at);
    }
}

std::optional<std::string> CppLookup::comma_type(std::string_view expression, std::size_t comma,
                                                 const From& at) {
    std::array<std::uint8_t, 2> cv{4, 4};
    std::size_t operand = 0;
    const auto value_type = [&](std::string_view value) -> std::string {
        const auto position = operand++;
        const auto first = value.find_first_not_of(" \t\r\n");
        const auto last = value.find_last_not_of(" \t\r\n");
        if (first == value.npos)
            return {};
        value = value.substr(first, last - first + 1);
        const auto split = value.rfind("::");
        if (split == value.npos)
            return {};
        const auto owners = resolve_path(value.substr(0, split), at);
        if (owners.uncertain || owners.found.size() != 1)
            return {};
        std::string result;
        for (const auto file : unit_->tu.files()) {
            const auto& facts = rec(file).surface();
            for (std::size_t i = 0; i < facts.bindings.size(); ++i) {
                const auto scope = facts.bindings.scope[i];
                const auto owner = scope == extract::kNone ? std::string_view{}
                                   : scope < facts.defs.size()
                                       ? facts.str(facts.defs.qualified_name[scope])
                                       : std::string_view{};
                if (owner != owners.found.front().space ||
                    facts.str(facts.bindings.name[i]) != value.substr(split + 2) ||
                    i >= facts.bindings.at.size() || !shown(file, facts.bindings.at[i], at))
                    continue;
                const auto spelling = facts.str(facts.bindings.type[i]);
                if (spelling.empty() || !result.empty())
                    return {};
                if (i < facts.bindings.cpp_cv.size())
                    cv[position] = facts.bindings.cpp_cv[i];
                result = spelling.find("::") == spelling.npos
                             ? std::string(owner) + "::" + std::string(spelling)
                             : std::string(spelling);
            }
        }
        return result;
    };
    const auto left_text = expression.substr(0, comma);
    const auto first = left_text.find_first_not_of(" \t\r\n");
    const auto last = left_text.find_last_not_of(" \t\r\n");
    const auto token =
        first == left_text.npos ? std::string_view{} : left_text.substr(first, last - first + 1);
    // Without a target integer model, a hexadecimal value can have different types.
    // Never treat it as an identifier and guess an overload from its spelling.
    if (token.starts_with("0x") || token.starts_with("0X"))
        return {};
    const auto suffix_at = token.find_first_not_of("0123456789");
    const auto integer_digits = token.substr(0, suffix_at);
    const auto suffix = suffix_at == token.npos ? std::string_view{} : token.substr(suffix_at);
    const bool unsigned_suffix =
        suffix == "u" || suffix == "U" || suffix == "ul" || suffix == "uL" || suffix == "Ul" ||
        suffix == "UL" || suffix == "lu" || suffix == "lU" || suffix == "Lu" || suffix == "LU" ||
        suffix == "ull" || suffix == "uLL" || suffix == "Ull" || suffix == "ULL" ||
        suffix == "llu" || suffix == "llU" || suffix == "LLu" || suffix == "LLU";
    const bool long_long_suffix =
        suffix.find("ll") != suffix.npos || suffix.find("LL") != suffix.npos;
    const bool long_suffix = !long_long_suffix && suffix.find_first_of("lL") != suffix.npos;
    const bool valid_suffix = suffix.empty() || unsigned_suffix || suffix == "l" || suffix == "L" ||
                              suffix == "ll" || suffix == "LL";
    const bool integer_literal = !integer_digits.empty() && valid_suffix;
    // The standard only guarantees a 16-bit int. Larger values need target widths
    // before even a suffix's first candidate can be selected confidently.
    if (integer_literal) {
        const bool octal = integer_digits.size() > 1 && integer_digits.front() == '0';
        const unsigned base = octal ? 8U : 10U;
        const unsigned limit = unsigned_suffix ? 65535U : 32767U;
        unsigned value = 0;
        for (const char digit : integer_digits) {
            const auto n = static_cast<unsigned>(digit - '0');
            if (n >= base || value > (limit - n) / base)
                return {};
            value = value * base + n;
        }
    }
    const bool float_suffix = token.ends_with('f') || token.ends_with('F');
    const auto number = float_suffix ? token.substr(0, token.size() - 1) : token;
    const auto exponent = number.find_first_of("eE");
    const auto mantissa = number.substr(0, exponent);
    const auto dot = mantissa.find('.');
    auto digits = [](std::string_view text) {
        return !text.empty() && text.find_first_not_of("0123456789") == text.npos;
    };
    bool valid_mantissa = digits(mantissa);
    if (dot != mantissa.npos && mantissa.find('.', dot + 1) == mantissa.npos) {
        const auto before = mantissa.substr(0, dot);
        const auto after = mantissa.substr(dot + 1);
        valid_mantissa = (digits(before) && (after.empty() || digits(after))) ||
                         (before.empty() && digits(after));
    }
    auto exponent_digits =
        exponent == number.npos ? std::string_view{} : number.substr(exponent + 1);
    if (!exponent_digits.empty() &&
        (exponent_digits.front() == '+' || exponent_digits.front() == '-'))
        exponent_digits.remove_prefix(1);
    const bool floating_literal = valid_mantissa &&
                                  (dot != mantissa.npos || exponent != number.npos) &&
                                  (exponent == number.npos || digits(exponent_digits));
    const bool bool_literal = token == "true" || token == "false";
    const bool literal = integer_literal || floating_literal || bool_literal;
    auto left = value_type(left_text);
    const auto right = value_type(expression.substr(comma + 1));
    if (literal) {
        left = bool_literal       ? "bool"
               : floating_literal ? (float_suffix ? "float" : "double")
               : long_long_suffix ? (unsigned_suffix ? "unsigned long long" : "long long")
               : long_suffix      ? (unsigned_suffix ? "unsigned long" : "long")
                                  : (unsigned_suffix ? "unsigned int" : "int");
        cv[0] = 0;
    }
    if (left.empty() || right.empty() || left.find('*') != left.npos ||
        right.find('*') != right.npos)
        return {};
    const auto left_scope = literal ? Scopes{} : resolve_path(left, at);
    const auto right_scope = resolve_path(right, at);
    if (left_scope.uncertain || right_scope.uncertain ||
        (!literal && left_scope.found.size() != 1) || right_scope.found.size() != 1 ||
        (!literal && left_scope.found.front().type.empty()) ||
        right_scope.found.front().type.empty())
        return {};
    bool uncertain = false;
    CppFound members;
    if (!literal) {
        for (const auto type : left_scope.found.front().type) {
            merge(members, class_level(type, "operator,", extract::RefContext::call, at));
        }
    }
    auto candidates = unqualified("operator,", extract::RefContext::call, {.offset = at.offset});
    std::vector<std::string> spaces;
    for (const auto* scope : {&left_scope, &right_scope}) {
        for (const auto& found : scope->found) {
            for (const auto symbol : found.type)
                associated_spaces(symbol, spaces, uncertain, 0, candidates, "operator,", at);
        }
    }
    for (const auto& space : spaces)
        merge(candidates, declared(space, "operator,", extract::RefContext::call, at));
    if (comma_uncertain(candidates, members, uncertain))
        return {};
    if (members.uncertain || members.hidden || (members.any() && candidates.any()) ||
        members.targets.size() > 1)
        return {};
    const auto declared_return = [&](std::string spelling,
                                     SymRef target) -> std::optional<std::string> {
        const auto open = spelling.find('<');
        const auto offset = rec(target.file).surface().defs.range[target.def].bytes.begin;
        const auto type = parameter_alias(spelling.substr(0, open), target, offset, at);
        if (!type)
            return {};
        spelling.replace(0, open, *type);
        return spelling;
    };
    if (members.targets.size() == 1) {
        if (cv[0] != 0 || cv[1] != 0)
            return {};
        const auto target = members.targets.front();
        const auto& facts = rec(target.file).surface();
        const auto& cpp = *facts.cpp;
        const auto it = std::ranges::lower_bound(cpp.arity.function, target.def);
        if (it == cpp.arity.function.end() || *it != target.def)
            return {};
        const auto row = static_cast<std::size_t>(it - cpp.arity.function.begin());
        if (cpp.arity.most[row] != 1 || cpp.arity.parameters[row] == extract::kUnknownParameters ||
            (cpp.arity.shape[row] & extract::cpp_shape::rvalue_qualified) != 0)
            return {};
        std::string parameter;
        for (std::size_t i = 0; i < cpp.parameter_owner.size(); ++i) {
            if (cpp.parameter_owner[i] != target.def)
                continue;
            if (!parameter.empty())
                return {};
            for (char c : facts.str(cpp.parameter_type[i]))
                if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
                    parameter += c;
        }
        if (parameter != right)
            return {};
        const auto result = facts.str(facts.defs.type[target.def]);
        return result.empty() ? std::nullopt : declared_return(std::string(result), target);
    }
    std::optional<std::string> result;
    std::optional<SymRef> result_target;
    std::array<int, 2> best{};
    bool ambiguous = false;
    std::vector<std::array<int, 2>> conversions;
    for (const auto candidate : candidates.targets) {
        const auto& facts = rec(candidate.file).surface();
        if (cpp_is_function_template(facts, candidate.def)) {
            auto substituted = comma_template_result(candidate, left, right, cv[0], cv[1]);
            if (substituted) {
                const auto open = substituted->find('<');
                if (open != std::string::npos) {
                    const auto offset = facts.defs.range[candidate.def].bytes.begin;
                    const auto type =
                        parameter_alias(substituted->substr(0, open), candidate, offset, at);
                    if (!type)
                        return {};
                    substituted->replace(0, open, *type);
                }
            }
            return substituted;
        }
        if (cv[0] != 0 || cv[1] != 0)
            return {};
        const auto& cpp = *facts.cpp;
        std::vector<std::string_view> params;
        std::vector<std::uint32_t> offsets;
        for (std::size_t i = 0; i < cpp.parameter_owner.size(); ++i)
            if (cpp.parameter_owner[i] == candidate.def) {
                params.push_back(facts.str(cpp.parameter_type[i]));
                offsets.push_back(cpp.parameter_offset[i]);
            }
        if (params.size() != 2)
            return {};
        const auto compact = [](std::string_view value) {
            std::string normalized;
            for (char c : value)
                if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
                    normalized += c;
            return normalized;
        };
        const auto derived_from = [&](const Scopes& scopes, std::string_view base_name) {
            if (scopes.uncertain || scopes.found.size() != 1 ||
                scopes.found.front().type.size() != 1)
                return false;
            unsigned matches = 0;
            bool unknown = false;
            const auto visit = [&](const auto& self, SymRef type, int depth) -> void {
                const auto& record = rec(type.file);
                const auto& source = record.surface();
                if (compact(source.str(source.defs.qualified_name[type.def])) == base_name) {
                    ++matches;
                    return;
                }
                Lookup there(ws_, type.file, source, lookup_.consulted_, lookup_.stems_);
                for (const auto row : record.bases.find(type.def)) {
                    const auto base = depth < 4 ? there.proven_base(row) : std::nullopt;
                    if (!base || *base == type)
                        unknown = true;
                    else
                        self(self, *base, depth + 1);
                }
            };
            visit(visit, scopes.found.front().type.front(), 0);
            return !unknown && matches == 1;
        };
        const auto rank = [&](std::string_view parameter, std::string_view argument,
                              std::size_t i) {
            auto text = compact(parameter);
            const bool was_const = text.starts_with("const");
            if (was_const)
                text.erase(0, 5);
            if (was_const && !text.ends_with('&'))
                return -1;
            const bool reference = text.ends_with('&') && !text.ends_with("&&");
            if (reference)
                text.pop_back();
            if (text != compact(argument)) {
                if (const auto alias = parameter_alias(text, candidate, offsets[i], at))
                    text = compact(*alias);
            }
            if (text != compact(argument) && reference &&
                derived_from(i == 0 ? left_scope : right_scope, text))
                return 3;
            if (text != compact(argument))
                return -1;
            return reference && was_const ? 1 : reference ? 0 : 2;
        };
        // A named lvalue cannot bind a same-type rvalue reference.
        const auto rejects_lvalue = [&](std::string_view parameter, std::string_view argument) {
            auto text = compact(parameter);
            if (!text.ends_with("&&"))
                return false;
            text.resize(text.size() - 2);
            if (text.starts_with("const"))
                text.erase(0, 5);
            return text == compact(argument);
        };
        if (rejects_lvalue(params[0], left) || rejects_lvalue(params[1], right))
            continue;
        auto ranks = std::array{rank(params[0], left, 0), rank(params[1], right, 1)};
        if (token == "0" && ranks[0] < 0 && compact(params[0]).ends_with('*'))
            ranks[0] = 3;
        if (ranks[0] < 0 || ranks[1] < 0) {
            if (literal && ranks[0] < 0 && compact(params[0]).ends_with('*')) {
                continue;
            }
            const auto primitive = [&](std::string_view p) {
                const auto s = compact(p);
                return s == "int" || s == "bool" || s == "double" || s == "float" || s == "char" ||
                       s == "short" || s == "long" || s == "unsigned" || s == "unsignedint" ||
                       s == "unsignedlong" || s == "longlong" || s == "unsignedlonglong";
            };
            if ((ranks[0] < 0 && !primitive(params[0])) || (ranks[1] < 0 && !primitive(params[1])))
                return {};
            conversions.push_back(ranks);
            continue;
        }
        const auto spelling = facts.str(facts.defs.type[candidate.def]);
        if (spelling.empty())
            return {};
        if (!result) {
            result = std::string(spelling);
            result_target = candidate;
            best = ranks;
        } else if (((ranks[0] == 2) != (best[0] == 2) && ranks[0] != 3 && best[0] != 3) ||
                   ((ranks[1] == 2) != (best[1] == 2) && ranks[1] != 3 && best[1] != 3)) {
            return {};
        } else if (ranks[0] <= best[0] && ranks[1] <= best[1] && ranks != best) {
            result = std::string(spelling);
            result_target = candidate;
            best = ranks;
            ambiguous = false;
        } else if (!(best[0] <= ranks[0] && best[1] <= ranks[1] && ranks != best)) {
            ambiguous = true;
        }
    }
    if (ambiguous)
        return {};
    for (const auto& ranks : conversions) {
        if (!result || (ranks[0] >= 0 && ranks[0] != best[0]) ||
            (ranks[1] >= 0 && ranks[1] != best[1]))
            return {};
    }
    return result ? declared_return(*result, *result_target) : std::optional<std::string>{right};
}

} // namespace ulsp::analysis::resolve
