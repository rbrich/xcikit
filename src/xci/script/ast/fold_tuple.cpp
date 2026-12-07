// fold_tuple.cpp created on 2021-02-20 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "fold_tuple.h"
#include "FoldVisitor.h"

#include <algorithm>
#include <iterator>

namespace xci::script {

namespace {

class FoldTupleVisitor final: public ast::FoldVisitor {
protected:
    using FoldVisitor::rewrite;

    std::unique_ptr<ast::Expression> rewrite(ast::OpCall& v) override {
        assert(!v.callable);
        if (!v.op.is_comma())
            return {};

        // Collapse comma operator to tuple items.
        assert(!v.right_tmp);
        auto result = std::make_unique<ast::Tuple>();
        result->source_loc = v.source_loc;
        auto fold_item = [&result](std::unique_ptr<ast::Expression>& expr) {
            auto* tuple = dynamic_cast<ast::Tuple*>(expr.get());
            if (tuple == nullptr) {
                // Subexpression is a single item.
                result->items.push_back(std::move(expr));
            } else {
                // Flatten the tuple into the surrounding comma expression.
                std::ranges::move(tuple->items, std::back_inserter(result->items));
            }
        };
        fold_item(v.arg);
        fold_item(v.right_arg);
        return result;
    }

    void rewrite(ast::List& v) override {
        // The parser puts the comma expression in a single list element.
        // Its replacement tuple now owns the individual list elements.
        assert(v.items.size() == 1);
        const auto tuple = std::move(v.items.front());
        v.items = std::move(static_cast<ast::Tuple&>(*tuple).items);
    }
};

}  // namespace

void fold_tuple(ast::Block& block)
{
    FoldTupleVisitor visitor;
    block.apply(visitor);
}


} // namespace xci::script
