// test_parser.cpp created on 2026-12-19 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <xci/script/Parser.h>
#include <xci/script/ast/fold_tuple.h>
#include <xci/script/ast/fold_dot_call.h>
#include <xci/script/ast/fold_paren.h>
#include <xci/core/string.h>

#include <catch2/catch_test_macros.hpp>

// Keep last! (contains global `using namespace xci::script`)
#include "testing.h"

using xci::core::indent;


/// Parse and dump a script.
/// \param input Script source.
/// \param fold Apply tuple, dot-call and parenthesis folding before dumping.
static std::string parse(const std::string& input, bool fold = false)
{
    SourceManager src_man;
    auto src_id = src_man.add_source("<input>", input);
    Parser parser {src_man};
    ast::Module ast;
    parser.parse(src_id, ast);
    if (fold) {
        fold_tuple(ast.body);
        fold_dot_call(ast.body);
        fold_paren(ast.body);
    }
    return dump_to_string(ast);
}


static std::string parse_fold(const std::string& input)
{
    return parse(input, true);
}


// Format parser input/output by hand, don't use Catch2's automatic expansion.
// This is easier to read in the log and it also workarounds a bug in MSVC:
//    CHECK(parse(R"("escape sequences: \"\n\0\x12 ")", R"("escape sequences: \"\n\0\x12 ")"));
//    > error C2017: illegal escape sequence
//    > error C2146: syntax error: missing ')' before identifier 'n'
#define PARSE(input, expected, ...)                     \
    do {                                                \
        auto output = parse(input, ##__VA_ARGS__);      \
        INFO("Input:    " << indent((input), 12));      \
        INFO("Output:   " << indent((output), 12));     \
        INFO("Expected: " << indent((expected), 12));   \
        if ((output) == (expected))                     \
            SUCCEED();                                  \
        else                                            \
            FAIL();                                     \
    } while(false)


#ifndef NDEBUG
TEST_CASE( "Analyze parser grammar", "[script][parser]" )
{
   REQUIRE(Parser::analyze_grammar() == 0);
}
#endif


// Comments and statement separators

TEST_CASE( "Comments", "[script][parser]" )
{
    CHECK(parse("a  // C-style comment") == "a");
    CHECK(parse("/**/a/*C++-style\n \ncomment*/+b/*\n*/") == "(a + b)");
    CHECK_THROWS_EC(parse("/* blah"), ParseError, "unterminated comment", "<input>:1:8");
}


TEST_CASE( "Optional semicolon", "[script][parser]" )
{
    CHECK(parse("a = 1") == parse("a = 1;"));
    CHECK(parse("a = 1\nb = 2\n") == parse("a = 1; b = 2;"));
    CHECK(parse("(\n 1\n  + \n2\n)\n\na = 1  // nl still counted\nb=2\nc=3") ==
          parse("(1+2); a=1; b=2; c=3"));  // newlines are allowed inside brackets
    CHECK(parse("!a\n!b") == parse("!a; !b"));
    CHECK(parse("a =\n1") == parse("a=1"));  // linebreak is allowed after '=' in definition
    CHECK(parse("add 1 \\\n 2") == parse("add 1 2"));  // newline can be escaped
    CHECK(parse("(add 1 \\\n 2)") == parse("(add 1 2)"));
    CHECK_THROWS_EC(parse("a=1;;"), ParseError);  // empty statement is not allowed, semicolon is only used as a separator
}


// Identifiers and literals

TEST_CASE( "Identifiers and reserved literals", "[script][parser]" )
{
    CHECK(parse("identifier") == "identifier");
    // Bool and void literals are keywords
    CHECK(parse("true") == "true");
    CHECK(parse("false") == "false");
    CHECK(parse("void") == "()");
    CHECK(parse_fold("true_value, falsehood, void2") == "(true_value, falsehood, void2)");
    CHECK_THROWS_EC(parse("true = 42"), ParseError);
    CHECK_THROWS_EC(parse("fun void:Int { void }"), ParseError);
    CHECK_THROWS_EC(parse("x = (false=1)"), ParseError);
}


TEST_CASE( "Numeric and byte literals", "[script][parser]" )
{
    CHECK(parse("123") == "123");
    CHECK(parse("1.") == "1.0");
    CHECK(parse("1.23") == "1.23");
    CHECK(parse("-1e-3") == parse("-0.001"));
    // Byte (8-bit integer)
    CHECK(parse("42b") == "42b");
    CHECK(parse("0b") == "0b");
    CHECK(parse("255b") == "255b");
    CHECK(parse("b'B'") == "66b");
    CHECK(parse("b'\\0'") == "0b");
    CHECK(parse("b'\\xff'") == "255b");
    CHECK_THROWS_EC(parse("0oF"), ParseError, "expected oct digit", "<input>:1:3");
    CHECK_THROWS_EC(parse("0xZ"), ParseError, "expected hex digit", "<input>:1:3");
}


TEST_CASE( "Character and string literals", "[script][parser]" )
{
    // Bytes (aka [Byte])
    PARSE(R"(b"bytes literal")", R"(b"bytes literal")");
    CHECK(parse("'c'") == "'c'");
    PARSE(R"("string literal")", R"("string literal")");
    PARSE(R"("escape sequences: \"\n\0\x12 ")", R"("escape sequences: \"\n\x00\x12 ")");
    CHECK_THROWS_EC(parse("'abc'"), ParseError, "expected `'`", "<input>:1:3");
    CHECK_THROWS_EC(parse("'\\z'"), ParseError, "invalid escape sequence", "<input>:1:3");
    CHECK_THROWS_EC(parse("'\1'"), ParseError, "invalid char literal", "<input>:1:2");
    CHECK_THROWS_EC(parse("\"abc"), ParseError, "unclosed string literal", "<input>:1:5");
    CHECK_THROWS_EC(parse("\"ščř"), ParseError, "unclosed string literal", "<input>:1:5");  // UTF-8 chars count as one column
    CHECK_THROWS_EC(parse("b\"abc"), ParseError, "unclosed bytes literal", "<input>:1:6");
}


TEST_CASE( "Raw strings", "[script][parser]" )
{
    PARSE(R"("""Hello""")", R"("Hello")");
    PARSE("\"\"\"\nHello\n\"\"\"", R"("Hello")");
    PARSE("\"\"\"\n  Hello\n  \"\"\"", R"("Hello")");
    PARSE("\"\"\"\n  Hello\n\"\"\"", R"("  Hello")");
    PARSE("\"\"\"\n    Hello\n  \"\"\"", R"("  Hello")");
    PARSE("\"\"\"\n  \\nHello\\0\n  \"\"\"", R"("\\nHello\\0")");
    PARSE("\"\"\"Hello\n\"\"\"", R"("Hello\n")");
    PARSE("\"\"\"\n  Hello\"\"\"", R"("\n  Hello")");
    PARSE("\"\"\"\n\nHello\n\n\"\"\"", R"("\nHello\n")");
    PARSE("\"\"\"\n  \\\"\"\"Hello\\\"\"\"\n  \"\"\"", R"("\"\"\"Hello\"\"\"")");
    PARSE("\"\"\"\n  \\\"\"\"\"Hello\\\"\"\"\"\n  \"\"\"", R"("\"\"\"\"Hello\"\"\"\"")");
    PARSE("\"\"\"\n  \\\"\"\"\n  \\\\\"\"\"\n  \\\\\\\"\"\"\n  \"\"\"",
                R"("\"\"\"\n\\\"\"\"\n\\\\\"\"\"")");
    CHECK_THROWS_EC(parse("\"\"\"\\\"\"\""), ParseError);
    PARSE("\"\"\"\n\\\n\"\"\"", R"("\\")");
    // raw bytes
    PARSE(R"(b"""Hello""")", R"(b"Hello")");
    PARSE("b\"\"\"\nHello\n\"\"\"", R"(b"Hello")");
    PARSE("b\"\"\"\n  \\\"\"\"Hello\\\"\"\"\n  \"\"\"", R"(b"\"\"\"Hello\"\"\"")");
}


// Tuples and lists

TEST_CASE( "Tuples and lists", "[script][parser]" )
{
    CHECK(parse_fold("1,2,3") == "(1, 2, 3)");  // naked tuple
    PARSE(R"((1,2,"str"))", R"((1, 2, "str"))", true);  // bracketed tuple
    CHECK(parse_fold("[1,2,3]") == "[1, 2, 3]");  // list
    CHECK(parse_fold("[(1,2,3,4)]") == "[(1, 2, 3, 4)]");  // list with a tuple item
    CHECK(parse_fold("[(1,2,3,4), 5]") == "[(1, 2, 3, 4), 5]");
}


TEST_CASE( "Trailing comma", "[script][parser]" )
{
    CHECK(parse_fold("1,2,3,") == "(1, 2, 3)");
    CHECK(parse_fold("[1,2,3,]") == "[1, 2, 3]");
    CHECK(parse_fold("(1,2,3,)") == "(1, 2, 3)");
    CHECK_THROWS_EC(parse_fold("1,2,3,,"), ParseError);  // two commas not allowed
    CHECK_THROWS_EC(parse_fold("1,2,,3"), ParseError);
    CHECK_THROWS_EC(parse_fold("(1,2,3,,)"), ParseError);
    CHECK_THROWS_EC(parse_fold("[1,2,3,,]"), ParseError);
    CHECK_THROWS_EC(parse_fold("[,]"), ParseError);
    CHECK(parse_fold("([1,],[2,],[1,2,],)") == "([1], [2], [1, 2])");
    // multiline
    CHECK(parse_fold("1,\n2,\n3,\n") == "(1, 2, 3)");  // expression continues on next line after operator
    CHECK(parse_fold("1,;\n2,\n3,\n") == "1; (2, 3)");  // semicolon splits the multiline expression
    CHECK(parse_fold("(\n1,\n2,\n3,\n)") == "(1, 2, 3)");
    CHECK(parse_fold("[\n1,\n2,\n3,\n]") == "[1, 2, 3]");
    CHECK(parse_fold("[\n1\n,\n2\n,\n3\n,\n]") == "[1, 2, 3]");
}


// Operators and function calls

TEST_CASE( "Operator spacing, line breaks", "[script][parser]" )
{
    CHECK(parse("-42") != parse("- 42"));
    CHECK(parse("f+1") == parse("f + 1"));
    CHECK(parse("f+1") != parse("f +1"));
    CHECK(parse("a-1") == parse("a - 1"));
    CHECK(parse("a/* comment */-1") == parse("a -1"));
    CHECK(parse("a /* comment */-1") == parse("a -1"));
    CHECK(parse("a -1") != parse("a - 1"));
    // line breaks
    CHECK(parse("1 + \n 2") == parse("1+2"));  // linebreak is allowed after infix operator
    CHECK(parse("a\n-1") == parse("a; -1"));
    CHECK(parse("(a\n-1)") == parse("(a -1)"));
    CHECK(parse("(a\n- 1)") == parse("(a - 1)"));
    CHECK_THROWS_EC(parse("a\n-\nb"), ParseError);
    CHECK_THROWS_EC(parse("(!\nx)"), ParseError);
    CHECK_THROWS_EC(parse("a\n* b"), ParseError);
}


TEST_CASE( "Function application spacing", "[script][parser]" )
{
    CHECK(parse("f/*c*/ x") == parse("f x"));
    CHECK(parse("f/*c*/x") == parse("f x"));
    CHECK(parse("f(x)") == parse("f (x)"));
    CHECK(parse("f/*c*/[1]") == parse("f [1]"));
    CHECK_THROWS_EC(parse("f[1]"), ParseError);
    CHECK(parse("f\nx") == parse("f; x"));
    CHECK(parse("f // comment\n x") == parse("f; x"));
    CHECK(parse("(f\nx)") == parse("(f x)"));
    CHECK(parse("(f // comment\n x)") == parse("(f x)"));
    CHECK(parse("f x/*c*/y") == parse("f x y"));
    CHECK(parse("T/*c*/x") == parse("T x"));
    CHECK(parse("T.f/*c*/x") == parse("T.f x"));
}


TEST_CASE( "Dot call", "[script][parser]" )
{
    CHECK(parse("12 . sign") == "(12 . sign)");
    CHECK(parse("12 .sign") == "(12 . sign)");
    CHECK(parse("12. sign") == "(12.0 sign)");  // parses a call of "12.0" with arg "sign"
    CHECK_THROWS_EC(parse("12.sign"), ParseError);  // parses as 12. + type specifier "sign", which is not known
    CHECK(parse("(12).sign") == "((12) . sign)");  // use parentheses to disambiguate
    CHECK(parse("40\n.add 2\n50\n.sub 8") == parse("40 .add 2; 50 .sub 8;"));  // dotcall can continue after linebreak
    CHECK(parse("a\n.\nb") == parse("a.b"));
    CHECK(parse("T\n.\nf 1") == parse("T.f 1"));
}


TEST_CASE( "Operator precedence", "[script][parser]" )
{
    CHECK(parse("a+b") == "(a + b)");
    CHECK(parse("a + b*c") == "(a + (b * c))");
    CHECK(parse("a*b + c") == "((a * b) + c)");
    CHECK(parse("a + b*c + d") == "((a + (b * c)) + d)");
    CHECK(parse("a || b && c | d << e + f * g ** h") == "(a || (b && (c | (d << (e + (f * (g ** h)))))))");
    CHECK(parse("a ** b * c + d << e | f && g || h") == "(((((((a ** b) * c) + d) << e) | f) && g) || h)");
    CHECK(parse("a * b + c | d || e & f - g * h / i") == "((((a * b) + c) | d) || (e & (f - ((g * h) / i))))");
    CHECK(parse("a || b & c + d * e + f & g && h / i") == "(a || (((b & ((c + (d * e)) + f)) & g) && (h / i)))");
    // left associative:
    CHECK(parse("a + b + c + d") == "(((a + b) + c) + d)");
    // right associative:
    CHECK(parse("a ** b ** c ** d") == "(a ** (b ** (c ** d)))");
    // functions
    CHECK(parse("a fun b {} c") == "(a fun b {()} c)");
    CHECK(parse("a (fun b {}) c") == "(a (fun b {()}) c)");
    CHECK(parse_fold("1 .add 2") == "add (1, 2)");
    CHECK(parse_fold("(1,2) .add") == "add (1, 2)");
    CHECK(parse_fold("1 .add 2 3") == "add (1, 2) 3");
    CHECK(parse_fold("neg 1 .add 2") == "add (neg 1, 2)");
    CHECK(parse_fold("f 1 .combine 2 3") == "combine (f 1, 2) 3");
}


TEST_CASE( "Type argument or comparison?", "[script][parser]" )
{
    PARSE("1>2", "(1 > 2)");
    PARSE("1<2", "(1 < 2)");
    PARSE("a>=b", "(a >= b)");
    PARSE("a>>b", "(a >> b)");
    // Opening '<', type args only with a type inside (type names are capitalized)
    PARSE("a<b> 3", "((a < b) > 3)");
    PARSE("a<T> 3", "a<T> 3");
    CHECK(parse("a< T > 3") == parse("a<T> 3"));
    CHECK(parse("a<\nT\n,\n[Int]\n> 3") == parse("a<T,[Int]> 3"));
    CHECK_THROWS_EC(parse("a <T> 3"), ParseError);  // `<` must not be separated for type args
    CHECK(parse("a< (x)> 3") == parse("a<(x)> 3"));  // `(x)` is accepted as generic struct type with single keyed field `x`
    CHECK(parse("a <(x)> 3") == parse("a < (x) > 3"));
    CHECK(parse("a< (x)") == parse("a < (x)"));
    CHECK(parse("a< (x+1)") == parse("a < (x+1)"));
    // Closing '>', must consume separately, cannot form single token with following '=' or '>'
    PARSE("f<T>==b", "(f<T> == b)");
    PARSE("f<T>>b", "(f<T> > b)");
    PARSE("f<T>>=b", "(f<T> >= b)");
    PARSE("f<T>>>b", "(f<T> >> b)");
    CHECK_THROWS_EC(parse("a > = b"), ParseError);
    CHECK_THROWS_EC(parse("a > > b"), ParseError);
    CHECK_THROWS_EC(parse("a >/*c*/> b"), ParseError);
}


// Control flow

TEST_CASE( "Control expressions", "[script][parser]" )
{
    CHECK(parse("if 1>2 then 1 else 2") == "if (1 > 2) then 1\nelse 2;");
    CHECK(parse("if 1>2 then 1 "
                "if 2>2 then 2 "
                "else 3") == "if (1 > 2) then 1\n"
                             "if (2 > 2) then 2\n"
                             "else 3;");
    CHECK(parse("with stdout { 42 }") == "with stdout {42};");
}


// Types, declarations

TEST_CASE( "Parsing types", "[script][parser]" )
{
    CHECK(parse("type MyInt = Int") == "type MyInt = Int; ()");
    CHECK(parse("type MyList = [Int]") == "type MyList = [Int]; ()");
    CHECK(parse("type MyTuple = (String, Int)") == "type MyTuple = (String, Int); ()");
    CHECK(parse("type MyTuple = String, Int") == "type MyTuple = (String, Int); ()");  // The round brackets are optional, added in AST dump for clarity
    CHECK(parse("type MyListOfTuples = [String, Int]") == "type MyListOfTuples = [(String, Int)]; ()");
    CHECK(parse("type MyListOfTuples2 = [(String, Int), Int]") == "type MyListOfTuples2 = [((String, Int), Int)]; ()");
    CHECK(parse("MyAlias = Int") == "MyAlias = Int; ()");
    CHECK(parse("MyAlias2 = [Int]") == "MyAlias2 = [Int]; ()");
    CHECK(parse("type MyFunction = (String, Int) -> String -> Int") == "type MyFunction = (String, Int) -> String -> Int; ()");
    CHECK(parse("type MyFunction = Int -> String -> Float -> Bool") == "type MyFunction = Int -> String -> Float -> Bool; ()");
}


TEST_CASE( "Struct field separators", "[script][parser]" )
{
    const auto fields = parse("type Pair = (x:Int, y:Int)");
    CHECK(parse("type Pair = (x:Int, y:Int)") == fields);
    CHECK(parse("type Pair = (x\n:\nInt\n,\ny:Int)") == fields);
    CHECK(parse("type Pair = (x:Int\n=\n1\ny:Int)") == parse("type Pair = (x:Int=1, y:Int)"));
    CHECK(parse("(x\n=\n1\n,\ny\n=\n2)") == parse("(x=1,y=2)"));
    CHECK_THROWS_EC(parse("(x=1\ny=2)"), ParseError);  // only struct types allow an implicit comma
    CHECK(parse("type Pair = (x:Int, y:Int,)") == fields);
    CHECK(parse("type Pair = (x:Int\n y:Int)") == fields);
    CHECK(parse("type Pair = (x:Int // first\n y:Int)") == fields);
    CHECK(parse("type Pair = (x:Int,\n y:Int,)") == fields);
    CHECK(parse("type Pair = (\nx:Int,\n y:Int,\n)") == fields);
    CHECK(parse("type Pair = (\nx:Int\n y:Int\n)") == fields);
    CHECK(parse("type Pair = (//0\nx:Int//1\ny:Int//2\n)") == fields);
    CHECK(parse("type Pair = (//0\nx:Int,//2\ny:Int,//3\n)") == fields);
    CHECK_THROWS_EC(parse("type Pair = (x:Int y:Int)"), ParseError);
    CHECK(parse("f = fun (x:Int=val y) {y}") == parse("f = fun (x:Int=val y) {y}"));
    CHECK(parse("f = fun (x:Int=val\n y) {y}") == parse("f = fun (x:Int=val, y) {y}"));
}


TEST_CASE( "Multiline types and declarations", "[script][parser]" )
{
    CHECK(parse("x\n:\nInt\n=\n1") == parse("x:Int = 1"));
    CHECK(parse("x\n=\n1") == parse("x = 1"));
    CHECK(parse("(x\n:\nInt)") == parse("(x:Int)"));
    CHECK(parse("type F = (\nInt\n,\nString\n)\n->\n[\nInt\n]") == parse("type F = (Int,String)->[Int]"));
    CHECK(parse("fun <\nT\n,\nU\n>\nx\n:\nT\n->\nU\nwith\n(\nEq\nT\n,\nOrd/*c*/U\n) {x}") ==
          parse("fun<T,U> x:T -> U with (Eq T, Ord U) {x}"));
    CHECK(parse("class C T { f:T\n g:T\n}") == parse("class C T { f:T; g:T }"));
    CHECK(parse("class C/*c*/T (\nEq\nT\n) { f:T\n=\n1\n g:T }") ==
          parse("class C T (Eq T) { f:T=1; g:T }"));
    CHECK(parse("class C\nT {}") == parse("class C T {}"));
    CHECK(parse("instance C\n[Int] {}") == parse("instance C [Int] {}"));
    CHECK(parse("instance C/*c*/[Int] {}") == parse("instance C [Int] {}"));
    CHECK_THROWS_EC(parse("instance C[Int] {}"), ParseError);
    CHECK(parse("instance< T > C\nT (Eq/*c*/T) { f\n=\n1 }") ==
          parse("instance<T> C T (Eq T) { f=1 }"));
}


TEST_CASE( "Default expressions", "[script][parser]" )
{
    // Fold default expressions in function signatures: tuple, dot-call, parentheses
    CHECK(parse_fold("f = fun (opts:(numbers:[Int]=[1, 2], n:UInt=([1].len), k:Int=((7)))) { opts }; f")
                  == "f = fun (opts:(numbers:[Int]=[1, 2], n:UInt=len [1], k:Int=7)) {opts}; f");
    CHECK(parse_fold("type Row = (a:Int, b:Int=(3))") == "type Row = (a:Int, b:Int=3); ()");
    CHECK(parse_fold(R"(type Row = (a:Int, b:String=(("q"))))") == R"(type Row = (a:Int, b:String="q"); ())");
    CHECK(parse_fold("type Row = (n:(a:Int=(5), b:Int=6), c:Int=(3))") == "type Row = (n:(a:Int=5, b:Int=6), c:Int=3); ()");
    CHECK(parse_fold("(a=1):(a:Int, b:Int=(3))") == "a=1:(a:Int, b:Int=3)");  // FIXME: The rhs output should have "(a=1):..."
}


// Functions, blocks

TEST_CASE( "Functions and blocks", "[script][parser]" )
{
    CHECK(parse("{}") == "{()}");  // empty block -> return Void auto-added in AST
    CHECK(parse("{{}}") == "{{()}}");
    CHECK(parse("fun Int -> Int {}") == "fun Int -> Int {()}");
}


TEST_CASE( "Function signatures: Fold default expressions (breakup)", "[script][parser]" )
{
    SourceManager sources;
    Parser parser{sources};
    ast::Module module;
    parser.parse(sources.add_source("<input>",
            "f = fun (opts:(numbers:[Int]=[1, 2], n:UInt=([1].len), k:Int=((7)))) { opts }"), module);
    auto& definition = dynamic_cast<ast::Definition&>(*module.body.statements.front());
    auto& function = dynamic_cast<ast::Function&>(*definition.expression);
    auto& params = dynamic_cast<ast::StructType&>(*function.type.param.type);
    auto& fields = dynamic_cast<ast::StructType&>(*params.subtypes.front().type).subtypes;

    SECTION("tuple fold expands list items") {
        CHECK(dump_to_string(*fields.at(0).default_value) == "[(1, 2)]");
        fold_tuple(module.body);
        CHECK(dump_to_string(*fields.at(0).default_value) == "[1, 2]");
    }
    SECTION("dot-call fold rewrites the call inside parentheses") {
        CHECK(dump_to_string(*fields.at(1).default_value) == "(([1] . len))");
        fold_dot_call(module.body);
        CHECK(dump_to_string(*fields.at(1).default_value) == "(len [1])");
    }
    SECTION("parenthesis fold replaces the initializer root") {
        CHECK(dump_to_string(*fields.at(2).default_value) == "((7))");
        fold_paren(module.body);
        REQUIRE(dynamic_cast<ast::Literal*>(fields.at(2).default_value.get()));
        CHECK(dump_to_string(*fields.at(2).default_value) == "7");
    }
}


// Source positions and diagnostics

TEST_CASE( "Token source positions", "[script][parser]" )
{
    SourceManager sources;
    Parser parser{sources};
    ast::Module module;
    const std::string text = "// ř\r\n  name = -42";
    parser.parse(sources.add_source("<input>", text), module);
    const auto& def = dynamic_cast<const ast::Definition&>(*module.body.statements.at(0));
    CHECK(def.variable.identifier.source_loc.offset == text.find("name"));
    CHECK(def.expression->source_loc.offset == text.find("-42"));
    const auto pos = def.expression->source_loc.position();
    CHECK(pos.line == 2);
    CHECK(pos.column == 10);
    CHECK(pos.source_line == "  name = -42");
    CHECK_THROWS_EC(parse("x = 1\n  y = -4.2b"), ParseError, "Integer suffix on float literal", "<input>:2:11");
    CHECK_THROWS_EC(parse("name = (42 // comment\r\n  "), ParseError, "expected `)`", "<input>:2:3");
}


TEST_CASE( "Parse errors", "[script][parser]" )
{
    CHECK_THROWS_EC(parse("!$"), ParseError, "expected expression", "<input>:1:2");
    CHECK_THROWS_EC(parse("0.9.*"), ParseError, "expected expression or typename (dot call)", "<input>:1:5");
    CHECK_THROWS_EC(parse("(#)"), ParseError, "expected expression", "<input>:1:2");
    CHECK_THROWS_EC(parse("[#]"), ParseError, "expected expression", "<input>:1:2");
    CHECK_THROWS_EC(parse("$"), ParseError, "expected statement", "<input>:1:1");
    CHECK_THROWS_EC(parse("class Ord T (x) {}"), ParseError, "expected type constraint", "<input>:1:14");
    CHECK_THROWS_EC(parse("class Ord T (Eq T, x) {}"), ParseError, "expected type constraint", "<input>:1:20");
    CHECK_THROWS_EC(parse("instance Cast String Int { x }"), ParseError, "expected function definition", "<input>:1:30");
    // Both LF and CRLF are parsed as newlines
    CHECK_THROWS_EC(parse("a=1\nc='ř'$"), ParseError, "invalid syntax", "<input>:2:6", "c='ř'$\n     ^");
    CHECK_THROWS_EC(parse("a=1\r\nc='ř'$"), ParseError, "invalid syntax", "<input>:2:6", "c='ř'$\n     ^");
}
