/* The hi-res texture pack's download helper (after Halo 2 Recomp's and Marvel vs. Capcom 2's installers). Shared installer transport. Partial files survive Setup/process restarts.
 * No UI: Inno owns the wizard and consumes ASCII progress. --install/--check <game folder> is Config's TEXTURES page
 * (the whole install: download, unpack, check, swap in; see below).
 * All remote bytes are untrusted until size AND pinned SHA-256 match. */
#define UNICODE
#define _UNICODE
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>

#define CAP 32768
static wchar_t url[CAP], cache[CAP], local[CAP], cancel_file[CAP], expected_hash[65];
static wchar_t partial[CAP], complete[CAP], validator[CAP];
static uint64_t expected_size;
static HANDLE parent;
static volatile LONG cancelled, phase;
static volatile LONG64 progress;
static PVOID volatile active_request;
static const char *error_text = "Download failed. Saved progress can be resumed by running Setup again.";
enum { CHECKING, WAITING, DOWNLOADING, RESUMING, VERIFYING, RESTARTING, EXTRACTING, INSTALLING };
static const char *phases[] = { "CHECKING", "WAITING", "DOWNLOADING", "RESUMING", "VERIFYING", "RESTARTING",
                                "EXTRACTING", "INSTALLING" };
static int ready_local;

static int stopped(void)
{
    if (InterlockedCompareExchange(&cancelled, 0, 0)) return 1;
    if ((parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) ||
        (cancel_file[0] && GetFileAttributesW(cancel_file) != INVALID_FILE_ATTRIBUTES)) {
        InterlockedExchange(&cancelled, 1);
        return 1;
    }
    return 0;
}

static void status(int p, uint64_t bytes)
{
    InterlockedExchange(&phase, p);
    InterlockedExchange64(&progress, (LONG64)bytes);
}

static int valid_file(const wchar_t *path)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    HANDLE file = INVALID_HANDLE_VALUE;
    LARGE_INTEGER size;
    unsigned char result[32], *buffer = NULL;
    wchar_t hex[65];
    DWORD got;
    uint64_t total = 0;
    int ok = 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) goto done;
    if (!GetFileSizeEx(file, &size) || (uint64_t)size.QuadPart != expected_size) goto done;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0 ||
        BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) < 0) goto done;
    buffer = malloc(1024 * 1024);
    if (!buffer) goto done;
    status(VERIFYING, 0);
    for (;;) {
        if (stopped()) goto done;
        if (!ReadFile(file, buffer, 1024 * 1024, &got, NULL)) goto done;
        if (!got) break;
        if (BCryptHashData(hash, buffer, got, 0) < 0) goto done;
        total += got;
        InterlockedExchange64(&progress, (LONG64)total);
    }
    if (BCryptFinishHash(hash, result, sizeof result, 0) < 0) goto done;
    for (int i = 0; i < 32; ++i) swprintf_s(hex + i * 2, 65 - i * 2, L"%02x", result[i]);
    ok = total == expected_size && !_wcsicmp(hex, expected_hash);
done:
    free(buffer);
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    return ok;
}

static void close_request(void)
{
    HINTERNET request = InterlockedExchangePointer(&active_request, NULL);
    if (request) WinHttpCloseHandle(request);
}

static int read_validator(wchar_t *value, DWORD count)
{
    HANDLE f = CreateFileW(validator, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD bytes = 0;
    value[0] = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    int ok = ReadFile(f, value, (count - 1) * sizeof(wchar_t), &bytes, NULL);
    CloseHandle(f);
    if (!ok || bytes % sizeof(wchar_t)) return 0;
    value[bytes / sizeof(wchar_t)] = 0;
    /* Only a quoted strong ETag can be sent back as an HTTP header. */
    return value[0] == L'"' && !wcschr(value, L'\r') && !wcschr(value, L'\n');
}

static void save_validator(HINTERNET request)
{
    wchar_t value[2048];
    DWORD bytes = sizeof value;
    DeleteFileW(validator);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_ETAG, NULL, value, &bytes, NULL) || value[0] != L'"') return;
    HANDLE f = CreateFileW(validator, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wrote;
        WriteFile(f, value, (DWORD)(wcslen(value) * sizeof(wchar_t)), &wrote, NULL);
        CloseHandle(f);
    }
}

