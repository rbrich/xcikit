// TypeInfo.h created on 2019-06-09 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_TYPEINFO_H
#define XCI_SCRIPT_TYPEINFO_H

#include "ValueId.h"
#include "SymbolTable.h"
#include <xci/core/container/StaticVec.h>

#include <cstdint>
#include <cassert>
#include <ostream>
#include <vector>
#include <string>
#include <memory>
#include <functional>
#include <utility>

namespace xci::script {


enum class Type : uint8_t {
    Unknown,    // type not known at this time (might be inferred or generic)

    // Primitive types
    Bool,
    Char,       // Unicode codepoint (char32)
    UInt8,
    UInt16,
    UInt32,
    UInt64,
    UInt128,
    Int8,
    Int16,
    Int32,
    Int64,
    Int128,
    Float32,
    Float64,
    Float128,

    // Complex types
    String,     // special kind of list, behaves like [Char] but is compressed (UTF-8)
    List,       // list of same element type (elem type is part of type, size is part of value)
    Tuple,      // tuple of different value types
    //Variant,    // discriminated union (A|B|C)
    Function,   // function type, has signature (parameters, return type) and code
    Module,     // module type, carries global names, constants, functions
    Stream,     // I/O stream
    TypeIndex,   // index of a type in current module or builtin module

    // Custom types
    Named,      // type NewType = ... (all other types are anonymous)
    Struct,     // a tuple with named members, similar to C struct

    // Aliases:
    Byte = UInt8,
    Int = Int64,
    UInt = UInt64,
    Float = Float64,
};


/// Decode Type from half-byte argument of an Opcode
/// See Opcode::Cast
Type decode_arg_type(uint8_t arg);

/// Return how many bytes a type occupies on the stack.
/// Returns 0 for Tuple -> cannot tell just from Type, need full TypeInfo for that.
size_t type_size_on_stack(Type type);


struct Signature;


/// Non-owning reference to a default initializer's scope in its module.
class DefaultInitializer {
public:
    DefaultInitializer() = default;
    DefaultInitializer(Module& module, Index scope_index) : m_module(&module), m_scope_index(scope_index) {}
    Module* module() const noexcept { return m_module; }
    Index scope_index() const noexcept { return m_scope_index; }
    explicit operator bool() const noexcept { return m_scope_index != no_index; }
    auto operator<=>(const DefaultInitializer& rhs) const = default;
private:
    Module* m_module = nullptr;
    Index m_scope_index = no_index;
};


class TypeInfo {
public:
    struct UnknownTag {};
    struct NamedTag {};
    struct ImplicitVoidTag {};
    struct ListTag {};
    struct TupleTag {};
    struct StructTag {};

    static constexpr UnknownTag unknown {};
    static constexpr NamedTag named {};
    static constexpr ImplicitVoidTag implicit_void {};
    static constexpr ListTag list_of {};
    static constexpr TupleTag tuple_of {};
    static constexpr StructTag struct_of {};

    using Subtypes = core::StaticVec<TypeInfo>;
    using SignaturePtr = std::shared_ptr<Signature>;

    // Unknown / generic
    TypeInfo() { construct_variant(); }
    ~TypeInfo() { destroy_variant(); }

    // Unknown type, specifies which type variable this represents
    explicit TypeInfo(UnknownTag, SymbolPointer var) : m_type(Type::Unknown) { std::construct_at(&m_symptr, var); }
    // Default-construct any type
    explicit TypeInfo(Type type) : m_type(type) { construct_variant(); }
    // Implicit Void (parameter of blocks `{}` and value functions `a=1`)
    explicit TypeInfo(ImplicitVoidTag) : m_type(Type::Tuple), m_is_implicit(true) { construct_variant(); }
    // Function
    explicit TypeInfo(SignaturePtr signature) : m_type(Type::Function) { std::construct_at(&m_signature_ptr, std::move(signature)); }
    // List
    explicit TypeInfo(ListTag tag, TypeInfo elem);
    // Tuple
    explicit TypeInfo(TupleTag, Subtypes subtypes)
            : m_type(Type::Tuple) { std::construct_at(&m_subtypes, std::move(subtypes)); }
    explicit TypeInfo(Subtypes subtypes)
            : m_type(Type::Tuple) { std::construct_at(&m_subtypes, std::move(subtypes)); }
    // Struct
    explicit TypeInfo(StructTag, Subtypes subtypes)
            : m_type(Type::Struct) { std::construct_at(&m_subtypes, std::move(subtypes)); }
    // Named
    explicit TypeInfo(NamedTag, SymbolPointer symptr) : m_type(Type::Named) { std::construct_at(&m_symptr, symptr); }

