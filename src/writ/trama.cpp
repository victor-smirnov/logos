// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R10: Trama on the C++ side (see logos/writ/trama.hpp). The render walk
// mirrors logos.std.wql.trama_render (the Logos `trama!` emitter) statement by
// statement, and the EL operators mirror logos.std.wql.el: integer arithmetic is
// checked (an overflow or a zero divisor is an Error, never a trap), an integer
// meets a float as a float, `+` joins two strings, a value renders by its own
// type (a float as Rust's `Display` prints it).
#include <logos/writ/trama.hpp>

#include "trama_parser.hpp"
#include "el_ir.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <vector>

namespace logos::writ::trama {

AnyVal parse(std::string_view text, WritCtr& doc) {
    TramaParser p(text, doc);
    return p.parse_tpl();
}

namespace {

// The schema codes and field keys of the two IR families (trama.logos, el_ir.logos).
constexpr uint64_t kTText = 0x0013'0000'0000'0000, kTVar = kTText + 1, kTFor = kTText + 2,
                   kTIf = kTText + 3, kTSet = kTText + 4;
constexpr uint8_t kNext = 1, kVar = 6, kExpr = 7, kBody = 8, kAlt = 9, kText = 0;
using namespace el_ir;   // the SExpr codes (el_ir.hpp)
// SBin / SUn operator ids (logos.std.wql.el OP_*).
enum : int64_t { OR = 1, AND, EQ, NE, LT, LE, GT, GE, ADD, SUB, MUL, DIV, MOD, BAND, BOR, BXOR, SHL, SHR };
enum : int64_t { NOT = 1, NEG };

using Result = std::expected<Value, Error>;

Value null_v() { return Value{std::monostate{}}; }

// A context node as a render value: scalars by value, an array or a map in place.
Value of_object(const Object& o) {
    if (o.is_null()) return null_v();
    if (auto b = o.as_bool()) return Value{*b};
    if (o.is_float()) return Value{*o.as_f64()};
    if (o.is_int()) {
        if (auto i = o.as_i64()) return Value{*i};
        return Value{double(*o.as_u64())};   // past i64: there is no u64 value here
    }
    if (o.is_string()) return Value{std::string(*o.as_str())};
    return Value{o};
}

// Rust's `f64` Display: the shortest digits that read back, never an exponent.
void push_f64(std::string& out, double x) {
    if (std::isnan(x)) { out += "NaN"; return; }
    if (std::isinf(x)) { out += x < 0 ? "-inf" : "inf"; return; }
    char buf[400];
    auto r = std::to_chars(buf, buf + sizeof buf, x, std::chars_format::fixed);
    out.append(buf, r.ptr);
}


class Renderer {
public:
    Renderer(MemHolder* tree, const Object& ctx, const Udfs* udfs) : tree_(tree), ctx_(ctx), udfs_(udfs) {}

    std::expected<void, Error> stmts(AnyVal list) {
        if (list.is_null()) return {};
        Object o(list, tree_);
        if (o.is_tiny_map()) return stmt(o);            // an `elif`: one TIf in `alt`
        for (uint64_t i = 0; i < o.size(); ++i)
            if (auto r = stmt(*o.at(i)); !r) return r;
        return {};
    }

    std::string out;

private:
    MemHolder*   tree_;
    const Object& ctx_;
    const Udfs*  udfs_;
    std::vector<std::pair<std::string, Value>> env_;   // innermost last

    AnyVal field(const Object& n, uint8_t k) const { auto f = n.get(k); return f ? f->tagged() : AnyVal{}; }
    std::string_view name(const Object& n, uint8_t k) const {
        auto f = n.get(k);
        return f && f->is_string() ? *f->as_str() : std::string_view{};
    }
    size_t at(const Object& n, uint8_t k) const { auto f = n.get(k); return f ? size_t(f->as_i64().value_or(0)) : 0; }
    Error fault(const Object& n, uint8_t soff, std::string what) const { return Error{std::move(what), at(n, soff)}; }

