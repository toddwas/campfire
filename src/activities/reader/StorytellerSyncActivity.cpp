#include "StorytellerSyncActivity.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <SDCardManager.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_sntp.h>
#include <math.h> // For isnan
#include <time.h> // For timestamp

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "activities/Activity.h"
#include "components/UITheme.h"
#include "fontIds.h"

#include "../browser/StorytellerCredentialStore.h"
#include "../network/WifiSelectionActivity.h"
#include "../StorytellerCommon.h" // Shared Utilities

namespace {

void syncTimeWithNTP() {
  if (esp_sntp_enabled()) esp_sntp_stop();
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, "pool.ntp.org");
  esp_sntp_init();
  int retry = 0;
  while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && retry < 20) {
    vTaskDelay(100 / portTICK_PERIOD_MS);
    retry++;
  }
}

String readBookUUID(const char* path) {
  String uuid = "";
  if (SdMan.exists(path)) {
    FsFile f;
    if (SdMan.openFileForRead("Sync", path, f)) {
      while (f.available()) uuid += (char)f.read();
      f.close();
    }
  }
  uuid.trim();
  return uuid;
}

}  // namespace

void StorytellerSyncActivity::taskTrampoline(void* param) {
  static_cast<StorytellerSyncActivity*>(param)->displayTaskLoop();
}

void StorytellerSyncActivity::onWifiSelectionComplete(const bool connected) {
  exitActivity();
  if (!connected) {
    onCancel();
    return;
  }
  startSync();
}

void StorytellerSyncActivity::onEnter() {
  ActivityWithSubactivity::onEnter();
  renderingMutex = xSemaphoreCreateMutex();

  if (!STORYTELLER_STORE.hasCredentials()) {
    xTaskCreate(&StorytellerSyncActivity::taskTrampoline, "ST_Display", 4096, this, 1, &displayTaskHandle);
    state = SyncState::NO_CREDENTIALS;
    updateRequired = true;
    return;
  }

  WiFi.mode(WIFI_STA);
  if (WiFi.status() == WL_CONNECTED) {
    startSync();
  } else {
    enterNewActivity(new WifiSelectionActivity(renderer, mappedInput,
                                               [this](const bool connected) {
                                                 this->onWifiSelectionComplete(connected);
                                               }));
  }
}

void StorytellerSyncActivity::startSync() {
  if (!displayTaskHandle) {
    xTaskCreate(&StorytellerSyncActivity::taskTrampoline, "ST_Display", 4096, this, 1, &displayTaskHandle);
  }

  xTaskCreate([](void* param) {
    auto* self = static_cast<StorytellerSyncActivity*>(param);
    xSemaphoreTake(self->renderingMutex, portMAX_DELAY);
    self->state = SyncState::SYNCING;
    self->statusMessage = "Syncing time...";
    xSemaphoreGive(self->renderingMutex);
    self->updateRequired = true;

    WiFi.setSleep(false);
    syncTimeWithNTP();
    self->performSync();
    vTaskDelete(NULL);
  }, "ST_Network", 8192, this, 1, NULL);
}

void StorytellerSyncActivity::onExit() {
  ActivityWithSubactivity::onExit();
  WiFi.disconnect(false);
  delay(100);
  WiFi.mode(WIFI_OFF);
  delay(50);
  xSemaphoreTake(renderingMutex, portMAX_DELAY);
  if (displayTaskHandle) {
    vTaskDelete(displayTaskHandle);
    displayTaskHandle = nullptr;
  }
  vSemaphoreDelete(renderingMutex);
  renderingMutex = nullptr;
}

