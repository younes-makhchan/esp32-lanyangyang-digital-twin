package com.charactertwin.sheep

import android.content.Context
import android.os.Bundle
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import android.util.Log
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger

/**
 * 懒羊羊's voice: the phone's text-to-speech in Chinese. Sentences are queued as they arrive;
 * onTalk fires when the voice starts, onWord for each word the engine reports (not all engines
 * do: the sheep then moves its mouth by itself), onQuiet when the last queued sentence is done
 * and finish() was called. Each sentence's cues (feelings, scenes: Brain.Cue) fire when the voice
 * reaches them: onRangeStart tells where it is; engines that do not report words fire them all at
 * the sentence start. Callbacks run on the TTS thread.
 */
class Mouth(
    context: Context,
    private val onTalk: () -> Unit,
    private val onWord: () -> Unit,
    private val onQuiet: () -> Unit,
    private val onCue: (Brain.Cue) -> Unit,
) : Voice {
    private val cues = ConcurrentHashMap<String, MutableList<Pair<Int, Brain.Cue>>>()
    private var ready = false
    private val pending = AtomicInteger(0)
    @Volatile private var finished = true
    @Volatile private var talking = false
    private var nextId = 0

    private val tts: TextToSpeech = TextToSpeech(context) { status ->
        ready = status == TextToSpeech.SUCCESS
        if (ready) setup() else Log.w(TAG, "TTS init failed ($status)")
    }

    override val ok get() = ready

    private fun setup() {
        val r = tts.setLanguage(Locale.SIMPLIFIED_CHINESE)
        if (r == TextToSpeech.LANG_MISSING_DATA || r == TextToSpeech.LANG_NOT_SUPPORTED) Log.w(TAG, "no Chinese voice ($r)")
        tts.setPitch(1.35f)                 // a little sheep, not a grown-up
        tts.setSpeechRate(0.95f)
        tts.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
            override fun onStart(id: String?) {
                if (!talking) { talking = true; onTalk() }
                fire(id, 0)
            }
            override fun onRangeStart(id: String?, start: Int, end: Int, frame: Int) {
                fire(id, start)
                onWord()
            }
            override fun onDone(id: String?) { fire(id, Int.MAX_VALUE); done() }
            @Deprecated("Deprecated in Java")
            override fun onError(id: String?) { fire(id, Int.MAX_VALUE); done() }
            override fun onError(id: String?, errorCode: Int) { fire(id, Int.MAX_VALUE); done() }
            override fun onStop(id: String?, interrupted: Boolean) {}
        })
    }

    /** A new reply begins: sentences follow with say(), then finish(). */
    override fun begin() { finished = false }

    override fun say(text: String, sentenceCues: List<Pair<Int, Brain.Cue>>) {
        if (!ready) return
        val id = "u${nextId++}"
        if (sentenceCues.isNotEmpty()) cues[id] = sentenceCues.sortedBy { it.first }.toMutableList()
        if (text.isBlank()) {                       // only tags: act them now
            cues.remove(id)?.forEach { onCue(it.second) }
            return
        }
        pending.incrementAndGet()
        tts.speak(text, TextToSpeech.QUEUE_ADD, Bundle(), id)
    }

    /** Fires the cues of utterance [id] that stand at or before character [upTo]. */
    private fun fire(id: String?, upTo: Int) {
        val list = cues[id ?: return] ?: return
        val due = synchronized(list) {
            val d = list.filter { it.first <= upTo }
            list.removeAll(d)
            d
        }
        if (list.isEmpty()) cues.remove(id)
        due.forEach { onCue(it.second) }
    }

    /** No more sentences for this reply: onQuiet when the voice has said them all. */
    override fun finish() {
        finished = true
        if (pending.get() == 0) quiet()
    }

    /** Stop talking right now (the child wants to speak). */
    override fun stop() {
        pending.set(0)
        cues.clear()
        finished = true
        talking = false
        if (ready) tts.stop()
    }

    fun shutdown() = tts.shutdown()

    private fun done() {
        if (pending.decrementAndGet() <= 0) {
            pending.set(0)
            if (finished) quiet()
        }
    }

    private fun quiet() {
        talking = false
        onQuiet()
    }

    companion object { private const val TAG = "Mouth" }
}