    // Each body is a scope: a `set` or a loop var inside it ends with it.
    std::expected<void, Error> scoped(AnyVal list) {
        const size_t mark = env_.size();
        auto r = stmts(list);
        env_.resize(mark);
        return r;
    }

    std::expected<void, Error> stmt(const Object& s) {
        switch (code(s)) {
        case kTText: {
            // The run's value: the template escapes `\{ \} \` \\` decoded.
            std::string_view t = name(s, kText);
            for (size_t i = 0; i < t.size(); ++i) {
                if (t[i] == '\\' && i + 1 < t.size() &&
                    (t[i + 1] == '{' || t[i + 1] == '}' || t[i + 1] == '`' || t[i + 1] == '\\')) {
                    out += t[++i];
                    continue;
                }
                out += t[i];
            }
            return {};
        }
        case kTVar: {
            auto v = eval(field(s, kExpr));
            if (!v) return std::unexpected(v.error());
            return push(*v, Object(field(s, kExpr), tree_));
        }
        case kTSet: {
            auto v = eval(field(s, kExpr));
            if (!v) return std::unexpected(v.error());
            bind(std::string(name(s, kVar)), std::move(*v));
            return {};
        }
        case kTIf: {
            auto c = eval(field(s, kExpr));
            if (!c) return std::unexpected(c.error());
            auto t = truthy(*c, Object(field(s, kExpr), tree_));
            if (!t) return std::unexpected(t.error());
            return scoped(*t ? field(s, kBody) : field(s, kAlt));
        }
        case kTFor: {
            const Object e(field(s, kExpr), tree_);
            auto c = eval(e.tagged());
            if (!c) return std::unexpected(c.error());
            if (std::holds_alternative<std::monostate>(c->v)) return {};   // a null collection: no rows
            const Object* arr = std::get_if<Object>(&c->v);
            if (!arr || !arr->is_array()) return std::unexpected(fault(e, soff_of(e), "`for` over a value that is not an array"));
            const std::string var(name(s, kVar));
            for (uint64_t i = 0; i < arr->size(); ++i) {
                const size_t mark = env_.size();
                env_.emplace_back(var, of_object(*arr->at(i)));
                auto r = stmts(field(s, kBody));
                env_.resize(mark);
                if (!r) return r;
            }
            return {};
        }
        default:
            return std::unexpected(Error{"not a Trama statement", 0});
        }
    }

    void bind(std::string n, Value v) {
        env_.emplace_back(std::move(n), std::move(v));
    }

    std::expected<void, Error> push(const Value& v, const Object& e) {
        return std::visit([&](const auto& x) -> std::expected<void, Error> {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, std::monostate>) {}
            else if constexpr (std::is_same_v<T, bool>) out += x ? "true" : "false";
            else if constexpr (std::is_same_v<T, int64_t>) out += std::to_string(x);
            else if constexpr (std::is_same_v<T, double>) push_f64(out, x);
            else if constexpr (std::is_same_v<T, std::string>) out += x;
            else return std::unexpected(fault(e, soff_of(e), "`{{ }}` of an array or a map"));
            return {};
        }, v.v);
    }

    static uint8_t soff_of(const Object& e) { return soff_field(e); }

    // Jinja truthiness: a bool as is, a number non-zero, a string non-empty, null false.
    std::expected<bool, Error> truthy(const Value& v, const Object& e) const {
        if (auto b = std::get_if<bool>(&v.v)) return *b;
        if (auto i = std::get_if<int64_t>(&v.v)) return *i != 0;
        if (auto d = std::get_if<double>(&v.v)) return *d != 0.0;
        if (auto s = std::get_if<std::string>(&v.v)) return !s->empty();
        if (std::holds_alternative<std::monostate>(v.v)) return false;
        return std::unexpected(fault(e, soff_of(e), "an array or a map as a condition"));
    }

