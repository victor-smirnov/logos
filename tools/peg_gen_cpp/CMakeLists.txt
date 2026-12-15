add_executable(peg_gen_cpp
    src/main.cpp
    src/grammar_parser.cpp
    src/module_resolver.cpp
    src/codegen.cpp
    src/lexer_dfa.cpp
)

target_link_libraries(peg_gen_cpp PRIVATE
    logos_writ  # peg_gen_cpp uses writ internally for the grammar AST
    logos_core
)

target_include_directories(peg_gen_cpp PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    src
)

add_executable(peg_gen_cpp_test
    test/peg_gen_test.cpp
    src/grammar_parser.cpp
    src/module_resolver.cpp
    src/codegen.cpp
    src/lexer_dfa.cpp
)

target_link_libraries(peg_gen_cpp_test PRIVATE
    logos_writ
    logos_core
)

target_include_directories(peg_gen_cpp_test PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    src
)

target_compile_definitions(peg_gen_cpp_test PRIVATE
    PEGEN_GRAMMARS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/grammars"
)

# ── Roundtrip test: generate writ_parser then compile and run it ────────────

set(WRIT_PARSER_HPP ${CMAKE_CURRENT_BINARY_DIR}/writ_parser.hpp)
set(WRIT_PARSER_CPP ${CMAKE_CURRENT_BINARY_DIR}/writ_parser.cpp)

add_custom_command(
    OUTPUT  ${WRIT_PARSER_HPP} ${WRIT_PARSER_CPP}
    COMMAND $<TARGET_FILE:peg_gen_cpp>
            ${CMAKE_CURRENT_SOURCE_DIR}/grammars/writ.peg
            --out-dir ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS peg_gen_cpp ${CMAKE_CURRENT_SOURCE_DIR}/grammars/writ.peg
    COMMENT "Generating writ_parser from writ.peg"
)

add_executable(peg_gen_cpp_roundtrip
    test/roundtrip_test.cpp
    ${WRIT_PARSER_CPP}
)

target_include_directories(peg_gen_cpp_roundtrip PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}   # generated writ_parser.hpp
)

target_link_libraries(peg_gen_cpp_roundtrip PRIVATE logos_writ logos_core)
# Generated parser has unused-variable warnings for positional TOKEN_REF captures
# that exist in the grammar but are not referenced in actions (structural punctuation).
set_source_files_properties(${WRIT_PARSER_CPP} PROPERTIES
    COMPILE_OPTIONS "-Wno-unused-variable;-Wno-unused-but-set-variable"
)

