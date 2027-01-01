// Host checks of bambu_slot.c: nuvoxel.com's slot command to the printer's
// ams_filament_setting, and the printer's answers (taken, and refused for not being
// in LAN Only + Developer Mode).
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bambu_slot.h"

static char *req(const char *cmd_json, char *err, size_t n)
{
    cJSON *c = cJSON_Parse(cmd_json);
    assert(c);
    char *js = bambu_slot_request(c, "20001", err, n);
    cJSON_Delete(c);
    return js;
}

int main(void)
{
    char err[64];
    // SUNLU PA6-CF black in the H2D's second AMS HT.
    const char *ok = "{\"requestId\":\"r1\",\"command\":\"ams_filament_setting\",\"amsId\":129,\"slotId\":0,"
                     "\"trayInfoIdx\":\"GFN05\",\"settingId\":\"GFSN05_04\",\"trayColor\":\"000000ff\","
                     "\"trayType\":\"PA6-CF\",\"nozzleTempMin\":260,\"nozzleTempMax\":300}";
    char *js = req(ok, err, sizeof(err));
    assert(js);
    cJSON *o = cJSON_Parse(js), *p = cJSON_GetObjectItem(o, "print");
    assert(!strcmp(cJSON_GetObjectItem(p, "command")->valuestring, "ams_filament_setting"));
    assert(!strcmp(cJSON_GetObjectItem(p, "sequence_id")->valuestring, "20001"));
    assert(cJSON_GetObjectItem(p, "ams_id")->valueint == 129);
    assert(cJSON_GetObjectItem(p, "slot_id")->valueint == 0 && cJSON_GetObjectItem(p, "tray_id")->valueint == 0);
    assert(!strcmp(cJSON_GetObjectItem(p, "tray_info_idx")->valuestring, "GFN05"));
    assert(!strcmp(cJSON_GetObjectItem(p, "setting_id")->valuestring, "GFSN05_04"));
    assert(!strcmp(cJSON_GetObjectItem(p, "tray_color")->valuestring, "000000FF"));
    assert(!strcmp(cJSON_GetObjectItem(p, "tray_type")->valuestring, "PA6-CF"));
    assert(cJSON_GetObjectItem(p, "nozzle_temp_min")->valueint == 260 && cJSON_GetObjectItem(p, "nozzle_temp_max")->valueint == 300);
    cJSON_Delete(o);
    free(js);

    // Anything else is refused, never relayed.
    assert(!req("{\"command\":\"print\",\"amsId\":0,\"slotId\":0}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_filament_setting\",\"amsId\":254,\"slotId\":0,\"trayInfoIdx\":\"GFL99\",\"settingId\":\"\",\"trayColor\":\"FFFFFFFF\",\"trayType\":\"PLA\",\"nozzleTempMin\":190,\"nozzleTempMax\":230}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_filament_setting\",\"amsId\":0,\"slotId\":0,\"trayInfoIdx\":\"GFL99\\\"}\",\"settingId\":\"\",\"trayColor\":\"FFFFFFFF\",\"trayType\":\"PLA\",\"nozzleTempMin\":190,\"nozzleTempMax\":230}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_filament_setting\",\"amsId\":0,\"slotId\":4,\"trayInfoIdx\":\"GFL99\",\"settingId\":\"\",\"trayColor\":\"FFFFFFFF\",\"trayType\":\"PLA\",\"nozzleTempMin\":190,\"nozzleTempMax\":230}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_filament_setting\",\"amsId\":0,\"slotId\":0,\"trayInfoIdx\":\"GFL99\",\"settingId\":\"\",\"trayColor\":\"FFF\",\"trayType\":\"PLA\",\"nozzleTempMin\":190,\"nozzleTempMax\":230}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_filament_setting\",\"amsId\":0,\"slotId\":0,\"trayInfoIdx\":\"GFL99\",\"settingId\":\"\",\"trayColor\":\"FFFFFFFF\",\"trayType\":\"PLA\",\"nozzleTempMin\":250,\"nozzleTempMax\":230}", err, sizeof(err)));

    // Reading a slot's tag again: only the unit and the slot go to the printer.
    js = req("{\"requestId\":\"r2\",\"command\":\"ams_get_rfid\",\"amsId\":128,\"slotId\":0,\"mode\":1,\"x\":1}", err, sizeof(err));
    assert(js && !strcmp(js, "{\"print\":{\"sequence_id\":\"20001\",\"command\":\"ams_get_rfid\",\"ams_id\":128,\"slot_id\":0,\"mode\":0}}"));
    free(js);
    js = req("{\"command\":\"ams_get_rfid\",\"amsId\":16,\"slotId\":1}", err, sizeof(err));
    assert(js);
    free(js);
    assert(!req("{\"command\":\"ams_get_rfid\",\"amsId\":254,\"slotId\":0}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_get_rfid\",\"amsId\":4,\"slotId\":0}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_get_rfid\",\"amsId\":0,\"slotId\":4}", err, sizeof(err)));
    assert(!req("{\"command\":\"ams_get_rfid\"}", err, sizeof(err)));
    cJSON *rr = cJSON_Parse("{\"command\":\"ams_get_rfid\",\"amsId\":1,\"slotId\":2}"), *set = cJSON_Parse(ok);
    int unit = 0, tray = 0;
    assert(bambu_slot_is_reread(rr, &unit, &tray) && unit == 1 && tray == 2 && !bambu_slot_is_reread(set, &unit, &tray));
    cJSON_Delete(rr);
    cJSON_Delete(set);

    // The printer's answers.
    char why[96];
    long code = -1;
    const char *status = "{\"print\":{\"command\":\"push_status\",\"sequence_id\":\"20001\"}}";
    assert(bambu_slot_reply(status, strlen(status), "20001", why, sizeof(why), &code) == 0);
    const char *refused = "{\"print\":{\"command\":\"ams_filament_setting\",\"sequence_id\":\"20001\",\"result\":\"failed\","
                          "\"reason\":\"mqtt message verify failed\",\"err_code\":84033543}}";
    assert(bambu_slot_reply(refused, strlen(refused), "20001", why, sizeof(why), &code) == -1);
    assert(!strcmp(why, "mqtt message verify failed") && code == BAMBU_SLOT_VERIFY_FAILED);
    assert(bambu_slot_reply(refused, strlen(refused), "20002", why, sizeof(why), &code) == 0);   // someone else's
    const char *taken = "{\"print\":{\"command\":\"ams_filament_setting\",\"sequence_id\":\"20001\",\"result\":\"success\",\"ams_id\":129}}";
    assert(bambu_slot_reply(taken, strlen(taken), "20001", why, sizeof(why), &code) == 1);
    const char *echo = "{\"print\":{\"command\":\"ams_filament_setting\",\"sequence_id\":20001,\"ams_id\":129,\"tray_info_idx\":\"GFN05\"}}";
    assert(bambu_slot_reply(echo, strlen(echo), "20001", why, sizeof(why), &code) == 1);

    const char *read_ok = "{\"print\":{\"command\":\"ams_get_rfid\",\"sequence_id\":\"20001\",\"result\":\"success\",\"ams_id\":0,\"slot_id\":1}}";
    assert(bambu_slot_reply(read_ok, strlen(read_ok), "20001", why, sizeof(why), &code) == 1);
    const char *read_no = "{\"print\":{\"command\":\"ams_get_rfid\",\"sequence_id\":\"20001\",\"result\":\"failed\","
                          "\"reason\":\"mqtt message verify failed\",\"err_code\":84033543}}";
    assert(bambu_slot_reply(read_no, strlen(read_no), "20001", why, sizeof(why), &code) == -1 && code == BAMBU_SLOT_VERIFY_FAILED);

    char *r = bambu_slot_result("r1", "refused", "mqtt message verify failed", BAMBU_SLOT_VERIFY_FAILED);
    assert(r && strstr(r, "\"requestId\":\"r1\"") && strstr(r, "\"status\":\"refused\"") && strstr(r, "\"errCode\":84033543"));
    free(r);
    printf("bambu_slot: ok\n");
    return 0;
}