    TypeInfo(const TypeInfo& r)
            : m_type(r.m_type), m_is_literal(r.m_is_literal), m_is_implicit(r.m_is_implicit), m_is_hint(r.m_is_hint), m_key(r.m_key),
              m_default_initializer(r.m_default_initializer), m_default_value(r.m_default_value)
    {
        assert(this != &r);
        construct_variant();
        copy_variant(r);
    }
    TypeInfo(TypeInfo&& r) noexcept
            : m_type(r.m_type), m_is_literal(r.m_is_literal), m_is_implicit(r.m_is_implicit), m_is_hint(r.m_is_hint), m_refcount(r.m_refcount),
              m_key(r.m_key), m_default_initializer(r.m_default_initializer), m_default_value(r.m_default_value)
    {
        assert(this != &r);
        construct_variant();
        move_variant(r);
        r.set_type(Type::Unknown);
        r.m_symptr = {};
        r.m_is_literal = true;
        r.m_is_implicit = false;
        r.m_is_hint = false;
        r.m_refcount = 0;
        r.m_key = {};
        r.m_default_initializer = m_default_initializer;
        r.m_default_value = ValueId{};
    }

    TypeInfo& operator =(const TypeInfo& r);
    TypeInfo& operator =(TypeInfo&& r) noexcept;

    /// Return the field's value type without its enclosing key or default.
    /// Nested fields retain their own keys and defaults.
    TypeInfo field_value_type() const {
        TypeInfo result;
        result.copy_from_no_key(*this);
        return result;
    }

    // Assign type info, but keep the destination key and defaults untouched
    void copy_from_no_key(const TypeInfo& r) noexcept;

    size_t size() const;
    void foreach_heap_slot(std::function<void(size_t offset)> cb) const;

    Type type() const noexcept { return m_type; }
    void set_type(Type type) {
        if (m_type == type)
            return;
        if ((m_type == Type::List || m_type == Type::Tuple || m_type == Type::Struct) &&
            (type == Type::List || type == Type::Tuple || type == Type::Struct))
        {
            m_type = type;
            return;
        }
        destroy_variant();
        m_type = type;
        construct_variant();
    }

    bool is_unknown() const { return type() == Type::Unknown; }
    bool is_unspecified() const { return is_unknown() && !symptr(); }  // == is_unknown() && !is_generic()
    bool is_generic() const { return is_unknown() && bool(symptr()); }
    bool is_named() const { return type() == Type::Named; }
    bool is_function() const { return type() == Type::Function; }
    bool is_callable() const { return underlying().is_function(); }

    bool is_bool() const { return type() == Type::Bool; }
    bool is_string() const { return type() == Type::String; }
    bool is_list() const { return type() == Type::List; }
    bool is_tuple() const { return type() == Type::Tuple; }
    bool is_struct() const { return type() == Type::Struct; }
    bool is_struct_or_tuple() const { return is_struct() || is_tuple(); }

    // Void is not a standalone type, just an empty tuple
    bool is_void() const { return is_tuple() && m_subtypes.empty(); }
    bool is_nonvoid() const { return !is_void(); }
    bool is_implicit_void() const { return m_is_implicit; }  // There is no way how to set implicit flag on non-Void type
    bool is_explicit_void() const { return is_void() && !m_is_implicit; }

    bool has_unknown() const;  // deep check, e.g. ?, [?], Int->?
    bool has_generic() const;  // deep check, e.g. T, [T], Int->T
    void replace_var(SymbolPointer var, const TypeInfo& ti);

    /// Whether a cast can convert the result if this expected type does not match.
    bool is_hint() const { return m_is_hint; }

    /// Mark an expected type as a hint or a requirement.
    /// \param hint True for a cast target, false for a required type.
    void set_hint(bool hint) { m_is_hint = hint; }

    bool is_literal() const { return m_is_literal; }
    void set_literal(bool literal) { m_is_literal = literal; }

    /// Follow implicit Void parameters, stopping at explicit nullary closures.
    const TypeInfo& effective_type() const;

    /// Deep comparison of underlying types. The types must be fully known, non-generic.
    /// \returns true if the types are equivalent (same size, layout, underlying types)
    friend bool is_same_underlying(const TypeInfo& lhs, const TypeInfo& rhs);

    /// The two types may resolve to same concrete type
    /// I.e. one type (or any of its components) may be Unknown (with or without type variable)
    friend bool is_compatible(const TypeInfo& lhs, const TypeInfo& rhs);

    bool operator==(const TypeInfo& rhs) const;
    bool operator<(const TypeInfo& rhs) const;

