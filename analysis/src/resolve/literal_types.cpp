#include "literal_types.hpp"

#include "analysis/extract/type_hints.hpp"

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

namespace {

constexpr std::string_view kArray = "Array<";
constexpr std::string_view kRest = "...";

} // namespace

std::optional<TypeIn> LiteralTypes::element(TypeIn in) {
    if (!in.type.starts_with(kArray) || !in.type.ends_with('>')) {
        return std::nullopt;
    }
    in.type = in.type.substr(kArray.size(), in.type.size() - kArray.size() - 1);
    return in;
}

std::optional<TypeIn> LiteralTypes::taken(SymRef target, std::uint32_t parameter) const {
    if (target.def == extract::kNone) {
        return std::nullopt;
    }
    auto list = lookup_->rec(target.file).surface().parameters_of(target.def);
    if (list.size() < 2) {
        return std::nullopt;
    }
    list = list.substr(1, list.size() - 2);
    for (std::uint32_t at = 0;; ++at) {
        const auto end = list.find(',');
        auto type = list.substr(0, end);
        const bool rest = type.starts_with(kRest);
        type.remove_prefix(rest ? kRest.size() : 0);
        const TypeIn in{.type = type, .file = target.file, .enclosing = target.def};
        if (rest || at == parameter) {
            return type.empty() ? std::nullopt : rest ? element(in) : std::optional(in);
        }
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        list.remove_prefix(end + 1);
    }
}

std::optional<TypeIn> LiteralTypes::at_call(std::string_view base, std::uint32_t enclosing) {
    const auto [taker, parameter] = extract::taken(base);
    const auto name = taker.empty() ? base.substr(0, base.find("()")) : taker;
    const auto callee = lookup_->by_name(name, RefContext::call, enclosing);
    if (!callee.certain() || callee.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    const auto target = callee.targets.front();
    return taker.empty() ? lookup_->type_of(target) : taken(target, parameter);
}

std::optional<SymRef> LiteralTypes::of(std::string_view hint, std::uint32_t enclosing) {
    const auto space = hint.find(' ');
    const auto base = hint.substr(0, space);
    std::optional<TypeIn> at;
    if (base.ends_with(')')) {
        at = at_call(base, enclosing);
    } else {
        at = TypeIn{
            .type = base, .file = lookup_->file_, .enclosing = enclosing, .at = lookup_->at_};
    }
    if (at && space != std::string_view::npos) {
        at = lookup_->walk(*at, hint.substr(space + 1));
    }
    if (!at) {
        return std::nullopt;
    }
    Lookup there(lookup_->ws_, at->file, lookup_->rec(at->file).surface(), lookup_->consulted_,
                 lookup_->stems_);
    there.at_ = at->at;
    auto proven = Provenance::resolved;
    const auto type = there.type_named(at->type, at->enclosing, proven);
    return proven == Provenance::resolved ? type : std::nullopt;
}

} // namespace ulsp::analysis::resolve