/* One connection. Retry reconnects through the ORIGINAL URL, including after
 * GitHub's signed redirect expires. Return 0 success, 1 transient, 3 permanent. */
static int transfer(void)
{
    URL_COMPONENTS parts = { sizeof parts };
    wchar_t host[1024], path[CAP], extra[CAP], headers[2300], etag[2048], range[256];
    HINTERNET session = NULL, connection = NULL, request = NULL;
    HANDLE file = INVALID_HANDLE_VALUE;
    LARGE_INTEGER size, zero = {0};
    DWORD code, count, length, wrote;
    uint64_t offset, begin, end, total;
    unsigned char buffer[65536];
    int result = 1;
    parts.lpszHostName = host; parts.dwHostNameLength = 1024;
    parts.lpszUrlPath = path; parts.dwUrlPathLength = CAP;
    parts.lpszExtraInfo = extra; parts.dwExtraInfoLength = CAP;
    if (!WinHttpCrackUrl(url, 0, 0, &parts) || parts.dwUserNameLength || parts.dwPasswordLength) return 3;
    if (parts.nScheme != INTERNET_SCHEME_HTTPS &&
        !(parts.nScheme == INTERNET_SCHEME_HTTP && (!wcscmp(host,L"127.0.0.1") || !wcscmp(host,L"localhost")))) {
        error_text = "An HTTPS download URL is required."; return 3;
    }
    if (wcscat_s(path, CAP, extra)) return 3;
    session = WinHttpOpen(L"AutoModellistaRecomp-Setup/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) goto done;
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 15000);
    connection = WinHttpConnect(session, host, parts.nPort, 0);
    if (!connection) goto done;
    request = WinHttpOpenRequest(connection, L"GET", path, NULL, WINHTTP_NO_REFERER,
                                 WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!request) goto done;
    InterlockedExchangePointer(&active_request, request);
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    file = CreateFileW(partial, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size)) {
        error_text = "The download cache could not be written. Check free disk space and permissions.";
        result = 3; goto done;
    }
    offset = (uint64_t)size.QuadPart;
    if (offset >= expected_size) {
        if (!SetFilePointerEx(file, zero, NULL, FILE_BEGIN) || !SetEndOfFile(file)) goto done;
        offset = 0;
    }
    wcscpy_s(headers, 2300, L"Accept-Encoding: identity\r\n");
    if (offset) {
        swprintf_s(range, 256, L"Range: bytes=%llu-\r\n", (unsigned long long)offset);
        wcscat_s(headers, 2300, range);
        if (read_validator(etag, 2048)) {
            wcscat_s(headers, 2300, L"If-Range: "); wcscat_s(headers, 2300, etag); wcscat_s(headers, 2300, L"\r\n");
        }
    }
    status(offset ? RESUMING : DOWNLOADING, offset);
    if (offset) printf("EVENT Resume offset=%llu\n", (unsigned long long)offset);
    if (stopped() || !WinHttpSendRequest(request, headers, (DWORD)-1, NULL, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, NULL)) goto done;
    count = sizeof code;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &count, NULL)) goto done;
    if (code == 206) {
        count = sizeof range;
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_RANGE, NULL, range, &count, NULL) ||
            swscanf_s(range, L"bytes %llu-%llu/%llu", &begin, &end, &total) != 3 ||
            begin != offset || total != expected_size || end < begin || end >= total) {
            error_text = "The server returned an invalid download range. Saved data was not appended.";
            result = 3; goto done;
        }
        /* A request for the remaining payload must return the entire remainder. */
        if (end + 1 != expected_size) { result = 3; goto done; }
    } else if (code == 200) {
        /* A server ignoring Range (or an If-Range mismatch) sent a FULL file.
         * Truncate before writing; never append the full file to a prefix. */
        if (offset) {
            if (!SetFilePointerEx(file, zero, NULL, FILE_BEGIN) || !SetEndOfFile(file)) goto done;
            offset = 0;
            status(RESTARTING, 0);
        }
    } else if (code == 416 && offset) {
        if (SetFilePointerEx(file, zero, NULL, FILE_BEGIN) && SetEndOfFile(file)) DeleteFileW(validator);
        goto done;
    } else {
        error_text = "The server did not provide the texture pack. Retry to resume the saved download.";
        goto done;
    }
    count = sizeof range;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, NULL, range, &count, NULL) &&
        _wcstoui64(range, NULL, 10) != expected_size - offset) {
        error_text = "The server returned an unexpected texture pack size.";
        result = 3; goto done;
    }
    save_validator(request);
    size.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(file, size, NULL, FILE_BEGIN)) goto done;
    while (!stopped()) {
        if (!WinHttpReadData(request, buffer, sizeof buffer, &length)) goto done;
        if (!length) break;
        if (offset + length > expected_size) { result = 3; goto done; }
        if (!WriteFile(file, buffer, length, &wrote, NULL) || wrote != length) {
            error_text = "The download cache could not be written. Check free disk space.";
            result = 3; goto done;
        }
        offset += wrote;
        InterlockedExchange64(&progress, (LONG64)offset);
    }
    if (offset == expected_size && !stopped()) result = 0;
