#pragma once

#include <string>

// PSN OAuth tokens for Remote Play over the internet (libchiaki's holepunch / PSN connection).
// SetupActivity writes them after the login (PsnLogin.saveTokens); this side refreshes them.
// They live in the app's internal files dir, not next to xrconsole.conf: the refresh token gives
// access to the PSN account.

// curl + OpenSSL inside libchiaki have no CA store on Android. This writes
// <internal_dir>/cacert.pem from the system CA certificates (once per process); curl is built
// with that file as its default CA bundle (CURL_CA_BUNDLE in CMakeLists.txt).
void PrepareCaBundle(const std::string& internal_dir);

bool HasPsnTokens(const std::string& internal_dir);

// Returns an access token that stays valid for a few more minutes, refreshing it (and saving
// the new pair) when needed. Blocking network call; on failure returns "" and sets *error.
std::string FreshPsnAccessToken(const std::string& internal_dir, std::string* error);