    Result lookup(std::string_view n, const Object& e) const {
        for (auto it = env_.rbegin(); it != env_.rend(); ++it)
            if (it->first == n) return it->second;
        if (auto f = ctx_.get(n)) return of_object(*f);
        return std::unexpected(fault(e, soff_of(e), "no `" + std::string(n) + "` in the context"));
    }

    Result eval(AnyVal node) {
        const Object e(node, tree_);
        switch (code(e)) {
        case kSLit: {
            const Object v(field(e, 0), tree_);
            if (v.is_int() && v.as_i64() == std::numeric_limits<int64_t>::min() && name(e, 2) != "-9223372036854775808")
                return std::unexpected(fault(e, 1, "Overflow"));   // a literal past i64 (el_lit_poison)
            if (v.is_string()) {
                std::string sv;
                // An escape outside Rust's set: trama! refuses the template (X4a), so
                // the interpreter does not render it either.
                if (!el_str_unescape(*v.as_str(), sv)) return std::unexpected(fault(e, 1, "an escape outside Rust's set"));
                return Value{std::move(sv)};
            }
            return of_object(v);
        }
        case kSField: {
            AnyVal base = field(e, 0);
            if (base.is_null()) return lookup(name(e, 1), e);
            auto b = eval(base);
            if (!b) return b;
            if (std::holds_alternative<std::monostate>(b->v)) return null_v();
            const Object* o = std::get_if<Object>(&b->v);
            if (!o || !o->is_map()) return std::unexpected(fault(e, 2, "`." + std::string(name(e, 1)) + "` of a value that is not a map"));
            auto f = o->get(name(e, 1));
            if (!f) return std::unexpected(fault(e, 2, "no field `" + std::string(name(e, 1)) + "`"));
            return of_object(*f);
        }
        case kSParam: case kSVar:
            return lookup(name(e, 0), e);
        case kSUn: {
            auto a = eval(field(e, 1));
            if (!a) return a;
            const int64_t op = Object(field(e, 0), tree_).as_i64().value_or(0);
            if (op == NOT) { auto t = truthy(*a, e); if (!t) return std::unexpected(t.error()); return Value{!*t}; }
            if (auto i = std::get_if<int64_t>(&a->v)) {
                if (*i == std::numeric_limits<int64_t>::min()) return std::unexpected(fault(e, 2, "Overflow"));
                return Value{-*i};
            }
            if (auto d = std::get_if<double>(&a->v)) return Value{-*d};
            return std::unexpected(fault(e, 2, "unary `-` of a value that is not a number"));
        }
        case kSBin: return binary(e);
        case kSCond: {
            auto c = eval(field(e, 0));
            if (!c) return c;
            auto t = truthy(*c, e);
            if (!t) return std::unexpected(t.error());
            return eval(field(e, *t ? 1 : 2));
        }
        case kSCast: return cast(e);
        case kSIndex: return index(e);
        case kSCall: return call(e);
        default:
            return std::unexpected(fault(e, soff_of(e), "an expression Trama does not render (a tuple or a comprehension)"));
        }
    }

    static bool num(const Value& v, double& d) {
        if (auto i = std::get_if<int64_t>(&v.v)) { d = double(*i); return true; }
        if (auto f = std::get_if<double>(&v.v)) { d = *f; return true; }
        return false;
    }

