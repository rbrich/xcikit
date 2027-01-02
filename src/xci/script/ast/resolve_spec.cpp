// resolve_spec.cpp created on 2022-08-13 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2022-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "resolve_spec.h"
#include "CallResolver.h"
#include <xci/script/typing/TypeChecker.h>
#include <xci/script/typing/overload_resolver.h>
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/Builtin.h>
#include <xci/script/Function.h>
#include <xci/script/Error.h>
#include <xci/script/dump.h>
#include <xci/core/log.h>

#include <utility>
#include <ranges>
#include <sstream>
#include <span>

namespace xci::script {

using namespace xci::core;


class ResolveSpecVisitor final: public CallResolver {
public:
    using CallResolver::visit;

    explicit ResolveSpecVisitor(Scope& scope, std::vector<const Scope*>&& call_trace, const TypeInfo& expected_result)
        : CallResolver(scope, expected_result), m_call_trace(std::move(call_trace)) {}

    void visit(ast::Definition& dfn) override {
        if (dfn.expression) {
            auto& scope = dfn.symbol().get_scope(m_scope);
            const bool cloned = clone_if_parent_is_specialized(scope);

            dfn.expression->apply(*this);
            resolve_definition(scope, dfn.expression->source_loc);
            Function& fn = scope.function();
            // A nested function cloned with its parent still awaits body specialization on use.
            if (!cloned && !fn.has_any_generic() && !scope.has_unresolved_type_params())
                fn.set_compile();
        }

        m_value_type = {};
    }

    void visit(ast::Invocation& inv) override {
        inv.expression->apply(*this);
        inv.ti = m_value_type.effective_type();
        // The value is dropped, so no later use can supply the types.
        if (inv.ti.has_generic())
            throw unexpected_generic_function(fmt::format("{}", inv.ti), inv.expression->source_loc, m_call_trace);
    }

    void visit(ast::Class& v) override {
        for (auto& dfn : v.defs)
            dfn.apply(*this);
    }

    void visit(ast::Instance& v) override {
        for (auto& dfn : v.defs)
            dfn.apply(*this);
    }