done:
    if (file != INVALID_HANDLE_VALUE) { FlushFileBuffers(file); CloseHandle(file); }
    close_request();
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return result;
}

static DWORD WINAPI run_download(void *unused)
{
    wchar_t mutex_name[128];
    HANDLE mutex;
    int result = 1, held = 0;
    (void)unused;
    if (local[0] && GetFileAttributesW(local) != INVALID_FILE_ATTRIBUTES) {
        if (valid_file(local)) { ready_local = 1; return 0; }
        if (stopped()) return 2;
        error_text = "The texture archive beside Setup does not match the required texture pack.";
        return 5;
    }
    if (SHCreateDirectoryExW(NULL, cache, NULL) != ERROR_SUCCESS && GetFileAttributesW(cache) == INVALID_FILE_ATTRIBUTES) {
        error_text = "The texture download cache could not be created."; return 3;
    }
    swprintf_s(mutex_name, 128, L"Local\\AutoModellistaRecompTextureDownload_%s", expected_hash);
    mutex = CreateMutexW(NULL, FALSE, mutex_name);
    if (!mutex) return 3;
    status(WAITING, 0);
    while (!stopped()) {
        DWORD wait = WaitForSingleObject(mutex, 250);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) { held = 1; break; }
        if (wait == WAIT_FAILED) break;
    }
    if (!held) { CloseHandle(mutex); return stopped() ? 2 : 3; }
    if (valid_file(complete)) { result = 0; goto done; }
    if (stopped()) { result = 2; goto done; }
    DeleteFileW(complete); /* Only our hash-keyed invalid cache file. Never local input. */
    if (valid_file(partial)) { result = 0; goto promote; }
    for (int attempt = 0; attempt < 4 && !stopped(); ++attempt) {
        result = transfer();
        if (!result || result == 3) break;
        for (int tick = 0; tick < (10 << attempt) && !stopped(); ++tick) Sleep(100);
    }
    if (stopped()) { result = 2; goto done; }
    if (result) goto done;
    if (!valid_file(partial)) {
        if (stopped()) { result = 2; goto done; }
        DeleteFileW(partial); DeleteFileW(validator);
        error_text = "The downloaded texture pack failed checksum verification. Retry will start a fresh download.";
        result = 4; goto done;
    }
