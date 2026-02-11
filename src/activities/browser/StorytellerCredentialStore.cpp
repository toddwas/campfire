#include "StorytellerCredentialStore.h"

StorytellerCredentialStore STORYTELLER_STORE;

void StorytellerCredentialStore::begin() {
  // "st" is a short namespace name to avoid length limits (max 15 chars)
  prefs.begin("st", false);
}

bool StorytellerCredentialStore::hasCredentials() {
  if (!prefs.isKey("host")) return false;
  String h = prefs.getString("host", "");
  return h.length() > 0;
}

String StorytellerCredentialStore::getHost() {
  return prefs.getString("host", "");
}

String StorytellerCredentialStore::getUsername() {
  return prefs.getString("user", "");
}

String StorytellerCredentialStore::getPassword() {
  return prefs.getString("pass", "");
}

void StorytellerCredentialStore::setCredentials(String host, String user, String pass) {
  prefs.putString("host", host);
  prefs.putString("user", user);
  prefs.putString("pass", pass);
}

void StorytellerCredentialStore::clear() {
  prefs.clear();
}