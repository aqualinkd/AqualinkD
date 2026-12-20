#!/usr/bin/env bash
#
# ro-root.sh - Convert Raspberry Pi OS (Trixie / Bookworm) to a read-only root.
#
# Root and the boot partition are mounted read-only. The writable parts of /var
# (logs, tmp, NetworkManager state ...) live in tmpfs (RAM) and are lost on reboot.
# Services that write to disk for no good reason are disabled.
# Use 'rw' / 'ro' (installed by this script) to make the card writable for updates.
#
# Usage:
#   sudo ./ro-root.sh preflight            Check the system, list likely problem areas
#   sudo ./ro-root.sh watch [SECONDS]      Run BEFORE converting (while still RW): record what writes to disk
#   sudo ./ro-root.sh enable [--data /dev/sda1:/data]
#                                          Convert to read-only root (optional persistent data partition)
#   sudo ./ro-root.sh status
#   sudo ./ro-root.sh audit                Run AFTER rebooting RO: failed units, write errors, advice
#   sudo ./ro-root.sh revert               Undo everything
#
# Everything is logged to /root/ro-root.log. Originals are backed up to
# /root/ro-root-backup-<timestamp>/ and the path is recorded in /etc/ro-root/.
#
set -uo pipefail

STATE_DIR=/etc/ro-root
TS=$(date +%Y%m%d-%H%M%S)
LOGFILE=/root/ro-root.log
ISSUES=()

# ---------------------------------------------------------------- helpers ---
if [[ -t 1 ]]; then R=$'\e[31m'; G=$'\e[32m'; Y=$'\e[33m'; B=$'\e[1m'; N=$'\e[0m'; else R= G= Y= B= N=; fi
_l() { printf '%s\n' "$*" >>"$LOGFILE" 2>/dev/null || true; }
log()   { printf '%s[+]%s %s\n' "$G" "$N" "$*"; _l "[$(date +%T)] $*"; }
warn()  { printf '%s[!]%s %s\n' "$Y" "$N" "$*"; _l "[$(date +%T)] WARN: $*"; }
issue() { ISSUES+=("$*"); warn "$*"; }
die()   { printf '%s[x]%s %s\n' "$R" "$N" "$*" >&2; _l "FATAL: $*"; exit 1; }
section() { printf '\n%s== %s ==%s\n' "$B" "$*" "$N"; }

need_root() { [[ $EUID -eq 0 ]] || die "Run as root (sudo $0 ...)"; }
is_ro()      { findmnt -no OPTIONS "${1:-/}" 2>/dev/null | tr ',' '\n' | grep -qx ro; }
unit_exists(){ systemctl list-unit-files "$1" --no-legend 2>/dev/null | grep -q .; }

BOOT=/boot/firmware; [[ -d $BOOT ]] || BOOT=/boot

ensure_rw() {
  if is_ro /; then
    log "Root is read-only, remounting rw"
    mount -o remount,rw / || die "Cannot remount / read-write"
  fi
  if mountpoint -q "$BOOT" && is_ro "$BOOT"; then
    mount -o remount,rw "$BOOT" || die "Cannot remount $BOOT read-write"
  fi
}

apt_install() {
  log "Installing packages: $*"
  DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "$@" >>"$LOGFILE" 2>&1 \
    || issue "apt could not install: $* (see $LOGFILE). Features depending on it will be limited."
}

make_backup() {
  BACKUP=/root/ro-root-backup-$TS
  mkdir -p "$BACKUP" "$STATE_DIR"
  cp -a /etc/fstab "$BACKUP/fstab"
  [[ -f $BOOT/cmdline.txt ]] && cp -a "$BOOT/cmdline.txt" "$BACKUP/cmdline.txt"
  [[ -f $BOOT/config.txt  ]] && cp -a "$BOOT/config.txt"  "$BACKUP/config.txt"
  # only record the first backup: that is the pristine state
  [[ -f $STATE_DIR/backup-dir ]] || echo "$BACKUP" >"$STATE_DIR/backup-dir"
  log "Backups in $BACKUP"
}

