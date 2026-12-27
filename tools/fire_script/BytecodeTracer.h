// BytecodeTracer.h created on 2020-01-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TOOL_BYTECODE_TRACER_H
#define XCI_SCRIPT_TOOL_BYTECODE_TRACER_H

#include <xci/script/Machine.h>
#include <xci/core/TermCtl.h>

#include <string_view>

namespace xci::script::tool {


class BytecodeTracer {
public:
    explicit BytecodeTracer(Machine& machine, core::TermCtl& term)
        : m_machine(machine), m_term(term) {}

    /// Install callbacks to the machine. Call this before each run.
    /// \param print_bytecode   Print code of each called function
    /// \param trace_bytecode   Step through the instructions, reading debugger commands from stdin.
    ///                         On end of input, the rest of the program runs without stepping.
    void setup(bool print_bytecode, bool trace_bytecode);

private:
    /// Read debugger commands and execute them, until a command that continues the program
    void prompt();

    void print_header(size_t frame, const Function& f);

    /// \param f        Function with bytecode
    /// \param current  Instruction to be highlighted (optional)
    void print_instructions(const Function& f, const Code::const_iterator* current = nullptr);

    /// Print both header and instructions
    void print_code(size_t frame, const Function& f);

    /// Write text to the terminal
    /// \param text     Non-empty text, terminated by newline
    /// \returns        Number of terminal rows occupied by the text, including wrapped lines
    unsigned write_rows(std::string_view text);

    /// Move cursor up and clear everything below
    /// \param rows     Number of terminal rows to erase
    void erase_rows(unsigned rows);

    Machine& m_machine;
    core::TermCtl& m_term;
    unsigned m_header_rows = 0;
    // rows of code that need to be erased before rendering next step (0 = don't erase)
    unsigned m_code_rows = 0;
    bool m_prev_was_exit = false;
    bool m_input_eof = false;  // no more debugger commands, run to the end
};


}  // namespace xci::script::tool

#endif // include guard
