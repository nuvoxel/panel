// Host checks of machine_view.c: what a small screen shows of each kind of machine's report.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "machine_view.h"

int main(void)
{
    mv_status_t s;

    assert(mv_parse("bambu", "{\"gcodeState\":\"RUNNING\",\"printPercent\":42,\"remainingTime\":95,\"currentLayer\":10,"
                    "\"totalLayers\":37,\"subtaskName\":\"lid\",\"nozzleTemp\":219.6,\"nozzleTarget\":220,\"bedTemp\":55,\"bedTarget\":55}", &s));
    assert(s.state == MV_RUNNING && s.percent == 42 && s.left_min == 95 && s.layer == 10 && s.layers == 37);
    assert(!strcmp(s.job, "lid") && s.nozzle > 219 && s.bed_target == 55);
    assert(mv_parse("bambu", "{\"gcodeState\":\"IDLE\",\"printPercent\":100,\"subtaskName\":\"old\",\"nozzleTemp\":27}", &s));
    assert(s.state == MV_IDLE && s.percent == -1 && !s.job[0] && s.nozzle == 27 && s.bed == MV_NO_TEMP);
    assert(mv_parse("bambu", "{\"gcodeState\":\"FINISH\",\"printPercent\":100,\"remainingTime\":0}", &s));
    assert(s.state == MV_DONE && s.percent == 100 && s.left_min == -1);
    assert(mv_parse("bambu", "{\"message\":\"The panel cannot reach the printer\"}", &s));
    assert(s.state == MV_OFFLINE && strstr(s.message, "cannot reach"));

    assert(mv_parse("prusalink", "{\"printer\":{\"state\":\"PRINTING\",\"temp_nozzle\":214.9,\"target_nozzle\":215,\"temp_bed\":60,"
                    "\"target_bed\":60},\"job\":{\"id\":2,\"progress\":91.0,\"time_remaining\":601,\"name\":\"benchy.bgcode\"}}", &s));
    assert(s.state == MV_RUNNING && s.percent == 91 && s.left_min == 11 && !strcmp(s.job, "benchy.bgcode"));
    assert(mv_parse("prusalink", "{\"printer\":{\"state\":\"ATTENTION\"}}", &s) && s.state == MV_ERROR);
    assert(mv_parse("prusalink", "{\"state\":\"offline\",\"message\":\"The printer refused the PrusaLink password\",\"http\":401}", &s));
    assert(s.state == MV_OFFLINE && s.message[0]);

    assert(mv_parse("ruida", "{\"state\":\"run\",\"message\":\"Running a job\",\"job\":{\"name\":\"NVTEST1\",\"progress\":33.4}}", &s));
    assert(s.state == MV_RUNNING && s.percent == 33 && !strcmp(s.job, "NVTEST1") && s.left_min == -1);
    assert(mv_parse("ruida", "{\"state\":\"idle\",\"message\":\"Idle\"}", &s) && s.state == MV_IDLE && s.percent == -1);

    assert(mv_parse("zebra", "{\"state\":\"error\",\"message\":\"Out of labels\"}", &s));
    assert(s.state == MV_ERROR && !strcmp(s.message, "Out of labels"));

    // A resin printer (milliseconds) and the Centauri Carbon (seconds, temperatures).
    assert(mv_parse("sdcp", "{\"sdcp\":{\"CurrentStatus\":[1],\"PrintInfo\":{\"Status\":3,\"CurrentLayer\":50,\"TotalLayer\":200,"
                    "\"CurrentTicks\":600000,\"TotalTicks\":2400000,\"Filename\":\"ring.goo\"}}}", &s));
    assert(s.state == MV_RUNNING && s.percent == 25 && s.left_min == 30 && !strcmp(s.job, "ring.goo") && s.nozzle == MV_NO_TEMP);
    assert(mv_parse("sdcp", "{\"sdcp\":{\"CurrentStatus\":[1],\"TempOfNozzle\":220,\"TempTargetNozzle\":220,\"TempOfHotbed\":60,"
                    "\"PrintInfo\":{\"Status\":10,\"Progress\":12,\"CurrentTicks\":600,\"TotalTicks\":6000}}}", &s));
    assert(s.state == MV_PAUSED && s.percent == 12 && s.left_min == 90 && s.nozzle == 220);
    assert(mv_parse("sdcp", "{\"sdcp\":{\"CurrentStatus\":[0],\"PrintInfo\":{\"Status\":9}}}", &s) && s.state == MV_DONE);
    assert(mv_parse("sdcp", "{\"state\":\"offline\",\"message\":\"No answer\"}", &s) && s.state == MV_OFFLINE);

    assert(!mv_parse("bambu", "nope", &s));
    // A long name is cut between characters, never inside one.
    char js[200] = "{\"state\":\"run\",\"job\":{\"name\":\"";
    for (int i = 0; i < 31; i++) strcat(js, "\xC3\xA9");
    strcat(js, "x\xC3\xA9zzz\"}}");
    assert(mv_parse("ruida", js, &s) && strlen(s.job) == 63);
    strcpy(js, "{\"state\":\"run\",\"job\":{\"name\":\"");
    for (int i = 0; i < 40; i++) strcat(js, "\xC3\xA9");
    strcat(js, "\"}}");
    assert(mv_parse("ruida", js, &s) && strlen(s.job) == 62);

    assert(!strcmp(mv_state_text("ruida", MV_RUNNING), "Running") && !strcmp(mv_state_text("bambu", MV_RUNNING), "Printing"));
    puts("machine view: all ok");
    return 0;
}
