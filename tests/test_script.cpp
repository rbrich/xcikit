// test_script.cpp created on 2019-05-27 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <xci/script/Parser.h>
#include <xci/script/Interpreter.h>
#include <xci/script/serialization.h>
#include <xci/script/Stack.h>
#include <xci/script/SymbolTable.h>
#include <xci/script/NativeDelegate.h>
#include <xci/script/CodeAssembly.h>
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/typing/overload_resolver.h>
#include <xci/vfs/Vfs.h>
#include <xci/data/BinaryReader.h>
#include <xci/data/BinaryWriter.h>
#include <xci/core/log.h>
#include <xci/core/string.h>
#include <xci/compat/scope_exit.h>
#include <xci/config.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <concepts>
#include <initializer_list>
#include <string_view>
#include <string>
#include <sstream>
#include <filesystem>
#include <vector>

// Keep last! (contains global `using namespace xci::script`)
#include "script/testing.h"

namespace fs = std::filesystem;
using namespace xci::core;
using namespace std::literals::string_literals;


struct Context {
    Vfs vfs;
    Interpreter interpreter {vfs};

    Context() {
        Logger::init(Logger::Level::Warning);
        vfs.mount(XCI_SHARE);
        interpreter.configure(Compiler::Flags::Mandatory);
    }

    void clear() {
        interpreter.module_manager().clear();
    }

    void teardown() {
        interpreter.module_manager().clear(false);
        ValueId::clear_pool();
    }
};


static Context& context()
{
    static Context context;
    return context;
}


// Global teardown
class testRunListener : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunEnded(Catch::TestRunStats const&) override {
        context().teardown();
    }
};

CATCH_REGISTER_LISTENER(testRunListener)


// Check parsing into AST, optimizing the AST, and dumping back to code
static std::string optimize(const std::string& input, bool import_std=false)
{
    SourceManager src_man;
    auto src_id = src_man.add_source("<input>", input);

    ast::Module ast;
    Parser parser {src_man};
    parser.parse(src_id, ast);

    Context& ctx = context();
    Module module {ctx.interpreter.module_manager()};
    module.import_module("builtin");
    if (import_std)
        module.import_module("std");

    Compiler compiler(Compiler::Flags::O2);
    compiler.compile(module.get_main_scope(), ast);

    return dump_to_string(ast);
}


static std::string optimize_std(const std::string& input)
{
    return optimize(input, true);
}


static std::string optimize_code(Compiler::Flags opt, const std::string& input, std::string_view fn_name = "main")
{
    const auto fn_name_id = intern(fn_name);
    const auto module_name_id = intern("main");

    SourceManager src_man;
    auto src_id = src_man.add_source(module_name_id, input);

    ast::Module ast;
    Parser parser {src_man};
    parser.parse(src_id, ast);

    Context& ctx = context();
    Module module {ctx.interpreter.module_manager(), module_name_id};
    module.import_module("builtin");
    module.import_module("std");

    Compiler compiler(opt | (Compiler::Flags::Mandatory & ~Compiler::Flags::AssembleFunctions));
    compiler.compile(module.get_main_scope(), ast);

    const Function* fn = module.get_function(module.find_function(fn_name_id));
    REQUIRE(fn);

    std::ostringstream os;
    os << '\n';  // for nicer formatting in CHECK
    const char* indent = "    ";
    for (const auto& instr : fn->asm_code())
        os << indent << DumpInstruction{*fn, instr} << '\n';
    os << indent;
    return os.str();
}


static std::string interpret(const std::string& input, bool import_std=false)
{
    Context& ctx = context();
    UNSCOPED_INFO(input);
    std::ostringstream os;
    try {
        auto result = ctx.interpreter.eval(input, import_std, [&os](TypedValue&& invoked) {
            os << invoked << ';';
            invoked.decref();
        });
        os << result;
        result.decref();
        assert(ctx.interpreter.machine().stack().empty());
        assert(ctx.interpreter.machine().stack().n_frames() == 0);
    } catch (const ScriptError& e) {
        UNSCOPED_INFO("Exception: " << e.what() << "\n" << e.detail());
        assert(ctx.interpreter.machine().stack().empty());
        assert(ctx.interpreter.machine().stack().n_frames() == 0);
        throw;
    }
    ctx.clear();
    return os.str();
}


static std::string interpret_stdout(const std::string& input, bool import_std=false)
{
    auto* tmp_file = std::tmpfile();
    REQUIRE(tmp_file != nullptr);

    auto& stack = context().interpreter.machine().stack();
    value::Stream out{Stream{Stream::CFile{tmp_file}}};
    stack.swap_stream_out(out);
    xci::compat::scope_exit restore_out{[&] {
        stack.swap_stream_out(out);
        out.decref();
    }};

    interpret(input, import_std);

    const auto size = std::ftell(tmp_file);
    REQUIRE(size >= 0);
    REQUIRE(std::fseek(tmp_file, 0, SEEK_SET) == 0);
    return stack.stream_out().read(size);
}


static std::string interpret_std(const std::string& input)
{
    return interpret(input, true);
}


TEST_CASE( "Value size on stack", "[script][machine]" )
{
    CHECK(Value().size_on_stack() == type_size_on_stack(Type::Unknown));
    CHECK(Value(false).size_on_stack() == type_size_on_stack(Type::Bool));
    CHECK(Value(0).size_on_stack() == type_size_on_stack(Type::Int32));
    CHECK(Value(int64_t{0}).size_on_stack() == type_size_on_stack(Type::Int64));
    CHECK(Value(0.0f).size_on_stack() == type_size_on_stack(Type::Float32));
    CHECK(Value(0.0).size_on_stack() == type_size_on_stack(Type::Float64));
    CHECK(Value(Value::StringTag{}).size_on_stack() == type_size_on_stack(Type::String));
    CHECK(Value(Value::ListTag{}).size_on_stack() == type_size_on_stack(Type::List));
    CHECK(Value(TypeInfo::Subtypes{}).size_on_stack() == type_size_on_stack(Type::Struct));
    CHECK(Value(Value::ClosureTag{}).size_on_stack() == type_size_on_stack(Type::Function));
    CHECK(Value(Value::ModuleTag{}).size_on_stack() == type_size_on_stack(Type::Module));
}


TEST_CASE( "Stack grow", "[script][machine]" )
{
    xci::script::Stack stack(4);
    CHECK(stack.capacity() == 4);
    CHECK(stack.size() == 0);

    stack.push(value::Int32{73});
    CHECK(stack.size() == 4);
    CHECK(stack.capacity() == 4);

    stack.push(value::Int32{42});
    CHECK(stack.size() == 8);
    CHECK(stack.capacity() == 8);

    stack.push(value::Int32{333});
    CHECK(stack.size() == 12);
    CHECK(stack.capacity() == 16);

    CHECK(stack.pull<value::Int32>().value() == 333);
    CHECK(stack.pull<value::Int32>().value() == 42);
    CHECK(stack.pull<value::Int32>().value() == 73);
    CHECK(stack.empty());
    CHECK(stack.capacity() == 16);
}


TEST_CASE( "Stack tracks types of tuple items", "[script][machine]" )
{
    xci::script::Stack stack;
    value::String str{"hello"};
    // items of different sizes, including a nested tuple
    const value::Tuple tuple{value::Int64{42}, value::Tuple{value::Bool{true}, str}, value::Int32{73}};
    const TypeInfo ti = ti_tuple(ti_int64(), ti_tuple(ti_bool(), ti_string()), ti_int32());

    // push as a whole, pull by items - the first item is on top
    stack.push(tuple);
    CHECK(stack.n_values() == 4);
    REQUIRE(stack.top_type() == Type::Int64);
    CHECK(stack.pull<value::Int64>().value() == 42);
    REQUIRE(stack.top_type() == Type::Bool);
    CHECK(stack.pull<value::Bool>().value() == true);  // NOLINT
    REQUIRE(stack.top_type() == Type::String);
    CHECK(stack.pull<value::String>().value() == "hello");
    REQUIRE(stack.top_type() == Type::Int32);
    CHECK(stack.pull<value::Int32>().value() == 73);
    CHECK(stack.empty());

    // push by items, pull as a whole
    stack.push(value::Int32{73});
    stack.push(str);
    stack.push(value::Bool{true});
    stack.push(value::Int64{42});
    {
        std::ostringstream os;
        os << stack.pull_typed(ti);
        CHECK(os.str() == R"((42, (true, "hello"), 73d))");
    }
    CHECK(stack.empty());

    // unwinding finds the heap value and releases it
    str.incref();
    stack.push(tuple);
    CHECK(str.heapslot()->refcount() == 2);
    stack.unwind_values(0);
    CHECK(stack.empty());
    CHECK(str.heapslot()->refcount() == 1);
    str.decref();
}


TEST_CASE( "Stack push/pull", "[script][machine]" )
{
    xci::script::Stack stack;

    CHECK(stack.empty());
    stack.push(value::Bool{true});
    CHECK(stack.size() == 1);
    stack.push(value::Int32{73});
    CHECK(stack.size() == 1+4);
    value::String str{"hello"};
    stack.push(str);
    CHECK(stack.size() == 1+4 + sizeof(void*));
    CHECK(stack.n_values() == 3);

    CHECK(stack.pull<value::String>().value() == "hello");
    CHECK(stack.pull<value::Int32>().value() == 73);
    CHECK(stack.pull<value::Bool>().value() == true);  // NOLINT

    CHECK(str.heapslot()->refcount() == 1);
    str.decref();
}


TEST_CASE( "SymbolTable", "[script][compiler]" )
{
    SymbolTable symtab;

    auto alpha = symtab.add({intern("alpha"), Symbol::Value});
    auto beta = symtab.add({intern("beta"), Symbol::Value});
    auto gamma = symtab.add({intern("Gamma"), Symbol::Instance});
    auto delta = symtab.add({intern("delta"), Symbol::Value});

    CHECK(alpha == symtab.find_last_of(intern("alpha"), Symbol::Value));
    CHECK(beta == symtab.find_last_of(intern("beta"), Symbol::Value));
    CHECK(gamma == symtab.find_last_of(intern("Gamma"), Symbol::Instance));
    CHECK(delta == symtab.find_last_of(intern("delta"), Symbol::Value));
    CHECK(! symtab.find_last_of(intern("zeta"), Symbol::Value));
}


TEST_CASE( "Resolve type vars", "[script][compiler]" )
{
    TypeArgs type_args;
    SymbolTable symtab(intern("Tab"));
    const auto symptr_t = symtab.add(Symbol(intern("T"), Symbol::TypeVar, 0));
    const auto symptr_u = symtab.add(Symbol(intern("U"), Symbol::TypeVar, 1));
    const auto conflicting = type_args.add(symptr_t, ti_list(ti_var(symptr_u)));
    CHECK(conflicting.empty());
    // unify_types T to [Int64], updating type_args T=[U]
    unify_types(ti_var(symptr_t), ti_list(ti_int64()), type_args,
        [](const TypeInfo& exp, const TypeInfo& got) {
            UNSCOPED_INFO("Exception: expected " << exp << ", got " << got);
            FAIL();
        });
    CHECK(dump_to_string(type_args) == "T=[U], U=Int64");
    // resolve T to [Int64] via type_args
    auto ti_t = ti_var(symptr_t);
    resolve_generic_type(ti_t, type_args);
    CHECK(dump_to_string(ti_t) == "[Int64]");
    // copy
    TypeArgs type_args_2;
    type_args_2.add_from(type_args);
    CHECK(dump_to_string(type_args_2) == "T=[U], U=Int64");

    TypeArgs aliases;
    auto mismatch = [](const TypeInfo&, const TypeInfo&) { FAIL(); };
    unify_types(ti_var(symptr_t), ti_var(symptr_u), aliases, mismatch);
    unify_types(ti_var(symptr_u), ti_var(symptr_t), aliases, mismatch);
    unify_types(ti_var(symptr_u), ti_int64(), aliases, mismatch);
    CHECK(resolve_type_arg(symptr_t, aliases) == ti_int64());
}


TEST_CASE( "Call-local type constraints", "[script][compiler]" )
{
    SymbolTable symbols;
    const auto t = ti_var(symbols.add_implicit_type_var(intern("T")));
    const auto u = ti_var(symbols.add_implicit_type_var(intern("U")));
    const auto v = ti_var(symbols.add_implicit_type_var(intern("V")));
    auto unexpected = [](const TypeInfo&, const TypeInfo&) { FAIL(); };

    TypeArgs bindings;
    REQUIRE(unify_types(t, ti_list(TypeInfo(u)), bindings, unexpected));
    REQUIRE(unify_types(v, t, bindings, unexpected));
    // U = V would give an infinite type U = [U].
    CHECK_FALSE(unify_types(u, v, bindings, [](const TypeInfo&, const TypeInfo&) {}));
    REQUIRE(unify_types(v, ti_list(ti_int64()), bindings, unexpected));
    CHECK(resolve_type_arg(t.symptr(), bindings) == ti_list(ti_int64()));
    CHECK(resolve_type_arg(u.symptr(), bindings) == ti_int64());

    // A closure may constrain either member of an enclosing equality group.
    Module module;
    Scope outer(module, no_index, nullptr);
    Scope inner(module, no_index, &outer);
    outer.type_args().add(t.symptr(), u);           // parent scope: T = U
    inner.type_args().add(u.symptr(), ti_int64());  // child scope:  U = Int64
    TypeInfo captured = t;
    resolve_generic_type(captured, inner);   // resolve T in child
    CHECK(captured == ti_int64());

    Scope recursive(module, no_index, &outer);
    recursive.type_args().add(u.symptr(), ti_list(TypeInfo(t)));
    captured = t;
    CHECK_THROWS_EC(resolve_generic_type(captured, recursive), UnexpectedArgumentType);

    // A provisional result hint that disagrees on its second element also
    // discards the binding tentatively inferred from its first element.
    auto sig = std::make_shared<Signature>();
    sig->set_parameter(t);
    sig->set_return_type(ti_tuple(TypeInfo(u), TypeInfo(t)));
    CallSignature call;
    call.set_arg({ti_int64(), {}});
    call.set_return_type(ti_tuple(ti_bool(), ti_bool()));
    const auto inferred = specialize_signature(sig, {call});
    CHECK(inferred.get(t.symptr()) == ti_int64());
    CHECK(inferred.get(u.symptr()).is_unspecified());
}


TEST_CASE( "Cast hints stay local to expected types", "[script][compiler]" )
{
    auto hint = ti_list(ti_int64());
    hint.set_hint(true);
    TypeChecker checker{TypeInfo(hint)};
    REQUIRE(checker.expected_type().is_hint());
    const auto value = checker.resolve(ti_list(ti_int64()), ast::List{});
    CHECK(value == ti_list(ti_int64()));
    CHECK_FALSE(value.is_hint());

    SymbolTable symbols;
    const auto t = ti_var(symbols.add_implicit_type_var(intern("T")));
    TypeArgs bindings;
    REQUIRE(unify_types(t, hint, bindings, [](const TypeInfo&, const TypeInfo&) { FAIL(); }));
    CHECK(bindings.get(t.symptr()) == ti_list(ti_int64()));
    CHECK_FALSE(bindings.get(t.symptr()).is_hint());
}


TEST_CASE( "Required types and cast hints", "[script][compiler]" )
{
    const ast::Literal literal{TypedValue(value::Int64(1))};
    TypeChecker required(ti_bool());
    CHECK_THROWS_EC(required.resolve(ti_int64(), literal), DefinitionTypeMismatch);

    auto target = ti_bool();
    target.set_hint(true);
    TypeChecker hinted(std::move(target));
    CHECK(hinted.resolve(ti_int64(), literal) == ti_int64());
}


TEST_CASE( "Resolve instance types", "[script][compiler]" )
{
    SymbolTable symtab(intern("Tab"));
    const auto symptr_t = symtab.add(Symbol(intern("T"), Symbol::TypeVar, 0));
    const auto symptr_l = symtab.add(Symbol(intern("$L"), Symbol::TypeVar, 1));

    Signature signature;
    signature.set_parameter(ti_var(symptr_t));
    signature.set_return_type(ti_var(symptr_t));

    CallSignature call_sig;
    call_sig.set_arg({.type_info = ti_list(ti_var(symptr_l)), .source_loc = {}});
    call_sig.set_return_type(ti_list(ti_int64()));
    const std::vector<CallSignature> call_sig_stack {call_sig};

    const auto resolved_types = resolve_instance_types(signature, call_sig_stack, ti_unknown());
    CHECK(dump_to_string(resolved_types) == "T=[$L], $L=Int64");
}


TEST_CASE( "Block and nullary function signatures", "[script][compiler]" )
{
    auto callback = std::make_shared<Signature>();
    callback->set_parameter(ti_int());
    callback->set_return_type(ti_int());

    auto signature = std::make_shared<Signature>();
    signature->set_parameter(ti_void());
    signature->set_return_type(TypeInfo{callback});
    const TypeInfo closure{signature};
    CHECK(&closure.effective_type() == &closure);
    CHECK_FALSE(signature->forwards_argument());

    // ti_implicit_void() enables forwarding of arguments, which affects effective_type()
    auto block_sig = std::make_shared<Signature>(*signature);
    block_sig->set_parameter(ti_implicit_void());
    const TypeInfo block{block_sig};
    CHECK(block.effective_type() == TypeInfo{callback});
    CHECK(block_sig->forwards_argument());

    CHECK(is_same_underlying(ti_void(), ti_implicit_void()));
    CHECK(block != closure);
    CHECK((block < closure) != (closure < block));
    CHECK_FALSE(is_compatible(block, closure));
    CHECK_FALSE(compare_types(block, closure, TypeComparison::Declaration));
    CHECK_FALSE(match_type(block, closure));
    TypeArgs bindings;
    CHECK_FALSE(unify_types(block, closure, bindings, [](const TypeInfo&, const TypeInfo&) {}));

    Module module;
    const auto index = module.add_type(block);
    CHECK(module.add_type(closure) != index);
    CHECK(module.add_type(TypeInfo{std::make_shared<Signature>(*block_sig)}) == index);
}


TEST_CASE( "Module type lookup requires exact types", "[script][module]" )
{
    Module module;
    const auto unknown = module.add_type(ti_list(ti_unknown()));
    const auto concrete = module.add_type(ti_list(ti_int()));
    CHECK(unknown != concrete);
    CHECK(module.find_type(ti_list(ti_bool())) == no_index);
    CHECK(module.find_type(ti_list(ti_unknown())) == unknown);
    CHECK(module.find_type(ti_list(ti_int())) == concrete);
}


TEST_CASE( "Each call in a chain owns its effective result", "[script][compiler]" )
{
    // f 1 true, where f returns a block that produces a callback.
    auto callback = std::make_shared<Signature>();
    callback->set_parameter(ti_bool());
    callback->set_return_type(ti_tuple(ti_int(), ti_bool()));
    auto block = std::make_shared<Signature>();
    block->set_parameter(ti_implicit_void());
    block->set_return_type(TypeInfo{callback});
    auto f = std::make_shared<Signature>();
    f->set_parameter(ti_int());
    f->set_return_type(TypeInfo{block});

    ast::Call outer;
    auto inner = std::make_unique<ast::Call>();
    inner->callable = std::make_unique<ast::Reference>();
    std::vector<CallSignature> calls(2);
    calls[0].source_call = &outer;
    calls[0].set_arg({ti_bool(), {}});
    calls[1].source_call = inner.get();
    calls[1].set_arg({ti_int(), {}});
    outer.callable = std::move(inner);

    TypeArgs bindings;
    resolve_call(f, calls, bindings);
    CHECK(outer.callable->type_info() == TypeInfo{callback});
    CHECK(outer.ti == ti_tuple(ti_int(), ti_bool()));
    CHECK(outer.mode == ast::CallMode::Execute);
}


TEST_CASE( "Void literals supply zero positional fields", "[script][compiler]" )
{
    for (const std::string spelling : {"void", "()"}) {
        CAPTURE(spelling);
        SourceManager sources;
        ast::Module tree;
        Parser{sources}.parse(sources.add_source("<input>", spelling), tree);
        const auto& ret = dynamic_cast<const ast::Return&>(*tree.body.statements.back());
        const auto* literal = dynamic_cast<const ast::Literal*>(ret.expression.get());
        REQUIRE(literal);
        CHECK(literal->value.is_void());

        CHECK_THROWS_EC(interpret("a:(x:Void,y:Int=2)=" + spelling), StructDefaultMissing);
        CHECK(interpret("a:(x:Void,y:Int=2)=(x=" + spelling + "); a") == "(x=(), y=2)");
        CHECK(interpret("f=fun<T>(x:T=1,y:Int=2){(x,y)}; f " + spelling) == "(1, 2)");
    }
}


TEST_CASE( "Call execution flags", "[script][compiler]" )
{
    const auto check_call = [](const std::string& input, ast::CallMode expected) {
        INFO(input);
        SourceManager sources;
        const auto id = sources.add_source("<input>", input);
        ast::Module tree;
        Parser{sources}.parse(id, tree);
        Module module{context().interpreter.module_manager()};
        module.import_module("builtin");
        Compiler{Compiler::Flags::PPSpec}.compile(module.get_main_scope(), tree);

        const auto& ret = dynamic_cast<const ast::Return&>(*tree.body.statements.back());
        const auto& call = dynamic_cast<const ast::Call&>(*ret.expression);
        CHECK(call.mode == expected);
    };

    // Call execution states:
    using enum ast::CallMode;
    check_call("__module 0", Unresolved);  // No resolved application, e.g. intrinsic
    check_call("f=fun x:Int {x}; f 1", Direct);  // Direct application
    check_call("f={fun x:Int {x}}; f 1", DirectAndExecute);  // Direct evaluation followed by closure application
    check_call("(if true then fun x {x} else fun x {x}) 42", Execute);  // Application of a computed closure

    // A block evaluates its body implicitly. An explicit nullary closure needs EXECUTE.
    check_call("f=fun x:Int { {x} }; f 1", Direct);
    check_call("f=fun x:Int {fun () {x}}; f 1 ()", Execute);
    CHECK(interpret("f=fun x:Int { {x} }; f 1") == "1");
    CHECK(interpret("f=fun x:Int {fun () {x}}; f 1 ()") == "1");
}


TEST_CASE( "Copy a signature with a helper-backed default", "[script][compiler]" )
{
    Module module(context().interpreter.module_manager(), intern("defaults"));
    const auto helper = module.add_native_function("seed", []() -> int64_t { return 7; });
    const auto scope_index = helper.get_generic_scope_index();

    Signature signature;
    signature.set_parameter(ti_struct({ti_key("acc", ti_int())}));
    auto& field = signature.param_type.subtypes().front();
    const auto required = module.add_type(signature.param_type);
    field.set_default_initializer(module, scope_index);
    CHECK(module.add_type(signature.param_type) != required);

    const Signature copy = signature;
    CHECK(copy == signature);
    field.set_default_value(ValueId::add(TypedValue{value::Int64(9)}));
    CHECK(copy != signature);
    CHECK(field.default_initializer().module() == nullptr);
    const auto& copied_field = copy.param_type.subtypes().front();
    CHECK_FALSE(copied_field.default_value());
    const auto ref = copied_field.default_initializer();
    REQUIRE(ref.module() == &module);
    REQUIRE(ref.scope_index() == scope_index);
    CHECK(&ref.module()->get_scope(ref.scope_index()) == &helper.get_generic_scope());
}


TEST_CASE( "Literals", "[script][interpreter]" )
{
    // Numeric suffixes
    CHECK(interpret("42b") == "42b");
    CHECK(interpret("-1b") == "255b");
    CHECK(interpret("-256b") == "0b");
    CHECK_THROWS_EC(interpret("256b"), ParseError, "Integer literal out of range (UInt8)");
    CHECK_THROWS_EC(interpret("-257b"), ParseError, "Integer literal out of range (UInt8)");
    CHECK_THROWS_EC(interpret("4.2b"), ParseError, "Integer suffix on float literal", ":1:4");
    CHECK(interpret("42u16") == "42uh");
    CHECK(interpret("42uh") == "42uh");
    CHECK(interpret("65535uh") == "65535uh");
    CHECK(interpret("-1uh") == "65535uh");
    CHECK(interpret("-65536uh") == "0uh");
    CHECK_THROWS_EC(interpret("65536uh"), ParseError, "Integer literal out of range (UInt16)");
    CHECK_THROWS_EC(interpret("-65537uh"), ParseError, "Integer literal out of range (UInt16)");
    CHECK(interpret("42u32") == "42ud");
    CHECK(interpret("42ud") == "42ud");
    CHECK(interpret("4294967295ud") == "4294967295ud");
    CHECK(interpret("-1ud") == "4294967295ud");
    CHECK(interpret("-4294967296ud") == "0ud");
    CHECK_THROWS_EC(interpret("4294967296ud"), ParseError, "Integer literal out of range (UInt32)");
    CHECK_THROWS_EC(interpret("-4294967297ud"), ParseError, "Integer literal out of range (UInt32)");
    CHECK(interpret("42u") == "42u");
    CHECK(interpret("42ul") == "42u");
    CHECK(interpret("42u64") == "42u");
    CHECK(interpret("42u128") == "42uq");
    CHECK(interpret("42uq") == "42uq");
    CHECK(interpret("-42i8") == "-42c");
    CHECK(interpret("-42c") == "-42c");
    CHECK(interpret("-42i16") == "-42h");
    CHECK(interpret("-42h") == "-42h");
    CHECK(interpret("-42i32") == "-42d");
    CHECK(interpret("-42d") == "-42d");
    CHECK(interpret("-42") == "-42");
    CHECK(interpret("-42l") == "-42");
    CHECK(interpret("-42i64") == "-42");
    CHECK(interpret("-42i128") == "-42q");
    CHECK(interpret("-42q") == "-42q");
    CHECK(interpret("4.2f") == "4.2f");
    CHECK(interpret("4.2l") == "4.2");
    CHECK(interpret("4.2") == "4.2");
    CHECK(interpret("1.0q") == "1.0q");
    CHECK(interpret("1e15") == "1e+15");
    CHECK(interpret("1.1e9f") == "1.1e+09f");
    CHECK(interpret("12f") == "12.0f");
    CHECK(interpret("0b101101") == "45");
    CHECK(interpret("0o765") == "501");
    CHECK(interpret("0x123") == "291");
    CHECK(interpret("0xBEEFED") == "12513261");
    // Underscores may be used for optical spacing
    CHECK(interpret("42_u16") == "42uh");
    CHECK(interpret("4_2_u16") == "42uh");
    CHECK(interpret("1_000_000_u32") == "1000000ud");
    CHECK_THROWS_EC(interpret("_42"), UndefinedName, "undefined name: _42");
    CHECK_THROWS_EC(interpret("4__2"), ParseError, "invalid syntax", ":1:2");
    CHECK_THROWS_EC(interpret("42_"), ParseError, "invalid syntax", ":1:3");
    // Integer literal range
    CHECK(interpret("2147483647_i32") == "2147483647d");
    CHECK_THROWS_EC(interpret("2147483648_i32"), ParseError, "Integer literal out of range (Int32)");
    CHECK(interpret("-2147483648_i32") == "-2147483648d");
    CHECK_THROWS_EC(interpret("-2147483649_i32"), ParseError, "Integer literal out of range (Int32)");
    CHECK(interpret("4294967295ud") == "4294967295ud");
    CHECK_THROWS_EC(interpret("4294967296ud"), ParseError, "Integer literal out of range (UInt32)");
    CHECK(interpret("-1ud") == "4294967295ud");
    CHECK(interpret("-1ul") == "18446744073709551615u");
    // Without a 128bit suffix, integer literals are limited to 64bit range
    CHECK(interpret("9223372036854775807") == "9223372036854775807");
    CHECK_THROWS_EC(interpret("9223372036854775808"), ParseError, "Integer literal out of range");
    CHECK(interpret("-9223372036854775808") == "-9223372036854775808");
    CHECK_THROWS_EC(interpret("-9223372036854775809"), ParseError, "Integer literal out of range");
    CHECK(interpret("18446744073709551615u") == "18446744073709551615u");
    CHECK_THROWS_EC(interpret("18446744073709551616u"), ParseError, "Integer literal out of range");
    CHECK(interpret("-1u") == "18446744073709551615u");
    CHECK(interpret("-18446744073709551615u") == "1u");
    CHECK_THROWS_EC(interpret("-18446744073709551616u"), ParseError, "Integer literal out of range");
    // 128bit literals
    CHECK(interpret("9223372036854775808q") == "9223372036854775808q");
    CHECK(interpret("-9223372036854775809q") == "-9223372036854775809q");
    CHECK(interpret("18446744073709551616uq") == "18446744073709551616uq");
    CHECK(interpret("170141183460469231731687303715884105727q") == "170141183460469231731687303715884105727q");
    CHECK_THROWS_EC(interpret("170141183460469231731687303715884105728q"), ParseError, "Integer literal out of range (Int128)");
    CHECK(interpret("-170141183460469231731687303715884105728q") == "-170141183460469231731687303715884105728q");
    CHECK_THROWS_EC(interpret("-170141183460469231731687303715884105729q"), ParseError, "Integer literal out of range (Int128)");
    CHECK(interpret("340282366920938463463374607431768211455uq") == "340282366920938463463374607431768211455uq");
    CHECK_THROWS_EC(interpret("340282366920938463463374607431768211456uq"), ParseError, "Integer literal out of range");
    CHECK(interpret("0xFFFF_ffff_FFFF_ffff_FFFF_ffff_FFFF_ffff_u128") == "340282366920938463463374607431768211455uq");
    CHECK_THROWS_EC(interpret("0x1_0000_0000_0000_0000_0000_0000_0000_0000_u128"), ParseError, "Integer literal out of range");
    CHECK(interpret("-1uq") == "340282366920938463463374607431768211455uq");
    CHECK(interpret("-340282366920938463463374607431768211455uq") == "1uq");
    CHECK(interpret("-0b") == "0b");
    CHECK(interpret("-0uq") == "0uq");
    // Float literal range
    CHECK_THROWS_EC(interpret("1e39f"), ParseError, "Float literal out of range");
    CHECK_THROWS_EC(interpret("-1e39f"), ParseError, "Float literal out of range");
    CHECK_THROWS_EC(interpret("1e400f"), ParseError, "Float literal out of range");
    CHECK(interpret("3.4e38f") == "3.4e+38f");
    CHECK(interpret("1e-400f") == "0.0f");
    CHECK_THROWS_EC(interpret("1e400"), ParseError, "Float literal out of range");
    CHECK_THROWS_EC(interpret("-1e400"), ParseError, "Float literal out of range");
    CHECK(interpret("1.7e308") == "1.7e+308");
    CHECK(interpret("1.7976931348623157e308") == "1.79769313486232e+308");
    CHECK(interpret("4.94065645841247e-324") == "4.94065645841247e-324");  // subnormal
    CHECK(interpret("1e-400") == "0.0");
    CHECK_THROWS_EC(interpret("1e5000q"), ParseError, "Float literal out of range");
    CHECK_THROWS_EC(interpret("-1.5e5000q"), ParseError, "Float literal out of range");
    CHECK(interpret("1e-5000q") == "0.0q");
    CHECK(interpret("1.5e-5000q") == "0.0q");
    CHECK(interpret("0.0e5000q") == "0.0q");
    CHECK(interpret("0.1q") == "0.1q");
#if defined(HAVE_STDFLOAT128_TO_CHARS) || defined(HAVE_QUADMATH)
    CHECK(interpret("-0.333333333333333333333333333333333q") == "-0.333333333333333333333333333333333q");
    CHECK(interpret("1.5e4000q") == "1.5e+4000q");
    CHECK(interpret("1.0e-4900q") == "1e-4900q");
#endif
    // Chars and strings (UTF-8)
    CHECK(interpret("b'@'") == "64b");
    CHECK(interpret("'@'") == "'@'");
    CHECK(interpret("'웃'") == "'웃'"); // multi-byte UTF-8
    CHECK(interpret("\"hello\"") == "\"hello\"");
    CHECK(interpret("\"řečiště\"") == "\"řečiště\"");
    // Lists
    CHECK_THROWS_EC(interpret("[]"), UnexpectedGenericFunction);  // the list type must be specified or deduced
    CHECK(interpret_std("[]:[Void]") == "[]");  // same
    CHECK(interpret_std("[]:[Int]") == "[]");
    CHECK(interpret_std("[]:[Void].len") == "0u");
    CHECK(interpret_std("[1,2,3].len") == "3u");
    CHECK(interpret_std("[]:[Int].is_empty") == "true");
    CHECK(interpret_std("[1,2,3].is_empty") == "false");
    CHECK(interpret("[1,2,3]") == "[1, 2, 3]");
    CHECK(interpret_std("empty_list = fun<T> Void { []:[T] }; empty_list<Int>()") == "[]");
    CHECK(interpret_std("empty_list = fun<T> Void -> [T] { [] }; empty_list<Int>()") == "[]"); // equivalent
    CHECK(interpret_std("empty_list = fun<T> Void { []:[T] }; empty_list<[Int]>()") == "[]");  // returns empty list of type [[Int32]]
}


TEST_CASE( "Variables", "[script][interpreter]" )
{
    CHECK(interpret_std("a = 42; b = a; b") == "42");
    CHECK_THROWS_EC(interpret_std("a=1; a=\"asb\""), RedefinedName);
    CHECK_THROWS_EC(interpret_std("k = 1; k = k + 1"), RedefinedName);
    CHECK(interpret_std("m = 1; { m = 2; m }") == "2");
    CHECK_THROWS_EC(interpret("m = m"), MissingExplicitType);
    CHECK_THROWS_EC(interpret("m = {m}"), MissingExplicitType);
    CHECK_THROWS_EC(interpret("m = { m = m }"), MissingExplicitType);
    CHECK_THROWS_EC(interpret_std("m = { m = m + 1 }"), MissingExplicitType);
    CHECK(interpret_std("m = { m = 1; m }; m") == "1");
    CHECK(interpret_std("x=1; p=fun ()->Int { x }; p()") == "1");
    // "m = { m + 1 }" compiles fine, but infinitely recurses (see "Stack overflow")
    CHECK_THROWS_EC(interpret_std("a:[Char] = [1,2,3]"), DefinitionTypeMismatch);
}


TEST_CASE( "Expressions", "[script][interpreter]" )
{
    CHECK(interpret_std("add (1, 2)") == "3");
    CHECK(interpret_std("(1, 2) .add") == "3");
    CHECK(interpret_std("1 .add 2") == "3");
    CHECK(interpret_std("sub (add (1, 2), 3)") == "0");
    CHECK(interpret_std("sub (1 + 2, 3)") == "0");
    CHECK(interpret_std("(1 + 2) - 3") == "0");
    CHECK(interpret_std("1 + 2 - 3") == "0");

    CHECK(interpret_std("1 + 6/5") == "2");
    CHECK(interpret_std("1 + 2 / 3 == 1 + (2 / 3)") == "true");
    CHECK(interpret_std("-(1 + 2)") == "-3");
    CHECK(interpret_std("1+1, {2+2}") == "(2, 4)");
    CHECK(interpret_std("f=fun a:Int {a+1}; [1, f 2]") == "[1, 3]");

    CHECK(interpret_std("16 >> 2b") == "4");
    CHECK(interpret_std("-16 >> 2b") == "-4");
    CHECK(interpret_std("16 << 3b") == "128");
    CHECK(interpret_std("-16 << 3b") == "-128");
    CHECK(interpret_std("-16 >> 3b") == "-2");
    CHECK(interpret_std("32u >> 3b") == "4u");
    CHECK(interpret_std("4u << 3b") == "32u");
    CHECK(interpret_std("-1ud >> 20b") == "4095ud");  // -1ud = 2**32-1
    CHECK(interpret_std("-1ud << 31b") == "2147483648ud");
    // UB in C++, but well-defined here - shifting by too many bits always gives 0 / -1
    // (-1 only for shift right of negative signed int)
    CHECK(interpret_std("-1ud << 32b") == "0ud");
    CHECK(interpret_std("-1ud >> 32b") == "0ud");
    CHECK(interpret_std("-1d << 127b") == "0d");
    CHECK(interpret_std("-1d >> 127b") == "-1d");
    CHECK(interpret_std("-2147483648d >> 30b") == "-2d");
    CHECK(interpret_std("-2147483648d >> 31b") == "-1d");
    CHECK(interpret_std("-2147483648d >> 32b") == "-1d");
    CHECK(interpret_std("-1d >> 1b") == "-1d");
    CHECK(interpret_std("-1d << 31b") == "-2147483648d");
    CHECK(interpret_std("-1d << 32b") == "0d");
    CHECK(interpret_std("-2147483648d << 1b") == "0d");

    CHECK(interpret_std("sign -32") == "-1");
    CHECK(interpret_std("32 .sign") == "1");

    CHECK(interpret_std("succ 9 + larger (5, 4) + 1") == "16");
    CHECK(interpret_std("(succ 9) + (larger (5, 4)) + 1") == "16");
    CHECK(interpret_std("succ 9 + 5 .larger 4 + 1") == "16");
    CHECK(interpret_std("1 .add 2 .mul 3") == "9");
    CHECK(interpret_std("(1 .add 2).mul 3") == "9");
    CHECK(interpret_std("1 .add (2 .mul 3)") == "7");
    CHECK(interpret_std("pred (neg (succ (14)))") == "-16");
    CHECK(interpret_std("14 .succ .neg .pred") == "-16");
    CHECK(interpret_std("(((14) .succ) .neg) .pred") == "-16");
    CHECK(interpret_std("pred (neg (smaller (4, 5)))") == "-5");
    CHECK(interpret_std("(4,5) .smaller .neg .pred") == "-5");

    CHECK(interpret_std("5.0q / 2.0q") == "2.5q");
#if defined(HAVE_STDFLOAT128_TO_CHARS) || defined(HAVE_QUADMATH)
    CHECK(interpret_std("1.0q / 3.0q") == "0.333333333333333333333333333333333q");
    // Computed in full precision
    CHECK(interpret_std("(1.0q / 3.0q) % 1.0q") == "0.333333333333333333333333333333333q");
    CHECK(interpret_std("(1.0q / 3.0q) ** 1.0q") == "0.333333333333333333333333333333333q");
#endif
    CHECK(interpret_std("5.5q % 2.0q") == "1.5q");
    CHECK(interpret_std("2.0q ** 3.0q") == "8.0q");
    CHECK(interpret_std("x = 2.5q; -x") == "-2.5q");
    CHECK(interpret_std("x = 0.0q / 0.0q; x != x") == "true");  // NaN
    CHECK(interpret_std("x = 0.0q / 0.0q; x") == "nanq");
    CHECK(interpret_std("0.0f / 0.0f; 0.0 / 0.0") == "nanf;nan");
    CHECK(interpret_std("1.0f / 0.0f; 1.0 / 0.0; 1.0q / 0.0q") == "inff;inf;infq");
}