# Pooled documents under a generated parser (writ/pooled.hpp): no upstream allocation
# per parse after warm-up; `--bench` times it.
add_executable(peg_gen_cpp_pooled test/pooled_test.cpp ${WRIT_PARSER_CPP})
target_include_directories(peg_gen_cpp_pooled PRIVATE ${CMAKE_SOURCE_DIR}/include ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(peg_gen_cpp_pooled PRIVATE logos_writ logos_core)

# ── Value mode (`%meta mode: "value"`): typed C++ values, no Writ AST ──────
# test/value/*.peg; ip4_ast.peg is the AST-mode twin for `--bench`.
set(VALUE_DIR ${CMAKE_CURRENT_BINARY_DIR}/value)
set(VALUE_SRCS)
foreach(vg ip4_value calc_value ip4_ast lex_value lex_ast_dfa)
    set(_peg ${CMAKE_CURRENT_SOURCE_DIR}/test/value/${vg}.peg)
    add_custom_command(
        OUTPUT  ${VALUE_DIR}/${vg}_parser.hpp ${VALUE_DIR}/${vg}_parser.cpp
        COMMAND $<TARGET_FILE:peg_gen_cpp> ${_peg} --out-dir ${VALUE_DIR}
        DEPENDS peg_gen_cpp ${_peg}
        COMMENT "Generating ${vg}_parser from ${vg}.peg")
    list(APPEND VALUE_SRCS ${VALUE_DIR}/${vg}_parser.cpp)
endforeach()
add_executable(peg_gen_cpp_value test/value/value_test.cpp ${VALUE_SRCS})
target_include_directories(peg_gen_cpp_value PRIVATE ${CMAKE_SOURCE_DIR}/include ${VALUE_DIR})
target_link_libraries(peg_gen_cpp_value PRIVATE logos_writ logos_core)

# ── Run-time semantics test: a parser generated from test/semantics.peg ─────

set(SEM_PARSER_CPP ${CMAKE_CURRENT_BINARY_DIR}/sem/sem_parser.cpp)
add_custom_command(
    OUTPUT  ${CMAKE_CURRENT_BINARY_DIR}/sem/sem_parser.hpp ${SEM_PARSER_CPP}
    COMMAND $<TARGET_FILE:peg_gen_cpp>
            ${CMAKE_CURRENT_SOURCE_DIR}/test/semantics.peg
            --out-dir ${CMAKE_CURRENT_BINARY_DIR}/sem
    DEPENDS peg_gen_cpp ${CMAKE_CURRENT_SOURCE_DIR}/test/semantics.peg
    COMMENT "Generating sem_parser from test/semantics.peg"
)
set(CLS_PARSER_CPP ${CMAKE_CURRENT_BINARY_DIR}/sem/cls_parser.cpp)
add_custom_command(
    OUTPUT  ${CMAKE_CURRENT_BINARY_DIR}/sem/cls_parser.hpp ${CLS_PARSER_CPP}
    COMMAND $<TARGET_FILE:peg_gen_cpp>
            ${CMAKE_CURRENT_SOURCE_DIR}/test/charclass.peg
            --out-dir ${CMAKE_CURRENT_BINARY_DIR}/sem
    DEPENDS peg_gen_cpp ${CMAKE_CURRENT_SOURCE_DIR}/test/charclass.peg
    COMMENT "Generating cls_parser from test/charclass.peg"
)
add_executable(peg_gen_cpp_semantics test/semantics_test.cpp ${SEM_PARSER_CPP} ${CLS_PARSER_CPP})
target_include_directories(peg_gen_cpp_semantics PRIVATE
    ${CMAKE_SOURCE_DIR}/include ${CMAKE_CURRENT_BINARY_DIR}/sem)
target_link_libraries(peg_gen_cpp_semantics PRIVATE logos_writ logos_core)
set_source_files_properties(${SEM_PARSER_CPP} ${CLS_PARSER_CPP} PROPERTIES
    COMPILE_OPTIONS "-Wno-unused-variable;-Wno-unused-but-set-variable;-Wno-unused-label")

# ── The AST constants header is GENERATED from logos.peg ──────────────────────
# include/logos/compiler/ast.hpp used to restate the grammar's %fields/%nodes by
# hand. Nothing checked the two agreed; a name mismatch is a compile error, but a
# VALUE mismatch is a silent runtime bug — and one had already happened
# (WRIT_BLOB and TEMPLATE_DECL both claimed node code 199). The grammar is now
# the only declaration; the committed header is a generated artifact, and the
# test below fails the build if it drifts.
set(LOGOS_AST_HEADER ${CMAKE_SOURCE_DIR}/include/logos/compiler/ast.hpp)
set(LOGOS_PEG        ${CMAKE_CURRENT_SOURCE_DIR}/grammars/logos.peg)

add_custom_target(peg_ast_regen
    COMMAND $<TARGET_FILE:peg_gen_cpp> ${LOGOS_PEG}
            --out-dir ${CMAKE_CURRENT_BINARY_DIR}/ast_regen
            --ast-header ${LOGOS_AST_HEADER}
    DEPENDS peg_gen_cpp ${LOGOS_PEG}
    COMMENT "Regenerating include/logos/compiler/ast.hpp from logos.peg")

# EL cross-BACKEND oracle — the check that makes "one dialect, two backends" a
# fact rather than a hope: parse one EL corpus with the parser peg_gen_cpp
# generates from el.peg AND with the parser peg_gen_logos generates from the SAME
# el.peg, and require the stringified SExpr trees to be identical. Opt-in (it
# regenerates a parser and links two harnesses), mirroring peg_gen_logos_oracle.
#
#   cmake --build build --target peg_gen_cpp_el_oracle
add_custom_target(peg_gen_cpp_el_oracle
    COMMAND ${CMAKE_COMMAND} -E env bash
            ${CMAKE_CURRENT_SOURCE_DIR}/oracle/run.sh
            ${CMAKE_BINARY_DIR}
    DEPENDS logosc peg_gen_cpp
    USES_TERMINAL
    COMMENT "peg_gen_cpp EL oracle (C++ vs Logos el_parser over the EL corpus)")

# WQL cross-BACKEND oracle — the same check one level up, over deem!-body queries
# rather than bare expressions. Not redundant with the EL oracle: the INTEGER
# type-suffix divergence survived four grammars precisely because no EL corpus
# line ever wrote `1000000i64`, while nearly every real deem! body does. Since the
# zero-copy rule-IR seam, logosc parses rule bodies with the C++ parser while the
# runtime `Query::compile` still uses the Logos one — they must agree, or a query
# means different things at compile time and at run time.
#
#   cmake --build build --target peg_gen_cpp_wql_oracle
add_custom_target(peg_gen_cpp_wql_oracle
    COMMAND ${CMAKE_COMMAND} -E env bash
            ${CMAKE_CURRENT_SOURCE_DIR}/oracle/run_wql.sh
            ${CMAKE_BINARY_DIR}
    DEPENDS logosc peg_gen_cpp
    USES_TERMINAL
    COMMENT "peg_gen_cpp WQL oracle (C++ vs Logos wql_surface_parser over deem! bodies)")

# Install bundled grammars under the project share dir (/usr/share/logos/peg_gen_cpp
# with the package prefix). Reference/tooling data — the parser is generated
# into logosc at build time, so nothing reads this at runtime.
install(DIRECTORY grammars/ DESTINATION share/logos/peg_gen_cpp)
