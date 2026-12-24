// netio_proxy.c

/*

cd "$HOME/.wine/drive_c/Program Files (x86)/Alwin32"
cp NetIO.dll NetIO.dll.orig
mv NetIO.dll NetIO_real.dll

# forward every export to NetIO_real (same ordinals), except the hooked ones:
#   generic : RemoteLogOn RemoteLogOff RemoteStatus GetMasterMessage GetMyMasterMessage
#   iFlo VS : RemoteLogOn_iFloVS  RemoteLogOff_iFloVS  RemoteStatus_iFloVS  GetMasterMessage_iFloVS
#   ePump AC: RemoteLogOn_ePumpAc RemoteLogOff_ePumpAc RemoteStatus_ePumpAc GetMasterMessage_ePumpAc
{ echo "LIBRARY NetIO"; echo "EXPORTS"
  winedump -j export NetIO_real.dll | awk '$1 ~ /^[0-9A-F]{8}$/ && $2 ~ /^[0-9]+$/ {
    n=$3
    if (n ~ /^(RemoteLogOn|RemoteLogOff|RemoteStatus|GetMasterMessage)(_iFloVS|_ePumpAc)?$/ || n=="GetMyMasterMessage")
      print "  " n " @" $2
    else print "  " n " = NetIO_real." n " @" $2 }'
} > NetIO.def

i686-w64-mingw32-gcc -O2 -shared -o NetIO.dll netio_proxy.c NetIO.def -Wl,--image-base=0x20000000 -lws2_32

rm -f ~/.wine/drive_c/netio_log.txt

# stream frames to AqualinkD as UDP (one datagram per frame, raw wire bytes), see netio-ctl.sh:
#   netio-ctl.sh udp AQUALINKD_HOST:9999       netio-ctl.sh udp off
# (or NETIO_UDP=host:port in the environment when no netio_cfg.txt exists)
# start Pwrcntr + the chem feeder sim, then:
tail -f ~/.wine/drive_c/netio_log.txt


Once running, use netcat to inject packets into AqualinkD's passive serial reader

sudo socat -u UDP-RECV:9999 PTY,raw,echo=0,link=/tmp/ttyPASSIVE

*/
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

typedef short (__cdecl *LogOn_t)(int key, int addr, void *info);
typedef void  (__cdecl *LogOff_t)(int addr);
typedef void  (__cdecl *Status_t)(int addr, void *buf, int len, int tx);
typedef short (__cdecl *GetMsg_t)(int a, void *dest);
typedef void  (__cdecl *Status3_t)(int addr, void *buf, int len);   // iFloVS / ePumpAc: no 'tx' argument

#define MAX_EXE_FILTERS 32
#define MAX_EXE_LEN     64

typedef struct {
  int enabled;
  int hex_all;
  int exe_count;
  char exe_filters[MAX_EXE_FILTERS][MAX_EXE_LEN];
  char log_path[MAX_PATH];
  char cfg_path[MAX_PATH];
  char udp_spec[160];   // "host:port", empty or off = no UDP stream
  int udp_dirty;        // spec changed, socket must be rebuilt
  FILETIME last_write;
  DWORD last_size;
  DWORD last_poll;
  int initialized;
} LogCfg;

static HMODULE real;
static LogOn_t rLogOn; static LogOff_t rLogOff; static Status_t rStatus;
static GetMsg_t rGetMaster, rGetMy;
static LogOn_t rLogOn_i, rLogOn_e; static LogOff_t rLogOff_i, rLogOff_e;
static Status3_t rStatus_i, rStatus_e; static GetMsg_t rGetMaster_i, rGetMaster_e;
static CRITICAL_SECTION cs;
static char exe[40];
static LogCfg cfg;

static void trim_ws(char *s) {
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
  char *p = s;
  while (*p && isspace((unsigned char)*p)) p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
}

static int parse_bool(const char *v, int def_val) {
  if (!v || !*v) return def_val;
  if (_stricmp(v, "0") == 0 || _stricmp(v, "false") == 0 || _stricmp(v, "off") == 0 || _stricmp(v, "no") == 0) return 0;
  if (_stricmp(v, "1") == 0 || _stricmp(v, "true")  == 0 || _stricmp(v, "on")  == 0 || _stricmp(v, "yes") == 0) return 1;
  return def_val;
}

