#include "StorytellerBrowserActivity.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <SDCardManager.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ZipFile.h>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "StorytellerCredentialStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

#include "../StorytellerCommon.h" // Shared Utilities

String getDownloadToken() {
  if (!STORYTELLER_STORE.hasCredentials()) return "";
  String host = STORYTELLER_STORE.getHost();
  String url = host + "/api/token";
  std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
  HTTPClient http;
  http.begin(*client, url);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  // Use Shared Encoder
  String body = "username=" + StorytellerUtils::urlEncode(STORYTELLER_STORE.getUsername()) +
                "&password=" + StorytellerUtils::urlEncode(STORYTELLER_STORE.getPassword());

  int code = http.POST(body);
  String token = "";
  if (code == 200) {
    JsonDocument doc;
    deserializeJson(doc, http.getString());
    token = doc["access_token"].as<String>();
  }
  http.end();
  return token;
}

String getLocalPath(const char* title) {
  String safeTitle = "";
  int len = strlen(title);
  for (int i = 0; i < len; i++) {
    char c = title[i];
    if (isalnum(c) || c == '-' || c == '_' || c == ' ') safeTitle += c;
    else safeTitle += '_';
  }
  safeTitle.replace(" ", "_");
  if (safeTitle.length() > 30) safeTitle = safeTitle.substring(0, 30);
  return "/" + safeTitle + ".epub";
}

void StorytellerBrowserActivity::taskTrampoline(void* param) {
  static_cast<StorytellerBrowserActivity*>(param)->displayTaskLoop();
}

void StorytellerBrowserActivity::downloadTaskTrampoline(void* param) {
  static_cast<StorytellerBrowserActivity*>(param)->performDownload();
  vTaskDelete(NULL);
}

void StorytellerBrowserActivity::loadLibrary() {
  books.clear();
  if (!SdMan.exists("/storyteller-library.json")) return;
  FsFile file;
  if (!SdMan.openFileForRead("Browser", "/storyteller-library.json", file)) return;
  JsonDocument doc;
  deserializeJson(doc, file);
  file.close();
  JsonArray arr = doc.as<JsonArray>();
  for (JsonObject obj : arr) {
    StorytellerBook b;
    memset(&b, 0, sizeof(StorytellerBook));
    if (obj["uuid"]) strncpy(b.id, obj["uuid"], sizeof(b.id) - 1);
    if (obj["title"]) strncpy(b.title, obj["title"], sizeof(b.title) - 1);
    JsonArray authors = obj["authors"];
    if (authors.size() > 0 && authors[0]["name"]) strncpy(b.author, authors[0]["name"], sizeof(b.author) - 1);
    books.push_back(b);
  }
  std::sort(books.begin(), books.end(), [](const StorytellerBook& a, const StorytellerBook& b) {
    return strcasecmp(a.title, b.title) < 0;
  });
}

void StorytellerBrowserActivity::downloadBook(const StorytellerBook& book) {
  if (strlen(book.id) == 0) return;
  String path = getLocalPath(book.title);

  // Check if file exists
  if (SdMan.exists(path.c_str())) {
    // Healing Logic
    String idPath = path + ".id";
    if (!SdMan.exists(idPath.c_str())) {
      FsFile idFile;
      if (SdMan.openFileForWrite("Heal", idPath.c_str(), idFile)) {
        idFile.print(book.id);
        idFile.close();
        statusMessage = "Link Restored";
      } else {
        statusMessage = "SD Write Error";
      }
    } else {
      statusMessage = "Already Downloaded";
    }

    detailsMessage = path.c_str();
    updateRequired = true;
    return;
  }

  targetBook = book;
  isDownloading = true;
  statusMessage = "Logging in...";
  detailsMessage = book.title;
  updateRequired = true;
  xTaskCreate(&StorytellerBrowserActivity::downloadTaskTrampoline, "DLTask", 10240, this, 1, &downloadTaskHandle);
}

