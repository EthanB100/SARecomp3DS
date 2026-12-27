/* Boot identity and the mod-compatibility layer: the snapshot and disc
 * checks, the SONICAD resync, the 1ST_READ.BIN check and the game: line
 * (gameid.h, docs/MODS.md). Everything here runs inside dc_boot, before
 * frame 0; the only emulated state it writes is the snapshot's file table
 * (and the ADX partition) where the disc's files moved or changed size. */
#include "core/hw/gameid.h"
#include "core/hw/gameid_tab.h"
#include "core/hw/hle.h"
#include "core/hw/mem.h"
#include "core/game/replog.h"

#include <stdio.h>
#include <stdlib.h>

#define IP_FAD 45150u          /* IP.BIN: the first sector of the data track */

/* The snapshot's copy of /SONICAD (gameid.h) */
#define TAB_HDR   0x8C6959A0u  /* {count with '.' and '..', capacity, directory FAD, 0} */
#define TAB_SLOTS 0x8C6959B0u  /* capacity slots: '.', '..', then the files */
#define SLOT_SIZE 44u          /* {u32 lba, u32 size, u8 ISO flags, u8, char name[34]} */
#define SLOT_NAME 10u
#define TAB_MAX   4096u        /* a capacity above this is not the game's table */

/* The ADX partition of EVENT_ADX_US.AFS (event voices) that the game loaded
 * before the snapshot: {u32 0x1010, u32 FAD, u32 n, u32 n, u16 sectors[n + 1]}
 * (sectors[0]: the AFS header, then each entry's; entries follow each other). */
#define ADX_PART  0x8C7A52E4u
#define ADX_FILE  "EVENT_ADX_US.AFS"

/* gdFs file handles in the snapshot: 9 of 0x54 bytes from 0x8C6956A0, each
 * starting with a pointer to the library's state (0x8C694620), start FAD at
 * +0x08. Two hold files the game read to the end before the snapshot (the
 * last SONICAD directory sector, SEGALOGO.PRS); they are only reported. */
#define GDFS_STATE   0x8C694620u
#define GDFS_HANDLES 0x8C6956A0u
#define GDFS_NH      9u
#define GDFS_HSIZE   0x54u

static int g_check = -1; /* -1: the platform's default */
static const char *g_key = "SA_DISC_CHECK"; /* the mode's name in messages (gameid_set_hint) */

static struct {
    u32 text, file;                 /* FNV of the program text, of the whole snapshot */
    int text_ok;
    char hw[17], area[9], product[11], version[7];
    int disc_ok;
    u32 dir;                        /* FNV of the SONICAD directory's sectors, 0 = not found */
    int dir_state;                  /* 0 skipped, 1 resynced */
    u32 changed;
    const char *first;              /* 1ST_READ.BIN: stock|moved|record-differs|content-differs|unchecked */
    u32 volume;                     /* the disc's length in sectors by its own header, 0 = no header */
    char cut[160];                  /* the first thing the copy of the disc does not hold, "" = it is whole */
} g_id;

static char g_line[224];

void gameid_set_check(int mode) { g_check = mode < 0 ? -1 : mode > 2 ? 2 : mode; }

void gameid_set_hint(const char *key) {
    if (key && *key) g_key = key;
}

int gameid_check_mode(void) {
    if (g_check >= 0) return g_check;
#ifndef __3DS__
    const char *e = getenv("SA_DISC_CHECK");
    if (e && *e) {
        if (e[0] >= '0' && e[0] <= '2' && !e[1]) return e[0] - '0';
        static int warned;
        if (!warned) { warned = 1; dc_log("boot: SA_DISC_CHECK=%s is not 0, 1 or 2: check 2\n", e); }
    }
    return 2;
#else
    return 1;
#endif
}

const char *gameid_line(void) { return g_line; }

