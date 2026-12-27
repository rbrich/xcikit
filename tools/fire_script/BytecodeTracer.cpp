// BytecodeTracer.cpp created on 2020-01-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "BytecodeTracer.h"
#include <xci/script/dump.h>
#include <xci/core/string.h>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

namespace xci::script::tool {

using xci::core::TermCtl;


void BytecodeTracer::setup(bool print_bytecode, bool trace_bytecode)
{
    m_prev_was_exit = false;  // previous cb called was exit
    m_input_eof = false;
    if (print_bytecode || trace_bytecode) {
        m_machine.set_call_enter_cb([this, print_bytecode](const Function& f) {
            if (m_input_eof && !print_bytecode)
                return;
            const auto frame = m_machine.stack().n_frames() - 1;
            if (m_prev_was_exit && m_code_rows > 0) {
                // tail call (exit immediately followed by enter)
                erase_rows(m_header_rows + m_code_rows);
                m_prev_was_exit = false;
            }
            print_code(frame, f);
        });
        if (trace_bytecode) {
            m_machine.set_call_exit_cb([this](const Function&) {
                if (m_input_eof)
                    return;
                auto frame = m_machine.stack().n_frames() - 1;
                if (frame == 0) {
                    m_code_rows = 0;
                } else {
                    --frame;
                    const auto& f = m_machine.stack().frame(frame).function;
                    print_code(frame, f);
                }
                m_prev_was_exit = true;
            });
        }
    }

    if (trace_bytecode) {
        m_machine.set_bytecode_trace_cb([this]
                (const Function& f, Code::const_iterator ipos) {
            if (m_input_eof)
                return;
            m_prev_was_exit = false;
            if (m_code_rows > 0)
                erase_rows(m_code_rows);
            else
                print_header(m_machine.stack().n_frames() - 1, f);
            print_instructions(f, &ipos);
            prompt();
        });
    }

    if (print_bytecode) {
        m_term.print("Bytecode trace:\n");
    }
}


void BytecodeTracer::prompt()
{
    for (;;) {
        if (m_term.is_tty()) {
            // Reserve a row for the newline echoed after the command. Otherwise, it would scroll
            // the screen when the prompt is on the last row, and the code would jump up.
            m_term.write("\n");
            m_term.move_up(1).write();
        }
        m_term.write("dbg> ");
        std::string cmd;
        const bool ok = bool(getline(std::cin, cmd));
        // The terminal echoes the newline, unless the input is redirected or at the end
        if (!ok || !TermCtl::stdin_instance().is_tty())
            m_term.write("\n");
        if (!ok) {
            // End of input (or Ctrl-D) - run the rest without stepping.
            // Reset the state, so the terminal can be read again in next run.
            std::cin.clear();
            std::clearerr(stdin);
            m_input_eof = true;
            m_code_rows = 0;
            return;
        }
        if (cmd == "n" || cmd.empty()) {
            // The code is going to be replaced, unless something was printed below it
            if (m_code_rows > 0)
                erase_rows(1);
            return;
        }
        if (cmd == "s") {
            std::ostringstream os;
            os << "Stack content:\n" << m_machine.stack() << '\n';
            m_term.write(os.str());
        } else {
            m_term.write("Help:\nn       next step\ns       show stack\nCtrl-D  run to the end\n");
        }
        m_code_rows = 0;
    }
}


void BytecodeTracer::print_header(size_t frame, const Function& f)
{
    std::ostringstream os;
    os << '[' << frame << "] " << f.name() << ' ' << f.signature() << '\n';
    m_header_rows = write_rows(os.str());
}


void BytecodeTracer::print_instructions(const Function& f, const Code::const_iterator* current)
{
    std::ostringstream os;
    for (auto it = f.bytecode().begin(); it != f.bytecode().end();) {
        // DumpBytecode advances the iterator
        if (current != nullptr && it == *current)
            os << m_term.yellow().seq() << '>' << DumpBytecode{f, it} << m_term.normal().seq() << '\n';
        else
            os << ' ' << DumpBytecode{f, it} << '\n';
    }
    m_code_rows = write_rows(os.str());
}


void BytecodeTracer::print_code(size_t frame, const Function& f)
{
    print_header(frame, f);
    print_instructions(f);
}


unsigned BytecodeTracer::write_rows(std::string_view text)
{
    const unsigned cols = m_term.size().cols;
    unsigned rows = 0;
    for (const auto line : core::split(text.substr(0, text.size() - 1), '\n')) {
        // long lines are wrapped by the terminal
        const unsigned width = TermCtl::stripped_width(line);
        rows += (cols == 0) ? 1 : std::max(1u, (width + cols - 1) / cols);
    }
    m_term.write(text);
    return rows;
}


void BytecodeTracer::erase_rows(unsigned rows)
{
    m_term.move_up(rows).write();
    m_term.clear_screen_down().write();
}


}  // namespace xci::script::tool
