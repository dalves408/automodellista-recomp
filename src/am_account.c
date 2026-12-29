/*
 * am_account.c -- recover a player's Insignia account through Auto Modellista's
 * own Xbox Live library, and save it to the console's drive.
 *
 * Ported from CounterStrikeXB's cs_account.c and Halo 2's h2_account.c (same
 * method, insignia-support docs/04-accounts.md). The title's XOnline signs the
 * console in (no players, the account service only) and posts the Dashboard's
 * restoreaccount request; the account record is built from the reply, signed
 * with the console's hard-drive key and the library's K1/K2, and written into a
 * free slot of the drive's account area with the library's own sector
 * functions. The emulated drive then saves it to SaveData\DiskConfig.bin.
 *
 * AM_ACCT=recover runs it, started by Setup Insignia: the gamertag and the
 * 16-digit recovery number come on the pipe whose handle is AM_ACCT_INPUT (two
 * lines), never a file, argument or variable. The number is never logged and
 * is wiped from every buffer once sent; only the gamertag's length is logged.
 * The process ends with a result code (am_account.h). AM_ACCT=reserve with
 * AM_ACCT_NAME=<gamertag> asks whether a gamertag is free: a harmless test of
 * the whole path.
 *
 * Auto Modellista (XDK 5558, no title update) addresses, found by the patterns
 * in insignia-support docs/04-accounts.md ("Finding the pieces"):
 *   0x007954B0  the library's object (CXo); 0 until XOnlineStartup
 *               +0x88 config-sector handle, +0x1C machine account id
 *   0x00280C12  XOnlineStartup(params): the game calls it from its Xbox Live
 *               menu; a recovery run calls it itself if the game has not
 *   0x0027FA21  XOnlineLogon(users[4], services, count, event, &task)
 *   0x0027FA00  XOnlineTaskContinue(task): 0 while running, then the result
 *   0x0027FA0B  XOnlineTaskClose(task)
 *   0x00293863  CXo XRL post (thiscall, 12 arguments, Counter-Strike's order:
 *               service, path, reply, reply size, 0, 0, body, body length,
 *               timeout, event, task block, address override; its callers
 *               post /xbos/Offering*.ashx)
 *   0x0027B99D  config sector read (handle, index, buffer, 0x1EC): nonzero = ok
 *   0x0027BA54  config sector write (same arguments)
 *   0x00973E84, 0x00973E70  K1, K2 (XON_RD; the pair the signer's code uses,
 *               insignia-support docs/08-automodellista.md section 6)
 *   kernel thunks: KeQuerySystemTime 0x002BC0E0, KeDelayExecutionThread
 *               0x002BC1C8, PsCreateSystemThreadEx 0x002BC2A8
 *   Config-sector indexes: 1 = the machine account, 3 = the user account
 *   directory (8 entries of 12 bytes: in-use dword, 8-byte confounder),
 *   4..11 = the eight account slots (the library's own save, sub_00286767,
 *   reads and writes them the same way).
 */
#define _CRT_RAND_S                 /* rand_s: the directory entry's confounder */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "recomp/gen/recomp_types.h"
#include "am_account.h"

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
recomp_func_t recomp_lookup_kernel(uint32_t xbox_va);
int xbox_ConsoleHdKey(uint8_t out[16]);
VOID __stdcall xbox_XcHMAC(const UCHAR *Key, ULONG KeyLength, const UCHAR *Data1, ULONG Data1Length,
                           const UCHAR *Data2, ULONG Data2Length, UCHAR *Digest);
VOID __stdcall xbox_XcDESKeyParity(PUCHAR Key, ULONG KeyLength);
VOID __stdcall xbox_XcKeyTable(ULONG CipherSelect, PVOID KeyTable, const UCHAR *Key);
VOID __stdcall xbox_XcBlockCryptCBC(ULONG CipherSelect, ULONG OutputLength, PVOID Output, PVOID Input,
                                    PVOID KeyTable, ULONG Operation, PVOID FeedbackVector);