/* FNV-1a over little-endian 32-bit words (dc_hw.c's fnv_words), continuing
 * from h; a partial last word is zero-padded. */
static u32 fnv_bytes(u32 h, const u8 *p, u32 n) {
    u32 i = 0;
    for (; i + 4 <= n; i += 4) {
        u32 w;
        memcpy(&w, p + i, 4);
        h = (h ^ w) * 16777619u;
    }
    if (i < n) {
        u32 w = 0;
        for (u32 k = 0; i + k < n; k++) w |= (u32)p[i + k] << (8 * k); /* little-endian, as a memcpy would */
        h = (h ^ w) * 16777619u;
    }
    return h;
}
#define FNV0 2166136261u

static u32 ram32(u32 a) { u32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 4); return v; }
static void ram32_set(u32 a, u32 v) { memcpy(g_ram + (a & (RAM_SIZE - 1)), &v, 4); }

/* After a refusal message: " (check 0: booting anyway)" in mode 0, else how to get past it. */
static const char *anyway(int mode) {
    static char h[96];
    if (!mode) return " (check 0: booting anyway)";
    snprintf(h, sizeof h, ". %s=0 skips this check (docs/MODS.md)", g_key);
    return h;
}

u32 gameid_file_fnv(void) { return g_id.file; }
int gameid_known_image(u32 fnv) { return fnv == GAMEID_COLD_FNV || fnv == GAMEID_SNAP_FNV; }

int gameid_snapshot(const u32 *file_fnv) {
    int mode = gameid_check_mode();
    memset(&g_id, 0, sizeof g_id);
    g_line[0] = 0;
    g_replog_game_now = NULL;
    const u8 *text = g_ram + (GAMEID_TEXT_BASE & (RAM_SIZE - 1));
    g_id.text = fnv_bytes(FNV0, text, GAMEID_TEXT_END - GAMEID_TEXT_BASE);
    g_id.file = file_fnv ? *file_fnv : fnv_bytes(FNV0, g_ram, RAM_SIZE); /* logged only: installs may differ in data */
    g_id.text_ok = g_id.text == GAMEID_TEXT_FNV;
    if (!g_id.text_ok) {
        dc_log("boot: postpal-main-ram.bin is not the European release's snapshot (program id %08X, want %08X)%s\n",
               (unsigned)g_id.text, (unsigned)GAMEID_TEXT_FNV, anyway(mode));
        if (mode) return 0;
    } else if (!gameid_known_image(g_id.file)) {
        /* not refused: a mod or another install's snapshot may be meant */
        dc_log("boot: postpal-main-ram.bin (fnv %08X) is neither the image prepared from the disc nor the PC installer's "
               "snapshot (fine for a mod or another install's snapshot); if the game misbehaves, delete it and the next "
               "start prepares it again\n",
               (unsigned)g_id.file);
    }
    return 1;
}

/* A fixed-width IP.BIN field as printable text ('?' for anything else and '"'). */
static void ip_field(char *out, const u8 *p, int n) {
    for (int i = 0; i < n; i++) out[i] = p[i] >= 0x20 && p[i] < 0x7F && p[i] != '"' ? (char)p[i] : '?';
    out[n] = 0;
}

/* No key to skip this check here, unlike the snapshot's refusal: most who see it have another release's disc, which
 * does not run with the check off either. The author of a mod that rewrites IP.BIN finds the key in docs/MODS.md. */
static void disc_wrong(int mode) {
    dc_log("disc is \"%s\" \"%s\" area \"%s\": this app runs only the European Sonic Adventure (PAL, MK-5100050);"
           " other releases are different programs%s\n",
           g_id.product, g_id.version, g_id.area, mode ? ". A modified European disc: docs/MODS.md" : anyway(0));
}

