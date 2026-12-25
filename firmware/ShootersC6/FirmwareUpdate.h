#pragma once

#include <Arduino.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <algorithm>
#include <atomic>
#include <esp_app_format.h>
#include <esp_http_server.h>
#include <esp_ota_ops.h>
#include "ClockCore.h"
#include "Hardware.h"

// Let the bootloader roll back an OTA image that resets during setup.
extern "C" bool verifyRollbackLater() { return true; }

namespace firmware_update {

inline void confirmBoot() {
  esp_ota_img_states_t state;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY &&
      esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
    Serial.println("OTA startup confirmation failed");
  }
}

// Kept in the binary to distinguish clock builds from unrelated ESP applications.
constexpr char kTag[] = "Shooters-OTA-v1-" ARDUINO_BOARD;
constexpr char kSsid[] = "Shooters-Update";
constexpr char kPassword[] = "shooters";
constexpr uint32_t kIdleMs = 300000;
enum class Phase { Waiting, Writing, Done, Closing };
std::atomic<Phase> phase{Phase::Waiting};
std::atomic<uint32_t> lastActivity{0};

constexpr char kPage[] = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Shooters | Clock update</title>
<style>
body{font:17px/1.5 system-ui;background:#101415;color:#f8faf9;margin:12vh auto;padding:0 22px;max-width:27rem}
small{letter-spacing:.16em;color:#ff7869}h1{line-height:1.15}p{color:#d5dddd}
input,button,progress{display:block;width:100%;margin:1.3rem 0;font:inherit;accent-color:#ff7869}
button{padding:.7rem;border:0;border-radius:.5rem;font-weight:650;background:#ff7869;color:#151719}
button:disabled{opacity:.55}progress[hidden]{display:none}
</style><small>SHOOTERS / POOL SHOT CLOCK</small><h1>Update firmware</h1>
<p>Choose the Shooters application .bin for <strong>)HTML" ARDUINO_BOARD R"HTML(</strong>.
Keep the clock powered until it restarts.</p>
<input id="file" aria-label="Firmware file" type="file" accept=".bin">
<button id="send" disabled>Install update</button>
<progress id="bar" max="100" hidden></progress><p id="msg" role="status"></p>
<script>
const file=document.querySelector('#file'),btn=document.querySelector('#send'),
 bar=document.querySelector('#bar'),msg=document.querySelector('#msg');
file.onchange=()=>btn.disabled=!file.files.length;
btn.onclick=()=>{
 const f=file.files[0]; if(!f)return;
 const req=new XMLHttpRequest();
 btn.disabled=file.disabled=true;bar.hidden=false;bar.value=0;
 msg.textContent='Uploading…';
 req.open('POST','/update');req.setRequestHeader('X-Shooters-Update','1');
 req.upload.onprogress=e=>{bar.value=Math.floor(e.loaded*100/f.size);
 if(e.loaded===f.size)msg.textContent='Checking firmware…'};
 req.onloadend=()=>{msg.textContent=req.responseText||'Connection lost. Check the clock before retrying.';
 if(req.status!==200){btn.disabled=file.disabled=false;bar.hidden=true}};
 req.send(f);
};
</script></html>)HTML";

inline esp_err_t page(httpd_req_t* req) {
  lastActivity = millis();
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
  return httpd_resp_send(req, kPage, sizeof(kPage) - 1);
}

inline esp_err_t install(httpd_req_t* req) {
  char header[4] = {};
  const auto* slot = esp_ota_get_next_update_partition(nullptr);
  if (httpd_req_get_hdr_value_str(req, "X-Shooters-Update", header, sizeof(header)) != ESP_OK ||
      strcmp(header, "1") || !slot || req->content_len < sizeof(esp_image_header_t) ||
      req->content_len > slot->size) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Choose a clock application .bin that fits the OTA slot.");
  }
  Phase expected = Phase::Waiting;
  if (!phase.compare_exchange_strong(expected, Phase::Writing)) return ESP_FAIL;
  esp_ota_handle_t handle = 0;
  bool writing = false;
  auto fail = [&](const char* message) {
    if (writing) esp_ota_abort(handle);
    lastActivity = millis();
    phase = Phase::Waiting;
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, message);
  };

  // The HTTP server handles one request at a time. Keep the overlap so a tag
  // split across two network reads still matches.
  static uint8_t buf[2048 + sizeof(kTag)];
  size_t received = 0, overlap = 0;
  bool clockImage = false;
  const uint32_t started = millis();
  while (received < req->content_len) {
    const size_t size = std::min<size_t>(2048, req->content_len - received);
    size_t n = 0;
    while (n < size) {
      if (millis() - started > kIdleMs) return fail("Upload timed out.");
      int r = httpd_req_recv(req, reinterpret_cast<char*>(buf + overlap + n), size - n);
      if (r <= 0) return fail("Upload interrupted. Try again.");
      n += r;
    }
    if (!received) {
      esp_image_header_t image;
      memcpy(&image, buf, sizeof(image));
      if (image.magic != ESP_IMAGE_HEADER_MAGIC || image.chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID)
        return fail("Wrong chip or invalid application image.");
      if (esp_ota_begin(slot, req->content_len, &handle) != ESP_OK)
        return fail("Cannot prepare the update slot.");
      writing = true;
    }
    if (esp_ota_write(handle, buf + overlap, n) != ESP_OK)
      return fail("Flash write failed.");
    received += n;
    if (!clockImage) {
      auto* end = buf + overlap + n;
      clockImage = std::search(buf, end, kTag, kTag + sizeof(kTag) - 1) != end;
      overlap = std::min<size_t>(sizeof(kTag) - 1, end - buf);
      memmove(buf, end - overlap, overlap);
    }
  }
  if (!clockImage) return fail("Choose a Shooters update for this board.");
  writing = false;  // esp_ota_end consumes the handle even on failure.
  if (esp_ota_end(handle) != ESP_OK || esp_ota_set_boot_partition(slot) != ESP_OK)
    return fail("Image validation failed. The current firmware is unchanged.");
  httpd_resp_set_type(req, "text/plain");
  const esp_err_t response = httpd_resp_sendstr(req, "Update verified. Your clock is restarting.");
  phase = Phase::Done;
  return response;
}

inline bool startServer() {
  if (esp_netif_init() != ESP_OK) return false;
  const esp_err_t events = esp_event_loop_create_default();
  if (events != ESP_OK && events != ESP_ERR_INVALID_STATE) return false;
  if (!esp_netif_create_default_wifi_ap()) return false;
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  init.nvs_enable = false;
  wifi_config_t ap = {};
  memcpy(ap.ap.ssid, kSsid, sizeof(kSsid));
  memcpy(ap.ap.password, kPassword, sizeof(kPassword));
  ap.ap.channel = 1;
  ap.ap.max_connection = 1;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  if (esp_wifi_init(&init) != ESP_OK ||
      esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
      esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK ||
      esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK ||
      esp_wifi_start() != ESP_OK) return false;
  httpd_handle_t server = nullptr;
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 6144;
  cfg.recv_wait_timeout = 10;
  cfg.lru_purge_enable = true;
  if (httpd_start(&server, &cfg) != ESP_OK) return false;
  httpd_uri_t home = {};
  home.uri = "/";
  home.method = HTTP_GET;
  home.handler = page;
  httpd_uri_t upload = {};
  upload.uri = "/update";
  upload.method = HTTP_POST;
  upload.handler = install;
  return httpd_register_uri_handler(server, &home) == ESP_OK &&
         httpd_register_uri_handler(server, &upload) == ESP_OK;
}

inline void run(shooters::ShotDigits& digits, shooters::GameDisplay& game, uint8_t buttonPin) {
  if (!startServer()) {
    Serial.println("Failed to start firmware hotspot");
    digits.blank(true);
    delay(1000);
    ESP.restart();
    return;
  }
  Serial.printf("%s ready at http://192.168.4.1/ (%s)\n", kSsid, kTag);
  shooters::WelcomeMessage update;
  update.set("UPDATE MODE", 190);
  update.layout();
  if (game.present()) game.wake();
  else game.begin();
  digits.showUpdate();
  uint32_t start = millis(), changed = start;
  lastActivity = start;
  bool down = true, armed = false;
  size_t lastFrame = update.frames;
  for (;;) {
    const uint32_t now = millis();
    const size_t frame = ((now - start) / update.intervalMs) % update.frames;
    if (frame != lastFrame) {
      game.showLetters(update.columns + frame);
      lastFrame = frame;
    }
    const bool pressed = digitalRead(buttonPin) == LOW;
    if (pressed != down) {
      changed = now;
      down = pressed;
    }
    const Phase current = phase.load();
    if (current == Phase::Done) {
      digits.showUpdate();
      delay(1500);
      break;
    }
    if (current == Phase::Writing) {
      armed = false;
    } else {
      if (!down && now - changed >= 100) armed = true;
      const uint32_t activeAt = lastActivity.load();
      if ((armed && down && now - changed >= 50) ||
          millis() - activeAt >= kIdleMs) {
        Phase expected = Phase::Waiting;
        if (phase.compare_exchange_strong(expected, Phase::Closing)) break;
      }
    }
    delay(10);
  }
  ESP.restart();
}

}  // namespace firmware_update