TEST_CASE( "Types", "[script][interpreter]" )
{
    // each definition can have explicit type
    CHECK(interpret("a:Int = 1 ; a") == "1");
    CHECK_THROWS_EC(interpret("a:Int = 1.0"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("a:Int = true"), DefinitionTypeMismatch);
    CHECK(interpret_std("a:Int = 42; b:Int = a; b") == "42");
    CHECK_THROWS_EC(interpret("a = 42; b:String = a"), FunctionNotFound);

    // function type can be specified in lambda or specified explicitly
    CHECK(interpret_std("f = fun (a:Int, b:Int) -> Int {a+b}; f (1, 2)") == "3");
    CHECK(interpret_std("f : (Int, Int) -> Int = fun (a, b) {a+b}; f (1, 2)") == "3");

    // narrowing the type of a polymorphic function
    CHECK(interpret_std("f : (Int, Int) -> Int = add; f (1, 2)") == "3");
    CHECK_THROWS_EC(interpret_std("f : (Int, Int) -> Int = add; f (1.0, 2.0)"), FunctionNotFound);  // f is now a concrete specialization of add
}


TEST_CASE( "Coercion", "[script][interpreter]" )
{
    // coerce empty tuple (literal) to a struct (requires specified defaults)
    CHECK_THROWS_EC(interpret(R"(a:(x:String,y:Int) = ())"), StructDefaultMissing);
    CHECK(interpret(R"(a:(x:String="",y:Int=0) = (); a)") == R"((x="", y=0))");
    CHECK_THROWS_EC(interpret(R"(a:(x:String="", y:(y1:Int, y2:Float=0.0)) = ())"), StructDefaultMissing);
    CHECK(interpret(R"(a:(x:String="", y:(y1:Int=0, y2:Float=0.0)) = (); a.y.y1)") == "0");
    CHECK_THROWS_EC(interpret("f = fun a:(x:String,y:Int) {a.y}; f ()"), StructDefaultMissing);
    CHECK(interpret(R"(f = fun a:(x:String="",y:Int=42) {a.y}; f ())") == "42");
    CHECK_THROWS_EC(interpret("f = fun (x:String,y:Int) {y}; f ()"), StructDefaultMissing);
    CHECK(interpret(R"(f = fun (x:String="",y:Int=42) {y}; f ())") == "42");
    CHECK(interpret_std("format (true, ())") == "\"true\"");  // second arg is FormatSpec
    // Only literal `()` / `void` may initialize a struct from defaults.
    CHECK(interpret("c:(u:Int=1,v:Int=2)=void; c") == "(u=1, v=2)");
    CHECK(interpret("f=fun (u:Int=1,v:Int=2) { v }; f void") == "2");
    CHECK_THROWS_EC(interpret("t=void; c:(u:Int=1,v:Int=2)=t"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(R"(t=(); a:(x:String="",y:Int=0) = t)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(R"(f = fun a:(x:String="",y:Int=0) {a.y}; t = (); f t)"), FunctionNotFound);
    // named type - literal of underlying type coerces to the named type
    CHECK(interpret("type Flag=Bool; f=fun x:Flag { x }; (f true, f false)") == "(true, false)");
    const std::string num_def = "type Num = Int; f = fun (a:Num, b:Num) -> Num { (a:Int + b:Int):Num };";
    CHECK(interpret_std(num_def + "f (11, 22)") == "33");
    CHECK_THROWS_EC(interpret_std(num_def + "a = 11; f (a, a)"), FunctionNotFound);
    CHECK(interpret_std(num_def + "b = 22:Num; f (b, b)") == "44");
    CHECK(interpret_std(num_def + "a = 11; b = 22:Num; f (a:Num, b)") == "33");
    // A list literal keeps the named parameter type through evaluation.
    CHECK(interpret("type Numbers = [Int]; f = fun xs:Numbers { xs }; f [1,2]") == "[1, 2]");
    // same with a struct
    const std::string struct_def =
            "type MyStruct = (name:String, age:Int); "
            "get_age = fun st:MyStruct -> Int { st.age }; "
            "a = (\"Luke\", 10); ";
    CHECK_THROWS_EC(interpret_std(struct_def + "get_age a"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(struct_def + "get_age { (\"Luke\", 10) }"), FunctionNotFound);
    CHECK(interpret_std(struct_def + "get_age a:MyStruct") == "10");
    // A positional initializer can supply defaults. Stored tuples must supply every field.
    CHECK(interpret_std("b=(1,2); smaller b") == "1");
    CHECK(interpret("b=(1,2); c:(u:Int,w:Int)=b; (c, b)") == "((u=1, w=2), (1, 2))");
    CHECK(interpret("f=fun p:(Int,Int) { c:(u,w)=p; c }; f(1,2)") == "(u=1, w=2)");
    CHECK(interpret("Pair=(u:Int,w:Int); f=fun () { (1,2) }; c:Pair=f(); c.w") == "2");
    CHECK(interpret("f=fun<T> x:T -> (a:T,b:T) { p=(x,x); p }; f(1)") == "(a=1, b=1)");
    CHECK_THROWS_EC(interpret("b=(1,2); c:(u:Int,w:Int,z:Int=3)=b; c"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("q=(1,2); p:(a,b,c=3) = q; p"), FunctionNotFound);
    CHECK(interpret("p:(a,b,c=3)=(1,2); p") == "(a=1, b=2, c=3)");
    CHECK(interpret("p:(a,b,c=3b)=(1,2); p.c") == "3b");
    CHECK(interpret(R"(p:(a,b,c="ok")=(1,2); p.c)") == R"("ok")");
    CHECK(interpret("p:(a=1,b=2)=(); p") == "(a=1, b=2)");
    CHECK_THROWS_EC(interpret("b=(1,2); c:(u:Int,w:Int,z:Int)=b"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("b=(1,2); c:(u:Int,w:Bool)=b"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("b=(x=1,y=2); c:(u:Int,w:Int)=b"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("b=(x=1,y=2); c:(Int,Int)=b"), FunctionNotFound);
    // Exact tuple overloads win for both literals and variables.
    CHECK(interpret("f:<T> (T,T) -> Int = fun a { 1 }; f:<T> (x:T,y:T) -> Int = fun (x,y) { 2 }; "
                    "b=(1,2); (f b, f (1,2))") == "(1, 1)");
    CHECK(interpret("f:(Int,Int) -> Int = fun a { 1 }; f:(x:Int,y:Int) -> Int = fun (x,y) { 2 }; "
                    "b=(1,2); (f b, f (1,2))") == "(1, 1)");
    CHECK(interpret("f:<T> T -> Int = fun a { 1 }; f:(x:Int,y:Int) -> Int = fun (x,y) { 2 }; "
                    "b=(1,2); (f b, f(1,2))") == "(2, 2)");
    const std::string ambiguous = "f:(u:Int,v:Int) -> Int = fun (u,v) { 1 }; f:(x:Int,y:Int) -> Int = fun (x,y) { 2 }; ";
    CHECK_THROWS_EC(interpret(ambiguous + "b=(1,2); f b"), FunctionConflict);
    CHECK_THROWS_EC(interpret(ambiguous + "f(1,2)"), FunctionConflict);
    // infer struct subtypes
    CHECK(interpret("m:(a:Int, b:Int) = (1, 2); m") == "(a=1, b=2)");
    CHECK(interpret("m:(a, b) = (1, 2); m") == "(a=1, b=2)");
    CHECK(interpret("m:(a, b) = (1b, 2.0); m") == "(a=1b, b=2.0)");
    CHECK(interpret("x = { m:(a, b) = (1, 2); m.a }; x") == "1");
    CHECK_THROWS_EC(interpret("m:(a:Int, b:String) = (1.0, 2.0)"), DefinitionTypeMismatch);
}


TEST_CASE( "User-defined types", "[script][interpreter]" )
{
    // 'type' keyword makes strong types
    CHECK(interpret_std("type X=Int; x:X = 42; x:Int") == "42");
    CHECK(interpret_std("type X=Int; x = 42:X; x:Int") == "42");
    CHECK(interpret_std("type X=Int; x = X 42; x:Int") == "42");
    CHECK(interpret_std("type X=Int; x = (42).X; x:Int") == "42");
    CHECK_THROWS_EC(interpret_std("type X=Int; x:X = 42; x:UInt"), FunctionNotFound);  // cast X -> Int64
    CHECK(interpret_std("type X=Int; x:X = 42; (x:Int):UInt") == "42u");  // OK with intermediate cast to Int
    // alias (not a strong type)
    CHECK(interpret_std("X=Int; x:X = 42; x:UInt") == "42u");
    // tuple
    const std::string my_tuple = "type MyTuple = (String, Int); ";
    CHECK(interpret(R"(TupleAlias = (String, Int); a:TupleAlias = "hello", 42; a)") == R"(("hello", 42))");
    CHECK(interpret(my_tuple + R"(a:MyTuple = "hello", 42; a)") == R"(MyTuple("hello", 42))");
    CHECK(interpret(my_tuple + R"(a:MyTuple = ("hello", 42); a)") == R"(MyTuple("hello", 42))");
    CHECK(interpret(my_tuple + R"(type Tuple2 = (String, MyTuple); a:Tuple2 = ("hello", ("a", 1)); a)") == R"(Tuple2("hello", MyTuple("a", 1)))");
    // struct
    CHECK(interpret(R"(a:(name: String, age: Int) = ("hello", 42); a)") == R"((name="hello", age=42))");  // anonymous
    CHECK(interpret(R"(Rec = (name: String, age: Int); a:Rec = (name="hello", age=42); a)") == R"((name="hello", age=42))");  // alias
    const std::string my_struct = "type MyStruct = (name:String, age:Int); ";  // named struct
    CHECK(interpret(my_struct + R"( a:MyStruct = (name="hello", age=42); a)") == R"(MyStruct(name="hello", age=42))");
    CHECK(interpret(my_struct + R"( a:MyStruct = ("hello", 42); a)") == R"(MyStruct(name="hello", age=42))");
    CHECK(interpret(my_struct + R"( a:MyStruct = "hello", 42; a)") == R"(MyStruct(name="hello", age=42))");
    CHECK(interpret_std(my_struct + R"( a = MyStruct(name="hello", age=42); a)") == R"(MyStruct(name="hello", age=42))");
    CHECK(interpret_std(my_struct + R"( a = MyStruct("hello", 42); a)") == R"(MyStruct(name="hello", age=42))");
    // Struct defaults fill the omitted suffix of a positional initializer.
    CHECK_THROWS_EC(interpret("x:(Int,Int) = ()"), DefinitionTypeMismatch);  // tuple doesn't have defaults
    CHECK(interpret_std("x:FormatSpec = (fill='_',width=2); x") == R"(FormatSpec(fill='_', align='\x00', sign='\x00', width=2, precision=0, spec=""))");
    CHECK(interpret_std("x:FormatSpec = (width=2); x") == R"(FormatSpec(fill='\x00', align='\x00', sign='\x00', width=2, precision=0, spec=""))");
    CHECK(interpret_std("x:FormatSpec = (); x") == R"(FormatSpec(fill='\x00', align='\x00', sign='\x00', width=0, precision=0, spec=""))");  // empty tuple stands for empty StructInit
    CHECK(interpret_std("x:FormatSpec = ('_', '>'); x") == R"(FormatSpec(fill='_', align='>', sign='\x00', width=0, precision=0, spec=""))");
    CHECK(interpret_std("x:(field:Int) = 2; x") == "(field=2)");  // a single-item struct can be initialized with the field value (as there is no single-field tuple)
    CHECK_THROWS_EC(interpret("type Row = (x:Int={1; 2}); 0"), StructDefaultNotConstant, "", ":1:19"); // struct defaults must not have side-effects
    // Syntax folds apply also to defaults inside type declarations
    CHECK(interpret("type Row = (a:Int, b:Int=(3)); x:Row = (a=1); x") == "Row(a=1, b=3)");
    CHECK(interpret("type Row = (a:Int, b:String=((\"q\"))); x:Row = 1; x") == R"(Row(a=1, b="q"))");
    CHECK(interpret("Row = (a:Int, b:Int=(3)); x:Row = (a=1); x") == "(a=1, b=3)");
    CHECK(interpret("x:(a:Int=(5), c:Int=3) = (c=1); x") == "(a=5, c=1)");
    CHECK(interpret("type Row = (n:(a:Int=(5), b:Int=6), c:Int=(3)); x:Row = (); x") == "Row(n=(a=5, b=6), c=3)");
    CHECK(interpret_std("(a=1):(a:Int, b:Int=(3))") == "(a=1, b=3)");
    CHECK_THROWS_EC(interpret("type Row = (n:(a:Int,b:Int)=(1,2), c:Int=3); 0"), StructDefaultNotConstant); // FIXME
    CHECK_THROWS_EC(interpret("type Row = (n:[Int]=[1,2], c:Int=3); 0"), StructDefaultNotConstant);  // FIXME
    // Syntax folds apply also to defaults inside explicit type arguments and instance types
    CHECK(interpret_std("type_index<(a:Int=(1))>() == type_index<(a:Int=1)>()") == "true");
    CHECK(interpret("f = fun<T> x:T { x }; f<(a:Int, b:Int=(3))> (a=1)") == "(a=1, b=3)");
    // Unsupported defaults are rejected in any type, even when the field is supplied or the type unused
    CHECK_THROWS_EC(interpret_std("type_index<(a:Int=(1), b:[Int]=[1,2])>()"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret("f = fun<T> x:T { x }; f<(a:Int, b:[Int]=[1,2])> (a=1, b=[3])"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret("class X T { g : T -> Int }; instance X (a:Int, b:[Int]=[1,2]) { g = fun x { x.a } }; "
                              "g (a=1, b=[3])"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret_std("(a=1, b=[2]):(a:Int, b:[Int]=[1])"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret("Row = (a:Int, b:(x:Int,y:Int)=(1,2)); 0"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret("type Rows = [(a:Int, b:[Int]=[1])]; 0"), StructDefaultNotConstant);
    CHECK_THROWS_EC(interpret("f = fun () -> (a:Int, b:[Int]=[1]) { (1,[2]) }; 0"), StructDefaultNotConstant);
    // Literal defaults must match the field type, even when the type is unused
    CHECK_THROWS_EC(interpret_std("type_index<(a:Int=\"x\")>()"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("f = fun<T> x:T { x }; f<(a:Int, b:Int=\"x\")> (a=1, b=2)"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("Row = (a:Int, b:Int=\"x\"); 0"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("type Rows = [(a:Int, b:Int=())]; 0"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("f = fun () -> (a:Int, b:Int=\"x\") { (1,2) }; 0"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("class X T { g : T -> Int }; instance X (a:Int, b:Int=\"x\") { g = fun x { x.a } }; 0"),
                    DefinitionTypeMismatch);
    CHECK(interpret("f = fun<T> (a:T, b:T=1) { a }; f (\"x\", \"y\")") == R"("x")");  // generic field, default not used
    // explicit default values for struct fields
    const std::string my_slice = "type MySlice = (start:Int=0, stop:Int=-1, step:Int=1); ";  // named struct
    CHECK(interpret(my_slice + "a:MySlice = (start=1); a") == "MySlice(start=1, stop=-1, step=1)");
    CHECK(interpret(my_slice + "a:MySlice = (start=10, step=-1); a") == "MySlice(start=10, stop=-1, step=-1)");
    CHECK(interpret(my_slice + "a:MySlice = (start=1, stop=2, step=-1); a") == "MySlice(start=1, stop=2, step=-1)");
    CHECK(interpret(my_slice + "a:MySlice = (); a") == "MySlice(start=0, stop=-1, step=1)");
    CHECK(interpret(my_slice + "a:MySlice = (1, 2); a") == "MySlice(start=1, stop=2, step=1)");
    CHECK(interpret(my_slice + "a:MySlice = 1; a") == "MySlice(start=1, stop=-1, step=1)");
    CHECK(interpret(my_slice + "a:MySlice = (1, 2, -1); a") == "MySlice(start=1, stop=2, step=-1)");
    CHECK(interpret_std(my_slice + "(start=1):MySlice") == "MySlice(start=1, stop=-1, step=1)");
    CHECK(interpret_std(my_slice + "(start=10, step=-1):MySlice") == "MySlice(start=10, stop=-1, step=-1)");
    CHECK(interpret_std(my_slice + "(start=1, stop=2, step=-1):MySlice") == "MySlice(start=1, stop=2, step=-1)");
    CHECK(interpret_std(my_slice + "MySlice(start=1)") == "MySlice(start=1, stop=-1, step=1)");
    CHECK(interpret_std(my_slice + "MySlice(start=10, step=-1)") == "MySlice(start=10, stop=-1, step=-1)");
    CHECK(interpret_std(my_slice + "MySlice(start=1, stop=2, step=-1)") == "MySlice(start=1, stop=2, step=-1)");
    const std::string anon_struct = R"(a:(name:String="nobody", age:Int=0))";
    CHECK(interpret(anon_struct + " = (); a") == R"((name="nobody", age=0))");
    CHECK(interpret(anon_struct + R"( = ("joe", 42); a)") == R"((name="joe", age=42))");
    CHECK(interpret(anon_struct + " = (age=42); a") == R"((name="nobody", age=42))");
    const std::string anon_struct2 = R"(a:(name:String="nobody", age:Int))";
    CHECK_THROWS_EC(interpret(anon_struct2 + " = (); a"), StructDefaultMissing);  // age doesn't have default specified
    CHECK_THROWS_EC(interpret(anon_struct2 + R"( = (name="x"); a)"), StructDefaultMissing);
    CHECK(interpret(anon_struct2 + " = (age=42); a") == R"((name="nobody", age=42))");
    const std::string anon_struct3 = R"(a:(x:String="none", y:(y1:Int=1, y2:Float=3.14)))";
    CHECK(interpret(anon_struct3 + " = (); a") == R"((x="none", y=(y1=1, y2=3.14)))");
    // cast from underlying type
    CHECK(interpret_std(my_struct + R"( a = ("hello", 42):MyStruct; a)") == R"(MyStruct(name="hello", age=42))");
    CHECK(interpret_std(my_struct + R"( a = ("hello", 42):MyStruct; a:(String, Int))") == R"(("hello", 42))");
    CHECK(interpret_std(my_struct + R"( a = (name="hello", age=42):MyStruct; a)") == R"(MyStruct(name="hello", age=42))");
    CHECK_THROWS_EC(interpret(my_struct + R"(a = ("Luke", 10); b: MyStruct = a)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(my_struct + R"(type OtherStruct = (name:String, age:Int); a:MyStruct = ("Luke", 10); b: OtherStruct = a)"), FunctionNotFound);
    CHECK(interpret_std(my_struct + R"(a = ("Luke", 10); b: MyStruct = a: MyStruct; b)") == R"(MyStruct(name="Luke", age=10))");
    CHECK(interpret_std(my_struct + R"(a = ("Luke", 10); b = a: MyStruct; b)") == R"(MyStruct(name="Luke", age=10))");
    CHECK(interpret_std(my_tuple + R"(a = ("hello", 42):MyTuple; a)") == R"(MyTuple("hello", 42))");
    CHECK_THROWS_EC(interpret_std(my_tuple + "(1, 2):MyTuple"), FunctionNotFound);  // bad cast: no matching instance
    // invalid struct - repeated field names
    CHECK_THROWS_EC(interpret("type MyStruct = (same:String, same:Int)"), StructDuplicateKey);  // struct type
    CHECK_THROWS_EC(interpret(R"(a = (same="hello", same=42))"), StructDuplicateKey);  // struct init (anonymous struct type)
    // 'type' creates only the named type for struct, not also anonymous struct type (the right side)
    CHECK(interpret(R"(type Rec=(x:String, y:Int); __module.__n_types)") == "1u");

    // function type
    CHECK(interpret_std("type F = Int -> Int -> Int; f: F = fun x { fun y { x+y } }; f 1 2") == "3");
}


TEST_CASE( "Positional and keyed layouts share one aggregate tag", "[script][compiler]" )
{
    const auto positional = ti_tuple(ti_int(), ti_bool());
    const auto keyed = ti_struct({ti_key("x", ti_int()), ti_key("y", ti_bool())});
    CHECK(positional.type() == Type::Struct);
    CHECK(keyed.type() == positional.type());
    CHECK(keyed.has_keys());
    CHECK_FALSE(positional.has_keys());
    CHECK_FALSE(ti_void().has_keys());
    CHECK_FALSE(ti_implicit_void().has_keys());
    CHECK_FALSE(ti_int().has_keys());
    CHECK(create_value(keyed).type() == keyed.type());
    CHECK(positional.size() == keyed.size());
    CHECK(is_same_underlying(positional, keyed));
    const auto renamed = ti_struct({ti_key("x", ti_int()), ti_key("z", ti_bool())});
    CHECK(is_same_underlying(positional, renamed));
    CHECK_FALSE(is_same_underlying(keyed, renamed));
    CHECK_FALSE(is_same_underlying(ti_list(TypeInfo(keyed)), ti_list(TypeInfo(renamed))));
    CHECK_FALSE(is_compatible(positional, keyed));
    CHECK((positional < keyed) != (keyed < positional));
    Module module;
    const auto index = module.add_type(positional);
    CHECK(module.add_type(keyed) != index);
    CHECK(module.find_type(positional) == index);

    // Native signatures unwrap a single unnamed argument only.
    CHECK(ti_normalize(ti_tuple(ti_int())) == ti_int());
    const auto single = ti_struct({ti_key("x", ti_int())});
    CHECK(ti_normalize(TypeInfo(single)) == single);

    // Void fields require explicit defaults. Unnamed fields still require exact arity.
    CHECK_THROWS_EC(interpret("f=fun r:(a:Int,b:Void){r}; f(1)"), FunctionNotFound);
    CHECK(interpret("f=fun r:(a:Int,b:Void=void){r}; f(1)") == "(a=1, b=())");
    CHECK_THROWS_EC(interpret("f=fun r:(Int,Void){r}; f(1)"), FunctionNotFound);
    CHECK(interpret("f=fun r:(Int,Void){r}; f(1, ())") == "(1, ())");
    CHECK(interpret("f=fun r:(Int,Void){r}; f(1, void)") == "(1, ())");
    CHECK_THROWS_EC(interpret("f=fun r:(a:Void,b:Void){r}; f()"), StructDefaultMissing);
    CHECK(interpret("f=fun r:(a:Void=void,b:Void=()){r}; f()") == "(a=(), b=())");
    CHECK(interpret("p:(a:Void,b:Void)=(a=void,b=()); p") == "(a=(), b=())");
    CHECK(interpret("p:(a:Int,b:(x:Void=(),y:Void=void))=(a=1); p") == "(a=1, b=(x=(), y=()))");
    CHECK_THROWS_EC(interpret("p:(a:Int,b:Void)=(a=1); p"), StructDefaultMissing);
    CHECK_THROWS_EC(interpret("f=fun<T>(x:T,y:Void){x}; f(x=1)"), StructDefaultMissing);
    CHECK_THROWS_EC(interpret("f=fun<T>(x:T=1){x}; f<Void>()"), DefinitionTypeMismatch);
    CHECK(interpret("f=fun<T>(x:T=void)->T{x}; (f(),1)") == "((), 1)");
    CHECK_THROWS_EC(interpret("f=fun r:(Void,Void){r}; f()"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("p:(a:Int,b:(Void,Void))=(a=1); p"), StructDefaultMissing);
    CHECK_THROWS_EC(interpret("type V=Void; f=fun r:(a:Int,b:V){r}; f(1)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("p:(Int,Int)=(a=1,b=2); p"), StructTypeMismatch);
    CHECK_THROWS_EC(interpret("type R=(a:Int,b:Int); f:R -> Int=fun p {1}; "
                              "f:(x:Int,y:Int) -> Int=fun(x,y){2}; f(1,2)"), FunctionConflict);
    CHECK_THROWS_EC(interpret("f=fun r:(Int,Int){r}; f(a=1,b=2)"), FunctionNotFound);
    CHECK(interpret("f:(Int,Int)->Int=fun p {1}; f:(x:Int,y:Int)->Int=fun(x,y){2}; "
                    "(f(1,2),f(y=1,x=2))") == "(1, 2)");
}


TEST_CASE( "Aggregate keys and positional callback parameters", "[script][compiler]" )
{
    const auto keyed = ti_struct({ti_key("x", ti_int()), ti_key("y", ti_bool())});
    // Keep the aggregate tag identical so it cannot mask a missing field key.
    auto unnamed = keyed;
    unnamed.subtypes().front().set_key({});
    auto inferred = ti_struct({ti_key("x", ti_unknown()), ti_key("y", ti_bool())});
    CHECK(is_compatible(inferred, keyed));
    CHECK_FALSE(is_compatible(inferred, unnamed));

    const auto callback = [](TypeInfo param) {
        auto sig = std::make_shared<Signature>();
        sig->set_parameter(std::move(param));
        sig->set_return_type(ti_int());
        return TypeInfo{sig};
    };
    const auto named_param = callback(keyed);
    const auto positional_param = callback(unnamed);
    const auto nested = callback(ti_struct({ti_key("arg", TypeInfo(keyed))}));
    const auto nested_unnamed = callback(ti_struct({ti_key("arg", TypeInfo(unnamed))}));
    for (auto mode : {TypeComparison::Compatible, TypeComparison::Declaration}) {
        CHECK_FALSE(compare_types(keyed, unnamed, mode));
        CHECK_FALSE(compare_types(unnamed, keyed, mode));
        CHECK(compare_types(named_param, positional_param, mode));
        CHECK_FALSE(compare_types(nested, nested_unnamed, mode));
    }
    Module module;
    const auto named_index = module.add_type(named_param);
    CHECK(module.add_type(positional_param) != named_index);
}


TEST_CASE( "Named type identity", "[script][compiler]" )
{
    // Distinct declarations can share the same underlying module type.
    Module module;
    const auto index = module.add_type(ti_int64());
    const TypeInfo a{TypeInfo::named, module.symtab().add({intern("A"), Symbol::TypeName, index})};
    const TypeInfo b{TypeInfo::named, module.symtab().add({intern("B"), Symbol::TypeName, index})};
    CHECK_FALSE(is_compatible(a, b));
    CHECK(a != b);
    CHECK((a < b) != (b < a));

    Module other;
    const auto other_index = other.add_type(ti_int64());
    const TypeInfo other_a{TypeInfo::named, other.symtab().add({intern("A"), Symbol::TypeName, other_index})};
    CHECK_FALSE(match_type(a, other_a));

    CHECK_THROWS_EC(interpret("type A = Int; type B = Int; decl f:Int->A; f:Int->B = fun x {1}; f 1"),
                    DeclarationTypeMismatch);
    CHECK(interpret("type A = Int; B = A; decl f:Int->A; f:Int->B = fun x {1}; f 1") == "1");

    // Interning must preserve identity even inside a composite type.
    CHECK(interpret_std("type A = (x:Int,y:Int); type B = (x:Int,y:Int); "
                        "type_index<[A]>() == type_index<[B]>()") == "false");
}


TEST_CASE( "Module type references survive appends", "[script][module]" )
{
    // Recursive type registration holds references to existing types across appends.
    // Invalidating references to previously saved types would lead to invalid memory access.
    Module module;
    const auto index = module.add_type(ti_int());
    const auto& original = module.get_type(index);
    for (unsigned i = 0; i < 128; ++i) {
        module.add_type(ti_struct({ti_key("field" + std::to_string(i), ti_int())}));
        REQUIRE(&module.get_type(index) == &original);
    }
    CHECK(module.num_types() == 129);
}


TEST_CASE( "Stored declarations preserve aggregate defaults", "[script][interpreter]" )
{
    const std::string first = "A = (a:Int,b:Int=1); ";
    const std::string second = "B = (a:Int,b:Int=2); ";
    const std::string required = "C = (a:Int,b:Int); ";
    CHECK(interpret(first + second + "v:B=(a=3); v.b") == "2");
    CHECK(interpret(second + first + "v:A=(a=3); v.b") == "1");
    CHECK(interpret(required + first + "v:A=(a=3); v.b") == "1");
    CHECK_THROWS_EC(interpret(first + required + "v:C=(a=3); v.b"), StructDefaultMissing);

    // Equal defaults still share storage. Complete values ignore construction defaults.
    CHECK(interpret(first + "D = (a:Int,b:Int=1); __module.__n_types") == "1u");
    CHECK(interpret(first + second + "v:A=(a=3); w:B=v; w.b") == "1");
}


TEST_CASE( "Explicit aggregate casts respect field names", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    const std::string row = "Row=(a:Int,b:Int,c:Int=3); ";
    const auto reordered = row + "q=(b=2,a=1,c=4); ";
    for (auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O2}) {
        CAPTURE(flags);
        context().interpreter.configure(flags);

        CHECK(interpret_std("type " + row + "q=(1,2,4); q:Row") == "Row(a=1, b=2, c=4)");
        CHECK_THROWS_EC(interpret_std(row + "q=(1,2); q:Row"), FunctionNotFound);
        CHECK(interpret_std(row + "p:Row=(1,2); p") == "(a=1, b=2, c=3)");

        // A cast never ignores conflicting names. Reconstruct the value to match fields by name,
        // or drop the names to convert by position.
        CHECK_THROWS_EC(interpret_std(reordered + "p:Row=q; p"), FunctionNotFound);
        CHECK_THROWS_EC(interpret_std(reordered + "q:Row"), FunctionNotFound);
        CHECK_THROWS_EC(interpret_std(reordered + "Row q"), FunctionNotFound);
        CHECK(interpret_std(reordered + "(q:(Int,Int,Int)):Row") == "(a=2, b=1, c=4)");
        CHECK(interpret_std(reordered + "p:Row=(a=q.a,b=q.b,c=q.c); p") == "(a=1, b=2, c=4)");
        CHECK(interpret_std(row + "q=(a=1,b=2,c=4); q:Row") == "(a=1, b=2, c=4)");

        // Literals initialize the target by name, unless a name doesn't match.
        CHECK(interpret_std(row + "(c=1,b=2,a=3):Row") == "(a=3, b=2, c=1)");
        CHECK(interpret_std(row + "(b=5,a=6):Row") == "(a=6, b=5, c=3)");
        CHECK_THROWS_EC(interpret_std(row + "(b=1,a=2,d=4):Row"), FunctionNotFound);
        CHECK_THROWS_EC(interpret_std(row + "Row(b=1,a=2,d=4)"), FunctionNotFound);

        // Named types, nested fields, list elements and generic functions
        CHECK_THROWS_EC(interpret_std("type A=(x:Int,y:Int); type B=(y:Int,x:Int); q:A=(1,2); q:B"), FunctionNotFound);
        CHECK(interpret_std("type A=(x:Int,y:Int); type B=(x:Int,y:Int); q:A=(1,2); q:B") == "B(x=1, y=2)");
        CHECK_THROWS_EC(interpret_std("O=(r:(a:Int,b:Int)); q=(r=(b=1,a=2)); q:O"), FunctionNotFound);
        CHECK_THROWS_EC(interpret_std(row + "q=[(b=2,a=1,c=4)]; q:[Row]"), FunctionNotFound);
        const std::string generic = "f=fun<T> x:T { x:(a:Int,b:Int) }; ";
        CHECK(interpret_std(generic + "f (a=1,b=2)") == "(a=1, b=2)");
        CHECK_THROWS_EC(interpret_std(generic + "f (b=1,a=2)"), FunctionNotFound);

        // A user-defined conversion takes care of the names.
        const std::string swap = "instance Cast (b:Int,a:Int) (a:Int,b:Int) { cast = fun x { (a=x.a,b=x.b) } }; ";
        CHECK(interpret_std(swap + "q=(b=1,a=2); q:(a:Int,b:Int)") == "(a=2, b=1)");
        CHECK(interpret_std(swap + "q:(b:Int,a:Int)=(1,2); q:(a:Int,b:Int)") == "(a=2, b=1)");
        CHECK(interpret_std(swap + "((1,2):(b:Int,a:Int)):(a:Int,b:Int)") == "(a=2, b=1)");
        CHECK(interpret_std(swap + generic + "f (b=1,a=2)") == "(a=2, b=1)");
    }
}


TEST_CASE( "Aggregate literals and complete tuple values", "[script][interpreter]" )
{
    const std::string row = "Row=(a:Int,b:Int,c:Int=3); ";
    const auto call = row + "f=fun r:Row {r}; ";
    const std::string complete = "(a=1, b=2, c=3)";
    CHECK(interpret(call + "x=1; y=2; f(x,y)") == complete);
    CHECK(interpret(call + "h=fun(){2}; f(b=h(),a=1)") == complete);
    CHECK(interpret(call + "q=(a=1,b=2,c=3); f q") == complete);
    CHECK(interpret(row + "q:(a:Int,b:Int,c:Int=9)=(1,2,3); p:Row=q; p") == complete);
    CHECK(interpret(row + "g=fun()->Row{(b=2,a=1)}; g()") == complete);

    CHECK(interpret(call + "q=(1,2,3); f q") == complete);
    CHECK(interpret(row + "q=(1,2,3); p:Row=q; p") == complete);
    CHECK(interpret(row + "q=(1,2,3); g=fun()->Row{q}; g()") == complete);
    CHECK(interpret(row + "q=(1,2,4); g=fun()->Row{if false then (1,2) else q}; g()") == "(a=1, b=2, c=4)");
    CHECK_THROWS_EC(interpret("f=fun g:(() -> (a:Int,b:Int)) {g()}; h=fun () {(1,2)}; f h"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("type " + call + "q=(1,2,3); f q"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("type " + row + "q=(1,2,3); g=fun()->Row{q}; g()"), UnexpectedReturnType);
    for (const auto* setup : {"q=(1,2); ", "q=(b=2,a=1,c=3); ", "q=(a=1,b=2); "}) {
        CAPTURE(setup);
        CHECK_THROWS_EC(interpret(call + setup + "f q"), FunctionNotFound);
        CHECK_THROWS_EC(interpret(row + setup + "p:Row=q; p"), FunctionNotFound);
        CHECK_THROWS_EC(interpret(row + setup + "g=fun()->Row{q}; g()"), UnexpectedReturnType);
    }
    CHECK(interpret(call + "h=fun(){(1,2,3)}; f(h())") == complete);
    CHECK_THROWS_EC(interpret("type " + call + "q=(a=1,b=2,c=3); f q"), FunctionNotFound);
    CHECK(interpret("type " + call + "q:Row=(1,2); f q") == "Row" + complete);

    const auto nested = row + "f=fun(p:Row,n:Int){p}; ";
    CHECK(interpret(nested + "f((1,2),4)") == complete);
    CHECK(interpret(nested + "f((b=2,a=1),4)") == complete);
    CHECK(interpret(nested + "q:Row=(1,2); f(q,4)") == complete);
    CHECK(interpret(nested + "q=(1,2,3); f(q,4)") == complete);
    CHECK(interpret(nested + "q=(1,2,3); f(p=q,n=4)") == complete);
    CHECK_THROWS_EC(interpret(nested + "q=((1,2,3),4); f q"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(nested + "q=(p=(1,2,3),n=4); f q"), FunctionNotFound);
    // Branches of an argument must agree before the parameter type is known.
    CHECK(interpret(call + "f(if true then (1,2) else (3,4))") == complete);
    CHECK_THROWS_EC(interpret(call + "q=(a=4,b=5,c=6); f(if false then q else (1,2))"), BranchTypeMismatch);
    CHECK_THROWS_EC(interpret(call + "q=(1,2,3); f(if true then (1,2) else q)"), BranchTypeMismatch);
    CHECK(interpret_std(call + "q=(a=4,b=5,c=6); f(if false then q else (1,2):Row)") == complete);
    CHECK(interpret_std(call + "q=(1,2,3); f(if true then (1,2):Row else q:Row)") == complete);
    CHECK(interpret(row + "q=(1,2,3); p:Row=if true then (1,2) else q; p") == complete);

    const auto list = row + "f=fun rs:[Row]{rs}; ";
    // The same applies to list items.
    CHECK(interpret(list + "f([(1,2),(1,2)])") == "[" + complete + ", " + complete + "]");
    CHECK_THROWS_EC(interpret(list + "q:Row=(1,2); f([q,(1,2)])"), ListElemTypeMismatch);
    CHECK_THROWS_EC(interpret(list + "f([(1,2),(b=2,a=1)])"), ListElemTypeMismatch);
    CHECK(interpret_std(list + "q:Row=(1,2); f([q,(1,2):Row])") == "[" + complete + ", " + complete + "]");
    CHECK_THROWS_EC(interpret(list + "qs=[(1,2,3)]; f qs"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(list + "q=(1,2,3); f([(1,2),q])"), ListElemTypeMismatch);
    CHECK(interpret_std(list + "q=(1,2,3); f([(1,2):Row,q:Row])") == "[" + complete + ", " + complete + "]");
    CHECK(interpret(row + "q=(1,2,3); p:[Row]=[(1,2),q]; p") == "[" + complete + ", " + complete + "]");
    CHECK(interpret(row + "q=(1,2,3); p:[Row]=[q]; p") == "[" + complete + "]");
}


TEST_CASE( "Mismatched argument item is reported at its location", "[script][interpreter]" )
{
    const auto check_error = [](const std::string& source, ErrorCode code, const char* position, const std::string& msg) {
        CAPTURE(source);
        try {
            interpret_std(source);
            FAIL("expected an error");
        } catch (const ScriptError& e) {
            CHECK(e.code() == code);
            CHECK_THAT(e.file(), Catch::Matchers::EndsWith(position));
            CHECK_THAT(e.what(), Catch::Matchers::ContainsSubstring(msg));
        }
    };
    const std::string list_msg = "got String in list of Int64";
    const std::string branch_msg = "expected Int64, got String";
    check_error(R"(f=fun x {x}; f [1,"a"])", ErrorCode::ListElemTypeMismatch, ">:1:19", list_msg);
    check_error(R"(f=fun x:[Int] {x}; f [1,"a"])", ErrorCode::ListElemTypeMismatch, ">:1:25", list_msg);
    check_error(R"([1,"a"] == [1,2])", ErrorCode::ListElemTypeMismatch, ">:1:4", list_msg);
    check_error(R"(f=fun x {x}; f (if true then 1 else "a"))", ErrorCode::BranchTypeMismatch, ">:1:37", branch_msg);
    check_error(R"(f=fun x:Int {x}; f (if true then 1 else "a"))", ErrorCode::BranchTypeMismatch, ">:1:41", branch_msg);
    check_error(R"(if false then 1 if true then "a" else 2)", ErrorCode::BranchTypeMismatch, ">:1:30", branch_msg);
}


TEST_CASE( "Single literal and stored arguments", "[script][interpreter]" )
{
    const std::string f = "f=fun(a:Int,b:Int=2){b}; x=1; ";
    CHECK(interpret(f + "(f(1),f(a=x))") == "(2, 2)");
    CHECK_THROWS_EC(interpret(f + "f x"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(f + "f(x)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(f + "g=fun(){1}; f(g())"), FunctionNotFound);
    CHECK(interpret("f=fun x:Int{x}; y=1; f(y)") == "1");
    CHECK_THROWS_EC(interpret("f=fun(a:Int=1,b:Int=2){b}; q=(); f q"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("x=1; p:(a:Int,b:Int=2)=x; p"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("g=fun x:Int -> (a:Int,b:Int=2){x}; g 1"), UnexpectedReturnType);
    CHECK(interpret("g=fun()->(a:Int,b:Int=2){1}; g()") == "(a=1, b=2)");
    CHECK(interpret("f=fun(x:(a:Int,b:Int=2),y:Int=4){x}; (f(1),f(1,4))") ==
          "((a=1, b=2), (a=1, b=2))");
    CHECK(interpret("p:(x:(a,b:Int=2),y:Int=4)=1; p") == "(x=(a=1, b=2), y=4)");
    CHECK(interpret("p:(xs,n:Int=2)=[1,2]; p") == "(xs=[1, 2], n=2)");
    CHECK_THROWS_EC(interpret("enter=fun(x:Int,y:Int=2){y}; leave=fun z:Int{z;()}; a=3; with a {7}"),
                    FunctionNotFound);
    CHECK(interpret_std("[3,1,2].sort_by") == "[1, 2, 3]");
    CHECK_THROWS_EC(interpret_std("xs=[3,1,2]; xs.sort_by"), FunctionNotFound);
    CHECK(interpret_std("xs=[3,1,2]; sort_by(xs=xs)") == "[1, 2, 3]");
    CHECK(interpret_std("xs=[3,1,2]; sort_by(xs,lt)") == "[1, 2, 3]");
}


TEST_CASE( "Field metadata belongs to the enclosing declaration", "[script][interpreter]" )
{
    const auto check_result = [](const std::string& input, const TypeInfo& expected, std::string_view value) {
        INFO(input);
        auto& ctx = context();
        auto result = ctx.interpreter.eval(input, false);
        CHECK(result.type_info() == expected);
        CHECK(dump_to_string(result) == value);
        result.decref();
        ctx.clear();
    };

    // Type equality checks the default as well as the field name.
    check_result("f=fun(a:Int,b:Int,c:Int=3){(a,b,c)}; f(1,2)",
                 ti_tuple(ti_int(), ti_int(), ti_int()), "(1, 2, 3)");
    check_result("f=fun(a:Int,b:Int,c:Int=3){(a=a,b=b,c=c)}; f(1,2)",
                 ti_struct({ti_key("a", ti_int()), ti_key("b", ti_int()), ti_key("c", ti_int())}),
                 "(a=1, b=2, c=3)");
    check_result("seed=fun(){7}; f=fun(a:Int=seed()){a}; f()", ti_int(), "7");
    check_result("p:(x:Int=3)=(); p.x", ti_int(), "3");

    // Reading p removes its outer key, retaining the layout and default inside p.
    auto& ctx = context();
    auto result = ctx.interpreter.eval("h=fun(p:(x:Int,y:Int=2),n:Int){(p,n)}; h((x=1),3)", false);
    CHECK(dump_to_string(result) == "((x=1, y=2), 3)");
    CHECK(dump_to_string(result.type_info()) == "((x: Int64, y: Int64 = 2), Int64)");
    result.decref();
    ctx.clear();

    // Repeated calls still use the original parameter names and defaults.
    CHECK(interpret("f=fun(a:Int,b:Int=2){(a,b)}; (f(1,4),f(a=3))") == "((1, 4), (3, 2))");
    CHECK(interpret("f=fun(a:Int,b:Int=2){fun(){(a,b)}}; f(1)()") == "(1, 2)");

    // Reading the result of h cannot add field names or defaults.
    CHECK_THROWS_EC(interpret("h=fun(x:Int,y:Int){(x,y)}; p:(a:Int,b:Int,c:Int=3)=h(1,2); p"),
                    FunctionNotFound);
}


TEST_CASE( "Struct initializers and complete struct values", "[script][interpreter]" )
{
    const std::string f = "f = fun(a:Int, b:Int=2) { (a,b) }; ";
    // Only the initializer can reorder fields and supply defaults.
    CHECK(interpret(f + "f(b=3, a=1)") == "(1, 3)");
    CHECK(interpret(f + "f(a=1)") == "(1, 2)");
    CHECK(interpret(f + "p=(a=1, b=3); f p") == "(1, 3)");
    CHECK_THROWS_EC(interpret(f + "p=(b=2, a=1); f p"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(f + "p=(a=1); f p"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(f + "p=fun(){ (a=1) }; f(p())"), FunctionNotFound);

    // Check each field's own expression, even inside another initializer.
    const std::string nested = "f = fun<T>(p:(a:T, b:T=2), c:T) { p.b }; ";
    CHECK(interpret(nested + "f(c=3, p=(a=1))") == "2");
    CHECK(interpret(nested + "f((b=4, a=1), 3)") == "4");
    CHECK_THROWS_EC(interpret(nested + "q=(a=1); f(c=3, p=q)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(nested + "q=(b=4, a=1); f(q, 3)"), FunctionNotFound);

    // Only the literal exposes its nested expressions for contextual initialization.
    CHECK(interpret(nested + "f((1,4), 3)") == "4");
    CHECK_THROWS_EC(interpret(nested + "q=((1,2,3),4); f q"), FunctionNotFound);
    CHECK_THROWS_EC(interpret(nested + "q=(p=(1,4), c=3); f q"), FunctionNotFound);

    const std::string named = "type Num=Int; f=fun(p:Num,c:Int){c}; ";
    CHECK(interpret(named + "f(p=1,c=3)") == "3");
    CHECK_THROWS_EC(interpret(named + "q=(p=1,c=3); f q"), FunctionNotFound);

    // Every branch or element must be able to construct the expected layout.
    CHECK(interpret(f + "f(if true then (a=1) else (a=3))") == "(1, 2)");
    CHECK_THROWS_EC(interpret(f + "q=(a=3); f(if true then (a=1) else q)"), FunctionNotFound);
    const std::string rows = "f=fun p:[(a:Int,b:Int)] {p}; ";
    CHECK(interpret(rows + "f([(b=3,a=1)])") == "[(a=1, b=3)]");
    CHECK_THROWS_EC(interpret(rows + "q=(b=2,a=1); f([(b=3,a=1),q])"), FunctionNotFound);

    const std::string defaults = "f=fun(p:(a:Int=1), b:Int){b}; ";
    CHECK(interpret(defaults + "f(p=(), b=2)") == "2");
    CHECK_THROWS_EC(interpret(defaults + "q=(p=(), b=2); f q"), FunctionNotFound);
}


TEST_CASE( "User-defined types: struct member access", "[script][interpreter]" )
{
    const std::string my_struct = "type MyStruct = (name:String, age:Int); ";  // named struct
    CHECK(interpret(R"( (name="hello", age=42, valid=true).age )") == "42");
    CHECK(interpret(my_struct + R"( a:MyStruct = (name="hello", age=42); a.name; a.age)") == R"("hello";42)");
    CHECK(interpret(R"(a = (name="hello", age=42, valid=true); a.name; a.age; a.valid)") == R"("hello";42;true)");
    CHECK(interpret(my_struct + R"(f = fun a:MyStruct { a.name }; f (name="hello", age=42))") == R"("hello")");
    CHECK(interpret(R"(type Rec=(x:String, y:Int); f=fun a:Rec { a.x }; r:Rec=(x="x",y=3); f r)") == R"("x")");
    CHECK(interpret("x:(field:Int) = (field=2); field = 3; x.field; field") == "2;3");
    CHECK(interpret("x:(field:Int) = (field=2); { field = 3; x.field; field }") == "2;3");
    CHECK(interpret("field = 3; { x:(field:Int) = (field=2); x.field; field }") == "2;3");
    // struct as member of a struct
    CHECK(interpret_std("type Rec2=(x:String, y:Int, z:(a:Int32, b:Int32)); "
                        R"(r:Rec2 = (x="x",y=2,z=(a=3d,b=4d)); __module.__n_types; r.y; r.z.a)") == "1u;2;3d");
    CHECK(interpret_std("type Rec1=(a:Int32, b:Int32); type Rec2=(x:String, y:Int, z:Rec1); "
                        R"(r:Rec2 = (x="x",y=2,z=(a=3d,b=4d)); __module.__n_types; r.y; r.z.a)") == "2u;2;3d");
    // member access doesn't collide when same member name is used in multiple struct types
    CHECK(interpret("size1 = (rows=25, cols=80); size1.cols; size2 = (cols=90, rows=10); size2.cols; size1.rows") == "80;90;25");
    // member access doesn't collide with functions/variables of the same name, unless the take the same struct argument
    CHECK(interpret_std("x:(field:Int) = (field=2); field = fun a:Int->Int { a*a }; x.field; field 12") == "2;144");
    CHECK_THROWS_EC(interpret_std("type S = (field:Int); x:S = (field=2); field = fun s:S->Int { 3 }; x.field"), FunctionConflict);
}


TEST_CASE( "User-defined types: struct defaults across modules", "[script][interpreter]" )
{
    Context& ctx = context();
    auto& module_manager = ctx.interpreter.module_manager();
    const auto mod_types = module_manager.make_module("mod_types");
    mod_types->import_module("builtin");

    TypedValue result = ctx.interpreter.eval(mod_types,
            "type MySlice = (start:Int=0, stop:Int=-1, step:Int=1)");
    result.decref();

    const auto mod_usage = module_manager.make_module("mod_usage");
    mod_usage->add_imported_module(mod_types);

    result = ctx.interpreter.eval(mod_usage, "a:MySlice = (); a");
    CHECK(dump_to_string(result) == "MySlice(start=0, stop=-1, step=1)");
    result.decref();

    result = ctx.interpreter.eval(mod_usage, "b:MySlice = (start=10); b");
    CHECK(dump_to_string(result) == "MySlice(start=10, stop=-1, step=1)");
    result.decref();

    ctx.clear();
}


TEST_CASE( "Blocks", "[script][interpreter]" )
{
    // blocks are evaluated and return a value
    CHECK(interpret("{}") == "()");  // empty block (has Void type)
    CHECK(interpret("{{}}") == "()");  // empty block in an empty block
    CHECK(interpret("{};{};{}") == "()");  // three empty blocks, invoking () value is NOOP
    CHECK(interpret_std("{1+2}") == "3"); // non-empty
    CHECK(interpret_std("{{{1+2}}}") == "3"); // three wrapped blocks, each returns the result of the inner one
    CHECK(interpret_std("{1+2;4;{}}") == "3;4;()");  // {} as the last statement changes result to Void, intermediate results are invoked
    CHECK(interpret("[{42}, {7}]") == "[42, 7]");
    CHECK(interpret_std("x=4; b = 3 + {x+1}; b") == "8");
    CHECK(interpret_std("f = fun () -> Int { { true; 41 } + 1 }; f()") == "true;42");
    CHECK(interpret_std("block1 = { c = add (1, 2); c }; block1; block1()") == "3;3");
    CHECK(interpret_std("block2 = { c = add (1, 2) }; block2; block2()") == "()");
    CHECK(interpret("{ 42; unused = 0 }") == "42");  // trailing declaration

    // Blocks can be assigned to a name, using the name calls the block implicitly (it's not same as a nullary function)
    CHECK(interpret("a = {}; a") == "()");
    CHECK(interpret_std("b = {1+2}; b") == "3");
    CHECK(interpret("b = { a = 1; a }; b") == "1");
    CHECK(interpret_std("b:Int = {1+2}; b") == "3");
    CHECK(interpret("f = { fun x:Int { x } }; f") == "<lambda_0> Int64 -> Int64");
    CHECK(interpret("f = { fun x:Int { x } }; f 7") == "7");
    CHECK(interpret("wrapped = { fun x:Int { x } }; wrapped; wrapped 7") == "<lambda_0> Int64 -> Int64;7");
    CHECK_THROWS_EC(interpret("wrapped = { fun x:Int { x } }; wrapped ()"), FunctionNotFound);
    CHECK(interpret("multiwrap = {{{ fun() { 1 } }}}; multiwrap; multiwrap ()") == "<lambda_0> () -> Int64;1");
    CHECK_THROWS_EC(interpret("multiwrap = {{{ fun() { 1 } }}}; multiwrap ()()"), FunctionNotFound);
    CHECK(interpret("valwrap = {{{ 22 }}}; valwrap; valwrap()") == "22;22");
    CHECK_THROWS_EC(interpret("valwrap = {{{ 22 }}}; valwrap()()"), FunctionNotFound);

    // Blocks can be declared a type, which is checked against what type the block produces
    CHECK(interpret("decl n:Int; n={7}; n") == "7");
    CHECK(interpret("decl n:Int; n={{{7}}}; n") == "7");
    CHECK(interpret("id:Int->Int = { fun x:Int { x } }; id 42") == "42");
    CHECK(interpret("decl id:Int->Int; id={ fun x:Int { x } }; id 42") == "42");
    CHECK(interpret("decl id:Int->Int; id={{ fun x:Int { x } }}; id 42") == "42");
    CHECK(interpret("base:Int->Bool = fun x:Int { false }; base:Int->Int = fun x:Int { x }; "
                    "id1:Int->Int = { base }; "
                    "id2:Int->Bool = { with null { base } }; id1 41; id2 42") == "41;false");
    CHECK(interpret("id:Int->Int = { if true then fun x { x } else fun x { 0 } }; id 42") == "42");
    CHECK(interpret("make = fun ()->(Int->Int) { fun x:Int { x } }; "
                    "id:Int->Int = { make() }; id 42") == "42");
    CHECK(interpret("base = { fun x:Int { x } }; id:Int->Int = { base }; id 42") == "42");
    CHECK_THROWS_EC(interpret("f:Int->Int = { 42 }; f 7"), DefinitionTypeMismatch);
    CHECK(interpret("f:Int->Int = fun x:Int { 42 }; f 7") == "42");
    CHECK_THROWS_EC(interpret("f:Int->Int = { __noop() }; f 7"), IntrinsicsFunctionError);
    CHECK(interpret("make=fun x:Int { { local=x; fun () { local } } }; make 17 ()") == "17");
    CHECK_THROWS_EC(interpret("f=fun ()->Int { { fun () { 1 } } }; f()"), DeclarationTypeMismatch);
    CHECK(interpret("f : ()->Int = { fun () { 1 } }; f;f()") == "<lambda_0> () -> Int64;1");
    CHECK(interpret("f : Void->Int = {{{{ fun () { 1 } }}}}; f;f()") == "<lambda_0> () -> Int64;1");
    CHECK(interpret("f=fun ()->()->Int {{{{ fun () { 1 } }}}}; f;f();f()()") == "f () -> () -> Int64;<lambda_0> () -> Int64;1");

    // Blocks introduce a lexical scope
    CHECK(interpret("__n_frames(); { { __n_frames() } }") == "1u;3u");
    CHECK(interpret("x=1; { x=2; { x=3; x }; x }; x") == "3;2;1");
    CHECK_THROWS_EC(interpret("{ block_local=1; block_local };\nblock_local"), UndefinedName, "", ":2:1");
    CHECK_THROWS_EC(interpret("{ {\n  missing\n} }"), UndefinedName, "", ":2:3");

    // A closure escaping a block retains the local it references.
    CHECK(interpret_std("make=fun x:Int { { local=x; fun y:Int { local+y } } }; "
                        "add=make 40; add 2") == "42");
    CHECK(interpret("make=fun<T> x:T { { local=x; fun ignored:T { local } } }; "
                    "make 42 1; make true false") == "42;true");
    CHECK(interpret("make=fun<T> x:T { use=fun cb:(Void->T) { cb() }; "
                     "use { local=x; fun { local } } }; "
                     R"(make 42; make "text")") == R"(42;"text")");
}


TEST_CASE( "Functions and lambdas", "[script][interpreter]" )
{
    const auto def_main ="main = fun args:[String] -> Void {}; "s;
    CHECK(interpret_std(def_main + "main [\"arg\"]") == "()");
    CHECK(interpret_std(def_main + "main") == "main [String] -> ()");  // returns the function

    // returned lambda
    CHECK(interpret_std("fun x:Int->Int { x + 1 }") == "<lambda_0> Int64 -> Int64");  // non-generic is fine
    CHECK(interpret_std("fun x { x + 1 }") == "<lambda_0> Int64 -> Int64");   // also fine, function type deduced from `1` (Int) and `add: (Int, Int) -> Int`
    CHECK_THROWS_EC(interpret_std("fun x { x }"), UnexpectedGenericFunction);  // generic lambda must be either assigned or resolved by calling
    CHECK(interpret("f=fun a { fun b {a,b} }; f 2 4") == "(2, 4)");

    // immediately called lambda
    CHECK(interpret_std("fun x:Int {x+1} 2") == "3");
    CHECK(interpret_std("fun x {x+1} 2") == "3");  // generic lambda
    CHECK(interpret_std("b = 3 + fun x {2*x} 2; b") == "7");
    CHECK(interpret("(fun{ fun{ 99; 42 } })()()") == "99;42");
    CHECK(interpret_std("((fun(){42}):(Void->Int))()") == "42");

    // generic function in local scope
    CHECK(interpret("outer = fun y { inner = fun x { x;y }; inner 3 }; outer 2") == "3;2");
    CHECK(interpret_std("outer = fun y { inner = fun x { x+1 }; inner y }; outer 2") == "3");

    // argument propagation:
    CHECK(interpret_std("f = fun a:Int { fun b:Int { a+b } }; f 1 2") == "3");  //  `f` returns a function which consumes the second arg
    CHECK(interpret_std("f = fun a:Int { fun b:Int { fun c:Int { a+b+c } } }; f 1 2 3") == "6");
    CHECK(interpret("id=fun x {x}; f=fun a:Int {a}; g=fun a:Int {7}; (if true then id f else id g) 42") == "42");
    CHECK(interpret_std("{ fun x:Int {x*2} } 3") == "6");  // lambda propagates through wrapped blocks and is then called
    CHECK(interpret_std("{{{ fun x:Int {x*2} }}} 3") == "6");  // lambda propagates through wrapped blocks and is then called

    // A definition delays the call and retains its specialized result type.
    CHECK(interpret("id=fun x {x}; pair=id (1,true); pair") == "(1, true)");
    CHECK(interpret("f=fun a:Int { {fun b:Bool { (a,b) }} }; pair=f 1 true; pair") == "(1, true)");

    // closure: inner function uses outer function's parameter
    CHECK(interpret_std("f = fun (a:Int, b:Int, c:Int) { "
                        "w=fun c1:Int {a / b - c1}; w c }; f (10, 2, 3)") == "2");
    CHECK(interpret("make=fun x:Int { fun { x } }; make 17 ()") == "17");
    CHECK(interpret("make=fun x:String { { fun{x} } }; make \"payload\" ()") == R"("payload")");
    // closure: outer closure used by inner function
    CHECK(interpret_std("f = fun (a:Int, b:Int, c:Int) { "
                        "g=fun c1:Int {a * b - c1}; "
                        "h=fun c1:Int {g c1}; "
                        "h c }; f (4, 2, 3)") == "5");
    CHECK(interpret("use=fun x:Int { (fun y:Int { (x,y) }) 7 }; use 42") == "(42, 7)");
    CHECK(interpret("apply=fun f:(Int->Int) { f 1 }; "
                    "outer=fun x:Int { g=fun y:Int { x }; fun z:Int { apply g } }; outer 42 0") == "42");
    CHECK(interpret("outer=fun x:Int { t={ 11; x }; fun ignored:Int { 22; t } }; outer 42 0") == "22;11;42");
    CHECK(interpret("outer=fun x:Int { g:Int->Int=fun n { x }; g:Bool->Int=fun b { x; 7 }; "
                    "next=fun z:Int { (g z, g true) }; next 0 }; outer 42") == "42;(42, 7)");
    CHECK(interpret("outer=fun x:Int { f=fun<T> y:Int->TypeIndex { x; __type_index<T> }; "
                    "use=fun z:Int { (f<Int> z, f<Byte> z) }; use 0 }; outer 42")
          == "42;42;(<type_index:0/11>, <type_index:0/2>)");
    CHECK(interpret("outer=fun x:Int { t={ 11; x }; fun ignored:Int { 22; fun{ 33; t } } }; "
                    "outer 42 0 ()") == "22;33;11;42");
    CHECK(interpret_std("f = fun (a:Int, b:Int, c:Int) { "
                        "u=fun b2:Int {a + b2}; v=fun c2:Int {c2 + b}; "
                        "w=fun (b1:Int, c1:Int) {a + u b1 + v c1}; "
                        "w (b, c) }; f (1, 2, 3)") == "9");

    CHECK(interpret_std("outer = fun y:Int {"
                        "inner = fun x:Int { x + y }; inner y "
                        "}; outer 2") == "4");
    CHECK(interpret_std("outer = fun y:Int { alias = y; alias }; outer 2") == "2");
    CHECK(interpret_std("outer = fun y:Int {"
                        "  inner = fun x:Int { x + y };"
                        "  alias = inner; alias y "
                        "}; outer 2") == "4");
    CHECK(interpret_std("outer = fun y:Int {"
                        "  inner = fun x:Int { x + y };"
                        "  alias = inner y; alias "
                        "}; outer 2") == "4");
    CHECK(interpret_std("outer = fun y {"
                        "  inner = fun x:Int { x + y };"
                        "  wrapped = fun x:Int { inner x };"
                        "  wrapped y "
                        "}; outer 2") == "4");
    CHECK(interpret_std("outer = fun y {"
                        "  inner = fun x:Int { x ; y };"
                        "  wrapped = fun x:Int { inner x };"
                        "  wrapped y:Int "
                        "}; outer 2d; outer 2l") == "2;2d;2;2");
    CHECK(interpret_std("outer = fun y {"
                        "  inner = fun x:Int { in2 = fun z:Int{ x + z }; in2 y };"
                        "  wrapped = fun x:Int { inner x }; wrapped y"
                        "}; outer 2") == "4");

    // closure: nonlocal captures
    CHECK(interpret("f = fun x:Int { c = { y = x }; c }; f 7") == "()");
    CHECK(interpret("f = fun x:Int { c = { y = x; y }; c }; f 7") == "7");
    CHECK(interpret("f = fun x:Int { c = { { y = x; y } }; c }; f 7") == "7");
    CHECK(interpret("f = fun x:Int { g = { { x } }; h = fun b:Int { g }; h 99 }; f 7") == "7");
    CHECK(interpret("mk = fun x:Int { fun k:Int { x } }; "
                    "a = fun b:Bool { if b then (mk 7) else (mk 9) }; "
                    "a true 42; a false 42") == "7;9");
    CHECK(interpret("use=fun cb:(Void->Int) { cb() }; "
                    "outer=fun cb:(Void->Int) { fun ignored:Int { use cb } }; outer (fun{42}) 0") == "42");

    // closure: fully generic
    CHECK(interpret("outer = fun y { inner = fun x { x }; inner y }; outer 2") == "2");
    CHECK(interpret_std("outer = fun y { inner = fun x { x + y }; inner 3 * inner y }; outer 2") == "20");
    CHECK(interpret_std("outer = fun y {"
                        "  inner = fun x { x + y };"
                        "  wrapped = fun x { inner x };"
                        "  wrapped y "
                        "}; outer 2") == "4");

    // multiple specializations
    // * each specialization is generated only once
    CHECK(interpret_std("outer = fun<T> y:T { inner = fun<U> x:U { x + y:U }; inner 3 + inner 4 }; "
                        "outer 1; outer 2; __module.__n_fn") == "9;11;5u");
    // * casts on the results of inner calls share one specialization per U and outer scope
    CHECK(interpret_std("outer = fun<T> y:T { inner = fun<U> x:U { x + y:U }; "
                        "(inner 3):T + (inner 4l):T + (inner 5d):T }; "
                        "outer 2d; outer 3l; outer 4h; __module.__n_fn") == "18d;21;24h;12u");
    // * specializations with different types from the same template
    CHECK(interpret_std("outer = fun<T> y:T { inner = fun<U> x:U { x + y:U }; inner 3 + (inner 4d):T }; outer 2") == "11");  // outer is actually deduced to Int32 -> Int32, because Add is defined only for same types
    CHECK(interpret_std("outer = fun<T> y:T { inner = fun<U> x:U { x + y:U }; (inner 3d):T + (inner 4l):T }; outer 2d; outer 3l") == "11d;13");
    CHECK(interpret("l0=fun a { l1b=fun b { a;b };"
                    " l1=fun b { l2=fun c { l3=fun d { a;b;c; l1b 42u; l1b d }; l3 b}; l2 a };"
                    " wrapped = fun x { l1b 'x'; l1 x }; wrapped a }; l0 2") == "2;'x';2;2;2;2;42u;2;2");

    // function as parameter
    // Callback arguments and invocation
    CHECK(interpret("ignore=fun cb:(Void->Int) { 1 }; ignore (fun { 99; 42 })") == "1");
    CHECK(interpret("ignore=fun cb:(Void->Int) { 1 }; ignore { 11; fun { 99; 42 } }") == "11;1");
    CHECK_THROWS_EC(interpret("ignore=fun cb:(Void->Int) { 1 }; ignore { 99; 42 }"), FunctionNotFound);
    CHECK(interpret("use=fun cb:(Void->Int) { cb() }; use { fun { 99; 42 } }") == "99;42");
    CHECK(interpret("use=fun cb:(Void->Int) { cb(); cb() }; use (fun { 99; 42 })") == "99;42;99;42");

    // Callback with Void parameter
    CHECK(interpret("use=fun cb:(Void->Void) { cb() }; f = fun{11;()}; use f") == "11;()");
    CHECK(interpret_std("f=fun cb:(Void->Int) { cb() }; f zero") == "0");
    CHECK(interpret_std("f=fun n:Int { n }; f(zero())") == "0");
    CHECK(interpret_std("f=fun (n:Int, x:Int) { n+x }; f({1}, fun{2}())") == "3");
    CHECK(interpret_std("f=fun (n:Int, x:Int) { n+x }; f(1:Int, ((zero()):Int))") == "1");

    // Callback results and forwarding
    CHECK(interpret("seed=fun { 99; 42 }; use=fun cb:(Void->Int) { cb() }; use (fun { seed() })") == "99;42");
    CHECK(interpret("relay=fun cb:(Void->Int)->(Void->Int) { cb }; relay (fun{42}) ()") == "42");
    CHECK(interpret_std("f=fun n:Int { fun cb:(Void->Int) { cb() } }; f 42 zero") == "0");

    // Generic callback result types
    CHECK(interpret_std("use=fun<T> (cb:(Void->T), x:T) { cb() }; "
                        "use (zero, 1); use (zero, 1b)") == "0;0b");

    // Function values stored in aggregates
    CHECK(interpret_std("use=fun cb:(Void->Int) { cb() }; xs=[fun{42}]; use (head xs)") == "42");
    CHECK(interpret("((cb=fun{42}).cb)()") == "42");

    // Callback parameters match by position, including when both signatures name them.
    CHECK(interpret("apply = fun<T,U> (f:((left:T, right:U)->U), x:T, y:U) { f(x, y) }; "
                    "apply (fun (right, left) { left }, true, 42)") == "42");
    CHECK(interpret("make: Void -> ((Int, Bool)->Bool) = fun Void -> ((x:Int, y:Bool)->Bool) { "
                    "fun (i:Int, value:Bool) { value } }; "
                    "make () (1, true)") == "true");
    CHECK(interpret("A = (x:Int, y:Bool)->Bool; B = (i:Int, v:Bool)->Bool; "
                    "apply = fun f:B { f(v=true, i=1) }; apply (fun (j:Int, k:Bool) { k })") == "true");
    CHECK_THROWS_EC(interpret("apply = fun f:((Int, Bool)->Bool) { f(1, true) }; "
                              "apply (fun (b:Bool, i:Int) { b })"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("apply = fun f:((Int, Bool)->Bool) { f(1, true) }; "
                              "apply (fun (i:Int, b:Bool, c:Bool) { b })"), FunctionNotFound);
    CHECK(interpret("call = fun (f:(Int->Int), x:Int) -> Int { f x }; ident = fun a:Int -> Int { a }; call (ident, 42)") == "42");  // non-generic
    CHECK(interpret("call = fun<X,Y> (f:(X->Y), x:X) -> Y { f x }; ident = fun<A> a:A -> A { a }; call (ident, 42)") == "42");  // generic, explicitly-typed
    CHECK(interpret("call = fun<X,Y> (f:(X->Y), x:X) -> Y { f x }; ident = fun a { a }; call (ident, 42)") == "42");
    CHECK(interpret("call = fun (f, x) { f x }; ident = fun a { a }; call (ident, 42)") == "42");
    CHECK(interpret_std("call = fun<X,Y> (f:(X->Y), x:X) -> Y { f x }; call (add, (1, 2))") == "3");
    const std::string my_foldr_anon_par = "my_foldr = fun<T,U> (f:((T,U)->U), z:U, xs:[T]) -> U { if xs.is_empty then z else f(xs.head, my_foldr(f, z, xs.tail)) }; ";
    const std::string my_foldr_named_par = "my_foldr = fun<T,U> (f:((x:T, acc:U)->U), z:U, xs:[T]) -> U { if xs.is_empty then z else f(xs.head, my_foldr(f, z, xs.tail)) }; ";
    CHECK(interpret_std(my_foldr_anon_par + "my_foldr (add, 0, [1,2,3])") == "6");
    CHECK(interpret_std(my_foldr_named_par + "my_foldr (add, 0, [1,2,3])") == "6");
    // Fresh type variables at each callback use resolve to the same specialization.
    CHECK(interpret_std("apply = fun<A,B> (x:A, f:(A->B)) { f x }; "
                        "apply (1, succ); apply (2, succ); __module.__n_fn") == "2;3;4u");
    // Two occurrences of the same generic callback can have different instantiations.
    // (covers AST Reference::inferred_type_args)
    CHECK(interpret_std("apply = fun<A,B,C,D> (x:A, y:B, f:(A->C), g:(B->D)) { (f x, g y) }; "
                        "apply (1, 2uh, succ, succ)") == "(2, 3uh)");
    CHECK(interpret_std("apply = fun<A,B,C,D> (f:(A->C), g:(B->D), x:A, y:B) { (f x, g y) }; "
                        "apply (succ, succ, 1, 2uh)") == "(2, 3uh)");

    CHECK(interpret("f = fun<T,U> (a:T, b:U) -> U { b }; f (b=2uh, a=1)") == "2uh");
    CHECK(interpret("id = fun<T> x:T -> T { x }; ((id id) 42, (id id) 7uh)") == "(42, 7uh)");
    // Each callback contributes a concrete constraint to the other.
    CHECK(interpret("both = fun<A,B> (f:(A->B), g:(B->A)) { 0 }; "
                    "k = fun<T> x:T -> Int { 3 }; ok = fun<U> x:U -> Bool { true }; both (k, ok)") == "0");
    // A nested callback has independent input variables and a shared capture.
    CHECK(interpret("apply = fun<A,B,C,D> (x:A, y:B, f:(A->C), g:(B->D)) { (f x, g y) }; "
                    "use = fun<T> z:T { cap = fun<U> x:U -> T { z }; apply (1, 2uh, cap, cap) }; "
                    "(use 1b, use 2uh)") == "((1b, 1b), (2uh, 2uh))");

    // "Funarg problem" (upwards)
    auto def_succ = "succ = fun Int->Int { __value 1 .__load_static; __add 0x99 }; "s;
    auto def_compose = " compose = fun (f, g) { fun x { f (g x) } }; "s;
    auto def_succ_compose = def_succ + def_compose;
    CHECK(interpret(def_succ_compose + "plustwo = compose (succ, succ); plustwo 42") == "44");
    CHECK(interpret(def_succ_compose + "plustwo = {compose (succ, succ)}; plustwo 42") == "44");
    CHECK(interpret(def_succ_compose + "plustwo = compose (succ, succ); plusfour = compose (plustwo, plustwo);  plustwo 42; plusfour 42") == "44;46");
    // compose generic functions
    CHECK(interpret("call = fun<X,Y> f:(X->Y) -> (X->Y) { fun x:X { f x } }; ident = fun<T> y:T -> T { y }; same={call ident}; same 42") == "42");
    CHECK(interpret("call = fun<X,Y> f:(X->Y) { fun x:X { f x } }; ident = fun y { y }; same={call ident}; same 42") == "42");
    CHECK(interpret("call = fun<X,Y> f:(X->Y) { fun x { f x } }; ident = fun y { y }; same={call ident}; same 42") == "42");
    CHECK(interpret("call = fun<X,Y> f:(X->Y) { fun x { f x } }; ident = fun y { y }; same = call ident; same 42") == "42");
    CHECK(interpret("call = fun f { fun x { f x } }; ident = fun y { y }; same={call ident}; same 42") == "42");

    CHECK(interpret_std("compose = fun<X,Y,Z> (f:(Y->Z), g:(X->Y)) -> (X->Z) { fun x:X -> Z { f (g x) } }; same = {compose (pred, succ)}; same 42") == "42");
    CHECK(interpret_std("compose = fun<X,Y,Z> (f:(Y->Z), g:(X->Y)) -> (X->Z) { fun x:X -> Z { f (g x) } }; same = compose (pred, succ); same 42") == "42");
    auto def_same = def_compose + "same = compose (pred, succ); ";
    CHECK(interpret_std(def_same + "(same 42, same 7uh)") == "(42, 7uh)");
    CHECK(interpret_std(def_same + "pair = fun x { (same x, same 7uh) }; (pair 42, pair 3b)")
          == "((42, 7uh), (3b, 7uh))");
    CHECK_THROWS_EC(interpret_std(def_same + "pair = fun<T> x:T -> (T,T) { (same x, same 7uh) }; pair 42"),
                    UnexpectedReturnType);
    auto def_pair = def_same + "pair = fun x { (same x, same 7uh) }; ";
    CHECK(interpret_std(def_pair + "f:<T> T -> (T,UInt16) = fun x { pair x }; (f 42, f 3b)")
          == "((42, 7uh), (3b, 7uh))");
    CHECK_THROWS_EC(interpret_std(def_pair + "f = fun<T> x:T -> (T,Int) { pair x }; f 3uh"),
                    UnexpectedReturnType);

    // The return type propagates from inside out
    CHECK(interpret_std("test = fun<T> a:[T] -> [T] { if a.is_empty then [] else [a!-1]+[] } ; test [1,2,3]") == "[3]");
    CHECK(interpret_std("test = fun<T> a:[T] { if a.is_empty then [] else [a!-1]+[] } ; test [1,2,3]") == "[3]");
    CHECK(interpret_std("test = fun<T> a:[T] { if a.is_empty then [] else []+[a!-1] } ; test [1,2,3]") == "[3]");
    CHECK(interpret_std("test = fun<T> a:[T] { if !(a.is_empty) then [a!-1]+[] else [] } ; test [1,2,3]") == "[3]");

    // A closure owns its captured values: executing it lends them to the callee, freeing it releases them
    const auto def_capture = R"(f = fun x:String { fun y:Int { (x, y) } }; )"s;
    CHECK(interpret(def_capture + "app = fun g:(Int -> (String, Int)) { (g 1, g 2, g 3, g 4) }; app (f \"a\")")
          == R"((("a", 1), ("a", 2), ("a", 3), ("a", 4)))");  // executed repeatedly
    CHECK(interpret(def_capture + "ign = fun g:(Int -> (String, Int)) { 1 }; ign (f \"a\")") == "1");  // never executed
    CHECK(interpret(def_capture + "once = fun g:(Int -> (String, Int)) { g 1 }; once (f \"a\")") == R"(("a", 1))");
}


TEST_CASE( "Function parameters", "[script][interpreter]" )
{
    CHECK(interpret("a=1; f=fun a { a }; f 2") == "2");
    CHECK(interpret("a=1; f=fun b { a }; f 2") == "1");
    CHECK(interpret("f=fun (a,b) { a }; f (1,2)") == "1");
    CHECK_THROWS_EC(interpret("f=fun a,b { a }; f (1,2)"), ParseError);  // parens around tuple param are required
    CHECK_THROWS_EC(interpret("f=fun (a,b) { a }; f 2"), FunctionNotFound);
    CHECK(interpret("f=fun a:[Int] { a }; f [2]") == "[2]");
    CHECK(interpret("f=fun a:(x:Int,y:Float) { a.y }; f (1, 2.0)") == "2.0");
    CHECK_THROWS_EC(interpret("f=fun (a,b) { a }; f 2,3"), FunctionNotFound);  // call has higher precedence than comma
    CHECK(interpret("f=fun (c:(a:Int,b:Int),d) { d }; f ((2,3),4)") == "4");
    CHECK(interpret("f=fun (c:(a:Int,b:Int),d) { c.a }; f ((2,3),4)") == "2");
    CHECK(interpret("f=fun (c:(a:Int,b:Int),d) { c }; f ((2,3),4)") == "(a=2, b=3)");
    CHECK(interpret("f=fun a:((a:Int,b:Int),Int) { a }; f ((2,3),4)") == "((a=2, b=3), 4)");
    CHECK(interpret("f=fun (c:(a,b),d) { d }; f ((2,3),4)") == "4");
    CHECK(interpret("f=fun (c:(a,b),d) { c.a }; f ((2,3),4)") == "2");
    // Void param
    CHECK(interpret("a=1; f={ a }; f") == "1");  // block doesnt require calling with `()` arg
    CHECK(interpret("a=1; f=fun Void { a }; f()") == "1");  // nullary function does require it
    CHECK(interpret("a=1; f=fun () { a }; f()") == "1");
    CHECK(interpret("a=1; f=fun { a }; f()") == "1");
    CHECK(interpret("a=1; f=fun(Void){a}; f()") == "1");

    // Function parameters with defaults
    const std::string f_defs = R"(f = fun (a:Int=1, b:Int=2) -> Int { a+b };)";
    CHECK(interpret_std(f_defs + " f()") == "3");
    CHECK(interpret_std(f_defs + " f(a=10)") == "12");
    CHECK(interpret_std(f_defs + " f(b=10)") == "11");
    CHECK(interpret_std(f_defs + " f(11,12)") == "23");
    CHECK(interpret_std(f_defs + " f(b=12,a=11)") == "23");
    const std::string f_nested = R"(f = fun (a:(a1:Int=1, a2:Int=2), b:Int=3) -> Int { (a.a1 + a.a2) * b };)";
    CHECK(interpret_std(f_nested + " f((2,3),4)") == "20");
    CHECK(interpret_std(f_nested + " f((),4)") == "12");
    CHECK(interpret_std(f_nested + " f()") == "9");
    CHECK(interpret_std(f_nested + " f(b=4)") == "12");
    CHECK(interpret_std(f_nested + " f(a=())") == "9");
    CHECK(interpret_std(f_nested + " f(a=(a1=10))") == "36");
    // A single value or a partial tuple supplies a positional prefix.
    CHECK(interpret_std(f_defs + " f(1)") == "3");
    CHECK(interpret_std(f_defs + " f 1") == "3");
    CHECK(interpret("f = fun (a:Int=1, b:Int=2, c:Int=3) -> Int { c }; f(1,2)") == "3");
    // defaults on generic function
    CHECK(interpret("f = fun<T> (x:T, y:Int=7) -> Int { y }; f(x=3)") == "7");
    const std::string generic_default = "f = fun<T> (x:T, y:T=7) -> T { y }; ";
    CHECK(interpret(generic_default + "f(x=3)") == "7");
    CHECK_THROWS_EC(interpret(generic_default + "f(x=3b)"), DefinitionTypeMismatch);
    CHECK(interpret(generic_default + "f(x=3b, y=4b)") == "4b");

    // Generic inference and bytecode generation report the same nested key.
    const auto missing_port = R"(default value for key "config.network.port" is not specified)";
    CHECK_THROWS_EC(interpret("f = fun<T> (x:T, config:(network:(port:Int, host:Int=0), flag:Int=0)) -> T { x }; f(x=3)"),
                    StructDefaultMissing, missing_port);
    CHECK_THROWS_EC(interpret("f = fun (x:Int, config:(network:(port:Int, host:Int=0), flag:Int=0)) -> Int { x }; f(x=3)"),
                    StructDefaultMissing, missing_port);
}


TEST_CASE( "Function parameters: Positional defaults", "[script][interpreter]" )
{
    const std::string f = "f = fun(a, b, c=1) { a + b + c }; ";
    CHECK(interpret_std(f + "f(2,3)") == "6");
    CHECK_THROWS_EC(interpret_std(f + "p=(2,3); f p"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(f + "p=(2,3); f(if true then p else (3,4))"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(f + "p=fun(){(2,3)}; f(p())"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(f + "f(2)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(f + "f(c=2)"), StructDefaultMissing);
    CHECK_THROWS_EC(interpret_std(f + "f()"), StructDefaultMissing);
    CHECK_THROWS_EC(interpret_std(f + "f(1,2,3,4)"), FunctionNotFound);

    const std::string all = "f = fun(a=1, b=2, c=3) { a + b + c }; ";
    CHECK(interpret_std(all + "f()") == "6");
    CHECK(interpret_std(all + "f(5)") == "10");
    CHECK(interpret_std(all + "f(b=5)") == "9");
    CHECK_THROWS_EC(interpret_std(all + "x=5; f x"), FunctionNotFound);
    CHECK(interpret("f=fun(a:Int=1, b:Int, c:Int=3) { b }; f(4,5)") == "5");
    CHECK_THROWS_EC(interpret("f=fun(a:Int=1, b:Int, c:Int=3) { b }; f(4)"), FunctionNotFound);

    // A nested tuple literal constructs its destination, including the omitted suffix.
    const std::string nested = "f=fun<T>(p:(a:T,b:T,c:T=3), z:T){p.c}; ";
    CHECK(interpret(nested + "f((1,2),4)") == "3");
    CHECK(interpret(nested + "f(z=4,p=(1,2))") == "3");
    CHECK_THROWS_EC(interpret(nested + "q=(1,2); f(q,4)"), FunctionNotFound);
    CHECK(interpret("p:[(a:Int,b:Int,c:Int=3)]=[(1,2)]; p") == "[(a=1, b=2, c=3)]");
    CHECK(interpret("f=fun(x:Int,y:Int)->(a:Int,b:Int,c:Int=3){(y,x)}; f(1,2)") == "(a=2, b=1, c=3)");
    CHECK(interpret("f=fun()->(p:(a:Int,b:Int,c:Int=3),z:Int){((1,2),4)}; f()") ==
          "(p=(a=1, b=2, c=3), z=4)");

    // Infer only otherwise unconstrained variables from the defaults actually used.
    CHECK(interpret(R"(f=fun(a=1, b="x"){b}; f())") == R"("x")");
    CHECK(interpret("f=fun(a=1, b=2){b}; f(3b)") == "2");
    CHECK(interpret("f=fun<T>(x:T, y:T=7)->T{y}; f(3)") == "7");
    CHECK_THROWS_EC(interpret("f=fun<T>(x:T, y:T=7)->T{y}; f(3b)"), DefinitionTypeMismatch);
    CHECK(interpret("f=fun<T>(x:T, y:T=7)->T{y}; f(3b,4b)") == "4b");
    CHECK_THROWS_EC(interpret("f=fun<T>(x:T=1)->T{x}; y:Byte=f(); y"), DefinitionTypeMismatch);
    CHECK(interpret("seed=fun(){7}; f=fun(a=seed()){a}; f()") == "7");
    CHECK(interpret("seed=fun(){99;7}; f=fun(a:Int,b:Int=seed()){b}; f(1); f(1,2)") == "99;7;2");

    CHECK(interpret("f=fun()->(a:Int,b:Int,c:Int=1){(2,3)}; f()") == "(a=2, b=3, c=1)");
    CHECK(interpret("type Row=(a:Int,b:Int=2); f=fun p:Row {p.b}; f(3)") == "2");
    CHECK(interpret("f=fun(a:Int, b:(x:Int=4,y:Int=5)){b.y}; f(1)") == "5");
    CHECK(interpret("f=fun(x:Int){fun(y:Int,z:Int=1){z}}; f 1 4") == "1");
    CHECK(interpret("f=fun(fn:(Int->Int),a:Int=2){fn a}; f(fn=fun x:Int{x})") == "2");
    const std::string forward = "f=fun<T>(a:T,b:T=1)->T{b}; ";
    CHECK_THROWS_EC(interpret(forward + "g=fun<T> n:T -> T {f n}; g 42"), UnexpectedReturnType);
    CHECK(interpret(forward + "g=fun<T> n:T -> T {f(a=n)}; g 42") == "1");
    // A default doesn't fix the type parameters of the calling function.
    CHECK_THROWS_EC(interpret(forward + "g=fun<T> n:T -> T {f(a=n)}; g 42b"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret(forward + "g=fun n {f(a=n)}; g 42b"), DefinitionTypeMismatch);
    const std::string forward_other = "f=fun<T,U>(a:T,b:U,c:U=1)->T{a}; ";
    CHECK(interpret(forward_other + "g=fun<T> n:T -> T {f(a=n,b=2)}; (g 42, g 42b)") == "(42, 42b)");
    CHECK(interpret(forward + "g=fun<T> (n:T,m:T) -> T {f(a=n,b=m)}; (g(1,2), g(1b,2b))") == "(2, 2b)");
    CHECK(interpret(forward + "g=fun n {{f(a=n)}}; g 42") == "1");
    CHECK(interpret("f=fun<T>(a:[T],b:T=1)->T{b}; f []") == "1");  // the default can infer an empty list
    // Conflicting defaults are reported only when the function is specialized.
    const std::string conflict = forward + R"(k=fun<T>(a:T,b:T="x")->T{b}; g=fun<T> n:T {(f(a=n), k(a=n))}; )";
    CHECK(interpret(conflict + "0") == "0");
    CHECK_THROWS_EC(interpret(conflict + "g 1"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret(conflict + R"(g "x")"), DefinitionTypeMismatch);
    // The calling function is generic, so its value needs a type from the context.
    const std::string caller = forward + "g=fun<T> n:T -> T {f(a=n)}; ";
    CHECK(interpret(caller + "h=g; h 42") == "1");
    CHECK(interpret(caller + "x:[Int->Int]=[g]; x") == "[g Int64 -> Int64]");
    CHECK_THROWS_EC(interpret(caller + "[g]"), UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret(caller + "(g, 1)"), UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret(forward + "fun n {f(a=n)}"), UnexpectedGenericFunction);
    CHECK(interpret(forward + "mk=fun () { g=fun n {f(a=n)}; g }; mk() 5") == "1");
    CHECK(interpret(forward + "mk=fun () { fun n {f(a=n)} }; mk() 5") == "1");
    CHECK_THROWS_EC(interpret(forward + "mk=fun () { fun n {f(a=n)} }; mk() 5b"), DefinitionTypeMismatch);
    CHECK(interpret("enter=fun(x:Int,y:Int=2){y}; leave=fun z:Int{z;()}; with 3 {7}") == "2;7");

    // Prefer fewer defaults when the supplied fields match equally well.
    CHECK(interpret("f:(a:Int,b:Int)->Int=fun(a,b=2){1}; "
                    "f:(a:Int,b:Int,c:Int)->Int=fun(a,b=2,c=3){2}; f(5)") == "1");
    CHECK(interpret("f:(a:Int,b:Int)->Int=fun(a,b){1}; "
                    "f:(a:Int,b:Int,c:Int)->Int=fun(a,b=2,c=3){2}; f(a=5)") == "2");
}


TEST_CASE( "Function parameters: Defaults in type declaration v. definition", "[script][interpreter]" )
{
    CHECK_THROWS_EC(interpret("f:(x:Int, y:Int=7)->Int = fun (x:Int, y:Int)->Int { y }"),
                    DefaultInFunctionDeclaration);
    CHECK_THROWS_EC(interpret("decl f:(x:Int, y:Int=7)->Int; f = fun (x,y) { y }"),
                    DefaultInFunctionDeclaration);
    CHECK_THROWS_EC(interpret("decl f:(x:(n:Int=1))->Int"), DefaultInFunctionDeclaration);

    const std::string signature = "f:(x:Int, y:Int)->Int";
    const std::string definition = " = fun (x:Int, y:Int=7)->Int { y }; ";
    CHECK(interpret(signature + definition + "(f(x=3), f(x=3, y=9))") == "(7, 9)");
    CHECK(interpret("decl " + signature + "; f" + definition + "f(x=3)") == "7");
    CHECK_THROWS_EC(interpret(signature + " = fun (x:Int, y:Byte=7b)->Int { x }"), DefinitionParamTypeMismatch);
    CHECK_THROWS_EC(interpret(signature + " = fun (x:Int, y:Int=7)->Byte { 1b }"), DeclarationTypeMismatch);

    // A literal default must match the type supplied by the left-hand signature, even if unused.
    CHECK_THROWS_EC(interpret(signature + R"( = fun (x, y="a") { x }; 0)"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("class C T { g:(x:T, y:T)->Int }; "
                              R"(instance C Int { g = fun (x, y="a") { 1 } }; 0)"), DefinitionTypeMismatch);
    CHECK(interpret(signature + " = fun (x, y=7) { y }; f(x=3)") == "7");

    // The left-hand signature also supplies types of nested fields.
    const std::string nested = "f:(p:(x:Int, y:Int))->Int";
    CHECK_THROWS_EC(interpret(nested + R"( = fun (p:(x:Int, y="a")) { 1 }; 0)"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret(nested + R"( = fun<T> (p:(x:T, y:T="a")) { 1 }; 0)"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret(nested + R"( = fun (p:(x, y={"a"})) { 1 }; 0)"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret(R"(f:(p:(x:Int, q:(y:Int, z:Int)))->Int = fun (p:(x, q:(y, z="a"))) { 1 }; 0)"),
                    DefinitionTypeMismatch);
    CHECK(interpret(nested + " = fun (p:(x, y=3)) { p.y }; (f(p=(x=1)), f(p=(1,2)))") == "(3, 2)");
    CHECK(interpret(nested + " = fun<T> (p:(x:T, y:T=3)) { p.y }; (f(p=(x=1)), f(p=(1,2)))") == "(3, 2)");
    CHECK(interpret("f:(p:(x:Int, y:Byte))->Byte = fun (p:(x, y)) { p.y }; f(p=(1,2b))") == "2b");
    // Explicit type variables still relate the nested fields.
    CHECK_THROWS_EC(interpret("f:(p:(x:Int, y:String))->Int = fun<T> (p:(x:T, y:T))->Int { 1 }; "
                              R"(f(p=(x=1,y="a")))"), UnexpectedArgumentType);

    CHECK(interpret("a:(x:Int=7) = (); a") == "(x=7)");
}


TEST_CASE( "Function parameters: Store computed default helpers on their fields", "[script][compiler]" )
{
    SourceManager sources;
    Parser parser{sources};
    ast::Module ast;
    parser.parse(sources.add_source("<input>",
            "seed = 7; f = fun (x:Int=1, nested:(y:Int=seed), cb:(Int->Int)=fun n:Int { n }, "
            "a:Void=void, b:Void=()) { cb 3 }; ()"), ast);
    Module module{context().interpreter.module_manager()};
    module.import_module("builtin");
    Compiler{Compiler::Flags::PPSymbols}.compile(module.get_main_scope(), ast);

    const auto* definition = dynamic_cast<const ast::Definition*>(ast.body.statements.at(1).get());
    REQUIRE(definition);
    const auto* fn = dynamic_cast<const ast::Function*>(definition->expression.get());
    REQUIRE(fn);
    REQUIRE(fn->body.statements.size() == 1);
    CHECK(dynamic_cast<const ast::Return*>(fn->body.statements.front().get()));
    const auto& fields = dynamic_cast<const ast::StructType&>(*fn->type.param.type).subtypes;
    REQUIRE(dynamic_cast<const ast::Literal*>(fields.at(0).default_value.get()));
    for (const auto* field : {&fields.at(3), &fields.at(4)}) {
        const auto* literal = dynamic_cast<const ast::Literal*>(field->default_value.get());
        REQUIRE(literal);
        CHECK(literal->value.type_info().is_void());
    }
    const auto& nested = dynamic_cast<const ast::StructType&>(*fields.at(1).type).subtypes;
    CHECK_FALSE(fields.at(1).default_value);
    for (const auto* field : {&nested.at(0), &fields.at(2)}) {
        const auto* helper = field->default_helper();
        REQUIRE(helper);
        REQUIRE(helper->body.statements.size() == 1);
        const auto& ret = dynamic_cast<const ast::Return&>(*helper->body.statements.front());
        CHECK(ret.default_key == field->identifier.name);
        CHECK(module.get_scope(helper->scope_index).parent() == &module.get_scope(fn->scope_index));
    }

    auto copy = fn->type.make_copy();
    const auto& param = dynamic_cast<const ast::FunctionType&>(*copy).param;
    const auto& copied_fields = dynamic_cast<const ast::StructType&>(*param.type).subtypes;
    const auto* copied_helper = copied_fields.at(2).default_helper();
    REQUIRE(copied_helper);
    CHECK(copied_helper->is_default_helper);
    const auto& ret = dynamic_cast<const ast::Return&>(*copied_helper->body.statements.at(0));
    const auto& callback = dynamic_cast<const ast::Function&>(*ret.expression);
    CHECK_FALSE(callback.is_default_helper);
    CHECK(copied_helper != fields.at(2).default_helper());
    CHECK(copied_helper->scope_index == fields.at(2).default_helper()->scope_index);
}


TEST_CASE( "Function parameters: Computed default helper", "[script][compiler]" )
{
    auto& interpreter = context().interpreter;
    auto module = interpreter.module_manager().make_module("computed_default");
    module->import_module("builtin");
    auto result = interpreter.eval(module,
            "seed:Void->Int = fun Void->Int { 7 }; "
            R"(seed:Void->String = fun Void->String { "other" }; )"
            "f:(seed:Int, x:Int)->Int = fun (seed:Int=(1), x:Int=(seed()))->Int { x }; f(seed=1, x=3)");
    CHECK(dump_to_string(result) == "3");
    result.decref();

    const auto* f = module->get_function(module->find_function(intern("f")));
    REQUIRE(f);
    CHECK(f->parameter(0).default_value());
    const auto& field = f->parameter(1);
    REQUIRE_FALSE(field.default_value());
    const auto helper = field.default_initializer();
    REQUIRE(helper.module() == module.get());
    const auto& fn = module->get_scope(helper.scope_index()).function();
    REQUIRE(fn.parameter().is_explicit_void());
    REQUIRE(fn.signature().return_type == ti_int());
    REQUIRE(fn.is_bytecode());
    interpreter.machine().call(fn);
    result = interpreter.machine().stack().pull_typed(ti_int());
    CHECK(dump_to_string(result) == "7");
    result.decref();
    context().clear();

    CHECK_THROWS_EC(interpret(R"(seed = fun Void->String { "wrong" };)"
                              "\nf = fun (x:Int=seed())->Int { x }; f(x=3)"),
                    FunctionNotFound, "", ":2:16");
    CHECK(interpret_std("f = fun (x:Int=(1 + 2))->Int { x }; f(x=3)") == "3");
    CHECK_THROWS_EC(interpret("outer = fun n:Int { f = fun (x:Int=n)->Int { x }; f(x=3) }; outer 4"),
                    StructDefaultNotConstant);
}


TEST_CASE( "Function parameters: Call computed default when omitted", "[script][interpreter]" )
{
    CHECK(interpret("f = fun (cb:(Int->Int)=fun x:Int { x }) { cb 3 }; f()") == "3");
    CHECK(interpret("f = fun (cb:(Void->Int)=fun{99; 42}) { cb() }; "
                    "f(); f(cb=fun{7})") == "99;42;7");
    CHECK(interpret_std("make=fun n:Int { fun (a:Int=7, b:Int=8) { n+a+b } }; "
                        "make 42 (b=9); make 42 (); make 42 (7,9)") == "58;57;58");
    CHECK(interpret("seed = fun Void->Int { 99; 7 }; "
                    "f = fun (x:Int=seed(), y:Int=2) { (x, y) }; "
                    "f(); f(x=3); f(y=4)") == "99;(7, 2);(3, 2);99;(7, 4)");
    CHECK(interpret("tick = fun Void->Void { 42; () }; "
                    "f = fun (x:Void=tick())->Int { 3 }; f(); f(x=())") == "42;3;3");
    CHECK(interpret_std("f = fun (a: Int = 1, b: Int = { zero() } ) { a + b }; f (a=1)") == "1");
    CHECK(interpret_std("f = fun (n:UInt=[1, 2].len)->UInt { n }; f()") == "2u");
}


TEST_CASE( "Literal initializers emit each omitted default once", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    const std::string seed = "seed=fun Void->Int {99;7}; ";
    const auto pair = seed + "f=fun(a:Int,b:Int=seed()){(a,b)}; ";
    for (auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O2}) {
        CAPTURE(flags);
        context().interpreter.configure(flags);

        // Invocation markers expose the evaluation order and any repeated or skipped defaults.
        CHECK(interpret("left=fun Void->Int {11;1}; right=fun Void->Int {22;2}; "
                        "f=fun(a:Int=left(),b:Int=right(),c:Int=3){(a,b,c)}; f(); f(c=4); f(8); f(8,9)") ==
              "22;11;(1, 2, 3);22;11;(1, 2, 4);22;(8, 2, 3);(8, 9, 3)");
        CHECK(interpret(seed + "outer=fun Void->Int {88;8}; "
                        "f=fun(p:(a:Int,b:Int=seed()),n:Int=outer()){(p,n)}; f(1); f((a=2),4); f((2,3),4)") ==
              "88;99;((a=1, b=7), 8);99;((a=2, b=7), 4);((a=2, b=3), 4)");
        CHECK(interpret(seed + "f=fun(xs:[Int],b:Int=seed()){(xs,b)}; f([1,2])") == "99;([1, 2], 7)");
        CHECK(interpret(pair + "f(if true then 1 else 2); f(if false then (a=1,b=2) else (a=2,b=3))") ==
              "99;(1, 7);(2, 3)");
        CHECK(interpret(pair + "p:(Int,Int)=f(1); g=fun()->(Int,Int){f(2)}; p; g()") ==
              "99;(1, 7);99;(2, 7)");
        CHECK(interpret("Pair=(a:Int,b:Int=7); p:Pair=1; g=fun()->Pair{2}; p; g()") ==
              "(a=1, b=7);(a=2, b=7)");
        CHECK(interpret(seed + "enter=fun(a:Int,b:Int=seed()){b}; leave=fun z:Int{z;()}; with 3 {42}") ==
              "99;7;42");
    }
}


TEST_CASE( "Function parameters: Specialize computed defaults", "[script][interpreter]" )
{
    CHECK_THROWS_EC(interpret_std("pick = fun<T> (x:T, y:T=zero:T)->T { y }; pick(x=2b)"),
                    FunctionNotFound);
    CHECK(interpret_std("pick = fun<T> (x:T, y:T=(zero()):T)->T { y }; "
                        "(pick(x=3), pick(x=2b), pick(x=4), pick(x=2b, y=8b))") == "(0, 0b, 0, 8b)");
    CHECK(interpret_std("pick = fun<T> (x:T, y:T={ { zero() } })->T { y }; "
                        "(pick(x=1), pick(x=2b))") == "(0, 0b)");
    CHECK(interpret_std("pick = fun<T> (x:T, y:T={ 99; z=true; {zero()} })->T { y }; "
                        "pick(x=3); pick(x=2b)") == "99;0;99;0b");
    CHECK_THROWS_EC(interpret("f = fun<T> (x:T, y:T={42})->T { y }; f(x=3b)"),
                    UnexpectedReturnType, "function returns UInt8, body evaluates to Int64");
    CHECK(interpret_std("f = fun<T> (y:T=(zero()):T)->T { y }; ((f()):Int, (f()):Byte)") == "(0, 0b)");
    CHECK(interpret("seed = fun Void->Int { 7 }; f = fun<T> (x:T, y:Int=seed())->Int { y }; f(x=3)") == "7");
    CHECK(interpret_std("seed = fun Void->Int { 9 }; "
                        "pick = fun<T> (x:T, n:(y:T=(zero()):T), z:Int=seed()) { (n.y, z) }; "
                        "(pick(x=2b), pick(x=3))") == "((0b, 9), (0, 9))");
    // The default is checked only when it's used, same as a literal.
    const std::string int_default = "seed = fun Void->Int { 7 }; f = fun<T> (x:T, y:T=seed())->T { y }; ";
    CHECK(interpret(int_default + "f(x=1b, y=2b)") == "2b");
    CHECK_THROWS_EC(interpret(int_default + "f(x=1b)"), UnexpectedReturnType);
    CHECK_THROWS_EC(interpret(int_default + "f(x=1b, y=2b); f(x=1b)"), UnexpectedReturnType);
    CHECK(interpret(R"(seed = fun Void->Int { 7 }; f = fun<T> (x:T, y=seed()) { y }; (f 1b, f(1b, "a")))") == R"((7, "a"))");
}


TEST_CASE( "Function parameters: Specialize computed defaults on use", "[script][interpreter]" )
{
    // Calls with and without the argument share a specialization, in any order.
    const std::string pick = "pick = fun<T> (x:T, y:T=(zero()):T)->T { y }; ";
    CHECK(interpret_std(pick + "(pick(3,4), pick(3), pick(5), pick(3b), pick(3b,4b))") == "(4, 0, 0, 0b, 4b)");
    CHECK(interpret_std(pick + "(pick<Int>)(1,2); (pick<Int>)(1)") == "2;0");
    CHECK(interpret_std(pick + "pick(if true then 3b else 4b)") == "0b");
    // The default requires an instance of Ord, which the named type doesn't have.
    const std::string test_x = "type X = Int; always = fun (a:X,b:X) { true }; "
                               "test = fun<T> (x:T, cmp:((T,T)->Bool)=lt) { cmp(x,x) }; ";
    CHECK(interpret_std(test_x + "(test(1:X, always), test 1)") == "(true, false)");
    CHECK_THROWS_EC(interpret_std(test_x + "test(1:X, always); test(x=1:X)"), FunctionNotFound);
    // A default can use another default.
    CHECK(interpret_std(pick + R"(g = fun<T> (x:T, y:T=pick(x=(zero()):T))->T { y }; (g 3b, g("a","b")))") == R"((0b, "b"))");

    // Nested fields
    CHECK(interpret_std("f = fun<T> (x:T, p:(a:T=(zero()):T, b:T=(zero()):T)) { (p.a, p.b) }; "
                        R"((f(1b,(7b,8b)), f(1b,(b=3b)), f(1b,7b), f(1b), f("a",("b","c"))))") ==
          R"(((7b, 8b), (0b, 3b), (7b, 0b), (0b, 0b), ("b", "c")))");
    // List literal supplies the first field.
    CHECK(interpret_std(R"(f = fun<T> (xs:[T], y:T=(zero()):T)->T { y }; (f([1b],2b), f [1b], f(["a"],"b")))") ==
          R"((2b, 0b, "b"))");
    // Only the recursive call omits the argument.
    CHECK(interpret_std("f = fun<T> (n:Int, x:T, y:T=(zero()):T)->T { if n == 0 then y else f(n - 1, x) }; "
                        "(f(0, 5, 6), f(2, 5, 6))") == "(6, 0)");
    // The default itself calls the same specialization.
    CHECK(interpret_std("f = fun<T> (x:T, y:T=f(x=(zero()):T, y=(zero()):T))->T { y }; f 3") == "0");
    // Captures are still rejected.
    CHECK_THROWS_EC(interpret("g = fun<U> u:U { f = fun<T> (x:T, y:U=u) { y }; f 1b }; g 3"), StructDefaultNotConstant);
}


TEST_CASE( "Function parameters: Computed defaults of an alias", "[script][interpreter]" )
{
    const std::string pick = "pick = fun<T> (x:T, y:T=(zero()):T)->T { y }; ";
    CHECK(interpret_std(pick + "g = pick; (g 1, g 1b, g(1,2), g(x=3), g(2b,3b))") == "(0, 0b, 2, 0, 3b)");
    CHECK(interpret_std(pick + "g = pick; h = g; (h 1, h 1b, h(1,2), g 1)") == "(0, 0b, 2, 0)");
    CHECK(interpret_std(pick + "other = fun<T> (x:T, y:T=(zero()):T)->T { x }; "
                               "g = if true then pick else other; (g 1, g 1b)") == "(0, 0b)");
    CHECK(interpret_std("f = fun<T> (x:T, p:(a:T, b:T=(zero()):T)) { (p.a, p.b) }; g = f; "
                        "(g(1b,(2b)), g(1b,(2b,3b)), g(1,(a=2)))") == "((2b, 0b), (2b, 3b), (2, 0))");
    CHECK(interpret_std(R"(f = fun<T> (x:T, y=1+2) { y }; g = f; (g 1b, g(1b,2), g(1b,"a")))") == R"((3, 2, "a"))");
    // Types are not known yet when the alias is defined inside a generic function.
    CHECK(interpret_std(pick + "k = fun<U> u:U { g = pick; (g(x=u), g(u,u)) }; (k 1, k 2b)") == "((0, 1), (0b, 2b))");
    CHECK(interpret_std("k = fun<U> u:U { f = fun<T> (x:T, y:T=(zero()):T)->T { y }; g = f; (g 1b, g(u,u)) }; "
                        "(k 3, k 4b)") == "((0b, 3), (0b, 4b))");
    // The default is specialized only when it's used.
    const std::string sort_x = "type X = Int; s = sort_by; cmp = fun (a:X,b:X) { (a:Int) < (b:Int) }; ";
    CHECK(interpret_std(sort_x + "(s([3:X,1:X], cmp), s [3,1,2])") == "([1, 3], [1, 2, 3])");
    CHECK_THROWS_EC(interpret_std(sort_x + "s [3:X,1:X]"), FunctionNotFound);
}


TEST_CASE( "Function parameters: Computed defaults of a returned function", "[script][interpreter]" )
{
    // The type of the returned function refers to the defaults specialized together with it.
    const std::string mk = "mk = fun<T> t:T { fun (a:T, b:T=(zero()):T) { (a,b,t) } }; ";
    CHECK(interpret_std(mk + "((mk 3b) (1b), (mk 3b) (1b,2b), (mk 3) (a=1))") == "((1b, 0b, 3b), (1b, 2b, 3b), (1, 0, 3))");
    CHECK(interpret_std(mk + "m = mk 3b; (m(1b), m(1b,2b))") == "((1b, 0b, 3b), (1b, 2b, 3b))");
    CHECK(interpret_std(mk + "wrap = fun<U> u:U { mk u }; (wrap 3b) (1b)") == "(1b, 0b, 3b)");
    CHECK(interpret_std("mk = fun<T> t:T { h = fun (a:T, b:T=(zero()):T) { (a,b,t) }; { if true then h else h } }; "
                        "(mk 3b) (1b)") == "(1b, 0b, 3b)");
    CHECK(interpret_std("mk = fun<T> t:T { fun u:T { fun (a:T, b:T=(zero()):T) { (a,b,t,u) } } }; "
                        "(mk 3b) 4b (1b)") == "(1b, 0b, 3b, 4b)");
    // A default capturing a variable is reported when it's used.
    const std::string mk_capture = "mk = fun<T> t:T { fun (a:T, b:T=t) { (a,b) } }; ";
    CHECK(interpret(mk_capture + "(mk 3b) (1b,2b)") == "(1b, 2b)");
    CHECK_THROWS_EC(interpret(mk_capture + "(mk 3b) (1b)"), StructDefaultNotConstant);
}


TEST_CASE( "Function parameters: Specialize computed defaults from another module", "[script][interpreter]" )
{
    auto& ctx = context();
    auto& modules = ctx.interpreter.module_manager();
    auto library = modules.make_module("spec_library");
    library->import_module("builtin");
    library->import_module("std");
    // The library specializes the function, but never calls it without the argument.
    ctx.interpreter.eval(library,
            "pick = fun<T> (x:T, y:T={ id = fun a:T { a }; id ((zero()):T) })->T { y }; "
            "pick_int = pick<Int>; used = pick_int(1, 2); "
            "type X = Int; one = 1:X; always = fun (a:X,b:X) { true }; "
            "test = fun<T> (x:T, cmp:((T,T)->Bool)=lt) { cmp(x,x) }; test_x = test<X>; "
            "mk = fun<T> t:T { fun (a:T, b:T=(zero()):T) { (a,b,t) } }; m = mk 3b; pick_alias = pick").decref();

    auto caller = modules.make_module("spec_caller");
    caller->import_module("builtin");
    caller->add_imported_module(library);
    auto result = ctx.interpreter.eval(caller, "(pick_int(1, 2), pick_int 1, pick_int(x=5), test_x(one, always))");
    CHECK(dump_to_string(result) == "(2, 0, 0, true)");
    result.decref();
    CHECK_THROWS_EC(ctx.interpreter.eval(caller, "test_x(x=one)"), FunctionNotFound);
    result = ctx.interpreter.eval(caller, "(m(1b), (mk 4) (1), pick_alias 1, pick_alias(1b, 2b))");
    CHECK(dump_to_string(result) == "((1b, 0b, 3b), (1, 0, 4), 0, 2b)");
    result.decref();
    ctx.clear();
}


TEST_CASE( "Specialize nested functions from another module", "[script][interpreter]" )
{
    auto& ctx = context();
    auto& modules = ctx.interpreter.module_manager();
    auto library = modules.make_module("nested_library");
    library->import_module("builtin");
    library->import_module("std");
    ctx.interpreter.eval(library, "f = fun<T> x:T { { id = fun a:T { { a } }; { id x } } }").decref();

    auto caller = modules.make_module("nested_caller");
    caller->import_module("builtin");
    caller->add_imported_module(library);
    auto result = ctx.interpreter.eval(caller, "(f 1, f 2b, f 3)");
    CHECK(dump_to_string(result) == "(1, 2b, 3)");
    result.decref();
    ctx.clear();
}


TEST_CASE( "Function parameters: Propagate defaults across modules", "[script][interpreter]" )
{
    Context& ctx = context();
    auto& module_manager = ctx.interpreter.module_manager();
    const auto mod_func = module_manager.make_module("mod_func");
    mod_func->import_module("builtin");
    mod_func->import_module("std");

    TypedValue result = ctx.interpreter.eval(mod_func,
        "f = fun (a:Int=1, b:Int=2) -> Int { a+b }\n"
        "f2 = fun (a:(a1:Int=1, a2:Int=2), b:Int=3) -> Int { (a.a1 + a.a2) * b }\n"
        "pick = fun<T> (x:T, y:Int=7) -> Int { y }\n");
    result.decref();

    const auto mod_usage = module_manager.make_module("mod_usage");
    mod_usage->add_imported_module(mod_func);

    result = ctx.interpreter.eval(mod_usage, "f()");
    CHECK(dump_to_string(result) == "3");
    result.decref();

    result = ctx.interpreter.eval(mod_usage, "f(a=10)");
    CHECK(dump_to_string(result) == "12");
    result.decref();

    result = ctx.interpreter.eval(mod_usage, "f2()");
    CHECK(dump_to_string(result) == "9");
    result.decref();

    result = ctx.interpreter.eval(mod_usage, "(pick(x=3), pick(x=1b), pick(x=3, y=9))");
    CHECK(dump_to_string(result) == "(7, 7, 9)");
    result.decref();

    ctx.clear();
}


TEST_CASE( "Function parameters: Import computed defaults", "[script][interpreter]" )
{
    auto& ctx = context();
    auto& modules = ctx.interpreter.module_manager();
    auto library = modules.make_module("default_library");
    library->import_module("builtin");
    library->import_module("std");
    auto result = ctx.interpreter.eval(library,
            "seed = fun Void->Int { 7 }; "
            "from_seed = fun (y:Int=seed())->Int { y }; "
            "from_zero = fun<T> (x:T, y:T=(zero()):T)->T { y }");
    result.decref();

    auto caller = modules.make_module("default_caller");
    caller->import_module("builtin");
    caller->add_imported_module(library);
    result = ctx.interpreter.eval(caller,
            "seed = fun Void->Int { 99 }; "
            "(seed(), from_seed(), from_seed(y=3), from_zero(x=4), from_zero(x=5b), from_zero(x=5b, y=8b))");
    CHECK(dump_to_string(result) == "(99, 7, 3, 0, 0b, 8b)");
    result.decref();
    ctx.clear();
}


TEST_CASE( "Function parameters: Computed default calls a transitive import", "[script][interpreter]" )
{
    // C defines seed.
    // B imports C and defines a generic default using C.seed.
    // A imports only B and omits the argument.
    // Verify that the call returns C.seed’s result without requiring A to import C directly.
    auto& ctx = context();
    auto& modules = ctx.interpreter.module_manager();
    auto c = modules.make_module("C");
    c->import_module("builtin");
    ctx.interpreter.eval(c, "seed = fun Void->Int { 42 }").decref();

    auto b = modules.make_module("B");
    b->import_module("builtin");
    b->add_imported_module(c);
    ctx.interpreter.eval(b, "pick = fun<T> (x:T, y:Int=seed())->Int { y }").decref();

    auto a = modules.make_module("A");
    a->add_imported_module(b);
    auto result = ctx.interpreter.eval(a, "pick(x=1b)");
    CHECK(dump_to_string(result) == "42");
    result.decref();
    CHECK_THROWS_EC(ctx.interpreter.eval(a, "seed"), UndefinedName);
    ctx.clear();
}


TEST_CASE( "Expressions in struct initializers and field defaults", "[script][interpreter]" )
{
    CHECK(interpret_std("a=(x=1+2*3, y=(4,5)); a") == "(x=7, y=(4, 5))");
    CHECK(interpret_std("f=fun (x:Int=1+2*3, y:Int=4+5) {x+y}; f()") == "16");
    const std::string defs = "seed=fun(){7}; id=fun x:Int {x}; n=3; ";
    CHECK(interpret(defs + "a=(x=seed(), y=id n); a") == "(x=7, y=3)");
    CHECK_THROWS_EC(interpret(defs + "a:(x:Int=seed()) = (); a"), StructDefaultNotConstant);
    CHECK(interpret(defs + "f=fun (x:Int=seed(), y:Int=id n) {y}; f()") == "3");
    CHECK(interpret(defs + "f=fun (x:Int=id 42\n y:Int=seed()) {(x,y)}; f()") == "(42, 7)");
    CHECK(interpret("pick=fun x:Int {fun y:Int {x,y}}; a=(m=pick 1 2); a.m") == "(1, 2)");
}


TEST_CASE( "Partial function call", "[script][interpreter]" )
{
    // Partial call: explicit lambda (there is no syntax sugar for partial application)
    // I.e. syntax `add 1` is not supported
    CHECK(interpret_std("(fun a { a+1 }) 2") == "3");
    CHECK(interpret_std("(fun a { add (a, 1+3) } ) 2") == "6");
    CHECK(interpret_std("(fun a { fun b { a+b } }) 2 3") == "5");
    CHECK(interpret_std("fun a { a+1 } 2") == "3");
    CHECK(interpret_std("f=fun a { a+1 }; f 2") == "3");
    CHECK(interpret_std("f={fun a { a+1 }}; f 2") == "3");
    CHECK(interpret_std("f:Int->Int = fun a { a+1 }; f 2") == "3");
    CHECK(interpret_std("f=fun (x:Int, y:Int, z:Int) { (x - y) * z}; g=fun x1:Int { fun z1:Int { f (x1, 4, z1) } }; g 3 5") == "-5");
    CHECK(interpret_std("f=fun (x, y, z) { (x - y) * z}; g=fun x1 { fun z1 { f (x1, 4, z1) } }; g 3 5") == "-5");
    CHECK(interpret_std("f=fun (x:Int, y:Int) { g=fun (x1:Int, z1:Int) { (y - x1) / z1 }; fun z1 { g (x,z1) } }; f (1,10) 3") == "3");
    CHECK(interpret_std("f = fun (a:Int, b:Int) { "
                        "   u=fun b2:Int {a + b2}; v=fun c2:Int {c2 - b}; "
                        "   w=fun (b1:Int, c1:Int) {a * u b1 / v c1}; "
                        "   fun c { w (b,c) }"
                        "}; f (1, 2) 3") == "3");
    // [closure.fire] return closure with captured closures, propagate arguments into the closure
    CHECK(interpret_std("f = fun a:Int { "
                        "   u=fun b2:Int {a / b2}; v=fun c2:Int {c2 - a}; "
                        "   fun (b1:Int, c1:Int) {a + u b1 + v c1} "
                        "}; f 4 (2, 3)") == "5");
    const std::string& my_take = "my_take = fun<T> n:Int -> [T] -> [T] { fun a:[T] -> [T] { a .slice (stop=n) } }; ";
    CHECK(interpret_std(my_take + "my_take 3 [1,2,3,4,5]") == "[1, 2, 3]");
    CHECK(interpret_std(my_take + "nums=[1,2,3,4,5]; my_take 3 nums") == "[1, 2, 3]");
}


TEST_CASE( "Forward declarations", "[script][interpreter]")
{
    // `x` name not yet seen (the symbol resolution is strictly single-pass)
    CHECK_THROWS_EC(interpret("y=x; x=7; y"), UndefinedName);
    CHECK_THROWS_EC(interpret("y={x}; x=7; y"), UndefinedName);  // A block doesn't change anything.
    CHECK_THROWS_EC(interpret_std("y=fun a {a+x}; x=7; y 2"), UndefinedName);  // Neither does a function.
    // Inside a block or function, a forward-declared value or function can be used.
    // A similar principle is used in recursion, where the function itself is considered
    // declared while processing its own body.
    CHECK(interpret("decl x:Int; y={x}; x=7; y") == "7");
    CHECK(interpret("decl f:Int->Int; w=fun x {f x}; f=fun x {x}; w 7") == "7");
    // Forward-declared template function
    CHECK(interpret("decl f:<T> T->T; y={f 7}; f=fun x {x}; y") == "7");
    CHECK(interpret("decl f:<T> T->T; y=fun{f 7}; f=fun x {x}; y()") == "7");

    // Types must match
    CHECK_THROWS_EC(interpret("x: Int32->Int32 = fun<T> a:T->Int64 {a}"), DeclarationTypeMismatch);
    CHECK_THROWS_EC(interpret("decl x: Int32->Int32; x = fun<T> a:T->Int64 {a}"), DeclarationTypeMismatch);
    CHECK_THROWS_EC(interpret("decl x: Int32->Int32; x: Float->Float = fun a {a}"), DeclarationTypeMismatch);
    CHECK(interpret("decl x: Int->Int; x = fun a {a}; x 7") == "7");
    CHECK(interpret("decl x: <T> T->T; x = fun a {a}; x 7") == "7");

    // Multiple forward declarations for same name
    CHECK_THROWS_EC(interpret("decl over:Int->Int; decl over:String->String"), RedefinedName);
}


TEST_CASE( "Generic functions", "[script][interpreter]" )
{
    // `f` is a generic function, instantiated to Int->Int by the call
    CHECK(interpret_std("f=fun x {x + 1}; f (f (f 2))") == "5");
    // generic functions can capture from outer scope
    CHECK(interpret_std("a=3; f=fun x {a + x}; f 4") == "7");
    // generic type declaration, type constraint
    CHECK(interpret_std("f = fun<T> (x:T, y:T) -> Bool with (Eq T) { x == y }; f (1, 2)") == "false");
    CHECK_THROWS_EC(interpret("apply=fun<F> f:F { f 42 }; apply 7"), UnexpectedArgument);

    // Generic function can get specific type on assignment
    CHECK(interpret("empty_list = fun<T> () -> [T] { [] }; x:[Int] = empty_list(); x") == "[]");
    CHECK(interpret("empty_list = fun<T> () -> [T] { [] }; x:Void->[Int] = empty_list; x()") == "[]");
    CHECK(interpret("empty_list = fun<T> Bool -> [T] { [] }; x:[Int] = empty_list true; x") == "[]");

    // === Propagating and deducing function types ===
    // arg to ret via type parameter
    CHECK(interpret("fun<T> T->T { __noop() } 1") == "1");
    CHECK(interpret("f = fun<T> T->T { __noop() }; f 2") == "2");
    CHECK(interpret("f = fun<T> T->T { __noop() }; f (f 3)") == "3");
    CHECK(interpret("f = fun<T> T->T { __noop() }; 4 .f .f .f") == "4");
    CHECK(interpret("f = fun<T> T->T { __noop() }; same = fun<T> x:T -> T { f (f x) }; same 5") == "5");
    // deducing tuple type
    CHECK(interpret("fun () -> () { __noop() } ()") == "()");
    CHECK(interpret("fun<T> (T,T) -> (T,T) { __noop() } (1,2)") == "(1, 2)");
    CHECK(interpret("f = fun<T> (T,T) -> (T,T) { __noop() }; f (1,2)") == "(1, 2)");
    //CHECK(interpret_std("f = fun<Add T> (T,T) -> T { add }; f (1,2)") == "3");
    // deducing list type
    CHECK(interpret("fun<T> [T] -> [T] { __noop() } [1,2]") == "[1, 2]");
    CHECK(interpret("len = fun<T> [T] -> UInt { __list_length __type_index<T> }; len [1,2,3]") == "3u");
    CHECK(interpret_std("f = fun<T> a:[T] -> T { a!1 }; f [1,2,3]") == "2");
    CHECK(interpret_std("clear = fun<T> [T] -> [T] { []:[T] }; clear [1,2,3]") == "[]");
    CHECK(interpret("clear = fun<T> [T] -> [T] { [] }; clear [1,2,3]") == "[]");
}


TEST_CASE( "Void argument", "[script][interpreter]" )
{
    // Functions with Void parameter are equivalent to a block (`{ ... }`).
    // Definition like `c = 42` also creates a function of type `() -> Int`.
    // A bare reference evaluates the definition. Each explicit `()` supplies one Void argument.
    CHECK(interpret("block = { 42 }; block") == "42");  // block type is `() -> Int`
    CHECK(interpret("block = { 42 }; block()") == "42");
    CHECK_THROWS_EC(interpret("block = { 42 }; block()()"), FunctionNotFound);
    CHECK(interpret("block = { c = 42; c }; block") == "42");  // block type is `() -> () -> Int`
    CHECK(interpret("block = { c = 42; c }; x = block(); x") == "42");  // block() evaluates to 42, `x = 42` has again type `() -> Int`
    CHECK(interpret("block = { c = 42; c() }; block") == "42");  // block type is `() -> Int`, `c()` forces evaluation
    CHECK(interpret("fn0 = fun () { 42 }; fn0") == "fn0 () -> Int64");
    CHECK(interpret("fn0 = fun () { 42 }; fn0()") == "42");
    CHECK_THROWS_EC(interpret("fn0 = fun () { 42 }; fn0()()"), FunctionNotFound);
    CHECK(interpret("fn0 = fun () { c = 42; c }; fn0") == "fn0 () -> Int64");
    CHECK(interpret("fn0 = fun () { c = 42; c }; fn0()") == "42");
    CHECK_THROWS_EC(interpret("fn0 = fun () { c = 42; c }; fn0()()"), FunctionNotFound);
    CHECK(interpret("fn0 = fun () { { c = 42; c } }; fn0") == "fn0 () -> Int64");
    CHECK(interpret("fn0 = fun () { { c = 42; c } }; fn0()") == "42");
    CHECK_THROWS_EC(interpret("fn0 = fun () { { c = 42; c } }; fn0()()"), FunctionNotFound);
    CHECK(interpret("fn0 = fun () { fun{ c = 42; c } }; fn0") == "fn0 () -> () -> Int64");
    CHECK(interpret("fn0 = fun () { fun{ c = 42; c } }; fn0()") == "<lambda_0> () -> Int64");
    CHECK(interpret("fn0 = fun () { fun{ c = 42; c } }; fn0()()") == "42");
    CHECK_THROWS_EC(interpret("fn0 = fun () { fun{ c = 42; c } }; fn0()()()"), FunctionNotFound);

    CHECK(interpret("id = fun x { x }; id ()") == "()");
    CHECK(optimize_code({}, "id = fun x:Void { x }", "id").find("COPY") == std::string::npos);  // Void doesn't emit copy
    CHECK_THROWS_EC(interpret("id = fun x { x }; id () ()"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("x = 42; x()()"), FunctionNotFound,
                    "function not found: x () -> () -> ?\n   Candidates:\n   [ ]  {} -> Int64\n", ":1:9");
    CHECK_THROWS_EC(interpret("b={{{{ c = 54; c }}}}; b()()"), FunctionNotFound,
                    "function not found: b () -> () -> ?\n   Candidates:\n   [ ]  {} -> Int64\n");

    // A definition delays even an explicit call until its value is used.
    CHECK(interpret("f = { c = { 7; 42 }; c }; x = f(); 0") == "0");
    CHECK(interpret("f = { c = { 7; 42 }; c }; x = f(); x") == "7;42");
    CHECK(interpret("f = { c = { 7; 42 }; c }; x = f(); x; x") == "7;42;7;42");

    // A block returning a function forwards the argument to that function.
    CHECK(interpret("f = { fun x:Int { x } }; f 7") == "7");
    CHECK_THROWS_EC(interpret("f = { fun x:Int { x } }; f()"), FunctionNotFound);
    CHECK(interpret("f = { fun x:Int { fun y:Int { x,y } } }; g = f 1; g 2") == "(1, 2)");
    CHECK(interpret("f = fun x:Int { c = { x }; c }; f 42") == "42");
    CHECK_THROWS_EC(interpret("f = fun x:Int { c = { x }; c }; f 42 ()"), FunctionNotFound);

    // Arguments are evaluated from the outside of the chain inwards. Each
    // returned function then consumes the argument belonging to its call.
    CHECK(interpret("f={ 11; fun x:Int { 22; fun y:Int { (x,y) } } }; "
                    "f { 33; 1 } { 44; 2 }") == "44;33;11;22;(1, 2)");
}


TEST_CASE( "Function signature output", "[script][interpreter]" )
{
    CHECK(interpret("f = fun x:Int { x }; f") == "f Int64 -> Int64");
    CHECK(interpret("f = fun x:Int { { x } }; f") == "f Int64 -> Int64");
    CHECK(interpret("f = fun x:Int { {{{ x }}} }; f") == "f Int64 -> Int64");
    CHECK(interpret(R"(f = fun x:Int { 1; { 2; { 3; { write "abc\n"; x }}} }; f)") == "f Int64 -> Int64");
    CHECK(interpret("f = { fun x:Int { x } }; f") == "<lambda_0> Int64 -> Int64");
    CHECK(interpret("f = {{ fun () { 1 } }}; f") == "<lambda_0> () -> Int64");
    CHECK(interpret("f = fun x:Int { fun{ x } }; f") == "f Int64 -> { Int64 } () -> Int64");
    CHECK(interpret("f = {fun x:Int { {fun{ {x} }} }}; f") == "<lambda_0> Int64 -> { Int64 } () -> Int64");
    CHECK(interpret("f = fun x:Int { fun y:Int { x,y } }; f") == "f Int64 -> { Int64 } Int64 -> (Int64, Int64)");
    CHECK(interpret("type F = Int -> Int; f = fun x:F { x }; f") == "f F -> F");
    CHECK(interpret("F = Int -> Int; f = fun x:F { x }; f") == "f (Int64 -> Int64) -> Int64 -> Int64");
    CHECK(interpret("F = Int -> Void; f = fun x:F { x }; f") == "f (Int64 -> ()) -> Int64 -> ()");
    CHECK(interpret("F = Void -> Int; f = fun x:F { x }; f") == "f (() -> Int64) -> () -> Int64");
    CHECK(interpret("f = fun x:Int { { x } }; f") == "f Int64 -> Int64");

    // Candidates in overload diagnostics (shortened signature, skipped implicit Void and nonlocals)
    CHECK_THROWS_EC(interpret("f = { fun x:Int { x } }; f true"), FunctionNotFound,
                    "function not found: f Bool -> ?\n   Candidates:\n   [ ]  Int64 -> Int64\n");
    CHECK_THROWS_EC(interpret("f = {{ fun () { 1 } }}; f true"), FunctionNotFound,
                    "function not found: f Bool -> ?\n   Candidates:\n   [ ]  () -> Int64\n");
    CHECK_THROWS_EC(interpret("type F = Int -> Int; f = fun x:F { x }; f true"), FunctionNotFound,
                    "function not found: f Bool -> ?\n   Candidates:\n   [ ]  F -> F\n");
    CHECK_THROWS_EC(interpret("F = Int -> Int; f = fun x:F { x }; f true"), FunctionNotFound,
                "function not found: f Bool -> ?\n   Candidates:\n   [ ]  (Int64 -> Int64) -> Int64 -> Int64\n");
    CHECK_THROWS_EC(interpret("F = Int -> Void; f = fun x:F { x }; f true"), FunctionNotFound,
            "function not found: f Bool -> ?\n   Candidates:\n   [ ]  (Int64 -> ()) -> Int64 -> ()\n");
    CHECK_THROWS_EC(interpret("F = Void -> Int; f = fun x:F { x }; f true"), FunctionNotFound,
            "function not found: f Bool -> ?\n   Candidates:\n   [ ]  (() -> Int64) -> () -> Int64\n");
    CHECK_THROWS_EC(interpret("f = fun x:Int { { x } }; f true"), FunctionNotFound,
                    "function not found: f Bool -> ?\n   Candidates:\n   [ ]  Int64 -> Int64\n");
    // Explicit type arguments
    CHECK_THROWS_EC(interpret("f = fun<T> (x:T, y:T) -> T { x }; f<Int> (\"a\", \"b\")"), FunctionNotFound,
                    "function not found: f<Int64> (String, String) -> ?\n   Candidates:\n   [ ]  <T=Int64> (x: Int64, y: Int64) -> Int64\n");
    // ... the function body determines T, which conflicts with the requested type
    CHECK_THROWS_EC(interpret("f = fun<T> x:Int -> T { \"a\" }; f<Int> 1"), FunctionNotFound,
                    "function not found: f<Int64> Int64 -> ?\n   Candidates:\n   [ ]  <T=String> Int64 -> String\n");
    // ... fewer than the function has
    CHECK_THROWS_EC(interpret("f = fun<T,U> (x:T, y:U) -> U { y }; f<Int> (\"a\", \"b\")"), FunctionNotFound,
                    "function not found: f<Int64> (String, String) -> ?\n   Candidates:\n   [ ]  <T=Int64, U> (x: Int64, y: U) -> U\n");
    // ... more than the function has
    CHECK_THROWS_EC(interpret("f = fun<T> x:T -> T { x }; f<Int,Bool> 1"), FunctionNotFound,
                    "function not found: f<Int64, Bool> Int64 -> ?\n   Candidates:\n   [ ]  <T> T -> T\n");
    CHECK_THROWS_EC(interpret("f = fun x:Int { x }; f<Int> 1"), FunctionNotFound,
                    "function not found: f<Int64> Int64 -> ?\n   Candidates:\n   [ ]  Int64 -> Int64\n");
    // ... they contain type variables of the same function
    CHECK_THROWS_EC(interpret("f = fun<T> n:Int -> Int { f<[T]> \"a\" }; f<Int> 1"), FunctionNotFound,
                    "function not found: f<[T]> String -> ?\n   Candidates:\n   [ ]  <T=[T]> Int64 -> Int64\n");
    CHECK_THROWS_EC(interpret("f = fun<T,U> n:Int -> Int { f<U,T> \"a\" }; f<Int,Bool> 1"), FunctionNotFound,
                    "function not found: f<U, T> String -> ?\n   Candidates:\n   [ ]  <T=U, U=T> Int64 -> Int64\n");
    CHECK_THROWS_EC(interpret("f = fun x:Bool { fun y:Int { { y } } }; f 1"), FunctionNotFound,
                    "function not found: f Int64 -> ?\n   Candidates:\n   [ ]  Bool -> Int64 -> Int64\n");
    CHECK_THROWS_EC(interpret("f = fun x:Bool { fun cb:(Void -> Int) { cb() } }; f 1"), FunctionNotFound,
                    "function not found: f Int64 -> ?\n   Candidates:\n   [ ]  Bool -> (() -> Int64) -> Int64\n");
}


TEST_CASE( "Inferred results of returned blocks", "[script][interpreter]" )
{
    // Internal blocks are implicitly evaluated, so they don't affect external signature
    CHECK(interpret("f = fun x:Bool { fun cb:(Int -> Int) { { cb 1 } } }; "
                    "f true fun y:Int { { y } }") == "1");
    CHECK(interpret("apply = fun<T> cb:(Int -> T) { cb 1 }; "
                    "apply fun y:Int { {{ y }} }") == "1");

    // Each invocation executes the returned block once, even when the callback is reused.
    CHECK(interpret("use = fun cb:(Int -> Int) { cb 1; cb 2 }; "
                    "use fun y:Int { { 11; y } }") == "11;1;11;2");
    CHECK(interpret("ignore = fun cb:(Int -> Int) { 0 }; ignore fun y:Int { { 11; y } }") == "0");

    // The block runs before the returned function consumes its argument.
    CHECK(interpret("f = fun x:Int { { 11; fun y:Int { (x,y) } } }; g = f 1; 22; g 2") == "22;11;(1, 2)");
    CHECK(interpret("f = fun x:Int { { 11; fun () { 22; x } } }; f 1 ()") == "11;22;1");
    CHECK_THROWS_EC(interpret("use = fun cb:(Int -> Int) { cb 1 }; "
                              "use fun y:Int { { fun () { y } } }"), FunctionNotFound);  // arg: Int64 -> () -> Int64

    // Generic callback returning a block
    CHECK(interpret("use = fun cb:(Int -> Int) { cb 1; cb 2 }; use fun y { { 11; y } }") == "11;1;11;2");
    CHECK(interpret("use = fun cb { cb 1; cb 2 }; use fun y:Int { { 11; y } }") == "11;1;11;2");

    // Self-recursive type is detected
    CHECK_THROWS_EC(interpret("f = fun x:Int { f }; f 1"), MissingExplicitType);
}


TEST_CASE( "Overloaded functions", "[script][interpreter]" )
{
    const auto overloads = "f: Float -> Float = fun a { a }\n"
                           "f: String -> String = fun a { a }\n"
                           "f: Int -> Int = fun a { a }\n"s;
    CHECK_THROWS_EC(interpret(overloads + "f"), FunctionConflict,
                    "function cannot be uniquely resolved: f\n   Candidates:\n"
                    "   [0]  Float64 -> Float64\n   [0]  String -> String\n   [0]  Int64 -> Int64\n");
    CHECK(interpret(overloads + "f 3.0; f 1; f \"abc\";") == "3.0;1;\"abc\"");
    CHECK(interpret("f: <T> T -> T = fun a { a }\n"
                    "f: String -> String = fun a { \"xy\" }\n"
                    "f: Int -> Int = fun a { 2 }\n"
                    "f 3.f; f 1; f \"abc\";") == "3.0f;2;\"xy\"");
    CHECK(interpret_std("my_sort = fun<T> l:[T] -> [T] { sort(l) }; "   // let it infer the type
                        "my_sort : [Bool] -> [Bool] = fun xs { xs }; "  // must declare the specialized type on LHS
                        "my_sort : [Int] -> [Int] = fun xs { xs }; "
                        "my_sort [3,1,2]; my_sort [true,false,true]; my_sort ['c','a','b']")
                        == "[3, 1, 2];[true, false, true];['a', 'b', 'c']");
    CHECK_THROWS_EC(interpret("f = fun a:Int -> Int { a }\n"
                              "f = fun a:Float -> Float { a }"), RedefinedName);

    const auto wrapped_overloads = "f : Int -> Int = fun x { 9 }; "
                                   "f : () -> Int -> Int = fun{ fun x:Int { x } }; "s;
    CHECK_THROWS_EC(interpret(wrapped_overloads + "f"), FunctionConflict,
                    "function cannot be uniquely resolved: f\n   Candidates:\n"
                    "   [0]  Int64 -> Int64\n   [0]  () -> Int64 -> Int64\n");
    CHECK(interpret(wrapped_overloads + "f 7") == "9");
    CHECK(interpret_std(wrapped_overloads + "f:Void") == "()");  // Cast to Void -> delete
    CHECK(interpret_std(wrapped_overloads + "f:(Int -> Int)") == "f Int64 -> Int64");  // Cast to specific function type to choose overload
    CHECK(interpret_std(wrapped_overloads + "f:(Int -> Int) 1") == "9");
    CHECK(interpret_std(wrapped_overloads + "f:(() -> Int -> Int)") == "f () -> Int64 -> Int64");
    CHECK(interpret_std(wrapped_overloads + "f:(() -> Int -> Int) ()") == "<lambda_0> Int64 -> Int64");
    CHECK(interpret_std(wrapped_overloads + "f:(() -> Int -> Int) () 2") == "2");
    CHECK_THROWS_EC(interpret_std(wrapped_overloads + "f:Int"), FunctionConflict);
    CHECK(interpret(wrapped_overloads + "f()") == "<lambda_0> Int64 -> Int64" );
    CHECK(interpret(wrapped_overloads + "f () 42") == "42" );

    CHECK_THROWS_EC(interpret("f : () -> Int = fun{ 1 }; f : Int -> Int = fun x { 2 }; f"), FunctionConflict);
    CHECK(interpret("f : () -> Int = fun{ 1 }; f : Int -> Int = fun x { 2 }; f(); f 7") == "1;2");
    CHECK_THROWS_EC(interpret("f : Int -> Int = fun x { 2 }; f : () -> () -> Int = fun{ fun{ 1 } }; f"), FunctionConflict);
    CHECK(interpret("f : Int -> Int = fun x { 2 }; f : () -> () -> Int = fun{ fun{ 1 } }; f(); f()(); f 7") == "<lambda_0> () -> Int64;1;2");
    CHECK(interpret("f : () -> Int = fun{ 1 }; f : <T> T -> Int = fun x { 2 }; f (); f 42") == "1;2");
    CHECK(interpret("f : Int = 1; f : <T> T -> Int = fun x { 2 }; f (); f 42") == "1;2");
    CHECK_THROWS_EC(interpret("f : Int = 1; f : () -> Int = fun{ 2 }; f : <T> T -> Int = fun x { 3 }; f ()"), FunctionConflict);
    CHECK_THROWS_EC(interpret("f : () -> Int -> Int = fun{ 11; fun x:Int { x } }; "
                              "f : Float -> Int = fun x { 9 }; f 7"), FunctionNotFound);
    CHECK(interpret("f : () -> Int -> Int = fun{ 11; fun x:Int { x } }; "
                    "f : Float -> Int = fun x { 9 }; f () 7; f 1.0") == "11;7;9");

    // Overloaded function with forward declaration - only the first overload may be declared
    CHECK_THROWS_EC(interpret("decl f:Int->Int; f:String->String = fun a {a}; f:Int->Int = fun a {a}"), DeclarationTypeMismatch);
    CHECK(interpret("decl f:Int->Int; f:Int->Int = fun a {a}; f:String->String = fun a {a}; f 1; f \"abc\"") == "1;\"abc\"");

    // Variables are also functions and so can be overloaded
    CHECK(interpret_std("a:Int=2; a:String=\"two\";a:Int;a:String") == "2;\"two\"");
    CHECK_THROWS_EC(interpret_std("a:Int=2; a:String=\"two\";a:Int32"), FunctionConflict);
}


TEST_CASE( "Lexical scope", "[script][interpreter]" )
{
    CHECK(interpret("{a=1; b=2}") == "()");
    CHECK_THROWS_EC(interpret("{a=1; b=2} a"), UndefinedName);

    CHECK(interpret_std("x=1; y = { x + 2 }; y") == "3");
    CHECK(interpret_std("a=1; {b=2; {a + b}}") == "3");
    CHECK(interpret_std("a=1; f=fun b:Int {a + b}; f 2") == "3");

    // recursion
    CHECK(interpret_std("f=fun x:Int->Int { x; if x <= 1 then 0 else f (x-1) }; f 5") == "5;4;3;2;1;0");      // yield intermediate steps
    CHECK(interpret_std("f=fun n:Int->Int { if n == 1 then 1 else n * f (n-1) }; f 7") == "5040");      // factorial
    CHECK(interpret_std("f=fun x:Int->Int { if x < 2 then x else f (x-1) + f (x-2) }; f 7") == "13");   // Fibonacci number
    CHECK(interpret_std("my_reverse = fun<T> a:[T] -> [T] { if a.is_empty then [] else [a.last] + a.initial.my_reverse } ; my_reverse [1,2,3,4,5]") == "[5, 4, 3, 2, 1]");
    CHECK(interpret_std("my_map = fun<T,U> (f:(T->U), l:[T]) -> [U] { if l.is_empty then [] else [f (l!0)] + my_map (f, l.slice (start=1, stop=max())) } ; my_map (succ, [1,2,3])") == "[2, 3, 4]");
    CHECK(interpret_std("my_filter = fun<T> (f:(T->Bool), l:[T]) -> [T] { if l.is_empty then [] else ((if f(l.head) then [l.head] else []:[T]) + my_filter(f, l.tail)) } ; my_filter (fun x { x < 3 }, [1,5,2,4,3])") == "[1, 2]");

    // iteration (with tail-recursive functions)
    CHECK(interpret_std("fi=fun (prod:Int, cnt:Int, max:Int) -> Int { if cnt > max then prod else fi (cnt*prod, cnt+1, max) };\n"
                        "f=fun n:Int->Int { fi (1, 1, n) }; f 7") == "5040");  // factorial
    CHECK(interpret_std("fi=fun (a:Int, b:Int, n:Int) -> Int { if n==0 then b else fi (a+b, a, n-1) };\n"
                        "f=fun n:Int->Int { fi (1, 0, n) }; f 7") == "13");    // Fibonacci number
}


TEST_CASE( "If-expression", "[script][interpreter]" )
{
    CHECK(interpret_std("x = 3; if x < 0 then -1 else 1") == "1");
    CHECK(interpret_std("x = 3; if x < 0 then -1 if x > 1 then 1 else 0") == "1");

    // The result can be assigned
    CHECK(interpret_std("x = 3; y = if x < 0 then -1 else 1; x + y") == "4");

    // Types are inferred across conditional branches
    CHECK(interpret_std("choose = fun<T> a:[T] { if a.is_empty then []+[] else a }; "
                        "(choose ([]:[UInt16]), choose [42])") == "([], [42])");
    CHECK(interpret_std("choose = fun<T> a:[T] { if a.is_empty then [[]] if false then [a] else [[a!-1]] }; "
                        "(choose ([]:[UInt16]), choose [42])") == "([[]], [[42]])");
    CHECK(interpret_std("f=fun x{fun y{x+y}}; g=fun x{fun y{x-y}}; (if true then f 5 else g 5) 2") == "7");
}


TEST_CASE( "If-expression: Calls through nested conditionals", "[script][interpreter]" )
{
    // Generic lambdas need the argument of the enclosing conditional.
    CHECK(interpret("(if true then (if true then fun x {x} else fun x {x}) else fun x {x}) 42") == "42");

    // Forward the entire chain to generic references in the nested else branch.
    CHECK(interpret_std("f=fun x {fun y {x+y}}; g=fun x {fun y {x-y}}; "
                        "(if false then f else (if false then f else g)) 5 2") == "3");

    // Calls inside branches must produce functions without consuming the outer argument.
    CHECK(interpret("id=fun x {x}; f=fun a:Int {a}; g=fun a:Int {7}; "
                    "(if false then f else (if false then id f else id g)) 42") == "7");
}


TEST_CASE( "Casting", "[script][interpreter]" )
{
    CHECK(interpret("cast=fun String->Void {};\"drop this\":Void") == "()");
    CHECK(interpret_std("\"drop this\":Void") == "()");
    CHECK(interpret_std("{42}:Void") == "()");
    CHECK(interpret_std("(fun x { x + 1 }):Void") == "()");
    CHECK(interpret_std("\"drop this\":()") == "()");
    CHECK(interpret_std("\"noop\":String") == "\"noop\"");
    CHECK(interpret_std("42d:Int64") == "42");
    CHECK(interpret_std("42l:Int32") == "42d");
    CHECK(interpret_std("42:Int64") == "42");
    CHECK(interpret_std("42:Float32") == "42.0f");
    CHECK(interpret_std("42:Float64") == "42.0");
    CHECK(interpret_std("42:Float128") == "42.0q");
    CHECK(interpret_std("12.9:Int") == "12");
    CHECK(interpret_std("-12.9:Int") == "-12");
    CHECK(interpret_std("a = 42; a:Byte") == "42b");
    CHECK(interpret_std("(1 + 2):Int32") == "3d");
    CHECK(interpret_std("0:Bool") == "false");
    CHECK(interpret_std("42:Bool") == "true");
    CHECK(interpret_std("(42:Bool):Int") == "1");
    CHECK(interpret_std("!42:Bool") == "false");  // '!' is prefix operator, cast has higher precedence
    CHECK(interpret_std("-42:Bool") == "true");  // '-' is part of Int literal, not an operator
    CHECK_THROWS_EC(interpret_std("- 42:Bool"), FunctionNotFound);  // now it's operator and that's an error: "neg Bool" not defined
    CHECK(interpret_std("(- 42):Bool") == "true");
    CHECK(interpret_std("(cast 42):Int32") == "42d");
    CHECK(interpret_std("a:Int64 = cast 42d; a") == "42");
    CHECK(interpret_std("a:[Int] = cast []; a") == "[]");
    CHECK_THROWS_EC(interpret_std("cast 42"), FunctionConflict);  // must specify the result type
    CHECK(interpret_std("{23d}:Int") == "23");
    CHECK(interpret_std("(min()):Int32") == "-2147483648d");
    CHECK(interpret_std("(max()):UInt32") == "4294967295ud");
    CHECK(interpret_std("(min()):UInt128") == "0uq");
    CHECK(interpret_std("(max()):UInt128") == "340282366920938463463374607431768211455uq");
    CHECK(interpret_std("(min()):Int128") == "-170141183460469231731687303715884105728q");
    CHECK(interpret_std("(max()):Int128") == "170141183460469231731687303715884105727q");
    CHECK(interpret_std("a:Int = min(); a") == "-9223372036854775808");
    CHECK(interpret_std("f = fun<T> l:[T] -> T { foldr(l, add, max()) }; f([]:[Byte])") == "255b");
    CHECK_THROWS_EC(interpret_std("max()"), FunctionConflict);
    // [Char] <-> String
    CHECK(interpret_std("cast_to_string ['a','b','č']") == "\"abč\"");
    CHECK(interpret_std("['a','b','č']:String") == "\"abč\"");
    CHECK(interpret_std("cast_to_chars \"abč\"") == "['a', 'b', 'č']");
    CHECK(interpret_std("\"abč\":[Char]") == "['a', 'b', 'č']");
    // [Byte] <-> String
    CHECK(interpret_std("cast_to_string b\"fire\"") == "\"fire\"");
    CHECK(interpret_std("b\"fire\":String") == "\"fire\"");
    CHECK(interpret_std("cast_to_bytes \"fire\"") == "b\"fire\"");
    CHECK(interpret_std("\"fire\":[Byte]") == "b\"fire\"");
    // [Byte] <-> String (UTF-8)
    CHECK(interpret_std("cast_to_string b\"\\xc5\\x99e\\xc5\\xbe\"") == "\"řež\"");
    CHECK(interpret_std("b\"\\xc5\\x99e\\xc5\\xbe\":String") == "\"řež\"");
    CHECK(interpret_std("cast_to_bytes \"řež\"") == "b\"\\xc5\\x99e\\xc5\\xbe\"");
    CHECK(interpret_std("\"řež\":[Byte]") == "b\"\\xc5\\x99e\\xc5\\xbe\"");
    // "multi-cast" (parentheses are required)
    CHECK(interpret_std("((\"fire\":[Byte]):String):[Char]") == "['f', 'i', 'r', 'e']");
    // cast function call
    CHECK(interpret_std("empty_list = fun<T> Void->[T] { [] }; (empty_list()):[Int]") == "[]");  // specialize by casting
    // cast to type var T from outer scope
    CHECK(interpret_std("outer = fun<T> x:T { inner = fun y:Int { y:T }; inner 7 }; "
                        "outer 1d; outer 2uh") == "7d;7uh");
    // A tuple declaration supplies missing element types when there is no cast.
    CHECK(interpret("a:([Int], [Bool]) = ([], []); a") == "([], [])");
    // Each specialization supplies its own contextual tuple type.
    CHECK(interpret_std("pair=fun<T> x:T { ([], x):([T], T) }; (pair 42, pair true)") == "(([], 42), ([], true))");
    // cast non-generic function result to other type
    CHECK_THROWS_EC(interpret_std("x=fun ()->Int {42}; a:Float = x()"), FunctionNotFound);
    CHECK(interpret_std("x=fun ()->Int {42}; a:Float = cast(x()); a") == "42.0");
    CHECK(interpret_std("x=fun ()->Int {42}; (x()):Float") == "42.0");
    CHECK(interpret_std("size = (rows=25, cols=80); (size.rows):Float") == "25.0");
    CHECK_THROWS_EC(interpret_std("size = (rows=25, cols=80); size.rows:Float"), UndefinedName);  // it's seen as `size.(rows:Float)` and `rows` is a symbol visible only in context of the struct
    // A cast hints at the branch result, but a declaration still requires its type.
    CHECK(interpret_std("x=fun ()->Int {42}; (if true then x() else x()):Float") == "42.0");
    CHECK_THROWS_EC(interpret_std("x=fun ()->Int {42}; a:Float = if true then x() else x(); a"),
                    UnexpectedReturnType);
    // Argument bindings take precedence over a conflicting cast hint.
    CHECK(interpret_std("id=fun<T> x:T -> T {x}; x=fun ()->Int {42}; (id (x())):Float") == "42.0");
}


TEST_CASE( "Aggregate cast fallback", "[script][interpreter]" )
{
    const std::string list_cast = "instance Cast [Int] [Bool] { cast = fun x { [true] } }; ";
    CHECK(interpret_std(list_cast + "[1]:[Bool]") == "[true]");
    CHECK(interpret_std(list_cast + "f=fun ()->Int {1}; [f()]:[Bool]") == "[true]");
    CHECK_THROWS_EC(interpret_std(list_cast + "a:[Bool] = [1]; a"), DefinitionTypeMismatch);

    // Argument hints must not force individual elements to match the cast target.
    CHECK(interpret_std("instance Cast (Int,Int) (Bool,Bool) { cast = fun x { (true,false) } }; "
                        "f=fun ()->Int {1}; (f(),2):(Bool,Bool)") == "(true, false)");
    CHECK(interpret_std("instance Cast (a:Int) (a:Bool) { cast = fun x { (a=true) } }; "
                        "f=fun ()->Int {1}; (a=f()):(a:Bool)") == "(a=true)");
    CHECK(interpret_std("instance Cast (a:Int) (b:Bool) { cast = fun x { (b=true) } }; "
                        "(a=1):(b:Bool)") == "(b=true)");
    CHECK(interpret_std("(a=1):Void") == "()");

    // Different arities have no positional correspondence, including the empty tuple.
    CHECK(interpret_std("(1,2):Void") == "()");
    CHECK(interpret_std("instance Cast (Int,Int,Int) (Bool,Bool) { cast = fun x { (true,false) } }; "
                        "(1,2,3):(Bool,Bool)") == "(true, false)");
    CHECK(interpret_std("instance Cast (Int,Int) (a:Bool) { cast = fun x { (a=true) } }; "
                        "(1,2):(a:Bool)") == "(a=true)");

    // Required aggregate types retain their declaration and field diagnostics.
    CHECK_THROWS_EC(interpret("x:(Int,Int) = (1,2,3); x"), DefinitionTypeMismatch);
    CHECK_THROWS_EC(interpret("x:(a:Int) = (b=1); x"), StructUnknownKey);
    CHECK_THROWS_EC(interpret("x:(a:Int,b:Int=0) = (a=1,a=2); x"), StructDuplicateKey);
    CHECK_THROWS_EC(interpret("v=true; x:(a:Int) = (a=v); x"), StructKeyTypeMismatch);
}


TEST_CASE( "Initializer", "[script][interpreter]" )
{
    // fallback to cast - allows same operations unless user-defined init was found
    CHECK(interpret_std("Void(\"drop this\")") == "()");
    CHECK(interpret_std("Void {42}") == "()");
    CHECK(interpret_std("Void fun x { x + 1 }") == "()");
    CHECK(interpret_std("String \"noop\"") == "\"noop\"");
    CHECK(interpret_std("UInt 42") == "42u");
    CHECK(interpret_std("UInt (42)") == "42u");
    CHECK(interpret_std("UInt(42)") == "42u");
    CHECK(interpret_std("Int -12.9") == "-12");
    CHECK(interpret_std("a = 42; Byte a") == "42b");
    CHECK(interpret_std("UInt(1 + 2)") == "3u");
    CHECK(interpret_std("Bool 0") == "false");
    CHECK(interpret_std("Int (Bool 42)") == "1");
    CHECK(interpret_std("!Bool 42") == "false");  // '!' is prefix operator, init has higher precedence
    CHECK_THROWS_EC(interpret_std("-Bool 42"), FunctionNotFound);
    CHECK(interpret_std("Bool -42") == "true");
    CHECK(interpret_std("(init 42):UInt") == "42u");
    CHECK(interpret_std("a:UInt = init 42; a") == "42u");
    CHECK_THROWS_EC(interpret_std("init 42"), FunctionConflict);  // must specify the result type
    CHECK(interpret_std("String ['a','b','č']") == "\"abč\"");
    CHECK_THROWS_EC(interpret_std("[Char] \"abč\""), ParseError);
    // user-defined init
    CHECK(interpret_std("type MyType = (Int, String)\n"
                        "instance Init Int MyType {\n"
                        "    init = fun a { (a, \"Foo\"):MyType }\n"
                        "}\n"
                        "MyType(42)") == "MyType(42, \"Foo\")");
    // dot type init
    CHECK(interpret_std("(42).UInt") == "42u");
    CHECK(interpret_std("42 .UInt") == "42u");
    CHECK(interpret_std("a = 42; a.Byte") == "42b");
    CHECK(interpret_std("['a', 'b', 'c'].String") == "\"abc\"");
}


TEST_CASE( "String operations", "[script][interpreter]" )
{
    CHECK(interpret_std("string_equal (\"fire\", \"fire\")") == "true");
    CHECK(interpret_std("string_equal (\"fire\", \"water\")") == "false");
    CHECK(interpret_std("\"fire\" == \"fire\"") == "true");
    CHECK(interpret_std("\"fire\" != \"water\"") == "true");
    CHECK(interpret_std("string_compare (\"fire\", \"fire\")") == "0");
    CHECK(interpret_std("string_compare (\"fire\", \"earth\") .sign") == "1");
    CHECK(interpret_std("string_compare (\"fire\", \"air\") .sign") == "1");
    CHECK(interpret_std("string_compare (\"fire\", \"water\") .sign") == "-1");
    CHECK(interpret_std("\"fire\" > \"fire\"") == "false");
    CHECK(interpret_std("\"fire\" < \"fire\"") == "false");
    CHECK(interpret_std("\"fire\" >= \"fire\"") == "true");
    CHECK(interpret_std("\"fire\" <= \"fire\"") == "true");
    CHECK(interpret_std("\"fire\" > \"earth\"") == "true");
    CHECK(interpret_std("\"fire\" < \"air\"") == "false");
    CHECK(interpret_std("\"fire\" < \"water\"") == "true");
}


TEST_CASE( "Zero value", "[script][interpreter]" )
{
    // builtin intrinsic
    CHECK(interpret("z = fun Void -> Int { __zero __type_index<Int> }; z()") == "0");
    CHECK(interpret("z = fun Void -> UInt8 { __zero __type_index<UInt8> }; z()") == "0b");
    CHECK(interpret("z = fun Void -> Bool { __zero __type_index<Bool> }; z()") == "false");
    CHECK(interpret("z = fun Void -> String { __zero __type_index<String> }; z()") == R"("")");
    CHECK(interpret("z = fun Void -> [Int] { __zero __type_index<[Int]> }; z()") == "[]");
    CHECK(interpret("z = fun Void -> (Int, String) { __zero __type_index<(Int, String)> }; z()") == R"((0, ""))");
    // generic function (same as in std.fire)
    CHECK(interpret("z = fun<T> Void -> T { __zero __type_index<T> }; z<Int32>()") == "0d");
    CHECK(interpret("z = fun<T> Void -> T { __zero __type_index<T> }; z<[String]>()") == "[]");

    // standard library function
    CHECK(interpret_std("zero<Bool>()") == "false");
    CHECK(interpret_std("zero<Char>()") == R"('\x00')");
    CHECK(interpret_std("zero<Byte>()") == "0b");
    CHECK(interpret_std("zero<UInt8>()") == "0b");
    CHECK(interpret_std("zero<UInt16>()") == "0uh");
    CHECK(interpret_std("zero<UInt32>()") == "0ud");
    CHECK(interpret_std("zero<UInt64>()") == "0u");
    CHECK(interpret_std("zero<UInt128>()") == "0uq");
    CHECK(interpret_std("zero<Int8>()") == "0c");
    CHECK(interpret_std("zero<Int16>()") == "0h");
    CHECK(interpret_std("zero<Int32>()") == "0d");
    CHECK(interpret_std("zero<Int64>()") == "0");
    CHECK(interpret_std("zero<Int128>()") == "0q");
    CHECK(interpret_std("zero<Float32>()") == "0.0f");
    CHECK(interpret_std("zero<Float64>()") == "0.0");
    CHECK(interpret_std("zero<Float128>()") == "0.0q");
    CHECK(interpret_std("zero<String>()") == R"("")");
    CHECK(interpret_std("zero<Bytes>()") == R"(b"")");
    CHECK(interpret_std("zero<TypeIndex>()") == "<type_index:no_index>");
    CHECK(interpret_std("zero<[Int]>()") == "[]");
    CHECK(interpret_std("zero<(Int, String)>()") == R"((0, ""))");
    CHECK(interpret_std("type X = Int; zero<X>()") == "0");
    CHECK(interpret_std(R"(type HasDefaults = (number:Int=42, text:String="default"); zero<HasDefaults>())")
          == R"(HasDefaults(number=0, text=""))");

    // inferred type and use in expressions
    CHECK(interpret_std("zero<Int>") == "zero () -> Int64");
    CHECK(interpret_std("zero<Int>()") == "0");
    CHECK(interpret_std("a:Int = zero(); a") == "0");
    CHECK(interpret_std("zero() + 1") == "1");
    CHECK(interpret_std("1 + zero()") == "1");
    CHECK(interpret_std("zero() + [1]") == "[1]");
    CHECK(interpret_std("[1] + zero()") == "[1]");
    CHECK(interpret_std("sum_acc([1, 2], zero())") == "3");
    CHECK(interpret_std("zero<Void>()") == "()");
    CHECK_THROWS_EC(interpret_std("zero<(Int -> Int)>()"), NotImplemented);  // There is no null function object. (What would it return when called?)
    CHECK(interpret_std("zero<(Int -> Int)>") == "zero () -> Int64 -> Int64");  // Not evaluated, not error.
}


TEST_CASE( "List subscript", "[script][interpreter]" )
{
    // custom implementation (same as in std.fire)
    CHECK(interpret("__type_index<Void>") == "<type_index:0/0>");
    CHECK_THROWS_EC(interpret("__type_index<X>"), UndefinedTypeName);
    CHECK(interpret("subscript = fun<T> ([T], Int) -> T { __list_subscript __type_index<T> }; subscript ([1,2,3], 1)") == "2");
    // std implementation
    CHECK(interpret_std("subscript ([1,2,3], 1)") == "2");
    CHECK(interpret_std("[1,2,3] .subscript 0") == "1");
    CHECK(interpret_std("[1,2,3] ! 2") == "3");
    CHECK_THROWS_EC(interpret_std("[1,2,3]!3"), IndexOutOfBounds);
    CHECK(interpret_std("['a','b','c'] ! 1") == "'b'");
    CHECK(interpret_std("l=[1,2,3,4,5]; l!0 + l!1 + l!2 + l!3 + l!4") == "15");  // inefficient sum
    CHECK(interpret_std("[[1,2],[3,4],[5,6]] ! 1 ! 0") == "3");
    CHECK(interpret_std("head = fun l:[Int] -> Int { l!0 }; head [1,2,3]") == "1");
    CHECK(interpret_std("head = fun<T> l:[T] -> T { l!0 }; head ['a','b','c']") == "'a'");
    CHECK(interpret_std("xs=[fun{99;42}]; (xs ! 0)()") == "99;42");
    CHECK(interpret_std("xs=[fun x:Int {x}]; (xs ! 0) 42") == "42");
    CHECK(interpret_std("xs=[fun{fun{42}}]; (xs ! 0)()()") == "42");
    CHECK_THROWS_EC(interpret_std("([42] ! 0)()"), UnexpectedArgument, "", ":1:11");
}


TEST_CASE( "List slice", "[script][interpreter]" )
{
    CHECK(interpret("slice = fun<T> ([T], (start:Int, stop:Int, step:Int)) -> [T] { __list_slice __type_index<T> }; [1,2,3,4,5] .slice (1, 4, 1)") == "[2, 3, 4]");
    // step=0 -- pick one element for a new list
    CHECK(interpret_std("[1,2,3,4,5] .slice (start=3, stop=(max()):Int, step=0)") == "[4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (3, (max()):Int, (max()):Int)") == "[4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (3, (min()):Int, (min()):Int)") == "[4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (0, (max()):Int, 1)") == "[1, 2, 3, 4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (1, (max()):Int, 1)") == "[2, 3, 4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (3, (max()):Int, 1)") == "[4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (5, (max()):Int, 1)") == "[]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (-1, (max()):Int, 1)") == "[5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (-2, (max()):Int, 1)") == "[4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (-5, (max()):Int, 1)") == "[1, 2, 3, 4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((min()):Int, (max()):Int, 1)") == "[1, 2, 3, 4, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((min()):Int, (max()):Int, 2)") == "[1, 3, 5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((min()):Int, (max()):Int, 3)") == "[1, 4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (2, 4, 1)") == "[3, 4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (1, 4, 2)") == "[2, 4]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((max()):Int, (min()):Int, -1)") == "[5, 4, 3, 2, 1]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((max()):Int, (min()):Int, -2)") == "[5, 3, 1]");
    CHECK(interpret_std("[1,2,3,4,5] .slice ((max()):Int, (min()):Int, -3)") == "[5, 2]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (4, 3, -1)") == "[5]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (4, 1, -1)") == "[5, 4, 3]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (-1, -4, -1)") == "[5, 4, 3]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (5, 1, 1)") == "[]");
    CHECK(interpret_std("[1,2,3,4,5] .slice (1, 5, -1)") == "[]");
    CHECK(interpret_std("[]:[Int] .slice (0, 5, 1)") == "[]");
    CHECK(interpret_std("tail [1,2,3]") == "[2, 3]");
    // heap-allocated type
    CHECK(interpret_std("[[1],[2],[3],[4],[5]] .slice (4, -6, -2)") == "[[5], [3], [1]]");
    CHECK(interpret_std("[[1],[2],[3],[4],[5]] .slice (2, 4, 1)") == "[[3], [4]]");
    // shared list storage
    CHECK(interpret_std("f = fun xs:[Int] { (xs .slice (4, 2, -1), xs) }; f [1,2,3,4,5]") == "([5, 4], [1, 2, 3, 4, 5])");
    CHECK(interpret_std("f = fun xs:[Int] { (xs .slice (4, 2, 1), xs) }; f [1,2,3,4,5]") == "([], [1, 2, 3, 4, 5])");
    CHECK(interpret_std("f = fun xs:[Int] { (xs .slice (2, 4, 1), xs) }; f [1,2,3,4,5]") == "([3, 4], [1, 2, 3, 4, 5])");
    CHECK(interpret_std("f = fun xs:[Int] { (xs .slice (8, 10, 1), xs) }; f [1,2,3,4,5]") == "([], [1, 2, 3, 4, 5])");
    CHECK(interpret_std("f = fun xs:[Int] { (xs .slice (4, 2, 2), xs) }; f [1,2,3,4,5]") == "([], [1, 2, 3, 4, 5])");
}


TEST_CASE( "Contiguous list slice moves overlapping strings in place", "[script]" )
{
    const auto type = ti_string();
    ListV list(5, type);
    const auto* original = list.raw_data();
    size_t i = 0;
    for (std::string_view s : {"a", "b", "c", "d", "e"})
        list.set_value(i++, Value(s));

    list.slice(1, 4, 1, type);
    CHECK(list.raw_data() == original);
    REQUIRE(list.length() == 3);
    CHECK(list.value_at(0, type).get_string() == "b");
    CHECK(list.value_at(1, type).get_string() == "c");
    CHECK(list.value_at(2, type).get_string() == "d");
    list.slice(10, 12, 1, type);
    CHECK(list.length() == 0);
    list.slot.decref();
}


TEST_CASE( "List slice reuses unique storage", "[script]" )
{
    const int32_t values[] = {1, 2, 3, 4, 5};
    ListV list(5, ti_int32(), values);
    const auto* original = list.raw_data();
    list.slice(4, -6, -2, ti_int32());
    CHECK(list.raw_data() == original);
    CHECK(list.length() == 3);
    const int32_t expected[] = {5, 3, 1};
    CHECK(std::memcmp(list.raw_data(), expected, sizeof(expected)) == 0);
    list.slice(3, 4, 0, ti_int32());
    CHECK(list.length() == 0);
    list.slot.decref();
}


TEST_CASE( "List sort reuses unique storage", "[script]" )
{
    const int32_t values[] = {3, -1, 2, -1};
    ListV list(4, ti_int32(), values);
    const auto* original = list.raw_data();
    list.sort(ti_int32());
    CHECK(list.raw_data() == original);
    const int32_t expected[] = {-1, -1, 2, 3};
    CHECK(std::memcmp(list.raw_data(), expected, sizeof(expected)) == 0);
    list.slot.decref();
}


TEST_CASE( "List sort", "[script][interpreter]" )
{
    CHECK(interpret_std("sort ([]:[Int])") == "[]");
    CHECK(interpret_std("sort [1]") == "[1]");
    CHECK(interpret_std("[3,1,2].sort_by") == "[1, 2, 3]");
    CHECK(interpret_std("xs = [3,-1,2,-1]; (sort xs, xs)") == "([-1, -1, 2, 3], [3, -1, 2, -1])");
    CHECK(interpret_std("sort [3u,1u,2u]") == "[1u, 2u, 3u]");
    CHECK(interpret_std("sort [1.5,-2.5,0.5]") == "[-2.5, 0.5, 1.5]");
    CHECK(interpret_std("xs = [3,1,2]; (sort_by(xs, lt), sort_by(xs, gt))") == "([1, 2, 3], [3, 2, 1])");
    // Group even numbers first, preserving the original order within each group.
    CHECK(interpret_std("sort_by([3,4,1,2], fun (a:Int,b:Int) { a % 2 < b % 2 })") == "[4, 2, 3, 1]");
    CHECK(interpret_std("sort [true,false,true]") == "[false, true, true]");
    CHECK(interpret_std("sort_by(['č','a','z'], gt)") == "['č', 'z', 'a']");  // by Unicode codepoint
    CHECK(interpret_std("sort [type_index<String>(),type_index<Int>()]") == "[<type_index:0/11>, <type_index:0/16>]");
    CHECK(interpret_std("__list_can_sort(type_index<(Int,Int)>())") == "false");
    CHECK(interpret_std(R"(sort ["bb", "a", "ccc"])") == R"(["a", "bb", "ccc"])");
    CHECK_THROWS_EC(interpret_std(R"(sort_native_lt ["bb", "a"])"), NotImplemented);
    // NaNs placed after positive infinity
    CHECK(interpret_std("n = 0.0f / 0.0f; sort [n, 2.0f, 1.0f / 0.0f, n, -3.0f, -1.0f / 0.0f]")
          == "[-inff, -3.0f, 2.0f, inff, nanf, nanf]");
    CHECK(interpret_std("n = 0.0 / 0.0; sort [n, 2.0, 1.0 / 0.0, n, -3.0, -1.0 / 0.0]")
          == "[-inf, -3.0, 2.0, inf, nan, nan]");
    CHECK(interpret_std("n = 0.0q / 0.0q; sort [n, 2.0q, 1.0q / 0.0q, n, -3.0q, -1.0q / 0.0q]")
          == "[-infq, -3.0q, 2.0q, infq, nanq, nanq]");
    // Sorting requires `Ord T` only when the comparator is omitted.
    const std::string sort_x = "type X = Int; xs = [3:X,1:X,2:X]; cmp = fun (a:X,b:X) { (a:Int) < (b:Int) }; ";
    CHECK(interpret_std(sort_x + "sort_by(xs, cmp)") == "[1, 2, 3]");
    CHECK(interpret_std(sort_x + "insertion_sort(xs, cmp)") == "[1, 2, 3]");
    CHECK_THROWS_EC(interpret_std(sort_x + "sort_by(xs=xs)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret_std(sort_x + "sort xs"), FunctionNotFound);
}


TEST_CASE( "List concat", "[script][interpreter]" )
{
    // custom implementation
    CHECK(interpret("concat = fun<T> ([T], [T]) -> [T] { __list_concat __type_index<T> }; concat ([1,2,3], [4,5])") == "[1, 2, 3, 4, 5]");
    // std implementation uses operator `+`
    CHECK(interpret_std("[1,2,3] + [4,5]") == "[1, 2, 3, 4, 5]");
    CHECK_THROWS_EC(interpret_std("[] + []"), UnexpectedGenericFunction);  // the type must be specified or deduced
    CHECK(interpret_std("[]:[Int] + []:[Int]") == "[]");  // result type is [Int]
    CHECK(interpret_std("[1,2,3] + []") == "[1, 2, 3]");  // second argument type is deduced from function args
    CHECK(interpret_std("[] + [1,2,3]") == "[1, 2, 3]");
    // heap-allocated elements
    CHECK(interpret_std(R"(["a", "bb", "ccc"] + ["dd", "e"])") == R"(["a", "bb", "ccc", "dd", "e"])");
    CHECK(interpret_std("[[1,2], [3,4]] + [[5,6]]") == "[[1, 2], [3, 4], [5, 6]]");
}


TEST_CASE( "List map", "[script][interpreter]" )
{
    CHECK(interpret_std("map ([]:[Int], succ)") == "[]");
    CHECK(interpret_std("map([41], succ)") == "[42]");
    CHECK(interpret_std("[1,2,3].map succ") == "[2, 3, 4]");
}


TEST_CASE( "List operations", "[script][interpreter]" )
{
    const std::string nums = "nums = [1, 2, 3, 4, 5]; empty: [Int] = []; ";
    CHECK(interpret_std(nums + "len nums") == "5u");
    CHECK(interpret_std(nums + "is_empty nums") == "false");
    CHECK(interpret_std(nums + "is_empty empty") == "true");
    CHECK(interpret_std(nums + "head nums") == "1");
    CHECK_THROWS_EC(interpret_std(nums + "head empty"), IndexOutOfBounds);
    CHECK(interpret_std(nums + "tail nums") == "[2, 3, 4, 5]");
    CHECK(interpret_std(nums + "tail empty") == "[]");
    CHECK(interpret_std(nums + "last nums") == "5");
    CHECK_THROWS_EC(interpret_std(nums + "last empty"), IndexOutOfBounds);
    CHECK(interpret_std(nums + "initial nums") == "[1, 2, 3, 4]");
    CHECK(interpret_std(nums + "initial empty") == "[]");
    CHECK(interpret_std(nums + "take 3 nums") == "[1, 2, 3]");
    CHECK(interpret_std(nums + "take 3 nums") == "[1, 2, 3]");
    CHECK(interpret_std(nums + "take 10 nums") == "[1, 2, 3, 4, 5]");
    CHECK(interpret_std(nums + "drop 3 nums") == "[4, 5]");
    CHECK(interpret_std(nums + "drop 10 nums") == "[]");
    CHECK(interpret_std(nums + "reverse nums") == "[5, 4, 3, 2, 1]");
    CHECK(interpret_std(R"(reverse ["a", "bb", "ccc"])") == R"(["ccc", "bb", "a"])");
    CHECK(interpret_std(R"(xs = ["a", "bb", "ccc"]; (reverse xs, xs))")
          == R"((["ccc", "bb", "a"], ["a", "bb", "ccc"]))");  // not in-place
    CHECK(interpret_std("reverse ([]:[Int])") == "[]");
    CHECK(interpret_std("reverse [1]") == "[1]");
    CHECK(interpret_std("[1,5,2,4,3] .filter (fun x { x < 3 })") == "[1, 2]");
    CHECK(interpret_std("[1,5,2,4,3] .filter (fun x { x >= 3 })") == "[5, 4, 3]");
    CHECK(interpret_std("[1,5,2,4,3] .filter (fun x { x < 0 })") == "[]");
    CHECK(interpret_std("foldr ([]:[Int], fun (x, acc) { x - acc }, 7)") == "7");
    CHECK(interpret_std("foldr ([1,2,3], fun (x, acc) { x - acc }, 0)") == "2");
    CHECK(interpret_std("foldr ([1,2,3], fun (item, total) { item + total }, 0)") == "6");
    CHECK(interpret_std("foldr ([1,2,3], add, 0)") == "6");
    CHECK(interpret_std("foldr ([3,1,2], smaller, 4)") == "1");
    CHECK_THROWS_EC(interpret_std("smaller(x=1, acc=2)"), FunctionNotFound);
    CHECK(interpret_std("dotfoldr = fun<T,U> (xs:[T], rhs:(f:((x:T, acc:U)->U), z:U)) -> U { foldr(xs, rhs.f, rhs.z) };"
                        "[1,2,3] .dotfoldr(add, 0)") == "6");
    CHECK(interpret_std(R"(foldr (["a","b"], add, "!"))") == R"("ab!")");
    CHECK(interpret_std("foldr ([[1],[2,3]], add, []:[Int])") == "[1, 2, 3]");
    CHECK_THROWS_EC(interpret_std("foldr ([true], add, false)"), FunctionNotFound);
    CHECK(interpret_std(R"(foldr ([true,false], fun (x, acc) { if x then "T" + acc else "F" + acc }, "!"))") == R"("TF!")");
    CHECK(interpret_std(nums + "min_elem nums") == "1");
    CHECK(interpret_std(nums + "max_elem nums") == "5");
    CHECK(interpret_std("[1, 5, 2, 4, 3].min_elem") == "1");
    CHECK(interpret_std("[1, 5, 2, 4, 3].max_elem") == "5");
    CHECK(interpret_std("min_elem ([]:[Int]) == max()") == "true");
    CHECK(interpret_std("max_elem ([]:[Int]) == min()") == "true");
    CHECK(interpret_std(nums + "sum nums") == "15");
    CHECK(interpret_std("(sum([1, 2]), []:[Byte].sum, sum_acc([1, 2], 10), sum [3b, 4b])") == "(3, 0b, 13, 7b)");
    // CHECK(interpret_std(nums + "cat (nums, [6, 7])") == "[1, 2, 3, 4, 5, 6, 7]");
    // CHECK(interpret_std(R"(cat ("hello", [' '], "world"))") == R"("hello world")");
    // CHECK(interpret_std(nums + "cons (0, nums)") == "[0, 1, 2, 3, 4, 5]");

    // ranges and comprehensions
    // CHECK(interpret_std("[1..10].len") == "10u");
    // CHECK(interpret_std("['a'..'z'].len") == "26u");
    // CHECK(interpret_std("[2*x for x in [1..10] if x > 3]") == "[8, 10, 12, 14, 16, 18, 20]");
    // CHECK(interpret_std("[2*x | x <= [1..10], x > 3]") == "[8, 10, 12, 14, 16, 18, 20]");
}


TEST_CASE( "Type classes", "[script][interpreter]" )
{
    CHECK(interpret("class XEq T { xeq : (T, T) -> Bool }; "
                    "instance XEq Int32 { xeq = { __equal 0x88 } }; "
                    "xeq (1d, 2d)") == "false");
    // Instance function may reference the method that is being instantiated
    CHECK(interpret("class Ord T (Eq T) { lt : (T, T) -> Bool }; "
                    "instance Ord Int { lt = { __less_than 0x99 } }; "
                    "instance Ord String { lt = fun (a, b) { string_compare (a, b) < 0 } }; "
                    "\"a\" < \"b\"") == "true");
    // Instantiate type class from another module
    CHECK(interpret_std("type B = Bool; instance Ord B { lt = { __less_than 0x11 }; gt = {false}; le = {false}; ge = {false} }; "
                        "false:B < true:B; 2 < 1") == "true;false");
    // Same method name in two classes, at different positions
    const std::string class_a = "class A T { z : T -> Int; m : T -> String }; ";
    const std::string class_b = "class B T { m : T -> Int }; ";
    const std::string same_method = R"(instance<T> A [T] { z = fun t { 1 }; m = fun t { "x" } }; )"
                                    "instance B Int { m = fun t { 2 } }; (m [5], m 5)";
    CHECK(interpret(class_a + class_b + same_method) == R"(("x", 2))");
    CHECK(interpret(class_b + class_a + same_method) == R"(("x", 2))");

    // Specialize generic instance
    CHECK(interpret("class XCls T R {\n"
                    "  fn1 : T -> R\n"
                    "  fn2 : R -> Int\n"
                    "}\n"
                    "instance<T> XCls T Int {\n"
                    "  fn1 = fun a:T -> Int { 1 }\n"  // generic method
                    "  fn2 = fun a:Int -> Int { 2 }\n"  // already concrete, not being specialized
                    "}\n"
                    "fn1 42u; "  // creates specialized instance XCls UInt Int
                    "fn2 42; "   // calls function from generic instance XCls T Int (which uses only the second arg which is already concrete)
                    "__module.__n_fn"  // 1 for main, 2 for generic fns in class, 2 for fns in instance<T>, 1 for specialized fn1
                    ) == "1;2;6u");

    // Instance calls also accept complete tuples.
    const std::string instance = "class X T { f : (a:T,b:T) -> T }; instance X Int { f = fun (a,b) { a } }; ";
    CHECK(interpret(instance + "f(1,2)") == "1");
    CHECK(interpret(instance + "p=(1,2); f p") == "1");
    // Field names in the implementation are local. The instance type doesn't have them.
    const std::string measure = "class M T { m : T -> Int }; instance M Int { m = fun x { x } }; ";
    const std::string measure_pair = measure + "instance<T,U> M (T,U) { m = fun (a,b) { 10 * m a + m b } }; ";
    CHECK(interpret_std(measure + "instance M (Int,Int) { m = fun (a,b) { 10 * a + b } }; p=(1,2); (m p, m (1,2), (1,2) .m)") == "(12, 12, 12)");
    CHECK(interpret_std(measure_pair + "p=(1,2); (m p, m (1,2))") == "(12, 12)");
    CHECK(interpret_std(measure_pair + "m (if true then (1,2) else (3,4))") == "12");
    CHECK(interpret_std(measure_pair + "f=fun<T> x:T { m (x,x) }; f 3") == "33");
    CHECK(interpret_std(measure_pair + "f:(Int,Int)->Int = m; f (1,2)") == "12");
    CHECK(interpret_std(measure_pair + "ap = fun<T> (f:(T->Int), x:T) { f x }; ap (m, (1,2))") == "12");
    CHECK(interpret_std(measure + "instance<T> M [T] { m = fun p { m (p!0) } }; f:[Int]->Int = m; f [1,2]") == "1");
    CHECK_THROWS_EC(interpret_std(measure_pair + "m (a=1,b=2)"), FunctionNotFound);
    CHECK(interpret_std(measure_pair + "(m ((1,2),(3,4)), m ((1,2),3))") == "(154, 123)");
    CHECK(interpret_std(measure + "instance M (x:Int,y:Int) { m = fun (a,b) { 10 * a + b } }; p=(x=1,y=2); (m p, m (x=1,y=2))") == "(12, 12)");
    CHECK(interpret("class S T { s : T -> T }; instance<T> S (T,T) { s = fun (a,b) { (b,a) } }; (s (1,2), s (s (1,2)))") == "((2, 1), (1, 2))");
    CHECK(interpret_std("class Q T { q : T -> T -> Int }; "
                        "instance Q (Int,Int) { q = fun (a,b) { fun (c,d) { 1000*a + 100*b + 10*c + d } } }; "
                        "q (1,2) (3,4)") == "1234");
    // Names and defaults of the parameters declared by the class still apply.
    CHECK(interpret("class C T { g:(x:T, y:T)->Int }; instance C Int { g = fun (x, y=7) { y } }; g (x=3)") == "7");
}


TEST_CASE( "Type classes: method name resolution", "[script][interpreter]" )
{
    // Method name wins over struct member accessor
    const std::string method = "class Measure T { measure : T -> Int }; "
                               "instance Measure Int { measure = fun x { 7 } }; ";
    const std::string field = "row = (measure=42); ";
    CHECK(interpret(method + field + "measure 1") == "7");
    CHECK_THROWS_EC(interpret(method + field + "row.measure"), FunctionNotFound);
    CHECK(interpret(method + "type Row = (measure:Int); "
                              "instance Measure Row { measure = fun x { 8 } }; "  // method on the same struct
                              "row:Row = (measure=42); row.measure") == "8");     // the method, not member access
    CHECK(interpret("row = (lt=42); row.lt") == "42");  // lt from std not imported
    CHECK_THROWS_EC(interpret_std("row = (lt=42); row.lt"), UnexpectedArgumentType);
    CHECK_THROWS_EC(interpret_std("row = (lt=fun x:Int { x }); (row.lt) 42"), UnexpectedArgumentType);
    CHECK_THROWS_EC(interpret_std("read_lt = fun<T> row:(lt:T) -> T { row.lt }; read_lt(lt=42)"), UnexpectedArgumentType);
    // Direct parameter name wins over a method
    CHECK(interpret_std("read_lt = fun<T> (lt:T) -> T { lt }; read_lt(lt=42)") == "42");
    // Operators resolve to methods, never parameters or ordinary functions
    CHECK(interpret_std("read_lt = fun<T> (lt:T) -> T { 1<2; lt }; read_lt(lt=42)") == "true;42");
    CHECK(interpret_std("lt = fun<T> (T,T) -> Bool { 11; false }; 1 < 2") == "true");

    // A parameter registers a field name in this module. The imported method
    // remains available both as a callback and via the comparison operator.
    const std::string compare = "compare = fun<T> (x:T, y:T, lt:((T,T)->Bool)) -> Bool { lt(x,y) }; ";
    CHECK(interpret_std(compare + "compare(1,2,lt); compare(1,2,fun(x:Int,y:Int)->Bool{y<x})") == "true;false");
}


TEST_CASE( "Declarations with optimizations", "[script][optimizer]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(flags);
        context().interpreter.configure(flags);

        // A declaration has no expression to fold
        CHECK(interpret_std("decl n:Int; n = 3 + 4; n") == "7");
        CHECK(interpret_std("decl f:Int->Int; w = fun x { f x }; f = fun x:Int { x + 1 }; w 7") == "8");
        CHECK(interpret_std("decl f:<T> T->T; f = fun x { x }; f 7") == "7");
        CHECK(interpret_std("g = fun a:Int { decl f:Int->Int; w = fun x:Int { f x }; f = fun x:Int { x + a }; w 7 }; g 1") == "8");
    }
}


TEST_CASE( "Non-generic local functions in a generic function", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(flags);
        context().interpreter.configure(flags);

        // The local function is specialized only once, all references use the same specialization
        CHECK(interpret_std("g = fun a { f = fun n:Int { a; n }; f 1; f 2 }; g 1") == "1;1;1;2");
        CHECK(interpret_std("g = fun a { f = fun n:Int { (n, a) }; h = f; (f 1, h 2, f 3) }; (g 1, g \"x\")")
              == R"((((1, 1), (2, 1), (3, 1)), ((1, "x"), (2, "x"), (3, "x"))))");

        // Recursion
        CHECK(interpret_std("g = fun a { f = fun n:Int { a; if n > 0 then f (n - 1) else 0 }; f 2 }; g 1") == "1;1;1;0");
        CHECK(interpret_std("g = fun a { f = fun n:Int -> Int { if n > 0 then { a; f (n - 1) } else 0 }; f 2 }; g 1") == "1;1;0");
        CHECK(interpret_std("g = fun a { f = fun n:Int { if n > 0 then f (n - 1) else a }; (f 2, f 0) }; (g 1, g \"x\")") == R"(((1, 1), ("x", "x")))");
        CHECK(interpret_std("g = fun (a,b) { decl f:Int->Int; h = fun n:Int -> Int { a + f n }; "
                            "f = fun n:Int -> Int { if n > 0 then h (n - 1) else b }; (f 2, h 1) }; g (10,20)") == "(40, 40)");
        CHECK(interpret_std("g = fun a { decl f:<T> (T,Int)->Int; h = fun (x,n:Int) -> Int { a; f (x, n) }; "
                            "f = fun (x,n:Int) -> Int { if n > 0 then h (\"s\", n - 1) else 0 }; f (1,2) }; g 1") == "1;1;0");

        // The function is used as a value
        CHECK(interpret_std("g = fun a { f = fun n:Int { a; n }; f }; (g \"x\") 1") == "\"x\";1");
        CHECK(interpret_std("g = fun a { f = fun n:Int { if n > 0 then f (n - 1) else a }; f }; (g \"x\") 2") == "\"x\"");
        CHECK(interpret_std("g = fun a { f = fun n:Int { (a, n) }; [f, f] }; l = g \"x\"; (l!1) 3") == R"(("x", 3))");
        CHECK(interpret_std("use = fun cb:(Int->Int) { cb 5 }; g = fun a { f = fun n:Int -> Int { a; n }; use f + f 1 }; g \"x\"") == "\"x\";\"x\";6");
    }
}


TEST_CASE( "Recursion of local functions with captured variables", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(flags);
        context().interpreter.configure(flags);

        // The captured variable can be used before or after the recursive call
        CHECK(interpret_std("g = fun (a:Int,b:Int) { f = fun n:Int -> Int { if n == 0 then b else 1 + f (n - 1) }; f 5 }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a:Int,b:Int) { f = fun n:Int -> Int { if n > 0 then 1 + f (n - 1) else b }; f 5 }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a,b) { f = fun (x, n:Int) -> Int { if n == 0 then b else 1 + f (x, n - 1) }; f (\"s\", 5) }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a,b) { f = fun (x, n:Int) -> Int { if n > 0 then 1 + f (x, n - 1) else b }; f (\"s\", 5) }; g (10,20)") == "25");

        // Heap values, more specializations
        CHECK(interpret_std("g = fun (a,b) { f = fun n:Int { if n > 0 then f (n - 1) else (b,a) }; f 3 }; (g (\"x\",1), g ([1,2],\"y\"))")
              == R"(((1, "x"), ("y", [1, 2])))");

        // Called from a block or a function nested in the local function
        CHECK(interpret_std("g = fun (a:Int,b:Int) { f = fun n:Int -> Int { if n > 0 then { 1 + f (n - 1) } else b }; f 5 }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a:Int,b:Int) { f = fun n:Int -> Int { h = fun m:Int -> Int { f (m - 1) }; "
                            "if n > 0 then 1 + h n else b }; f 5 }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a:Int,b:Int) { f = fun n:Int -> Int { k = fun m:Int -> Int { if m > 0 then n + f (m - 1) else b }; "
                            "if n > 0 then 1 + k n else a }; f 2 }; g (10,20)") == "15");

        // Mutual recursion
        CHECK(interpret_std("g = fun (a:Int,b:Int) { decl f: Int -> Int; h = fun n:Int -> Int { f n }; "
                            "f = fun n:Int -> Int { if n > 0 then 1 + h (n - 1) else b }; f 5 }; g (10,20)") == "25");
        CHECK(interpret_std("g = fun (a:Int,b:Int) { decl f: Int -> Int; h = fun n:Int -> Int { a + f n }; "
                            "f = fun n:Int -> Int { if n > 0 then 1 + h (n - 1) else b }; f 2 }; g (10,20)") == "42");
        CHECK(interpret_std("g = fun (a:Int,b:Int) { decl h: Int -> Int; f = fun n:Int -> Int { if n > 0 then 1 + h (n - 1) else b }; "
                            "h = fun n:Int -> Int { a + f n }; (f 2, h 2) }; g (10,20)") == "(42, 52)");
        CHECK(interpret_std("g = fun (a:Int,b:Int,c:String) { decl f: Int -> String; p = fun n:Int -> String { if a > 0 then f n else c }; "
                            "q = fun n:Int -> String { if b > 0 then p n else c }; "
                            "f = fun n:Int -> String { if n > 0 then q (n - 1) else c }; f 3 }; g (10,20,\"end\")") == R"("end")");

        // The function is used also as a value
        CHECK(interpret_std("g = fun b:Int { f = fun n:Int -> Int { if n > 0 then 1 + f (n - 1) else b }; f }; h = g 20; (h 5, h 0)") == "(25, 20)");
        CHECK(interpret_std("apply = fun (cb:(Int->Int), n:Int) { cb n }; "
                            "g = fun (a:Int,b:[Int]) { f = fun n:Int -> Int { if n > 0 then a + apply (f, n - 1) else b!1 }; f 3 }; g (10,[1,2])") == "32");

        // The enclosing function is called recursively, each call has its own variables
        CHECK(interpret_std("g = fun (a:Int,b:Int) -> Int { f = fun n:Int -> Int { if n > 0 then a + f (n - 1) else if b > 0 then g (a + 1, b - 1) else 0 }; "
                            "f 2 }; g (1,2)") == "12");
    }
}


TEST_CASE( "Recursion with different types", "[script][interpreter]" )
{
    // Instance for nested tuples and lists
    const std::string count = "class Count T { count : T -> Int }; instance Count Int { count = fun x { 1 } }; "
                              "instance<T> Count [T] { count = fun l { 10 * count (l!0) } }; "
                              "instance<T,U> Count (T,U) { count = fun (a,b) { count a + count b } }; ";
    CHECK(interpret_std(count + "count (1,(2,(3,(4,5))))") == "5");
    CHECK(interpret_std(count + "count [[[1]]]") == "1000");
    CHECK(interpret_std(count + "count ([1],([[2]],3))") == "111");
    CHECK(interpret_std(count + "x=((1,2),3); (count x, count (1,2), count x)") == "(3, 2, 3)");
    CHECK(interpret_std(count + "f:((Int,Int),Int)->Int = count; f ((1,2),3)") == "3");
    CHECK_THROWS_EC(interpret_std(count + "count ((1,2),true)"), FunctionNotFound);

    // The method returns the same type. The nested call must not fix T to Int.
    const std::string inc = "class Inc T { inc : T -> T }; instance Inc Int { inc = fun x { x + 1 } }; "
                            "instance<T> Inc [T] { inc = fun l { [inc (l!0)] } }; "
                            "instance<T,U> Inc (T,U) { inc = fun (a,b) { (inc a, inc b) } }; ";
    CHECK(interpret_std(inc + "inc ((1,2),(3,(4,5)))") == "((2, 3), (4, (5, 6)))");
    CHECK(interpret_std(inc + "inc [[1,2]]") == "[[2]]");

    // The method calls itself with swapped types. The instance's T, U must not be mixed up with those of the call.
    const std::string swap = "flip = fun<A,B> (x:A, y:B) -> (B,A) { (y,x) }; class V T { v : T -> Int -> T }; "
                             "instance<T,U> V (T,U) { v = fun (a,b) { fun n { if n == 0 then (a,b) else flip (v (b,a) (n - 1)) } } }; ";
    CHECK(interpret_std(swap + R"(v (1,"x") 3)") == R"((1, "x"))");
    CHECK(interpret_std(swap + R"(instance V Int { v = fun a { fun n { a } } }; v (1,"x") 3)") == R"((1, "x"))");
    CHECK_THROWS_EC(interpret_std("class Q T { q : T -> Int }; instance<T> Q (T,T) { q = fun (a,b) { q (a,[a]) } }; q (1,2)"),
                    FunctionNotFound);

    // Plain functions. The types repeat, so there are only two specializations.
    CHECK(interpret_std("swap = fun<T,U> (a:T, b:U, n:Int) -> Int { if n == 0 then 0 else 1 + swap (b, a, n - 1) }; "
                        "swap (1, \"x\", 5)") == "5");

    CHECK(interpret_std("f = fun<T> (x:T, n:Int) -> Int { if n == 0 then 0 else f ((1,2), n - 1) }; f (1, 3)") == "0");
    // Local function
    CHECK(interpret_std("g = fun<T> y:T -> Int { f = fun<U> (x:U, n:Int) -> Int "
                        "{ y; if n == 0 then 0 else 1 + f (y, n - 1) }; f (\"a\", 3) }; g 1") == "1;1;1;1;3");
    CHECK(interpret_std("g = fun<T> y:T -> String { f = fun<U,V> (u:U, v:V, n:Int) -> String "
                        "{ if n == 0 then type_name<(T,U,V)>() else f (v, u, n - 1) }; f (\"a\", y, 3) }; (g 1, g 'c')")
          == R"=(("(Int64, Int64, String)", "(Char, Char, String)"))=");
    CHECK(interpret_std("g = fun y { f = fun<T,U> (x:T, z:U, n:Int) -> Int { if n == 0 then 0 else 1 + { f (z, x, n - 1) } }; f (y, \"s\", 2) }; g 1") == "2");
    CHECK(interpret_std("g = fun y { f = fun<T,U> (x:T, z:U, n:Int) { k = fun m:Int -> String { if m == 0 then type_name<(T,U)>() else f (z, x, m - 1) }; k n }; "
                        "(f (y, \"s\", 2), f (y, \"s\", 3)) }; g 1") == R"=(("(Int64, String)", "(String, Int64)"))=");
    CHECK_THROWS_EC(interpret_std("g = fun y:Int { f = fun<T> (x:T, n:Int) -> Int { if n == 0 then y else f ([x], n - 1) }; f (y, 3) }; g 1"),
                    UnexpectedGenericFunction);  // growing types

    // Local function with nested functions, called with different types without recursion
    CHECK(interpret_std("g = fun y { f = fun<T> x:T -> T { { x } }; (f y, f \"s\") }; (g 1, g 'c')") == R"(((1, "s"), ('c', "s")))");
    CHECK(interpret_std("g = fun y { f = fun<T> x:T -> T { k = fun m:Int -> T { x }; k 1 }; (f y, f \"s\") }; (g 1, g 'c')") == R"(((1, "s"), ('c', "s")))");

    // Explicit type arguments can contain the type variables of the calling function, i.e. the same function
    const std::string names = "f = fun<T,U> n:Int -> String { if n == 0 then type_name<(T,U)>() else ";
    CHECK(interpret_std(names + "f<U,T> (n - 1) }; (f<String,Int> 1, f<String,Int> 2)") == R"=(("(Int64, String)", "(String, Int64)"))=");
    CHECK(interpret_std(names + "f<[U],Int> (n - 1) }; (f<String,Char> 1, f<String,Char> 2)") == R"=(("([Char], Int64)", "([Int64], Int64)"))=");
    const std::string arg_names = "f = fun<T,U> (x:T, y:U, n:Int) -> String { if n == 0 then type_name<(T,U)>() else ";
    CHECK(interpret_std(arg_names + "f<[U],Int> ([y], 1, n - 1) }; (f (\"a\",'b',1), f (\"a\",'b',2))")
          == R"=(("([Char], Int64)", "([Int64], Int64)"))=");
    CHECK(interpret_std(arg_names + "f<U> (y, x, n - 1) }; f (\"a\",1,1)") == R"=("(Int64, String)")=");
    CHECK_THROWS_EC(interpret_std(arg_names + "f<U,T> (x, y, n - 1) }; f (\"a\",1,2)"), UnexpectedArgumentType);
    CHECK_THROWS_EC(interpret_std("f = fun<T> n:Int -> Int { if n == 0 then 0 else f<[T]> (n - 1) }; f<Int> 2"),
                    UnexpectedGenericFunction);  // growing types

    // Local functions in a generic function, called recursively with the same types
    CHECK(interpret_std("g = fun y { f = fun (n:Int, x) -> Int { if n <= 0 then 0 else n + f (n - 1, x) }; f (6, y) }; "
                        "(g 1, g \"a\", g 2)") == "(21, 21, 21)");
    CHECK(interpret_std("g = fun y { f = fun (x, n:Int) { if n == 0 then 9 else 1 + f (x, n - 1) }; f (y, 5) }; g 1") == "14");
    CHECK(interpret_std("g = fun<T> y:T -> T { f = fun<U> (x:U, n:Int) -> U { if n == 0 then x else f (x, n - 1) }; f (y, 3) }; "
                        "(g 1, g \"a\")") == R"((1, "a"))");
    CHECK(interpret_std("g = fun<T> y:T -> Int { f = fun<U> (x:U, n:Int) -> Int { if n == 0 then 0 else 1 + f (x, n - 1) }; "
                        "f (y, 3) + f (\"s\", 4) }; (g 1, g \"a\")") == "(7, 7)");
    CHECK(interpret_std("g = fun<T> y:T -> Int { f = fun<U> (x:U, n:Int) -> Int { "
                        "h = fun<V> (z:V, m:Int) -> Int { if m == 0 then 0 else 1 + h (z, m - 1) }; "
                        "if n == 0 then 0 else h (x, n) + f (x, n - 1) }; f (y, 3) }; (g 1, g \"a\")") == "(6, 6)");
    // Growing types would need infinite number of specializations
    CHECK_THROWS_EC(interpret_std("f = fun<T> (x:T, n:Int) -> Int { if n == 0 then 0 else f ((x,x), n - 1) }; f (1, 2)"),
                    UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret_std("decl g:<T> (T, Int) -> Int; "
                                  "f = fun<T> (x:T, n:Int) -> Int { if n == 0 then 0 else g (x, n) }; "
                                  "g = fun<T> (x:T, n:Int) -> Int { f ([x], n - 1) }; f (1, 3)"),
                    UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret("class G T { g : T -> Int }; instance<T> G [T] { g = fun a { g [a] } }; g [1]"),
                    UnexpectedGenericFunction);
    // Each call makes the type several times larger. This must be reported before it exhausts the memory.
    CHECK_THROWS_EC(interpret_std("f = fun (x, n:Int) -> Int { if n == 0 then 0 else f ((x,x,x,x,x,x,x,x), n - 1) }; f (1, 2)"),
                    UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret_std("decl g:<T> (T, Int) -> Int; "
                                  "f = fun<T> (x:T, n:Int) -> Int { if n == 0 then 0 else g ((x,x,x,x,x,x,x,x), n) }; "
                                  "g = fun<T> (x:T, n:Int) -> Int { f ((x,x,x,x,x,x,x,x), n - 1) }; f (1, 3)"),
                    UnexpectedGenericFunction);
    CHECK_THROWS_EC(interpret("class G T { g : T -> Int }; instance<T> G [T] { g = fun a { g [(a,a,a,a,a,a,a,a)] } }; g [1]"),
                    UnexpectedGenericFunction);
    // A large type is fine when it doesn't grow
    CHECK(interpret_std("a = (1,2,3,4,5,6,7,8); b = (a,a,a,a,a,a,a,a); c = (b,b,b,b,b,b,b,b); d = (c,c,c,c,c,c,c,c); "
                        "f = fun (x, n:Int) -> Int { if n == 0 then 0 else 1 + f ((1,2), n - 1) }; f (d, 3)") == "3");
}


TEST_CASE( "With expression, I/O streams", "[script][interpreter]" )
{
    // By default, output goes to stdout
    CHECK(interpret_stdout(R"(write "abc\n")") == "abc\n");
    CHECK(interpret_stdout(R"(write "abc"; flush())") == "abc");
    CHECK(interpret_stdout(R"(f = fun{ write "a"; { write "b"; { write "c"; { write "\n" }}} }; f())") == "abc\n");

    // __streams is a builtin function that returns a tuple of current streams: (in, out, err)
    CHECK(interpret("__streams()") == "(in=<stream:stdin>, out=<stream:stdout>, err=<stream:stderr>)");
    CHECK(interpret("with null { __streams() }") == "(in=<stream:stdin>, out=<stream:null>, err=<stream:stderr>)");
    CHECK_THROWS_EC(interpret("with 42 {}"), FunctionNotFound);  // function not found: enter Int32
    CHECK(interpret("with (null, null) { __streams() }") == "(in=<stream:null>, out=<stream:null>, err=<stream:stderr>)");
    CHECK(interpret("with (null, null, null) { __streams() }; __streams()")  // `with` scope
          == "(in=<stream:null>, out=<stream:null>, err=<stream:null>);"
             "(in=<stream:stdin>, out=<stream:stdout>, err=<stream:stderr>)");
    CHECK(interpret("with (in=null) { __streams() }") == "(in=<stream:null>, out=<stream:stdout>, err=<stream:stderr>)");
    CHECK(interpret("with (out=null) { __streams() }") == "(in=<stream:stdin>, out=<stream:null>, err=<stream:stderr>)");
    CHECK(interpret("with null { __streams() }") == "(in=<stream:stdin>, out=<stream:null>, err=<stream:stderr>)");
    CHECK(interpret("with (in=null, out=null) { __streams() }") == "(in=<stream:null>, out=<stream:null>, err=<stream:stderr>)");
    CHECK(interpret("with (in=stdin, out=stdout, err=stderr) { __streams() }") == "(in=<stream:stdin>, out=<stream:stdout>, err=<stream:stderr>)");
    CHECK(interpret("with\n(in=stdin, out=stdout, err=stderr)\n{ 42 }") == "42");
    CHECK(interpret("(with { null } { fun{42} })()") == "42");
    CHECK(interpret_std("with (in=null):Streams { __streams() }") == "(in=<stream:null>, out=<stream:stdout>, err=<stream:stderr>)");  // the missing fields are inherited in `enter` function
    CHECK(interpret_std("(in=null):Streams") == "(in=<stream:null>, out=<stream:undef>, err=<stream:undef>)");  // the missing fields are default initialized => undef stream
    CHECK(interpret_std("(in=null)") == "(in=<stream:null>)");  // anonymous struct

    // write an actual file
    auto filename = fs::temp_directory_path() / "xci_test_script.txt";
    REQUIRE(interpret("with (open (\""s + escape(filename.string()) + "\", \"w\"))\n"
                    "    write \"this goes to the file\"") == "()");
    CHECK(interpret("with (in=(open (\""s + escape(filename.string()) + "\", \"r\")))\n"
                    "    read 9u") == "\"this goes\"");
    CHECK(fs::remove(filename));
}


TEST_CASE( "With expression: streams are restored after a runtime error", "[script][interpreter]" )
{
    const auto default_streams = "(in=<stream:stdin>, out=<stream:stdout>, err=<stream:stderr>)";
    for (const std::string input : {
            "with null { 1 / 0 }",
            "with (null, null) { 1 / 0 }",
            "with (null, null, null) { 1 / 0 }",
            "with (err=null) { 1 / 0 }",
            "with null { with (out=stderr, err=null) { 1 / 0 } }",  // nested
            "f = fun x:Int { with null { 1 / x } }; f 0",  // in a function
            "with null { 1 }; 1 / 0",  // the context was already left
    }) {
        CAPTURE(input);
        // repeat, to check that the original streams weren't released
        for (int i = 0; i != 3; ++i) {
            CHECK_THROWS_EC(interpret_std(input), ValueOutOfRange);
            CHECK(interpret("__streams()") == default_streams);
        }
    }

    // the file from the context is closed (and flushed), it doesn't receive any more output
    const auto filename = fs::temp_directory_path() / "xci_test_script_error.txt";
    const auto open_file = [&filename](const char* mode) {
        return "(open (\""s + escape(filename.string()) + "\", \"" + mode + "\"))";
    };
    CHECK_THROWS_EC(interpret_std("with " + open_file("w") + " { write \"in\"; 1 / 0 }"), ValueOutOfRange);
    CHECK(interpret_stdout(R"(write "out")") == "out");
    CHECK(interpret("with (in=" + open_file("r") + ") read 9u") == "\"in\"");
    CHECK(fs::remove(filename));
}


TEST_CASE( "With expression: leave is called after a runtime error", "[script][interpreter]" )
{
    auto orig_log_level = Logger::default_instance().level();
    xci::compat::scope_exit restore_log_level{[&] {
        Logger::default_instance().set_level(orig_log_level);
    }};
    Logger::default_instance().set_level(Logger::Level::Error);
    // Collect the invoked values, `leave` functions are invoking their argument
    const auto invoked_before_error = [](const std::string& input) {
        CAPTURE(input);
        Context& ctx = context();
        std::ostringstream os;
        CHECK_THROWS_EC(ctx.interpreter.eval(input, true, [&os](TypedValue&& invoked) {
            os << invoked << ';';
            invoked.decref();
        }), ValueOutOfRange);
        CHECK(ctx.interpreter.machine().stack().empty());
        CHECK(ctx.interpreter.machine().stack().n_frames() == 0);
        CHECK_FALSE(ctx.interpreter.machine().stack().has_cleanup());
        ctx.clear();
        return os.str();
    };
    const std::string defs = "enter = fun x:Int { x }; leave = fun x:Int { x; () }; ";
    const auto orig_flags = context().interpreter.compiler().flags();
    for (const auto flags : {orig_flags, Compiler::Flags::O1, Compiler::Flags::O2}) {
        context().interpreter.configure(flags);
        CHECK(interpret_std(defs + "with 1 { 42 }") == "1;42");
        CHECK(invoked_before_error(defs + "with 1 { 1 / 0 }") == "1;");
        CHECK(invoked_before_error(defs + "with 1 (1 / 0)") == "1;");
        // nested, the innermost context is left first
        CHECK(invoked_before_error(defs + "with 1 { with 2 { with 3 { 1 / 0 } } }") == "3;2;1;");
        // already left contexts are not left again
        CHECK(invoked_before_error(defs + "with 1 { with 2 { 42 }; 1 / 0 }") == "2;42;1;");
        CHECK(invoked_before_error(defs + "with 1 { 42 }; 1 / 0") == "1;42;");
        // the error comes from a called function, there are other values on the stack
        CHECK(invoked_before_error(defs + "f = fun x:Int { 1 / x }; g = fun (s:String, x:Int) { with x { (s, f x) } }; "
                                          "((with 5 { g (\"b\", 0) }), \"a\")") == "0;5;");
        // `leave` is a closure
        CHECK(invoked_before_error("f = fun (s:String, k:Int) { enter = fun x:Int { x }; leave = fun x:Int { s; k; x; () }; "
                                   "with 3 { k / 0 } }; f (\"abc\", 5)") == "\"abc\";5;3;");
        // the context contains heap values
        CHECK(invoked_before_error("enter = fun x:String { (x, 7) }; leave = fun x:(String, Int) { x; () }; "
                                   "with \"abc\" { 1 / 0 }") == "(\"abc\", 7);");
        // `with` as a callable
        CHECK(interpret_std(defs + "(with 1 { fun {42} })()") == "1;42");
    }
    context().interpreter.configure(orig_flags);

    // `leave` fails during unwinding: its error is ignored, the original one is thrown, outer contexts are left
    const std::string failing = "enter = fun x:Int { x }; leave = fun x:Int { x; [1] ! x; () }; ";
    CHECK(invoked_before_error(failing + "with 0 { with 8 { with 9 { 1 / 0 } } }") == "9;8;0;1;");
    // a context entered by the failed `leave` is left, too
    CHECK(invoked_before_error("enter = fun x:Int { x }; leave = fun x:Int { x; () }; inner = fun x:Int { with 7 { [1] ! x; () } }; "
                               "f = fun x:Int { enter = fun x:String { x }; leave = fun s:String { s; inner 9 }; with \"a\" { 1 / x } }; "
                               "with 1 { f 0 }") == "\"a\";7;1;");
    // `leave` fails on normal exit, `enter` fails: reported as any other error
    CHECK_THROWS_EC(interpret_std(failing + "with 9 { 42 }"), IndexOutOfBounds);
    CHECK_THROWS_EC(interpret_std("enter = fun x:Int { [1] ! x }; leave = fun x:Int { x; () }; with 9 { 42 }"), IndexOutOfBounds);
    context().clear();

    // the stack trace is recorded before calling `leave`
    try {
        context().interpreter.eval(defs + "f = fun x:Int { with 1 { 1 / x } }; f 0", true);
        FAIL("exception expected");
    } catch (const RuntimeError& e) {
        CHECK(e.trace().size() >= 3);
        for (const auto& frame : e.trace())
            CHECK(frame.function_name.view() != "leave");
    }
    context().clear();
}


#ifdef XCI_SCRIPT_TEST_STACK_OVERFLOW
TEST_CASE( "Stack overflow", "[script][interpreter]" )
{
    // own interpreter, because the stack never shrinks
    Context ctx;
    auto& stack = ctx.interpreter.machine().stack();
    auto check_overflow = [&](const std::string& input) {
        CAPTURE(input);
        try {
            ctx.interpreter.eval(input, true);
            FAIL("exception expected");
        } catch (const RuntimeError& e) {
            CHECK(e.code() == StackOverflow);
            CHECK(e.trace().size() == stack.max_frames());
        }
        CHECK(stack.empty());
        CHECK(stack.n_frames() == 0);
        CHECK_FALSE(stack.has_cleanup());
        ctx.clear();
    };
    // each call leaves an argument of `+` on the data stack
    check_overflow("m = { m + 1 }; m");
    // nothing is left on the data stack, only the number of frames is growing
    check_overflow("m = { 1 + m }; m");
}


TEST_CASE( "With expression: leave is called after a stack overflow", "[script][interpreter]" )
{
    // own interpreter, because the stack never shrinks
    Context ctx;
    auto& stack = ctx.interpreter.machine().stack();
    const size_t max_capacity = stack.max_capacity();
    // `g` captures `leave` as a closure, so its nonlocals never were on top of the stack in `g`
    const std::string input =
            "enter = fun x:Int { x }; leave = fun x:Int { x; () }; "
            "f = fun (s:String, k:String) { enter = fun x:Int { x }; leave = fun x:Int { s; k; x; () }; "
            "g = fun n:Int { with n { 42 } }; g 3 }; "
            "with 1 { f (\"a\", \"b\") }";
    // The exact position of the overflow depends on the generated code. In this range, it's always
    // after entering the outer context. In one of the cases, the nonlocals of the inner `leave` don't fit.
    for (size_t free_space = 56; free_space <= 72; free_space += 8) {
        CAPTURE(free_space);
        // fill the stack, mostly with big values, so there is less of them to unwind
        if (free_space % 16 != 0)
            stack.push(value::Int64{0});
        stack.push(value::Int128{0});
        while (stack.size() < max_capacity - free_space)
            stack.copy(0, std::min({stack.size() / 16 * 16, size_t(4*1024*1024), max_capacity - free_space - stack.size()}));
        REQUIRE(stack.size() == max_capacity - free_space);
        std::ostringstream os;
        CHECK_THROWS_EC(ctx.interpreter.eval(input, false, [&os](TypedValue&& invoked) {
            os << invoked << ';';
            invoked.decref();
        }), StackOverflow);
        CHECK(stack.empty());
        CHECK(stack.n_frames() == 0);
        CHECK_FALSE(stack.has_cleanup());
        CHECK(os.str() == "1;");  // the outer context was left
        ctx.clear();
    }
}
#endif


TEST_CASE( "With expression: enter and leave capture nonlocals", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    const xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    // `k` is not mentioned in `g`, it's needed only by the `enter` / `leave` functions
    const std::string leave_k = "enter = fun x:Int { x }; leave = fun x:Int { k; x; () }; ";
    const std::string enter_k = "enter = fun x:Int { k; x }; leave = fun x:Int { x; () }; ";
    const std::string both_k = "enter = fun x:Int { k; x }; leave = fun x:Int { k; x; () }; ";
    const std::string g = "g = fun y:Int { with 3 { y / 1 } }; g 1 }; ";
    for (const auto flags : {orig_flags, Compiler::Flags::O1, Compiler::Flags::O2}) {
        context().interpreter.configure(flags);
        CHECK(interpret_std("f = fun k:Int { " + leave_k + g + "f 5") == "5;3;1");
        CHECK(interpret_std("f = fun k:Int { " + enter_k + g + "f 5") == "5;3;1");
        CHECK(interpret_std("f = fun k:String { " + leave_k + g + "f \"abc\"") == "\"abc\";3;1");
        CHECK(interpret_std("f = fun k:String { " + both_k + g + "f \"abc\"") == "\"abc\";\"abc\";3;1");
        // captured through two levels of functions
        CHECK(interpret_std("f = fun k:String { " + leave_k +
                            "g = fun y:Int { h = fun z:Int { with 3 { z / 1 } }; h y }; g 1 }; f \"abc\"") == "\"abc\";3;1");
    }
}


TEST_CASE( "With expression: inner expression folded to a constant", "[script][interpreter][optimizer]" )
{
    const std::string defs = "enter = fun x:Int { x }; leave = fun x:Int { x; () }; f = fun a:Int { a + 1 }; ";
    const auto orig_flags = context().interpreter.compiler().flags();
    const xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    for (const auto flags : {orig_flags, Compiler::Flags::O1, Compiler::Flags::O2}) {
        context().interpreter.configure(flags);
        // the result has to be swapped with the context, even when it's a folded literal
        CHECK(interpret_std(defs + "with 1 { f 42 }") == "1;43");
        CHECK(interpret_std(defs + "with 1 (f 42)") == "1;43");
        CHECK(interpret_std(defs + "with 1 { with 2 { f 42 } }") == "2;1;43");
        CHECK(interpret_std(defs + "g = fun x:Int { with x { f 42 } }; g 3") == "3;43");
        // the result size differs from the context size
        CHECK(interpret_std(defs + "b = fun a:Int { a == 42 }; with 1 { b 42 }") == "1;true");
        CHECK(interpret_std("f = fun a:Int { a + 1 }; with (out=stderr) { f 42 }") == "43");
        // the folded result is a tuple or a struct (also named, nested, with defaults)
        CHECK(interpret_std(defs + "t = fun a:Int { (a, a) }; with 1 { t 42 }") == "1;(42, 42)");
        CHECK(interpret_std(defs + "s = fun a:Int -> (a:Int, b:Int) { (a, a) }; with 1 { s 42 }") == "1;(a=42, b=42)");
        CHECK(interpret_std(defs + "s = fun a:Int -> (a:Int, b:Int=7) { (a, a) }; with 1 { s 42 }") == "1;(a=42, b=42)");
        CHECK(interpret_std(defs + "type P = (a:Int, b:Int=7); s = fun a:Int -> P { (a, a) }; with 1 { s 42 }") == "1;P(a=42, b=42)");
        CHECK(interpret_std(defs + "s = fun a:Int -> (p:(x:Int, y:Int), b:Int) { ((a, 2), a) }; with 1 { s 42 }") == "1;(p=(x=42, y=2), b=42)");
        // other folded expressions
        CHECK(interpret_std(defs + "with 1 { if true then f 42 else 0 }") == "1;43");
        CHECK(interpret_std(defs + "with 1 { { f 42 } }") == "1;43");
        CHECK(interpret_std(defs + "with 1 { 42:Int32 }") == "1;42d");
        // the constant result must not replace the whole `with` expression
        CHECK(interpret_std(defs + "f (with 1 { 42 })") == "1;43");
        CHECK(interpret_std(defs + "f (with 1 { f 41 })") == "1;43");
        CHECK(interpret_std(defs + "f (f (with 1 { 42 }))") == "1;44");
        CHECK(interpret_std(defs + "f (with 1 { with 2 { 42 } })") == "2;1;43");
        CHECK(interpret_std(defs + "(with 1 { 42 }):Int32") == "1;42d");
    }
}


TEST_CASE( "Compiler intrinsics", "[script][interpreter]" )
{
    // Function signature must be explicitly declared, it's never inferred from intrinsics.
    // Parameter names are not needed (and not used), intrinsics work directly with stack.
    // E.g. `__equal 0x88` pulls two Int32 values and pushes 8bit Bool value back.
    CHECK(interpret_std("my_eq = fun (Int, Int) -> Bool { __equal 0x99 }; my_eq (42, 2*21)") == "true");
    // The result type can come from the declaration.
    CHECK(interpret("my_eq : (Int, Int) -> Bool = fun { __equal 0x99 }; my_eq (42, 43)") == "false");
    CHECK(interpret("my_cast : Int32 -> Int64 = fun { __cast 0x89 }; my_cast 42d") == "42");
    // Static value
    CHECK(interpret("add42 = fun Int->Int { __load_static (__value 42); __add 0x99 }; add42 8") == "50");
    CHECK(interpret("add42 = fun Int->Int { __value 42 . __load_static; __add 0x99 }; add42 8") == "50");
    CHECK(interpret("f = fun () -> Void { __copy (0, 0) }; f()") == "()");  // noop
    // Modules - self or imported
    CHECK(interpret("__module .__n_fn") == "1u");  // __module is self, every module contains at least 1 function (main)
    CHECK(interpret("a=1; __module .__n_fn") == "2u");  // `a` is counted as a function
    CHECK(interpret("__module 0 .__module_name") == R"("builtin")");  // module 0 is always builtin
    CHECK(interpret_std("__module 1 .name") == R"("std")");  // module 1 is usually std
    CHECK_THROWS_EC(interpret("__value"), IntrinsicsFunctionError, "__value requires an argument");
    CHECK_THROWS_EC(interpret("__module (1, 2)"), UnexpectedArgumentType);
    CHECK_THROWS_EC(interpret("__module \"builtin\""), UnexpectedArgumentType); // see builtin __module_by_name
}


TEST_CASE( "Compiler intrinsics: Calling instructions or getting the opcode", "[script][interpreter]" )
{
    // Bare instruction names are Byte values (the opcode number), regardless of the number of operands.
    CHECK(interpret("__noop") == fmt::format("{}b", uint8_t(Opcode::Noop)));
    CHECK(interpret("__logical_not") == fmt::format("{}b", uint8_t(Opcode::LogicalNot)));
    CHECK(interpret("op:Byte = __less_than; op") == fmt::format("{}b", uint8_t(Opcode::LessThan)));
    CHECK(interpret("id = fun x:Byte { x }; id __copy") == fmt::format("{}b", uint8_t(Opcode::Copy)));
    CHECK(interpret("get = fun Void -> Byte { __load_static (__value __list_sort) }; get()")
          == fmt::format("{}b", uint8_t(Opcode::ListSort)));

    // Only an explicit call emits the instruction.
    CHECK(interpret("f = fun Bool -> Bool { __logical_not() }; f true") == "false");
    CHECK_THROWS_EC(interpret("fun Bool -> Bool { __logical_not }"), UnexpectedReturnType);
    CHECK_THROWS_EC(interpret("fun (Int,Int)->Bool { __less_than() }"), UnexpectedArgumentType);  // B1 - has Byte arg
    CHECK_THROWS_EC(interpret("fun ()->() { __noop()() }"), UnexpectedArgument);  // A0 - no args
    CHECK_THROWS_EC(interpret("fun ()->() { __noop 1 }"), UnexpectedArgumentType);
    CHECK(interpret("fun ()->() { __noop() }()") == "()");

    // Instruction call is OK, but has be wrapped in a function to make it intrinsic function. Doesn't work at module level.
    // FIXME: The error message is misleading.
    CHECK_THROWS_EC(interpret("__noop()"), MissingExplicitType);
}


TEST_CASE( "Compiler intrinsics: __is_intrinsic", "[script][interpreter]" )
{
    CHECK(interpret_std("(__is_intrinsic_lt<Int>(lt), __is_intrinsic_lt<Int>(gt), __is_intrinsic_lt<Char>(lt))")
          == "(true, false, true)");
    CHECK(interpret_std("__is_intrinsic_lt(fun (a:Int,b:Int) { a < b })") == "false");
    CHECK(interpret_std("__is_intrinsic_lt<String>(lt)") == "false");
    CHECK(interpret_std("is_gt = fun ((Int,Int)->Bool) -> Bool { __is_intrinsic __greater_than }; "
                        "is_gt(gt)") == "true");

    const auto def = R"(
        is_logical_not = fun (Bool -> Bool) -> Bool { __is_intrinsic __logical_not }
        negate = fun Bool -> Bool { __logical_not() }
    )"s;
    CHECK(interpret(def + "is_logical_not(negate)") == "true");
    CHECK(interpret(def + "f = fun Bool -> Bool { __logical_not(); __logical_not() }; "
                          "is_logical_not(f)") == "false");
    CHECK(interpret(def + "make = fun x:Bool { fun y:Bool { x } }; is_logical_not(make(true))") == "false");
    CHECK(interpret(def + "f = fun<T> x:T -> T { x }; is_logical_not(f<Bool>)") == "false");
    CHECK(interpret("check = fun (TypeIndex -> Bool) -> Bool { __is_intrinsic __logical_not }; "
                    "check(__list_can_sort)") == "false");
    CHECK_THROWS_EC(interpret(def + "is_logical_not(42)"), FunctionNotFound);
    CHECK_THROWS_EC(interpret("fun (Bool -> Bool) -> Bool { __is_intrinsic() }"), UnexpectedArgumentType);
    CHECK_THROWS_EC(interpret(R"(fun (Bool -> Bool) -> Bool { __is_intrinsic "__logical_not" })"),
                    UnexpectedArgumentType);

    // Ordinary compiled code also qualifies when its body is a single instruction and RET.
    CHECK(interpret("check = fun (Void -> Bool) -> Bool { __is_intrinsic __load_static }; "
                    "check(fun Void -> Bool { true })") == "true");
    CHECK(interpret(def + "check = fun f:(Bool->Bool) { is_logical_not(f) }; check negate") == "true");
    CHECK(interpret(def + "check = fun x:Int { is_logical_not(negate) }; check 1") == "true");
}


TEST_CASE( "Explicit type params", "[script][interpreter]")
{
    // no generic params or return value, only an explicit type param,
    // which is used directly in the body and requires explicit instantiations
    CHECK(interpret("type_idx = fun<T> () -> TypeIndex { __type_index<T> }; "
                    "x = type_idx<Int>(); x; type_idx<String>(); type_idx<Void>()")
          == "<type_index:0/11>;<type_index:0/16>;<type_index:0/0>");
}


TEST_CASE( "Typed assignments preserve destination defaults and source values", "[script][interpreter]" )
{
    CHECK(interpret_std("A = (a:Int,b:Int=1); B = (a:Int,b:Int=2); "
                        "v:A = (a=3); w:B = v; "
                        "(type_index_of(v) == type_index<A>(), type_index_of(w) == type_index<B>(), w.b)")
          == "(true, true, 1)");
}


TEST_CASE( "Type introspection", "[script][interpreter]")
{
    CHECK(interpret_std("type_index_of = fun<T> a:T -> TypeIndex { __type_index<T> }; "
                        "type_index_of void; type_index_of \"abc\"; type_index_of 42")
          == "<type_index:0/0>;<type_index:0/16>;<type_index:0/11>");
    CHECK(interpret_std("type_index_of [1] .name") == R"=("[Int64]")=");
    CHECK(interpret_std("type_index<Void>(); type_index<String>(); type_index<Int>()") == "<type_index:0/0>;<type_index:0/16>;<type_index:0/11>");
    CHECK(interpret_std("type_index<Int>() == type_index<Int64>()") == "true");
    CHECK(interpret_std("type_size<Void>(); type_size<Int32>(); type_size<Float64>()") == "0u;4u;8u");
    constexpr size_t ptr_size = sizeof(void*);
    CHECK(interpret_std("type_size<(Int32, Int64, String)>(); type_size<[Int]>()") == fmt::format("{}u;{}u", 12 + ptr_size, ptr_size));
    CHECK(interpret_std("type_name<Void>(); type_name<String>(); type_name<Int>()") == R"=("()";"String";"Int64")=");
    CHECK(interpret_std("Void.type_name; String.type_name; Int.type_name") == R"=("()";"String";"Int64")=");
    CHECK(interpret_std("type_name<(Float,String)>(); type_name<[Int64]>()") == R"=("(Float64, String)";"[Int64]")=");
    CHECK_THROWS_EC(interpret("[Int].type_name"), ParseError);  // works only on names, not type expressions
    // CHECK(interpret_std("(TypeOf \"abc\").type_name") == R"("String")");
    // CHECK(interpret_std("type_name<TypeOf \"abc\">") == R"("String")");
    CHECK(interpret_std("type_name<(name:String, age:Int)>()") == R"=("(name: String, age: Int64)")=");
    CHECK(interpret_std("X=(name:String, age:Int); X.type_name") == R"=("(name: String, age: Int64)")=");
    CHECK(interpret_std("X=Int; type_name<X>()") == R"=("Int64")=");
    CHECK(interpret_std("type MyInt=Int; type_name<MyInt>()") == R"=("MyInt")=");
    // type_name works on type vars, dot-call on type can take normal args
    CHECK(interpret_std(R"(f=fun<T> a:String { a + T.type_name }; Int.f "The type is ")") == R"=("The type is Int64")=");
    CHECK(interpret_std("type X = Int; X.type_name; type_index<X>().underlying; type_index<X>().underlying.name") == R"("X";<type_index:0/11>;"Int64")");
    CHECK(interpret_std("type_index<Int>().subtypes") == "[<type_index:0/11>]");
    CHECK(interpret_std("type_index<[Int]>().subtypes") == "[<type_index:0/11>]");
    CHECK(interpret_std("type_index<Void>().subtypes") == "[]");
    CHECK(interpret_std("type_index<(x:Int,y:Int)>().subtypes") == "[<type_index:0/11>, <type_index:0/11>]");
    CHECK(interpret_std("type_index<(Int32, String, Float64)>().subtypes.map name")
          == R"(["Int32", "String", "Float64"])");
    CHECK(interpret_std("type_index<(a:Int32, b:String, c:Float64)>().subtypes.map name")
          == R"(["Int32", "String", "Float64"])");
    CHECK(interpret_std("type_index<(Int32, (String, Float64))>().subtypes.map name")
          == R"=(["Int32", "(String, Float64)"])=");
    // Index only the outer struct so the nested value type must be registered recursively.
    CHECK(interpret_std("type_index<(x:Int=2, y:(z:Int=7, s:String))>().subtypes.map name")
          == R"=(["Int64", "(z: Int64 = 7, s: String)"])=");

    CHECK(interpret("outer = fun<T> x:T { inner = fun y:Int -> TypeIndex { __type_index<T> }; inner 0 }; "
                    R"(outer 42; outer "abc"; __module.__n_fn)") == "<type_index:0/11>;<type_index:0/16>;7u");
    // An unused inner function also has a concrete signature but a generic body.
    CHECK(interpret("outer = fun<T> x:T { inner = fun y:Int -> TypeIndex { __type_index<T> }; x }; "
                    "outer 42; __module.__n_fn") == "42;5u");
}


TEST_CASE( "Modules", "[script][module]" )
{
    // A module name refers to its main function. The builtin and std main functions return Void.
    CHECK(interpret("builtin") == "builtin () -> ()");
    CHECK(interpret_std("std") == "std () -> ()");
    CHECK(interpret("builtin()") == "()");
    CHECK(interpret_std("std()") == "()");
    CHECK(interpret("run = builtin; run; run()") == "run () -> ();()");
    CHECK(interpret("__module_by_name \"builtin\"") == "<module:builtin>");
    CHECK_THROWS_EC(interpret("__module_by_name \"xyz\""), ModuleNotFound);
    CHECK(interpret("__module_by_name \"builtin\" .__module_name") == R"("builtin")");
}


TEST_CASE( "Build module", "[script][module]" )
{
    // This is roughly what happens in REPL for each input line

    Context& ctx = context();
    auto module_name = intern("<input>");
    const char* module_source = R"( f = fun x { write "Hello!\n"; flush(); x } )";
    const auto src_id = ctx.interpreter.source_manager().add_source(module_name, module_source);

    // prepare_module
    auto module = std::make_shared<Module>(ctx.interpreter.module_manager(), module_name);
    module->import_module("builtin");
    module->import_module("std");

    const auto r = ctx.interpreter.module_manager().replace_module(module_name, module);
    REQUIRE(r != no_index);

    // parse and compile
    ast::Module ast;
    ctx.interpreter.parser().parse(src_id, ast);
    ctx.interpreter.compiler().compile(module->get_main_scope(), ast);

    // evaluate_module
    const auto& main_fn = module->get_main_function();
    ctx.interpreter.machine().call(main_fn, [&](TypedValue&& invoked) {
            invoked.decref();
        });
    const auto result = ctx.interpreter.machine().stack().pull_typed(main_fn.effective_return_type());
    CHECK(result.type_info() == ti_void());
}


TEST_CASE( "Binary serialization: TypeInfo", "[script][serialization]" )
{
    struct ReaderContext {
        Module& module;
    };

    for (NameId key : {NameId{}, intern("field")}) {
        TypeInfo original(Type::Int32);
        original.set_key(key);
        original.set_default_value(ValueId::add(TypedValue(value::Int32(42))));

        std::stringstream stream;
        {
            xci::data::BinaryWriter writer(stream);
            writer(original);
        }

        TypeInfo loaded;
        Module module;
        {
            xci::data::BinaryReaderBase<ReaderContext> reader(stream, ReaderContext{module});
            reader(loaded);
            reader.finish_and_check();
        }

        CHECK(loaded.key() == key);
        CHECK(loaded.type() == original.type());
        CHECK(loaded.default_value() == original.default_value());
    }

    // The single aggregate tag must retain field keys and defaults at every level.
    const auto layout = ti_tuple(ti_void(), ti_struct({
        ti_key("x", ti_int32(), ValueId::add(TypedValue(value::Int32(42)))),
        ti_key("y", ti_tuple(ti_bool(), ti_int()))
    }));
    {
        std::stringstream stream;
        {
            xci::data::BinaryWriter writer(stream);
            writer(layout);
        }
        Module module;
        TypeInfo loaded;
        xci::data::BinaryReaderBase<ReaderContext> reader(stream, ReaderContext{module});
        reader(loaded);
        reader.finish_and_check();
        CHECK(loaded == layout);
    }

    auto signature = std::make_shared<Signature>();
    signature->set_parameter(ti_int32());
    signature->set_return_type(ti_bool());
    TypeInfo original(std::move(signature));
    original.set_key(intern("callable"));

    std::stringstream stream;
    {
        xci::data::BinaryWriter writer(stream);
        writer(original);
    }

    TypeInfo loaded;
    Module module;
    {
        xci::data::BinaryReaderBase<ReaderContext> reader(stream, ReaderContext{module});
        reader(loaded);
        reader.finish_and_check();
    }

    CHECK(loaded.key() == original.key());
    CHECK(loaded.type() == original.type());
    CHECK(loaded.signature() == original.signature());
}


TEST_CASE( "Format", "[script][std]")
{
    CHECK(interpret_std("to_string false") == R"("false")");
    CHECK(interpret_std("to_string true") == R"("true")");
    CHECK_THROWS_EC(interpret_std("to_string 1"), FunctionNotFound);  // not implemented
    CHECK(interpret_std(R"(from_string<Bool> "false")") == "false");
    CHECK(interpret_std(R"(from_string<Bool> "true")") == "true");
    CHECK_THROWS_EC(interpret_std(R"(from_string<Int> "1")"), FunctionNotFound);  // not implemented
}


TEST_CASE( "Native to TypeInfo mapping", "[script][native]" )
{
    CHECK(native::make_type_info<void>().is_void());
    CHECK(native::make_type_info<bool>().type() == Type::Bool);
    CHECK(native::make_type_info<uint8_t>().type() == Type::UInt8);
    CHECK(native::make_type_info<char>().type() == Type::Char);
    CHECK(native::make_type_info<char16_t>().type() == Type::Char);
    CHECK(native::make_type_info<char32_t>().type() == Type::Char);
    CHECK(native::make_type_info<int>().type() == Type::Int32);  // depends on sizeof(int)
    CHECK(native::make_type_info<long long>().type() == Type::Int64);  // depends on `sizeof(long long)`
    CHECK(native::make_type_info<int32_t>().type() == Type::Int32);
    CHECK(native::make_type_info<int64_t>().type() == Type::Int64);
    CHECK(native::make_type_info<float>().type() == Type::Float32);
    CHECK(native::make_type_info<double>().type() == Type::Float64);
    CHECK(native::make_type_info<std::string>().type() == Type::String);
    CHECK(native::make_type_info<char*>().type() == Type::String);
    CHECK(native::make_type_info<const char*>().type() == Type::String);
}


TEST_CASE( "Native to Value mapping", "[script][native]" )
{
    CHECK(native::ValueType<void>().is_void());
    CHECK(native::ValueType<bool>{true}.value() == true);
    CHECK(native::ValueType<byte>(255).value() == 255);
    CHECK(native::ValueType<char>('y').value() == 'y');
    CHECK(native::ValueType<int32_t>(-1).value() == -1);
    CHECK(native::ValueType<int64_t>(1ll << 60).value() == 1ll << 60);
    CHECK(native::ValueType<float>(3.14f).value() == 3.14f);
    CHECK(native::ValueType<double>(2./3).value() == 2./3);
    native::ValueType<std::string> str ("test"s);
    CHECK(str.value() == "test"s);
    str.decref();
}


TEST_CASE( "Native functions: nullary", "[script][native]" )
{
    // Bare name returns function object
    CHECK(interpret("__n_frames; __n_frames()") == "__n_frames () -> UInt64;1u");
    CHECK(interpret("call = fun f:(() -> UInt) { f() }; call __n_frames") == "2u");
}


static int64_t test_fun1(int64_t a, int64_t b, int64_t c) { return (a - b) / c; }

TEST_CASE( "Native functions: free function", "[script][native]" )
{
    Context& ctx = context();
    auto main_module = ctx.interpreter.module_manager().make_module("main");
    auto native_module = ctx.interpreter.module_manager().make_module("native");
    main_module->import_module("builtin");
    main_module->import_module("std");
    main_module->add_imported_module(native_module);

    // free function
    native_module->add_native_function("test_fun1a", &test_fun1);
    native_module->add_native_function("test_fun1b", test_fun1);  // function pointer is deduced

    auto result = ctx.interpreter.eval(std::move(main_module), R"(
        (test_fun1a (10, 4, 2)     //  3
        + test_fun1b (0, 6, 3))    // -2
    )");
    CHECK(result.type() == Type::Int64);
    CHECK(result.get<int64_t>() == 1);
    result.decref();
    ctx.clear();
}


TEST_CASE( "Native functions: lambda", "[script][native]" )
{
    Context& ctx = context();
    auto module = ctx.interpreter.module_manager().make_module("native");

    // lambdas
    module->add_native_function("add1", [](int64_t a, int64_t b) { return a + b; });

    // lambda with state (can't use capture)
    int64_t state = 10;
    module->add_native_function("add2",
            [](void* s, int64_t a, int64_t b) { return a + b + *static_cast<int64_t*>(s); },
            &state);

    auto result = ctx.interpreter.eval(std::move(module), R"(
        (add1 (add1 (1, 6),       //  7
               add2 (3, 4)))      //  8  (+10 from state)
    )");
    CHECK(result.type() == Type::Int64);
    CHECK(result.get<int64_t>() == 24);
    result.decref();
    ctx.clear();
}


TEST_CASE( "Constant folding executes local callees", "[script][optimizer]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    context().interpreter.configure(Compiler::Flags::O2);

    CHECK(interpret("f=fun<T> x:T -> (a:T,b:T) { p=(x,x); p }; f(1)") == "(a=1, b=1)");
    CHECK(interpret("f=fun<T> x:T -> (T,T) { p=(x,x); p }; f(1)") == "(1, 1)");
    CHECK(interpret("f=fun a:Int { (a, true) }; f 42") == "(42, true)");  // items of different sizes
    CHECK(interpret(R"(f=fun a:Int { (true, ("abc", a), 'x') }; f 42)") == R"((true, ("abc", 42), 'x'))");
    CHECK(interpret("x=1; g=fun a:Int {x}; f=fun b:Int {g b}; n=3; f 2; f n") == "1;1");
    CHECK(interpret("f=fun g:(Int -> Int) {g 4}; h=fun x:Int {x}; f h") == "4");

    // The folded result is stored as a static value. Its heap members must be shared, not stolen.
    CHECK(interpret(R"(f = fun x:Int { (x, "s") }; f 1)") == R"((1, "s"))");
    CHECK(interpret("f = fun x:Int { (x, [1, 2]) }; f 1") == "(1, [1, 2])");
    CHECK(interpret(R"(f = fun x:Int { p:(a:Int,b:String="q") = (x,"r"); p }; f 1)") == R"((a=1, b="r"))");

    // Curried call: the folded `f 1` is a closure with a captured value, then it's called with `2`.
    CHECK(interpret_std("f = fun x:Int { fun y:Int { x + y } }; f 1 2") == "3");
    CHECK(interpret_std("f = fun x:Int { fun y:Int { x + y } }; (f 1) 2") == "3");
    CHECK(interpret(R"(f = fun x:String { fun y:Int { (x, y) } }; f "a" 2)") == R"(("a", 2))");

    // Functions nested in captured values, tuples and lists must be executable, too.
    const std::string wrap = "wrap = fun h:(Int -> Int) { fun x:Int { h x } }; "
                             "f = fun g:(Int -> Int) { g 4 }; h = fun x:Int { x }; ";
    CHECK(interpret(wrap + "f (wrap h)") == "4");
    CHECK(interpret(wrap + "wrap (wrap h) 4") == "4");
    CHECK(interpret(wrap + "f (wrap (wrap (wrap h)))") == "4");
    CHECK(interpret(wrap + "pack = fun g:(Int -> Int) { (g, 1) }; "
                           "call = fun (g:(Int -> Int), n:Int) { g n }; call (pack (wrap h))") == "1");
    CHECK(interpret_std(wrap + "pack = fun g:(Int -> Int) { [g] }; "
                               "call = fun l:[Int -> Int] { (l ! 0) 4 }; call (pack (wrap h))") == "4");

    // Temporary execution must leave the callee available to assembly optimizations.
    CHECK(optimize_code(Compiler::Flags::FoldConstExpr, "f=fun x:Int {x}; f 42", "f") ==
          optimize_code({}, "f=fun x:Int {x}; f 42", "f"));
}


TEST_CASE( "Define a function by an expression returning a callable", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    const std::string f = "f = fun x:Int { x + 1 }; ";
    const std::string f2 = f + "f2 = fun x:Int { x + 2 }; ";
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(int(flags));
        context().interpreter.configure(flags);

        // cast
        CHECK(interpret_std(f + "g = f:(Int -> Int); g 1") == "2");
        CHECK(interpret_std(f + "g = f:(Int -> Int); h = fun y:Int { g y }; h 1") == "2");
        CHECK(interpret_std("g = (fun x:Int { x + 1 }):(Int -> Int); g 1") == "2");
        CHECK(interpret_std("f = fun () -> Int { 7 }; g = f:(() -> Int); g()") == "7");
        CHECK(interpret_std(R"(f = fun x:String { x }; g = f:(String -> String); g "a")") == R"("a")");
        CHECK(interpret_std("k = fun a:Int { g = (fun x:Int { x + a }):(Int -> Int); g 1 }; k 5") == "6");

        // condition
        CHECK(interpret_std(f2 + "g = if true then f else f2; g 1") == "2");
        CHECK(interpret_std(f2 + "g = if false then f else f2; g 1") == "3");
        CHECK(interpret_std(f2 + "g:(Int -> Int) = if false then f else f2; g 1") == "3");
        CHECK(interpret_std(f2 + "k = fun b:Bool { g = if b then f else f2; g 1 }; k true; k false") == "2;3");

        // call, with declared type
        const std::string mk = "mk = fun a:Int { fun n:Int { a + n } }; ";
        CHECK(interpret_std(mk + "g:Int->Int = mk 1; g 4") == "5");
        CHECK(interpret_std(mk + "decl g:Int->Int; g = mk 1; g 4") == "5");
        CHECK(interpret_std(mk + "g:Int->Int = mk 1; h:Int->Int = g; w = { g }; (g 1, h 2, w 3)") == "(2, 3, 4)");
        CHECK(interpret_std(mk + "k = fun z:Int { g:Int->Int = mk z; g 4 }; k 1") == "5");
        CHECK(interpret_std("mk = fun a:Int { fun () { a } }; g:()->Int = mk 1; g ()") == "1");
        CHECK(interpret_std("mk = fun a:Int { fun b:Int { fun c:Int { (a, b, c) } } }; "
                            "g:Int->(Int,Int,Int) = mk 1 2; h:Int->(Int->(Int,Int,Int)) = mk 1; (g 3, h 2 3)") == "((1, 2, 3), (1, 2, 3))");
        CHECK(interpret_std("mk = fun a { f = fun n { (a, n) }; f }; g:Int->(String,Int) = mk \"x\"; g 4") == R"(("x", 4))");
        CHECK(interpret_std("k = fun<T> z:T { mk = fun a { fun n:Int { (a, n) } }; g:Int->(T,Int) = mk z; g 4 }; (k \"x\", k 1)")
              == R"((("x", 4), (1, 4)))");
        CHECK(interpret_std("l = [fun x:Int { x + 1 }]; g:Int->Int = l!0; g 1") == "2");
        CHECK_THROWS_EC(interpret_std(mk + "g:String->Int = mk 1; g \"x\""), FunctionNotFound);
        CHECK_THROWS_EC(interpret_std("mk = fun a:Int { a }; g:Int->Int = mk 1; g 1"), FunctionNotFound);

        // context
        CHECK(interpret_std(f + "g = with (out=stderr) f; g 1") == "2");
        CHECK(interpret_std("x = 1; g = with (out=stderr) x; g") == "1");
        // the type of `g` isn't expected from the following statements
        CHECK(interpret_std(f + "g = with (out=stderr) f; (1, 2)") == "(1, 2)");
        CHECK(interpret_std(f + "g = with (out=stderr) f; [1, 2]") == "[1, 2]");
    }
}


TEST_CASE( "Define an alias of a generic function", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    const std::string f = "f = fun x { x }; ";
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(int(flags));
        context().interpreter.configure(flags);

        // module-level function
        CHECK(interpret_std(f + R"(g = f; g 5; g "a")") == R"(5;"a")");
        CHECK(interpret_std(f + R"(g = if true then f else f; g 5; g "a")") == R"(5;"a")");
        CHECK(interpret_std(f + R"(g = with (out=stderr) f; g 5; g "a")") == R"(5;"a")");
        CHECK(interpret_std(R"(f = fun<T> (a:T, b:T) { b }; g = f; g ("x", "y"))") == R"("y")");
        CHECK(interpret_std(f + R"(k = fun a:Int { g = if a == 1 then f else f; (g a, g "s") }; k 1)") == R"((1, "s"))");

        // each use as a callback can have a different type
        CHECK(interpret_std(f + R"(g = f; map ([1,2], g); map (["a"], g); g "s")") == R"([1, 2];["a"];"s")");
        const std::string callbacks = R"(; map ([1,2], g); map (["a"], g); g "s")";
        CHECK(interpret_std(f + "g = if true then f else f" + callbacks) == R"([1, 2];["a"];"s")");
        CHECK(interpret_std(f + "g = with (out=stderr) f" + callbacks) == R"([1, 2];["a"];"s")");
        CHECK(interpret_std(f + "g = { f }" + callbacks) == R"([1, 2];["a"];"s")");
        CHECK(interpret_std(f + "k = fun a:Int { f }; g = k 1" + callbacks) == R"([1, 2];["a"];"s")");
        CHECK(interpret_std(f + R"(k = fun a:Int { g = if a == 1 then f else f; (map ([a], g), map (["a"], g)) }; k 1)") == R"(([1], ["a"]))");

        // nested function using a type parameter of its parent
        const std::string k = "k = fun<T> a:T { f = fun x:T { x }; f2 = fun x:T { a }; ";
        const std::string call = R"(; g a }; k 5; k "s")";
        const std::string result = R"(5;"s")";
        CHECK(interpret_std(k + "g = f" + call) == result);
        CHECK(interpret_std(k + "g = f2" + call) == result);
        CHECK(interpret_std(k + "h = f; g = h" + call) == result);
        CHECK(interpret_std(k + "g = f:(T -> T)" + call) == result);
        CHECK(interpret_std(k + "g = if false then f else f2" + call) == result);
        CHECK(interpret_std(k + "g = with (out=stderr) f2" + call) == result);
        CHECK(interpret_std("k = fun<T> a:T { f = fun x:Int { a }; g = f; g 1 }; k 5") == "5");
        CHECK(interpret_std(k + "g = f; map ([a, a], g) }; k 5") == "[5, 5]");
    }
}


TEST_CASE( "Return a generic function", "[script][interpreter]" )
{
    const auto orig_flags = context().interpreter.compiler().flags();
    xci::compat::scope_exit restore_flags{[&] { context().interpreter.configure(orig_flags); }};
    const std::string f = "f = fun x { x }; ";
    const std::string result = R"(5;"s")";
    for (const auto flags : {Compiler::Flags::Mandatory, Compiler::Flags::O1, Compiler::Flags::O2}) {
        CAPTURE(int(flags));
        context().interpreter.configure(flags);

        // from a block
        CHECK(interpret_std(f + R"(g = { f }; g 5; g "s")") == result);
        CHECK(interpret_std(f + "g = { f }; map ([1,2], g)") == "[1, 2]");
        CHECK(interpret_std(f + "{ f } 5") == "5");
        CHECK(interpret_std(f + "{ { f } } 5") == "5");
        CHECK(interpret_std("f = fun x:Int { x }; c = { __type_index<Int>; 3 }; { f } c").ends_with(";3"));
        CHECK(interpret_std("{ fun x { x } } 5") == "5");
        CHECK(interpret_std(f + R"(m = fun<T> a:T { { f } a }; m 5; m "s")") == result);

        // from a function
        CHECK(interpret_std(f + R"(k = fun a:Int { f }; k 1 5; k 1 "s")") == result);
        CHECK(interpret_std(f + "k = fun () { f }; k () 5") == "5");
        CHECK(interpret_std(f + "k = fun a:Int -> (Int -> Int) { f }; k 1 5") == "5");
        CHECK(interpret_std(f + "k = fun a:Int { if a == 1 then f else f }; k 1 5") == "5");
        CHECK(interpret_std(f + "k = fun a:Int { with (out=stderr) f }; k 1 5") == "5");
        CHECK(interpret_std(f + "k = fun a:Int { g = f; g }; k 1 5") == "5");
        CHECK(interpret_std(f + "k = fun a:Int { f }; map ([1,2], k 1)") == "[1, 2]");
        CHECK(interpret_std(f + R"(k = fun a:Int { fun b:Int { f } }; k 1 2 5; k 1 2 "s")") == result);
        CHECK(interpret_std(R"(f = fun x { fun y { (x, y) } }; k = fun a:Int { f }; k 1 2 "s")") == R"((2, "s"))");
        CHECK(interpret_std("k = fun<T> a:T { f = fun x:T { x }; f }; k 5 6") == "6");
        CHECK(interpret_std(R"(k = fun<T> a:T { f = fun x:T { a }; f }; k 5 6; k "s" "t")") == result);

        // next to an unused definition with a capturing lambda
        CHECK(interpret_std(R"(k = fun a:Int { b = (fun z { a + z }) 1; fun x { x } }; k 1 5; k 1 "s")") == result);
        CHECK(interpret_std(f + R"(k = fun a:Int { b = (fun z:Int { a + z }) 1; f }; k 1 5; k 1 "s")") == result);
        CHECK(interpret_std(R"(k = fun (a:Int, x) { b = (fun z:Int { a + z }) 1; x }; k (1, 5); k (1, "s"))") == result);
        CHECK(interpret_std("k = fun (a:Int, c:Int, x) { b = (fun z:Int { a + c + z }) 1; x }; k (1, 2, 5)") == "5");

        // lambda returned directly
        CHECK(interpret_std(R"(k = fun () { fun x { x } }; k () 5; k () "s")") == result);
        CHECK(interpret_std(R"(k = { fun x { x } }; k 5; k "s")") == result);
        CHECK(interpret_std("k = fun () { fun<T> x:T->T { x } }; k () 5") == "5");
        CHECK(interpret_std(R"(k = fun a:Int { fun x { (a, x) } }; k 1 5; k 2 "s")") == R"((1, 5);(2, "s"))");
        CHECK(interpret_std(R"(k = fun () { fun x { fun y { (x, y) } } }; k () 5 "s")") == R"((5, "s"))");
        CHECK(interpret_std("k = fun () { fun (x, y=3) { (x, y) } }; k () (x=1)") == "(1, 3)");
        CHECK(interpret_std("k = fun () { fun x { x } }; map ([1,2], k ())") == "[1, 2]");
        CHECK(interpret_std(R"(k = fun () { fun x { x } }; m = fun a { k () a }; m 5; m "s")") == result);
        CHECK(interpret_std(R"(k = fun () { fun x { x } }; h = k (); h 5; h "s")") == result);
        CHECK(interpret_std(R"(k = fun a { fun x { (a, x) } }; h = k 1; h 5; h "s")") == R"((1, 5);(1, "s"))");
        CHECK(interpret_std("k = fun () { fun x { x } }; 0") == "0");  // unused

        // nothing supplies the types
        CHECK_THROWS_EC(interpret_std("k = fun () { fun x { x } }; k ()"), UnexpectedGenericFunction);
        CHECK_THROWS_EC(interpret_std("k = fun () { fun x { x } }; k (); 0"), UnexpectedGenericFunction);
        CHECK_THROWS_EC(interpret_std(f + "f; 0"), UnexpectedGenericFunction);
        CHECK_THROWS_EC(interpret_std(f + "[f]; 0"), UnexpectedGenericFunction);

        // delayed call
        CHECK(interpret_std(f + R"(k = fun a:Int { f }; h = k 1; h 5; h "s")") == result);
        CHECK(interpret_std(f + R"(k = fun a:Int { f }; m = fun<T> a:T { h = k 1; h a }; m 5; m "s")") == result);

        // block in a branch
        CHECK(interpret_std(f + "g = if true then { f } else { f }; g 5") == "5");
        CHECK(interpret_std("f = fun x:Int { x }; g = if true then { f } else f; g 5") == "5");
        CHECK(interpret_std(f + "(if true then { f } else f) 5") == "5");
        CHECK(interpret_std(R"(k = fun<T> a:T { f = fun x:T { x }; g = if true then { f } else f; g a }; k 5; k "s")") == result);
    }
}


TEST_CASE( "Fold const expressions", "[script][optimizer]" )
{
    // fold constant if-expression
    CHECK(optimize("if false then 10 else 0;") == "0");
    CHECK(optimize("if true then 10 else 0;") == "10");
    CHECK(optimize("if false then 10 if true then 42 else 0;") == "42");
    CHECK(optimize("if false then 10 if false then 42 else 0;") == "0");

    // partially fold if-expression (only some branches)
    CHECK(optimize_std("num = 16; if true then 10 if num>5 then 5 else 0;") == "num = 16; 10");
    CHECK(optimize_std("num = 16; if false then 10 if num>5 then 5 else 0;") == "num = 16; if (>) (num, 5) then 5\nelse 0;");
    CHECK(optimize_std("num = 16; if num>10 then 10 if true then 5 else 0;") == "num = 16; if (>) (num, 10) then 10\nelse 5;");
    CHECK(optimize_std("num = 16; if num>10 then 10 if false then 5 else 0;") == "num = 16; if (>) (num, 10) then 10\nelse 0;");
    CHECK(optimize_std("num = 16; if num>10 then 10 if true then 5 if num==3 then 3 else 0;") == "num = 16; if (>) (num, 10) then 10\nelse 5;");
    CHECK(optimize_std("num = 16; if num>10 then 10 if false then 5 if num==3 then 3 else 0;") == "num = 16; if (>) (num, 10) then 10\nif (==) (num, 3) then 3\nelse 0;");

    // collapse block with single statement
    CHECK(optimize("{ 1 }") == "1");
    CHECK(optimize("{{{ 1 }}}") == "1");
    CHECK(optimize("a = {{1}}") == "a = 1; ()");
    CHECK(optimize("fun() { 42 }") == "fun () -> $R {42}");

    // collapse function call with constant arguments
    CHECK(optimize("f=fun a:Int {a}; f 42") == "f = fun a:Int -> $R {a}; 42");
    CHECK(optimize("n=42; f=fun a:Int {a}; f n") == "n = 42; f = fun a:Int -> $R {a}; f n");
    CHECK(optimize("f=fun a:String {a}; f \"hello\"") == "f = fun a:String -> $R {a}; \"hello\"");  // test leak
    CHECK(optimize("f=fun a:Int {33; a}; f 42") == "f = fun a:Int -> $R {33; a}; f 42");  // invocations are not optimized out
    CHECK(optimize("x=1; f=fun a:Int {x}; f 42") == "x = 1; f = fun a:Int -> $R {x}; 1");

    // cast to Void eliminates the expression
    CHECK(optimize_std("42:Void") == "()");
    CHECK(optimize_std("{42}:Void") == "()");
    CHECK(optimize_std("(fun x { x + 1 }):Void") == "()");

    // cast to the same type is eliminated
    CHECK(optimize_std("42:Int") == "42");

    // cast of constant value is collapsed to the value
    CHECK(optimize_std("42l:Int") == "42");

    // cast of a heap value to the same type (the folded literal must own a reference)
    CHECK(optimize_std(R"("hello":String)") == R"("hello")");
    CHECK(optimize_std(R"(s = "hello":String; s)") == R"(s = "hello"; s)");
    CHECK_NOTHROW(optimize_std("f : Int -> Int = fun x { 9 }; f:(Int -> Int)"));
}


TEST_CASE( "Optimize copy-drop, tail call", "[script][optimizer]" )
{
    // tail call optimization - fewer frames pushed on stack
    CHECK(interpret("f = { { __n_frames() } }; f") == "3u");  // not optimized
    const auto orig_flags = context().interpreter.compiler().flags();
    context().interpreter.configure(Compiler::Flags::O1);
    CHECK(interpret("f = { { __n_frames() } }; f") == "1u");  // optimized
    context().interpreter.configure(orig_flags);
    // check generated code
    constexpr auto opt = Compiler::Flags::OptimizeCopyDrop | Compiler::Flags::OptimizeTailCall;
    CHECK(optimize_code(opt, "1d+2d") == R"(
         LOAD_STATIC         0 (2d:Int32)
         LOAD_STATIC         1 (1d:Int32)
         TAIL_CALL           1 100 (add (Int32, Int32) -> Int32)
    )");
    CHECK(optimize_code(opt, "f=fun (a:Int32,b:Int32)->Int32 { a+b }", "f") == R"(
         TAIL_CALL           1 100 (add (Int32, Int32) -> Int32)
    )");
    CHECK(optimize_code(opt, "f2=fun (b:Int32,a:Int64)->Int32 { b }; f=fun (a:Int64,b:Int32)->Int32 { f2 (b,a) }", "f") == R"(
         SWAP                8 4
         TAIL_CALL0          1 (f2 (b: Int32, a: Int64) -> Int32)
    )");
}


TEST_CASE( "IS_INTRINSIC inspects the final bytecode", "[script][bytecode]" )
{
    Module module{context().interpreter.module_manager()};
    auto& probe = module.get_main_function();
    probe.signature().set_return_type(ti_bool());
    probe.set_bytecode();
    probe.bytecode().add_B1(Opcode::IsIntrinsic, uint8_t(Opcode::LessThan));
    probe.bytecode().add_opcode(Opcode::Ret);

    Machine machine;
    Function fn{module, module.symtab().add_child(intern("compare"))};
    auto matches = [&] {
        value::Closure closure(fn);
        closure.incref();
        machine.stack().push(closure);
        machine.call(probe);
        CHECK(closure.heapslot()->refcount() == 1);
        closure.decref();
        return machine.stack().pull<value::Bool>().value();
    };

    fn.set_bytecode();
    auto& code = fn.bytecode();
    code.add_B1(Opcode::LessThan, 0x99);
    CHECK_FALSE(matches());  // missing RET
    code.add_opcode(Opcode::Ret);
    CHECK(matches());
    code.set(1, 0x33);
    CHECK(matches());
    code.set(0, uint8_t(Opcode::GreaterThan));
    CHECK_FALSE(matches());

    code = {};
    code.add_B1(Opcode::LessThan, 0x99);
    code.add_opcode(Opcode::LogicalNot);
    code.add_opcode(Opcode::Ret);
    CHECK_FALSE(matches());

    fn.set_native({});
    CHECK_FALSE(matches());
}


TEST_CASE( "Single instruction operand boundaries", "[script][bytecode]" )
{
    Code code;
    code.add_opcode(Opcode::LogicalNot);
    code.add_opcode(Opcode::Ret);
    CHECK(code.is_single_instruction(Opcode::LogicalNot));

    code = {};
    code.add_L1(Opcode::ListLength, 1408);
    code.add_opcode(Opcode::Ret);
    CHECK(code.is_single_instruction(Opcode::ListLength));
    code.add_opcode(Opcode::Ret);
    CHECK_FALSE(code.is_single_instruction(Opcode::ListLength));

    code = {};
    code.add_L2(Opcode::Copy, 128, 256);
    code.add_opcode(Opcode::Ret);
    CHECK(code.is_single_instruction(Opcode::Copy));
    code.set(4, 0x80);  // unterminated second operand
    CHECK_FALSE(code.is_single_instruction(Opcode::Copy));
}


TEST_CASE( "Bytecode assembly/disassembly", "[script][bytecode]" )
{
    Code code;
    code.add_L2(Opcode::TailCall, 1, 101);
    code.add_L2(Opcode::MakeList, 3, 1408);
    CHECK(xci::core::hexlify(std::string(code.begin(), code.end())) ==
          fmt::format("{:02x}0165{:02x}03800b",
            (unsigned char)(Opcode::TailCall),
            (unsigned char)(Opcode::MakeList)));

    CodeAssembly assembly;
    assembly.disassemble(code);

    REQUIRE(assembly.size() == 2);
    CHECK(assembly[0].opcode == Opcode::TailCall);
    CHECK(assembly[0].args.first == 1);
    CHECK(assembly[0].args.second == 101);
    CHECK(assembly[1].opcode == Opcode::MakeList);
    CHECK(assembly[1].args.first == 3);
    CHECK(assembly[1].args.second == 1408);
}


// Accessors must preserve constness even when the underlying storage is a pointer.
static_assert(requires(TypeInfo& ti, const TypeInfo& cti) {
    { ti.signature() } -> std::same_as<Signature&>;
    { cti.signature() } -> std::same_as<const Signature&>;
});

static_assert(requires(Module& mod, const Module& cmod) {
    { mod.get_function(0) } -> std::same_as<Function&>;
    { cmod.get_function(0) } -> std::same_as<const Function&>;
    { mod.symtab().get(0) } -> std::same_as<Symbol&>;
    { cmod.symtab().get(0) } -> std::same_as<const Symbol&>;
});

static_assert(requires(TypedValues& values, const TypedValues& cvalues) {
    { values[0].get<bool>() } -> std::same_as<bool&>;
    { cvalues[0].get<bool>() } -> std::same_as<const bool&>;
    { values.begin() } -> std::same_as<TypedValues::iterator>;
    { cvalues.begin() } -> std::same_as<TypedValues::const_iterator>;
});