    Result binary(const Object& e) {
        const int64_t op = Object(field(e, 0), tree_).as_i64().value_or(0);
        auto l = eval(field(e, 1));
        if (!l) return l;
        if (op == AND || op == OR) {   // short-circuit, on truthiness
            auto lt = truthy(*l, e);
            if (!lt) return std::unexpected(lt.error());
            if (op == AND ? !*lt : *lt) return Value{*lt};
            auto r = eval(field(e, 2));
            if (!r) return r;
            auto rt = truthy(*r, e);
            if (!rt) return std::unexpected(rt.error());
            return Value{*rt};
        }
        auto r = eval(field(e, 2));
        if (!r) return r;
        auto bad = [&](const char* what) -> Result { return std::unexpected(fault(e, 3, what)); };
        const auto* li = std::get_if<int64_t>(&l->v);
        const auto* ri = std::get_if<int64_t>(&r->v);
        // An integer meets a float only as two literals (the const fold): `n.f * 2`
        // is refused as in Rust, as `trama!` refuses it.
        const bool lf = std::holds_alternative<double>(l->v), rf = std::holds_alternative<double>(r->v);
        if (((li && rf) || (lf && ri)) &&
            !(code(Object(field(e, 1), tree_)) == kSLit && code(Object(field(e, 2), tree_)) == kSLit))
            return bad("an integer and a float in one operator: convert one side with `as`");
        const auto* ls = std::get_if<std::string>(&l->v);
        const auto* rs = std::get_if<std::string>(&r->v);
        if (op >= EQ && op <= GE) {
            int c = 0;
            if (li && ri) c = (*li > *ri) - (*li < *ri);
            else if (ls && rs) c = ls->compare(*rs) < 0 ? -1 : ls->compare(*rs) > 0;
            else if (double a, b; num(*l, a) && num(*r, b)) {
                if (std::isnan(a) || std::isnan(b)) return Value{op == NE};
                c = (a > b) - (a < b);
            } else if (op == EQ || op == NE) {
                const auto* lb = std::get_if<bool>(&l->v); const auto* rb = std::get_if<bool>(&r->v);
                const bool ln = std::holds_alternative<std::monostate>(l->v), rn = std::holds_alternative<std::monostate>(r->v);
                if (lb && rb) c = *lb != *rb;
                else if (ln || rn) c = !(ln && rn);
                else return bad("`==` of values of two types");
            } else return bad("an order of values that are not two numbers or two strings");
            switch (op) {
            case EQ: return Value{c == 0}; case NE: return Value{c != 0};
            case LT: return Value{c < 0};  case LE: return Value{c <= 0};
            case GT: return Value{c > 0};  default: return Value{c >= 0};
            }
        }
        if (op == ADD && ls && rs) return Value{*ls + *rs};
        if (li && ri) {
            int64_t a = *li, b = *ri, v = 0;
            switch (op) {
            case ADD: if (__builtin_add_overflow(a, b, &v)) return bad("Overflow"); return Value{v};
            case SUB: if (__builtin_sub_overflow(a, b, &v)) return bad("Overflow"); return Value{v};
            case MUL: if (__builtin_mul_overflow(a, b, &v)) return bad("Overflow"); return Value{v};
            case DIV: case MOD:
                if (b == 0) return bad("DivByZero");
                if (a == std::numeric_limits<int64_t>::min() && b == -1) return bad("Overflow");
                return Value{op == DIV ? a / b : a % b};
            case BAND: return Value{a & b};
            case BOR:  return Value{a | b};
            case BXOR: return Value{a ^ b};
            case SHL: case SHR:
                if (b < 0 || b >= 64) return bad("Overflow");
                return Value{op == SHL ? int64_t(uint64_t(a) << b) : a >> b};
            }
        }
        if (double a, b; num(*l, a) && num(*r, b) && op >= ADD && op <= MOD) {
            switch (op) {
            case ADD: return Value{a + b}; case SUB: return Value{a - b};
            case MUL: return Value{a * b}; case DIV: return Value{a / b};
            default:  return Value{std::fmod(a, b)};
            }
        }
        return bad("an operator over values it does not take");
    }

    // `base[i]`: an array element by an integer, a map value by a string key.
    // Out of range, a negative index or an absent key is `Index` (ElError::Index).
    Result index(const Object& e) {
        auto b = eval(field(e, 0));
        if (!b) return b;
        auto k = eval(field(e, 1));
        if (!k) return k;
        const Object* o = std::get_if<Object>(&b->v);
        if (o && o->is_array()) {
            const auto* i = std::get_if<int64_t>(&k->v);
            if (!i) return std::unexpected(fault(e, 2, "an array index that is not an integer"));
            if (*i < 0 || uint64_t(*i) >= o->size()) return std::unexpected(fault(e, 2, "Index"));
            return of_object(*o->at(uint64_t(*i)));
        }
        if (o && o->is_map()) {
            const auto* key = std::get_if<std::string>(&k->v);
            if (!key) return std::unexpected(fault(e, 2, "a map index that is not a string"));
            auto f = o->get(*key);
            if (!f) return std::unexpected(fault(e, 2, "Index"));
            return of_object(*f);
        }
        return std::unexpected(fault(e, 2, "indexing a value that is not an array or a map"));
    }

