// fold_const_expr.cpp created on 2019-06-13 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "fold_const_expr.h"
#include <xci/script/Value.h>
#include <xci/script/Module.h>
#include <xci/script/Function.h>
#include <xci/script/Machine.h>
#include <algorithm>
#include <deque>
#include <optional>

namespace xci::script {

using std::unique_ptr;
using std::optional;


// The VM needs executable code for every local callee, including closures.
// Keep the assembly for the optimizer and final assembly pass.
class TemporaryBytecode {
public:
    ~TemporaryBytecode() {
        for (auto& [fn, body] : m_originals)
            fn->restore_assembly(std::move(body));
    }

    void prepare(Function& root) {
        const auto first = m_originals.size();
        assemble(root);
        // Assembling before following references also handles recursive calls.
        for (size_t i = first; i < m_originals.size(); ++i) {
            const auto& [fn, body] = m_originals[i];
            for (const auto& instr : body.code) {
                if (instr.opcode == Opcode::Call0 || instr.opcode == Opcode::TailCall0 ||
                        instr.opcode == Opcode::LoadFunction || instr.opcode == Opcode::MakeClosure)
                    assemble(fn->module().get_function(instr.args.first));
            }
        }
    }

    // Prepare all functions held by the value, including those nested
    // in captured values of closures, in tuples and in lists.
    void prepare(const Value& value, const TypeInfo& type_info) {
        const auto& ti = type_info.underlying();
        switch (value.type()) {
            case Type::Function: {
                const auto& closure = value.get<ClosureV>();
                Function& fn = *closure.function();
                prepare(fn);
                prepare_items(closure.closure(), fn.nonlocals());
                break;
            }
            case Type::Struct:
                prepare_items(value, ti.subtypes());
                break;
            case Type::List: {
                const auto& elem_type = ti.elem_type();
                if (!may_hold_function(elem_type))
                    break;
                const auto& list = value.get<ListV>();
                for (size_t i = 0; i != list.length(); ++i)
                    prepare(list.value_at(i, elem_type), elem_type);
                break;
            }
            default:
                break;
        }
    }

private:
    template <class Types>
    void prepare_items(const Value& tuple, const Types& types) {
        auto type_it = types.begin();
        tuple.tuple_foreach([this, &type_it](const Value& item) {
            prepare(item, *type_it++);
        });
    }

    // Avoids walking through long lists of plain data.
    static bool may_hold_function(const TypeInfo& type_info) {
        const auto& ti = type_info.underlying();
        if (ti.is_list())
            return may_hold_function(ti.elem_type());
        if (ti.is_struct())
            return std::ranges::any_of(ti.subtypes(), may_hold_function);
        return ti.type() == Type::Function;
    }

    void assemble(Function& fn) {
        if (fn.is_assembly())
            m_originals.emplace_back(&fn, fn.assembly_to_bytecode());
    }

    std::deque<std::pair<Function*, Function::AssemblyBody>> m_originals;
};


/// Make a literal from a folded value, including its resolved type.
/// The value is complete, but the compiler would treat a literal of a keyed struct type
/// as an initializer of the first field, and load defaults for the others.
/// To avoid that, the keys and defaults are removed from the resolved type.
static unique_ptr<ast::Literal> make_literal(const TypedValue& value)
{
    auto literal = std::make_unique<ast::Literal>(value);
    const TypeInfo& layout = value.type_info().underlying();
    if (layout.has_keys()) {
        TypeInfo::Subtypes fields(layout.subtypes().size());
        std::ranges::transform(layout.subtypes(), fields.begin(), &TypeInfo::field_value_type);
        literal->ti = TypeInfo(std::move(fields));
    } else {
        literal->ti = value.type_info();
    }
    return literal;
}


class FoldConstExprVisitor final: public ast::VisitorExclTypes {
public:
    using VisitorExclTypes::visit;

    explicit FoldConstExprVisitor(Function& func)
        : m_function(func) {}

    ~FoldConstExprVisitor() {
        for (auto& closure : m_closures)
            closure.decref();
    }

    void visit(ast::Definition& dfn) override {
        m_const_value.reset();
        if (!dfn.expression)
            return;  // it's only a declaration
        apply_and_fold(dfn.expression);
    }

    void visit(ast::Invocation& inv) override {
        m_const_value.reset();
        apply_and_fold(inv.expression);
    }

    void visit(ast::Return& ret) override {
        m_const_value.reset();
        apply_and_fold(ret.expression);
    }

