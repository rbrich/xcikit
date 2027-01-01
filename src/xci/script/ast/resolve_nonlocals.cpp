// resolve_nonlocals.cpp created on 2020-01-05 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "resolve_nonlocals.h"
#include <xci/script/Error.h>
#include <xci/script/Function.h>
#include <xci/script/Module.h>
#include <algorithm>

namespace xci::script {


static void resolve_nonlocals_for_scope(Scope& scope, ast::Expression& body);


static void resolve_function_nonlocals(Scope& scope)
{
    auto& fn = scope.function();
    if (fn.is_generic() && fn.has_compile() && !fn.has_nonlocals_resolved()) {
        fn.set_nonlocals_resolved();
        resolve_nonlocals_for_scope(scope, fn.ast());
    }
}


static void resolve_nonlocals_in_symtab(Scope& scope)
{
    auto& fn = scope.function();
    if (fn.signature().has_generic_nonlocals()) {
        // Generic nonlocals mean the function itself was not generic,
        // but it's nonlocals reference parameters of parent generic function
        // or a generic function that will need a closure.
        //
        // Until now, the function wouldn't need to be specialized.
        // Mark it as generic (not to be compiled).
        fn.set_compile(false);
    }

    auto& scope_nonlocals = scope.nonlocals();
    const auto& sig_nonlocals = fn.signature().nonlocals;

    if (!scope_nonlocals.empty()) {
        // already resolved
        assert(scope_nonlocals.size() == sig_nonlocals.size());
        return;
    }
    if (sig_nonlocals.empty()) {
        // no nonlocals
        return;
    }

    for (const auto& sym : fn.symtab()) {
        if (sym.type() == Symbol::Nonlocal) {
            assert(sym.depth() == 1);
            switch (sym.ref()->type()) {
                case Symbol::Parameter: {
                    auto* parent_scope = scope.parent();
                    auto& parent_fn = parent_scope->function();
                    const TypeInfo& ti = parent_fn.parameter(sym.ref()->index());
                    scope.add_nonlocal(sym.index(), ti.field_value_type());
                    break;
                }
                case Symbol::Function: {
                    auto* parent_scope = scope.parent();
                    auto& ref_scope = parent_scope->get_subscope(sym.ref()->index());
//                    auto& ref_fn = ref_scope.function();
//                    if (ref_fn.is_generic() && !ref_fn.has_nonlocals_resolved()) {
//                        ref_fn.set_nonlocals_resolved();
//                        resolve_nonlocals_for_scope(ref_scope, ref_fn.ast());
//                    }
                    resolve_nonlocals_in_symtab(ref_scope);
                    scope.add_nonlocal(sym.index(), TypeInfo{ref_scope.function().signature_ptr()});
                    break;
                }
                default:
                    break;
            }
        }
//        if (sym.type() == Symbol::Function && sym.ref() && sym.ref()->type() == Symbol::Function) {
//            // unwrap function (self-)reference
//            sym.set_index(sym.ref()->index());
//        }
    }
}


class ResolveNonlocalsVisitor final: public ast::VisitorExclTypes {
public:
    using VisitorExclTypes::visit;

    explicit ResolveNonlocalsVisitor(Scope& scope)
            : m_scope(scope) {}

    void visit(ast::Definition& dfn) override {
        if (!dfn.expression)
            return;
        // Even a plain expression definition has its own function and capture slots.
        resolve_function_nonlocals(dfn.symbol().get_scope(m_scope));
    }

    void visit(ast::Invocation& inv) override {
        inv.expression->apply(*this);
    }

    void visit(ast::Return& ret) override {
        ret.expression->apply(*this);
        if (ret.default_key && m_scope.has_nonlocals())
            throw struct_default_not_constant(ret.default_key, ret.expression->source_loc);
    }

    void visit(ast::Class&) override {}
    void visit(ast::Instance&) override {}
    void visit(ast::Literal&) override {}
    void visit(ast::Cast& v) override {
        v.expression->apply(*this);
    }

    void visit(ast::Parenthesized& v) override {
        v.expression->apply(*this);
    }

    void visit(ast::Tuple& v) override {
        for (auto& item : v.items) {
            item->apply(*this);
        }
    }

    void visit(ast::List& v) override {
        for (auto& item : v.items) {
            item->apply(*this);
        }
    }

    void visit(ast::StructInit& v) override {
        for (auto& item : v.items) {
            item.second->apply(*this);
        }
    }

