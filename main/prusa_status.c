// NuVoxel Panel — PrusaLink answers (see prusa_status.h).
#include "prusa_status.h"
#include <stdio.h>
#include <string.h>
#include "cJSON.h"

static void copy(char *out, size_t cap, const cJSON *v)
{
    if (!cap) return;
    out[0] = 0;
    if (cJSON_IsString(v) && v->valuestring) snprintf(out, cap, "%s", v->valuestring);
}

long prusa_job_id(const char *body, size_t len)
{
    cJSON *o = cJSON_ParseWithLength(body, len);
    const cJSON *id = cJSON_GetObjectItem(cJSON_GetObjectItem(o, "job"), "id");
    long r = cJSON_IsNumber(id) && id->valuedouble >= 0 ? (long)id->valuedouble : -1;
    cJSON_Delete(o);
    return r;
}

bool prusa_job_name(const char *body, size_t len, char *out, size_t cap)
{
    cJSON *o = cJSON_ParseWithLength(body, len);
    const cJSON *file = cJSON_GetObjectItem(o, "file");
    const cJSON *name = cJSON_GetObjectItem(file, "display_name");
    if (!cJSON_IsString(name) || !name->valuestring[0]) name = cJSON_GetObjectItem(file, "name");
    copy(out, cap, name);
    cJSON_Delete(o);
    return cap && out[0];
}

void prusa_version(const char *body, size_t len, char *name, size_t ncap, char *fw, size_t fcap)
{
    cJSON *o = cJSON_ParseWithLength(body, len);
    copy(name, ncap, cJSON_GetObjectItem(o, "hostname"));
    copy(fw, fcap, cJSON_GetObjectItem(o, "firmware"));
    cJSON_Delete(o);
}

bool prusa_info_serial(const char *body, size_t len, char *out, size_t cap)
{
    cJSON *o = cJSON_ParseWithLength(body, len);
    copy(out, cap, cJSON_GetObjectItem(o, "serial"));
    cJSON_Delete(o);
    return cap && out[0];
}

bool prusa_status_json(const char *body, size_t len, const char *job_name, const char *name,
                       const char *firmware, const char *serial, char *out, size_t cap)
{
    cJSON *o = cJSON_ParseWithLength(body, len);
    const cJSON *printer = cJSON_GetObjectItem(o, "printer");
    if (!cJSON_IsObject(printer) || !cJSON_IsString(cJSON_GetObjectItem(printer, "state"))) {
        cJSON_Delete(o);
        return false;
    }
    cJSON *r = cJSON_CreateObject();
    cJSON_AddItemToObject(r, "printer", cJSON_Duplicate(printer, true));
    const cJSON *job = cJSON_GetObjectItem(o, "job");
    if (cJSON_IsObject(job)) {
        cJSON *j = cJSON_Duplicate(job, true);
        if (j && job_name && job_name[0]) cJSON_AddStringToObject(j, "name", job_name);
        cJSON_AddItemToObject(r, "job", j);
    }
    if (name && name[0]) cJSON_AddStringToObject(r, "name", name);
    if (firmware && firmware[0]) cJSON_AddStringToObject(r, "firmware", firmware);
    if (serial && serial[0]) cJSON_AddStringToObject(r, "serial", serial);
    bool ok = cap <= 0x7fffffff && cJSON_PrintPreallocated(r, out, (int)cap, false);
    cJSON_Delete(r);
    cJSON_Delete(o);
    return ok;
}
