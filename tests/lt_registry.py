"""lt_registry — THE TEST REGISTRY: every test `lt` knows about, as data.

This module replaces the test REGISTRATION that used to live in CMake
(tests/logos/CMakeLists.txt, cmake/LogosTestTiers.cmake, the root CMakeLists.txt
and src/writ, src/jit, src/compiler, tools/peg_gen_cpp). CMake still BUILDS
everything; it no longer has to describe the tests. `scripts/lt_discover.py`
walks the tree with the rules below and produces one record per test.

Two kinds of entry:

  SINGLETONS   hand-registered tests (gates, lints, exercisers): a literal
               command line with placeholders, grouped by the build directory
               ctest ran them from (their WORKING_DIRECTORY).
  FAMILIES     functions that derive tests from the source tree LIVE — a new
               `tests/logos/pass/foo.logos` + `foo.expected` is a test the next
               time discovery runs, with nothing edited here.

Placeholders in SINGLETONS (expanded with str.format by lt_discover):
  {src}  source root            {build} build root
  {tsrc} {src}/tests/logos      {tbin}  {build}/tests/logos
  {logosc} {build}/bin/logosc   {libdir} LOGOS_BUILD_LIB_DIR = {build}/lib/logos
  {bash} {python3}  absolute paths of the interpreters (ctest resolves a bare
                    command name through PATH; so does discovery)
  {cmake} {ctest} {filecheck}  configure-time tool paths (read from the build's
                    CMakeCache.txt when present, else searched like CMake does)

THE TIER RULE (formerly cmake/LogosTestTiers.cmake, `_logos_tier_audit_dir`): every test
that is not `corpus` carries EXACTLY ONE of TIER_VALUES. That used to be a
configure-time FATAL_ERROR; `lt_discover.check_tiers` enforces it now.
"""
import os
import re

TIER_VALUES = ("tier_commit", "tier_full", "tier_explicit")

# Every gate in tests/logos that runs a logosc-produced program gets this.
LIB = ["LOGOS_LIB_DIR={libdir}"]
# logos_09_souffle_oracle_<k>: the gate pins one floor per shard (souffle_oracle_gate.sh)
SOUFFLE_SHARDS = 16
# logos_09_bench_compiles_<kind>_<b>: one test per live bench (bench_compiles_gate.sh's PARITY line)
BENCH_PROGRAMS = ([('parity', b) for b in re.search(r'^PARITY="([^"]*)"', open(os.path.join(
    os.path.dirname(os.path.abspath(__file__)), 'logos', 'bench_compiles_gate.sh')).read(), re.M).group(1).split()]
    + [('dpg', '%s_%d' % (s, m)) for s in ('btree', 'memoria') for m in (0, 1, 2)])


def T(name, command, labels, timeout=None, env=(), processors=1, skip_rc=None,
      fixtures_required=(), fixtures_setup=(), disabled=0):
    """One test. `labels` is CMake's `"a;b;c"` spelling; `timeout=None` means
    no TIMEOUT property (lt's default applies)."""
    return dict(name=name, command=list(command), labels=labels.split(";"),
                timeout=timeout, env=list(env), processors=processors,
                skip_rc=skip_rc, fixtures_required=list(fixtures_required),
                fixtures_setup=list(fixtures_setup), disabled=disabled)


