// resolve_nonlocals.h created on 2020-01-05 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_AST_RESOLVE_NONLOCALS_H
#define XCI_SCRIPT_AST_RESOLVE_NONLOCALS_H

#include "AST.h"

namespace xci::script {


/// Find nonlocals of each function, i.e. the parameters of enclosing functions which it needs:
/// - parameters referenced directly in the function body
/// - nonlocals of other local functions that are referenced in the function body,
///   because the values have to be passed to them
///
/// The nonlocals work like hidden parameters. The functions can be recursive.
/// The nonlocals are written to `Scope` and `Signature`, the AST isn't modified.
/// \param main     Main scope of the module
/// \param body     Body of the main function
void resolve_nonlocals(Scope& main, ast::Expression& body);


} // namespace xci::script

#endif // include guard
