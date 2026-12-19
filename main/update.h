// NuVoxel Panel — pulling releases from GitHub.
//
// A background task reads the Panel's release manifest a couple of minutes after
// the network comes up, then every CONFIG_FILLA_PANEL_UPDATE_CHECK_H hours, and
// whenever update_check_now() asks. It never installs on its own unless
// CONFIG_FILLA_PANEL_AUTO_UPDATE is set, and then only official, newer releases,
// and only while the machine is idle. Installing is otherwise a request from the
// HTTP API, the serial console or the screen.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "nv_update.h"

typedef struct {
    bool         checked;     // a check has completed (ok or not)
    bool         ok;          // the last check found a build for this panel
    nv_release_t rel;         // valid when ok
    char         error[112];  // the last check's failure, when !ok
    char         error_code[32];
    int64_t      age_s;       // seconds since the last check, -1 if none
} update_info_t;

void update_start(void);
void update_check_now(void);
void update_info(update_info_t *out);
// Install the last checked release (checks first if there is none). Runs on the
// update task; returns false at once with *err set when it cannot start.
bool update_install(bool allow_unofficial, nv_update_err_t *err);

// nuvoxel.com asked for this release (fiq/s/<hw>/update/install, fiq_report.c).
// Reads that tag's manifest from GitHub and installs it only when it is signed
// with NuVoxel's key and, if sha256 is given, its build has that sha256. Never
// installs an unofficial release. Returns false at once with *err set when it
// cannot start; afterwards progress and failures go out on update/status.
bool update_install_remote(const char *tag, const char *sha256, nv_update_err_t *err);

// Settings > Firmware: the newest releases, and installing any one of them (an
// older one too: going back is allowed, and labelled like any other release).
typedef enum { UPDATE_JOB_IDLE = 0, UPDATE_JOB_BUSY, UPDATE_JOB_DONE, UPDATE_JOB_FAILED } update_job_t;
void         update_list_now(void);
update_job_t update_list(char tags[][40], int max, int *n, char *err, size_t errn);
void         update_pick(const char *tag);                 // read and verify that release
update_job_t update_picked(nv_release_t *out, char *err, size_t errn);
bool         update_install_picked(bool allow_unofficial, nv_update_err_t *err);

