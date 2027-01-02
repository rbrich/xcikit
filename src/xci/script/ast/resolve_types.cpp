// resolve_types.cpp created on 2019-06-13 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2027 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "resolve_types.h"
#include "CallResolver.h"
#include <xci/script/typing/TypeChecker.h>
#include <xci/script/typing/overload_resolver.h>
#include <xci/script/typing/generic_resolver.h>
#include <xci/script/Builtin.h>
#include <xci/script/Function.h>
#include <xci/script/Error.h>
#include <xci/script/dump.h>
#include <xci/core/log.h>

#include <range/v3/view/enumerate.hpp>

#include <utility>
#include <ranges>
#include <sstream>

namespace xci::script {

namespace log = xci::core::log;
using std::stringstream;
using ranges::views::enumerate;


class ResolveTypesVisitor final: public CallResolver {
public:
    using CallResolver::visit;

    ResolveTypesVisitor(Scope& scope, const TypeInfo& expected_result)
        : CallResolver(scope, expected_result) {}

    void visit(ast::Definition& dfn) override {
        // Expression might use the specified type from `dfn.symbol().get_function(m_scope).signature()`
        if (dfn.expression) {
            // The definition owns type variables of the functions it refers to, so that each use
            // of an alias such as `g = f` is free to bind them to different types.
            auto* orig_owner = std::exchange(m_type_var_owner, &dfn.symbol().get_function(m_scope).symtab());
            dfn.expression->apply(*this);
            m_type_var_owner = orig_owner;

            resolve_definition(dfn.symbol().get_scope(m_scope), dfn.expression->source_loc);
        }

        m_value_type = {};
    }

