// ReplCommand.h created on 2020-01-11 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TOOL_REPL_COMMAND_H
#define XCI_SCRIPT_TOOL_REPL_COMMAND_H

#include "Context.h"
#include <xci/script/Interpreter.h>
#include <xci/script/Module.h>

namespace xci::script::tool {


// Interpret REPL commands, e.q. ".quit"
class ReplCommand {
public:
    explicit ReplCommand(Context& ctx) : m_ctx(ctx) {}

    /// Create the "cmd" module and register the commands.
    /// Called on first `eval()`, does nothing if already initialized.
    void init();

    void eval(std::string_view input);

    using Callback = std::function<void()>;
    void set_quit_cb(Callback cb) { m_quit_cb = std::move(cb); }

private:
    template<class F>
    void add_cmd(std::string_view name, std::string_view alias, F&& fun) {
        auto p = m_module->add_native_function(name, std::forward<F>(fun));
        m_module->symtab().add(Symbol{intern(alias), Symbol::Function, p->index()});
    }
    template<class F>
    void add_cmd(std::string_view name, std::string_view alias, F&& fun, void* arg) {
        auto p = m_module->add_native_function(name, std::forward<F>(fun), arg);
        m_module->symtab().add(Symbol{intern(alias), Symbol::Function, p->index()});
    }

    void cmd_quit();

    std::shared_ptr<Module> import_builtin();
    std::shared_ptr<Module> import_std();

    /// Lookup input module by index. Throws ValueOutOfRange.
    /// \param mod_idx  Index into `Context::input_modules`
    Module& module_by_idx(Index mod_idx) const;
    /// Lookup module by name, including modules imported by the input modules. Throws ModuleNotFound.
    /// \param mod_name Module name, or "." for the module with REPL commands
    Module& module_by_name(std::string_view mod_name) const;

    void dump_module(Index mod_idx) const;
    void cmd_dump_module() const;
    void cmd_dump_module(int64_t mod_idx) const;
    void cmd_dump_module(std::string_view mod_name) const;

    void dump_function(const Module& mod, Index fun_idx) const;
    void cmd_dump_function() const;
    void cmd_dump_function(std::string_view fun_name) const;
    void cmd_dump_function(std::string_view fun_name, std::string_view mod_name) const;
    void cmd_dump_function(int64_t fun_idx) const;
    void cmd_dump_function(int64_t fun_idx, int64_t mod_idx) const;

    void cmd_describe(std::string_view name);

    Context& m_ctx;
    std::shared_ptr<Module> m_module;  // "cmd" module
    Callback m_quit_cb;
};


}  // namespace xci::script::tool

#endif // include guard