    explicit operator bool() const { return !is_unspecified(); }

    // -------------------------------------------------------------------------
    // Additional info, subtypes

    NameId key() const { return m_key; }  // name of item inside Struct
    void set_key(NameId key) { m_key = key; }
    const TypeInfo* struct_item_by_key(NameId key) const;  // type = Struct

    /// Literal default of a struct item or function parameter, empty for other defaults.
    ValueId default_value() const { return m_default_value; }
    void set_default_value(ValueId val) { m_default_value = val; m_default_initializer = {}; }

    /// Default initializer. Contains function's module and scope, or an empty reference.
    const DefaultInitializer& default_initializer() const { return m_default_initializer; }

    /// Set a helper-backed default for this field.
    /// \param module Module owning the initializer's scope.
    /// \param scope_index Index of the initializer's scope in that module.
    void set_default_initializer(Module& module, Index scope_index) {
        assert(scope_index != no_index);
        m_default_initializer = DefaultInitializer{module, scope_index};
        m_default_value = {};
    }

    SymbolPointer symptr() const;  // type = Unknown
    SymbolPointer& symptr();  // type = Unknown

    /// Access the subtypes of a Tuple, Struct or List.
    auto& subtypes(this auto&& self) {
        assert(self.m_type == Type::Tuple || self.m_type == Type::Struct || self.type() == Type::List);
        return self.m_subtypes;
    }

    /// Access the List element type (Subtypes[0]).
    auto& elem_type(this auto&& self) {
        assert(self.type() == Type::List && self.m_subtypes.size() == 1);
        return self.m_subtypes.front();
    }

    /// Access the Function signature as shared_ptr.
    auto& signature_ptr(this auto&& self) {
        assert(self.type() == Type::Function);
        return self.m_signature_ptr;
    }

    const Signature& signature() const { return *signature_ptr(); }
    Signature& signature() { return *signature_ptr(); }
    NameId name() const;   // type = Named
    const TypeInfo& named_type() const;
    const TypeInfo& underlying() const;  // transparently get type_info of NamedType
    const SignaturePtr& ul_signature_ptr() const { return underlying().signature_ptr(); }
    const Signature& ul_signature() const { return underlying().signature(); }

    void set_refcount(uint16_t refcount) { m_refcount = refcount; }
    uint16_t refcount() const { return m_refcount; }
    uint16_t incref() { return ++m_refcount; }
    uint16_t decref() { return --m_refcount; }

private:
    void construct_variant();
    void destroy_variant();
    void copy_variant(const TypeInfo& r);
    void move_variant(TypeInfo& r);

    /// Discriminated union.
    /// In comparison to std::variant, this saves 8 bytes + some unnecessary templating.
    union {
        SymbolPointer m_symptr;
        Subtypes m_subtypes;
        SignaturePtr m_signature_ptr;
    };
    Type m_type { Type::Unknown };

    bool m_is_literal = true;  // literal = any expression that doesn't reference functions/variables
    bool m_is_implicit = false;  // true if this is implicit Void parameter created for blocks and value functions
    bool m_is_hint = false;  // contextual only, cleared when the type becomes a result
    uint16_t m_refcount = 0;
    NameId m_key;
    DefaultInitializer m_default_initializer;
    ValueId m_default_value;
};


/// Both modes compare callback parameters positionally. Declarations also require
/// matching type variables and defaults. Module storage uses exact equality.
enum class TypeComparison { Compatible, Declaration };

/// Compare the structure of two types according to their use.
/// \param lhs First type.
/// \param rhs Second type.
/// \param comparison Rules for unknown types and function parameters.
bool compare_types(const TypeInfo& lhs, const TypeInfo& rhs, TypeComparison comparison);


struct Signature {
    std::vector<TypeInfo> nonlocals;
    TypeInfo param_type;
    TypeInfo return_type;

    void add_nonlocal(TypeInfo&& ti) { nonlocals.emplace_back(ti); }
    void set_parameter(TypeInfo ti) { param_type = std::move(ti); }
    void set_return_type(TypeInfo ti) { return_type = std::move(ti); return_type.set_literal(false); }

    bool has_closure() const { return !nonlocals.empty(); }

    bool has_generic_nonlocals() const;
    bool has_unknown_nonlocals() const;

    bool has_nonvoid_param() const { return param_type.is_nonvoid(); }
    bool has_implicit_void_param() const { return param_type.is_implicit_void(); }
    bool has_explicit_void_param() const { return param_type.is_explicit_void(); }

    /// A call forwards its argument through this Void parameter to the returned function.
    bool forwards_argument() const { return param_type.is_implicit_void() && return_type.is_callable(); }

