package com.charactertwin.sheep

import android.content.Context
import android.os.Bundle
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/**
 * 懒羊羊's voice from his own speaker (the Yoke Voice module, src/voice.h). Each sentence is turned
 * into 16 kHz PCM on the phone (ElevenLabs when ELEVENLABS_API_KEY and ELEVENLABS_VOICE_ID are
 * set in include/secrets.h, otherwise the phone's text-to-speech written to a file) and streamed
 * to the sheep, which plays it and moves his mouth with its loudness.
 *
 * The next sentence is made while the current one is sent. Each cue (a feeling, a scene) becomes a
 * mark at its place in the audio: the sheep reports when the speaker gets there and the cue fires
 * then. Every reply has an epoch; stop() hushes it on the sheep at once (over the JSON link, which
 * never waits behind audio).
 */
class SheepVoice(
    private val context: Context,
    private val audio: SheepAudio,
    private val link: SheepLink,
    private val onTalk: () -> Unit,
    private val onQuiet: () -> Unit,
    private val onCue: (Brain.Cue) -> Unit,
) : Voice {
    private val epoch = AtomicInteger(0)
    @Volatile private var finished = true
    private val marks = ConcurrentHashMap<Int, Brain.Cue>()
    private val nextMark = AtomicInteger(1)
    private val synth = Executors.newSingleThreadExecutor()
    private val sender = Executors.newSingleThreadExecutor()

    private val elevenKey = Secrets.ELEVENLABS_API_KEY
    private val elevenVoice = Secrets.ELEVENLABS_VOICE_ID
    private val eleven get() = elevenKey.isNotBlank() && elevenVoice.isNotBlank()

    @Volatile private var ttsReady = false
    private val waits = ConcurrentHashMap<String, CountDownLatch>()
    private val tts: TextToSpeech = TextToSpeech(context) { status -> setupTts(status) }

    private fun setupTts(status: Int) {
        ttsReady = status == TextToSpeech.SUCCESS
        if (ttsReady) {
            tts.setLanguage(Locale.SIMPLIFIED_CHINESE)
            tts.setPitch(1.35f)                     // the same little sheep as on the phone's speaker
            tts.setSpeechRate(0.95f)
            tts.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
                override fun onStart(id: String?) {}
                override fun onDone(id: String?) { waits.remove(id)?.countDown() }
                @Deprecated("Deprecated in Java")
                override fun onError(id: String?) { waits.remove(id)?.countDown() }
                override fun onError(id: String?, errorCode: Int) { waits.remove(id)?.countDown() }
            })
        }
    }

    /** The sheep's speaker is there and something can make the sound. */
    override val ok get() = audio.ready && (eleven || ttsReady)

    // ------------------------------------------------------------------ Voice

    override fun begin() {
        val e = epoch.incrementAndGet()
        finished = false
        sender.execute { if (e == epoch.get()) audio.send16('B', e) }
    }

    override fun say(text: String, sentenceCues: List<Pair<Int, Brain.Cue>>) {
        val e = epoch.get()
        if (text.isBlank()) {                         // only tags: act them now
            sentenceCues.forEach { onCue(it.second) }
            return
        }
        val pcm: Future<ShortArray?> = synth.submit<ShortArray?> { if (e == epoch.get()) make(text) else null }
        sender.execute {
            if (e != epoch.get()) return@execute
            val s = try { pcm.get(20, TimeUnit.SECONDS) } catch (ex: Exception) { null }
            if (e != epoch.get()) return@execute
            stream(e, s ?: ShortArray(0), text.length, sentenceCues)
        }
    }

    override fun finish() {
        val e = epoch.get()
        finished = true
        sender.execute { if (e == epoch.get()) audio.send('F') }
    }

    override fun stop() {
        val e = epoch.getAndIncrement()               // whatever is queued for it is dropped here...
        finished = true
        marks.clear()
        if (e > 0) link.hush(e)                       // ...and on the sheep
    }

    /** Plays ready-made 16 kHz mono sound from the sheep's speaker (the voice test). */
    fun playPcm(pcm: ShortArray) {
        begin()
        val e = epoch.get()
        sender.execute { if (e == epoch.get()) stream(e, pcm, 0, emptyList()) }
        finish()
    }

    fun shutdown() {
        synth.shutdownNow()
        sender.shutdownNow()
        tts.shutdown()
    }

    // ------------------------------------------------------------------ what the sheep reports

    fun playStarted(e: Int) { if (e == (epoch.get() and 0xffff)) onTalk() }

    fun markReached(id: Int) { marks.remove(id)?.let(onCue) }

    fun playDone(e: Int) { if (e == (epoch.get() and 0xffff) && finished) onQuiet() }

    /** The sheep went away mid-reply: don't wait for it. */
    fun lost() {
        if (!finished) {
            marks.values.forEach(onCue)
            marks.clear()
            finished = true
            onQuiet()
        }
    }

    // ------------------------------------------------------------------ sound

    /** Sends one sentence with its marks in place; blocks while the sheep's buffer is full. */
    private fun stream(e: Int, pcm: ShortArray, chars: Int, cues: List<Pair<Int, Brain.Cue>>) {
        val at = cues.sortedBy { it.first }.map { (off, cue) ->
            val id = nextMark.getAndIncrement() and 0xffff
            marks[id] = cue
            val pos = if (chars <= 0) 0 else (pcm.size.toLong() * off.coerceIn(0, chars) / chars).toInt()
            pos to id
        }
        var next = 0
        var p = 0
        while (p < pcm.size || next < at.size) {
            if (e != epoch.get()) return
            while (next < at.size && at[next].first <= p) audio.send16('M', at[next++].second)
            if (p >= pcm.size) break
            val end = minOf(pcm.size, p + CHUNK, if (next < at.size) maxOf(at[next].first, p + 1) else Int.MAX_VALUE)
            val b = Pcm.toBytes(pcm, p, end - p)
            if (!audio.send('P', b)) return
            p = end
        }
        while (next < at.size) audio.send16('M', at[next++].second)
    }

    /** 16 kHz mono PCM for one sentence, or null. */
    private fun make(text: String): ShortArray? {
        if (eleven) elevenLabs(text)?.let { return it }
        return if (ttsReady) phoneTts(text) else null
    }

    private fun elevenLabs(text: String): ShortArray? {
        val t0 = System.currentTimeMillis()
        return try {
            val c = URL("https://api.elevenlabs.io/v1/text-to-speech/$elevenVoice?output_format=pcm_16000")
                .openConnection() as HttpURLConnection
            c.requestMethod = "POST"
            c.connectTimeout = 8000
            c.readTimeout = 15000
            c.doOutput = true
            c.setRequestProperty("xi-api-key", elevenKey)
            c.setRequestProperty("Content-Type", "application/json")
            c.outputStream.use {
                it.write(JSONObject().put("text", text).put("model_id", ELEVEN_MODEL).toString().toByteArray())
            }
            if (c.responseCode != 200) {
                val err = c.errorStream?.bufferedReader()?.readText()?.take(200)
                Log.w(TAG, "ElevenLabs ${c.responseCode}: $err")
                null
            } else {
                val b = c.inputStream.use { it.readBytes() }
                Log.i(TAG, "ElevenLabs ${b.size / 32} ms of voice in ${System.currentTimeMillis() - t0} ms")
                Pcm.fromBytes(b)
            }
        } catch (e: Exception) {
            Log.w(TAG, "ElevenLabs: ${e.message}")
            null
        }
    }

    private fun phoneTts(text: String): ShortArray? {
        val id = "s${System.nanoTime()}"
        val f = File(context.cacheDir, "$id.wav")
        val done = CountDownLatch(1)
        waits[id] = done
        try {
            if (tts.synthesizeToFile(text, Bundle(), f, id) != TextToSpeech.SUCCESS) return null
            if (!done.await(15, TimeUnit.SECONDS)) return null
            val wav = Pcm.parseWav(f.readBytes()) ?: return null
            return Pcm.resample(Pcm.mono(wav.samples, wav.channels), wav.rate, Pcm.RATE)
        } catch (e: Exception) {
            Log.w(TAG, "tts: ${e.message}")
            return null
        } finally {
            waits.remove(id)
            f.delete()
        }
    }

    companion object {
        private const val TAG = "SheepVoice"
        private const val CHUNK = 1024                 // samples per frame (64 ms)
        private const val ELEVEN_MODEL = "eleven_flash_v2_5"   // fast, speaks Chinese
    }
}
