// test_indexed_map.cpp created on 2020-03-01 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <catch2/catch_test_macros.hpp>

#include <xci/core/container/IndexedMap.h>
#include <array>
#include <concepts>
#include <iterator>
#include <string>

using namespace xci::core;


static_assert(requires(IndexedMap<int>& v, const IndexedMap<int>& cv, IndexedMap<int>::WeakIndex weak) {
    { v[0] } -> std::same_as<int&>;
    { cv[0] } -> std::same_as<const int&>;
    { v.get(weak) } -> std::same_as<int*>;
    { cv.get(weak) } -> std::same_as<const int*>;
});

using Map = IndexedMap<int>;
static_assert(std::forward_iterator<Map::iterator>);
static_assert(std::forward_iterator<Map::const_iterator>);
static_assert(std::same_as<std::iter_reference_t<Map::iterator>, int&>);
static_assert(std::same_as<std::iter_reference_t<Map::const_iterator>, const int&>);
static_assert(std::convertible_to<Map::iterator, Map::const_iterator>);
static_assert(!std::convertible_to<Map::const_iterator, Map::iterator>);
static_assert(std::sentinel_for<Map::const_iterator, Map::iterator>);


TEST_CASE( "Sparse indexed map", "[IndexedMap]" )
{
    IndexedMap<std::string> map;

    CHECK(map.empty());
    CHECK(map.size() == 0);  // NOLINT
    CHECK(map.capacity() == 0);

    auto idx1 = map.emplace("no small string optimization please");
    map.add("foo");
    std::string x {"bar"};
    auto idx3 = map.add(x);
    CHECK(!map.empty());
    CHECK(map.size() == 3);
    CHECK(map.capacity() == 64);
    CHECK(map[idx3.index] == x);

    auto it = map.cbegin();
    auto prev = it++;
    CHECK(prev == map.cbegin());
    ++it;
    CHECK(*it == x);
    ++it;
    CHECK(it == map.cend());

    CHECK(map.remove(idx1));
    CHECK(map.size() == 2);
    CHECK(!map.remove(idx1)); // already removed
    CHECK(map.size() == 2);

    auto idx1b = map.emplace("hello");
    CHECK(idx1.index == idx1b.index);
    CHECK(idx1.tenant != idx1b.tenant);
    CHECK(!map.remove(idx1)); // invalid weak index
    CHECK(map.size() == 3);

    // Moving invalidates (clears) original map
    IndexedMap<std::string> map2 = std::move(map);
    CHECK(map.empty());  // NOLINT
    CHECK(map.capacity() == 0);  // NOLINT
    CHECK(map2.size() == 3);

    map2.clear();
    CHECK(map2.empty());
    CHECK(map2.capacity() == 0);
}


TEST_CASE( "Walk indexed map", "[IndexedMap]" )
{
    IndexedMap<std::string> map;
    for (auto i = 0; i != 300; ++i) {
        map.add(std::to_string(i));
    }
    size_t i = 0;
    for (const auto& item : map) {
        CHECK(item == std::to_string(i));
        ++i;
    }
    const IndexedMap<std::string>& c_map = map;
    i = 0;
    for (const auto& item : c_map) {
        CHECK(item == std::to_string(i));
        ++i;
    }
}


TEST_CASE( "Reuse a slot removed from a full chunk", "[IndexedMap]" )
{
    Map map;
    auto first = map.emplace(0);
    const auto capacity = map.capacity();
    while (map.size() < capacity)
        map.emplace(1);

    SECTION( "Remove by index" ) {
        map.remove(first.index);
    }
    SECTION( "Remove by weak index" ) {
        REQUIRE(map.remove(first));
    }

    CHECK(map.size() == capacity - 1);
    auto replacement = map.emplace(2);
    CHECK(replacement.index == first.index);
    CHECK(replacement.tenant != first.tenant);
    CHECK(map.capacity() == capacity);
    CHECK(map.size() == capacity);
    CHECK_FALSE(map.remove(first));
    CHECK(map.size() == capacity);
}


TEST_CASE( "Remove a nonzero slot and empty the map", "[IndexedMap]" )
{
    Map map;
    auto first = map.emplace(10);
    auto second = map.emplace(20);
    map.remove(second.index);
    CHECK(map.size() == 1);
    CHECK(map.get(second) == nullptr);
    CHECK_FALSE(map.remove(second));
    CHECK_FALSE(map.remove(Map::not_found));
    CHECK(map.size() == 1);
    REQUIRE(map.remove(first));
    CHECK(map.empty());
    CHECK_FALSE(map.remove(first));
    CHECK(map.empty());
}


TEST_CASE( "Weak lookup after slot reuse", "[IndexedMap]" )
{
    IndexedMap<int> map;
    const auto& cmap = map;
    auto first = map.emplace(10);
    auto second = map.emplace(20);
    CHECK(map.get(first) == &map[first.index]);
    CHECK(cmap.get(second) == &cmap[second.index]);
    REQUIRE(map.remove(first));
    CHECK(cmap.get(first) == nullptr);
    auto replacement = map.emplace(30);
    REQUIRE(replacement.index == first.index);
    CHECK(map.get(first) == nullptr);
    CHECK(cmap.get(replacement) == &cmap[replacement.index]);
}


TEST_CASE( "Convert a sparse map iterator", "[IndexedMap]" )
{
    Map map;
    map.emplace(10);
    auto gap = map.emplace(20);
    auto last = map.emplace(30);
    REQUIRE(map.remove(gap));

    auto it = map.begin();
    Map::const_iterator cit = it;
    CHECK(cit == it);
    *it = 11;
    CHECK(*cit == 11);
    ++it;
    CHECK(it != cit);
    ++cit;
    CHECK(it == cit);
    CHECK(cit.weak_index() == last);
    CHECK(++cit == map.end());
}


TEST_CASE( "Skip empty chunks after the last occupied bit", "[IndexedMap]" )
{
    Map map;
    std::array<Map::WeakIndex, 130> slots;
    for (size_t i = 0; i < slots.size(); ++i)
        slots[i] = map.emplace(int(i));

    // Keep only the last slot of the first chunk and the second slot of the third.
    for (size_t i = 0; i < slots.size(); ++i) {
        if (i != 63 && i != 129)
            REQUIRE(map.remove(slots[i]));
    }

    auto it = map.begin();
    REQUIRE(it != map.end());
    CHECK(it.index() == 63);
    REQUIRE(++it != map.end());
    CHECK(it.index() == 129);
    CHECK(++it == map.end());

    REQUIRE(map.remove(slots[63]));
    REQUIRE(map.cbegin() != map.cend());
    CHECK(map.cbegin().index() == 129);
    REQUIRE(map.remove(slots[129]));
    CHECK(map.cbegin() == map.cend());
}


TEST_CASE( "Destroy occupied slots exactly once", "[IndexedMap]" )
{
    struct Tracked {
        int& count;
        ~Tracked() { ++count; }
    };

    std::array<int, 65> destroyed{};
    {
        IndexedMap<Tracked> map;
        std::array<IndexedMap<Tracked>::WeakIndex, 65> slots;
        for (size_t i = 0; i < slots.size(); ++i)
            slots[i] = map.emplace(destroyed[i]);

        // Leave slots 0 and 63 occupied and the second chunk empty.
        for (size_t i = 1; i < slots.size(); ++i) {
            if (i != 63)
                REQUIRE(map.remove(slots[i]));
        }
    }

    for (const int count : destroyed)
        CHECK(count == 1);
}
