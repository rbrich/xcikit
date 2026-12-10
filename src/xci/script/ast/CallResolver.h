// CallResolver.h created on 2026-12-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_CALL_RESOLVER_H
#define XCI_SCRIPT_AST_CALL_RESOLVER_H

#include "AST.h"
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/typing/overload_resolver.h>

namespace xci::script {

/// Call and return checking shared by type inference and specialization.
class CallResolver : public ast::VisitorExclTypes {
public:
    using ast::Visitor::visit;

    /// Check the returned expression against the helper or enclosing block's result.
    /// \param ret Return statement in the current scope.
    void visit(ast::Return& ret) final {
        if (ret.default_key) {
            m_cast_type = function().declared_return_type();
        } else if (m_expected_result) {
            const auto& declared = function().declared_return_type();
            m_cast_type = declared.is_unknown() ? m_expected_result : declared;
        }
        ret.expression->apply(*this);
        resolve_return_type(m_scope, m_value_type, produced_type(*ret.expression), ret.expression->source_loc);
    }

    /// Check an operator application using this pass's call visitor.
    /// \param op Operator call to check.
    void visit(ast::OpCall& op) final { visit(static_cast<ast::Call&>(op)); }

protected:
    ~CallResolver() = default;

    /// \param scope Lexical scope of the expressions being checked.
    /// \param expected_result Contextual result for an eagerly evaluated block.
    CallResolver(Scope& scope, const TypeInfo& expected_result)
        : m_scope(scope), m_expected_result(expected_result) {}

    struct CheckedCall {
        TypeInfo result;
        TypeInfo argument;  // solved parameter layout for the innermost application
    };

    /// Check an application, including any enclosing applications in the same chain.
    /// \param call AST providing the argument, callable and definition context.
    /// \param applications Pending outer applications, removed from the visitor before checking the argument.
    /// \param expected Expected result of this application.
    CheckedCall check_call(ast::Call& call, std::vector<CallSignature> applications, TypeInfo expected) {
        assert(m_call_sig.empty());
        call.applications.clear();
        CallArg arg{ti_void(), {}};
        if (call.arg) {
            const auto was_probing_argument = std::exchange(m_probing_argument, true);
            call.arg->apply(*this);
            m_probing_argument = was_probing_argument;
            assert(call.arg->source_loc);
            arg = {produced_type(*call.arg), call.arg->source_loc};
        }
        applications.emplace_back().set_arg(std::move(arg));
        applications.back().source_call = &call;
        applications.back().set_return_type(std::move(expected));

        // The callable can use the entire chain for overload resolution, or consume it in a nested call.
        m_call_sig = std::move(applications);
        call.callable->apply(*this);
        applications = std::exchange(m_call_sig, {});

        auto callable = std::move(m_value_type);
        TypeInfo result;
        if (callable.is_callable()) {
            result = resolve_call(callable.ul_signature_ptr(), applications, m_scope.type_args(),
                    [&](const TypeInfo& param) { check_argument(*call.arg, param); });
            if (call.definition) {
                // A definition such as `f = compose u v` delays the application until `f` is used.
                auto sig = std::make_shared<Signature>();
                sig->set_parameter(ti_void());
                sig->set_return_type(std::move(result));
                result = TypeInfo{std::move(sig)};
            }
        } else {
            result = non_callable_result(std::move(callable), applications);
        }
        return {std::move(result), applications.empty() ? ti_void() : std::move(applications.back().arg.type_info)};
    }

    /// Return the value type from the most recent expression check.
    /// \param expression Expression just visited in this pass.
    TypeInfo produced_type(const ast::Expression& expression) const {
        if (const auto* call = dynamic_cast<const ast::Call*>(&expression); call && !call->applications.empty()) {
            auto result = call->applications.back().result;
            resolve_generic_type(result, m_scope);
            return result;
        }
        return m_value_type.effective_type();
    }

    /// Recheck an argument independently of its enclosing call chain.
    /// \param arg Argument to coerce or specialize.
    /// \param expected Type supplied by the resolved parameter.
    void check_argument(ast::Expression& arg, const TypeInfo& expected) {
        assert(m_call_sig.empty());
        const auto was_probing_argument = std::exchange(m_probing_argument, false);
        m_cast_type = expected;
        arg.apply(*this);
        m_probing_argument = was_probing_argument;
        m_cast_type = {};
        m_call_sig.clear();
    }

    /// Find a contextual result for a block or an explicit nullary closure.
    /// \param expr Function expression being visited.
    /// \param fn Function in its current scope.
    TypeInfo function_expected_result(const ast::Function& expr, const Function& fn) const {
        if (expr.definition || fn.has_nonvoid_parameter())
            return {};
        if (fn.signature().is_nullary_value) {
            if (!m_call_sig.empty())
                return m_call_sig.back().return_type;
            if (m_cast_type.is_callable() && m_cast_type.ul_signature().param_type.is_void())
                return m_cast_type.ul_signature().return_type;
            return {};
        }
        return m_call_sig.empty() ? m_cast_type : TypeInfo{};
    }

    /// Function containing the expression being visited.
    Function& function() const { return m_scope.function(); }

    Scope& m_scope;
    TypeInfo m_value_type;  // inferred type of the value
    TypeInfo m_cast_type;   // target type of Cast
    std::vector<CallSignature> m_call_sig;  // actual argument types + expected return type
    bool m_probing_argument = false;  // argument checked before its parameter is known

private:
    /// Handle a value whose type the current pass cannot apply as a function.
    /// \param type Type of the callable expression after visiting it.
    /// \param applications Applications still pending after the visit.
    virtual TypeInfo non_callable_result(TypeInfo type, const std::vector<CallSignature>& applications) = 0;

    const TypeInfo& m_expected_result;
};

} // namespace xci::script

#endif // include guard
