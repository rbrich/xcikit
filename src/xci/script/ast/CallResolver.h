// CallResolver.h created on 2026-12-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_CALL_RESOLVER_H
#define XCI_SCRIPT_AST_CALL_RESOLVER_H

#include "AST.h"
#include <xci/script/typing/aggregate.h>
#include <xci/script/Error.h>
#include <xci/script/typing/TypeChecker.h>
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/typing/overload_resolver.h>
#include <xci/compat/scope_exit.h>

namespace xci::script {

/// Call and return checking shared by type inference and specialization.
class CallResolver : public ast::VisitorExclTypes {
public:
    using ast::Visitor::visit;

    /// Check the returned expression against the helper or enclosing block's result.
    /// \param ret Return statement in the current scope.
    void visit(ast::Return& ret) final {
        const auto& declared = function().declared_return_type();
        if (ret.default_key || declared.has_keys() || declared.is_callable()) {
            m_expected_type = declared;
        } else if (m_expected_result) {
            m_expected_type = declared.is_unknown() ? m_expected_result : declared;
        }
        ret.expression->apply(*this);
        resolve_return_type(m_scope, m_value_type, ret.expression->source_loc);
    }

    /// Check an operator application using this pass's call visitor.
    /// \param op Operator call to check.
    void visit(ast::OpCall& op) final { visit(static_cast<ast::Call&>(op)); }

    /// Recheck nested scalar literals once their enclosing layout is known.
    /// \param v Literal, possibly supplying the first field of a struct
    void visit(ast::Literal& v) final {
        if (m_probing_argument && !m_expected_type)
            v.ti = v.value.type_info();
        else if (!m_expected_type.is_hint() && m_expected_type.underlying().has_keys())
            v.ti = TypeChecker(std::move(m_expected_type)).resolve(v.value.type_info(), v);
        if (v.value.is_void())
            use_default_suffix(v.ti, 0);
        else
            use_literal_defaults(v.ti);
        m_value_type = v.ti;
    }

    /// Propagate positional destinations during both inference and specialization.
    /// \param v Tuple literal supplying a prefix of the expected fields
    void visit(ast::Tuple& v) final {
        auto type_check = make_type_checker(v.ti);
        const auto& spec = type_check.expected_type().underlying();  // specified/cast type
        // Calls recheck struct fields with their specialized parameter types after probing.
        const auto* fields = m_probing_argument ? nullptr : positional_fields(spec, v.items.size());
        TypeInfo::Subtypes subtypes(v.items.size());
        for (size_t i = 0; i < v.items.size(); ++i) {
            if (fields) {
                m_expected_type = (*fields)[i];
                resolve_generic_type(m_expected_type, m_scope);
                m_expected_type.set_hint(type_check.expected_type().is_hint());
            } else {
                m_expected_type = {};
            }
            v.items[i]->apply(*this);
            subtypes[i] = m_value_type.effective_type();
        }
        m_expected_type = {};
        TypeInfo inferred(std::move(subtypes));
        m_value_type = type_check.resolve(inferred, v);
        if (m_value_type.has_unknown())
            resolve_generic_type(m_value_type, m_scope);
        use_default_suffix(m_value_type, v.items.size());
        v.ti = m_value_type;
    }

    /// Check all elements against the same contextual type.
    /// \param v List literal, possibly containing aggregate initializers
    void visit(ast::List& v) final {
        auto type_check = make_type_checker(v.ti);
        const auto& expected_type = list_destination(type_check.expected_type());
        TypeInfo elem_type;
        for (auto& item : v.items) {
            if (expected_type.is_list()) {
                m_expected_type = expected_type.elem_type();
                m_expected_type.set_hint(type_check.expected_type().is_hint());
            } else {
                m_expected_type = {};
            }
            item->apply(*this);
            auto value_type = m_value_type.effective_type();
            if (expected_type.is_list())
                bind_keys(expected_type.elem_type(), value_type);
            if (item.get() == v.items.front().get()) {
                // first item
                elem_type = std::move(value_type);
            } else {
                // other items
                if (!is_compatible(elem_type, value_type))
                    throw list_elem_type_mismatch(elem_type, value_type, item->source_loc);
            }
        }
        m_expected_type = {};
        m_value_type = type_check.resolve(ti_list(std::move(elem_type)), v);
        resolve_generic_type(m_value_type, m_scope);
        const auto& list_type = list_destination(m_value_type);
        assert(list_type.is_list());
        if (list_type.elem_type().is_unspecified())
            throw missing_explicit_type(v.source_loc);
        use_literal_defaults(m_value_type);
        v.ti = m_value_type;
    }

