// fold_paren.cpp created on 2023-05-25 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2023–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "fold_paren.h"
#include "FoldVisitor.h"

namespace xci::script {

namespace {

class FoldParenVisitor final: public ast::FoldVisitor {
protected:
    using FoldVisitor::rewrite;

    std::unique_ptr<ast::Expression> rewrite(ast::Parenthesized& v) override {
        return std::move(v.expression);
    }
};

}  // namespace


void fold_paren(ast::Expression& expr)
{
    FoldParenVisitor visitor;
    expr.apply(visitor);
}


} // namespace xci::script
