#pragma once
// ADR 0064 I3: the description document of a program's interface exports.
#include <string>

namespace logos::compiler {
namespace lir { struct LProgram; }
// What logos-idl writes: the description itself, or a backend's output over it.
enum class IdlTarget { Description, Cxx };
// Writes the description of `prog.idl_described` (sema's closure of the
// exports): the Writ image to `out_path`, or its pretty text to stdout when
// `out_path` is empty. With IdlTarget::Cxx, the C++ backend reads the
// description's image and writes the header instead (ADR 0064 I4); `source`
// names the IDL file. Returns the process exit code.
int emit_idl_description(lir::LProgram& prog, const std::string& out_path,
                         IdlTarget target = IdlTarget::Description, const std::string& source = {});
}  // namespace logos::compiler