    Result cast(const Object& e) {
        auto a = eval(field(e, 0));
        if (!a) return a;
        const std::string_view ty = name(e, 1);
        double d = 0;
        if (ty == "f64" || ty == "f32") {
            if (!num(*a, d)) return std::unexpected(fault(e, 2, "`as` a float of a value that is not a number"));
            return Value{ty == "f32" ? double(float(d)) : d};
        }
        int64_t i = 0;
        if (auto p = std::get_if<int64_t>(&a->v)) i = *p;
        else if (auto f = std::get_if<double>(&a->v)) {   // Rust `as`: truncate, saturate, NaN is 0
            i = std::isnan(*f) ? 0 : *f >= 9.2233720368547758e18 ? std::numeric_limits<int64_t>::max()
                : *f <= -9.2233720368547758e18 ? std::numeric_limits<int64_t>::min() : int64_t(*f);
        } else if (auto b = std::get_if<bool>(&a->v)) i = *b;
        else return std::unexpected(fault(e, 2, "`as` an integer of a value that is not a number"));
        // Rust `as` to a narrower integer keeps the low bits.
        if (ty == "i8") return Value{int64_t(int8_t(i))};
        if (ty == "i16") return Value{int64_t(int16_t(i))};
        if (ty == "i32") return Value{int64_t(int32_t(i))};
        if (ty == "u8") return Value{int64_t(uint8_t(i))};
        if (ty == "u16") return Value{int64_t(uint16_t(i))};
        if (ty == "u32") return Value{int64_t(uint32_t(i))};
        if (ty == "i64" || ty == "isize" || ty == "u64" || ty == "usize") return Value{i};
        return std::unexpected(fault(e, 2, "`as " + std::string(ty) + "`"));
    }