/* PURE-BEGIN  (no Windows calls in here, tested natively) */

// Jandy frame exactly as CommTx puts it on the wire (without the leading NUL):
// 10 02 dest data.. chk 10 03, checksum = sum from the first DLE, DLE (0x10) in dest/data/chk escaped with 00.
static int jandy_wire(int dest, const unsigned char *d, int n, unsigned char *o) {
  int k = 0, i;
  unsigned sum = 0x12 + (dest & 0xff);
  if (n < 0) n = 0;
  if (n > 0x2bc) n = 0x2bc;
  o[k++] = 0x10; o[k++] = 0x02;
  o[k++] = (unsigned char)dest; if ((dest & 0xff) == 0x10) o[k++] = 0;
  for (i = 0; i < n; i++) { o[k++] = d[i]; sum += d[i]; if (d[i] == 0x10) o[k++] = 0; }
  o[k++] = (unsigned char)sum; if ((sum & 0xff) == 0x10) o[k++] = 0;
  o[k++] = 0x10; o[k++] = 0x03;
  return k;
}

// If d holds a Pentair frame (a5 .. or ff 00 ff a5 ..) with a valid 16 bit checksum, write the full
// wire frame (ff 00 ff a5 ...) to o and return its length, else 0.  o needs 300 bytes.
static int pentair_wire(const unsigned char *d, int n, unsigned char *o) {
  int s = -1, len, end, i;
  unsigned sum = 0;
  if (n >= 4 && d[0] == 0xff && d[1] == 0x00 && d[2] == 0xff && d[3] == 0xa5) s = 3;
  else if (n >= 1 && d[0] == 0xa5) s = 0;
  if (s < 0 || n < s + 8) return 0;
  len = d[s + 5]; end = s + 6 + len;                       // a5 ver dest src cmd len data.. chkH chkL
  if (n < end + 2) return 0;
  for (i = s; i < end; i++) sum += d[i];
  if ((sum & 0xffff) != (unsigned)((d[end] << 8) | d[end + 1])) return 0;
  o[0] = 0xff; o[1] = 0x00; o[2] = 0xff;
  memcpy(o + 3, d + s, (size_t)(end + 2 - s));
  return 3 + end + 2 - s;
}

// "host:port" -> host, port.  returns 1 if usable.  Off / none / 0 / empty are not usable (= disabled).
static int parse_hostport(const char *spec, char *host, size_t hostsz, int *port) {
  const char *c;
  long p;
  char *end;
  if (!spec || !*spec || !_stricmp(spec, "off") || !_stricmp(spec, "none") || !strcmp(spec, "0")) return 0;
  c = strrchr(spec, ':');
  if (!c || c == spec || (size_t)(c - spec) >= hostsz) return 0;
  p = strtol(c + 1, &end, 10);
  if (*end || p < 1 || p > 65535) return 0;
  memcpy(host, spec, (size_t)(c - spec)); host[c - spec] = '\0';
  *port = (int)p;
  return 1;
}
// iFlo VS mailbox contents -> real Pentair wire frame (ff 00 ff a5 00 DEST FROM CMD LEN DATA.. CHK_HI CHK_LO).
// The checksum is the 16 bit sum of every byte from a5 through the last data byte (same as AqualinkD).
// What the iFlo sim actually puts in the mailbox (seen in captures):
//  master -> dev : cmd len data..                         e.g. 07 00 | 04 01 ff | 06 01 0a | 01 04 02 c4 06 d6
//  dev -> master : either the same bare form (cmd len data..), or a half built frame
//                  ff 00 ff a5 00 cc cc cmd len data..  where DEST/FROM are uninitialised (0xcc) and the
//                  buffer is cut short (RemoteStatus is called with len 20 for a 15 byte status payload).
// DEST/FROM are therefore taken from the logon address, and missing data bytes are filled with 0x00
// (*padded says how many).  o needs 300 bytes.  Returns the wire length, 0 = not recognised.
static int iflo_pentair_wire(int addr, int to_master, const unsigned char *d, int n, unsigned char *o, int *padded) {
  const unsigned char *data;
  int cmd, len, avail, i, k = 0;
  unsigned sum = 0;
  *padded = 0;
  if (to_master && n >= 9 && d[0] == 0xff && d[1] == 0x00 && d[2] == 0xff && d[3] == 0xa5) {
    cmd = d[7]; len = d[8]; data = d + 9; avail = n - 9;
  } else if (n >= 2 && d[0] != 0xff) {
    cmd = d[0]; len = d[1]; data = d + 2; avail = n - 2;
  } else return 0;
  if (!to_master && avail < len) return 0;           // a master message must be complete
  if (avail < len) *padded = len - avail;
  o[k++] = 0xff; o[k++] = 0x00; o[k++] = 0xff; o[k++] = 0xa5; o[k++] = 0x00;
  o[k++] = (unsigned char)(to_master ? 0x10 : addr);  // DEST
  o[k++] = (unsigned char)(to_master ? addr : 0x10);  // FROM
  o[k++] = (unsigned char)cmd; o[k++] = (unsigned char)len;
  for (i = 0; i < len; i++) o[k++] = i < avail ? data[i] : 0x00;
  for (i = 3; i < k; i++) sum += o[i];
  o[k++] = (unsigned char)(sum >> 8); o[k++] = (unsigned char)sum;
  return k;
}
/* PURE-END */

