// overload_resolver.cpp created on 2022-12-31 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "overload_resolver.h"
#include "generic_resolver.h"
#include "aggregate.h"
#include <xci/script/Module.h>
#include <xci/script/ast/AST.h>
#include <algorithm>
#include <ranges>

namespace xci::script {

using std::ranges::views::reverse;

/// Return signature without intermediate Void parameters
static const Signature& application_signature(const Signature& entry)
{
    const auto* sig = &entry;
    while (sig->forwards_argument())
        sig = &sig->return_type.ul_signature();
    return *sig;
}

struct ApplicationChain {
    explicit ApplicationChain(const Signature& signature) : entry(&signature) {}

    const Signature* advance(const TypeArgs& bindings) {
        if (applied) {
            auto result = applied->return_type;
            if (result.is_generic())
                resolve_generic_type(result, bindings);
            if (!result.is_callable()) {
                deferred = result.is_unknown();
                return nullptr;
            }
            returned = result.ul_signature_ptr();
            entry = returned.get();
        }
        applied = &application_signature(*entry);
        return applied;
    }

    const Signature* entry;
    const Signature* applied = nullptr;
    SignaturePtr returned;
    bool deferred = false;
};


std::pair<const Candidate*, bool> find_best_candidate(const std::vector<Candidate>& candidates)
{
    bool conflict = false;
    MatchScore score = MatchScore::mismatch();
    const Candidate* found = nullptr;
    for (const auto& item : candidates) {
        if (!item.match)
            continue;
        if (item.match > score) {
            // found better match
            score = item.match;
            found = &item;
            conflict = false;
            continue;
        }
        if (item.match == score) {
            // found same match -> conflict
            conflict = true;
        }
    }
    return {found, conflict};
}


// A cast or provisional return type is a hint. Commit its bindings only if
// every part agrees with the constraints already established by arguments.
// E.g. `f(a):Int` may either hint a generic function `f` to specialize to return `Int`,
//      or otherwise it will cast the result of `f(a)` to `Int`
static void apply_return_hint(const TypeInfo& result, const TypeInfo& hint, TypeArgs& bindings)
{
    auto trial = bindings;
    if (unify_types(result, hint, trial, [](const TypeInfo&, const TypeInfo&) {}))
        bindings = std::move(trial);
}


Signature called_signature(std::span<const CallSignature> calls)
{
    auto sig = calls.front().signature();
    for (const auto& call : calls.subspan(1)) {
        auto result = std::make_shared<Signature>(std::move(sig));
        sig = call.signature();
        sig.set_return_type(TypeInfo{std::move(result)});
    }
    return sig;
}


// Defer defaults until all arguments and result hints in the chain have contributed.
static void collect_default(const TypeInfo& field, const SourceLocation& loc,
                            std::vector<TypeInfo>& omitted, std::vector<NameId>& keys)
{
    if (field.has_explicit_default()) {
        if (field.has_generic())
            omitted.push_back(field);
    } else if (field.underlying().has_keys()) {
        keys.push_back(field.key());
        for (const auto& nested : field.underlying().subtypes())
            collect_default(nested, loc, omitted, keys);
        keys.pop_back();
    } else {
        keys.push_back(field.key());
        throw struct_default_missing(keys, loc);
    }
}


// A type parameter of the calling function stays open until that function is specialized.
// Other variables, e.g. the element type of an empty list, can be inferred at the call.
static bool is_caller_type_param(SymbolPointer var)
{
    if (!var->is_implicit())
        return true;
    // Untyped parameters have implicit variables.
    const auto* fn = var.symtab()->function();
    return fn && contains_var(fn->signature().param_type, var);
}


// Find variables that the arguments tie to type parameters of the calling function.
static std::vector<SymbolPointer> caller_type_params(const std::vector<CallSignature>& calls, const TypeArgs& bindings)
{
    std::vector<SymbolPointer> arg_vars;
    for (const auto& call : calls)
        collect_type_vars(call.arg.type_info, arg_vars);
    std::vector<SymbolPointer> res;
    for (const auto var : arg_vars) {
        if (is_caller_type_param(var)) {
            auto type = ti_var(var);
            resolve_generic_type(type, bindings);
            collect_type_vars(type, res);
        }
    }
    return res;
}


static void infer_defaults(const std::vector<TypeInfo>& omitted, const std::vector<CallSignature>& calls, TypeArgs& bindings)
{
    if (omitted.empty())
        return;
    const auto caller_vars = caller_type_params(calls, bindings);
    for (auto field : omitted) {
        resolve_generic_type(field, bindings);
        if (!field.has_generic())
            continue;
        // The caller's arguments will determine the type. The default is checked against it later.
        if (std::ranges::any_of(caller_vars, [&](SymbolPointer var) { return contains_var(field, var); }))
            continue;
        const auto helper = field.default_initializer();
        const auto type = helper ? helper.module()->get_scope(helper.scope_index()).function().signature().return_type
                                  : field.default_value().get().type_info();
        // A computed default can itself require the specialization being inferred.
        if (!type.has_unknown())
            apply_return_hint(field, type, bindings);
    }
}


TypeArgs specialize_signature(const SignaturePtr& signature, const std::vector<CallSignature>& call_sig_stack, TypeArgs call_type_args)
{
    ApplicationChain chain(*signature);
    std::vector<std::pair<TypeInfo, TypeInfo>> return_hints;
    std::vector<TypeInfo> omitted;
    for (const CallSignature& call_sig : call_sig_stack | reverse) {
        const auto* sig = chain.advance(call_type_args);
        if (!sig)
            throw unexpected_argument(TypeInfo{std::make_shared<Signature>(*chain.applied)}, call_sig.arg.source_loc);
        const auto& param = sig->param_type;
        const auto& arg = call_sig.arg.type_info;
        const auto& loc = call_sig.arg.source_loc;
        if (!sig->has_nonvoid_param() && call_sig.signature().has_nonvoid_param())
            throw unexpected_argument(TypeInfo{std::make_shared<Signature>(*sig)}, loc);
        if (param.has_generic() || arg.has_generic()) {
            const auto mismatch = [&](const TypeInfo& exp, const TypeInfo& got) {
                throw unexpected_argument_type(exp, got, param, arg, loc);
            };
            if (call_sig.from_signature) {
                unify_parameters(param, arg, call_type_args, mismatch);
            } else {
                std::vector<NameId> keys;
                unify_types(param, arg, call_type_args, mismatch, call_sig.arg.expression,
                        [&](const TypeInfo& field) { collect_default(field, loc, omitted, keys); });
            }
        }
        if (sig->return_type.has_generic() && !call_sig.return_type.is_unspecified())
            return_hints.emplace_back(sig->return_type, call_sig.return_type);
    }
    for (const auto& [result, hint] : return_hints)
        apply_return_hint(result, hint, call_type_args);
    infer_defaults(omitted, call_sig_stack, call_type_args);
    return call_type_args;
}


static void resolve_call_arguments(std::vector<CallSignature>& calls, const TypeArgs& solution, TypeArgs& caller)
{
    for (auto& call : calls) {
        auto& arg = call.arg.type_info;
        if (!arg.has_generic())
            continue;
        TypeInfo resolved = arg;
        resolve_generic_type(resolved, solution);
        unify_types(arg, resolved, caller, [&](const TypeInfo& exp, const TypeInfo& got) {  // NOLINT(readability-suspicious-call-argument)
            throw unexpected_argument_type(exp, got, call.arg.source_loc);
        });
        arg = std::move(resolved);
    }
}


void resolve_call(const SignaturePtr& signature, std::vector<CallSignature>& calls, TypeArgs& caller)
{
    const TypeArgs bindings = specialize_signature(signature, calls);
    resolve_call_arguments(calls, bindings, caller);
    auto solved = *signature;
    resolve_type_vars(solved, bindings);
    ApplicationChain chain(solved);
    for (CallSignature& call : calls | reverse) {
        const bool first = &call == &calls.back();
        const auto* sig = chain.advance(bindings);
        assert(sig);
        // check type of next param
        const auto& full_param = sig->param_type;
        const auto match = match_type(call.arg.type_info, full_param, call.arg.expression);
        if (!match)
            throw unexpected_argument_type(full_param, call.arg.type_info, call.arg.source_loc);
        if (call.source_call) {
            auto& owner = *call.source_call;
            const auto* callable = owner.callable.get();
            // A direct call consumes the argument unless an implicit Void stage
            // forwards it. Block bodies perform implicit evaluations themselves.
            if (first && (dynamic_cast<const ast::Reference*>(callable) ||
                          dynamic_cast<const ast::Function*>(callable))) {
                owner.mode = chain.entry == sig ? ast::CallMode::Direct : ast::CallMode::DirectAndExecute;
            } else {
                assert(!sig->has_implicit_void_param());
                owner.mode = ast::CallMode::Execute;
            }
            owner.ti = sig->return_type.effective_type();
            // The owning call rechecks its argument with the full parameter
            // layout, including the fields omitted at that call site.
            owner.parameter_type = full_param;
            owner.coerce_argument = match.is_coerce();
        }
    }
}


TypeArgs resolve_instance_types(const Signature& signature, const std::vector<CallSignature>& call_sig_stack, const TypeInfo& cast_type)
{
    ApplicationChain chain(signature);
    const CallSignature* last = nullptr;
    TypeArgs res;
    for (const CallSignature& call_sig : call_sig_stack | reverse) {
        const auto* sig = chain.advance(res);
        if (!sig) {
            // The chosen instance can determine the result of a method such as
            // subscript. Check the remaining applications against that method.
            if (chain.deferred)
                break;
            throw unexpected_argument(TypeInfo{std::make_shared<Signature>(*chain.applied)}, call_sig.arg.source_loc);
        }
        last = &call_sig;
        // resolve args
        const auto& c_sig = call_sig.signature();
        const auto& source_loc = call_sig.arg.source_loc;
        {
            // check there are more params to consume
            if (!sig->has_nonvoid_param() && c_sig.has_nonvoid_param()) {
                // unexpected argument
                throw unexpected_argument(TypeInfo{std::make_shared<Signature>(*sig)}, source_loc);
            }
            // resolve T (only from original signature)
            const auto& sig_type = sig->param_type;
            const auto& call_type = c_sig.param_type;
            // Instance parameters bind by position even when the implementation names them.
            const auto m = call_sig.from_signature
                    ? match_parameters(call_type, sig_type)
                    : match_type(call_type, sig_type, call_sig.arg.expression);
            if (!m)
                throw unexpected_argument_type(sig_type, call_type, source_loc);

            const auto mismatch = [&](const TypeInfo& exp, const TypeInfo& got) {
                throw unexpected_argument_type(exp, got, sig_type, call_type, source_loc);
            };
            if (call_sig.from_signature)
                unify_parameters(sig_type, call_type, res, mismatch);
            else
                unify_types(sig_type, call_type, res, mismatch, call_sig.arg.expression);
        }
    }
    // Use call_sig_stack and cast_type as a hint, if return type var is still unresolved.
    const auto& ret_type = chain.applied ? chain.applied->return_type : signature.return_type;
    if (ret_type.has_generic()) {
        // The expected return type can determine variables nested in a list or tuple.
        const auto apply_hint = [&](const TypeInfo& hint) {
            if (!hint.is_unknown())
                apply_return_hint(ret_type, hint, res);
        };
        if (last)
            apply_hint(last->return_type);
        if (!last || last == &call_sig_stack.front())
            apply_hint(cast_type.effective_type());
    }
    return res;
}


TypeInfo instance_method_type(const Instance& inst, const Signature& prototype, const SignaturePtr& implementation)
{
    if (!prototype.param_type.is_generic() || !implementation->param_type.has_keys())
        return TypeInfo{implementation};
    auto signature = std::make_shared<Signature>(*implementation);
    signature->param_type = prototype.param_type;
    for (Index i = 0; i != inst.types().size(); ++i) {
        const auto var = inst.class_().symtab().find_by_index(Symbol::TypeVar, i + 1);
        if (prototype.param_type.symptr() == var)
            signature->param_type.copy_from_no_key(inst.types()[i]);
    }
    return TypeInfo{std::move(signature)};
}


MatchScore match_signature(const Signature& signature,
                           const std::vector<CallSignature>& call_sig_stack,
                           const TypeInfo& cast_type)
{
    ApplicationChain chain(signature);
    MatchScore res;
    TypeArgs bindings;
    for (const CallSignature& call_sig : call_sig_stack | reverse) {
        const auto* sig = chain.advance(bindings);
        if (!sig)
            return MatchScore::mismatch();
        const auto& c_sig = call_sig.signature();
        {
            // check type of next param
            const auto& sig_type = sig->param_type;
            const auto& call_type = c_sig.param_type;
            const auto m = call_sig.from_signature ? match_parameters(call_type, sig_type)
                                                   : match_type(call_type, sig_type, call_sig.arg.expression);
            if (!m)
                return MatchScore::mismatch();
            if (&call_sig != &call_sig_stack.front() && sig_type.has_generic()) {
                // Retain equations needed to discover the next callable in the chain.
                if (!unify_types(sig_type, call_type, bindings, [](const TypeInfo&, const TypeInfo&) {},
                                 call_sig.arg.expression))
                    return MatchScore::mismatch();
            }
            res += m;
        }
        // check return type
        if (call_sig.return_type) {
            // An implicit value reference also produces a result, even without an AST call.
            const auto& result = sig->return_type;
            const auto& expected = call_sig.return_type;
            const auto m = !call_sig.from_signature && can_bind_keys(expected, result)
                    ? MatchScore::coerce() + match_parameters(result, expected)
                    : match_type(result, expected);
            // A cast can convert the result after the call. Prefer a match when available.
            if (m)
                res += m;
            else if (!call_sig.return_type.is_hint())
                return MatchScore::mismatch();
        }
    }
    if (cast_type) {
        const auto* sig = chain.applied ? chain.applied : &application_signature(signature);
        if (call_sig_stack.empty() && cast_type.is_callable()) {
            // Casting bare reference to a function type -> no Void scoring, just choose exact overload
            const TypeInfo function_type{std::make_shared<Signature>(*sig)};
            const auto m = match_type(function_type, cast_type);
            return m ? res + m : MatchScore::mismatch();
        }
        if (sig->param_type.is_void())
            res += MatchScore::exact();
        // increase score if casting target type matches return type,
        // but don't fail if it doesn't match
        if (const auto m = match_type(cast_type, sig->return_type))
            res += m;
    }
    return res;
}


}  // namespace xci::script
