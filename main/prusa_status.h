// NuVoxel Panel — a Prusa printer's PrusaLink answers, turned into what the gateway
// relays (gateway.c). Pure: test/host checks it.
//
// PrusaLink is the local HTTP API of a Prusa with a 32-bit board (MK4, MK3.9, MK3.5,
// MINI, XL, CORE One), and of a Raspberry Pi running PrusaLink on an MK3/MK2.5
// (github.com/prusa3d/Prusa-Link-Web, spec/openapi.yaml). The panel reads three
// things and sends nothing else:
//   GET /api/v1/status   {"printer":{"state":"PRINTING","temp_nozzle":..},"job":{"id":..,"progress":..}}
//   GET /api/v1/job      the running job's file, for its name (once a job)
//   GET /api/version     the printer's name and firmware (now and then)
//   GET /api/v1/info     its serial number (with that)
#pragma once
#include <stdbool.h>
#include <stddef.h>

// The job's id in a /api/v1/status body, or -1 when no job runs (or the body is not
// a status).
long prusa_job_id(const char *body, size_t len);
// A /api/v1/job body's file name as the owner sees it. False when it has none.
bool prusa_job_name(const char *body, size_t len, char *out, size_t cap);
// A /api/version body's hostname and firmware. Either is "" when not given.
void prusa_version(const char *body, size_t len, char *name, size_t ncap, char *fw, size_t fcap);
// A /api/v1/info body's serial number. False when it has none.
bool prusa_info_serial(const char *body, size_t len, char *out, size_t cap);
// The relay JSON from a /api/v1/status body: its printer and job objects as they
// came, the job with its name, and the printer's name and firmware when known:
//   {"printer":{...},"job":{...,"name":"benchy.bgcode"},"name":"mk4","firmware":"6.1.3","serial":".."}
// False when the body is not a status, or the result does not fit.
bool prusa_status_json(const char *body, size_t len, const char *job_name, const char *name,
                       const char *firmware, const char *serial, char *out, size_t cap);