static void set_udp_spec(const char *v) {
  char b[sizeof cfg.udp_spec];
  strncpy(b, v ? v : "", sizeof b - 1);
  b[sizeof b - 1] = '\0';
  trim_ws(b);
  if (strcmp(b, cfg.udp_spec) != 0) {
    strcpy(cfg.udp_spec, b);
    cfg.udp_dirty = 1;
  }
}

static void set_filter_expr(const char *expr) {
  cfg.hex_all = 0;
  cfg.exe_count = 0;

  if (!expr) {
    cfg.hex_all = 1;
    return;
  }

  char buf[1024];
  strncpy(buf, expr, sizeof buf - 1);
  buf[sizeof buf - 1] = '\0';
  trim_ws(buf);

  if (!*buf || _stricmp(buf, "none") == 0 || strcmp(buf, "*") == 0) {
    cfg.hex_all = 1;
    return;
  }

  char *ctx = NULL;
  for (char *tok = strtok_s(buf, ",;\r\n", &ctx); tok; tok = strtok_s(NULL, ",;\r\n", &ctx)) {
    trim_ws(tok);
    if (!*tok) continue;
    if (_stricmp(tok, "none") == 0 || strcmp(tok, "*") == 0) {
      cfg.hex_all = 1;
      cfg.exe_count = 0;
      return;
    }
    if (cfg.exe_count < MAX_EXE_FILTERS) {
      strncpy(cfg.exe_filters[cfg.exe_count], tok, MAX_EXE_LEN - 1);
      cfg.exe_filters[cfg.exe_count][MAX_EXE_LEN - 1] = '\0';
      cfg.exe_count++;
    }
  }

  if (cfg.exe_count == 0) {
    cfg.hex_all = 1;
  }
}

static int filetime_eq(const FILETIME *a, const FILETIME *b) {
  return a->dwLowDateTime == b->dwLowDateTime && a->dwHighDateTime == b->dwHighDateTime;
}

static void load_cfg_file(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return;

  cfg.enabled = 0;
  set_filter_expr(""); /* blank/none -> all exes */
  set_udp_spec("");

  char line[1024];
  while (fgets(line, sizeof line, f)) {
    char *hash = strchr(line, '#');
    if (hash) *hash = '\0';
    trim_ws(line);
    if (!*line) continue;

    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = '\0';
    char *k = line, *v = eq + 1;
    trim_ws(k);
    trim_ws(v);

    if (_stricmp(k, "enabled") == 0 || _stricmp(k, "log") == 0) {
      cfg.enabled = parse_bool(v, cfg.enabled);
    } else if (_stricmp(k, "filter") == 0 || _stricmp(k, "exe") == 0) {
      set_filter_expr(v);
    } else if (_stricmp(k, "udp") == 0) {
      set_udp_spec(v);
    } else if (_stricmp(k, "log_file") == 0 && *v) {
      strncpy(cfg.log_path, v, sizeof cfg.log_path - 1);
      cfg.log_path[sizeof cfg.log_path - 1] = '\0';
    }
  }
  fclose(f);
}

