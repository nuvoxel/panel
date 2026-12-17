// NuVoxel Panel — restart reason and core dump summary. See crash.h.
#include "crash.h"
#include <stdio.h>
#include <string.h>
#include "esp_system.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_core_dump.h"
#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_private/panic_internal.h"
#if CONFIG_IDF_TARGET_ARCH_RISCV
#include "riscv/rvruntime-frames.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// The panel has no coredump partition (its partition table predates it), so a
// panic would leave only "panic". The panic handler is wrapped (main/CMakeLists.txt,
// --wrap=esp_panic_handler) to keep the faulting pc, ra, sp, the task and the first
// words of its stack in memory a software restart does not clear; the next boot
// logs them (resolve with riscv32-esp-elf-addr2line -e build/<app>.elf).
#define PANIC_MAGIC 0x50414e43u
#define PANIC_WORDS 32
typedef struct {
    uint32_t magic, pc, ra, sp, mcause, mtval;
    uint32_t stack[PANIC_WORDS];
    char     reason[48], task[16];
} panic_rec_t;
static __NOINIT_ATTR panic_rec_t s_rec;
static panic_rec_t s_last;
static bool s_have_last;

#if CONFIG_IDF_TARGET_ARCH_RISCV          // the S3 (cyd/) has a coredump partition instead
void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info)
{
    const RvExcFrame *f = info ? (const RvExcFrame *)info->frame : NULL;
    s_rec.pc = f ? f->mepc : (uint32_t)(info ? info->addr : 0);
    s_rec.ra = f ? f->ra : 0;
    s_rec.sp = f ? f->sp : 0;
    s_rec.mcause = f ? f->mcause : 0;
    s_rec.mtval = f ? f->mtval : 0;
    const char *r = info && info->reason ? info->reason : "";
    size_t i = 0;
    for (; r[i] && i < sizeof(s_rec.reason) - 1; i++) s_rec.reason[i] = r[i];
    s_rec.reason[i] = 0;
    const char *t = pcTaskGetName(NULL);
    for (i = 0; t && t[i] && i < sizeof(s_rec.task) - 1; i++) s_rec.task[i] = t[i];
    s_rec.task[i] = 0;
    uint32_t sp = s_rec.sp;
    bool ram = (sp >= 0x4FF00000u && sp < 0x4FFC0000u) || (sp >= 0x48000000u && sp < 0x4C000000u);
    for (int k = 0; k < PANIC_WORDS; k++) s_rec.stack[k] = ram && !(sp & 3) ? ((const uint32_t *)sp)[k] : 0;
    s_rec.magic = PANIC_MAGIC;
    __real_esp_panic_handler(info);
}
#endif

static const char *TAG = "crash";
static crash_info_t s;

static const char *reset_word(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power_on";
    case ESP_RST_EXT:       return "external";
    case ESP_RST_SW:        return "software";
    case ESP_RST_PANIC:     return "panic";
    case ESP_RST_INT_WDT:   return "interrupt_wdt";
    case ESP_RST_TASK_WDT:  return "task_wdt";
    case ESP_RST_WDT:       return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT:  return "brownout";
    case ESP_RST_SDIO:      return "sdio";
    case ESP_RST_USB:       return "usb";
    case ESP_RST_JTAG:      return "jtag";
    case ESP_RST_EFUSE:     return "efuse";
    case ESP_RST_PWR_GLITCH:return "power_glitch";
    case ESP_RST_CPU_LOCKUP:return "cpu_lockup";
    default:                return "unknown";
    }
}

static void read_dump(void)
{
    s.dump_supported = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL) != NULL;
    s.have_dump = false;
    if (!s.dump_supported) return;
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_check() != ESP_OK || esp_core_dump_image_get(&addr, &size) != ESP_OK) return;
    s.have_dump = true;
    s.dump_size = size;
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
    static EXT_RAM_BSS_ATTR esp_core_dump_summary_t sum;   // large: keep it off the stack
    if (esp_core_dump_get_summary(&sum) == ESP_OK) {
        strlcpy(s.task, sum.exc_task, sizeof(s.task));
        s.pc = sum.exc_pc;
#if CONFIG_IDF_TARGET_ARCH_RISCV
        s.ra = sum.ex_info.ra;
        s.mcause = sum.ex_info.mcause;
        s.mtval = sum.ex_info.mtval;
#endif
        for (int i = 0; i < 8; i++) snprintf(s.elf_sha + 2 * i, 3, "%02x", sum.app_elf_sha256[i]);
    }
    if (esp_core_dump_get_panic_reason(s.reason, sizeof(s.reason)) != ESP_OK) s.reason[0] = 0;
