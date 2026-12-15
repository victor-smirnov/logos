#pragma once
// ADR 0030 S8 row 3 — the ONE operator table: an operator spelling to its
// lang trait, the trait's method, and (for the arithmetic / bitwise ones) the
// compound-assignment twin. Sema's operator lowering, compound assignment,
// the bounded-type-parameter `Output` question and mono's re-dispatch all read
// it; a copy per site is how mono came to know no bitwise operator.

#include <string_view>

namespace logos::compiler {

struct OpLangItem {
    std::string_view op;
    std::string_view trait;          // the lang trait (`Add`, `PartialEq`, `PartialOrd`, `Neg`)
    std::string_view method;         // its method (`add`, `eq`, `lt`, `neg`)
    std::string_view assign_trait;   // `AddAssign`, empty for comparisons / unary
    std::string_view assign_method;  // `add_assign`
    std::string_view lang;           // the trait's `#[lang]` name (`add`, `partial_eq`, `partial_ord`, `neg`)
    // The builtin operator's class over primitives: the kinds it takes, whether its operands share a type.
    enum class Class { Arith, Bit, Shift, Compare, Unary } cls = Class::Unary;
    // A by-value operator trait with an `Output` (arithmetic, bitwise, shift).
    bool has_output() const noexcept { return !assign_trait.empty(); }
};

inline const OpLangItem* binary_op_item(std::string_view op) noexcept {
    static constexpr OpLangItem kBinary[] = {
        {"+",  "Add",    "add",    "AddAssign",    "add_assign", "add", OpLangItem::Class::Arith},
        {"-",  "Sub",    "sub",    "SubAssign",    "sub_assign", "sub", OpLangItem::Class::Arith},
        {"*",  "Mul",    "mul",    "MulAssign",    "mul_assign", "mul", OpLangItem::Class::Arith},
        {"/",  "Div",    "div",    "DivAssign",    "div_assign", "div", OpLangItem::Class::Arith},
        {"%",  "Rem",    "rem",    "RemAssign",    "rem_assign", "rem", OpLangItem::Class::Arith},
        {"&",  "BitAnd", "bitand", "BitAndAssign", "bitand_assign", "bitand", OpLangItem::Class::Bit},
        {"|",  "BitOr",  "bitor",  "BitOrAssign",  "bitor_assign", "bitor", OpLangItem::Class::Bit},
        {"^",  "BitXor", "bitxor", "BitXorAssign", "bitxor_assign", "bitxor", OpLangItem::Class::Bit},
        {"<<", "Shl",    "shl",    "ShlAssign",    "shl_assign", "shl", OpLangItem::Class::Shift},
        {">>", "Shr",    "shr",    "ShrAssign",    "shr_assign", "shr", OpLangItem::Class::Shift},
        {"==", "PartialEq",  "eq", {}, {}, "partial_eq", OpLangItem::Class::Compare},
        {"!=", "PartialEq",  "ne", {}, {}, "partial_eq", OpLangItem::Class::Compare},
        {"<",  "PartialOrd", "lt", {}, {}, "partial_ord", OpLangItem::Class::Compare},
        {"<=", "PartialOrd", "le", {}, {}, "partial_ord", OpLangItem::Class::Compare},
        {">",  "PartialOrd", "gt", {}, {}, "partial_ord", OpLangItem::Class::Compare},
        {">=", "PartialOrd", "ge", {}, {}, "partial_ord", OpLangItem::Class::Compare},
    };
    for (auto& it : kBinary) if (it.op == op) return &it;
    return nullptr;
}

inline const OpLangItem* unary_op_item(std::string_view op) noexcept {
    static constexpr OpLangItem kUnary[] = {
        {"-", "Neg", "neg", {}, {}, "neg"},
        {"!", "Not", "not", {}, {}, "not"},
    };
    for (auto& it : kUnary) if (it.op == op) return &it;
    return nullptr;
}

} // namespace logos::compiler
