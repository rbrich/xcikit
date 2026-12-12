Always:

* Update copyright line of modified files to end with current year (e.g. `// Copyright 2021–2026`).
* Comments are part of the code. Respect them, update them if they're outdated, and persist them when refactoring.

C++ code style:

* When adding a function to a header file, write also a docstring in doxygen's C++ style (with `///` and `\param`)
* Consistent braces: If one branch of an if-else statement has braces, other branches have them also.
* Use raw string literals if the string contains more than one quote (e.g. `"single \" "`, `R"("multiple quotes")"`)

Guidelines by component:

* `src/xci/script` - Read [guidelines](docs/script/development.md) for instructions on how to test and debug script fragments
