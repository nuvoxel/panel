// See settings.h.
#include "settings.h"
#include "bay.h"
#include "shelf_proto.h"
#include "swd.h"
#define AT    (SWD_FLASH_BASE + SWD_APP_MAX)
#define MAGIC 0x4E565342u
Settings g_set;

static uint16_t crc_of(const Settings &s) { return sp_crc16((const uint8_t *)&s, offsetof(Settings, crc)); }

void settings_load()
{
    memcpy(&g_set, (const void *)AT, sizeof(g_set));
    if (g_set.magic != MAGIC || g_set.crc != crc_of(g_set)) { memset(&g_set, 0, sizeof(g_set)); g_set.magic = MAGIC; }
}

bool settings_save()
{
    g_set.crc = crc_of(g_set);
    HAL_FLASH_Unlock();
    FLASH_EraseInitTypeDef e = {};
    e.TypeErase = FLASH_TYPEERASE_PAGES; e.PageAddress = AT; e.NbPages = 1;
    uint32_t bad;
    bool ok = HAL_FLASHEx_Erase(&e, &bad) == HAL_OK;
    const uint16_t *p = (const uint16_t *)&g_set;
    for (size_t i = 0; ok && i < sizeof(g_set) / 2; i++) ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, AT + i * 2, p[i]) == HAL_OK;
    HAL_FLASH_Lock();
    return ok && !memcmp((const void *)AT, &g_set, sizeof(g_set));
}
