## Building and running tests and `fire` tool

CMake build targets are `fire`, `test_script`.

Binary location inside build directory (`cmake-build-*` and `build/*`):

* `fire` is `tools/fire_script/fire`
* `test_script` is `tests/test_script`

## Test suite

Build `test_script` and run it to check if new code broke something.
Add test cases for new code to `test_script.cpp`.

## Fixing or modifying the compiler

Build and run `fire -e "EXPR"`, where `EXPR` is a minimal fragment of the script to test new feature or reproduce a bug.
To further debug the compilation result, add flags for additional output:

* `-t` for "Processed AST". Use to understand how the code translates to AST nodes and how the compiler walks through them in each compilation pass.
* `-s` for "Symbol table" and "Scope trees". Use to analyze generated symbols (the #N is Symbol's index) and lexical scopes (function # points to Module content)
* `-m` for "Module content". Review generated functions and their specializations, type classes, instances.
* `-b` for  "Bytecode trace". Use to understand the bytecode that was generated and how it runs.
* `-h` for help on other output options with more details, like `-r` (raw AST), -M`, `-T`, `-B` (3 variations of detailed module content).
* `-v` enables debug logging output.

For samples that use `interpret` instead of `interpret_std` in `test_script.cpp`, you can add `--no-std` to minimize debug output.

To further **minimize the scope**, add `-p PASS_LIST`, e.g. `-p resolve_spec`, to stop after the named pass.
It still brings in some previous passes on which it depends. No bytecode will be generated, so `-b` won't work in this case.

Another alternative is **REPL mode** - just leave out the `-e` parameter.
The AST and bytecode dumping still works, it will be printed for each evaluated input.
Note that each input creates new module, which is then imported by next input. This can uncover bugs that are not seen in single-input `-e` expressions.
