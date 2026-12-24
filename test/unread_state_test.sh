#!/bin/sh
# Compile and run the start-up state host test; unresolved AqualinkD symbols are never called by it.
set -e
cd "$(dirname "$0")/.."
BIN=$(mktemp "${TMPDIR:-/tmp}/unread_state_test.XXXXXX")
trap 'rm -f "$BIN"' EXIT
if [ "$(uname)" = Darwin ]; then UNRESOLVED=-Wl,-undefined,dynamic_lookup; else UNRESOLVED="-no-pie -Wl,--unresolved-symbols=ignore-all"; fi
cc -w -Isource -Isource/mongoose -DAQ_RS16 -DAQ_PDA -DAQ_ONETOUCH -DAQ_IAQTOUCH \
   $UNRESOLVED -o "$BIN" test/unread_state_test.c source/aq_panel.c source/allbutton.c -lpthread
"$BIN"
