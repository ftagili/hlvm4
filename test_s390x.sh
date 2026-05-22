#!/usr/bin/env sh
set -eu

CC_BIN="${CC:-gcc}"
NQP_BIN="${NQP:-nqp}"
MOAR_BIN="${MOAR:-moar}"
VM_TOOL="${1:-../task1_v6/hlvm_moar6}"
N="${2:-7}"

mkdir -p output

"$CC_BIN" -std=c11 -O2 -Wall -Wextra -pedantic -fPIC -shared \
  vmapi/m6bridge.c -o vmapi/libm6bridge.so -ldl

SRC="output/generated_${N}.src"
NQP_FILE="output/generated_${N}.nqp"
JSON_FILE="output/generated_${N}.json"
MOARVM_FILE="output/generated_${N}.moarvm"

sed "s/{{N}}/${N}/g" templates/math_program.src.in > "$SRC"
"$VM_TOOL" emit-nqp "$SRC" "$NQP_FILE" --json "$JSON_FILE"
"$NQP_BIN" --setting=NULL --no-regex-lib --target=mbc --output="$MOARVM_FILE" "$NQP_FILE"

if command -v lua >/dev/null 2>&1; then
  lua app.lua "$N" "$MOARVM_FILE" > output/lua_task4.out
elif command -v luajit >/dev/null 2>&1; then
  luajit app.lua "$N" "$MOARVM_FILE" > output/lua_task4.out
else
  echo "Lua/LuaJIT not found; runtime test cannot be executed."
  exit 2
fi

EXPECTED=$((N * 3 + 1))
grep -q "^mode=embedded-moarvm-abi$" output/lua_task4.out
grep -q "^same_vm_instance=yes$" output/lua_task4.out
grep -q "^triple_plus_one_return=${EXPECTED}$" output/lua_task4.out
grep -q "^print_int_return=0$" output/lua_task4.out
grep -q "^print_int_output=${EXPECTED}$" output/lua_task4.out
grep -q "^expected_triple_plus_one=${EXPECTED}$" output/lua_task4.out

echo "task4_v9 embedded MoarVM tests: OK"
