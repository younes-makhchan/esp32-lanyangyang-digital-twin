#pragma once
// Copy this file to include/secrets.h (git-ignored) and fill in your values.

// The phone's hotspot: the RootMaker joins it and talks to the sheep app on the phone.
#define WIFI_SSID         "your-phone-hotspot"
#define WIFI_PASSWORD     "hotspot-password"

// ElevenLabs agent: the sheep's ears, brain and voice in one (phone app, sheep-app). Make the agent
// in the ElevenLabs dashboard (Agents -> your agent -> its ID, "agent_..."); see README "ElevenLabs agent".
// The API key (Profile -> API keys, needs Conversational AI access) is used for a signed connection,
// so the agent can stay private. Built into the phone app at build time, never into git.
#define ELEVENLABS_AGENT_ID "agent_..."
#define ELEVENLABS_API_KEY  "sk_..."

// Optional: the phone's address when the RootMaker is not on the phone's own hotspot.
// #define PHONE_HOST "192.168.1.20"
