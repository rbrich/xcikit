// Parser.cpp created on 2019-05-15 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Parser.h"
#include "Error.h"

#include <tao/pegtl.hpp>
#include <tao/pegtl/member.hpp>
#include <tao/pegtl/action/change_states.hpp>

#ifndef NDEBUG
#include <tao/pegtl/debug/analyze.hpp>
#endif

#include <limits>
#include <variant>

// Enable for detailed trace of Grammar rules being matched
// #define XCI_SCRIPT_PARSER_TRACE

#ifdef XCI_SCRIPT_PARSER_TRACE
#include <xci/core/string.h>
#include <xci/core/container/ChunkedStack.h>
#endif

namespace xci::script {

namespace parser {

using namespace tao::pegtl;
using ValueType = xci::script::Type;


// ----------------------------------------------------------------------------
// Grammar

struct ExprCond;
struct ExprWith;
struct Statement;
struct ExprArgSafe;
struct ExprPrefix;
struct ExprCallable;
struct ExprStruct;
struct Type;
struct UnsafeType;
struct Reference;

using K = Token::Kind;
template<K... Kinds> using Tok = member::one<&Token::kind, Kinds...>;

// Whitespace belongs to the following token. All gap checks are zero-width.
struct Newline: at<member::one<&Token::has_leading_newline, true>> {};
struct SameLine: not_at<Newline> {};
struct MultiLine: success {};
struct Separated: sor<at<member::one<&Token::has_leading_space, true>>, Newline> {};
struct Adjacent: not_at<Separated> {};

// An explicit comma can itself be on the next line.
struct FieldSeparator: sor<Tok<K::Comma>, Newline> {};
template<class T> struct SepList: list_tail<T, sor<Newline, Tok<K::Semicolon>>> {};

struct Identifier: Tok<K::Identifier> {};
struct TypeName: Tok<K::TypeName> {};
struct PrefixOperator: Tok<K::Minus, K::Plus, K::Bang, K::Tilde> {};
struct GreaterEqual: seq<Tok<K::Greater>, Adjacent, Tok<K::Assign>> {};
struct ShiftRight: seq<Tok<K::Greater>, Adjacent, Tok<K::Greater>> {};
struct InfixOperator: sor<GreaterEqual, ShiftRight,
                          Tok<K::Comma, K::LogicalAnd, K::LogicalOr, K::Equal, K::NotEqual,
                              K::LessEqual, K::ShiftLeft, K::Less, K::Greater,
                              K::Plus, K::Minus, K::Power, K::Star, K::Slash, K::Percent,
                              K::Bang, K::Ampersand, K::Pipe, K::Caret>> {};
struct BoolLiteral: Tok<K::True, K::False> {};
struct Number: Tok<K::Integer, K::Float> {};
struct Literal: sor< Tok<K::Char, K::RawString, K::String, K::Byte, K::RawBytes, K::Bytes>,
                     Number, seq<Tok<K::Plus, K::Minus>, Adjacent, Number> > {};

// Infix expressions
// S=SameLine allows newline-separated statements and fields.
// S=MultiLine allows calls and operators to continue inside parentheses, brackets and conditions.
template<class S> struct AppOp: seq<S, sor<Separated, at<Tok<K::LParen>>>> {};  // application operator is at<'('> or a space (or comment or NL in Multiline context)
template<class S> struct CallRight: seq< AppOp<S>, ExprArgSafe > {};
template<class S> struct Call: seq< ExprCallable, AppOp<S>, ExprArgSafe > {};
template<class S> struct TypeDotCallRight: seq< Reference, opt<AppOp<S>, ExprArgSafe> > {};
template<class S> struct ExprTypeDotCall: seq< TypeName, Tok<K::Dot>, must<TypeDotCallRight<S>> > {};
template<class S> struct ExprTypeInit: seq< TypeName, AppOp<S>, ExprArgSafe > {};
template<class S> struct ExprOperand: sor<Call<S>, ExprArgSafe, ExprPrefix, ExprTypeInit<S>, ExprTypeDotCall<S>> {};
template<class S> struct DotCallRightExpr: sor<TypeName, ExprOperand<S>> {};
template<class S> struct DotCallRight: seq< Tok<K::Dot>, must<DotCallRightExpr<S>> > {};
template<class S, class E> struct ExprInfixRight: seq< sor< CallRight<S>, DotCallRight<S>,
                                seq<S, not_at<E>, InfixOperator, ExprOperand<S>> >, opt< ExprInfixRight<S, E> > > {};
template<class S, class E> struct ExprInfix: seq< ExprOperand<S>, opt<ExprInfixRight<S, E>> > {};
template<class S> struct TrailingComma: opt<S, Tok<K::Comma>> {};
template<class S> struct ExprInfixComma: seq< ExprInfix<S, eof>, TrailingComma<S> > {};    // infix expr with comma operator
template<class S> using  ExprInfixNoComma = ExprInfix<S, Tok<K::Comma>>;  // infix expr excluding comma operator
template<class S> struct Expression: sor< ExprCond, ExprWith, ExprStruct, ExprInfixComma<S> > {};

// Types
struct DeclParam: sor< Type, seq< Identifier, opt<Tok<K::Colon>, must<Type> > > > {};
struct DeclResult: seq< Tok<K::Arrow>, must<Type>, opt<DeclResult> > {};
struct TypeParams: seq< Tok<K::Less>, must<TypeName>, star<Tok<K::Comma>, must<TypeName>>, must<Tok<K::Greater>> > {};
struct TypeConstraint: seq<TypeName, Separated, TypeName> {};
struct TypeContext: seq< Tok<K::LParen>, must<TypeConstraint>, star<Tok<K::Comma>, must<TypeConstraint>>, must<Tok<K::RParen>> > {};
struct FunctionType: seq< opt<TypeParams>, DeclParam, DeclResult > {};
struct FunctionDecl: sor< at<Tok<K::LBrace>>, seq< opt<TypeParams>, DeclParam, opt<DeclResult>, opt<Tok<K::With>, must<TypeContext>> > > {};
struct PlainTypeName: seq< TypeName, not_at<Tok<K::Comma>> > {};  // not followed by comma (would be TupleType)
struct ListType: seq< Tok<K::LBracket>, must<UnsafeType>, must<Tok<K::RBracket>> > {};
struct TupleType: seq< Type, plus<Tok<K::Comma>, Type> > {};
struct StructItemDefault: seq< Tok<K::Assign>, must<ExprInfixNoComma<SameLine>> > {};
struct StructItem: seq< Identifier, opt<Tok<K::Colon>, must<Type>>, opt<StructItemDefault> > {};
struct StructType: seq< list<StructItem, FieldSeparator>, opt<Tok<K::Comma>> > {};
struct ParenthesizedType: seq< Tok<K::LParen>, opt<UnsafeType>, must<Tok<K::RParen>> > {};
struct UnsafeType: sor<FunctionType, PlainTypeName, TupleType, StructType, ParenthesizedType, ListType> {};   // usable in context where Type is already expected
struct Type: sor< ParenthesizedType, ListType, TypeName > {};

// Expressions
struct Variable: seq< Identifier, opt<Tok<K::Colon>, must<UnsafeType> > > {};
struct Block: seq< Tok<K::LBrace>, sor< Tok<K::RBrace>, must<SepList<Statement>, Tok<K::RBrace>> > > {};
struct Function: sor< Block, if_must< Tok<K::Fun>, FunctionDecl, Block> > {};
struct ParenthesizedExpr: seq< Tok<K::LParen>, sor< Tok<K::RParen>, must<Expression<MultiLine>, Tok<K::RParen>> > > {};
struct ExprPrefix: seq< PrefixOperator, SameLine, must<ExprOperand<SameLine>> > {};
// Parentheses and brackets can also start a comparison operand. Only commit
// type arguments after matching the closing angle bracket.
struct TypeArgs: try_catch_return_false< Tok<K::Less>, list<Type, Tok<K::Comma>>, Tok<K::Greater> > {};
struct Reference: seq<Identifier, opt<Adjacent, TypeArgs>> {};
struct List: seq< Tok<K::LBracket>, sor< Tok<K::RBracket>, must<ExprInfixComma<MultiLine>, Tok<K::RBracket>> > > {};
struct Cast: seq<Tok<K::Colon>, Type> {};
struct ExprCallable: sor< ParenthesizedExpr, Function, Reference> {};
struct ExprArgSafe: seq< sor< ParenthesizedExpr, List, Function, Literal, BoolLiteral, Tok<K::Void>, Reference >, opt<Cast>> {};  // expressions which can be used as args in Call
struct ExprCondIf: if_must<Tok<K::If>, ExprInfixNoComma<MultiLine>, Tok<K::Then>, Expression<SameLine>> {};
struct ExprCondElse: seq< Tok<K::Else>, must<Expression<SameLine>> > {};
struct ExprCond: seq< plus<ExprCondIf>, ExprCondElse> {};
struct ExprWith: if_must< Tok<K::With>, ExprArgSafe, Expression<SameLine> > {};  // could be parsed as a function, but that wouldn't allow newlines
struct ExprStructItem: seq< Identifier, Tok<K::Assign>, must<ExprInfixNoComma<SameLine>> > {};
struct ExprStruct: seq< ExprStructItem, star< Tok<K::Comma>, must<ExprStructItem> > > {};

// Block-level statements
struct Declaration: seq< Tok<K::Decl>, must<Variable> > {};
struct Definition: seq< Variable, Tok<K::Assign>, must<Expression<SameLine>> > {};  // must not match `var == ...`
struct TypeAlias: seq< TypeName, Tok<K::Assign>, must<UnsafeType> > {};
struct Statement: sor< Declaration, Definition, TypeAlias, Expression<SameLine> > {};

// Module-level definitions
struct ClassDeclaration: seq< Variable, opt<Tok<K::Assign>, must<Expression<SameLine>>> > {};  // with optional default definition
struct DefClass: seq< Tok<K::Class>, must<TypeName>, Separated, must<plus<TypeName>>,
                      opt<TypeContext>, must<Tok<K::LBrace>>,
                      sor< Tok<K::RBrace>, must<SepList<ClassDeclaration>, Tok<K::RBrace>> > > {};
// A parenthesized constraint starts the context after the instance types.
struct InstanceTypes: seq< must<Type>, star<not_at<Tok<K::LParen>, TypeConstraint>, Type> > {};
struct DefInstance: seq< Tok<K::Instance>, opt<TypeParams>, must<TypeName>, Separated,              // instance<T> Init
                         InstanceTypes, opt<TypeContext>, must<Tok<K::LBrace>>,                     // Int T (Eq T) {
                         sor< Tok<K::RBrace>, must<SepList<Definition>, Tok<K::RBrace>> > > {};     // init = ... }
struct DefType: if_must< Tok<K::Type>, TypeName, Tok<K::Assign>, UnsafeType > {};
struct TopLevelStatement: sor<DefClass, DefInstance, DefType, Statement> {};

// Source module
struct Module: sor<eof, must<SepList<TopLevelStatement>, eof>> {};


// ----------------------------------------------------------------------------
// Helper data structs

struct ParserSource: SourceRef {
    const Lexer& lexer;
};

// Resolve token positions while the token vector is alive, including EOF.
template<class Input, class Position>
SourceLocation location(const Input& in, const Position& pos)
{
    const auto& src = in.direct_source();
    const auto* token = in.previous(count_position{pos.count});
    const auto offset = token == in.current() + in.size() ? uint32_t(src.source().size()) : token->offset;
    return {&src.source_manager, src.source_id, offset};
}

template<class Input>
SourceLocation location(const Input& in)
{
    return location(in.input(), in.current_position());
}

template<class Input>
std::string_view spelling(const Input& in)
{
    const auto& src = in.input().direct_source().source();
    const auto& last = in.end()[-1];
    return {src.data() + in.begin()->offset, size_t(last.offset) + last.length - in.begin()->offset};
}

// temporary specialized variant of ast::Call
struct RefCall {
    std::unique_ptr<ast::Reference> ref;  // callable
    std::unique_ptr<ast::TypeName> type;
    std::unique_ptr<ast::Expression> arg;
    SourceLocation source_loc;