promote:
    if (!MoveFileExW(partial, complete, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { result = 3; goto done; }
    DeleteFileW(validator);
done:
    ReleaseMutex(mutex); CloseHandle(mutex);
    return (DWORD)result;
}

/* ---- --install / --check <game folder>: Config's TEXTURES page (src/am_texjob.c) ----------------------------------
 * After Halo 2 Recomp's: the pack pinned at build time (texture_payload.h, from texture_payload.iss) is downloaded into
 * the game's SaveData\Downloads\<SHA-256> (resumable; the same cache Setup uses), checked, unpacked into a staging folder
 * beside textures (texture_unpack.c, the LZMA SDK's decoder), the result checked like Setup's
 * TextureInstalledPackCurrent (the pinned manifest, the file count and every file's size) and swapped in; then the
 * download is deleted. When the folder holds the revision the small update starts from, only the update is downloaded:
 * every file in it is checked (size and SHA-256) against the new manifest before it replaces the old one, and the new
 * manifest goes in last (InstallTexturePatch in texture_download_code.iss). An earlier official revision is deleted
 * once replaced; anything else in textures is kept as textures.previous-<n>.
 *
 * What Config reads (one line each, am_texjob.h): "state none|older|current <bytes to download> <revision>",
 * "progress <0..1000 or -1> <text>", "error <why>", "stopped", "done". */
#include "texture_payload.h"
#include "texture_unpack.h"

static wchar_t game[CAP];
static int check_only;
static volatile LONG64 progress_base;   /* the parts before this one, while downloading */
static volatile LONG64 progress_total;  /* what this phase counts up to */
static volatile LONG use_update;

static int file_sha256(const wchar_t *path, wchar_t hex[65])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    unsigned char buf[65536], out[32];
    DWORD got;
    int ok = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) >= 0 &&
        BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) >= 0) {
        ok = 1;
        while (ok && ReadFile(f, buf, sizeof buf, &got, NULL) && got)
            ok = BCryptHashData(hash, buf, got, 0) >= 0;
        ok = ok && BCryptFinishHash(hash, out, 32, 0) >= 0;
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (ok) for (int i = 0; i < 32; ++i) swprintf_s(hex + i * 2, 65 - i * 2, L"%02x", out[i]);
    return ok;
}

static unsigned long long fsize64(const wchar_t *p)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExW(p, GetFileExInfoStandard, &a)
           ? ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow : 0;
}

/* The next line of a manifest ("<sha256> <size> <path>"): 1, 0 at its end, -1 when it is malformed. */
static int manifest_line(FILE *m, wchar_t hash[65], unsigned long long *size, wchar_t *rel)
{
    char line[1024], *sp, *end;
    size_t n;
    do {
        if (!fgets(line, sizeof line, m)) return 0;
        n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    } while (!n);
    if (n < 68 || line[64] != ' ') return -1;
    *size = _strtoui64(line + 65, &end, 10);
    if (*end != ' ' || !end[1]) return -1;
    for (sp = end + 1; *sp; sp++) if (*sp == '/') *sp = '\\';
    if (strstr(end + 1, "..") || end[1] == '\\') return -1;
    line[64] = 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, line, -1, hash, 65)) return -1;
    return MultiByteToWideChar(CP_UTF8, 0, end + 1, -1, rel, CAP) ? 1 : -1;
}

/* dir (a textures folder) holds this pack: its manifest.txt is the pinned one, with the pinned number of lines, and
 * every file it lists is there at its size. */
static int pack_is_current(const wchar_t *dir)
{
    wchar_t path[CAP], hex[65], rel[CAP];
    unsigned long long size;
    unsigned lines = 0;
    FILE *m;
    int r, ok = 1;
    if (swprintf_s(path, CAP, L"%s\\manifest.txt", dir) < 0 || !file_sha256(path, hex)) return 0;
    if (_wcsicmp(hex, TP_MANIFEST_SHA256)) return 0;
    if (_wfopen_s(&m, path, L"rb") || !m) return 0;
    while (ok && (r = manifest_line(m, hex, &size, rel)) != 0) {
        lines++;
        if (r < 0 || swprintf_s(path, CAP, L"%s\\%s", dir, rel) < 0 ||
            GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES || fsize64(path) != size)
            ok = 0;
    }
    fclose(m);
    return ok && lines == TP_FILE_COUNT;
}

static int manifest_is(const wchar_t *dir, const wchar_t *list)
{
    wchar_t path[CAP], hex[65];
    if (!list[0] || swprintf_s(path, CAP, L"%s\\manifest.txt", dir) < 0 || !file_sha256(path, hex)) return 0;
    return wcsstr(list, hex) != NULL;
}