    /// Infer the initializer's fields before deciding whether a cast is needed.
    /// \param v Possibly incomplete struct initializer.
    void visit(ast::StructInit& v) final {
        auto type_check = make_type_checker(v.ti);
        const auto& expected = type_check.expected_type();
        const auto& specified = expected.underlying();
        const bool keyed = specified.has_keys();
        if (!expected.is_hint() && !specified.is_unknown() && !keyed)
            throw struct_type_mismatch(specified, v.source_loc);

        // Check required fields individually for precise diagnostics. A cast hint
        // can instead apply to the whole struct, including a different set of keys.
        TypeInfo::Subtypes items(v.items.size());
        for (size_t i = 0; i < v.items.size(); ++i) {
            auto& [key, expr] = v.items[i];
            const auto* field = keyed ? specified.struct_item_by_key(key.name) : nullptr;
            if (field) {
                m_expected_type = *field;
                m_expected_type.set_hint(expected.is_hint());
            }
            expr->apply(*this);
            m_expected_type = {};
            items[i] = m_value_type.effective_type();
            if (keyed && !expected.is_hint()) {
                if (!field)
                    throw struct_unknown_key(expected, key.name, expr->source_loc);
                if (!match_type(items[i], *field, expr.get()))
                    throw struct_key_type_mismatch(expected, *field, items[i], expr->source_loc);
            }
            items[i].set_key(key.name);
        }
        v.ti = TypeInfo(std::move(items));
        if (keyed && (!expected.is_hint() || match_type(v.ti, specified, &v)))
            v.ti = type_check.take_resolved_type();
        // The type can come from an earlier pass, before the enclosing function was specialized.
        if (v.ti.has_unknown())
            resolve_generic_type(v.ti, m_scope);
        if (v.ti.is_struct()) {
            for (auto& field : v.ti.subtypes()) {
                if (std::ranges::none_of(v.items, [&](const auto& item) { return item.first.name == field.key(); }))
                    use_default(field);
            }
        }
        m_value_type = v.ti;
    }

    /// The cast expression is translated to a call to `cast` method from the Cast class.
    /// The inner expression type and the cast type are used to look up the instance of Cast.
    /// (Also translates to `init` method from Init class.)
    /// \param cast Cast or initialization expression.
    void visit(ast::Cast& cast) final {
        auto orig_call_sig = std::exchange(m_call_sig, {});
        compat::scope_exit g{[&]{ m_call_sig = std::move(orig_call_sig); }};

        // Resolve the inner expression -> m_value_type
        // (the Expression might use the specified type from `m_expected_type`)
        resolve_generic_type(cast.ti, m_scope);
        m_expected_type = cast.ti;
        m_expected_type.set_hint(true);
        cast.expression->apply(*this);
        m_expected_type = {};
        const auto& value = m_value_type.effective_type();

        // Cast to the same type or same underlying type (from/to a named type) -> noop
        const bool same_function = value.is_function() && cast.ti.is_function()
                                   && match_type(value, cast.ti).is_exact();
        if (!cast.is_init && (same_function || is_same_underlying(value, cast.ti))) {
            cast.cast_function.reset();
            if (same_function)
                cast.ti = value;  // Preserve the nullary-closure value type.
            m_value_type = cast.ti;
            cast.evaluate = is_forwarding_definition(cast);
            return;
        }

        // Look up the cast function with the resolved arg/return types
        m_call_sig.emplace_back().set_arg({value, cast.expression->source_loc});
        m_call_sig.back().set_return_type(cast.ti);
        cast.cast_function->apply(*this);
        cast.cast_function->evaluate = true;
        assert(m_value_type.is_callable());
        const auto& cast_result = m_value_type.ul_signature().return_type;
        if (!is_compatible(cast.ti, cast_result))
            throw unexpected_return_type(cast.ti, cast_result, cast.source_loc);

        // Set the effective type of the Cast expression and restore the call types
        m_value_type = std::move(m_call_sig.back().return_type);
        cast.evaluate = is_forwarding_definition(cast);
    }

protected:
    ~CallResolver() = default;