    std::unique_ptr<ast::Call> to_ast() && {
        auto call = std::make_unique<ast::Call>();
        ref->type_args.insert(ref->type_args.begin(), std::move(type));
        call->callable = std::move(ref);
        call->arg = std::move(arg);
        call->source_loc = source_loc;
        return call;
    }
};

// ----------------------------------------------------------------------------
// Actions

template<typename Rule>
struct Action : nothing<Rule> {};


// AST doesn't have a special node for Declaration, it's just a Definition
// without an expression. This simplifies processing as the name and type part
// of both Declaration and Definition is handled in the same way, anyway.
template<>
struct Action<Declaration> : change_states< ast::Definition > {
    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Module& mod) {
        mod.body.statements.push_back(std::make_unique<ast::Definition>(std::move(def)));
    }

    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Block& block) {
        block.statements.push_back(std::make_unique<ast::Definition>(std::move(def)));
    }
};


template<>
struct Action<Definition> : change_states< ast::Definition > {
    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Module& mod) {
        mod.body.statements.push_back(std::make_unique<ast::Definition>(std::move(def)));
    }

    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Block& block) {
        block.statements.push_back(std::make_unique<ast::Definition>(std::move(def)));
    }

    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Instance& inst) {
        inst.defs.push_back(std::move(def));
    }
};