void am_log_drain(void);            /* main.c: every log line out before the process ends */

#define VA_CXO           0x007954B0u
#define VA_STARTUP       0x00280C12u
#define VA_LOGON         0x0027FA21u
#define VA_TASK_CONTINUE 0x0027FA00u
#define VA_TASK_CLOSE    0x0027FA0Bu
#define VA_XRL_POST      0x00293863u
#define VA_SECTOR_READ   0x0027B99Du
#define VA_SECTOR_WRITE  0x0027BA54u
#define VA_K1            0x00973E84u
#define VA_K2            0x00973E70u
#define THUNK_KEQST      0x002BC0E0u
#define THUNK_KEDELAY    0x002BC1C8u
#define THUNK_PSCREATE   0x002BC2A8u
#define CXO_CONFIG       0x88u
#define CXO_MACHINE_ID   0x1Cu
#define SERVICE_ACCOUNT  5u
#define COUNTRY_US       103u          /* the XONLINE country code for the US */
#define FAKE_RETURN      0xFFFF0000u   /* never returned to: the callee only pops it */
#define SECTOR_DATA      0x1ECu        /* a config sector's data part */
#define RECORD_SIZE      0x6Cu         /* a user account record */
#define REPLY_SIZE       0x400u

enum { MODE_NONE, MODE_RESERVE, MODE_RECOVER };
enum { ST_OFF, ST_WAIT, ST_STARTUP, ST_LOGON, ST_SEND, ST_REPLY, ST_SAVE, ST_DONE };
static int s_mode, s_state = ST_OFF, s_result = AM_ACCT_ERR_OTHER;
static ULONGLONG s_t0;
static volatile LONG s_busy, s_logon_called;
static uint32_t s_users, s_services, s_task_slot, s_xrl, s_body, s_resp, s_body_len, s_logon_task;
static char s_name[32], s_card[32];
static uint8_t s_machine[8];
static unsigned s_delay_ms = 20000;   /* AM_ACCT_DELAY_MS: the game boots to its title first */

static void finish(void);

/* ---- input ------------------------------------------------------------------ */
#ifndef _WIN32
/* On Linux Setup Insignia passes a plain pipe descriptor, not a toolkit handle. */
#include <unistd.h>
#define ACCT_PIPE int
#define ACCT_OPEN(h) ((int)strtol((h), NULL, 10))
#define ACCT_READ(p, c) (read((p), (c), 1) == 1)
#define ACCT_CLOSE(p) close(p)
#else
#define ACCT_PIPE HANDLE
#define ACCT_OPEN(h) ((HANDLE)(uintptr_t)_strtoui64((h), NULL, 10))
static int acct_read1(HANDLE h, char *c) { DWORD got; return ReadFile(h, c, 1, &got, NULL) && got == 1; }
#define ACCT_READ(p, c) acct_read1((p), (c))
#define ACCT_CLOSE(p) CloseHandle(p)
#endif

static int read_line(ACCT_PIPE h, char *out, unsigned cap)
{
    unsigned n = 0;
    char c;
    while (ACCT_READ(h, &c)) {
        if (c == '\n') break;
        if (c == '\r') continue;
        if (n + 1 < cap) out[n++] = c;
    }
    out[n] = 0;
    return n > 0;
}

/* The two lines Setup Insignia writes: gamertag, then the number (digits only kept). */
static int read_recover_input(void)
{
    const char *h = getenv("AM_ACCT_INPUT");
    char raw[64];
    ACCT_PIPE pipe;
    unsigned i, n = 0;
    if (!h || !*h) return 0;
    pipe = ACCT_OPEN(h);
    if (!read_line(pipe, s_name, sizeof s_name)) { ACCT_CLOSE(pipe); return 0; }
    read_line(pipe, raw, sizeof raw);
    ACCT_CLOSE(pipe);
    for (i = 0; raw[i] && n + 1 < sizeof s_card; i++)
        if (raw[i] >= '0' && raw[i] <= '9') s_card[n++] = raw[i];
    s_card[n] = 0;
    SecureZeroMemory(raw, sizeof raw);
    return n >= 12;
}

