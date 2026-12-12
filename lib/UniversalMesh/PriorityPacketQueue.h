#ifndef UM_PRIORITY_PACKET_QUEUE_H
#define UM_PRIORITY_PACKET_QUEUE_H

#include <stdint.h>
#include <stddef.h>
#include "UMPacket.h"

/**
 * @brief Priority-preempting fixed-capacity packet queue.
 *        Packets with UM_FLAG_PRIORITY_EMERGENCY are dequeued ahead of all
 *        normal packets while preserving FIFO order within each priority tier.
 */
class PriorityPacketQueue {
  public:
    static const size_t DEFAULT_CAPACITY = 24;

    struct Item {
      MeshPacketV2 packet;
      uint32_t     enqueuedMs;
      bool         fromLoRa;
      bool         isHamUnencrypted;
    };

    PriorityPacketQueue();

    /**
     * @brief Enqueue a packet. Emergency packets preempt normal packets;
     *        if the queue is full and an emergency packet arrives, the oldest
     *        normal packet is evicted to make room.
     */
    bool push(const MeshPacketV2& pkt, uint32_t nowMs = 0, bool fromLoRa = false, bool isHam = false);

    /**
     * @brief Pop the highest-priority (emergency first, oldest FIFO within tier) packet.
     */
    bool pop(Item* outItem);

    /**
     * @brief Peek at the next packet without removing it.
     */
    bool peek(Item* outItem) const;

    size_t size() const { return _count; }
    size_t capacity() const { return DEFAULT_CAPACITY; }
    bool empty() const { return _count == 0; }
    bool full() const { return _count >= DEFAULT_CAPACITY; }
    bool hasEmergency() const;
    size_t emergencyCount() const;
    void clear();

  private:
    Item   _items[DEFAULT_CAPACITY];
    size_t _count;

    int findNextPopIndex() const;
    int findOldestNormalIndex() const;
};

#endif // UM_PRIORITY_PACKET_QUEUE_H
