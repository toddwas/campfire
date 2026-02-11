#include "StorytellerConnectActivity.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <SDCardManager.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <memory>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "activities/browser/StorytellerBrowserActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

#include "../browser/StorytellerCredentialStore.h"
#include "../StorytellerCommon.h"

void StorytellerConnectActivity::taskTrampoline(void* param) {
  static_cast<StorytellerConnectActivity*>(param)->displayTaskLoop();
}

void StorytellerConnectActivity::loginTaskTrampoline(void* param) {
  vTaskDelay(pdMS_TO_TICKS(1000));
  static_cast<StorytellerConnectActivity*>(param)->performLogin();
  vTaskDelete(NULL);
}

void StorytellerConnectActivity::onEnter() {
  ActivityWithSubactivity::onEnter();
  renderingMutex = xSemaphoreCreateMutex();

  STORYTELLER_STORE.begin();

  xTaskCreate(&StorytellerConnectActivity::taskTrampoline, "DisplayTask", 4096, this, 1, &displayTaskHandle);

  if (!STORYTELLER_STORE.hasCredentials()) {
    startSetupWizard();
    return;
  }

  state = StorytellerState::WIFI_CHECK;
  statusMessage = "Connecting...";
  updateRequired = true;

  if (WiFi.status() != WL_CONNECTED) {
    enterNewActivity(new WifiSelectionActivity(renderer, mappedInput,
                                               [this](const bool connected) {
                                                 onWifiSelectionComplete(connected);
                                               }));
  } else {
    xTaskCreate(&StorytellerConnectActivity::loginTaskTrampoline, "LoginTask", 24576, this, 2, &loginTaskHandle);
  }
}

void StorytellerConnectActivity::startSetupWizard() {
  state = StorytellerState::WIZARD_URL_ENTRY;
  statusMessage = "Setup Wizard";
  updateRequired = true;

  std::string defaultHost = "http";
  if (STORYTELLER_STORE.hasCredentials()) {
    defaultHost = STORYTELLER_STORE.getHost().c_str();
  }

  enterNewActivity(new KeyboardEntryActivity(
      renderer, mappedInput,
      "Server URL", defaultHost, 90, 200, false,
      [this](std::string result) {
        this->tempHost = result;
        this->state = StorytellerState::WIZARD_URL_DONE;
      },
      [this]() { this->onComplete(); }));
}

void StorytellerConnectActivity::askUsername() {
  state = StorytellerState::WIZARD_USER_ENTRY;

  std::string defaultUser = "";
  if (STORYTELLER_STORE.hasCredentials()) {
    defaultUser = STORYTELLER_STORE.getUsername().c_str();
  }

  enterNewActivity(new KeyboardEntryActivity(
      renderer, mappedInput,
      "Username", defaultUser, 90, 100, false,
      [this](std::string result) {
        this->tempUser = result;
        this->state = StorytellerState::WIZARD_USER_DONE;
      },
      [this]() { this->startSetupWizard(); }));
}

void StorytellerConnectActivity::askPassword() {
  state = StorytellerState::WIZARD_PASS_ENTRY;
  enterNewActivity(new KeyboardEntryActivity(
      renderer, mappedInput,
      "Password", "", 90, 100, true,
      [this](std::string result) {
        this->tempPass = result;
        this->state = StorytellerState::WIZARD_PASS_DONE;
      },
      [this]() { this->askUsername(); }));
}

void StorytellerConnectActivity::finalizeSetup() {
  STORYTELLER_STORE.setCredentials(
      String(tempHost.c_str()),
      String(tempUser.c_str()),
      String(tempPass.c_str()));

  state = StorytellerState::WIFI_CHECK;
  statusMessage = "Saved! Connecting...";
  updateRequired = true;

  if (WiFi.status() != WL_CONNECTED) {
    enterNewActivity(new WifiSelectionActivity(renderer, mappedInput,
                                               [this](const bool connected) {
                                                 onWifiSelectionComplete(connected);
                                               }));
  } else {
    xTaskCreate(&StorytellerConnectActivity::loginTaskTrampoline, "LoginTask", 24576, this, 2, &loginTaskHandle);
  }
}

void StorytellerConnectActivity::onWifiSelectionComplete(const bool connected) {
  if (!connected) {
    exitActivity();
    onComplete();
    return;
  }
  exitActivity();
  xTaskCreate(&StorytellerConnectActivity::loginTaskTrampoline, "LoginTask", 24576, this, 2, &loginTaskHandle);
}

void StorytellerConnectActivity::onExit() {
  // Ensure background tasks are DEAD before we leave onExit()
  if (loginTaskHandle) {
    vTaskDelete(loginTaskHandle);
    loginTaskHandle = nullptr;
  }

  if (displayTaskHandle) {
    vTaskDelete(displayTaskHandle);
    displayTaskHandle = nullptr;
  }

  vTaskDelay(pdMS_TO_TICKS(100)); // Grace period for scheduler

  if (renderingMutex) {
    vSemaphoreDelete(renderingMutex);
    renderingMutex = nullptr;
  }

  ActivityWithSubactivity::onExit();
}

void StorytellerConnectActivity::onComplete() {
    state = StorytellerState::CLOSING;
    updateRequired = true;
}