void StorytellerSyncActivity::performSync() {
  xSemaphoreTake(renderingMutex, portMAX_DELAY);
  statusMessage = "Checking Server...";
  xSemaphoreGive(renderingMutex);
  updateRequired = true;

  float currentChapterProg = (totalPagesInSpine > 0) ? ((float)currentPage / (float)totalPagesInSpine) : 0.0f;
  localPercent = epub->calculateProgress(currentSpineIndex, currentChapterProg);
  localChapterPercent = currentChapterProg;

  // Sanitize Floats
  if (isnan(localPercent) || localPercent < 0) localPercent = 0.0f;
  if (localPercent > 1.0f) localPercent = 1.0f;
  
  if (isnan(localChapterPercent) || localChapterPercent < 0) localChapterPercent = 0.0f;
  if (localChapterPercent > 1.0f) localChapterPercent = 1.0f;

  String idPath = String(epubPath.c_str());
  if (idPath.endsWith(".epub")) idPath += ".id";
  else idPath += ".epub.id";
  
  if (!SdMan.exists(idPath.c_str())) idPath = String(epubPath.c_str()) + ".id";
  cachedUUID = readBookUUID(idPath.c_str());

  if (cachedUUID == "") {
    xSemaphoreTake(renderingMutex, portMAX_DELAY);
    state = SyncState::SYNC_FAILED;
    statusMessage = "UUID Missing";
    xSemaphoreGive(renderingMutex);
    updateRequired = true;
    return;
  }

  {
    String host = STORYTELLER_STORE.getHost();
    if (host.endsWith("/")) host = host.substring(0, host.length() - 1);
    String user = STORYTELLER_STORE.getUsername();
    String pass = STORYTELLER_STORE.getPassword();

    std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
    HTTPClient http;

    http.begin(*client, host + "/api/token");
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    String body = "username=" + StorytellerUtils::urlEncode(user) + 
                  "&password=" + StorytellerUtils::urlEncode(pass);

    int code = http.POST(body);
    String token = "";

    if (code == 200) {
      JsonDocument doc;
      deserializeJson(doc, http.getString());
      token = doc["access_token"].as<String>();
    }
    http.end();

    if (token == "") {
      xSemaphoreTake(renderingMutex, portMAX_DELAY);
      state = SyncState::SYNC_FAILED;
      statusMessage = "Auth Failed";
      xSemaphoreGive(renderingMutex);
      updateRequired = true;
      return;
    }

    http.begin(*client, host + "/api/v2/books/" + cachedUUID + "/positions");
    http.addHeader("Authorization", "Bearer " + token);
    code = http.GET();

    if (code == 200) {
      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, http.getString());
      
      if (!err) {
         if (doc["locator"]["locations"]["totalProgression"].is<float>()) {
            serverPercent = doc["locator"]["locations"]["totalProgression"].as<float>();
         } else {
            serverPercent = doc["locator"]["locations"]["progression"] | 0.0f;
         }
         
         if (doc["locator"]["locations"]["progression"].is<float>()) {
            serverChapterPercent = doc["locator"]["locations"]["progression"].as<float>();
         }
         
         if (doc["locator"]["href"].is<String>()) {
             serverHref = doc["locator"]["href"].as<String>();
         } else {
             serverHref = "Unknown Href";
         }
      } else {
          serverHref = "JSON Parse Error";
      }
    } else if (code == 404) {
        serverHref = "(New Book)"; 
        serverPercent = 0.0f;
        serverChapterPercent = 0.0f;
    } else {
        serverHref = "HTTP " + String(code);
    }
    
    http.end();
    client->stop();
  }

  xSemaphoreTake(renderingMutex, portMAX_DELAY);
  state = SyncState::SHOWING_RESULT;
  float diff = serverPercent - localPercent;

  if (serverHref == "(New Book)") {
      statusMessage = "No Server Progress";
      selectedOption = 1; 
  }
  else if (diff > 0.005) {
    statusMessage = "Book Ahead on Server";
    selectedOption = 0;
  } else if (diff < -0.005) {
    statusMessage = "Book Ahead On This Device";
    selectedOption = 1;
  } else {
    statusMessage = "Book in Sync";
    selectedOption = 0;
  }

  xSemaphoreGive(renderingMutex);
  updateRequired = true;
}