static int disc_ipbin(int mode) {
    u8 ip[2048];
    gd_read_sectors(IP_FAD, 1, ip); /* zeros if the track cannot be read */
    ip_field(g_id.hw, ip, 16);
    ip_field(g_id.area, ip + 0x30, 8);
    ip_field(g_id.product, ip + 0x40, 10);
    ip_field(g_id.version, ip + 0x4A, 6);
    dc_log("disc: IP.BIN hardware \"%s\" area \"%s\" product \"%s\" version \"%s\"\n", g_id.hw, g_id.area,
           g_id.product, g_id.version);
    int prod = !strcmp(g_id.product, GAMEID_IP_PRODUCT) && !strcmp(g_id.version, GAMEID_IP_VERSION);
    int other = strcmp(g_id.hw, GAMEID_IP_HW) || strcmp(g_id.area, GAMEID_IP_AREA);
    g_id.disc_ok = prod && !other;
    if (!prod) {
        if (mode) return 0; /* gameid_disc says why, as the boot's last line */
        disc_wrong(mode);
    } else if (other)
        dc_log("disc: warning: IP.BIN hardware id or area differs from the European release's (\"%s\", \"%s\")\n", GAMEID_IP_HW,
               GAMEID_IP_AREA);
    return 1;
}

/* ---- is the copy whole? ----------------------------------------------------
 *
 * A copy that broke off (the card was full or pulled out) is refused at every start; without this the game waits for ever for
 * a file behind the cut. The rule must never refuse a disc that works, so it looks for the files, wherever they lie, and not
 * at the track's length: a rebuilt disc may be longer or shorter than the original. Not whole means that the track files end
 * before one of these does, or that it was never written (gd_unwritten):
 *   - the disc's header, the root directory, 1ST_READ.BIN (the last file of the original disc, so it finds every cut there);
 *   - /SONICAD or a file of the game's table in it, unless the header says that the track has its full length: then the
 *     directory is odd, not the copy (disc_resync).
 * A length other than the header's is a line in the log, no more. */
static int copy_holds(const char *what, u32 lba, u32 size) {
    if (gd_holds(lba + 150, size)) return 1;
    if (!g_id.cut[0])
        snprintf(g_id.cut, sizeof g_id.cut, "%.34s (lba %u, %u bytes) is not whole in the track files (%u sectors in the "
                 "data track)", what, (unsigned)lba, (unsigned)size, (unsigned)gd_track_sectors(IP_FAD));
    return 0;
}

static void disc_header(void) {
    u8 pvd[2048];
    u32 rl, rsz;
    g_id.volume = 0;
    if (!copy_holds("the disc's header", IP_FAD - 150, 17 * 2048) || !gd_iso_root(&rl, &rsz)) return;
    copy_holds("the root directory", rl, rsz);
    gd_read_sectors(IP_FAD + 16, 1, pvd);
    memcpy(&g_id.volume, pvd + 80, 4);
    const u32 n = gd_track_sectors(IP_FAD);
    if (g_id.volume != n)
        dc_log("disc: the data track has %u sectors, the disc's header says %u\n", (unsigned)n, (unsigned)g_id.volume);
}

static void disc_cut(int mode) {
    dc_log("the copy of the disc is not complete: %s. Copy the .gdi and all of its tracks again%s\n", g_id.cut,
           mode ? "" : " (check 0: booting anyway)");
}

/* ---- SONICAD resync ------------------------------------------------------- */

/* A name as the game's table compares it: no ";1", no trailing '.',
 * upper case; 0 if it does not fit a slot (33 characters). */
static u32 norm_name(char *out, const char *in, size_t n) {
    n = gd_iso_name_len(in, n);
    if (!n || n > 33) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = in[i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    }
    out[n] = 0;
    return (u32)n;
}

static u32 name_hash(const char *s) {
    u32 h = FNV0;
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h;
}