    void visit(ast::Reference& v) override {
        assert(v.identifier.symbol);
        const auto& symtab = *v.identifier.symbol.symtab();
        const auto& sym = *v.identifier.symbol;
        v.evaluate = false;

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
                return;  // do not overwrite m_value_type below
            }
            case Symbol::Class:
            case Symbol::Instance:
                break;
            case Symbol::Method: {
                const bool is_callback = m_call_sig.empty() && !v.definition && v.ti.is_callable() &&
                                         v.ti.ul_signature().has_nonvoid_param();
                if (is_callback) {
                    TypeInfo expected = m_expected_type.is_callable() ? std::exchange(m_expected_type, {}) : v.ti;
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
                TypeInfo cls_fn_ti;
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
                        cls_fn_ti = TypeInfo{cls_fn.signature_ptr()};
                        inst_type_args = resolve_instance_types(cls_fn.signature(), m_call_sig, m_expected_type);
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
                    if (m.is_generic()) {
                        // Each type variable must resolve to the same type in all its occurrences
                        TypeArgs type_args;
                        unify_types(TypeInfo{std::span(inst.types())}, TypeInfo{to_span(resolved_types)}, type_args,
                                    [&m] (const TypeInfo&, const TypeInfo&) { m = MatchScore(-1); });
                    }
                    candidates.push_back({inst_fn.module, inst_fn.scope_index, psym, {}, cls_fn_ti, inst_type_args, m, cls_fn_idx});
                }

                auto [found, conflict] = find_best_candidate(candidates);

                if (found && !conflict) {
                    auto spec_idx = specialize_instance(found->symptr, found->cls_fn_idx, v.identifier.source_loc);
                    const auto& inst = spec_idx != no_index
                            ? module().get_instance(spec_idx)
                            : found->symptr.symtab()->module()->get_instance(found->symptr->index());
                    const auto& inst_fn_info = inst.get_function(found->cls_fn_idx);
                    v.module = inst_fn_info.module;
                    v.index = inst_fn_info.scope_index;
                    const auto& fn = v.module->get_scope(v.index).function();
                    v.ti = instance_method_type(inst, found->gen_type.signature(), fn.signature_ptr());
                    if (is_callback || v.definition)
                        m_call_sig.clear();
                    break;
                }

                // The enclosing call will supply the result type when it rechecks the argument.
                if (conflict && m_probing_argument && !m_call_sig.empty() &&
                        m_call_sig.front().source_call && m_call_sig.front().return_type.is_unknown()) {
                    m_value_type = {};
                    return;
                }

                // ERROR couldn't find single matching instance for `args`
                std::stringstream o_candidates;
                o_candidates << dump_candidate_signature;
                for (const auto& c : candidates) {
                    auto& fn = c.module->get_scope(c.scope_index).function();
                    o_candidates << "   " << c.match << "  "
                                 << fn.signature() << std::endl;
                }
                std::stringstream o_ftype;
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
                if (sym.type() == Symbol::Function && m_call_sig.empty() && m_expected_type) {
                    if (m_expected_type.is_callable()) {
                        m_call_sig.emplace_back().load_from(m_expected_type.ul_signature(), v.source_loc);
                    } else {
                        // A naked type, consider it a function return type
                        auto& call_sig = m_call_sig.emplace_back();
                        call_sig.arg.type_info = ti_void();
                        call_sig.set_return_type(m_expected_type);
                    }
                    clear_call_sig = true;
                }

                // A returned function gets its types from the specialization of the enclosing function
                if (sym.type() == Symbol::Function && m_call_sig.empty() && v.ti.is_callable() && v.ti.has_generic()) {
                    TypeInfo resolved = v.ti;
                    resolve_generic_type(resolved, m_scope);
                    if (!resolved.has_generic()) {
                        m_call_sig.emplace_back().load_from(resolved.ul_signature(), v.source_loc);
                        clear_call_sig = true;
                    }
                }

                // Specialize
                if (sym.type() == Symbol::Function) {
                    auto& scope = v.module->get_scope(v.index);
                    auto& fn = scope.function();
                    // A definition visited before its use can leave here a specialization with a generic result.
                    if (!fn.is_specialized() || fn.has_any_generic()) {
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
                // __value and __module consume their argument during emission.
                if (sym.index() == no_index)
                    m_call_sig.clear();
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
                    v.ti = sig_type.field_value_type();
                }
                break;
            }
            case Symbol::TypeName:
            case Symbol::TypeAlias:
            case Symbol::TypeVar:
                break;
            case Symbol::Unresolved:
                std::unreachable();
        }
        m_value_type = v.ti;
        if (m_value_type.has_generic())
            resolve_generic_type(m_value_type, m_scope);
        if (sym.type() == Symbol::Function || sym.type() == Symbol::Method) {
            if (v.module && v.index != no_index) {
                const auto& fn = v.module->get_scope(v.index).function();
                v.evaluate = v.definition || fn.parameter().is_implicit_void();
            }
        }
    }

    void visit(ast::Call& v) override {
        bool declares_parameter = false;
        if (v.definition) {
            const Function& fn = defined_function(v);
            declares_parameter = !fn.signature().has_implicit_void_param();
            if (!m_expected_type) {
                m_expected_type = declares_parameter ? TypeInfo{fn.signature_ptr()} : fn.signature().return_type;
                resolve_generic_type(m_expected_type, m_scope);
            }
        }

        check_call(v, true, declares_parameter);
        m_value_type = v.ti;
        if (m_value_type.has_generic())
            resolve_generic_type(m_value_type, m_scope);
    }