    Result call(const Object& e) {
        const std::string fname(name(e, 0));
        std::vector<Value> args;
        if (AnyVal aw = field(e, 1); !aw.is_null()) {
            const Object list(field(Object(aw, tree_), 1), tree_);
            for (uint64_t i = 0; i < list.size(); ++i) {
                auto v = eval(list.at(i)->tagged());
                if (!v) return v;
                args.push_back(std::move(*v));
            }
        }
        auto bad = [&](std::string what) -> Result { return std::unexpected(fault(e, 2, std::move(what))); };
        auto str = [&](size_t i) { return std::get_if<std::string>(&args[i].v); };
        auto int_ = [&](size_t i) { return std::get_if<int64_t>(&args[i].v); };
        const size_t n = args.size();
        if (fname == "len" && n == 1) {
            if (auto s = str(0)) return Value{int64_t(s->size())};
            if (auto o = std::get_if<Object>(&args[0].v)) return Value{int64_t(o->size())};
            return bad("`len` of a value that is not a string, an array or a map");
        }
        if ((fname == "upper" || fname == "lower") && n == 1) {
            auto s = str(0);
            if (!s) return bad("`" + fname + "` of a value that is not a string");
            std::string r = *s;
            for (char& c : r)   // ASCII only, as wql_upper / wql_lower
                c = fname == "upper" ? (c >= 'a' && c <= 'z' ? char(c - 32) : c) : (c >= 'A' && c <= 'Z' ? char(c + 32) : c);
            return Value{std::move(r)};
        }
        if ((fname == "contains" || fname == "starts_with") && n == 2) {
            auto a = str(0), b = str(1);
            if (!a || !b) return bad("`" + fname + "` of values that are not strings");
            return Value{fname == "contains" ? a->find(*b) != std::string::npos : a->starts_with(*b)};
        }
        if ((fname == "is_some" || fname == "is_none") && n == 1)
            return Value{std::holds_alternative<std::monostate>(args[0].v) == (fname == "is_none")};
        if (fname == "unwrap_or" && n == 2)
            return std::holds_alternative<std::monostate>(args[0].v) ? args[1] : args[0];
        if ((fname == "min" || fname == "max") && n == 2) {
            if (int_(0) && int_(1)) return (fname == "min") == (*int_(0) <= *int_(1)) ? args[0] : args[1];
            return bad("`" + fname + "` takes two integers");
        }
        if (fname == "substr" && n == 3) {   // wql_substr: a byte range, clamped
            auto s = str(0); auto i = int_(1); auto k = int_(2);
            if (!s || !i || !k) return bad("`substr` takes a string and two integers");
            if (*i < 0 || uint64_t(*i) > s->size()) return Value{std::string()};
            size_t end = s->size();
            if (*k >= 0 && uint64_t(*k) < s->size() - size_t(*i)) end = size_t(*i) + size_t(*k);
            return Value{s->substr(size_t(*i), end - size_t(*i))};
        }
        if (fname == "to_string" && n == 1) {
            if (auto i = int_(0)) return Value{std::to_string(*i)};
            return bad("`to_string` of a value that is not an integer");
        }
        if (fname == "to_number" && n == 1) {   // Rust `str::parse::<i64>`
            auto s = str(0);
            if (!s) return bad("`to_number` of a value that is not a string");
            std::string_view t = *s;
            if (!t.empty() && t[0] == '+') t.remove_prefix(1);
            if (t.empty() || t == "-") return bad("Parse");
            for (size_t k = t[0] == '-' ? 1 : 0; k < t.size(); ++k)
                if (t[k] < '0' || t[k] > '9') return bad("Parse");
            int64_t v = 0;
            auto r = std::from_chars(t.data(), t.data() + t.size(), v);
            if (r.ec == std::errc::result_out_of_range) return bad("Overflow");
            return Value{v};
        }
        if (fname == "pow" && n == 2) {   // i64::checked_pow(e as u32)
            auto b = int_(0); auto x = int_(1);
            if (!b || !x) return bad("`pow` takes two integers");
            if (*x < 0 || *x > 4294967295LL) return bad("Overflow");
            int64_t acc = 1, base = *b;
            for (int64_t k = *x; k > 0; k /= 2) {
                if (k % 2 == 1 && __builtin_mul_overflow(acc, base, &acc)) return bad("Overflow");
                if (k > 1 && __builtin_mul_overflow(base, base, &base)) return bad("Overflow");
            }
            return Value{acc};
        }
        if (udfs_)
            if (auto it = udfs_->find(fname); it != udfs_->end()) {
                auto r = it->second(std::span<const Value>(args));
                if (!r) return std::unexpected(Error{r.error().what, at(e, 2)});
                return r;
            }
        return bad("no function `" + fname + "` of " + std::to_string(n) + " argument(s)");
    }
};

} // namespace

std::expected<Template, Error> Template::compile(std::string_view text) {
    auto doc = make_doc(std::max<size_t>(4096, text.size() * 8));
    if (!doc) return std::unexpected(Error{"out of memory", 0});
    AnyVal root = parse(text, *doc);
    if (root.is_null()) return std::unexpected(Error{"template parse error", 0});
    return Template(std::move(*doc), root);
}

std::expected<std::string, Error> Template::render(const Object& ctx, const Udfs* udfs) const {
    Renderer r(doc_.holder(), ctx, udfs);
    if (auto s = r.stmts(root_); !s) return std::unexpected(s.error());
    return std::move(r.out);
}

std::expected<std::string, Error> render(std::string_view text, const Object& ctx, const Udfs* udfs) {
    auto t = Template::compile(text);
    if (!t) return std::unexpected(t.error());
    return t->render(ctx, udfs);
}

} // namespace logos::writ::trama