    void visit(ast::Invocation& inv) override {
        inv.expression->apply(*this);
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

        switch (sym.type()) {
            case Symbol::Instruction: {
                // A bare instruction name returnes its opcode as Byte
                if (m_call_sig.empty()) {
                    m_value_type = ti_byte();
                    break;
                }
                if (m_call_sig.size() > 1)
                    throw unexpected_argument(ti_unknown(), m_call_sig[m_call_sig.size() - 2].arg.source_loc);
                const auto& arg = m_call_sig.back().arg;
                // Instruction calls are low-level, untyped - set return type to Unknown.
                m_value_type = {};
                // check type of args (they must be Int, TypeIndex or Byte)
                auto check_type = [](const TypeInfo& ti) -> bool {
                    const Type t = ti.type();
                    return t == Type::Unknown || t == Type::Byte || t == Type::Int || t == Type::TypeIndex;
                };
                // check args - their number and type depends on Opcode
                auto opcode = (Opcode) sym.index();
                if (opcode <= Opcode::A0Last) {
                    if (!arg.type_info.is_void())
                        throw unexpected_argument_type(ti_void(), arg.type_info, v.source_loc);
                } else if (opcode <= Opcode::L1Last) {
                    if (!check_type(arg.type_info))
                        throw unexpected_argument_type(ti_int(), arg.type_info, arg.source_loc);
                } else {
                    assert(opcode <= Opcode::L2Last);
                    if (!arg.type_info.is_struct() || arg.type_info.has_keys() || arg.type_info.subtypes().size() != 2)
                        throw unexpected_argument_type(ti_tuple(ti_int(), ti_int()),
                                                     arg.type_info, v.source_loc);
                    for (const auto& [i, ti] : arg.type_info.subtypes() | enumerate)
                        if (!check_type(ti))
                            throw unexpected_argument_type(ti_int(), ti,
                                                         ti_tuple(ti_int(), ti_int()), arg.type_info,
                                                         arg.source_loc);
                }
                // cleanup - args are now fully processed
                m_call_sig.clear();
                break;
            }
            case Symbol::TypeIndex: {
                resolve_generic_type(v.ti, m_scope);
                m_value_type = ti_type_index();
                return;  // do not overwrite v.ti below
            }
            case Symbol::Class:
            case Symbol::Instance:
                assert(!"not implemented");
                return;
            case Symbol::Method: {
                const bool is_callback = m_call_sig.empty() && !v.definition && m_expected_type.is_callable();
                if (is_callback)
                    m_call_sig.emplace_back().load_from(m_expected_type.ul_signature(), v.source_loc);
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
                TypeInfo::Subtypes resolved_types;
                for (auto psym : v.sym_list) {
                    auto* inst_mod = psym.symtab()->module();
                    if (inst_mod == nullptr)
                        inst_mod = &module();

                    if (psym->type() == Symbol::Method) {
                        // find prototype of the function, resolve actual type of T
                        auto& cls = inst_mod->get_class(psym->index());
                        cls_fn_idx = cls.get_index_of_function(psym->ref()->index());
                        const auto& cls_fn = psym->ref().get_generic_scope().function();

                        // A bare method used as a callback has the class signature.
                        // Fresh variables let the enclosing call infer its instance.
                        if (m_call_sig.empty() && !m_expected_type && cls_fn.parameter().is_nonvoid() &&
                            std::ranges::count_if(v.sym_list, [](SymbolPointer p) {
                                return p->type() == Symbol::Method;
                            }) == 1)
                        {
                            m_value_type = instantiate_function_type(TypeInfo{cls_fn.signature_ptr()},
                                    type_var_owner(), cls.symtab(), v.inferred_type_args);
                            v.ti = m_value_type;
                            return;
                        }

                        inst_type_args = resolve_instance_types(cls_fn.signature(), m_call_sig,
                                is_callback ? m_call_sig.back().return_type : m_expected_type);
                        resolved_types.reset(cls.symtab().count(Symbol::TypeVar));
                        for (Index i = 0; i != resolved_types.size(); ++i) {
                            auto var_psym = cls.symtab().find_by_index(Symbol::TypeVar, i+1);
                            resolved_types[i] = resolve_type_arg(var_psym, inst_type_args);
                        }
                        cls_fn_ti = TypeInfo{cls_fn.signature_ptr()};
                        continue;
                    }

                    assert(psym->type() == Symbol::Instance);
                    auto& inst = inst_mod->get_instance(psym->index());
                    auto inst_fn_info = inst.get_function(cls_fn_idx);
                    const auto& fn = inst_fn_info.module->get_scope(inst_fn_info.scope_index).function();
                    auto m = match_inst_types(inst.types(), resolved_types);
                    if (m.is_generic()) {
                        // If it's a generic match, make sure the generic vars can be specialized.
                        // The instance can be the one being resolved, when its method calls itself.
                        // Temporary variables distinguish the candidate's T from the T in the call.
                        SymbolTable tmp_symtab;
                        std::map<SymbolPointer, TypeInfo> tmp_vars;
                        const auto inst_types = instantiate_function_type(TypeInfo{std::span(inst.types())},
                                tmp_symtab, inst.symtab(), tmp_vars);
                        TypeArgs type_args;
                        unify_types(inst_types, TypeInfo{resolved_types}, type_args,
                                    [&m] (const TypeInfo&, const TypeInfo&) { m = MatchScore(-1); });
                    }
                    candidates.push_back({inst_fn_info.module, inst_fn_info.scope_index, psym,
                                          instance_method_type(inst, cls_fn_ti.signature(), fn.signature_ptr()),
                                          cls_fn_ti, inst_type_args, m});
                }

                auto [found, conflict] = find_best_candidate(candidates);

                if (found && !conflict) {
                    v.module = found->module;
                    v.index = found->scope_index;
                    // Each use of a generic instance has its own type variables
                    auto* inst_mod = found->symptr.symtab()->module();
                    if (inst_mod == nullptr)
                        inst_mod = &module();
                    const auto& inst = inst_mod->get_instance(found->symptr->index());
                    std::map<SymbolPointer, TypeInfo> fresh_vars;
                    m_value_type = instantiate_function_type(found->type, type_var_owner(), inst.symtab(), fresh_vars);
                    // The definition adopts this signature. Its declared type determines
                    // the type variables of a generic instance.
                    if (v.definition && m_value_type.has_generic())
                        resolve_generic_type(m_value_type, specialize_signature(m_value_type.ul_signature_ptr(), m_call_sig));
                    if (is_callback || v.definition)
                        m_call_sig.clear();
                    break;
                }

                // Partial instantiation with generic args -> just resolve the type, not the concrete instance
                if (found && conflict && found->match.is_generic()) {
                    m_value_type = found->gen_type;
                    resolve_generic_type(m_value_type, found->type_args);
                    if (is_callback || v.definition)
                        m_call_sig.clear();
                    break;
                }

                // ERROR couldn't find single matching instance for `args`
                stringstream o_candidates;
                o_candidates << dump_candidate_signature;
                for (const auto& c : candidates) {
                    const auto& fn = c.module->get_scope(c.scope_index).function();
                    o_candidates << "   " << c.match << "  '"
                                 << fn.qualified_name() << "'  "
                                 << c.type.signature() << std::endl;
                }
                stringstream o_fn;
                o_fn << v.identifier.name.view();
                if (!m_call_sig.empty())
                    o_fn << ' ' << called_signature(m_call_sig);
                const auto& cls = v.identifier.symbol.get_class();
                o_fn << "\n   Method '" << v.identifier.name << "' of class '" << cls.symtab().qualified_name() << "'.";
                if (conflict)
                    throw function_conflict(o_fn.str(), o_candidates.str(), v.source_loc);
                throw function_not_found(o_fn.str(), o_candidates.str(), v.source_loc);
            }
            case Symbol::Module:
                if (sym.index() == no_index) {
                    assert(m_call_sig.size() <= 1);
                    CallArg arg;
                    if (!m_call_sig.empty())
                        arg = std::move(m_call_sig.back().arg);
                    else
                        arg.type_info = ti_void();
                    // builtin __module
                    if (!arg.type_info.is_void() && arg.type_info.type() != Type::Int) {
                        // the arg must be Int (index of imported module)
                        throw unexpected_argument_type(ti_int(), arg.type_info, arg.source_loc);
                    }
                    // cleanup - args are now fully processed
                    m_call_sig.clear();
                    m_value_type = ti_module();
                    break;
                }
                [[fallthrough]];
            case Symbol::Function:
            case Symbol::StructItem: {
                // specified type in declaration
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
                }

                // Resolve overload
                auto res = resolve_overload(v.sym_list, v.identifier, v.type_args_ti);
                // The referenced function must have been defined
                if (!res.type.effective_type())
                    throw missing_explicit_type(v.identifier.name, v.identifier.source_loc);

                v.identifier.symbol = res.symptr;
                if (res.symptr->type() == Symbol::Function) {
                    v.module = res.module;
                    v.index = res.scope_index;
                    m_value_type = res.type;
                    const auto& fn = res.module->get_scope(res.scope_index).function();
                    v.inferred_type_args = explicit_type_args(fn, v.type_args_ti);
                    // A recursive reference to the definition being checked still shares
                    // its unfinished signature (resolve_return_type detects self returns).
                    if (m_value_type.has_generic() &&
                        !(fn.signature_ptr() == function().signature_ptr() && m_call_sig.empty()))
                    {
                        m_value_type = instantiate_function_type(TypeInfo{fn.signature_ptr()},
                                type_var_owner(), fn.symtab(), v.inferred_type_args);
                        const auto bindings = specialize_signature(m_value_type.signature_ptr(), m_call_sig);
                        resolve_generic_type(m_value_type, bindings);
                        for (auto& arg : v.inferred_type_args | std::views::values)
                            resolve_generic_type(arg, bindings);
                    }
                    if (v.definition) {
                        m_call_sig.clear();
                    }
                } else if (res.symptr->type() == Symbol::StructItem) {
                    // Field access consumes the struct argument. A later
                    // application may call the value taken from the field.
                    m_value_type = res.type;
                } else {
                    assert(res.symptr->type() == Symbol::Module);
                    m_value_type = res.type;
                }
                break;
            }
            case Symbol::Parameter: {
                const auto* ref_scope = m_scope.find_parent_scope(&symtab);
                m_value_type = ref_scope->function().parameter(sym.index()).field_value_type();
                break;
            }
            case Symbol::Value:
                if (sym.index() == no_index) {
                    // Intrinsics
                    // __value - expects a literal parameter
                    CallArg arg;
                    if (m_call_sig.empty())
                        throw intrinsics_function_error("__value requires an argument", arg.source_loc);
                    // cleanup - args are now fully processed
                    m_call_sig.clear();
                    // __value returns index (Int)
                    m_value_type = ti_int();
                } else {
                    m_value_type = v.ti;
                }
                break;
            case Symbol::TypeName:
            case Symbol::TypeAlias:
            case Symbol::TypeVar:
                assert(!"not implemented");
                return;
            case Symbol::Unresolved:
                std::unreachable();
        }
        v.ti = m_value_type;
    }