void StorytellerSyncActivity::performUpload() {
  xTaskCreate([](void* param) {
    auto* self = static_cast<StorytellerSyncActivity*>(param);
    xSemaphoreTake(self->renderingMutex, portMAX_DELAY);
    self->state = SyncState::UPLOADING;
    self->statusMessage = "Uploading...";
    xSemaphoreGive(self->renderingMutex);
    self->updateRequired = true;

    {
      String host = STORYTELLER_STORE.getHost();
      if (host.endsWith("/")) host = host.substring(0, host.length() - 1);
      String user = STORYTELLER_STORE.getUsername();
      String pass = STORYTELLER_STORE.getPassword();

      std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
      HTTPClient http;

      http.begin(*client, host + "/api/token");
      http.addHeader("Content-Type", "application/x-www-form-urlencoded");
      String body = "username=" + StorytellerUtils::urlEncode(user) + 
                    "&password=" + StorytellerUtils::urlEncode(pass);

      int code = http.POST(body);
      String token = "";
      if (code == 200) {
        JsonDocument doc;
        deserializeJson(doc, http.getString());
        token = doc["access_token"].as<String>();
      }
      http.end();

      if (token != "") {
        String spineHref = String(self->epub->getSpineItem(self->currentSpineIndex).href.c_str());
        if (spineHref.startsWith(self->epub->getBasePath().c_str())) {
          spineHref = spineHref.substring(self->epub->getBasePath().length());
        }

        // *** FIX: Payload Structure matching Android App ***
        JsonDocument doc;
        
        // 1. Mandatory Timestamp (Database requires this)
        time_t now;
        time(&now);
        doc["timestamp"] = (uint64_t)now * 1000; // Send in milliseconds

        // 2. The Locator Object
        JsonObject locator = doc["locator"].to<JsonObject>();
        locator["href"] = spineHref;
        locator["type"] = "application/xhtml+xml";
        locator["title"] = "Chapter " + String(self->currentSpineIndex + 1); 
        
        JsonObject locations = locator["locations"].to<JsonObject>();
        locations["progression"] = self->localChapterPercent;
        locations["totalProgression"] = self->localPercent;
        
        // Removed 'text' object to prevent Highlight validation errors

        String jsonBody;
        serializeJson(doc, jsonBody);

        http.begin(*client, host + "/api/v2/books/" + self->cachedUUID + "/positions");
        http.addHeader("Authorization", "Bearer " + token);
        http.addHeader("Content-Type", "application/json");
        code = http.POST(jsonBody);
        http.end();

        xSemaphoreTake(self->renderingMutex, portMAX_DELAY);
        if (code >= 200 && code < 300) {
          self->state = SyncState::UPLOAD_COMPLETE;
          self->statusMessage = "Upload Complete";
        } else {
          self->state = SyncState::SYNC_FAILED;
          self->statusMessage = "HTTP " + String(code);
        }
        xSemaphoreGive(self->renderingMutex);
      } else {
        xSemaphoreTake(self->renderingMutex, portMAX_DELAY);
        self->state = SyncState::SYNC_FAILED;
        self->statusMessage = "Auth Failed";
        xSemaphoreGive(self->renderingMutex);
      }
      client->stop();
    }

    self->updateRequired = true;
    vTaskDelete(NULL);
  }, "ST_Upload", 8192, this, 1, NULL);
}

