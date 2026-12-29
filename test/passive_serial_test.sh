#!/bin/sh
# Compile and run the passive serial port host test; unresolved AqualinkD symbols are never called by it. Linux only, as aq_serial.c is.
set -e
cd "$(dirname "$0")/.."
BIN=$(mktemp "${TMPDIR:-/tmp}/passive_serial_test.XXXXXX")
trap 'rm -f "$BIN"' EXIT
UNRESOLVED="-no-pie -Wl,--unresolved-symbols=ignore-all"
cc -w -DINJECT_PASSIVE_SERIAL_PORT -Isource -Isource/mongoose -DAQ_RS16 -DAQ_PDA -DAQ_ONETOUCH -DAQ_IAQTOUCH -DAQ_MANAGER \
   $UNRESOLVED -o "$BIN" test/passive_serial_test.c -lpthread
"$BIN"