#endif
}

void crash_init(void)
{
    s.reset = reset_word(esp_reset_reason());
    if (s_rec.magic == PANIC_MAGIC) {
        s_last = s_rec;
        s_have_last = true;
        s_rec.magic = 0;
        ESP_LOGW(TAG, "panic in task \"%s\": %s; pc 0x%08lx ra 0x%08lx sp 0x%08lx mcause 0x%lx mtval 0x%08lx",
                 s_last.task, s_last.reason, (unsigned long)s_last.pc, (unsigned long)s_last.ra,
                 (unsigned long)s_last.sp, (unsigned long)s_last.mcause, (unsigned long)s_last.mtval);
        char line[PANIC_WORDS * 11 + 1];
        size_t n = 0;
        for (int k = 0; k < PANIC_WORDS; k++)   // code addresses among the stack words
            if (s_last.stack[k] >= 0x40000000u && s_last.stack[k] < 0x48000000u)
                n += snprintf(line + n, sizeof(line) - n, " 0x%08lx", (unsigned long)s_last.stack[k]);
        ESP_LOGW(TAG, "panic stack code words:%s", n ? line : " none");
    }
    read_dump();
    if (s.have_dump)
        ESP_LOGW(TAG, "last restart: %s; stored crash in task \"%s\" at pc 0x%08lx ra 0x%08lx (%s), app %s",
                 s.reset, s.task, (unsigned long)s.pc, (unsigned long)s.ra, s.reason[0] ? s.reason : "no reason", s.elf_sha);
    else
        ESP_LOGI(TAG, "last restart: %s; no stored crash%s", s.reset, s.dump_supported ? "" : " (no coredump partition)");
}

void crash_info(crash_info_t *out) { *out = s; }

cJSON *crash_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "reason", s.reset);
    cJSON_AddBoolToObject(o, "crashDumpSupported", s.dump_supported);
    if (s_have_last) {
        cJSON *pn = cJSON_AddObjectToObject(o, "panic");
        char h[12];
        cJSON_AddStringToObject(pn, "task", s_last.task);
        cJSON_AddStringToObject(pn, "reason", s_last.reason);
        snprintf(h, sizeof(h), "0x%08lx", (unsigned long)s_last.pc); cJSON_AddStringToObject(pn, "pc", h);
        snprintf(h, sizeof(h), "0x%08lx", (unsigned long)s_last.ra); cJSON_AddStringToObject(pn, "ra", h);
        cJSON *st = cJSON_AddArrayToObject(pn, "stackCode");
        for (int k = 0; k < PANIC_WORDS; k++)
            if (s_last.stack[k] >= 0x40000000u && s_last.stack[k] < 0x48000000u) {
                snprintf(h, sizeof(h), "0x%08lx", (unsigned long)s_last.stack[k]);
                cJSON_AddItemToArray(st, cJSON_CreateString(h));
            }
    }
    if (!s.have_dump) { cJSON_AddNullToObject(o, "crash"); return o; }
    cJSON *c = cJSON_AddObjectToObject(o, "crash");
    char hex[12];
    cJSON_AddStringToObject(c, "task", s.task);
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s.pc);     cJSON_AddStringToObject(c, "pc", hex);
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s.ra);     cJSON_AddStringToObject(c, "ra", hex);
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s.mcause); cJSON_AddStringToObject(c, "mcause", hex);
    snprintf(hex, sizeof(hex), "0x%08lx", (unsigned long)s.mtval);  cJSON_AddStringToObject(c, "mtval", hex);
    if (s.reason[0]) cJSON_AddStringToObject(c, "panicReason", s.reason); else cJSON_AddNullToObject(c, "panicReason");
    cJSON_AddStringToObject(c, "appElfSha256", s.elf_sha);
    cJSON_AddNumberToObject(c, "size", (double)s.dump_size);
    return o;
}

bool crash_dump_location(size_t *addr, size_t *size)
{
    return s.have_dump && esp_core_dump_image_get(addr, size) == ESP_OK;
}

bool crash_clear(void)
{
    if (!s.dump_supported) return false;
    esp_err_t e = esp_core_dump_image_erase();
    if (e == ESP_OK) { s.have_dump = false; memset(s.task, 0, sizeof(s.task)); s.reason[0] = 0; }
    return e == ESP_OK;
}
