// resolve_spec.cpp created on 2022-08-13 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "resolve_spec.h"
#include <xci/script/typing/TypeChecker.h>
#include <xci/script/typing/overload_resolver.h>
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/Builtin.h>
#include <xci/script/Function.h>
#include <xci/script/Error.h>
#include <xci/script/dump.h>
#include <xci/compat/macros.h>
#include <xci/core/log.h>

#include <range/v3/view/enumerate.hpp>

#include <ranges>
#include <sstream>
#include <span>

namespace xci::script {

using std::stringstream;
using namespace xci::core;
using ranges::views::enumerate;


class ResolveSpecVisitor final: public ast::VisitorExclTypes {
public:
    using VisitorExclTypes::visit;

    explicit ResolveSpecVisitor(Scope& scope, std::vector<const Scope*>&& call_trace, const TypeInfo& expected_result)
        : m_scope(scope), m_expected_result(expected_result), m_call_trace(std::move(call_trace)) {}

    void visit(ast::Definition& dfn) override {
        if (dfn.expression) {
            auto& scope = dfn.symbol().get_scope(m_scope);
            const bool cloned = clone_if_parent_is_specialized(scope);

            dfn.expression->apply(*this);
            Function& fn = scope.function();
            if (m_value_type.is_callable()) {
                fn.signature() = m_value_type.ul_signature();
            } else {
                const auto& source_loc = dfn.expression ?
                                dfn.expression->source_loc : dfn.variable.identifier.source_loc;
                resolve_return_type(scope, m_value_type, source_loc);
            }
            // A nested function cloned with its parent still awaits body specialization on use.
            if (!cloned && !fn.has_any_generic() && !scope.has_unresolved_type_params())
                fn.set_compile();
        }

        m_value_type = {};
    }

    void visit(ast::Invocation& inv) override {
        inv.expression->apply(*this);
        inv.ti = m_value_type.effective_type();
    }

    void visit(ast::Return& ret) override {
        if (ret.default_key) {
            m_cast_type = function().declared_return_type();
        } else if (m_expected_result) {
            const auto& declared = function().declared_return_type();
            m_cast_type = declared.is_unknown() ? m_expected_result : declared;
        }
        ret.expression->apply(*this);
        resolve_return_type(m_scope, m_value_type, ret.expression->source_loc);
    }

    void visit(ast::Class& v) override {
        for (auto& dfn : v.defs)
            dfn.apply(*this);
    }

    void visit(ast::Instance& v) override {
        for (auto& dfn : v.defs)
            dfn.apply(*this);
    }

    void visit(ast::Literal& v) override {
        m_value_type = v.ti;
    }

    void visit(ast::Tuple& v) override {
        TypeChecker type_check(std::move(v.ti), std::move(m_cast_type));
        const auto& spec = type_check.eval_type();  // specified/cast type
        const TypeInfo::Subtypes* cast_items = spec.is_tuple()? &spec.subtypes() : nullptr;
        TypeInfo::Subtypes subtypes(v.items.size());
        for (auto&& [i, item] : v.items | enumerate) {
            m_cast_type = cast_items ? (*cast_items)[i] : TypeInfo{};
            resolve_generic_type(m_cast_type, m_scope);
            item->apply(*this);
            subtypes[i] = m_value_type.effective_type();
        }
        m_cast_type = {};
        TypeInfo inferred(std::move(subtypes));
        m_value_type = type_check.resolve(inferred, v.source_loc);
        if (m_value_type.is_struct_or_tuple() && m_value_type.has_unknown()) {
            // Take concrete child types independently, retaining declared types and field names.
            for (auto&& [i, child] : inferred.subtypes() | enumerate) {
                auto& item = m_value_type.subtypes()[i];
                if (item.has_unknown() && !child.has_unknown())
                    item.copy_from_no_key(child);
            }
            resolve_generic_type(m_value_type, m_scope);
        }
        v.ti = m_value_type;
    }

    void visit(ast::List& v) override {
        TypeChecker type_check(std::move(v.ti), std::move(m_cast_type));
        const auto& cast_type = type_check.eval_type().underlying();
        TypeInfo elem_type;
        for (auto& item : v.items) {
            m_cast_type = cast_type.is_list() ? cast_type.elem_type() : TypeInfo{};
            item->apply(*this);
            if (item.get() == v.items.front().get()) {
                // first item
                elem_type = std::move(m_value_type);
            } else {
                // other items
                if (!is_compatible(elem_type, m_value_type))
                    throw list_elem_type_mismatch(elem_type, m_value_type, item->source_loc);
            }
        }
        m_cast_type = {};
        m_value_type = type_check.resolve(ti_list(std::move(elem_type)), v.source_loc);
        resolve_generic_type(m_value_type, m_scope);
        assert(m_value_type.is_list());
        v.ti = m_value_type;
    }

