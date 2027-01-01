// See tags.h. Built on the Scan's PN5180 library and reading rules (nuvoxel/scan,
// nfc-coprocessor), with one difference that changes most of it: here two tags or more
// answer at once, so each is picked by its id before anything is said to it.
//
// A round: field off and on (every tag starts afresh); call each known tag by name and put
// it to sleep; then ask whether anyone else is there, which sleeping tags do not answer.
// So nothing is slower for having two spools in, and only a new tag starts the search.
#include "tags.h"
#include "anticoll.h"
#include "bay.h"
#include "shelf_proto.h"
#include "tag_write.h"
#include <PN5180ISO14443.h>
#include <PN5180ISO15693.h>
#include <SPI.h>

void send_msg(uint8_t type, const uint8_t *p, uint16_t len);     // main.cpp

#define MAX_TAGS    4
#define MISSES      8                  // rounds in a row, about 1.5 s: two spools shade each other
#define KEY_WAIT_MS 6000
#define RX_BAD      (RX_DATA_INTEGRITY_ERROR | RX_PROTOCOL_ERROR | RX_COLLISION_DETECTED)

static PN5180ISO14443 A(PIN_NFC_NSS, PIN_NFC_BUSY, PIN_NFC_RST, &SPI);
static PN5180ISO15693 V(PIN_NFC_NSS, PIN_NFC_BUSY, PIN_NFC_RST, &SPI);

enum Step : uint8_t { ASK, WAIT, READ, DONE };
struct Tag {
    bool used; uint8_t type, len, uid[8], sak, misses, tries, set, ear; bool again; Step step; uint32_t asked;
};
static Tag s_tag[MAX_TAGS];
static bool s_ok, s_rescan;
static uint16_t s_nf[SP_NFC_COUNTS];
static uint32_t s_load_sum;
// The chip's own gain and threshold are for NXP's small antenna: with this loop they take noise for answers. And no one
// setting hears every tag. Of 48 calls in a full rack (2026-12-31) stickers answered 48 with the first of these and 39 with
// the second; Bambu's own, which sit at the loop's edge, 0 and 37. So both are used, and a tag keeps the one it answers to.
static const uint8_t EARS[2][SP_TUNES] = {{0, 2, 7, SP_TUNE_AS_IS}, {2, 3, 5, SP_TUNE_AS_IS}};
static uint8_t s_tune[SP_TUNES];           // for trying others out
static bool s_tuned;                       // with s_tune and nothing else
static int s_ear = -1;                     // which one the reader is set to; -1 neither
static void listen(int ear);
static bool s_signal;
static uint8_t s_msg[SP_MSG_MAX];

// One tag's sector keys at a time, as they come from the controller.
static uint8_t s_keys[96], s_key_uid[4];
static volatile uint8_t s_key_state;       // 0 none, 1 here, 2 here and there are more sets, 3 there are none

void tags_keys(const uint8_t *m)
{
    memcpy(s_key_uid, m, 4);
    memcpy(s_keys, m + 5, 96);
    s_key_state = m[4] ? 2 : 1;
}
void tags_no_keys(const uint8_t uid[4]) { memcpy(s_key_uid, uid, 4); s_key_state = 3; }

bool tags_ok() { return s_ok; }
int tags_count() { int n = 0; for (auto &t : s_tag) n += t.used; return n; }
void tags_rescan() { s_rescan = true; }
void tags_signal() { s_signal = true; }
void tags_tune(const uint8_t *t)
{
    memcpy(s_tune, t, SP_TUNES);
    s_tuned = false;
    for (int i = 0; i < SP_TUNES; i++) s_tuned |= t[i] != SP_TUNE_AS_IS;
}
void tags_resend(const uint8_t *id7) { for (auto &t : s_tag) if (t.used && (!id7 || !memcmp(t.uid, id7, 7))) t.again = true; }

// ── ISO 14443A, one frame at a time ──────────────────────────────────────────
static int s_crc = -1, s_align = -1;       // what the reader is set to; -1 not known

static void frame_setup(bool crc, int align)
{
    if (s_crc == crc && s_align == align) return;
    A.writeRegisterWithAndMask(CRC_RX_CONFIG, ~0x1C1u);
    if (crc || align) A.writeRegisterWithOrMask(CRC_RX_CONFIG, (uint32_t)align << 6 | (crc ? 1 : 0));
    if (s_crc != crc) {
        if (crc) A.writeRegisterWithOrMask(CRC_TX_CONFIG, 1);
        else A.writeRegisterWithAndMask(CRC_TX_CONFIG, ~1u);
    }
    s_crc = crc; s_align = align;
}