static void refresh_cfg_locked(int force) {
  DWORD now = GetTickCount();
  if (!force && (now - cfg.last_poll) < 250) return;
  cfg.last_poll = now;

  if (!cfg.initialized) {
    char v[512];
    if (GetEnvironmentVariableA("NETIO_LOG_FILE", cfg.log_path, sizeof cfg.log_path) == 0)
      strcpy(cfg.log_path, "C:\\netio_log.txt");
    if (GetEnvironmentVariableA("NETIO_CFG", cfg.cfg_path, sizeof cfg.cfg_path) == 0)
      strcpy(cfg.cfg_path, "C:\\netio_cfg.txt");

    cfg.enabled = 1;
    set_filter_expr("");
    if (GetEnvironmentVariableA("NETIO_LOG", v, sizeof v) > 0)
      cfg.enabled = parse_bool(v, cfg.enabled);
    if (GetEnvironmentVariableA("NETIO_FILTER", v, sizeof v) > 0)
      set_filter_expr(v);
    if (GetEnvironmentVariableA("NETIO_UDP", v, sizeof v) > 0)
      set_udp_spec(v);
    cfg.initialized = 1;
  }

  WIN32_FILE_ATTRIBUTE_DATA info;
  if (!GetFileAttributesExA(cfg.cfg_path, GetFileExInfoStandard, &info)) return;

  if (force || !filetime_eq(&info.ftLastWriteTime, &cfg.last_write) || info.nFileSizeLow != cfg.last_size) {
    cfg.last_write = info.ftLastWriteTime;
    cfg.last_size = info.nFileSizeLow;
    load_cfg_file(cfg.cfg_path);
  }
}

static int get_log_state_locked(int *out_hex) {
  refresh_cfg_locked(0);
  if (!cfg.enabled) return 0;

  int hex = cfg.hex_all;
  if (!hex) {
    for (int i = 0; i < cfg.exe_count; i++) {
      if (_stricmp(exe, cfg.exe_filters[i]) == 0) {
        hex = 1;
        break;
      }
    }
  }
  if (out_hex) *out_hex = hex;
  return 1;
}

static void L_raw(int force_write, const char *fmt, ...) {
  static char line[12000];
  EnterCriticalSection(&cs);
  refresh_cfg_locked(0);
  if (!force_write && !cfg.enabled) {
    LeaveCriticalSection(&cs);
    return;
  }
  va_list a; va_start(a, fmt);
  int n = snprintf(line, sizeof line, "%10lu %-12s ", GetTickCount(), exe);
  if (n < 0) n = 0;
  if (n < (int)sizeof line - 1) {
    int m = vsnprintf(line + n, sizeof line - n, fmt, a);
    if (m > 0) n += m;
  }
  va_end(a);
  if (n >= (int)sizeof line) n = (int)sizeof line - 1;

  FILE *f = fopen(cfg.log_path, "ab");
  if (f) { fwrite(line, 1, (size_t)n, f); fclose(f); }
  LeaveCriticalSection(&cs);
}

#define L(...) L_raw(0, __VA_ARGS__)

/* ---- UDP stream: one datagram per frame, raw wire bytes, independent of the text log ----
 * Every frame this proxy logs as HEX (and any checksum-verified Pentair frame) is also sent here, so a
 * receiver (socat -> pty -> AqualinkD passive port) sees the conversation that never reached the real bus.
 * The setting is re-read when netio_cfg.txt changes, no restart needed.  Sending never blocks the sim. */
static SOCKET udp_sock = INVALID_SOCKET;
static struct sockaddr_in udp_to;
static int udp_ready, wsa_started;

static void udp_reconfigure_locked(void) {
  char host[128], ps[8];
  int port = 0;
  struct addrinfo hints, *res = NULL;
  u_long nb = 1;

  cfg.udp_dirty = 0;
  if (udp_sock != INVALID_SOCKET) { closesocket(udp_sock); udp_sock = INVALID_SOCKET; }
  udp_ready = 0;

  if (!cfg.udp_spec[0] || !_stricmp(cfg.udp_spec, "off") || !_stricmp(cfg.udp_spec, "none") || !strcmp(cfg.udp_spec, "0"))
    return;
  if (!parse_hostport(cfg.udp_spec, host, sizeof host, &port)) {
    L_raw(1, "udp: bad setting '%s' (want host:port, or off)\n", cfg.udp_spec);
    return;
  }
  if (!wsa_started) {
    WSADATA w;
    if (WSAStartup(MAKEWORD(2, 2), &w) != 0) { L_raw(1, "udp: WSAStartup failed\n"); return; }
    wsa_started = 1;
  }
  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
  snprintf(ps, sizeof ps, "%d", port);
  if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) { L_raw(1, "udp: cannot resolve '%s'\n", host); return; }
  memcpy(&udp_to, res->ai_addr, sizeof udp_to);
  freeaddrinfo(res);
  udp_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (udp_sock == INVALID_SOCKET) { L_raw(1, "udp: socket() failed (%d)\n", WSAGetLastError()); return; }
  ioctlsocket(udp_sock, FIONBIO, &nb);
  udp_ready = 1;
  L_raw(1, "udp: streaming frames to %s:%d\n", host, port);
}

