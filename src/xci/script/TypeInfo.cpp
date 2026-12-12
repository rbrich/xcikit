// TypeInfo.cpp created on 2019-06-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "TypeInfo.h"
#include "Error.h"
#include <xci/compat/macros.h>
#include <ranges>
#include <numeric>

namespace xci::script {


Type decode_arg_type(uint8_t arg)
{
    switch (arg) {
        case 0x1: return Type::UInt8;
        case 0x2: return Type::UInt16;
        case 0x3: return Type::UInt32;
        case 0x4: return Type::UInt64;
        case 0x5: return Type::UInt128;
        case 0x6: return Type::Int8;
        case 0x7: return Type::Int16;
        case 0x8: return Type::Int32;
        case 0x9: return Type::Int64;
        case 0xA: return Type::Int128;
        // 0xB is reserved for Float16
        case 0xC: return Type::Float32;
        case 0xD: return Type::Float64;
        case 0xE: return Type::Float128;
        default: return Type::Unknown;
    }
}


size_t type_size_on_stack(Type type)
{
    switch (type) {
        case Type::Unknown:
        case Type::Tuple:
        case Type::Struct:
        case Type::Named:
            return 0;
        case Type::Bool:
        case Type::UInt8:
        case Type::Int8:
            return 1;
        case Type::UInt16:
        case Type::Int16:
            return 2;
        case Type::Char:
        case Type::UInt32:
        case Type::Int32:
        case Type::Float32:
        case Type::TypeIndex:
            return 4;
        case Type::UInt64:
        case Type::Int64:
        case Type::Float64:
            return 8;
        case Type::UInt128:
        case Type::Int128:
        case Type::Float128:
            return 16;
        case Type::String:
        case Type::List:
        case Type::Function:
        case Type::Stream:
        case Type::Module:
            return sizeof(void*);
    }
    return 0;
}


// -------------------------------------------------------------------------------------------------


TypeInfo::TypeInfo(ListTag, TypeInfo elem)
        : m_type(Type::List)
{
    std::construct_at(&m_subtypes, Subtypes({std::move(elem)}));
}


TypeInfo& TypeInfo::operator =(const TypeInfo& r)
{
    copy_from_no_key(r);
    m_key = r.m_key;
    m_default_initializer = r.m_default_initializer;
    m_default_value = r.m_default_value;
    return *this;
}


TypeInfo& TypeInfo::operator =(TypeInfo&& r) noexcept {
    assert(this != &r);
    set_type(r.m_type);
    move_variant(r);
    r.set_type(Type::Unknown);
    r.m_symptr = {};
    m_is_literal = r.m_is_literal; r.m_is_literal = true;
    m_is_implicit = r.m_is_implicit; r.m_is_implicit = false;
    m_refcount = r.m_refcount; r.m_refcount = 0;
    m_key = r.m_key; r.m_key = {};
    m_default_initializer = r.m_default_initializer; r.m_default_initializer = {};
    m_default_value = r.m_default_value; r.m_default_value = {};
    return *this;
}


void TypeInfo::copy_from_no_key(const TypeInfo& r) noexcept {
    if (this == &r)
        return;
    set_type(r.m_type);
    copy_variant(r);
    m_is_literal = r.m_is_literal;
    m_is_implicit = r.m_is_implicit;
}


void TypeInfo::construct_variant() {
    switch (m_type) {
        case Type::Unknown:
        case Type::Named:
            std::construct_at(&m_symptr); break;
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            std::construct_at(&m_subtypes); break;
        case Type::Function:
            std::construct_at(&m_signature_ptr); break;
        default:
            break;
    }
}


void TypeInfo::destroy_variant() {
    switch (m_type) {
        case Type::Unknown:
        case Type::Named:
            m_symptr.~SymbolPointer(); break;
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            m_subtypes.~Subtypes(); break;
        case Type::Function:
            m_signature_ptr.~SignaturePtr(); break;
        default:
            break;
    }
}


void TypeInfo::copy_variant(const TypeInfo& r)
{
    switch (m_type) {
        case Type::Unknown:
        case Type::Named:
            m_symptr = r.m_symptr; break;
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            m_subtypes = r.m_subtypes; break;
        case Type::Function:
            m_signature_ptr = r.m_signature_ptr; break;
        default:
            break;
    }
}


void TypeInfo::move_variant(TypeInfo& r)
{
    switch (m_type) {
        case Type::Unknown:
        case Type::Named:
            m_symptr = r.m_symptr; break;
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            m_subtypes = std::move(r.m_subtypes); break;
        case Type::Function:
            m_signature_ptr = std::move(r.m_signature_ptr); break;
        default:
            break;
    }
}


auto TypeInfo::symptr() const -> SymbolPointer
{
    assert(m_type == Type::Unknown || m_type == Type::Named);
    return m_symptr;
}


auto TypeInfo::symptr() -> SymbolPointer&
{
    assert(m_type == Type::Unknown || m_type == Type::Named);
    return m_symptr;
}


auto TypeInfo::subtypes() const -> const Subtypes&
{
    assert(m_type == Type::Tuple || m_type == Type::Struct || type() == Type::List);
    return m_subtypes;
}


auto TypeInfo::signature_ptr() const -> const SignaturePtr&
{
    assert(type() == Type::Function);
    return m_signature_ptr;
}


size_t TypeInfo::size() const
{
    switch (type()) {
        case Type::Named:
            return named_type().size();
        case Type::Tuple:
        case Type::Struct: {
            const auto& l = subtypes();
            return std::accumulate(l.begin(), l.end(), size_t(0),
                              [](size_t init, const TypeInfo& ti) { return init + ti.size(); });
        }
        default:
            return type_size_on_stack(type());
    }
}


void TypeInfo::foreach_heap_slot(std::function<void(size_t offset)> cb) const
{
    const auto& uti = underlying();
    switch (uti.type()) {
        case Type::String:
        case Type::List:
        case Type::Function:
        case Type::Stream:
            cb(0);
            break;
        case Type::Tuple:
        case Type::Struct: {
            size_t pos = 0;
            for (const auto& ti : uti.subtypes()) {
                ti.foreach_heap_slot([&cb, pos](size_t offset) {
                    cb(pos + offset);
                });
                pos += ti.size();
            }
            break;
        }
        default: break;
    }
}


void TypeInfo::replace_var(SymbolPointer var, const TypeInfo& ti)
{
    if (!var)
        return;
    switch (type()) {
        case Type::Unknown:
            if (symptr() == var)
                *this = ti;
            break;
        case Type::Function:
            if (signature_ptr().use_count() > 1) {
                // multiple users - make copy of the signature
                signature_ptr() = std::make_shared<Signature>(signature());
            }
            signature().param_type.replace_var(var, ti);
            signature().return_type.replace_var(var, ti);
            break;
        case Type::Tuple:
        case Type::Struct:
        case Type::List:
            for (auto& sub : subtypes())
                sub.replace_var(var, ti);
            break;
        default:
            break;
    }
}


const TypeInfo& TypeInfo::effective_type() const
{
    if (is_callable() && ul_signature().has_implicit_void_param())
        return ul_signature().return_type.effective_type();
    return *this;
}


bool is_same_underlying(const TypeInfo& lhs, const TypeInfo& rhs)
{
    const TypeInfo& l = lhs.underlying();
    const TypeInfo& r = rhs.underlying();
    switch (l.type()) {
        case Type::Unknown:
        case Type::Named:
            return false;
        case Type::Bool:
        case Type::Char:
        case Type::UInt8:
        case Type::UInt16:
        case Type::UInt32:
        case Type::UInt64:
        case Type::UInt128:
        case Type::Int8:
        case Type::Int16:
        case Type::Int32:
        case Type::Int64:
        case Type::Int128:
        case Type::Float32:
        case Type::Float64:
        case Type::Float128:
        case Type::String:
        case Type::Module:
        case Type::Stream:
        case Type::TypeIndex:
            return l.type() == r.type();
        case Type::List:
            return r.type() == Type::List &&
                   is_same_underlying(l.elem_type(), r.elem_type());
        case Type::Tuple:
        case Type::Struct:
            if (r.type() == Type::Tuple || r.type() == Type::Struct) {
                if (l.subtypes().size() != r.subtypes().size())
                    return false;
                auto r_type_it = r.subtypes().begin();
                for (const auto& l_type : l.subtypes()) {
                    if (!is_same_underlying(l_type, *r_type_it++))
                        return false;
                }
                return true;
            }
            return false;
        case Type::Function:
            // FIXME: deep compare underlying types in function prototype?
            return false;
    }
    XCI_UNREACHABLE;
}


static bool compare_types_impl(const TypeInfo& lhs, const TypeInfo& rhs,
                               TypeComparison comparison, bool compare_key)
{
    const bool declaration = comparison == TypeComparison::Declaration;
    if (!declaration && (lhs.is_unknown() || rhs.is_unknown()))
        return true;  // unknown type matches any other type
    if (lhs.type() != rhs.type())
        return false;
    if (compare_key && lhs.key() != rhs.key() && (declaration || (lhs.key() && rhs.key())))
        return false;
    if (declaration && (lhs.default_value() != rhs.default_value() || lhs.default_initializer() != rhs.default_initializer()))
        return false;

    const auto compare = [comparison](const TypeInfo& a, const TypeInfo& b) {
        return compare_types_impl(a, b, comparison, true);
    };
    switch (lhs.type()) {
        case Type::Unknown:
            return lhs.symptr() == rhs.symptr();
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            return std::ranges::equal(lhs.subtypes(), rhs.subtypes(), compare);
        case Type::Function: {
            const auto& l_sig = lhs.signature();
            const auto& r_sig = rhs.signature();
            const auto& l_par = l_sig.param_type;
            const auto& r_par = r_sig.param_type;
            const auto compare_param = [comparison](const TypeInfo& a, const TypeInfo& b) {
                return compare_types_impl(a, b, comparison, comparison == TypeComparison::Stored);
            };
            const bool positional = comparison != TypeComparison::Stored &&
                                    l_par.is_struct_or_tuple() && r_par.is_struct_or_tuple();
            const bool params_match = positional ? std::ranges::equal(l_par.subtypes(), r_par.subtypes(), compare_param)
                                                 : compare_param(l_par, r_par);
            return params_match && compare(l_sig.return_type, r_sig.return_type)
                && std::ranges::equal(l_sig.nonlocals, r_sig.nonlocals, compare);
        }
        case Type::Named:
            return compare(lhs.named_type(), rhs.named_type());
        default:
            return true;
    }
}


bool compare_types(const TypeInfo& lhs, const TypeInfo& rhs, TypeComparison comparison)
{
    return compare_types_impl(lhs, rhs, comparison, true);
}


bool is_compatible(const TypeInfo& lhs, const TypeInfo& rhs)
{
    return compare_types_impl(lhs, rhs, TypeComparison::Compatible, true);
}


bool TypeInfo::operator==(const TypeInfo& rhs) const
{
    if (std::tie(m_type, m_key, m_default_initializer, m_default_value) !=
        std::tie(rhs.m_type, rhs.m_key, rhs.m_default_initializer, rhs.m_default_value))
        return false;
    switch (type()) {
        case Type::Unknown:
            return symptr() == rhs.symptr();
        case Type::List:
        case Type::Tuple:
        case Type::Struct:
            return subtypes() == rhs.subtypes();
        case Type::Function:
            return signature() == rhs.signature();  // compare content, not pointer
        case Type::Named:
            return named_type() == rhs.named_type();
        default:
            return true;
    }
}


bool TypeInfo::operator<(const TypeInfo& rhs) const
{
    if (std::tie(m_type, m_key, m_default_initializer, m_default_value) ==
        std::tie(rhs.m_type, rhs.m_key, rhs.m_default_initializer, rhs.m_default_value))
    {
        switch (type()) {
            case Type::Unknown:
                return symptr() < rhs.symptr();
            case Type::List:
            case Type::Tuple:
            case Type::Struct:
                return subtypes() < rhs.subtypes();
            case Type::Function:
                return signature() < rhs.signature();  // compare content, not pointer
            case Type::Named:
                return named_type() < rhs.named_type();
            default:
                return false;  // equal
        }
    }
    return std::tie(m_type, m_key, m_default_initializer, m_default_value) <
           std::tie(rhs.m_type, rhs.m_key, rhs.m_default_initializer, rhs.m_default_value);
}


bool TypeInfo::has_unknown() const
{
    switch (type()) {
        case Type::Unknown:
            return true;
        case Type::Function:
            return signature_ptr()->has_any_unknown();
        case Type::List:
            return elem_type().has_unknown();
        case Type::Tuple:
        case Type::Struct:
            return std::ranges::any_of(subtypes(), [](const TypeInfo& type_info) {
                return type_info.has_unknown();
            });
        default:
            return false;
    }
}


bool TypeInfo::has_generic() const
{
    switch (type()) {
        case Type::Unknown:
            return bool(symptr());
        case Type::Function:
            return signature_ptr()->has_any_generic();
        case Type::List:
            return elem_type().has_generic();
        case Type::Tuple:
        case Type::Struct:
            return std::ranges::any_of(subtypes(), [](const TypeInfo& type_info) {
                return type_info.has_generic();
            });
        default:
            return false;
    }
}


auto TypeInfo::elem_type() const -> const TypeInfo&
{
    assert(type() == Type::List);
    assert(subtypes().size() == 1);
    return subtypes().front();
}


const TypeInfo* TypeInfo::struct_item_by_key(NameId key) const
{
    const auto& items = subtypes();
    const auto it = std::ranges::find_if(items, [key](const TypeInfo& item) {
         return item.key() == key;
    });
    if (it == items.end())
        return nullptr;
    return &*it;
}


NameId TypeInfo::name() const
{
    assert(type() == Type::Named);
    return m_symptr->name();
}


const TypeInfo& TypeInfo::named_type() const
{
    assert(type() == Type::Named);
    return m_symptr.get_type();
}

const TypeInfo& TypeInfo::underlying() const
{
    return is_named() ? m_symptr.get_type().underlying() : *this;
}


bool Signature::has_generic_nonlocals() const
{
    return std::ranges::any_of(nonlocals, [](const TypeInfo& type_info) {
        return type_info.has_generic();
    });
}


bool Signature::has_unknown_nonlocals() const
{
    return std::ranges::any_of(nonlocals, [](const TypeInfo& type_info) {
        return type_info.has_unknown();
    });
}


bool Signature::has_nonvoid_param() const
{
    // Struct can have single Void item
    if (param_type.is_struct()) {
        const auto& items = param_type.subtypes();
        if (items.size() == 1 && items.front().is_void())
            return false;
    }
    // Otherwise, only empty Tuple is considered Void
    return !param_type.is_void();
}


} // namespace xci::script
