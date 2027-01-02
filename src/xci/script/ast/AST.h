// AST.h created on 2019-05-15 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_H
#define XCI_SCRIPT_AST_H

#include <xci/script/SymbolTable.h>
#include <xci/script/Source.h>
#include <xci/script/Value.h>
#include <cstdint>
#include <functional>
#include <vector>
#include <string_view>
#include <memory>
#include <map>
#include <utility>

namespace xci::script {

class Function;
class Module;


namespace ast {


struct Statement;
struct Block;

struct Definition;
struct Invocation;
struct Return;
struct Class;
struct Instance;
struct TypeDef;
struct TypeAlias;

struct Cast;
struct Literal;
struct Parenthesized;
struct Tuple;
struct List;
struct StructInit;
struct Reference;
struct Call;
struct OpCall;
struct Condition;
struct WithContext;
struct Function;

struct TypeName;
struct FunctionType;
struct ListType;
struct TupleType;
struct StructType;


class ConstVisitor {
protected:
    ~ConstVisitor() = default;

public:
    // statement
    virtual void visit(const Definition&) = 0;
    virtual void visit(const Invocation&) = 0;
    virtual void visit(const Return&) = 0;
    virtual void visit(const Class&) = 0;
    virtual void visit(const Instance&) = 0;
    virtual void visit(const TypeDef&) = 0;
    virtual void visit(const TypeAlias&) = 0;
    // expression
    virtual void visit(const Block&) = 0;
    virtual void visit(const Literal&) = 0;
    virtual void visit(const Parenthesized&) = 0;
    virtual void visit(const Tuple&) = 0;
    virtual void visit(const List&) = 0;
    virtual void visit(const StructInit&) = 0;
    virtual void visit(const Reference&) = 0;
    virtual void visit(const Call&) = 0;
    virtual void visit(const OpCall&) = 0;
    virtual void visit(const Condition&) = 0;
    virtual void visit(const WithContext&) = 0;
    virtual void visit(const Function&) = 0;
    virtual void visit(const Cast&) = 0;
    // type
    virtual void visit(const TypeName&) = 0;
    virtual void visit(const FunctionType&) = 0;
    virtual void visit(const ListType&) = 0;
    virtual void visit(const TupleType&) = 0;
    virtual void visit(const StructType&) = 0;
};

class Visitor {
protected:
    ~Visitor() = default;

public:
    // statement
    virtual void visit(Definition&) = 0;
    virtual void visit(Invocation&) = 0;
    virtual void visit(Return&) = 0;
    virtual void visit(Class&) = 0;
    virtual void visit(Instance&) = 0;
    virtual void visit(TypeDef&) = 0;
    virtual void visit(TypeAlias&) = 0;
    // expression
    virtual void visit(Block& blk);
    virtual void visit(Literal&) = 0;
    virtual void visit(Parenthesized& v);
    virtual void visit(Tuple&) = 0;
    virtual void visit(List&) = 0;
    virtual void visit(StructInit&) = 0;
    virtual void visit(Reference&) = 0;
    virtual void visit(Call&) = 0;
    virtual void visit(OpCall&) = 0;
    virtual void visit(Condition&) = 0;
    virtual void visit(WithContext&) = 0;
    virtual void visit(Function&) = 0;
    virtual void visit(Cast&) = 0;
    // type
    virtual void visit(TypeName&) = 0;
    virtual void visit(FunctionType&) = 0;
    virtual void visit(ListType&) = 0;
    virtual void visit(TupleType&) = 0;
    virtual void visit(StructType&) = 0;
};


// Inherit this and add `using StatementVisitor::visit;` to skip other visits
class StatementVisitor: public Visitor {
protected:
    ~StatementVisitor() = default;

public:
    // skip expression visits
    void visit(Block&) final {}
    void visit(Literal&) final {}
    void visit(Parenthesized&) final {}
    void visit(Tuple&) final {}
    void visit(List&) final {}
    void visit(StructInit&) final {}
    void visit(Reference&) final {}
    void visit(Call&) final {}
    void visit(OpCall&) final {}
    void visit(Condition&) final {}
    void visit(WithContext&) final {}
    void visit(Function&) final {}
    void visit(Cast&) final {}
    // skip type visits
    void visit(TypeName&) final {}
    void visit(FunctionType&) final {}
    void visit(ListType&) final {}
    void visit(TupleType&) final {}
    void visit(StructType&) final {}
};


// Inherit this and add `using TypeVisitor::visit;` to skip other visits
class TypeVisitor: public Visitor {
protected:
    ~TypeVisitor() = default;

public:
    // skip statement visits
    void visit(Definition&) final {}
    void visit(Invocation&) final {}
    void visit(Return&) final {}
    void visit(Class&) final {}
    void visit(Instance&) final {}
    void visit(TypeDef&) final {}
    void visit(TypeAlias&) final {}
    // skip expression visits
    void visit(Block&) final {}
    void visit(Literal&) final {}
    void visit(Parenthesized&) final {}
    void visit(Tuple&) final {}
    void visit(List&) final {}
    void visit(StructInit&) final {}
    void visit(Reference&) final {}
    void visit(Call&) final {}
    void visit(OpCall&) final {}
    void visit(Condition&) final {}
    void visit(WithContext&) final {}
    void visit(Function&) final {}
    void visit(Cast&) final {}
};


// Inherit this and add `using VisitorExclTypes::visit;` to skip other visits
class VisitorExclTypes: public Visitor {
protected:
    ~VisitorExclTypes() = default;

public:
    // skip statement visits regarding types
    void visit(TypeDef&) final {}
    void visit(TypeAlias&) final {}
    // skip type visits
    void visit(TypeName&) final {}
    void visit(FunctionType&) final {}
    void visit(ListType&) final {}
    void visit(TupleType&) final {}
    void visit(StructType&) final {}
};


// -----------------------------------------------------------------------------
// Abstract base classes for AST nodes

struct Type {
    virtual ~Type() = default;
    virtual void apply(ConstVisitor& visitor) const = 0;
    virtual void apply(Visitor& visitor) = 0;
    virtual std::unique_ptr<ast::Type> make_copy() const = 0;