static void udp_send(const unsigned char *d, int n) {
  if (n <= 0) return;
  EnterCriticalSection(&cs);
  refresh_cfg_locked(0);
  if (cfg.udp_dirty) udp_reconfigure_locked();
  if (udp_ready) sendto(udp_sock, (const char*)d, n, 0, (struct sockaddr*)&udp_to, sizeof udp_to);
  LeaveCriticalSection(&cs);
}

static void init(void) {
  if (real) return;
  EnterCriticalSection(&cs);
  if (!real) {
    char p[MAX_PATH];
    GetModuleFileNameA(NULL, p, MAX_PATH);
    char *b = strrchr(p, '\\');
    const char *name = b ? b + 1 : p;
    strncpy(exe, name, sizeof exe - 1);
    exe[sizeof exe - 1] = '\0';

    refresh_cfg_locked(1);

    HMODULE h = LoadLibraryA("NetIO_real.dll");
    if (!h) {
      LeaveCriticalSection(&cs);
      L_raw(1, "cannot load NetIO_real.dll\n");
      ExitProcess(1);
    }
    rLogOn = (LogOn_t)GetProcAddress(h, "RemoteLogOn");
    rLogOff = (LogOff_t)GetProcAddress(h, "RemoteLogOff");
    rStatus = (Status_t)GetProcAddress(h, "RemoteStatus");
    rGetMaster = (GetMsg_t)GetProcAddress(h, "GetMasterMessage");
    rGetMy = (GetMsg_t)GetProcAddress(h, "GetMyMasterMessage");
    rLogOn_i = (LogOn_t)GetProcAddress(h, "RemoteLogOn_iFloVS");
    rLogOff_i = (LogOff_t)GetProcAddress(h, "RemoteLogOff_iFloVS");
    rStatus_i = (Status3_t)GetProcAddress(h, "RemoteStatus_iFloVS");
    rGetMaster_i = (GetMsg_t)GetProcAddress(h, "GetMasterMessage_iFloVS");
    rLogOn_e = (LogOn_t)GetProcAddress(h, "RemoteLogOn_ePumpAc");
    rLogOff_e = (LogOff_t)GetProcAddress(h, "RemoteLogOff_ePumpAc");
    rStatus_e = (Status3_t)GetProcAddress(h, "RemoteStatus_ePumpAc");
    rGetMaster_e = (GetMsg_t)GetProcAddress(h, "GetMasterMessage_ePumpAc");
    real = h;
  }
  LeaveCriticalSection(&cs);
}

// same framing as CommTx, see jandy_wire().  Streamed over UDP if configured, logged as HEX if logging is on.
static void frame(const char *tag, int dest, const unsigned char *d, int n) {
  unsigned char w[0x2bc * 2 + 16];
  int wl = jandy_wire(dest, d, n, w);
  udp_send(w, wl);

  int show_hex = 0;
  EnterCriticalSection(&cs);
  int ok = get_log_state_locked(&show_hex);
  LeaveCriticalSection(&cs);
  if (!ok || !show_hex) return;

  char o[8192];
  int k = 0;
  for (int i = 0; i < wl && k < (int)sizeof o - 16; i++) k += sprintf(o + k, "0x%02x|", w[i]);
  L("%s | HEX: %s\n", tag, o);
}

short RemoteLogOn(int key, int addr, void *info) {
  init();
  short r = rLogOn(key, addr, info);
  char o[400]; int k = 0;
  for (int i = 0; i < 0x80 && k < (int)sizeof o - 4; i++) {
    k += sprintf(o + k, "%02x ", ((unsigned char*)info)[i]);
  }
  L("LOGON addr=0x%02x key=0x%08x slot=%d info: %s\n", addr & 0xff, key, r, o);
  return r;
}