template<>
struct Action<TypeAlias> : change_states< ast::TypeAlias > {
    template<typename Input>
    static void success(const Input &in, ast::TypeAlias& alias, ast::Module& mod) {
        mod.body.statements.push_back(std::make_unique<ast::TypeAlias>(std::move(alias)));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeAlias& alias, ast::Block& block) {
        block.statements.push_back(std::make_unique<ast::TypeAlias>(std::move(alias)));
    }
};


template<class S>
struct Action<Expression<S>> : change_states< std::unique_ptr<ast::Expression> > {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Expression>& expr) {
        expr->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Module& mod) {
        mod.body.statements.push_back(std::make_unique<ast::Invocation>(std::move(expr)));
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Block& block) {
        block.statements.push_back(std::make_unique<ast::Invocation>(std::move(expr)));
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Definition& def) {
        def.expression = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Condition::IfThen& if_then) {
        if_then.second = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Condition& cnd) {
        cnd.else_expr = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Parenthesized& parenthesized) {
        parenthesized.expression = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::WithContext& with) {
        assert(!with.expression);
        with.expression = std::move(expr);
    }
};


template<>
struct Action<PrefixOperator> {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.op = ast::Operator{spelling(in), true};
    }
};

template<>
struct Action<ExprPrefix> : change_states< ast::OpCall > {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& inner, ast::OpCall& outer) {
        auto expr = std::make_unique<ast::OpCall>(std::move(inner));
        assert(!outer.arg);
        outer.arg = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& inner, ast::Call& outer) {
        assert(!outer.arg);
        outer.arg = std::make_unique<ast::OpCall>(std::move(inner));
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& inner, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::OpCall>(std::move(inner));
    }
};

template<>
struct Action<InfixOperator> {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.op = ast::Operator{spelling(in)};
    }
};


template<class S, class E>
struct Action<ExprInfixRight<S, E>> : change_states< ast::OpCall > {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& right, ast::OpCall& left) {
        // precedence parser, inspired by Pratt parser
        if (left.op.is_undefined()) {
            left.op = right.op;
            // append right args
            assert(!left.right_arg);
            left.right_arg = std::move(right.arg);
            left.right_tmp = std::move(right.right_tmp);
            left.source_loc = right.source_loc;
            while (left.right_tmp) {
                auto expr_tmp = std::make_unique<ast::OpCall>(std::move(left));
                left = std::move(*expr_tmp->right_tmp);
                expr_tmp->right_tmp.reset();
                assert(!left.right_arg);
                left.right_arg = std::move(left.arg);
                left.arg = std::move(expr_tmp);
            }
        } else {
            if (left.op.precedence() - int(left.op.is_right_associative()) < right.op.precedence()) {
                // Eg. 1+2*3 :: left='+(2)', right='*(3)'
                //           => left='+(right), right='*(2 3)'
                assert(!right.right_arg);
                right.right_arg = std::move(right.arg);
                assert(!left.right_arg && left.arg);
                right.arg = std::move(left.arg);
                while (right.right_tmp && left.op.precedence() < right.right_tmp->op.precedence()) {
                    // Eg. 1 || 2*3-4 :: left='||(?right)', right='*(2 3), tmp='-(4)'
                    //                => left='||(?right)', right='-(*(2 3) 4)'
                    auto expr_tmp = std::make_unique<ast::OpCall>(std::move(right));
                    right = std::move(*expr_tmp->right_tmp);
                    expr_tmp->right_tmp.reset();
                    assert(!right.right_arg && right.arg);
                    right.right_arg = std::move(right.arg);
                    right.arg = std::move(expr_tmp);
                }
                left.right_tmp = std::move(right.right_tmp);
                left.arg = std::make_unique<ast::OpCall>(std::move(right));
            } else {
                // Eg. 1*2+3 :: left='*(2)', right='+(3)'
                assert(!left.right_tmp);
                left.right_tmp = std::make_unique<ast::OpCall>(std::move(right));
            }
        }
    }
};


template<class S, class E>
struct Action<ExprInfix<S, E>> : change_states< ast::OpCall > {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& opc, std::unique_ptr<ast::Expression>& expr) {
        expr = prepare_expression(opc);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& opc, ast::Condition::IfThen& if_then) {
        if_then.first = prepare_expression(opc);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& opc, ast::List& lst) {
        lst.items.emplace_back(prepare_expression(opc));
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& opc, ast::StructInit& node) {
        assert(!node.items.back().second);
        node.items.back().second = prepare_expression(opc);
    }

    template<typename Input>
    static void success(const Input &in, ast::OpCall& opc, ast::StructItem& item) {
        assert(!item.default_value);
        item.default_value = prepare_expression(opc);
    }