typedef struct {
    u32 n;                 /* file slots (after '.' and '..') */
    char (*names)[34];     /* normalized names */
    u32 *old;              /* each slot's LBA as the snapshot held it */
    u16 *ht;               /* open addressing, HT_SIZE buckets of slot index + 1 */
    u8 *seen;
    u32 changed, missing, extra;
    u32 first_slot, first_size; /* the first changed slot and its old size */
    u32 cut, cut_slot;     /* files that are not whole on this copy, the first one's slot */
    u32 afs_slot;          /* slot of ADX_FILE, ~0 if none */
} Resync;
#define HT_SIZE 8192u      /* > 2 x TAB_MAX */

static u32 slot_addr(u32 k) { return TAB_SLOTS + (k + 2) * SLOT_SIZE; } /* file slot k */

static int ht_find(const Resync *rs, const char *name) {
    for (u32 b = name_hash(name) & (HT_SIZE - 1);; b = (b + 1) & (HT_SIZE - 1)) {
        u32 k = rs->ht[b];
        if (!k) return -1;
        if (!strcmp(rs->names[k - 1], name)) return (int)(k - 1);
    }
}

/* One directory record of the disc's SONICAD. */
static void resync_rec(Resync *rs, const u8 *rec) {
    u32 nl = rec[32];
    if (nl == 1 && (rec[33] == 0 || rec[33] == 1)) return; /* '.' and '..' */
    char name[34];
    int k = norm_name(name, (const char *)rec + 33, nl) ? ht_find(rs, name) : -1;
    if (k < 0) { rs->extra++; return; }
    if (rs->seen[k]) return; /* a name twice on the disc: the first one counts */
    rs->seen[k] = 1;
    u32 lba, size, a = slot_addr((u32)k);
    memcpy(&lba, rec + 2, 4);
    memcpy(&size, rec + 10, 4);
    if (!gd_holds(lba + 150, size) && !rs->cut++) rs->cut_slot = (u32)k;
    u32 olba = ram32(a), osize = ram32(a + 4);
    if (lba == olba && size == osize) return;
    if (!rs->changed++) { rs->first_slot = (u32)k; rs->first_size = osize; }
    ram32_set(a, lba); /* data, before frame 0: as if the snapshot had held it */
    ram32_set(a + 4, size);
}

/* The ADX partition of EVENT_ADX_US.AFS: its start and sector table from the
 * disc's AFS header. Returns a note for the log ("" if nothing changed). */