void StorytellerSyncActivity::displayTaskLoop() {
  while (true) {
    if (updateRequired) {
      updateRequired = false;
      xSemaphoreTake(renderingMutex, portMAX_DELAY);
      render();
      xSemaphoreGive(renderingMutex);
    }
    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
}

void StorytellerSyncActivity::render() {
  if (subActivity) return;

  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawCenteredText(UI_12_FONT_ID, 15, "Storyteller Sync", true, EpdFontFamily::BOLD);

  if (state == SyncState::SHOWING_RESULT) {
    renderer.drawCenteredText(UI_12_FONT_ID, 80, statusMessage.c_str());

    int menuY = 160;
    int itemH = 40;
    const char* menuItems[] = {
        "Download Book Progress (From Server)",
        "Upload Book Progress (To Server)"};

    for (int i = 0; i < 2; i++) {
      bool isSel = (selectedOption == i);
      int y = menuY + (i * itemH);
      if (isSel) renderer.fillRect(0, y, w, itemH);
      renderer.drawText(UI_10_FONT_ID, 20, y + 10, menuItems[i], !isSel);
    }

    if (showDebugInfo) {
      int mW = w - 40;
      int mH = 140;
      int mX = 20;
      int mY = (h - mH) / 2;

      renderer.fillRect(mX, mY, mW, mH, 0);
      renderer.drawRect(mX, mY, mW, mH);

      renderer.drawText(UI_10_FONT_ID, mX + 10, mY + 10, "Debug Info", true);
      renderer.drawLine(mX, mY + 35, mX + mW, mY + 35);

      char buf[128];
      snprintf(buf, 128, "Server Progress: %.1f%% Book / %.1f%% Chapter", serverPercent * 100, serverChapterPercent * 100);
      renderer.drawText(SMALL_FONT_ID, mX + 10, mY + 45, buf);

      snprintf(buf, 128, "Local Progress: %.1f%% Book / %.1f%% Chapter", localPercent * 100, localChapterPercent * 100);
      renderer.drawText(SMALL_FONT_ID, mX + 10, mY + 65, buf);

      String displayHref = serverHref;
      if (displayHref.length() > 25) displayHref = "..." + displayHref.substring(displayHref.length() - 22);
      snprintf(buf, 128, "ePub Chapter: %s", displayHref.c_str());
      renderer.drawText(SMALL_FONT_ID, mX + 10, mY + 85, buf);

      renderer.drawText(SMALL_FONT_ID, mX + 10, mY + 105, "Hint: Status uses Book % (0.5% tolerance)");
    }

    GUI.drawButtonHints(renderer, "Back", "Select", "Debug", "");
  } else if (state == SyncState::UPLOAD_COMPLETE) {
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2, "Upload Complete", true, EpdFontFamily::BOLD);
    GUI.drawButtonHints(renderer, "Back", "", "", "");
  } else if (state == SyncState::SYNC_FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2 - 20, "Sync Failed", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 20, statusMessage.c_str());
    GUI.drawButtonHints(renderer, "Back", "", "", "");
  } else {
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2, statusMessage.c_str());
  }

  renderer.displayBuffer();
}

void StorytellerSyncActivity::loop() {
  if (subActivity) {
    subActivity->loop();
    return;
  }

  if (state == SyncState::SHOWING_RESULT) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      showDebugInfo = !showDebugInfo;
      updateRequired = true;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
      selectedOption = (selectedOption + 1) % 2;
      updateRequired = true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
      selectedOption = (selectedOption + 1) % 2;
      updateRequired = true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (selectedOption == 0) {
        int newSpine = -1;
        for (int i = 0; i < epub->getSpineItemsCount(); i++) {
          String href = String(epub->getSpineItem(i).href.c_str());
          if (href.endsWith(serverHref) || serverHref.endsWith(href)) {
            newSpine = i;
            break;
          }
        }
        if (newSpine != -1)
          onSyncComplete(newSpine, serverChapterPercent);
        else {
          statusMessage = "Chapter Mismatch";
          state = SyncState::SYNC_FAILED;
          updateRequired = true;
        }
      } else if (selectedOption == 1) {
        performUpload();
      }
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (showDebugInfo) {
      showDebugInfo = false;
      updateRequired = true;
    } else {
      onCancel();
    }
  }

  if (state == SyncState::UPLOAD_COMPLETE || state == SyncState::SYNC_FAILED || state == SyncState::NO_CREDENTIALS) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      onCancel();
    }
  }
}