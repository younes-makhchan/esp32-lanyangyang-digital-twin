package com.charactertwin.sheep

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.Gravity
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * 懒羊羊, your AI buddy. The conversation is an ElevenLabs agent (AgentChat): it hears, thinks and
 * speaks in one live session, and moves the sheep with its tools. The RootMaker shows the sheep
 * doing it (SheepLink).
 *
 *   tap ─► connect ─► listen ─(child talks: nods, keyword reactions)─► think ─► talk ─(tools:
 *   feelings and scenes)─► listen ... ─► tap / 20 s silence / good night ─► idle
 *
 * The sheep lives on his own in between (src/character drives); the phone keeps a copy of his
 * drives (Mind) and tells the agent how he feels when a conversation starts.
 *
 * When the RootMaker has its Yoke Voice module (src/voice.h), the sheep hears with his own
 * microphone (SheepMic) and talks from his own speaker (SheepVoice); the chip's wake word works
 * like a tap. Without it, the phone's microphone and speaker do it (PhoneMic, PhoneSpeaker).
 */
class MainActivity : Activity() {

    companion object { private const val TEST_MS = 8000L }

    private enum class Phase { IDLE, LISTENING, THINKING, SPEAKING }

    private val ui = Handler(Looper.getMainLooper())
    private var phase = Phase.IDLE

    private lateinit var link: SheepLink
    private lateinit var audio: SheepAudio
    private lateinit var sheepVoice: SheepVoice
    private val sheepMic = SheepMic()
    private var agentChat: AgentChat? = null     // null: no ELEVENLABS_AGENT_ID in include/secrets.h
    private var phoneSpeaker: PhoneSpeaker? = null
    @Volatile private var testRecording = false  // the voice test is recording
    private var testButtons = ArrayList<Button>()

    private lateinit var chat: LinearLayout
    private lateinit var scroll: ScrollView
    private lateinit var status: TextView
    private lateinit var dot: View
    private lateinit var talkButton: Button
    private lateinit var root: LinearLayout
    private lateinit var tests: LinearLayout
    private lateinit var studioButton: Button
    private var studio: StudioPanel? = null      // the reaction studio, made on first use

    private var kidBubble: TextView? = null      // what the child is saying (live)
    private val mind = Mind()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        buildUi()

        link = SheepLink(8080,
            onConnected = { on -> ui.post { showLink(on) } },
            onTap = { woke -> ui.post { onSheepTapped(woke) } },
            onStatus = { st, d -> mind.update(st, d) },
            onEvent = { _ -> })
        audio = SheepAudio(8081, object : SheepAudio.Listener {
            override fun onReady(ready: Boolean) = ui.post { sheepAudioReady(ready) }.let {}
            override fun onOpus(packet: ByteArray) = sheepMic.opus(packet)
            override fun onRecordEnd() = sheepMic.recordEnded()
            override fun onWake() = ui.post { if (phase == Phase.IDLE) onTalkPressed() }.let {}
            override fun onPlayStart(epoch: Int) = sheepVoice.playStarted(epoch)
            override fun onMark(id: Int) {}
            override fun onPlayDone(epoch: Int) = sheepVoice.playDone(epoch)
        })
        sheepVoice = SheepVoice(audio, link,
            onTalk = { ui.post { agentChat?.talkStarted() } },
            onQuiet = { ui.post { agentChat?.talkDone() } })
        if (Secrets.ELEVENLABS_AGENT_ID.isNotBlank()) {
            val speaker = PhoneSpeaker(
                onTalk = { ui.post { agentChat?.talkStarted() } },
                onQuiet = { ui.post { agentChat?.talkDone() } })
            phoneSpeaker = speaker
            agentChat = AgentChat(Secrets.ELEVENLABS_AGENT_ID, Secrets.ELEVENLABS_API_KEY, link, audio, sheepMic,
                sheepVoice, speaker, mind, agentHost)
        }

