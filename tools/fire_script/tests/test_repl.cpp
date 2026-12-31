// test_repl.cpp created on 2026-12-26 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "../Program.h"

#include <xci/compat/unistd.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using xci::core::TermCtl;
using xci::script::tool::Program;


struct BatchResult {
    bool success;
    std::string output;
};


/// Run the input in non-interactive REPL, capture the output
static BatchResult run_batch(const std::string& input, bool echo = false, bool with_std_lib = false)
{
    Program prog;
    prog.opts.repl_opts.with_std_lib = with_std_lib;
    BatchResult res;
    auto& term = prog.ctx.term_out;
    term.set_is_tty(TermCtl::IsTty::Never);
    term.set_write_callback([&res](std::string_view data) { res.output += data; });
    std::istringstream is(input);
    res.success = prog.repl_batch(is, echo);
    term.set_write_callback({});
    return res;
}


TEST_CASE("REPL batch mode", "[script][repl]")
{
    auto check = [](const std::string& input, std::string_view expected_output) {
        CAPTURE(input);
        const auto res = run_batch(input);
        CHECK(res.success);
        CHECK(res.output == expected_output);
    };
    // state is carried over between inputs, no prompts are printed
    check("x = 41\nx\n", "_1:Int64 = 41\n");
    // missing newline at the end
    check("x = 41\nx", "_1:Int64 = 41\n");
    // empty input, empty lines
    check("", "");
    check("\n\n1\n\n", "_0:Int64 = 1\n");
    // unclosed bracket continues on the next line
    check("(1,\n2)\n3\n", "_0:(Int64, Int64) = (1, 2)\n_1:Int64 = 3\n");
    // quit command stops the evaluation
    check("1\n.q\n2\n", "_0:Int64 = 1\n");
}


