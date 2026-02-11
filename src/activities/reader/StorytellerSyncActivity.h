#pragma once

#include <memory>
#include <string>
#include <functional>
#include <Epub.h>
#include "../ActivityWithSubactivity.h"

class StorytellerSyncActivity : public ActivityWithSubactivity {
public:
    using OnSyncComplete = std::function<void(int spineIndex, float progress)>;
    using OnCancel = std::function<void()>;

    StorytellerSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                            std::shared_ptr<Epub> epub, std::string epubPath,
                            int currentSpineIndex, int currentPage, int totalPagesInSpine,
                            OnCancel onCancel, OnSyncComplete onSyncComplete)
        : ActivityWithSubactivity("StorytellerSync", renderer, mappedInput),
          epub(epub),
          epubPath(epubPath),
          currentSpineIndex(currentSpineIndex),
          currentPage(currentPage),
          totalPagesInSpine(totalPagesInSpine),
          onCancel(onCancel),
          onSyncComplete(onSyncComplete) {}

    void onEnter() override;
    void onExit() override;
    void loop() override;

private:
    enum class SyncState {
        CONNECTING,
        SYNCING,
        SHOWING_RESULT,
        UPLOADING,
        UPLOAD_COMPLETE,
        SYNC_FAILED,
        NO_CREDENTIALS,
        NO_REMOTE_PROGRESS
    };

    // Core Data
    std::shared_ptr<Epub> epub;
    std::string epubPath;
    int currentSpineIndex;
    int currentPage;
    int totalPagesInSpine;
    
    // Callbacks
    OnCancel onCancel;
    OnSyncComplete onSyncComplete;

    // RTOS Handles
    SemaphoreHandle_t renderingMutex = nullptr;
    TaskHandle_t displayTaskHandle = nullptr;

    // Sync State
    SyncState state = SyncState::CONNECTING;
    bool updateRequired = true;
    String statusMessage = "";

    // Progress Data
    float localPercent = 0.0f;
    float localChapterPercent = 0.0f;
    float serverPercent = 0.0f;
    float serverChapterPercent = 0.0f;
    String serverHref = "";
    String cachedUUID = "";

    // UI State
    int selectedOption = 0;
    bool showDebugInfo = false;

    // Internal Methods
    static void taskTrampoline(void* param);
    void displayTaskLoop();
    void startSync();
    void performSync();
    void performUpload();
    void onWifiSelectionComplete(const bool connected);
    void render();
};