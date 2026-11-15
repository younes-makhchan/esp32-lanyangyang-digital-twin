package com.charactertwin.sheep

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** 16-bit PCM helpers: the sheep's speaker and ears both work at 16 kHz mono. */
object Pcm {
    const val RATE = 16000

    class Wav(val rate: Int, val channels: Int, val samples: ShortArray)

    /** A RIFF/WAVE file with 16-bit PCM, or null. */
    fun parseWav(b: ByteArray): Wav? {
        if (b.size < 12 || String(b, 0, 4, Charsets.US_ASCII) != "RIFF" || String(b, 8, 4, Charsets.US_ASCII) != "WAVE") return null
        val buf = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN)
        var p = 12
        var rate = 0
        var ch = 0
        var bits = 0
        while (p + 8 <= b.size) {
            val id = String(b, p, 4, Charsets.US_ASCII)
            val len = buf.getInt(p + 4)
            val body = p + 8
            if (id == "fmt " && len >= 16) {
                if (buf.getShort(body).toInt() != 1) return null      // not plain PCM
                ch = buf.getShort(body + 2).toInt()
                rate = buf.getInt(body + 4)
                bits = buf.getShort(body + 14).toInt()
            } else if (id == "data") {
                if (rate <= 0 || ch <= 0 || bits != 16) return null
                // engines that stream the file write 0 or -1 as the length: take what is there
                val n = if (len <= 0 || body + len > b.size) b.size - body else len
                return Wav(rate, ch, fromBytes(b, body, n))
            }
            if (len < 0) return null
            p = body + len + (len and 1)
        }
        return null
    }

    fun fromBytes(b: ByteArray, off: Int = 0, len: Int = b.size): ShortArray {
        val out = ShortArray(len / 2)
        ByteBuffer.wrap(b, off, out.size * 2).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(out)
        return out
    }

    fun toBytes(s: ShortArray, off: Int = 0, n: Int = s.size - off): ByteArray {
        val bb = ByteBuffer.allocate(n * 2).order(ByteOrder.LITTLE_ENDIAN)
        bb.asShortBuffer().put(s, off, n)
        return bb.array()
    }

    /** Interleaved channels -> mono (the average). */
    fun mono(s: ShortArray, channels: Int): ShortArray {
        if (channels <= 1) return s
        return ShortArray(s.size / channels) { i ->
            var sum = 0
            for (c in 0 until channels) sum += s[i * channels + c]
            (sum / channels).toShort()
        }
    }

    /**
     * Sample-rate change for speech. Down by a whole factor (48 k -> 16 k): the average of each group
     * (a simple low-pass, enough for speech recognition and a small speaker). Otherwise linear, with the
     * same averaging first when going down.
     */
    fun resample(s: ShortArray, from: Int, to: Int): ShortArray {
        if (from == to || s.isEmpty()) return s
        if (from > to && from % to == 0) {
            val k = from / to
            return ShortArray(s.size / k) { i ->
                var sum = 0
                for (j in 0 until k) sum += s[i * k + j]
                (sum / k).toShort()
            }
        }
        var x = s
        var rate = from
        if (from > to) {
            val k = from / to                               // e.g. 22050 -> 16000: k = 1, nothing to average
            if (k > 1) { x = resample(s.copyOf(s.size - s.size % k), from, from / k); rate = from / k }
        }
        val n = (x.size.toLong() * to / rate).toInt()
        val step = rate.toDouble() / to
        return ShortArray(n) { i ->
            val t = i * step
            val a = t.toInt()
            val f = t - a
            val s0 = x[a.coerceAtMost(x.size - 1)]
            val s1 = x[(a + 1).coerceAtMost(x.size - 1)]
            (s0 + (s1 - s0) * f).toInt().toShort()
        }
    }
}
