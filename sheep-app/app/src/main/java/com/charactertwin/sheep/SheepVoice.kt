package com.charactertwin.sheep

import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/**
 * 懒羊羊's own speaker (the Yoke Voice module, src/voice.h): the agent's voice, 16 kHz PCM, is
 * streamed to the sheep as it arrives; he plays it and moves his mouth with its loudness.
 *
 * Every reply has an epoch: begin() sends 'B', pcm() the sound, finish() 'F'; the sheep reports
 * 'T' (playing) and 'D' (said to the end). stop() hushes the reply on the sheep at once (over the
 * JSON link, which never waits behind audio).
 */
class SheepVoice(
    private val audio: SheepAudio,
    private val link: SheepLink,
    private val onTalk: () -> Unit,
    private val onQuiet: () -> Unit,
) : PcmOut {
    private val epoch = AtomicInteger(0)
    @Volatile private var finished = true
    private val sender = Executors.newSingleThreadExecutor()

    /** The sheep's speaker is there. */
    override val ok get() = audio.ready

    override fun begin() {
        val e = epoch.incrementAndGet()
        finished = false
        sender.execute { if (e == epoch.get()) audio.send16('B', e) }
    }

    override fun pcm(chunk: ShortArray) {
        val e = epoch.get()
        sender.execute { if (e == epoch.get()) stream(e, chunk) }
    }

    override fun finish() {
        val e = epoch.get()
        finished = true
        sender.execute { if (e == epoch.get()) audio.send('F') }
    }

    override fun stop() {
        val e = epoch.getAndIncrement()               // whatever is queued for it is dropped here...
        finished = true
        if (e > 0) link.hush(e)                       // ...and on the sheep
    }

    /** Plays ready-made 16 kHz mono sound from the sheep's speaker (the voice test). */
    fun playPcm(pcm: ShortArray) {
        begin()
        pcm(pcm)
        finish()
    }

    fun shutdown() = sender.shutdownNow()

    // ------------------------------------------------------------------ what the sheep reports

    fun playStarted(e: Int) { if (e == (epoch.get() and 0xffff)) onTalk() }

    fun playDone(e: Int) { if (e == (epoch.get() and 0xffff) && finished) onQuiet() }

    /** The sheep went away mid-reply: don't wait for it. */
    fun lost() {
        if (!finished) {
            finished = true
            onQuiet()
        }
    }

    /** Sends sound in frames; blocks while the sheep's buffer is full. */
    private fun stream(e: Int, pcm: ShortArray) {
        var p = 0
        while (p < pcm.size) {
            if (e != epoch.get()) return
            val n = minOf(CHUNK, pcm.size - p)
            if (!audio.send('P', Pcm.toBytes(pcm, p, n))) return
            p += n
        }
    }

    companion object {
        private const val CHUNK = 1024                 // samples per frame (64 ms)
    }
}