static void del_tree(const wchar_t *dir)
{
    wchar_t pat[CAP], sub[CAP];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    if (swprintf_s(pat, CAP, L"%s\\*", dir) < 0) return;
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            if (swprintf_s(sub, CAP, L"%s\\%s", dir, fd.cFileName) < 0) continue;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                del_tree(sub);
            else {
                SetFileAttributesW(sub, FILE_ATTRIBUTE_NORMAL);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(sub); else DeleteFileW(sub);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

static int stopped_cb(void) { return stopped(); }

/* Point the download globals at part i (1..TP_PARTS) of the full pack, or at the update (0). */
static int use_part(int i)
{
    const wchar_t *u = i ? TP_URLS[i - 1] : TP_PATCH_URL, *h = i ? TP_SHAS[i - 1] : TP_PATCH_SHA256;
    if (!u[0] || wcscpy_s(url, CAP, u) || wcscpy_s(expected_hash, 65, h)) return 0;
    expected_size = i ? TP_BYTES[i - 1] : TP_PATCH_BYTES;
    ready_local = 0;
    local[0] = 0;
    return swprintf_s(cache, CAP, L"%s\\SaveData\\Downloads\\%s", game, expected_hash) > 0 &&
           swprintf_s(partial, CAP, L"%s\\texture.bin.part", cache) > 0 &&
           swprintf_s(complete, CAP, L"%s\\texture.bin", cache) > 0 &&
           swprintf_s(validator, CAP, L"%s\\texture.bin.etag", cache) > 0;
}

/* What is still to be downloaded for part i (a finished download counts 0, a stopped one what is left). */
static unsigned long long part_left(int i)
{
    if (!use_part(i)) return 0;
    if (fsize64(complete) == expected_size) return 0;
    return expected_size - (fsize64(partial) < expected_size ? fsize64(partial) : 0);
}

static void delete_download(int i)
{
    if (!use_part(i)) return;
    DeleteFileW(complete);
    DeleteFileW(partial);
    DeleteFileW(validator);
    RemoveDirectoryW(cache);
}

/* none / older (the update applies) / current, and what pressing the button downloads */
static void print_state(void)
{
    wchar_t pack[CAP];
    unsigned long long left = 0;
    const char *what;
    int i;
    swprintf_s(pack, CAP, L"%s\\textures", game);
    if (pack_is_current(pack)) what = "current";
    else if (TP_PATCH_URL[0] && manifest_is(pack, TP_BASE_MANIFEST_SHA256)) { what = "older"; left = part_left(0); }
    else {
        what = "none";
        for (i = 1; i <= TP_PARTS; i++) left += part_left(i);
    }
    printf("state %s %llu %s\n", what, left, TP_VERSION);
}

static char space_text[200];

static int room_for(unsigned long long need)
{
    ULARGE_INTEGER avail;
    if (GetDiskFreeSpaceExW(game, &avail, NULL, NULL) && avail.QuadPart < need) {
        snprintf(space_text, sizeof space_text, "Not enough free space: the texture pack needs about %.1f GB free on "
                 "this drive (%.1f GB is free).", need / 1e9, avail.QuadPart / 1e9);
        error_text = space_text;
        return 0;
    }
    return 1;
}

/* Moves src over dst, first moving any dst to saved; puts it back when the move fails. */
static int swap_file(const wchar_t *src, const wchar_t *dst, const wchar_t *saved)
{
    wchar_t dir[CAP], *s;
    int had = GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES;
    wcscpy_s(dir, CAP, had ? saved : dst);
    if ((s = wcsrchr(dir, L'\\')) != NULL) { *s = 0; SHCreateDirectoryExW(NULL, dir, NULL); }
    if (had && !MoveFileExW(dst, saved, MOVEFILE_REPLACE_EXISTING)) return 0;
    if (MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING)) return 1;
    if (had) MoveFileExW(saved, dst, MOVEFILE_REPLACE_EXISTING);
    return 0;
}

/* The update: download it, unpack it beside the game, check every file in it against the new manifest, swap them
 * in, the manifest last, and check the whole folder. */
static DWORD install_update(const wchar_t *pack)
{
    wchar_t stage[CAP], staged[CAP], backup[CAP], man[CAP], hash[65], rel[CAP], src[CAP], dst[CAP], sv[CAP], hex[65];
    wchar_t (*files)[CAP] = NULL;
    unsigned long long size;
    unsigned count = 0, k;
    const char *err = NULL;
    FILE *m = NULL;
    DWORD code;
    int r;
    if (!room_for(part_left(0) + TP_PATCH_EXTRACTED_BYTES * 2 + (64ull << 20))) return 3;
    InterlockedExchange(&use_update, 1);
    use_part(0);
    InterlockedExchange64(&progress_base, 0);
    InterlockedExchange64(&progress_total, (LONG64)TP_PATCH_BYTES);
    code = run_download(NULL);
    if (code) return code;
    swprintf_s(stage, CAP, L"%s\\.texture-stage-%lu", game, GetCurrentProcessId());
    swprintf_s(staged, CAP, L"%s\\textures", stage);
    swprintf_s(backup, CAP, L"%s.update-backup-%lu", pack, GetCurrentProcessId());
    del_tree(stage);
    if (!CreateDirectoryW(stage, NULL)) { error_text = "The game folder could not be written to."; return 3; }
    InterlockedExchange64(&progress, 0);
    InterlockedExchange64(&progress_total, (LONG64)TP_PATCH_EXTRACTED_BYTES);
    status(EXTRACTING, 0);
    use_part(0);
    if (!tex_unpack(complete, stage, &progress, NULL, stopped_cb, &err)) {
        del_tree(stage);
        if (stopped()) return 2;
        error_text = err ? err : "The texture update could not be unpacked.";
        return 4;
    }
    status(INSTALLING, 0);
    code = 4;
    error_text = "The texture update failed its check.";
    swprintf_s(man, CAP, L"%s\\manifest.txt", staged);
    files = calloc(TP_PATCH_FILE_COUNT ? TP_PATCH_FILE_COUNT : 1, sizeof *files);
    if (!files || !file_sha256(man, hex) || _wcsicmp(hex, TP_MANIFEST_SHA256) || _wfopen_s(&m, man, L"rb") || !m)
        goto out;
    while ((r = manifest_line(m, hash, &size, rel)) != 0) {      /* every file it carries, before anything changes */
        if (r < 0) goto out;
        swprintf_s(src, CAP, L"%s\\%s", staged, rel);
        if (GetFileAttributesW(src) == INVALID_FILE_ATTRIBUTES) continue;
        if (count >= TP_PATCH_FILE_COUNT || fsize64(src) != size || !file_sha256(src, hex) || _wcsicmp(hex, hash)) goto out;
        wcscpy_s(files[count++], CAP, rel);
    }
    fclose(m);
    m = NULL;
    if (count != TP_PATCH_FILE_COUNT) goto out;
    error_text = "A texture could not be replaced (is the game running?).";
    code = 3;
    for (k = 0; k < count; k++) {
        swprintf_s(src, CAP, L"%s\\%s", staged, files[k]);
        swprintf_s(dst, CAP, L"%s\\%s", pack, files[k]);
        swprintf_s(sv, CAP, L"%s\\%s", backup, files[k]);
        if (!swap_file(src, dst, sv)) goto out;
    }
    /* the new file list last: until then the folder still reads as the older revision */
    swprintf_s(dst, CAP, L"%s\\manifest.txt", pack);
    swprintf_s(sv, CAP, L"%s\\manifest.txt", backup);
    if (!swap_file(man, dst, sv)) goto out;
    swprintf_s(src, CAP, L"%s\\README.txt", staged);
    swprintf_s(dst, CAP, L"%s\\README.txt", pack);
    swprintf_s(sv, CAP, L"%s\\README.txt", backup);
    if (GetFileAttributesW(src) != INVALID_FILE_ATTRIBUTES) swap_file(src, dst, sv);
    if (!pack_is_current(pack)) { error_text = "The updated textures folder failed its check."; code = 4; goto out; }
    del_tree(backup);
    delete_download(0);
    code = 0;
out:
    if (m) fclose(m);
    free(files);
    del_tree(stage);
    return code;
}

static DWORD WINAPI run_install(void *unused)
{
    wchar_t pack[CAP], stage[CAP], staged[CAP], backup[CAP], done_parts[TP_PARTS][CAP];
    const char *err = NULL;
    HANDLE lock;
    DWORD code;
    int old_moved = 0, keep_old = 0, i;
    unsigned long long need = TP_EXTRACTED_BYTES + (256ull << 20), base = 0;
    (void)unused;

    lock = CreateMutexW(NULL, TRUE, L"Local\\AutoModellistaRecompTextureInstall");
    if (!lock) return 3;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(lock);
        error_text = "The texture pack is already being installed.";
        return 3;
    }
    swprintf_s(pack, CAP, L"%s\\textures", game);
    status(CHECKING, 0);
    if (pack_is_current(pack)) { code = 0; goto out; }
    if (TP_PATCH_URL[0] && manifest_is(pack, TP_BASE_MANIFEST_SHA256)) { code = install_update(pack); goto out; }

    /* room for what is still to download, and for the unpacked pack */
    for (i = 1; i <= TP_PARTS; i++) need += part_left(i);
    if (!room_for(need)) { code = 3; goto out; }

    /* download and check every part; the progress counts all of them */
    InterlockedExchange64(&progress_total, (LONG64)TP_DOWNLOAD_BYTES);
    for (i = 1; i <= TP_PARTS; i++) {
        use_part(i);
        InterlockedExchange64(&progress_base, (LONG64)base);
        code = run_download(NULL);
        if (code) goto out;
        wcscpy_s(done_parts[i - 1], CAP, complete);
        base += TP_BYTES[i - 1];
    }
    InterlockedExchange64(&progress_base, 0);

    swprintf_s(stage, CAP, L"%s\\.texture-stage-%lu", game, GetCurrentProcessId());
    swprintf_s(staged, CAP, L"%s\\textures", stage);
    swprintf_s(backup, CAP, L"%s.previous-%lu", pack, GetCurrentProcessId());
    del_tree(stage);
    if (!CreateDirectoryW(stage, NULL)) { error_text = "The game folder could not be written to."; code = 3; goto out; }
    InterlockedExchange64(&progress, 0);
    InterlockedExchange64(&progress_total, (LONG64)TP_EXTRACTED_BYTES);
    status(EXTRACTING, 0);
    for (i = 0; i < TP_PARTS; i++)          /* each part is its own 7z, all under textures\ */
        if (!tex_unpack(done_parts[i], stage, &progress, NULL, stopped_cb, &err)) {
            del_tree(stage);
            if (stopped()) { code = 2; goto out; }
            error_text = err ? err : "The texture pack could not be unpacked.";
            code = 4;
            goto out;
        }
    status(INSTALLING, 0);
    if (!pack_is_current(staged)) {
        del_tree(stage);
        error_text = "The unpacked texture pack failed its check.";
        code = 4;
        goto out;
    }
    if (GetFileAttributesW(pack) != INVALID_FILE_ATTRIBUTES) {
        int tries = 0;
        /* an earlier official revision is ours and goes; anything else (the player's own) is kept */
        keep_old = !manifest_is(pack, TP_OLDER_MANIFESTS) && !manifest_is(pack, TP_MANIFEST_SHA256);
        while (!MoveFileW(pack, backup) && ++tries < 20) Sleep(250);   /* the game may be reading a file in it */
        if (tries >= 20) {
            del_tree(stage);
            error_text = "The old textures folder could not be moved (is the game running?).";
            code = 3;
            goto out;
        }
        old_moved = 1;
    }
    if (!MoveFileW(staged, pack)) {
        if (old_moved) MoveFileW(backup, pack);
        del_tree(stage);
        error_text = "The texture pack could not be moved into the game folder.";
        code = 3;
        goto out;
    }
    del_tree(stage);
    if (old_moved && !keep_old) del_tree(backup);
    for (i = 1; i <= TP_PARTS; i++) delete_download(i);   /* not needed any more (Setup's default too) */
    code = 0;
out:
    ReleaseMutex(lock);
    CloseHandle(lock);
    return code;
}

