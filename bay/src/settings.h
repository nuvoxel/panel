// What this board keeps: the taught distances, in the last page of flash. Programming the
// board (swd.c) leaves that page alone.
#pragma once
#include "slot_sense.h"
struct Settings { uint32_t magic; ss_cal_t cal[2]; uint16_t crc, pad; };
extern Settings g_set;
void settings_load();
bool settings_save();
