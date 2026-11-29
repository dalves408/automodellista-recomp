/*
 * am_lang_game.c -- the game's text in a language it never had (Portuguese,
 * Brazil). The game holds English, French, German, Italian, Spanish and
 * Japanese and picks one from the console language setting; Portuguese runs it
 * in Spanish (RECOMP_XC_LANGUAGE 5) and, before the game starts, points the
 * Spanish text at Portuguese:
 *  - each Spanish string (menus' help, car and part descriptions, garage life,
 *    VJ & theater, save and load...): checked against its CRC-32 (a different
 *    disc is left alone), copied in Portuguese to guest memory, and every
 *    pointer to it (the game reaches them all through data tables) moved there;
 *  - the Xbox Live screens' message tables (records of 0x108 bytes, the text
 *    inline): copied, the translated records' text replaced, the Spanish
 *    table pointers (PT_ES_TABLES) moved to the copies.
 * The text: tools/lang/pt-BR.json (our translation; no game text), made into
 * am_lang_pt.h by tools/lang/make_pt.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "recomp/gen/recomp_types.h"

uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);

typedef struct { uint32_t addr, crc; uint16_t first, nrefs; const char *pt; } PtString;
typedef struct { uint8_t table; uint16_t record; const char *pt; } PtLive;
#include "am_lang_pt.h"

#define REC 0x108u                        /* a Live message record: 8 bytes of layout, then the text */

static uint32_t crc32_guest(uint32_t va, uint32_t *len)
{
    uint32_t c = 0xFFFFFFFFu, n = 0;
    int k;
    for (; n < 4096 && MEM8(va + n); n++) {
        c ^= MEM8(va + n);
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    *len = n;
    return ~c;
}

static int install_strings(void)
{
    size_t i, total = 0;
    uint32_t block, at, len;
    int done = 0, skipped = 0;
    for (i = 0; i < sizeof k_pt_strings / sizeof k_pt_strings[0]; i++) total += strlen(k_pt_strings[i].pt) + 1;
    block = xbox_HeapAlloc((uint32_t)total, 16);
    if (!block) { fprintf(stderr, "[LANG] Portuguese: no guest memory for the text\n"); return 0; }
    at = block;
    for (i = 0; i < sizeof k_pt_strings / sizeof k_pt_strings[0]; i++) {
        const PtString *s = &k_pt_strings[i];
        size_t n = strlen(s->pt) + 1, k;
        uint16_t r;
        if (crc32_guest(s->addr, &len) != s->crc) { skipped++; continue; }
        for (k = 0; k < n; k++) MEM8(at + k) = (uint8_t)s->pt[k];
        for (r = 0; r < s->nrefs; r++) {
            uint32_t slot = k_pt_refs[s->first + r];
            if (MEM32(slot) == s->addr) MEM32(slot) = at;
        }
        at += (uint32_t)n;
        done++;
    }
    fprintf(stderr, "[LANG] Portuguese: %d strings in place, %d left Spanish (not this disc's text)\n", done, skipped);
    return done;
}

static void install_live(void)
{
    uint32_t j, copies[9] = { 0 };
    size_t i;
    int n = 0;
    for (i = 0; i < sizeof k_pt_live / sizeof k_pt_live[0]; i++) {
        const PtLive *m = &k_pt_live[i];
        uint32_t t = m->table, src = MEM32(PT_ES_TABLES + 4 * t), recs = k_pt_table_records[t], dst, k, len;
        if (t >= 9 || !src || m->record >= recs) continue;
        if (!copies[t]) {
            copies[t] = xbox_HeapAlloc(recs * REC, 16);
            if (!copies[t]) continue;
            for (k = 0; k < recs * REC; k++) MEM8(copies[t] + k) = MEM8(src + k);
        }
        dst = copies[t] + m->record * REC + 8;
        len = (uint32_t)strlen(m->pt);
        if (len > REC - 9) len = REC - 9;
        for (k = 0; k < REC - 8; k++) MEM8(dst + k) = k < len ? (uint8_t)m->pt[k] : 0;
        n++;
    }
    for (j = 0; j < 9; j++)
        if (copies[j]) MEM32(PT_ES_TABLES + 4 * j) = copies[j];
    fprintf(stderr, "[LANG] Portuguese: %d Xbox Live messages\n", n);
}

void am_lang_game_install(void)
{
    if (install_strings()) install_live();
}