private:
    static std::unique_ptr<ast::Expression> prepare_expression(ast::OpCall& opc) {
        // Collapse empty OpCall
        if (opc.op.is_undefined()) {
            assert(!opc.right_tmp);
            assert(opc.arg && !opc.right_arg);
            opc.arg->source_loc = opc.source_loc;
            return std::move(opc.arg);
        }
        return std::make_unique<ast::OpCall>(std::move(opc));
    }
};


template<>
struct Action<ExprCondIf> : change_states< ast::Condition::IfThen > {
    template<typename Input>
    static void apply(const Input &in, ast::Condition::IfThen& if_then) {
        if_then.first->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Condition::IfThen& if_then, ast::Condition& cond) {
        cond.if_then_expr.emplace_back(std::move(if_then));
    }
};


template<>
struct Action<ExprCond> : change_states< ast::Condition > {
    template<typename Input>
    static void apply(const Input &in, ast::Condition& cnd) {
        cnd.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Condition& cnd, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::Condition>(std::move(cnd));
    }
};


template<>
struct Action<ExprWith> : change_states< ast::WithContext > {
    template<typename Input>
    static void apply(const Input &in, ast::WithContext& with) {
        with.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::WithContext& with, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::WithContext>(std::move(with));
    }
};


template<>
struct Action<ExprStruct> : change_states< ast::StructInit > {
    template<typename Input>
    static void apply(const Input &in, ast::StructInit& node) {
        node.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::StructInit& node, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::StructInit>(std::move(node));
    }
};


template<>
struct Action<ParenthesizedExpr> : change_states< ast::Parenthesized > {
    template<typename Input>
    static void apply(const Input &in, ast::Parenthesized& parenthesized) {
        parenthesized.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Parenthesized& parenthesized, std::unique_ptr<ast::Expression>& expr) {
        if (!parenthesized.expression) {
            expr = std::make_unique<ast::Literal>(TypedValue{ti_void()});
            expr->source_loc = parenthesized.source_loc;
            return;
        }
        expr = std::make_unique<ast::Parenthesized>(std::move(parenthesized));
    }
};


template<>
struct Action<List> : change_states< ast::List > {
    template<typename Input>
    static void apply(const Input &in, ast::List& lst) {
        lst.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::List& lst, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::List>(std::move(lst));
    }
};


template<>
struct Action<ExprCallable> : change_states< std::unique_ptr<ast::Expression> > {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Expression>& expr) {
        expr->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Call& call) {
        call.callable = std::move(expr);
    }
};


template<>
struct Action<ExprArgSafe> : change_states< std::unique_ptr<ast::Expression> > {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Expression>& expr) {
        expr->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Call& call) {
        assert(!call.arg);
        call.arg = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::OpCall& opc) {
        assert(!opc.arg);
        opc.arg = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, RefCall& rcall) {
        assert(!rcall.arg);
        rcall.arg = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::Cast& cast) {
        assert(!cast.expression);
        cast.expression = std::move(expr);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Expression>& expr, ast::WithContext& with) {
        assert(!with.context);
        with.context = std::move(expr);
    }
};


template<>
struct Action<Reference> : change_states< ast::Reference > {
    template<typename Input>
    static void apply(const Input &in, ast::Reference& ref) {
        ref.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Reference& ref, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::Reference>(std::move(ref));
    }

    template<typename Input>
    static void success(const Input &in, ast::Reference& ref, RefCall& rcall) {
        rcall.ref = std::make_unique<ast::Reference>(std::move(ref));
    }
};


template<class S>
struct Action<CallRight<S>> : change_states< ast::Call > {
    template<typename Input>
    static void apply(const Input &in, ast::Call& call) {
        call.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Call& call, ast::OpCall& outer_opc) {
        auto expr = std::make_unique<ast::Call>(std::move(call));
        assert(!outer_opc.arg);
        outer_opc.arg = std::move(expr);
        outer_opc.op = ast::Operator::Call;
    }
};


template<class S>
struct Action<Call<S>> : change_states< ast::Call > {
    template<typename Input>
    static void apply(const Input &in, ast::Call& call) {
        call.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Call& call, ast::OpCall& outer_opc) {
        assert(!outer_opc.arg);
        outer_opc.arg = std::make_unique<ast::Call>(std::move(call));
    }
};


template<class S>
struct Action<DotCallRight<S>> {
    template<typename Input>
    static void apply(const Input &in, ast::OpCall& opc) {
        opc.op = ast::Operator::DotCall;
    }
};


template<class S>
struct Action<ExprTypeInit<S>> : change_states< ast::Cast > {
    template<typename Input>
    static void apply(const Input &in, ast::Cast& init) {
        init.source_loc = location(in);
        init.is_init = true;
    }

    template<typename Input>
    static void success(const Input &in, ast::Cast& init, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::Cast>(std::move(init));
    }

    template<typename Input>
    static void success(const Input &in, ast::Cast& init, ast::OpCall& outer) {
        assert(!outer.arg);
        outer.arg = std::make_unique<ast::Cast>(std::move(init));
    }
};


template<class S>
struct Action<ExprTypeDotCall<S>> : change_states< RefCall > {
    template<typename Input>
    static void apply(const Input &in, RefCall& rcall) {
        rcall.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, RefCall& rcall, std::unique_ptr<ast::Expression>& expr) {
        expr = std::move(rcall).to_ast();
    }

    template<typename Input>
    static void success(const Input &in, RefCall& rcall, ast::OpCall& outer) {
        assert(!outer.arg);
        outer.arg = std::move(rcall).to_ast();
    }
};


template<>
struct Action<Identifier> : change_states< ast::Identifier > {
    template<typename Input>
    static void apply(const Input &in, ast::Identifier& ident) {
        ident.name = intern(spelling(in));
        ident.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::Identifier& ident, ast::StructItem& item) {
        item.identifier = ident;
    }

