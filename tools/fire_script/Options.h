// Options.h created on 2021-03-16 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TOOL_OPTIONS_H
#define XCI_SCRIPT_TOOL_OPTIONS_H

#include <xci/script/Compiler.h>
#include <string>
#include <optional>
#include <vector>

namespace xci::script::tool {

struct ReplOptions {
    bool print_rusage = false;
    bool print_raw_ast = false;
    bool print_ast = false;
    bool print_symtab = false;
    bool print_module = false;
    bool print_module_verbose = false;
    bool print_module_verbose_ast = false;
    bool print_module_verbose_dis = false;
    bool print_bytecode = false;
    bool trace_bytecode = false;
    bool with_std_lib = true;
    Compiler::Flags compiler_flags = Compiler::Flags::Mandatory;
    std::optional<unsigned> optimization;  // explicitly selected level (-O)

    /// Add optimization passes to `compiler_flags`
    /// \param level    Optimization level: 0 = none, 1 = basic, 2 = all
    void apply_optimization(unsigned level);
};

struct ProgramOptions {
    std::vector<const char*> input_files;
    std::string output_file;
    std::string schema_file;
    const char* expr = nullptr;
    const char* repl_batch = nullptr;
    bool compile = false;
    bool verbose = false;
    bool echo_input = false;

    /// Is there any explicit input, i.e. EXPR or files? Otherwise, the input comes from REPL.
    [[nodiscard]] bool has_source() const { return expr || repl_batch || !input_files.empty(); }
    /// Just write the schema and exit, don't run REPL
    [[nodiscard]] bool is_schema_only() const { return !schema_file.empty() && !has_source(); }
};

struct Options {
    ReplOptions repl_opts;
    ProgramOptions prog_opts;

    /// Parse program arguments. Exits the program on a syntax error or `--help`.
    /// \param argv     Null-terminated array of arguments, including the program name
    void parse(char* argv[]);

    /// Check that the parsed options work together, i.e. none would be silently ignored.
    /// Errors and warnings are printed to stderr.
    /// \param interactive  Both stdin and stdout are terminals. Otherwise, the REPL reads a batch from stdin.
    /// \returns        false on error (conflicting options), true if OK or just a warning
    [[nodiscard]] bool validate(bool interactive) const;
};

} // namespace xci::script::tool

#endif // include guard