    bool has_any_unknown() const { return param_type.has_unknown() || return_type.has_unknown() || has_unknown_nonlocals(); }
    bool has_any_generic() const { return param_type.has_generic() || return_type.has_generic() || has_generic_nonlocals(); }

    explicit operator bool() const { return param_type || return_type; }

    bool operator==(const Signature& rhs) const = default;
    friend bool operator<(const Signature& lhs, const Signature& rhs) {
        return std::tie(lhs.param_type, lhs.return_type, lhs.nonlocals)
             < std::tie(rhs.param_type, rhs.return_type, rhs.nonlocals);
    }

    template <class Archive>
    void serialize(Archive& ar) {
        ar ("nonlocals", nonlocals)
           ("param_type", param_type)
           ("return_type", return_type);
    }
};

using SignaturePtr = std::shared_ptr<Signature>;


// -----------------------------------------------------------------------------
// Shortcuts

inline TypeInfo ti_unknown() { return TypeInfo(Type::Unknown); }
inline TypeInfo ti_void() { return TypeInfo(TypeInfo::tuple_of, {}); }
inline TypeInfo ti_implicit_void() { return TypeInfo(TypeInfo::implicit_void); }
inline TypeInfo ti_bool() { return TypeInfo(Type::Bool); }
inline TypeInfo ti_byte() { return TypeInfo(Type::Byte); }
inline TypeInfo ti_char() { return TypeInfo(Type::Char); }
inline TypeInfo ti_uint() { return TypeInfo(Type::UInt); }
inline TypeInfo ti_uint8() { return TypeInfo(Type::UInt8); }
inline TypeInfo ti_uint16() { return TypeInfo(Type::UInt16); }
inline TypeInfo ti_uint32() { return TypeInfo(Type::UInt32); }
inline TypeInfo ti_uint64() { return TypeInfo(Type::UInt64); }
inline TypeInfo ti_uint128() { return TypeInfo(Type::UInt128); }
inline TypeInfo ti_int() { return TypeInfo(Type::Int); }
inline TypeInfo ti_int8() { return TypeInfo(Type::Int8); }
inline TypeInfo ti_int16() { return TypeInfo(Type::Int16); }
inline TypeInfo ti_int32() { return TypeInfo(Type::Int32); }
inline TypeInfo ti_int64() { return TypeInfo(Type::Int64); }
inline TypeInfo ti_int128() { return TypeInfo(Type::Int128); }
inline TypeInfo ti_float() { return TypeInfo(Type::Float); }
inline TypeInfo ti_float32() { return TypeInfo(Type::Float32); }
inline TypeInfo ti_float64() { return TypeInfo(Type::Float64); }
inline TypeInfo ti_float128() { return TypeInfo(Type::Float128); }
inline TypeInfo ti_string() { return TypeInfo(Type::String); }
inline TypeInfo ti_stream() { return TypeInfo(Type::Stream); }
inline TypeInfo ti_module() { return TypeInfo(Type::Module); }
inline TypeInfo ti_type_index() { return TypeInfo(Type::TypeIndex); }

inline TypeInfo ti_var(SymbolPointer ptr) { return TypeInfo(TypeInfo::unknown, ptr); }

inline TypeInfo ti_function(SignaturePtr&& signature)
{ return TypeInfo(std::forward<SignaturePtr>(signature)); }

inline TypeInfo ti_list(TypeInfo&& elem) { return TypeInfo(TypeInfo::list_of, std::forward<TypeInfo>(elem)); }
inline TypeInfo ti_chars() { return TypeInfo{TypeInfo::list_of, ti_char()}; }
inline TypeInfo ti_bytes() { return TypeInfo{TypeInfo::list_of, ti_byte()}; }

// Each item must be TypeInfo
template <typename... Args>
inline TypeInfo ti_tuple(Args&&... args) { return TypeInfo(TypeInfo::tuple_of, {std::forward<TypeInfo>(args)...}); }

// Each item should have key
inline TypeInfo ti_struct(std::initializer_list<TypeInfo> items)
{ return TypeInfo(TypeInfo::struct_of, std::forward<std::initializer_list<TypeInfo>>(items)); }
inline TypeInfo ti_key(std::string_view key, TypeInfo&& ti, ValueId default_value = ValueId()) {
    ti.set_key(intern(key));
    ti.set_default_value(default_value);
    return std::move(ti);
}

// Normalize: unwrap tuple of one item
inline TypeInfo ti_normalize(TypeInfo&& ti)
{ return ti.is_tuple() && ti.subtypes().size() == 1 ? ti.subtypes().front() : ti; }


} // namespace xci::script

#endif // include guard
