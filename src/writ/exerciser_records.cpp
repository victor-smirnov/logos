// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7b (D4, U11): tiny-map records in Writ/C++ in place of Hermes
// TinyObjectBase, the way Memoria's hrpc/schema.hpp uses them (107 call sites):
// a record class over NamedCode keys, typed puts, get/expect, ArrayOf<T>.

#include <logos/core/named_code.hpp>
#include <logos/writ/document.hpp>
#include <logos/writ/stringify.hpp>
#include <logos/writ/view.hpp>

#include <cstdio>
#include <string>
#include <string_view>

using namespace logos::writ;
using logos::NamedCode;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

namespace {

// The shape of Memoria hrpc/schema.hpp Error: a record over two NamedCode fields.
inline constexpr NamedCode<uint8_t> ERROR_CODE{"CODE", 1};
inline constexpr NamedCode<uint8_t> ERROR_DESC{"DESC", 2};
inline constexpr NamedCode<uint8_t> ERROR_RETRY{"RETRY", 3};

class Error : public TinyObjectBase {
public:
    using TinyObjectBase::TinyObjectBase;
    int64_t code() const { return get(ERROR_CODE).value().as_i64().value(); }       // Hermes expect(CODE).to_i64()
    std::string_view description() const { return get(ERROR_DESC).value().as_str().value(); }
    bool has_retry() const noexcept { return get(ERROR_RETRY).has_value(); }
};

} // namespace

int main() {
    auto d = WritCtr::make();
    CHECK(d.has_value(), 1);

    // TinyObjectBase(HermesCtr&): the record's tiny map becomes the root.
    auto m = d->make_root_tiny_map(4);
    CHECK(m.has_value(), 2);
    Error e(*m);
    CHECK(e.is_not_null() && d->maybe_root()->is_tiny_map(), 3);

    // put(NamedCode, value) / put_t<DT> (22 + 10): typed puts by NamedCode.
    CHECK(e.object().put_i64(ERROR_CODE, 42).has_value(), 4);
    CHECK(e.object().put_str(ERROR_DESC, "no such key").has_value(), 5);
    CHECK(e.code() == 42 && e.description() == "no such key", 6);

    // get(NamedCode) (11) absent is nullopt; expect is get().value() and throws when absent.
    CHECK(!e.has_retry(), 7);
    bool threw = false;
    try { (void)e.get(ERROR_RETRY).value(); } catch (const std::bad_optional_access&) { threw = true; }
    CHECK(threw, 8);

    // The wide-value rules of make_int / box_u64 / box_f64.
    auto w = d->make_tiny_map_view(4);
    CHECK(w.has_value(), 9);
    CHECK(w->put_i64(0, INT64_MIN).has_value() && w->put_u64(1, UINT64_MAX).has_value(), 10);
    CHECK(w->put_f64(2, 2.5).has_value() && w->put_bool(3, true).has_value(), 11);
    Object wo = as_object(*w);
    CHECK(wo.get(uint8_t(0))->as_i64() == INT64_MIN && wo.get(uint8_t(1))->as_u64() == UINT64_MAX, 12);
    CHECK(wo.get(uint8_t(2))->as_f64() == 2.5 && wo.get(uint8_t(3))->as_bool() == true, 13);
    CHECK(wo.get(uint8_t(0))->kind_code() == tc::I64 && wo.get(uint8_t(1))->kind_code() == tc::U64, 14);

    // ArrayOf<T> (2): an array of records.
    auto arr = d->make_array(2);
    CHECK(arr.has_value(), 15);
    ArrayOf<Error> errs(*arr);
    for (int64_t i = 0; i < 3; ++i) {
        auto r = d->make_tiny_map_view(4);
        CHECK(r.has_value(), 16);
        Error ei(*r);
        CHECK(ei.object().put_i64(ERROR_CODE, 100 + i).has_value(), 17);
        CHECK(ei.object().put_str(ERROR_DESC, i == 1 ? "one" : "other").has_value(), 18);
        CHECK(errs.push_back(ei).has_value(), 19);
    }
    CHECK(errs.size() == 3 && errs.get(1).code() == 101 && errs.get(1).description() == "one", 20);
    CHECK(errs.get(2).code() == 102, 21);

    // A record read back from text: the same fields.
    std::string text = stringify_value(e.as_object().tagged());
    CHECK(text == "<Tiny> {1: 42, 2: \"no such key\"}", 22);

    std::printf("writ_exerciser_records: ok\n");
    return 0;
}