    void visit(ast::Call& v) override {
        bool declares_parameter = false;
        if (v.definition) {
            Function& fn = v.definition->symbol().get_function(m_scope);
            declares_parameter = fn.signature().has_nonvoid_param() || fn.signature().has_explicit_void_param();
            if (!m_expected_type)
                m_expected_type = declares_parameter ? TypeInfo{fn.signature_ptr()} : fn.signature().return_type;
        }

        check_call(v, false, declares_parameter);
        m_value_type = v.ti;
    }

    void visit(ast::Condition& v) override {
        auto applications = std::exchange(m_call_sig, {});
        TypeInfo expr_type;
        TypeInfo expected_type = condition_destination(v);
        for (auto& item : v.if_then_expr) {
            // condition
            m_expected_type = {};
            item.first->apply(*this);
            if (!is_compatible(m_value_type, ti_bool()))
                throw condition_not_bool();
            m_expected_type = expected_type;
            check_branch(*item.second, applications);
            if (!is_compatible(expr_type, m_value_type))
                throw branch_type_mismatch(expr_type, m_value_type, item.second->source_loc);
            if (expr_type.has_unknown())
                expr_type = m_value_type;
        }

        m_expected_type = expected_type;
        check_branch(*v.else_expr, applications);
        if (!is_compatible(expr_type, m_value_type))
            throw branch_type_mismatch(expr_type, m_value_type, v.else_expr->source_loc);

        if (m_value_type.has_unknown() && !expr_type.has_unknown())
            m_value_type = std::move(expr_type);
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
        m_call_sig.clear();
        assert(m_value_type.is_callable());
        auto enter_sig = m_value_type.ul_signature();
        check_argument(*v.context, enter_sig.param_type);
        // lookup the leave function, it's arg type is same as enter functions return type
        v.leave_type = enter_sig.return_type.effective_type();
        m_call_sig.emplace_back().set_arg({v.leave_type, v.context->source_loc});
        m_call_sig.back().set_return_type(ti_void());
        v.leave_function.apply(*this);
        m_call_sig.clear();
        // resolve type of expression - it's also the type of the whole "with" expression
        m_expected_type = std::move(expected_result);
        v.expression->apply(*this);
        m_call_sig = std::move(applications);
    }