// Sends and waits for the answer. False: silence. *status is RX_STATUS.
static bool talk(PN5180 &r, const uint8_t *tx, int n, int last_bits, int ms, uint32_t *status)
{
    service();
    r.clearIRQStatus(0xFFFFFFFF);
    if (!r.sendData(tx, n, (uint8_t)last_bits)) return false;
    // RX_STATUS keeps the last answer until the next one starts, so wait for this one's end.
    if (!r.waitIRQ(RX_IRQ_STAT, ms)) return false;
    if (!r.readRegister(RX_STATUS, status)) return false;
    if (*status & (RX_DATA_INTEGRITY_ERROR | RX_PROTOCOL_ERROR)) s_nf[NF_BAD]++;
    return true;
}

static void sleep_tag()                    // HLTA: a picked tag sleeps, one half picked starts over
{
    static const uint8_t halt[2] = {0x50, 0x00};
    A.writeRegisterWithAndMask(SYSTEM_CONFIG, SYSTEM_CONFIG_CLEAR_CRYPTO_MASK);
    frame_setup(true, 0);
    A.sendData(halt, 2, 0);
    delay(1);
}

static bool wake(bool sleeping_too)
{
    sleep_tag();
    frame_setup(false, 0);
    uint8_t c = sleeping_too ? 0x52 : 0x26;
    uint32_t st;
    return talk(A, &c, 1, 7, 2, &st);      // two tags' answers garble each other: any answer will do
}

static bool pick_level(uint8_t sel, const uint8_t id[4], uint8_t *sak)
{
    uint8_t c[7] = {sel, 0x70, id[0], id[1], id[2], id[3], (uint8_t)(id[0] ^ id[1] ^ id[2] ^ id[3])};
    uint32_t st;
    frame_setup(true, 0);
    if (!talk(A, c, 7, 0, 2, &st) || (st & RX_BAD) || (st & RX_BYTES_RECEIVED_MASK) != 1) return false;
    return A.readData(1, sak);
}

static bool pick_(const Tag &t, uint8_t *sak)
{
    uint8_t s = 0;
    if (!wake(true)) return false;
    if (t.len == 4) { if (!pick_level(0x93, t.uid, &s)) return false; }
    else {
        const uint8_t first[4] = {0x88, t.uid[0], t.uid[1], t.uid[2]};
        if (!pick_level(0x93, first, &s) || !pick_level(0x95, t.uid + 3, &s)) return false;
    }
    if (sak) *sak = s;
    return true;
}

static bool pick(const Tag &t, uint8_t *sak = nullptr)
{
    listen(t.ear);
    s_nf[NF_PICKS]++;
    bool ok = pick_(t, sak);
    s_nf[NF_PICKED] += ok;
    return ok;
}
// Twice with what it answered to last, then twice with the other.
static bool pick_either(Tag &t)
{
    for (int k = 0; k < 4 && !PN5180::failStage; k++) {
        if (k == 2) t.ear ^= 1;
        if (pick(t)) return true;
    }
    t.ear ^= 1;
    return false;
}

struct Level { uint8_t sel; const uint8_t *before; };
static ac_answer_t ask_a(void *ctx, const uint8_t *prefix, int bits, uint8_t id[8], int *)
{
    const Level *l = (const Level *)ctx;
    uint8_t sak;
    if (!wake(false)) return AC_NONE;
    if (l->before && !pick_level(0x93, l->before, &sak)) return AC_NONE;
    int whole = bits / 8, part = bits % 8;
    uint8_t c[6] = {l->sel, (uint8_t)((2 + whole) << 4 | part)};
    memcpy(c + 2, prefix, 4);
    uint32_t st;
    frame_setup(false, part);
    if (!talk(A, c, 2 + whole + (part ? 1 : 0), part, 2, &st)) return AC_NONE;
    uint8_t rx[5] = {0};
    int n = st & RX_BYTES_RECEIVED_MASK;
    // Several at once. The reader stops at the first bit they differ in, and reading what it has
    // by then can stop it for good (READ_DATA is for good receptions: datasheet, table 17). So
    // *known stays as it was, and ac_find asks each half of the ids in turn.
    if (st & RX_COLLISION_DETECTED) return AC_COLLISION;
    // Noise in the empty field looks like an answer too.
    if ((st & RX_BAD) || n != 5 - whole) return AC_NONE;
    if (!A.readData(n, rx)) return AC_NONE;
    uint8_t all[5] = {prefix[0], prefix[1], prefix[2], prefix[3], 0};
    if (part) rx[0] = (uint8_t)((rx[0] & ~((1u << part) - 1)) | (prefix[whole] & ((1u << part) - 1)));
    memcpy(all + whole, rx, (size_t)(5 - whole));
    memcpy(id, all, 4);
    if (n != 5 - whole || (all[0] ^ all[1] ^ all[2] ^ all[3]) != all[4]) return AC_COLLISION;
    return AC_ONE;
}

