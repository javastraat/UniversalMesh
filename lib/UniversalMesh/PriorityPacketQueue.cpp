#include "PriorityPacketQueue.h"
#include <string.h>

PriorityPacketQueue::PriorityPacketQueue() : _count(0) {
  clear();
}

void PriorityPacketQueue::clear() {
  memset(_items, 0, sizeof(_items));
  _count = 0;
}

int PriorityPacketQueue::findOldestNormalIndex() const {
  for (size_t i = 0; i < _count; i++) {
    if (!umHasFlag(&_items[i].packet, UM_FLAG_PRIORITY_EMERGENCY)) {
      return (int)i;
    }
  }
  return -1;
}

int PriorityPacketQueue::findNextPopIndex() const {
  if (_count == 0) return -1;
  // Emergency packets preempt normal traffic, maintaining FIFO order among emergencies.
  for (size_t i = 0; i < _count; i++) {
    if (umHasFlag(&_items[i].packet, UM_FLAG_PRIORITY_EMERGENCY)) {
      return (int)i;
    }
  }
  return 0;
}

bool PriorityPacketQueue::hasEmergency() const {
  for (size_t i = 0; i < _count; i++) {
    if (umHasFlag(&_items[i].packet, UM_FLAG_PRIORITY_EMERGENCY)) {
      return true;
    }
  }
  return false;
}

size_t PriorityPacketQueue::emergencyCount() const {
  size_t c = 0;
  for (size_t i = 0; i < _count; i++) {
    if (umHasFlag(&_items[i].packet, UM_FLAG_PRIORITY_EMERGENCY)) {
      c++;
    }
  }
  return c;
}

bool PriorityPacketQueue::push(const MeshPacketV2& pkt, uint32_t nowMs, bool fromLoRa, bool isHam) {
  bool isEmergency = umHasFlag(&pkt, UM_FLAG_PRIORITY_EMERGENCY);

  if (_count >= DEFAULT_CAPACITY) {
    if (!isEmergency) {
      return false;
    }
    int victim = findOldestNormalIndex();
    if (victim < 0) {
      return false; // Entire queue is already filled with emergency packets
    }
    for (size_t i = (size_t)victim; i + 1 < _count; i++) {
      _items[i] = _items[i + 1];
    }
    _count--;
  }

  _items[_count].packet           = pkt;
  _items[_count].enqueuedMs       = nowMs;
  _items[_count].fromLoRa         = fromLoRa;
  _items[_count].isHamUnencrypted = isHam;
  _count++;
  return true;
}

bool PriorityPacketQueue::peek(Item* outItem) const {
  if (!outItem || _count == 0) return false;
  int idx = findNextPopIndex();
  if (idx < 0) return false;
  *outItem = _items[idx];
  return true;
}

bool PriorityPacketQueue::pop(Item* outItem) {
  if (!outItem || _count == 0) return false;
  int idx = findNextPopIndex();
  if (idx < 0) return false;
  *outItem = _items[idx];
  for (size_t i = (size_t)idx; i + 1 < _count; i++) {
    _items[i] = _items[i + 1];
  }
  _count--;
  return true;
}