    void visit(ast::Condition& v) override {
        auto applications = std::exchange(m_call_sig, {});
        TypeInfo expected_type = condition_destination(v);
        if (!expected_type)
            expected_type = forwarding_destination(v);
        TypeInfo result;
        std::vector<ast::Expression*> unresolved_branches;
        auto visit_branch = [&](ast::Expression& branch) {
            m_expected_type = expected_type;
            check_branch(branch, applications);
            m_value_type.set_key({});
            if (!is_compatible(result, m_value_type))
                throw branch_type_mismatch(result, m_value_type, branch.source_loc);
            if (m_value_type.has_unknown())
                unresolved_branches.push_back(&branch);
            if (result.has_unknown())
                result = m_value_type;
        };

        for (auto& [condition, branch] : v.if_then_expr) {
            m_expected_type = {};
            condition->apply(*this);
            visit_branch(*branch);
        }
        visit_branch(*v.else_expr);

        // A later branch can supply types for earlier branches.
        if (!result.has_unknown()) {
            for (auto* branch : unresolved_branches) {
                m_expected_type = result;
                check_branch(*branch, applications);
                m_value_type.set_key({});
                if (!is_compatible(result, m_value_type))
                    throw branch_type_mismatch(result, m_value_type, branch->source_loc);
            }
        }
        m_expected_type = {};
        m_value_type = std::move(result);
        v.evaluate = is_forwarding_definition(v);
        m_call_sig = std::move(applications);
    }

    void visit(ast::WithContext& v) override {
        auto applications = std::exchange(m_call_sig, {});
        auto expected_result = std::exchange(m_expected_type, {});
        // resolve type of context (StructInit leads to incomplete struct type)
        v.context->apply(*this);
        // lookup the enter function with the resolved context type
        assert(m_call_sig.empty());
        m_call_sig.emplace_back().set_arg({m_value_type.effective_type(), v.context->source_loc, v.context.get()});
        m_call_sig.back().set_return_type(ti_unknown());
        v.enter_function.apply(*this);
        v.enter_function.evaluate = true;
        m_call_sig.clear();
        assert(m_value_type.is_callable());
        const auto enter_sig = m_value_type.ul_signature();
        check_argument(*v.context, enter_sig.param_type);
        // lookup the leave function, it's arg type is same as enter functions return type
        v.leave_type = enter_sig.return_type.effective_type();
        resolve_generic_type(v.leave_type, m_scope);
        m_call_sig.emplace_back().set_arg({v.leave_type, v.context->source_loc});
        m_call_sig.back().set_return_type(ti_void());
        v.leave_function.apply(*this);
        v.leave_function.evaluate = false;  // pushed as a closure, executed when leaving the context
        m_call_sig.clear();
        // resolve type of expression - it's also the type of the whole "with" expression
        m_expected_type = expected_result ? std::move(expected_result) : forwarding_destination(v);
        v.expression->apply(*this);
        m_expected_type = {};  // a Reference or Function doesn't consume it
        v.evaluate = is_forwarding_definition(v);
        m_call_sig = std::move(applications);
    }

