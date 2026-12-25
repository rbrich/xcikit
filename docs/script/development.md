## Building and running tests and `fire` tool

CMake build targets are `fire`, `test_script`.

Binary location inside build directory (`cmake-build-*` and `build/*`):

* `fire` is `tools/fire_script/fire`
* `test_script` is `tests/test_script`

## Test suite

Build `test_script` and run it to check if new code broke something.
Add test cases for new code to `test_script.cpp`.

Running the whole suite in one process is fast enough in most builds.
If you split it into parallel shards, **all shards must use the same test order**.
Catch2 shuffles the tests by default, with a different seed in each process,
so the shards would overlap and silently skip some tests, while still reporting "All tests passed".
Use `--order decl` (or the same `--rng-seed` for all shards):

```shell
for i in 0 1 2 3; do
    ./test_script --order decl --shard-count 4 --shard-index $i > shard$i.log 2>&1 &
done; wait
tail -n3 shard?.log
```

Check that the numbers of test cases add up to the total reported by `./test_script --list-tests`.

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

The REPL can be scripted in **batch mode**. It's used automatically when the standard input or output is not a terminal,
or explicitly with `--repl-batch EXPR` (`-` reads stdin). Use `--repl-batch -` to force the batch mode
in scripts that run in a pseudo-terminal (e.g. `docker run -t`, `script`):

```bash
printf 'x = 41\nf = fun a {a + 1}\nf x\n' | fire --echo
fire --echo --repl-batch $'x = 41\nf = fun a {a + 1}\nf x'
```

* Each line is a separate input, unclosed brackets continue on the next line.
* Only the results are printed by default. Add `--echo` to print also the prompts and the input, which makes the output easier to follow.
* An error doesn't stop the evaluation, the following inputs are still evaluated. The exit code is 1 if any of the inputs failed.
* Control commands (e.g. `.dm`, `.q`) work the same as in the interactive REPL.

## Module serialization

The serialization (save/load) is incomplete, do not bother much with it.
Breaking compatibility of the binary data doesn't matter (yet).
Still, it has to compile, so changing members that are serialized requires updating the serialization.
Ask before doing such changes. Adding new members and skipping them in serialization is fine, no need to ask in that case.

Checking serialization with [`dati` tool](../../tools/data_inspect/README.md):

```shell
# generate some.firm (binary module) + schema of firm format
fire -o some.firm --output-schema firm.schema -c examples/script/some.fire
# inspect the schema
dati firm.schema
# inspect some.firm, using firm.schema
dati -s firm.schema some.firm
# load and run the binary module (currently broken)
fire some.firm
```

Testing serialization of new compiler objects:
* Create sample file with affected code
* Run it directly: `fire sample.fire`
* Test serialization: `fire -c sample.fire -o sample.firm`
* Test deserialization: `fire sample.firm`

The binary format itself is documented in [binary_format.md](../data/binary_format.md).

In save/load methods, the `ar(...)` calls have to be paired (called on the same members in the same order).
Otherwise, an explicit numeric key would have to be provided after skipping a field.
By default (when not provided in `ar(...)` calls), the numeric key is auto-incremented. 
The field name is not used in the binary format, only in schema and in textual format.
When deserializing the binary format, fields are matched only by numeric key, not by name.
