package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class PcmTest {
    private fun wav(rate: Int, ch: Int, samples: ShortArray, dataLen: Int = samples.size * 2): ByteArray {
        val b = ByteBuffer.allocate(44 + samples.size * 2 + 10).order(ByteOrder.LITTLE_ENDIAN)
        b.put("RIFF".toByteArray()).putInt(0).put("WAVE".toByteArray())
        b.put("LIST".toByteArray()).putInt(2).putShort(0)            // a chunk to skip
        b.put("fmt ".toByteArray()).putInt(16).putShort(1).putShort(ch.toShort())
            .putInt(rate).putInt(rate * ch * 2).putShort((ch * 2).toShort()).putShort(16)
        b.put("data".toByteArray()).putInt(dataLen)
        samples.forEach { b.putShort(it) }
        return b.array().copyOf(b.position())
    }

    @Test fun parsesWav() {
        val w = Pcm.parseWav(wav(24000, 1, shortArrayOf(1, -2, 300)))
        assertNotNull(w)
        assertEquals(24000, w!!.rate)
        assertEquals(1, w.channels)
        assertEquals(listOf<Short>(1, -2, 300), w.samples.toList())
    }

    @Test fun streamedWavWithoutLength() {
        val w = Pcm.parseWav(wav(16000, 1, shortArrayOf(5, 6, 7, 8), dataLen = -1))
        assertEquals(4, w!!.samples.size)
    }

    @Test fun rejectsNotWav() = assertNull(Pcm.parseWav("hello world!".toByteArray()))

    @Test fun downByThree() {
        val s = ShortArray(48) { (it / 3 * 100).toShort() }       // groups of three equal values
        val r = Pcm.resample(s, 48000, 16000)
        assertEquals(16, r.size)
        assertEquals(500, r[5].toInt())
    }

    @Test fun oddRate() {
        val s = ShortArray(22050) { 1000 }
        val r = Pcm.resample(s, 22050, 16000)
        assertEquals(16000, r.size)
        assertEquals(1000, r[8000].toInt())
    }

    @Test fun monoAndBytes() {
        val m = Pcm.mono(shortArrayOf(100, 300, -10, 10), 2)
        assertEquals(listOf<Short>(200, 0), m.toList())
        assertEquals(m.toList(), Pcm.fromBytes(Pcm.toBytes(m)).toList())
    }
}
