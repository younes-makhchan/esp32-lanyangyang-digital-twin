package com.charactertwin.sheep

import android.media.MediaCodec
import android.media.MediaFormat
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/**
 * The sheep's microphone as an AudioSource: the voice chip sends raw Opus packets (16 kHz mono,
 * 40 ms each); they are decoded here (Android's own Opus decoder) and handed on as
 * 16 kHz PCM. begin() before the sheep starts recording, end() when done listening.
 */
class SheepMic : AudioSource {
    private val queue = LinkedBlockingQueue<ShortArray>()
    @Volatile private var on = false
    private var codec: MediaCodec? = null
    private var outRate = 48000
    private var outChannels = 1
    private var pts = 0L
    private val info = MediaCodec.BufferInfo()

    fun begin() {
        queue.clear()
        on = true
    }

    fun end() {
        on = false
        queue.offer(END)
    }

    /** One packet from the sheep (the audio read thread). */
    fun opus(packet: ByteArray) {
        if (!on) return
        try {
            decode(packet)
        } catch (e: Exception) {
            Log.w(TAG, "opus: ${e.message}")
            release()
        }
    }

    /** The sheep stopped recording by itself. */
    fun recordEnded() { if (on) queue.offer(END) }

    override fun open() = true

    /** Real sound, or silence only for the time really missing (Wi-Fi brings packets in bursts: a fixed
     *  100 ms of silence per wait stretched the child's words). */
    override fun next(): ShortArray? {
        val c = queue.poll(100, TimeUnit.MILLISECONDS)
        val now = System.currentTimeMillis()
        if (c === END) return null
        if (c != null) { heardUntil = maxOf(heardUntil, now) + c.size * 1000L / Pcm.RATE; return c }
        return silenceFor(now)
    }

    private var heardUntil = 0L                 // wall time up to which sound (real or silence) was given

    internal fun silenceFor(now: Long): ShortArray {
        val missing = (now - heardUntil).coerceIn(0, 100)
        if (missing < 20) return NOTHING
        heardUntil = maxOf(heardUntil, now - missing) + missing
        return ShortArray((missing * Pcm.RATE / 1000).toInt())
    }

    override fun close() { on = false }

    private fun decoder(): MediaCodec {
        codec?.let { return it }
        val fmt = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_OPUS, 48000, 1)
        fmt.setByteBuffer("csd-0", opusHead())
        fmt.setByteBuffer("csd-1", long64(0))                     // codec delay, ns
        fmt.setByteBuffer("csd-2", long64(80_000_000))            // seek pre-roll, ns
        val c = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_AUDIO_OPUS)
        c.configure(fmt, null, null, 0)
        c.start()
        codec = c
        pts = 0
        return c
    }

    private fun decode(packet: ByteArray) {
        val c = decoder()
        val i = c.dequeueInputBuffer(20_000)
        if (i >= 0) {
            c.getInputBuffer(i)!!.apply { clear(); put(packet) }
            c.queueInputBuffer(i, 0, packet.size, pts, 0)
            pts += 40_000
        }
        while (true) {
            val o = c.dequeueOutputBuffer(info, 0)
            when {
                o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                    val f = c.outputFormat
                    outRate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                    outChannels = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                    Log.i(TAG, "decoder output $outRate Hz x$outChannels")
                }
                o >= 0 -> {
                    val b = c.getOutputBuffer(o)!!.order(ByteOrder.nativeOrder())
                    b.position(info.offset)
                    val s = ShortArray(info.size / 2)
                    b.asShortBuffer().get(s)
                    c.releaseOutputBuffer(o, false)
                    if (s.isNotEmpty() && on) queue.offer(Pcm.resample(Pcm.mono(s, outChannels), outRate, Pcm.RATE))
                }
                else -> return
            }
        }
    }

    private fun release() {
        try { codec?.stop(); codec?.release() } catch (_: Exception) {}
        codec = null
    }

    companion object {
        private const val TAG = "SheepMic"
        private val END = ShortArray(0)
        private val NOTHING = ShortArray(0)

        /** OpusHead: version 1, mono, no pre-skip, input rate 16 kHz, no gain, mapping family 0. */
        private fun opusHead(): ByteBuffer {
            val b = ByteBuffer.allocate(19).order(ByteOrder.LITTLE_ENDIAN)
            b.put("OpusHead".toByteArray(Charsets.US_ASCII))
            b.put(1).put(1).putShort(0).putInt(16000).putShort(0).put(0)
            b.flip()
            return b
        }

        private fun long64(v: Long): ByteBuffer =
            ByteBuffer.allocate(8).order(ByteOrder.nativeOrder()).putLong(v).also { it.flip() }
    }
}
