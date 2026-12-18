#include <Arduino.h>
#include "Ryzobee.h"
#include "rootmaker_display.h"
#include "launcher.h"
#include "brightness.h"
#include "phone_link.h"
#include "sheep.h"
#include "voice.h"

Ryzobee board(RYZOBEE_ROOTMAKER);

void setup()
{
    Serial.begin(115200);
    Serial0.begin(115200);
    delay(500);
    Serial.println("Starting 3D sheep on Ryzobee RootMaker...");
    Serial0.println("Starting 3D sheep on Ryzobee RootMaker...");
    Serial.printf("[Memory] PSRAM total: %u KB, free: %u KB | Internal SRAM free: %u KB\n",
                  ESP.getPsramSize() / 1024, ESP.getFreePsram() / 1024, ESP.getFreeHeap() / 1024);

    board.rootmaker.begin(true, true, true, true, true);
    if (board.rootmaker.lcd) {
        brightness_set(brightness_load(), false);       // the level the user chose last time
        board.rootmaker.lcd->fillScreen(0x000000);
    }

    rootmaker_display_init();

    if (rootmaker_display_lock(500)) {
        launcher_init();
        sheep_set_tap_handler(phone_link_send_tap);     // a tap on the sheep: "listen to me"
        rootmaker_display_unlock();
    }
    // WiFi (the phone link) and the voice chip start right after power-on (loop): the board joins the
    // hotspot by itself and waits on the home page until 开始 (board) or "Start Lan Yangyang" (app).
}

void loop()
{
    // Physical button (BOOT, GPIO 0): on the home page it works like 开始;
    // with the sheep on screen a short press drops a cake from the sky for him.
    Button_event_t ev = board.rootmaker.btn.update();
    if (ev != BTN_EVENT_NONE && launcher_on_home()) {
        if (rootmaker_display_lock(50)) {
            launcher_start();
            rootmaker_display_unlock();
        }
    } else if (ev == BTN_EVENT_SHORT_PRESS && launcher_on_sheep()) {
        if (rootmaker_display_lock(50)) {
            Serial.println("[main] button: cake!");
            sheep_cake();
            rootmaker_display_unlock();
        }
    }

    // Start the phone link and the voice once, at power-on (outside the LVGL lock: WiFi and UART setup
    // take a while). 开始 on the board, or "Start Lan Yangyang" in the app ({"show":1}), opens the sheep.
    static bool started = false;
    if (!started) {
        started = true;
        Serial.println("[main] start: phone link + voice");
        phone_link_start();                             // the phone app: the agent's ears and voice
        voice_start();                                  // the sheep's own microphone and speaker (Yoke Voice)
    }
    launcher_take_start();                              // (开始 pressed: nothing more to start)
#ifdef SHEEP_AUTOSTART
    // test builds only (speed measurements without the phone): the sheep comes up by itself
    if (launcher_on_home() && millis() > 4000 && rootmaker_display_lock(50)) {
        launcher_start();
        rootmaker_display_unlock();
    }
#endif
    delay(20);
}
