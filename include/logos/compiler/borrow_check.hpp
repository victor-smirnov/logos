// Logos project — https://github.com/victor-smirnov/logos
//
// Phase-1 borrow checker: linear ownership (use-after-move detection).
//
// Runs after monomorphization (all types concrete) and before mlir_gen.
// Adds errors to LProgram::diags; callers check prog.ok() as usual.

#pragma once

#include <logos/compiler/lir.hpp>

namespace logos::compiler {

// Borrow-check every function in prog with the BIR checker (ADR 0028).
// Returns the same prog (with any errors appended to prog.diags); a function
// the BIR cannot lower is an internal compiler error.
// `generic_templates_only`: P2-10 — when true, check ONLY generic fn templates
// (pre-mono). Default false = the post-mono pass over concrete fns +
// specializations.
lir::LProgram borrow_check(lir::LProgram prog, bool generic_templates_only = false);

} // namespace logos::compiler
