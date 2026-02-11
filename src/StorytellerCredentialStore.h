#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <string>

class StorytellerCredentialStore {
 private:
  static StorytellerCredentialStore instance;
  Preferences prefs;
  
  String host;
  String username;
  String password;

  // Private constructor for singleton
  StorytellerCredentialStore() = default;

 public:
  // Delete copy constructor and assignment
  StorytellerCredentialStore(const StorytellerCredentialStore&) = delete;
  StorytellerCredentialStore& operator=(const StorytellerCredentialStore&) = delete;

  // Get singleton instance
  static StorytellerCredentialStore& getInstance() { return instance; }

  void begin() {
      prefs.begin("storyteller", false); // Namespace "storyteller", read/write
      host = prefs.getString("host", "");
      username = prefs.getString("user", "");
      password = prefs.getString("pass", "");
  }

  bool hasCredentials() const {
      return host.length() > 0 && username.length() > 0 && password.length() > 0;
  }

  String getHost() const { return host; }
  String getUsername() const { return username; }
  String getPassword() const { return password; }

  void setCredentials(String newHost, String newUser, String newPass) {
      if (newHost.endsWith("/")) newHost = newHost.substring(0, newHost.length() - 1);
      
      host = newHost;
      username = newUser;
      password = newPass;

      prefs.putString("host", host);
      prefs.putString("user", username);
      prefs.putString("pass", password);
  }

  void clear() {
      prefs.clear();
      host = "";
      username = "";
      password = "";
  }
};

// Global accessor shortcut
#define STORYTELLER_STORE StorytellerCredentialStore::getInstance()