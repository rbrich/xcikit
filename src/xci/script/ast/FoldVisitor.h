// FoldVisitor.h created on 2026-12-07 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_FOLD_VISITOR_H
#define XCI_SCRIPT_AST_FOLD_VISITOR_H

#include "AST.h"

namespace xci::script::ast {

/// Bottom-up traversal for syntax folds (fold_paren, fold_tuple, fold_dot_call)
class FoldVisitor : public Visitor {
public:
    using Visitor::visit;

protected:
    ~FoldVisitor() = default;

    /// Return a replacement for an operator call after folding its operands.
    /// \param op Operator call to rewrite.
    virtual std::unique_ptr<Expression> rewrite([[maybe_unused]] OpCall& op) { return {}; }

    /// Return a replacement for a parenthesized expression after folding its contents.
    /// \param paren Parenthesized expression to rewrite.
    virtual std::unique_ptr<Expression> rewrite([[maybe_unused]] Parenthesized& paren) { return {}; }

    /// Adjust the list after this pass replaces one of its elements.
    /// \param list List containing the rewritten elements.
    virtual void rewrite([[maybe_unused]] List& list) {}

private:
    /// Apply this pass to an owned expression, installing any replacement.
    /// \param expr Optional child expression.
    /// \returns True if the pass replaced the child itself.
    bool fold(std::unique_ptr<Expression>& expr) {
        if (!expr)
            return false;
        expr->apply(*this);
        if (!m_replacement)
            return false;
        expr = std::move(m_replacement);
        return true;
    }

public:
    void visit(Definition& def) final {
        // Struct types can contain default value expressions.
        if (def.variable.type)
            def.variable.type->apply(*this);
        fold(def.expression);
    }

    void visit(Invocation& inv) final { fold(inv.expression); }
    void visit(Return& ret) final { fold(ret.expression); }
    void visit(TypeDef& def) final { def.type->apply(*this); }
    void visit(TypeAlias& alias) final { alias.type->apply(*this); }

    void visit(Class& cls) final {
        for (auto& def : cls.defs)
            def.apply(*this);
    }

    void visit(Instance& inst) final {
        for (auto& type : inst.type_inst)
            type->apply(*this);
        for (auto& def : inst.defs)
            def.apply(*this);
    }

    void visit(Tuple& tuple) final {
        for (auto& item : tuple.items)
            fold(item);
    }

    void visit(List& list) final {
        bool replaced = false;
        for (auto& item : list.items) {
            if (fold(item))
                replaced = true;
        }
        if (replaced)
            rewrite(list);
    }

    void visit(StructInit& init) final {
        for (auto& item : init.items)
            fold(item.second);
    }

    void visit(Reference& ref) final {
        for (auto& type_arg : ref.type_args)
            type_arg->apply(*this);
    }

    void visit(Call& call) final {
        fold(call.arg);
        fold(call.callable);
    }

    void visit(OpCall& op) final {
        fold(op.arg);
        fold(op.right_arg);
        fold(op.callable);
        m_replacement = rewrite(op);
    }

    void visit(Condition& cond) final {
        for (auto& [test, branch] : cond.if_then_expr) {
            fold(test);
            fold(branch);
        }
        fold(cond.else_expr);
    }

    void visit(WithContext& with) final {
        fold(with.context);
        fold(with.expression);
    }

    void visit(Function& fn) final {
        fn.type.apply(*this);
        fn.body.apply(*this);
    }

    void visit(Cast& cast) final {
        fold(cast.expression);
        if (cast.type)
            cast.type->apply(*this);
    }

    void visit(Parenthesized& paren) final {
        fold(paren.expression);
        m_replacement = rewrite(paren);
    }

    void visit(FunctionType& type) final {
        if (type.param.type)
            type.param.type->apply(*this);
        if (type.return_type)
            type.return_type->apply(*this);
    }

    void visit(ListType& type) final {
        type.elem_type->apply(*this);
    }

    void visit(TupleType& type) final {
        for (auto& item : type.subtypes)
            item->apply(*this);
    }

    void visit(StructType& type) final {
        for (auto& field : type.subtypes) {
            if (field.type)
                field.type->apply(*this);
            fold(field.default_value);
        }
    }

    // Nothing to fold
    void visit(TypeName&) final {}
    void visit(Literal&) final {}

private:
    std::unique_ptr<Expression> m_replacement;
};

} // namespace xci::script::ast

#endif // include guard