    void visit(ast::StructInit& v) override {
        // first pass - resolve incomplete struct type
        //              and check it matches specified type (if any)
        TypeChecker type_check(std::move(v.ti), std::move(m_cast_type));
        const auto& specified = type_check.eval_type().underlying();
        if (!specified.is_unknown() && !specified.is_struct())
            throw struct_type_mismatch(specified, v.source_loc);
        // build TypeInfo for the struct initializer
        TypeInfo::Subtypes ti_items(v.items.size());
        for (auto&& [i, item] : v.items | enumerate) {
            // resolve item type
            if (specified) {
                const TypeInfo* specified_item = specified.struct_item_by_key(item.first.name);
                if (specified_item)
                    m_type_info = *specified_item;
            }
            item.second->apply(*this);
            m_type_info = {};
            auto item_type = m_value_type.effective_type();
            if (!specified.is_unknown())
                type_check.check_struct_item(item.first.name, item_type, item.second->source_loc);
            item_type.set_key(item.first.name);
            ti_items[i] = std::move(item_type);
        }
        v.ti = TypeInfo(TypeInfo::struct_of, std::move(ti_items));
        if (!specified.is_unknown()) {
            v.ti = std::move(type_check.eval_type());
        }
        m_value_type = v.ti;
    }

    void visit(ast::Reference& v) override {
        assert(v.identifier.symbol);
        const auto& symtab = *v.identifier.symbol.symtab();
        const auto& sym = *v.identifier.symbol;

        switch (sym.type()) {
            case Symbol::Instruction:
                m_call_sig.clear();
                break;
            case Symbol::TypeIndex: {
                resolve_generic_type(v.ti, m_scope);
                if (v.ti.has_unknown()) {
                    // unresolved -> unknown type id
                    m_value_type = {};
                    return;
                }
                m_value_type = ti_type_index();
                m_value_type.set_literal(false);
                return;  // do not overwrite m_value_type below
            }
            case Symbol::Class:
            case Symbol::Instance:
                break;
            case Symbol::Method: {
                const bool is_callback = m_call_sig.empty() && !v.definition && v.ti.is_callable() &&
                                         v.ti.ul_signature().has_nonvoid_param();
                if (is_callback) {
                    TypeInfo expected = m_cast_type.is_callable() ? std::exchange(m_cast_type, {}) : v.ti;
                    resolve_generic_type(expected, m_scope);
                    m_call_sig.emplace_back().load_from(expected.ul_signature(), v.source_loc);
                }
                if (v.definition) {
                    const Function& fn = v.definition->symbol().get_function(m_scope);
                    assert(m_call_sig.empty());
                    m_call_sig.emplace_back().load_from(fn.signature(), v.source_loc);
                }

                // find instance using resolved T
                std::vector<Candidate> candidates;
                Index cls_fn_idx = no_index;
                TypeArgs inst_type_args;
                std::vector<TypeInfo> resolved_types;
                for (auto psym : v.sym_list) {
                    auto* inst_mod = psym.symtab()->module();
                    if (inst_mod == nullptr)
                        inst_mod = &module();

                    if (psym->type() == Symbol::Method) {
                        // find prototype of the function, resolve actual type of T
                        auto& cls = inst_mod->get_class(psym->index());
                        cls_fn_idx = cls.get_index_of_function(psym->ref()->index());
                        const auto& cls_fn = psym->ref().get_generic_scope().function();
                        inst_type_args = resolve_instance_types(cls_fn.signature(), m_call_sig, m_cast_type);
                        resolved_types.clear();
                        for (Index i = 1; i <= cls.symtab().count(Symbol::TypeVar); ++i) {
                            auto var_psym = cls.symtab().find_by_index(Symbol::TypeVar, i);
                            resolved_types.push_back(resolve_type_arg(var_psym, inst_type_args));
                            resolve_generic_type(resolved_types.back(), m_scope);
                        }
                        continue;
                    }

                    assert(psym->type() == Symbol::Instance);
                    auto& inst = inst_mod->get_instance(psym->index());
                    auto inst_fn = inst.get_function(cls_fn_idx);
                    auto m = match_inst_types(inst.types(), to_span(resolved_types));
                    candidates.push_back({inst_fn.module, inst_fn.scope_index, psym, {}, {}, inst_type_args, m});
                }

                auto [found, conflict] = find_best_candidate(candidates);

                if (found && !conflict) {
                    auto spec_idx = specialize_instance(found->symptr, cls_fn_idx, v.identifier.source_loc);
                    if (spec_idx != no_index) {
                        auto& inst = module().get_instance(spec_idx);
                        auto inst_fn_info = inst.get_function(cls_fn_idx);
                        v.module = inst_fn_info.module;
                        v.index = inst_fn_info.scope_index;
                    } else {
                        v.module = found->module;
                        v.index = found->scope_index;
                    }
                    auto& fn = v.module->get_scope(v.index).function();
                    v.ti = TypeInfo{fn.signature_ptr()};
                    if (is_callback || v.definition)
                        m_call_sig.clear();
                    break;
                }

                // ERROR couldn't find single matching instance for `args`
                stringstream o_candidates;
                o_candidates << dump_skip_intermediate_void_params;
                for (const auto& c : candidates) {
                    auto& fn = c.module->get_scope(c.scope_index).function();
                    o_candidates << "   " << c.match << "  "
                                 << fn.signature() << std::endl;
                }
                stringstream o_ftype;
                o_ftype << v.identifier.name.view();
                if (!m_call_sig.empty())
                    o_ftype << ' ' << called_signature(m_call_sig);
                if (conflict)
                    throw function_conflict(o_ftype.str(), o_candidates.str(), v.source_loc);
                throw function_not_found(o_ftype.str(), o_candidates.str(), v.source_loc);
            }
            case Symbol::Function:
            case Symbol::StructItem: {
                // specified type in definition
                bool clear_call_sig = false;
                if (sym.type() == Symbol::Function && v.definition && v.ti) {
                    assert(m_call_sig.empty());
                    if (v.ti.is_callable()) {
                        m_call_sig.emplace_back().load_from(v.ti.ul_signature(), v.source_loc);
                    } else {
                        // A naked type, consider it a function return type
                        auto& call = m_call_sig.emplace_back();
                        call.arg = {ti_void(), v.source_loc};
                        call.set_return_type(v.ti);
                    }
                    clear_call_sig = true;
                }

                // cast type
                if (sym.type() == Symbol::Function && m_call_sig.empty() && m_cast_type) {
                    if (m_cast_type.is_callable()) {
                        m_call_sig.emplace_back().load_from(m_cast_type.ul_signature(), v.source_loc);
                    } else {
                        // A naked type, consider it a function return type
                        auto& call_sig = m_call_sig.emplace_back();
                        call_sig.arg.type_info = ti_void();
                        call_sig.set_return_type(m_cast_type);
                    }
                    clear_call_sig = true;
                }

                // Specialize
                if (sym.type() == Symbol::Function) {
                    auto& scope = v.module->get_scope(v.index);
                    auto& fn = scope.function();
                    if (!fn.is_specialized()) {
                        auto specialized = specialize_function(v.identifier.symbol, v.identifier.source_loc, v.type_args_ti, v.inferred_type_args);
                        if (specialized) {
                            v.module = &module();
                            v.index = specialized.scope_index;
                            v.ti = std::move(specialized.type_info);
                        } else if (v.ti.has_generic() && !fn.has_any_generic()) {
                            v.ti = TypeInfo(fn.signature_ptr());
                        }
                    }
                    if (clear_call_sig) {
                        m_call_sig.clear();
                    }
                } else {
                    assert(sym.type() == Symbol::StructItem);
                    resolve_generic_type(v.ti, m_scope);
                }
                break;
            }
            case Symbol::Value:
            case Symbol::Module:
                break;
            case Symbol::Parameter: {
                const auto* ref_scope = m_scope.find_parent_scope(&symtab);
                if (ref_scope) {
                    const auto& sig_type = ref_scope->function().parameter(sym.index());
                    if (sig_type.is_callable() && sig_type.has_generic()) {
                        auto call_type_args = specialize_signature(sig_type.ul_signature_ptr(), m_call_sig);
                        m_scope.type_args().add_from(call_type_args);
                        if (ref_scope->function().is_specialized()) {
                            // A closure can determine the types of its enclosing function's parameters.
                            resolve_generic_type(ref_scope->function().signature().param_type, call_type_args);
                        }
                    }
                    v.ti = sig_type;
                }
                break;
            }
            case Symbol::TypeName:
            case Symbol::TypeAlias:
            case Symbol::TypeVar:
                break;
            case Symbol::Nonlocal:
            case Symbol::Unresolved:
                XCI_UNREACHABLE;
        }
        m_value_type = v.ti;
        m_value_type.set_literal(false);
        if (m_value_type.has_generic())
            resolve_generic_type(m_value_type, m_scope);
    }

