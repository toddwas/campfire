#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../Activity.h"
#include "../StorytellerCommon.h" // Includes StorytellerBook struct

class StorytellerBrowserActivity : public Activity {
 public:
  StorytellerBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                             std::function<void()> onGoHome)
      : Activity("StorytellerBrowser", renderer, mappedInput), onGoHome(onGoHome) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;

 private:
  std::vector<StorytellerBook> books;
  StorytellerBook targetBook;
  int selectorIndex = 0;

  // UI State
  bool updateRequired = true;
  bool isDownloading = false;
  String statusMessage = "";
  String detailsMessage = "";

  // RTOS Handles
  SemaphoreHandle_t renderingMutex = nullptr;
  TaskHandle_t displayTaskHandle = nullptr;
  TaskHandle_t downloadTaskHandle = nullptr;

  // Navigation Callback
  std::function<void()> onGoHome;

  // Core methods
  void loadLibrary();
  void downloadBook(const StorytellerBook& book);
  void performDownload();

  // Task wrappers
  static void taskTrampoline(void* param);
  static void downloadTaskTrampoline(void* param);

  void displayTaskLoop();
  void render() const;
};