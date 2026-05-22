# HLVM task 4, variant 9

The Lua application calls subroutines compiled for MoarVM.

Important defense point: the application logic is in `app.lua`. The source
template no longer computes `triple_plus_one(N)` in its own `main`; it contains
the exported subroutines plus a small numeric ABI dispatcher used by the bridge.
`app.lua` opens one bridge session, imports both functions, and calls them
through the same embedded MoarVM instance.

## Files

- `templates/math_program.src.in` - `triple_plus_one`, `print_int`, and ABI dispatch.
- `vmapi/m6bridge.c` - Lua/LuaJIT bridge around an embedded MoarVM instance.
- `app.lua` - high-level Lua application.
- `test_s390x.sh` - full build and runtime smoke test.

## Run on s390x

```bash
cd task4_v9_lua
make clean
make bridge-so
sh ./test_s390x.sh ../task1_v6/hlvm_moar6
cat output/lua_task4.out
```

For an interactive defense-friendly run you can also launch Lua directly and let
it build the bytecode itself:

```bash
lua app.lua 7 ../task1_v6/hlvm_moar6
```

If you want to inspect the raw generated `.moarvm` program itself, it is now an
ABI dispatcher and therefore expects two integers on stdin: operation id and
argument. For example:

```bash
printf '1 7\n' | moar output/generated_7.moarvm
printf '2 22\n' | moar output/generated_7.moarvm
```

Expected output contains:

```text
mode=embedded-moarvm-abi
same_vm_instance=yes
triple_plus_one_return=22
print_int_return=0
print_int_output=22
expected_triple_plus_one=22
```