    void visit(ast::Call& v) override {
        if (v.definition) {
            Function& fn = v.definition->symbol().get_function(m_scope);
            if (fn.signature().param_type.is_void())
                m_type_info = fn.signature().return_type;
            else
                m_type_info = TypeInfo{fn.signature_ptr()};
            resolve_generic_type(m_type_info, m_scope);
        }

        TypeChecker type_check(std::move(m_type_info), std::move(m_cast_type));

        // resolve call argument
        CallArg call_arg;
        auto orig_call_sig = std::move(m_call_sig);
        if (v.arg) {
            m_call_sig.clear();
            v.arg->apply(*this);
            assert(v.arg->source_loc);
            call_arg = {m_value_type.effective_type(), v.arg->source_loc};
        } else {
            call_arg.type_info = ti_void();
        }
        // move args to m_call_args (note that m_call_args might be used
        // when evaluating each argument, so we cannot push to them above)
        m_call_sig = std::move(orig_call_sig);
        m_call_sig.emplace_back().set_arg(std::move(call_arg));
        m_call_sig.back().set_return_type(std::move(type_check.eval_type()));

        // using resolved args, resolve the callable itself
        // (it may use args types for overload resolution)
        v.callable->apply(*this);

        if (m_value_type.is_callable()) {
            // result is new signature with args removed (applied)
            auto return_type = resolve_call(m_value_type.ul_signature_ptr(), m_call_sig, m_scope.type_args(),
                    v.wrapped_execs, [&](const TypeInfo& param) {
                        // Update type_info of the coerced literal argument
                        auto calls = std::exchange(m_call_sig, {});
                        m_cast_type = param;
                        v.arg->apply(*this);
                        m_cast_type = {};
                        m_call_sig = std::move(calls);
                    });
            if (v.definition == nullptr) {
                // all args consumed, or a zero-arg function being called
                // -> effective type is the return type
                v.ti = std::move(return_type);
            } else {
                // Not really calling, just defining, e.g. `f = compose u v`
                // Keep the return type as is, making it `() -> <lambda type>`
                auto sig = std::make_shared<Signature>();
                sig->set_parameter(ti_void());
                sig->set_return_type(std::move(return_type));
                v.ti = TypeInfo{sig};
            }
        } else {
            if (m_value_type.has_generic())
                resolve_generic_type(m_value_type, m_scope);
            v.ti = m_value_type;
        }

        // Second pass of args, now with resolved types
        // (if a generic function was passed in args, it can be specialized now)
        const auto call_ti = m_call_sig.empty() ? ti_void() : std::move(m_call_sig.back().arg.type_info);
        if (v.arg && !call_ti.is_void()) {
            auto* tuple = dynamic_cast<ast::Tuple*>(v.arg.get());
            if (tuple && !tuple->items.empty() && call_ti.is_struct_or_tuple()) {
                unsigned i = 0;
                const auto& call_subtypes = call_ti.subtypes();
                for (auto& arg : tuple->items) {
                    const auto& call_item = call_subtypes[i++];
                    m_call_sig.clear();
                    m_cast_type = call_item;
                    arg->apply(*this);
                    m_cast_type = {};
                }
            } else {
                m_call_sig.clear();
                m_cast_type = call_ti;
                v.arg->apply(*this);
                m_cast_type = {};
            }
        }

        m_call_sig.clear();
        m_value_type = v.ti;
        if (m_value_type.has_generic())
            resolve_generic_type(m_value_type, m_scope);
    }