    SourceLocation source_loc;
};

struct Expression {
    Expression() = default;
    Expression(Expression&&) = default;
    Expression& operator=(Expression&&) = default;
    virtual ~Expression() = default;
    virtual void apply(ConstVisitor& visitor) const = 0;
    virtual void apply(Visitor& visitor) = 0;
    virtual std::unique_ptr<ast::Expression> make_copy() const = 0;
    void copy_to(Expression& r) const;
    virtual const TypeInfo& type_info() const = 0;  // resolved type

    SourceLocation source_loc;

    // set when this expression is direct child of a Definition
    Definition* definition = nullptr;
};

struct Statement {
    virtual ~Statement() = default;
    virtual void apply(ConstVisitor& visitor) const = 0;
    virtual void apply(Visitor& visitor) = 0;
    virtual std::unique_ptr<ast::Statement> make_copy() const = 0;
};

// -----------------------------------------------------------------------------

struct Identifier {
    Identifier() = default;
    explicit Identifier(NameId s) : name(s) {}
    explicit Identifier(NameId s, const SourceLocation& loc) : name(s), source_loc(loc) {}
    explicit operator bool() const { return bool(name); }

    NameId name;
    SourceLocation source_loc;

    // resolved symbol:
    SymbolPointer symbol;
};


struct TypeName: public Type {
    TypeName() = default;
    explicit TypeName(NameId s) : name(s) {}
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Type> make_copy() const override { return std::make_unique<TypeName>(*this); }
    explicit operator bool() const { return bool(name); }

    NameId name;

    // resolved symbol:
    SymbolPointer symbol;
};


struct ListType: public Type {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Type> make_copy() const override;

    std::unique_ptr<Type> elem_type;
};


struct TupleType: public Type {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Type> make_copy() const override;

    std::vector<std::unique_ptr<Type>> subtypes;
};


struct StructItem {
    Identifier identifier;  // required
    std::unique_ptr<Type> type;  // required
    std::unique_ptr<Expression> default_value;  // optional, owns the helper after lowering a computed parameter default

    /// Return the generated initializer function when this parameter has one.
    Function* default_helper() const;
};


struct StructType: public Type {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Type> make_copy() const override;

    std::vector<StructItem> subtypes;
};


struct Parameter {
    explicit operator bool() const noexcept { return identifier || type; }

    Identifier identifier;  // optional
    std::unique_ptr<Type> type;  // optional
};


struct TypeConstraint {
    TypeName type_class;
    TypeName type_name;
};

struct FunctionType: public Type {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Type> make_copy() const override;
    void copy_to(FunctionType& r) const;
    explicit operator bool() const { return !type_params.empty() || param || return_type || !context.empty(); }

    std::vector<TypeName> type_params;  // declare type parameters of a generic function: <T,U>
    Parameter param;
    std::unique_ptr<Type> return_type;
    std::vector<TypeConstraint> context;

    /// Visit computed parameter defaults, including those in nested struct fields.
    /// \param visit Called for each lowered helper in declaration order
    void foreach_default_helper(const std::function<void(Function&)>& visit) const;
};


struct Variable {
    Identifier identifier;  // required
    std::unique_ptr<Type> type;  // optional
};


struct Block: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    void copy_to(Block& r) const;
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override;

    // finish block - convert last Invocation into ReturnStatement
    // (no Invocation -> throw error)
    void finish();

    std::vector<std::unique_ptr<ast::Statement>> statements;

