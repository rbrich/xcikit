// main.cpp created on 2019-05-15 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Program.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/bind.h>
#else
#include <iostream>
#endif

using namespace xci::script::tool;


#ifdef __EMSCRIPTEN__

using namespace emscripten;

// Translate JS callback function to C++
static void prog_set_term_out_cb(Program& prog, val write_cb) {
    if (write_cb.isNull()) {
        prog.ctx.term_out.set_write_callback({});
        return;
    }
    prog.ctx.term_out.set_write_callback([write_cb](std::string_view sv) {
        std::string str{sv};
        write_cb(str);
    });
}

static void prog_set_term_err_cb([[maybe_unused]] Program& prog, val write_cb) {
    auto& terr = xci::core::TermCtl::stderr_instance();
    if (write_cb.isNull()) {
        terr.set_write_callback({});
        return;
    }
    terr.set_write_callback([write_cb](std::string_view sv) {
        std::string str{sv};
        write_cb(str);
    });
}

static void prog_set_quit_cb(Program& prog, val quit_cb) {
    if (quit_cb.isNull()) {
        prog.repl_command().set_quit_cb({});
        return;
    }
    prog.repl_command().set_quit_cb([quit_cb] {
        quit_cb();
    });
}

static void prog_set_sync_history_cb(Program& prog, val sync_history_cb) {
    if (sync_history_cb.isNull()) {
        prog.set_sync_history_cb({});
        return;
    }
    prog.set_sync_history_cb([sync_history_cb] {
        sync_history_cb();
    });
}

// Translate string to string_view (embind doesn't know string_view)
static void prog_repl_step(Program& prog, const std::string& input) {
    prog.repl_step(input);
}

EMSCRIPTEN_BINDINGS(fire_script) {
    class_<Program>("FireScript")
        .constructor<>()
        .constructor<bool>()
        .function("set_term_out_cb", &prog_set_term_out_cb)
        .function("set_term_err_cb", &prog_set_term_err_cb)
        .function("set_quit_cb", &prog_set_quit_cb)
        .function("set_sync_history_cb", &prog_set_sync_history_cb)
        .function("repl_init", &Program::repl_init)
        .function("repl_prompt", &Program::repl_prompt)
        .function("repl_step", &prog_repl_step)
        ;
}

#else  // !__EMSCRIPTEN__


/// The line editor needs a terminal on both ends
static bool is_interactive()
{
    using xci::core::TermCtl;
    return TermCtl::stdin_instance().is_tty() && TermCtl::stdout_instance().is_tty();
}


int main(int argc, char* argv[])
{
    Program prog;
    if (const int rc = prog.process_args(argv); rc != 1)
        return -rc;  // translated to 0 (success) or 1 (failure)
    if (!is_interactive())
        return prog.repl_batch(std::cin, prog.opts.prog_opts.echo_input) ? 0 : 1;
    prog.repl_init();
    prog.repl_loop();
    return 0;
}

#endif  // __EMSCRIPTEN__
