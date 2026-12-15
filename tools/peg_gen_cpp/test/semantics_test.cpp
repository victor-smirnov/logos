// peg_gen_cpp_semantics: run the parser generated from test/semantics.peg.
#include "sem_parser.hpp"
#include "cls_parser.hpp"

#include <logos/verification/assert.hpp>

#include <print>

using sem::SemParser;

int main() {
    {   // `+` over a group whose value is null
        SemParser p("a b a b c");
        LOGOS_ASSERT(!p.parse_plus_null().is_null(), "PEGEN-SEM-001", "(A B)+ C over null-valued iterations");
        SemParser q("c");
        LOGOS_ASSERT(q.parse_plus_null().is_null(), "PEGEN-SEM-001", "(A B)+ needs one iteration");
    }
    {   // a nullable rule's null value is a match
        SemParser p("a c");
        LOGOS_ASSERT(!p.parse_nullable_tail().is_null(), "PEGEN-SEM-002", "A tail C with tail absent");
        SemParser q("a b c");
        LOGOS_ASSERT(!q.parse_nullable_tail().is_null(), "PEGEN-SEM-002", "A tail C with tail present");
    }
    {   // a zero-width iteration ends the repetition
        SemParser p("a");
        LOGOS_ASSERT(!p.parse_zero_width().is_null(), "PEGEN-SEM-003", "(&A)* A terminates and matches");
    }
    {   // character-class tokens, in a grammar without IDENT
        namespace A = cls::cls_ast;
        auto kinds = [](std::string_view text) {
            cls::ClsParser p(text);
            auto doc = std::make_shared<logos::writ::WritCtr>(p.parse_group());
            std::string out;
            if (doc->is_null() || doc->root().is_null() || !p.at_eof()) return std::string("-");
            auto items = doc->root_object().get(uint8_t(A::ITEMS.code));
            for (uint64_t i = 0; items && i < items->size(); i++) {
                auto it = items->at(i);
                auto code = it->get(uint8_t(A::CODE.code))->as_i64().value_or(-1);
                out += code == A::HEXN.code ? "H:" : "T:";
                out += std::string(*it->get(uint8_t(A::VALUE.code))->as_str()) + ";";
            }
            return out;
        };
        LOGOS_ASSERT(kinds("<09afAF>") == "H:09afAF;", "PEGEN-SEM-004", "/[0-9a-fA-F]+/ takes the whole hex run");
        LOGOS_ASSERT(kinds("<ab zz>") == "H:ab;T: zz;", "PEGEN-SEM-004", "a hex run, then /[^<>]+/ up to '>'");
        LOGOS_ASSERT(kinds("<>") == "-", "PEGEN-SEM-005", "part+ needs one part");
    }
    std::println("peg_gen_cpp_semantics: 8 checks OK");
    return 0;
}
