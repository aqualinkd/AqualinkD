#!/usr/bin/env bash
# usage: ./mon.sh [udp_port] [pty_link]      Ctrl-C to stop
PORT=${1:-9999}; LINK=${2:-/tmp/ttyPASSIVE}
printf '%-8s %10s %10s %10s %12s\n' time pty_bytes udp_recvq udp_rcvbuf udp_dropped
while sleep 1; do
  pty=$(python3 - "$LINK" <<'PY'
import fcntl, os, struct, sys, termios
try:
    fd = os.open(sys.argv[1], os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    print(struct.unpack('i', fcntl.ioctl(fd, termios.FIONREAD, b'\0' * 4))[0])
except OSError:
    print('n/a')
PY
)
  read -r q rb d < <(ss -uamn "sport = :$PORT" 2>/dev/null | awk '
      /^UNCONN|^ESTAB/ {q=$2}
      /skmem/ { match($0,/rb[0-9]+/); rb=substr($0,RSTART+2,RLENGTH-2); match($0,/,d[0-9]+/); d=substr($0,RSTART+2,RLENGTH-2) }
      END { print (q==""?"n/a":q), (rb==""?"n/a":rb), (d==""?"n/a":d) }')
  printf '%-8s %10s %10s %10s %12s\n' "$(date +%T)" "$pty" "$q" "$rb" "$d"
done