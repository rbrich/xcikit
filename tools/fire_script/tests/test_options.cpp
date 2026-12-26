// test_options.cpp created on 2026-12-26 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "../Options.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using xci::script::tool::Options;


/// Parse the arguments (without program name) and validate them
static bool validate(std::vector<std::string> args, bool interactive = true)
{
    std::string prog_name = "fire";
    std::vector<char*> argv {prog_name.data()};
    for (auto& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    Options opts;
    opts.parse(argv.data());
    return opts.validate(interactive);
}


TEST_CASE("Valid option combinations", "[script][options]")
{
    const std::vector<std::vector<std::string>> cases {
        {}, {"--echo"}, {"--trace"}, {"--output-schema", "s"},
        {"-e", "1"}, {"-e", "-"}, {"-b", "--trace", "-e", "1"},
        {"-c", "-M", "-e", "1"},  // useful for dumping the module
        {"--repl-batch", "-", "--echo"}, {"-b", "--repl-batch", "-"},
        {"a.fire", "b.fire"}, {"a.firm"}, {"-c", "-m", "a.firm"},
        {"-c", "a.fire", "b.fire"}, {"-c", "a.fire", "-o", "x.firm", "--output-schema", "s"},
        {"-p", "resolve_spec", "-t", "-e", "1"},
        {"-p", "assemble", "-b", "-e", "1"}, {"-p", "assemble", "-c", "a.fire", "-o", "x.firm"},
        // warning only
        {"-c", "-p", "parse", "a.fire"}, {"-r", "a.firm"}, {"-O", "2", "a.firm"}, {"-S", "a.firm"},
    };
    for (const auto& args : cases) {
        CAPTURE(args);
        CHECK(validate(args));
    }
}


TEST_CASE("Conflicting options", "[script][options]")
{
    const std::vector<std::vector<std::string>> cases {
        // multiple input sources
        {"-e", "1", "--repl-batch", "2"}, {"-e", "1", "a.fire"}, {"--repl-batch", "1", "a.fire"},
        {"--echo", "-e", "1"}, {"--echo", "a.fire"},
        // compilation
        {"-c"}, {"-c", "--repl-batch", "1"},
        {"-o", "x.firm"}, {"-o", "x.firm", "a.fire"}, {"-c", "-o", "x.firm", "-e", "1"},
        {"-c", "-o", "x.firm", "a.fire", "b.fire"}, {"-c", "-o", "x.firm", "a.firm"},
        {"-c", "-o", "x.firm", "-p", "parse", "a.fire"},
        // tracing
        {"-b", "-c", "a.fire"}, {"--trace", "-c", "a.fire"},
        {"-b", "-p", "resolve_types", "-e", "1"}, {"--trace", "-p", "compile", "-e", "1"},
        {"--trace", "-e", "-"}, {"--trace", "--repl-batch", "-"},
        // dump format
        {"-T", "-B", "-e", "1"},
    };
    for (const auto& args : cases) {
        CAPTURE(args);
        CHECK_FALSE(validate(args));
    }
}


TEST_CASE("Non-interactive mode", "[script][options]")
{
    // without other input, REPL commands are read from stdin
    CHECK(validate({}, /*interactive=*/ false));
    CHECK(validate({"--echo"}, false));
    CHECK(validate({"-b"}, false));
    CHECK_FALSE(validate({"--trace"}, false));
    CHECK_FALSE(validate({"-c"}, false));
    // stdin is free for the tracer
    CHECK(validate({"--trace", "-e", "1"}, false));
    CHECK(validate({"--trace", "--repl-batch", "1"}, false));
    CHECK(validate({"--trace", "a.fire"}, false));
}