static ac_answer_t ask_v(void *, const uint8_t *prefix, int bits, uint8_t id[8], int *)
{
    uint8_t c[11] = {0x26, 0x01, (uint8_t)bits}, rx[10];
    memcpy(c + 3, prefix, 8);
    uint32_t st;
    if (!talk(V, c, 3 + (bits + 7) / 8, 0, 8, &st)) return AC_NONE;
    if ((st & RX_BAD) || (st & RX_BYTES_RECEIVED_MASK) < 10) return AC_COLLISION;
    if (!V.readData(10, rx) || (rx[0] & 1)) return AC_COLLISION;
    memcpy(id, rx + 2, 8);
    return AC_ONE;
}

static void send_seen(const Tag &t)
{
    sp_tag_t h = {};
    h.type = t.type; h.uid_len = t.len; h.sak = t.sak;
    memcpy(h.uid, t.uid, 8);
    uint8_t m[SP_TAG_HDR];
    sp_tag_pack(&h, m);
    send_msg(SP_MSG_TAG_SEEN, m, sizeof(m));
}
static Step first_step(const Tag &t) { return t.type == SP_TAG_MIFARE_CLASSIC && t.len == 4 ? ASK : READ; }

// ── who is there ─────────────────────────────────────────────────────────────
static void text_uid(const Tag &t, char out[17])
{
    for (int i = 0; i < t.len; i++) snprintf(out + i * 2, 3, "%02X", t.uid[i]);
}

static void found(uint8_t type, const uint8_t *uid, uint8_t len, uint8_t sak, uint8_t ear = 0)
{
    for (auto &t : s_tag) if (t.used && t.len == len && !memcmp(t.uid, uid, len)) { t.misses = 0; return; }
    for (auto &t : s_tag) {
        if (t.used) continue;
        t = {};
        t.used = true; t.type = type; t.len = len; t.sak = sak; t.ear = ear;
        memcpy(t.uid, uid, len);
        // The server derives keys from a 4-byte UID. Others read with the default key.
        t.step = first_step(t);
        char u[17];
        text_uid(t, u);
        logf("tag %s sak %02X", u, sak);
        send_seen(t);
        return;
    }
}

static void missed(Tag &t)
{
    if (++t.misses < MISSES) return;
    uint8_t m[9] = {t.len};
    memcpy(m + 1, t.uid, 8);
    send_msg(SP_MSG_TAG_GONE, m, sizeof(m));
    t.used = false;
}

static void find_a(uint8_t ear)
{
    listen(ear);
    uint8_t first[MAX_TAGS][8];
    Level l1 = {0x93, nullptr};
    int n = ac_find(ask_a, &l1, 32, first, MAX_TAGS, 70);
    for (int i = 0; i < n; i++) {
        uint8_t last[MAX_TAGS][8];
        int m = 1;
        bool longer = first[i][0] == 0x88;
        if (longer) { Level l2 = {0x95, first[i]}; m = ac_find(ask_a, &l2, 32, last, MAX_TAGS, 70); }
        for (int k = 0; k < m; k++) {
            Tag t = {};
            t.ear = ear;
            t.len = longer ? 7 : 4;
            if (longer) { memcpy(t.uid, first[i] + 1, 3); memcpy(t.uid + 3, last[k], 4); }
            else memcpy(t.uid, first[i], 4);
            uint8_t sak;
            if (!pick(t, &sak)) continue;  // not really there
            sleep_tag();
            found(sak & 0x08 ? SP_TAG_MIFARE_CLASSIC : SP_TAG_NTAG, t.uid, t.len, sak, ear);
        }
    }
}