    template<typename Input>
    static void success(const Input &in, ast::Identifier& ident, ast::Variable& var) {
        var.identifier = ident;
    }

    template<typename Input>
    static void success(const Input &in, ast::Identifier& ident, ast::Parameter& par) {
        par.identifier = ident;
    }

    template<typename Input>
    static void success(const Input &in, ast::Identifier& ident, ast::Reference& ref) {
        ref.identifier = ident;
    }

    template<typename Input>
    static void success(const Input &in, ast::Identifier& ident, ast::StructInit& node) {
        node.items.emplace_back(ident, std::unique_ptr<ast::Expression>{});
    }
};


template<>
struct Action<Function> : change_states< std::unique_ptr<ast::Function> > {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Function>& fn) {
        fn->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Function>& fn, std::unique_ptr<ast::Expression>& expr) {
        expr = std::move(fn);
    }
};


template<>
struct Action<FunctionDecl> : change_states< ast::FunctionType > {
    template<typename Input>
    static void success(const Input &in, ast::FunctionType& ftype, std::unique_ptr<ast::Function>& fn) {
        if (!fn)
            fn = std::make_unique<ast::Function>();
        if (!ftype.param) {
            // `fun{...}` is shorter syntax for `fun(){...}` - add the explicit Void parameter
            ftype.param.type = std::make_unique<ast::TupleType>();
            ftype.param.type->source_loc = location(in, in.current_position());
        }
        fn->type = std::move(ftype);
    }
};


template<>
struct Action<TypeParams> : change_states< std::vector<ast::TypeName> > {
    template<typename Input>
    static void success(const Input &in, std::vector<ast::TypeName>& type_params, ast::FunctionType& ftype) {
        ftype.type_params = std::move(type_params);
    }

    template<typename Input>
    static void success(const Input &in, std::vector<ast::TypeName>& type_params, ast::Instance& inst) {
        inst.type_params = std::move(type_params);
    }
};


template<>
struct Action<TypeName> : change_states< ast::TypeName > {
    template<typename Input>
    static void apply(const Input &in, ast::TypeName& tname) {
        tname.name = intern(spelling(in));
        tname.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, std::unique_ptr<ast::Type>& type) {
        type = std::make_unique<ast::TypeName>(std::move(tname));
    }


    template<typename Input>                                   // Cast
    static void success(const Input &in, ast::TypeName& tname, RefCall& rcall) {
        rcall.type = std::make_unique<ast::TypeName>(std::move(tname));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::Cast& cast) {
        assert(!cast.type);
        cast.type = std::make_unique<ast::TypeName>(std::move(tname));
    }

    template<typename Input>                                   // "DotTypeInit"
    static void success(const Input &in, ast::TypeName& tname, ast::OpCall& outer) {
        auto init = std::make_unique<ast::Cast>();
        init->is_init = true;
        init->type = std::make_unique<ast::TypeName>(std::move(tname));
        outer.arg = std::move(init);
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, std::vector<ast::TypeName>& type_params) {
        type_params.push_back(std::move(tname));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::TypeConstraint& tcst) {
        if (!tcst.type_class)
            tcst.type_class = std::move(tname);
        else
            tcst.type_name = std::move(tname);
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::Class& cls) {
        if (!cls.class_name)
            cls.class_name = std::move(tname);
        else
            cls.type_vars.push_back(std::move(tname));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::Instance& inst) {
        inst.class_name = std::move(tname);
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::TypeDef& def) {
        def.type_name = std::move(tname);
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeName& tname, ast::TypeAlias& alias) {
        alias.type_name = std::move(tname);
    }
};


template<>
struct Action<ListType> : change_states< ast::ListType > {
    template<typename Input>
    static void apply(const Input &in, ast::ListType& ltype) {
        ltype.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::ListType& ltype, std::unique_ptr<ast::Type>& type) {
        type = std::make_unique<ast::ListType>(std::move(ltype));
    }
};


template<>
struct Action<TupleType> : change_states< ast::TupleType > {
    template<typename Input>
    static void apply(const Input &in, ast::TupleType& ltype) {
        ltype.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::TupleType& ltype, std::unique_ptr<ast::Type>& type) {
        type = std::make_unique<ast::TupleType>(std::move(ltype));
    }
};


template<>
struct Action<StructType> : change_states< ast::StructType > {
    template<typename Input>
    static void apply(const Input &in, ast::StructType& ltype) {
        ltype.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::StructType& ltype, std::unique_ptr<ast::Type>& type) {
        type = std::make_unique<ast::StructType>(std::move(ltype));
    }
};


template<>
struct Action<TypeConstraint> : change_states< ast::TypeConstraint > {
    template<typename Input>
    static void success(const Input &in, ast::TypeConstraint& tcst, ast::FunctionType& ftype) {
        ftype.context.push_back(std::move(tcst));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeConstraint& tcst, ast::Class& cls) {
        cls.context.push_back(std::move(tcst));
    }

    template<typename Input>
    static void success(const Input &in, ast::TypeConstraint& tcst, ast::Instance& inst) {
        inst.context.push_back(std::move(tcst));
    }
};


template<>
struct Action<FunctionType> : change_states< ast::FunctionType > {
    template<typename Input>
    static void apply(const Input &in, ast::FunctionType& ftype) {
        ftype.source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, ast::FunctionType& ftype, std::unique_ptr<ast::Type>& type) {
        type = std::make_unique<ast::FunctionType>(std::move(ftype));
    }
};


using TypeArguments = std::vector<std::unique_ptr<ast::Type>>;

template<>
struct Action<TypeArgs> : change_states<TypeArguments> {
    template<typename Input>
    static void success(const Input&, TypeArguments& args, ast::Reference& ref) {
        ref.type_args = std::move(args);
    }
};


