// FillaPanel — task stacks in PSRAM, to keep internal RAM for what needs it.
//
// Internal RAM is the panel's binding limit (DMA descriptors, TCBs, queues, the
// Ethernet DMA ring and ISR state must live there), and a task stack is the
// biggest single thing most tasks own. A stack in PSRAM is safe on this build
// because code and rodata run from PSRAM (CONFIG_SPIRAM_XIP_FROM_PSRAM) and flash
// writes leave the cache on (SPI_FLASH_CACHE_NO_DISABLE). The one exception:
// mapping flash (esp_ota_begin/end/set_boot_partition, esp_partition_mmap) turns
// the cache off on the P4, and asserts the calling stack is internal. So the HTTP
// server (it receives OTA uploads), the update installer (update.c), nv_update's
// restart and health tasks, esp_timer, the timer service, IPC and idle keep
// internal stacks; everything else is here.
//
// Tasks this firmware creates use psram_task_create(). Tasks created inside
// ESP-IDF components (MQTT, NimBLE, lwIP, the Ethernet RX task, esp_hosted's SDIO
// and RPC tasks, the default event loop, the serial console) are moved by name:
// xTaskCreatePinnedToCore is wrapped at link time (see main/CMakeLists.txt). A task
// placed in PSRAM that deletes itself, or is deleted, through vTaskDelete() has its
// stack and TCB freed properly (vTaskDelete is wrapped too).
#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// xTaskCreatePinnedToCore() with the stack in PSRAM (internal if PSRAM is short).
// `stack` in bytes; core tskNO_AFFINITY for either core.
BaseType_t psram_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                             UBaseType_t prio, TaskHandle_t *out, BaseType_t core);

// Same, unpinned: the drop-in for xTaskCreate().
static inline BaseType_t psram_task(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                    UBaseType_t prio, TaskHandle_t *out)
{
    return psram_task_create(fn, name, stack, arg, prio, out, tskNO_AFFINITY);
}