static const char *resync_afs(const Resync *rs, char *note, size_t nmax) {
    note[0] = 0;
    if (rs->afs_slot == ~0u) return note;
    u32 a = slot_addr(rs->afs_slot), lba = ram32(a), size = ram32(a + 4);
    u32 n = ram32(ADX_PART + 8);
    /* the partition the game loaded from this file, as the snapshot holds it */
    if (ram32(ADX_PART + 4) != rs->old[rs->afs_slot] + 150 || n != ram32(ADX_PART + 12) || n == 0 || n > 0xFFFFu ||
        ADX_PART + 16 + (n + 1) * 2 > 0x8D000000u)
        return note;
    if (!rs->seen[rs->afs_slot]) return note; /* not on the disc: kept */
    u8 *buf = (u8 *)malloc(((8u + 8u * n + 2047u) / 2048u) * 2048u);
    if (!buf) return note;
    u32 secs = (8u + 8u * n + 2047u) / 2048u;
    gd_read_sectors(lba + 150, secs, buf);
    u32 m;
    memcpy(&m, buf + 4, 4);
    int moved = ram32(ADX_PART + 4) != lba + 150;
    if (memcmp(buf, "AFS", 4) || m != n) {
        if (moved) ram32_set(ADX_PART + 4, lba + 150);
        snprintf(note, nmax, "%s partition kept (%u entries on disc, %u in the snapshot)%s", ADX_FILE,
                 memcmp(buf, "AFS", 4) ? 0u : (unsigned)m, (unsigned)n, moved ? ", start moved" : "");
        free(buf);
        return note;
    }
    /* sector table from the header: entries must follow each other */
    u32 changed = 0, ok = 1;
    u64 pos = 0; /* sectors from the start of the file */
    for (u32 i = 0; i <= n && ok; i++) {
        u32 off, sz, s;
        if (i == 0) { memcpy(&off, buf + 8, 4); s = off / 2048u; ok = (off & 2047u) == 0 && s <= 0xFFFFu; }
        else {
            memcpy(&off, buf + 8 + 8 * (i - 1), 4);
            memcpy(&sz, buf + 12 + 8 * (i - 1), 4);
            s = sz / 2048u + ((sz & 2047u) != 0);
            ok = (u64)off == pos * 2048u && s <= 0xFFFFu;
        }
        pos += s;
        u16 old;
        memcpy(&old, g_ram + ((ADX_PART + 16 + 2 * i) & (RAM_SIZE - 1)), 2);
        changed += old != s;
    }
    if (ok && (u64)(size / 2048u + ((size & 2047u) != 0)) < pos) ok = 0;
    if (!ok) {
        if (moved) ram32_set(ADX_PART + 4, lba + 150);
        snprintf(note, nmax, "%s partition table kept (entries not contiguous)%s", ADX_FILE, moved ? ", start moved" : "");
    } else if (moved || changed) {
        ram32_set(ADX_PART + 4, lba + 150);
        for (u32 i = 0; i <= n; i++) {
            u32 off, sz;
            u16 s;
            if (i == 0) { memcpy(&off, buf + 8, 4); s = (u16)(off / 2048u); }
            else { memcpy(&sz, buf + 12 + 8 * (i - 1), 4); s = (u16)(sz / 2048u + ((sz & 2047u) != 0)); }
            memcpy(g_ram + ((ADX_PART + 16 + 2 * i) & (RAM_SIZE - 1)), &s, 2);
        }
        snprintf(note, nmax, "%s partition rewritten (%u of %u entries resized%s)", ADX_FILE, (unsigned)changed,
                 (unsigned)(n + 1),
                 moved ? ", start moved" : "");
    }
    free(buf);
    return note;
}

/* gdFs handles of the snapshot that hold the old start of a file the resync moved: reported. */
static void report_handles(const Resync *rs) {
    for (u32 h = 0; h < GDFS_NH; h++) {
        u32 ha = GDFS_HANDLES + h * GDFS_HSIZE, fad = ram32(ha + 8);
        if (ram32(ha) != GDFS_STATE || !fad) continue;
        for (u32 k = 0; k < rs->n; k++)
            if (rs->old[k] + 150 == fad && ram32(slot_addr(k)) != rs->old[k]) {
                dc_log("disc: gdFs handle at %08X still holds %s's old start fad %u (read before the snapshot; kept)\n",
                       (unsigned)ha, rs->names[k], (unsigned)fad);
                break;
            }
    }
}

