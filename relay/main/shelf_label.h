// The shelf label on a board with an e-ink screen: what is in the shelf chosen for it on
// nuvoxel.com (Devices), drawn there by the same renderer as a printed label. This end
// only fetches the picture and shows it when it has changed.
#pragma once
#include "cJSON.h"

void shelf_label_start(void);
void shelf_label_refresh(void);          // something may have changed: look again now
void shelf_label_caps(cJSON *caps);      // add the screen to what the device reports
