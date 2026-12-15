// Logos project — https://github.com/victor-smirnov/logos
//
// Phase-1 borrow checker: linear ownership (use-after-move detection).
//
// Runs after monomorphization (all types concrete) and before mlir_gen.
// Adds errors to LProgram::diags; callers check prog.ok() as usual.

#pragma once

#include <logos/compiler/lir.hpp>

#include <functional>

namespace logos::compiler {

// Borrow-check every function in prog with the BIR checker (ADR 0028).
// Returns the same prog (with any errors appended to prog.diags); a function
// the BIR cannot lower is an internal compiler error.
// `generic_templates_only`: P2-10 — when true, check ONLY generic fn templates
// (pre-mono). Default false = the post-mono pass over concrete fns +
// specializations.
// `defer`: a post-mono function it accepts is not checked here, because a later
// check of the same compile checks it (the metaprog round defers to the final
// check every body its JIT will not run). LOGOS_BC_DEFER_AUDIT=1 prints, at
// exit, the deferred functions no later check reached.
lir::LProgram borrow_check(lir::LProgram prog, bool generic_templates_only = false,
                           const std::function<bool(lir_view::FunctionView)>& defer = nullptr);

// The threads the bodies are checked on (ADR 0049 R4; default 1). The
// diagnostics are the same, in body order, at any count.
void set_borrow_check_workers(int workers);

} // namespace logos::compiler
