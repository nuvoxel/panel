#pragma once
typedef int* SemaphoreHandle_t;
static int _s; static inline SemaphoreHandle_t xSemaphoreCreateMutex(void){return &_s;}
#define xSemaphoreTake(a,b) 1
#define xSemaphoreGive(a) 1
