package com.charactertwin.sheep

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/**
 * Something that plays streamed 16 kHz mono PCM (the agent's voice): the sheep's own speaker
 * (SheepVoice) or the phone's (PhoneSpeaker). One reply = begin(), pcm() as chunks arrive,
 * finish(); the player calls back when the sound starts and when it has all been played.
 */
interface PcmOut {
    val ok: Boolean
    fun begin()
    fun pcm(chunk: ShortArray)
    fun finish()
    fun stop()
}

/** The phone's speaker, for when the sheep has no Yoke Voice module. */
class PhoneSpeaker(
    private val onTalk: () -> Unit,
    private val onQuiet: () -> Unit,
) : PcmOut {
    private val epoch = AtomicInteger(0)
    private val worker = Executors.newSingleThreadExecutor()
    private var track: AudioTrack? = null
    private var written = 0L
    private var started = false

    override val ok = true

    override fun begin() {
        val e = epoch.incrementAndGet()
        worker.execute {
            if (e != epoch.get()) return@execute
            if (track == null) track = newTrack()
            track?.flush()
            track?.play()
            written = 0
            started = false
        }
    }

    override fun pcm(chunk: ShortArray) {
        val e = epoch.get()
        worker.execute {
            val t = track ?: return@execute
            if (e != epoch.get()) return@execute
            t.write(chunk, 0, chunk.size)                 // blocks while the track's buffer is full
            written += chunk.size
            if (!started) { started = true; onTalk() }
        }
    }

    override fun finish() {
        val e = epoch.get()
        worker.execute {
            val t = track ?: return@execute
            // wait until what was written has been heard
            while (e == epoch.get() && (t.playbackHeadPosition.toLong() and 0xffffffffL) < written) Thread.sleep(20)
            if (e == epoch.get()) onQuiet()
        }
    }

    override fun stop() {
        epoch.incrementAndGet()
        worker.execute { track?.pause(); track?.flush() }
    }

    fun shutdown() {
        stop()
        worker.execute { track?.release(); track = null }
        worker.shutdown()
    }

    private fun newTrack(): AudioTrack {
        val min = AudioTrack.getMinBufferSize(Pcm.RATE, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        return AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)   // the mic's echo cancelling knows it
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
            .setAudioFormat(AudioFormat.Builder()
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(Pcm.RATE)
                .setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setBufferSizeInBytes(maxOf(min, Pcm.RATE))   // 0.5 s
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
    }
}
