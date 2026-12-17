// Host checks of prusa_status.c with PrusaLink answers shaped as the printers'
// firmware (Prusa-Firmware-Buddy) and Prusa-Link-Web's spec/openapi.yaml give them.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "prusa_status.h"

int main(void)
{
    char out[1024], name[64], fw[24];

    // Printing: the status has a job; its name comes from /api/v1/job.
    const char *printing =
        "{\"job\":{\"id\":297,\"progress\":91.00,\"time_remaining\":600,\"time_printing\":6000},"
        "\"storage\":{\"path\":\"/usb/\",\"name\":\"usb\",\"read_only\":false},"
        "\"printer\":{\"state\":\"PRINTING\",\"temp_bed\":60.0,\"target_bed\":60.0,\"temp_nozzle\":214.9,"
        "\"target_nozzle\":215.0,\"axis_z\":12.4,\"flow\":100,\"speed\":100,\"fan_hotend\":3099,\"fan_print\":5964}}";
    assert(prusa_job_id(printing, strlen(printing)) == 297);
    assert(prusa_status_json(printing, strlen(printing), "benchy \"fast\".bgcode", "mk35", "6.1.3", "CZPX4720X004XC34242", out, sizeof out));
    assert(strstr(out, "\"state\":\"PRINTING\"") && strstr(out, "\"progress\":91") && strstr(out, "\"time_remaining\":600"));
    assert(strstr(out, "\"name\":\"benchy \\\"fast\\\".bgcode\""));          // escaped, inside the job
    assert(strstr(out, "\"name\":\"mk35\"") && strstr(out, "\"firmware\":\"6.1.3\""));
    assert(strstr(out, "\"serial\":\"CZPX4720X004XC34242\""));
    assert(!strstr(out, "storage"));                                        // only the printer and the job go up

    // Idle: no job, no name, nothing known about the printer yet.
    const char *idle = "{\"printer\":{\"state\":\"IDLE\",\"temp_bed\":24.1,\"target_bed\":0.0,\"temp_nozzle\":25.0,"
                       "\"target_nozzle\":0.0,\"axis_z\":0.0,\"axis_x\":0.0,\"axis_y\":0.0,\"flow\":100,\"speed\":100}}";
    assert(prusa_job_id(idle, strlen(idle)) == -1);
    assert(prusa_status_json(idle, strlen(idle), "", "", "", "", out, sizeof out));
    assert(strstr(out, "\"state\":\"IDLE\"") && !strstr(out, "\"job\"") && !strstr(out, "firmware"));

    // Not a status: an error page, a cut-off answer, a printer object with no state.
    assert(!prusa_status_json("<html>401</html>", 16, "", "", "", "", out, sizeof out));
    assert(!prusa_status_json(printing, strlen(printing) - 5, "", "", "", "", out, sizeof out));
    assert(!prusa_status_json("{\"printer\":{}}", 14, "", "", "", "", out, sizeof out));
    assert(prusa_job_id("", 0) == -1);
    // Too long for where it goes.
    assert(!prusa_status_json(printing, strlen(printing), "", "", "", "", out, 64));

    // /api/v1/job: the name the owner sees, else the short one.
    const char *job = "{\"id\":297,\"state\":\"PRINTING\",\"progress\":91.0,\"file\":{\"name\":\"BENCHY~1.BGC\","
                      "\"display_name\":\"benchy.bgcode\",\"path\":\"/usb\",\"size\":1048576}}";
    assert(prusa_job_name(job, strlen(job), name, sizeof name) && !strcmp(name, "benchy.bgcode"));
    const char *job83 = "{\"id\":1,\"file\":{\"name\":\"BENCHY~1.BGC\"}}";
    assert(prusa_job_name(job83, strlen(job83), name, sizeof name) && !strcmp(name, "BENCHY~1.BGC"));
    assert(!prusa_job_name("{\"id\":1}", 8, name, sizeof name) && !name[0]);
    char small[8];
    assert(prusa_job_name(job, strlen(job), small, sizeof small) && !strcmp(small, "benchy."));   // cut, not overrun

    // /api/version.
    const char *ver = "{\"api\":\"2.0.0\",\"server\":\"2.1.2\",\"nozzle_diameter\":0.40,\"text\":\"PrusaLink\","
                      "\"hostname\":\"prusa-mk35\",\"firmware\":\"6.1.3+7898\",\"capabilities\":{\"upload-by-put\":true}}";
    prusa_version(ver, strlen(ver), name, sizeof name, fw, sizeof fw);
    assert(!strcmp(name, "prusa-mk35") && !strcmp(fw, "6.1.3+7898"));
    prusa_version("{\"api\":\"2.0.0\"}", 15, name, sizeof name, fw, sizeof fw);
    assert(!name[0] && !fw[0]);
    // /api/v1/info: the serial number.
    const char *infob = "{\"mmu\":false,\"name\":\"MuadDib\",\"nozzle_diameter\":0.4,\"serial\":\"CZPX4720X004XC34242\",\"hostname\":\"prusa-mk3.lan\"}";
    assert(prusa_info_serial(infob, strlen(infob), name, sizeof name) && !strcmp(name, "CZPX4720X004XC34242"));
    assert(!prusa_info_serial("{\"mmu\":false}", 14, name, sizeof name) && !name[0]);
    assert(!prusa_info_serial("<html>", 6, name, sizeof name));
    puts("prusa all ok");
    return 0;
}