// ── reading ──────────────────────────────────────────────────────────────────
static const uint32_t READ_MS = 3000;      // for one tag
static const uint8_t DEFAULT_KEY[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static bool auth(const Tag &t, uint8_t block, const uint8_t *key)
{
    service();
    bool ok = A.mifareAuthenticate(block, 0x60, key, t.uid + (t.len == 7 ? 3 : 0), 4);
    s_nf[NF_AUTHS]++;
    s_nf[NF_AUTHED] += ok;
    return ok;
}

static uint8_t s_as = SP_MSG_TAG;          // what a tag that was read is sent as

static void send_tag(const Tag &t, uint8_t units, uint16_t ok, uint16_t bytes)
{
    sp_tag_t h = {};
    h.type = t.type; h.uid_len = t.len; h.sak = t.sak; h.units = units; h.ok = ok;
    memcpy(h.uid, t.uid, 8);
    sp_tag_pack(&h, s_msg);
    send_msg(s_as, s_msg, SP_TAG_HDR + bytes);
    char u[17];
    text_uid(t, u);
    logf(units ? "tag %s read, %d parts" : "tag %s: only its id could be read", u, units);
}

// An answer now and then gets lost, more so with two spools in: ask again before starting over.
static bool read_block(uint8_t block, uint8_t *to)
{
    for (int k = 0; k < 3 && !PN5180::failStage; k++) {
        s_nf[NF_BLOCKS]++;
        if (A.mifareBlockRead(block, to)) { s_nf[NF_BLOCKS_OK]++; return true; }
    }
    return false;
}

// Goes round the sectors still missing until all are in or the time is up.
// Without keys four sectors are tried: when none opens, the maker locked it all.
// What was read of a tag that is hard to read, so that the next try goes on from there. One tag's: there is
// no memory for more. Dropped once it is whole, and after a while, as somebody may write to the tag.
#define KEPT_MS 300000
static struct { uint8_t uid[8], len; uint16_t ok; uint32_t at; uint8_t data[768]; } s_kept;

static bool read_classic(Tag &t, bool have_keys)
{
    uint8_t *data = s_msg + SP_TAG_HDR;
    memset(data, 0, 768);
    uint16_t ok = 0;
    uint8_t n = 0;
    if (s_kept.ok && s_kept.len == t.len && !memcmp(s_kept.uid, t.uid, t.len) && millis() - s_kept.at < KEPT_MS) {
        ok = s_kept.ok;
        memcpy(data, s_kept.data, 768);
        for (int s = 0; s < 16; s++) n += ok >> s & 1;
    }
    const uint8_t had = n;
    uint32_t start = millis();
    for (int pass = 0; n < 16 && millis() - start < READ_MS; pass++) {
        if (!n && pass >= (have_keys ? 4 : 1)) break;      // nothing at all: locked, or the wrong keys
        if (!have_keys && pass >= 3) break;
        // Some makers leave part of a tag on the default key: every other time round tries that.
        const bool plain = !have_keys || pass % 2;
        bool picked = false;
        for (int s = 0; s < 16; s++) {
            if (ok & (1u << s)) continue;
            if (PN5180::failStage || (!have_keys && !n && s >= 4)) break;
            if (!picked) picked = pick_either(t);
            if (!picked) break;
            bool in = auth(t, (uint8_t)(s * 4), have_keys ? s_keys + s * 6 : DEFAULT_KEY);
            if (!in && have_keys && plain && (picked = pick(t))) in = auth(t, (uint8_t)(s * 4), DEFAULT_KEY);
            for (int b = 0; in && b < 3; b++) in = read_block((uint8_t)(s * 4 + b), data + (s * 3 + b) * 16);
            if (in) { ok |= 1u << s; n++; }
            else { memset(data + s * 48, 0, 48); picked = false; }
        }
        if (PN5180::failStage) break;
    }
    if (n == 16 || !have_keys) { if (n == 16) s_kept.ok = 0; }
    else if (n > had) {
        if (!had) s_kept.at = millis();
        s_kept.ok = ok; s_kept.len = t.len;
        memcpy(s_kept.uid, t.uid, 8);
        memcpy(s_kept.data, data, 768);
        t.tries = 0;                       // it gets there bit by bit
    }
    // What there is may be enough to name it, so it is sent each time there is more.
    if (n && (n > had || t.tries >= 2)) send_tag(t, n, ok, 768);
    return n && (n == 16 || !have_keys || t.tries >= 2);
}

// After a page it does not have a tag wants picking again, and after a missed answer it may.
static bool read_pages(const Tag &t, int page, uint8_t b[16], int tries)
{
    for (int k = 0; k < tries && !PN5180::failStage; k++) {
        if (k && !pick(t)) continue;
        service();
        if (A.mifareBlockRead((uint8_t)page, b)) return true;
    }
    return false;
}

static bool read_ntag(const Tag &t)
{
    uint8_t *data = s_msg + SP_TAG_HDR, b[16];
    int pages = 0;
    pick(t);
    // A read gives four pages. The last one can run on into page 0, so the end is found page by page.
    // Silence is the end only when it stays silent: a single miss is the radio's.
    while (pages < SP_TAG_DATA_MAX / 4) {
        if (!read_pages(t, pages, b, 10)) break;
        int n = min(4, SP_TAG_DATA_MAX / 4 - pages);
        memcpy(data + pages * 4, b, (size_t)n * 4);
        pages += n;
    }
    if (PN5180::failStage) return false;
    if (pages >= 4 && pages < SP_TAG_DATA_MAX / 4) {
        int end = pages - 3;
        pick(t);
        while (end < pages && read_pages(t, end, b, 6)) end++;
        pages = end;
    }
    if (pages) send_tag(t, (uint8_t)pages, 0, (uint16_t)(pages * 4));
    return pages > 0;
}

static bool read_v(const Tag &t)
{
    uint8_t *data = s_msg + SP_TAG_HDR, uid[8], b[32], size = 0, blocks = 0;
    memcpy(uid, t.uid, 8);
    bool said = false;
    for (int k = 0; k < 5 && !said && !PN5180::failStage; k++) said = V.getSystemInfo(uid, &size, &blocks) == ISO15693_EC_OK;
    if (!said || size == 0 || size > 32) return false;
    int n = 0, max = min((int)blocks, SP_TAG_DATA_MAX / 4);
    for (; n < max; n++) {
        bool ok = false;                   // one block left out would spoil all that follows
        for (int k = 0; k < 10 && !ok && !PN5180::failStage; k++) { service(); ok = V.readSingleBlock(t.uid, (uint8_t)n, b, size) == ISO15693_EC_OK; }
        if (!ok) break;
        memset(data + n * 4, 0, 4);
        memcpy(data + n * 4, b, min((int)size, 4));
    }
    if (n) send_tag(t, (uint8_t)n, 0, (uint16_t)(n * 4));
    return n > 0;
}

// ── writing (tag_write.h) ────────────────────────────────────────────────────
// One at a time, when the tag it is for answers.
static uint8_t s_job[SP_DOWN_MAX];
static uint16_t s_job_n;
static uint32_t s_job_at;
static bool s_writing;

static void wrote(int result)
{
    uint8_t m[SP_WROTE_LEN];
    memcpy(m, s_job, 9);
    m[9] = (uint8_t)result;
    send_msg(SP_MSG_WROTE, m, sizeof(m));
}
void tags_write(const uint8_t *m, uint16_t n)
{
    sp_write_t w;
    if (!sp_write_unpack(m, n, &w) || (s_writing && memcmp(s_job, m, 9))) return;
    if (!s_writing) { memcpy(s_job, m, n); s_job_n = n; s_job_at = millis(); }      // else it was asked again: it is at it
    wrote(SP_W_TAKEN);
}

static bool nt_read(void *ctx, int page, uint8_t b[4])
{
    uint8_t all[16];
    if (!read_pages(*(Tag *)ctx, page, all, 8)) return false;
    memcpy(b, all, 4);
    return true;
}
static bool nt_write(void *ctx, int page, const uint8_t b[4])
{
    const uint8_t c[6] = {0xA2, (uint8_t)page, b[0], b[1], b[2], b[3]};
    uint32_t st;
    bool said = talk(A, c, 6, 0, 10, &st);  // its answer is 4 bits with no checksum: reading it back says more
    if (!said) pick(*(Tag *)ctx);
    return said;
}
static bool v_read(void *ctx, int block, uint8_t b[4])
{
    for (int k = 0; k < 10 && !PN5180::failStage; k++) { service(); if (V.readSingleBlock(((Tag *)ctx)->uid, (uint8_t)block, b, 4) == ISO15693_EC_OK) return true; }
    return false;
}
static bool v_write(void *ctx, int block, const uint8_t b[4])
{
    uint8_t c[15] = {0x22, 0x21};
    uint32_t st;
    memcpy(c + 2, ((Tag *)ctx)->uid, 8);
    c[10] = (uint8_t)block;
    memcpy(c + 11, b, 4);
    return talk(V, c, sizeof(c), 0, 30, &st);
}
static bool mc_there(void *ctx) { return pick_either(*(Tag *)ctx) || pick_either(*(Tag *)ctx); }
static bool mc_open(void *ctx, int sector)
{
    Tag &t = *(Tag *)ctx;
    for (int k = 0; k < 6 && !PN5180::failStage; k++) if (pick_either(t) && auth(t, (uint8_t)(sector * 4), DEFAULT_KEY)) return true;
    return false;
}
static bool mc_read(void *, int block, uint8_t b[16]) { return read_block((uint8_t)block, b); }
static bool mc_write(void *, int block, const uint8_t b[16]) { return A.mifareBlockWrite16((uint8_t)block, b) == 0x0A; }

static void write_tag(Tag &t, const sp_write_t &w)
{
    const bool v = t.type == SP_TAG_ISO15693;
    int r = SP_W_OTHER;
    s_writing = true;
    if (t.type == SP_TAG_MIFARE_CLASSIC) {
        const tw_classic_t io = {mc_there, mc_open, mc_read, mc_write, &t};
        uint16_t whole;
        if ((t.sak & 0x7F) != 0x08) r = SP_W_OTHER;         // only the 1K
        else if (w.flags & SP_WRITE_PATTERN) r = tw_classic_pattern(&io);
        else if (w.flags & SP_WRITE_DUMP) {
            r = tw_classic_dump(&io, s_msg + SP_TAG_HDR, &whole);
            s_as = SP_MSG_DUMP;
            if (r == SP_W_OK) send_tag(t, 16, whole, SP_DUMP_CLASSIC);
        }
    } else {
        const tw_io_t io = {v ? v_read : nt_read, v ? v_write : nt_write, &t};
        uint8_t uid[8], size = 0, blocks = 0;
        memcpy(uid, t.uid, 8);
        for (int k = 0; v && k < 5 && !size && !PN5180::failStage; k++) if (V.getSystemInfo(uid, &size, &blocks) != ISO15693_EC_OK) size = 0;
        if (!v) pick_either(t);
        if (v && size != 4) r = size ? SP_W_OTHER : SP_W_GONE;
        else if (w.flags & SP_WRITE_DUMP) { s_as = SP_MSG_DUMP; r = (v ? read_v(t) : read_ntag(t)) ? SP_W_OK : SP_W_GONE; }
        else if (w.flags & SP_WRITE_PATTERN) r = tw_pattern(&io, t.type, blocks);
        else {
            const tw_job_t j = {t.type, blocks, (w.flags & SP_WRITE_REPLACE) != 0, w.first, w.last, s_job + SP_WRITE_HDR, s_job_n - SP_WRITE_HDR};
            r = tw_write(&io, &j);
        }
    }
    s_as = SP_MSG_TAG;
    s_writing = false;
    s_job_n = 0;
    wrote(r);
    if (w.flags & SP_WRITE_DUMP) return;
    s_kept.ok = 0;                         // what is on it now is to be read
    t.step = first_step(t);
    t.tries = t.set = 0;
}
static void write_due(bool v)
{
    sp_write_t w;
    if (!s_job_n || !sp_write_unpack(s_job, s_job_n, &w)) return;
    for (auto &t : s_tag)
        if (t.used && !t.misses && (t.type == SP_TAG_ISO15693) == v && t.len == w.uid_len && !memcmp(t.uid, w.uid, t.len)) { write_tag(t, w); return; }
    if (millis() - s_job_at > SP_WRITE_MS) { s_job_n = 0; wrote(SP_W_GONE); }
}

static void after_read(Tag &t, bool ok)
{
    if (!ok && PN5180::failStage) return;  // the reader's fault: not a try
    if (!ok) t.ear ^= 1;
    if (ok || ++t.tries >= 3) {
        if (!ok) send_tag(t, 0, 0, 0);     // its id still says which spool it is
        t.step = DONE;
    }
}

static void step_classic(Tag &t)
{
    if (t.step == ASK) {
        // One tag's keys at a time.
        for (auto &o : s_tag) if (&o != &t && o.used && o.step == WAIT) return;
        uint8_t m[5];
        memcpy(m, t.uid, 4);
        m[4] = t.set;
        s_key_state = 0;
        send_msg(SP_MSG_NEED_KEYS, m, sizeof(m));
        t.asked = millis();
        t.step = WAIT;
        return;
    }
    if (t.step == WAIT) {
        uint8_t k = s_key_state;
        if (k && memcmp(s_key_uid, t.uid, 4)) k = s_key_state = 0;
        if (!k && millis() - t.asked < KEY_WAIT_MS) return;
        bool have = k == 1 || k == 2;
        // More than one maker derives keys from the UID. Sector 1 is the one they all write.
        // A miss can be the radio's, so each is tried a few times before the next maker's.
        if (k == 2) {
            bool opens = false;
            for (int i = 0; i < 8 && !opens && !PN5180::failStage; i++) opens = pick(t) && auth(t, 4, s_keys + (i % 2) * 6);
            if (!opens) { t.set++; t.step = ASK; return; }
        }
        after_read(t, read_classic(t, have));
        if (t.step != DONE) { t.step = ASK; t.set = 0; }
        memset(s_keys, 0, sizeof(s_keys));
        s_key_state = 0;
        return;
    }
    if (t.step == READ) after_read(t, read_classic(t, false));
}

// ── ──────────────────────────────────────────────────────────────────────────
static void failed(const char *what)
{
    s_nf[NF_FAULTS]++;
    uint8_t c = PN5180::failCmd, st = PN5180::failStage;     // before asking anything more
    int busy = digitalRead(PIN_NFC_BUSY);
    uint32_t irq = 0, rf = 0;
    PN5180::failStage = 0;                 // let these two through
    digitalWrite(PIN_NFC_NSS, HIGH);
    delay(2);
    bool a = A.readRegister(IRQ_STATUS, &irq), b = A.readRegister(RF_STATUS, &rf);
    logf("NFC %s: cmd %02X stage %d busy %d, irq %d %08lX rf %d %08lX", what, c, st, busy, a, (unsigned long)irq, b, (unsigned long)rf);
    s_ok = false;
}

static bool start_reader()
{
    PN5180::failStage = PN5180::failCmd = 0;
    uint8_t fw[2] = {0, 0};
    if (!A.reset()) return false;
    if (!A.readEEprom(FIRMWARE_VERSION, fw, 2) || (fw[0] == 0 && fw[1] == 0) || (fw[0] == 0xFF && fw[1] == 0xFF)) return false;
    bool irq = A.useIRQ(PIN_NFC_IRQ) && V.useIRQ(PIN_NFC_IRQ);
    logf("PN5180 firmware %d.%d%s", fw[1], fw[0], irq ? "" : ", its IRQ line does not work");
    // The chip's own power control, from its EEPROM (0x59, 0x5C, 0x81, 0x5F). Our antenna filter is the kind NXP says to turn it off for (AN11740, 4.2.1.3).
    uint8_t ctl = 0, trim = 0, gears = 0, lim[4] = {0};
    if (A.readEEprom(0x59, &ctl, 1) && A.readEEprom(0x5C, &trim, 1) && A.readEEprom(0x81, &gears, 1) && A.readEEprom(0x5F, lim, 4))
        logf("PN5180 power control %s %02X, trim %d, %d gears, limits %d %d", ctl & 1 ? "on" : "off", ctl, (int8_t)trim, gears, lim[0] | lim[1] << 8, lim[2] | lim[3] << 8);
    return true;
}

void tags_begin()
{
    SPI.begin();
    pinMode(PIN_NFC_IRQ, INPUT);
    A.begin();
    s_ok = start_reader();
    if (!s_ok) logf("no NFC reader");
}

// Our own field is off: is another one on? Ours takes a moment to go.
static void look_for_others()
{
    uint32_t rf;
    delay(2);
    for (int i = 0; i < 4; i++) {
        delay(1);
        if (!A.readRegister(RF_STATUS, &rf)) return;
        s_nf[NF_LOOKS]++;
        s_nf[NF_OTHER] += rf >> 16 & 1;
    }
}
// Every tag is told to sleep, which none answers. What is received then is noise.
static bool noisy()
{
    uint32_t irq = 0;
    frame_setup(true, 0);
    static const uint8_t halt[2] = {0x50, 0x00};
    A.clearIRQStatus(0xFFFFFFFF);
    if (!A.sendData(halt, 2, 0)) return false;
    delay(3);
    return A.readRegister(IRQ_STATUS, &irq) && (irq & (RX_IRQ_STAT | RX_SOF_DET_IRQ_STAT | RX_SC_DET_IRQ_STAT));
}
static void count_load()
{
    uint32_t rf;
    if (!A.readRegister(RF_STATUS, &rf)) return;
    uint16_t v = rf & RF_STATUS_AGC_MASK;
    if (!s_nf[NF_ROUNDS] || v < s_nf[NF_LOAD_MIN]) s_nf[NF_LOAD_MIN] = v;
    if (v > s_nf[NF_LOAD_MAX]) s_nf[NF_LOAD_MAX] = v;
    s_load_sum += v;
    s_nf[NF_ROUNDS]++;
}
static void send_counts()
{
    static uint32_t at;
    if (millis() - at < SP_NFC_MS) return;
    at = millis();
    if (s_nf[NF_ROUNDS]) s_nf[NF_LOAD_AVG] = (uint16_t)(s_load_sum / s_nf[NF_ROUNDS]);
    send_msg(SP_MSG_NFC, (const uint8_t *)s_nf, SP_NFC_LEN);
    memset(s_nf, 0, sizeof(s_nf));
    s_load_sum = 0;
}
// Where the chip keeps them (datasheet rev 4.3). RF_ON and loading a protocol's settings put its own back.
static const struct { uint8_t reg, at, most; } TUNE[SP_TUNES] = {{0x22, 0, 3}, {0x22, 2, 3}, {SIGPRO_RM_CONFIG, 12, 15}, {0x27, 1, 4}};
static void listen(int ear)
{
    if (s_tuned) ear = 2;
    if (s_ear == ear) return;
    s_ear = ear;
    const uint8_t *to = ear == 2 ? s_tune : EARS[ear];
    for (int i = 0; i < SP_TUNES; i++) {
        if (to[i] > TUNE[i].most) continue;
        // POWER is two bits and, above them, one that overrules them.
        uint32_t mask = i == SP_TUNE_POWER ? 7 : TUNE[i].most, v = to[i];
        A.writeRegisterWithAndMask(TUNE[i].reg, ~(mask << TUNE[i].at));
        if (v) A.writeRegisterWithOrMask(TUNE[i].reg, v << TUNE[i].at);
    }
}
static void try_signal()
{
    uint8_t m[SP_SIGNAL_LEN] = {0}, *o = m + SP_TUNES;
    uint32_t v;
    for (int i = 0; i < SP_TUNES; i++) if (A.readRegister(TUNE[i].reg, &v)) m[i] = v >> TUNE[i].at & (i == SP_TUNE_POWER ? 7 : TUNE[i].most);
    if (A.readRegister(RF_STATUS, &v)) { o[0] = (uint8_t)v; o[1] = v >> 8 & 3; }
    for (int i = 0; i < SP_SIGNAL_N && !PN5180::failStage; i++) { o[2] += noisy(); o[3] += wake(true); }
    o += 4;
    int k = 0;
    for (auto &t : s_tag) {
        if (!t.used || t.type == SP_TAG_ISO15693 || k == SP_SIGNAL_TAGS) continue;
        uint8_t *to = o + k++ * 5;
        memcpy(to, t.uid, 4);
        for (int i = 0; i < SP_SIGNAL_N && !PN5180::failStage; i++) to[4] += pick(t);
    }
    send_msg(SP_MSG_NFC, m, sizeof(m));
}

void tags_poll()
{
    send_counts();
    static uint32_t retry;
    static bool dead;                      // the last reset did not bring it back
    bool say = s_rescan;
    if (s_rescan) { s_rescan = false; for (auto &t : s_tag) t.used = false; }
    if (!s_ok) {
        if (dead && millis() - retry < 5000) return;
        retry = millis();
        s_ok = start_reader();
        dead = !s_ok;
        if (!s_ok) return;
    }
    A.setRF_off();
    look_for_others();
    s_crc = s_align = -1;
    if (!A.setupRF()) { failed("field A did not come on"); return; }
    s_ear = -1;                            // its field coming on put the chip's own back
    listen(0);
    delay(6);
    uint32_t rf;                           // bits 9:0, the AGC: how much what is near loads the antenna
    if (say && A.readRegister(RF_STATUS, &rf)) logf("antenna load %d, gear %d", (int)(rf & 0x3FF), (int)(rf >> 20 & 15));
    count_load();
    if (s_signal) {
        s_signal = false;
        try_signal();
        if (PN5180::failStage) { failed("stopped (signal)"); return; }
        A.setRF_off();
        return;
    }
    s_nf[NF_NOISE] += noisy();
    for (auto &t : s_tag) {
        if (!t.used || t.type == SP_TAG_ISO15693) continue;
        bool there = pick_either(t);
        sleep_tag();
        if (PN5180::failStage) break;          // the reader stopped, which says nothing about the tag
        if (there) t.misses = 0; else missed(t);
    }
    find_a(1);
    if (!PN5180::failStage && !s_tuned) find_a(0);
    for (auto &t : s_tag) {
        if (!t.used || !t.again) continue;
        t.again = false;
        send_seen(t);
        if (t.step == DONE) { t.step = first_step(t); t.tries = t.set = 0; }    // else it is being read already
    }
    write_due(false);
    for (auto &t : s_tag) {
        if (!t.used || t.misses || t.step == DONE) continue;
        if (t.type == SP_TAG_MIFARE_CLASSIC) step_classic(t);
        else if (t.type == SP_TAG_NTAG) after_read(t, read_ntag(t));
    }
    sleep_tag();
    if (PN5180::failStage) { failed("stopped (A)"); return; }

    s_crc = s_align = -1;
    if (!V.setupRF()) { failed("field V did not come on"); return; }
    delay(2);
    uint8_t ids[MAX_TAGS][8];
    int n = ac_find(ask_v, nullptr, 64, ids, MAX_TAGS, 40);
    if (PN5180::failStage) { failed("stopped (V)"); return; }
    for (auto &t : s_tag) {
        if (!t.used || t.type != SP_TAG_ISO15693) continue;
        bool there = false;
        for (int i = 0; i < n; i++) there |= !memcmp(ids[i], t.uid, 8);
        if (!there) missed(t);
    }
    for (int i = 0; i < n; i++) if (ids[i][7] == 0xE0) found(SP_TAG_ISO15693, ids[i], 8, 0);
    write_due(true);
    for (auto &t : s_tag)
        if (t.used && t.type == SP_TAG_ISO15693 && !t.misses && t.step != DONE) after_read(t, read_v(t));
    A.setRF_off();                         // until the next round
}
