#ifndef UM_CLIENT_DIRECTORY_H
#define UM_CLIENT_DIRECTORY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

struct UMClientEntry {
  uint8_t  clientMac[6];  // Sensor/Client hardware MAC = canonical Client ID
  char     nodeName[24];  // Friendly name reported during registration
  uint32_t lastSeenMs;
  uint32_t msgCount;
  bool     valid;
};

/**
 * @brief Tracks the last UM_MAX_ACTIVE_CLIENTS (25) active clients registered
 *        with a local Wijk Coordinator/Gateway.
 */
class ClientDirectory {
  public:
    static const size_t CAPACITY = UM_MAX_ACTIVE_CLIENTS;

    ClientDirectory();

    bool upsert(const uint8_t clientMac[6], const char* nodeName, uint32_t nowMs);
    const UMClientEntry* find(const uint8_t clientMac[6]) const;
    const UMClientEntry* at(size_t index) const;

    size_t count() const { return _count; }
    void clear();

  private:
    UMClientEntry _entries[CAPACITY];
    size_t        _count;
};

#endif // UM_CLIENT_DIRECTORY_H