static void disc_resync(void) {
    g_id.dir_state = 0;
    u32 count = ram32(TAB_HDR), cap = ram32(TAB_HDR + 4);
    const char *dot = (const char *)g_ram + ((TAB_SLOTS + SLOT_NAME) & (RAM_SIZE - 1));
    const char *dotdot = (const char *)g_ram + ((TAB_SLOTS + SLOT_SIZE + SLOT_NAME) & (RAM_SIZE - 1));
    if (count < 2 || cap < count || cap > TAB_MAX || ram32(TAB_HDR + 12) != 0 || strcmp(dot, ".") ||
        strcmp(dotdot, "..")) {
        dc_log("disc: SONICAD resync skipped: no file table at %08X in this snapshot\n", (unsigned)TAB_HDR);
        return;
    }
    u32 rl, rsz, dl, dsz;
    int is_dir = 0;
    if (!gd_iso_root(&rl, &rsz) || !gd_iso_find(rl, rsz, "SONICAD", &dl, &dsz, &is_dir) || !is_dir) {
        dc_log("disc: SONICAD resync skipped: no /SONICAD directory on the disc\n");
        return;
    }
    Resync rs;
    memset(&rs, 0, sizeof rs);
    rs.n = count - 2;
    rs.afs_slot = ~0u;
    rs.names = (char (*)[34])malloc((size_t)rs.n * 34 + 1);
    rs.old = (u32 *)malloc((size_t)rs.n * 4 + 4);
    rs.ht = (u16 *)calloc(HT_SIZE, sizeof *rs.ht);
    rs.seen = (u8 *)calloc(rs.n + 1, 1);
    u8 *sec = (u8 *)malloc(16 * 2048);
    if (!rs.names || !rs.old || !rs.ht || !rs.seen || !sec) {
        dc_log("disc: SONICAD resync skipped: out of memory\n");
        goto out;
    }
    /* the game's table: up to the count or the first empty name, never past the capacity */
    for (u32 k = 0; k < rs.n; k++) {
        u32 a = slot_addr(k);
        const char *nm = (const char *)g_ram + ((a + SLOT_NAME) & (RAM_SIZE - 1));
        size_t l = 0;
        while (l < 34 && nm[l]) l++;
        if (!l) { rs.n = k; break; }
        rs.old[k] = ram32(a);
        if (l >= 34 || !norm_name(rs.names[k], nm, l)) { rs.names[k][0] = 0; continue; } /* never matches */
        if (!strcmp(rs.names[k], ADX_FILE)) rs.afs_slot = k;
        if (ht_find(&rs, rs.names[k]) >= 0) continue; /* a name twice: the first slot */
        u32 b = name_hash(rs.names[k]) & (HT_SIZE - 1);
        while (rs.ht[b]) b = (b + 1) & (HT_SIZE - 1);
        rs.ht[b] = (u16)(k + 1);
    }
    /* the disc's records, 16 sectors at a time; the sectors' FNV is the dir hash */
    u32 h = FNV0, left = ((dsz < GD_DIR_MAX ? dsz : GD_DIR_MAX) + 2047) / 2048, at = dl;
    while (left) {
        u32 n = left < 16 ? left : 16;
        gd_read_sectors(at + 150, n, sec);
        h = fnv_bytes(h, sec, n * 2048);
        for (u32 s = 0; s < n; s++) {
            const u8 *d = sec + s * 2048;
            for (u32 p = 0; p < 2048;) {
                u32 len = d[p];
                if (len == 0 || p + len > 2048) break;
                if (len >= 34 && 33u + d[p + 32] <= len) resync_rec(&rs, d + p);
                p += len;
            }
        }
        at += n;
        left -= n;
    }
    g_id.dir = h;
    const int full = g_id.volume && g_id.volume <= gd_track_sectors(IP_FAD); /* so says the header (copy_holds) */
    if (!full) copy_holds("/SONICAD", dl, dsz);
    if (rs.cut) {
        const u32 a = slot_addr(rs.cut_slot);
        dc_log("disc: SONICAD %u files are not whole in the tracks (first %s)\n", (unsigned)rs.cut, rs.names[rs.cut_slot]);
        if (!full) copy_holds(rs.names[rs.cut_slot], ram32(a), ram32(a + 4));
    }
    for (u32 k = 0; k < rs.n; k++) rs.missing += !rs.seen[k] && rs.names[k][0];
    /* the directory's own entries: the header's FAD, '.', and '..' (the root) */
    u32 moved = 0, o_dl = ram32(TAB_SLOTS), o_dsz = ram32(TAB_SLOTS + 4), o_rl = ram32(TAB_SLOTS + SLOT_SIZE);
    if (ram32(TAB_HDR + 8) != dl + 150) { ram32_set(TAB_HDR + 8, dl + 150); moved = 1; }
    if (ram32(TAB_SLOTS) != dl || ram32(TAB_SLOTS + 4) != dsz) {
        ram32_set(TAB_SLOTS, dl);
        ram32_set(TAB_SLOTS + 4, dsz);
        moved = 1;
    }
    if (ram32(TAB_SLOTS + SLOT_SIZE) != rl || ram32(TAB_SLOTS + SLOT_SIZE + 4) != rsz) {
        ram32_set(TAB_SLOTS + SLOT_SIZE, rl);
        ram32_set(TAB_SLOTS + SLOT_SIZE + 4, rsz);
        moved = 1;
    }
    char afs[128];
    resync_afs(&rs, afs, sizeof afs);
    g_id.dir_state = 1;
    g_id.changed = rs.changed;
    if (!rs.changed && !rs.missing && !rs.extra && !moved && !afs[0])
        dc_log("disc: SONICAD %u files: stock\n", (unsigned)rs.n);
    else {
        char first[96] = "";
        if (rs.changed) {
            u32 a = slot_addr(rs.first_slot);
            snprintf(first, sizeof first, " (first %s lba %u->%u size %u->%u)", rs.names[rs.first_slot],
                     (unsigned)rs.old[rs.first_slot], (unsigned)ram32(a), (unsigned)rs.first_size,
                     (unsigned)ram32(a + 4));
        }
        /* three lines: one would pass the 3DS log's 255 characters with a long first note (gameid.h) */
        dc_log("disc: SONICAD %u files: %u changed%s, %u missing on disc (kept), %u on disc not in the game's table"
               " (ignored)\n", (unsigned)rs.n, (unsigned)rs.changed, first, (unsigned)rs.missing, (unsigned)rs.extra);
        if (moved)
            dc_log("disc: SONICAD directory moved (lba %u->%u size %u->%u, root lba %u->%u): the table's own entries "
                   "rewritten\n", (unsigned)o_dl, (unsigned)dl, (unsigned)o_dsz, (unsigned)dsz, (unsigned)o_rl,
                   (unsigned)rl);
        if (afs[0]) dc_log("disc: SONICAD %s\n", afs);
        report_handles(&rs);
    }
out:
    free(rs.names);
    free(rs.old);
    free(rs.ht);
    free(rs.seen);
    free(sec);
}