/* The progress line Config shows: the download is the first 70 %, unpacking the next 28 %. */
static void print_progress(void)
{
    LONG p = InterlockedCompareExchange(&phase, 0, 0);
    unsigned long long done = (unsigned long long)(InterlockedCompareExchange64(&progress, 0, 0) +
                                                   InterlockedCompareExchange64(&progress_base, 0, 0));
    unsigned long long total = (unsigned long long)InterlockedCompareExchange64(&progress_total, 0, 0);
    int pm = -1;
    if (!total) total = 1;
    if (done > total) done = total;
    switch (p) {
    case CHECKING: printf("progress -1 Looking at the textures folder...\n"); break;
    case WAITING: printf("progress -1 Waiting for another download of the same file to finish...\n"); break;
    case VERIFYING:
        pm = (int)(done * 700 / total);
        printf("progress %d Checking the download...\n", pm);
        break;
    case DOWNLOADING: case RESUMING: case RESTARTING:
        pm = (int)(done * 700 / total);
        printf("progress %d Downloading the %s: %.0f of %.0f MB\n", pm, use_update ? "texture update" : "texture pack",
               done / 1e6, total / 1e6);
        break;
    case EXTRACTING:
        pm = 700 + (int)(done * 280 / total);
        printf("progress %d Unpacking the textures: %d %%\n", pm, (int)(done * 100 / total));
        break;
    default: printf("progress 985 Putting the textures in place...\n"); break;
    }
}

