package com.charactertwin.sheep

import android.util.Base64
import android.util.Log
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONObject
import java.net.URLEncoder
import java.util.concurrent.TimeUnit

/**
 * One conversation with an ElevenLabs Agent (Conversational AI) over its WebSocket:
 * wss://api.elevenlabs.io/v1/convai/conversation. The agent (persona, LLM, voice, turn-taking)
 * is set up in the ElevenLabs dashboard; see README "ElevenLabs agent".
 *
 * Up: 16 kHz mono PCM as {"user_audio_chunk": base64}, and {"type":"contextual_update"} (how the
 * sheep feels). Down: what the child said, what the agent says, its voice (PCM, 16 kHz expected),
 * interruptions, pings (answered here) and client tool calls (the sheep's body: emotions, scenes).
 *
 * With an API key the connection uses a signed URL (private agent); without one, the agent ID
 * directly (the agent must be public). Callbacks run on OkHttp's thread.
 */
class Agent(
    private val agentId: String,
    private val apiKey: String,
    private val listener: Listener,
) {
    interface Listener {
        /** The conversation is open; [format] is the agent's voice format, e.g. "pcm_16000". */
        fun onOpen(format: String)
        /** What the child is saying ([final] = the whole turn). */
        fun onUserText(text: String, final: Boolean)
        /** The agent's reply text (one per turn). */
        fun onAgentText(text: String)
        /** A piece of the agent's voice; [id] = the reply it belongs to (grows with every reply). */
        fun onAudio(pcm: ShortArray, id: Int)
        /** The agent stopped its own reply [id] (it heard the child): its audio still in flight is dropped. */
        fun onInterrupted(id: Int)
        /** Voice activity 0..1 (the child is talking). */
        fun onVad(score: Float)
        /** A client tool; returns the result text for the agent. */
        fun onTool(name: String, params: JSONObject): String
        fun onClosed(reason: String)
    }

    @Volatile private var ws: WebSocket? = null
    @Volatile private var closed = false

    val open get() = ws != null && !closed

    /** Connects on a background thread (the signed URL is an HTTPS call). */
    fun start(context: String) {
        Thread({
            try {
                val url = if (apiKey.isNotBlank()) signedUrl() else
                    "$WSS?agent_id=${URLEncoder.encode(agentId, "UTF-8")}"
                if (closed) return@Thread
                ws = http.newWebSocket(Request.Builder().url(url).build(), Events(context))
            } catch (e: Exception) {
                Log.w(TAG, "connect: ${e.message}")
                finish("Cannot reach ElevenLabs: ${e.message}")
            }
        }, "agent-connect").start()
    }

    /** 16 kHz mono PCM from the microphone (or silence, so the agent hears the pause). */
    fun sendAudio(pcm: ShortArray) {
        val w = ws ?: return
        if (closed || pcm.isEmpty()) return
        val b64 = Base64.encodeToString(Pcm.toBytes(pcm), Base64.NO_WRAP)
        w.send("{\"user_audio_chunk\":\"$b64\"}")
    }

    /** Background the agent should know without answering it (how he feels now). */
    fun context(text: String) {
        if (text.isBlank()) return
        ws?.send(JSONObject().put("type", "contextual_update").put("text", text).toString())
    }

    /** Something happened that he should answer now, as if the child had said it (e.g. a cake fell into his hands). */
    fun say(text: String) {
        if (text.isBlank()) return
        ws?.send(JSONObject().put("type", "user_message").put("text", text).toString())
    }

    fun end() {
        if (closed) return
        ws?.close(1000, "bye")
        finish("bye")
    }

    private fun finish(reason: String) {
        if (closed) return
        closed = true
        ws = null
        listener.onClosed(reason)
    }

    private fun signedUrl(): String {
        val req = Request.Builder()
            .url("$API/get-signed-url?agent_id=${URLEncoder.encode(agentId, "UTF-8")}")
            .header("xi-api-key", apiKey)
            .build()
        http.newCall(req).execute().use { r ->
            val body = r.body?.string() ?: ""
            if (r.code == 401) {
                // ElevenLabs says why in {"detail":{"status":..,"message":..}}: a wrong key, no permission,
                // or no credits left all come as 401
                val why = runCatching {
                    val d = JSONObject(body).getJSONObject("detail")
                    listOf(d.optString("status"), d.optString("message")).filter { it.isNotBlank() }.joinToString(": ")
                }.getOrNull()?.takeIf { it.isNotBlank() } ?: body.take(160)
                throw IllegalStateException("ElevenLabs refused the key (401): $why")
            }
            if (!r.isSuccessful) throw IllegalStateException("HTTP ${r.code} ${body.take(160)}")
            return JSONObject(body).getString("signed_url")
        }
    }

    private inner class Events(private val context: String) : WebSocketListener() {
        override fun onOpen(webSocket: WebSocket, response: Response) {
            webSocket.send(JSONObject().put("type", "conversation_initiation_client_data").toString())
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            val j = try { JSONObject(text) } catch (_: Exception) { return }
            when (j.optString("type")) {
                "conversation_initiation_metadata" -> {
                    val m = j.optJSONObject("conversation_initiation_metadata_event")
                    val fmt = m?.optString("agent_output_audio_format") ?: ""
                    val inFmt = m?.optString("user_input_audio_format") ?: ""
                    Log.i(TAG, "conversation ${m?.optString("conversation_id")} out=$fmt in=$inFmt")
                    context(this.context)
                    listener.onOpen(fmt)
                }
                "user_transcript" -> j.optJSONObject("user_transcription_event")
                    ?.optString("user_transcript")?.let { listener.onUserText(it, true) }
                "tentative_user_transcript" -> j.optJSONObject("tentative_user_transcription_event")
                    ?.optString("user_transcript")?.let { listener.onUserText(it, false) }
                "agent_response" -> j.optJSONObject("agent_response_event")
                    ?.optString("agent_response")?.let { listener.onAgentText(it) }
                "audio" -> {
                    val ev = j.optJSONObject("audio_event")
                    ev?.optString("audio_base_64")?.let {
                        if (it.isNotEmpty()) listener.onAudio(Pcm.fromBytes(Base64.decode(it, Base64.DEFAULT)), ev.optInt("event_id", 0))
                    }
                }
                "interruption" -> listener.onInterrupted(j.optJSONObject("interruption_event")?.optInt("event_id", -1) ?: -1)
                "vad_score" -> j.optJSONObject("vad_score_event")?.let { listener.onVad(it.optDouble("vad_score", 0.0).toFloat()) }
                "ping" -> {
                    val p = j.optJSONObject("ping_event")
                    val id = p?.optInt("event_id") ?: 0
                    webSocket.send(JSONObject().put("type", "pong").put("event_id", id).toString())
                }
                "client_tool_call" -> {
                    val c = j.optJSONObject("client_tool_call") ?: return
                    val id = c.optString("tool_call_id")
                    val result = try {
                        listener.onTool(c.optString("tool_name"), c.optJSONObject("parameters") ?: JSONObject())
                    } catch (e: Exception) { "error: ${e.message}" }
                    webSocket.send(JSONObject().put("type", "client_tool_result").put("tool_call_id", id)
                        .put("result", result).put("is_error", result.startsWith("error")).toString())
                }
            }
        }

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
            webSocket.close(1000, null)
            finish(if (reason.isBlank()) "closed ($code)" else reason)
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
            Log.w(TAG, "socket: ${t.message} ${response?.code ?: ""}")
            finish("Connection lost: ${t.message ?: response?.code}")
        }
    }

    companion object {
        private const val TAG = "Agent"
        private const val API = "https://api.elevenlabs.io/v1/convai/conversation"
        private const val WSS = "wss://api.elevenlabs.io/v1/convai/conversation"
        private val http = OkHttpClient.Builder()
            .pingInterval(20, TimeUnit.SECONDS)
            .readTimeout(0, TimeUnit.MILLISECONDS)
            .build()
    }
}