    void visit(ast::Reference& v) override {
        assert(v.identifier.symbol);
        auto& symtab = *v.identifier.symbol.symtab();
        auto& sym = *v.identifier.symbol;
        switch (sym.type()) {
            case Symbol::Module:
                break;
            case Symbol::Value: {
                m_const_value = symtab.module()->get_value(sym.index());
                return;
            }
            case Symbol::Parameter:
                //m_value = m_function.scope().parameters().get(sym.index());
                break;
            case Symbol::Instruction:
            case Symbol::Class:
            case Symbol::Instance:
            case Symbol::Method:
            case Symbol::TypeName:
            case Symbol::TypeAlias:
            case Symbol::TypeVar:
            case Symbol::StructItem:
            case Symbol::TypeIndex:
                break;
            case Symbol::Function: {
                if (v.evaluate)
                    break;  // An implicit call needs its result.
                assert(v.index != no_index);
                const Function& fn = v.module->get_scope(v.index).function();
                if (fn.is_assembly() && !fn.has_nonlocals()) {
                    // Like literals, these closures are borrowed by the evaluator,
                    // whether the reference is the callee or a callback argument.
                    m_const_value = TypedValue(m_closures.emplace_back(fn), TypeInfo{fn.signature_ptr()});
                    return;
                }
                break;
            }
            case Symbol::Unresolved:
                assert(!"Optimizer: unresolved symbol");
                break;
        }
        m_const_value.reset();
    }

    void visit(ast::Call& v) override {
        TypedValue arg;
        bool const_arg = false;
        if (v.arg) {
            apply_and_fold(v.arg);
            if (m_const_value) {
                const_arg = true;
                arg = std::move(*m_const_value);
                m_const_value.reset();
            }
        }

        // A direct reference needs a temporary closure only for compile-time execution.
        if (const_arg || !dynamic_cast<ast::Reference*>(v.callable.get())) {
            const auto* orig_callable = v.callable.get();
            apply_and_fold(v.callable);
            // A collapsed block leaves only the callable it returned
            if (v.callable.get() != orig_callable && v.mode == ast::CallMode::DirectAndExecute)
                v.mode = ast::CallMode::Execute;
        }
        if (const_arg && m_const_value) {
            // prepare to run the function in compile-time
            // + sanity checks
            assert(m_const_value->type() == Type::Function);
            auto& fnval = m_const_value->value().get<ClosureV>();
            auto& fn = *fnval.function();
            // A closure returned by a folded call carries its captured values
            // (e.g. `f 1` in `f 1 2`, where `f` returns a lambda capturing its parameter).
            const auto closure = fnval.closure();
            TemporaryBytecode code;
            code.prepare(m_const_value->value(), m_const_value->type_info());
            code.prepare(arg.value(), arg.type_info());
            // push arg on stack
            arg.incref();  // The evaluator consumes its own copy of the argument.
            m_machine.stack().push(arg);
            // push captured values on top of the arg, like Opcode::Execute does
            for (size_t i = closure.length(); i != 0;) {
                const Value& item = closure.value_at(--i);
                item.incref();  // The callee releases its nonlocals on return.
                m_machine.stack().push(item);
            }
            // run it
            bool invoked = false;
            m_machine.call(fn, [&invoked](TypedValue&& value){ invoked = true; value.decref(); });
            const auto& result_type = fn.effective_return_type();
            auto result = m_machine.stack().pull_typed(result_type);
            assert(m_machine.stack().empty());
            if (!invoked) {
                m_const_value = std::move(result);
                m_collapsed = make_literal(*m_const_value);
                return;
            }
            // backoff - can't process invocations in compile-time
            result.decref();
        }
        m_const_value.reset();
    }

    void visit(ast::OpCall& v) override {
        assert(!v.right_tmp);
        assert(v.callable);
        visit(*static_cast<ast::Call*>(&v));
    }