    void visit(ast::OpCall& v) override {
        visit(*static_cast<ast::Call*>(&v));
    }

    void visit(ast::Condition& v) override {
        const TypeInfo cast_type = std::move(m_cast_type);
        TypeInfo result;
        std::vector<ast::Expression*> unresolved_branches;
        bool all_literal = true;
        auto visit_branch = [&](ast::Expression& branch) {
            m_cast_type = cast_type;
            branch.apply(*this);
            m_value_type.set_key({});
            if (!is_compatible(result, m_value_type))
                throw branch_type_mismatch(result, m_value_type);
            all_literal = all_literal && m_value_type.is_literal();
            if (m_value_type.has_unknown())
                unresolved_branches.push_back(&branch);
            if (result.has_unknown())
                result = m_value_type;
        };

        for (auto& [condition, branch] : v.if_then_expr) {
            m_cast_type = {};
            condition->apply(*this);
            visit_branch(*branch);
        }
        visit_branch(*v.else_expr);

        // A later branch can supply types for earlier branches.
        if (!result.has_unknown()) {
            for (auto* branch : unresolved_branches) {
                m_cast_type = result;
                branch->apply(*this);
                m_value_type.set_key({});
                if (!is_compatible(result, m_value_type))
                    throw branch_type_mismatch(result, m_value_type);
            }
        }
        m_cast_type = {};
        m_value_type = std::move(result);
        m_value_type.set_literal(all_literal);
    }

    void visit(ast::WithContext& v) override {
        // resolve type of context (StructInit leads to incomplete struct type)
        v.context->apply(*this);
        // lookup the enter function with the resolved context type
        assert(m_call_sig.empty());
        m_call_sig.emplace_back().set_arg({m_value_type, v.context->source_loc});
        m_call_sig.back().set_return_type(ti_unknown());
        v.enter_function.apply(*this);
        m_call_sig.clear();
        assert(m_value_type.is_callable());
        auto enter_sig = m_value_type.ul_signature();
        // re-resolve type of context (match actual struct type as found by resolving `with` function)
        m_cast_type = enter_sig.param_type;
        v.context->apply(*this);
        m_cast_type = {};
        assert(m_value_type == enter_sig.param_type);
        // lookup the leave function, it's arg type is same as enter functions return type
        v.leave_type = enter_sig.return_type.effective_type();
        m_call_sig.emplace_back().set_arg({v.leave_type, v.context->source_loc});
        m_call_sig.back().set_return_type(ti_void());
        v.leave_function.apply(*this);
        m_call_sig.clear();
        // resolve type of expression - it's also the type of the whole "with" expression
        v.expression->apply(*this);
        m_value_type.set_literal(false);
    }

