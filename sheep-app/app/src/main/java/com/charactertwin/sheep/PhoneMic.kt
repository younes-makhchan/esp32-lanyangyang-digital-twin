package com.charactertwin.sheep

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder

/**
 * The phone's microphone as a 16 kHz source, 100 ms chunks. Uses the voice-call input, so the
 * phone's own echo cancelling keeps the agent's voice out (when the phone speaker is used).
 */
class PhoneMic : AudioSource {
    private var rec: AudioRecord? = null
    private val buf = ShortArray(CHUNK)

    @SuppressLint("MissingPermission")
    override fun open(): Boolean {
        val min = AudioRecord.getMinBufferSize(Pcm.RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
        val r = AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, Pcm.RATE, AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT, maxOf(min, CHUNK * 4))
        if (r.state != AudioRecord.STATE_INITIALIZED) { r.release(); return false }
        r.startRecording()
        rec = r
        return true
    }

    override fun next(): ShortArray? {
        val r = rec ?: return null
        val n = r.read(buf, 0, buf.size)
        return if (n < 0) null else buf.copyOf(n)
    }

    override fun close() {
        rec?.let { try { it.stop() } catch (_: Exception) {}; it.release() }
        rec = null
    }

    companion object { private const val CHUNK = 1600 }
}
