// generic_resolver.cpp created on 2022-12-31 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "generic_resolver.h"
#include "aggregate.h"


namespace xci::script {


template<class F>
static void transform_vars(TypeInfo& type, const F& transform)
{
    if (type.is_generic()) {
        type.copy_from_no_key(transform(type.symptr()));
    } else if (type.is_function()) {
        // Copy shared signatures before substituting into a type expression.
        auto sig = std::make_shared<Signature>(type.signature());
        transform_vars(sig->param_type, transform);
        transform_vars(sig->return_type, transform);
        for (auto& capture : sig->nonlocals)
            transform_vars(capture, transform);
        type.copy_from_no_key(TypeInfo{std::move(sig)});
    } else if (type.is_list() || type.is_struct()) {
        for (auto& sub : type.subtypes())
            transform_vars(sub, transform);
    }
}


static TypeInfo expand_var(SymbolPointer var, const TypeArgs& bindings, std::vector<SymbolPointer>& expanding)
{
    const auto rep = bindings.representative(var);
    auto type = bindings.get(var);
    if (!type)
        return ti_var(rep);
    if (type.has_generic()) {
        // Combining individually finite lexical environments can close a cycle.
        if (std::ranges::find(expanding, rep) != expanding.end())
            throw unexpected_argument_type(ti_var(rep), type, {});
        expanding.push_back(rep);
        transform_vars(type, [&](SymbolPointer child) { return expand_var(child, bindings, expanding); });
        expanding.pop_back();
    }
    return type;
}


bool contains_var(const TypeInfo& type, SymbolPointer var)
{
    if (type.is_generic())
        return type.symptr() == var;
    if (type.is_function()) {
        const auto& sig = type.signature();
        return contains_var(sig.param_type, var) || contains_var(sig.return_type, var) ||
               std::ranges::any_of(sig.nonlocals, [&](const auto& t) { return contains_var(t, var); });
    }
    return (type.is_struct() || type.is_list()) &&
           std::ranges::any_of(type.subtypes(), [&](const auto& t) { return contains_var(t, var); });
}


void collect_type_vars(const TypeInfo& type, std::vector<SymbolPointer>& vars)
{
    if (type.is_generic()) {
        vars.push_back(type.symptr());
    } else if (type.is_function()) {
        const auto& sig = type.signature();
        collect_type_vars(sig.param_type, vars);
        collect_type_vars(sig.return_type, vars);
        for (const auto& capture : sig.nonlocals)
            collect_type_vars(capture, vars);
    } else if (type.is_struct() || type.is_list()) {
        for (const auto& sub : type.subtypes())
            collect_type_vars(sub, vars);
    }
}


size_t count_type_nodes(const TypeInfo& type)
{
    size_t count = 1;
    if (type.is_function()) {
        const auto& sig = type.signature();
        count += count_type_nodes(sig.param_type) + count_type_nodes(sig.return_type);
        for (const auto& capture : sig.nonlocals)
            count += count_type_nodes(capture);
    } else if (type.is_struct() || type.is_list()) {
        for (const auto& sub : type.subtypes())
            count += count_type_nodes(sub);
    }
    return count;
}


bool resolve_type_arg(SymbolPointer var, TypeInfo& resolved, const TypeArgs& type_args)
{
    if (!var)
        return false;
    std::vector<SymbolPointer> expanding;
    const auto type = expand_var(var, type_args, expanding);
    if (type.is_generic() && type.symptr() == var)
        return false;
    resolved.copy_from_no_key(type);
    return true;
}


void resolve_generic_type(TypeInfo& sig, const TypeArgs& type_args)
{
    std::vector<SymbolPointer> expanding;
    transform_vars(sig, [&](SymbolPointer var) { return expand_var(var, type_args, expanding); });
}


void resolve_generic_type(TypeInfo& sig, const Scope& scope)
{
    if (!sig.has_generic())
        return;
    // A parent can alias two variables while a child binds either member.
    // Resolve against their combined groups, with inner bindings taking priority.
    TypeArgs bindings;
    for (auto* s = &scope; s; s = s->parent())
        bindings.add_from(s->type_args());
    resolve_generic_type(sig, bindings);
}


void resolve_type_vars(Signature& signature, const TypeArgs& type_args)
{
    resolve_generic_type(signature.param_type, type_args);
    resolve_generic_type(signature.return_type, type_args);
}


void resolve_type_vars(Signature& signature, const Scope& scope)
{
    resolve_generic_type(signature.param_type, scope);
    resolve_generic_type(signature.return_type, scope);
}


void resolve_return_type(Scope& scope, const TypeInfo& expr_type, const SourceLocation& loc)
{
    auto& fn = scope.function();
    auto& sig = fn.signature();
    // Check for self returns before unwrapping an unfinished block signature.
    if (sig.return_type.has_unknown() && expr_type.is_callable() && &sig == &expr_type.ul_signature())
        throw missing_explicit_type(loc);  // the return type is recursive!

    // Returned blocks execute implicitly, but explicit nullary functions remain values.
    auto deduced = expr_type.effective_type();
    if (deduced.is_unspecified()) {
        if (sig.return_type.has_unknown() && !sig.has_any_generic())
            throw missing_explicit_type(loc);
        return;  // nothing to resolve
    }

    const bool returns_closure = deduced.is_callable() && deduced.ul_signature().has_explicit_void_param();
    const auto matches_result = [&](const TypeInfo& target) {
        return (returns_closure && is_compatible(target, deduced)) ||
               is_compatible(target.effective_type(), deduced);
    };
    auto expected = fn.declared_return_type();
    if (expected) {
        bind_keys(expected, deduced);
        if (expected.has_generic()) {
            // The body may still contain result variables from independent calls.
            // Keep the relationships in the declaration until specialization resolves the body.
            if (!deduced.has_unknown()) {
                unify_types(expected, deduced, scope.type_args(),
                        [&loc](const TypeInfo& exp, const TypeInfo& got) {
                            throw unexpected_return_type(exp, got, loc);
                        });
            }
            resolve_generic_type(expected, scope);
        }
        if (!matches_result(expected))
            throw unexpected_return_type(expected, deduced, loc);
    }
    if (sig.return_type.has_unknown()) {
        resolve_generic_type(sig.param_type, scope.type_args());
        sig.set_return_type(expected && deduced.has_unknown() ? expected : deduced);
    } else if (!matches_result(sig.return_type)) {
        throw unexpected_return_type(sig.return_type, deduced, loc);
    } else if (returns_closure && &sig.return_type.effective_type() != &sig.return_type) {
        const auto& prior_value = sig.return_type.effective_type();
        if (!prior_value.is_callable() || !prior_value.ul_signature().has_explicit_void_param())
            sig.set_return_type(deduced);
    } else if (!expected && !deduced.has_unknown() && &sig.return_type.effective_type() == &sig.return_type) {
        // The type inherited from the generic signature refers to its default helpers.
        // The returned function has its own, specialized together with this function.
        sig.set_return_type(deduced);
    }
}


namespace {

/// Holds the context shared by all steps of a single unification.
class Unifier {
public:
    Unifier(TypeArgs& bindings, const UnexpectedTypeCallback& mismatch_cb,
            const std::function<void(const TypeInfo&)>& on_default)
        : m_bindings(bindings), m_mismatch_cb(mismatch_cb), m_on_default(on_default) {}

