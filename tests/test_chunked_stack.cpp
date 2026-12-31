// test_chunked_stack.cpp created on 2019-12-21 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2019-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <catch2/catch_test_macros.hpp>

#include <xci/core/container/ChunkedStack.h>
#include <algorithm>
#include <concepts>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace xci::core;


static_assert(requires(ChunkedStack<int>& v, const ChunkedStack<int>& cv) {
    { v[0] } -> std::same_as<int&>;
    { cv[0] } -> std::same_as<const int&>;
    { v.back() } -> std::same_as<int&>;
    { cv.back() } -> std::same_as<const int&>;
    { v.top() } -> std::same_as<int&>;
    { cv.top() } -> std::same_as<const int&>;
});

using Stack = ChunkedStack<int>;
static_assert(std::forward_iterator<Stack::iterator>);
static_assert(std::forward_iterator<Stack::const_iterator>);
static_assert(std::same_as<std::iter_reference_t<Stack::iterator>, int&>);
static_assert(std::same_as<std::iter_reference_t<Stack::const_iterator>, const int&>);
static_assert(std::convertible_to<Stack::iterator, Stack::const_iterator>);
static_assert(!std::convertible_to<Stack::const_iterator, Stack::iterator>);
static_assert(std::sentinel_for<Stack::const_iterator, Stack::iterator>);


TEST_CASE( "ChunkedStack<int>", "[ChunkedStack]" )
{
    constexpr uint32_t init_cap = 10;
    ChunkedStack<int> stack(init_cap);

    stack.clear();  // clear empty stack -> NOOP
    CHECK(stack.empty());
    CHECK(stack.size() == 0);  // NOLINT: not same as empty()
    CHECK(stack.capacity() == init_cap);

    stack.emplace(-1);
    stack.push(-2);
    int x = -3;
    stack.push(x);
    CHECK(!stack.empty());
    CHECK(stack.size() == 3);
    CHECK(stack.capacity() == init_cap);

    stack.pop();
    stack.pop();
    stack.pop();
    CHECK(stack.empty());
    CHECK(stack.capacity() == init_cap);

    for (int i = 0; i < int(2*init_cap); ++i)
        stack.push(i);
    CHECK(stack.capacity() > init_cap);

    int expected = 0;
    for (int i : stack) {
        CHECK(i == expected);
        ++expected;
    }

    auto it = stack.begin();
    ++it;
    auto prev = it++;
    CHECK(*prev == 1);
    CHECK(*it == 2);

    // copy
    auto stack2 { stack };
    CHECK(stack2.capacity() == stack.size());
    CHECK(stack2.size() == stack.size());
    CHECK(stack2 == stack);

    stack.shrink_to_fit();
    CHECK(stack.size() == stack.capacity());
    stack.push(42);
    stack.shrink_to_fit();
    stack.shrink_to_fit();
    CHECK(stack.top() == 42);
    CHECK(stack.size() == stack.capacity());
    stack.pop();
    CHECK(stack.top() == 2*init_cap - 1);
}


TEST_CASE( "ChunkedStack<string>", "[ChunkedStack]" )
{
    constexpr uint32_t init_cap = 10;
    ChunkedStack<std::string> stack(init_cap);

    stack.clear();  // clear empty stack -> NOOP
    CHECK(stack.empty());
    CHECK(stack.size() == 0);  // NOLINT: not same as empty()
    CHECK(stack.capacity() == init_cap);

    stack.emplace("no small string optimization please");
    stack.push("bar");
    std::string x = "third";
    stack.push(x);
    CHECK(!stack.empty());
    CHECK(stack.size() == 3);
    CHECK(stack.capacity() == init_cap);

    auto it = stack.cbegin();
    ++it;
    auto prev = it++;
    CHECK(*prev == "bar");
    CHECK(it->length() == 5);
}


TEST_CASE( "ChunkedStack<struct>", "[ChunkedStack]" )
{
    struct TestT {
        std::string name;
        void* address = nullptr;

        explicit TestT(const char* name) : name(name) {}
    };
#ifdef __EMSCRIPTEN__
    static_assert(alignof(TestT) == 4);
#else
    static_assert(alignof(TestT) == 8);
#endif

    constexpr uint32_t init_cap = 10;
    ChunkedStack<TestT> stack(init_cap);

    stack.clear();  // clear empty stack -> NOOP
    CHECK(stack.empty());
    CHECK(stack.size() == 0);  // NOLINT: not same as empty()
    CHECK(stack.capacity() == init_cap);

    stack.emplace("no small string optimization please");
    stack.push(TestT{"bar"});
    TestT x{"third"};
    stack.push(x);
    CHECK(!stack.empty());
    CHECK(stack.size() == 3);
    CHECK(stack.capacity() == init_cap);

    auto it = stack.cbegin();
    ++it;
    auto prev = it++;
    CHECK(prev->name == "bar");
    CHECK(prev->address == nullptr);
    CHECK(it->name.length() == 5);
}


TEST_CASE( "Iterators", "[ChunkedStack]" )
{
    ChunkedStack<int> stack;
    CHECK(stack.begin() == stack.end());
    CHECK(stack.cbegin() == stack.cend());

    stack.push(1);
    CHECK(stack.begin() != stack.end());
    CHECK(stack.cbegin() != stack.cend());
    auto it = stack.begin();
    CHECK(++it == stack.end());
    auto cit = stack.cbegin();
    (void) cit++;
    CHECK(cit == stack.cend());
}


