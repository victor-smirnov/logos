// Logos project — https://github.com/victor-smirnov/logos
//
// ModuleResolver: resolves %import directives and builds the dependency graph.
//
// Given a root grammar, recursively parses all imported grammars and returns
// them in topological order (dependencies first). This ensures that when
// generating code, imported parsers are declared before they are referenced.
//
// Import resolution:
//   1. Path is relative to the importing grammar file's directory.
//   2. Circular imports are detected and reported as errors.
//   3. Diamond imports (A imports B and C, both import D) are fine — D is
//      included once, in topological order.
//
// The resolved module set is a flat list of (alias → grammar document) pairs
// in dependency order. The root grammar is last.

#pragma once

#include <string>
#include <vector>
#include <filesystem>
#include <optional>
#include <logos/writ/view.hpp>
#include <logos/writ/compat.hpp>

namespace logos::peg_gen {

struct ResolvedModule {
    std::string  path;           // absolute path to the .peg file
    std::string  alias;          // import alias (empty for the root module)
    logos::writ::Writ grammar;  // parsed grammar document
};

// Resolve all imports starting from root_path.
// Returns modules in topological order (root grammar last).
// Returns nullopt if any import cannot be resolved or a cycle is detected. An
// %import is looked for beside the importing grammar, then in each of
// `import_dirs` in order (--import-dir: a grammar imported by package from another
// directory, as wql.peg imports el.peg from the Writ stdlib, ADR 0062 R10).
std::optional<std::vector<ResolvedModule>>
resolve_modules(const std::string& root_path, const std::vector<std::filesystem::path>& import_dirs = {});

} // namespace logos::peg_gen
