#pragma once

/*
 * WiFiNTPServer.h
 *
 * Implements a basic WiFi-compatible NTP Server. Tested on ESP32.
 */

#include <WiFiUdp.h>
#include "NTPServer.h"
#include "DebugConfig.h"

class WiFiNTPServer : public NTPServer {
public:

  WiFiNTPServer() = default;

  WiFiNTPServer(const char *referenceId, const char stratum)
    : NTPServer(referenceId, stratum) {
  }

  // Ensure that end() is called when the object is destroyed
  ~WiFiNTPServer() {
    end();
  }

  bool begin(int portNum) {
    if (_udp != nullptr) {
      end();
    }

    _udp = new WiFiUDP();

    if (_udp == nullptr) {
      return false;
    }

    if (!_udp->begin(portNum)) {
      delete _udp;
      _udp = nullptr;
      return false;
    }

    DEBUG_PRINTF("[NTP] UDP port %d READY\n", portNum);
    return true;
  }

  bool begin() {
    return begin(123);
  }
};
