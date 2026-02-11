#pragma once

#include <Arduino.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <memory>

struct StorytellerBook {
    char id[40];
    char title[128];
    char author[128];
};

namespace StorytellerUtils {

    inline std::unique_ptr<WiFiClient> createClient(const String& url) {
        if (url.startsWith("https")) {
            std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure());
            client->setInsecure(); // For lan servers
            return client;
        }
        return std::unique_ptr<WiFiClient>(new WiFiClient());
    }

    inline String urlEncode(String str) {
        String encodedString = "";
        char c;
        for (unsigned int i = 0; i < str.length(); i++) {
            c = str.charAt(i);
            if (isalnum(c)) {
                encodedString += c;
            } else {
                char code1 = (c & 0xf) + '0';
                if ((c & 0xf) > 9) code1 = (c & 0xf) - 10 + 'A';
                c = (c >> 4) & 0xf;
                char code0 = c + '0';
                if (c > 9) code0 = c - 10 + 'A';
                encodedString += '%';
                encodedString += code0;
                encodedString += code1;
            }
        }
        return encodedString;
    }
}