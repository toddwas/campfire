#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <functional>
#include <string>

#include "../ActivityWithSubactivity.h"

enum class StorytellerState {
  WIFI_CHECK,
  WIZARD_URL_ENTRY,
  WIZARD_URL_DONE,
  WIZARD_USER_ENTRY,
  WIZARD_USER_DONE,
  WIZARD_PASS_ENTRY,
  WIZARD_PASS_DONE,
  LOGGING_IN,
  FETCHING_BOOKS,
  SUCCESS,
  ERROR,
  CLOSING // <--- This was missing!
};

class StorytellerConnectActivity final : public ActivityWithSubactivity {
 public:
  StorytellerConnectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                             std::function<void()> onGoHome)
      : ActivityWithSubactivity("StorytellerConnect", renderer, mappedInput),
        onGoHome(onGoHome) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render() const;

 private:
  std::function<void()> onGoHome;

  SemaphoreHandle_t renderingMutex = nullptr;
  TaskHandle_t displayTaskHandle = nullptr;
  TaskHandle_t loginTaskHandle = nullptr;
  bool updateRequired = false;

  StorytellerState state = StorytellerState::WIFI_CHECK;

  // Wizard Data
  std::string tempHost;
  std::string tempUser;
  std::string tempPass;

  // UI Messages
  String statusMessage = "";
  String detailsMessage = "";
  bool downloadComplete = false;

  // Helpers
  static void taskTrampoline(void* param);
  static void loginTaskTrampoline(void* param);

  void displayTaskLoop();
  void performLogin();
  void fetchBooks(String token);

  // Wizard Flow
  void startSetupWizard();
  void askUsername();
  void askPassword();
  void finalizeSetup();

  void onWifiSelectionComplete(const bool connected);
  void onComplete();
};