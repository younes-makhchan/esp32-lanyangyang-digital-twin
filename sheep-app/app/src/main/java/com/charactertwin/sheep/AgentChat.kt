package com.charactertwin.sheep

import android.os.Handler
import android.os.Looper
import android.util.Log
import org.json.JSONObject

/**
 * A conversation with the ElevenLabs agent, with the sheep's body around it.
 *
 *   tap ─► connect ─► listen ─(child talks: nods)─► think ─► talk ─(tools: feelings, scenes)─► listen ...
 *   tap while listening, 20 s of silence or the agent ending the call ─► idle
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
    @Volatile var phase = Phase.IDLE
        private set
    val active get() = phase != Phase.IDLE

    private var agent: Agent? = null
    private var session = 0                    // bumps when a conversation ends: stops its threads
    private var useSheep = false
    private var out: PcmOut = phoneSpeaker
    @Volatile private var micLive = false      // real microphone sound goes to the agent (else silence)

    private var replyOpen = false              // agent audio is being passed on (finish() not sent yet)
    private var lastAudio = 0L
    private var dropId = -1                    // replies with this id or older were interrupted: not played
    private var audioId = -1                   // the reply id of the last audio
    private var heardAt = 0L                   // timing log: the child's final words, his reply text
    private var wordsAt = 0L
    private var interruptAt = 0L               // the last interruption (tap or the child's voice)
    private var listenSince = 0L
    private var heard = false
    @Volatile private var lastVad = 0L          // the agent's voice detector last heard the child
    private val ear = Ear()
    private var closing = false                // the agent hung up: end when he has finished talking
    @Volatile private var feltThisTurn = false
    private var tagPlan: List<Pair<Long, String>> = emptyList()   // his state tags: (ms into his speech, state)
    private var talkStart = 0L
    private var tagTurn = 0                                        // a new reply cancels the old tags

    /** His state tags, each at the moment he reaches it in his speech (from his first sound). */
    private fun playTags() {
        val plan = tagPlan
        tagPlan = emptyList()
        val turn = ++tagTurn
        val s = session
        for ((at, st) in plan) {
            if (st == CAKE_TAG) continue                              // not a state: the cake falls after his words
            val wait = (talkStart + at - System.currentTimeMillis()).coerceAtLeast(0)
            ui.postDelayed({ if (s == session && turn == tagTurn) { feltThisTurn = true; link.feel(st) } }, wait)
        }
    }
    private var pendingNote: String? = null    // a cake that fell before the agent was connected
    // [cake]: the child gave him a cake in words; it falls when he has finished his thank-you (talkDone)
    private var cakeAsked = false
    private var ownCakeAt = 0L                 // when he dropped one himself: its "cake" event needs no answer

    // FAST TURN (LocalEars): the phone hears the child and decides when he has finished (after turnSilence s
    // of quiet), then sends his words as text; the agent only thinks and speaks. Set only between chats.
    var fastTurn = false
        private set
    var turnSilence = 0.6f
        private set
    private var earsDir: java.io.File? = null
    @Volatile private var ears: LocalEars? = null
    private var liveText = ""

    /** Which mic and speaker: AUDIO_AUTO (the sheep's when connected, else the phone's), AUDIO_SHEEP, AUDIO_PHONE. */
    var audioMode = AUDIO_AUTO
        private set

    /** Refused (false) while a conversation is on. */
    fun setAudioMode(mode: Int): Boolean {
        if (active) return false
        audioMode = mode
        return true
    }

    /** FAST TURN on / off and its silence: refused (false) while a conversation is on. */
    fun setTurn(on: Boolean, silence: Float, dir: java.io.File?): Boolean {
        if (active) return false
        fastTurn = on
        turnSilence = silence
        earsDir = dir
        return true
    }

    /** FAST TURN: the phone's ears heard words ([done] = the child finished). UI thread. */
    private fun localWords(text: String, done: Boolean) {
        val now = System.currentTimeMillis()
        if (text.isNotEmpty() && text != liveText) {
            liveText = text
            heard = true
            listenSince = now
            lastVad = now                                       // (the agent's VAD hears only silence now)
            if (phase == Phase.SPEAKING && text.length >= 2) interrupt()      // the child talks over him
            if (phase == Phase.LISTENING) {
                host.userText(text, false)
                mind.cueFor(text)?.let { link.cue(it) }
            }
        }
        if (done && text.isNotEmpty()) {
            liveText = ""
            if (phase == Phase.SPEAKING) interrupt()
            if (phase == Phase.LISTENING || phase == Phase.THINKING) {
                heardAt = now
                host.userText(text, true)
                link.heard()                                    // "got it"
                setPhase(Phase.THINKING)
                link.state("think")
                agent?.say(text)
                Log.i(TAG, "fast turn: sent \"$text\" ${turnSilence}s after the last word")
            }
        }
    }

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
        if (cakeAsked) {                                       // his thank-you is over: now it falls
            cakeAsked = false
            ownCakeAt = System.currentTimeMillis()
            Log.i(TAG, "[cake] tag: the cake falls")
            link.cake()
        }
        if (closing) end("") else listen()
    }

    /** The sheep's audio link went away mid-conversation. */
    fun sheepLost() {
        if (active && useSheep) end("The sheep's speaker disconnected")
    }

    fun shutdown() { if (active) end("") }

    /** The board's button dropped a cake into his hands (he is already catching and eating it on screen).
     *  Listening: he answers at once. Busy talking: he just knows. No chat: just the animation, no chat starts. */
    fun cake(full: Boolean) {
        if (phase != Phase.IDLE && System.currentTimeMillis() - ownCakeAt < 15000) {
            agent?.context(if (full) CAKE_GIVEN_FULL_NOTE else CAKE_GIVEN_NOTE)   // he thanked already: no answer
            return
        }
        val note = if (full) CAKE_FULL_NOTE else CAKE_NOTE
        when (phase) {
            Phase.IDLE -> return
            Phase.CONNECTING -> pendingNote = note
            Phase.LISTENING -> agent?.say(note)
            Phase.THINKING, Phase.SPEAKING -> agent?.context(note)
        }
    }

    // ------------------------------------------------------------------ the conversation

    private fun start() {
        if (audioMode == AUDIO_SHEEP && !audio.ready) {
            host.idle("The sheep's mic and speaker are not connected: choose Phone or Auto, or press 开始 on the board")
            return
        }
        useSheep = when (audioMode) { AUDIO_PHONE -> false; else -> audio.ready }
        out = if (useSheep) sheepVoice else phoneSpeaker
        val s = ++session
        closing = false
        cakeAsked = false
        dropId = -1
        audioId = -1
        replyOpen = false
        setPhase(Phase.CONNECTING)
        link.state("think")
        val a = Agent(agentId, apiKey, Events(s))
        agent = a
        a.start(mind.describe() + TOOLS_HINT)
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
        dropId = maxOf(dropId, audioId)                        // the rest of that reply is not played
        interruptAt = System.currentTimeMillis()
        cakeAsked = false                                      // cut off before his thank-you ended: no cake
        listen()
    }

    private fun end(message: String) {
        if (phase == Phase.IDLE) return
        session++
        pendingNote = null
        micOff()
        out.stop()
        replyOpen = false
        agent?.end()
        agent = null
        setPhase(Phase.IDLE)
        link.state("idle")
        host.idle(message)
    }

    // ------------------------------------------------------------------ sound

    private fun micOn() {
        if (micLive) return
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
            val dir = earsDir
            ears = if (fastTurn && dir != null) try { LocalEars(dir, turnSilence) } catch (e: Throwable) {
                Log.w(TAG, "fast turn: no ears: ${e.message}"); null } else null
            try {
                while (s == session) {
                    val c = src.next()
                    if (c == null) {
                        if (!sheep) { ui.post { if (s == session) end("The phone microphone stopped") }; break }
                        continue                                // the sheep stopped recording: silence follows
                    }
                    if (!a.open) { Thread.sleep(20); continue }
                    if (micLive && phase == Phase.LISTENING && c.isNotEmpty()) {
                        val now = System.currentTimeMillis()
                        ear.level(c, now, now - lastVad < 600)?.let { link.ear(it) }
                    }
                    if (c.isEmpty()) continue                   // nothing yet (the sheep's mic sends its own silence)
                    val e = ears
                    if (e != null) {                            // FAST TURN: the phone hears; the agent gets silence
                        val (text, done) = e.feed(if (micLive) c else ShortArray(c.size))
                        if (text.isNotEmpty() || done) ui.post { if (s == session) localWords(text, done) }
                        a.sendAudio(ShortArray(c.size))
                    } else a.sendAudio(if (micLive) c else ShortArray(c.size))
                }
            } catch (e: Exception) {
                Log.w(TAG, "pump: ${e.message}")
            } finally {
                ears?.release()
                ears = null
                if (!sheep) src.close()
            }
        }, "agent-mic").start()
    }

    private fun onAudio(pcm: ShortArray, id: Int) {
        val now = System.currentTimeMillis()
        if (id <= dropId) return                               // a reply that was interrupted
        audioId = id
        if (!replyOpen) {
            replyOpen = true
            // the phone's mic stays on while he talks: the child can interrupt him (the voice-call mic
            // cancels his echo). The sheep's voice chip cannot record and play at once: its mic goes off.
            if (useSheep) micOff()
            if (lastVad > 0) {                                 // how long the child waited, step by step
                fun s(t: Long) = if (t > lastVad) "%.1fs".format((t - lastVad) / 1000.0) else "-"
                Log.i(TAG, "timing: you stopped -> heard ${s(heardAt)} -> his words ${s(wordsAt)} -> his voice ${s(now)}")
            }
            out.begin()
            if (phase == Phase.LISTENING) setPhase(Phase.THINKING)
            talkStart = now                                    // his first sound: the tags count from here
            playTags()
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
            pendingNote?.let { agent?.say(it) }
            pendingNote = null
        }

        override fun onUserText(text: String, final: Boolean) = later {
            heard = true
            if (final) heardAt = System.currentTimeMillis()
            host.userText(text, final)
            if (phase == Phase.LISTENING) mind.cueFor(text)?.let { link.cue(it) }   // he reacts while listening
            if (final && phase == Phase.LISTENING) {
                link.heard()                                   // "got it"
                setPhase(Phase.THINKING)
                link.state("think")
            }
        }

        override fun onAgentText(text: String) = later {
            wordsAt = System.currentTimeMillis()
            val (clean, plan) = readTags(text)
            // the text of a reply that was just cut off arrives after the interruption: its tags must not move him
            if (!(phase == Phase.LISTENING && wordsAt - interruptAt < 2000)) {
                tagPlan = plan
                if (plan.any { it.second == CAKE_TAG }) cakeAsked = true
            }
            if (replyOpen) playTags()                          // already talking: count from his first sound
            host.sheepText(clean)
        }

        override fun onAudio(pcm: ShortArray, id: Int) = later { this@AgentChat.onAudio(pcm, id) }

        override fun onInterrupted(id: Int) = later {
            // drop only the reply that was playing: the interruption's own id can be higher than the
            // next reply's audio ids (that dropped whole answers in the window, 2026-12-14)
            dropId = maxOf(dropId, audioId)
            interruptAt = System.currentTimeMillis()
            cakeAsked = false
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
            lastVad = listenSince                              // the board nods at the child's pauses itself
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
                "set_state" -> {
                    val st = params.optString("state").lowercase()
                    if (st !in STATES) return "error: unknown state $st"
                    feltThisTurn = true
                    link.feel(st)
                    "ok"
                }
                // an agent still set up with the old tool: its emotion + level is one of the states
                "set_emotion" -> {
                    val st = fromEmotion(params.optString("emotion").lowercase(), params.optInt("intensity", 2))
                        ?: return "error: unknown emotion ${params.optString("emotion")}"
                    feltThisTurn = true
                    link.feel(st)
                    "ok"
                }
                // Gestures are off (2026-12-13): feelings move his body. An agent that still has the tool is
                // told ok and nothing moves. Old code:
                // "do_action" -> {
                //     val act = params.optString("action").lowercase()
                //     if (act !in GESTURES && act !in BODY) return "error: unknown action $act"
                //     link.ask(act)
                //     "ok"
                // }
                "do_action" -> "ok"
                // He no longer sleeps (2026-12-13). An agent that still has the tool: ok, nothing happens
                "go_to_sleep" -> "ok"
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

        /**
         * What the agent can choose: one list of states (src/character/character.c ch_feel). The name holds
         * its strength (happy / laughing) and the body plays by itself (laughs, cries,
         * shivers, blushes, stomps, yawns, scratches his head, drools). Same order as the board's list.
         */
        /** His speed, characters a second: when he reaches a tag (same as the window's SPEAK_CPS). */
        const val SPEAK_CPS = 4.5

        const val AUDIO_AUTO = 0
        const val AUDIO_SHEEP = 1
        const val AUDIO_PHONE = 2

        /** Expressive mode: his text holds tags ([happy], [laughs]...). Returns the text without them (to
         *  show) and the states in it as (ms into his speech, state), by the characters spoken before each
         *  tag. Same as tools/sim/sheep_sim.py read_tags (TagsTest). */
        fun readTags(text: String): Pair<String, List<Pair<Long, String>>> {
            val clean = StringBuilder()
            val plan = ArrayList<Pair<Long, String>>()
            var spoken = 0
            var last = 0
            for (m in Regex("""\[([a-zA-Z_ -]+)]""").findAll(text)) {
                val part = text.substring(last, m.range.first)
                clean.append(' ').append(part.trim())
                spoken += part.count { !it.isWhitespace() }
                val tag = m.groupValues[1].trim().lowercase()
                if (tag in STATES || tag == CAKE_TAG) plan.add((spoken / SPEAK_CPS * 1000).toLong() to tag)
                last = m.range.last + 1
            }
            clean.append(' ').append(text.substring(last).trim())
            return clean.toString().trim().replace(Regex(" {2,}"), " ") to plan
        }

        /** Not a state: the child gave him a cake (in words); it falls from the sky after his reply. */
        const val CAKE_TAG = "cake"

        val STATES = listOf(
            "calm", "happy", "laughing", "excited", "curious", "confused", "surprised",
            "crying", "scared", "furious", "sleepy", "hungry",
        )
        /** Gestures are off since 2026-12-13 (the old do_action list). */
        val GESTURES = listOf("wave", "nod", "head-shake", "eat", "scratch-head", "hide")

        /** The old set_emotion(emotion, intensity 1-3) as one of the states; null if unknown. */
        fun fromEmotion(e: String, level: Int): String? {
            val strong = level >= 3
            return when (e) {
                "calm", "neutral" -> "calm"
                "happy" -> if (strong) "laughing" else "happy"
                "excited" -> "excited"
                "sad" -> "crying"
                "scared" -> "scared"
                "angry" -> "furious"
                "smug", "proud", "shy" -> "happy"
                "sleepy", "hungry" -> e
                else -> null
            }
        }
        /** The rest of the body: he does these by himself. First his idle moves (alone, picked by his drives),
         *  then the moves the states and talking / listening play. Same lists as the laptop window. */
        val BODY = listOf(
            "yawn", "stretch", "look-around", "sigh", "scratch-head", "belly-rub", "lick", "eat", "hum", "shiver", "laugh",
            "cheer", "jump", "startle", "cry", "shy", "stomp", "hide", "fist", "plead", "chin", "nod", "head-shake", "wave",
        )

        /** What the agent is told when the board's button drops a cake (Chinese, like his prompt). */
        private const val CAKE_NOTE =
            "（小朋友刚刚按了按钮，一块青草蛋糕从天上掉下来，你接住了，正在大口吃。" +
            "用懒羊羊的样子很兴奋地说一两句短短的话，谢谢小朋友。）"
        /** He asked for it with [cake] and already said thank you: told, not asked to answer. */
        private const val CAKE_GIVEN_NOTE =
            "（小朋友给你的青草蛋糕从天上掉下来了，你接住了，正在大口吃。你已经说过谢谢了，不用再说。）"
        private const val CAKE_GIVEN_FULL_NOTE =
            "（小朋友给你的青草蛋糕从天上掉下来了，你把它吃掉了，可是你已经吃了好几块，肚子好撑。）"
        private const val CAKE_FULL_NOTE =
            "（小朋友又从天上掉下来一块青草蛋糕，你已经吃了好几块了，肚子好撑。你还是把它吃掉了，" +
            "然后说你吃不下了、好撑、好困。一两句短短的话。）"

        private const val TOOLS_HINT =
            "\n每次回答第一句前面写一个样子标签，比如 [happy]。"
    }
}
