#pragma once
// ADR 0064 I4: the C++ backend of logos-idl, over a description document.
#include <string>

namespace logos::writ { class WritCtr; }

namespace logos::compiler {
// Writes the C++ header for the description document `desc` (D6.1, read as any
// backend reads it) to `out_path`, or to stdout when it is empty; `source` names
// the IDL file in the header's banner. Returns the process exit code.
int emit_idl_cxx(const logos::writ::WritCtr& desc, const std::string& source, const std::string& out_path);
}  // namespace logos::compiler
