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
#include <deque>
#include <ranges>
#include <unordered_map>
#include <vector>

namespace xci::script {


namespace {

/// Captures of a single function. The function may be shared by multiple scopes.
struct FunctionCaptures {
    Scope& scope;  // the scope in which the function was visited
    std::vector<SymbolPointer> variables;  // captured parameters of the enclosing functions
    std::vector<Scope*> used_functions;  // functions from this module referenced in the body
    const ast::Return* default_value = nullptr;  // the function computes a default value of a struct field
};


class CaptureAnalysis {
public:
    explicit CaptureAnalysis(Module& module) : m_module(module) {}

    Module& module() const { return m_module; }

    /// Visit a function which has AST, unless it was already visited.
    void visit_function(Scope& scope);

    /// Collect captures and references to other functions from a function body.
    void visit_body(Scope& scope, ast::Expression& body);

    /// Add captures of the used functions to the functions that use them.
    /// The caller needs the values to call the function or to create its closure.
    void propagate();

    /// Write the results to scopes and function signatures.
    void finish();

private:
    const FunctionCaptures* find(const Scope& scope) const {
        const auto it = m_index.find(&scope.function());
        return it == m_index.end() ? nullptr : it->second;
    }

    Module& m_module;
    std::deque<FunctionCaptures> m_functions;  // NOTE: item addresses must not change
    std::unordered_map<const Function*, FunctionCaptures*> m_index;
};


class ResolveNonlocalsVisitor final: public ast::VisitorExclTypes {
public:
    using VisitorExclTypes::visit;

    explicit ResolveNonlocalsVisitor(CaptureAnalysis& analysis, FunctionCaptures& captures)
            : m_analysis(analysis), m_captures(captures), m_scope(captures.scope) {}

    void visit(ast::Definition& dfn) override {
        if (!dfn.expression)
            return;
        // Even a plain expression definition has its own function and capture slots.
        visit_compiled_function(dfn.symbol().get_scope(m_scope));
    }

    void visit(ast::Invocation& inv) override {
        inv.expression->apply(*this);
    }

    void visit(ast::Return& ret) override {
        ret.expression->apply(*this);
        if (ret.default_key)
            m_captures.default_value = &ret;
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
        const auto& symptr = v.identifier.symbol;
        switch (symptr->type()) {
            case Symbol::Parameter: {
                if (symptr.symtab() == &m_scope.function().symtab())
                    break;
                assert(m_scope.find_parent_scope(symptr.symtab()) != nullptr);
                auto& variables = m_captures.variables;
                if (std::ranges::find(variables, symptr) == variables.end())
                    variables.push_back(symptr);
                break;
            }
            case Symbol::Function: {
                assert(v.index != no_index);
                if (v.module != &m_analysis.module())
                    break;  // Functions from another module have no captures
                auto& scope = v.module->get_scope(v.index);
                m_analysis.visit_function(scope);
                use_function(scope);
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
        auto& scope = m_analysis.module().get_scope(v.scope_index);
        visit_compiled_function(scope);
        // A definition only makes the function available for later references
        if (!v.definition)
            use_function(scope);
    }

private:
    void visit_compiled_function(Scope& scope) {
        if (scope.function().has_compile())
            m_analysis.visit_function(scope);
    }

    void use_function(Scope& scope) {
        auto& used = m_captures.used_functions;
        if (std::ranges::find(used, &scope) == used.end())
            used.push_back(&scope);
    }

    CaptureAnalysis& m_analysis;
    FunctionCaptures& m_captures;
    Scope& m_scope;
};


void CaptureAnalysis::visit_function(Scope& scope)
{
    auto& fn = scope.function();
    if (&fn.module() == &m_module && fn.is_generic() && !m_index.contains(&fn))
        visit_body(scope, fn.ast());
}


void CaptureAnalysis::visit_body(Scope& scope, ast::Expression& body)
{
    auto& captures = m_functions.emplace_back(FunctionCaptures{.scope = scope});
    m_index.emplace(&scope.function(), &captures);
    ResolveNonlocalsVisitor visitor {*this, captures};
    body.apply(visitor);
}


void CaptureAnalysis::propagate()
{
    // Functions can call each other recursively, so repeat this until nothing changes.
    // The used functions were mostly visited after their users, so start from the end.
    bool changed;
    do {
        changed = false;
        for (auto& user : m_functions | std::views::reverse) {
            const auto& symtab = user.scope.function().symtab();
            for (const auto* used_scope : user.used_functions) {
                const auto* used = find(*used_scope);
                if (!used || used == &user)
                    continue;
                for (const auto& symptr : used->variables) {
                    if (symptr.symtab() == &symtab)
                        continue;  // own parameter
                    if (std::ranges::find(user.variables, symptr) != user.variables.end())
                        continue;
                    user.variables.push_back(symptr);
                    changed = true;
                }
            }
        }
    } while (changed);
}


void CaptureAnalysis::finish()
{
    for (auto& captures : m_functions) {
        auto& scope = captures.scope;
        auto& fn = scope.function();
        fn.set_nonlocals_resolved();
        if (captures.default_value && !captures.variables.empty())
            throw struct_default_not_constant(captures.default_value->default_key,
                                              captures.default_value->expression->source_loc);

        std::vector<TypeInfo> types;
        for (const auto& symptr : captures.variables) {
            const auto* owner = scope.find_parent_scope(symptr.symtab());
            assert(owner != nullptr);
            auto ti = owner->function().parameter(symptr->index()).field_value_type();
            if (ti.is_callable() && ti.ul_signature_ptr() == fn.signature_ptr()) {
                // copy if the target signature is same object as ti.signature
                ti = TypeInfo(std::make_shared<Signature>(ti.ul_signature()));
            }
            types.push_back(std::move(ti));
        }
        fn.signature().nonlocals = std::move(types);
        scope.set_nonlocals(captures.variables);

        if (fn.signature().has_generic_nonlocals()) {
            // Generic nonlocals mean the function itself was not generic,
            // but its nonlocals reference parameters of parent generic function.
            //
            // Until now, the function wouldn't need to be specialized.
            // Mark it as generic (not to be compiled).
            fn.set_compile(false);
        }

        // The function can be referenced also via other scopes
        for (auto* used_scope : captures.used_functions) {
            if (const auto* used = find(*used_scope); used && &used->scope != used_scope)
                used_scope->set_nonlocals(used->variables);
        }
    }
}

} // namespace


void resolve_nonlocals(Scope& main, ast::Expression& body)
{
    Module& module = main.module();
    CaptureAnalysis analysis {module};
    analysis.visit_body(main, body);

    // Visit other scopes (not referenced directly via main scope or AST)
    for (unsigned i = 0; i != module.num_scopes(); ++i) {
        Scope& scope = module.get_scope(i);
        if (&scope == &main || !scope.has_function())
            continue;
        if (scope.function().has_compile())
            analysis.visit_function(scope);
    }

    analysis.propagate();
    analysis.finish();
}


} // namespace xci::script
