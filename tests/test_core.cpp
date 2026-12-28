// test_core.cpp created on 2018-03-30 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2018-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <catch2/catch_test_macros.hpp>

#include <xci/core/bit.h>
#include <xci/core/container/FlatSet.h>
#include <xci/core/file.h>
#include <xci/core/string.h>
#include <xci/core/memory.h>
#include <xci/core/sys.h>
#include <xci/core/TermCtl.h>

#ifndef _WIN32
#include <xci/core/FileTree.h>
#endif

#include <memory>
#include <string>

using namespace xci::core;
using namespace std::string_literals;


template<typename T>
static constexpr bool check_endian_conversion(T value, T reversed)
{
    constexpr bool little = std::endian::native == std::endian::little;
    return host_to_be(value) == (little ? reversed : value) &&
           host_to_le(value) == (little ? value : reversed) &&
           be_to_host(host_to_be(value)) == value &&
           le_to_host(host_to_le(value)) == value;
}

static_assert(check_endian_conversion<uint16_t>(0x1234, 0x3412));
static_assert(check_endian_conversion<uint32_t>(0x12345678, 0x78563412));
static_assert(check_endian_conversion<uint64_t>(0x0123456789abcdef, 0xefcdab8967452301));


TEST_CASE( "FlatSet", "[container]" )
{
    FlatSet<std::string> values;
    CHECK_FALSE(values.contains("bb"));

    values.emplace(2, 'b');
    values.emplace("aa");
    values.emplace("dd");
    values.emplace("cc");

    CHECK(values.contains("aa"));
    CHECK(values.contains("bb"));
    CHECK(values.contains("cc"));
    CHECK(values.contains("dd"));
    CHECK(values.size() == 4);
    CHECK_FALSE(values.contains("bc"));

    FlatSet<std::shared_ptr<int>> pointers;
    auto ptr = std::make_shared<int>(42);
    pointers.emplace(ptr);
    pointers.emplace(ptr);
    pointers.emplace(ptr);
    CHECK(pointers.size() == 1);
    CHECK(ptr.use_count() == 2);
}


TEST_CASE( "read_binary_file", "[file]" )
{
#ifndef __EMSCRIPTEN__
    auto filename = self_executable_path();
#else
    fs::path filename = "test_file";
#endif
    INFO(filename.string());
    auto content = read_binary_file(filename);
    REQUIRE(bool(content));

    CHECK(fs::file_size(filename) == content->size());
    CHECK(content.use_count() == 1);
}


TEST_CASE( "utf8_length", "[string]" )
{
    std::string s = "河北梆子";
    CHECK(s.size() == 4 * 3);
    CHECK(utf8_length(s) == 4);

    // count characters backwards
    auto pos = s.crbegin();
    int size = 0;
    while (pos != s.crend()) {
        pos = utf8_prev(pos);
        ++size;
    }
    CHECK(size == 4);
}


TEST_CASE( "to_utf32", "[string]" )
{
    CHECK(to_utf32("Červeňoučký 🦞") == U"Červeňoučký 🦞");

    // Invalid UTF-8 to UTF-32 and back (PEP 383)
    char whole_8bit[256];
    for (int c = 0; c != 256; ++c)
        whole_8bit[c] = char(c);
    CHECK(to_utf8(to_utf32(whole_8bit)) == whole_8bit);
}


TEST_CASE( "to_utf8", "[string]" )
{
    CHECK(to_utf8(0x00026) == "&");  // 0x00000000 - 0x0000007F
    CHECK(to_utf8(0x000C6) == "Æ");  // 0x00000080 - 0x000007FF
    CHECK(to_utf8(0x00B6F) == "୯");  // 0x00000800 - 0x0000FFFF
    CHECK(to_utf8(0x1F99E) == "🦞");  // 0x00010000 - 0x001FFFFF
    CHECK(to_utf8(U"ÆĳǌifѪ🦞") == "ÆĳǌifѪ🦞");
    CHECK(to_utf8(0x0000DC80) == "\x80");  // PEP 383
    CHECK(to_utf8(0x0000DCFF) == "\xFF");  // PEP 383
    CHECK(to_utf8(0xFFFFFFFF) == "�");
#ifdef _WIN32
    CHECK(to_utf8(L"ÆĳǌifѪ🦞") == "ÆĳǌifѪ🦞");
#endif
}


