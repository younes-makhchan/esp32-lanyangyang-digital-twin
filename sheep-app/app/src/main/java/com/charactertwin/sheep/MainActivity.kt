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
import android.widget.FrameLayout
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

    companion object {
        private const val TEST_MS = 8000L
        private const val MAX_LINES = 120
    }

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
    private lateinit var settingsButton: Button
    private lateinit var settings: View          // the settings page (mic & speaker, fast turn, volume, tests)
    private lateinit var bottom: LinearLayout    // the cake + talk buttons
    private var studio: StudioPanel? = null      // the reaction studio, made on first use
    private lateinit var stage: FrameLayout      // the whole screen: root + the flying cake on top
    private lateinit var cakeMode: CakeMode      // tilt the phone, the cake slides to the sheep
    private var cakeGivenAt = 0L
    private var cakeStory: CakeStory? = null     // his lines in cake mode (volume-down), made once the link exists                 // when the child last slid a cake off the phone

    private var kidBubble: TextView? = null      // what the child is saying (live)
    private val mind = Mind()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        volume = getSharedPreferences("sheep", MODE_PRIVATE).getInt("volume", 6).coerceIn(1, 6)
        buildUi()

        link = SheepLink(17380,
            onConnected = { on -> ui.post { showLink(on) } },
            onTap = { ui.post { onSheepTapped() } },
            onStatus = { st, d, did -> mind.update(st, d, did) },
            onEvent = { name -> ui.post { onSheepEvent(name) } },
            onShown = { _ -> ui.post { refreshTalkButton() } })
        audio = SheepAudio(17381, object : SheepAudio.Listener {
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
            // the saved settings (the screen was built before the chat existed)
            agentChat?.setTurn(fastTurn, turnSilence, LocalEars.modelDir(this))
            agentChat?.setAudioMode(audioMode)
        }

        cakeStory = CakeStory(this, link)
        link.start()
        audio.start()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)

        addBubble("Hi! I'm Lan Yangyang. Press the big button and talk to me!", fromSheep = true)
        if (agentChat == null) setStatus("No ElevenLabs agent: add ELEVENLABS_AGENT_ID to include/secrets.h and rebuild.")
    }

    /** Things the sheep did by himself; for now: a cake from the board's button. */
    private fun onSheepEvent(name: String) {
        when (name) {
            "cake", "cake_full" -> {
                val mine = System.currentTimeMillis() - cakeGivenAt < 5000
                addBubble(when {
                    name == "cake_full" -> "🍰 Another cake… he is getting full"
                    mine -> "🍰 You gave him a cake!"
                    else -> "🍰 A cake fell from the sky!"
                }, fromSheep = false)
                agentChat?.cake(full = name == "cake_full")
            }
        }
    }

    override fun onPause() { super.onPause(); cakeMode.pause() }
    override fun onResume() { super.onResume(); cakeMode.resume() }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        if (cakeMode.isOpen) { cakeStory?.stop(); cakeMode.close() } else @Suppress("DEPRECATION") super.onBackPressed()
    }

    /** In cake mode the volume-down button starts his story again (nothing shows on screen, for a video). */
    override fun onKeyDown(keyCode: Int, event: android.view.KeyEvent): Boolean {
        if (keyCode == android.view.KeyEvent.KEYCODE_VOLUME_DOWN && cakeMode.isOpen) {
            if (event.repeatCount == 0) cakeStory?.start()
            return true
        }
        return super.onKeyDown(keyCode, event)
    }

    override fun onDestroy() {
        // each one on its own: one failing must never leave the ports 17380 / 17381 taken
        runCatching { agentChat?.shutdown() }
        runCatching { phoneSpeaker?.shutdown() }
        runCatching { sheepVoice.shutdown() }
        runCatching { audio.stop() }
        runCatching { link.stop() }
        super.onDestroy()
    }

    // ------------------------------------------------------------------ the conversation

    /** The big button, a tap on the sheep or his wake word. */
    /** Idle: "Start Lan Yangyang" while the board waits on its home page, else "Talk to Lan Yangyang". */
    private fun refreshTalkButton() {
        if (phase != Phase.IDLE) return
        talkButton.text = if (link.connected && !link.shown) "▶ Start Lan Yangyang" else "Talk to Lan Yangyang"
    }

    private fun onTalkPressed() {
        if (phase == Phase.IDLE && link.connected && !link.shown) {   // first press: he appears on the board
            link.show()
            setStatus("Here he comes!")
            talkButton.text = "Talk to Lan Yangyang"
            return
        }
        val c = agentChat ?: run {
            setStatus("No ElevenLabs agent: add ELEVENLABS_AGENT_ID to include/secrets.h and rebuild.")
            return
        }
        if (!c.active) {
            if (!audio.ready && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)
                return
            }
            mind.newUtterance()
            kidBubble = null
        }
        c.tap()
    }

    /** A tap on the sheep. */
    private fun onSheepTapped() = onTalkPressed()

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
                visibility = if (line.contains("✗")) View.VISIBLE else View.GONE   // only errors: the chat stays clean
                setTextColor(Color.parseColor(if (line.contains("✗")) "#B91C1C" else "#7A6A50"))
                setPadding(dp(14), dp(2), dp(14), dp(2))
            }
            chat.addView(tv, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(4) })
            scrollDown()
        }

        override fun sheepText(text: String) {
            // a reply cut off by an interruption comes as "..." or a few dots: not worth a bubble
            if (text.any { it.isLetterOrDigit() }) addBubble(text, fromSheep = true)
        }

        override fun idle(message: String) {
            kidBubble = null
            talkButton.text = "Talk to Lan Yangyang"
            refreshTalkButton()
            setStatus(message)
        }
    }

    private fun sheepAudioReady(ready: Boolean) {
        if (!ready) {
            agentChat?.sheepLost()
            sheepVoice.lost()                                  // don't wait for a reply that cannot end
        }
        showVoice()
    }

    /** Which mic and speaker the next chat uses (the setting and what is connected). */
    private fun showVoice() {
        val sheep = when (audioMode) {
            AgentChat.AUDIO_PHONE -> false
            AgentChat.AUDIO_SHEEP -> true
            else -> this::audio.isInitialized && audio.ready
        }
        val missing = audioMode == AgentChat.AUDIO_SHEEP && !(this::audio.isInitialized && audio.ready)
        (window.decorView.findViewWithTag<TextView>("voiceText"))?.text =
            if (missing) "· 🎤 sheep (not connected)" else if (sheep) "· 🎤 sheep" else "· 🎤 phone"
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

    // colours and sizes (48 dp: Android's smallest comfortable touch target)
    private val cream = Color.parseColor("#FFF8E1")
    private val yellow = Color.parseColor("#FDE68A")
    private val gold = Color.parseColor("#FACC15")
    private val brown = Color.parseColor("#4A3000")
    private val soft = Color.parseColor("#7A6A50")
    private val selected = Color.parseColor("#F59E0B")

    private fun rounded(color: Int, r: Int = 24) = GradientDrawable().apply { cornerRadius = dp(r).toFloat(); setColor(color) }

    private fun button(label: String, size: Float = 15f, color: Int = yellow) = Button(this).apply {
        text = label
        textSize = size
        isAllCaps = false
        setTextColor(brown)
        setPadding(dp(14), 0, dp(14), 0)
        background = rounded(color)
        stateListAnimator = null
    }

    private fun label(text: String, size: Float = 15f, bold: Boolean = false, color: Int = brown) = TextView(this).apply {
        this.text = text
        textSize = size
        setTextColor(color)
        if (bold) setTypeface(typeface, Typeface.BOLD)
    }

    /** A row of choices; [pick] is told which one was tapped. Returns a function that shows the chosen one. */
    private fun segmented(parent: LinearLayout, names: List<String>, pick: (Int) -> Unit): (Int, Boolean) -> Unit {
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        val buttons = names.mapIndexed { i, n ->
            button(n, 15f).also { b ->
                b.setOnClickListener { pick(i) }
                row.addView(b, LinearLayout.LayoutParams(0, dp(48), 1f).apply { if (i > 0) leftMargin = dp(6) })
            }
        }
        parent.addView(row, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(8) })
        return { chosen, enabled ->
            buttons.forEachIndexed { i, b ->
                b.background = rounded(if (i == chosen) selected else yellow)
                b.setTypeface(null, if (i == chosen) Typeface.BOLD else Typeface.NORMAL)
                b.alpha = if (enabled) 1f else 0.45f
            }
        }
    }

    private lateinit var showAudio: (Int, Boolean) -> Unit
    private lateinit var showFast: (Int, Boolean) -> Unit
    private lateinit var showSilence: (Int, Boolean) -> Unit
    private val silences = listOf(0.4f, 0.6f, 0.8f, 1.0f)

    private fun buildUi() {
        stage = FrameLayout(this)
        root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(cream)
            setPadding(dp(16), dp(20), dp(16), dp(16))
        }

        // ---- header: title + connection, then Settings and Studio
        val top = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val titles = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        titles.addView(label("Lan Yangyang", 26f, bold = true, color = Color.parseColor("#8A5A00")).apply {
            maxLines = 1
            ellipsize = android.text.TextUtils.TruncateAt.END
        })
        val conn = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        dot = View(this).apply { background = circle("#B0B0B0") }
        conn.addView(dot, LinearLayout.LayoutParams(dp(10), dp(10)).apply { rightMargin = dp(6) })
        conn.addView(label("Sheep offline", 13f, color = soft).apply { tag = "linkText"; maxLines = 1 })
        conn.addView(label("", 13f, color = soft).apply { tag = "voiceText"; maxLines = 1; setPadding(dp(10), 0, 0, 0) })
        titles.addView(conn)
        top.addView(titles, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        settingsButton = button("⚙️", 18f).apply {
            contentDescription = "Settings"
            setPadding(0, 0, 0, 0)
            setOnClickListener { toggleSettings() }
        }
        top.addView(settingsButton, LinearLayout.LayoutParams(dp(48), dp(48)).apply { leftMargin = dp(8) })
        studioButton = button("🎬 Studio", 14f).apply { setOnClickListener { toggleStudio() } }
        top.addView(studioButton, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, dp(48)).apply { leftMargin = dp(8) })
        root.addView(top)

        // ---- the chat
        chat = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(0, dp(4), 0, dp(8)) }
        scroll = ScrollView(this).apply { addView(chat); isVerticalScrollBarEnabled = false }
        root.addView(scroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f).apply { topMargin = dp(8) })

        // ---- the settings page (hidden; replaces the chat)
        settings = buildSettings().apply { visibility = View.GONE }
        root.addView(settings, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f).apply { topMargin = dp(8) })

        // ---- status line, then the cake and the big talk button (where the thumbs are)
        status = label("", 14f, color = Color.parseColor("#A0522D")).apply {
            gravity = Gravity.CENTER
            setPadding(0, dp(4), 0, dp(4))
        }
        root.addView(status, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        bottom = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        // the cake: its own screen, tilt the phone and it slides off the top to the sheep (CakeMode)
        bottom.addView(button("🍰 Cake mode", 16f).apply {
            // opening it starts his story (volume-down starts it again from the first line)
            setOnClickListener { cakeMode.open(); cakeStory?.start() }
        },
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(52)))
        talkButton = button("Talk to Lan Yangyang", 21f, gold).apply {
            background = rounded(gold, 40)
            setTypeface(typeface, Typeface.BOLD)
            setOnClickListener { onTalkPressed() }
        }
        bottom.addView(talkButton, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(80)).apply { topMargin = dp(10) })
        root.addView(bottom)

        // saved settings
        getSharedPreferences("sheep", MODE_PRIVATE).let {
            fastTurn = it.getBoolean("fast_turn", false)
            turnSilence = it.getFloat("turn_silence", 0.6f)
            audioMode = it.getInt("audio_mode", AgentChat.AUDIO_AUTO)
        }
        setTurn(fastTurn, turnSilence)
        setAudioMode(audioMode)
        stage.addView(root)
        cakeMode = CakeMode(this,
            canGive = { link.connected },
            onGive = { cakeGivenAt = System.currentTimeMillis(); cakeStory?.cakeSent() ?: link.cake() },
            onClose = { cakeStory?.stop(); cakeMode.close() })
        stage.addView(cakeMode, FrameLayout.LayoutParams(FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT))
        setContentView(stage)
        showVoice()                                      // (the label is found once the screen is shown)
    }

    /** The settings page: big choices, one short line each to say what it does. */
    private fun buildSettings(): View {
        val col = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(0, 0, 0, dp(12)) }
        fun section(title: String, help: String) {
            col.addView(label(title, 18f, bold = true), LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(18) })
            col.addView(label(help, 14f, color = soft))
        }
        col.addView(label("Change these when no chat is on.", 14f, color = soft))

        section("🎤 Mic & speaker", "Auto: the sheep's when it is connected, else the phone's.")
        showAudio = segmented(col, listOf("Auto", "Sheep", "Phone")) { setAudioMode(it) }

        section("⚡ Fast turn", "On: the phone decides when you have finished talking, so he answers sooner.")
        showFast = segmented(col, listOf("Off", "On")) { setTurn(it == 1, turnSilence) }
        section("Silence before he answers", "With fast turn: how long you stay quiet before your words are sent.")
        showSilence = segmented(col, silences.map { "%.1f s".format(it) }) { setTurn(fastTurn, silences[it]) }

        section("🔉 Sheep's speaker volume", "Only the sheep's own speaker (not the phone's).")
        val vol = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        vol.addView(button("−", 22f).apply { setPadding(0, 0, 0, 0); setOnClickListener { setVolume(volume - 1) } },
            LinearLayout.LayoutParams(dp(64), dp(48)))
        volumeText = label(volume.toString(), 20f, bold = true).apply { gravity = Gravity.CENTER }
        vol.addView(volumeText, LinearLayout.LayoutParams(dp(56), LinearLayout.LayoutParams.WRAP_CONTENT))
        vol.addView(button("+", 22f).apply { setPadding(0, 0, 0, 0); setOnClickListener { setVolume(volume + 1) } },
            LinearLayout.LayoutParams(dp(64), dp(48)))
        col.addView(vol, LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(8) })

        section("🔧 Tests", "Record a few seconds, then hear it on the sheep's speaker.")
        tests = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        for ((name, fromSheep) in listOf("🎙 Sheep mic" to true, "📱 Phone mic" to false)) {
            val b = button(name, 15f)
            b.setOnClickListener { voiceTest(fromSheep, b) }
            testButtons.add(b)
            tests.addView(b, LinearLayout.LayoutParams(0, dp(48), 1f).apply { if (testButtons.size > 1) leftMargin = dp(6) })
        }
        col.addView(tests, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(8) })
        return ScrollView(this).apply { addView(col) }
    }

    /** Chat <-> settings. */
    private fun toggleSettings() {
        val show = settings.visibility != View.VISIBLE
        if (show) studio?.view?.visibility = View.GONE
        settings.visibility = if (show) View.VISIBLE else View.GONE
        scroll.visibility = if (show) View.GONE else View.VISIBLE
        bottom.visibility = if (show) View.GONE else View.VISIBLE
        studioButton.text = "🎬 Studio"
        settingsButton.text = if (show) "💬" else "⚙️"
        settingsButton.contentDescription = if (show) "Back to the chat" else "Settings"
        if (show) setStatus("")
    }

    /** Chat <-> studio (plays each state, emotion, action and reaction on the sheep). */
    private fun toggleStudio() {
        val p = studio ?: StudioPanel(this, link) { agentChat?.active == true }.also {
            studio = it
            it.view.visibility = View.GONE
            root.addView(it.view, 1, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
        }
        val show = p.view.visibility != View.VISIBLE
        if (show && agentChat?.active == true) { setStatus("End the chat first"); return }
        if (show) { settings.visibility = View.GONE; settingsButton.text = "⚙️" }
        p.view.visibility = if (show) View.VISIBLE else View.GONE
        scroll.visibility = if (show) View.GONE else View.VISIBLE
        bottom.visibility = if (show) View.GONE else View.VISIBLE
        studioButton.text = if (show) "💬 Chat" else "🎬 Studio"
        if (show) setStatus(if (link.connected) "" else "The sheep is offline: switch the board on (hotspot on, he joins by himself)")
    }

    private fun circle(color: String) = GradientDrawable().apply {
        shape = GradientDrawable.OVAL
        setColor(Color.parseColor(color))
    }

    /** FAST TURN (LocalEars): on / off and the silence after the child's last word, kept on the phone. Only
     *  between chats; on needs the speech model on the phone (LocalEars.modelDir). */
    private var fastTurn = false
    private var turnSilence = 0.6f
    private var audioMode = AgentChat.AUDIO_AUTO

    private fun setAudioMode(mode: Int) {
        val chat = agentChat
        if (chat != null && chat.active) {
            status.text = "End the chat first, then change the mic and speaker"
            return
        }
        if (chat != null && !chat.setAudioMode(mode)) return
        audioMode = mode
        showAudio(mode, true)
        showVoice()
        getSharedPreferences("sheep", MODE_PRIVATE).edit().putInt("audio_mode", mode).apply()
    }

    private fun setTurn(on: Boolean, silence: Float) {
        val chat = agentChat
        if (chat != null && chat.active) {
            status.text = "End the chat first, then change Fast turn"
            return
        }
        val model = LocalEars.available(this)
        val want = on && model
        if (on && !model) status.text = "Fast turn needs the speech model on the phone (see LocalEars.kt)"
        if (chat != null && !chat.setTurn(want, silence, LocalEars.modelDir(this))) return
        fastTurn = want
        turnSilence = silence
        showFast(if (fastTurn) 1 else 0, true)
        showSilence(silences.indexOf(turnSilence).coerceAtLeast(0), fastTurn)
        getSharedPreferences("sheep", MODE_PRIVATE).edit().putBoolean("fast_turn", fastTurn).putFloat("turn_silence", turnSilence).apply()
    }

    /** The sheep's speaker volume 1..6 (6 = loudest), kept on the phone. */
    private var volume = 6
    private lateinit var volumeText: TextView

    private fun setVolume(v: Int) {
        volume = v.coerceIn(1, 6)
        volumeText.text = volume.toString()
        getSharedPreferences("sheep", MODE_PRIVATE).edit().putInt("volume", volume).apply()
        link.volumeLevel(volume)
    }

    private fun showLink(on: Boolean) {
        dot.background = circle(if (on) "#22C55E" else "#B0B0B0")
        (window.decorView.findViewWithTag<TextView>("linkText"))?.text = if (on) "Sheep connected" else "Sheep offline"
        if (on) link.clock(Mind.hourNow())                     // his daily rhythm
        if (on) link.volumeLevel(volume)                       // the volume chosen here
        refreshTalkButton()
        // mid-conversation: bring him back to it; idle: leave him alone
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
        while (chat.childCount > MAX_LINES) chat.removeViewAt(0)   // a long session: keep the last ones
        scrollDown()
        return tv
    }

    private fun scrollDown() = scroll.post { scroll.fullScroll(View.FOCUS_DOWN) }

    private fun setStatus(s: String) { status.text = s }
}
