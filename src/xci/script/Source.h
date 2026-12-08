// Source.h created on 2019-12-25 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019–2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#ifndef XCI_SCRIPT_SOURCE_H
#define XCI_SCRIPT_SOURCE_H

#include "NameId.h"
#include <vector>
#include <string>
#include <cstdint>
#include <ostream>

namespace xci::script {

using SourceId = uint32_t;
class SourceManager;


// Source location
// Offset into source code, used to print error context
struct SourceLocation {
    const SourceManager* source_manager = nullptr;
    SourceId source_id = 0;     // 0 = unknown
    unsigned line = 0;          // 1-based, 0 = invalid
    unsigned column = 0;        // 1-based, 0 = invalid
    unsigned offset = 0;        // 0-based offset in file

    template <typename Input, typename Position>
    void load(const Input &in, const Position& pos) {
        // in.direct_source() is SourceRef (see below)
        source_manager = &in.direct_source().source_manager;
        source_id = in.direct_source().source_id;
        line = (unsigned) pos.line;
        column = (unsigned) pos.column;
        offset = (unsigned) pos.count;
    }

    std::string_view source_name() const;
    std::string_view source_line() const;

    explicit operator bool() const { return source_id != 0; }
};


class Source {
public:
    Source(NameId name, std::string&& content)
        : m_name(name), m_content(std::move(content)) {}

    NameId name() const { return m_name; }
    const char* data() const { return m_content.data(); }
    size_t size() const { return m_content.size(); }

private:
    NameId m_name;
    std::string m_content;
};


class SourceManager {
public:
    SourceId add_source(std::string_view name, std::string content)
        { return add_source(intern(name), std::move(content)); }
    SourceId add_source(NameId name, std::string content);
    const Source& get_source(SourceId id) const;

private:
    std::vector<Source> m_sources;  // SourceId - 1 => index
};


struct SourceRef {
    const SourceManager& source_manager;
    SourceId source_id = 0;

    const Source& source() const { return source_manager.get_source(source_id); }

    // Stream output required for tao::pegtl::position_with_source
    friend std::ostream& operator<<(std::ostream& os, const SourceRef& ref) {
        return os << ref.source().name().str();
    }
};


} // namespace xci::script

#endif // include guard