TEST_CASE( "Indexing across a bucket boundary", "[ChunkedStack]" )
{
    ChunkedStack<int> stack(2);
    stack.push(10);
    stack.push(20);
    stack.push(30);

    const auto& cstack = stack;
    CHECK(stack[0] == 10);
    CHECK(stack[1] == 20);
    CHECK(stack[2] == 30);
    CHECK(&stack[2] == &stack.top());
    CHECK(&cstack[2] == &cstack.top());
}


TEST_CASE( "Convert a stack iterator across a bucket boundary", "[ChunkedStack]" )
{
    Stack stack(2);
    stack.push(10);
    stack.push(20);
    stack.push(30);

    auto it = stack.begin();
    ++it;
    Stack::const_iterator cit = it;
    CHECK(cit == it);
    *it = 21;
    CHECK(*cit++ == 21);
    CHECK(it != cit);
    CHECK(++it == cit);
    CHECK(*cit == 30);
    CHECK(++cit == stack.end());
}


TEST_CASE( "Move", "[ChunkedStack]" )
{
    // the elements count references, to check that each is destroyed exactly once
    const auto item = std::make_shared<int>(42);
    using PtrStack = ChunkedStack<std::shared_ptr<int>>;
    auto fill = [&item](PtrStack& stack, size_t count) {
        for (size_t i = 0; i != count; ++i)
            stack.push(item);
    };
    auto check_content = [&item](const PtrStack& stack, size_t count) {
        CHECK(stack.empty() == (count == 0));
        CHECK(stack.size() == count);
        CHECK(size_t(std::distance(stack.begin(), stack.end())) == count);
        CHECK(std::all_of(stack.begin(), stack.end(), [&item](const auto& v) { return v == item; }));
    };

    // empty, single bucket, multiple buckets
    for (const size_t count : {0, 2, 7}) {
        CAPTURE(count);
        {
            PtrStack a(2);
            fill(a, count);
            const auto* first = count == 0 ? nullptr : &a[0];

            // move constructor
            PtrStack b(std::move(a));
            check_content(b, count);
            check_content(a, 0);  // NOLINT(bugprone-use-after-move)
            CHECK(item.use_count() == long(1 + count));
            if (first != nullptr)
                CHECK(&b[0] == first);  // references are stable

            // the moved-from stack is usable
            fill(a, 100);
            check_content(a, 100);

            // move assignment, the original content of the target is destroyed
            a = std::move(b);
            check_content(a, count);
            check_content(b, 0);  // NOLINT(bugprone-use-after-move)
            CHECK(item.use_count() == long(1 + count));
            if (first != nullptr)
                CHECK(&a[0] == first);
            fill(b, 100);
            check_content(b, 100);

            // self-assignment
            auto& ref = b;
            b = std::move(ref);
            check_content(b, 100);
        }
        CHECK(item.use_count() == 1);
    }
}


TEST_CASE( "Push to a stack with zero capacity", "[ChunkedStack]" )
{
    auto check_push = [](Stack& stack) {
        CHECK(stack.empty());
        CHECK(stack.capacity() == 0);
        CHECK(stack.begin() == stack.end());
        // fill multiple buckets
        constexpr int count = 100;
        for (int i = 0; i != count; ++i)
            stack.push(i);
        CHECK(stack.size() == count);
        CHECK(stack[0] == 0);
        CHECK(stack.top() == count - 1);
        int expected = 0;
        for (const int v : stack)
            CHECK(v == expected++);
        CHECK(expected == count);
        // back to empty
        while (!stack.empty())
            stack.pop();
        CHECK(stack.begin() == stack.end());
        stack.push(42);
        CHECK(std::distance(stack.begin(), stack.end()) == 1);
    };
    const Stack empty;
    SECTION("copy of an empty stack") {
        Stack stack(empty);
        check_push(stack);
    }
    SECTION("copy-assigned empty stack") {
        Stack stack;
        stack.push(1);
        stack = empty;
        check_push(stack);
    }
    SECTION("empty stack after shrink_to_fit") {
        Stack stack;
        stack.shrink_to_fit();
        check_push(stack);
    }
}


TEST_CASE( "Bucket growth", "[ChunkedStack]" )
{
    constexpr size_t max_bucket = Stack::max_bucket_capacity();

    // Push `count` items, return capacities of the added buckets
    auto push_and_get_buckets = [](Stack& stack, size_t count) {
        std::vector<size_t> buckets;
        size_t capacity = stack.capacity();
        for (size_t n = stack.size(); count != 0; ++n, --count) {
            stack.push(0);
            if (n == capacity) {  // the last bucket was full
                buckets.push_back(stack.capacity() - capacity);
                capacity = stack.capacity();
            }
        }
        return buckets;
    };

    SECTION("start small, grow to the maximum") {
        Stack stack;
        CHECK(stack.capacity() < 100);
        const auto buckets = push_and_get_buckets(stack, 4 * max_bucket);
        CHECK(std::is_sorted(buckets.begin(), buckets.end()));
        CHECK(buckets.back() == max_bucket);
        CHECK(std::count(buckets.begin(), buckets.end(), max_bucket) >= 3);
    }

    SECTION("start with the maximum") {
        Stack stack(max_bucket);
        CHECK(stack.capacity() == max_bucket);
        CHECK(push_and_get_buckets(stack, max_bucket).empty());
        CHECK(push_and_get_buckets(stack, max_bucket + 1) == std::vector{max_bucket, max_bucket});
        CHECK(stack.size() == 2 * max_bucket + 1);
        // the first bucket is kept
        while (!stack.empty())
            stack.pop();
        CHECK(stack.capacity() == max_bucket);
    }
}