# Disable/mask a unit if present, remembering what we changed so revert can undo it.
disable_unit() {
  local u=$1
  unit_exists "$u" || return 0
  if systemctl is-enabled --quiet "$u" 2>/dev/null; then
    systemctl disable --now "$u" >>"$LOGFILE" 2>&1 && echo "enable $u" >>"$STATE_DIR/units"
    log "Disabled $u"
  fi
}
mask_unit() {
  local u=$1
  unit_exists "$u" || return 0
  [[ $(systemctl is-enabled "$u" 2>/dev/null) == masked ]] && return 0
  systemctl mask --now "$u" >>"$LOGFILE" 2>&1 && echo "unmask $u" >>"$STATE_DIR/units"
  log "Masked $u"
}

# ------------------------------------------------------------- preflight ---
# Services that keep state worth persisting. Add your own as [service]=/path
declare -A STATEFUL=(
  [bluetooth]=/var/lib/bluetooth
)

cmd_preflight() {
  need_root
  section "System"
  # shellcheck disable=SC1091
  . /etc/os-release
  log "OS: ${PRETTY_NAME:-unknown}   Model: $(tr -d '\0' </proc/device-tree/model 2>/dev/null)"
  [[ -f /etc/rpi-issue ]] || issue "/etc/rpi-issue missing: this does not look like Raspberry Pi OS."
  case ${VERSION_CODENAME:-} in
    trixie|bookworm) ;;
    *) issue "Codename '${VERSION_CODENAME:-?}' is untested with this script (designed for trixie, bookworm)." ;;
  esac
  [[ $(findmnt -no FSTYPE /) == ext4 ]] || issue "Root filesystem is $(findmnt -no FSTYPE /), not ext4."
  grep -q firstboot "$BOOT/cmdline.txt" 2>/dev/null \
    && die "First-boot setup has not finished (cmdline.txt still has the firstboot init). Boot normally once, then re-run."

  section "Things that must already exist before root goes read-only"
  compgen -G '/etc/ssh/ssh_host_*_key' >/dev/null || issue "No SSH host keys yet. Start ssh once (keys are generated on first start) before converting, or sshd will fail on every boot."
  [[ -s /etc/machine-id ]] || issue "/etc/machine-id is empty; it must be initialised on a writable boot first."
  [[ -s /etc/localtime ]] || issue "No timezone configured."
  getent passwd 1000 >/dev/null || issue "No uid 1000 user yet; finish initial user setup first."

  section "Software that writes state"
  local s p
  for s in "${!STATEFUL[@]}"; do
    if systemctl is-enabled --quiet "$s" 2>/dev/null || systemctl is-active --quiet "$s" 2>/dev/null; then
      p=${STATEFUL[$s]}
      issue "$s is enabled and keeps state in $p -> persist it with --data (separate rw partition/USB) or accept that it is lost at reboot."
    fi
  done
  if [[ $(systemctl get-default) == graphical.target ]]; then
    issue "Desktop is the default target: expect writes to ~/.config, ~/.local, lightdm and Wayland/X state. Raspberry Pi OS Lite is a much better base for a read-only root."
  fi
  if unit_exists cloud-init.service && ! [[ -e /etc/cloud/cloud-init.disabled ]]; then
    issue "cloud-init is present; it writes /var/lib/cloud at every boot. Script will create /etc/cloud/cloud-init.disabled (provisioning is already done)."
  fi
  if swapon --show --noheadings 2>/dev/null | grep -q .; then
    swapon --show --noheadings | grep -q zram \
      || issue "Disk-based swap is active (dphys-swapfile); it will be disabled. zram swap is fine."
  fi
  systemctl is-active --quiet NetworkManager && log "NetworkManager in use: /var/lib/NetworkManager will be tmpfs (profiles in /etc stay persistent)."
  systemctl is-active --quiet systemd-timesyncd || log "systemd-timesyncd not active (chrony/other NTP?). Check clock persistence."
  grep -qi 'raspberry pi \(1\|2\|3\|zero\)' /proc/device-tree/model 2>/dev/null \
    && issue "Model has no RTC: without fake-hwclock the clock starts wrong until NTP syncs."

  section "Free RAM (tmpfs writes consume it)"
  free -m | sed -n '1,2p'
  summary
}

