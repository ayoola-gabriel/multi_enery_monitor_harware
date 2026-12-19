#include "memory_debug.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace MemoryDebug {
namespace {
volatile bool allocationFailurePending = false;
volatile size_t failedAllocationSize = 0;
volatile uint32_t failedAllocationCaps = 0;
char failedAllocationFunction[40] = {};
char failedAllocationTask[20] = {};
bool hookRegistered = false;

void captureAllocationFailure(size_t size, uint32_t caps,
                              const char *functionName) {
  failedAllocationSize = size;
  failedAllocationCaps = caps;
  TaskHandle_t currentTask = xTaskGetCurrentTaskHandle();
  const char *taskName = currentTask == nullptr ? "unknown" : pcTaskGetName(currentTask);
  snprintf(failedAllocationTask, sizeof(failedAllocationTask), "%s", taskName);
  snprintf(failedAllocationFunction, sizeof(failedAllocationFunction), "%s",
           functionName == nullptr ? "unknown" : functionName);
  allocationFailurePending = true;
}
}  // namespace

void report() {
  if (!hookRegistered) {
    hookRegistered = heap_caps_register_failed_alloc_callback(
                         captureAllocationFailure) == ESP_OK;
    Serial.printf("[MEM] Allocation failure hook %s.\n",
                  hookRegistered ? "enabled" : "unavailable");
  }
  multi_heap_info_t internal{};
  heap_caps_get_info(&internal, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Serial.printf("[MEM] internal free=%u min_free=%u largest=%u alloc_blocks=%u free_blocks=%u tasks=%u\n",
                static_cast<unsigned>(internal.total_free_bytes),
                static_cast<unsigned>(internal.minimum_free_bytes),
                static_cast<unsigned>(internal.largest_free_block),
                static_cast<unsigned>(internal.allocated_blocks),
                static_cast<unsigned>(internal.free_blocks),
                static_cast<unsigned>(uxTaskGetNumberOfTasks()));
  if (allocationFailurePending) {
    allocationFailurePending = false;
    Serial.printf("[MEM][ALLOC_FAIL] size=%u caps=0x%08lx function=%s task=%s\n",
                  static_cast<unsigned>(failedAllocationSize),
                  static_cast<unsigned long>(failedAllocationCaps),
                  failedAllocationFunction, failedAllocationTask);
  }

#if (configUSE_TRACE_FACILITY == 1)
  constexpr UBaseType_t MAX_TASKS_TO_REPORT = 24;
  static TaskStatus_t tasks[MAX_TASKS_TO_REPORT];
  const UBaseType_t reported = uxTaskGetSystemState(
      tasks, MAX_TASKS_TO_REPORT, nullptr);
  for (UBaseType_t i = 0; i < reported; ++i) {
    Serial.printf("[MEM][TASK] %-16s stack_low_water=%u bytes state=%u\n",
                  tasks[i].pcTaskName,
                  static_cast<unsigned>(tasks[i].usStackHighWaterMark),
                  static_cast<unsigned>(tasks[i].eCurrentState));
  }
  if (reported == MAX_TASKS_TO_REPORT) {
    Serial.println(F("[MEM] Task list capped at 24 entries."));
  }
#else
  TaskHandle_t task = xTaskGetHandle("loopTask");
  if (task != nullptr) {
    Serial.printf("[MEM][TASK] %-16s stack_low_water=%u bytes\n", "loopTask",
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(task)));
  }
  task = xTaskGetHandle("supabase_upload");
  if (task != nullptr) {
    Serial.printf("[MEM][TASK] %-16s stack_low_water=%u bytes\n", "supabase_upload",
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(task)));
  }
  task = xTaskGetHandle("internet_check");
  if (task != nullptr) {
    Serial.printf("[MEM][TASK] %-16s stack_low_water=%u bytes\n", "internet_check",
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(task)));
  }
#endif
}
}  // namespace MemoryDebug
