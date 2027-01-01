// The tags in the loop's field: which are there, and what is on them.
#pragma once
#include <stdint.h>
void tags_begin();
bool tags_ok();
int  tags_count();
void tags_poll();                          // one round; blocks for a fraction of a second, longer while reading
void tags_rescan();
void tags_signal();                        // SP_CMD_SIGNAL, in the next round
void tags_tune(const uint8_t *t);          // SP_CMD_TUNE
void tags_resend(const uint8_t *id7);      // tell of the tags held, and read them again. id7: only that one                        // forget them all and read them again
void tags_keys(const uint8_t *msg);        // SP_MSG_KEYS
void tags_write(const uint8_t *msg, uint16_t n);   // SP_MSG_WRITE
void tags_no_keys(const uint8_t uid[4]);