TEST_CASE( "utf8_codepoint", "[string]" )
{
    CHECK(utf8_codepoint("\n") == 0xa);
    CHECK(utf8_codepoint("#") == '#');
    CHECK(utf8_codepoint("ž") == 0x017E);
    CHECK(utf8_codepoint("€") == 0x20AC);

    std::string s3 = "人";
    CHECK(s3.size() == 3);
    CHECK(utf8_length(s3) == 1);
    CHECK(utf8_codepoint(s3.data()) == 0x4EBA);

    std::string s4 = "🦞";
    CHECK(s4.size() == 4);
    CHECK(utf8_length(s4) == 1);
    CHECK(utf8_codepoint(s4.data()) == 0x1F99E);
}


TEST_CASE( "escape", "[string]" )
{
    CHECK(escape("abc\0"s) == "abc\\x00");
    CHECK(escape("\1\2\3\4\5\6") == "\\x01\\x02\\x03\\x04\\x05\\x06");
    CHECK(escape("\x07\x08\x09\x0a\x0b\x0c") == "\\a\\b\\t\\n\\v\\f");
    CHECK(escape("\x0d\x0e\x0f\x10\x1a\x1b") == "\\r\\x0e\\x0f\\x10\\x1a\\x1b");
    CHECK(escape("\x80\xff") == "\\x80\\xff");
    // UTF-8
    CHECK(escape("černěný") == "\\xc4\\x8dern\\xc4\\x9bn\\xc3\\xbd");
    CHECK(escape_utf8("černěný") == "černěný");
}


TEST_CASE( "unescape", "[string]" )
{
    CHECK(unescape("abc\\n") == "abc\n"s);
    CHECK(unescape("\\0\\1\\2\\3\\4\\5\\6") == "\0\1\2\3\4\5\6"s);
    CHECK(unescape("\\a\\b\\t\\n\\v\\f") == "\a\b\t\n\v\f");
    CHECK(unescape("\\r\\x0e\\x0f\\x10\\x1a\\x1b") == "\r\x0e\x0f\x10\x1a\x1b");
    CHECK(unescape("\\x80\\xff") == "\x80\xff");
    CHECK(unescape_uni("\\u{ABCD} \\u{FF}") == "\xEA\xAF\x8D \xC3\xBF");  // Unicode char -> UTF-8
    // ill-formatted:
    CHECK(unescape("trailing backslash \\") == "trailing backslash ");
    CHECK(unescape("bad esc \\J\\X\\\\") == "bad esc JX\\");
}


TEST_CASE( "to_lower", "[string]" )
{
    CHECK(to_lower("HELLO!") == "hello!");
}


TEST_CASE( "utf8_partial_end", "[string]" )
{
    CHECK(utf8_partial_end("") == 0);
    CHECK(utf8_partial_end("hello") == 0);

    std::string s = "fň";
    REQUIRE(s.size() == 3);  // 1 + 2
    CHECK(utf8_partial_end(s) == 0);
    CHECK(utf8_partial_end(s.substr(0, 2)) == 1);
    CHECK(utf8_partial_end(s.substr(0, 1)) == 0);

    s = "€";
    REQUIRE(s.size() == 3);
    CHECK(utf8_partial_end(s) == 0);
    CHECK(utf8_partial_end(s.substr(0, 2)) == 2);
    CHECK(utf8_partial_end(s.substr(0, 1)) == 1);

    s = "😈";  // F0 9F 98 88
    REQUIRE(s.size() == 4);
    CHECK(utf8_partial_end(s) == 0);
    CHECK(utf8_partial_end(s.substr(0, 3)) == 3);
    CHECK(utf8_partial_end(s.substr(0, 2)) == 2);
    CHECK(utf8_partial_end(s.substr(0, 1)) == 1);
}


TEST_CASE( "split", "[string]" )
{
    using l = std::vector<std::string_view>;
    CHECK(split("one\ntwo\nthree", '\n') == l{"one", "two", "three"});
    CHECK(split("\none\ntwo\n\nthree\n", '\n') == l{"", "one", "two", "", "three", ""});
    CHECK(split("one, two, three", ',', 1) == l{"one", " two, three"});
    CHECK(split("one::two::three", "::") == l{"one", "two", "three"});
}


TEST_CASE( "split_ws", "[string]" )
{
    using l = std::vector<std::string_view>;
    CHECK(split_ws("one\ntwo\nthree") == l{"one", "two", "three"});
    CHECK(split_ws("\none\ntwo\n\nthree\n") == l{"one", "two", "three"});
    CHECK(split_ws("one  two\r\nthree\r\n") == l{"one", "two", "three"});
    CHECK(split_ws("one two three\n", 1) == l{"one", "two three\n"});
}


