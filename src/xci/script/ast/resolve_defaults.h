// resolve_defaults.h created on 2026-11-14 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_RESOLVE_DEFAULTS_H
#define XCI_SCRIPT_AST_RESOLVE_DEFAULTS_H

#include "AST.h"

namespace xci::script {


/// Check literal defaults against inferred field types and propagate defaults to call arguments.
/// Computed parameter defaults already reference helpers bound during declaration resolution.
/// Other nonconstant initializers were already rejected there with StructDefaultNotConstant.
/// Specialization (resolve_spec) copies signature which already contains the defaults.

void resolve_defaults(Scope& scope, const ast::Block& block);


} // namespace xci::script

#endif // include guard