template<>
struct Action<Type> : change_states< std::unique_ptr<ast::Type> >  {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Type>& type) {
        if (!type)
            type = std::make_unique<ast::TupleType>();  // "()" => empty tuple type (Void)
        type->source_loc = location(in);
    }

    template<typename Input>                                               // DeclResult
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, std::unique_ptr<ast::Type>& outer_type) {
        assert(!outer_type);
        outer_type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::TupleType& tuple) {
        tuple.subtypes.push_back(std::move(type));
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::StructItem& item) {
        item.type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::Parameter& par) {
        par.type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::Instance& inst) {
        inst.type_inst.push_back(std::move(type));
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, std::unique_ptr<ast::Expression>& expr) {
        // Cast
        auto cast = std::make_unique<ast::Cast>();
        cast->expression = std::move(expr);
        cast->type = std::move(type);
        expr = std::move(cast);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, TypeArguments& args) {
        args.push_back(std::move(type));
    }
};


template<>
struct Action<UnsafeType> : change_states< std::unique_ptr<ast::Type> >  {
    template<typename Input>
    static void apply(const Input &in, std::unique_ptr<ast::Type>& type) {
        if (!type)
            type = std::make_unique<ast::TupleType>();  // "()" => empty tuple type (Void)
        type->source_loc = location(in);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& inner, std::unique_ptr<ast::Type>& outer) {
        outer = std::move(inner);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::ListType& ltype) {
        ltype.elem_type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::Variable& var) {
        var.type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::TypeDef& def) {
        def.type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::TypeAlias& alias) {
        alias.type = std::move(type);
    }
};


template<>
struct Action<StructItem> : change_states< ast::StructItem > {
    template<typename Input>
    static void success(const Input &in, ast::StructItem& item, ast::StructType& stype) {
        stype.subtypes.push_back(std::move(item));
    }
};

template<>
struct Action<Variable> : change_states< ast::Variable > {
    template<typename Input>
    static void success(const Input &in, ast::Variable& var, ast::Definition& def) {
        def.variable = std::move(var);
    }
};

template<>
struct Action<DeclParam> : change_states< ast::Parameter > {
    template<typename Input>
    static void success(const Input &in, ast::Parameter& par, ast::FunctionType& ftype) {
        ftype.param = std::move(par);
    }
};

template<>
struct Action<DeclResult> : change_states< std::unique_ptr<ast::Type> > {
    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, ast::FunctionType& ftype) {
        ftype.return_type = std::move(type);
    }

    template<typename Input>
    static void success(const Input &in, std::unique_ptr<ast::Type>& type, std::unique_ptr<ast::Type>& outer_type) {
        if (outer_type) {
            // cascading function type: A -> B -> C   =>  A -> (B -> C))
            // `outer_type` is original return type, which becomes parameter (B)
            // `type` becomes tailing return type (C)
            auto r = std::make_unique<ast::FunctionType>();
            r->param.type = std::move(outer_type);
            r->return_type = std::move(type);
            outer_type = std::move(r);
        } else {
            outer_type = std::move(type);
        }
    }
};

template<>
struct Action<Block> : change_states< ast::Block > {
    template<typename Input>
    static void success(const Input &in, ast::Block& block, std::unique_ptr<ast::Function>& fn) {
        block.finish();
        if (!fn)
            fn = std::make_unique<ast::Function>();
        fn->body = std::move(block);
    }
};


template<>
struct Action<DefClass> : change_states< ast::Class > {
    template<typename Input>
    static void success(const Input &in, ast::Class& cls, ast::Module& mod) {
        mod.body.statements.emplace_back(std::make_unique<ast::Class>(std::move(cls)));
    }
};


template<>
struct Action<ClassDeclaration> : change_states< ast::Definition > {
    template<typename Input>
    static void success(const Input &in, ast::Definition& def, ast::Class& cls) {
        cls.defs.push_back(std::move(def));
    }
};


template<>
struct Action<DefInstance> : change_states< ast::Instance > {
    template<typename Input>
    static void success(const Input &in, ast::Instance& inst, ast::Module& mod) {
        mod.body.statements.emplace_back(std::make_unique<ast::Instance>(std::move(inst)));
    }
};


template<>
struct Action<DefType> : change_states< ast::TypeDef > {
    template<typename Input>
    static void success(const Input &in, ast::TypeDef& def, ast::Module& mod) {
        mod.body.statements.emplace_back(std::make_unique<ast::TypeDef>(std::move(def)));
    }
};


template<>
struct Action<BoolLiteral> {
    template<typename Input>
    static void apply(const Input& in, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::Literal>(TypedValue{value::Bool(in.begin()->kind == K::True)});
    }
};


template<>
struct Action<Tok<K::Void>> {
    template<typename Input>
    static void apply(const Input&, std::unique_ptr<ast::Expression>& expr) {
        expr = std::make_unique<ast::Literal>(TypedValue{ti_void()});
    }
};


