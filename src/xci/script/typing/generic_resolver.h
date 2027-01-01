// generic_resolver.h created on 2022-12-31 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_GENERIC_RESOLVER_H
#define XCI_SCRIPT_GENERIC_RESOLVER_H

#include "TypeChecker.h"
#include <xci/script/TypeInfo.h>
#include <xci/script/Function.h>
#include <xci/script/Source.h>
#include <functional>
#include <map>
#include <vector>

namespace xci::script {

using UnexpectedTypeCallback = std::function<void(const TypeInfo& exp, const TypeInfo& got)>;

/// Resolve `var` in `type_args` to `resolved`
/// \returns true if bound to a type or another representative variable
bool resolve_type_arg(SymbolPointer var, TypeInfo& resolved, const TypeArgs& type_args);

inline TypeInfo resolve_type_arg(SymbolPointer var, const TypeArgs& type_args) {
    TypeInfo res;
    resolve_type_arg(var, res, type_args);
    return res;
}

/// Deeply resolve Unknown vars in `sig` using mappings from `type_args`
void resolve_generic_type(TypeInfo& sig, const TypeArgs& type_args);
/// Deeply resolve Unknown vars in `sig` using type_args mappings recorded in `scope` and its parents
void resolve_generic_type(TypeInfo& sig, const Scope& scope);

/// Check whether a type refers to a type variable.
/// \param type Type to search, including nested types and signatures
/// \param var Type variable to find
bool contains_var(const TypeInfo& type, SymbolPointer var);

/// Count all types in a type expression, including nested ones, e.g. 4 for `[(Int, T)]`.
/// Named types are not expanded.
/// \param type Type to measure.
size_t count_type_nodes(const TypeInfo& type);

/// Collect type variables from a type, including nested types and signatures.
/// \param type Type to search
/// \param[inout] vars Adds each occurrence, possibly with duplicates
void collect_type_vars(const TypeInfo& type, std::vector<SymbolPointer>& vars);

void resolve_type_vars(Signature& signature, const TypeArgs& type_args);
void resolve_type_vars(Signature& signature, const Scope& scope);

/// Check return type matches and set it to concrete type if it's generic.
/// Throws `UnexpectedReturnType` if the deduced type conflicts with functions signature.
/// \param scope        Scope with function to check its return type
/// \param expr_type    Deduced return type to check against
/// \param loc          Source location where error should be reported
void resolve_return_type(Scope& scope, const TypeInfo& expr_type, const SourceLocation& loc);

/// Unify two type expressions in the call's equality groups.
/// \param param Expected type, e.g. the declared parameter type
/// \param arg Actual type, e.g. the inferred type of the argument
/// \param[inout] bindings Adds resolved variables
/// \param mismatch_cb Reports incompatible types
/// \param expr Source expression when inferring from an initializer, otherwise nullptr
/// \param on_default Records omitted fields for fallback inference after the call chain is solved
/// \returns false on failure, reports the incompatible subterms via `mismatch_cb`
bool unify_types(const TypeInfo& param, const TypeInfo& arg, TypeArgs& bindings,
                 const UnexpectedTypeCallback& mismatch_cb, const ast::Expression* expr = nullptr,
                 const std::function<void(const TypeInfo&)>& on_default = {});

/// Match function parameters by position, preserving names inside nested structs.
/// \param param Declared parameter type
/// \param arg Parameter type of the other signature
/// \param[inout] bindings Inferred type variables
/// \param mismatch_cb Reports incompatible types
bool unify_parameters(const TypeInfo& param, const TypeInfo& arg, TypeArgs& bindings,
                      const UnexpectedTypeCallback& mismatch_cb);

/// Map explicit type parameters of a function to the supplied type arguments.
/// The arguments belong to the caller. In a recursive call, they can contain the same variables
/// as the parameters, e.g. T -> [T], so the map can't be used as solved bindings (`TypeArgs`).
/// \param fn The called function
/// \param type_args Supplied arguments. The remaining parameters are left out when there are fewer of them.
/// \returns Empty map when there are more arguments than parameters
std::map<SymbolPointer, TypeInfo> explicit_type_args(const Function& fn, const std::vector<TypeInfo>& type_args);

/// Replace all variables at once. The replacements aren't resolved further.
/// \param[inout] type Type to modify
/// \param replacements Variables that aren't contained here are left as they are
void substitute_type_vars(TypeInfo& type, const std::map<SymbolPointer, TypeInfo>& replacements);

/// Instantiate the quantified variables of a function reference in its caller.
/// \param type Type of the function or instance
/// \param caller Owner of the new variables
/// \param declaration Symbol table of the function or instance
/// \param[inout] instances Type of each variable at this use. Can already contain explicit type arguments.
TypeInfo instantiate_function_type(TypeInfo type, SymbolTable& caller, const SymbolTable& declaration,
                                   std::map<SymbolPointer, TypeInfo>& instances);

}  // namespace xci::script

#endif  // include guard
