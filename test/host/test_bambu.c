// Host checks of bambu_status.c: a full report, a delta, and the H2D's packed temps;
// then real reports from test/host/data/bambu (the directory is argv[1]), replayed.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "bambu_status.h"

static const char *data_dir = "test/host/data/bambu";

// A data file's "messages", fed in order into s.
static void replay(bambu_status_t *s, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", data_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    assert(buf && fread(buf, 1, (size_t)n, f) == (size_t)n);
    buf[n] = 0;
    fclose(f);
    cJSON *doc = cJSON_Parse(buf);
    assert(doc);
    const cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(doc, "messages")) {
        if (cJSON_IsNull(m)) continue;
        char *one = cJSON_PrintUnformatted(m);
        assert(bambu_status_merge(s, one, strlen(one)));
        free(one);
    }
    cJSON_Delete(doc);
    free(buf);
}

static void merge_str(bambu_status_t *s, const char *js) { assert(bambu_status_merge(s, js, strlen(js))); }

// The relay, parsed back.
static cJSON *relay(const bambu_status_t *s)
{
    char *js = bambu_status_json(s);
    assert(js);
    cJSON *r = cJSON_Parse(js);
    assert(r);
    free(js);
    return r;
}

// The relay's tray in a slot, or NULL.
static const cJSON *slot(const cJSON *r, const char *list, int n)
{
    const cJSON *t;
    cJSON_ArrayForEach(t, cJSON_GetObjectItem(r, list)) if (cJSON_GetObjectItem(t, "slot")->valueint == n) return t;
    return NULL;
}