    void visit(ast::Function& v) override {
        if (v.symbol->type() == Symbol::Function) {
            v.scope_index = v.symbol.get_scope_index(m_scope);
        }
        auto& scope = module().get_scope(v.scope_index);
        v.evaluate = !v.definition && scope.function().parameter().is_implicit_void();
        // A rechecked argument can be an already-specialized block that
        // returns a callback. Reuse its scope just as for a callback literal.
        const bool already_specialized = !v.definition && scope.function().is_specialized();
        const bool probing_callback = scope.function().parameter().is_explicit_void()
                                   && m_probing_argument && m_call_sig.empty() && !m_expected_type;
        if (already_specialized || probing_callback) {
            m_value_type = TypeInfo{scope.function().signature_ptr()};
            resolve_generic_type(m_value_type, m_scope);
            v.ti = m_value_type;
            return;
        }
        const bool parent_is_specialized = v.definition ? is_parent_specialized(scope)
                                                       : clone_if_parent_is_specialized(scope);
        Function& fn = scope.function();
        m_value_type = TypeInfo{fn.signature_ptr()};
        if (!v.definition && !parent_is_specialized && m_call_sig.empty() && is_result_generic_with(fn)) {
            v.ti = m_value_type;
            return;
        }
        const auto expected_result = function_expected_result(v, fn);
        if (parent_is_specialized) {
            if (!v.definition) {
                fn.set_specialized();
                const auto sig = signature_in_scope(fn.signature(), scope);
                specialize_body(scope, fn.ast(), v.source_loc, specialize_signature(sig, m_call_sig), expected_result);
                // The enclosing function can be specialized only partially, as in `h = mk()`.
                if (fn.has_any_generic() && !is_result_generic_with(fn))
                    throw unexpected_generic_function(fmt::format("{}: {}", fn.name(), fn.signature()),
                                                      v.source_loc, m_call_trace);
                m_value_type = TypeInfo{fn.signature_ptr()};
            }
        } else if (fn.has_generic_param() || scope.has_unresolved_type_params() ||
                   (!v.definition && !m_call_sig.empty() && fn.signature().return_type.has_generic())) {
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
        v.ti = m_value_type;
    }


private:
    Module& module() const { return m_scope.module(); }

    /// Specialize the body of a computed default. It waits for a call that omits the argument,
    /// so a default like `cmp = lt` doesn't restrict calls that supply their own `cmp`.
    void use_default(TypeInfo& field) override {
        const auto initializer = field.default_initializer();
        if (!initializer) {
            if (!field.default_value())
                use_default_suffix(field, 0);
            return;
        }
        auto* scope = &initializer.module()->get_scope(initializer.scope_index());
        // Helpers of non-generic functions are resolved together with the function.
        if (scope->function().is_specialized() || !is_parent_specialized(*scope))
            return;
        if (initializer.module() != &module()) {
            // The function was specialized in another module, which is already compiled.
            const auto fn_idx = clone_function(*scope);
            module().get_function(fn_idx).ensure_ast_copy();
            const auto scope_idx = clone_scope(*scope, fn_idx, scope->parent());
            field.set_default_initializer(module(), scope_idx);
            scope = &module().get_scope(scope_idx);
        }
        specialize_default_helper(*scope);
    }

    void specialize_default_helper(Scope& scope) {
        auto& helper = scope.function();
        helper.set_specialized();
        auto& body = helper.ast();
        specialize_body(scope, body, body.source_loc, {});
        if (helper.has_any_generic())
            throw unexpected_generic_function(fmt::format("{}: {}", helper.name(), helper.signature()),
                                              body.source_loc, m_call_trace);
    }

    /// Check whether a generic function has to wait for types from a use of the enclosing function.
    /// For example, `mk = fun () { fun n { n } }` is specialized by `mk() 5`.
    /// The main function has no such use.
    /// \param fn Anonymous function inside the current function.
    bool is_result_generic_with(const Function& fn) const {
        if (!m_scope.parent() || !function().signature().return_type.has_generic())
            return false;
        auto result = function().signature().return_type;
        auto param = fn.signature().param_type;
        resolve_generic_type(result, m_scope);
        resolve_generic_type(param, m_scope);
        std::vector<SymbolPointer> vars;
        collect_type_vars(param, vars);
        return std::ranges::any_of(vars, [&](SymbolPointer var) { return contains_var(result, var); });
    }

    /// Get the function defined by an expression. When its body is being specialized,
    /// it is the specialized function, not the generic one referred to by the symbol.
    /// \param expr Expression on the right of a definition.
    const Function& defined_function(const ast::Expression& expr) const {
        return function().is_expression() ? function()
             : expr.definition->symbol().get_function(m_scope);
    }

    /// Get the signature of a definition that adopts a callable, such as `g = if c then f else f2`.
    /// When the definition is specialized, it supplies types for the generic functions
    /// in the expression.
    /// \param expr Expression on the right of a definition.
    TypeInfo forwarding_destination(const ast::Expression& expr) const {
        if (!expr.definition)
            return {};
        // A definition cloned with its parent still awaits specialization on use. Supplying
        // the types now would resolve blocks in the original expression.
        if (!function().is_expression() && function().is_specialized())
            return {};
        const auto& fn = defined_function(expr);
        if (fn.parameter().is_implicit_void())
            return {};
        TypeInfo result{fn.signature_ptr()};
        resolve_generic_type(result, m_scope);
        return result;
    }

    // A generic function retains its body and signature across module boundaries.
    // The signature identifies each helper in the original scope tree. Its relative
    // subscope index also identifies the helper in the specialized parent's tree.
    // The bodies are specialized later, by the calls that omit the argument.
    void prepare_default_helpers(Scope& scope, TypeInfo& param) {
        if (!param.is_struct())
            return;
        for (auto& field : param.subtypes()) {
            prepare_default_helpers(scope, field);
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
            auto result = field.field_value_type();
            helper.set_declared_return_type(result);
            helper.signature().set_return_type(std::move(result));
            field.set_default_initializer(module(), helper_index);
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
        prepare_default_helpers(scope, scope.function().signature().param_type);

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
        clone_sig->nonlocals.clear();  // to be resolved again for the clone
        clone_fn.set_signature(clone_sig);
        clone_fn.set_declared_return_type(fn.declared_return_type());
        clone_fn.set_expression(fn.is_expression());
        if (fn.is_generic()) {
            clone_fn.set_ast(fn.ast());
        }
        return clone_fn_idx;
    }

    Index clone_scope(const Scope& scope, Index fn_idx, Scope* parent) const
    {
        auto fscope_idx = module().add_scope(Scope{module(), fn_idx, parent});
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

    /// Check that recursive specialization of a generic function will terminate.
    /// A recursive call can use different types, e.g. to process items of a nested tuple.
    /// There is only a finite number of types up to a certain size, so the recursion is endless
    /// only if the types grow repeatedly, as in `f = fun x { f [x] }`.
    /// The total growth is limited too, because each call can make the types several times larger,
    /// as in `f = fun x { f (x,x,x,x) }`.
    /// \param gen_fn     Original generic function symbol
    /// \param signature  Generic signature resolved in the lexical parent
    /// \param bindings   Solved bindings at the call site
    /// \param loc        Source location of the call
    void check_recursive_types(SymbolPointer gen_fn, const Signature& signature,
                               const TypeArgs& bindings, const SourceLocation& loc) const
    {
        constexpr unsigned max_growths = 10;
        constexpr size_t max_added_nodes = 4000;
        const auto& symtab = gen_fn.get_generic_scope().function().symtab();
        const auto types_size = [&](const TypeArgs& type_args) {
            auto param = signature.param_type;
            resolve_generic_type(param, type_args);
            size_t size = count_type_nodes(param);
            // An explicit type parameter can be used only in the function body.
            for (const auto& [var, type] : type_args) {
                if (var.symtab() == &symtab && !var->is_implicit())
                    size += count_type_nodes(resolve_type_arg(var, type_args));
            }
            return size;
        };
        size_t first_size = 0;
        size_t max_size = 0;
        unsigned growths = 0;
        const auto add_call = [&](const TypeArgs& type_args) {
            const auto size = types_size(type_args);
            if (first_size == 0)
                first_size = size;
            if (max_size != 0 && size > max_size)
                ++growths;
            max_size = std::max(max_size, size);
        };
        for (const auto* scope : m_call_trace) {
            if (scope->has_function() && &scope->function().symtab() == &symtab && scope->function().is_specialized())
                add_call(scope->type_args());
        }
        if (max_size == 0)
            return;  // not recursive
        add_call(bindings);
        if (growths > max_growths || max_size - first_size > max_added_nodes)
            // The expanded types can be huge, report just the generic signature
            throw unexpected_generic_function(fmt::format("{}: {} (recursive call with growing types)",
                                              gen_fn->name(), signature), loc, {});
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

        // The function itself can be non-generic, but nested in a generic function
        const bool is_generic = generic_fn.has_any_generic() || generic_scope.has_unresolved_type_params();

        // A callback reference is first visited while collecting arguments. Its
        // parameter types become available once the enclosing call is solved.
        if (is_generic && generic_fn.signature().has_nonvoid_param() && m_call_sig.empty())
            return {};

        const bool specialize_in_place = &scope != &generic_scope && !fn.is_specialized();
        if (!specialize_in_place) {
            if (generic_fn.is_specialized())
                return {};  // already specialized
            if (!generic_fn.is_generic() || !is_generic) {
                // If the function is nested in a specialized function, it was already
                // specialized together with it, by a previous reference.
                if (&scope != &generic_scope)
                    return {TypeInfo{fn.signature_ptr()}, symptr.get_scope_index(m_scope)};
                return {};  // nothing to specialize
            }
            if (!function().is_specialized() && type_args.empty()
                && (!scope.parent()->has_function() || !scope.parent()->function().is_specialized()))
            {
                // when not specializing the parent function...
                if (std::ranges::all_of(m_call_sig,
                        [](const CallSignature& sig) {
                            const CallArg& arg = sig.arg;
                            if (arg.type_info.is_struct() && !arg.type_info.is_void()) {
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
            const auto scope_idx = symptr.get_scope_index(m_scope);
            // Register the specialization first, so a recursive call in the body can find it.
            module().add_spec_function(symptr, scope_idx);
            specialize_body(scope, fspec.ast(), loc, bindings);
            return {TypeInfo{fspec.signature_ptr()}, scope_idx};
        }

        // Check already created specializations if one of them matches
        if (auto index = find_spec_function(symptr, scope.parent(), *sig, bindings); index != no_index)
            return {TypeInfo{module().get_scope(index).function().signature_ptr()}, index};

        check_recursive_types(symptr, *sig, bindings, loc);

        // A recursive call can use different types, but they must be already known.
        if (m_scope.find_parent_scope(&fn.symtab())) {
            auto requested = *sig;
            resolve_type_vars(requested, bindings);
            if (requested.param_type.has_unknown())
                return {};
        }

        auto fspec_idx = clone_function(generic_scope);
        auto& fspec = module().get_function(fspec_idx);
        fspec.set_specialized();
        fspec.ensure_ast_copy();
        // The scope may be already specialized in place, so its subscopes can't be cloned again
        auto fscope_idx = clone_scope(generic_scope, fspec_idx, scope.parent());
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

        log::trace("Specialize instance '{}' to call_sig {} expected_type {}",
                   inst.symtab().name(), called_signature(m_call_sig), m_expected_type);

        // Resolve instance types using the m_call_args
        // and the called method (instance function with known Index)
        const auto& called_inst_fn = inst.get_function(cls_fn_idx).symptr.get_function(m_scope);
        const auto resolved_types = resolve_instance_types(called_inst_fn.signature(), m_call_sig, m_expected_type);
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

    std::vector<const Scope*> m_call_trace;
};


/// An alias like `g = f` copies the parameters of a generic function, including references
/// to its default helpers. Replace them with the helpers of the specialized function.
/// \param param Parameter type of the alias.
/// \param source Parameter type of the specialized function.
static void adopt_default_helpers(TypeInfo& param, const TypeInfo& source)
{
    if (!param.is_struct() || !source.is_struct() || param.subtypes().size() != source.subtypes().size())
        return;
    for (size_t i = 0; i < param.subtypes().size(); ++i) {
        auto& field = param.subtypes()[i];
        const auto& source_field = source.subtypes()[i];
        adopt_default_helpers(field, source_field);
        const auto helper = source_field.default_initializer();
        if (field.default_initializer() && helper)
            field.set_default_initializer(*helper.module(), helper.scope_index());
    }
}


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
        // A block in a branch is evaluated before the definition adopts its result.
        const auto& type = fn.parameter().is_implicit_void() ? body.type_info() : body.type_info().effective_type();
        if (type.is_callable()) {
            adopt_default_helpers(fn.signature().param_type, type.ul_signature().param_type);
            resolve_return_type(scope, type.ul_signature().return_type, body.source_loc);
        }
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
