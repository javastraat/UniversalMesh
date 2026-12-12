#ifndef UM_ITRANSPORT_H
#define UM_ITRANSPORT_H

#include <stdint.h>
#include <stddef.h>

/**
 * @brief Abstract Hardware Abstraction Layer (HAL) for mesh transports
 *        (ESP-NOW, LoRa SX1262/SX1278, or mock transports in unit tests).
 */
class ITransport {
  public:
    using ReceiveCallback = void (*)(const uint8_t* data, size_t len, const uint8_t* senderAddr, int16_t rssi, void* ctx);

    virtual ~ITransport() = default;

    /**
     * @brief Initialize the underlying radio / transport driver.
     */
    virtual bool begin() = 0;

    /**
     * @brief Periodic service hook (polling RX flags, timers, etc.).
     */
    virtual void update() {}

    /**
     * @brief Transmit a raw packet buffer.
     * @param data Pointer to wire bytes.
     * @param len Byte length.
     * @param destAddr Optional 6-byte MAC address (nullptr = broadcast).
     */
    virtual bool sendPacket(const uint8_t* data, size_t len, const uint8_t* destAddr = nullptr) = 0;

    /**
     * @brief Register receive callback invoked when a frame arrives.
     */
    virtual void onReceive(ReceiveCallback cb, void* ctx = nullptr) = 0;

    /**
     * @brief Maximum single-frame payload size supported by this transport.
     */
    virtual size_t getMaxPayloadSize() const = 0;

    /**
     * @brief Human-readable transport identifier (e.g. "ESP-NOW", "LoRa-868").
     */
    virtual const char* name() const = 0;

    /**
     * @brief Returns true if transport is initialized and ready to TX/RX.
     */
    virtual bool isReady() const = 0;
};

#endif // UM_ITRANSPORT_H
