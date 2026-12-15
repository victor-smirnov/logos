// Logos project — https://github.com/victor-smirnov/logos
//
// writ_runtime_fns.hpp — the stdlib fns mlir_gen calls on its own to lower a
// Writ literal or a Writ container cast. mono makes them reachable (ADR 0045
// D3); mlir_gen looks them up. One list for both.
#pragma once
#include <string_view>

namespace logos::compiler::writ_rt {

inline constexpr std::string_view kTmplPkg = "logos.lang.writ.tmpl";
inline constexpr std::string_view kTypedArrPkg = "logos.lang.writ.typed_arr";

inline constexpr std::string_view kTemplateCtrNew = "writ_template_ctr_new";
inline constexpr std::string_view kTemplateInstall = "writ_template_install";
inline constexpr std::string_view kAllocF64 = "writ_ctr_alloc_f64";
inline constexpr std::string_view kAllocStr = "writ_ctr_alloc_str";
inline constexpr std::string_view kAllocCstr = "writ_ctr_alloc_cstr";
inline constexpr std::string_view kBuildFromTemplate = "writ_build_from_template";

// Every `kTmplPkg` fn a Writ literal's lowering may call.
inline constexpr std::string_view kTmplFns[] = {kTemplateCtrNew, kTemplateInstall, kAllocF64,
                                                kAllocStr, kAllocCstr, kBuildFromTemplate};

}  // namespace logos::compiler::writ_rt
