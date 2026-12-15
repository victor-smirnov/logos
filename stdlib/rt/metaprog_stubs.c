// Stubs for metaprog host symbols when linking a non-JIT binary.
//
// The Logos compiler's metaprog stdlib (std.compiler.metaprog —
// Emitter, OView, error_at, etc.) externs these symbols. The host
// compiler binary defines real impls in main.cpp and binds them at
// JIT-link time. After hooks have run, the user's compiled artifact
// strips the handler bodies (see main.cpp's "strip metaprog hook fns
// from the FINAL prog" pass), but the *imported* stdlib fns
// (Emitter::commit, oview_module_ast, OView::drop, error_at) still
// land in the user object as dead code — they're non-generic, package-
// level, and the current emit pass keeps them.
//
// Until the emitter learns to drop unreferenced stdlib fns, these
// stubs satisfy the linker. They abort if ever called, because that
// would mean a non-handler is invoking metaprog machinery in the
// runtime — a bug.

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

static void __attribute__((noreturn)) metaprog_unavailable(const char* fn) {
    fprintf(stderr,
        "logos: metaprog runtime symbol '%s' invoked outside the compiler\n",
        fn);
    abort();
}

__attribute__((weak))
int32_t logos_emit_source(const char* src) {
    (void)src;
    metaprog_unavailable("logos_emit_source");
}

__attribute__((weak))
int32_t logos_emit_item_blob(const uint8_t* data, uint64_t size) {
    (void)data; (void)size;
    metaprog_unavailable("logos_emit_item_blob");
}

__attribute__((weak))
int32_t logos_metaprog_test_module_blob(const char* src, uint64_t src_len,
                                        const uint8_t** out_data,
                                        uint64_t* out_size) {
    (void)src; (void)src_len; (void)out_data; (void)out_size;
    metaprog_unavailable("logos_metaprog_test_module_blob");
}

__attribute__((weak))
void logos_get_module_ast_oview(void** out_holder,
                                uint64_t* out_root_offset,
                                const uint8_t** out_zone_base) {
    (void)out_holder; (void)out_root_offset; (void)out_zone_base;
    metaprog_unavailable("logos_get_module_ast_oview");
}

__attribute__((weak))
void logos_holder_release(void* h) {
    (void)h;
    // Tolerate a null-holder release path without aborting: hooks
    // running outside metaprog mode never get a real holder, so the
    // RC drop on an OView whose holder field is 0 is a normal exit.
    if (h == 0) return;
    metaprog_unavailable("logos_holder_release");
}

__attribute__((weak))
void logos_metaprog_error(const char* msg) {
    (void)msg;
    metaprog_unavailable("logos_metaprog_error");
}

__attribute__((weak))
void logos_metaprog_error_at(uint32_t target_offset, const char* msg) {
    (void)target_offset; (void)msg;
    metaprog_unavailable("logos_metaprog_error_at");
}

__attribute__((weak))
void logos_metaprog_error_located(const char* msg) {
    (void)msg;
    metaprog_unavailable("logos_metaprog_error_located");
}

__attribute__((weak))
const uint8_t* logos_test_make_bin_op_blob(void) {
    metaprog_unavailable("logos_test_make_bin_op_blob");
}

__attribute__((weak))
const uint8_t* logos_quote_expr_subst(const uint8_t* tpl, uint64_t tpl_size,
                                      const void* idents_ptr,
                                      uint64_t idents_count) {
    (void)tpl; (void)tpl_size; (void)idents_ptr; (void)idents_count;
    metaprog_unavailable("logos_quote_expr_subst");
}

__attribute__((weak))
const uint8_t* logos_parse_as(const uint8_t* s, uint64_t len, uint32_t rule_id) {
    (void)s; (void)len; (void)rule_id;
    metaprog_unavailable("logos_parse_as");
}

__attribute__((weak))
const uint8_t* logos_qib_pack_idents(const void* const* arr, uint64_t n) {
    (void)arr; (void)n;
    metaprog_unavailable("logos_qib_pack_idents");
}

__attribute__((weak))
void logos_qib_free_idents(const uint8_t* blob) {
    (void)blob;
    metaprog_unavailable("logos_qib_free_idents");
}

__attribute__((weak))
const uint8_t* logos_qib_pack_blobs(const uint8_t* const* arr, uint64_t n) {
    (void)arr; (void)n;
    metaprog_unavailable("logos_qib_pack_blobs");
}

__attribute__((weak))
void logos_qib_free_blobs(const uint8_t* blob) {
    (void)blob;
    metaprog_unavailable("logos_qib_free_blobs");
}

