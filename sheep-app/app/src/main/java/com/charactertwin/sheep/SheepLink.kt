package com.charactertwin.sheep

import android.util.Log
import org.json.JSONObject
import java.io.BufferedReader
import java.io.IOException
import java.io.InputStreamReader
import java.io.OutputStream
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.Executors

/**
 * The RootMaker (the sheep's body) over the phone's hotspot: TCP port 8080, one device at a time.
 * The device connects to us (we are its WiFi gateway). One JSON object per line:
 *   phone -> sheep: {"s":"listen"}, {"emo":"happy","i":0.6}, {"ask":"jump"}, {"react":"drool"}, {"nod":1},
 *                   {"word":1}, {"clock":13.5}, {"mic":1|0}, {"hush":epoch}, {"vol":1..100}  (see src/phone_link.h)
 *   sheep -> phone: {"hello":1}, {"tap":1[,"woke":1]}, {"ping":1,"st":"idle","d":[sleepy,hungry,bored,fear,joy]},
 *                   {"ev":"bored"} (things he did by himself)
 * Callbacks run on the link threads; the caller moves them to the UI thread.
 */
class SheepLink(
    private val port: Int,
    private val onConnected: (Boolean) -> Unit,
    private val onTap: (woke: Boolean) -> Unit,
    private val onStatus: (state: String, drives: DoubleArray) -> Unit,
    private val onEvent: (name: String) -> Unit,
) {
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
    fun word() = send(JSONObject().put("word", 1))
    fun emotion(name: String, i: Float) = send(JSONObject().put("emo", name).put("i", i.toDouble()))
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

    private fun acceptLoop() {
        while (running) {
            try {
                val ss = ServerSocket(port).also { it.reuseAddress = true; server = it }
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
                if (j.has("tap")) onTap(j.optInt("woke") == 1)
                if (j.has("st")) {
                    val a = j.optJSONArray("d")
                    onStatus(j.getString("st"), DoubleArray(a?.length() ?: 0) { a!!.optDouble(it, 0.0) })
                }
                if (j.has("ev")) onEvent(j.getString("ev"))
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
        try { c.close() } catch (_: IOException) {}
        Log.i(TAG, "sheep gone")
        onConnected(false)
    }

    companion object { private const val TAG = "SheepLink" }
}