    /// See `unify_types`
    bool unify(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr = nullptr);

    /// See `unify_parameters`
    bool unify_params(const TypeInfo& param, const TypeInfo& arg);

private:
    /// Bind a type variable. At least one of the types must be generic.
    bool unify_var(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr);
    bool unify_function(const Signature& param, const Signature& arg);
    bool unify_fields(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr);
    bool unify_items(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr);

    /// Report incompatible types
    /// \returns false, i.e. the result of the failed unification
    bool mismatch(const TypeInfo& param, const TypeInfo& arg) const {
        m_mismatch_cb(param, arg);
        return false;
    }

    TypeArgs& m_bindings;
    const UnexpectedTypeCallback& m_mismatch_cb;
    const std::function<void(const TypeInfo&)>& m_on_default;
};


bool Unifier::unify(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr)
{
    if (param.is_unspecified() || arg.is_unspecified())
        return true;
    if (const auto* cond = dynamic_cast<const ast::Condition*>(expr)) {
        return match_branches(*cond, [&](const ast::Expression* branch) {
            return unify(param, branch->type_info().effective_type(), branch);
        });
    }
    if (param.is_generic() || arg.is_generic())
        return unify_var(param, arg, expr);
    if (param.is_function() && arg.is_function())
        return unify_function(param.signature(), arg.signature());
    if (param.is_struct() && (arg.is_struct() || is_scalar_or_list_literal(expr)))
        return unify_fields(param, arg, expr);
    if (param.is_list() && arg.is_list())
        return unify_items(param, arg, expr);
    if (match_type(arg, param, expr))
        return true;
    return mismatch(param, arg);
}


bool Unifier::unify_params(const TypeInfo& param, const TypeInfo& arg)
{
    if (!param.is_struct() || !arg.is_struct())
        return unify(param, arg);
    if (param.is_implicit_void() != arg.is_implicit_void() ||
        param.subtypes().size() != arg.subtypes().size())
        return mismatch(param, arg);
    for (size_t i = 0; i < param.subtypes().size(); ++i) {
        if (!unify(param.subtypes()[i], arg.subtypes()[i]))
            return false;
    }
    return true;
}


bool Unifier::unify_var(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr)
{
    // A group can be bound to a compound type containing other variables.
    // Unify its expansion to constrain those variables as well.
    TypeInfo lhs = param;
    TypeInfo rhs = arg;
    resolve_generic_type(lhs, m_bindings);
    resolve_generic_type(rhs, m_bindings);
    if (!lhs.is_generic() && !rhs.is_generic())
        return unify(lhs, rhs, expr);
    if (!lhs.is_generic())
        std::swap(lhs, rhs);
    const auto var = lhs.symptr();
    if (rhs.is_generic() && var == rhs.symptr())  // same type var
        return true;
    if (contains_var(rhs, var))  // recursive type
        return mismatch(param, arg);
    rhs.set_hint(false);  // Bind the type without the cast context.
    m_bindings.add(var, rhs);
    return true;
}


bool Unifier::unify_function(const Signature& param, const Signature& arg)
{
    return unify_params(param.param_type, arg.param_type) &&
           unify(param.return_type, arg.return_type);
}


bool Unifier::unify_fields(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr)
{
    return visit_aggregate_fields(param, arg, expr,
            [&](const TypeInfo& dst, const TypeInfo& src, const ast::Expression* item) {
                return unify(dst, src, item);
            }, [&](const TypeInfo& field) {
                if (m_on_default)
                    m_on_default(field);
                return true;
            }, [&] { return mismatch(param, arg); });
}


bool Unifier::unify_items(const TypeInfo& param, const TypeInfo& arg, const ast::Expression* expr)
{
    return match_list_items(expr, [&](const ast::Expression* item) {
        const auto& src = item ? item->type_info().effective_type() : arg.elem_type();
        return unify(param.elem_type(), src, item);
    });
}

}  // namespace


bool unify_parameters(const TypeInfo& param, const TypeInfo& arg, TypeArgs& bindings,
                      const UnexpectedTypeCallback& mismatch_cb)
{
    return Unifier(bindings, mismatch_cb, {}).unify_params(param, arg);
}


bool unify_types(const TypeInfo& param, const TypeInfo& arg, TypeArgs& bindings,
                 const UnexpectedTypeCallback& mismatch_cb, const ast::Expression* expr,
                 const std::function<void(const TypeInfo&)>& on_default)
{
    return Unifier(bindings, mismatch_cb, on_default).unify(param, arg, expr);
}


std::map<SymbolPointer, TypeInfo> explicit_type_args(const Function& fn, const std::vector<TypeInfo>& type_args)
{
    std::map<SymbolPointer, TypeInfo> res;
    if (type_args.size() > fn.num_type_params())
        return res;
    auto arg = type_args.begin();
    for (auto var : fn.symtab().filter(Symbol::TypeVar)) {
        if (arg == type_args.end())
            break;
        if (!var->is_implicit())
            res.emplace(var, *arg++);
    }
    return res;
}


void substitute_type_vars(TypeInfo& type, const std::map<SymbolPointer, TypeInfo>& replacements)
{
    transform_vars(type, [&](SymbolPointer var) {
        const auto it = replacements.find(var);
        return it == replacements.end() ? ti_var(var) : it->second;
    });
}


TypeInfo instantiate_function_type(TypeInfo type, SymbolTable& caller, const SymbolTable& declaration,
                                   std::map<SymbolPointer, TypeInfo>& instances)
{
    transform_vars(type, [&](SymbolPointer var) {
        if (const auto it = instances.find(var); it != instances.end())
            return it->second;
        // Variables captured from an enclosing declaration keep their identity.
        for (auto* parent = declaration.parent(); parent; parent = parent->parent()) {
            if (var.symtab() == parent)
                return ti_var(var);
        }
        auto& instance = instances[var];
        if (!instance) {
            const auto name = var->is_implicit() ? var->name() : intern("$" + var->name().str());
            instance = ti_var(caller.add_implicit_type_var(name));
        }
        return instance;
    });
    return type;
}


}  // namespace xci::script
