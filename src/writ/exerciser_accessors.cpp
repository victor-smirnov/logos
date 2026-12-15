// Logos project — https://github.com/victor-smirnov/logos
//
// ADR 0062 R7a (D4, U11): the Writ/C++ accessors Memoria/C++ needs in place of
// Hermes, one check per Hermes call site shape (the census: ~/.claude/jobs tools
// hermes_callsite_census.sh). Each block names the Hermes spelling it replaces.

#include <logos/writ/document.hpp>
#include <logos/writ/text_parser.hpp>
#include <logos/writ/view.hpp>

#include <cmath>
#include <cstdio>
#include <string_view>

using namespace logos::writ;

#define CHECK(cond, code) do { if (!(cond)) { std::printf("FAIL %d: %s\n", (code), #cond); return (code); } } while (0)

int main() {
    auto d = text_parse(R"({"name": "ada", "n": 7, "neg": -3, "big": 18446744073709551615, "wide": -9223372036854775808,
                            "f": 1.5, "ok": true, "nil": null, "list": [1, "two", null],
                            "tiny": <Tiny 9> {1: "one", 4: 2}, "tv": @Point(1, 2) = {"x": 1}})");
    CHECK(d.has_value(), 1);

    // root().value() (60 sites): the root as a MaybeObject.
    MaybeObject r = d->maybe_root();
    CHECK(r.has_value(), 2);
    auto empty = WritCtr::make();
    CHECK(empty.has_value() && !empty->maybe_root().has_value(), 3);

    // as_object_map() (11): a checked cast; another kind is nullopt, not a reinterpretation.
    CHECK(r->is_map() && r->try_map().has_value(), 4);
    CHECK(!r->try_array().has_value() && !r->try_tiny_map().has_value() && !r->try_string().has_value(), 5);
    CHECK(r->as_tiny_map().is_null() && r->as_array().is_null(), 6);   // the view form answers a null view

    // ObjectMap::get(str) (14): absent is nullopt; a present null is a present Object.
    CHECK(!r->get("missing").has_value(), 7);
    CHECK(r->get("nil").has_value() && r->get("nil")->is_null(), 8);

    // as_varchar() (31): a checked string read.
    CHECK(r->get("name")->as_str() == std::string_view("ada"), 9);
    CHECK(!r->get("n")->as_str().has_value() && !r->get("n")->try_string().has_value(), 10);

    // to_i64() / to_i32() (14), as_boolean() (1): checked scalar reads (serde_json as_*).
    CHECK(r->get("n")->as_i64() == 7 && r->get("neg")->as_i64() == -3, 11);
    CHECK(r->get("wide")->as_i64() == INT64_MIN && !r->get("wide")->as_u64().has_value(), 12);
    CHECK(r->get("big")->as_u64() == UINT64_MAX && !r->get("big")->as_i64().has_value(), 13);
    CHECK(!r->get("neg")->as_u64().has_value() && !r->get("name")->as_i64().has_value(), 14);
    CHECK(r->get("f")->as_f64() == 1.5 && r->get("n")->as_f64() == 7.0 && !r->get("f")->as_i64().has_value(), 15);
    CHECK(r->get("ok")->as_bool() == true && !r->get("n")->as_bool().has_value(), 16);

    // is_* predicates (13): one kind each.
    CHECK(r->get("n")->is_int() && r->get("big")->is_int() && !r->get("f")->is_int(), 17);
    CHECK(r->get("f")->is_float() && r->get("f")->is_number() && r->get("n")->is_number(), 18);
    CHECK(r->get("ok")->is_bool() && !r->get("n")->is_bool(), 19);
    CHECK(r->get("list")->is_array() && r->get("tiny")->is_tiny_map() && r->get("tv")->is_typed_value(), 20);

    // as_object_array() + ObjectArray::get(i) (15 + 11), size() (7).
    MaybeObject list = r->get("list");
    CHECK(list->size() == 3 && list->at(1)->as_str() == std::string_view("two"), 21);
    CHECK(list->at(2).has_value() && list->at(2)->is_null() && !list->at(3).has_value(), 22);

    // as_tiny_object_map() + get(code) (14 + 11): absent key nullopt.
    MaybeObject tiny = r->get("tiny");
    CHECK(tiny->get(uint8_t(1))->as_str() == std::string_view("one") && tiny->get(uint8_t(4))->as_i64() == 2, 23);
    CHECK(!tiny->get(uint8_t(2)).has_value() && !r->get(uint8_t(1)).has_value(), 24);
    CHECK(tiny->size() == 2 && tiny->try_tiny_map()->ptr()->schema_type_code() == 9, 25);

    // as_typed_value() + constructor() (6 + 7).
    auto tv = r->get("tv")->try_typed_value();
    CHECK(tv.has_value(), 26);
    CHECK(tv->type_name().as_str() == std::string_view("Point"), 27);
    CHECK(tv->params().size() == 2 && tv->params().at(0)->as_i64() == 1, 28);
    CHECK(tv->constructor().get("x")->as_i64() == 1, 29);
    CHECK(!r->get("n")->try_typed_value().has_value(), 30);

    // MapView::for_each (Hermes ObjectMap::for_each): every entry once, keys and
    // values together; ArrayView::push_str (push_back_t<Varchar>).
    {
        auto m = r->try_map();
        size_t seen = 0; bool two = false;
        m->for_each([&](std::string_view k, AnyVal v) {
            ++seen;
            if (k == "list") two = Object(v, m->holder()).at(1)->as_str() == std::string_view("two");
        });
        CHECK(seen == m->size() && two, 31);
        auto arr = r->get("list")->try_array();
        CHECK(arr->push_str("four").has_value(), 32);
        CHECK(r->get("list")->size() == 4 && r->get("list")->at(3)->as_str() == std::string_view("four"), 33);
        // MapView::put_array: a new array in the map's document, reachable by its key.
        auto made = m->put_array("made", 2);
        CHECK(made.has_value() && made->push_str("x").has_value() && made->push_str("y").has_value(), 34);
        CHECK(r->get("made")->size() == 2 && r->get("made")->at(1)->as_str() == std::string_view("y"), 35);
    }

    std::printf("writ_exerciser_accessors: ok\n");
    return 0;
}