        link.start()
        audio.start()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)

        addBubble("Hi! I'm Lan Yangyang. Press the big button and talk to me!", fromSheep = true)
        if (agentChat == null) setStatus("No ElevenLabs agent: add ELEVENLABS_AGENT_ID to include/secrets.h and rebuild.")
    }

    override fun onDestroy() {
        agentChat?.shutdown()
        phoneSpeaker?.shutdown()
        sheepVoice.shutdown()
        audio.stop()
        link.stop()
        super.onDestroy()
    }

    // ------------------------------------------------------------------ the conversation

    /** The big button, a tap on the sheep or his wake word. */
    private fun onTalkPressed() {
        val c = agentChat ?: run {
            setStatus("No ElevenLabs agent: add ELEVENLABS_AGENT_ID to include/secrets.h and rebuild.")
            return
        }
        if (!c.active) {
            if (!audio.ready && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)
                return
            }
            if (link.connected && mind.asleep) {               // tapped awake: dazed in his first answer
                mind.justWoke = true
                mind.state = "idle"
                link.state("idle")
            }
            mind.newUtterance()
            kidBubble = null
        }
        c.tap()
    }

    /** A tap on the sheep; woke = he was asleep (the device already woke him up). */
    private fun onSheepTapped(woke: Boolean) {
        if (woke) { mind.justWoke = true; mind.state = "idle" }
        onTalkPressed()
    }

    private val agentHost = object : AgentChat.Host {
        override fun phase(p: AgentChat.Phase) {
            phase = when (p) {
                AgentChat.Phase.IDLE -> Phase.IDLE
                AgentChat.Phase.CONNECTING, AgentChat.Phase.THINKING -> Phase.THINKING
                AgentChat.Phase.LISTENING -> Phase.LISTENING
                AgentChat.Phase.SPEAKING -> Phase.SPEAKING
            }
            when (p) {
                AgentChat.Phase.IDLE -> {}
                AgentChat.Phase.CONNECTING -> { setStatus("Connecting to the agent…"); talkButton.text = "End chat" }
                AgentChat.Phase.LISTENING -> { setStatus("Listening… (press to end the chat)"); talkButton.text = "End chat" }
                AgentChat.Phase.THINKING -> { setStatus("Thinking… (press to interrupt)"); talkButton.text = "Interrupt" }
                AgentChat.Phase.SPEAKING -> { setStatus("Talking… (press to interrupt)"); talkButton.text = "Interrupt" }
            }
        }

        override fun userText(text: String, final: Boolean) {
            if (text.isBlank()) return
            val b = kidBubble ?: addBubble("", fromSheep = false).also { kidBubble = it }
            b.text = text
            scrollDown()
            if (final) { kidBubble = null; mind.newUtterance() }
        }

        override fun toolCall(line: String) {
            val tv = TextView(this@MainActivity).apply {
                text = line
                textSize = 12f
                typeface = Typeface.MONOSPACE
                setTextColor(Color.parseColor(if (line.contains("✗")) "#B91C1C" else "#7A6A50"))
                setPadding(dp(14), dp(2), dp(14), dp(2))
            }
            chat.addView(tv, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(4) })
            scrollDown()
        }

        override fun sheepText(text: String) {
            if (text.isNotBlank()) addBubble(text, fromSheep = true)
        }

        override fun idle(message: String) {
            kidBubble = null
            talkButton.text = "Talk to Lan Yangyang"
            setStatus(message)
        }
    }

    private fun sheepAudioReady(ready: Boolean) {
        if (!ready) {
            agentChat?.sheepLost()
            sheepVoice.lost()                                  // don't wait for a reply that cannot end
        }
        (window.decorView.findViewWithTag<TextView>("voiceText"))?.text = if (ready) "🔊 Sheep speaker" else "🔊 Phone"
    }

    // ------------------------------------------------------------------ voice test

    /**
     * Records [fromSheep] = the Yoke Voice microphone, or the phone's microphone, then plays the
     * recording from the Yoke Voice speaker. Press again to stop recording early (8 s at most).
     */
    private fun voiceTest(fromSheep: Boolean, button: Button) {
        if (testRecording) { testRecording = false; return }      // second press: stop and play
        if (phase != Phase.IDLE) { setStatus("Busy: try again in a moment"); return }
        if (!audio.ready) { setStatus("Test: the sheep's speaker is not connected (Yoke Voice / hotspot)"); return }
        if (!fromSheep && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)
            return
        }
        sheepVoice.stop()
        testRecording = true
        val label = button.text
        button.text = "⏹ Stop and play"
        testButtons.filter { it !== button }.forEach { it.isEnabled = false }
        setStatus(if (fromSheep) "Test: speak to the sheep…" else "Test: speak to the phone…")
        link.state("listen")
        Thread({
            val pcm = if (fromSheep) recordSheep() else recordPhone()
            ui.post {
                testRecording = false
                button.text = label
                testButtons.forEach { it.isEnabled = true }
                link.state("idle")
                if (pcm.isEmpty()) { setStatus("Test: nothing was recorded"); return@post }
                val ms = pcm.size * 1000L / Pcm.RATE
                var peak = 0
                pcm.forEach { peak = maxOf(peak, kotlin.math.abs(it.toInt())) }
                setStatus("Test: recorded ${ms} ms (peak ${peak * 100 / 32768}%), playing on the sheep's speaker…")
                sheepVoice.playPcm(pcm)
            }
        }, "voice-test").start()
    }

    private fun recordSheep(): ShortArray {
        val out = ArrayList<ShortArray>()
        sheepMic.begin()
        link.mic(true)
        val t0 = System.currentTimeMillis()
        while (testRecording && System.currentTimeMillis() - t0 < TEST_MS) {
            val c = sheepMic.next() ?: break
            if (c.isNotEmpty()) out.add(c)
        }
        link.mic(false)
        sheepMic.end()
        return join(out)
    }

    @android.annotation.SuppressLint("MissingPermission")
    private fun recordPhone(): ShortArray {
        val out = ArrayList<ShortArray>()
        val min = AudioRecord.getMinBufferSize(Pcm.RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
        val mic = AudioRecord(MediaRecorder.AudioSource.MIC, Pcm.RATE, AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT, maxOf(min, 6400))
        if (mic.state != AudioRecord.STATE_INITIALIZED) { mic.release(); return ShortArray(0) }
        val buf = ShortArray(1600)
        mic.startRecording()
        val t0 = System.currentTimeMillis()
        while (testRecording && System.currentTimeMillis() - t0 < TEST_MS) {
            val n = mic.read(buf, 0, buf.size)
            if (n < 0) break
            if (n > 0) out.add(buf.copyOf(n))
        }
        mic.stop()
        mic.release()
        return join(out)
    }

    private fun join(parts: List<ShortArray>): ShortArray {
        val all = ShortArray(parts.sumOf { it.size })
        var p = 0
        for (c in parts) { c.copyInto(all, p); p += c.size }
        return all
    }

    // ------------------------------------------------------------------ screen

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun buildUi() {
        root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.parseColor("#FFF8E1"))
            setPadding(dp(16), dp(20), dp(16), dp(16))
        }

        val top = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        top.addView(TextView(this).apply {
            text = "Lan Yangyang"
            textSize = 26f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.parseColor("#8A5A00"))
        }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        dot = View(this).apply { background = circle("#B0B0B0") }
        top.addView(dot, LinearLayout.LayoutParams(dp(12), dp(12)).apply { rightMargin = dp(6) })
        top.addView(TextView(this).apply {
            id = View.generateViewId()
            tag = "linkText"
            text = "Sheep offline"
            textSize = 13f
            setTextColor(Color.parseColor("#7A6A50"))
        })
        top.addView(TextView(this).apply {
            tag = "voiceText"
            text = "🔊 Phone"
            textSize = 13f
            setTextColor(Color.parseColor("#7A6A50"))
            setPadding(dp(10), 0, 0, 0)
        })
        studioButton = Button(this).apply {
            text = "🎬 Studio"
            textSize = 12f
            isAllCaps = false
            setTextColor(Color.parseColor("#4A3000"))
            background = GradientDrawable().apply {
                cornerRadius = dp(14).toFloat()
                setColor(Color.parseColor("#FDE68A"))
            }
            setOnClickListener { toggleStudio() }
        }
        top.addView(studioButton, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(34)).apply {
            leftMargin = dp(8)
        })
        root.addView(top)

        status = TextView(this).apply {
            textSize = 13f
            setTextColor(Color.parseColor("#A0522D"))
            setPadding(0, dp(6), 0, dp(6))
        }
        root.addView(status)

        tests = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        for ((label, fromSheep) in listOf("🎙 Test sheep mic" to true, "📱 Test phone mic" to false)) {
            val b = Button(this).apply {
                text = label
                textSize = 13f
                isAllCaps = false
                setTextColor(Color.parseColor("#4A3000"))
                background = GradientDrawable().apply {
                    cornerRadius = dp(18).toFloat()
                    setColor(Color.parseColor("#FDE68A"))
                }
            }
            b.setOnClickListener { voiceTest(fromSheep, b) }
            testButtons.add(b)
            tests.addView(b, LinearLayout.LayoutParams(0, dp(44), 1f).apply { marginEnd = dp(6) })
        }
        root.addView(tests)

        chat = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        scroll = ScrollView(this).apply { addView(chat) }
        root.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))

        talkButton = Button(this).apply {
            text = "Talk to Lan Yangyang"
            textSize = 20f
            setTextColor(Color.parseColor("#4A3000"))
            isAllCaps = false
            background = GradientDrawable().apply {
                cornerRadius = dp(40).toFloat()
                setColor(Color.parseColor("#FACC15"))
            }
            setOnClickListener { onTalkPressed() }
        }
        root.addView(talkButton, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(80)).apply {
            topMargin = dp(12)
        })
        setContentView(root)
    }

    /** Chat <-> studio (plays each state, emotion, action and reaction on the sheep). */
    private fun toggleStudio() {
        val p = studio ?: StudioPanel(this, link) { agentChat?.active == true }.also {
            studio = it
            it.view.visibility = View.GONE
            root.addView(it.view, 2, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
        }
        val show = p.view.visibility != View.VISIBLE
        if (show && agentChat?.active == true) { setStatus("End the chat first"); return }
        p.view.visibility = if (show) View.VISIBLE else View.GONE
        for (v in listOf(tests, scroll, talkButton)) v.visibility = if (show) View.GONE else View.VISIBLE
        studioButton.text = if (show) "💬 Chat" else "🎬 Studio"
        if (show) setStatus(if (link.connected) "" else "The sheep is offline: press 开始 on the board")
    }

    private fun circle(color: String) = GradientDrawable().apply {
        shape = GradientDrawable.OVAL
        setColor(Color.parseColor(color))
    }

    private fun showLink(on: Boolean) {
        dot.background = circle(if (on) "#22C55E" else "#B0B0B0")
        (window.decorView.findViewWithTag<TextView>("linkText"))?.text = if (on) "Sheep connected" else "Sheep offline"
        if (on) link.clock(Mind.hourNow())                     // his daily rhythm
        // mid-conversation: bring him back to it; idle: leave him alone (he may be asleep)
        if (on && phase != Phase.IDLE) link.state(when (phase) {
            Phase.LISTENING -> "listen"; Phase.THINKING -> "think"; else -> "talk"
        })
    }

    private fun addBubble(text: String, fromSheep: Boolean): TextView {
        val tv = TextView(this).apply {
            this.text = text
            textSize = 18f
            setTextColor(Color.parseColor("#3A2A20"))
            setPadding(dp(14), dp(10), dp(14), dp(10))
            background = GradientDrawable().apply {
                cornerRadius = dp(18).toFloat()
                setColor(Color.parseColor(if (fromSheep) "#FFE58A" else "#FFFFFF"))
            }
        }
        val lp = LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(8)
            gravity = if (fromSheep) Gravity.START else Gravity.END
            if (fromSheep) rightMargin = dp(48) else leftMargin = dp(48)
        }
        chat.addView(tv, lp)
        scrollDown()
        return tv
    }

    private fun scrollDown() = scroll.post { scroll.fullScroll(View.FOCUS_DOWN) }

    private fun setStatus(s: String) { status.text = s }
}
