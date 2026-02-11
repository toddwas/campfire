#pragma once

#include <Arduino.h>
#include <Preferences.h>

class StorytellerCredentialStore {
 public:
  void begin();
  bool hasCredentials();

  String getHost();
  String getUsername();
  String getPassword();

  void setCredentials(String host, String user, String pass);
  void clear();

 private:
  Preferences prefs;
};

extern StorytellerCredentialStore STORYTELLER_STORE;