# Tasks to do later

Not to be picked automatically by agents.\
Each second level title is a single task.

## Vfs.cpp - replace `<strstream>` with `<spanstream>`

The proposal was accepted and `std::spanstream` is part of C++23, in the `<spanstream>` header. The relevant paper is [P0448R4](https://wg21.link/P0448R4), adopted in June 2021; it adds span-backed stream types such as `std::ispanstream` and `std::ospanstream`.

It is a suitable standard replacement for the non-owning-buffer use of `std::istrstream`, though the project currently targets C++20, so using it requires C++23 mode and a standard library that implements it.

Compiler / stdlib requirement:

* **GCC 13** with `-std=c++23` and its `libstdc++`
* **Clang**  only with `libstdc++`, `libc++` doesn't implement it yet https://github.com/llvm/llvm-project/issues/105145
* VC STL support starts at **19.31**, shipped with **Visual Studio 2022 17.1**

Feature-test availability with `__cpp_lib_spanstream >= 202106L` after including `<version>`.

Possible solution: Keep std::istrstream for libc++, replace for others.


## [Script] Operator for struct member access, subscript as []

Both of these call `lt` from std (operator '<'):

```
row = (lt=42); row.lt
row = (lt=42); lt row
```

There is no way to override.

The `!` binary operator could enforce struct member access:

```
row = (lt=42); row!lt
row = (lt=42); row ! lt
```

The `!` is currently used as Subscript. That could instead use the more common `[]`, if grammar allows:

```
a = [1,2,3]
a[1]   // subscript
f [1]  // calls function f with list `[1]` as argument
f([1]) // safely call, without depending on space as a call operator
```

The space is the difference. Should be acceptable.

This would also allow syntax for Pythonic slice:

```
l[1:5:2]
l[1:]
l[:1]
l[::-1]
```

The question is, if the member access should be exclusively via `!` or still allow `.` that is common
in other languages.


## [Script] Parser: Maintain a line index

Store the byte offsets of line beginnings in `Source`.

```
std::vector<uint32_t> m_line_offsets = {0};
```

Populate it during lexing or lazily upon the first diagnostic.

```
for (uint32_t i = 0; i < src.size(); ++i) {
    if (src.data()[i] == '\n')
        m_line_offsets.push_back(i + 1);
}
```

Then resolve positions using binary search.

```
auto it = std::ranges::upper_bound(m_line_offsets, offset);
auto line = it - m_line_offsets.begin();
auto column = offset - *std::prev(it) + 1;
```

The line index becomes useful especially for IDE integration, multiple diagnostics, debugging and stack traces.


## [Script] Intern strings

The Lexer can intern string literals, Value can point to interned strings (it's read-only anyway).
The literal content is currently stored as `std::string` and copied to Value. Intern into a string pool,
either the NameId one, or a new one (probably don't want to share pool with identifiers).

Runtime strings can be interned too (performance hit?).
