// Source.cpp created on 2021-04-18 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2021-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include "Source.h"
#include <algorithm>
#include <cassert>

namespace xci::script {


const Source& SourceManager::get_source(SourceId id) const
{
    assert(id > 0 && id <= m_sources.size());
    return m_sources[id - 1];
}


SourceId SourceManager::add_source(NameId name, std::string content)
{
    m_sources.emplace_back(name, std::move(content));
    return (SourceId) m_sources.size();
}


std::string_view SourceLocation::source_name() const
{
    if (source_id == 0)
        return "<no-source-file>";
    assert(source_manager != nullptr);
    return source_manager->get_source(source_id).name().view();
}


SourceLocation::Position SourceLocation::position() const
{
    if (!*this)
        return {};
    const std::string_view text = source_manager->get_source(source_id).view();
    assert(offset <= text.size());
    const auto prefix = text.substr(0, offset);
    const auto newline = prefix.rfind('\n');
    const size_t start = newline == std::string_view::npos ? 0 : newline + 1;
    auto line = text.substr(start, text.find('\n', offset) - start);
    if (line.ends_with('\r'))
        line.remove_suffix(1);
    return {size_t(std::ranges::count(prefix, '\n')) + 1, offset - start + 1, line};
}


} // namespace xci::script