void RemoteLogOff(int addr) {
  init();
  rLogOff(addr);
  L("LOGOFF addr=0x%02x\n", addr & 0xff);
}

void RemoteStatus(int addr, void *buf, int len, int tx) {
  char tag[96];
  init();
  snprintf(tag, sizeof tag, "dev 0x%02x -> master (tx=%d len=%d) To 0x00", addr & 0xff, tx & 0xffff, (short)len);
  frame(tag, 0x00, (const unsigned char*)buf, (short)len);
  rStatus(addr, buf, len, tx);
}

short GetMasterMessage(int addr, void *dest) {
  char tag[96];
  init();
  short n = rGetMaster(addr, dest);
  if (n > 0) {
    snprintf(tag, sizeof tag, "master -> dev 0x%02x (len=%d)      To 0x%02x", addr & 0xff, n, addr & 0xff);
    frame(tag, addr, (const unsigned char*)dest, n);
  }
  return n;
}

short GetMyMasterMessage(int idx, void *dest) {
  char tag[96];
  init();
  short n = rGetMy(idx, dest);
  if (n > 0) {
    int a = ((unsigned char*)real)[0x24000 + (idx & 0xff) * 0x36c + 0xad]; // slot's address byte
    snprintf(tag, sizeof tag, "master -> dev 0x%02x (slot %d, len=%d) To 0x%02x", a, idx & 0xff, n, a);
    frame(tag, a, (const unsigned char*)dest, n);
  }
  return n;
}

/* ---- iFlo VS and ePump AC families ----
 * Same mailbox idea as the generic functions (see NetIO.dll notes), but with 4 slots each, an 18 byte
 * master->device message and no COM transmit.  What the bytes are is not known yet (the real devices use
 * Jandy or Pentair framing), so they are logged as they sit in the table.  The Pentair tag is only a hint
 * based on a5 / ff 00 ff a5 at the start; the checksum result tells you if the hint was right.
 */
static const char *pentair_hint(const unsigned char *d, int n, char *out, size_t outsz) {
  int s = -1;
  if (n >= 4 && d[0] == 0xff && d[1] == 0x00 && d[2] == 0xff && d[3] == 0xa5) s = 3;
  else if (n >= 1 && d[0] == 0xa5) s = 0;
  if (s < 0) { snprintf(out, outsz, "framing unknown"); return out; }
  if (n < s + 8) { snprintf(out, outsz, "pentair? (too short)"); return out; }
  int len = d[s + 5], end = s + 6 + len;                      // a5 ver dest src cmd len data.. chkH chkL
  if (n < end + 2) { snprintf(out, outsz, "pentair? (len %d does not fit)", len); return out; }
  unsigned sum = 0; for (int i = s; i < end; i++) sum += d[i];
  unsigned chk = (d[end] << 8) | d[end + 1];
  snprintf(out, outsz, "pentair To 0x%02x From 0x%02x cmd 0x%02x len %d chk %s%s", d[s + 2], d[s + 3], d[s + 4], len,
           (sum & 0xffff) == chk ? "ok" : "BAD", end + 2 < n ? " (+extra bytes)" : "");
  return out;
}

static void raw_frame(const char *tag, const unsigned char *d, int n) {
  unsigned char pw[300];
  int pl;
  int show_hex = 0;
  if (n < 0) n = 0;
  if (n > 0x80) n = 0x80;
  pl = pentair_wire(d, n, pw);      // only a checksum-verified Pentair frame is streamed, anything else is just logged
  if (pl) udp_send(pw, pl);
  EnterCriticalSection(&cs);
  int ok = get_log_state_locked(&show_hex);
  LeaveCriticalSection(&cs);
  if (!ok || !show_hex) return;

  static char o[2048], hint[160];
  int k = 0;
  if (n < 0) n = 0;
  if (n > 0x80) n = 0x80;
  for (int i = 0; i < n && k < (int)sizeof o - 16; i++) k += sprintf(o + k, "0x%02x|", d[i]);
  L("%s | RAW: %s | %s\n", tag, o, pentair_hint(d, n, hint, sizeof hint));
}

