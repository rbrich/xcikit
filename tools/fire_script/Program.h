// Program.h created on 2021-03-20 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TOOL_PROGRAM_H
#define XCI_SCRIPT_TOOL_PROGRAM_H

#include "Context.h"
#include "Repl.h"
#include "ReplCommand.h"
#include "Options.h"
#include <xci/core/EditLine.h>

#include <istream>
#include <memory>
#include <string_view>

namespace xci::script::tool {


struct Program {
    Program(bool log_debug = false);
    ~Program();

    /// Parse and evaluate program args
    /// Returns:
    /// * -1 error
    /// *  0 done (--help, --eval, non-interactive REPL etc.)
    /// *  1 continue to interactive REPL
    int process_args(char* argv[]);

    /// Initialize line editing, print intro message
    void repl_init();

    /// REPL - main loop (blocks until user quit)
    /// Alternatively, use `repl_prompt` and `repl_step`.
    void repl_loop();

    /// Non-interactive REPL - evaluate the input line by line, until EOF or quit command.
    /// Each line is a separate REPL input, except that unclosed brackets continue
    /// on the next line. Doesn't touch the history file.
    /// Use instead of `repl_init` and `repl_loop` when the input is not a terminal.
    /// \param input    The stream to read from, e.g. `std::cin`
    /// \param echo     Print intro, prompt and echo input lines. Disable to output just the results.
    /// \returns        true if all inputs were evaluated successfully. An error doesn't stop the evaluation.
    bool repl_batch(std::istream& input, bool echo);

    /// Call this to show the initial prompt
    void repl_prompt();
    /// Feed input data as they are ready
    void repl_step(std::string_view partial_input);

    /// Evaluate a single REPL input or control command (`.cmd`). Errors are printed to the terminal.
    /// \param input    The input text. Blank input is ignored.
    /// \returns        false on error
    bool evaluate_input(std::string_view input);

    // standalone interpreter for the control commands
    ReplCommand& repl_command();

    // Line editing widget
    core::EditLine& edit_line();

    Context ctx;
    Options opts;
    Repl repl {ctx, opts.repl_opts};
    std::unique_ptr<ReplCommand> m_repl_command;  // created on first use, refers to `ctx`

#ifdef __EMSCRIPTEN__
    // Emscripten needs explicit 'syncfs' after writing to a file
    using Callback = std::function<void()>;
    void set_sync_history_cb(Callback cb) { m_sync_history_cb = std::move(cb); }
    Callback m_sync_history_cb;
#endif
};


} // namespace xci::script::tool

#endif // include guard