int wmain(int argc, wchar_t **argv)
{
    DWORD parent_id = 0, code;
    int install = 0;
    for (int i = 1; i < argc; ++i) {
        if (i + 1 >= argc) return 6;
        wchar_t *value = argv[++i];
        if (!wcscmp(argv[i-1], L"--url")) { if (wcscpy_s(url, CAP, value)) return 6; }
        else if (!wcscmp(argv[i-1], L"--cache")) { if (wcscpy_s(cache, CAP, value)) return 6; }
        else if (!wcscmp(argv[i-1], L"--local")) { if (wcscpy_s(local, CAP, value)) return 6; }
        else if (!wcscmp(argv[i-1], L"--cancel") || !wcscmp(argv[i-1], L"--stop")) { if (wcscpy_s(cancel_file, CAP, value)) return 6; }
        else if (!wcscmp(argv[i-1], L"--sha256")) { if (wcscpy_s(expected_hash, 65, value)) return 6; }
        else if (!wcscmp(argv[i-1], L"--bytes")) expected_size = _wcstoui64(value, NULL, 10);
        else if (!wcscmp(argv[i-1], L"--parent")) parent_id = wcstoul(value, NULL, 10);
        else if (!wcscmp(argv[i-1], L"--install") || !wcscmp(argv[i-1], L"--check")) {
            if (wcscpy_s(game, CAP, value)) return 6;
            install = 1;
            check_only = !wcscmp(argv[i-1], L"--check");
        } else return 6;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (install) {
        size_t n = wcslen(game);
        while (n > 3 && (game[n - 1] == L'\\' || game[n - 1] == L'/')) game[--n] = 0;
        if (!n) return 6;
        if (check_only) { print_state(); return 0; }
    } else {
        if (!url[0] || !cache[0] || !expected_size || wcslen(expected_hash) != 64) return 6;
        for (int i = 0; i < 64; ++i) if (!iswxdigit(expected_hash[i])) return 6;
        if (swprintf_s(partial, CAP, L"%s\\texture.bin.part", cache) < 0 ||
            swprintf_s(complete, CAP, L"%s\\texture.bin", cache) < 0 ||
            swprintf_s(validator, CAP, L"%s\\texture.bin.etag", cache) < 0) return 6;
    }
    if (parent_id) {
        parent = OpenProcess(SYNCHRONIZE, FALSE, parent_id);
        if (!parent) return 2;
    }
    /* 8 MB: the install keeps a dozen CAP-long paths on the stack */
    HANDLE worker = CreateThread(NULL, 8 << 20, install ? run_install : run_download, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!worker) return 3;
    while (WaitForSingleObject(worker, 250) == WAIT_TIMEOUT) {
        if (stopped()) close_request();
        if (install) print_progress();
        else {
            LONG p = InterlockedCompareExchange(&phase, 0, 0);
            printf("PROGRESS %llu %llu %s\n", (unsigned long long)InterlockedCompareExchange64(&progress,0,0),
                   (unsigned long long)expected_size, phases[p]);
        }
    }
    GetExitCodeThread(worker, &code);
    CloseHandle(worker);
    if (parent) CloseHandle(parent);
    if (install) {
        if (!code) { print_state(); printf("done\n"); }
        else if (code == 2 || stopped()) printf("stopped\n");
        else printf("error %s\n", error_text);
        return (int)code;
    }
    if (!code) printf("READY %s\n", ready_local ? "local" : "cache");
    else if (code == 2) printf("ERROR Download stopped. Saved progress will be resumed next time.\n");
    else printf("ERROR %s\n", error_text);
    return (int)code;
}