__attribute__((weak))
const uint8_t* logos_metaprog_gensym(const uint8_t* pref, uint64_t pref_len,
                                     uint64_t* out_len) {
    (void)pref; (void)pref_len; (void)out_len;
    metaprog_unavailable("logos_metaprog_gensym");
}

// ADR 0059 D2: the scope a hook's own type text resolves at.
__attribute__((weak))
uint32_t logos_metaprog_target_scope(void) {
    metaprog_unavailable("logos_metaprog_target_scope");
}

// #729: the value-name table a query handler consults. JIT-bound in the
// compiler; a binary that links the stdlib carries the handler's code dead.
__attribute__((weak))
int32_t logos_metaprog_value_known(const uint8_t* name, uint64_t len) {
    (void)name; (void)len;
    metaprog_unavailable("logos_metaprog_value_known");
}

__attribute__((weak))
const uint8_t* logos_metaprog_value_type(const uint8_t* name, uint64_t len, uint64_t* out_len) {
    (void)name; (void)len; (void)out_len;
    metaprog_unavailable("logos_metaprog_value_type");
}

// A struct's field facts (field_type_name / struct_field_count /
// struct_field_name): JIT-bound in the compiler; dead in a linked binary.
__attribute__((weak))
const uint8_t* logos_metaprog_field_type(const uint8_t* ty, uint64_t ty_len,
                                         const uint8_t* field, uint64_t field_len, uint64_t* out_len) {
    (void)ty; (void)ty_len; (void)field; (void)field_len; (void)out_len;
    metaprog_unavailable("logos_metaprog_field_type");
}

__attribute__((weak))
int64_t logos_metaprog_struct_field_count(const uint8_t* ty, uint64_t ty_len) {
    (void)ty; (void)ty_len;
    metaprog_unavailable("logos_metaprog_struct_field_count");
}

__attribute__((weak))
int32_t logos_metaprog_type_decl_kind(const uint8_t* ty, uint64_t ty_len) {
    (void)ty; (void)ty_len;
    metaprog_unavailable("logos_metaprog_type_decl_kind");
}

__attribute__((weak))
const uint8_t* logos_metaprog_type_alias_target(const uint8_t* ty, uint64_t ty_len, uint64_t* out_len) {
    (void)ty; (void)ty_len; (void)out_len;
    metaprog_unavailable("logos_metaprog_type_alias_target");
}

__attribute__((weak))
const uint8_t* logos_metaprog_struct_field_name(const uint8_t* ty, uint64_t ty_len, int64_t i, uint64_t* out_len) {
    (void)ty; (void)ty_len; (void)i; (void)out_len;
    metaprog_unavailable("logos_metaprog_struct_field_name");
}

// ADR 0059 type handles (TypeH): JIT-bound in the compiler; dead in a linked binary.
__attribute__((weak))
uint32_t logos_metaprog_target_type(void) { metaprog_unavailable("logos_metaprog_target_type"); }

__attribute__((weak))
uint32_t logos_metaprog_type_of_node(uint32_t node) { (void)node; metaprog_unavailable("logos_metaprog_type_of_node"); }

__attribute__((weak))
uint32_t logos_metaprog_fn_open(const uint8_t* p, uint64_t len) {
    (void)p; (void)len;
    metaprog_unavailable("logos_metaprog_fn_open");
}

__attribute__((weak))
uint32_t logos_metaprog_method_open(uint32_t h, const uint8_t* p, uint64_t len) {
    (void)h; (void)p; (void)len;
    metaprog_unavailable("logos_metaprog_method_open");
}

__attribute__((weak))
int64_t logos_metaprog_fn_query(uint32_t rec, uint32_t op, uint64_t i) {
    (void)rec; (void)op; (void)i;
    metaprog_unavailable("logos_metaprog_fn_query");
}

__attribute__((weak))
const uint8_t* logos_metaprog_fn_text(uint32_t rec, uint32_t op, uint64_t i, uint64_t j, uint64_t* out_len) {
    (void)rec; (void)op; (void)i; (void)j; (void)out_len;
    metaprog_unavailable("logos_metaprog_fn_text");
}

__attribute__((weak))
uint32_t logos_metaprog_slot_type(uint64_t uid) {
    (void)uid;
    metaprog_unavailable("logos_metaprog_slot_type");
}

__attribute__((weak))
uint32_t logos_metaprog_type_named(const uint8_t* p, uint64_t len, uint32_t scope_node) {
    (void)p; (void)len; (void)scope_node;
    metaprog_unavailable("logos_metaprog_type_named");
}

