# Tasks to do later

Not to be picked automatically by agents.\
If given a task from this file, do not edit it here, write your plans and reports to `tasks/` subdirectory.\
Do not remove finished task from this file, it's up to the user to decide if it should be removed.\
Each second level title is a single task, third level are subtasks.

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

### Alternative for Subscript operator []

Alternatively, both `l[1]` and `l [1]` would be accepted and equivalent.
It would be primarily list subscription, with calling `l` with arg `[1]` as a default fallback,
if class Subscript has no instance for `l`.

This approach would also require generalized slices and ranges:

`[1:6:2]` (and all other splicing variations) would be parsed into Slice type in the AST.
Both subscript and ordinary functions could receive a Slice argument.
Slice can be inspected for its fields (start, end, step), or cast to a list type to evaluate it as a range:

```
[1:6:2]:[Int] == [1,3,5]
[1,2,3,4,5][1:6:2] == [1,3,5] 
```

`l[1]` would be a subscription with Int argument (list of one item unwrapped).

All three methods of Subscript would fall back to a function call:
```
class Subscript T U R {
    subscript : (T, U) -> R
}

// f [1:6:2]
instance<T, R> Subscript T Slice R {
    subscript = fun (l,slice) { l slice }
}

// f [1,2,3] (might avoid this overload, see below)
instance<T, E, R> Subscript T [E] R {
    subscript = fun (l,list) { l list }
}

// f [1]
instance<T, E, R> Subscript T E R {
    subscript = fun (l,elem) { l [elem] }
}
```

Or to simplify, multi-item list literal would always lead directly to call.
Only `[1]`, `["abc"]` (single item) and `[1:6:2]` (slice) would lead to Subscript,
with default fallback to call. To subscribe with a list, one would have to write
`l[[1,2,3]]`, which is probably more intuitive.

### Ranges

Another special list literal to describe a range. May be lazily evaluated,
but when first accessed, it will unwrap into an ordinary list.

`[1..5, 8, 10..15]`

It could translate directly to instructions to build the list.
Internally, it might be stored as something like:
`[Range(1,5), Range(8), Range(10,15)]`

Or even make such representation visible in the language until cast to `[Int]`.
Again, could be used for Subscript as another overload `[Range]`.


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


## [Script] Adversarial testing

Try to break the compiler and the runtime with handwritten script samples.
The goal is to find and report bugs, not to fix them.

Sources of inspiration: `test_script.cpp`, `syntax.adoc` and the compiler sources
(`src/xci/script`). Don't just repeat existing tests:

* Combine features that are not tested together (e.g. generics + closures + structs).
* Try edge cases: empty, nested, recursive, shadowed, numeric limits, malformed input.
* Write small but nontrivial programs (well-known algorithms and patterns).
* Multi-module code can be tested in REPL mode (`fire --repl-batch`),
  where each input line is a new module, importing previous line's module.

Use a debug build with `BUILD_WITH_ASAN` and `BUILD_WITH_UBSAN`
(reuse an existing build directory if there is one).
Limit time, memory and output size of each sample (`ulimit -v` doesn't work with ASAN):

    ASAN_OPTIONS=hard_rss_limit_mb=2000 timeout 20 fire -e "..." 2>&1 | head -c 20000

Check the output for `runtime error:` (UBSAN), it doesn't have to change the exit code.
See `docs/script/development.md` for debugging options.
To measure how long a script runs, use MinSizeRel or Release build.

Categorize findings:

* C1: **Crash or hang** - failed assert, sanitizer report, memory corruption,
  endless compilation, runaway memory use. A clean error (e.g. `StackOverflow`
  on infinite recursion) is not a crash.

* C2: **Wrong result** - the code runs, but the resolved type or the value is wrong,
  and it's not a documented special case.

* C3: **Valid code rejected** - code that should work according to the documentation,
  or by analogy with similar working code, fails to compile or run.

* C4: **Invalid code accepted** - code that should be an error compiles.

* C5: **Bad diagnostics** - the code is correctly rejected, but the error is misleading
  or points to a wrong location.

* C6: **Bad complexity** - compilation or runtime scales worse than expected for
  the algorithm. A constant factor slowdown is expected, don't report it.
  Show timings for several input sizes.

* C7: **Hard to express** - a well-known pattern or algorithm is impossible or very
  awkward to write. Include the best workaround found.

If the documentation and the implementation disagree and it's not clear which one
is right, report it as a question.

Skip known issues: `FIXME` / "not implemented" in `test_script.cpp`, documented
limitations, module serialization.

Write findings to `tasks/script-testing.md`, grouped by category. For each one:
minimal reproducer (`fire -e "..."` or `fire --repl-batch "..."`),
expected vs. actual result, and suspected cause if known.
Merge findings with the same root cause.
Note the tested commit, and list the covered areas, including those without findings.

Look for the more serious categories (C1 to C4) first. Stop when you have 10 unique findings
in C1 to C4, or when every section of `syntax.adoc` and `test_script.cpp` has been covered.
