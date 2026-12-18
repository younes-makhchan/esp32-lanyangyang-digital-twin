package com.charactertwin.sheep

import android.util.Log
import java.io.BufferedOutputStream
import java.io.DataInputStream
import java.io.IOException
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket

/**
 * The sheep's own microphone and speaker (the Yoke Voice module on the RootMaker, src/voice.h):
 * TCP port 17381, next to the JSON link on 17380. Frames: [type 1 byte][length 2 bytes LE][payload].
 *   sheep -> phone: 'H' [ready]  'O' opus  'E' recording ended  'W' wake word
 *                   'T' [epoch]  'M' [mark id]  'D' [epoch]   (u16 LE)
 *   phone -> sheep: 'B' [epoch]  'P' pcm 16 kHz s16le mono  'M' [mark id]  'F'
 * Callbacks run on the read thread.
 */
class SheepAudio(private val port: Int, private val listener: Listener) {

    interface Listener {
        fun onReady(ready: Boolean)
        fun onOpus(packet: ByteArray)
        fun onRecordEnd()
        fun onWake()
        fun onPlayStart(epoch: Int)
        fun onMark(id: Int)
        fun onPlayDone(epoch: Int)
    }

    @Volatile private var server: ServerSocket? = null
    @Volatile private var client: Socket? = null
    @Volatile private var out: OutputStream? = null
    @Volatile private var running = false
    @Volatile private var chipReady = false
    private val writeLock = Object()

    /** The sheep is connected and its voice chip answered. */
    val ready get() = client != null && chipReady

    fun start() {
        if (running) return
        running = true
        Thread({ acceptLoop() }, "sheep-audio").start()
    }

    fun stop() {
        running = false
        try { server?.close() } catch (_: IOException) {}
        drop(client)
    }

    /** One frame; blocks while the sheep's speaker buffer is full. false when not connected. */
    fun send(type: Char, payload: ByteArray = EMPTY, off: Int = 0, len: Int = payload.size): Boolean {
        val o = out ?: return false
        synchronized(writeLock) {
            return try {
                o.write(type.code)
                o.write(len and 0xff)
                o.write(len shr 8)
                o.write(payload, off, len)
                o.flush()
                true
            } catch (e: IOException) {
                drop(client)
                false
            }
        }
    }

    fun send16(type: Char, v: Int) = send(type, u16(v))

    private fun acceptLoop() {
        while (running) {
            try {
                val ss = ServerSocket().also { it.reuseAddress = true; it.bind(InetSocketAddress(port)); server = it }
                Log.i(TAG, "listening on port $port")
                while (running) {
                    val s = ss.accept()
                    drop(client)
                    s.tcpNoDelay = true
                    chipReady = false
                    client = s
                    out = BufferedOutputStream(s.getOutputStream(), 4096)
                    Log.i(TAG, "sheep audio from ${s.inetAddress.hostAddress}")
                    Thread({ readLoop(s) }, "sheep-audio-read").start()
                }
            } catch (e: IOException) {
                if (running) { Log.w(TAG, "server: ${e.message}"); Thread.sleep(1000) }
            } finally {
                try { server?.close() } catch (_: IOException) {}
            }
        }
    }

    private fun readLoop(s: Socket) {
        try {
            val r = DataInputStream(s.getInputStream().buffered())
            val hdr = ByteArray(3)
            while (running) {
                r.readFully(hdr)
                val len = (hdr[1].toInt() and 0xff) or ((hdr[2].toInt() and 0xff) shl 8)
                val p = ByteArray(len)
                r.readFully(p)
                val v = if (len >= 2) (p[0].toInt() and 0xff) or ((p[1].toInt() and 0xff) shl 8) else 0
                when (hdr[0].toInt().toChar()) {
                    'H' -> { chipReady = len >= 1 && p[0].toInt() == 1; listener.onReady(ready) }
                    'O' -> listener.onOpus(p)
                    'E' -> listener.onRecordEnd()
                    'W' -> listener.onWake()
                    'T' -> listener.onPlayStart(v)
                    'M' -> listener.onMark(v)
                    'D' -> listener.onPlayDone(v)
                }
            }
        } catch (_: IOException) {
        } finally {
            drop(s)
        }
    }

    private fun drop(s: Socket?) {
        if (s == null || client !== s) { try { s?.close() } catch (_: IOException) {}; return }
        client = null
        out = null
        chipReady = false
        try { s.close() } catch (_: IOException) {}
        Log.i(TAG, "sheep audio gone")
        listener.onReady(false)
    }

    companion object {
        private const val TAG = "SheepAudio"
        private val EMPTY = ByteArray(0)
        fun u16(v: Int) = byteArrayOf((v and 0xff).toByte(), ((v shr 8) and 0xff).toByte())
    }
}
