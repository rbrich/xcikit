// Repl.cpp.c created on 2021-03-16 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Repl.h"

#include <xci/script/Error.h>
#include <xci/script/Value.h>
#include <xci/script/Builtin.h>
#include <xci/script/dump.h>
#include <xci/core/ResourceUsage.h>
#include <xci/compat/scope_exit.h>

#include <cstdio>
#include <iostream>

namespace xci::script::tool {

using xci::core::ResourceUsage;
using std::endl;


bool Repl::evaluate(NameId module_name, std::string module_source, EvalMode mode)
{
    core::TermCtl& t = m_ctx.term_out;
    auto& source_manager = m_ctx.interpreter.source_manager();
    auto& module_manager = m_ctx.interpreter.module_manager();
    auto& parser = m_ctx.interpreter.parser();
    auto& compiler = m_ctx.interpreter.compiler();

    m_ctx.interpreter.configure(m_opts.compiler_flags);

    const auto src_id = source_manager.add_source(module_name, std::move(module_source));

    try {
        ResourceUsage rusage;

        // parse
        rusage.start_if(m_opts.print_rusage, "parsed");
        ast::Module ast;
        parser.parse(src_id, ast);
        rusage.stop();

        if (m_opts.print_raw_ast) {
            t.stream() << "Raw AST:" << endl << dump_tree << ast << endl;
        }

        // create new module for the input
        auto module = prepare_module(module_name);
        const auto r = module_manager.replace_module(module_name, module);
        assert(r != no_index); (void) r;

        // compile
        rusage.start_if(m_opts.print_rusage, "compiled");
        compiler.compile(module->get_main_scope(), ast);
        rusage.stop();
        if ((m_opts.compiler_flags & Compiler::Flags::Mandatory) != Compiler::Flags::Mandatory) {
            // We're only processing the AST, without actual compilation
            mode = EvalMode::Preprocess;
        }

        // print AST with Compiler modifications
        if (m_opts.print_ast) {
            t.stream() << "Processed AST:" << endl << dump_tree << ast << endl;
        }

        const bool res = evaluate_module(*module, mode);

        if (mode == EvalMode::Compile || mode == EvalMode::Repl)
            m_ctx.input_modules.push_back(std::move(module));

        return res;
    } catch (const ScriptError& e) {
        print_error(e);
        return false;
    }
}


std::shared_ptr<Module> Repl::prepare_module(NameId module_name)
{
    auto module = std::make_shared<Module>(m_ctx.interpreter.module_manager(), module_name);
    ResourceUsage rusage;

    rusage.start_if(m_opts.print_rusage, "builtin imported");
    module->import_module("builtin");
    rusage.stop();

    if (m_opts.with_std_lib) {
        rusage.start_if(m_opts.print_rusage, "std imported");
        module->import_module("std");
        rusage.stop();
    }

    for (auto& m : m_ctx.input_modules)
        module->add_imported_module(m);

    return module;
}


bool Repl::evaluate_module(Module& module, EvalMode mode)
{
    core::TermCtl& t = m_ctx.term_out;
    auto os = t.stream();
    auto& machine = m_ctx.interpreter.machine();

    // print symbol table
    if (m_opts.print_symtab) {
        os << "Symbol table:\n" << module.symtab() << '\n';
    }

    // print scopes
    if (m_opts.print_symtab) {
        t.write("Scope trees:\n");
        t.tab_set_all({8, 30, 30, 30, 30, 30, 30}).write();
        for (unsigned i = 0; i != module.num_scopes(); ++i) {
            t.stream() << '[' << i << "]\t" << module.get_scope(i) << '\n';
        }
        t.tab_set_every(8);
    }

    // print compiled module content
    if (m_opts.print_module || m_opts.print_module_verbose ||
        m_opts.print_module_verbose_ast|| m_opts.print_module_verbose_dis)
    {
        if (m_opts.print_module_verbose)
            os << dump_module_verbose;
        if (m_opts.print_module_verbose_ast)
            os << dump_module_verbose << dump_tree;
        if (m_opts.print_module_verbose_dis)
            os << dump_module_verbose << dump_disassemble;
        os << "Module content:" << endl << module << endl;
    }

    if (mode == EvalMode::Preprocess || mode == EvalMode::Compile)
        return true;

    m_tracer.setup(m_opts.print_bytecode, m_opts.trace_bytecode);

    ResourceUsage rusage;
    try {
        auto& main_fn = module.get_main_function();
        rusage.start_if(m_opts.print_rusage, "executed");
        {
            // The script writes to buffered C stdout, but TermCtl writes directly to the FD.
            // Flush the script output when it finishes (or throws a runtime error), so it's
            // printed before the result. Do not flush on invocations, that's up to the script.
            const compat::scope_exit flush_guard{[&t] {
                std::fflush(stdout);
                t.sanitize_newline();
            }};
            machine.call(main_fn, [&](TypedValue&& invoked) {
                if (!invoked.is_void()) {
                    t.sanitize_newline();
                    t.print("<bold><yellow>{}<normal>\n", invoked);
                }
                invoked.decref();
            });
        }
        rusage.stop();

        // returned value of last statement
        auto result = machine.stack().pull_typed(main_fn.effective_return_type());
        if (mode == EvalMode::Repl) {
            // REPL mode
            const auto& module_name = module.name();
            if (!result.is_void()) {
                t.print("<bold><magenta>{}:{} = <default>{}<normal>\n",
                        module_name, result.type_info(), result);
            }
        } else {
            // single input mode
            assert(mode == EvalMode::SingleInput);
            if (!result.is_void()) {
                t.print("<bold>{}<normal>\n", result);
            }
        }
        result.decref();
        return true;
    } catch (const RuntimeError& e) {
        print_runtime_error(e);
        return false;
    } catch (const ScriptError& e) {
        print_error(e);
        return false;
    }
}


void Repl::print_error(const ScriptError& e)
{
    core::TermCtl& t = m_ctx.term_out;

    if (!e.file().empty())
        t.print("{}: ", e.file());
    t.print("<red><bold>{}: <*white><normal_intensity>{}<normal>", e.code(), e.what());
    if (!e.detail().empty())
        t.print("\n<magenta>{}<normal>", e.detail());
    t.write_nl();
}


void Repl::print_runtime_error(const RuntimeError& e)
{
    core::TermCtl& t = m_ctx.term_out;

    // The trace has the innermost frame first, print it in reverse order.
    // Deep recursion makes it huge, so leave out the frames in the middle.
    constexpr size_t outer_frames = 8;
    constexpr size_t inner_frames = 8;
    const auto& trace = e.trace();
    const auto print_frames = [&t, &trace](size_t first, size_t last) {
        for (size_t i = first; i != last; ++i)
            t.print("  #{} {}\n", i, trace[trace.size() - 1 - i].function_name);
    };

    // The line about omitted frames has to replace at least two of them
    if (trace.size() <= outer_frames + inner_frames + 1) {
        t.print("Stack trace:\n");
        print_frames(0, trace.size());
    } else {
        t.print("Stack trace ({} frames):\n", trace.size());
        print_frames(0, outer_frames);
        t.print("  ... {} frames omitted ...\n", trace.size() - outer_frames - inner_frames);
        print_frames(trace.size() - inner_frames, trace.size());
    }

    print_error(e);
}


}  // namespace xci::script::tool
