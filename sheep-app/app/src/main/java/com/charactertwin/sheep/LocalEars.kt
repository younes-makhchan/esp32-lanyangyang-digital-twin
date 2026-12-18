package com.charactertwin.sheep

import android.content.Context
import com.k2fsa.sherpa.onnx.EndpointConfig
import com.k2fsa.sherpa.onnx.EndpointRule
import com.k2fsa.sherpa.onnx.FeatureConfig
import com.k2fsa.sherpa.onnx.OnlineModelConfig
import com.k2fsa.sherpa.onnx.OnlineRecognizer
import com.k2fsa.sherpa.onnx.OnlineRecognizerConfig
import com.k2fsa.sherpa.onnx.OnlineStream
import com.k2fsa.sherpa.onnx.OnlineTransducerModelConfig
import java.io.File

/**
 * FAST TURN: speech recognition on the phone (sherpa-onnx, the same model as the laptop window), so the
 * phone decides when the child has finished (after [silence] s of quiet) instead of the agent.
 * The model (163 MB) is not in the APK: it is copied once to the phone, see [modelDir]:
 *   adb push android/models/asr/sherpa-onnx-*-zh-en-* /sdcard/Android/data/com.charactertwin.sheep/files/asr
 */
class LocalEars(dir: File, silence: Float) {
    private val rec: OnlineRecognizer
    private val stream: OnlineStream

    init {
        val config = OnlineRecognizerConfig(
            featConfig = FeatureConfig(sampleRate = Pcm.RATE, featureDim = 80),
            modelConfig = OnlineModelConfig(
                transducer = OnlineTransducerModelConfig(
                    encoder = File(dir, "encoder.int8.onnx").path,
                    decoder = File(dir, "decoder.onnx").path,
                    joiner = File(dir, "joiner.int8.onnx").path),
                tokens = File(dir, "tokens.txt").path,
                numThreads = 2,
                modelingUnit = "bpe",
                bpeVocab = File(dir, "bpe.model").path),
            endpointConfig = EndpointConfig(
                rule1 = EndpointRule(false, 2.4f, 0f),          // long silence, nothing said
                rule2 = EndpointRule(true, silence, 0f),        // said something, then [silence] s quiet
                rule3 = EndpointRule(false, 0f, 20f)),          // a very long sentence
            enableEndpoint = true,
            decodingMethod = "greedy_search",
        )
        rec = OnlineRecognizer(config = config)
        stream = rec.createStream()
    }

    /** One chunk of 16 kHz PCM. Returns the words so far and whether the child just finished. */
    fun feed(pcm: ShortArray): Pair<String, Boolean> {
        stream.acceptWaveform(FloatArray(pcm.size) { pcm[it] / 32768f }, Pcm.RATE)
        while (rec.isReady(stream)) rec.decode(stream)
        val text = rec.getResult(stream).text.trim()
        if (rec.isEndpoint(stream)) {
            rec.reset(stream)
            return text to true
        }
        return text to false
    }

    fun reset() = rec.reset(stream)

    fun release() {
        stream.release()
        rec.release()
    }

    companion object {
        /** Where the model has to be: <app's external files>/asr (tokens.txt, encoder / decoder / joiner, bpe.model). */
        fun modelDir(ctx: Context) = File(ctx.getExternalFilesDir(null), "asr")
        fun available(ctx: Context) = listOf("tokens.txt", "encoder.int8.onnx", "decoder.onnx", "joiner.int8.onnx", "bpe.model")
            .all { File(modelDir(ctx), it).isFile }
    }
}
