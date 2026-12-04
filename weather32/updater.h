// Firmware updates from GitHub releases, started from the settings page (portal.h).
//
// A release on UPDATE_REPO tagged v<version> with weather32.bin attached (the GitHub Action in
// .github/workflows/release.yml makes them). Checking asks GitHub for the latest release; installing
// downloads the .bin into the other app slot over verified HTTPS (the core's built-in CA list) and restarts
// into it. The version before stays in the first slot: if the new one restarts FW_MAX_TRIES times without
// running for FW_VALID_AFTER_MS, the board goes back to it (the bootloader this core ships doesn't do that
// itself). Settings are kept: they're in their own flash area.
#pragma once
#include <Update.h>
#include "esp_ota_ops.h"
#include "version.h"

static const char *UPDATE_REPO = "vumaq/weather32";
static const char *UPDATE_ASSET = "weather32.bin";
const uint32_t FW_VALID_AFTER_MS = 30000;
const int FW_MAX_TRIES = 3;

namespace updater {

enum State { IDLE, CHECKING, UP_TO_DATE, AVAILABLE, NO_RELEASE, OFFLINE, CHECK_FAILED, INSTALLING, INSTALL_FAILED, DONE };
volatile int state = IDLE;
volatile int progress = 0;  // 0-100 while installing
char latest[24] = "";       // the latest release's version, without the v
char url[256] = "";         // its weather32.bin
char error[64] = "";
volatile bool wantCheck = false, wantInstall = false;
String testUrl;             // serial U<url>: install from here (http allowed), for testing

// "1.10.2" > "1.9" ; anything that isn't numbers counts as 0
int compareVersions(const char *a, const char *b) {
  for (int i = 0; i < 4; i++) {
    long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
    if (x != y) return x < y ? -1 : 1;
    if (*a == '.') a++;
    if (*b == '.') b++;
  }
  return 0;
}

void fail(int st, const char *msg) {
  strlcpy(error, msg, sizeof error);
  state = st;
  USBSerial.printf("update: %s\n", msg);
}

void check() {
  if (WiFi.status() != WL_CONNECTED) {
    state = OFFLINE;
    return;
  }
  state = CHECKING;
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(15);
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.setUserAgent("weather32/" FW_VERSION);
  http.useHTTP10(true);  // a plain answer that ends when the connection closes: never sent in chunks
  if (!http.begin(client, String("https://api.github.com/repos/") + UPDATE_REPO + "/releases/latest")) {
    fail(CHECK_FAILED, "couldn't reach GitHub");
    return;
  }
  http.addHeader("Accept", "application/vnd.github+json");
  int code = http.GET();
  if (code == 404) {  // no releases yet
    http.end();
    state = NO_RELEASE;
    return;
  }
  if (code != 200) {
    http.end();
    char m[48];
    snprintf(m, sizeof m, "GitHub answered %d", code);
    fail(CHECK_FAILED, m);
    return;
  }
  // only the parts needed (the release notes can be long)
  JsonDocument filter;
  filter["tag_name"] = true;
  filter["assets"][0]["name"] = true;
  filter["assets"][0]["browser_download_url"] = true;
  // the whole answer first (a few KB), so a slow network can't cut the reading short part way
  String body = http.getString();
  http.end();
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  if (err) {
    USBSerial.printf("update: %u bytes from GitHub, starting: %.80s\n", body.length(), body.c_str());
    char m[64];
    snprintf(m, sizeof m, "couldn't read GitHub's answer (%s, %u bytes)", err.c_str(), body.length());
    fail(CHECK_FAILED, m);
    return;
  }
  const char *tag = doc["tag_name"] | "";
  if (*tag == 'v' || *tag == 'V') tag++;
  strlcpy(latest, tag, sizeof latest);
  url[0] = 0;
  for (JsonObject a : doc["assets"].as<JsonArray>())
    if (!strcmp(a["name"] | "", UPDATE_ASSET)) strlcpy(url, a["browser_download_url"] | "", sizeof url);
  if (compareVersions(latest, FW_VERSION) <= 0) state = UP_TO_DATE;
  else if (!url[0]) fail(CHECK_FAILED, "the release has no weather32.bin");
  else state = AVAILABLE;
  USBSerial.printf("update: this %s, latest %s%s\n", FW_VERSION, latest, state == AVAILABLE ? " (available)" : "");
}

// what's new in the last 3 releases, for the settings page: asked for by the page, fetched here (the phone may be on
// the setup network, with no internet of its own) and kept until the next restart
String notesJson;          // [{"tag_name","published_at","body"}, ...] as GitHub gives them (only those parts)
volatile int notesState = 0;  // 0 not fetched, 1 fetching, 2 ready, 3 couldn't
volatile bool wantNotes = false;

void fetchNotes() {
  if (WiFi.status() != WL_CONNECTED) {
    notesState = 3;
    return;
  }
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(15);
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);
  http.setUserAgent(UPDATE_ASSET);
  http.useHTTP10(true);
  if (!http.begin(client, String("https://api.github.com/repos/") + UPDATE_REPO + "/releases?per_page=3")) {
    notesState = 3;
    return;
  }
  http.addHeader("Accept", "application/vnd.github+json");
  int code = http.GET();
  String body = code == 200 ? http.getString() : String();
  http.end();
  JsonDocument filter, doc;
  filter[0]["tag_name"] = true;
  filter[0]["published_at"] = true;
  filter[0]["body"] = true;
  if (code != 200 || deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
    USBSerial.printf("update: couldn't get the release notes (%d)\n", code);
    notesState = 3;
    return;
  }
  notesJson = "";
  serializeJson(doc, notesJson);
  notesState = 2;
}

