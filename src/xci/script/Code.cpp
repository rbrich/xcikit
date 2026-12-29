// Code.cpp created on 2019-05-23 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Code.h"
#include <xci/data/coding/leb128.h>


namespace xci::script {

using xci::data::leb128_encode;


std::ostream& operator<<(std::ostream& os, Opcode v)
{
    switch (v) {
        case Opcode::Noop:              return os << "NOOP";
        case Opcode::LogicalNot:        return os << "LOGICAL_NOT";
        case Opcode::LogicalOr:         return os << "LOGICAL_OR";
        case Opcode::LogicalAnd:        return os << "LOGICAL_AND";
        case Opcode::Equal:             return os << "EQUAL";
        case Opcode::NotEqual:          return os << "NOT_EQUAL";
        case Opcode::LessEqual:         return os << "LESS_EQUAL";
        case Opcode::GreaterEqual:      return os << "GREATER_EQUAL";
        case Opcode::LessThan:          return os << "LESS_THAN";
        case Opcode::GreaterThan:       return os << "GREATER_THAN";
        case Opcode::BitwiseNot_8:
        case Opcode::BitwiseNot_16:
        case Opcode::BitwiseNot_32:
        case Opcode::BitwiseNot_64:
        case Opcode::BitwiseNot_128:     return os << "BITWISE_NOT";
        case Opcode::BitwiseOr_8:
        case Opcode::BitwiseOr_16:
        case Opcode::BitwiseOr_32:
        case Opcode::BitwiseOr_64:
        case Opcode::BitwiseOr_128:      return os << "BITWISE_OR";
        case Opcode::BitwiseAnd_8:
        case Opcode::BitwiseAnd_16:
        case Opcode::BitwiseAnd_32:
        case Opcode::BitwiseAnd_64:
        case Opcode::BitwiseAnd_128:     return os << "BITWISE_AND";
        case Opcode::BitwiseXor_8:
        case Opcode::BitwiseXor_16:
        case Opcode::BitwiseXor_32:
        case Opcode::BitwiseXor_64:
        case Opcode::BitwiseXor_128:     return os << "BITWISE_XOR";
        case Opcode::ShiftLeft_8:
        case Opcode::ShiftLeft_16:
        case Opcode::ShiftLeft_32:
        case Opcode::ShiftLeft_64:
        case Opcode::ShiftLeft_128:     return os << "SHIFT_LEFT";
        case Opcode::ShiftRight_8:
        case Opcode::ShiftRight_16:
        case Opcode::ShiftRight_32:
        case Opcode::ShiftRight_64:
        case Opcode::ShiftRight_128:    return os << "SHIFT_RIGHT";
        case Opcode::ShiftRightSE_8:
        case Opcode::ShiftRightSE_16:
        case Opcode::ShiftRightSE_32:
        case Opcode::ShiftRightSE_64:
        case Opcode::ShiftRightSE_128:  return os << "SHIFT_RIGHT_SE";
        case Opcode::Neg:               return os << "NEG";
        case Opcode::Add:               return os << "ADD";
        case Opcode::Sub:               return os << "SUB";
        case Opcode::Mul:               return os << "MUL";
        case Opcode::Div:               return os << "DIV";
        case Opcode::Mod:               return os << "MOD";
        case Opcode::Exp:               return os << "EXP";
        case Opcode::UnsafeAdd:         return os << "UNSAFE_ADD";
        case Opcode::UnsafeSub:         return os << "UNSAFE_SUB";
        case Opcode::UnsafeMul:         return os << "UNSAFE_MUL";
        case Opcode::UnsafeDiv:         return os << "UNSAFE_DIV";
        case Opcode::UnsafeMod:         return os << "UNSAFE_MOD";
        case Opcode::ListSubscript:     return os << "LIST_SUBSCRIPT";
        case Opcode::ListLength:        return os << "LIST_LENGTH";
        case Opcode::ListSlice:         return os << "LIST_SLICE";
        case Opcode::ListConcat:        return os << "LIST_CONCAT";
        case Opcode::ListReverse:       return os << "LIST_REVERSE";
        case Opcode::ListSort:          return os << "LIST_SORT";
        case Opcode::MakeZero:          return os << "MAKE_ZERO";
        case Opcode::Invoke:            return os << "INVOKE";
        case Opcode::LoadStatic:        return os << "LOAD_STATIC";
        case Opcode::LoadModule:        return os << "LOAD_MODULE";
        case Opcode::LoadFunction:      return os << "LOAD_FUNCTION";
        case Opcode::LoadFunction2:     return os << "LOAD_FUNCTION2";
        case Opcode::Cast:              return os << "CAST";
        case Opcode::Copy:              return os << "COPY";
        case Opcode::Drop:              return os << "DROP";
        case Opcode::Swap:              return os << "SWAP";
        case Opcode::Call0:             return os << "CALL0";
        case Opcode::Call1:             return os << "CALL1";
        case Opcode::Call:              return os << "CALL";
        case Opcode::TailCall0:         return os << "TAIL_CALL0";
        case Opcode::TailCall1:         return os << "TAIL_CALL1";
        case Opcode::TailCall:          return os << "TAIL_CALL";
        case Opcode::Execute:           return os << "EXECUTE";
        case Opcode::PushCleanup:       return os << "PUSH_CLEANUP";
        case Opcode::PopCleanup:        return os << "POP_CLEANUP";
        case Opcode::MakeClosure:       return os << "MAKE_CLOSURE";
        case Opcode::MakeList:          return os << "MAKE_LIST";
        case Opcode::SetBase:           return os << "SET_BASE";
        case Opcode::IncRef:            return os << "INC_REF";
        case Opcode::DecRef:            return os << "DEC_REF";
        case Opcode::IsIntrinsic:       return os << "IS_INTRINSIC";
        case Opcode::Jump:              return os << "JUMP";
        case Opcode::JumpIfNot:         return os << "JUMP_IF_NOT";
        case Opcode::Ret:               return os << "RET";
        case Opcode::Annotation:        return os << "(ANNOTATION)";
    }
    return os << "INVALID_" << static_cast<unsigned int>(v);
}


size_t Code::add_L1(Opcode opcode, size_t operand)
{
    const auto orig_ops = m_ops.size();
    add_opcode(opcode);
    leb128_encode(m_ops, operand);
    return m_ops.size() - orig_ops;
}


size_t Code::add_L2(Opcode opcode, size_t operand1, size_t operand2)
{
    const auto orig_ops = m_ops.size();
    add_opcode(opcode);
    leb128_encode(m_ops, operand1);
    leb128_encode(m_ops, operand2);
    return m_ops.size() - orig_ops;
}


bool Code::is_single_instruction(Opcode opcode) const
{
    if (m_ops.size() < 2 || Opcode(m_ops.front()) != opcode || Opcode(m_ops.back()) != Opcode::Ret)
        return false;
    if (opcode <= Opcode::A0Last)
        return m_ops.size() == 2;
    if (opcode <= Opcode::B1Last)
        return m_ops.size() == 3;
    if (opcode >= Opcode::L2Last)
        return false;

    // Skip one or two LEB128 operands without reading past the final RET.
    auto it = begin() + 1;
    const auto ret = end() - 1;
    for (int n = opcode <= Opcode::L1Last ? 1 : 2; n > 0; --n) {
        do {
            if (it == ret)
                return false;
        } while (*it++ & 0x80);
    }
    return it == ret;
}


} // namespace xci::script
