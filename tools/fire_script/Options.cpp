// Options.cpp.c created on 2021-03-20 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Options.h"
#include <xci/core/ArgParser.h>
#include <xci/core/string.h>
#include <xci/core/TermCtl.h>

#include <range/v3/all.hpp>
#include <fmt/format.h>
#include <fmt/ranges.h>

#include <algorithm>
#include <filesystem>
#include <string_view>

namespace xci::script::tool {

using namespace xci::core;
using namespace xci::core::argparser;

using ranges::views::keys;
using ranges::views::filter;
using ranges::views::transform;
using ranges::accumulate;
using ranges::to;

using Flags = Compiler::Flags;

using PassItem = std::pair<const char*, Flags>;

static PassItem pass_names[] = {
        {"parse", Flags::None},
        {"fold_tuple", Flags::PPTuple},
        {"fold_dot_call", Flags::PPDotCall},
        {"fold_paren", Flags::PPParen},
        {"resolve_symbols", Flags::PPSymbols},
        {"resolve_decl", Flags::PPDecl},
        {"resolve_types", Flags::PPTypes},
        {"resolve_spec", Flags::PPSpec},
        {"resolve_nonlocals", Flags::PPNonlocals},
        {"compile", Flags::CPCompile},
        {"assemble", Flags::CPAssemble},
        {"optimize_copy_drop", Flags::OPCopyDrop},
        {"optimize_tail_call", Flags::OPTailCall},
};


static std::string output_pass_list()
{
    return fmt::format("{}", fmt::join(pass_names | keys, ","));
}


/// \returns Flags(~0) on error
static Flags pass_name_to_flag(std::string_view name)
{
    auto filtered = pass_names | filter([name](auto&& item) {
        return std::string_view{item.first}.contains(name);
    }) | to< std::vector<PassItem> >();
    auto& t = TermCtl::stderr_instance();
    if (filtered.empty()) {
        t.print("<bold>Note:<normal> {} did not match any pass name\n", name);
        return Flags(~0);
    }
    if (filtered.size() > 1) {
        t.print("<bold>Note:<normal> {} matched multiple pass names: {}\n",
                   name, fmt::join(filtered | keys, " "));
        return Flags(~0);
    }
    return filtered[0].second;
}


static bool parse_pass_list(ReplOptions& ro, const char* list_str)
{
    auto items = split(list_str, ',');
    ro.compiler_flags = accumulate(items | transform(pass_name_to_flag), Flags(0),
               [](Flags a, Flags b) -> Flags { return a | b; });
    return ro.compiler_flags != Flags(~0);
}


void ReplOptions::apply_optimization(unsigned level)
{
    switch (level) {
        case 0u: return;
        default:
        case 1u: compiler_flags |= Compiler::Flags::OptLevel1; return;
        case 2u: compiler_flags |= Compiler::Flags::OptLevel2; return;
    }
}


void Options::parse(char* argv[])
{
    auto& ro = repl_opts;
    auto& po = prog_opts;
    bool has_pass_list = false;
    ArgParser {
            Option("-h, --help", "Show help", show_help),
            Option("-v, --verbose", "Print compilation progress and timing stats", po.verbose),
            Option("-c, --compile", "Compile a module (don't run anything)", po.compile),
            Option("-o, --output FILE", "Output file for compiled module (default is <source basename>.firm)", po.output_file),
            Option("-e, --eval EXPR", "Execute EXPR as main input (use '-' to read from stdin)", po.expr),
            Option("--repl-batch EXPR", "Read REPL commands from EXPR. Use '-' to read from stdin.", po.repl_batch),
            Option("--echo", "Print intro, prompt and echo input lines in REPL batch mode.", po.echo_input),
            Option("-O LEVEL, --optimization", "Set optimization level (default: 1, or 0 with -p)", ro.optimization),
            Option("-r, --raw-ast", "Print raw AST", ro.print_raw_ast),
            Option("-t, --ast", "Print processed AST", ro.print_ast),
            Option("-b, --bytecode", "Print bytecode as being run", ro.print_bytecode),
            Option("-s, --symtab", "Print symbol table", ro.print_symtab),
            Option("-m, --module", "Print compiled module content", ro.print_module),
            Option("-M, --module-verbose", "Print compiled module content, including function bodies", ro.print_module_verbose),
            Option("-T, --module-ast", "Print compiled module content like -M, but dump generic functions as AST", ro.print_module_verbose_ast),
            Option("-B, --module-dis", "Print compiled module content like -M, but disassemble bytecode", ro.print_module_verbose_dis),
            Option("--trace", "Trace bytecode", ro.trace_bytecode),
            Option("--rusage", "Measure time and resource utilization during compilation and execution", ro.print_rusage),
            Option("-p PASS_LIST", "Select compiler passes to be run on main module. "
                                   "PASS_LIST is comma separated list of pass names (or unique substrings of them): "
                                   + output_pass_list()
                                   , [&ro, &has_pass_list](const char* arg)
                                   { has_pass_list = true; return parse_pass_list(ro, arg); }),
            Option("-S, --no-std", "Do not import standard library", [&ro]{ ro.with_std_lib = false; }),
            Option("--output-schema FILE", "Write schema of the compiled module format to FILE (for use in dati tool). "
                                           "Exits when there is no other input.", po.schema_file),
            Option("[INPUT ...]", "Input files", [&po](const char* arg)
            { po.input_files.emplace_back(arg); return true; }),
    } (argv);
    // The pass list is exact, don't add any optimization passes unless requested
    ro.apply_optimization(ro.optimization.value_or(has_pass_list ? 0 : 1));
}


bool Options::validate(bool interactive) const
{
    const auto& ro = repl_opts;
    const auto& po = prog_opts;

    auto error = [](std::string_view msg) {
        TermCtl::stderr_instance().print("<bold><yellow>Error: <red>{}<normal>\n", msg);
        return false;
    };
    auto warning = [](std::string_view msg) {
        TermCtl::stderr_instance().print("<bold><yellow>Warning:<normal> {}\n", msg);
    };

    const bool has_files = !po.input_files.empty();
    const bool has_output = !po.output_file.empty();
    const bool has_firm = std::ranges::any_of(po.input_files, [](const char* file) {
        return std::filesystem::path(file).extension() == ".firm";
    });
    auto is_stdin = [](const char* source) { return source && std::string_view(source) == "-"; };
    const bool source_from_stdin = is_stdin(po.expr) || is_stdin(po.repl_batch) ||
            (!po.has_source() && !po.is_schema_only() && !interactive);
    // With an incomplete `-p` list, only the AST is processed
    const bool partial_passes = (ro.compiler_flags & Flags::Mandatory) != Flags::Mandatory;

    // At most one input source
    if (po.expr && po.repl_batch)
        return error("--eval and --repl-batch can't be used together");
    if (po.expr && has_files)
        return error("--eval can't be used together with input files");
    if (po.repl_batch && has_files)
        return error("--repl-batch can't be used together with input files");
    if (po.echo_input && (po.expr || has_files || po.is_schema_only()))
        return error("--echo works only in REPL batch mode");

    // Compilation and its output
    if (po.compile && po.repl_batch)
        return error("--compile can't be used together with --repl-batch");
    if (po.compile && !po.expr && !has_files)
        return error("--compile: no input files");
    if (has_output) {
        if (!po.compile)
            return error("--output requires --compile");
        if (po.expr)
            return error("--output can't be used together with --eval");
        if (po.input_files.size() > 1)
            return error("--output can't be used with multiple input files");
        if (has_firm)
            return error("--output: the input file is already compiled");
        if (partial_passes)
            return error("--output: the passes selected by -p don't produce a compiled module");
    }

    // Tracing needs the code to be run
    if (ro.print_bytecode || ro.trace_bytecode) {
        const std::string_view name = ro.trace_bytecode ? "--trace" : "--bytecode";
        if (po.compile)
            return error(fmt::format("{} can't be used together with --compile, which doesn't run anything", name));
        if (partial_passes)
            return error(fmt::format("{}: the passes selected by -p don't produce runnable code", name));
    }
    // The tracer reads its commands from stdin
    if (ro.trace_bytecode && source_from_stdin)
        return error("--trace can't be used when the input is read from stdin");

    if (ro.print_module_verbose_ast && ro.print_module_verbose_dis)
        return error("--module-ast and --module-dis can't be used together");

    // Not harmful, but the user should know
    if (po.compile && has_files && partial_passes)
        warning("the passes selected by -p don't produce a compiled module, no output file will be written");
    if (has_firm && (ro.print_raw_ast || ro.print_ast || !ro.with_std_lib || partial_passes
                     || ro.optimization.has_value()))
        warning("options -r, -t, -p, -O, -S have no effect on .firm files, which are already compiled");
    return true;
}


} // namespace xci::script::tool
