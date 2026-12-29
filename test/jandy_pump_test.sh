#!/bin/sh
# Compile and run the Jandy pump host test; unresolved AqualinkD symbols are never called by it.
set -e
cd "$(dirname "$0")/.."
BIN=$(mktemp "${TMPDIR:-/tmp}/jandy_pump_test.XXXXXX")
trap 'rm -f "$BIN"' EXIT
if [ "$(uname)" = Darwin ]; then UNRESOLVED=-Wl,-undefined,dynamic_lookup; else UNRESOLVED="-no-pie -Wl,--unresolved-symbols=ignore-all"; fi
cc -w -Isource -Isource/mongoose -DAQ_RS16 -DAQ_PDA -DAQ_ONETOUCH -DAQ_IAQTOUCH -DAQ_MANAGER \
   $UNRESOLVED -o "$BIN" test/jandy_pump_test.c source/devices_jandy.c source/allbutton.c -lpthread
"$BIN"
