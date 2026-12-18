package com.charactertwin.sheep

import kotlin.math.log10
import kotlin.math.sqrt

/**
 * How loud the child is, 0..1, for the sheep to follow while listening (link key "ear", board ch_hear).
 * Measured above the room's own noise (a floor that drops at once and rises slowly), and only while
 * the voice detector says someone is talking. At most one level every 100 ms.
 */
class Ear {
    private var floorDb = 45.0
    private var peak = 0.0
    private var lastSent = 0L
    private var sentSilence = true

    /** One chunk of microphone PCM. Returns the level to send now, or null. */
    fun level(pcm: ShortArray, now: Long, voice: Boolean): Float? {
        var sum = 0.0
        for (s in pcm) sum += s.toDouble() * s
        val db = 20 * log10(sqrt(sum / pcm.size).coerceAtLeast(1.0))
        floorDb = if (db < floorDb) db else floorDb + 0.02            // ~1 dB a second up
        val lvl = if (voice) ((db - floorDb - 6) / 30).coerceIn(0.0, 1.0) else 0.0
        if (lvl > peak) peak = lvl
        if (now - lastSent < 100) return null
        val out = peak
        peak = 0.0
        if (out < 0.05) {                                              // silence: say it once
            if (sentSilence) return null
            sentSilence = true
            lastSent = now
            return 0f
        }
        sentSilence = false
        lastSent = now
        return out.toFloat()
    }
}