/* ---- 1ST_READ.BIN --------------------------------------------------------- */

/* Its directory record; the copy of the disc must hold it whole (copy_holds). */
static int first_read_find(u32 *lba, u32 *size) {
    u32 rl, rsz;
    int is_dir = 1;
    if (!gd_iso_root(&rl, &rsz) || !gd_iso_find(rl, rsz, "1ST_READ.BIN", lba, size, &is_dir) || is_dir) {
        dc_log("disc: no 1ST_READ.BIN in the root directory\n");
        return 0;
    }
    if (copy_holds("1ST_READ.BIN", *lba, *size) && gd_unwritten(*lba + 150, *size / 2048 + (*size % 2048 != 0)) && !g_id.cut[0])
        snprintf(g_id.cut, sizeof g_id.cut, "1ST_READ.BIN (lba %u, %u bytes) was never written to the track file",
                 (unsigned)*lba, (unsigned)*size);
    return 1;
}

static void disc_first_read(int mode) {
    u32 lba, size;
    if (!first_read_find(&lba, &size)) { g_id.first = "unchecked"; return; }
    int rec_ok = lba == GAMEID_1ST_LBA && size == GAMEID_1ST_SIZE;
    if (mode < 2) {
        /* the directory record only */
        g_id.first = rec_ok ? "stock" : "record-differs";
        if (!rec_ok)
            dc_log("disc: 1ST_READ.BIN's record differs from the European release's (lba %u size %u; content not "
                   "checked, %s=2 checks it): main-program changes are NOT applied (the program comes from postpal-main-ram.bin)\n",
                   (unsigned)lba, (unsigned)size, g_key);
        return;
    }
    /* mode 2: the content, whenever the size is PAL v1.003's (a rebuilt disc may only have moved it) */
    g_id.first = "content-differs";
    if (size == GAMEID_1ST_SIZE) {
        /* 32 sectors per read into a 64 KiB buffer */
        u8 *buf = (u8 *)malloc(32 * 2048);
        if (!buf) { g_id.first = "unchecked"; return; }
        u32 h = FNV0, left = size, fad = lba + 150;
        while (left) {
            u32 bytes = left < 32 * 2048 ? left : 32 * 2048;
            gd_read_sectors(fad, (bytes + 2047) / 2048, buf);
            h = fnv_bytes(h, buf, bytes);
            fad += (bytes + 2047) / 2048;
            left -= bytes;
        }
        free(buf);
        if (h == GAMEID_1ST_FNV) g_id.first = rec_ok ? "stock" : "moved";
    }
    if (!strcmp(g_id.first, "moved"))
        dc_log("disc: 1ST_READ.BIN is the European release's, moved to lba %u (stock %u)\n", (unsigned)lba,
               (unsigned)GAMEID_1ST_LBA);
    else if (strcmp(g_id.first, "stock"))
        dc_log("disc: 1ST_READ.BIN differs from the European release's (%s): main-program changes are NOT applied "
               "(the program comes from postpal-main-ram.bin); data and overlay files on the disc are used\n",
               size == GAMEID_1ST_SIZE ? "content" : "size");
}

