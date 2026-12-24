#!/usr/bin/env bash
# usage: ./mon.sh [udp_port] [pty_link]
# Ctrl-C to stop

PORT=${1:-9999}
LINK=${2:-/tmp/ttyPASSIVE}

# Obtain sudo credentials before starting
sudo -v || exit 1

echo "Starting socat..."
# Start socat in background
sudo socat -u UDP-RECV:$PORT PTY,raw,echo=0,link=$LINK &
SOCAT_PID=$!

# Clean up when script exits
cleanup()
{
  echo
  printf -- '--------------------------------------------------------------\n'
  echo "Stopping socat..."
  kill -TERM "$SOCAT_PID" 2>/dev/null
  wait "$SOCAT_PID" 2>/dev/null
  echo "Stopped."
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# Give socat a moment to create the PTY
sleep 1

printf -- '--------------------------------------------------------------\n'
printf '%-8s | %10s | %10s | %10s | %12s\n' time pty_bytes udp_recvq udp_rcvbuf udp_dropped
printf -- '--------------------------------------------------------------\n'

previous=""

while sleep 1; do

  pty=$(python3 - "$LINK" <<'PY'
import fcntl, os, struct, sys, termios
try:
    fd = os.open(sys.argv[1], os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    print(struct.unpack('i', fcntl.ioctl(fd, termios.FIONREAD, b'\0' * 4))[0])
    os.close(fd)
except OSError:
    print('n/a')
PY
)

  read -r q rb d < <(ss -uamn "sport = :$PORT" 2>/dev/null | awk '
      /^UNCONN|^ESTAB/ {q=$2}
      /skmem/ {
        match($0,/rb[0-9]+/)
        rb=substr($0,RSTART+2,RLENGTH-2)
        match($0,/,d[0-9]+/)
        d=substr($0,RSTART+2,RLENGTH-2)
      }
      END {
        print (q==""?"n/a":q), (rb==""?"n/a":rb), (d==""?"n/a":d)
      }')

  values="$pty $q $rb $d"
  timestamp=$(date +%T)

  if [[ "$values" != "$previous" ]]; then
    if [[ -n "$previous" ]]; then
      printf '\n'
    fi
    printf '%-8s | %10s | %10s | %10s | %12s' "$timestamp" "$pty" "$q" "$rb" "$d"
    previous="$values"
  else
    printf '\r%-8s' "$timestamp"
  fi

done