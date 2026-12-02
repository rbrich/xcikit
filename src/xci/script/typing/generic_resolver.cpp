// generic_resolver.cpp created on 2022-12-31 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "generic_resolver.h"

#include <range/v3/view/zip.hpp>

namespace xci::script {

using ranges::views::zip;


void set_type_arg(SymbolPointer var, const TypeInfo& deduced, TypeArgs& type_args,
                  const UnexpectedTypeCallback& exc_cb)
{
    // A reverse constraint can encounter an alias already established in the other direction.
    if (deduced.is_generic() && get_type_arg(deduced.symptr(), type_args) == ti_var(var))
        return;
    auto [it, inserted] = type_args.set(var, deduced);
    if (!inserted) {
        TypeInfo& existing = it->second;
        if (!match_type(existing, deduced))
            exc_cb(existing, deduced);
        if (existing.is_unspecified()) {
            existing.copy_from_no_key(deduced);
        } else if (existing.has_generic()) {
            specialize_arg(existing, deduced, type_args, exc_cb);
            resolve_generic_type(existing, type_args);
        }
    }
}


void get_type_arg(SymbolPointer var, TypeInfo& sig, const TypeArgs& type_args)
{
    for (;;) {
        auto ti = type_args.get(var);
        if (ti.is_generic()) {
            sig.copy_from_no_key(ti);
            var = ti.symptr();
            continue;
        }
        if (ti) {
            sig.copy_from_no_key(ti);
        }
        break;
    }
}


void copy_type_arg(SymbolPointer var, const TypeArgs& src, TypeArgs& dst)
{
    TypeInfo ti;
    get_type_arg(var, ti, src);
    if (ti)
        dst.set(var, std::move(ti));
}


void resolve_generic_type(TypeInfo& sig, const TypeArgs& type_args)
{
    switch (sig.type()) {
        case Type::Unknown: {
            if (const auto var = sig.symptr()) {
                get_type_arg(var, sig, type_args);
            }
            break;
        }
        case Type::List:
            resolve_generic_type(sig.elem_type(), type_args);
            break;
        case Type::Tuple:
        case Type::Struct:
            for (auto& sub : sig.subtypes())
                resolve_generic_type(sub, type_args);
            break;
        case Type::Function:
            sig.copy_from_no_key(TypeInfo(std::make_shared<Signature>(sig.signature())));  // copy signature
            resolve_generic_type(sig.signature().param_type, type_args);
            resolve_generic_type(sig.signature().return_type, type_args);
            break;
        default:
            // Int32 etc. (never generic)
            break;
    }
}


void resolve_generic_type(TypeInfo& sig, const Scope& scope)
{
    switch (sig.type()) {
        case Type::Unknown: {
            if (auto var = sig.symptr()) {
                const Scope* scope_p = &scope;
                for (;;) {
                    auto ti = scope_p->type_args().get(var);
                    if (ti.is_generic()) {
                        sig.copy_from_no_key(ti);
                        var = ti.symptr();
                        scope_p = &scope;
                        continue;
                    }
                    if (ti) {
                        sig.copy_from_no_key(ti);
                        break;
                    }
                    if (!scope_p->parent())
                        break;
                    scope_p = scope_p->parent();
                }
            }
            break;
        }
        case Type::List:
            resolve_generic_type(sig.elem_type(), scope);
            break;
        case Type::Tuple:
        case Type::Struct:
            for (auto& sub : sig.subtypes())
                resolve_generic_type(sub, scope);
            break;
        case Type::Function:
            sig.copy_from_no_key(TypeInfo(std::make_shared<Signature>(sig.signature())));  // copy signature
            resolve_generic_type(sig.signature().param_type, scope);
            resolve_generic_type(sig.signature().return_type, scope);
            break;
        default:
            // Int32 etc. (never generic)
            break;
    }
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


void resolve_return_type(Scope& scope, const TypeInfo& deduced, const SourceLocation& loc)
{
    auto& fn = scope.function();
    auto& sig = fn.signature();
    if (deduced.is_unspecified()) {
        if (sig.return_type.has_unknown() && !sig.has_any_generic())
            throw missing_explicit_type(loc);
        return;  // nothing to resolve
    }
    if (sig.return_type.has_unknown() && deduced.is_callable() && &sig == &deduced.ul_signature())
        throw missing_explicit_type(loc);  // the return type is recursive!

    auto expected = fn.declared_return_type();
    if (expected) {
        if (expected.has_generic()) {
            // The body may still contain result variables from independent calls.
            // Keep the relationships in the declaration until specialization resolves the body.
            if (!deduced.has_unknown()) {
                specialize_arg(expected, deduced, scope.type_args(),
                        [&loc](const TypeInfo& exp, const TypeInfo& got) {
                            throw unexpected_return_type(exp, got, loc);
                        });
            }
            resolve_generic_type(expected, scope);
        }
        if (!is_compatible(expected.effective_type(), deduced.effective_type()))
            throw unexpected_return_type(expected, deduced, loc);
    }
    if (sig.return_type.has_unknown()) {
        resolve_generic_type(sig.param_type, scope.type_args());
        sig.set_return_type(expected && deduced.has_unknown() ? expected : deduced);
    } else if (!is_compatible(sig.return_type.effective_type(), deduced.effective_type())) {
        throw unexpected_return_type(sig.return_type, deduced, loc);
    }
}


void specialize_arg(const TypeInfo& sig, const TypeInfo& deduced,
                    TypeArgs& type_args,
                    const UnexpectedTypeCallback& exc_cb)
{
    switch (sig.type()) {
        case Type::Unknown: {
            if (const auto var = sig.symptr()) {
                set_type_arg(var, deduced, type_args, exc_cb);
            }
            break;
        }
        case Type::List:
            if (deduced.type() != Type::List) {
                exc_cb(sig, deduced);
                break;
            }
            specialize_arg(sig.elem_type(), deduced.elem_type(), type_args, exc_cb);
            break;
        case Type::Tuple:
        case Type::Struct:
            if (deduced.type() != Type::Tuple && deduced.type() != Type::Struct) {
                exc_cb(sig, deduced);
                break;
            }
            if (sig.subtypes().size() != deduced.subtypes().size()) {
                exc_cb(sig, deduced);
                break;
            }
            for (auto&& [sig_sub, deduced_sub] : zip(sig.subtypes(), deduced.subtypes())) {
                specialize_arg(sig_sub, deduced_sub, type_args, exc_cb);
            }
            break;
        case Type::Function:
            if (deduced.type() != Type::Function) {
                exc_cb(sig, deduced);
                break;
            }
            specialize_arg(sig.signature().param_type, deduced.signature().param_type, type_args, exc_cb);
            specialize_arg(sig.signature().return_type, deduced.signature().return_type, type_args, exc_cb);
            break;
        default:
            // Int32 etc. (never generic)
            break;
    }
}


void store_resolved_param_type_vars(Scope& scope, const TypeArgs& type_args)
{
    auto& symtab = scope.function().symtab();
    for (const auto& s : symtab) {
        const SymbolPointer var = symtab.find(s);
        if (s.type() == Symbol::TypeVar) {
            TypeInfo ti;
            copy_type_arg(var, type_args, scope.type_args());
        }
    }
}


}  // namespace xci::script
