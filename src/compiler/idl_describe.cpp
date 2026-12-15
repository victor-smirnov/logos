// ADR 0064 I3: the description document of a program's interface exports (D6.1),
// `logosc --emit-idl` / `logos-idl`. Sema closes the exports (LProgram::
// idl_described: every type concrete, every command at its instance); this file
// only writes them as one Writ document:
//
//   { 0 version (1), 1 interfaces: [ interface ], 2 schemas: [ schema ] }
//   interface { 0 name (ADR 0060 display form: `pkg.Trait<args>`), 1 methods: [ method ] }
//   method    { 0 name, 1 command (its schema's display name), 2 the command's schema
//               document (ADR 0065 W6 key 11: { 0 code, 1 fields }), 3 inputs, 4 outputs,
//               5 result (a type's display name) }
//   channel   { 0 name, 1 the element type's display name }
//   schema    { 0 display name, 1 its schema document (key 11) }: every schema a
//             command's field, a result or a channel names, nested, commands aside (I4)
//
// A type is named by its display form; its full ADR 0060 document (layout) is
// what a peer exchanges at SESSION_START (I6), not part of this document.
#include "idl_describe.hpp"
#include "idl_cxx.hpp"

#include <logos/compiler/lir.hpp>
#include <logos/compiler/lir_view.hpp>
#include <logos/compiler/sema.hpp>
#include <logos/writ/clone.hpp>
#include <logos/writ/compat.hpp>
#include <logos/writ/stringify.hpp>

#include <cstdio>
#include <format>

namespace logos::compiler {

using logos::writ::AnyVal;
using logos::writ::WritAccess;
using logos::writ::arena_offset_t;

namespace {

AnyVal ref_of(logos::writ::Writ& doc, uint32_t off) {
    AnyVal r; r.set_ref(WritAccess::base(doc) + off); return r;
}
AnyVal str_of(logos::writ::Writ& doc, std::string_view s) { return doc.make_string(s).get().to_anyval(); }
AnyVal tiny(logos::writ::Writ& doc, const std::vector<std::pair<uint8_t, AnyVal>>& kv) {
    const uint32_t m = doc.make_tiny_map_view(uint8_t(kv.size())).get().offset().value();
    for (auto& [k, x] : kv) logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).put(k, x).get();
    return logos::writ::TinyMapView(arena_offset_t(m), doc.holder()).to_anyval();
}
AnyVal array(logos::writ::Writ& doc, const std::vector<AnyVal>& xs) {
    const uint32_t a = doc.make_array(uint64_t(xs.size())).get().offset().value();
    for (auto& x : xs) logos::writ::ArrayView(arena_offset_t(a), doc.holder()).push_back(x).get();
    return ref_of(doc, a);
}
std::string name_of(TypeRef t) { return t ? type_doc_name(t) : std::string(); }

}  // namespace