    void visit(ast::Function& v) override {
        if (v.symbol->type() == Symbol::Function) {
            v.scope_index = v.symbol.get_scope_index(m_scope);
        }
        auto& scope = module().get_scope(v.scope_index);
        const bool parent_is_specialized =
                v.definition ? is_parent_specialized(scope)  // already cloned in Definition
                             : clone_if_parent_is_specialized(scope);
        Function& fn = scope.function();

        m_value_type = TypeInfo{fn.signature_ptr()};

        // An eagerly evaluated block produces its return value in the enclosing expression.
        const auto expected_result = !v.definition && !fn.has_nonvoid_parameter() && m_call_sig.empty()
                ? m_cast_type : TypeInfo{};
        if (parent_is_specialized) {
            if (!v.definition) {
                fn.set_specialized();
                const auto sig = signature_in_scope(fn.signature(), scope);
                specialize_body(scope, fn.ast(), v.source_loc, specialize_signature(sig, m_call_sig), expected_result);
                if (fn.has_any_generic())
                    throw unexpected_generic_function(fmt::format("{}: {}", fn.name(), fn.signature()),
                                                      v.source_loc, m_call_trace);
                m_value_type = TypeInfo{fn.signature_ptr()};
            }
        } else if (fn.has_generic_param() || scope.has_unresolved_type_params()) {
            if (!v.definition) {
                // immediately called or returned generic function
                // -> try to instantiate the specialization
                const auto clone_fn_idx = clone_function(scope);
                auto& clone_fn = module().get_function(clone_fn_idx);
                clone_fn.set_specialized();
                scope.set_function_index(clone_fn_idx);
                const auto sig = signature_in_scope(clone_fn.signature(), scope);
                specialize_body(scope, clone_fn.ast(), v.source_loc, specialize_signature(sig, m_call_sig), expected_result);
                if (clone_fn.has_any_generic())
                    throw unexpected_generic_function(
                            fmt::format("{}: {}", clone_fn.name(), clone_fn.signature()),
                            v.source_loc, m_call_trace);
                m_value_type = TypeInfo{clone_fn.signature_ptr()};
            }/* else {
                resolve_spec(scope, v.body, m_call_trace);
                m_value_type = TypeInfo{fn.signature_ptr()};
            }*/
        } else {
            // compile body and resolve return type
            if (v.definition) {
                // in case the function is recursive, propagate the type upwards
                auto symptr = v.definition->symbol();
                auto& fn_dfn = symptr.get_function(m_scope);
                fn_dfn.set_signature(m_value_type.signature_ptr());
            }
            v.type.foreach_default_helper([&](ast::Function& helper) {
                resolve_spec(module().get_scope(helper.scope_index), helper.body, m_call_trace);
            });
            resolve_spec(scope, v.body, m_call_trace, expected_result);
            m_value_type = TypeInfo{fn.signature_ptr()};
        }

        if (m_value_type.has_generic())
            resolve_generic_type(m_value_type, m_scope);
        m_value_type.set_literal(false);
        v.ti = m_value_type;
    }

    // The cast expression is translated to a call to `cast` method from the Cast class.
    // The inner expression type and the cast type are used to look up the instance of Cast.
    // (Or same for `init` method from Init class.)
    void visit(ast::Cast& v) override {
        // resolve the inner expression -> m_value_type
        // (the Expression might use the specified type from `m_cast_type`)
        resolve_generic_type(v.ti, m_scope);
        m_cast_type = v.ti;
        m_call_sig.clear();
        v.expression->apply(*this);
        m_cast_type = {};
        m_value_type = m_value_type.effective_type();
        // Cast to the same type or same underlying type (from/to a named type) -> noop
        if (!v.is_init && is_same_underlying(m_value_type, v.ti)) {
            v.cast_function.reset();
            m_value_type = v.ti;
            return;
        }
        // lookup the cast function with the resolved arg/return types
        m_call_sig.emplace_back().set_arg({m_value_type, v.expression->source_loc});
        m_call_sig.back().set_return_type(v.ti);
        v.cast_function->apply(*this);
        // set the effective type of the Cast expression and clean the call types
        m_value_type = std::move(m_call_sig.back().return_type);
        m_value_type.set_literal(false);
        m_call_sig.clear();
    }

private:
    Module& module() const { return m_scope.module(); }
    Function& function() const { return m_scope.function(); }

