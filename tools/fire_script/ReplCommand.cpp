// ReplCommand.cpp created on 2020-01-11 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "ReplCommand.h"
#include "Context.h"
#include <xci/script/Builtin.h>
#include <xci/script/dump.h>
#include <xci/core/string.h>
#include <xci/core/TermCtl.h>

#include <ranges>
#include <iostream>
#include <utility>

namespace xci::script::tool {

using std::ranges::views::reverse;
using std::ranges::views::drop;
using namespace xci::core;


void ReplCommand::cmd_quit() {
    if (m_quit_cb)
        m_quit_cb();
}


static void cmd_help() {
    TermCtl& t = xci::core::TermCtl::stdout_instance();
    t.write(".q, .quit                                  quit\n");
    t.write(".h, .help                                  show all accepted commands\n");
    t.write(".di, .dump_info                            print info about interpreter attributes on this machine\n");
    t.write(".dm, .dump_module [#|NAME]                 print contents of last compiled module (or module by index or by name)\n");
    t.write(".df, .dump_function [#|NAME] [#|MODULE]    print contents of last compiled function (or function by index/name from specified module)\n");
    t.write(".d, .describe NAME                         print information about named symbol (function, type, module)\n");
}


static void cmd_dump_info() {
    TermCtl& t = xci::core::TermCtl::stdout_instance();
    t.write("Bloat:\n");
    t.print("  sizeof(HeapSlot) = {}\n", sizeof(HeapSlot));
    t.print("  sizeof(Value) = {}\n", sizeof(Value));
    t.print("  sizeof(TypeInfo) = {}\n", sizeof(TypeInfo));
    t.print("  sizeof(Function) = {}\n", sizeof(Function));
    t.print("  sizeof(Function::BytecodeBody) = {}\n", sizeof(Function::BytecodeBody));
    t.print("  sizeof(Function::AssemblyBody) = {}\n", sizeof(Function::AssemblyBody));
    t.print("  sizeof(Function::GenericBody) = {}\n", sizeof(Function::GenericBody));
    t.print("  sizeof(Function::NativeBody) = {}\n", sizeof(Function::NativeBody));
}


static void print_module_header(const Module& mod)
{
    TermCtl& t = xci::core::TermCtl::stdout_instance();
    t.stream() << fmt::format("Module \"{}\" ({:x})", mod.name(), intptr_t(&mod.symtab())) << std::endl;
}

std::shared_ptr<Module> ReplCommand::import_builtin() {
    return m_ctx.interpreter.module_manager().import_module("builtin");
}

std::shared_ptr<Module> ReplCommand::import_std() {
    return m_ctx.interpreter.module_manager().import_module("std");
}

Module* ReplCommand::module_by_idx(Index mod_idx) const {
    if (mod_idx >= m_ctx.input_modules.size())
        throw value_out_of_range(fmt::format("module index out of range ({} modules)",
            m_ctx.input_modules.size()));
    return m_ctx.input_modules[mod_idx].get();
}


Module* ReplCommand::module_by_name(std::string_view mod_name) {
    if (mod_name == ".")
        return m_module.get();
    if (mod_name == "builtin" || mod_name == "std")
        return m_ctx.interpreter.module_manager().import_module(mod_name).get();

    const auto name_id = intern(mod_name);
    for (const auto& m : m_ctx.input_modules | reverse) {
        if (m->name() == name_id)
            return m.get();
        for (Index i = 0; i != m->num_imported_modules(); ++i) {
            auto& imp_mod = m->get_imported_module(i);
            if (imp_mod.name() == name_id)
                return &imp_mod;
        }
    }

    TermCtl& t = m_ctx.term_out;
    t.print("<bold><red>Error: module not found: {}<normal>\n",
            mod_name);
    return nullptr;
}


void ReplCommand::dump_module(Index mod_idx) const {
    const auto* mod = module_by_idx(mod_idx);
    if (!mod)
        return;
    print_module_header(*mod);
    m_ctx.term_out.stream() << *mod << std::endl;
}


void ReplCommand::cmd_dump_module() const {
    dump_module(Index(m_ctx.input_modules.size() - 1));
}


void ReplCommand::cmd_dump_module(int64_t mod_idx) const {
    if (mod_idx < 0 || mod_idx > std::numeric_limits<Index>::max())
        throw value_out_of_range("value out of module index range (Uint32)");
    dump_module(Index(mod_idx));
}


void ReplCommand::cmd_dump_module(std::string_view mod_name) {
    const auto* mod = module_by_name(mod_name);
    if (!mod)
        return;
    print_module_header(*mod);
    m_ctx.term_out.stream() << *mod << std::endl;
}


void ReplCommand::dump_function(const Module& mod, Index fun_idx) const {
    TermCtl& t = m_ctx.term_out;

    if (fun_idx >= mod.num_functions())
        throw value_out_of_range(fmt::format("function index out of range ({} functions)",
            mod.num_functions()));
    const auto& function = mod.get_function(fun_idx);

    print_module_header(mod);
    t.print("Function [{}] {}: ", fun_idx, function.name());
    t.stream() << function << std::endl;
}


void ReplCommand::cmd_dump_function() {
    TermCtl& t = m_ctx.term_out;
    if (m_ctx.input_modules.empty()) {
        t.print("<bold><red>Error: no input modules available<normal>\n");
        return;
    }
    size_t mod_idx = m_ctx.input_modules.size() - 1;
    const auto& mod = *m_ctx.input_modules[mod_idx];

    if (mod.num_functions() == 0) {
        t.print("<bold><red>Error: no functions available<normal>\n");
        return;
    }

    dump_function(mod, mod.num_functions() - 1);
}


void ReplCommand::cmd_dump_function(std::string_view fun_name) {
    TermCtl& t = m_ctx.term_out;
    if (m_ctx.input_modules.empty()) {
        t.print("<bold><red>Error: no input modules available<normal>\n");
        return;
    }
    size_t mod_idx = m_ctx.input_modules.size() - 1;
    const auto& mod = *m_ctx.input_modules[mod_idx];

    const auto fun_name_id = intern(fun_name);
    for (Index i = 0; i != mod.num_functions(); ++i) {
        if (mod.get_function(i).name() == fun_name_id) {
            dump_function(mod, i);
            return;
        }
    }
    t.print("<bold><red>Error: function not found: {}<normal>\n",
            fun_name);
}


void ReplCommand::cmd_dump_function(std::string_view fun_name, std::string_view mod_name) {
    TermCtl& t = m_ctx.term_out;

    // lookup module
    auto* mod = module_by_name(mod_name);
    if (!mod)
        return;

    // lookup function
    const auto fun_name_id = intern(fun_name);
    for (Index i = 0; i != mod->num_functions(); ++i) {
        if (mod->get_function(i).name() == fun_name_id) {
            dump_function(*mod, i);
            return;
        }
    }
    t.print("<bold><red>Error: function not found: {}<normal>\n",
            fun_name);
}


void ReplCommand::cmd_dump_function(int64_t fun_idx) const
{
    if (m_ctx.input_modules.empty())
        throw value_out_of_range("no modules available");
    if (fun_idx < 0 || fun_idx > std::numeric_limits<Index>::max())
        throw value_out_of_range("function index out of range (Uint32)");
    const size_t mod_idx = m_ctx.input_modules.size() - 1;
    dump_function(*m_ctx.input_modules[mod_idx], Index(fun_idx));
}


void ReplCommand::cmd_dump_function(int64_t fun_idx, int64_t mod_idx) const
{
    if (mod_idx < 0 || mod_idx > std::numeric_limits<Index>::max())
        throw value_out_of_range("value out of module index range (Uint32)");
    if (fun_idx < 0 || fun_idx > std::numeric_limits<Index>::max())
        throw value_out_of_range("function index out of range (Uint32)");
    const auto* mod = module_by_idx(Index(mod_idx));
    if (!mod)
        return;
    dump_function(*mod, Index(fun_idx));
}


static bool describe_in_module(Module& mod, NameId name_id, TermCtl& t) {
    auto os = t.stream();

    if (mod.name() == name_id) {
        t.print("Module {}: ", name_id);
        os << mod.get_main_function().signature() << std::endl;
        return true;
    }

    auto sym_ptr = mod.symtab().find_by_name(name_id);
    if (!sym_ptr)
        return false;
    switch (sym_ptr->type()) {
        case Symbol::Module: {
            t.print("Module {} (imported from {}): ", name_id, mod.name());
            auto& imp_mod = mod.get_imported_module(sym_ptr->index());
            os << imp_mod.get_main_function().signature() << std::endl;
            break;
        }
        case Symbol::Function: {
            const auto& function = sym_ptr.get_generic_scope().function();
            t.print("Function {}: ", name_id);
            os << function.signature() << std::endl;
            break;
        }
        case Symbol::TypeName: {
            const auto& ti = mod.get_type(sym_ptr->index());
            t.print("Named type {} = ", name_id);
            os << ti.underlying() << std::endl;
            break;
        }
        case Symbol::TypeAlias: {
            const auto& ti = mod.get_type(sym_ptr->index());
            t.print("Type alias {} = ", name_id);
            os << ti << std::endl;
            break;
        }
        default:
            t.print("Symbol {} = ", name_id);
            os << *sym_ptr << std::endl;
            break;
    }
    return true;
}

void ReplCommand::cmd_describe(std::string_view name) {
    TermCtl& t = m_ctx.term_out;
    const auto name_id = intern(name);

    for (auto& mod : m_ctx.input_modules | reverse) {
        if (describe_in_module(*mod, name_id, t))
            return;
        for (Index i = 0; i != mod->num_imported_modules(); ++i) {
            auto& imp_mod = mod->get_imported_module(i);
            if (describe_in_module(imp_mod, name_id, t))
                return;
        }
    }
    // std
    if (describe_in_module(*import_std(), name_id, t))
        return;
    // builtin
    if (describe_in_module(*import_builtin(), name_id, t))
        return;
    t.print("<bold><red>Error: symbol not found: {}<normal>\n",
            name);
}


ReplCommand::ReplCommand(Context& ctx)
        : m_ctx(ctx)
{
    m_module = m_ctx.interpreter.module_manager().make_module("cmd");
    add_cmd("quit", "q", [](void* self) { ((ReplCommand*)self)->cmd_quit(); }, this);
    add_cmd("help", "h", cmd_help);
    add_cmd("dump_info", "di", cmd_dump_info);
    add_cmd("dump_module", "dm",
            [](void* self)
            { ((ReplCommand*)self)->cmd_dump_module(); },
            this);
    add_cmd("dump_module", "dm",
            [](void* self, int64_t i)
            { ((ReplCommand*)self)->cmd_dump_module(i); },
            this);
    add_cmd("dump_module", "dm",
            [](void* self, std::string_view s)
            { ((ReplCommand*)self)->cmd_dump_module(s); },
            this);
    add_cmd("dump_function", "df",
            [](void* self)
            { ((ReplCommand*)self)->cmd_dump_function(); },
            this);
    add_cmd("dump_function", "df",
            [](void* self, std::string_view f)
            { ((ReplCommand*)self)->cmd_dump_function(f); },
            this);
    add_cmd("dump_function", "df",
            [](void* self, std::string_view f, std::string_view m)
            { ((ReplCommand*)self)->cmd_dump_function(f, m); },
            this);
    add_cmd("dump_function", "df",
            [](void* self, int64_t f)
            { ((ReplCommand*)self)->cmd_dump_function(f); },
            this);
    add_cmd("dump_function", "df",
            [](void* self, int64_t f, int64_t m)
            { ((ReplCommand*)self)->cmd_dump_function(f, m); },
            this);
    add_cmd("describe", "d",
            [](void* self, std::string_view name)
            { ((ReplCommand*)self)->cmd_describe(name); },
            this);
}


void ReplCommand::eval(std::string_view input)
{
    std::string input_str;
    input_str.reserve(input.size());

    auto input_parts = split(input, ' ');
    input_str += input_parts[0];

    // Auto-quote arguments that begin with letters
    for (const auto& part : input_parts | drop(1) ) {
        input_str += ' ';
        const auto first = part.front();
        if (isalpha(first) || first == '_') {
            input_str += '"';
            input_str += part;
            input_str += '"';
        } else {
            input_str += part;
        }
    }

    // A nullary function has to be called explicitly.
    // Add the call, unless the user already wrote it, e.g. `.q()`.
    if (input_parts.size() == 1 && !input.ends_with(')'))
        input_str += " ()";

    auto result = m_ctx.interpreter.eval(m_module, std::move(input_str));
    result.decref();
}


}  // namespace xci::script::tool
