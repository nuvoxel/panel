// The screen of a board with an e-ink screen (the CrowPanel 2.13): the shelf label, what
// is in the shelf chosen for it on nuvoxel.com (Devices), drawn there by the same
// renderer as a printed label; the setup and pairing steps until then; and pages turned
// with the board's dial and buttons (eink_ui.h), to see a spool and move it to another
// position in the shelf. This end feeds those pages and decides when to redraw.
#pragma once
#include "cJSON.h"

void shelf_label_start(void);
void shelf_label_refresh(void);          // something may have changed: look again now
void shelf_label_caps(cJSON *caps);      // add the screen to what the device reports
