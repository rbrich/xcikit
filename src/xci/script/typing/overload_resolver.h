// overload_resolver.h created on 2022-12-31 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_OVERLOAD_RESOLVER_H
#define XCI_SCRIPT_OVERLOAD_RESOLVER_H

#include "TypeChecker.h"
#include <xci/script/Class.h>
#include <xci/script/TypeInfo.h>
#include <xci/script/Source.h>
#include <xci/script/Function.h>
#include <functional>

namespace xci::script {

namespace ast { struct Call; }

struct CallArg {
    TypeInfo type_info;
    SourceLocation source_loc;
    const ast::Expression* expression = nullptr;  // present when the argument can be rechecked as an initializer
};


/// Given arguments and expected return type for a called function
struct CallSignature {
    CallArg arg;
    TypeInfo return_type;
    ast::Call* source_call = nullptr;
    bool from_signature = false;

    void set_arg(CallArg&& a) { arg = std::move(a); from_signature = false; }
    void set_return_type(TypeInfo ti) { return_type = std::move(ti); }
    void clear() { set_arg({}); return_type = {}; }
    bool empty() const noexcept { return !arg.type_info; }

    void load_from(const Signature& sig, const SourceLocation& source_loc) {
        from_signature = true;
        arg = {sig.param_type, source_loc};
        return_type = sig.return_type;
    }

    Signature signature() const noexcept {
        Signature sig;
        sig.param_type = arg.type_info;
        sig.return_type = return_type;
        return sig;
    }
};


/// Build the full applied signature for overload diagnostics.
/// \param calls Nonempty stack of calls, outermost first.
Signature called_signature(std::span<const CallSignature> calls);


struct Candidate {
    Module* module;
    Index scope_index;
    SymbolPointer symptr;
    TypeInfo type;      // Method: instance type
    TypeInfo gen_type;  // Method: class fn type
    TypeArgs type_args;
    MatchScore match;
    Index cls_fn_idx = no_index;  // Method: index of the function in its class
};


/// Find best match from candidates
std::pair<const Candidate*, bool> find_best_candidate(const std::vector<Candidate>& candidates);

/// Resolve type variables in `signature` according to `call_sig`
TypeArgs specialize_signature(const SignaturePtr& signature, const std::vector<CallSignature>& call_sig_stack, TypeArgs call_type_args = {});

/// Solve the call stack and propagate bindings to the caller.
/// Record the effective result type, parameter layout and execution flags on each source call.
/// \param signature Signature of the first callable.
/// \param calls Pending applications, outermost first.
/// \param caller Bindings in the caller's scope.
void resolve_call(const SignaturePtr& signature, std::vector<CallSignature>& calls, TypeArgs& caller);

/// Match call args with signature (which contains type vars T, U...)
/// Throw if unmatched, return resolved TypeArgs for T, U... if matched
TypeArgs resolve_instance_types(const Signature& signature, const std::vector<CallSignature>& call_sig_stack, const TypeInfo& cast_type);

/// Get the type of an instance method as seen by its callers.
/// Where the class declares the parameter just as a type variable, the callers use the type
/// from the instance. The implementation can give names to its fields, but only for its own body.
/// \param inst Instance that implements the method.
/// \param prototype Signature of the method in the class.
/// \param implementation Signature of the function that implements the method.
TypeInfo instance_method_type(const Instance& inst, const Signature& prototype, const SignaturePtr& implementation);

/// Match signature to call args.
/// \returns total MatchScore of all parameters and return value, or mismatch
/// Partial match is possible when the signature has less parameters than call args.
MatchScore match_signature(const Signature& signature, const std::vector<CallSignature>& call_sig_stack, const TypeInfo& cast_type);

}  // namespace xci::script

#endif  // include guard
