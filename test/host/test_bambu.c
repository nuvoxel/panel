// Host checks of bambu_status.c: a full report, a delta, and the H2D's packed temps.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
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
    cJSON_free(js);
    puts("bambu all ok");
    return 0;
}
