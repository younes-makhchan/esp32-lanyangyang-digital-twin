package com.charactertwin.sheep

import android.os.Handler
import android.os.Looper
import android.util.Log
import org.json.JSONObject

/**
 * A conversation with the ElevenLabs agent, with the sheep's body around it.
 *
 *   tap ─► connect ─► listen ─(child talks: nods)─► think ─► talk ─(tools: feelings, scenes)─► listen ...
 *   tap while listening, 20 s of silence, the agent ending the call or go_to_sleep ─► idle
 *
 * One direction at a time: the sheep's microphone is off while he talks (his speaker is right next
 * to it), and the agent hears silence instead. A tap while he thinks or talks stops him and he
 * listens again. Everything here runs on the UI thread; the agent's callbacks are posted to it.
 */
class AgentChat(
    private val agentId: String,
    private val apiKey: String,
    private val link: SheepLink,
    private val audio: SheepAudio,
    private val sheepMic: SheepMic,
    private val sheepVoice: SheepVoice,
    private val phoneSpeaker: PhoneSpeaker,
    private val mind: Mind,
    private val host: Host,
) {
    enum class Phase { IDLE, CONNECTING, LISTENING, THINKING, SPEAKING }

    interface Host {
        fun phase(p: Phase)
        fun userText(text: String, final: Boolean)
        fun sheepText(text: String)
        /** A tool the agent called and what came of it (shown in the chat for debugging). */
        fun toolCall(line: String)
        fun idle(message: String)
    }

    private val ui = Handler(Looper.getMainLooper())
    var phase = Phase.IDLE
        private set
    val active get() = phase != Phase.IDLE

    private var agent: Agent? = null
    private var session = 0                    // bumps when a conversation ends: stops its threads
    private var useSheep = false
    private var out: PcmOut = phoneSpeaker
    @Volatile private var micLive = false      // real microphone sound goes to the agent (else silence)

    private var replyOpen = false              // agent audio is being passed on (finish() not sent yet)
    private var lastAudio = 0L
    private var dropping = false               // the child stopped the reply: drop the rest of it
    private var lastDrop = 0L
    private var listenSince = 0L
    private var heard = false
    private var lastNod = 0L
    private var closing = false                // the agent hung up: end when he has finished talking
    @Volatile private var feltThisTurn = false
    @Volatile private var sleepAfter = false

    // ------------------------------------------------------------------ from the screen and the sheep

    /** The big button, a tap on the sheep or his wake word. */
    fun tap() {
        when (phase) {
            Phase.IDLE -> start()
            Phase.CONNECTING, Phase.LISTENING -> end("")
            Phase.THINKING, Phase.SPEAKING -> interrupt()
        }
    }

    /** The sheep's speaker (or the phone's) started playing the reply. */
    fun talkStarted() {
        if (phase != Phase.THINKING && phase != Phase.LISTENING) return
        setPhase(Phase.SPEAKING)
        link.state("talk")
    }

    /** ... and has played all of it. */
    fun talkDone() {
        if (phase != Phase.SPEAKING && phase != Phase.THINKING) return
        if (replyOpen) return                                  // more is coming
        if (closing || sleepAfter) end("") else listen()
    }

    /** The sheep's audio link went away mid-conversation. */
    fun sheepLost() {
        if (active && useSheep) end("The sheep's speaker disconnected")
    }

    fun shutdown() { if (active) end("") }

    // ------------------------------------------------------------------ the conversation

    private fun start() {
        useSheep = audio.ready
        out = if (useSheep) sheepVoice else phoneSpeaker
        val s = ++session
        closing = false
        sleepAfter = false
        dropping = false
        replyOpen = false
        setPhase(Phase.CONNECTING)
        link.state("think")
        val a = Agent(agentId, apiKey, Events(s))
        agent = a
        a.start(mind.describe() + TOOLS_HINT)
        mind.justWoke = false
        pump(s, a)
    }

    private fun listen() {
        setPhase(Phase.LISTENING)
        link.state("listen")
        heard = false
        feltThisTurn = false
        listenSince = System.currentTimeMillis()
        micOn()
        val s = session
        ui.postDelayed(object : Runnable {
            override fun run() {
                if (s != session || phase != Phase.LISTENING) return
                if (!heard && System.currentTimeMillis() - listenSince > SILENT_END_MS) end("")
                else ui.postDelayed(this, 1000)
            }
        }, 1000)
    }

    private fun interrupt() {
        out.stop()
        replyOpen = false
        dropping = true
        lastDrop = System.currentTimeMillis()
        listen()
    }

    private fun end(message: String) {
        if (phase == Phase.IDLE) return
        session++
        micOff()
        out.stop()
        replyOpen = false
        agent?.end()
        agent = null
        setPhase(Phase.IDLE)
        if (sleepAfter) {
            mind.state = "sleep"
            link.state("sleep")
        } else link.state("idle")
        sleepAfter = false
        host.idle(message)
    }

    // ------------------------------------------------------------------ sound

    private fun micOn() {
        micLive = true
        if (useSheep) {
            sheepMic.begin()
            link.mic(true)
        }
    }

    private fun micOff() {
        if (!micLive) return
        micLive = false
        if (useSheep) {
            sheepMic.end()
            link.mic(false)
        }
    }

    /** Microphone -> agent, all conversation long; silence while the mic is off. */
    private fun pump(s: Int, a: Agent) {
        val sheep = useSheep
        Thread({
            val src: AudioSource = if (sheep) sheepMic else PhoneMic()
            if (!src.open()) { ui.post { if (s == session) end("Could not open the phone microphone") }; return@Thread }
            try {
                while (s == session) {
                    val c = src.next()
                    if (c == null) {
                        if (!sheep) { ui.post { if (s == session) end("The phone microphone stopped") }; break }
                        continue                                // the sheep stopped recording: silence follows
                    }
                    if (!a.open) { Thread.sleep(20); continue }
                    a.sendAudio(if (c.isEmpty()) SILENCE else if (micLive) c else ShortArray(c.size))
                }
            } catch (e: Exception) {
                Log.w(TAG, "pump: ${e.message}")
            } finally {
                if (!sheep) src.close()
            }
        }, "agent-mic").start()
    }

    private fun onAudio(pcm: ShortArray) {
        val now = System.currentTimeMillis()
        if (dropping) {
            if (now - lastDrop < DROP_GAP_MS) { lastDrop = now; return }
            dropping = false                                   // a gap: this is a new reply
        }
        if (!replyOpen) {
            replyOpen = true
            micOff()                                           // his speaker is next to his ear
            out.begin()
            if (phase == Phase.LISTENING) setPhase(Phase.THINKING)
            if (!feltThisTurn) link.emotion("calm", 0.4f)
        }
        out.pcm(pcm)
        lastAudio = now
        val s = session
        ui.postDelayed({
            if (s == session && replyOpen && System.currentTimeMillis() - lastAudio >= REPLY_GAP_MS) {
                replyOpen = false
                out.finish()
            }
        }, REPLY_GAP_MS + 20)
    }

    // ------------------------------------------------------------------ the agent

    private inner class Events(private val s: Int) : Agent.Listener {
        private fun later(f: () -> Unit) { ui.post { if (s == session) f() } }

        override fun onOpen(format: String) = later {
            if (format.isNotEmpty() && format != "pcm_16000") {
                end("The agent's audio format is $format: set it to PCM 16000 Hz in the ElevenLabs dashboard")
                return@later
            }
            listen()
        }

        override fun onUserText(text: String, final: Boolean) = later {
            heard = true
            dropping = false
            host.userText(text, final)
            mind.reactTo(text)?.let { link.react(it) }
            if (final && phase == Phase.LISTENING) {
                setPhase(Phase.THINKING)
                link.state("think")
            }
        }

        override fun onAgentText(text: String) = later { host.sheepText(text) }

        override fun onAudio(pcm: ShortArray) = later { this@AgentChat.onAudio(pcm) }

        override fun onInterrupted() = later {
            if (phase == Phase.SPEAKING || phase == Phase.THINKING) {
                out.stop()
                replyOpen = false
                listen()
            }
        }

        override fun onVad(score: Float) = later {
            if (phase != Phase.LISTENING || score < 0.6f) return@later
            heard = true
            listenSince = System.currentTimeMillis()
            val now = System.currentTimeMillis()
            if (now - lastNod > 700) { lastNod = now; link.nod() }   // "mm-hmm" while the child talks
        }

        /** OkHttp thread: the link is safe from any thread. */
        override fun onTool(name: String, params: JSONObject): String {
            Log.i(TAG, "tool $name $params")
            val result = runTool(name, params)
            val args = params.keys().asSequence().joinToString(", ") { params.opt(it).toString() }
            val mark = if (result.startsWith("error")) "✗ $result" else "✓"
            later { host.toolCall("🔧 $name($args) $mark") }
            return result
        }

        private fun runTool(name: String, params: JSONObject): String {
            return when (name) {
                "set_emotion" -> {
                    val raw = params.optString("emotion").lowercase()
                    val e = EMOTION_ALIAS[raw] ?: raw
                    if (e !in EMOTIONS) return "error: unknown emotion $e"
                    val i = when (params.optInt("intensity", 2)) { 1 -> 0.35f; 3 -> 0.95f; else -> 0.65f }
                    feltThisTurn = true
                    link.emotion(e, i)
                    "ok"
                }
                "do_action" -> {
                    val act = params.optString("action").lowercase()
                    if (act !in GESTURES && act !in BODY) return "error: unknown action $act"
                    link.ask(act)
                    "ok"
                }
                "go_to_sleep" -> { sleepAfter = true; "ok, you fall asleep after this sentence" }
                else -> "error: unknown tool $name"
            }
        }

        override fun onClosed(reason: String) = later {
            Log.i(TAG, "closed: $reason")
            agent = null
            if (replyOpen || phase == Phase.SPEAKING) closing = true   // let him finish his goodbye
            else end(if (reason == "bye" || reason.startsWith("closed")) "" else reason)
        }
    }

    private fun setPhase(p: Phase) {
        phase = p
        host.phase(p)
    }

    companion object {
        private const val TAG = "AgentChat"
        private const val SILENT_END_MS = 20_000L       // nobody talks: the conversation ends
        private const val REPLY_GAP_MS = 700L           // no agent audio this long: the reply is complete
        private const val DROP_GAP_MS = 1200L
        private val SILENCE = ShortArray(Pcm.RATE / 10)  // 100 ms

        /**
         * What the agent can choose (src/character/character.c ch_set_emotion): 8 emotions, whose level
         * plays the body that goes with it (happy 3 laughs, sad 1 sighs / 3 cries, scared shivers,
         * shy blushes, angry 3 stomps, sleepy yawns), and 6 gestures an emotion can't say.
         */
        val EMOTIONS = listOf("calm", "happy", "sad", "scared", "shy", "smug", "angry", "sleepy")
        val GESTURES = listOf("wave", "nod", "head-shake", "eat", "scratch-head", "hide")
        /** Old names an agent set up before may still send: what they are now. */
        private val EMOTION_ALIAS = mapOf("excited" to "happy")
        /** The rest of the body: he does these by himself (drives, idle life, emotion levels). */
        val BODY = listOf(
            "yawn", "stretch", "look-around", "hum", "lick", "belly-rub", "sigh", "laugh", "cry", "shiver",
            "shy", "stomp", "cheer", "jump", "startle", "wake",
        )

        private const val TOOLS_HINT =
            "\n用 set_emotion 表现你的心情（每次回答开始时调用一次），需要时用 do_action 做一个手势，" +
            "小朋友说晚安或叫你睡觉时调用 go_to_sleep。"
    }
}