TEST_CASE("REPL control commands", "[script][repl]")
{
    // the call operator is optional
    for (const std::string cmd : {".q", ".q()", ".q ()", ".quit", ".quit()"}) {
        CAPTURE(cmd);
        const auto res = run_batch("1\n" + cmd + "\n2\n");
        CHECK(res.success);
        CHECK(res.output == "_0:Int64 = 1\n");
    }
    // overloaded commands - select the overload without parameters
    for (const std::string cmd : {".dm", ".dm()", ".dm ()", ".df", ".df()", ".dump_module", ".dump_function()"}) {
        CAPTURE(cmd);
        const auto res = run_batch("1\n" + cmd + "\n2\n");
        CAPTURE(res.output);
        CHECK(res.success);
        CHECK(res.output.starts_with("_0:Int64 = 1\nModule \"_0\""));
        CHECK(res.output.ends_with("_1:Int64 = 2\n"));
    }
    // overloaded command with an argument
    const auto res = run_batch("1\n.dm builtin\n");
    CHECK(res.success);
    CHECK(res.output.starts_with("_0:Int64 = 1\nModule \"builtin\""));
    // multiple arguments
    for (const std::string cmd : {".df _0 _0", ".df 0 0", ".df  0   0", ".df (0, 0)", R"(.df "_0" _0)",
                                  ".df /* fn */ 0 /* mod */ 0 // comment", ".df 0/**/0"}) {
        CAPTURE(cmd);
        const auto r = run_batch("1\n" + cmd + "\n");
        CAPTURE(r.output);
        CHECK(r.success);
        CHECK(r.output.starts_with("_0:Int64 = 1\nModule \"_0\""));
        CHECK(r.output.find("Function [0] _0:") != std::string::npos);
    }
    // comments
    for (const std::string cmd : {".q // comment", ".q() // comment", ".q /* comment */", ".q/**/"}) {
        CAPTURE(cmd);
        const auto r = run_batch("1\n" + cmd + "\n2\n");
        CHECK(r.success);
        CHECK(r.output == "_0:Int64 = 1\n");
    }
    // comment markers and spaces inside a string are part of the argument
    CHECK(run_batch(R"(.d "a // b")").output.find("symbol not found: a // b\n") != std::string::npos);
    // missing or unexpected argument
    CHECK_FALSE(run_batch(".d\n").success);
    CHECK_FALSE(run_batch(".q 1\n").success);
    CHECK_FALSE(run_batch(".q()()\n").success);
}


TEST_CASE("REPL batch mode: errors", "[script][repl]")
{
    auto check = [](const std::string& input, std::string_view expected_error, std::string_view expected_end) {
        CAPTURE(input);
        const auto res = run_batch(input);
        CAPTURE(res.output);
        CHECK_FALSE(res.success);
        CHECK(res.output.find(expected_error) != std::string::npos);
        CHECK(res.output.ends_with(expected_end));
    };
    // an error doesn't stop the evaluation, but it's reported in the result
    check("undefined_name\n2\n", "UndefinedName", "_0:Int64 = 2\n");
    // unknown control command
    check(".undefined_cmd\n2\n", "UndefinedName", "_0:Int64 = 2\n");
    // failed control commands
    check(".dm\n2\n", "ValueOutOfRange: module index out of range", "_0:Int64 = 2\n");
    check(".dm nosuch\n2\n", "ModuleNotFound: module not found: nosuch", "_0:Int64 = 2\n");
    check(".df\n2\n", "ValueOutOfRange: no modules available", "_0:Int64 = 2\n");
    check(".df nosuch\n2\n", "ValueOutOfRange: no modules available", "_0:Int64 = 2\n");
    check("1\n.df nosuch\n2\n", "FunctionNotFound: function not found: nosuch", "_1:Int64 = 2\n");
    check(".df nosuch builtin\n2\n", "FunctionNotFound: function not found: nosuch", "_0:Int64 = 2\n");
    check(".df f nosuch\n2\n", "ModuleNotFound: module not found: nosuch", "_0:Int64 = 2\n");
    check(R"(.df ("nosuch","builtin"))" "\n2\n", "FunctionNotFound: function not found: nosuch", "_0:Int64 = 2\n");
    check(R"(.df ("f","nosuch"))" "\n2\n", "ModuleNotFound: module not found: nosuch", "_0:Int64 = 2\n");
    check(".d nosuch\n2\n", "UndefinedName: symbol not found: nosuch", "_0:Int64 = 2\n");
    // unfinished input at EOF
    check("1\n(1,\n", "ParseError", "");
    // quit after an error
    check("undefined_name\n.q\n2\n", "UndefinedName", "^\n");
    // runtime error (the division operator needs std)
    const auto res = run_batch("1 / 0\n2\n", /*echo=*/ false, /*with_std_lib=*/ true);
    CAPTURE(res.output);
    CHECK_FALSE(res.success);
    CHECK(res.output.find("Division by zero") != std::string::npos);
    CHECK(res.output.ends_with("_0:Int64 = 2\n"));
}


TEST_CASE("REPL batch mode: stack trace", "[script][repl]")
{
    // `f N` fails with N+3 frames: the module (`_0`), N+1 times `f`, and `div`
    auto run_recursive = [](int n) {
        const auto res = run_batch("f = fun x:Int -> Int { if x == 0 then 1 / x else 1 + f (x - 1) }; f " + std::to_string(n) + "\n",
                                   /*echo=*/ false, /*with_std_lib=*/ true);
        CHECK_FALSE(res.success);
        return res.output;
    };
    auto frames = [](int first, int last) {
        std::string res;
        for (int i = first; i <= last; ++i)
            res += "  #" + std::to_string(i) + " f\n";
        return res;
    };
    const std::string error = "ValueOutOfRange: Division by zero\n";
    const std::string main_frame = "  #0 _0\n";
    // short traces are complete
    CHECK(run_recursive(1) == "Stack trace:\n" + main_frame + frames(1, 2) + "  #3 div\n" + error);
    CHECK(run_recursive(14) == "Stack trace:\n" + main_frame + frames(1, 15) + "  #16 div\n" + error);
    // the middle of a longer trace is omitted
    CHECK(run_recursive(15) == "Stack trace (18 frames):\n" + main_frame + frames(1, 7)
                               + "  ... 2 frames omitted ...\n" + frames(10, 16) + "  #17 div\n" + error);
    CHECK(run_recursive(1000) == "Stack trace (1003 frames):\n" + main_frame + frames(1, 7)
                                 + "  ... 987 frames omitted ...\n" + frames(995, 1001) + "  #1002 div\n" + error);
}


TEST_CASE("REPL batch mode: echo", "[script][repl]")
{
    auto check = [](const std::string& input, bool expected_success, std::string_view expected_output) {
        CAPTURE(input);
        const auto res = run_batch(input, /*echo=*/ true);
        CHECK(res.success == expected_success);
        // skip intro, which contains version
        const auto intro_end = res.output.find('\n');
        REQUIRE(intro_end != std::string::npos);
        CHECK(res.output.substr(0, intro_end).ends_with("(batch mode)"));
        CHECK(res.output.substr(intro_end + 1) == expected_output);
    };
    check("", true, "");
    check("x = 41\nx\n", true, "_0> x = 41\n_1> x\n_1:Int64 = 41\n");
    // continuation lines are aligned with the first one
    check("(1,\n2)\n", true, "_0> (1,\n    2)\n_0:(Int64, Int64) = (1, 2)\n");
    // the indentation is not part of the evaluated input
    check("\"\"\"a\nb\"\"\"\n", true, "_0> \"\"\"a\n    b\"\"\"\n_0:String = \"a\\nb\"\n");
    // control commands
    check("1\n.q\n2\n", true, "_0> 1\n_0:Int64 = 1\n_1> .q\n");
    // unfinished input at EOF is echoed, too
    const auto res = run_batch("(1,\n2", /*echo=*/ true);
    CHECK_FALSE(res.success);
    CHECK(res.output.find("\n_0> (1,\n    2\n") != std::string::npos);
    CHECK(res.output.find("ParseError") != std::string::npos);
}


#ifndef __EMSCRIPTEN__  // no command line options in Emscripten build

/// Process program arguments, capture the output
/// \returns    (return code, output)
static std::pair<int, std::string> process_args(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    Program prog;
    prog.ctx.term_out.set_is_tty(TermCtl::IsTty::Never);
    std::string output;
    prog.ctx.term_out.set_write_callback([&output](std::string_view data) { output += data; });
    const int rc = prog.process_args(argv.data());
    prog.ctx.term_out.set_write_callback({});
    return {rc, output};
}


#ifndef _WIN32
/// Process program arguments, capture everything written to the stdout file descriptor.
/// Unlike `process_args`, this includes the output of the script itself.
/// \returns    (return code, output)
static std::pair<int, std::string> process_args_capture_fd(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (auto& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);

    FILE* file = std::tmpfile();
    REQUIRE(file != nullptr);
    std::cout.flush();
    std::fflush(stdout);
    const int orig_stdout = dup(STDOUT_FILENO);
    REQUIRE(orig_stdout != -1);
    REQUIRE(dup2(fileno(file), STDOUT_FILENO) != -1);

    int rc;
    {
        Program prog;
        prog.ctx.term_out.set_is_tty(TermCtl::IsTty::Never);
        rc = prog.process_args(argv.data());
    }

    std::fflush(stdout);
    dup2(orig_stdout, STDOUT_FILENO);
    close(orig_stdout);

    std::string output;
    REQUIRE(std::fseek(file, 0, SEEK_SET) == 0);
    char buf[1024];
    while (const size_t n = std::fread(buf, 1, sizeof(buf), file))
        output.append(buf, n);
    std::fclose(file);
    return {rc, output};
}


TEST_CASE("Order of script output and results", "[script][repl]")
{
    // The script output has no newline, so it stays in the stdio buffer
    // even if the test itself runs in a terminal (line-buffered stdout).
    auto check = [](std::vector<std::string> args, std::string_view expected_output) {
        CAPTURE(args);
        args.insert(args.begin(), "fire");
        const auto [rc, output] = process_args_capture_fd(args);
        CHECK(rc == 0);
        CHECK(output == expected_output);
    };
    // result of the same input
    check({"-e", R"(write "a|"; 2)"}, "a|2\n");
    check({"--repl-batch", R"(write "a|"; 2)"}, "a|_0:Int64 = 2\n");
    // result of the following input
    check({"--repl-batch", "write \"a|\"\n2"}, "a|_1:Int64 = 2\n");
    // intermediate results don't flush the script output
    check({"-e", R"(write "a|"; 1; write "b|"; 2)"}, "1\na|b|2\n");
    // explicit flush
    check({"-e", R"(write "a|"; flush(); 1; write "b|"; 2)"}, "a|1\nb|2\n");
    // runtime error
    const auto [rc, output] = process_args_capture_fd({"fire", "-e", R"(write "a|"; 1 / 0)"});
    CHECK(rc == -1);
    CHECK(output.starts_with("a|Stack trace:\n"));
    CHECK(output.contains("Division by zero"));
}
#endif  // _WIN32


/// Get path for a temporary file, unique for each run, so the tests can run in parallel
static std::filesystem::path temp_path(const std::string& extension)
{
    static const auto id = std::random_device{}();
    return std::filesystem::temp_directory_path() / ("xci_test_repl_" + std::to_string(id) + extension);
}


TEST_CASE("Write schema", "[script][repl]")
{
    namespace fs = std::filesystem;
    const auto path = temp_path(".schema");
    auto write_schema = [&](std::vector<std::string> args, std::string_view expected_output) {
        CAPTURE(args);
        args.insert(args.begin(), {"fire", "--output-schema", path.string()});
        const auto [rc, output] = process_args(args);
        CHECK(rc == 0);
        CHECK(output == expected_output);
        REQUIRE(fs::exists(path));
        std::ifstream f(path, std::ios::binary);
        std::string content(std::istreambuf_iterator<char>(f), {});
        f.close();
        fs::remove(path);
        return content;
    };
    // exits when there is no other input
    const auto schema = write_schema({}, "");
    CHECK(!schema.empty());
    // otherwise, the input is evaluated
    CHECK(write_schema({"-e", "1"}, "1\n") == schema);
    CHECK(write_schema({"--repl-batch", "1"}, "_0:Int64 = 1\n") == schema);
}


TEST_CASE("Trace bytecode", "[script][repl]")
{
    // The tracer reads commands from stdin. On EOF, it runs the program to the end.
    for (const std::string commands : {"", "\n", "n\ns\n", "n"}) {
        CAPTURE(commands);
        std::istringstream input(commands);
        auto* orig_buf = std::cin.rdbuf(input.rdbuf());
        const auto [rc, output] = process_args({"fire", "--trace", "-e", "f = fun x:Int { x + 1 }; f 2"});
        std::cin.rdbuf(orig_buf);
        CHECK(rc == 0);
        CHECK(output.ends_with("3\n"));
        // all output goes through the terminal, in the right order
        CHECK(output.starts_with("[0] <input> () -> Int64\n"));
        CHECK(output.contains("dbg> "));
        const auto stack_pos = output.find("Stack content:\n pos siz  value\n");
        CHECK((stack_pos != std::string::npos) == commands.contains('s'));
    }
}


TEST_CASE("Run compiled module", "[script][repl]")
{
    namespace fs = std::filesystem;
    const auto source_path = temp_path(".fire");
    const auto module_path = temp_path(".firm");

    // Compile the source to a .firm file, then run it. Returns the result of the run.
    auto run_compiled = [&](std::string_view source) {
        std::ofstream(source_path) << source;
        REQUIRE(process_args({"fire", "-c", source_path.string(), "-o", module_path.string()}).first == 0);
        const auto res = process_args({"fire", module_path.string()});
        fs::remove(source_path);
        fs::remove(module_path);
        return res;
    };

    const auto [ok_rc, ok_output] = run_compiled("1 + 2");
    CHECK(ok_rc == 0);
    CHECK(ok_output == "3\n");
    // a runtime error is reported in the return code
    const auto [err_rc, err_output] = run_compiled("1 / 0");
    CHECK(err_rc == -1);
    CHECK(err_output.find("Division by zero") != std::string::npos);
}
#endif
