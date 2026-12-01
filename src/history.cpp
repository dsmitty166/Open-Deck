// Finished / failed jobs. The network task queues events, the UI task stores them
// (it also owns the preview images) in the flash file system (FFat).
#include "model.h"

static QueueHandle_t q;

void history_init() { q = xQueueCreate(8, sizeof(HistoryEvent)); }

void history_queue(const HistoryEvent& e) {
  if (q) xQueueSend(q, &e, 0);
}

bool history_pop(HistoryEvent& e) { return q && xQueueReceive(q, &e, 0) == pdTRUE; }
