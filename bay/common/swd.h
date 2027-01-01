// Programs an STM32F103 over two wires (SWDIO, SWCLK), as a debug probe does. The bay
// cable carries both, so the controller programs the first bay board and each board
// programs the next: a blank board needs no other tool. Plain C over four pin functions.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*dio_drive)(bool drive);     // drive SWDIO, or let go of it
    void (*dio)(bool level);
    bool (*dio_read)(void);
    void (*clk)(bool level);
    void (*delay_us)(uint32_t us);
    void (*idle)(void);                // called now and then in long jobs (feed a watchdog); may be NULL
} swd_pins_t;

typedef enum {
    SWD_OK = 0,
    SWD_NO_ANSWER,     // nothing on the wires, or no power
    SWD_WRONG_CHIP,    // answers, but is not an STM32F103 (or a copy of one)
    SWD_FAULT,         // stopped answering part way
    SWD_LOCKED,        // flash is read protected
    SWD_ERASE,
    SWD_WRITE,
    SWD_VERIFY,        // what was read back differs
    SWD_TOO_BIG,
} swd_err_t;

#define SWD_FLASH_BASE   0x08000000u
#define SWD_PAGE         1024u
#define SWD_APP_MAX      (63u * 1024u)   // the last page holds the board's own settings: never touched

// Connect and stop the chip. blank: its flash starts empty.
swd_err_t swd_connect(const swd_pins_t *p, bool *blank);
// After swd_connect: erase the pages the image needs, write, read back, start it.
swd_err_t swd_program(const swd_pins_t *p, const uint8_t *image, uint32_t len);
// Start it again without programming, and let go of the wires.
void swd_release(const swd_pins_t *p);
// All of it: connect, write it if it is blank (or force), start it. Tries again, slower, when the
// wires fail part way. blank: it was, before. Not blank and no force: only started again.
swd_err_t swd_job(const swd_pins_t *p, const uint8_t *image, uint32_t len, bool force, bool *blank);
const char *swd_err_text(swd_err_t e);

#ifdef __cplusplus
}
#endif
