#pragma once

// P42 slice 3: std modules whose .pg source is GENERATED (scripts/gen-encoding-tables.ps1 writes
// src/std_encoding_tables.cpp from .NET's own code-page behaviour). The std registry in compiler.cpp serves them
// next to the hand-written modules: one table, no new mechanism.

namespace mintplayer::polyglot {

struct GeneratedStdModule {
    const char* path;   // the module's logical name, e.g. "std.encoding.cp932"
    const char* source; // its .pg source
};

// Terminated by {nullptr, nullptr}.
extern const GeneratedStdModule kGeneratedStdModules[];

// The .NET version the tables were dumped from ("10.0"), recorded in the generated file's header too.
extern const char* const kEncodingTablesNetVersion;

} // namespace mintplayer::polyglot