static const char *sval(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static int count(const cJSON *r, const char *list) { return cJSON_GetArraySize(cJSON_GetObjectItem(r, list)); }


// ── Memory: what parsing costs, counted through cJSON's hooks ─────────────────
static size_t mem_now, mem_peak;
static void *count_malloc(size_t n)
{
    size_t *p = malloc(n + sizeof(size_t));
    if (!p) return NULL;
    *p = n;
    mem_now += n;
    if (mem_now > mem_peak) mem_peak = mem_now;
    return p + 1;
}
static void count_free(void *q)
{
    if (!q) return;
    size_t *p = (size_t *)q - 1;
    mem_now -= *p;
    free(p);
}

// The largest single message in a data file, printed back as the printer sends it.
static char *largest_message(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", data_dir, name);
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    assert(buf && fread(buf, 1, (size_t)n, f) == (size_t)n);
    buf[n] = 0;
    fclose(f);
    cJSON *doc = cJSON_Parse(buf);
    free(buf);
    char *best = NULL;
    const cJSON *m;
    cJSON_ArrayForEach(m, cJSON_GetObjectItem(doc, "messages")) {
        char *one = cJSON_PrintUnformatted(m);
        if (!best || strlen(one) > strlen(best)) { free(best); best = one; } else free(one);
    }
    cJSON_Delete(doc);
    return best;
}

// The merge holds a tree of one member of "print" at a time, never of all of it.
static void check_memory(const char *name)
{
    char *msg = largest_message(name);
    size_t len = strlen(msg);
    cJSON_Hooks h = { count_malloc, count_free };
    cJSON_InitHooks(&h);
    mem_now = mem_peak = 0;
    cJSON *whole = cJSON_ParseWithLength(msg, len);
    assert(whole);
    cJSON_Delete(whole);
    size_t whole_peak = mem_peak;
    assert(mem_now == 0);
    bambu_status_t a = {0};
    mem_now = mem_peak = 0;
    assert(bambu_status_merge(&a, msg, len));
    size_t merge_peak = mem_peak;
    assert(mem_now == 0);   // nothing kept
    cJSON_InitHooks(NULL);
    printf("  %s: %zu-byte report, a whole tree %zu bytes, the merge's peak %zu\n", name, len, whole_peak, merge_peak);
    assert(merge_peak * 3 < whole_peak);   // measured: about a quarter, or less
    free(msg);
}

static void check_rx(void)
{
    bambu_rx_t rx = {0};
    const char *msg;
    size_t len;
    // In one piece: read in place, nothing allocated.
    const char *one = "{\"print\":{}}";
    assert(bambu_rx_feed(&rx, one, strlen(one), 0, strlen(one), 1024, &msg, &len) == BRX_DONE);
    assert(msg == one && len == strlen(one) && !rx.buf);
    // In three pieces: a buffer the size of the message, plus its terminator.
    const char *full = "{\"print\":{\"mc_percent\":42}}";
    size_t n = strlen(full);
    assert(bambu_rx_feed(&rx, full, 5, 0, n, 1024, &msg, &len) == BRX_MORE && rx.cap == n + 1);
    assert(bambu_rx_feed(&rx, full + 5, 10, 5, n, 1024, &msg, &len) == BRX_MORE);
    assert(bambu_rx_feed(&rx, full + 15, n - 15, 15, n, 1024, &msg, &len) == BRX_DONE);
    assert(len == n && !memcmp(msg, full, n) && msg[n] == 0);
    bambu_status_t s = {0};
    assert(bambu_status_merge(&s, msg, len) && s.percent == 42);
    // A smaller one reuses the buffer; release gives it back.
    char *kept = rx.buf;
    assert(bambu_rx_feed(&rx, full, 4, 0, 10, 1024, &msg, &len) == BRX_MORE && rx.buf == kept);
    bambu_rx_release(&rx);
    assert(!rx.buf && !rx.cap);
    // Too long for max: the whole message is skipped, and the next one starts clean.
    assert(bambu_rx_feed(&rx, full, 5, 0, 5000, 1024, &msg, &len) == BRX_TOO_BIG && !rx.buf);
    assert(bambu_rx_feed(&rx, full, 5, 5, 5000, 1024, &msg, &len) == BRX_SKIPPED);
    // A piece out of order drops the message.
    assert(bambu_rx_feed(&rx, full, 5, 0, n, 1024, &msg, &len) == BRX_MORE);
    assert(bambu_rx_feed(&rx, full + 6, 5, 6, n, 1024, &msg, &len) == BRX_SKIPPED);
    assert(bambu_rx_feed(&rx, full + 11, n - 11, 11, n, 1024, &msg, &len) == BRX_SKIPPED && !msg);
    bambu_rx_release(&rx);
    puts("  reassembly ok");
}

int main(int argc, char **argv)
{
    if (argc > 1) data_dir = argv[1];
    bambu_status_t s = {0};
    const char *full =
        "{\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":42,\"mc_remaining_time\":37,\"layer_num\":120,"
        "\"total_layer_num\":300,\"subtask_name\":\"bracket\",\"nozzle_temper\":219.5,\"nozzle_target_temper\":220,"
        "\"bed_temper\":55,\"bed_target_temper\":55,\"wifi_signal\":\"-48dBm\",\"print_error\":0,\"nozzle_diameter\":\"0.4\","
        "\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\",\"tray_color\":\"FF0000FF\",\"remain\":80,"
        "\"nozzle_temp_min\":\"190\",\"nozzle_temp_max\":\"230\"},{\"id\":\"1\"},{\"id\":\"2\",\"tray_type\":\"PETG\","
        "\"tray_color\":\"00FF00FF\",\"remain\":-1}]}]}}}";
    assert(bambu_status_merge(&s, full, strlen(full)));
    assert(!strcmp(s.gcode_state, "RUNNING") && s.percent == 42 && s.layer == 120 && s.total_layers == 300);
    assert(s.wifi_dbm == -48 && fabsf(s.nozzle_diameter - 0.4f) < 1e-6 && fabsf(s.nozzle - 219.5f) < 1e-6);
    assert(s.ams_count == 1 && s.tray_count == 3 && s.trays[0].present && !s.trays[1].present && s.trays[2].present);
    assert(s.trays[0].color == 0xFF0000FFul && s.trays[0].temp_max == 230);

    // A delta: only what changed. Everything else is kept.
    const char *delta = "{\"print\":{\"mc_percent\":43,\"nozzle_temper\":220.1}}";
    assert(bambu_status_merge(&s, delta, strlen(delta)));
    assert(s.percent == 43 && !strcmp(s.gcode_state, "RUNNING") && s.layer == 120 && s.tray_count == 3);

    // H2D: temperatures packed as target << 16 | current.
    const char *h2d = "{\"print\":{\"device\":{\"extruder\":{\"info\":[{\"id\":0,\"temp\":14418140},{\"id\":1,\"temp\":0}]},"
                      "\"bed\":{\"info\":{\"temp\":3604535}},\"ctc\":{\"info\":{\"temp\":38}}}}}";
    assert(bambu_status_merge(&s, h2d, strlen(h2d)));
    assert(s.nozzle == 220 && s.nozzle_target == 220 && s.bed == 55 && s.bed_target == 55 && s.chamber == 38);

    assert(!bambu_status_merge(&s, "{\"info\":{}}", 11));
    char *js = bambu_status_json(&s);
    assert(js && strstr(js, "\"gcodeState\":\"RUNNING\"") && strstr(js, "\"type\":\"PETG\""));
    free(js);

    // An H2D with an AMS 2 Pro and two AMS HTs: a Bambu RFID spool, a third-party
    // spool (all-zero uuid), an empty tray, and a two-color spool in an HT.
    bambu_status_t h = {0};
    const char *ams =
        "{\"print\":{\"gcode_state\":\"IDLE\",\"ams\":{\"ams\":["
        "{\"id\":\"0\",\"humidity\":\"4\",\"humidity_raw\":\"21\",\"temp\":\"24.5\",\"info\":\"1003\",\"tray\":["
          "{\"id\":\"0\",\"tray_type\":\"PLA\",\"tray_color\":\"161616FF\",\"remain\":62,\"tray_sub_brands\":\"PLA Basic\","
          "\"tray_info_idx\":\"GFA00\",\"tray_id_name\":\"A00-K0\",\"tray_uuid\":\"A1B2C3D4E5F60718293A4B5C6D7E8F90\",\"tag_uid\":\"04A1B2C3D4E5F601\","
          "\"tray_weight\":\"1000\",\"tray_diameter\":\"1.75\",\"bed_temp\":\"35\",\"drying_temp\":\"55\",\"drying_time\":\"8\","
          "\"nozzle_temp_min\":\"190\",\"nozzle_temp_max\":\"230\",\"cols\":[\"161616FF\"]},"
          "{\"id\":\"1\",\"tray_type\":\"PETG\",\"tray_color\":\"FFFFFFFF\",\"remain\":-1,\"tray_sub_brands\":\"\","
          "\"tray_info_idx\":\"GFG99\",\"tray_uuid\":\"00000000000000000000000000000000\",\"tag_uid\":\"0000000000000000\","
          "\"tray_weight\":\"0\",\"tray_diameter\":\"1.75\"},"
          "{\"id\":\"2\",\"tray_type\":\"\"},{\"id\":\"3\",\"tray_type\":\"\"}]},"
        "{\"id\":\"128\",\"humidity_raw\":\"12\",\"temp\":\"45\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\","
          "\"tray_color\":\"FF0000FF\",\"remain\":20,\"tray_sub_brands\":\"PLA Silk \\\"Dual\\\"\",\"tray_info_idx\":\"GFA05\","
          "\"tray_uuid\":\"0F0E0D0C0B0A09080706050403020100\",\"tray_weight\":\"1000\",\"cols\":[\"FF0000FF\",\"0000FFFF\"]}]},"
        "{\"id\":\"129\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"\"}]}"
        "]}}}";
    assert(bambu_status_merge(&h, ams, strlen(ams)));
    assert(h.ams_count == 3 && h.units[0].id == 0 && h.units[1].id == 128 && h.units[2].id == 129);
    assert(h.units[0].trays == 4 && h.units[1].trays == 1 && h.units[0].humidity_pct == 21 && h.units[0].humidity_level == 4);
    assert(h.units[2].humidity_pct == -1 && h.units[2].temp < -999);
    assert(!strcmp(h.trays[0].uuid, "A1B2C3D4E5F60718293A4B5C6D7E8F90") && !strcmp(h.trays[0].filament_id, "GFA00"));
    assert(h.trays[0].weight_g == 1000 && fabsf(h.trays[0].diameter_mm - 1.75f) < 1e-6 && h.trays[0].dry_hours == 8);
    assert(h.trays[1].present && h.trays[1].uuid[0] == 0 && h.trays[1].tag_uid[0] == 0);
    assert(!h.trays[2].present && h.trays[4].present && h.trays[4].ncols == 2 && !h.trays[8].present);
    assert(h.tray_count == 5);
    js = bambu_status_json(&h);
    assert(js);
    assert(strstr(js, "\"uuid\":\"A1B2C3D4E5F60718293A4B5C6D7E8F90\"") && strstr(js, "\"filamentId\":\"GFA00\"") && strstr(js, "\"variantId\":\"A00-K0\""));
    assert(strstr(js, "\"subBrand\":\"PLA Silk \\\"Dual\\\"\""));            // escaped
    assert(strstr(js, "{\"index\":1,\"id\":128,\"trays\":1"));
    assert(strstr(js, "\"slot\":4,") && strstr(js, "\"colors\":[4278190335,65535]"));
    assert(!strstr(js, "\"slot\":2,"));
    // The whole thing still parses as JSON, with the old keys intact.
    cJSON *back = cJSON_Parse(js);
    assert(back && cJSON_GetArraySize(cJSON_GetObjectItem(back, "trays")) == 3);
    assert(cJSON_GetObjectItem(back, "amsCount")->valueint == 3);
    cJSON_Delete(back);
    free(js);

    // ── Real reports ──────────────────────────────────────────────────────────

    // A user preset's filament id has 8 characters (P8d19ba6): kept whole.
    bambu_status_t a1 = {0};
    replay(&a1, "ha-a1-ams-lite-third-party.json");
    cJSON *r = relay(&a1);
    assert(count(r, "trays") == 4);
    bool preset = false;
    const cJSON *t;
    cJSON_ArrayForEach(t, cJSON_GetObjectItem(r, "trays")) if (!strcmp(sval(t, "filamentId"), "P8d19ba6")) preset = true;
    assert(preset);
    cJSON_Delete(r);

    // A partial update lists one unit, one tray, one field. Only that changes:
    // unit 1 keeps its place and its other trays, unit 0 is untouched.
    bambu_status_t pu = {0};
    replay(&pu, "synth-partial-tray-update.json");
    r = relay(&pu);
    assert(count(r, "amsUnits") == 2 && count(r, "trays") == 3);
    assert(cJSON_GetObjectItem(slot(r, "trays", 4), "remain")->valueint == 99);
    assert(!strcmp(sval(slot(r, "trays", 4), "type"), "PLA") && slot(r, "trays", 0) && slot(r, "trays", 1));
    cJSON_Delete(r);

    // H2D with four AMS and two HTs, external spools in vir_slot (254, 255) and
    // vt_tray (255 again): two external trays, by the printer's ids.
    bambu_status_t ext = {0};
    replay(&ext, "ha-h2d-four-ams-two-ht-external-spool.json");
    r = relay(&ext);
    assert(count(r, "amsUnits") == 6 && count(r, "externalTrays") == 2);
    assert(!strcmp(sval(slot(r, "externalTrays", 254), "type"), "PLA") && !strcmp(sval(slot(r, "externalTrays", 254), "filamentId"), "GFA01"));
    assert(!strcmp(sval(slot(r, "externalTrays", 255), "type"), "TPU"));
    assert(cJSON_GetObjectItem(slot(r, "externalTrays", 255), "color")->valuedouble == (double)0x9B9EA0FFul);
    assert(!slot(r, "trays", 254));   // not mixed in with the AMS trays
    cJSON_Delete(r);

    // P1P: no AMS, only vt_tray (254).
    bambu_status_t p1p = {0};
    replay(&p1p, "ha-p1p-no-ams.json");
    r = relay(&p1p);
    assert(count(r, "trays") == 0 && count(r, "amsUnits") == 0 && count(r, "externalTrays") == 1);
    assert(!strcmp(sval(slot(r, "externalTrays", 254), "type"), "PETG") && !strcmp(sval(slot(r, "externalTrays", 254), "filamentId"), "GFSNL08"));
    cJSON_Delete(r);
    // The spool taken off: an empty tray_type empties it.
    merge_str(&p1p, "{\"print\":{\"vt_tray\":{\"id\":\"254\",\"tray_type\":\"\",\"tray_info_idx\":\"\"}}}");
    r = relay(&p1p);
    assert(count(r, "externalTrays") == 0);
    cJSON_Delete(r);

    // The user's H2D (AMS 2 Pro with four untagged PLA, HTs 128/129 with Bambu PLA
    // Basic), captured over local MQTT: the full report it sends every ~1.4 s.
    bambu_status_t live = {0};
    replay(&live, "live-h2d-full.json");
    char *before = bambu_status_json(&live);
    r = relay(&live);
    assert(count(r, "amsUnits") == 3 && count(r, "trays") == 6 && count(r, "externalTrays") == 0);
    assert(!strcmp(sval(slot(r, "trays", 4), "variantId"), "A00-W01") && !strcmp(sval(slot(r, "trays", 8), "variantId"), "A00-R00"));
    assert(!strcmp(sval(slot(r, "trays", 0), "filamentId"), "GFL03") && !sval(slot(r, "trays", 0), "uuid")[0]);
    cJSON_Delete(r);
    // The stream's full reports differ only in temperatures: the AMS part of the
    // relay (from amsCount on) stays the same.
    replay(&live, "live-h2d-stream.json");
    char *after = bambu_status_json(&live);
    assert(strcmp(before, after) && !strcmp(strstr(before, "\"amsCount\""), strstr(after, "\"amsCount\"")));
    free(after);

    // Partial updates on top of it: one HT tray's remain, then one AMS tray emptied.
    merge_str(&live, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"129\",\"tray\":[{\"id\":\"0\",\"remain\":16}]}]}}}");
    merge_str(&live, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"2\"}]}]}}}");
    r = relay(&live);
    assert(count(r, "amsUnits") == 3 && count(r, "trays") == 5 && !slot(r, "trays", 2));
    assert(cJSON_GetObjectItem(slot(r, "trays", 8), "remain")->valueint == 16);
    assert(!strcmp(sval(slot(r, "trays", 8), "uuid"), "AD754A828EA04BF0BD143F3F2E4CBA72"));
    assert(cJSON_GetObjectItem(slot(r, "trays", 4), "remain")->valueint == 20);
    cJSON_Delete(r);
    // A partial update for a unit the panel has not seen: added, nothing else moves.
    merge_str(&live, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"1\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PETG\",\"tray_color\":\"00FF00FF\"}]}]}}}");
    assert(live.ams_count == 4 && live.units[3].id == 1 && live.trays[12].present && live.trays[4].present);

    // The next full report (the HT 129 unplugged: ams_exist_bits 11, two units)
    // puts units back in the printer's order and drops the missing ones.
    replay(&live, "live-h2d-full.json");
    merge_str(&live, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"11\",\"ams\":[{\"id\":\"0\",\"tray\":[]},{\"id\":\"128\",\"tray\":[]}]}}}");
    r = relay(&live);
    assert(count(r, "amsUnits") == 2 && cJSON_GetObjectItem(r, "amsCount")->valueint == 2);
    assert(count(r, "trays") == 5 && slot(r, "trays", 4) && !slot(r, "trays", 8) && !slot(r, "trays", 12));
    assert(!strcmp(sval(slot(r, "trays", 4), "variantId"), "A00-W01"));
    cJSON_Delete(r);
    // Drying, as the same H2D reported it: the HT's tray reads empty, and the unit
    // says what it dries, at what and for how long. Nothing once it is done.
    merge_str(&live, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"128\",\"dry_time\":418,\"info\":\"51942124\","
                     "\"dry_setting\":{\"dry_duration\":18,\"dry_filament\":\"TPU-AMS\",\"dry_temperature\":75},"
                     "\"tray\":[{\"id\":\"0\",\"state\":10}]}]}}}");
    r = relay(&live);
    assert(!slot(r, "trays", 4));
    const cJSON *units = cJSON_GetObjectItem(r, "amsUnits");
    assert(!cJSON_GetObjectItem(cJSON_GetArrayItem(units, 0), "drying"));
    const cJSON *dry = cJSON_GetObjectItem(cJSON_GetArrayItem(units, 1), "drying");
    assert(dry && !strcmp(sval(dry, "filament"), "TPU-AMS"));
    assert(cJSON_GetObjectItem(dry, "temp")->valueint == 75 && cJSON_GetObjectItem(dry, "hours")->valueint == 18);
    assert(cJSON_GetObjectItem(dry, "minutesLeft")->valueint == 418);
    cJSON_Delete(r);
    merge_str(&live, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"128\",\"dry_time\":0,"
                     "\"dry_setting\":{\"dry_duration\":-1,\"dry_filament\":\"\",\"dry_temperature\":-1}}]}}}");
    r = relay(&live);
    assert(!cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(r, "amsUnits"), 1), "drying"));
    cJSON_Delete(r);

    // And plugged back in: the full report gives the same relay as at the start.
    replay(&live, "live-h2d-full.json");
    after = bambu_status_json(&live);
    assert(!strcmp(before, after));
    free(after);
    free(before);

    // A full report that reorders units (HT first) keeps each unit's trays with it.
    bambu_status_t ro = {0};
    replay(&ro, "live-h2d-full.json");
    merge_str(&ro, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"31\",\"ams\":[{\"id\":\"129\"},{\"id\":\"0\"},{\"id\":\"128\"}]}}}");
    assert(ro.units[0].id == 129 && ro.units[1].id == 0 && ro.units[2].id == 128);
    assert(!strcmp(ro.trays[0].variant_id, "A00-R00") && !strcmp(ro.trays[4].filament_id, "GFL03") && !strcmp(ro.trays[8].variant_id, "A00-W01"));
    assert(ro.tray_count == 9 && ro.trays[7].present && !ro.trays[1].present);

    // No AMS at all any more (ams_exist_bits 0, empty list): every unit goes.
    merge_str(&ro, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"0\",\"ams\":[]}}}");
    assert(ro.ams_count == 0 && ro.tray_count == 0);

    // Nozzles. An H2D has two; its nozzle_type says one thing (here wrongly
    // stainless) and device.nozzle says what each side has.
    bambu_status_t nz = {0};
    replay(&nz, "ha-h2d-four-ams-two-ht-external-spool.json");
    r = relay(&nz);
    assert(count(r, "nozzles") == 2);
    const cJSON *right = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "nozzles"), 0);
    const cJSON *left = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "nozzles"), 1);
    assert(!strcmp(sval(right, "position"), "right") && !strcmp(sval(right, "type"), "HS01"));
    assert(!strcmp(sval(left, "position"), "left") && fabs(cJSON_GetObjectItem(left, "diameter")->valuedouble - 0.4) < 1e-6);
    assert(!strcmp(sval(r, "nozzleType"), "stainless_steel"));
    cJSON_Delete(r);
    // The left one swapped, then the right one taken off.
    merge_str(&nz, "{\"print\":{\"device\":{\"nozzle\":{\"exist\":3,\"info\":[{\"id\":1,\"type\":\"HH01\",\"diameter\":0.6}]}}}}");
    assert(!strcmp(nz.nozzles[1].type, "HH01") && !strcmp(nz.nozzles[0].type, "HS01"));
    merge_str(&nz, "{\"print\":{\"device\":{\"nozzle\":{\"exist\":2}}}}");
    r = relay(&nz);
    assert(count(r, "nozzles") == 1 && !strcmp(sval(cJSON_GetArrayItem(cJSON_GetObjectItem(r, "nozzles"), 0), "position"), "left"));
    cJSON_Delete(r);
    // One extruder: no side. An H2C's rack nozzles (16 and up) are not mounted.
    memset(&nz, 0, sizeof(nz));
    merge_str(&nz, "{\"print\":{\"device\":{\"extruder\":{\"info\":[{\"id\":0}]},\"nozzle\":{\"exist\":65537,"
                   "\"info\":[{\"id\":0,\"type\":\"HS01\",\"diameter\":0.4},{\"id\":16,\"type\":\"HS00\",\"diameter\":0.2}]}}}}");
    r = relay(&nz);
    assert(count(r, "nozzles") == 1 && !cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(r, "nozzles"), 0), "position"));
    cJSON_Delete(r);
    // A printer that reports none keeps the plain keys only.
    memset(&nz, 0, sizeof(nz));
    replay(&nz, "ha-p1p-no-ams.json");
    r = relay(&nz);
    assert(count(r, "nozzles") == 0 && !strcmp(sval(r, "nozzleType"), "stainless_steel"));
    cJSON_Delete(r);

    // The packed temperatures win over the plain ones wherever "device" stands, as
    // when the report was read as one tree.
    bambu_status_t ord = {0};
    merge_str(&ord, "{\"print\":{\"device\":{\"extruder\":{\"info\":[{\"id\":0,\"temp\":14418140}]}},\"nozzle_temper\":30,"
                    "\"nozzle_target_temper\":0}}");
    assert(ord.nozzle == 220 && ord.nozzle_target == 220);
    // The first of a repeated key counts; keys match regardless of case.
    merge_str(&ord, "{\"print\":{\"MC_PERCENT\":7,\"mc_percent\":9,\"layer_num\":3,\"layer_num\":4}}");
    assert(ord.percent == 7 && ord.layer == 3);
    // Strings with brackets and escaped quotes are skipped over whole.
    merge_str(&ord, "{\"print\":{\"hms\":[{\"x\":\"}]\\\"{\"}],\"subtask_name\":\"a \\\"b\\\" [c]\",\"mc_percent\":11}}");
    assert(ord.percent == 11 && !strcmp(ord.subtask, "a \"b\" [c]"));
    // Not whole, or not JSON: refused, nothing changed.
    assert(!bambu_status_merge(&ord, "{\"print\":{\"mc_percent\":12", 26));
    assert(!bambu_status_merge(&ord, "{\"print\":{\"mc_percent\":13}}}", 28));
    assert(!bambu_status_merge(&ord, "{\"print\":[1]}", 13));
    assert(!bambu_status_merge(&ord, "", 0));
    assert(ord.percent == 11);

    check_rx();
    check_memory("live-h2d-full.json");
    check_memory("ha-h2d-four-ams-two-ht-external-spool.json");

    puts("bambu all ok");
    return 0;
}
