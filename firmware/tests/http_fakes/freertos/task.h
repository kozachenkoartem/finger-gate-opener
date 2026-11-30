#pragma once
#include "FreeRTOS.h"
using TaskHandle_t = void*;
enum eNotifyAction { eSetValueWithOverwrite };
int xTaskCreate(void (*)(void*), const char*, unsigned, void*, UBaseType_t, TaskHandle_t*);
void vTaskDelete(TaskHandle_t);
void vTaskDelay(TickType_t);
TaskHandle_t xTaskGetCurrentTaskHandle();
int xTaskNotify(TaskHandle_t, uint32_t, eNotifyAction);
void xTaskNotifyGive(TaskHandle_t);
uint32_t ulTaskNotifyTake(int, TickType_t);
int xTaskNotifyWait(uint32_t, uint32_t, uint32_t*, TickType_t);