void install(const String &from) {
  state = INSTALLING;
  progress = 0;
  bool plain = from.startsWith("http://");  // only from the serial test command
  NetworkClient plainClient;
  NetworkClientSecure tls;
  tls.useBuiltinCACertBundle();  // the download is checked to really be GitHub's
  tls.setHandshakeTimeout(15);
  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(20000);
  http.setUserAgent("weather32/" FW_VERSION);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);  // GitHub sends release files from another host
  bool begun = plain ? http.begin(plainClient, from) : http.begin(tls, from);
  if (!begun) return fail(INSTALL_FAILED, "couldn't start the download");
  int code = http.GET();
  if (code != 200) {
    http.end();
    char m[48];
    snprintf(m, sizeof m, "download answered %d", code);
    return fail(INSTALL_FAILED, m);
  }
  int size = http.getSize();
  if (size <= 0) {
    http.end();
    return fail(INSTALL_FAILED, "download has no size");
  }
  if (!Update.begin(size, U_FLASH)) {
    http.end();
    return fail(INSTALL_FAILED, "too big for the board");
  }
  USBSerial.printf("update: installing %d bytes\n", size);
  NetworkClient *s = http.getStreamPtr();
  static uint8_t buf[4096];
  int got = 0;
  uint32_t lastData = millis();
  while (got < size && http.connected()) {
    int n = s->available();
    if (n <= 0) {
      if (millis() - lastData > 20000) break;
      vTaskDelay(pdMS_TO_TICKS(5));
      continue;
    }
    n = s->readBytes(buf, min(n, (int)sizeof buf));
    if (Update.write(buf, n) != (size_t)n) break;
    got += n;
    lastData = millis();
    progress = (int)((int64_t)got * 100 / size);
  }
  http.end();
  if (got < size) {
    Update.abort();
    return fail(INSTALL_FAILED, "the download stopped part way");
  }
  if (!Update.end(true)) {  // checks the image before switching to it
    return fail(INSTALL_FAILED, "the download wasn't a valid firmware");
  }
  {  // on trial until it has run for a while (bootCheck, confirmWhenRunning)
    Preferences p;
    p.begin("w32fw");
    p.putUChar("tries", 0);
    p.putBool("trial", true);
    p.end();
  }
  progress = 100;
  state = DONE;
  USBSerial.println("update: installed, restarting");
  delay(1500);  // the page and the screen show it's done
  ESP.restart();
}

void task(void *) {
  for (;;) {
    if (wantCheck) {
      wantCheck = false;
      check();
      if (state == CHECK_FAILED) {  // once more: a slow or busy network can spoil one answer
        vTaskDelay(pdMS_TO_TICKS(2000));
        check();
      }
    }
    if (wantNotes) {
      wantNotes = false;
      fetchNotes();
    }
    if (wantInstall) {
      wantInstall = false;
      if (testUrl.length()) install(testUrl);
      else if (url[0]) install(url);  // (the page has already shown it as installing)
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

void begin() { xTaskCreatePinnedToCore(task, "update", 12288, nullptr, 1, nullptr, 1); }  // with the network task (core 0 is busy with the screen and sound)

// first thing at start-up: a new version that keeps restarting goes back to the one before
void bootCheck() {
  Preferences p;
  p.begin("w32fw");
  if (p.getBool("trial", false)) {
    int tries = p.getUChar("tries", 0) + 1;
    if (tries > FW_MAX_TRIES) {
      p.putBool("trial", false);
      p.end();
      const esp_partition_t *back = esp_ota_get_next_update_partition(nullptr);  // the other slot
      USBSerial.printf("update: version %s keeps restarting: going back\n", FW_VERSION);
      if (back && esp_ota_set_boot_partition(back) == ESP_OK) {
        USBSerial.flush();
        delay(100);
        ESP.restart();
      }
      USBSerial.println("update: couldn't go back");
      return;
    }
    p.putUChar("tries", tries);
    USBSerial.printf("update: trying version %s (start %d of %d)\n", FW_VERSION, tries, FW_MAX_TRIES);
  }
  p.end();
}

// from the loop: once this version has run long enough, it's kept
void confirmWhenRunning() {
  static bool done = false;
  if (done || millis() < FW_VALID_AFTER_MS) return;
  done = true;
  Preferences p;
  p.begin("w32fw");
  if (p.getBool("trial", false)) {
    p.putBool("trial", false);
    USBSerial.printf("update: version %s kept\n", FW_VERSION);
  }
  p.end();
}

}  // namespace updater
