// resolve_spec.h created on 2022-08-13 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_RESOLVE_SPEC_H
#define XCI_SCRIPT_AST_RESOLVE_SPEC_H

#include "AST.h"
#include <vector>

namespace xci::script {


/// Resolve generic functions and methods to concrete instances (specialize)
/// \param scope Function scope for the body
/// \param body Expression to specialize
/// \param call_trace Enclosing calls for diagnostics
/// \param expected_result Contextual type for returns from an eagerly evaluated block.
void resolve_spec(Scope& scope, ast::Expression& body, const std::vector<const Scope*>& call_trace = {},
                  const TypeInfo& expected_result = {});


} // namespace xci::script

#endif // include guard
