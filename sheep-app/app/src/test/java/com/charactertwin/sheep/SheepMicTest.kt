package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Test

/** The sheep's mic fills only the time really missing with silence (Wi-Fi bursts must not stretch speech). */
class SheepMicTest {
    @Test fun silenceOnlyForMissingTime() {
        val m = SheepMic()
        assertEquals(1600, m.silenceFor(10_000).size)      // nothing yet: at most 100 ms
        assertEquals(800, m.silenceFor(10_050).size)       // 50 ms later: 50 ms of silence
        assertEquals(0, m.silenceFor(10_060).size)         // 10 ms: too little, nothing
        assertEquals(480, m.silenceFor(10_080).size)       // the 30 ms since then
    }
}
