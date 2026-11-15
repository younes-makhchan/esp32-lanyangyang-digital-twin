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
    phone_link_start();                                 // the phone app: ears, brain and voice
    voice_start();                                      // the sheep's own microphone and speaker (Yoke Voice)
}

void loop()
{
    // Physical button: wakes the screen when it is off; otherwise unused for now.
    Button_event_t ev = board.rootmaker.btn.update();
    if (ev != BTN_EVENT_NONE && launcher_sleeping()) {
        if (rootmaker_display_lock(50)) {
            launcher_wake();
            rootmaker_display_unlock();
        }
    }
    delay(20);
}