    /// \param scope Lexical scope of the expressions being checked.
    /// \param expected_result Contextual result for an eagerly evaluated block.
    CallResolver(Scope& scope, const TypeInfo& expected_result)
        : m_scope(scope), m_expected_result(expected_result) {}

    /// Called for each field that an initializer omits, in its resolved layout.
    /// The compiler will emit the default of this field.
    /// \param field Omitted field, possibly a struct with defaults only on its nested fields.
    virtual void use_default(TypeInfo& field) {}

    /// Report fields omitted by a positional initializer.
    /// \param type Resolved type of the initializer. Computed defaults occur only in anonymous structs.
    /// \param supplied Number of leading fields supplied by the initializer.
    void use_default_suffix(TypeInfo& type, size_t supplied) {
        if (!type.is_struct())
            return;
        for (size_t i = supplied; i < type.subtypes().size(); ++i)
            use_default(type.subtypes()[i]);
    }

    /// Report fields omitted by a scalar or list literal, which can supply
    /// the first field at several levels.
    /// \param type Resolved type of the literal.
    void use_literal_defaults(TypeInfo& type) {
        if (!type.is_struct() || !type.has_keys())
            return;
        use_default_suffix(type, 1);
        use_literal_defaults(type.subtypes().front());
    }

    /// Resolve a definition while keeping field names on the destination only.
    /// \param scope Scope of the defined function or value.
    /// \param loc Source location of its initializer.
    void resolve_definition(Scope& scope, const SourceLocation& loc) {
        auto& fn = scope.function();
        // A value reference is an implicit nullary function. Check its result
        // against the declaration without copying the source field defaults.
        if (!m_value_type.is_callable() ||
                (fn.parameter().is_implicit_void() && fn.declared_return_type() &&
                 m_value_type.ul_signature().has_implicit_void_param())) {
            resolve_return_type(scope, m_value_type, loc);
            return;
        }
        fn.signature() = m_value_type.ul_signature();
    }

    /// Whether a definition has to call the callable computed by its expression.
    /// A definition like `g = f:(Int -> Int)` adopts the signature of the resulting
    /// callable, so its body forwards the argument to it. A callable with an implicit
    /// Void parameter is already evaluated inside the expression.
    /// Expects the resolved type of the expression in `m_value_type`.
    /// \param expr Expression that leaves its result on the stack.
    bool is_forwarding_definition(const ast::Expression& expr) const {
        return expr.definition && m_value_type.is_callable()
               && !m_value_type.ul_signature().has_implicit_void_param();
    }

    /// Infer an argument before its parameter type is known.
    /// \param arg Argument expression, or nullptr for a nullary call.
    CallArg probe_argument(ast::Expression* arg) {
        assert(m_call_sig.empty());
        if (!arg)
            return {ti_void(), {}};

        const auto was_probing_argument = std::exchange(m_probing_argument, true);
        arg->apply(*this);
        m_probing_argument = was_probing_argument;
        assert(arg->source_loc);
        return {m_value_type.effective_type(), arg->source_loc, arg};
    }

    /// Check an application, including any enclosing applications in the same chain.
    /// \param call AST providing the argument, callable and definition context.
    /// \param specialize Recheck arguments with the specialized parameter layout.
    /// \param declares_parameter The call is a definition of a function with declared type.
    void check_call(ast::Call& call, bool specialize, bool declares_parameter) {
        auto applications = std::exchange(m_call_sig, {});
        call.mode = ast::CallMode::Unresolved;
        call.parameter_type = {};
        call.coerce_argument = false;

        auto& application = applications.emplace_back();
        application.set_return_type(std::move(m_expected_type));
        application.set_arg(probe_argument(call.arg.get()));
        application.source_call = &call;

        // The callable can use the entire chain for overload resolution, or consume it in a nested call.
        m_call_sig = std::move(applications);
        call.callable->apply(*this);
        applications = std::exchange(m_call_sig, {});

        auto callable = std::move(m_value_type);
        resolve_generic_type(callable, m_scope);
        const bool has_signature = callable.is_callable();
        if (applications.empty()) {
            // A nested call already wrote the results for the whole chain.
            // Intrinsics consume their arguments without resolving a call chain.
            if (call.mode == ast::CallMode::Unresolved)
                call.ti = has_signature ? TypeInfo{callable.ul_signature_ptr()} : std::move(callable);
        } else if (has_signature) {
            resolve_call(callable.ul_signature_ptr(), applications, m_scope.type_args());
        } else if (callable.is_unknown()) {
            call.ti = {};
        } else {
            throw unexpected_argument(callable, applications.back().arg.source_loc);
        }
        // Specialization can supply bindings for callbacks that were generic on the first visit.
        if (call.arg && (call.coerce_argument || (specialize && call.parameter_type && !call.parameter_type.is_void())))
            check_argument(*call.arg, call.parameter_type);

        call.evaluate = false;
        if (call.definition && (has_signature || call.mode != ast::CallMode::Unresolved)) {
            if (declares_parameter && call.ti.is_callable() && !call.ti.ul_signature().has_implicit_void_param()) {
                // A definition such as `f:Int->Int = compose u v` forwards its argument
                // to the function returned by the call.
                call.evaluate = true;
                return;
            }
            // A definition such as `f = compose u v` delays the application until `f` is used.
            auto sig = std::make_shared<Signature>();
            sig->set_parameter(ti_implicit_void());
            sig->set_return_type(std::move(call.ti));
            call.ti = TypeInfo{std::move(sig)};
        }
    }