    // A generic function retains its body and signature across module boundaries.
    // The signature identifies each helper in the original scope tree. Its relative
    // subscope index also identifies the helper in the specialized parent's tree.
    void specialize_default_helpers(Scope& scope, TypeInfo& param) {
        if (!param.is_struct())
            return;
        for (auto& field : param.subtypes()) {
            specialize_default_helpers(scope, field);
            const auto initializer = field.default_initializer();
            if (!initializer)
                continue;
            const auto& original = initializer.module()->get_scope(initializer.scope_index());
            if (original.parent() != scope.function().symtab().scope())
                continue;  // default inherited from another signature
            const auto idx = original.parent()->get_index_of_subscope(initializer.scope_index());
            const auto helper_index = scope.get_subscope_index(idx);
            auto& helper_scope = module().get_scope(helper_index);
            clone_if_parent_is_specialized(helper_scope);
            auto& helper = helper_scope.function();
            helper.set_specialized();
            TypeInfo result;
            result.copy_from_no_key(field);
            helper.set_declared_return_type(result);
            helper.signature().set_return_type(std::move(result));
            field.set_default_initializer(module(), helper_index);
            auto& body = helper.ast();
            specialize_body(helper_scope, body, body.source_loc, {});
            if (helper.has_any_generic())
                throw unexpected_generic_function(fmt::format("{}: {}", helper.name(), helper.signature()),
                                                  body.source_loc, m_call_trace);
        }
    }

    static SignaturePtr signature_in_scope(const Signature& signature, const Scope& lexical_scope)
    {
        auto sig = std::make_shared<Signature>(signature);
        resolve_type_vars(*sig, lexical_scope);
        return sig;
    }

    // Specialize a generic function's body.
    // Modifies function in `scope` - it should be already copied.
    // Throw when the signature doesn't match the deduced return type.
    void specialize_body(Scope& scope, ast::Expression& body, const SourceLocation& loc,
                         const TypeArgs& bindings, const TypeInfo& expected_result = {})
    {
        log::debug("Specialize '{}' with type args: {}", scope.function().name(), bindings);
        scope.type_args().add_from(bindings);
        resolve_type_vars(scope.function().signature(), scope);
        specialize_default_helpers(scope, scope.function().signature().param_type);

        auto& result = scope.function().signature().return_type;
        const auto expected = result;
        resolve_spec(scope, body, m_call_trace, expected_result);
        if (result.has_generic())
            resolve_generic_type(result, scope);
        if (!is_compatible(expected, result))
            throw unexpected_return_type(expected, result, loc);
    }

    struct Specialized {
        TypeInfo type_info;
        Index scope_index = no_index;
        operator bool() const noexcept { return scope_index != no_index; }
    };

    Index clone_function(const Scope& scope) const
    {
        auto& fn = scope.function();
        auto clone_fn_idx = module().add_function(Function(module(), fn.symtab())).index;
        auto& clone_fn = module().get_function(clone_fn_idx);
        auto clone_sig = std::make_shared<Signature>(fn.signature());  // copy, not ref
        clone_fn.set_signature(clone_sig);
        clone_fn.set_declared_return_type(fn.declared_return_type());
        if (fn.is_generic()) {
            clone_fn.set_ast(fn.ast());
        }
        return clone_fn_idx;
    }

    Index clone_scope(const Scope& scope, Index fn_idx) const
    {
        auto fscope_idx = module().add_scope(Scope{module(), fn_idx, scope.parent()});
        auto& fscope = module().get_scope(fscope_idx);
        fscope.copy_subscopes(scope);
        return fscope_idx;
    }

    bool is_parent_specialized(const Scope& scope)
    {
        return scope.parent()->has_function() &&
               scope.parent()->function().is_specialized();
    }

    // If this is a nested function in a function we're currently specializing,
    // make sure we work on specialized nested function, not original (generic) one.
    bool clone_if_parent_is_specialized(Scope& scope)
    {
        const bool parent_is_specialized = is_parent_specialized(scope);
        if (parent_is_specialized) {
            assert(!scope.function().is_specialized());
            auto clone_fn_idx = clone_function(scope);
            auto& clone_fn = module().get_function(clone_fn_idx);
            clone_fn.ensure_ast_copy();
            scope.set_module(module());
            scope.set_function_index(clone_fn_idx);
        }
        return parent_is_specialized;
    }

