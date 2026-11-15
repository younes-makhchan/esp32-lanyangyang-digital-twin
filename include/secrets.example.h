#pragma once
// Copy this file to include/secrets.h (git-ignored) and fill in your values.

// The phone's hotspot: the RootMaker joins it and talks to the sheep app on the phone.
#define WIFI_SSID         "your-phone-hotspot"
#define WIFI_PASSWORD     "hotspot-password"

// Qwen (DashScope) key: built into the phone app (sheep-app) at build time, never into git.
#define QWEN_API_KEY      "sk-..."

// Optional: ElevenLabs makes the sheep's voice (phone app, played from the sheep's own speaker).
// Without them the phone's own text-to-speech is used. Pick a voice in your ElevenLabs voice library.
// #define ELEVENLABS_API_KEY  "..."
// #define ELEVENLABS_VOICE_ID "..."

// Optional: the phone's address when the RootMaker is not on the phone's own hotspot.
// #define PHONE_HOST "192.168.1.20"