    void visit(ast::Reference& v) override {
        assert(v.identifier.symbol);
        const auto& symtab = *v.identifier.symbol.symtab();
        const auto& symptr = v.identifier.symbol;
        switch (symptr->type()) {
            case Symbol::Parameter: {
                const auto* ref_scope = m_scope.find_parent_scope(&symtab);
                if (ref_scope == &m_scope)
                    break;
                const TypeInfo& ti = ref_scope->function().parameter(symptr->index());
                auto nl_symptr = add_nonlocal_symbol(m_scope, symptr, ti.field_value_type());
                if (nl_symptr)
                    v.identifier.symbol = nl_symptr;
                break;
            }
            case Symbol::Function: {
                assert(v.index != no_index);
//                if (v.index == no_index) {
//                    assert(symtab.module() != nullptr);
//                    v.module = symtab.module();
//                    v.index = symptr.get_scope_index(m_scope);
//                }
                auto& ref_scope = v.module->get_scope(v.index);
                auto& ref_fn = ref_scope.function();
                if (ref_fn.is_generic() && !ref_fn.has_nonlocals_resolved()) {
                    ref_fn.set_nonlocals_resolved();
                    resolve_nonlocals_for_scope(ref_scope, ref_fn.ast());
                } else {
                    resolve_nonlocals_in_symtab(ref_scope);
                }
                if (v.module != &module()) {
                    // Referenced function is from another module -> we're done
                    break;
                }
                // add Nonlocal symbol
                if (ref_scope.has_nonlocals()) {
                    // The closure can't capture itself
                    if (m_scope.find_parent_scope(&ref_fn.symtab()) == &ref_scope)
                        throw recursive_closure(ref_fn.name(), v.source_loc);
                    auto nl_symptr = add_nonlocal_symbol(m_scope, symptr,
                                                         TypeInfo{ref_scope.function().signature_ptr()}, v.index);
                    if (nl_symptr)
                        v.identifier.symbol = nl_symptr;
                }
                break;
            }
            default:
                break;
        }
    }

    void visit(ast::Call& v) override {
        if (v.arg)
            v.arg->apply(*this);
        v.callable->apply(*this);
    }

    void visit(ast::OpCall& v) override {
        visit(*static_cast<ast::Call*>(&v));
    }

    void visit(ast::Condition& v) override {
        for (auto& item : v.if_then_expr) {
            item.first->apply(*this);
            item.second->apply(*this);
        }
        v.else_expr->apply(*this);
    }

    void visit(ast::WithContext& v) override {
        v.context->apply(*this);
        v.enter_function.apply(*this);
        v.leave_function.apply(*this);
        v.expression->apply(*this);
    }

    void visit(ast::Function& v) override {
        resolve_function_nonlocals(module().get_scope(v.scope_index));
    }

private:
    Module& module() { return m_scope.module(); }
    Function& function() const { return m_scope.function(); }

    SymbolPointer add_nonlocal_symbol(Scope& scope, SymbolPointer symptr, const TypeInfo& ti,
                                      Index fn_scope_idx = no_index)
    {
        auto& my_symtab = scope.function().symtab();
        const auto* owner = scope.find_parent_scope(symptr.symtab());
        if (owner == &scope)
            return {};
        assert(owner && scope.parent());
        if (scope.parent() != owner) {
            // Capture through the intervening function frames, including blocks.
            symptr = add_nonlocal_symbol(*scope.parent(), symptr, ti, fn_scope_idx);
        }
        assert(scope.find_parent_scope(symptr.symtab()) == scope.parent());

        SymbolPointer available;
        for (auto& sym : my_symtab) {
            if (sym.type() != Symbol::Nonlocal || sym.ref() != symptr)
                continue;
            const auto& captures = scope.nonlocals();
            const auto capture = std::ranges::find(captures, sym.index(), &Scope::Nonlocal::index);
            if (capture == captures.end()) {
                // Other specializations share the symbol table, but bind their own captures.
                if (!available)
                    available = my_symtab.find(sym);
            } else if (capture->fn_scope_idx == fn_scope_idx) {
                scope.add_nonlocal(sym.index(), ti, fn_scope_idx);
                return my_symtab.find(sym);
            }
        }

        if (!available) {
            auto nl_idx = my_symtab.count(Symbol::Nonlocal);
            available = my_symtab.add({symptr, Symbol::Nonlocal, nl_idx, 1});
            available->set_callable(ti.is_callable());
        }
        scope.add_nonlocal(available->index(), ti, fn_scope_idx);
        return available;
    }

    Scope& m_scope;
};


static void resolve_nonlocals_for_scope(Scope& scope, ast::Expression& body)
{
    ResolveNonlocalsVisitor visitor {scope};
    body.apply(visitor);
    resolve_nonlocals_in_symtab(scope);
}


void resolve_nonlocals(Scope& main, ast::Expression& body)
{
    resolve_nonlocals_for_scope(main, body);

    // Resolve other scopes (not referenced directly via main scope or AST)
    Module& module = main.module();
    for (unsigned i = 0; i != module.num_scopes(); ++i) {
        Scope& scope = module.get_scope(i);
        if (&scope == &main || !scope.has_function())
            continue;
        resolve_function_nonlocals(scope);
    }
}


} // namespace xci::script