# ═════════════════════════════════════════════════════════════════════════════
# SINGLETONS — keyed by WORKING_DIRECTORY relative to the build root ('.' is the
# root). The comment above each entry is the first line of the comment block
# that precedes its add_test() in the CMakeLists it came from; the argument for
# each gate is in the gate script itself.
# ═════════════════════════════════════════════════════════════════════════════
SINGLETONS = {
    '.': [  # root CMakeLists.txt
        # Coercion arc S2: the type-mismatch verdict is emitted by exactly one
        T('lint_mismatch_monopoly',
          ['{bash}', '{src}/scripts/lint-mismatch-monopoly.sh'],
          'lint;tier_full'),
    ],
    'src/writ': [  # src/writ/CMakeLists.txt
        # ADR 0062 R1 (D5): Writ/Logos corpus read by Writ/C++, every known difference listed.
        T('writ_xparity_text',
          ['{build}/src/writ/writ_xparity_text', '{src}/tests/logos/pass/writ_xparity_corpus.expected',
           '{src}/tests/writ_xparity/expected_red.txt', '{src}/tests/writ_xparity/cxx_images.hex',
           '{src}/tests/logos/pass/writ_xparity_cxx_images.expected'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_smoke',
          ['{build}/src/writ/writ_exerciser_smoke'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_memory_resource',
          ['{build}/src/writ/writ_exerciser_memory_resource'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_bulk_fill',
          ['{build}/src/writ/writ_exerciser_bulk_fill'],
          'writ;cpp;tier_full'),
        # Memoria M-R16: a document over borrowed bytes is never written (LOGOS_WRIT_BORROWED_READ_ONLY).
        T('writ_exerciser_read_only',
          ['{build}/src/writ/writ_exerciser_read_only'],
          'writ;cpp;tier_full'),
        # Memoria: the ORDERED map kind (OrderedMap, tc::ORDMAP; LOGOS_WRIT_ORDERED_MAP), laws 1-6.
        T('writ_exerciser_ordered_map',
          ['{build}/src/writ/writ_exerciser_ordered_map'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_value_view',
          ['{build}/src/writ/writ_exerciser_value_view'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_accessors',
          ['{build}/src/writ/writ_exerciser_accessors'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_records',
          ['{build}/src/writ/writ_exerciser_records'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_lifecycle',
          ['{build}/src/writ/writ_exerciser_lifecycle'],
          'writ;cpp;tier_full'),
        T('writ_consumer_package',
          ['{src}/tests/writ_consumer/run.sh', '{src}', '{build}'],
          'writ;cpp;tier_full', timeout=600),
        T('writ_exerciser_image_check',
          ['{build}/src/writ/writ_exerciser_image_check', '{src}/tests/logos/pass/writ_r7_image_check.expected'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_trama',
          ['{build}/src/writ/writ_exerciser_trama', '{src}/tests/logos/pass/writ_r10_trama_parse.tpl',
           '{src}/tests/logos/pass/writ_r10_trama_parse.expected'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_datatype',
          ['{build}/src/writ/writ_exerciser_datatype', '{src}/tests/logos/pass/writ_datatype_parse_diff.dt',
           '{src}/tests/logos/pass/writ_datatype_parse_diff.expected', '{src}/tests/logos/pass/writ_datatype_hermes.tsv'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_user_datatype',
          ['{build}/src/writ/writ_exerciser_user_datatype'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_el',
          ['{build}/src/writ/writ_exerciser_el', '{src}/tests/logos/pass/writ_el_parse_diff.el',
           '{src}/tests/logos/pass/writ_el_parse_diff.expected'],
          'writ;cpp;tier_full'),
        # CROSS-BACKEND PARSER ORACLES: the parser peg_gen_cpp generates (logosc's
        # compile-time deem!/EL parse) and the one peg_gen_logos generates (the
        # committed runtime parser) must build identical trees over one corpus.
        # They were opt-in cmake targets and rotted unseen.
        T('peg_gen_cpp_el_oracle',
          ['bash', '{src}/tools/peg_gen_cpp/oracle/run.sh', '{build}'],
          'peg;cpp;tier_full', timeout=600),
        T('peg_gen_cpp_wql_oracle',
          ['bash', '{src}/tools/peg_gen_cpp/oracle/run_wql.sh', '{build}'],
          'peg;cpp;tier_full', timeout=600),
        T('writ_exerciser_trama_render',
          ['{build}/src/writ/writ_exerciser_trama_render', '{src}/tests/logos/pass/writ_r10_trama_render.logos',
           '{src}/tests/logos/pass/writ_r10_trama_render.sdn', '{src}/tests/logos/pass/writ_r10_trama_render.expected'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_path',
          ['{build}/src/writ/writ_exerciser_path', '{src}/tests/logos/pass/writ_r7_path_search.sdn',
           '{src}/tests/logos/pass/writ_r7_path_search.expected'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_containers',
          ['{build}/src/writ/writ_exerciser_containers'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_views',
          ['{build}/src/writ/writ_exerciser_views'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_clone',
          ['{build}/src/writ/writ_exerciser_clone'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_document',
          ['{build}/src/writ/writ_exerciser_document'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_codec',
          ['{build}/src/writ/writ_exerciser_codec'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_text',
          ['{build}/src/writ/writ_exerciser_text'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_multi_arena',
          ['{build}/src/writ/writ_exerciser_multi_arena'],
          'writ;cpp;tier_full'),
        T('writ_exerciser_producer',
          ['{build}/src/writ/writ_exerciser_producer'],
          'writ;cpp;tier_full'),
    ],
    'src/hrpc': [  # src/hrpc/CMakeLists.txt — fixed localhost ports, disjoint per exerciser (session 57000+, streaming 57010+)
        # ADR 0065 W6: SESSION_START schema exchange over the writ_xparity corpus's schema documents.
        T('hrpc_exerciser_session',
          ['{build}/src/hrpc/hrpc_exerciser_session', '{src}/tests/writ_xparity/cxx_images.hex'],
          'hrpc;cpp;tier_full'),
        T('hrpc_exerciser_local',
          ['{build}/src/hrpc/hrpc_exerciser_local'],
          'hrpc;cpp;tier_full'),
        T('hrpc_exerciser_streaming',
          ['{build}/src/hrpc/hrpc_exerciser_streaming'],
          'hrpc;cpp;tier_full'),
    ],
    'src/jit': [  # src/jit/CMakeLists.txt
        T('jit_smoke',
          ['{build}/src/jit/exerciser_jit_smoke'],
          'jit;cpp;tier_full'),
        T('jit_host_call',
          ['{build}/src/jit/exerciser_jit_host_call'],
          'jit;cpp;tier_full'),
    ],
    'src/compiler': [  # src/compiler/CMakeLists.txt
        T('dl_test',
          ['{build}/src/compiler/dl_test'],
          'dl;cpp;tier_commit'),
        # Souffle is the oracle; without it the test reports SKIPPED (rc 77), never
        T('dl_souffle_oracle',
          ['{bash}', '{src}/tests/dl/oracle.sh', '{build}/src/compiler/logos-dl', '{src}/tests/dl/cases', '{src}/src/compiler/dl/rules'],
          'dl;cpp;tier_commit', skip_rc=77),
    ],
    'tools/peg_gen_cpp': [  # tools/peg_gen_cpp/CMakeLists.txt
        # ADR 0063 C3: Memoria/C++ builds against this build's Writ/C++ package and its
        # unit tests pass. No Memoria checkout or vcpkg tree: SKIPPED (rc 77), never a pass.
        # processors = the ninja -j it is handed (lt stays the one scheduler).
        T('memoria_consumer',
          ['{bash}', '{tsrc}/memoria_consumer_gate.sh', '{build}', '16'],
          'writ;memoria;tier_full', timeout=3600, processors=16, skip_rc=77),
        T('peg_ast_header_fresh',
          ['{cmake}', '-DPEG={build}/tools/peg_gen_cpp/peg_gen_cpp', '-DGRAMMAR={src}/tools/peg_gen_cpp/grammars/logos.peg', '-DHEADER={src}/include/logos/compiler/ast.hpp', '-DWORK={build}/tools/peg_gen_cpp/ast_fresh_check', '-P', '{src}/tools/peg_gen_cpp/check_ast_header.cmake'],
          'lint;tier_full'),
        # `...$N` map spread: a malformed spread is a generator error, not an overwrite.
        T('peg_spread_refusals',
          ['{bash}', '{src}/tests/peg/spread/run.sh', '{build}/tools/peg_gen_cpp/peg_gen_cpp', '{src}/tests/peg/spread'],
          'lint;tier_commit'),
        # A %nodes code names one node: a duplicate is a generator error (ARR_LEN/QUOTE_ITEM 200).
        T('peg_node_code_refusals',
          ['{bash}', '{src}/tests/peg/nodes/run.sh', '{build}/tools/peg_gen_cpp/peg_gen_cpp', '{build}/bin/peg_gen_logos',
           '{src}/tools/peg_gen_cpp/grammars', '{src}/stdlib/mem/wql/grammars', '{src}/tools/peg_gen_logos/schema_test'],
          'lint;tier_commit'),
        # The generator's own unit tests and the generated writ_parser roundtrip
        # (built by the peg_gen_cpp CMake targets, unregistered ).
        # A construct a generator cannot generate is an error, not a `// TODO` comment.
        T('peg_codegen_refusals',
          ['{bash}', '{src}/tests/peg/refusals/run.sh', '{build}/tools/peg_gen_cpp/peg_gen_cpp', '{build}/bin/peg_gen_logos'],
          'lint;tier_commit'),
        T('peg_gen_cpp_unit', ['{build}/tools/peg_gen_cpp/peg_gen_cpp_test'], 'lint;tier_commit'),
        T('peg_gen_cpp_semantics', ['{build}/tools/peg_gen_cpp/peg_gen_cpp_semantics'], 'lint;tier_commit'),
        T('peg_gen_cpp_roundtrip', ['{build}/tools/peg_gen_cpp/peg_gen_cpp_roundtrip'], 'lint;tier_commit'),
        T('peg_gen_cpp_pooled', ['{build}/tools/peg_gen_cpp/peg_gen_cpp_pooled'], 'writ;cpp;lint;tier_commit'),
        T('peg_gen_cpp_value', ['{build}/tools/peg_gen_cpp/peg_gen_cpp_value'], 'writ;cpp;lint;tier_commit'),
        T('peg_schema_mirror_el',
          ['{build}/tools/peg_gen_cpp/peg_gen_cpp', '{src}/stdlib/mem/core/writ/grammars/el.peg', '--check-schema', '{src}/stdlib/mem/core/writ/el_ir.logos'],
          'lint;tier_full'),
        T('peg_schema_mirror_wql',
          ['{build}/tools/peg_gen_cpp/peg_gen_cpp', '{src}/stdlib/mem/wql/grammars/wql.peg', '--import-dir', '{src}/stdlib/mem/core/writ/grammars', '--check-schema', '{src}/stdlib/mem/wql/plan.logos', '--check-schema', '{src}/stdlib/mem/core/writ/el_ir.logos'],
          'lint;tier_full'),
    ],
    'tests/logos': [  # tests/logos/CMakeLists.txt
        # THE REGISTRATION CENSUS
        T('logos_00_corpus_registration',
          ['{tsrc}/corpus_registration_gate.sh', '{src}', '{tsrc}/unregistered.ledger'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120),
        # BORROW-FLOW MASKS (D1 round 11 / X3)
        T('logos_00_bc_flow_mask',
          ['{tsrc}/bc_flow_mask_gate.sh', '{logosc}', '{tsrc}/bc_flow_mask'],
          'logos;fail;suite_diagnostics;tier_commit', timeout=300, env=LIB),
        # THE RECORDED LESSONS ABOUT LYING GATES, AS RULES
        T('logos_00_gate_lint',
          ['{python3}', '{tsrc}/gate_lint.py', '--selftest', '--build-dir={build}', '{src}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300),
        # THE PROBE LOG'S LINKS MUST STILL RESOLVE
        T('logos_00_probe_log_lint',
          ['{python3}', '{src}/scripts/probe-log-lint.py', '{src}'],
          'logos;pass;suite_semantic_core;tier_commit;lint', timeout=120),
        # THE SEPARATOR-CLASS CLAIMS AN EXIT CODE CANNOT SEE
        T('logos_00_sep_symbol_shape',
          ['{tsrc}/sep_symbol_shape_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # A BUILTIN NAME IS NOT AN IDENTITY: THE HALF AN EXIT CODE CANNOT SEE
        T('logos_00_intrinsic_bare_name_binding',
          ['{tsrc}/intrinsic_bare_name_binding_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # R2's VERDICT MUST REACH THE EXIT CODE, AND NO fail TEST CAN SEE THAT
        T('logos_00_mlir_gen_exit_code',
          ['{tsrc}/mlir_gen_exit_code_gate.sh', '{logosc}', '{tsrc}/fail', '{src}/src/compiler'],
          'logos;fail;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # THE OPEN mlir-gen SELF-DIAGNOSES — A LEDGER THAT CAN ONLY SHRINK
        T('logos_00_mlir_gen_bug_ledger',
          ['{tsrc}/mlir_gen_bug_ledger_gate.sh', '{logosc}', '{tsrc}/mlir_gen_bug.ledger', '{src}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE BORROW-CHECK HOLES THE rustc IMPORT FOUND ARE A LEDGER
        T('logos_00_bc_admits_ledger',
          ['{tsrc}/bc_admits_ledger_gate.sh', '{logosc}', '{tsrc}/bc_admits.ledger', '{src}', '{tsrc}/bc_admits_blocked.ledger'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE LEDGERS ARE GENERATED FROM THE GITHUB ISSUES (2026-09-17) AND MUST NOT BE
        T('logos_00_ledger_sync',
          ['{tsrc}/ledger_sync_gate.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # THE SOUNDNESS QUEUE — OPEN DEFECTS THAT COMPILE CLEAN, HELD LIKE THE BC LEDGER
        T('logos_00_soundness_queue',
          ['{tsrc}/soundness_queue_gate.sh', '--roster', '{logosc}', '{tsrc}/soundness_queue.ledger', '{src}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # `type_apply` — THE ONLY name→Type BRIDGE, AND IT ABORTS
        T('logos_00_type_apply_trap_ledger',
          ['{tsrc}/type_apply_trap_gate.sh', '{logosc}', '{tsrc}/type_apply_trap.ledger', '{tsrc}/type_apply_trap', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE SEPARATOR CLASS CANNOT REGROW SILENTLY
        T('logos_00_separator_split_lint',
          ['{tsrc}/separator_split_lint.sh', '{src}/src/compiler', '{tsrc}/separator_split.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # A LOOKUP KEY IS NOT AN IDENTITY
        T('logos_00_key_identity_lint',
          ['{tsrc}/key_identity_lint.sh', '{src}', '{tsrc}/key_identity.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0039 M7 — A STORED BLOCK REFERENCE IS A CELL: only the store resolves / accounts for it
        T('logos_00_blockstore_seam',
          ['{tsrc}/blockstore_seam_gate.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # AST KEY CENSUS (ADR 0030 H0)
        T('logos_00_ast_key_census',
          ['{python3}', '{tsrc}/ast_key_census.py', '{src}/tools/peg_gen_cpp/grammars/logos.peg'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0039 M1 — STORE API CENSUS: both persistent stacks' surface mapped to D4/D7, pinned
        T('logos_00_store_api_census',
          ['{python3}', '{tsrc}/store_api_census.py', '{src}', '{tsrc}/store_api.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=180),
        # ADR 0033 I0 — INCREMENTAL-TIER CENSUS: every ground, derived name, emitter, fixture and gate of the compiled tier has a fate
        T('logos_00_incr_tier_census',
          ['{python3}', '{tsrc}/incr_tier_census.py', '{src}', '{tsrc}/incr_tier.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0047 D1/D5: ONE HANDLE QUERY. No inline trait-object handle test
        # (bit accessor, TraitObject + const_val, Box/Rc/Arc by name) outside sema.hpp/sema.cpp.
        T('logos_00_dyn_handle_lint',
          ['{tsrc}/dyn_handle_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0055 R0: the per-pointer-kind special cases (owning bits, fat kinds,
        # private Box/DST/str predicates, per-class copies) may only fall.
        T('logos_00_fat_kind_lint',
          ['{python3}', '{tsrc}/fat_kind_lint.py', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0059 R1a: metaprog's TYPE_KIND_* constants are generated from sema.hpp.
        T('logos_00_type_kind_constants_lint',
          ['{python3}', '{src}/scripts/gen_type_kinds.py', '--check'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ONE SCHEDULER: A REGISTERED TEST MAY NOT FAN OUT ITS OWN
        # ADR 0059 G: metaprog stdlib re-parsing a spelling built at run time
        # (parse_type/parse_expr of a host answer, spec line, natspec) may only fall.
        T('logos_00_mp_spelling_parse_census',
          ['{python3}', '{tsrc}/mp_spelling_parse_census.py', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        T('logos_00_one_scheduler_lint',
          ['{tsrc}/one_scheduler_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # ADR 0031 R8 — THE DEEM LAYERS: no surface (`RQ*`) type outside the
        # parse/lower layer; a planted canary proves the check can fire.
        T('logos_00_deem_layer_lint',
          ['{tsrc}/deem_layer_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # THE LOGOS BOOK ANCHORS: every link and symbol in docs/book/ exists;
        # --selftest plants each defect kind first and fails if one goes unreported.
        T('logos_00_book_lint',
          ['{python3}', '{src}/scripts/book_lint.py', '--selftest', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # A STDLIB DEFAULT METHOD BODY MAY NOT BE LOWERED INTO A USER IMPL
        T('logos_00_trait_homonym_no_injected_symbol',
          ['{tsrc}/trait_homonym_symbol_gate.sh', '{logosc}', '{libdir}'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # THE ROOT COORDINATE HAS ONE DEFINITION, AND ONE MEMBERSHIP
        T('logos_00_root_coord_lint',
          ['{tsrc}/root_coord_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # A CENSUS NOBODY GATES IS A DOCUMENT ABOUT THE PAST
        T('logos_00_census_pin',
          ['{tsrc}/census_pin_gate.sh', '{src}', '{src}/docs/deem-interpreter-deletion-census.md', '{src}/scripts/lt_discover.py', '{build}'],
          'logos;lint;suite_lint;tier_commit', timeout=300),
        # THE FOUR WIDEST-TRIGGER POPULATION PINS, ON THE PER-COMMIT PATH
        T('logos_00_population_pin_lint',
          ['{python3}', '{tsrc}/population_pin_lint.py', '--selftest', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # ADR 0025 S4 — THE SHARED ACCUMULATOR FRAGMENTS HAVE ONE DEFINITION SITE.
        T('logos_00_agg_frag_single_site',
          ['{tsrc}/agg_frag_single_site_gate.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # The LANGUAGE SPEC's Evidence lines, checked for their nouns. `docs/spec/*.md`
        T('logos_00_spec_path_lint',
          ['{tsrc}/spec_path_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=300),
        # #112: THE `*((&x) as *const T)` DUPLICATE-OWNER CLASS
        T('logos_00_stdlib_raw_dup_lint',
          ['{tsrc}/stdlib_raw_dup_lint.sh', '{src}', '{tsrc}/stdlib_raw_dup.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # #327: `WAny::Ref(p)` takes any pointer — a construction outside anyval.logos
        T('logos_00_wany_ref_ctor_lint',
          ['{tsrc}/wany_ref_ctor_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # THE SHARED-&T UB RULING CANNOT DRIFT BACK INTO PROSE
        T('logos_00_shared_ref_ub_lint',
          ['{tsrc}/shared_ref_ub_lint.sh', '{src}', '{tsrc}/shared_ref_ub.ledger', '{tsrc}/shared_ref_ub_claims.ledger'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # THE FREEZE LATTICE'S AXIS POPULATION IS DERIVED FROM THE PREDICATE
        T('logos_00_freeze_arm_coverage',
          ['{python3}', '{tsrc}/freeze_arm_coverage.py', '{src}', '--ledger', '{tsrc}/freeze_arms.ledger', '--check', '{tsrc}/ir/param_attrs_freeze_lattice.check'],
          'logos;lint;suite_lint;tier_commit', timeout=60),
        # THE OPEN LAYOUT DECLINES — A LEDGER THAT CAN ONLY SHRINK (see LAYOUT_DECLINE_LEDGER)
        T('logos_00_layout_decline_ledger',
          ['{tsrc}/layout_decline_ledger_gate.sh', '{logosc}', '{tsrc}/layout_decline.ledger', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ABI CLOSURE
        T('logos_00_abi_reachability',
          ['{tsrc}/abi_closure_gate.sh', '{logosc}', '{libdir}', '{src}/abi/logos.abi-closure-exempt'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # ADR 0054 D2: `.abi-pub` lists Public items only, not `pub(crate)` etc.
        T('logos_00_abi_pub_visibility',
          ['{tsrc}/abi_pub_visibility_gate.sh', '{logosc}', '{libdir}'],
          'logos;lint;suite_lint;tier_commit', timeout=120),
        # Lint: inline `LogosTypeBuilder` Struct/Enum/ZonedStruct sites outside
        T('logos_08_lint_inline_typebuilder',
          ['{src}/tools/check_typebuilder_lint.sh', '{src}'],
          'logos;lint;suite_lint;tier_full', timeout=10),
        # A program with nothing wrong in it compiles with no diagnostics (the
        # stdlib's own fns are checked in every compile); canary in the same compile.
        T('logos_09_clean_compile_no_diagnostics',
          ['{tsrc}/clean_compile_gate.sh', '{logosc}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # LOGOSC IS A JOBSERVER CLIENT (ADR 0051 R2): on_pool takes a token per extra thread;
        # archive byte-identical for any K, peak <= K, pool restored (also after SIGTERM).
        T('logos_09_jobserver',
          ['{tsrc}/jobserver_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/jobserver_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB, processors=8),
        # LT SERVES ITS RUN ONE TOKEN POOL: a compile joins it, gives back what it took, and no byte moves (ADR 0051 R6)
        T('logos_09_lt_pool',
          ['{tsrc}/lt_pool_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/lt_pool_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE CODEGEN UNIT COUNT: -O1+ default = physical cores; flag > LOGOS_EMIT_SHARDS > default; -O0 = 1 (ADR 0051 Rn+1)
        T('logos_09_codegen_units',
          ['{tsrc}/codegen_units_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/codegen_units_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE STDLIB UNDER NINJA AND ONE POOL: `logosc --jobserver` serves, ninja passes it on (ADR 0051 R5, D8.0)
        T('logos_09_jobserver_stdlib',
          ['{tsrc}/jobserver_stdlib_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/jobserver_stdlib_gate'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=LIB, processors=4),
        # Import-set gate: a synth module's USES must be a SET. Three independent
        T('logos_09_no_dup_use_in_synth',
          ['{tsrc}/no_dup_use_gate.sh', '{logosc}', '{tsrc}/pass/wql_first_fold_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # Plan SIZE gate (ADR 0024 S4): a source's size is a fact the plan ASKS FOR, and
        T('logos_09_plan_size_asked',
          ['{tsrc}/plan_size_gate.sh', '{logosc}', '{tsrc}/pass/deem_source_size.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB, fixtures_required=['logos_facts_deem_source_size', 'logos_facts_wql_join_ndv_order_e2e']),
        # DISTINCT-VALUE declaration (#726): `distinct <rel>.<col> = <fn>;` reaches MacroParams.
        T('logos_09_plan_distinct_declared',
          ['{tsrc}/plan_distinct_gate.sh', '{logosc}', '{tsrc}/pass/deem_source_distinct.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # SEQUENCE ACCESS-PATH gate (ADR 0048 R9.2): each query over a sequence family
        # is planned onto its declared producer (pos point/range, the sym select walk).
        # timeout 360: eight fixtures compiled in series; 58-85s alone, 100-180s inside the
        # full logos_09 run (two 180s timeouts, after R19 added the eighth).
        T('logos_09_seq_access_path',
          ['{tsrc}/seq_access_path_gate.sh', '{logosc}', '{tsrc}/pass/memoria_deem_sequence.logos', '{tsrc}/pass/memoria_deem_sequence_rank.logos', '{tsrc}/pass/memoria_deem_count_keyless.logos', '{tsrc}/pass/memoria_map_key_count.logos', '{tsrc}/pass/memoria_multimap_key_count.logos', '{tsrc}/pass/memoria_multimap_merge_dup.logos', '{tsrc}/pass/deem_source_count_no_order.logos', '{tsrc}/pass/memoria_map_tuple_key_prefix.logos', '{tsrc}/pass/memoria_map_tuple_key_compound.logos', '{tsrc}/pass/memoria_map_between.logos', '{tsrc}/pass/memoria_map_struct_key.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB, fixtures_required=['logos_facts_memoria_deem_sequence', 'logos_facts_memoria_deem_sequence_rank', 'logos_facts_memoria_deem_count_keyless', 'logos_facts_memoria_map_key_count', 'logos_facts_memoria_multimap_key_count', 'logos_facts_memoria_multimap_merge_dup', 'logos_facts_deem_source_count_no_order', 'logos_facts_memoria_map_tuple_key_prefix', 'logos_facts_memoria_map_tuple_key_compound', 'logos_facts_memoria_map_between', 'logos_facts_memoria_map_struct_key']),
        # ROW-CELL ACCESS-PATH gate (ADR 0020 §10 step 5): `cell(e.val, N) == v` over a table
        # is planned onto the table's `op entry.val cell eq` (probe or walk, decided at run time).
        T('logos_09_row_cell_access_path',
          ['{tsrc}/row_cell_access_path_gate.sh', '{logosc}', '{tsrc}/pass/memoria_row_cell_access.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB, fixtures_required=['logos_facts_memoria_row_cell_access']),
        # JOIN-SIDE ACCESS-PATH gate: a join step's own `where` conjunct picks its access path;
        # a source the query reads twice (a self-join) is narrowed for neither read.
        T('logos_09_join_side_access_path',
          ['{tsrc}/join_side_access_path_gate.sh', '{logosc}', '{tsrc}/pass/deem_join_where_other_side.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB, fixtures_required=['logos_facts_deem_join_where_other_side']),
        # TREE ACCESS-PATH gate (ADR 0048 R10): each query over a tree family is planned
        # onto its declared producer (child point/range; parent run and counts from R10.2).
        T('logos_09_tree_access_path',
          ['{tsrc}/tree_access_path_gate.sh', '{logosc}', '{tsrc}/pass/memoria_deem_tree_source.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # PARENT RUN + FAN-OUT COUNT, MEASURED (ADR 0048 R10.2): 2 select0 + 1 rank1 per call at
        # n = 2000 and 20000, one window read, no scan (callgrind call edges).
        T('logos_09_tree_parent_descent',
          ['{tsrc}/tree_parent_descent_gate.sh', '{logosc}', '{tsrc}/pass/memoria_tree_parent_descent.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # COUNT BY REPORTER, MEASURED (ADR 0048 R9.3b): 2 ranks per count at n = 12000 and
        # 120000, and no row producer entered (callgrind call edges).
        T('logos_09_seq_count_descent',
          ['{tsrc}/seq_count_descent_gate.sh', '{logosc}', '{tsrc}/pass/memoria_seq_count_descent.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # AGG (keyed, keyless) + PAIR-OP + ESTIMATE + COMPONENT-OP declarations (ADR 0048 R9.3/R9.3b/R11.3/R19) reach the source_rels record; agg's reader state pinned.
        T('logos_09_source_agg_natspec',
          ['{tsrc}/source_agg_gate.sh', '{logosc}', '{tsrc}/source_agg/agg_count.logos', '{tsrc}/source_agg/agg_count_sized.logos', '{tsrc}/pass/source_op_pair_eq.logos', '{tsrc}/source_agg/agg_keyless.logos', '{tsrc}/pass/source_estimate_box.logos', '{tsrc}/pass/source_op_tuple_component.logos', '{tsrc}/pass/source_op_pair_component.logos', '{tsrc}/pass/source_op_between.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # CONTAINER ACCESS-PATH gate (ADR 0024 S6): WHICH rows the container was asked
        T('logos_09_ctr_access_path',
          ['{tsrc}/ctr_access_path_gate.sh', '{logosc}', '{tsrc}/pass/deem_source_size.logos', '{tsrc}/pass/deem_hashmap_source.logos', '{tsrc}/pass/container_item_e2e.logos', '{tsrc}/pass/deem_cross_domain_join.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=450, env=LIB, fixtures_required=['logos_facts_deem_source_size', 'logos_facts_deem_hashmap_source', 'logos_facts_container_item_e2e', 'logos_facts_deem_cross_domain_join']),
        # PLAN DECISIONS' GROUNDS AS RULES OVER FACTS (why.logos): join strategy and
        # access path — the rule that fired and the negative explanation, asserted on
        # LOGOS_TRACE_PLAN=facts.
        T('logos_09_plan_ground_facts',
          ['{tsrc}/plan_ground_facts_gate.sh', '{logosc}', '{tsrc}/pass', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB, fixtures_required=['logos_facts_glob']),
        # SOUFFLÉ AS AN INDEPENDENT ORACLE: every wql_/deem_ pass fixture, compiled
        # with LOGOS_DEEM_ORACLE, its exported deems run on /usr/bin/souffle over the
        # dumped facts and compared as sets. Each shard compiles its fixtures one
        # after another (~11 s each, loaded), so the shard count IS the gate's
        # parallelism: 16 shards of ~16 fixtures (fixture → cksum(name) mod 16;
        # 4 shards took ~13-18 min each). Skips (77) when Soufflé is not installed.
        # tier_explicit: out of every level and pattern (~12K CPU-s a run); run by
        # name, e.g. `lt run logos_09_souffle_oracle_0 … _15`, after a Deem change.
        *[T('logos_09_souffle_oracle_%d' % k,
            ['{tsrc}/souffle_oracle_gate.sh', '{logosc}', '{tsrc}/pass', str(k), str(SOUFFLE_SHARDS)],
            'logos;pass;suite_semantic_core;tier_explicit', timeout=1200, env=LIB, skip_rc=77)
          for k in range(SOUFFLE_SHARDS)],
        # ADR 0025 S2 — MATERIALIZATION AS A NAMED PLAN NODE (§4).
        T('logos_09_plan_nodes',
          ['{tsrc}/plan_nodes_gate.sh', '{logosc}', '{tsrc}/pass/deem_join_step_reread.logos', '{tsrc}/pass/deem_batch_scan_drain.logos', '{tsrc}/pass/deem_hashmap_source.logos', '{tsrc}/pass/deem_cross_domain_join.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, fixtures_required=['logos_facts_deem_join_step_reread', 'logos_facts_deem_batch_scan_drain', 'logos_facts_deem_hashmap_source', 'logos_facts_deem_cross_domain_join']),
        # ADR 0025 S2 — THE REFUSAL CENSUS, RE-DERIVED BY MACHINE (§4's gate, both halves).
        T('logos_09_plan_ground_census',
          ['{tsrc}/plan_ground_census_gate.sh', '{logosc}', '{tsrc}/pass', '{src}/stdlib/mem/wql/why.logos', '{src}/stdlib/mem/wql/access_plan.logos', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, fixtures_required=['logos_facts_glob']),
        # ADR 0025 R-H — CRITERION 2 GETS A GATE (2026-08-16).
        T('logos_09_pull_shape',
          ['{tsrc}/pull_shape_gate.sh', '{logosc}', '{tsrc}/pass', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, fixtures_required=['logos_facts_glob']),
        # ADR 0025 §12 — THE DIRECT DOOR CENSUS OVER THE WHOLE PASS CORPUS (2026-08-19).
        T('logos_09_direct_door_census',
          ['{tsrc}/direct_door_census_gate.sh', '{logosc}', '{tsrc}/pass', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=LIB, fixtures_required=['logos_facts_all']),
        # ADR 0064 I3 — THE DESCRIPTION DOCUMENT OF AN IDL FILE: equal to the hand-checked one, its
        # command codes the ones the same file's program writes.
        T('logos_09_idl_describe',
          ['{tsrc}/idl_describe_gate.sh', '{logosc}', '{tsrc}/pass', '{tsrc}/idl'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=60, env=LIB),
        # ADR 0064 I4 — THE C++ BACKEND, END TO END: logos-idl --cxx writes a header that compiles on its
        # own; a C++ client over it round-trips every command against the Logos server of the same IDL file.
        T('logos_09_idl_cxx',
          ['{tsrc}/idl_cxx_gate.sh', '{logosc}', '{tsrc}/idl', '{src}/include', '{libdir}', '{build}/lib/logos/writ'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ADR 0064 — THE DEMO, AS SHIPPED: examples/idl_hrpc builds a Logos server and a C++ client (over the
        # generated header) and runs them as two processes over an HRPC session; their output is pinned.
        T('logos_09_idl_hrpc_demo',
          ['{tsrc}/idl_hrpc_demo_gate.sh', '{src}/examples/idl_hrpc', '{build}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # The pipelining demo, as shipped: examples/idl_pipeline walks a Logos social graph from C++, call by
        # call and as pipelines (one round trip each); its output (times left out) is pinned.
        T('logos_09_idl_pipeline_demo',
          ['{tsrc}/idl_hrpc_demo_gate.sh', '{src}/examples/idl_pipeline', '{build}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # The schemas demo, as shipped: examples/idl_schemas sends structured data (nested schemas, sequences,
        # Options, defaults, a string-keyed map) both ways, then runs a client generated from the IDL's
        # previous version against the same server (fields pair by key); its output is pinned.
        T('logos_09_idl_schemas_demo',
          ['{tsrc}/idl_hrpc_demo_gate.sh', '{src}/examples/idl_schemas', '{build}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ADR 0031 R4.5 — NO WELL-FORMED QUERY READS A NAME AS THE `i64` BASELINE.
        T('logos_09_ty_default',
          ['{tsrc}/ty_default_gate.sh', '{logosc}', '{tsrc}', '{tbin}/facts'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, fixtures_required=['logos_facts_all']),
        # ADR 0025 S3a — THE IMPORT PAIR THE `Buffer` LANDING NEEDS.
        T('logos_09_drain_import_pair',
          ['{tsrc}/drain_import_pair_gate.sh', '{logosc}', '{tsrc}/pass', '{src}/stdlib/mem/wql/wql.logos', '{src}/stdlib/mem/wql/rexpr_walk.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, processors=8),
        # ADR 0025 S3f — THE READ-ONCE DECISION, PINNED IN BOTH DIRECTIONS.
        T('logos_09_drain_read_once_pair',
          ['{tsrc}/drain_read_once_pair_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB, processors=8),
        # ADR 0025 §2/S6 GATE — THE BATCH LAYOUT, BOTH DIRECTIONS.
        T('logos_09_rowmajor_batch_layout',
          ['{tsrc}/rowmajor_batch_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0025 CRITERION 3'S INSTRUMENT — THE NON-BLIND ONE (#47 entry ticket).
        T('logos_09_rc_seam_hot_path',
          ['{tsrc}/rc_seam_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # ADR 0025 S3 GATE — THE ORDER ELISION, ADMITTED AND REFUSED.
        T('logos_09_order_elision_pair',
          ['{tsrc}/order_elision_pair_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ADR 0025 §8 GATE — THE GROUP FRAME IS NAMED, GROUNDED AND PRICED.
        T('logos_09_group_frame_naming',
          ['{tsrc}/group_frame_naming_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ADR 0025 S3-desc GATE — THE BACKWARD WALK (Victor's traversal axis, §3).
        T('logos_09_order_desc_pair',
          ['{tsrc}/order_desc_pair_gate.sh', '{logosc}', '{tsrc}/pass'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ADR 0025 S1 GATE 1 — SLICE-SOURCE CODEGEN, BYTE-COMPARABLE.
        T('logos_09_slice_scan_codegen',
          ['{tsrc}/slice_scan_codegen_gate.sh', '{logosc}', '{tsrc}/pass/wql_slice_scan_shape.logos', '{tsrc}/slice_scan_shape.golden'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB),
        # ADR 0025 S1 GATE 2 — THE MEMORIA SCAN'S ASYMPTOTICS (§5), MEASURED.
        T('logos_09_ctr_leaf_descent',
          ['{tsrc}/ctr_leaf_descent_gate.sh', '{logosc}', '{tsrc}/pass/ctr_leaf_descent_count.logos', '{libdir}', '{tsrc}/callgrind_calls.py', 'bt_seek_at_n', 'bt_cur_next'],   # the descent is the core; `bt_seek_at` is its N = 1 wrapper
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # ADR 0031 R0 — the Deem CORE of every surface shape, compared as text with a
        # hand-written golden (LOGOS_DEEM_DUMP=core).
        # ADR 0031 R7.2 — a fixpoint builds the index over a source its loop
        # does not change ONCE, before the loop (structural, not timed).
        T('logos_09_scc_index_hoist',
          ['{tsrc}/scc_index_hoist_gate.sh', '{logosc}', '{tsrc}/pass/wql_rel_scc_hoist_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=180, env=LIB),
        T('logos_09_core_dump',
          ['{tsrc}/core_dump_gate.sh', '{logosc}', '{tsrc}/pass/wql_core_shapes.logos', '{tsrc}/wql_core_shapes.core'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=180, env=LIB),
        # ADR 0020 §10 step 3 (#362) — THE PARITY GATE: a bound-key seek through
        # the generated projection descends once, as the direct `find` does, and
        # costs at most the gate's ceiling of it in instructions (callgrind).
        T('logos_09_ctr_point_parity',
          ['{tsrc}/ctr_point_parity_gate.sh', '{logosc}', '{tsrc}/pass/wql_ctr_point_parity.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # The multimap point read reads its key's LEAF: one structure walk, the
        # run off the leaf's column; Ir per find under a ceiling (C++ floor 8926).
        T('logos_09_mm_find_cost',
          ['{tsrc}/mm_find_cost_gate.sh', '{logosc}', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # ADR 0033: a circuit's tick costs its delta, not its state (callgrind, N vs 4N).
        T('logos_09_deem_circuit_tick_scale',
          ['{tsrc}/deem_circuit_tick_scale_gate.sh', '{logosc}', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=LIB),
        # ADR 0025 §2 (#341) — THE EMITTED SCAN RESOLVES EACH COLUMN ONCE PER BATCH:
        # `pdt_col` calls under callgrind = columns × leaf batches, not × rows.
        T('logos_09_ctr_col_hoist',
          ['{tsrc}/ctr_col_hoist_gate.sh', '{logosc}', '{tsrc}/pass/wql_ctr_col_hoist.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # #121-A — THE DROP-FLAG KEYSPACE, MEASURED BY AN INSTRUMENT THE PROGRAM DOES
        T('logos_09_cond_move_field_valgrind',
          ['{tsrc}/cond_move_field_valgrind_gate.sh', '{logosc}', '{tsrc}/pass/cond_move_field_overlap.logos', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0040 B1 — AN ABORT FREES EXACTLY THE TRANSACTION'S BLOCKS: a missed born
        # block is a definite leak, a wrongly freed older block an invalid read.
        T('logos_09_store_abort_born_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/memoria_store_abort_born.logos', '{libdir}', '40'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # ADR 0040 B3 — A CRASH AT ANY STEP OF A PUBLICATION RECOVERS THE LAST CHECKPOINT:
        # every device operation of a publication, killed and with unsynced writes lost.
        T('logos_09_store_file_device_crash',
          ['{tsrc}/device_crash_gate.sh', '{logosc}', '{tsrc}/pass/memoria_store_file_device.logos', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=900, env=LIB),
        # 2026-09-06k — A BLOCK IN EXPRESSION POSITION RUNS ITS OWN SCOPE-EXIT DROPS.
        # Floor = the fixture's own blocks, counted from its source (the stdlib's incidental ones move
        # with it): the loop's 20 `println!` buffers + its three Strings.
        T('logos_09_blockexpr_scope_drop_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/blockexpr_scope_drop_valgrind.logos', '{libdir}', '23'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # THE CONTROL: the arm that MOVES its buffer out of the block. An over-reaching
        # Floor: the loop's 20 `format!` Strings + the hand-built one.
        T('logos_09_blockexpr_scope_drop_format_ctl_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/blockexpr_scope_drop_format_ctl.logos', '{libdir}', '21'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R5: the closure struct's captures are released once each (loop literals, escaping
        # carriers) and a `Box<F>` consumed through `F: FnOnce` frees its block (N4).
        T('logos_09_a53_r5_box_fnonce_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r5_box_fnonce_consume.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        T('logos_09_a53_r5_loop_literal_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r5_closure_loop_literal.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        T('logos_09_a53_r5_escape_carriers_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r5_closure_escape_carriers.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R5b: a Box of a zero-sized value frees no block (its own drop, `Box<dyn>`, FnOnce, `*b`).
        T('logos_09_a53_r5b_box_zst_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r5b_box_zst.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R6: a closure's field-wise clone owns its own captures (each String / D released once).
        T('logos_09_a53_r6_closure_copy_clone_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r6_closure_copy_clone.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R6b: a closure owns the places it captures by value; the rest drops at its scope end.
        T('logos_09_a53_r6b_precise_capture_drop_order_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r6b_precise_capture_drop_order.logos', '{libdir}', '10'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R8b N19: a `Box<[T]>` receiver of a slice method is reborrowed, not moved and leaked.
        # Floor: its two boxes + the `println!` buffer.
        T('logos_09_a53_r8b_box_slice_method_reborrow_valgrind',
          ['{src}/tests/lattice/valgrind/leak_gate.sh', '{logosc}', '{tsrc}/pass/a53_r8b_box_slice_method_reborrow.logos', '{libdir}', '3'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R7 (D9): with -g each closure type is a DWARF structure with its captures as named members.
        T('logos_09_a53_r7_closure_dwarf',
          ['{tsrc}/closure_dwarf_gate.sh', '{logosc}', '{tsrc}/pass/a53_r7_closure_debuginfo.logos', '{tsrc}/closure_dwarf_gate.expect'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # ADR 0053 R8 N16, N17: the same gate over the closures' namespaces, generic arguments and body subprograms.
        T('logos_09_a53_r8_closure_dwarf_scopes',
          ['{tsrc}/closure_dwarf_gate.sh', '{logosc}', '{tsrc}/pass/a53_r8_closure_debug_scopes.logos', '{tsrc}/closure_dwarf_scopes.expect'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # #123 — THE SAME GATE SCRIPT over the `#[no_auto_drop]` storage-site sweep.
        T('logos_09_no_auto_drop_valgrind',
          ['{tsrc}/cond_move_field_valgrind_gate.sh', '{logosc}', '{tsrc}/pass/no_auto_drop_container.logos', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # The ADMIT half under the same instrument. The suppression fixture and its
        T('logos_09_no_auto_drop_ctl_valgrind',
          ['{tsrc}/cond_move_field_valgrind_gate.sh', '{logosc}', '{tsrc}/pass/no_auto_drop_container_ctl.logos', '{libdir}'],
          'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB),
        # The SAME gate over the POSITIONAL family (ADR 0025 S1b). Not a formality: S1b
        T('logos_09_ctr_vec_leaf_descent',
          ['{tsrc}/ctr_leaf_descent_gate.sh', '{logosc}', '{tsrc}/pass/ctr_vec_leaf_descent_count.logos', '{libdir}', '{tsrc}/callgrind_calls.py', 'btvec_seek', 'btvec_cur_next'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=LIB),
        # ADR 0020 §4.3 slice 2 — `insert into` takes the bulk builder: a landed run pays
        # no per-row lookup, a refused one goes row by row (callgrind call counts).
        T('logos_09_ctr_dml_bulk_insert',
          ['{tsrc}/dml_bulk_insert_gate.sh', '{logosc}', '{tsrc}/pass/deem_dml_bulk_insert.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # INGESTION gate (ADR 0020 §10 step 4): dense i64 rows in key order through `insert into`,
        # Ir/row by a difference of two sizes against a ratchet ceiling; C++ Memoria is the floor.
        T('logos_09_ctr_ingest_dense',
          ['{tsrc}/ctr_ingest_dense_gate.sh', '{logosc}', '{tsrc}/pass/deem_ingest_dense.logos', '{libdir}', '{tsrc}/callgrind_calls.py'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # JOIN-ORDER gate (ADR 0024 S4): the emitted fn carries BOTH join orders and one
        T('logos_09_join_order_either_side',
          ['{tsrc}/join_order_gate.sh', '{logosc}', '{tsrc}/pass/wql_join_order_dyn_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # PREPARED-PLAN gate (ADR 0024 S4i): the plan is a runtime VALUE — a type, a
        T('logos_09_prepared_plan_surface',
          ['{tsrc}/prepared_plan_gate.sh', '{logosc}', '{tsrc}/pass/wql_prepared_plan_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # DEFERRED-PLAN gate (ADR 0024 S4j): the plan's SECOND decision point — inside
        T('logos_09_deferred_plan_second_point',
          ['{tsrc}/deferred_plan_gate.sh', '{logosc}', '{tsrc}/pass/wql_deferred_plan_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # ADR 0033 I2 — the incremental circuit of each query, against a hand-written expectation
        T('logos_09_circuit_shape',
          ['{tsrc}/circuit_shape_gate.sh', '{logosc}', '{tsrc}/pass/deem_circuit_matrix.logos', '{tsrc}/circuit_shape.expected'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=180, env=LIB),
        # MULTI-ORDER JOIN gate (ADR 0024 S4k): the join-order axis is a decision over a
        T('logos_09_join_order_beyond_pair',
          ['{tsrc}/join_order_multi_gate.sh', '{logosc}', '{tsrc}/pass/wql_join_order_multi_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # KEY-ORDER LICENCE gate (ADR 0024 S4k, C1): carrying more than one nest is licensed
        T('logos_09_join_order_key_fidelity',
          ['{tsrc}/join_order_key_fidelity_gate.sh', '{logosc}', '{tsrc}/pass/wql_join_order_key_fidelity_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # WIDE-KEY INDEX TIER (ADR 0024 S6 — the value domain, the decision side).
        T('logos_09_wide_key_index_tier',
          ['{tsrc}/wide_key_index_tier_gate.sh', '{logosc}', '{tsrc}/pass/wql_join_wide_key_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB),
        # SHADOWED-COLUMN gate (ADR 0024 S3/S6 + S4k C1): a column's type is a fact about a
        T('logos_09_wql_shadowed_column',
          ['{tsrc}/wql_shadowed_column_gate.sh', '{logosc}', '{tsrc}/pass/wql_shadowed_column_e2e.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # COLUMN-DECLARATION LAYER gate (the value-domain arc, D2). `run_test.sh`
        T('logos_09_wql_column_decl_layer',
          ['{tsrc}/wql_column_decl_layer_gate.sh', '{logosc}', '{tsrc}/fail'],
          'logos;pass;suite_semantic_core;tier_full', timeout=120, env=LIB),
        # Renderer CONTENT gate: the gendir gate above only proves the dump reparses,
        T('logos_09_render_type_fidelity',
          ['{tsrc}/render_type_fidelity.sh', '{logosc}', '{tsrc}/pass/quote_item_dyn_typearg.logos'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # WHY-SIZE gate (ADR 0024 S4q): the rendered justification reaches the artifact only
        T('logos_09_why_size_reachability',
          ['{tsrc}/why_size_gate.sh', '{logosc}'],
          'logos;pass;suite_semantic_core;tier_full', timeout=180, env=LIB),
        # Diagnostics: --diag-format=json + structured exit codes (B0.2).
        T('logos_09_diag_json_format',
          ['{src}/tests/diag/json_format.sh', '{logosc}'],
          'logos;diag;suite_diag;tier_full', timeout=120),
        # ── lforge (`if (TARGET lforge)`: tools/lforge defines the target whenever
        # logosc exists, and this whole file returns early without logosc) ──
        # lforge end-to-end smoke: build, run, clean a hello-world fixture (B0.5).
        T('logos_10_lforge_smoke',
          ['{src}/tests/lforge/smoke.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B1.1: multi-target builds (lib + bin with deps), topo-sort, --release.
        T('logos_11_lforge_multitarget',
          ['{src}/tests/lforge/multitarget.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B1.5: lforge test discovers tests/*.logos, builds + runs each.
        T('logos_12_lforge_test_cmd',
          ['{src}/tests/lforge/test_cmd.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=90),
        # B1.2: mtime-based incremental rebuild.
        T('logos_13_lforge_incremental',
          ['{src}/tests/lforge/incremental.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B1.6: lforge install <prefix> places artifacts under <prefix>/{bin,lib}.
        T('logos_14_lforge_install',
          ['{src}/tests/lforge/install.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # `lforge build --dump-metacall` writes metafn-emitted ASTs as Logos source.
        T('logos_14_lforge_dump_metacall',
          ['{src}/tests/lforge/dump_metacall.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=90),
        # B1.7: logosc --only-file <path> per-file emit.
        # 180 s: the gate's own work is ~64 s of serial compiles (measured
        # 2026-10-06 under load 45), and at 60 s it timed out in every run.
        T('logos_15_emit_file',
          ['{src}/tests/lforge/emit_file.sh', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=180),
        # Archive integrity: a package must never vanish from a module archive
        T('logos_15_archive_integrity',
          ['{src}/tests/lforge/archive_integrity.sh', '{logosc}', '{libdir}', '{build}/bin/lforge'],
          'logos;lforge;suite_lforge;tier_full', timeout=300),
        # ADR 0014 slice-1: logosc --emit-docs writes a .docwr doc-facts container.
        T('logos_15_emit_docs',
          ['{src}/tests/lforge/emit_docs.sh', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # ADR 0014 slice-2: tools/docgen resolves a .docwr into docs.json (impl edges →
        T('logos_15_doc_json',
          ['{src}/tests/lforge/doc_json.sh', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=90),
        # B1.3: lforge fans out per-file lib compilation in parallel + per-file
        T('logos_16_lforge_parallel',
          ['{src}/tests/lforge/parallel.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=90, processors=4),
        # ADR 0051 R1: lforge is the build's token pool; jobs <= N, the DAG overlaps, no reap deadlock
        T('logos_16_lforge_jobserver',
          ['{src}/tests/lforge/jobserver.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_commit', timeout=300, processors=8),
        # ADR 0051 R4: a lib is one whole-module job; dependents start on its metadata archive
        T('logos_16_lforge_pipeline',
          ['{src}/tests/lforge/pipeline.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_commit', timeout=600, processors=8),
        # ADR 0014 slice-3: `lforge doc` builds libs, --emit-docs, resolves docs.json.
        T('logos_16_lforge_doc',
          ['{src}/tests/lforge/doc_cmd.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=120),
        # B1.8: lib targets accept C and asm sources alongside Logos files.
        T('logos_17_lforge_c_asm',
          ['{src}/tests/lforge/c_asm.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=90),
        # B1.9: dogfood — build stdlib_rt + stdlib_fibers via lforge and verify
        T('logos_18_lforge_dogfood_rt',
          ['{src}/tests/lforge/dogfood_rt.sh', '{build}/bin/lforge', '{logosc}', '{libdir}', '{src}/stdlib/rt'],
          'logos;lforge;suite_lforge;tier_full', timeout=120),
        # B2: project-level external deps via local paths.
        T('logos_19_lforge_external_dep',
          ['{src}/tests/lforge/external_dep.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B2.5: project-level external deps via git URLs (uses a local file://
        T('logos_20_lforge_git_dep',
          ['{src}/tests/lforge/git_dep.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B3a: transitive external deps -- a closure of local-path projects
        T('logos_21_lforge_transitive_dep',
          ['{src}/tests/lforge/transitive_dep.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B3a: lockfile records git pins; second build uses them without
        T('logos_22_lforge_lockfile',
          ['{src}/tests/lforge/lockfile.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B3b: MVS conflict detection + `lforge update` re-resolves.
        T('logos_23_lforge_mvs_update',
          ['{src}/tests/lforge/mvs_update.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B4: content-addressed build cache shared across consumers.
        T('logos_24_lforge_build_cache',
          ['{src}/tests/lforge/build_cache.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # B5: replace: directive + requires_logos: ABI floor.
        T('logos_25_lforge_replace_and_floor',
          ['{src}/tests/lforge/replace_and_floor.sh', '{build}/bin/lforge', '{logosc}', '{libdir}'],
          'logos;lforge;suite_lforge;tier_full', timeout=60),
        # PLAN INDEPENDENCE, CORPUS-WIDE (ADR 0024 S4r)
        T('logos_09_plan_independence',
          ['{tsrc}/plan_independence_gate.sh', '{logosc}', '{tsrc}/pass', '{tsrc}/run_test.sh', '12'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=['LOGOS_LIB_DIR={libdir}', 'LOGOS_TEST_LIB_DIR={tbin}'], processors=12),
        # Layout-engine agreement (see layout_engine_agreement_gate.sh for the full
        # Three independent parts, each its own test (one_scheduler_lint); each floors its own canaries.
        *[T('logos_09_layout_engine_agreement_%s' % part,
            ['{tsrc}/layout_engine_agreement_gate.sh', '{logosc}', '{libdir}', part],
            'logos;pass;suite_semantic_core;tier_full', timeout=300, env=LIB)
          for part in ('scan', 'census', 'run')],
        # The compile-UNIT partition and the ORDER it derives (unit_graph.cpp). Before
        T('logos_09_unit_graph',
          ['{tsrc}/unit_graph_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/unit_graph_gate'],
          'logos;pass;suite_semantic_core;tier_full', timeout=900, env=LIB),
        # THE DYNAMIC/INCREMENTAL VALUE DOMAIN (`RtVal`), AND THE LEDGER OF ITS `_`
        T('logos_09_rtval_domain',
          ['{tsrc}/rtval_domain_gate.sh', '{src}/stdlib/mem/wql/deem', '{src}/abi/logos.abi', '{tsrc}/rtval_fallback.ledger'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=60),
        # CODEGEN UNITS + THINLTO (ADR 0049 R1): units == 16 (pinned), stdlib units == physical cores, W=1 / W=N identity, D3 symbol set
        T('logos_09_emit_shards',
          ['{tsrc}/emit_shards_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/emit_shards_gate'],
          'logos;pass;suite_semantic_core;tier_full', timeout=600, env=LIB),
        # THE BORROW CHECK ON THE POOL (ADR 0049 R4): W=1 / W=16 archives and diagnostics identical, in body order
        T('logos_09_bc_pool',
          ['{tsrc}/bc_pool_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/bc_pool_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # NO STRONG SYMBOL IN TWO ARCHIVES (#738: long link names escaped the binary-skip set)
        T('logos_09_archive_dup_symbol',
          ['{tsrc}/archive_dup_symbol_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/archive_dup_symbol_gate', '{tbin}'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ONE #[global_allocator] IN THE CRATE GRAPH: the .pkgi record, rustc's texts (ADR 0056 R2c)
        T('logos_09_global_allocator_graph',
          ['{tsrc}/global_allocator_graph_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/global_allocator_graph_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A DEPENDENCY IS BOUND BY ITS DIGEST: a stale one is a user error, never an object (ADR 0046 D4)
        T('logos_09_dep_digest',
          ['{tsrc}/dep_digest_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/dep_digest_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A STDLIB LAYER IS A GROUP OF MODULES: @group stamp, `depends <group>` = its members, layering check (ADR 0050 R1)
        T('logos_09_module_groups',
          ['{tsrc}/module_groups_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/module_groups_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A SOURCE MEMBER THAT DOES NOT LOAD FAILS THE BUILD; a second input file is refused (census)
        T('logos_09_emit_member_fail',
          ['{tsrc}/emit_member_fail_gate.sh', '{logosc}', '{libdir}', '{tbin}/emit_member_fail_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # A FAILED METAPROGRAM ROUND SAYS THE DEMAND IT WAS WAITING ON (an unknown field type), not only its cascade
        T('logos_09_emit_round_pending',
          ['{tsrc}/emit_round_pending_gate.sh', '{logosc}', '{libdir}', '{tbin}/emit_round_pending_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB),
        # AN UPSTREAM GENERIC INSTANCE IS INLINABLE AT -O1+, rustc share_generics() (ADR 0050 D9)
        T('logos_09_share_generics',
          ['{tsrc}/share_generics_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/share_generics_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE DISPATCH JIT OF --emit-module OPENS ONLY ENUMERATED ARCHIVES, never a stray one in the lib dir (ADR 0049 R3 P5)
        T('logos_09_jit_population',
          ['{tsrc}/jit_population_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/jit_population_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # .symx HOLDS THE EXPORTED SYMBOLS FIXED BEFORE CODEGEN; the armap adds only promoted locals (ADR 0049 R3 P1)
        T('logos_09_symbol_index',
          ['{tsrc}/symbol_index_gate.sh', '{libdir}', '{tbin}/symbol_index_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120),
        # THE D4 DIGEST COVERS THE METADATA, NOT THE OBJECTS OR THE .wr0 PADS (ADR 0046 D4 amended, ADR 0049 R3 P2)
        T('logos_09_metadata_digest',
          ['{tsrc}/metadata_digest_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/metadata_digest_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A PIPELINED STDLIB BUILD IS THE UNPIPELINED ONE BYTE FOR BYTE; fixtures alike on the -O0 JIT objects (ADR 0049 R3)
        T('logos_09_pipeline',
          ['{tsrc}/pipeline_gate.sh', '{logosc}', '{libdir}', '{tbin}/stdlib-meta', '{src}', '{tbin}/pipeline_gate'],
          'logos;pass;suite_semantic_core;tier_full', timeout=1200, env=LIB),
        # A PIPELINED LAYER EDGE UNDER NINJA: -j1, Ctrl-C kills the child, an orphan finishes (ADR 0049 R3)
        T('logos_09_pipeline_signals',
          ['{tsrc}/pipeline_signals_gate.sh', '{logosc}', '{libdir}', '{tbin}/stdlib-meta', '{src}', '{tbin}/pipeline_signals_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # A CORRUPT, TRUNCATED, STALE OR MISPLACED ARCHIVE IS A CLEAR USER ERROR (ADR 0046 R0c)
        T('logos_09_archive_corrupt',
          ['{tsrc}/archive_corrupt_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/archive_corrupt_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # UNUSED DEPENDENCY ARCHIVES COST A SMALL CONSTANT EACH AND SUPPLY NOTHING (ADR 0046 D1, Rn)
        T('logos_09_dep_scaling',
          ['{tsrc}/dep_scaling_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/dep_scaling_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=600, env=LIB),
        # EVERY LIVE bench/ PROGRAM COMPILES AND ANSWERS; stale ones skipped by a list bench/README.md matches
        T('logos_09_bench_compiles',
          ['{tsrc}/bench_compiles_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/bench_compiles_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=60, env=LIB),
        # ...and each live program is its own test, read off the gate's PARITY line.
        *[T('logos_09_bench_compiles_%s_%s' % (k, b),
            ['{tsrc}/bench_compiles_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/bench_compiles_gate', k, b],
            'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB)
          for k, b in BENCH_PROGRAMS],
        # AN UNRELATED MODULE ADDED TO A TIER RENAMES NO SYMBOL THE TIER ALREADY DEFINED
        T('logos_09_tier_order',
          ['{tsrc}/tier_order_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/tier_order_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # ONE BINARY, ONE PROGRAM, FIVE RUNS: --emit-mlir IS BYTE-IDENTICAL (dlti.dl_spec entry order)
        # Each run is its own test (one_scheduler_lint: lt schedules them); the gate folds the five dumps.
        *[T('logos_09_emit_mlir_determinism_run_%d' % k,
            ['{tsrc}/emit_mlir_determinism_gate.sh', '{logosc}', '{libdir}', '{tsrc}/pass/wql_incr_eligibility_matrix.logos', '{tbin}/emit_mlir_determinism_gate', '5', str(k)],
            'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB, fixtures_setup=['emit_mlir_determinism_runs'])
          for k in range(1, 6)],
        T('logos_09_emit_mlir_determinism',
          ['{tsrc}/emit_mlir_determinism_gate.sh', '{logosc}', '{libdir}', '{tsrc}/pass/wql_incr_eligibility_matrix.logos', '{tbin}/emit_mlir_determinism_gate', '5'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=120, env=LIB, fixtures_required=['emit_mlir_determinism_runs']),
        # A MODULE BUILD PARSES EACH OF ITS SOURCE FILES ONCE (--stats "parse: N files, N parses")
        T('logos_09_parse_once',
          ['{tsrc}/parse_once_gate.sh', '{logosc}', '{libdir}', '{tbin}/parse_once_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE METAPROG ROUND EMITS ONLY THE BODIES ITS JIT CAN REACH (--stats metajit counts)
        T('logos_09_metajit_prune',
          ['{tsrc}/metajit_prune_gate.sh', '{logosc}', '{libdir}', '{tbin}/metajit_prune_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE METAPROG ROUND CHECKS WHAT ITS JIT RUNS; THE FINAL CHECK THE REST, ONCE
        T('logos_09_bc_round_defer',
          ['{tsrc}/bc_round_defer_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/bc_round_defer_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # THE BORROW CHECKER'S FACTS ARE LINEAR IN A BODY ([v; N] literal: DERIVED < 8 x points)
        T('logos_09_bc_liveness_scaling',
          ['{tsrc}/bc_liveness_scaling_gate.sh', '{logosc}', '{libdir}', '{tbin}/bc_liveness_scaling_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A METAPROG HANDLER CAN DISPATCH THROUGH A TRAIT OBJECT (the JIT's vtables are filled)
        T('logos_09_metajit_dyn',
          ['{tsrc}/metajit_dyn_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/metajit_dyn_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A -L DIRECTORY IS A SEARCH PATH: JUNK IN IT IS NEVER OPENED (ADR 0046 R4)
        T('logos_09_lib_search',
          ['{tsrc}/lib_search_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/lib_search_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
        # A CALL THE METAPROG ROUND CANNOT RESOLVE IS REFUSED WITH ITS LOCATION (never a dangling func.call)
        T('logos_09_mround_dangling',
          ['{tsrc}/mround_dangling_gate.sh', '{logosc}', '{libdir}', '{src}', '{tbin}/mround_dangling_gate'],
          'logos;pass;suite_semantic_core;tier_commit', timeout=300, env=LIB),
    ],
}


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 1 — THE CORPUS (tests/logos/CMakeLists.txt: the pass/fail loops over
# `LOGOS_SUITE_ORDER` and `logos_add_grouped_test`).
#
# One test per `*.expected` with a sibling `.logos`, from
#   tests/logos/pass/*.expected   + tests/imported/pass/**/*.expected  (MODE pass)
#   tests/logos/fail/*.expected   + tests/imported/fail/**/*.expected  (MODE fail)
# named  logos_<NN>_<suite>_<mode>_<BASE>  where BASE is CMake's NAME_WE (the
# file name up to its FIRST dot).
# ═════════════════════════════════════════════════════════════════════════════

# `LOGOS_SUITE_ORDER`, with the two-digit prefix `logos_add_grouped_test` gives
# each (anything else is "06").
SUITE_PREFIX = {
    "smoke": "01",
    "semantic_core": "02",
    "ownership": "03",
    "advanced_features": "04",
    "integration": "05",
    "diagnostics": "06",
}

# `LOGOS_SMOKE_TESTS`
SMOKE_TESTS = {
    # pass: core language features — one representative per category
    "arith_precedence", "fn_default_ret", "if_expr", "while_test", "for_sum",
    "loop_continue", "g6_struct_impl", "enum_match", "generic_identity",
    "g1_trait_impl", "closure_with_capture",
    # fail: one representative per error class
    "stray_token", "type_mismatch", "wrong_arg_count", "undef_var",
    "assign_immutable",
    # fail: parse errors (one per scenario, not per token type)
    "invalid_char_after_package",
}

# `LOGOS_INTEGRATION_TESTS`
INTEGRATION_TESTS = set("""
    derive_debug_e2e derive_debug_enum derive_debug_generic item_list_splice
    multi_derive_e2e quote_item_smoke quote_item_antiquot quote_item_nested_antiquot
    metacall_expr_blob quote_expr_smoke quote_expr_antiquot quote_expr_repeat_andand
    quote_expr_repeat_comma quote_expr_subblob quote_expr_call_arg_shapes
    quote_expr_stmt_fold quote_item_exprblob_cursor any_downcast slice6_field_accessors
    meta_pack_basic meta_pack_search meta_kind_preds meta_field_iter meta_fold_i64
    meta_field_byname meta_type_methods meta_kind_name quote_ty_smoke meta_args_count
    meta_align_of meta_tuple_intrinsics meta_has_trait meta_typelist meta_reify_type
    meta_apply meta_quote_ty_antiquot meta_quote_ty_tup_arr meta_variant_intrinsics
    meta_generic_handle meta_type_align meta_has_trait_of meta_quote_ty_pack
    meta_template_handle meta_typelist_a_side meta_fold_to_type meta_template_of_smoke
    meta_template_of_typed meta_transform meta_filter meta_const_pack
    meta_sizeof_pack_arg pub_reexport bst fibonacci quicksort linked_list stdlib_demo
    vec_usage format_basic format_types datatype_zone_basic datatype_zone_ref
    datatype_zone_ergonomic datatype_impl datatype_own datatype_relptr writ_string
    writ_typetag writ_objectmap writ_document writ_stringify writ_ex_arena
    writ_ex_containers writ_parse writ_round_trip writ_stringbuf_grow
    writ_anyval_methods writ_ctr_traversal writ_builder writ_registry_lookup
    writ_traits_full writ_traits_bugfix writ_scalar writ_buffer_i64 writ_buffer_string
    writ_string_view_interop writ_zone_seal writ_memholder_rc writ_check
    writ_import_export writ_hbs writ_lit_parse assoc_const_writ_static writ_sdn_lit
    writ_typed_arr_lit writ_typed_map_lit writ_capture_scalar writ_capture_str
    writ_capture_f64 writ_param_roundtrip writ_as_array writ_as_map
    writ_typed_array_variants writ_as_array_variants writ_as_map_variants writ_ctr_view
    writ_typed_array_all_elems writ_typed_map_all_keys writ_typed_container_clone
    writ_typed_container_equal
    writ_view_from_static writ_typed_push writ_list_comp_basic writ_list_comp_edge
    writ_map_comp_basic writ_map_comp_multi writ_comp_coerce writ_match_scalar
    writ_match_or writ_match_str writ_match_map writ_match_arr writ_match_nested
    writ_match_bind writ_match_rest writ_match_typed writ_match_or_struct
    array_i32_generic_api array_generic_push_grow writ_typed_array_grow
    fiber_basic fiber_yield fiber_future
    fiber_thread_basic fiber_thread_future
    fiber_chan_basic fiber_latch_basic fls_tls_basic
    auto_trait_send_scalar auto_trait_send_struct auto_trait_unsafe_impl
    auto_trait_generic_propagation
    blanket_impl_unbounded blanket_impl_assoc_eq instantiate_decl
    vec_full hashset_basic vecdeque_basic btreemap_basic
    atomic_basic mutex_basic
    box_basic box_drop_raii rc_basic rc_drop_inner arc_basic bytes_basic
    box_dyn_trait_basic
    io_uring_basic
    fs_basic env_basic io_print_basic panic_basic pipe_basic io_read_write_trait
    io_writev_basic
    path_basic process_basic net_basic
    math_basic random_basic thread_basic bufio_basic bufio_generic_reader
    signal_basic os_basic
    hex_basic base64_basic url_basic url_parse_basic http_types_basic http_parse_basic
    http_parse_corpus http_golden_suite http_parse_stream http_serialize_stream
    http_service_basic http_serve_bounded http_keepalive http_workers_basic
    http_chunked_body_helper http_chunked http_chunked_reader http_framing_readers
    http_roundtrip json_basic log_basic args_basic crypto_basic testing_basic
    csv_basic datetime_basic regex_basic
""".split())

# `logos_determine_suite`: the name-prefix rules, tried after the two lists.
OWNERSHIP_RE = re.compile(
    r"^(borrow_|clone_|copy_|drop_|lifetime_|unsafe_|cond_ref_|deref_|move_|mut_|"
    r"shared_|dangling_ref|assign_ref_dangling|double_mut_borrow|use_after_move|"
    r"use_while_mut_borrowed|const_ptr_write)")
ADVANCED_RE = re.compile(
    r"^(assoc_|generic_|trait_|dyn_|variadic_|closure_|impl_|default_|g1_trait_impl|"
    r"g1_standalone_impl|g1_extern_fn|g2_impl_trait_return|impl_trait_|from_|into_|"
    r"option_chain|spec_dispatch|extern_)")


def determine_suite(mode, base):
    """`logos_determine_suite(MODE BASE OUT_VAR)`."""
    if base in SMOKE_TESTS:
        return "smoke"
    if base in INTEGRATION_TESTS:
        return "integration"
    if OWNERSHIP_RE.search(base):
        return "ownership"
    if ADVANCED_RE.search(base):
        return "advanced_features"
    return "diagnostics" if mode == "fail" else "semantic_core"


# The fixture ARCHIVES the corpus links (built by add_custom_command in
# tests/logos/CMakeLists.txt into CMAKE_CURRENT_BINARY_DIR), by CMake variable.
ARCHIVES = {
    "PUB_LIB_BIN": "libpub_lib.a",
    "UB_BOUNDARY_BIN": "libub_boundary.a",
    "INLINE_LIB_BIN": "libinline_lib.a",
    "WQL_MAP_LIB_BIN": "libwql_map_lib.a",
    "MEMORIA_CTR_BIN": "libmemoria-ctr.a",
    "MEMORIA_STORE_BIN": "libmemoria-store.a",
    "MEMORIA_TESTKIT_BIN": "libmemoria-testkit.a",
    "COEX_BIN": "libcoex.a",
    "COEX2A_BIN": "libcoex2a.a",
    "COEX2B_BIN": "libcoex2b.a",
    "LAZY_PKG_BIN": "liblazy_pkg.a",
    "SD_DST_MOD_BIN": "libsd_dst_mod.a",
    "CTR_MOD_BIN": "libctr_mod.a",
    "PMAP_MOD_BIN": "libpmap_mod.a",
    "LAZY_LOWER_BIN": "liblazy_lower.a",
    "LAZY_UPPER_BIN": "liblazy_upper.a",
    "THREE_LAYER_LOW_BIN": "liblow.a",
    "THREE_LAYER_MID_BIN": "libmid.a",
    "THREE_LAYER_HI_BIN": "libhi.a",
    "TRAIT_IDENT_CHAIN_LHOM_BIN": "liblhom.a",
    "TRAIT_IDENT_CHAIN_HMID_BIN": "libhmid.a",
    "TRAIT_BLANKET_CHAIN_BMID_BIN": "libbmid.a",
    "TRAIT_BLANKET_CHAIN_BPROBE_BIN": "libbprobe.a",
    "BCXA_BIN": "libbcxa.a",
}

# `logos_pass_extra_args`: the memoria corpus links its three archives, matched
# by PREFIX (and returns before the _O2 / --test rules below).
MEMORIA_PREFIX = "memoria_"
MEMORIA_ARCHIVES = ["MEMORIA_CTR_BIN", "MEMORIA_STORE_BIN", "MEMORIA_TESTKIT_BIN"]

# `logos_pass_extra_args`: the if/elseif chain over the LOCAL_*_USERS lists, in
# chain order — the FIRST list naming BASE decides, and each archive becomes
# `-l <archive>`. (LOCAL_STDLIB_USERS and LOCAL_WRIT_USERS are defined there
# too but no branch reads them, so they add nothing and are not carried.)
PASS_ARCHIVE_USERS = [
    # LOCAL_METAPROG_PUBLIB_USERS
    ({"metacall_item_use_inherit"}, ["PUB_LIB_BIN"]),
    # LOCAL_PUBLIB_USERS
    ({"pub_module_internal_use", "pub_module_type_internal", "pub_cross_package",
      "pkg_multifile", "pub_reexport", "pub_enum_trait_cross_pkg", "tuple_field_pub_cross_pkg",
      "pub_static_cross_module", "pub_dyn_cross_module", "wql_wref_field_pkg", "schema_default_pkg",
      "use_item_reexported", "pkg_one_segment_call", "extern_pub_cross_pkg", "const_static_pub_cross_pkg",
      "const_static_qualified_path", "non_exhaustive_cross_module", "pub_reexport_qualified_path",
      "ufcs_trait_path_not_imported", "trait_impl_twin_method_vis", "vis_type_private_reachable_ok",
      "vis_restricted_reexport_within_module", "opaque_cross_module_glob", "opaque_cross_module_item",
      "canon_decl_imported_alias", "canon_foreign_pub_key_misqualified", "canon_foreign_struct_key",
      "mp_type_named_scopes"},
     ["PUB_LIB_BIN"]),
    # LOCAL_UB_BOUNDARY_USERS — the Freeze-predicate guard (archive built at -O2)
    ({"interior_mut_freeze_canary"}, ["UB_BOUNDARY_BIN"]),
    # LOCAL_INLINE_LIB_USERS — ADR 0044 D2: `#[inline]` bodies across an archive (built at -O2)
    ({"inline_cross_archive"}, ["INLINE_LIB_BIN"]),
    # LOCAL_WQLMAP_USERS — ADR 0016 cross-module mapping fusion
    ({"wql_mapping_cross_module_e2e", "mapping_hidden_rel_cross_pkg_e2e"}, ["WQL_MAP_LIB_BIN"]),
    # LOCAL_COEX_USERS — B-mv-01 / G156-1 same-name coexistence
    ({"cross_pkg_coexistence", "cross_pkg_type_coexistence",
      "cross_pkg_type_id_distinct", "cross_pkg_const_scoped", "coex_dyn_bare_key",
      "coex_enum_bare_key", "coex_tagged_enum_bare_key", "const_qualified_homonym",
      "static_homonym_cross_pkg", "coex_trait_homonym_bound", "coex_trait_qualified_path",
      "qualified_impl_target_shadowed", "renamed_impl_target_shadowed",
      "qualified_impl_target_shadowed_enum", "renamed_impl_target_shadowed_enum",
      "renamed_impl_target_with_bare_import", "block_local_use", "block_local_use_shadows_import",
      "block_local_pub_use", "cross_pkg_const_one_import", "array_len_imported_const_def_site",
      "const_initializer_read_where_written", "homonym_import_renamed_impls"}, ["COEX_BIN"]),
    # LOCAL_COEX2_USERS — same-pkg-same-name TYPE coexistence across two modules
    ({"coex_from_a", "coex_from_b"}, ["COEX2A_BIN", "COEX2B_BIN"]),
    # LOCAL_LAZY_PKG_USERS — Phase 6 lazy-mode archive
    ({"lazy_pkg_basic", "lazy_pkg_closure_reach"}, ["LAZY_PKG_BIN"]),
    # LOCAL_SD_DST_MOD_USERS — generic self-describing DST from an archive
    ({"sd_dst_module_methods"}, ["SD_DST_MOD_BIN"]),
    # LOCAL_CTR_MOD_USERS — ADR 0020 container from a binary module
    ({"container_item_from_module", "container_decl_named_imported",
      "ctr_queue_part_log_imported"}, ["CTR_MOD_BIN"]),
    # LOCAL_PMAP_MOD_USERS — ADR 0021 Phase 4a generic container alias
    ({"metaclass_pmap_from_module"}, ["PMAP_MOD_BIN"]),
    # LOCAL_LAZY_CHAIN_USERS — lazy→lazy chain
    ({"lazy_pkg_chain"}, ["LAZY_LOWER_BIN", "LAZY_UPPER_BIN"]),
    # LOCAL_THREE_LAYER_USERS — manifest depends chain
    ({"three_layer_chain"},
     ["THREE_LAYER_HI_BIN", "THREE_LAYER_MID_BIN", "THREE_LAYER_LOW_BIN"]),
    # LOCAL_TRAIT_IDENT_CHAIN_USERS — homonym trait across package archives
    ({"trait_ident_pkg_chain", "trait_ident_bare_alias_bound",
      "dyn_vtable_homonym_target"},
     ["TRAIT_IDENT_CHAIN_HMID_BIN", "TRAIT_IDENT_CHAIN_LHOM_BIN"]),
    # LOCAL_TRAIT_BLANKET_CHAIN_USERS — the blanket-alias twin
    ({"trait_blanket_bare_alias_bound"}, ["TRAIT_BLANKET_CHAIN_BMID_BIN"]),
    # LOCAL_TRAIT_BPROBE_USERS — the mirror archive
    ({"trait_blanket_homonym_bound_admits"}, ["TRAIT_BLANKET_CHAIN_BPROBE_BIN"]),
    # LOCAL_BCXA_USERS — D1 round 5 / H6 door-F callee in an archive
    ({"bc_d1r5_h6_cross_archive_admits"}, ["BCXA_BIN"]),
]

# `logos_pass_extra_args`, after the chain: name SUFFIX/PREFIX rules that append.
#   `_O2` suffix: the optimisation level IS the test (#343).
#   `test_harness_` prefix: logosc's --test mode.
#   `_debuginfo_g` suffix: compiled with -g (a debug-info failure is the test).
#   `_nortti` suffix: compiled `-C rtti=off` (ADR 0060 R9).
PASS_APPEND_RULES = [
    (re.compile(r"_O2$"), ["-O2"]),
    (re.compile(r"^test_harness_"), ["--test"]),
    (re.compile(r"_debuginfo_g$"), ["-g"]),   # the fixture is compiled with debug info
    (re.compile(r"_nortti$"), ["-C", "rtti=off"]),   # ADR 0060 R9: the general RTTI switched off
]

# `logos_fail_extra_args`, same shape. (FAIL_METAPROG_USERS maps to no flags.)
FAIL_ARCHIVE_USERS = [
    # FAIL_PUBLIB_USERS
    ({"pub_module_cross_module", "pub_module_type_cross_module", "pub_call_private",
      "non_exhaustive_struct_literal_fail", "non_exhaustive_match_fail",
      "pub_private_field_access", "enum_private_cross_pkg", "trait_private_cross_pkg",
      "tuple_field_private_cross_pkg_read", "tuple_field_private_cross_pkg_write",
      "tuple_ctor_private_cross_pkg", "extern_private_cross_pkg", "extern_block_private_cross_pkg",
      "const_private_cross_pkg", "static_private_cross_pkg", "use_const_private",
      "const_qualified_private", "static_qualified_private", "vis_use_private_fn_fail",
      "method_trait_not_reachable_fail", "vis_type_private_method_fail", "vis_type_private_binding_fail",
      "vis_restricted_reexport_other_module_fail", "opaque_cross_module_trait_not_imported_fail",
      "canon_foreign_private_key_fail", "canon_entry_qualified_private_fail",
      "metaprog_type_named_private_alias_fail", "mp_type_named_private_qualified_fail",
      "mp_type_named_unimported_fail", "mp_type_named_rename_hides_fail",
      "metaprog_legacy_name_query_scope_fail"},
     ["PUB_LIB_BIN"]),
    # FAIL_CTR_MOD_USERS — ADR 0054 D3: a restricted container from another module
    ({"container_private_from_module_fail", "ctr_part_private_fail"}, ["CTR_MOD_BIN"]),
    # FAIL_WQLMAP_USERS
    ({"wql_mapping_cross_module_priv_fail", "wql_mapping_cross_module_modvis_fail",
      "wql_mapping_hidden_rel_fail"},
     ["WQL_MAP_LIB_BIN"]),
    # FAIL_COEX_USERS
    ({"cross_pkg_ambiguous_call", "cross_pkg_const_ambiguous",
      "block_local_use_out_of_block_fail", "block_local_use_unresolved_fail",
      "block_local_pub_use_not_reexported_fail"}, ["COEX_BIN"]),
    # FAIL_TRAIT_BPROBE_USERS — refusal half of the homonym-blanket pair
    ({"trait_blanket_homonym_bound_refused"}, ["TRAIT_BLANKET_CHAIN_BPROBE_BIN"]),
    # FAIL_TRAIT_IDENT_CHAIN_USERS — a bound crossing an archive keeps its identity
    ({"trait_ident_cross_archive_bound_refused"}, ["TRAIT_IDENT_CHAIN_LHOM_BIN"]),
    # FAIL_TRAIT_IDENT_MIRROR_USERS — the mirror direction, through two archives
    ({"trait_ident_chain_mirror_bound_refused"},
     ["TRAIT_IDENT_CHAIN_HMID_BIN", "TRAIT_IDENT_CHAIN_LHOM_BIN"]),
]

# `LAYOUT_DECLINE_LEDGER`: pass tests compiled WITHOUT LOGOS_VERIFY_LAYOUT=1
# (held both ways by logos_00_layout_decline_ledger; the grounds are written at
# the ledger in tests/logos/CMakeLists.txt and tests/logos/layout_decline.ledger).
LAYOUT_DECLINE_LEDGER = {
    "memoria_dyn_boundary",
    "memoria_example_map",
    "memoria_example_multimap",
}

# `_LOGOS_DISABLED_PORTS`: tests/imported ports registered DISABLED (rustc
# accepts them, logosc refuses; see the note at the list in the CMakeLists for
# each one's diagnostic). Disabled, not dropped, so they stay countable.
DISABLED_PORTS = {
    "dropck-shadow-rebind",
    "ref-mut-binding-stable-across-guard-m2",
    "poll-problem-case-3",
    "if-generic",
}

# The `bc` label (`ctest -L bc`): imported ports by upstream SUITE DIRECTORY,
# native fixtures by filename PREFIX (the measured set — see the CMakeLists).
BC_LABEL_RES = [
    re.compile(r"/tests/imported/(pass|fail|admit)/(borrowck|nll|moves|move|regions|"
               r"lifetimes|dropck|drop|closures|variance)/"),
    re.compile(r"/tests/logos/(pass|fail)/(bc_|zone_mut|place_write|branch_merge|reborrow|nll)"),
]

# A family-forging test (imports the metaclass factory) gets the heavy timeout,
# pass or fail: a refusal twin forges the same family before it refuses. `file(READ)` + MATCHES in `logos_add_grouped_test`.
HEAVY_SOURCE_RE = re.compile(rb"logos\.lcm\.canon\.(metaclass|container_item)")
# The box is SHARED (two agents' `lt` runs): passes measured under that load
# reach ~3x their quiet time (memoria_showcase_deem 59 s quiet, 155 s loaded),
# so a limit is ~3x the slowest PASS observed, not the quiet median.
PASS_TIMEOUT, HEAVY_TIMEOUT, FAIL_TIMEOUT = 300, 450, 180

# The facts side product (task #85): `tests/logos/pass` fixtures write facts and
# are FIXTURES_SETUP for the census gates; `wql_`/`deem_` ones also set up the
# narrower glob fixture.
FACTS_GLOB_RE = re.compile(r"^(wql|deem)_")


def facts_fixtures(base):
    # `logos_facts_<base>`: one fixture's facts, for a gate that folds a few.
    if FACTS_GLOB_RE.search(base):
        return ["logos_facts_all", "logos_facts_glob", "logos_facts_" + base]
    return ["logos_facts_all", "logos_facts_" + base]


def name_we(path):
    """CMake `get_filename_component(... NAME_WE)`: the name up to its FIRST dot."""
    return os.path.basename(path).split(".", 1)[0]


def pass_extra_args(ctx, base):
    """`logos_pass_extra_args(BASE OUT_VAR)`."""
    arch = lambda keys: [a for k in keys for a in ("-l", ctx.v["tbin"] + "/" + ARCHIVES[k])]
    if base.startswith(MEMORIA_PREFIX):
        return arch(MEMORIA_ARCHIVES)
    extra = []
    for names, keys in PASS_ARCHIVE_USERS:
        if base in names:
            extra = arch(keys)
            break
    for rx, flags in PASS_APPEND_RULES:
        if rx.search(base):
            extra += flags
    return extra


def fail_extra_args(ctx, base):
    """`logos_fail_extra_args(BASE OUT_VAR)`."""
    for names, keys in FAIL_ARCHIVE_USERS:
        if base in names:
            return [a for k in keys for a in ("-l", ctx.v["tbin"] + "/" + ARCHIVES[k])]
    # `test_harness_` prefix: logosc's --test mode, as for pass tests (a
    # harness-only refusal, e.g. an unsafe `#[test]` fn).
    if base.startswith("test_harness_"):
        return ["--test"]
    return []


def grouped_test(ctx, mode, base, exp_file, logos_file, suite):
    """`logos_add_grouped_test(MODE BASE EXP_FILE LOGOS_FILE SUITE)`."""
    v = ctx.v
    if mode == "pass":
        extra = pass_extra_args(ctx, base)
        timeout = PASS_TIMEOUT
    else:
        extra = fail_extra_args(ctx, base)
        timeout = FAIL_TIMEOUT
    if HEAVY_SOURCE_RE.search(ctx.read_bytes(logos_file)):
        timeout = HEAVY_TIMEOUT
    # `corpus` is what exempts these from the tier rule.
    labels = ["logos", "corpus", mode, "suite_" + suite]
    if "/tests/imported/" in logos_file:
        labels.append("imported")
    if any(rx.search(logos_file) for rx in BC_LABEL_RES):
        labels.append("bc")
    env = ["LOGOS_LIB_DIR=" + v["libdir"]]
    if mode == "pass" and base not in LAYOUT_DECLINE_LEDGER:
        env.append("LOGOS_VERIFY_LAYOUT=1")
    # handed to EVERY test; logosc asks whether the program is listed.
    env.append("LOGOS_MLIRGEN_BUG_LEDGER=" + v["tsrc"] + "/mlir_gen_bug.ledger")
    fixtures = []
    if mode == "pass" and "/tests/logos/pass/" in logos_file:
        env.append("LOGOS_FACTS_DIR=" + v["tbin"] + "/facts/" + base)
        fixtures = facts_fixtures(base)
        if DEVICE_STORE_RE.search(ctx.read_bytes(logos_file)):
            env.append("LOGOS_RUN_DEVICES=" + DEVICES)
    t = dict(
        name="logos_%s_%s_%s_%s" % (SUITE_PREFIX.get(suite, "06"), suite, mode, base),
        command=[v["tsrc"] + "/run_test.sh", mode, v["logosc"], logos_file, exp_file] + extra,
        labels=labels, timeout=timeout, env=env, fixtures_setup=fixtures)
    # The memoria fixtures read byte fixtures through repo-root-relative paths.
    if base.startswith(MEMORIA_PREFIX):
        t["workdir"] = v["src"]
    if "/tests/imported/" in logos_file and base in DISABLED_PORTS:
        t["disabled"] = 1
    return t


def corpus_tests(ctx):
    pass_exp = sorted(ctx.glob("tests/logos/pass/*.expected")
                      + ctx.glob_recurse("tests/imported/pass", ".expected"))
    fail_exp = sorted(ctx.glob("tests/logos/fail/*.expected")
                      + ctx.glob_recurse("tests/imported/fail", ".expected"))
    for mode, exps in (("pass", pass_exp), ("fail", fail_exp)):
        for exp in exps:
            logos = exp[: -len(".expected")] + ".logos"
            if not os.path.exists(logos):
                ctx.warn("logos test: no .logos for %s, skipping" % exp)
                continue
            base = name_we(exp)
            yield grouped_test(ctx, mode, base, exp, logos, determine_suite(mode, base))


# ═════════════════════════════════════════════════════════════════════════════
# ADR 0040 B2/B4: EVERY PASS FIXTURE THAT BUILDS A MemoryStore ALSO RUNS ON THE
# RAM DEVICE (LOGOS_MEM_STORE_DEVICE=ram: cells are physical ids rather than
# addresses, so a reference followed or minted anywhere but through the store
# breaks) and with a cache bounded at zero bytes (ram-evict: every quiescent
# point evicts every block it may). Same program, same `.expected`; the device is
# read at run time, so its own corpus test runs the one binary once per device
# (run_test.sh, LOGOS_RUN_DEVICES). The population is a property of the source
# (it names a store constructor).
# ═════════════════════════════════════════════════════════════════════════════
DEVICE_STORE_RE = re.compile(rb"\b(store_new|store_load|with_id)\(")
DEVICES = "ram ram-evict"


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 2 — FACTS OF THE PASS FIXTURES NO SUITE REGISTERS (task #85): every
# `tests/logos/pass/*.logos` with NO `.expected` still emits its facts, for
# logos_09_direct_door_census. Nothing is compared.
# ═════════════════════════════════════════════════════════════════════════════
def facts_orphan_tests(ctx):
    v = ctx.v
    for fl in ctx.glob("tests/logos/pass/*.logos"):
        if os.path.exists(fl[: -len(".logos")] + ".expected"):
            continue
        b = name_we(fl)
        facts = v["tbin"] + "/facts/" + b
        yield dict(
            name="logos_09_facts_" + b,
            command=[v["tsrc"] + "/facts_emit.sh", v["logosc"], fl, facts, facts + "/obj.o"]
                    + pass_extra_args(ctx, b),
            timeout=180, labels=["logos", "pass", "suite_semantic_core", "tier_commit"],
            env=["LOGOS_LIB_DIR=" + v["libdir"]], fixtures_setup=facts_fixtures(b))


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 3 — SOUNDNESS QUEUE, ONE TEST PER ROW PROGRAM (`_squeue_srcs`): every
# tests/soundness/open/*.logos. The roster test is a singleton above.
# ═════════════════════════════════════════════════════════════════════════════
def squeue_tests(ctx):
    v = ctx.v
    for sq in ctx.glob("tests/soundness/open/*.logos"):
        b = name_we(sq)
        yield dict(
            name="logos_00_squeue_" + b,
            command=[v["tsrc"] + "/soundness_queue_gate.sh", "--one", b, v["logosc"],
                     v["tsrc"] + "/soundness_queue.ledger", v["src"]],
            timeout=120, labels=["logos", "pass", "suite_semantic_core", "tier_commit"],
            env=["LOGOS_LIB_DIR=" + v["libdir"]])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 4 — ONE TEST PER BC ADMIT PROGRAM (`_bc_admit_srcs`):
# tests/imported/admit/<dir>/*.logos -> logos_00_bc_admit_<dir>_<BASE>.
# ═════════════════════════════════════════════════════════════════════════════
def bc_admit_tests(ctx):
    v = ctx.v
    for ba in ctx.glob("tests/imported/admit/*/*.logos"):
        bb = name_we(ba)
        bd = os.path.basename(os.path.dirname(ba))
        yield dict(
            name="logos_00_bc_admit_%s_%s" % (bd, bb),
            command=[v["tsrc"] + "/bc_admit_one.sh", v["logosc"], ba, bd],
            timeout=120, labels=["logos", "pass", "suite_semantic_core", "tier_commit"],
            env=["LOGOS_LIB_DIR=" + v["libdir"]])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 5 — IR SNAPSHOTS: each tests/logos/ir/*.check with a same-named .logos,
# run through FileCheck. ABSENCE IS RED: with no FileCheck the suite does not
# shrink, it registers logos_07_ir_snapshot_UNAVAILABLE (a failing test) unless
# LOGOS_ALLOW_NO_FILECHECK is ON.
# ═════════════════════════════════════════════════════════════════════════════
IR_LABELS = ["logos", "ir_snapshot", "suite_ir", "tier_commit"]


def ir_snapshot_tests(ctx):
    v = ctx.v
    checks = ctx.glob("tests/logos/ir/*.check")
    if v["filecheck"]:
        for chk in checks:
            b = name_we(chk)
            logos = v["tsrc"] + "/ir/" + b + ".logos"
            if not os.path.exists(logos):
                ctx.warn("ir snapshot: no .logos for %s, skipping" % chk)
                continue
            # `<name>.args`: extra logosc flags, `{tbin}` = the fixture archives' directory.
            args_f = logos[:-len(".logos")] + ".args"
            extra = open(args_f).read().replace("{tbin}", v["tbin"]).split() if os.path.exists(args_f) else []
            yield dict(
                name="logos_07_ir_snapshot_" + b,
                command=[v["tsrc"] + "/ir/run_ir_snapshot.sh", v["logosc"], v["filecheck"],
                         logos, chk] + extra,
                timeout=120, labels=IR_LABELS, env=["LOGOS_LIB_DIR=" + v["libdir"]])
    elif not ctx.option("LOGOS_ALLOW_NO_FILECHECK"):
        yield dict(
            name="logos_07_ir_snapshot_UNAVAILABLE",
            command=[v["cmake"], "-E", "env", "LOGOS_IR_TESTS_MISSING=%d" % len(checks),
                     v["cmake"], "-E", "false"],
            timeout=120, labels=IR_LABELS)


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 6 — SPEC CONFORMANCE (tools/spec-extract output): tests/spec/{pass,fail}.
# Registered outside logos_add_grouped_test, so the R2 ledger is handed here too
# (pass half only, as in CMake).
# ═════════════════════════════════════════════════════════════════════════════
def spec_tests(ctx):
    v = ctx.v
    for mode, timeout in (("pass", 120), ("fail", 60)):
        for exp in ctx.glob("tests/spec/%s/*.expected" % mode):
            logos = exp[: -len(".expected")] + ".logos"
            if not os.path.exists(logos):
                ctx.warn("spec test: no .logos for %s, skipping" % exp)
                continue
            env = ["LOGOS_LIB_DIR=" + v["libdir"]]
            if mode == "pass":
                env.append("LOGOS_MLIRGEN_BUG_LEDGER=" + v["tsrc"] + "/mlir_gen_bug.ledger")
            yield dict(
                name="logos_25_spec_%s_%s" % (mode, name_we(exp)),
                command=[v["tsrc"] + "/run_test.sh", mode, v["logosc"], logos, exp],
                timeout=timeout, labels=["logos", "corpus", mode, "suite_spec"], env=env)


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 7 — LISTED-CASE GATES over named pass fixtures.
# ═════════════════════════════════════════════════════════════════════════════
# `GENDIR_CASE`: the --gen-dir round trip, one representative per corpus axis
# plus the emitter-output cases that found renderer holes.
GENDIR_CASES = [
    "quote_item_vis_antiquote", "quote_item_opt_use", "quote_item_parse_as",
    "quote_item_wstatic_typearg", "quote_item_wstatic_const", "quote_item_ctrfamily_impl",
    "quote_item_dyn_typearg", "wql_tuple_first_e2e", "query_mapping_runtime_e2e",
    "quote_item_exprblob_cursor", "quote_item_qual_call_render",
    # ADR 0030 R0 D1: the round trip is held to full AST equality. `&'_ T` params
    # (the render dropped `'_`) and a reparse past the head arena chunk (the census
    # read the root by offset and crashed).
    "adv_rec_tc", "wql_chain_wide_e2e",
    #, the D1 rows: `W<>` + a skipped empty list + `E::V(x)` as a
    # quote builds it (derive on a local type), field doc comments + `T::Assoc`
    # + a spliced WritStatic + resolved `<type:T>` + a turbofish struct literal
    # (container families), a `deem` item, `let <pattern>`, `#f(args)` in an
    # expression quote, `self.#f` in a repeat.
    "block_local_derive", "container_item_e2e", "deem_batch_scan_drain",
    "memoria_ctr_vec_pos_pushdown", "quote_pattern_name_antiquote", "wql_uda_e2e",
    "deem_circuit_join_e2e",
    # ADR 0048 R9.3: a column-pair op and an `agg` in an emitted source impl.
    "quote_item_rel_op_pair",
    # ADR 0048 R20: a pair op over components (`(key.0, key.1)`, `(key.0, ts)`).
    "quote_item_rel_op_pair_component",
    # ADR 0048 R11.3: `estimate <rel>(#c, …)` — an antiquote in the column list.
    "quote_item_estimate_antiquote",
    # ADR 0048 R18: a resolved tuple `<type:(i64, u64)>` in a spliced CFG reparses
    # as a TUPLE_TYPE child and compares equal by its spelling.
    "metaclass_tuple_key",
]
# `FLATBODY_CASE`: a Deem-emitted fn body is FLAT (ADR 0024 S5), one per emitter family.
FLATBODY_CASES = [
    "wql_first_fold_e2e", "wql_join_e2e", "wql_aggregate_e2e",
    "wql_datalog_stratified_e2e", "deem_ctr_family_streams",
]
LISTED_GATES = [
    # (name prefix, gate script under tests/logos, cases)
    ("logos_09_gendir_", "run_gendir_test.sh", GENDIR_CASES),
    ("logos_09_flat_emitted_body_", "flat_body_gate.sh", FLATBODY_CASES),
]


def listed_gate_tests(ctx):
    v = ctx.v
    for prefix, script, cases in LISTED_GATES:
        for case in cases:
            yield dict(
                name=prefix + case,
                command=[v["tsrc"] + "/" + script, v["logosc"],
                         v["tsrc"] + "/pass/" + case + ".logos"],
                timeout=180, labels=["logos", "pass", "suite_semantic_core", "tier_full"],
                env=["LOGOS_LIB_DIR=" + v["libdir"]])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 8 — THE ENUMERATOR (tests/exhaustive), only when its harness exists.
# The smoke tier is `tier_explicit`: test-levels.sh runs it from its own block.
# ═════════════════════════════════════════════════════════════════════════════
EXHAUSTIVE_TIERS = [("smoke", 600, "tier_explicit"), ("full", 1800, "tier_full")]


def exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/exhaustive/harness.py"):
        return
    for tier, timeout, tier_label in EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_26_exhaustive_" + tier,
            command=[v["src"] + "/tests/exhaustive/run_tier.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=12,
            labels=["logos", "exhaustive", "suite_exhaustive", tier_label])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 9 — THE TRAIT-OBJECT GENERATOR (tests/dyn_exhaustive), rustc as oracle.
# Each tier is red on a failure not in failures.ledger AND on a row that now
# agrees (ADR 0047). `refuse` is the programs rustc rejects.
# ═════════════════════════════════════════════════════════════════════════════
DYN_EXHAUSTIVE_TIERS = [("smoke", 600), ("full", 1800), ("refuse", 600)]


def dyn_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/dyn_exhaustive/dyngen.py"):
        return
    for tier, timeout in DYN_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_27_dyn_exhaustive_" + tier,
            command=[v["src"] + "/tests/dyn_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "dyn_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 10 — THE METHOD-PROBE GENERATOR (tests/probe_exhaustive), rustc as
# oracle, on dyn_exhaustive's harness. Same three-direction ledger drift.
# ═════════════════════════════════════════════════════════════════════════════
PROBE_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 900), ("refuse", 300),
                          ("rcv_smoke", 300), ("rcv_full", 900), ("rcv_refuse", 300)]   # ADR 0057 G0


def probe_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/probe_exhaustive/probegen.py"):
        return
    for tier, timeout in PROBE_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_28_probe_exhaustive_" + tier,
            command=[v["src"] + "/tests/probe_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "probe_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 11 — THE CLOSURE GENERATOR (tests/closure_exhaustive, ADR 0053 R1),
# rustc as oracle, on dyn_exhaustive's harness. Same three-direction ledger drift.
# ═════════════════════════════════════════════════════════════════════════════
CLOSURE_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 1200), ("refuse", 300)]


def closure_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/closure_exhaustive/clgen.py"):
        return
    for tier, timeout in CLOSURE_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_29_closure_exhaustive_" + tier,
            command=[v["src"] + "/tests/closure_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "closure_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 12 — THE VISIBILITY GENERATOR (tests/visibility_exhaustive, ADR 0054
# R0), rustc as oracle, on dyn_exhaustive's helpers; multi-package programs.
# Same ledger drift, plus the class column.
# ═════════════════════════════════════════════════════════════════════════════
VISIBILITY_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 1200)]


def visibility_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/visibility_exhaustive/visgen.py"):
        return
    for tier, timeout in VISIBILITY_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_30_visibility_" + tier,
            command=[v["src"] + "/tests/visibility_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "visibility_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 13 — THE BOX GENERATOR (tests/box_exhaustive, ADR 0055 R0), rustc as
# oracle, on dyn_exhaustive's harness. Same three-direction ledger drift.
# ═════════════════════════════════════════════════════════════════════════════
BOX_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 2400), ("refuse", 300)]


def box_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/box_exhaustive/boxgen.py"):
        return
    for tier, timeout in BOX_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_31_box_exhaustive_" + tier,
            command=[v["src"] + "/tests/box_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "box_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 14 — THE ALLOCATOR GENERATOR (tests/alloc_exhaustive, ADR 0056 G0),
# rustc (RUSTC_BOOTSTRAP=1, allocator_api) as oracle, on boxgen's pointees and
# ops. Same three-direction ledger drift; the D7 hard facts before any verdict.
# ═════════════════════════════════════════════════════════════════════════════
ALLOC_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 2400), ("refuse", 300)]


def alloc_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/alloc_exhaustive/allocgen.py"):
        return
    for tier, timeout in ALLOC_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_32_alloc_exhaustive_" + tier,
            command=[v["src"] + "/tests/alloc_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "alloc_exhaustive", "suite_exhaustive", "tier_full"])


# ═════════════════════════════════════════════════════════════════════════════
# FAMILY 15 — THE OPAQUE-TYPE GENERATOR (tests/opaque_exhaustive, ADR 0058 G0):
# RPIT, RPITIT, TAIT, ATPIT; rustc (RUSTC_BOOTSTRAP=1, type_alias_impl_trait,
# impl_trait_in_assoc_type) as oracle. Same three-direction ledger drift.
# ═════════════════════════════════════════════════════════════════════════════
OPAQUE_EXHAUSTIVE_TIERS = [("smoke", 300), ("full", 2400), ("refuse", 300)]


def opaque_exhaustive_tests(ctx):
    v = ctx.v
    if not os.path.exists(v["src"] + "/tests/opaque_exhaustive/opaquegen.py"):
        return
    for tier, timeout in OPAQUE_EXHAUSTIVE_TIERS:
        yield dict(
            name="logos_33_opaque_exhaustive_" + tier,
            command=[v["src"] + "/tests/opaque_exhaustive/run_gate.sh", tier, v["logosc"], v["libdir"]],
            timeout=timeout, processors=16,
            labels=["logos", "opaque_exhaustive", "suite_exhaustive", "tier_full"])


# Every family, with the build directory its tests run from. All of them come
# from tests/logos/CMakeLists.txt, so their default workdir is {build}/tests/logos.
FAMILIES = [
    ("tests/logos", corpus_tests),
    ("tests/logos", facts_orphan_tests),
    ("tests/logos", squeue_tests),
    ("tests/logos", bc_admit_tests),
    ("tests/logos", ir_snapshot_tests),
    ("tests/logos", spec_tests),
    ("tests/logos", listed_gate_tests),
    ("tests/logos", exhaustive_tests),
    ("tests/logos", dyn_exhaustive_tests),
    ("tests/logos", probe_exhaustive_tests),
    ("tests/logos", closure_exhaustive_tests),
    ("tests/logos", visibility_exhaustive_tests),
    ("tests/logos", box_exhaustive_tests),
    ("tests/logos", alloc_exhaustive_tests),
    ("tests/logos", opaque_exhaustive_tests),
]