void StorytellerBrowserActivity::performDownload() {
  String token = getDownloadToken();
  if (token == "") {
    statusMessage = "Login Failed";
    isDownloading = false;
    updateRequired = true;
    downloadTaskHandle = nullptr;
    return;
  }
  statusMessage = "Downloading...";
  detailsMessage = "Please Wait...";
  updateRequired = true;
  xSemaphoreTake(renderingMutex, portMAX_DELAY);
  render();
  xSemaphoreGive(renderingMutex);

  String host = STORYTELLER_STORE.getHost();
  String url = host + "/api/v2/books/" + String(targetBook.id) + "/files?format=ebook";
  String path = getLocalPath(targetBook.title);
  std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
  HTTPClient http;
  http.setTimeout(60000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.begin(*client, url);
  http.addHeader("Authorization", "Bearer " + token);

  int dlCode = http.GET();
  if (dlCode == 200) {
    if (SdMan.exists(path.c_str())) SdMan.remove(path.c_str());
    FsFile file;
    if (SdMan.openFileForWrite("DL", path.c_str(), file)) {
      http.writeToStream(&file);
      file.close();

      // Wait to ensure file is flushed
      vTaskDelay(250 / portTICK_PERIOD_MS);

      String idPath = path + ".id";
      FsFile idFile;
      if (SdMan.openFileForWrite("DL", idPath.c_str(), idFile)) {
        idFile.print(targetBook.id);
        idFile.close();
        statusMessage = "Download Complete!";
      } else {
        statusMessage = "ID Write Failed";
      }
      detailsMessage = path.c_str();
    } else {
      statusMessage = "SD Write Error";
    }
  } else {
    statusMessage = "Download Failed";
    String err = "HTTP: " + String(dlCode);
    detailsMessage = err.c_str();
  }
  http.end();
  isDownloading = false;
  updateRequired = true;
  downloadTaskHandle = nullptr;
}

void StorytellerBrowserActivity::onEnter() {
  Activity::onEnter();
  renderingMutex = xSemaphoreCreateMutex();
  STORYTELLER_STORE.begin();
  loadLibrary();
  selectorIndex = 0;
  updateRequired = true;
  xTaskCreate(&StorytellerBrowserActivity::taskTrampoline, "StoryBrowserTask", 10240, this, 1, &displayTaskHandle);
}

void StorytellerBrowserActivity::onExit() {
  Activity::onExit();
  WiFi.disconnect(false);
  delay(50);
  WiFi.mode(WIFI_OFF);

  if (displayTaskHandle) {
    vTaskDelete(displayTaskHandle);
    displayTaskHandle = nullptr;
  }
  if (downloadTaskHandle) {
    vTaskDelete(downloadTaskHandle);
    downloadTaskHandle = nullptr;
  }

  // Safe delete
  if (renderingMutex) {
    vSemaphoreDelete(renderingMutex);
    renderingMutex = nullptr;
  }
}

void StorytellerBrowserActivity::loop() {
  if (!isDownloading && statusMessage.length() > 0) {
    if (mappedInput.wasAnyReleased()) {
      statusMessage = "";
      detailsMessage = "";
      updateRequired = true;
      return;
    }
    return;
  }
  if (isDownloading) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (onGoHome) onGoHome();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    STORYTELLER_STORE.clear();
    if (onGoHome) onGoHome();
    return;
  }

  const bool upReleased = mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool downReleased = mappedInput.wasReleased(MappedInputManager::Button::Down);
  int listSize = static_cast<int>(books.size());
  if (listSize == 0) return;

  if (upReleased) {
    selectorIndex = (selectorIndex + listSize - 1) % listSize;
    updateRequired = true;
  } else if (downReleased) {
    selectorIndex = (selectorIndex + 1) % listSize;
    updateRequired = true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) downloadBook(books[selectorIndex]);
}

void StorytellerBrowserActivity::displayTaskLoop() {
  while (true) {
    if (updateRequired) {
      updateRequired = false;
      if (renderingMutex) {
        xSemaphoreTake(renderingMutex, portMAX_DELAY);
        render();
        xSemaphoreGive(renderingMutex);
      }
    }
    vTaskDelay(20 / portTICK_PERIOD_MS);
  }
}

void StorytellerBrowserActivity::render() const {
  renderer.clearScreen();
  auto metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight}, "Storyteller Library");
  const int contentTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int contentHeight = renderer.getScreenHeight() - contentTop - metrics.buttonHintsHeight - metrics.verticalSpacing * 2;

  if (!isDownloading) {
    if (books.empty()) {
      renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, contentTop + 20, "No books found");
    } else {
      GUI.drawList(
          renderer, Rect{0, contentTop, renderer.getScreenWidth(), contentHeight}, books.size(), selectorIndex,
          [this](int index) {
            static char buffer[128];
            String path = getLocalPath(books[index].title);
            String idPath = path + ".id";
            bool hasUUID = SdMan.exists(idPath.c_str());
            bool hasBook = SdMan.exists(path.c_str());
            const char* prefix = "";
            if (hasBook && hasUUID) prefix = "+ ";
            else if (hasBook) prefix = "* ";
            snprintf(buffer, sizeof(buffer), "%s%s - %s", prefix, books[index].title, books[index].author);
            return (const char*)buffer;
          },
          nullptr, nullptr, nullptr);
    }
  }

  if (isDownloading || statusMessage.length() > 0) {
    int boxH = 190;
    int boxY = ((renderer.getScreenHeight() - boxH) / 2) + 30;
    renderer.fillRect(0, boxY, renderer.getScreenWidth(), boxH, 0);
    renderer.drawRect(0, boxY, renderer.getScreenWidth(), boxH, 1);
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 40, statusMessage.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 80, detailsMessage.c_str());
    if (!isDownloading) renderer.drawCenteredText(SMALL_FONT_ID, boxY + 120, "Press any key to continue");
  } else {
    const auto labels = mappedInput.mapLabels("Exit", "Store", "Logout", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}