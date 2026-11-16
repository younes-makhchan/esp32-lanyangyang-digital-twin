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
    // WiFi and the voice chip start when 开始 is pressed (loop), not at power-on.
}

void loop()
{
    // Physical button: wakes the screen when it is off; on the home page it works like 开始.
    Button_event_t ev = board.rootmaker.btn.update();
    if (ev != BTN_EVENT_NONE && (launcher_sleeping() || launcher_on_home())) {
        if (rootmaker_display_lock(50)) {
            if (launcher_sleeping()) launcher_wake();
            else launcher_start();
            rootmaker_display_unlock();
        }
    }

    // 开始 pressed: start everything once (outside the LVGL lock: WiFi and UART setup take a while)
    static bool started = false;
    if (!started && launcher_take_start()) {
        started = true;
        Serial.println("[main] start: phone link + voice");
        phone_link_start();                             // the phone app: the agent's ears and voice
        voice_start();                                  // the sheep's own microphone and speaker (Yoke Voice)
    }
    delay(20);
}