TEST_CASE( "rsplit", "[string]" )
{
    using l = std::vector<std::string_view>;
    CHECK(rsplit("one\ntwo\nthree", '\n') == l{"one", "two", "three"});
    CHECK(rsplit("\none\ntwo\n\nthree\n", '\n') == l{"", "one", "two", "", "three", ""});
    CHECK(rsplit("one, two, three", ',', 1) == l{"one, two", " three"});
    CHECK(rsplit("one::two::three", "::") == l{"one", "two", "three"});
}


TEST_CASE( "remove_prefix", "[string]" )
{
    std::string s;
    s = "/ab/cdef/";
    CHECK(remove_prefix(s, "/ab"));
    CHECK(s == "/cdef/");

    s = "/ab/cdef/";
    CHECK(remove_prefix(s, s));
    CHECK(s.empty());

    s = "/ab/cdef/";
    CHECK(!remove_prefix(s, "cdef/"));
}


TEST_CASE( "remove_suffix", "[string]" )
{
    std::string s;
    s = "/ab/cdef/";
    CHECK(remove_suffix(s, "cdef/"));
    CHECK(s == "/ab/");

    s = "/ab/cdef/";
    CHECK(remove_suffix(s, s));
    CHECK(s.empty());

    s = "/ab/cdef/";
    CHECK(!remove_suffix(s, "/ab"));
}


TEST_CASE( "lstrip", "[string]" )
{
    std::string s;
    s = "/ab/cdef/"; lstrip(s, '/');
    CHECK(s == "ab/cdef/");
    s = "/ab/cdef/"; lstrip(s, ' ');
    CHECK(s == "/ab/cdef/");
    s = "/ab/cdef/"; lstrip(s, "/ba");
    CHECK(s == "cdef/");
}


TEST_CASE( "rstrip", "[string]" )
{
    std::string s;
    s = "/ab/cdef/"; rstrip(s, '/');
    CHECK(s == "/ab/cdef");
    s = "/ab/cdef/"; rstrip(s, ' ');
    CHECK(s == "/ab/cdef/");
    s = "/ab/cdef/"; rstrip(s, "/fedc");
    CHECK(s == "/ab");
}


TEST_CASE( "align_to", "[memory]" )
{
    CHECK(align_to(0, 4) == 0);
    CHECK(align_to(1, 4) == 4);
    CHECK(align_to(3, 4) == 4);
    CHECK(align_to(4, 4) == 4);
    CHECK(align_to(5, 4) == 8);
    CHECK(align_to(1000, 16) == 1008);
}


#ifndef _WIN32
TEST_CASE( "PathNode", "[FileTree]" )
{
    using PathNode = FileTree::PathNode;
    SECTION("dir_path") {
        CHECK(PathNode::make("")->dir_path() == "");
        CHECK(PathNode::make(".")->dir_path() == "./");
        CHECK(PathNode::make("/")->dir_path() == "/");
        CHECK(PathNode::make("foo")->dir_path() == "foo/");
        CHECK(PathNode::make("/foo/bar")->dir_path() == "/foo/bar/");
        CHECK(PathNode::make("/foo/bar/")->dir_path() == "/foo/bar/");
    };
    SECTION("parent_dir_name") {
        CHECK(PathNode::make("")->parent_dir_path() == "");
        CHECK(PathNode::make(".")->parent_dir_path() == "");
        CHECK(PathNode::make("/")->parent_dir_path() == "/");
        CHECK(PathNode::make("foo")->parent_dir_path() == "");
        CHECK(PathNode::make("./foo")->parent_dir_path() == "./");
        CHECK(PathNode::make("foo/bar")->parent_dir_path() == "foo/");
        CHECK(PathNode::make("/foo/bar")->parent_dir_path() == "/foo/");
    };
}
#endif // _WIN32


TEST_CASE( "c32_width", "[TermCtl]" )
{
    CHECK(c32_width(utf8_codepoint(" ")) == 1);
    CHECK(c32_width(utf8_codepoint("❓")) == 2);
    CHECK(c32_width(utf8_codepoint("🐎")) == 2);
    CHECK(c32_width(utf8_codepoint("🔥")) == 2);
}


TEST_CASE( "TermCtl stream", "[TermCtl]" )
{
    TermCtl t(1, TermCtl::IsTty::Never);
    std::string output;
    t.set_write_callback([&output](std::string_view data) { output += data; });
    // the stream buffer has 1000 bytes
    for (const size_t size : {1, 999, 1000, 1001, 5000}) {
        CAPTURE(size);
        const std::string data(size, 'x');
        output.clear();
        t.stream() << "begin " << data << " end";
        CHECK(output == "begin " + data + " end");
    }
}