__attribute__((weak))
int32_t logos_metaprog_type_has_trait_args(uint32_t h, const uint8_t* p, uint64_t len,
                                           const uint32_t* args, uint64_t n) {
    (void)h; (void)p; (void)len; (void)args; (void)n;
    metaprog_unavailable("logos_metaprog_type_has_trait_args");
}

__attribute__((weak))
int32_t logos_metaprog_type_has_trait(uint32_t h, const uint8_t* p, uint64_t len) {
    (void)h; (void)p; (void)len;
    metaprog_unavailable("logos_metaprog_type_has_trait");
}

__attribute__((weak))
int64_t logos_metaprog_type_query(uint32_t op, uint32_t h, uint64_t i, uint64_t j) {
    (void)op; (void)h; (void)i; (void)j;
    metaprog_unavailable("logos_metaprog_type_query");
}

__attribute__((weak))
const uint8_t* logos_metaprog_type_text(uint32_t op, uint32_t h, uint64_t i, uint64_t j, uint64_t* out_len) {
    (void)op; (void)h; (void)i; (void)j; (void)out_len;
    metaprog_unavailable("logos_metaprog_type_text");
}

__attribute__((weak))
uint32_t logos_metaprog_ctr_open(const uint8_t* p, uint64_t len) { (void)p; (void)len; metaprog_unavailable("logos_metaprog_ctr_open"); }

__attribute__((weak))
int64_t logos_metaprog_ctr_query(uint32_t rec, uint32_t op, uint64_t i) {
    (void)rec; (void)op; (void)i;
    metaprog_unavailable("logos_metaprog_ctr_query");
}

__attribute__((weak))
const uint8_t* logos_metaprog_ctr_text(uint32_t rec, uint32_t op, uint64_t i, uint64_t* out_len) {
    (void)rec; (void)op; (void)i; (void)out_len;
    metaprog_unavailable("logos_metaprog_ctr_text");
}

__attribute__((weak))
uint32_t logos_metaprog_src_open(uint32_t h) { (void)h; metaprog_unavailable("logos_metaprog_src_open"); }

__attribute__((weak))
int64_t logos_metaprog_src_query(uint32_t rec, uint32_t op, uint64_t rel, uint64_t i) {
    (void)rec; (void)op; (void)rel; (void)i;
    metaprog_unavailable("logos_metaprog_src_query");
}

__attribute__((weak))
const uint8_t* logos_metaprog_src_text(uint32_t rec, uint32_t op, uint64_t rel, uint64_t i, uint64_t* out_len) {
    (void)rec; (void)op; (void)rel; (void)i; (void)out_len;
    metaprog_unavailable("logos_metaprog_src_text");
}

__attribute__((weak))
const uint8_t* logos_macro_arg(uint64_t site_id, uint64_t arg_idx) {
    (void)site_id; (void)arg_idx;
    metaprog_unavailable("logos_macro_arg");
}

// Rule-IR handoff for deem/mapping item thunks (ADR 0016). The std layer's
// own deem items (logos.std.canon.canon, ADR 0020) put __metacall_thunk_*
// bodies referencing this into liblogos-std.a — dead in a compiled binary,
// but the linker still wants the symbol.
__attribute__((weak))
const uint8_t* logos_rule_ir(uint64_t site_id) {
    (void)site_id;
    metaprog_unavailable("logos_rule_ir");
}

// CFG-document handoff for the container factory (ADR 0030 R0 M6). The
// factory's thunk body references it; dead in a compiled binary.
__attribute__((weak))
const uint8_t* logos_wstatic_cfg(const uint8_t* hash_hex, uint64_t len) {
    (void)hash_hex; (void)len;
    metaprog_unavailable("logos_wstatic_cfg");
}

__attribute__((weak))
int32_t logos_emit_item_blob_subst(const void* blob) {
    (void)blob;
    metaprog_unavailable("logos_emit_item_blob_subst");
}

__attribute__((weak))
int32_t logos_emit_item_blob_subst_in(const void* blob, const char* unit_key) {
    (void)blob; (void)unit_key;
    metaprog_unavailable("logos_emit_item_blob_subst_in");
}

// #345: the splice into a named package (logos.std.wql.deem_bind).
__attribute__((weak))
int32_t logos_emit_item_blob_subst_pkg(const void* blob, const char* pkg) {
    (void)blob; (void)pkg;
    metaprog_unavailable("logos_emit_item_blob_subst_pkg");
}

// UnitGraph §1.2 unit-scope declaration. Same reason as every stub above:
// `__container_factory` / `__container_item` call these, their bodies land in
// liblogos-lcm.a as dead code, and a user binary that links the stdlib must
// still resolve the symbol. Caught by logos_15_doc_json, which links docgen
// against the stdlib archives — the shims are JIT-bound in the compiler and
// have no definition anywhere else.
__attribute__((weak))
void logos_emit_unit_push(const char* key) {
    (void)key;
    metaprog_unavailable("logos_emit_unit_push");
}

