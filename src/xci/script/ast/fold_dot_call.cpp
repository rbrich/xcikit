// fold_dot_call.cpp created on 2020-01-15 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "fold_dot_call.h"
#include "FoldVisitor.h"

namespace xci::script {

namespace {

class FoldDotCallVisitor final: public ast::FoldVisitor {
protected:
    using FoldVisitor::rewrite;

    std::unique_ptr<ast::Expression> rewrite(ast::OpCall& v) override {
        assert(!v.right_tmp);

        if (v.op.is_call()) {
            // First arg is the callable, second arg is a Call (with arg)
            // Collapse inner Call into outer OpCall and move callable to it.
            assert(!v.callable);
            assert(v.arg && v.right_arg);
            auto* call = dynamic_cast<ast::Call*>(v.right_arg.get());
            assert(call != nullptr);
            assert(!call->callable);
            call->callable = std::move(v.arg);
            return std::move(v.right_arg);
        }

        if (v.op.is_dot_call()) {
            assert(!v.callable);
            assert(v.arg && v.right_arg);

            // Collapse Cast (dot type init, i.e. `1 .Int`)
            auto* cast = dynamic_cast<ast::Cast*>(v.right_arg.get());
            if (cast) {
                assert(cast->type);
                assert(!cast->expression);
                cast->expression = std::move(v.arg);
                return std::move(v.right_arg);
            }

            // Collapse inner Call into outer OpCall (with op=DotCall)
            auto* call = dynamic_cast<ast::Call*>(v.right_arg.get());
            if (!call) {
                // wrap in Call
                auto wrapped = std::make_unique<ast::Call>();
                wrapped->source_loc = v.right_arg->source_loc;
                wrapped->callable = std::move(v.right_arg);
                call = wrapped.get();
                v.right_arg = std::move(wrapped);
            }
            assert(call->callable);
            if (call->arg) {
                auto args = std::make_unique<ast::Tuple>();
                args->items.reserve(2);
                args->source_loc = v.arg->source_loc;
                args->items.push_back(std::move(v.arg));
                args->items.push_back(std::move(call->arg));
                call->arg = std::move(args);
            } else {
                call->arg = std::move(v.arg);
            }
            return std::move(v.right_arg);
        }

        if (v.right_arg) {
            auto args = std::make_unique<ast::Tuple>();
            args->source_loc = v.arg->source_loc;
            args->items.reserve(2);
            args->items.push_back(std::move(v.arg));
            args->items.push_back(std::move(v.right_arg));
            v.arg = std::move(args);
        }
        return {};
    }
};

}  // namespace


void fold_dot_call(ast::Block& block)
{
    FoldDotCallVisitor visitor;
    block.apply(visitor);
}


} // namespace xci::script
