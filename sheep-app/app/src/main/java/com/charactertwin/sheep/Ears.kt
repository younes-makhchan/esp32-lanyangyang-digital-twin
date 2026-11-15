package com.charactertwin.sheep

import android.annotation.SuppressLint
import android.content.Context
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.k2fsa.sherpa.onnx.EndpointConfig
import com.k2fsa.sherpa.onnx.EndpointRule
import com.k2fsa.sherpa.onnx.FeatureConfig
import com.k2fsa.sherpa.onnx.OnlineModelConfig
import com.k2fsa.sherpa.onnx.OnlineRecognizer
import com.k2fsa.sherpa.onnx.OnlineRecognizerConfig
import com.k2fsa.sherpa.onnx.OnlineTransducerModelConfig
import java.io.File

/**
 * Hearing, offline: sherpa-onnx streaming Chinese + English recognition on the phone (no Google,
 * no internet). The model lives in the app's files/models/asr (pushed with adb, see README).
 * One question at a time: start(), the words come in (onPartial), and a pause of 0.8 s after
 * speech, or finish(), ends it (onFinal). Callbacks arrive on the main thread.
 * The sound comes from the phone's microphone (start()) or from somewhere else, such as the
 * sheep's own microphone (startFrom(SheepMic)).
 */
class Ears(
    private val context: Context,
    private val onPartial: (String) -> Unit,
    private val onFinal: (String) -> Unit,
    private val onFail: (String) -> Unit,
) {
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var recognizer: OnlineRecognizer? = null
    @Volatile private var loading = false
    @Volatile private var running = false
    @Volatile private var finishing = false
    private var thread: Thread? = null

    /** Where the sound comes from: 16 kHz mono chunks. */
    interface Source {
        fun open(): Boolean
        /** The next chunk (empty: nothing yet), or null when the sound has ended. */
        fun next(): ShortArray?
        fun close()
    }

    val modelDir get() = File(context.filesDir, "models/asr")

    /** The model files are on the phone. */
    val available get() = File(modelDir, "encoder.int8.onnx").exists() && File(modelDir, "tokens.txt").exists()

    /** Loads the model in the background (a few seconds: the encoder is 155 MB). */
    fun load(onReady: (Boolean) -> Unit = {}) {
        if (recognizer != null || loading || !available) { main.post { onReady(recognizer != null) }; return }
        loading = true
        Thread({
            val t0 = System.currentTimeMillis()
            val r = try { OnlineRecognizer(config = config()) } catch (e: Throwable) {
                Log.e(TAG, "model load failed", e); null
            }
            recognizer = r
            loading = false
            Log.i(TAG, "model ${if (r != null) "ready" else "FAILED"} in ${System.currentTimeMillis() - t0} ms")
            main.post { onReady(r != null) }
        }, "ears-load").start()
    }

    /** Listens with the phone's own microphone. */
    fun start() = startFrom(null)

    /** Listens to [source] (null: the phone's microphone). */
    fun startFrom(source: Source?) {
        stop()
        val r = recognizer
        if (r == null) {
            onFail(if (available) "懒羊羊的耳朵还在准备…再按一下" else "手机里没有语音模型 (files/models/asr)")
            if (available) load()
            return
        }
        running = true
        finishing = false
        thread = Thread({ listen(r, source ?: PhoneMic()) }, "ears").apply { start() }
    }

    /** Done talking: what was heard so far arrives in onFinal. */
    fun finish() { finishing = true }

    /** Stop and forget (no result). */
    fun stop() {
        running = false
        thread?.join(1500)
        thread = null
    }

    /** The phone's microphone. */
    private class PhoneMic : Source {
        private var mic: AudioRecord? = null
        private val pcm = ShortArray(CHUNK)

        @SuppressLint("MissingPermission")
        override fun open(): Boolean {
            val minBuf = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
            val m = AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, RATE,
                AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, maxOf(minBuf, CHUNK * 4))
            if (m.state != AudioRecord.STATE_INITIALIZED) { m.release(); return false }
            m.startRecording()
            mic = m
            return true
        }

        override fun next(): ShortArray? {
            val n = mic?.read(pcm, 0, pcm.size) ?: return null
            if (n < 0) throw IllegalStateException("microphone error $n")
            return pcm.copyOf(n)
        }

        override fun close() {
            val m = mic ?: return
            mic = null
            try { m.stop() } catch (_: Exception) {}
            m.release()
        }
    }

    private fun listen(r: OnlineRecognizer, src: Source) {
        if (!src.open()) {
            running = false
            main.post { onFail("麦克风用不了（别的应用在用？）") }
            return
        }
        val stream = r.createStream()
        var last = ""
        var result: String? = null                         // null = stopped without a result
        try {
            while (running) {
                val pcm = src.next()
                if (pcm == null) finishing = true          // the sound ended (the sheep stopped recording)
                else if (pcm.isEmpty()) { if (!finishing) continue }
                else stream.acceptWaveform(FloatArray(pcm.size) { pcm[it] / 32768f }, RATE)
                while (r.isReady(stream)) r.decode(stream)
                val text = r.getResult(stream).text.trim()
                if (text != last) {
                    last = text
                    if (text.isNotEmpty()) main.post { if (running) onPartial(text) }
                }
                if (r.isEndpoint(stream) || finishing) {
                    if (finishing) {                       // the button: take the end of the sentence too
                        stream.inputFinished()
                        while (r.isReady(stream)) r.decode(stream)
                    }
                    result = r.getResult(stream).text.trim()
                    break
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "listen: ${e.message}")
            main.post { onFail("听的时候出错了：${e.message}") }
        } finally {
            src.close()
            stream.release()
        }
        val heard = result
        if (heard != null && running) {
            running = false
            main.post { onFinal(heard) }
        }
    }

    private fun config() = OnlineRecognizerConfig(
        featConfig = FeatureConfig(sampleRate = RATE, featureDim = 80),
        modelConfig = OnlineModelConfig(
            transducer = OnlineTransducerModelConfig(
                encoder = File(modelDir, "encoder.int8.onnx").path,
                decoder = File(modelDir, "decoder.onnx").path,
                joiner = File(modelDir, "joiner.int8.onnx").path,
            ),
            tokens = File(modelDir, "tokens.txt").path,
            numThreads = 4,
            provider = "cpu",
        ),
        endpointConfig = EndpointConfig(
            rule1 = EndpointRule(false, 6.0f, 0.0f),     // nothing said for 6 s: give up (empty)
            rule2 = EndpointRule(true, 0.8f, 0.0f),      // 0.8 s pause after speech: the question is done
            rule3 = EndpointRule(false, 0.0f, 15.0f),    // at most 15 s
        ),
        enableEndpoint = true,
        decodingMethod = "greedy_search",
    )

    companion object {
        private const val TAG = "Ears"
        const val RATE = 16000
        private const val CHUNK = 1600                 // 100 ms
    }
}
