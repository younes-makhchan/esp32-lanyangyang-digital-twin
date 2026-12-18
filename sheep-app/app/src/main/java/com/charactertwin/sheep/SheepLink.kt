package com.charactertwin.sheep

import android.util.Log
import org.json.JSONObject
import java.io.BufferedReader
import java.io.IOException
import java.io.InputStreamReader
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.Executors

/**
 * The RootMaker (the sheep's body) over the phone's hotspot: TCP port 17380, one device at a time.
 * The device connects to us (we are its WiFi gateway). One JSON object per line:
 *   phone -> sheep: {"s":"listen"}, {"emo":"happy","i":0.6}, {"ask":"jump"}, {"react":"drool"}, {"nod":1},
 *                   {"word":1}, {"clock":13.5}, {"mic":1|0}, {"hush":epoch}, {"vol":1..100}  (see src/phone_link.h)
 *   sheep -> phone: {"hello":1}, {"tap":1}, {"ping":1,"st":"idle","d":[sleepy,hungry,bored,fear,joy],"did":"belly-rub,yawn"},
 *                   {"ev":"bored"} (things he did by himself)
 * Callbacks run on the link threads; the caller moves them to the UI thread.
 */
class SheepLink(
    private val port: Int,
    private val onConnected: (Boolean) -> Unit,
    private val onTap: () -> Unit,
    private val onStatus: (state: String, drives: DoubleArray, did: List<String>) -> Unit,
    private val onEvent: (name: String) -> Unit,
    private val onShown: (Boolean) -> Unit = {},
) {
    /** The sheep is on the board's screen (false: the board waits on its home page for "Start"). */
    @Volatile var shown = false
        private set
    @Volatile private var server: ServerSocket? = null
    @Volatile private var client: Socket? = null
    @Volatile private var out: OutputStream? = null
    private val writer = Executors.newSingleThreadExecutor()
    @Volatile private var running = false

    val connected get() = client != null

    fun start() {
        if (running) return
        running = true
        Thread({ acceptLoop() }, "sheep-link").start()
    }

    fun stop() {
        running = false
        try { server?.close() } catch (_: IOException) {}
        dropClient()
    }

    /** Sends one line to the sheep (no-op when it is not connected). Safe from any thread. */
    fun send(json: JSONObject) {
        val o = out ?: return
        val bytes = (json.toString() + "\n").toByteArray()
        writer.execute {
            try { o.write(bytes); o.flush() } catch (e: IOException) { dropClient() }
        }
    }

    fun state(s: String) = send(JSONObject().put("s", s))
    fun mood(m: String) = send(JSONObject().put("mood", m))
    fun nod() = send(JSONObject().put("nod", 1))
    /** A cake falls from the sky (as the board's button): the board tells us back ("cake"), then he reacts. */
    fun cake() = send(JSONObject().put("cake", 1))
    /** Listening: the child's voice level 0..1 (~10 a second), what he talks about (Mind.LISTEN_CUES),
     *  the end of his turn. */
    fun ear(level: Float) = send(JSONObject().put("ear", Math.round(level * 100) / 100.0))
    fun cue(name: String) = send(JSONObject().put("cue", name))
    fun heard() = send(JSONObject().put("heard", 1))
    fun word() = send(JSONObject().put("word", 1))
    /** How he is: one name from the agent's list (AgentChat.STATES, the board's ch_feel). */
    fun feel(name: String) = send(JSONObject().put("feel", name))
    /** Asked to do it (the sheep may sigh first when lazy); "eat" = he is fed. */
    fun ask(action: String) = send(JSONObject().put("ask", action))
    /** Do it now, no questions asked (the studio). */
    fun act(action: String) = send(JSONObject().put("act", action))
    fun react(name: String) = send(JSONObject().put("react", name))
    fun clock(hour: Float) = send(JSONObject().put("clock", hour.toDouble()))
    /** The sheep's own microphone on / off (audio comes on SheepAudio). */
    fun mic(on: Boolean) = send(JSONObject().put("mic", if (on) 1 else 0))
    /** Stop the sheep's speaker: every reply up to [epoch] (SheepVoice). */
    fun hush(epoch: Int) = send(JSONObject().put("hush", epoch and 0xffff))
    fun volume(percent: Int) = send(JSONObject().put("vol", percent))
    /** The volume setting 1..6 (6 = loudest); the sheep saves it. */
    fun volumeLevel(level: Int) = send(JSONObject().put("vlvl", level))
    /** "Start Lan Yangyang": the board leaves its home page and shows the sheep. */
    fun show() = send(JSONObject().put("show", 1))

    private fun acceptLoop() {
        while (running) {
            try {
                val ss = ServerSocket().also { it.reuseAddress = true; it.bind(InetSocketAddress(port)); server = it }
                Log.i(TAG, "listening on port $port")
                while (running) {
                    val s = ss.accept()
                    dropClient()                                  // a new device replaces the old one
                    s.tcpNoDelay = true
                    client = s
                    out = s.getOutputStream()
                    Log.i(TAG, "sheep connected from ${s.inetAddress.hostAddress}")
                    onConnected(true)
                    Thread({ readLoop(s) }, "sheep-read").start()
                }
            } catch (e: IOException) {
                if (running) {
                    Log.w(TAG, "server: ${e.message}")
                    Thread.sleep(1000)
                }
            } finally {
                try { server?.close() } catch (_: IOException) {}
            }
        }
    }

    private fun readLoop(s: Socket) {
        try {
            s.soTimeout = 15000                                   // the sheep pings every 5 s
            val r = BufferedReader(InputStreamReader(s.getInputStream()))
            while (running) {
                val line = r.readLine() ?: break
                val j = try { JSONObject(line) } catch (_: Exception) { continue }
                if (j.has("tap")) onTap()
                if (j.has("st")) {
                    val a = j.optJSONArray("d")
                    val did = j.optString("did").split(',').filter { it.isNotEmpty() }
                    onStatus(j.getString("st"), DoubleArray(a?.length() ?: 0) { a!!.optDouble(it, 0.0) }, did)
                }
                if (j.has("ev")) onEvent(j.getString("ev"))
                if (j.has("on")) {
                    val on = j.optInt("on") == 1
                    if (on != shown) { shown = on; onShown(on) }
                }
            }
        } catch (_: IOException) {
        } finally {
            if (client === s) dropClient()
        }
    }

    private fun dropClient() {
        val c = client ?: return
        client = null
        out = null
        shown = false
        try { c.close() } catch (_: IOException) {}
        Log.i(TAG, "sheep gone")
        onConnected(false)
    }

    companion object { private const val TAG = "SheepLink" }
}