    void visit(ast::Condition& v) override {
        m_const_value.reset();
        bool all_const = true;  // all previous branches had const condition
        std::unique_ptr<ast::Expression> replacement_else_expr;
        for (auto& item : v.if_then_expr) {
            // condition
            apply_and_fold(item.first);
            // collapse when the condition is const expression
            if (m_const_value) {
                assert(m_const_value->is_bool());
                if (m_const_value->get<bool>()) {
                    apply_and_fold(item.second);
                    if (all_const) {
                        m_collapsed = std::move(item.second);
                        return;
                    }
                    // remove this branch - mark it, sweep below
                    // (The condition is const-true, so we can collapse
                    // the then-expression into the following else-expression.)
                    item.first.reset();
                    if (!replacement_else_expr)
                        replacement_else_expr = std::move(item.second);
                } else {
                    // remove this branch - mark it, sweep below
                    item.first.reset();
                    item.second.reset();
                }
            } else {
                if (replacement_else_expr) {
                    // remove this branch - mark it, sweep below
                    // (We've already encountered const-true condition.)
                    item.first.reset();
                    item.second.reset();
                } else {
                    all_const = false;
                    apply_and_fold(item.second);
                }
            }
            m_const_value.reset();
        }
        // sweep deleted branches
        std::erase_if(v.if_then_expr, [](const auto& it){ return !it.first; });

        if (v.if_then_expr.empty()) {
            // all branches removed, collapse the whole if to only the else-expression
            apply_and_fold(v.else_expr);
            m_collapsed = std::move(v.else_expr);
        } else {
            // try to collapse the else branch
            if (replacement_else_expr) {
                v.else_expr = std::move(replacement_else_expr);
            }
            apply_and_fold(v.else_expr);
            m_const_value.reset();
        }
    }

    void visit(ast::WithContext& v) override {
        m_const_value.reset();
        apply_and_fold(v.context);
        apply_and_fold(v.expression);
        // Even if the result is constant, the enter and leave functions have to be called.
        m_const_value.reset();
    }

    void visit(ast::Function& v) override {
        Function& func = module().get_scope(v.scope_index).function();

        // The specialized body can be a copy of `v.body`, which is still generic. It's already compiled.
        if (func.is_specialized()) {
            m_const_value.reset();
            return;
        }

        // collapse block with single statement
        if ((v.evaluate || (v.definition && func.parameter().is_void())) && v.body.statements.size() == 1) {
            auto* ret = dynamic_cast<ast::Return*>(v.body.statements[0].get());
            assert(ret != nullptr);
            apply_and_fold(ret->expression);
            m_collapsed = std::move(ret->expression);
            return;
        }

        fold_const_expr(func, v.body);
        m_const_value.reset();
    }

    void visit(ast::Literal& v) override {
        if (v.ti.underlying().is_struct())
            m_const_value.reset();  // The bytecode emitter still has to supply defaults.
        else
            m_const_value = v.value;
    }

    void visit(ast::Tuple& v) override {
        // TODO: const tuple -> static value
        m_const_value.reset();
    }

    void visit(ast::List& v) override {
        // TODO: const list -> static value
        m_const_value.reset();
    }

    void visit(ast::StructInit& v) override {
        m_const_value.reset();
    }

    void visit(ast::Cast& v) override {
        apply_and_fold(v.expression);
        if (v.is_init) {
            m_const_value.reset();
            return;
        }
        // cast to Void?
        if (v.ti.is_void()) {
            m_const_value = TypedValue(ti_void());
            m_collapsed = make_literal(*m_const_value);
            return;
        }
        if (!m_const_value)
            return;
        // cast to the same type?
        if (m_const_value->type_info() == v.ti) {
            // The value is borrowed, but the new literal releases it when destroyed.
            m_const_value->incref();
            m_collapsed = make_literal(*m_const_value);
            return;
        }
        // FIXME: evaluate the actual (possibly user-defined) cast function
        auto cast_result = create_value(v.ti);
        if (cast_result.cast_from(m_const_value->value())) {
            // fold the cast into value
            m_const_value = TypedValue(std::move(cast_result), v.ti);
            m_collapsed = make_literal(*m_const_value);
            return;
        }
        m_const_value.reset();
    }

    void visit(ast::Class& v) override { m_const_value.reset(); }
    void visit(ast::Instance& v) override { m_const_value.reset(); }

private:
    Module& module() { return m_function.module(); }

    void apply_and_fold(unique_ptr<ast::Expression>& expr) {
        expr->apply(*this);  // may set either m_const_value or m_collapsed
        if (m_collapsed) {
            auto source_loc = expr->source_loc;
            expr = std::move(m_collapsed);
            if (!expr->source_loc)
                expr->source_loc = source_loc;
        }
    }

    Function& m_function;
    Machine m_machine;  // VM for evaluation of constant functions
    std::vector<value::Closure> m_closures;
    optional<TypedValue> m_const_value;
    unique_ptr<ast::Expression> m_collapsed;
};


void fold_const_expr(Function& func, const ast::Block& block)
{
    FoldConstExprVisitor visitor {func};
    for (const auto& stmt : block.statements) {
        stmt->apply(visitor);
    }
}


} // namespace xci::script
