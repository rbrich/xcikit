// Program.cpp.cc created on 2021-03-20 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Program.h"
#include "Highlighter.h"
#include <xci/script/Error.h>
#include <xci/core/log.h>
#include <xci/core/string.h>
#include <xci/core/file.h>
#include <xci/core/sys.h>
#include <xci/config.h>

#include <iostream>
#include <sstream>
#include <iterator>
#include <string>

namespace xci::script::tool {

using namespace xci::core;
using std::string_view_literals::operator ""sv;

static constexpr const char* batch_intro =
        "<bold><magenta>fire script<normal> <magenta>v{}<normal> (batch mode)\n";
static constexpr const char* intro =
        "<bold><magenta>🔥 fire script<normal> <magenta>v{}<normal>\n"
        "Type <bold><yellow>.h<normal> for help, <bold><yellow>.q<normal> to quit.\n";
static constexpr const char* prompt = "<green>_{}><normal> ";


Program::Program(bool log_debug)
{
    Logger::init(log_debug ? Logger::Level::Trace : Logger::Level::Warning);
    ctx.vfs.mount(XCI_SHARE);
}

Program::~Program()
{
    // This is mainly for ASAN leak detector, frees explicitly allocated memory (via `new`)
    ValueId::clear_pool();
}


/// The line editor needs a terminal on both ends
static bool is_interactive()
{
    return TermCtl::stdin_instance().is_tty() && TermCtl::stdout_instance().is_tty();
}


int Program::process_args(char* argv[])
{
    opts.parse(argv);
    const bool interactive = is_interactive();
    if (!opts.validate(interactive))
        return -1;

    if (opts.prog_opts.verbose) {
        Logger::default_instance().set_level(Logger::Level::Trace);
    }

    if (!opts.prog_opts.schema_file.empty()) {
        // The schema describes the file format, it doesn't depend on content of the module
        Module dummy_module(ctx.interpreter.module_manager());
        if (!dummy_module.write_schema_to_file(opts.prog_opts.schema_file))
            return -1;
        if (opts.prog_opts.is_schema_only())
            return 0;  // done
    }

    if (opts.prog_opts.expr) {
        std::string source;
        if (opts.prog_opts.expr == "-"sv)
            source.assign(std::istreambuf_iterator<char>(std::cin), {});
        else
            source = opts.prog_opts.expr;
        if (!repl.evaluate("<input>", source,
                    opts.prog_opts.compile ? EvalMode::Compile : EvalMode::SingleInput))
            return -1;
        ValueId::clear_pool();
        return 0;  // done
    }

    if (opts.prog_opts.repl_batch) {
        const bool read_stdin = opts.prog_opts.repl_batch == "-"sv;
        std::istringstream sin(read_stdin ? "" : opts.prog_opts.repl_batch);
        std::istream& input = read_stdin ? std::cin : sin;
        return repl_batch(input, opts.prog_opts.echo_input) ? 0 : -1;
    }

    if (!opts.prog_opts.input_files.empty()) {
        for (const char* input_file : opts.prog_opts.input_files) {
            fs::path input_path {input_file};
            auto module_name = intern(input_path.filename().replace_extension().string());
            if (input_path.extension() == ".firm") {
                // Load binary module
                auto module = std::make_shared<Module>(ctx.interpreter.module_manager(), module_name);
                if (!module->load_from_file(input_file)) {
                    std::cerr << "error loading module file: " << input_file << std::endl;
                    return -1;
                }

                if (!repl.evaluate_module(*module,
                        opts.prog_opts.compile ? EvalMode::Compile : EvalMode::SingleInput))
                    return -1;
                continue;
            }

            auto content = read_text_file(input_file);
            if (!content) {
                std::cerr << "cannot read file: " << input_file << std::endl;
                return -1;
            }
            if (!repl.evaluate(module_name, *content,
                    opts.prog_opts.compile ? EvalMode::Compile : EvalMode::SingleInput))
                return -1;
            if (opts.prog_opts.compile && !ctx.input_modules.empty()) {
                std::string out_path = opts.prog_opts.output_file;
                if (out_path.empty()) {
                    out_path = input_file;
                    if (out_path.ends_with(".fire"))
                        out_path.back() = 'm';
                    else
                        out_path += ".firm";
                }
                if (opts.prog_opts.verbose)
                    std::clog << "Writing module: " << out_path << std::endl;
                if (!ctx.input_modules.back()->save_to_file(out_path))
                    return -1;
            }
        }
        return 0;  // done
    }

    if (!interactive)
        return repl_batch(std::cin, opts.prog_opts.echo_input) ? 0 : -1;

    return 1;  // continue to REPL
}


void Program::repl_init()
{
    TermCtl& t = ctx.term_out;
    auto history_file = xci::core::home_directory_path() / ".xci_fire_history";
    edit_line().open_history_file(history_file);
    edit_line().set_highlight_callback([&t](std::string_view data, unsigned cursor) {
        auto [hl_data, is_open] = Highlighter(t).highlight(data, cursor);
        return EditLine::HighlightResult{hl_data, is_open};
    });

    t.print(intro, XCI_VERSION);
    ctx.input_number = 0;
}


void Program::repl_loop()
{
    TermCtl& t = ctx.term_out;
    bool done = false;
    repl_command().set_quit_cb([&done]{ done = true; });
    while (!done) {
        auto [ok, line] = edit_line().input(t.format(prompt, ctx.input_number));
        if (!ok) {
            ctx.term_out.write("\n");
            break;
        }
        evaluate_input(line);
    }
    repl_command().set_quit_cb({});
}


bool Program::repl_batch(std::istream& input, bool echo)
{
    TermCtl& t = ctx.term_out;
    Highlighter highlighter(t);
    if (echo)
        t.print(batch_intro, XCI_VERSION);
    ctx.input_number = 0;
    bool done = false;
    bool success = true;
    repl_command().set_quit_cb([&done]{ done = true; });
    std::string buffer;
    std::string line;

    auto echo_input = [&](std::string_view highlighted) {
        if (!echo)
            return;
        const auto hl_prompt = t.format(prompt, ctx.input_number);
        t.write_raw(hl_prompt);
        // align continuation lines with the first one
        t.write_raw(core::indent(highlighted, TermCtl::stripped_width(hl_prompt)));
        t.write_nl();
    };

    while (!done && std::getline(input, line)) {
        if (!buffer.empty())
            buffer += '\n';
        buffer += line;
        // continue to next line on unclosed bracket etc. (same as in the line editor)
        const auto hl_res = highlighter.highlight(buffer, unsigned(buffer.size()));
        if (hl_res.is_open)
            continue;
        echo_input(hl_res.highlighted_input);
        if (!evaluate_input(buffer))
            success = false;
        buffer.clear();
    }
    // unfinished input at EOF - evaluate it anyway, to report the error
    if (!done && !buffer.empty()) {
        echo_input(highlighter.highlight(buffer, unsigned(buffer.size())).highlighted_input);
        if (!evaluate_input(buffer))
            success = false;
    }
    repl_command().set_quit_cb({});
    return success;
}


void Program::repl_prompt()
{
    edit_line().start_input(ctx.term_out.format(prompt, ctx.input_number));
}


void Program::repl_step(std::string_view partial_input)
{
    edit_line().feed_input(partial_input);
    // returns true for each newline, false when input is exhausted (need more data)
    while (edit_line().advance_input()) {
        auto [ok, line] = edit_line().finish_input();
        if (ok)
            evaluate_input(line);
        // previous input is finished, start a new one
        repl_prompt();
    }
}


bool Program::evaluate_input(std::string_view input)
{
    strip(input);
    if (input.empty())
        return true;

    edit_line().add_history(input);
#ifdef __EMSCRIPTEN__
    if (m_sync_history_cb)
        m_sync_history_cb();
#endif

    if (input[0] == '.') {
        // control commands
        try {
            repl_command().eval(input.substr(1));
        } catch (const ScriptError& e) {
            auto& tout = ctx.term_out;
            tout.print("<red>{}: <bold>{}<normal>\n", e.code(), e.what());
            if (!e.detail().empty())
                tout.print("<magenta>{}<normal>\n", e.detail());
            tout.print("<yellow>Help: .h | .help<normal>\n");
            return false;
        }
        return true;
    }

    if (!repl.evaluate(fmt::format("_{}", ctx.input_number), std::string(input), EvalMode::Repl))
        return false;
    ++ ctx.input_number;
    return true;
}


ReplCommand& Program::repl_command()
{
    if (!m_repl_command)
        m_repl_command = std::make_unique<ReplCommand>(ctx);
    return *m_repl_command;
}


core::EditLine& Program::edit_line()
{
    static core::EditLine edit_line{core::EditLine::Multiline};
    return edit_line;
}


} // namespace xci::script::tool