    /// Find a specialization with the same lexical parent and solved bindings.
    /// \param gen_fn  Original generic function symbol
    /// \param parent  Lexical parent of the requested specialization
    /// \param signature  Generic signature resolved in the lexical parent
    /// \param bindings  Solved bindings at the call site
    /// \returns Specialized scope index or no_index
    Index find_spec_function(SymbolPointer gen_fn, const Scope* parent, const Signature& signature,
                             const TypeArgs& bindings) const
    {
        const auto candidates = module().get_spec_functions(gen_fn);
        if (candidates.empty())
            return no_index;
        auto requested = signature;
        resolve_type_vars(requested, bindings);
        auto params = gen_fn.get_generic_scope().function().symtab().filter(Symbol::TypeVar);
        for (auto index : candidates) {
            const auto& scope = module().get_scope(index);
            if (scope.parent() != parent)
                continue;

            // Resolve the same declaration variables on both sides. A finished scope
            // can also contain fresh callback aliases and deductions from its body.
            auto existing = signature;
            resolve_type_vars(existing, scope.type_args());
            if (existing != requested)
                continue;
            // An explicit type parameter can be used only in the function body.
            if (std::ranges::all_of(params, [&](SymbolPointer var) {
                    return var->is_implicit() ||
                           resolve_type_arg(var, bindings) == resolve_type_arg(var, scope.type_args());
                }))
                return index;
        }
        return no_index;
    }

    /// Given a generic function, create a copy and specialize it to call args.
    /// * create a copy of original generic function in this module
    /// * copy function's AST
    /// * keep original symbol table (with relative references, like parameter #1 at depth -2)
    /// Symbols in copied AST still point to original generic function.
    /// \param symptr   Pointer to symbol pointing to original function
    /// \param type_args  Explicit type args, e.g. when calling `f<Int>` or `Int.f`, then type_args={ti_int()}
    /// \returns TypeInfo and Index of the specialized function in this module
    Specialized specialize_function(SymbolPointer symptr, const SourceLocation& loc,
                                    const std::vector<TypeInfo>& type_args,
                                    const std::map<SymbolPointer, TypeInfo>& inferred_args = {})
    {
        auto& scope = symptr.get_scope(m_scope);
        auto& fn = scope.function();

        const auto& generic_scope = symptr.get_generic_scope();
        const auto& generic_fn = generic_scope.function();

        // A callback reference is first visited while collecting arguments. Its
        // parameter types become available once the enclosing call is solved.
        if (generic_fn.signature().has_nonvoid_param() && m_call_sig.empty())
            return {};

        const bool specialize_in_place = &scope != &generic_scope && !fn.is_specialized();
        if (!specialize_in_place) {
            if (generic_fn.is_specialized())
                return {};  // already specialized
            if (!generic_fn.is_generic() || !(generic_fn.has_any_generic() || generic_scope.has_unresolved_type_params()))
                return {};  // not generic, nothing to specialize
            if (!function().is_specialized() && type_args.empty()
                && (!scope.parent()->has_function() || !scope.parent()->function().is_specialized()))
            {
                // when not specializing the parent function...
                if (std::ranges::all_of(m_call_sig,
                        [](const CallSignature& sig) {
                            const CallArg& arg = sig.arg;
                            if (arg.type_info.is_struct_or_tuple() && !arg.type_info.is_void()) {
                                auto subtypes = arg.type_info.subtypes();
                                return std::ranges::all_of(subtypes,
                                                   [](const TypeInfo& ti) {
                                                       return ti.has_generic();
                                                   });
                            }
                            return arg.type_info.has_generic();
                        }))
                    return {};  // do not specialize with generic args
            }
        }

        TypeArgs use_bindings;
        if (!type_args.empty()) {
            // load explicit type args
            unsigned i = 0;
            for (auto var : fn.symtab().filter(Symbol::TypeVar)) {
                if (var->is_implicit())
                    continue;
                auto arg = type_args[i];
                resolve_generic_type(arg, m_scope);
                use_bindings.add(var, arg);
                if (++i >= type_args.size())
                    break;
            }
        }

        for (const auto& [var, instance] : inferred_args) {
            TypeInfo resolved = instance;
            resolve_generic_type(resolved, m_scope);
            use_bindings.add(var, resolved);
        }

        auto sig = signature_in_scope(generic_fn.signature(), *scope.parent());
        const auto bindings = specialize_signature(sig, m_call_sig, std::move(use_bindings));

        if (specialize_in_place) {
            // This scope is already a clone made for parent specialized function.
            // Reuse it and specialize the function inside.
            if (scope.function_index() == generic_scope.function_index()) {
                auto clone_fn_idx = clone_function(scope);
                auto& clone_fn = module().get_function(clone_fn_idx);
                clone_fn.ensure_ast_copy();
                scope.set_module(module());
                scope.set_function_index(clone_fn_idx);
            }
            auto& fspec = scope.function();
            fspec.set_specialized();
            specialize_body(scope, fspec.ast(), loc, bindings);
            const auto scope_idx = symptr.get_scope_index(m_scope);
            module().add_spec_function(symptr, scope_idx);
            return {TypeInfo{fspec.signature_ptr()}, scope_idx};
        }

        // Check already created specializations if one of them matches
        if (auto index = find_spec_function(symptr, scope.parent(), *sig, bindings); index != no_index)
            return {TypeInfo{module().get_scope(index).function().signature_ptr()}, index};

        // recursive call - cannot specialize parent function from nested
        if (m_scope.find_parent_scope(&fn.symtab()))
            return {};

        auto fspec_idx = clone_function(generic_scope);
        auto& fspec = module().get_function(fspec_idx);
        fspec.set_specialized();
        fspec.ensure_ast_copy();
        auto fscope_idx = clone_scope(scope, fspec_idx);
        auto& fscope = module().get_scope(fscope_idx);

        assert(symptr->depth() == 0);
        // add to specialized functions in this module
        module().add_spec_function(symptr, fscope_idx);

        specialize_body(fscope, fspec.ast(), loc, bindings);
        return {TypeInfo{fspec.signature_ptr()}, fscope_idx};
    }