int gameid_disc(void) {
    int mode = gameid_check_mode();
    g_id.first = "unchecked";
    g_id.cut[0] = 0;
    gd_quiet(1);
    int ok = disc_ipbin(mode);
    if (ok) {
        disc_header();
        disc_resync();
        disc_first_read(mode);
        if (g_id.cut[0] && mode) ok = 0;
    } else copy_holds("the disc's header", IP_FAD - 150, 2048); /* an empty track file names no release */
    gd_quiet(0);
    char dir[24];
    if (g_id.dir_state && g_id.dir == GAMEID_DIR_FNV && !g_id.changed) snprintf(dir, sizeof dir, "stock");
    else if (g_id.dir_state) snprintf(dir, sizeof dir, "resynced:%u", (unsigned)g_id.changed);
    else snprintf(dir, sizeof dir, "skipped");
    snprintf(g_line, sizeof g_line,
             "snapshot %08X %s file %08X disc \"%s\" \"%s\" area \"%s\" %s dir %08X %s 1st %s check %d",
             (unsigned)g_id.text, g_id.text_ok ? "ok" : "OTHER", (unsigned)g_id.file, g_id.product, g_id.version,
             g_id.area, g_id.disc_ok ? "ok" : "OTHER", (unsigned)g_id.dir, dir, g_id.first, mode);
    dc_log("game: %s\n", g_line);
    g_replog_game_now = g_line;
    /* a refusal is the boot's last line: the 3DS shows that one under "Boot failed", also with console=0 */
    if (g_id.cut[0]) disc_cut(mode);
    else if (!ok) disc_wrong(mode);
    return ok;
}

int gameid_copy_cut(void) { return g_id.cut[0] != 0; }

int gameid_copy(const char *gdi_path) {
    if (!gd_open(gdi_path)) return GAMEID_COPY_UNKNOWN; /* a track file is missing, or the .gdi is damaged */
    g_id.cut[0] = 0;
    gd_quiet(1);
    const int european = disc_ipbin(1);
    if (european) {
        u32 lba, size;
        disc_header();
        first_read_find(&lba, &size);
    } else copy_holds("the disc's header", IP_FAD - 150, 2048);
    gd_quiet(0);
    if (g_id.cut[0]) disc_cut(1);
    return g_id.cut[0] ? GAMEID_COPY_CUT : european ? GAMEID_COPY_DAMAGED : GAMEID_COPY_UNKNOWN;
}