int am_account_enabled(void)
{
    static int on = -1;
    if (on < 0) {
        const char *m = getenv("AM_ACCT"), *dl = getenv("AM_ACCT_DELAY_MS");
        on = 0;
        if (dl && *dl) s_delay_ms = (unsigned)strtoul(dl, NULL, 0);
        if (m && !_stricmp(m, "reserve")) {
            const char *n = getenv("AM_ACCT_NAME");
            if (n && *n && strlen(n) < sizeof s_name) {
                strcpy(s_name, n);
                s_mode = MODE_RESERVE;
                fprintf(stderr, "[ACCT] gamertag check\n");
            }
        } else if (m && !_stricmp(m, "recover")) {
            s_mode = MODE_RECOVER;
            if (!read_recover_input()) {
                fprintf(stderr, "[ACCT] account recovery: no gamertag and number on the input pipe\n");
                s_result = AM_ACCT_ERR_INPUT;
                s_state = ST_DONE;
                finish();
            }
            fprintf(stderr, "[ACCT] account recovery for a gamertag of %u characters\n", (unsigned)strlen(s_name));
        }
        if (s_mode != MODE_NONE) { s_state = ST_WAIT; on = 1; }
    }
    return on;
}

/* ---- calling guest code ------------------------------------------------------ */
/* Call a translated guest function (or a kernel export, by the synthetic address
 * its thunk slot holds) as generated code does: arguments pushed right to left,
 * a return address, ecx for thiscall. Whatever the callee pops, esp is put back. */
static uint32_t gcall(uint32_t va, uint32_t ecx, int n, const uint32_t *args)
{
    recomp_func_t f = recomp_lookup(va);
    uint32_t esp = g_esp;
    int i;
    if (!f) f = recomp_lookup_kernel(va);
    if (!f) { fprintf(stderr, "[ACCT] no translated function at %08X\n", va); return 0x80004005u; }
    for (i = n - 1; i >= 0; i--) { g_esp -= 4; MEM32(g_esp) = args[i]; }
    g_esp -= 4; MEM32(g_esp) = FAKE_RETURN;
    g_ecx = ecx;
    f();
    g_esp = esp;
    return g_eax;
}

static uint32_t galloc(uint32_t size)
{
    uint32_t va = xbox_HeapAlloc(size, 16), i;
    for (i = 0; va && i < size; i++) MEM8(va + i) = 0;
    return va;
}

static uint32_t gstring(const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1, va = galloc(n), i;
    for (i = 0; va && i < n; i++) MEM8(va + i) = (uint8_t)s[i];
    return va;
}

static void gzero(uint32_t va, uint32_t n)
{
    uint32_t i;
    for (i = 0; va && i < n; i++) MEM8(va + i) = 0;
}

static void log_hr(const char *what, uint32_t hr) { fprintf(stderr, "[ACCT] %s: 0x%08X\n", what, hr); }

/* ---- request bodies ------------------------------------------------------------ */
/* A string as the library's writer puts it: 2-byte length, then the bytes. */
static uint32_t put_string(uint32_t p, const char *s)
{
    uint32_t n = (uint32_t)strlen(s), i;
    MEM8(p) = (uint8_t)n; MEM8(p + 1) = (uint8_t)(n >> 8);
    for (i = 0; i < n; i++) MEM8(p + 2 + i) = (uint8_t)s[i];
    return p + 2 + n;
}

/* Every account request starts with the console's machine account id. */
static uint32_t put_machine_id(uint32_t p)
{
    int k;
    for (k = 0; k < 8; k++) MEM8(p + k) = s_machine[k];
    return p + 8;
}

