# netio_proxy

A drop-in replacement/proxy `NetIO.dll` for the Jandy AquaLink simulator (Alwin32, run under Wine or Windows).
The simulated devices (ChemLink, AquaRite, iFlo, ePump, Remaux ...) talk to `Pwrcntr.exe` through shared memory
inside `NetIO.dll`, so none of that traffic ever reaches the RS485/COM port. The proxy sees it, logs it as
wire-format frames, and can stream each frame over UDP so AqualinkD can decode devices you don't own.

It renames the original DLL to `NetIO_real.dll`. 63 of the 76 exports are forwarded untouched; 13 are hooked
(`RemoteLogOn`, `RemoteLogOff`, `RemoteStatus`, `GetMasterMessage` for the generic, iFloVS and ePumpAc families,
plus `GetMyMasterMessage`). Every hook calls the real function exactly once.

## Files

| File | Purpose |
|---|---|
| `netio_proxy.c` | The proxy source. Build instructions are in its header comment. |
| `NetIO.def` | Linker export list: same 76 names and ordinals as the original. `X = NetIO_real.X` forwards, a bare name is implemented in the proxy. Regenerate with the awk in the `.c` header if the original DLL changes. |
| `netio_cfg.txt` | Runtime settings, `C:\netio_cfg.txt` (`~/.wine/drive_c/netio_cfg.txt`). Re-read within a quarter second of changing, no restart. Written by `netio-ctl.sh`. |
| `netio-ctl.sh` | Edits `netio_cfg.txt` from Linux. |
| `mon.sh` | Shows the queue sizes between proxy and AqualinkD (run on the AqualinkD machine). |

## Install

use Make / Make install, or below.

```bash
cd "$HOME/.wine/drive_c/Program Files (x86)/Alwin32"
cp NetIO.dll NetIO.dll.orig
mv NetIO.dll NetIO_real.dll
i686-w64-mingw32-gcc -O2 -shared -o NetIO.dll netio_proxy.c NetIO.def -Wl,--image-base=0x20000000 -lws2_32
```

Remove: `rm NetIO.dll NetIO_real.dll && mv NetIO.dll.orig NetIO.dll`.
Anything that reads the shared table directly must load `NetIO_real.dll`, not `NetIO.dll`.

## netio_cfg.txt

```
enabled = 1                    # text log on/off
filter = none                  # none, or exe names (Remaux.exe,Aquarite.exe): which exes get HEX lines logged
udp = 192.168.1.50:9999        # stream frames to host:port, or off
```

- Text log goes to `C:\netio_log.txt` (`log_file = path` to change it). LOGON and LOGOFF always log when `enabled = 1`.
- `udp` ignores `enabled` and `filter`. Use an IP address, a hostname is resolved inside the sim's message handler.
- Once the file exists it is authoritative: a missing `udp` line means off. `NETIO_LOG`, `NETIO_FILTER`, `NETIO_UDP`, `NETIO_LOG_FILE`, `NETIO_CFG` environment variables are only used when there is no file.

## netio-ctl.sh

```
netio-ctl.sh on [filter] | off | toggle [filter] | status
netio-ctl.sh udp HOST:PORT | udp off
```

`on` without a filter resets it to `none`. `WINEPREFIX` and `NETIO_CFG_UNIX` override the paths.

## Sending frames to AqualinkD

One datagram per frame, raw wire bytes (`10 02 ... 10 03`, or `ff 00 ff a5 ...` for Pentair).
On the AqualinkD machine:

```bash
socat -u UDP-RECV:9999 PTY,raw,echo=0,link=/tmp/ttyPASSIVE
```

Build AqualinkD with `-DINJECT_PASSIVE_SERIAL_PORT` and set `passive_serial_port` to `/tmp/ttyPASSIVE`.
Restart `socat` (not just AqualinkD) to clear a backlog. Start it before AqualinkD.

## mon.sh

`./mon.sh [udp_port] [pty_link]` prints one line per second:
`pty_bytes` (caps at 4095, so it understates), `udp_recvq` (above 0 means the pty is full and socat is blocked),
`udp_rcvbuf`, `udp_dropped` (rising means frames are being lost). Healthy is all zeros. Needs `ss` and `python3`.
It does not consume or flush anything.

## Limits

- Only frames that pass through NetIO are seen. Frames a program sends straight to a COM port are not.
- UDP is best effort. Frames sent while `socat` is down are lost; a full queue keeps the oldest and drops the newest.
- iFlo: the sim hands over incomplete Pentair frames. The proxy rebuilds them (dest/from from the logon address, missing
  data bytes padded with 0x00, checksum recomputed), logs the raw bytes next to the rebuilt frame, and streams the rebuilt one.
- ePump AC and anything else with unknown framing is logged as `RAW:` and only streamed if it is a valid Pentair frame.
- Sim output can contain `0xCC` (uninitialised debug memory), for example the ePump replies. That is the sim, not the proxy.