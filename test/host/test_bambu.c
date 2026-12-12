// Host checks of bambu_status.c: a full report, a delta, and the H2D's packed temps.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "bambu_status.h"

int main(void)
{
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
    puts("bambu all ok");
    return 0;
}