static void build_reserve_body(void)
{
    uint32_t p = put_machine_id(s_body);
    MEM8(p) = (uint8_t)COUNTRY_US; p += 1;
    MEM8(p) = 5; MEM8(p + 1) = 0; p += 2;               /* names to suggest if taken */
    p = put_string(p, s_name);
    s_body_len = p - s_body;
}

/* The Dashboard's recovery form, in the order its request sends the fields:
 * gamertag, phone area code, phone number, extension, postal code, name, and
 * the card number. Insignia checks only the gamertag and its 16-digit number
 * (its guide says to fill the rest with anything). */
static void build_recover_body(void)
{
    uint32_t p = put_machine_id(s_body);
    p = put_string(p, s_name);
    p = put_string(p, "555");
    p = put_string(p, "5555555");
    p = put_string(p, "");
    p = put_string(p, "98052");
    p = put_string(p, "Insignia Player");
    p = put_string(p, s_card);
    s_body_len = p - s_body;
    SecureZeroMemory(s_card, sizeof s_card);
}

/* A failed post leaves the server's headers in the reply buffer; X-Err names the reason. */
static uint32_t reply_error(void)
{
    char t[REPLY_SIZE + 1];
    uint32_t i;
    char *e;
    for (i = 0; i < REPLY_SIZE; i++) { uint8_t c = MEM8(s_resp + i); t[i] = (char)(c ? c : '\n'); }
    t[REPLY_SIZE] = 0;
    e = strstr(t, "X-Err: ");
    return e ? (uint32_t)strtoul(e + 7, NULL, 16) : 0;
}

/* reservename only: its reply holds nothing secret (suggested names). */
static void log_reply_headers(void)
{
    uint32_t i;
    fprintf(stderr, "[ACCT] reply: ");
    for (i = 0; i < 200; i++) { uint8_t c = MEM8(s_resp + i); fputc(c >= 0x20 && c < 0x7F ? c : ' ', stderr); }
    fputc('\n', stderr);
}

/* ---- the record ------------------------------------------------------------------ */
/* As the Dashboard builds it from the restoreaccount reply: id (reply +0x00, 8
 * bytes), gamertag (+0x0C), Kerberos names (reply +0x18 -> +0x24, 20 bytes;
 * reply +0x2C -> +0x38, 24 bytes), account key (reply +0x08 -> +0x50, 16
 * bytes), time saved (+0x60, two-second units since 2000-01-01). */
