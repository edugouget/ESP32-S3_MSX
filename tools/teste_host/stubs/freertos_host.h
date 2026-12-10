#pragma once
// FreeRTOS mínimo para compilar o Display.cpp no PC
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) (void)(x)
#define portEXIT_CRITICAL(x) (void)(x)
typedef void* TaskHandle_t;
#define pdPASS 1
#define pdTRUE 1
#define portMAX_DELAY 0xFFFFFFFF
inline int xTaskCreatePinnedToCore(void (*)(void*), const char*, int, void*, int, TaskHandle_t*, int) { return 1; }
inline unsigned ulTaskNotifyTake(int, unsigned) { return 0; }
inline void xTaskNotifyGive(TaskHandle_t) {}
inline void delay(unsigned) {}
