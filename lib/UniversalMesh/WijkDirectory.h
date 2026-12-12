#ifndef UM_WIJK_DIRECTORY_H
#define UM_WIJK_DIRECTORY_H

#include <stdint.h>
#include <stddef.h>
#include "UMBuildConfig.h"
#include "UMPacket.h"

struct UMWijkEntry {
  uint8_t  wijkMac[6];    // Coordinator MAC = canonical Wijk ID / Prefix
  char     wijkName[20];  // Optional friendly name
  int32_t  latE7;
  int32_t  lonE7;
  uint8_t  role;
  uint8_t  loraBand;
  uint8_t  hops;
  uint8_t  clientCount;
  uint32_t lastSeenMs;
  uint32_t responseCount;
  bool     valid;

  float latitude() const  { return (float)latE7 / 1e7f; }
  float longitude() const { return (float)lonE7 / 1e7f; }
};

/**
 * @brief Tracks neighboring Wijks discovered via periodic (5-minute) Wijk Discovery,
 *        keyed by each Coordinator's 6-byte hardware MAC address.
 */
class WijkDirectory {
  public:
    static const size_t CAPACITY = UM_MAX_KNOWN_WIJKS;

    WijkDirectory();

    bool upsert(const UMWijkBeaconPayload& beacon, uint32_t nowMs);
    const UMWijkEntry* find(const uint8_t wijkMac[6]) const;
    const UMWijkEntry* at(size_t index) const;

    size_t count() const { return _count; }
    void clear();

  private:
    UMWijkEntry _entries[CAPACITY];
    size_t      _count;
};

#endif // UM_WIJK_DIRECTORY_H