template<>
struct Action<Literal> {
    template<typename Input>
    static void apply(const Input& in, std::unique_ptr<ast::Expression>& expr) {
        const auto& literal = in.direct_source().lexer.literal(in.end()[-1].offset);
        const bool negative = in.begin()->kind == K::Minus;
        const auto signed_value = [&] {
            const auto magnitude = std::get<uint64_t>(literal.content);
            const auto max = uint64_t(std::numeric_limits<int64_t>::max());
            if (magnitude > max + negative)
                throw tao::pegtl::parse_error("Integer literal out of range", in.current_position());
            return int64_t(negative ? -magnitude : magnitude);
        };
        const auto unsigned_value = [&](unsigned bits) {
            const auto magnitude = std::get<uint64_t>(literal.content);
            // Wrap around for a minus sign, e.g. -1b = 255b.
            if (!negative || magnitude == 0)
                return magnitude;
            if (bits == 64)
                return -magnitude;
            return (uint64_t(1) << bits) - magnitude;
        };
        const auto float_value = [&] {
            const auto magnitude = std::get<double>(literal.content);
            return negative ? -magnitude : magnitude;
        };

        TypedValue value;
        switch (literal.type) {
            default:
            case ValueType::Unknown:
                assert(!"Literal value not handled");
                abort();
            case ValueType::UInt8: {
                if (std::holds_alternative<std::string>(literal.content)) {
                    value = TypedValue{value::UInt8( std::get<std::string>(literal.content) )};
                } else {
                    const auto v = unsigned_value(8);
                    using l = std::numeric_limits<uint8_t>;
                    if (v > l::max())
                        throw tao::pegtl::parse_error("Integer literal out of range (UInt8)", in.current_position());
                    value = TypedValue{value::UInt8((uint8_t) v)};
                }
                break;
            }
            case ValueType::UInt16: {
                const auto v = unsigned_value(16);
                using l = std::numeric_limits<uint16_t>;
                if (v > l::max())
                    throw tao::pegtl::parse_error("Integer literal out of range (UInt16)", in.current_position());
                value = TypedValue{value::UInt16((uint16_t) v)};
                break;
            }
            case ValueType::UInt32: {
                const auto v = unsigned_value(32);
                using l = std::numeric_limits<uint32_t>;
                if (v > l::max())
                    throw tao::pegtl::parse_error("Integer literal out of range (UInt32)", in.current_position());
                value = TypedValue{value::UInt32((uint32_t) v)};
                break;
            }
            case ValueType::UInt64:
                value = TypedValue{value::UInt64( unsigned_value(64) )};
                break;
            case ValueType::UInt128: {
                const auto magnitude = std::get<uint128>(literal.content);
                value = TypedValue{value::UInt128( negative ? -magnitude : magnitude )};
                break;
            }
            case ValueType::Int8: {
                const auto v = signed_value();
                using l = std::numeric_limits<int8_t>;
                if (v < l::min() || v > l::max())
                    throw tao::pegtl::parse_error("Integer literal out of range (Int8)", in.current_position());
                value = TypedValue{value::Int8((int8_t) v)};
                break;
            }
            case ValueType::Int16: {
                const auto v = signed_value();
                using l = std::numeric_limits<int16_t>;
                if (v < l::min() || v > l::max())
                    throw tao::pegtl::parse_error("Integer literal out of range (Int16)", in.current_position());
                value = TypedValue{value::Int16((int16_t) v)};
                break;
            }
            case ValueType::Int32: {
                const auto v = signed_value();
                using l = std::numeric_limits<int32_t>;
                if (v < l::min() || v > l::max())
                    throw tao::pegtl::parse_error("Integer literal out of range (Int32)", in.current_position());
                value = TypedValue{value::Int32((int32_t) v)};
                break;
            }
            case ValueType::Int64:
                value = TypedValue{value::Int64( signed_value() )};
                break;
            case ValueType::Int128: {
                const auto magnitude = std::get<uint128>(literal.content);
                const auto max = uint128(std::numeric_limits<int128>::max());
                if (magnitude > max + unsigned(negative))
                    throw tao::pegtl::parse_error("Integer literal out of range (Int128)", in.current_position());
                value = TypedValue{value::Int128( int128(negative ? -magnitude : magnitude) )};
                break;
            }
            case ValueType::Float32:
                value = TypedValue{value::Float32( float_value() )};
                break;
            case ValueType::Float64:
                value = TypedValue{value::Float64( float_value() )};
                break;
            case ValueType::Float128: {
                const auto magnitude = std::get<float128>(literal.content);
                value = TypedValue{value::Float128( negative ? float128(-magnitude) : magnitude )};
                break;
            }
            case ValueType::Char:
                value = TypedValue{value::Char( std::get<std::string>(literal.content) )};
                break;
            case ValueType::String:
                value = TypedValue{value::String( std::get<std::string>(literal.content) )};
                break;
            case ValueType::List: {  // [Byte]
                const auto& str = std::get<std::string>(literal.content);
                std::span data{(const std::byte*) str.data(), str.size()};
                value = TypedValue{value::Bytes(data)};
                break;
            }
        }
        expr = std::make_unique<ast::Literal>(std::move(value));
    }
};


// ----------------------------------------------------------------------------
// Control (error reporting)

#ifdef XCI_SCRIPT_PARSER_TRACE
static core::ChunkedStack<std::string> g_untraced;

inline bool do_not_trace(std::string_view rule) {
    return rule == "xci::script::parser::SameLine"
        || rule == "xci::script::parser::Identifier";
}
#endif

template< typename Rule >
struct Control : normal< Rule >
{
    static const char* errmsg;

    template< typename Input, typename... States >
    static void raise( const Input& in, States&&... /*unused*/ ) {
        if (errmsg == nullptr) {
#ifndef NDEBUG
            throw tao::pegtl::parse_error( "parse error matching " + std::string(demangle<Rule>()), in.current_position() );
#else
            throw tao::pegtl::parse_error( "parse error", in.current_position() );
#endif
        }
        throw tao::pegtl::parse_error( errmsg, in.current_position() );
    }

#ifdef XCI_SCRIPT_PARSER_TRACE
    template< typename Input >
    static void print_input( const Input& in )
    {
        const auto& src = in.direct_source().source();
        const auto offset = location(in, in.current_position()).offset;
        const auto* current = src.data() + offset;
        size_t size = src.size() - offset;
        if (size > 20)
            std::cerr << '"' << xci::core::escape({current, 20}) << "\"...";
        else
            std::cerr << '"' << xci::core::escape({current, size}) << "\"$";
    }

    template< typename Input, typename... States >
    static void start( const Input& in, States&&... st )
    {
        auto rule = demangle<Rule>();
        if (do_not_trace(rule)) {
            if (g_untraced.empty()) {
                std::cerr << in.current_position() << "  start  " << rule << " (untraced)" << "; current ";
                print_input( in );
                std::cerr << std::endl;
            }
            g_untraced.push(std::string(rule));
        }
        if (!g_untraced.empty()) {
            normal<Rule>::start( in, st... );
            return;
        }

        std::cerr << in.current_position() << "  start  " << rule << "; current ";
        print_input( in );
        std::cerr << std::endl;
        normal<Rule>::start( in, st... );
    }

