package com.charactertwin.sheep

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.min
import kotlin.math.sqrt

/**
 * The cake story (cake mode, for a video): he talks to himself, nobody talks to him. His own voice, made
 * once with ElevenLabs by scripts/story_voice.py (res/raw/story_*.pcm, 16-bit mono 24 kHz), plays on the
 * phone's loud speaker (media), with his mouth following the loudness on the board ("loud").
 *
 *   opening cake mode (or volume-down, again from the start): 1 "今天天气真好呀！" (happy), 2 "…好饿呀…"
 *   (hungry: licks his lips, then the "hungry" move), 3 "要是天上掉下来一块青草蛋糕就好了…"
 *   the cake is sent: what is playing stops; the board plays the story cake scene (link "cake": 2), timed
 *   to story_cake.pcm, which starts at once: 4 "哇！真的掉下来啦！谢谢你！" when he catches it, he eats
 *   (chewing, no words), 5 "嗯……太好吃啦！我好开心呀！" while he licks; laughing when the scene ends
 */
class CakeStory(private val ctx: Context, private val link: SheepLink) {

    companion object {
        private const val RATE = 24000
        private const val CHUNK = RATE / 25          // 40 ms: one loudness step for the mouth
        private val LINES = intArrayOf(R.raw.story_1, R.raw.story_2, R.raw.story_3, R.raw.story_cake)
        private const val CAKE = 3                   // LINES[3]: everything after the cake is sent
    }

    @Volatile private var gen = 0                    // a new start / cake / stop cancels what runs
    private val pcm = HashMap<Int, ShortArray>()

    /** Cake mode opened / volume-down: lines 1-3 (after a moment to settle), then he waits for the cake. */
    fun start() = run { g ->
        pause(g, 700) && say(g, 0, "happy") && pause(g, 500) && say(g, 1, "hungry", 1250L to { link.act("hungry") }) && pause(g, 400) && say(g, 2, null)
    }

    /** The cake left the phone: stop talking, the board's story scene and his voice start together. */
    fun cakeSent() = run { g ->
        link.send(org.json.JSONObject().put("cake", 2))
        say(g, CAKE, null, CakeStoryTimes.END_MS to { link.feel("laughing") })
    }

    fun stop() { gen++ }

    private fun run(script: (Int) -> Boolean) {
        val g = ++gen
        Thread({ runCatching { script(g) } }, "cake-story").start()
    }

    private fun pause(g: Int, ms: Long): Boolean {
        val end = System.currentTimeMillis() + ms
        while (System.currentTimeMillis() < end) {
            if (g != gen) return false
            Thread.sleep(min(20L, end - System.currentTimeMillis()).coerceAtLeast(1))
        }
        return g == gen
    }

    private fun line(i: Int): ShortArray = synchronized(pcm) {
        pcm.getOrPut(i) {
            val bytes = ctx.resources.openRawResource(LINES[i]).use { it.readBytes() }
            ShortArray(bytes.size / 2).also { ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(it) }
        }
    }

    private fun head(t: AudioTrack) = t.playbackHeadPosition

    /** One line on the loud speaker; his mouth follows it. False when it was cut off. */
    /** [later]: something for the board when the line has played that long (ms), e.g. a move. */
    private fun say(g: Int, i: Int, feel: String?, later: Pair<Long, () -> Unit>? = null): Boolean {
        if (g != gen) return false
        val s = line(i)
        val loud = FloatArray((s.size + CHUNK - 1) / CHUNK) { c ->
            var sum = 0.0
            val from = c * CHUNK; val to = min(s.size, from + CHUNK)
            for (k in from until to) sum += s[k].toDouble() * s[k]
            (sqrt(sum / (to - from)) / 32768.0 * 5.0).toFloat().coerceIn(0f, 1f)   // as chunk_loudness() in voice.cpp
        }
        val track = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)                 // the big speaker, media volume
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
            .setAudioFormat(AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setTransferMode(AudioTrack.MODE_STREAM)
            .setBufferSizeInBytes(RATE / 5 * 2)                       // 0.2 s: the mouth stays close to the sound
            .build()
        try {
            feel?.let { link.feel(it) }
            link.state("talk")
            track.play()
            Thread({ runCatching { track.write(s, 0, s.size) } }, "cake-story-audio").start()   // blocks until written
            var laterDone = later == null
            while (g == gen) {
                if (!laterDone && head(track) * 1000L / RATE >= later!!.first) { later.second(); laterDone = true }
                val head = head(track)
                if (head >= s.size) break
                link.send(org.json.JSONObject().put("loud", Math.round(loud[min(loud.size - 1, head / CHUNK)] * 100) / 100.0))
                Thread.sleep(40)
            }
            return g == gen
        } finally {
            runCatching { track.stop() }
            track.release()
            link.send(org.json.JSONObject().put("loud", 0.0))
            link.state("idle")
        }
    }
}