__attribute__((weak))
void logos_emit_unit_pop(void) {
    metaprog_unavailable("logos_emit_unit_pop");
}

__attribute__((weak))
const uint8_t* logos_qib_pack_cursors(const void* const* arr, uint64_t n) {
    (void)arr; (void)n;
    metaprog_unavailable("logos_qib_pack_cursors");
}

__attribute__((weak))
const uint8_t* logos_qib_pack_values(const void* const* arr, const uint8_t* tags, uint64_t n) {
    (void)arr; (void)tags; (void)n;
    metaprog_unavailable("logos_qib_pack_values");
}

__attribute__((weak))
void logos_qib_free_cursors(const uint8_t* blob) {
    (void)blob;
    metaprog_unavailable("logos_qib_free_cursors");
}

__attribute__((weak))
void logos_get_module_ast(const uint8_t** out_base, uint64_t* out_size) {
    (void)out_base; (void)out_size;
    metaprog_unavailable("logos_get_module_ast");
}

__attribute__((weak))
const uint8_t* logos_metacall_freeze2(uint64_t root_word) {
    (void)root_word;
    metaprog_unavailable("logos_metacall_freeze2");
}

// ── Fiber-runtime stubs for the metacall JIT ────────────────────────
//
// liblstdlib_fibers.a (fiber_ctx.S) carries TLS relocations
// (R_X86_64_GOTTPOFF) that ORC's RuntimeDyld can't resolve, so it's
// filtered out of the metacall JIT's archive set. Metaprog handlers
// never actually run on a Logos fiber — they execute on the host's
// main thread — but their compiled bodies may transitively reference
// these symbols through stdlib types (Vec, String, …) that have
// fiber-aware paths. Weak no-op stubs here let the JIT link without
// pulling in the real, non-relocatable archive.
//
// At user-link time these stubs are overridden by the strong
// definitions in liblstdlib_fibers.a.

__attribute__((weak))
void logos_fiber_switch(void* from, const void* to) {
    (void)from; (void)to;
    metaprog_unavailable("logos_fiber_switch");
}

__attribute__((weak))
void* logos_get_fiber_entry_addr(void) {
    metaprog_unavailable("logos_get_fiber_entry_addr");
}

__attribute__((weak))
void logos_fiber_entry(void) {
    metaprog_unavailable("logos_fiber_entry");
}

// Pointer accessors: the real fiber_ctx.S uses TLS via GOTTPOFF; the
// stubs hand back a single non-TLS slot — handlers don't share fiber
// state, so a single global is fine for the JIT-only path. (At user
// link time fiber_ctx.S's strong definitions override these.)
// MUST NOT be __thread here: TLS relocations would make this .o
// unloadable by ORC RuntimeDyld too, putting us back at square one.
static void* _stub_slot;

__attribute__((weak)) void* logos_sched_get(void) { return _stub_slot; }
__attribute__((weak)) void  logos_sched_set(void* p) { _stub_slot = p; }
__attribute__((weak)) void* logos_thread_get(void) { return _stub_slot; }
__attribute__((weak)) void  logos_thread_set(void* p) { _stub_slot = p; }
__attribute__((weak)) void* logos_reactor_get(void) { return _stub_slot; }
__attribute__((weak)) void  logos_reactor_set(void* p) { _stub_slot = p; }
__attribute__((weak)) int64_t* logos_user_tls_get(void) { return (int64_t*)&_stub_slot; }
__attribute__((weak)) void  logos_user_tls_set(int64_t* p) { (void)p; }

// Process-global cross-thread fiber-wake hook (fiber_ctx.S .data slot). The
// std thread pool installs its waker here; lcm's future_complete reads it.
// JIT-only stub uses a dedicated non-TLS slot; fiber_ctx.S overrides at link.
static int64_t _stub_xwake;
__attribute__((weak)) int64_t logos_xwake_get(void) { return _stub_xwake; }
__attribute__((weak)) void  logos_xwake_set(int64_t p) { _stub_xwake = p; }

// Fiber stack provisioning (logos_fiber_stack_alloc/free) lives in fiber_stack.c
// and the monotonic clock (logos_clock_now) in clock.c — strong implementations
// in this same rt archive. No weak stub is needed for either: they are always
// resolvable for both the metacall JIT and user links (unlike logos_xwake_*,
// whose strong def sits in the separately-filtered fibers archive). An LCM
// target that does not link liblstdlib_rt.a provides its own.