    template< typename Input, typename... States >
    static void success( const Input& in, States&&... st )
    {
        auto rule = demangle<Rule>();
        if (!g_untraced.empty() && g_untraced.top() == rule)
            g_untraced.pop();
        if (!g_untraced.empty()) {
            normal<Rule>::success( in, st... );
            return;
        }

        std::cerr << in.current_position() << " success " << rule << "; next ";
        print_input( in );
        std::cerr << std::endl;
        normal<Rule>::success( in, st... );
    }

    template< typename Input, typename... States >
    static void failure( const Input& in, States&&... st )
    {
        auto rule = demangle<Rule>();
        if (!g_untraced.empty() && g_untraced.top() == rule)
            g_untraced.pop();
        if (!g_untraced.empty()) {
            normal<Rule>::failure( in, st... );
            return;
        }

        std::cerr << in.current_position() << " failure " << rule << std::endl;
        normal<Rule>::failure( in, st... );
    }

    template< template< typename... > class Action, typename Iterator, typename Input, typename... States >
    static auto apply( const Iterator& begin, const Input& in, States&&... st )
    -> decltype( normal<Rule>::template apply< Action >( begin, in, st... ) )
    {
        std::cerr << in.current_position() << "  apply  " << demangle<Rule>() << std::endl;
        return normal<Rule>::template apply< Action >( begin, in, st... );
    }

    template< template< typename... > class Action, typename Input, typename... States >
    static auto apply0( const Input& in, States&&... st )
    -> decltype( normal<Rule>::template apply0< Action >( in, st... ) )
    {
        std::cerr << in.current_position() << "  apply0 " << demangle<Rule>() << std::endl;
        return normal<Rule>::template apply0< Action >( in, st... );
    }

#endif
};

template<> const char* Control<eof>::errmsg = "invalid syntax";
template<> const char* Control<Tok<K::RBracket>>::errmsg = "expected `]`";
template<> const char* Control<Tok<K::RParen>>::errmsg = "expected `)`";
template<> const char* Control<Tok<K::Greater>>::errmsg = "expected `>`";
template<> const char* Control<Tok<K::LBrace>>::errmsg = "expected `{`";
template<> const char* Control<Tok<K::RBrace>>::errmsg = "expected `}`";
template<> const char* Control<Tok<K::Assign>>::errmsg = "expected `=`";
template<> const char* Control<Expression<SameLine>>::errmsg = "expected expression";
template<> const char* Control<Expression<MultiLine>>::errmsg = "expected expression";
template<> const char* Control<ExprOperand<SameLine>>::errmsg = "expected expression";
template<> const char* Control<ExprArgSafe>::errmsg = "expected expression";
template<> const char* Control<ExprInfixComma<MultiLine>>::errmsg = "expected expression";
template<> const char* Control<ExprInfixNoComma<MultiLine>>::errmsg = "expected expression";
template<> const char* Control<ExprInfixNoComma<SameLine>>::errmsg = "expected expression";
template<> const char* Control<DeclParam>::errmsg = "expected function parameter declaration";
template<> const char* Control<Block>::errmsg = "expected function body";
template<> const char* Control<ExprCallable>::errmsg = "expected callable";
template<> const char* Control<InfixOperator>::errmsg = "expected infix operator";
template<> const char* Control<DotCallRightExpr<SameLine>>::errmsg = "expected expression or typename (dot call)";
template<> const char* Control<DotCallRightExpr<MultiLine>>::errmsg = "expected expression or typename (dot call)";
template<> const char* Control<TypeDotCallRight<SameLine>>::errmsg = "expected function call (type dot call)";
template<> const char* Control<TypeDotCallRight<MultiLine>>::errmsg = "expected function call (type dot call)";
template<> const char* Control<Variable>::errmsg = "expected variable name";
template<> const char* Control<UnsafeType>::errmsg = "expected type";
template<> const char* Control<Type>::errmsg = "expected type";
template<> const char* Control<TypeName>::errmsg = "expected type name";
template<> const char* Control<plus<TypeName>>::errmsg = "expected type name";
template<> const char* Control<TypeConstraint>::errmsg = "expected type constraint";
template<> const char* Control<TypeContext>::errmsg = "expected type constraints";
template<> const char* Control<FunctionDecl>::errmsg = "expected function declaration";
template<> const char* Control<SepList<ClassDeclaration>>::errmsg = "expected function declaration";
template<> const char* Control<SepList<Definition>>::errmsg = "expected function definition";
template<> const char* Control<ExprStructItem>::errmsg = "expected struct item";
template<> const char* Control<Tok<K::Then>>::errmsg = "expected `then` expression";
template<> const char* Control<SepList<Statement>>::errmsg = "expected statement";
template<> const char* Control<SepList<TopLevelStatement>>::errmsg = "expected statement";

// default message
template<typename T> const char* Control<T>::errmsg = nullptr;

// ----------------------------------------------------------------------------

} // namespace parser


void Parser::parse(SourceId src_id, ast::Module& mod)
{
    using parser::Module;
    using parser::Action;
    using parser::Control;

    const SourceRef src_ref {m_source_manager, src_id};

    Lexer lexer{src_ref};
    const auto tokens = lexer.tokenize();

    using Input = tao::pegtl::view_input<tao::pegtl::default_eol, Token, parser::ParserSource>;
    using ParseError = tao::pegtl::parse_error<Input::error_position_t>;
    Input in(parser::ParserSource{src_ref, lexer}, tokens.data(), tokens.size());

    try {
        if (!tao::pegtl::parse< Module, Action, Control >( in, mod ))
            assert(!"input not matched");  // cannot happen, must<eof> always throws on unmatched input
        mod.body.finish();
    } catch (const ParseError& e) {
        const auto loc = parser::location(in, e.position_object());
        throw xci::script::parse_error(e.message(), loc);
    } catch (const ScriptError&) {
        throw;
    } catch( const std::exception& e ) {
        throw xci::script::parse_error(e.what());
    }
}


#ifndef NDEBUG
size_t Parser::analyze_grammar()
{
    using parser::Module;

    return tao::pegtl::analyze< Module >(1);
}
#endif


} // namespace xci::script