void StorytellerConnectActivity::loop() {
  if (state == StorytellerState::CLOSING) {
      // 1. Wipe the screen immediately
      renderer.clearScreen();
      renderer.displayBuffer();

      // 2. Explicitly stop the background task so it can't race
      if (displayTaskHandle) {
          vTaskDelete(displayTaskHandle);
          displayTaskHandle = nullptr;
      }

      // 3. Short cooldown to let hardware finish the clear
      delay(300); 

      // 4. Finally safe to trigger the main menu transition
      if (onGoHome) {
        onGoHome();
      } else {
        exitActivity();
      }
      return; 
  }

  if (subActivity) {
    subActivity->loop();
    if (state == StorytellerState::WIZARD_URL_DONE) { exitActivity(); askUsername(); }
    else if (state == StorytellerState::WIZARD_USER_DONE) { exitActivity(); askPassword(); }
    else if (state == StorytellerState::WIZARD_PASS_DONE) { exitActivity(); finalizeSetup(); }
    return;
  }

  if (state == StorytellerState::ERROR) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      state = StorytellerState::LOGGING_IN;
      statusMessage = "Retrying...";
      detailsMessage = "";
      updateRequired = true;
      xTaskCreate(&StorytellerConnectActivity::loginTaskTrampoline, "LoginTask", 24576, this, 2, &loginTaskHandle);
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      startSetupWizard();
      return;
    }
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    onComplete();
    return;
  }

  if (downloadComplete) {
    downloadComplete = false;
    delay(1500);
    subActivity.reset(new StorytellerBrowserActivity(renderer, mappedInput,
                                                     [this]() {
                                                       this->subActivity.reset();
                                                       this->onComplete();
                                                     }));
    subActivity->onEnter();
  }
}

void StorytellerConnectActivity::performLogin() {
  String host = STORYTELLER_STORE.getHost();
  String username = STORYTELLER_STORE.getUsername();
  String password = STORYTELLER_STORE.getPassword();

  if (!host.startsWith("http://") && !host.startsWith("https://")) {
    host = "http://" + host;
    STORYTELLER_STORE.setCredentials(host, username, password);
  }

  state = StorytellerState::LOGGING_IN;
  statusMessage = "Logging In...";
  updateRequired = true;

  std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
  String url = host + "/api/token";

  HTTPClient http;
  http.begin(*client, url);
  http.setTimeout(10000);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  String body = "username=" + StorytellerUtils::urlEncode(username) + 
                "&password=" + StorytellerUtils::urlEncode(password);

  int httpCode = http.POST(body);
  if (httpCode == 200) {
    JsonDocument doc;
    deserializeJson(doc, http.getString());
    String token = doc["access_token"].as<String>();
    if (token.length() > 0) {
      http.end();
      fetchBooks(token);
      return;
    }
  }

  state = StorytellerState::ERROR;
  if (httpCode == 401) {
    statusMessage = "Auth Failed";
    detailsMessage = "Check User/Pass";
  } else if (httpCode <= 0) {
    statusMessage = "Connection Failed";
    detailsMessage = "Check IP/WiFi";
  } else {
    statusMessage = "Login Failed";
    detailsMessage = "HTTP: " + String(httpCode);
  }

  http.end();
  updateRequired = true;
}

void StorytellerConnectActivity::fetchBooks(String token) {
  state = StorytellerState::FETCHING_BOOKS;
  statusMessage = "Syncing Library...";
  updateRequired = true;

  String host = STORYTELLER_STORE.getHost();
  std::unique_ptr<WiFiClient> client = StorytellerUtils::createClient(host);
  String url = host + "/api/v2/books";

  HTTPClient http;
  http.begin(*client, url);
  http.setTimeout(15000);
  http.addHeader("Authorization", "Bearer " + token);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

  int httpCode = http.GET();
  if (httpCode == 200) {
    const char* filePath = "/storyteller-library.json";
    if (SdMan.exists(filePath)) SdMan.remove(filePath);

    FsFile file;
    if (SdMan.openFileForWrite("Storyteller", filePath, file)) {
      http.writeToStream(&file);
      file.close();
      state = StorytellerState::SUCCESS;
      statusMessage = "Library Synced!";
      downloadComplete = true;
    } else {
      state = StorytellerState::ERROR;
      statusMessage = "SD Error";
      detailsMessage = "Write Failed";
    }
  } else {
    state = StorytellerState::ERROR;
    statusMessage = "Sync Failed";
    detailsMessage = "HTTP: " + String(httpCode);
  }
  http.end();
  updateRequired = true;
}

void StorytellerConnectActivity::displayTaskLoop() {
  while (true) {
    if (updateRequired) {
      updateRequired = false;
      xSemaphoreTake(renderingMutex, portMAX_DELAY);
      render();
      xSemaphoreGive(renderingMutex);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void StorytellerConnectActivity::render() const {
  if (subActivity) return;
  if (state >= StorytellerState::WIZARD_URL_ENTRY && state <= StorytellerState::WIZARD_PASS_DONE) return;

  // Do not render anything if we are currently closing to avoid ghosting
  if (state == StorytellerState::CLOSING) return;

  renderer.clearScreen();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  int centerY = pageHeight / 2;

  renderer.drawCenteredText(UI_12_FONT_ID, 15, "Storyteller Sync", true, EpdFontFamily::BOLD);

  if (state == StorytellerState::SUCCESS) {
    renderer.drawCenteredText(UI_12_FONT_ID, centerY - 30, "[ OK ]", true, EpdFontFamily::BOLD);
  } else if (state == StorytellerState::ERROR) {
    renderer.drawCenteredText(UI_12_FONT_ID, centerY - 30, "[ ! ]", true, EpdFontFamily::BOLD);
  } else {
    renderer.drawCenteredText(UI_12_FONT_ID, centerY - 30, "...", true, EpdFontFamily::BOLD);
  }

  renderer.drawCenteredText(UI_12_FONT_ID, centerY, statusMessage.c_str());
  renderer.drawCenteredText(SMALL_FONT_ID, centerY + 25, detailsMessage.c_str());

  if (state == StorytellerState::ERROR) {
    const auto labels = mappedInput.mapLabels("Exit", "Retry", "", "Edit");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    const auto labels = mappedInput.mapLabels("Exit", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer();
}