static void logon_line(const char *fam, int addr, int key, int slot, void *info) {
  char o[400]; int k = 0;
  for (int i = 0; i < 0x80 && k < (int)sizeof o - 4; i++) k += sprintf(o + k, "%02x ", ((unsigned char*)info)[i]);
  L("LOGON %s addr=0x%02x key=0x%08x slot=%d info: %s\n", fam, addr & 0xff, key, slot, o);
}

short RemoteLogOn_iFloVS(int key, int addr, void *info) {
  init(); short r = rLogOn_i(key, addr, info); logon_line("iFloVS", addr, key, r, info); return r;
}
void RemoteLogOff_iFloVS(int addr) { init(); rLogOff_i(addr); L("LOGOFF iFloVS addr=0x%02x\n", addr & 0xff); }
// iFlo VS traffic: rebuilt as a real Pentair frame, streamed over UDP and logged next to the raw bytes.
static void iflo_emit(const char *tag, int addr, int to_master, const unsigned char *d, int n) {
  unsigned char w[300];
  int padded = 0, wl;
  if (n < 0) n = 0;
  if (n > 0x80) n = 0x80;
  wl = iflo_pentair_wire(addr & 0xff, to_master, d, n, w, &padded);
  if (!wl) { raw_frame(tag, d, n); return; }          // not understood: keep the raw dump
  udp_send(w, wl);

  int show_hex = 0;
  EnterCriticalSection(&cs);
  int ok = get_log_state_locked(&show_hex);
  LeaveCriticalSection(&cs);
  if (!ok || !show_hex) return;

  char raw[700], hex[1600], pad[32] = "";
  int k = 0, j = 0;
  for (int i = 0; i < n; i++) k += sprintf(raw + k, "0x%02x|", d[i]);
  for (int i = 0; i < wl; i++) j += sprintf(hex + j, "0x%02x|", w[i]);
  if (padded) snprintf(pad, sizeof pad, " (padded %d)", padded);
  L("%s | RAW: %s | Pentair To 0x%02x From 0x%02x cmd 0x%02x len %d%s | HEX: %s\n", tag, raw, w[5], w[6], w[7], w[8], pad, hex);
}

void RemoteStatus_iFloVS(int addr, void *buf, int len) {
  char tag[96]; init();
  snprintf(tag, sizeof tag, "iFloVS dev 0x%02x -> master (len=%d)", addr & 0xff, (short)len);
  iflo_emit(tag, addr, 1, (const unsigned char*)buf, (short)len);
  rStatus_i(addr, buf, len);
}
short GetMasterMessage_iFloVS(int addr, void *dest) {
  char tag[96]; init(); short n = rGetMaster_i(addr, dest);
  if (n > 0) { snprintf(tag, sizeof tag, "iFloVS master -> dev 0x%02x (len=%d)", addr & 0xff, n); iflo_emit(tag, addr, 0, (const unsigned char*)dest, n); }
  return n;
}

short RemoteLogOn_ePumpAc(int key, int addr, void *info) {
  init(); short r = rLogOn_e(key, addr, info); logon_line("ePumpAc", addr, key, r, info); return r;
}
void RemoteLogOff_ePumpAc(int addr) { init(); rLogOff_e(addr); L("LOGOFF ePumpAc addr=0x%02x\n", addr & 0xff); }
void RemoteStatus_ePumpAc(int addr, void *buf, int len) {
  char tag[96]; init();
  snprintf(tag, sizeof tag, "ePumpAc dev 0x%02x -> master (len=%d)", addr & 0xff, (short)len);
  raw_frame(tag, (const unsigned char*)buf, (short)len);
  rStatus_e(addr, buf, len);
}
short GetMasterMessage_ePumpAc(int addr, void *dest) {
  char tag[96]; init(); short n = rGetMaster_e(addr, dest);
  if (n > 0) { snprintf(tag, sizeof tag, "ePumpAc master -> dev 0x%02x (len=%d)", addr & 0xff, n); raw_frame(tag, (const unsigned char*)dest, n); }
  return n;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID x) {
  (void)x;
  if (r == DLL_PROCESS_ATTACH) {
    InitializeCriticalSection(&cs);
    DisableThreadLibraryCalls(h);
  } else if (r == DLL_PROCESS_DETACH) {
    DeleteCriticalSection(&cs);
  }
  return TRUE;
}