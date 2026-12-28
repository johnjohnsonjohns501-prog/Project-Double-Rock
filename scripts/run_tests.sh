#!/usr/bin/env bash
# Build and run the host tests of all modules. Needs make and a C++17 compiler.
set -u
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
LOGS="$ROOT/build-packaging/test-logs"
mkdir -p "$LOGS"
modules=(compiler/dol compiler/memory compiler/ppc runtime/cnt runtime/ios runtime/gx runtime/audio runtime/native)
status=0
pids=()
for module in "${modules[@]}"; do
    make -C "$ROOT/$module" test > "$LOGS/${module//\//-}.log" 2>&1 &
    pids+=($!)
done
for i in "${!modules[@]}"; do
    if wait "${pids[$i]}"; then echo "passed  ${modules[$i]}"
    else echo "FAILED  ${modules[$i]}  see $LOGS/${modules[$i]//\//-}.log"; status=1; fi
done
# The two-player link: loss, delay and a slower partner, and the party around it.
net="$ROOT/runtime/net"
for name in coop_link party; do
    if g++ -std=c++17 -O2 -I"$net/include" "$net/tests/${name}_test.cpp" "$net"/src/*.cpp -lpthread \
        -o "$LOGS/$name" > "$LOGS/net-$name.log" 2>&1 && "$LOGS/$name" >> "$LOGS/net-$name.log" 2>&1
    then echo "passed  runtime/net $name"
    else echo "FAILED  runtime/net $name  see $LOGS/net-$name.log"; status=1; fi
done
exit $status
