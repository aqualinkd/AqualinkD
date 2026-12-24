#!/usr/bin/env bash
set -euo pipefail

PREFIX="${WINEPREFIX:-$HOME/.wine}"
CFG="${NETIO_CFG_UNIX:-$PREFIX/drive_c/netio_cfg.txt}"
TMP="${CFG}.tmp.$$"

usage() {
  cat <<'EOF'
Usage: netio-ctl.sh [-h|--help] {on|off|toggle|status} [filter]
       netio-ctl.sh udp {HOST:PORT|off}

Controls live logging and the UDP frame stream of the NetIO DLL proxy.
LOGON and LOGOFF always print when enabled=1.
filter only selects which .exe names print framed/HEX messages; blank or none = no filter (all).

Commands:
  on [filter]      Enable logging (default filter: none if omitted)
  off              Disable logging
  toggle [filter]  Flip enabled state (preserves current filter unless given)
  status           Print current config file
  udp HOST:PORT    Stream every frame to HOST:PORT as UDP, one raw wire frame per datagram.
                   Independent of on/off and the filter (those only control the text log).
  udp off          Stop streaming

Filter values:
  (blank) / none                 No filter (print framed/HEX messages for all .exe files)
  Remaux.exe                     Print framed/HEX messages only for Remaux.exe
  Aquarite.exe,Remaux.exe        Print framed/HEX messages only for listed .exe files (case-insensitive)

Environment:
  WINEPREFIX       Wine prefix (default: ~/.wine)
  NETIO_CFG_UNIX   Override Linux path to netio_cfg.txt
EOF
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  usage
  exit 0
fi

cmd="${1:-status}"
filter_arg="${2-}"
has_filter_arg=0
if [[ $# -ge 2 ]]; then
  has_filter_arg=1
fi

cur_enabled=0
cur_filter="none"
cur_udp=""
if [[ -f "$CFG" ]]; then
  cur_enabled=$(awk -F= '
    /^[[:space:]]*(enabled|log)[[:space:]]*=/ {
      v = $2
      gsub(/[[:space:]]/, "", v)
      v = tolower(v)
      if (v == "1" || v == "true" || v == "on" || v == "yes") out = 1
      else out = 0
    }
    END { print out + 0 }
  ' "$CFG")

  cur_filter=$(awk -F= '
    /^[[:space:]]*(filter|exe)[[:space:]]*=/ {
      sub(/^[[:space:]]+/, "", $2)
      sub(/[[:space:]]+$/, "", $2)
      out = $2
    }
    END { print out }
  ' "$CFG")
  [[ -z "$cur_filter" ]] && cur_filter="none"

  cur_udp=$(awk -F= '
    /^[[:space:]]*udp[[:space:]]*=/ {
      sub(/^[[:space:]]+/, "", $2)
      sub(/[[:space:]]+$/, "", $2)
      out = $2
    }
    END { print out }
  ' "$CFG")
fi
udp="$cur_udp"

case "$cmd" in
  on)
    enabled=1
    if [[ $has_filter_arg -eq 1 ]]; then
      filter="${filter_arg:-none}"
    else
      filter="none"
    fi
    ;;
  off)
    enabled=0
    if [[ $has_filter_arg -eq 1 ]]; then
      filter="${filter_arg:-none}"
    else
      filter="$cur_filter"
    fi
    ;;
  toggle)
    enabled=$(( cur_enabled ? 0 : 1 ))
    if [[ $has_filter_arg -eq 1 ]]; then
      filter="${filter_arg:-none}"
    else
      filter="$cur_filter"
    fi
    ;;
  udp)
    # change only the stream target, keep logging state and filter as they are
    if [[ $has_filter_arg -eq 0 || -z "$filter_arg" ]]; then
      echo "udp needs HOST:PORT or off" >&2
      exit 1
    fi
    enabled=$cur_enabled
    filter="$cur_filter"
    udp="$filter_arg"
    ;;
  status)
    if [[ -f "$CFG" ]]; then
      cat "$CFG"
    else
      echo "No config file at $CFG"
    fi
    exit 0
    ;;
  *)
    usage >&2
    exit 1
    ;;
esac

mkdir -p "$(dirname "$CFG")"
{
  echo "enabled = $enabled"
  echo "filter = $filter"
  if [[ -n "$udp" ]]; then
    echo "udp = $udp"
  fi
} > "$TMP"
mv -f "$TMP" "$CFG"

echo "enabled=$enabled filter=$filter udp=${udp:-off} (cfg: $CFG)"