    void visit(ast::Function& v) override {
        if (v.symbol->type() == Symbol::Function) {
            v.scope_index = v.symbol.get_scope_index(m_scope);
        }
        auto& scope = module().get_scope(v.scope_index);
        const Function& fn = scope.function();

        m_value_type = TypeInfo{fn.signature_ptr()};

        v.type.foreach_default_helper([&](ast::Function& helper) {
            resolve_types(module().get_scope(helper.scope_index), helper.body);
        });

        const auto expected_result = function_expected_result(v, fn);
        if (fn.has_generic_param()) {
            resolve_types(scope, v.body, expected_result);
            m_value_type = TypeInfo{fn.signature_ptr()};
        } else {
            // compile body and resolve return type
            if (v.definition) {
                // in case the function is recursive, propagate the type upwards
                auto symptr = v.definition->symbol();
                auto& fn_dfn = symptr.get_function(m_scope);
                fn_dfn.set_signature(m_value_type.signature_ptr());
            }
            resolve_types(scope, v.body, expected_result);
            m_value_type = TypeInfo{fn.signature_ptr()};
        }

        v.ti = m_value_type;
    }


private:
    Module& module() const { return m_scope.module(); }

    /// Symbol table for fresh type variables: of the definition being resolved, or the current function.
    SymbolTable& type_var_owner() const { return m_type_var_owner ? *m_type_var_owner : function().symtab(); }

    /// Make function signature for a field accessor if the argument contains the referenced field.
    /// \param field Symbol marking a possible struct member.
    std::shared_ptr<Signature> make_field_signature(SymbolPointer field) const {
        if (m_call_sig.empty())
            return {};  // there must be an arg
        const auto& arg = m_call_sig.back().arg.type_info;
        if (!arg.underlying().is_struct())
            return {};  // arg must be the struct type
        const auto* item_type = arg.underlying().struct_item_by_key(field->name());
        if (!item_type)
            return {};  // skip - struct doesn't have the referenced member
        auto sig_ptr = std::make_shared<Signature>();
        sig_ptr->set_parameter(TypeInfo{arg});
        sig_ptr->set_return_type(item_type->field_value_type());
        return sig_ptr;
    }

    /// Write explicit type parameters of a candidate function, for an error message.
    /// A parameter is written as `T=Int64` when its type was supplied or determined by the function body,
    /// otherwise just as `T`.
    static void dump_type_params(std::ostream& os, const Candidate& candidate, const std::vector<TypeInfo>& type_args)
    {
        if (type_args.empty() || candidate.symptr->type() != Symbol::Function)
            return;
        const auto& scope = candidate.module->get_scope(candidate.scope_index);
        const auto explicit_args = explicit_type_args(scope.function(), type_args);
        const char* sep = "<";
        const char* end = "";
        for (auto var : scope.function().symtab().filter(Symbol::TypeVar)) {
            if (var->is_implicit())
                continue;
            os << sep << var->name();
            const auto bound = resolve_type_arg(var, scope.type_args());
            if (bound && !bound.has_generic())
                os << '=' << bound;
            else if (const auto it = explicit_args.find(var); it != explicit_args.end())
                os << '=' << it->second;
            sep = ", ";
            end = "> ";
        }
        os << end;
    }