    // resolved:
    SymbolTable* symtab = nullptr;
};

struct Literal: public Expression {
    explicit Literal(TypedValue v) : value(std::move(v)) {}
    ~Literal() override { value.decref(); }

    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    TypedValue value;

    // resolved:
    TypeInfo ti;
};

/// An expression in parentheses, e.g. (1 + 2)
struct Parenthesized: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return expression->type_info(); }

    std::unique_ptr<Expression> expression;
};

struct Tuple: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    std::vector<std::unique_ptr<Expression>> items;

    // resolved:
    TypeInfo ti;  // the tuple may resolve to Struct type depending on specified/inferred type
};

struct List: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    std::vector<std::unique_ptr<Expression>> items;

    // resolved:
    TypeInfo ti;
};

// structured initializer, i.e. tuple with identifiers
struct StructInit: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    using Item = std::pair<Identifier, std::unique_ptr<Expression>>;
    std::vector<Item> items;

    // resolved:
    TypeInfo ti;  // used by Compiler to produce tuple in struct order, with defaults filled in
};

// variable reference
struct Reference: public Expression {
    Reference() = default;
    explicit Reference(const Identifier& s) : identifier(s) {}
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    void copy_to(Reference& r) const;
    const TypeInfo& type_info() const override { return ti; }

    Identifier identifier;
    std::vector<std::unique_ptr<Type>> type_args;  // explicit type arguments: e.g. myfun<Int, String>

    // resolved function/method:
    SymbolPointerList sym_list;  // list of overloaded Functions, or Instances in case of Method
    Module* module = nullptr;   // module with referenced function
    Index index = no_index;     // index of referenced function scope in module
    TypeInfo ti;
    std::vector<TypeInfo> type_args_ti;  // resolved types of `type_args`
    std::map<SymbolPointer, TypeInfo> inferred_type_args;  // declaration variable -> type at this use
    bool evaluate = false;  // execute this reference without a source Call
};

enum class CallMode {
    Unresolved,        // Unresolved, or no result from the call chain, e.g. an intrinsic
    Direct,            // Direct call of a reference or function
    DirectAndExecute,  // Evaluate a forwarding block, then apply the resulting closure
    Execute,           // Apply a computed closure
};

struct Call: public Expression {
    Call() = default;
    Call(Call&& r) = default;
    Call& operator=(Call&&) = default;
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    void copy_to(Call& r) const;
    const TypeInfo& type_info() const override { return ti; }

    std::unique_ptr<Expression> callable;
    std::unique_ptr<Expression> arg;

    // resolved:
    TypeInfo ti;  // result of this call, wrapped in an implicit Void function for a delayed definition
    TypeInfo parameter_type;  // layout of the parameter supplied by this call
    bool coerce_argument = false;
    CallMode mode = CallMode::Unresolved;
    bool evaluate = false;  // execute the resulting callable without another source Call

    /// Whether visiting the callable should execute it.
    bool execute_callable() const { return mode == CallMode::Direct || mode == CallMode::DirectAndExecute; }

    /// Whether to emit EXECUTE for the resulting closure.
    bool execute_result() const { return mode == CallMode::Execute || mode == CallMode::DirectAndExecute; }

    bool intrinsic = false;
};

struct Operator {
    enum Op {
        Undefined,
        // binary
        Comma,          // x, y
        LogicalOr,      // x || y
        LogicalAnd,     // x && y
        Equal,          // x == y
        NotEqual,       // x != y
        LessEqual,      // x <= y
        GreaterEqual,   // x >= y
        LessThan,       // x < y
        GreaterThan,    // x > y
        BitwiseOr,      // x | y
        BitwiseAnd,     // x & y
        BitwiseXor,     // x ^ y
        ShiftLeft,      // x << y
        ShiftRight,     // x >> y
        Add,            // x + y
        Sub,            // x - y
        Mul,            // x * y
        Div,            // x / y
        Mod,            // x % y
        Exp,            // x ** y
        Subscript,      // x ! y
        DotCall,        // x .f y
        Call,           // x y
        // unary
        LogicalNot,     // !x
        BitwiseNot,     // ~x
        UnaryPlus,      // +x
        UnaryMinus,     // -x
    };

    Operator() = default;
    Operator(Op op) : op(op) {}
    explicit Operator(std::string_view s, bool prefix=false);
    const char* to_cstr() const;
    int precedence() const;
    bool is_right_associative() const;
    bool is_undefined() const { return op == Undefined; }
    bool is_call() const { return op == Call; }
    bool is_dot_call() const { return op == DotCall; }
    bool is_comma() const { return op == Comma; }
    bool operator==(const Operator& rhs) const { return op == rhs.op; }

    Op op = Undefined;
};