    /// Use the declared destination for a conditional on the right of a definition.
    /// \param cond Conditional whose branches share the destination
    TypeInfo condition_destination(const ast::Condition& cond) {
        if (cond.definition && !m_expected_type) {
            const auto& declared = cond.definition->symbol().get_function(m_scope).declared_return_type();
            if (declared.has_keys())
                return declared;
        }
        return std::move(m_expected_type);
    }

    /// Check a conditional branch as a value while using later arguments to resolve direct callees.
    /// \param branch Branch expression being checked.
    /// \param applications Pending applications of the conditional result.
    void check_branch(ast::Expression& branch, const std::vector<CallSignature>& applications) {
        assert(m_call_sig.empty());

        // Direct callees need later arguments for overload resolution and specialization.
        // Nested conditionals forward them to their branches. Calls must resolve
        // independently so they don't consume applications of the conditional result.
        if (!applications.empty() &&
                (dynamic_cast<ast::Reference*>(&branch) ||
                 dynamic_cast<ast::Function*>(&branch) ||
                 dynamic_cast<ast::Condition*>(&branch)))
            m_call_sig = applications;

        const auto expected = m_expected_type;
        branch.apply(*this);
        m_call_sig.clear();
        m_value_type = m_value_type.effective_type();
        bind_keys(expected, m_value_type);
    }

    /// Recheck an argument independently of its enclosing call chain.
    /// \param arg Argument to coerce or specialize.
    /// \param expected Type supplied by the resolved parameter.
    void check_argument(ast::Expression& arg, const TypeInfo& expected) {
        assert(m_call_sig.empty());
        const auto was_probing_argument = std::exchange(m_probing_argument, false);
        m_expected_type = expected;
        arg.apply(*this);
        m_probing_argument = was_probing_argument;
        m_expected_type = {};
        m_call_sig.clear();
    }

    /// Find a contextual result for a block or an explicit nullary closure.
    /// \param expr Function expression being visited.
    /// \param fn Function in its current scope.
    TypeInfo function_expected_result(const ast::Function& expr, const Function& fn) const {
        if (fn.parameter().is_implicit_void() && fn.declared_return_type())
            return fn.declared_return_type();
        if (expr.definition || fn.parameter().is_nonvoid())
            return {};
        if (fn.parameter().is_explicit_void()) {
            if (!m_call_sig.empty())
                return m_call_sig.back().return_type;
            if (m_expected_type.is_callable() && m_expected_type.ul_signature().param_type.is_void())
                return m_expected_type.ul_signature().return_type;
            return {};
        }
        return m_call_sig.empty() ? m_expected_type : TypeInfo{};
    }

    /// Consume the contextual type if available, otherwise take the expression's existing type.
    /// \param fallback Type established by an earlier resolution pass.
    TypeChecker make_type_checker(TypeInfo& fallback) {
        return TypeChecker(std::move(m_expected_type ? m_expected_type : fallback));
    }

    /// Function containing the expression being visited.
    Function& function() const { return m_scope.function(); }

    Scope& m_scope;
    TypeInfo m_value_type;  // inferred type of the value
    TypeInfo m_expected_type;   // cast hint or required contextual type
    std::vector<CallSignature> m_call_sig;  // actual argument types + expected return type
    bool m_probing_argument = false;  // argument checked before its parameter is known

private:
    const TypeInfo& m_expected_result;
};

} // namespace xci::script

#endif // include guard