# ----------------------------------------------------------------- watch ---
# Run while root is still writable. Lists which processes write to which files
# on persistent storage, so you know what to persist or tmpfs before converting.
cmd_watch() {
  need_root
  local secs=${1:-300}
  is_ro / && die "Root already read-only; run watch before converting (or use 'rw' first)."
  command -v fatrace >/dev/null || apt_install fatrace
  command -v fatrace >/dev/null || die "fatrace unavailable"
  local raw=/root/ro-root-watch-$TS.txt
  log "Recording filesystem writes for ${secs}s (use the Pi normally: start your apps/services now)..."
  fatrace -t -f W -s "$secs" >"$raw" 2>/dev/null
  # exclude virtual/volatile mounts
  local skip; skip=$(findmnt -rno TARGET -t tmpfs,devtmpfs,proc,sysfs,cgroup2,devpts,mqueue | grep -v '^/$' | paste -sd'|')
  section "Writers to persistent storage (count  process  path)"
  awk -v skip="$skip" '
    BEGIN{n=split(skip,S,"|")}
    { p=$2; sub(/\(.*/,"",p); path=$4; for(i=5;i<=NF;i++) path=path" "$i
      for(i=1;i<=n;i++) if(S[i]!="" && (path==S[i] || index(path,S[i]"/")==1)) next
      print p"\t"path }' "$raw" | sort | uniq -c | sort -rn | head -80 | tee -a "$LOGFILE"
  log "Raw data: $raw"
  log "Every path listed above must be covered by a tmpfs, a --data partition, or a service you disable."
}

# --------------------------------------------------------- shared tweaks ---
common_tweaks() {
  mkdir -p "$STATE_DIR"

  # journald in RAM, size-capped
  mkdir -p /etc/systemd/journald.conf.d
  cat >/etc/systemd/journald.conf.d/ro-root.conf <<'EOF'
[Journal]
Storage=volatile
RuntimeMaxUse=32M
EOF
  log "journald set to volatile (32M cap)"

  # Timers/services that write to disk and are pointless on RO root
  local t
  for t in apt-daily.timer apt-daily-upgrade.timer man-db.timer e2scrub_all.timer \
           fstrim.timer dpkg-db-backup.timer logrotate.timer \
           fake-hwclock.service fake-hwclock-save.timer fake-hwclock-save.service \
           dphys-swapfile.service; do
    disable_unit "$t"
  done
  command -v dphys-swapfile >/dev/null && { swapoff -a 2>/dev/null; }

  # cloud-init (Trixie images): provisioning is done, stop it touching /var/lib/cloud
  if unit_exists cloud-init.service; then
    mkdir -p /etc/cloud && touch /etc/cloud/cloud-init.disabled
    echo "rm /etc/cloud/cloud-init.disabled" >>"$STATE_DIR/units"
    log "cloud-init disabled via /etc/cloud/cloud-init.disabled"
  fi
}

# Parse "--data /dev/sdX1:/mountpoint" into a fstab line (stored in DATA_LINE)
DATA_LINE=
prep_data_mount() {
  local spec=$1 dev mnt uuid fst
  dev=${spec%%:*}; mnt=${spec#*:}
  [[ -b $dev && $mnt == /* ]] || die "--data expects /dev/DEVICE:/mountpoint (device must exist)"
  uuid=$(blkid -s UUID -o value "$dev") || true; fst=$(blkid -s TYPE -o value "$dev") || true
  [[ -n $uuid && -n $fst ]] || die "Cannot read UUID/type of $dev (is it formatted?)"
  mkdir -p "$mnt"
  DATA_LINE="UUID=$uuid  $mnt  $fst  defaults,noatime,nofail,x-systemd.device-timeout=10s  0  2"
  log "Persistent data partition: $dev -> $mnt (stays read-write, nofail)"
}

drop_fstab_block() { sed -i '/^# >>> ro-root >>>/,/^# <<< ro-root <<</d' /etc/fstab; }

# ----------------------------------------------------------------- enable ---
cmd_enable() {
  need_root
  local data=
  while [[ $# -gt 0 ]]; do case $1 in --data) data=${2:-}; shift 2;; *) die "Unknown option $1";; esac; done
  ensure_rw
  cmd_preflight >/dev/null 2>&1     # collects ISSUES; output is repeated in the final summary
  make_backup
  : >"$STATE_DIR/units"

  apt_install lsof fatrace
  common_tweaks
  mask_unit systemd-random-seed.service   # tries to write /var/lib/systemd/random-seed

  # ---- /var/log skeleton: tmpfs starts empty, many daemons expect subdirs
  mkdir -p /etc/tmpfiles.d
  {
    echo "# Generated by ro-root.sh: recreate /var/log directory layout on the tmpfs"
    find /var/log -mindepth 1 -type d -not -path '/var/log/journal*' | sort | while read -r d; do
      read -r m u g < <(stat -c '%a %U %G' "$d")
      printf 'd %s 0%s %s %s -\n' "$d" "$m" "$u" "$g"
    done
  } >/etc/tmpfiles.d/ro-root-varlog.conf
  log "Wrote /etc/tmpfiles.d/ro-root-varlog.conf ($(grep -c '^d ' /etc/tmpfiles.d/ro-root-varlog.conf) dirs)"

  # ---- fstab
  fstab_set_ro / ; fstab_set_ro "$BOOT"
  drop_fstab_block
  local block; block=$(mktemp)
  {
    echo "# >>> ro-root >>>"
    local ent mp opts
    local -a tm=(
      "/var/log|size=64m,mode=0755"
      "/var/tmp|size=64m,mode=1777"
      "/var/lib/NetworkManager|size=8m,mode=0755"
      "/var/lib/dhcp|size=4m,mode=0755"
      "/var/lib/systemd/timesync|size=1m,mode=0755"
    )
    [[ $(findmnt -no FSTYPE -T /tmp) == tmpfs ]] || tm+=("/tmp|size=64m,mode=1777")
    local u; u=$(getent passwd 1000 | cut -d: -f1)
    [[ -n $u && -d /home/$u/.cache && ! -L /home/$u/.cache ]] \
      && tm+=("/home/$u/.cache|size=64m,mode=0700,uid=1000,gid=1000")
    for ent in "${tm[@]}"; do
      mp=${ent%%|*}; opts=${ent#*|}
      if [[ -d $mp && ! -L $mp ]] && ! mountpoint -q "$mp" && ! grep -qE "[[:space:]]$mp[[:space:]]" /etc/fstab; then
        printf 'tmpfs  %s  tmpfs  nodev,nosuid,%s  0  0\n' "$mp" "$opts"
      else
        _l "tmpfs for $mp skipped (missing, symlink or already mounted)"
      fi
    done
    if [[ -n $data ]]; then prep_data_mount "$data"; echo "$DATA_LINE"; fi
    echo "# <<< ro-root <<<"
  } >"$block"
  cat "$block" >>/etc/fstab; rm -f "$block"
  log "fstab updated:"; sed -n '/^# >>> ro-root >>>/,/^# <<< ro-root <<</p' /etc/fstab | sed 's/^/    /'

  # ---- kernel command line + helpers
  edit_cmdline
  install_helpers

  # ---- sanity check before the user reboots into something unbootable
  if findmnt --verify --tab-file /etc/fstab >>"$LOGFILE" 2>&1; then
    log "findmnt --verify: fstab OK"
  else
    issue "findmnt --verify reported problems with /etc/fstab (see $LOGFILE). Fix BEFORE rebooting."
    findmnt --verify --tab-file /etc/fstab 2>&1 | sed 's/^/    /'
  fi

  issue "Bluetooth pairings, crontab -e, passwd, apt and kernel updates all need writable root: use 'rw' ... 'ro'."
  summary
  echo
  log "Reboot to activate:  sudo reboot"
  log "After reboot run:    sudo $0 audit"
  log "Helpers: 'rw' = remount / and $BOOT read-write,  'ro' = sync and remount read-only."
}

fstab_set_ro() {
  local mp=$1
  if ! awk -v mp="$mp" '!/^[[:space:]]*#/ && $2==mp {f=1} END{exit !f}' /etc/fstab; then
    issue "No fstab entry for $mp; relying on kernel cmdline 'ro' for it."
    return
  fi
  awk -v mp="$mp" '
    /^[[:space:]]*#/ || NF<4 {print; next}
    $2==mp {
      n=split($4,o,","); out=""; na=0
      for(i=1;i<=n;i++){ if(o[i]=="rw"||o[i]=="ro") continue; if(o[i]=="noatime") na=1; out=out (out?",":"") o[i] }
      if(!na) out=out (out?",":"") "noatime"
      $4=out ",ro"
    }
    {print}' /etc/fstab >/etc/fstab.ro-root.new && install -m 644 /etc/fstab.ro-root.new /etc/fstab && rm -f /etc/fstab.ro-root.new
  log "fstab: $mp -> ro,noatime"
}

edit_cmdline() {
  local f=$BOOT/cmdline.txt line t
  [[ -f $f ]] || { issue "$f not found; cannot add 'ro fastboot noswap'."; return; }
  line=$(tr '\n' ' ' <"$f" | sed -E 's/(^| )(rw|ro)( |$)/ /g; s/[[:space:]]+/ /g; s/^ //; s/ $//')
  for t in fastboot noswap ro; do [[ " $line " == *" $t "* ]] || line="$line $t"; done
  printf '%s\n' "$line" >"$f"
  log "cmdline.txt: $line"
}

install_helpers() {
  cat >/usr/local/sbin/rw <<'EOF'
#!/bin/sh
[ "$(id -u)" -eq 0 ] || exec sudo "$0" "$@"
for m in / /boot/firmware /boot; do
  mountpoint -q "$m" 2>/dev/null && mount -o remount,rw "$m"
done
echo "Filesystems are now READ-WRITE. Run 'ro' when finished."
EOF
  cat >/usr/local/sbin/ro <<'EOF'
#!/bin/sh
[ "$(id -u)" -eq 0 ] || exec sudo "$0" "$@"
sync; rc=0
for m in /boot/firmware /boot /; do
  mountpoint -q "$m" 2>/dev/null || continue
  if ! mount -o remount,ro "$m"; then
    echo "Cannot remount $m read-only. Processes with files open for writing:"
    lsof -nP +f -- "$m" 2>/dev/null | awk 'NR==1 || $4 ~ /[0-9]+[uw]/'
    rc=1
  fi
done
[ $rc -eq 0 ] && echo "Filesystems are now READ-ONLY."
exit $rc
EOF
  chmod +x /usr/local/sbin/rw /usr/local/sbin/ro
  # Show state at login
  cat >/etc/profile.d/ro-root.sh <<'EOF'
if findmnt -no OPTIONS / 2>/dev/null | tr ',' '\n' | grep -qx ro; then
  echo "[root filesystem is READ-ONLY - use 'rw' to make changes, 'ro' when done]"
else
  echo "[root filesystem is READ-WRITE - remember to run 'ro']"
fi
EOF
}

# ----------------------------------------------------------------- status ---
cmd_status() {
  section "Mounts"
  findmnt -no TARGET,FSTYPE,OPTIONS / "$BOOT" 2>/dev/null
  is_ro / && log "/ is read-only" || warn "/ is read-write"
  section "tmpfs mounts"
  findmnt -t tmpfs -no TARGET,SIZE,USED 2>/dev/null | grep -Ev '^/(run|dev|sys)' || true
  section "cmdline"; cat /proc/cmdline
  section "Configured by ro-root.sh?"
  [[ -f $STATE_DIR/backup-dir ]] && echo "yes (backup: $(cat $STATE_DIR/backup-dir))" || echo "no"
}

# ------------------------------------------------------------------ audit ---
HINTS=(
  'random-seed|systemd-random-seed cannot write its seed:  systemctl mask systemd-random-seed.service'
  'rfkill|systemd-rfkill cannot save Wi-Fi/BT block state. Harmless (state is not persisted).'
  'timesync|systemd-timesyncd cannot save its clock file. Harmless; time still syncs from NTP.'
  'STATE_DIRECTORY|status=238: a service with StateDirectory= needs a writable /var/lib/<name>. Add a tmpfs entry (volatile) or move it to the --data partition.'
  'CACHE_DIRECTORY|status=239: service needs a writable /var/cache/<name>. Add a tmpfs for it.'
  'LOGS_DIRECTORY|status=237: service needs /var/log/<name>. Add a "d" line to /etc/tmpfiles.d/ro-root-varlog.conf.'
  'NetworkManager|NetworkManager write problem: confirm /var/lib/NetworkManager is tmpfs; saved profiles live in /etc/NetworkManager/system-connections (persistent, edit after rw).'
  'cloud-init|cloud-init is writing: touch /etc/cloud/cloud-init.disabled'
  'bluetooth|Bluetooth pairings live in /var/lib/bluetooth: persist via the --data partition (symlink) or re-pair after each boot.'
  'lightdm|Display manager needs writable state; use Pi OS Lite, or add tmpfs for /var/lib/lightdm and the user ~/.cache,.local'
  'Xauthority|Desktop session wants ~/.Xauthority (symlink it to /tmp).'
  'logrotate|logrotate still enabled: systemctl disable --now logrotate.timer'
  'apt|apt/dpkg tried to write: expected unless you ran rw first.'
  'dhcp|DHCP lease storage: add a tmpfs for /var/lib/dhcp.'
  'ssh.*(host key|ssh_host)|sshd host keys missing/unwritable: generate them on a writable boot (ssh-keygen -A), then convert.'
  'No space left|A tmpfs is full: raise its size= in /etc/fstab, or find the writer with "watch".'
)

cmd_audit() {
  need_root
  local jf; jf=$(mktemp)
  journalctl -b --no-pager -o short -p warning >"$jf" 2>/dev/null
  dmesg 2>/dev/null >>"$jf"

  section "Root / boot state"
  findmnt -no TARGET,FSTYPE,OPTIONS / "$BOOT" 2>/dev/null
  if is_ro /; then log "Root is read-only as intended."; else warn "Root is READ-WRITE right now."; fi
  mountpoint -q "$BOOT" && { is_ro "$BOOT" && log "$BOOT is read-only." || warn "$BOOT is read-write."; }

  section "Failed units"
  local failed; failed=$(systemctl --failed --no-legend --plain 2>/dev/null)
  if [[ -z $failed ]]; then log "none"; else echo "$failed"; fi

  section "Write-related errors this boot"
  local hits
  hits=$(grep -Ei 'read-only|erofs|failed to (create|write|open|save|store|set|remove)|cannot (create|open|write)|permission denied|status=2(23|37|38|39)|status=73|state_directory|cache_directory|logs_directory|no space left|i/o error' "$jf" | head -150)
  if [[ -z $hits ]]; then log "no obvious write errors in journal/dmesg"; else echo "$hits"; fi

  section "Suggested fixes"
  local h pat msg found=0
  for h in "${HINTS[@]}"; do
    pat=${h%%|*}; msg=${h#*|}
    if grep -Eiq "$pat" <<<"$hits"$'\n'"$failed"; then printf ' * %s\n' "$msg"; found=1; fi
  done
  (( found )) || echo " (no known patterns matched)"

  section "tmpfs usage"
  df -h -t tmpfs 2>/dev/null | grep -Ev ' /(dev|sys|run)' || true

  section "fstab tmpfs entries mounted?"
  grep -E '^tmpfs' /etc/fstab 2>/dev/null | awk '{print $2}' | while read -r m; do
    mountpoint -q "$m" && echo "  ok      $m" || echo "  MISSING $m"
  done
  rm -f "$jf"
  log "Tip: re-run 'audit' after exercising every feature of the Pi (VPN, Wi-Fi reconnect, your apps), not just after boot."
}

# ----------------------------------------------------------------- revert ---
cmd_revert() {
  need_root
  [[ -d $STATE_DIR ]] || die "Nothing to revert ($STATE_DIR missing)."
  ensure_rw
  local b; b=$(cat "$STATE_DIR/backup-dir" 2>/dev/null)
  if [[ -n $b && -d $b ]]; then
    cp -a "$b/fstab" /etc/fstab && log "Restored fstab"
    [[ -f $b/cmdline.txt ]] && cp -a "$b/cmdline.txt" "$BOOT/cmdline.txt" && log "Restored cmdline.txt"
  else
    drop_fstab_block
    sed -i -E 's/(^| )(ro|fastboot|noswap)( |$)/ /g; s/[[:space:]]+/ /g' "$BOOT/cmdline.txt" 2>/dev/null
    warn "No backup found: removed our fstab block only; check fstab/cmdline.txt manually."
  fi
  if [[ -f $STATE_DIR/units ]]; then
    local act u
    while read -r act u; do
      case $act in
        enable)  systemctl enable "$u" >>"$LOGFILE" 2>&1 ;;
        unmask)  systemctl unmask "$u" >>"$LOGFILE" 2>&1 ;;
        rm)      rm -f "$u" ;;
      esac
    done <"$STATE_DIR/units"
    log "Re-enabled units we had disabled"
  fi
  rm -f /etc/systemd/journald.conf.d/ro-root.conf /etc/tmpfiles.d/ro-root-varlog.conf \
        /etc/profile.d/ro-root.sh /usr/local/sbin/ro /usr/local/sbin/rw
  rm -rf "$STATE_DIR"
  log "Reverted. Reboot to return to normal read-write operation:  sudo reboot"
}

# ---------------------------------------------------------------- summary ---
summary() {
  section "Issues / things to be aware of"
  if (( ${#ISSUES[@]} == 0 )); then log "none detected"; return; fi
  local i; for i in "${ISSUES[@]}"; do printf ' - %s\n' "$i"; done
  _l "ISSUES: $(printf '%s | ' "${ISSUES[@]}")"
}

# ------------------------------------------------------------------- main ---
usage() { awk 'NR>1 && /^#/ {sub(/^# ?/,""); print; next} NR>1 {exit}' "$0"; exit "${1:-0}"; }

cmd=${1:-}; shift || true
case $cmd in
  preflight) cmd_preflight "$@" ;;
  watch)     cmd_watch "$@" ;;
  enable)    cmd_enable "$@" ;;
  status)    cmd_status ;;
  audit)     cmd_audit ;;
  revert)    cmd_revert ;;
  -h|--help|help|'') usage 0 ;;
  *) usage 1 ;;
esac