// infix operators -> mirrors FunCall
struct OpCall: public Call {
    OpCall() = default;
    OpCall(OpCall&&) = default;
    OpCall& operator=(OpCall&&) = default;
    explicit OpCall(Operator::Op op) : op(op) {}
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;

    Operator op;
    std::unique_ptr<Expression> right_arg;
    std::unique_ptr<OpCall> right_tmp;  // used during parsing, cleared when finished
};


struct Function: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    /// Copy the function, including its type and body, into \p dest.
    void copy_to(Function& dest) const;

    FunctionType type;
    Block body;

    // resolved:
    TypeInfo ti;
    SymbolPointer symbol;
    Index scope_index = no_index;
    bool evaluate = false;  // execute this function without a source Call
    bool is_default_helper = false;  // generated wrapper returning a parameter's default expression
};


// if - then - else
struct Condition: public Expression {
    Condition() = default;
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return else_expr->type_info(); }

    // first = if-condition
    // second = then-expression
    using IfThen = std::pair<std::unique_ptr<Expression>, std::unique_ptr<Expression>>;

    std::vector<IfThen> if_then_expr;
    std::unique_ptr<Expression> else_expr;

    // resolved:
    bool evaluate = false;  // execute the resulting callable without a source Call
};


// with <expr:Context> <expr>
struct WithContext: public Expression {
    WithContext() = default;
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return expression->type_info(); }

    std::unique_ptr<Expression> context;
    std::unique_ptr<Expression> expression;

    // resolved:
    Reference enter_function;
    Reference leave_function;
    TypeInfo leave_type;   // enter function returns it, leave function consumes it
    bool evaluate = false;  // execute the resulting callable without a source Call
};


struct Cast: public Expression {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Expression> make_copy() const override;
    const TypeInfo& type_info() const override { return ti; }

    std::unique_ptr<Expression> expression;
    std::unique_ptr<Type> type;

    // resolved:
    std::unique_ptr<Reference> cast_function;  // none for cast to Void or to same type
    TypeInfo ti;    // resolved type (cast to)
    bool evaluate = false;  // execute the resulting callable without a source Call

    bool is_init = false;  // Cast and Init share same AST node
};


// This node is also used as "Declaration" - in that case, the expression is empty.
// The same applies to class declarations, but those may have non-empty expression
// for the default definition part.
struct Definition: public Statement {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;
    void copy_to(Definition& r) const;
    SymbolPointer& symbol() { return variable.identifier.symbol; }

    Variable variable;
    std::unique_ptr<Expression> expression;
};

struct Invocation: public Statement {
    explicit Invocation(std::unique_ptr<Expression>&& expr) : expression(std::move(expr)) {}

    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    std::unique_ptr<Expression> expression;

    // resolved:
    TypeInfo ti;
};

struct Return: public Statement {
    explicit Return(std::unique_ptr<Expression> expr) : expression(std::move(expr)) {}
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    std::unique_ptr<Expression> expression;

    // resolved:
    NameId default_key;  // set for the return of a generated parameter initializer
};


struct Class: public Statement {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    TypeName class_name;
    std::vector<TypeName> type_vars;
    std::vector<TypeConstraint> context;
    std::vector<ast::Definition> defs;  // functions in class

    // resolved:
    Index index = no_index;
    SymbolTable* symtab = nullptr;
};


struct Instance: public Statement {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    TypeName class_name;
    std::vector<TypeName> type_params;  // type parameters of a generic instance: <T,U>
    std::vector<std::unique_ptr<Type>> type_inst;
    std::vector<TypeConstraint> context;
    std::vector<ast::Definition> defs;  // functions in class

    // resolved:
    Index index = no_index;
    SymbolTable* symtab = nullptr;
};


struct TypeDef: public Statement {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    TypeName type_name;
    std::unique_ptr<Type> type;
};


struct TypeAlias: public Statement {
    void apply(ConstVisitor& visitor) const override { visitor.visit(*this); }
    void apply(Visitor& visitor) override { visitor.visit(*this); }
    std::unique_ptr<ast::Statement> make_copy() const override;

    TypeName type_name;
    std::unique_ptr<Type> type;
};


struct Module {
    ast::Block body;
};


template <class T> std::unique_ptr<T> pcopy(const T& v)
{
    auto r = std::make_unique<T>();
    v.copy_to(*r);
    return r;
}

template <class T> std::unique_ptr<T> copy(const std::unique_ptr<T>& v)
{
    return v ? v->make_copy() : nullptr;
}

inline StructItem copy(const StructItem& v) { return {v.identifier, copy(v.type), copy(v.default_value)}; }
inline Variable copy(const Variable& v) { return {v.identifier, copy(v.type)}; }
inline Parameter copy(const Parameter& v) { return {v.identifier, copy(v.type)}; }


} // namespace ast
} // namespace xci::script

#endif // include guard