    /// Find matching function overload according to m_call_args
    Candidate resolve_overload(const SymbolPointerList& sym_list, const ast::Identifier& identifier,
                               const std::vector<TypeInfo>& type_args)
    {
        std::vector<Candidate> candidates;
        for (auto symptr : sym_list) {
            // resolve nonlocal
            while (symptr->depth() != 0)
                symptr = symptr->ref();

            auto* symmod = symptr.symtab()->module();
            assert(symmod != nullptr);
            Index scope_idx;
            SignaturePtr sig_ptr;
            if (symptr->type() == Symbol::Function) {
                scope_idx = symptr.get_generic_scope_index();
                auto& fn = symmod->get_scope(scope_idx).function();
                const auto explicit_args = explicit_type_args(fn, type_args);
                if (explicit_args.size() != type_args.size()) {
                    // skip - not enough type vars for explicit type args
                    candidates.push_back({symmod, scope_idx, symptr, TypeInfo{fn.signature_ptr()}, {}, {}, MatchScore{-1}});
                    continue;
                }
                if (!type_args.empty()) {
                    TypeInfo type{fn.signature_ptr()};
                    // The function body may have already determined the type
                    const auto& body_type_args = symmod->get_scope(scope_idx).type_args();
                    const bool compatible = std::ranges::all_of(explicit_args, [&](const auto& item) {
                        const auto bound = resolve_type_arg(item.first, body_type_args);
                        return bound.has_generic() || item.second.has_generic() || is_compatible(bound, item.second);
                    });
                    if (!compatible) {
                        candidates.push_back({symmod, scope_idx, symptr, std::move(type), {}, {}, MatchScore{-1}});
                        continue;
                    }
                    substitute_type_vars(type, explicit_args);
                    sig_ptr = type.ul_signature_ptr();
                } else {
                    sig_ptr = fn.signature_ptr();
                }
            } else if (symptr->type() == Symbol::StructItem) {
                // Special symbol that says the name may be a struct member.
                // In that case the arg has to be a struct with the referenced member name.
                scope_idx = no_index;
                sig_ptr = make_field_signature(symptr);
                if (!sig_ptr)
                    continue;  // skip - not a struct member accessor
            } else {
                assert(symptr->type() == Symbol::Module);
                scope_idx = no_index;
                Module& imp_mod = symptr.get_module();
                sig_ptr = imp_mod.get_main_function().signature_ptr();
            }
            const auto match = match_signature(*sig_ptr, m_call_sig, m_expected_type);
            candidates.push_back({
                .module = symmod,
                .scope_index = scope_idx,
                .symptr = symptr,
                .type = TypeInfo{std::move(sig_ptr)},
                .gen_type = {},
                .type_args = {},
                .match = match
            });
        }

        auto [found, conflict] = find_best_candidate(candidates);

        if (found && !conflict)
            return *found;

        // format the error message (candidates)
        stringstream o_candidates;
        o_candidates << dump_candidate_signature;
        for (const auto& c : candidates) {
            o_candidates << "   " << c.match << "  ";
            dump_type_params(o_candidates, c, type_args);
            o_candidates << c.type.signature() << std::endl;
        }
        stringstream o_ftype;
        o_ftype << identifier.name.view();
        if (!type_args.empty()) {
            o_ftype << '<';
            for (const auto& type_arg : type_args) {
                if (&type_arg != &type_args.front())
                    o_ftype << ", ";
                o_ftype << type_arg;
            }
            o_ftype << '>';
        }
        if (!m_call_sig.empty())
            o_ftype << ' ' << called_signature(m_call_sig);
        if (conflict) {
            // ERROR found multiple matching functions
            throw function_conflict(o_ftype.str(), o_candidates.str(), identifier.source_loc);
        }
        // special case for StructItem, which is invisible in candidates - report as if the symbol wasn't resolved at all
        if (sym_list.size() == 1 && sym_list.front()->type() == Symbol::StructItem)
            throw undefined_name(identifier.name, identifier.source_loc);
        // ERROR couldn't find matching function for `args`
        throw function_not_found(o_ftype.str(), o_candidates.str(), identifier.source_loc);
    }

    SymbolTable* m_type_var_owner = nullptr;
};


void resolve_types(Scope& scope, const ast::Block& block, const TypeInfo& expected_result)
{
    log::trace("resolve_types '{}' {} type_args {}",
        scope.name(), scope.function().signature(), scope.type_args());
    ResolveTypesVisitor visitor {scope, expected_result};
    for (const auto& stmt : block.statements) {
        stmt->apply(visitor);
    }
}


} // namespace xci::script