static void build_record(uint8_t *rec)
{
    uint32_t i;
    FILETIME ft;
    unsigned long long t;
    memset(rec, 0, RECORD_SIZE);
    for (i = 0; i < 8; i++) rec[i] = MEM8(s_resp + i);
    for (i = 0; i < 16 && s_name[i]; i++) rec[0x0C + i] = (uint8_t)s_name[i];
    for (i = 0; i < 20; i++) rec[0x24 + i] = MEM8(s_resp + 0x18 + i);
    for (i = 0; i < 24; i++) rec[0x38 + i] = MEM8(s_resp + 0x2C + i);
    for (i = 0; i < 16; i++) rec[0x50 + i] = MEM8(s_resp + 0x08 + i);
    GetSystemTimeAsFileTime(&ft);
    t = ((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) + 0xFE40A38D010495A0ull;
    t /= 20000000ull;
    rec[0x60] = (uint8_t)t; rec[0x61] = (uint8_t)(t >> 8); rec[0x62] = (uint8_t)(t >> 16); rec[0x63] = (uint8_t)(t >> 24);
}

/* Signed as the library signs it (checked against a real console's drive):
 * +0x64 = the first 8 bytes of HMAC-SHA1(hd, record[0..0x63]) with the account
 * key in the clear; then the key at +0x50 is encrypted with 3DES-CBC, IV = the
 * slot's confounder, key = HMAC-SHA1(K1, hd)[0..3] | HMAC-SHA1(K2, hd). The
 * same check Setup Insignia makes on a drive's accounts. */
static int sign_record(uint8_t *rec, const uint8_t confounder[8])
{
    uint8_t hd[16], d[20], k1[16], k2[16], key24[24], iv[8], out[16], table[1024];
    int i;
    if (!xbox_ConsoleHdKey(hd)) return 0;
    for (i = 0; i < 16; i++) { k1[i] = MEM8(VA_K1 + i); k2[i] = MEM8(VA_K2 + i); }
    rec[0x1F] &= 0x0F;
    memset(rec + 8, 0, 4);
    xbox_XcHMAC(hd, 16, rec, 0x64, NULL, 0, d);
    memcpy(rec + 0x64, d, 8);
    xbox_XcHMAC(k1, 16, hd, 16, NULL, 0, d); memcpy(key24, d, 4);
    xbox_XcHMAC(k2, 16, hd, 16, NULL, 0, d); memcpy(key24 + 4, d, 20);
    xbox_XcDESKeyParity(key24, 24);
    xbox_XcKeyTable(1, table, key24);
    memcpy(iv, confounder, 8);
    xbox_XcBlockCryptCBC(1, 16, out, rec + 0x50, table, 1, iv);
    memcpy(rec + 0x50, out, 16);
    SecureZeroMemory(hd, sizeof hd); SecureZeroMemory(key24, sizeof key24);
    SecureZeroMemory(table, sizeof table); SecureZeroMemory(d, sizeof d); SecureZeroMemory(out, sizeof out);
    return 1;
}

static int sector_io(uint32_t va, uint32_t cxo, uint32_t index, uint32_t buf)
{
    uint32_t a[4] = { MEM32(cxo + CXO_CONFIG), index, buf, SECTOR_DATA };
    return gcall(va, 0, 4, a) != 0;
}

/* The Dashboard's save: the slot already holding this account, else the first
 * free one; a fresh confounder, the record signed with it, then the slot and
 * the directory written back. */
static int save_record(uint32_t cxo, uint8_t *rec)
{
    uint32_t dir = galloc(SECTOR_DATA), users = galloc(8 * SECTOR_DATA), slot = 8, i;
    uint8_t conf[8];
    unsigned int r;
    if (!dir || !users) return AM_ACCT_ERR_SAVE;
    if (!sector_io(VA_SECTOR_READ, cxo, 3, dir)) fprintf(stderr, "[ACCT] no account directory yet: starting one\n");
    for (i = 0; i < 8; i++)
        if (!sector_io(VA_SECTOR_READ, cxo, 4 + i, users + i * SECTOR_DATA))
            gzero(users + i * SECTOR_DATA, SECTOR_DATA);
    for (i = 0; i < 8 && slot == 8; i++)
        if (MEM32(dir + 12 * i) && !memcmp((const void *)XBOX_PTR(users + i * SECTOR_DATA), rec, 8))
            slot = i;
    if (slot < 8) fprintf(stderr, "[ACCT] the account is already in slot %u: replacing it\n", slot);
    for (i = 0; i < 8 && slot == 8; i++)
        if (!MEM32(dir + 12 * i)) slot = i;
    if (slot == 8) { gzero(users, 8 * SECTOR_DATA); return AM_ACCT_ERR_FULL; }
    for (i = 0; i < 8; i += 4) { rand_s(&r); memcpy(conf + i, &r, 4); }
    if (!sign_record(rec, conf)) {
        fprintf(stderr, "[ACCT] no hard-drive key: cannot sign the account\n");
        gzero(users, 8 * SECTOR_DATA);
        return AM_ACCT_ERR_SAVE;
    }
    {
        uint32_t ub = users + slot * SECTOR_DATA, de = dir + 12 * slot;
        int ok;
        gzero(ub, SECTOR_DATA);
        for (i = 0; i < RECORD_SIZE; i++) MEM8(ub + i) = rec[i];
        for (i = 0; i < 8; i++) MEM8(de + 4 + i) = conf[i];
        MEM32(de) = 1;
        ok = sector_io(VA_SECTOR_WRITE, cxo, 4 + slot, ub) && sector_io(VA_SECTOR_WRITE, cxo, 3, dir);
        gzero(users, 8 * SECTOR_DATA);                         /* the keys do not linger */
        if (!ok) return AM_ACCT_ERR_SAVE;
    }
    fprintf(stderr, "[ACCT] account saved in slot %u\n", slot);
    return AM_ACCT_OK;
}

/* The machine account id: the first 8 bytes of the drive's machine account
 * record (config index 1), what the library signs in with. A full sign-in also
 * copies it to CXo+0x1C; one that reuses cached tickets may not, so the record
 * is the source and the copy a fallback. Logged: which source, never the id. */
static int load_machine_id(uint32_t cxo)
{
    uint32_t buf = galloc(SECTOR_DATA), k;
    int have = buf && sector_io(VA_SECTOR_READ, cxo, 1, buf);
    for (k = 0; have && k < 8; k++) s_machine[k] = MEM8(buf + k);
    if (have && !memcmp(s_machine, "\0\0\0\0\0\0\0\0", 8)) have = 0;
    if (!have && (MEM32(cxo + CXO_MACHINE_ID) || MEM32(cxo + CXO_MACHINE_ID + 4))) {
        for (k = 0; k < 8; k++) s_machine[k] = MEM8(cxo + CXO_MACHINE_ID + k);
        have = 2;
    }
    gzero(buf, SECTOR_DATA);
    if (have) fprintf(stderr, "[ACCT] machine account from %s\n", have == 1 ? "the drive's record" : "the library");
    else fprintf(stderr, "[ACCT] no machine account on the drive (config index 1) or in the library\n");
    return have != 0;
}

/* ---- the steps ------------------------------------------------------------------- */
static void step(void)
{
    uint32_t cxo = MEM32(VA_CXO), hr;
    switch (s_state) {
    case ST_WAIT:
        s_users = galloc(4 * 0x70); s_services = galloc(16); s_task_slot = galloc(16);
        s_xrl = galloc(0x400); s_body = galloc(0x200); s_resp = galloc(REPLY_SIZE + 16);
        if (!s_users || !s_services || !s_task_slot || !s_xrl || !s_body || !s_resp) {
            fprintf(stderr, "[ACCT] out of guest memory\n"); s_state = ST_DONE; return;
        }
        MEM32(s_services) = SERVICE_ACCOUNT;
        s_state = ST_STARTUP;
        /* fall through */
    case ST_STARTUP:
        if (!cxo) {   /* the game starts its library from its Xbox Live menu: start it here */
            uint32_t a[1] = { 0 };
            hr = gcall(VA_STARTUP, 0, 1, a);
            cxo = MEM32(VA_CXO);
            log_hr("the Xbox Live library started", hr);
            if ((int32_t)hr < 0 || !cxo) { s_result = AM_ACCT_ERR_LOGON; s_state = ST_DONE; return; }
        } else
            fprintf(stderr, "[ACCT] the Xbox Live library is already running\n");
        {
            uint32_t a[5] = { s_users, s_services, 1, 0, s_task_slot };
            hr = gcall(VA_LOGON, 0, 5, a);
            InterlockedExchange(&s_logon_called, 1);
        }
        log_hr("signing in to Xbox Live (console only, account service)", hr);
        if ((int32_t)hr < 0) { s_result = AM_ACCT_ERR_LOGON; s_state = ST_DONE; return; }
        s_logon_task = MEM32(s_task_slot);
        s_state = ST_LOGON;
        return;
    case ST_LOGON: {
        uint32_t a[1] = { s_logon_task };
        hr = gcall(VA_TASK_CONTINUE, 0, 1, a);
        if (hr == 0) return;                                /* running */
        log_hr("signed in", hr);
        if ((int32_t)hr < 0) { s_result = AM_ACCT_ERR_LOGON; s_state = ST_DONE; return; }
        if (!load_machine_id(cxo)) { s_result = AM_ACCT_ERR_LOGON; s_state = ST_DONE; return; }
        if (s_mode == MODE_RECOVER) build_recover_body(); else build_reserve_body();
        s_state = ST_SEND;
        return;
    }
    case ST_SEND: {
        uint32_t path = gstring(s_mode == MODE_RECOVER ? "/xuacs/restoreaccount.ashx" : "/xuacs/reservename.ashx");
        uint32_t a[12] = { SERVICE_ACCOUNT, path, s_resp, REPLY_SIZE, 0, 0, s_body, s_body_len,
                           60000, 0, s_xrl, 0 };
        hr = gcall(VA_XRL_POST, cxo, 12, a);
        log_hr("request sent", hr);
        if ((int32_t)hr < 0) { gzero(s_body, s_body_len); s_result = AM_ACCT_ERR_NETWORK; s_state = ST_DONE; return; }
        s_state = ST_REPLY;
        return;
    }
    case ST_REPLY: {
        uint32_t a[1] = { s_xrl };
        hr = gcall(VA_TASK_CONTINUE, 0, 1, a);
        if (hr == 0) return;
        gzero(s_body, s_body_len);                                   /* the number does not linger */
        log_hr("reply", hr);
        if ((int32_t)hr < 0) {
            uint32_t err = reply_error();
            fprintf(stderr, "[ACCT] the server refused the request (X-Err %08X)\n", err);
            if (s_mode == MODE_RESERVE) log_reply_headers();
            gzero(s_resp, REPLY_SIZE);
            s_result = err ? AM_ACCT_ERR_REFUSED : AM_ACCT_ERR_NETWORK;
            s_state = ST_DONE;
            return;
        }
        if (s_mode == MODE_RESERVE) { log_reply_headers(); s_result = AM_ACCT_OK; s_state = ST_DONE; return; }
        s_state = ST_SAVE;
        return;
    }
    case ST_SAVE: {
        uint8_t rec[RECORD_SIZE];
        build_record(rec);
        gzero(s_resp, REPLY_SIZE);
        s_result = save_record(cxo, rec);
        SecureZeroMemory(rec, sizeof rec);
        s_state = ST_DONE;
        return;
    }
    default:
        return;
    }
}

/* Recovery is all this run is for: report and end the process. The emulated
 * drive has already written the account area to SaveData\DiskConfig.bin. */
static void finish(void)
{
    if (s_mode != MODE_RECOVER) return;
    fprintf(stderr, "[ACCT] account recovery finished: result %d\n", s_result);
    {   /* Android: an Activity's process has no exit code anyone gets, so the number goes into the file
         * IdentityActivity.java named. */
        const char *p = getenv("AM_ACCT_RESULT");
        FILE *f = p && *p ? fopen(p, "w") : NULL;
        if (f) { fprintf(f, "%d\n", s_result); fclose(f); }
    }
    am_log_drain();
    TerminateProcess(GetCurrentProcess(), (UINT)s_result);
}

/* The account thread: a guest thread of its own (PsCreateSystemThreadEx with
 * AM_ACCOUNT_THREAD_VA, mapped back here by am_account_override). Between steps
 * it waits with the guest's KeDelayExecutionThread, so the network stack runs. */
static void account_thread(void)
{
    uint32_t interval = galloc(8);
    ULONGLONG start = GetTickCount64();
    fprintf(stderr, "[ACCT] account thread running\n");
    MEM32(interval) = (uint32_t)-500000; MEM32(interval + 4) = 0xFFFFFFFFu;   /* 50 ms, relative */
    while (s_state != ST_DONE) {
        uint32_t a[3] = { 0, 0, interval };
        step();
        if (s_state != ST_DONE && GetTickCount64() - start > 120000) {
            fprintf(stderr, "[ACCT] no answer in 2 minutes\n");
            s_result = AM_ACCT_ERR_NETWORK;
            s_state = ST_DONE;
        }
        if (s_state != ST_DONE) gcall(MEM32(THUNK_KEDELAY), 0, 3, a);
    }
    gzero(s_body, 0x200);
    gzero(s_resp, REPLY_SIZE);
    fprintf(stderr, "[ACCT] account thread done (result %d)\n", s_result);
    finish();
    g_eax = 0;
}

/* From the game's KeQuerySystemTime calls: once the game has run a while, start
 * the account thread from a thread at PASSIVE level. */
static int s_thread_started;
static void tick(void)
{
    static ULONGLONG last;
    if (s_state == ST_OFF || s_state == ST_DONE || s_thread_started) return;
    if (!s_t0) { s_t0 = GetTickCount64(); fprintf(stderr, "[ACCT] waiting %u ms for the game to start\n", s_delay_ms); }
    if (GetTickCount64() - s_t0 < (ULONGLONG)s_delay_ms) return;
    if (!g_fs_base || MEM8(g_fs_base + 0x24) != 0) {                  /* IRQL above PASSIVE */
        if (GetTickCount64() - last > 15000) { last = GetTickCount64(); fprintf(stderr, "[ACCT] waiting: raised IRQL\n"); }
        return;
    }
    if (InterlockedCompareExchange(&s_busy, 1, 0)) return;
    s_thread_started = 1;
    {
        uint32_t r[9], handle = galloc(8), tid = galloc(8), hr;
        r[0] = g_eax; r[1] = g_ecx; r[2] = g_edx; r[3] = g_ebx; r[4] = g_esp;
        r[5] = g_ebp; r[6] = g_esi; r[7] = g_edi; r[8] = g_eflags;
        g_esp -= 64;
        {
            /* handle, extension size, kernel stack, TLS size, thread id,
             * start routine, start context, suspended, debugger, system routine */
            uint32_t a[10] = { handle, 0, 0, 0, tid, 0, 0, 0, 0, AM_ACCOUNT_THREAD_VA };
            hr = gcall(MEM32(THUNK_PSCREATE), 0, 10, a);
        }
        g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3]; g_esp = r[4];
        g_ebp = r[5]; g_esi = r[6]; g_edi = r[7]; g_eflags = r[8];
        log_hr("account thread created", hr);
        /* Hold the game's main thread until the logon call has been made: with
         * the main loop running on, Halo 2's logon never reached DNS. */
        {
            ULONGLONG t = GetTickCount64();
            while (!s_logon_called && s_state != ST_DONE && GetTickCount64() - t < 15000) Sleep(1);
        }
    }
    InterlockedExchange(&s_busy, 0);
}

/* The tick runs before the real KeQuerySystemTime bridge (RECOMP_ICALL looks
 * up and calls back to back on the same thread). */
static __declspec(thread) uint32_t t_kernel_va;
static void kernel_tick_hook(void)
{
    uint32_t va = t_kernel_va;
    recomp_func_t bridge;
    tick();
    bridge = recomp_lookup_kernel(va);
    if (bridge) bridge();
}

void (*am_account_override(uint32_t xbox_va))(void)
{
    if (xbox_va < 0xFE000000u || !am_account_enabled()) return NULL;   /* kernel range only: cheap */
    if (xbox_va == AM_ACCOUNT_THREAD_VA) return account_thread;
    if (s_state != ST_OFF && s_state != ST_DONE && !s_thread_started && xbox_va == MEM32(THUNK_KEQST)) {
        t_kernel_va = xbox_va;
        return kernel_tick_hook;
    }
    return NULL;
}
