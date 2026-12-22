#ifndef UM_HTTP_OTA_H
#define UM_HTTP_OTA_H

/**
 * @file UMHttpOta.h
 * @brief Optional ESP32 helper for firmware creators who want one-line HTTP Pull OTA
 *        with SHA-256 verification and ESP-IDF rollback protection when triggered by
 *        UniversalMesh's Wijk-Channel OTA Protocol Stack (UMOta.h).
 *
 * Include this header ONLY in sketches/sensors that opt into Wi-Fi HTTP Pull OTA;
 * pure ESP-NOW sensors that only inspect onOtaRequest() pay zero flash overhead.
 */

#include "UMOta.h"

#if defined(ESP32)
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

class UMHttpOta {
  public:
    /**
     * @brief Mark the currently running OTA partition valid so ESP-IDF bootloader
     *        cancels automatic rollback. Call once your sensor boots cleanly and
     *        registers with a Wijk!
     */
    static void confirmRunningImage() {
      const esp_partition_t* running = esp_ota_get_running_partition();
      if (!running) return;
      esp_ota_img_states_t state;
      if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
          state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
      }
    }

    /**
     * @brief Download firmware .bin from cmd.url over HTTP, verify SHA-256 (required unless
     *        allowUnverified == true), write to inactive OTA partition, and return true if ready to reboot.
     */
    static bool pullAndFlash(const UMOtaCmdPayload& cmd, char* errOut, size_t errCap,
                             bool allowUnverified = false) {
      auto setErr = [&](const char* msg) {
        if (errOut && errCap > 0) {
          strncpy(errOut, msg ? msg : "error", errCap - 1);
          errOut[errCap - 1] = '\0';
        }
      };

      if (cmd.op != UM_OTA_OP_PULL_HTTP || cmd.url[0] == '\0') {
        setErr("invalid_ota_cmd");
        return false;
      }
      bool requireHash = !allowUnverified;
      bool hasHash = umOtaHasSha256(cmd.fwSha256);
      if (requireHash && !hasHash) {
        setErr("sha256_required");
        return false;
      }
      if (WiFi.status() != WL_CONNECTED) {
        setErr("wifi_not_connected");
        return false;
      }

      HTTPClient http;
      http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
      http.setConnectTimeout(8000);
      http.setTimeout(15000);
      if (!http.begin(cmd.url)) {
        setErr("http_begin_failed");
        return false;
      }

      int code = http.GET();
      if (code != HTTP_CODE_OK) {
        char buf[32];
        snprintf(buf, sizeof(buf), "http_%d", code);
        setErr(buf);
        http.end();
        return false;
      }

      int totalLen = http.getSize();
      if (totalLen <= 0 || !Update.begin((size_t)totalLen, U_FLASH)) {
        setErr("update_begin_failed");
        http.end();
        return false;
      }

      mbedtls_sha256_context shaCtx;
      mbedtls_sha256_init(&shaCtx);
      mbedtls_sha256_starts(&shaCtx, 0);

      WiFiClient* stream = http.getStreamPtr();
      uint8_t buf[1024];
      size_t written = 0;
      uint32_t lastDataMs = millis();

      while (http.connected() && (int)written < totalLen) {
        size_t avail = stream->available();
        if (avail > 0) {
          size_t toRead = (avail > sizeof(buf)) ? sizeof(buf) : avail;
          int n = stream->readBytes(buf, toRead);
          if (n > 0) {
            mbedtls_sha256_update(&shaCtx, buf, (size_t)n);
            if (Update.write(buf, (size_t)n) != (size_t)n) {
              mbedtls_sha256_free(&shaCtx);
              Update.abort();
              http.end();
              setErr("flash_write_failed");
              return false;
            }
            written += (size_t)n;
            lastDataMs = millis();
          }
        } else {
          if (millis() - lastDataMs > 15000UL) {
            mbedtls_sha256_free(&shaCtx);
            Update.abort();
            http.end();
            setErr("download_timeout");
            return false;
          }
          delay(2);
        }
      }

      uint8_t actualSha[UM_OTA_SHA256_SIZE];
      mbedtls_sha256_finish(&shaCtx, actualSha);
      mbedtls_sha256_free(&shaCtx);
      http.end();

      if ((int)written != totalLen) {
        Update.abort();
        setErr("truncated_download");
        return false;
      }

      if (hasHash) {
        uint8_t diff = 0;
        for (size_t i = 0; i < UM_OTA_SHA256_SIZE; i++) {
          diff |= (uint8_t)(actualSha[i] ^ cmd.fwSha256[i]);
        }
        if (diff != 0) {
          Update.abort();
          setErr("sha256_mismatch");
          return false;
        }
      }

      if (!Update.end(true)) {
        setErr("update_end_failed");
        return false;
      }
      return true;
    }
};

#endif // ESP32
#endif // UM_HTTP_OTA_H
