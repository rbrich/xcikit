Always:

* If you're going to implement a workaround because the requested feature doesn't fit the architecture, ask the user first. Especially if you see a simpler alternative that would fit the architecture better.
* Update copyright line of modified files to end with current year (e.g. `// Copyright 2021-2026`). Do not add Copyright comment to existing files where it isn't already present.
* Comments are part of the code. Respect them, update them if they're outdated, and persist them when refactoring.

C++ code style:

* When adding a function to a header file, write also a docstring in doxygen's C++ style (`///`, `\param` etc.)
* Consistent braces: If one branch of an if-else statement has braces, other branches have them also.
* Use raw string literals if the string contains more than one quote (e.g. `"single \" "`, `R"("multiple quotes")"`)
* Don't use functions reported by Clang-Tidy bugprone-unsafe-functions: `std::rewind`

Guidelines by component:

* `src/xci/script`
  * [development.md](docs/script/development.md) - instructions on how to test and debug script fragments
  * [syntax.adoc](docs/script/syntax.adoc) - general overview of Fire script syntax and semantics
  * [compiler.adoc](docs/script/compiler.adoc) - details about compiler internals
  * [machine.adoc](docs/script/machine.adoc) - details about VM and bytecode execution 