    /// Specialize a generic instance and all functions it contains
    /// * create a specialized copy of the instance in module()
    /// * create specialized copies of all instance functions in module()
    /// * refer to original symbols (no new symbols are created)
    /// \param symptr       SymbolPointer to the generic instance
    /// \param cls_fn_idx   Index in class of the called method, to help resolving instance types
    /// \param loc          SourceLocation of an expression that is being compiled
    /// \returns Index of the specialized instance in module()
    ///          or no_index if the original instance is not generic
    Index specialize_instance(SymbolPointer symptr,
                              Index cls_fn_idx,
                              const SourceLocation& loc)
    {
        auto* inst_mod = symptr.symtab()->module();
        auto& inst = inst_mod->get_instance(symptr->index());
        if (!inst.is_generic())
            return no_index;

        log::debug("Specialize instance '{}' to call_sig {} cast_type {}",
                   inst.symtab().name(), called_signature(m_call_sig), m_cast_type);

        // Resolve instance types using the m_call_args
        // and the called method (instance function with known Index)
        const auto& called_inst_fn = inst.get_function(cls_fn_idx).symptr.get_function(m_scope);
        auto resolved_types = resolve_instance_types(called_inst_fn.signature(), m_call_sig, m_cast_type);
        auto inst_types = inst.types();
        for (auto& ti : inst_types)
            resolve_generic_type(ti, resolved_types);
        resolve_generic_type(m_call_sig.back().arg.type_info, resolved_types);
        resolve_generic_type(m_call_sig.back().return_type, resolved_types);

        // Check already created specializations if one of them matches
        for (auto spec_idx : module().get_spec_instances(symptr)) {
            auto& spec_inst = module().get_instance(spec_idx);
            if (std::ranges::equal(spec_inst.types(), inst_types,
                    [](const TypeInfo& spec_ti, const TypeInfo& inst_ti) {
                        // A concrete request must not reuse a partially generic instance.
                        return spec_ti.has_unknown() ? spec_ti == inst_ti : is_compatible(spec_ti, inst_ti);
                    }))
                return spec_idx;
        }

        Instance spec(inst.class_(), inst.symtab());
        spec.set_types(inst_types);

        for (Index i = 0; i != inst.num_functions(); ++i) {
            auto fn_info = inst.get_function(i);
            auto specialized = specialize_function(fn_info.symptr, loc, {});
            if (specialized) {
                spec.set_function(i, &module(), specialized.scope_index, fn_info.symptr);
            } else {
                spec.set_function(i, inst_mod, fn_info.scope_index, fn_info.symptr);
            }
        }

        // add to specialized instance in this module
        auto spec_idx = module().add_instance(std::move(spec)).index;
        module().add_spec_instance(symptr, spec_idx);
        return spec_idx;
    }

    Scope& m_scope;
    const TypeInfo& m_expected_result;
    std::vector<const Scope*> m_call_trace;

    TypeInfo m_type_info;   // resolved ast::Type
    TypeInfo m_value_type;  // inferred type of the value
    TypeInfo m_cast_type;   // target type of Cast

    // signature for resolving overloaded functions and templates
    std::vector<CallSignature> m_call_sig;   // actual argument types + expected return type
};


void resolve_spec(Scope& scope, ast::Expression& body, const std::vector<const Scope*>& call_trace,
                  const TypeInfo& expected_result)
{
    log::trace("resolve_spec '{}' {} type_args {}",
        scope.name(), scope.function().signature(), scope.type_args());
    auto called_from = call_trace;
    called_from.push_back(&scope);
    ResolveSpecVisitor visitor {scope, std::move(called_from), expected_result};
    body.apply(visitor);
    auto& fn = scope.function();
    if (body.definition && body.type_info().is_callable()) {
        // Expression definitions have no Return statement to update the signature.
        resolve_return_type(scope, body.type_info().ul_signature().return_type, body.source_loc);
    }
    if (fn.has_any_generic()) {
        // the resolved function is generic - not allowed in main scope
        if (scope.parent() == nullptr)
            throw unexpected_generic_function(fmt::format("{}: {}", fn.name(), fn.signature()), body.source_loc, call_trace);
        return;
    }
    // not generic -> compile
    fn.set_compile();
}


} // namespace xci::script