int emit_idl_description(lir::LProgram& prog, const std::string& out_path, IdlTarget target,
                         const std::string& source) {
    std::unordered_map<std::string, lir_view::StructView> decls;   // `pkg::Name` -> declaration
    for (auto& sd : prog.structs)
        if (sd) decls.emplace(std::string(sd.pkg()) + "::" + std::string(sd.name()), sd);
    // A description of no interface is a file that forgot its exports: an
    // `#[interface]` trait enters the description only by `export I<..>;` (D5).
    if (prog.idl_described.empty()) {
        std::fprintf(stderr, "logos-idl: %s exports no interface: name each one a client may hold with "
                             "`export I<..>;` (ADR 0064 D5)\n", source.c_str());
        return 1;
    }
    auto doc = logos::writ::make_doc_single_chunk().get();
    std::vector<AnyVal> ifaces;
    for (const auto& ii : prog.idl_described) {
        std::string iname = ii.pkg + "." + ii.name;
        if (!ii.args.empty()) {
            iname += "<";
            for (size_t k = 0; k < ii.args.size(); ++k) iname += (k ? ", " : "") + name_of(ii.args[k]);
            iname += ">";
        }
        std::vector<AnyVal> methods;
        for (const auto& m : ii.methods) {
            const std::string spath = std::string(TypeRef(m.command).pkg_name()) + "::" +
                                      std::string(TypeRef(m.command).struct_name());
            auto it = decls.find(spath);
            if (it == decls.end()) {
                std::fprintf(stderr, "logosc: ICE: --emit-idl: %s: method '%s': its command `%s` has no declaration\n",
                             iname.c_str(), m.name.c_str(), spath.c_str());
                return 1;
            }
            const AnyVal schema = type_doc_schema(doc, it->second, m.command_code, [&](lir_view::SchemaFieldView f) {
                for (auto& [n, t] : m.command_fields) if (n == f.name()) return t;
                return TypeRef(nullptr);
            });
            auto channels = [&](const std::vector<std::pair<std::string, TypeRef>>& cs) {
                std::vector<AnyVal> xs;
                for (auto& [n, t] : cs) xs.push_back(tiny(doc, {{0, str_of(doc, n)}, {1, str_of(doc, name_of(t))}}));
                return array(doc, xs);
            };
            const AnyVal ins = channels(m.inputs), outs = channels(m.outputs);
            methods.push_back(tiny(doc, {{0, str_of(doc, m.name)}, {1, str_of(doc, name_of(m.command))}, {2, schema},
                                         {3, ins}, {4, outs}, {5, str_of(doc, name_of(m.ret))}}));
        }
        const AnyVal ms = array(doc, methods);
        ifaces.push_back(tiny(doc, {{0, str_of(doc, iname)}, {1, ms}}));
    }
    const AnyVal is = array(doc, ifaces);
    std::vector<AnyVal> schemas;
    for (const auto& sc : prog.idl_schemas) {
        const std::string spath = std::string(TypeRef(sc.type).pkg_name()) + "::" + std::string(TypeRef(sc.type).struct_name());
        auto it = decls.find(spath);
        if (it == decls.end()) {
            std::fprintf(stderr, "logosc: ICE: --emit-idl: schema `%s` has no declaration\n", spath.c_str());
            return 1;
        }
        const AnyVal sd = type_doc_schema(doc, it->second, sc.code, [&](lir_view::SchemaFieldView f) {
            for (auto& [n, t] : sc.fields) if (n == f.name()) return t;
            return TypeRef(nullptr);
        });
        schemas.push_back(tiny(doc, {{0, str_of(doc, name_of(sc.type))}, {1, sd}}));
    }
    const AnyVal ss = array(doc, schemas);
    const AnyVal root = tiny(doc, {{0, AnyVal::from_value<uint32_t>(1u)}, {1, is}, {2, ss}});
    WritAccess::set_root_offset(doc, root);
    auto packed = logos::writ::compactify(doc).get();
    if (target == IdlTarget::Cxx) {   // the backend reads the image, as a peer's backend would
        auto image = logos::writ::WritCtr::from_bytes(packed.blob_data(), packed.blob_size());
        if (!image) { std::fprintf(stderr, "logosc: ICE: --emit-idl --cxx: the description image does not read back\n"); return 1; }
        return emit_idl_cxx(*image, source, out_path);
    }
    if (out_path.empty()) {   // the text, for a reader and for the test's expected file
        std::fputs(logos::writ::stringify(packed, logos::writ::StringifyCfg::pretty(2)).c_str(), stdout);
        std::fputc('\n', stdout);
        return 0;
    }
    auto& ar = WritAccess::arena(packed);
    std::FILE* f = std::fopen(out_path.c_str(), "wb");
    if (!f) { std::fprintf(stderr, "logosc: --emit-idl: cannot write %s\n", out_path.c_str()); return 1; }
    const bool ok = std::fwrite(ar.head().data(), 1, ar.total_used(), f) == ar.total_used();
    return std::fclose(f) == 0 && ok ? 0 : 1;
}

}  // namespace logos::compiler