TEST_CASE( "TermCtl stream rows", "[TermCtl]" )
{
    TermCtl t(1, TermCtl::IsTty::Never);  // unknown width, no wrapping
    std::string output;
    t.set_write_callback([&output](std::string_view data) { output += data; });
    std::string lines;
    for (int i = 0; i != 500; ++i)
        lines += "line\n";

    SECTION( "many small writes" ) {
        auto os = t.row_counting_stream();
        CHECK(os.rows() == 0);
        for (int i = 0; i != 500; ++i)
            os << "line" << '\n';
        CHECK(os.rows() == 500);
        CHECK(output == lines);
    }

    SECTION( "single large write, unfinished line" ) {
        auto os = t.row_counting_stream();
        os << "first " << lines << "unfinished";
        CHECK(os.rows() == 501);
        CHECK(os.rows() == 501);
        os << " line\n";
        CHECK(os.rows() == 501);
        CHECK(output == "first " + lines + "unfinished line\n");
    }
}


TEST_CASE( "TermCtl decode special keys", "[TermCtl]" )
{
    using Key = TermCtl::Key;
    TermCtl t(1, TermCtl::IsTty::Never);
    auto check = [&t](std::string_view seq, Key key) {
        CAPTURE(seq.substr(1));
        // the following input is not consumed
        const auto di = t.decode_input(std::string(seq) + "A");
        CHECK(di.input_len == seq.size());
        CHECK(di.key == key);
        CHECK(!di.mod);
    };
    // xterm
    check("\x1bOP", Key::F1);
    check("\x1bOS", Key::F4);
    check("\x1b[15~", Key::F5);
    check("\x1b[24~", Key::F12);
    // Linux console
    check("\x1b[[A", Key::F1);
    check("\x1b[[B", Key::F2);
    check("\x1b[[C", Key::F3);
    check("\x1b[[D", Key::F4);
    check("\x1b[[E", Key::F5);
    check("\x1b[17~", Key::F6);
    // not mixed up with arrows
    check("\x1b[A", Key::Up);
    // Home, End
    check("\x1b[H", Key::Home);
    check("\x1b[F", Key::End);
    check("\x1b[1~", Key::Home);  // Linux console, screen, tmux
    check("\x1b[4~", Key::End);
    // unknown sequence is skipped as a whole
    check("\x1b[[F", Key::Unknown);
    check("\x1bOt", Key::Unknown);  // F5 on VT100, but only terminfo knows
    // excess parameters are ignored
    check("\x1b[" + std::string(1000, ';') + "A", Key::Up);
    check("\x1b[15;1" + std::string(1000, ';') + "7~", Key::F5);
}


TEST_CASE( "stripped_width", "[TermCtl]" )
{
    CHECK(TermCtl::stripped_width("test") == 4);
    CHECK(TermCtl::stripped_width("❓") == 2);
    TermCtl t(1, TermCtl::IsTty::Always);
    CHECK(TermCtl::stripped_width(t.format("<green>test<normal>")) == 4);
    CHECK(TermCtl::stripped_width("\x1b[32mtest\x1b(B\x1b[m") == 4);
    CHECK(TermCtl::stripped_width("\n") == 1);  // newline is 1 column (special handling in EditLine)
}


TEST_CASE( "stripped_rows", "[TermCtl]" )
{
    CHECK(TermCtl::stripped_rows("", 10) == 0);
    CHECK(TermCtl::stripped_rows("\n", 10) == 1);
    CHECK(TermCtl::stripped_rows("test", 10) == 1);
    CHECK(TermCtl::stripped_rows("test\n", 10) == 1);
    CHECK(TermCtl::stripped_rows("a\n\nb\n", 10) == 3);
    // wrapping
    CHECK(TermCtl::stripped_rows(std::string(10, 'x'), 10) == 1);
    CHECK(TermCtl::stripped_rows(std::string(11, 'x'), 10) == 2);
    CHECK(TermCtl::stripped_rows(std::string(21, 'x'), 10) == 3);
    CHECK(TermCtl::stripped_rows("\x1b[32m" + std::string(10, 'x') + "\x1b(B\x1b[m", 10) == 1);
    CHECK(TermCtl::stripped_rows("❓❓❓❓❓❓", 10) == 2);
    // unknown width
    CHECK(TermCtl::stripped_rows(std::string(100, 'x') + "\ny", 0) == 2);
}
