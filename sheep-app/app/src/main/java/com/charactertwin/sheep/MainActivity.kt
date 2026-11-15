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
 * 懒羊羊, your AI buddy. The phone hears (Ears), thinks (Brain) and speaks (Mouth); the RootMaker
 * shows the sheep doing it (SheepLink). One question at a time: press the button (or tap the
 * sheep on the device), talk, and it answers.
 *
 *   tap ─► listen ─(words: nod, keyword reactions)─► think ─► talk ─(each word: mouth, tags: feelings
 *   and scenes)─► idle
 *
 * The sheep lives on his own in between (src/character drives): the phone keeps his drives (Mind),
 * gives them to the brain, and says his lines when he does something by himself (woken up grumpy,
 * bored, hungry). Tapping him awake: he denies he was asleep first, then listens.
 *
 * When the RootMaker has its Yoke Voice module (src/voice.h), the sheep hears with his own
 * microphone (SheepMic -> Ears) and talks from his own speaker (SheepVoice); the chip's wake word
 * works like a tap. Without it, the phone's microphone and speaker do it (Ears, Mouth).
 */
class MainActivity : Activity() {

    companion object { private const val TEST_MS = 8000L }

    private enum class Phase { IDLE, LISTENING, THINKING, SPEAKING }

    private val ui = Handler(Looper.getMainLooper())
    private var phase = Phase.IDLE

    private lateinit var link: SheepLink
    private lateinit var ears: Ears
    private lateinit var brain: Brain
    private lateinit var mouth: Mouth
    private lateinit var audio: SheepAudio
    private lateinit var sheepVoice: SheepVoice
    private val sheepMic = SheepMic()
    private lateinit var voice: Voice            // the one saying the current reply
    private var sheepEars = false               // listening with the sheep's microphone
    @Volatile private var testRecording = false  // the voice test is recording
    private var testButtons = ArrayList<Button>()

    private lateinit var chat: LinearLayout
    private lateinit var scroll: ScrollView
    private lateinit var status: TextView
    private lateinit var dot: View
    private lateinit var talkButton: Button

    private var kidBubble: TextView? = null      // what the child is saying (live)
    private var sheepBubble: TextView? = null    // what the sheep is saying (grows per sentence)
    private val mind = Mind()
    private var lastNod = 0L
    private var sleepAfter = false              // the reply said [睡觉]: he goes to sleep when it is said
    private var afterTalk: (() -> Unit)? = null  // what to do when his own line is said (listen after waking)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        buildUi()

        link = SheepLink(8080,
            onConnected = { on -> ui.post { showLink(on) } },
            onTap = { woke -> ui.post { onSheepTapped(woke) } },
            onStatus = { st, d -> mind.update(st, d) },
            onEvent = { ev -> ui.post { onSheepEvent(ev) } })
        ears = Ears(this,
            onPartial = { t -> heardPartial(t) },
            onFinal = { t -> heardFinal(t) },
            onFail = { msg -> earsFailed(msg) })
        brain = Brain(Secrets.QWEN_API_KEY)
        mouth = Mouth(this,
            onTalk = { ui.post { startedTalking() } },
            onWord = { link.word() },
            onQuiet = { ui.post { doneTalking() } },
            onCue = { cue -> ui.post { sendCue(cue) } })
        voice = mouth
        audio = SheepAudio(8081, object : SheepAudio.Listener {
            override fun onReady(ready: Boolean) = ui.post { sheepAudioReady(ready) }.let {}
            override fun onOpus(packet: ByteArray) = sheepMic.opus(packet)
            override fun onRecordEnd() = sheepMic.recordEnded()
            override fun onWake() = ui.post { if (phase == Phase.IDLE) onTalkPressed() }.let {}
            override fun onPlayStart(epoch: Int) = sheepVoice.playStarted(epoch)
            override fun onMark(id: Int) = sheepVoice.markReached(id)
            override fun onPlayDone(epoch: Int) = sheepVoice.playDone(epoch)
        })
        sheepVoice = SheepVoice(this, audio, link,
            onTalk = { ui.post { startedTalking() } },
            onQuiet = { ui.post { doneTalking() } },
            onCue = { cue -> ui.post { sendCue(cue) } })

        link.start()
        audio.start()
        brain.warm()
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)

        addBubble("嘻嘻，我是懒羊羊！按下面的大按钮，跟我说说话吧～", fromSheep = true)
        if (Secrets.QWEN_API_KEY.isBlank()) setStatus("没有 Qwen 密钥：在 include/secrets.h 里加 QWEN_API_KEY 再编译。")
        else if (!ears.available) setStatus("手机里没有语音模型：用 adb 放到 files/models/asr（见 README）。")
        else {
            setStatus("懒羊羊的耳朵在准备…")
            ears.load { ok -> setStatus(if (ok) "" else "语音模型加载失败") }
        }
    }

    override fun onDestroy() {
        ears.stop()
        mouth.shutdown()
        sheepVoice.shutdown()
        audio.stop()
        link.stop()
        super.onDestroy()
    }

    // ------------------------------------------------------------------ the conversation

    /** The big button. */
    private fun onTalkPressed() {
        when {
            phase == Phase.LISTENING -> ears.finish()         // done talking: use what was heard
            phase == Phase.IDLE && link.connected && mind.asleep -> {
                link.state("idle")                            // wakes him (grumpy when still sleepy)
                wakeThenListen()
            }
            else -> startListening()                          // also interrupts thinking or talking
        }
    }

    /** A tap on the sheep; woke = he was asleep (the device already woke him up). */
    private fun onSheepTapped(woke: Boolean) {
        if (woke && phase == Phase.IDLE) wakeThenListen() else onTalkPressed()
    }

    /** "啊？我没睡！" first, then he listens. */
    private fun wakeThenListen() {
        mind.justWoke = true
        mind.state = "idle"
        val line = if (mind.sleepy > 0.3f) mind.lineFor("woke_grumpy") else null
        if (line == null) startListening() else speakLine(line) { startListening() }
    }

    /** Something he did by himself (src/character events). */
    private fun onSheepEvent(ev: String) {
        if (ev == "woke_grumpy" || ev == "woke" && mind.justWoke) return   // our own wake-up: handled
        if (phase != Phase.IDLE || mind.quietHours()) return
        val line = mind.lineFor(ev) ?: return
        speakLine(line, null)
    }

    /** His own short line (with tags) through the same voice and body path as the brain's replies. */
    private fun speakLine(line: String, after: (() -> Unit)?) {
        brain.cancel()
        stopVoice()
        phase = Phase.THINKING
        afterTalk = after
        sheepBubble = addBubble("", fromSheep = true)
        pickVoice()
        voice.begin()
        var chars = 0
        for (s in Brain.Cutter.split(line)) {
            sheepBubble?.append(s.text)
            chars += s.text.length
            if (voice.ok) voice.say(s.text, s.cues) else s.cues.forEach { sendCue(it.second) }
        }
        if (voice.ok) voice.finish() else silentTalk(chars)
    }

    /** A tag reached by the voice -> the sheep's body. */
    private fun sendCue(cue: Brain.Cue) {
        if (phase != Phase.SPEAKING && phase != Phase.THINKING) return
        when (cue.kind) {
            'e' -> link.emotion(cue.name, cue.i)
            'a' -> link.ask(cue.name)
            's' -> if (cue.name == "sleep") sleepAfter = true
        }
    }

    private fun startListening() {
        if (!ears.available) { setStatus("手机里没有语音模型：用 adb 放到 files/models/asr（见 README）。"); return }
        val useSheep = audio.ready
        if (!useSheep && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)
            return
        }
        brain.cancel()
        stopVoice()
        afterTalk = null
        sleepAfter = false
        sheepBubble = null
        kidBubble = null
        mind.newUtterance()
        phase = Phase.LISTENING
        link.state("listen")
        micOff()
        if (useSheep) {
            sheepEars = true
            sheepMic.begin()
            link.mic(true)                                    // after the hush: the sheep stops talking first
            ears.startFrom(sheepMic)
        } else {
            ears.start()
        }
        setStatus("懒羊羊在听…（说完再按一下，或者停一下就好）")
        talkButton.text = "说完了"
    }

    private fun heardPartial(text: String) {
        if (phase != Phase.LISTENING) return
        val b = kidBubble ?: addBubble("", fromSheep = false).also { kidBubble = it }
        b.text = text
        scrollDown()
        val now = System.currentTimeMillis()
        val react = mind.reactTo(text)                         // 蛋糕! 灰太狼! - he reacts while you speak
        if (react != null) link.react(react)
        else if (now - lastNod > 700) { lastNod = now; link.nod() }  // "mm-hmm" as the words come in
    }

    private fun heardFinal(text: String) {
        if (phase != Phase.LISTENING) return
        micOff()
        if (text.isBlank()) {
            kidBubble?.let { chat.removeView(it) }
            kidBubble = null
            backToIdle("没听清，再按一下试试？")
            return
        }
        (kidBubble ?: addBubble("", fromSheep = false)).text = text
        kidBubble = null
        phase = Phase.THINKING
        link.state("think")
        setStatus("懒羊羊在想…")
        talkButton.text = "按一下，跟懒羊羊说话"
        pickVoice()
        voice.begin()
        mind.reactTo(text)?.let { link.react(it) }             // a keyword only the final text had
        val feel = mind.describe()
        mind.justWoke = false
        brain.ask(text, feel, object : Brain.Reply {
            override fun onSentence(s: Brain.Sentence) {
                ui.post {
                    if (phase != Phase.THINKING && phase != Phase.SPEAKING) return@post
                    val b = sheepBubble ?: addBubble("", fromSheep = true).also { sheepBubble = it }
                    b.append(s.text)
                    scrollDown()
                    if (voice.ok) voice.say(s.text, s.cues) else s.cues.forEach { sendCue(it.second) }
                }
            }
            override fun onDone() {
                ui.post {
                    if (phase != Phase.THINKING && phase != Phase.SPEAKING) return@post
                    if (voice.ok) voice.finish() else silentTalk(sheepBubble?.text?.length ?: 0)
                }
            }
            override fun onError(message: String) {
                ui.post {
                    if (phase != Phase.THINKING) return@post
                    addBubble("哎呀，我的脑袋有点晕…（$message）", fromSheep = true)
                    link.emotion("sad", 0.4f)
                    backToIdle(message)
                }
            }
        })
    }

    private fun startedTalking() {
        if (phase != Phase.THINKING) return
        phase = Phase.SPEAKING
        link.state("talk")                                    // the feeling comes with the first cue
        setStatus("懒羊羊在说话…（按一下可以打断）")
    }

    private fun doneTalking() {
        if (phase != Phase.SPEAKING && phase != Phase.THINKING) return
        val next = afterTalk
        afterTalk = null
        if (next != null) next() else backToIdle("")
    }

    /** No voice on this phone: the sheep still "talks" for about as long as the text. */
    private fun silentTalk(chars: Int) {
        startedTalking()
        ui.postDelayed({ doneTalking() }, (600L + chars * 180L).coerceAtMost(12000L))
    }

    private fun backToIdle(msg: String) {
        phase = Phase.IDLE
        micOff()
        if (sleepAfter) {                                     // "晚安": he really falls asleep
            sleepAfter = false
            mind.state = "sleep"
            link.state("sleep")
        } else {
            link.state("idle")                                // a happy mood bounces first (on the device)
        }
        talkButton.text = "按一下，跟懒羊羊说话"
        setStatus(msg)
    }

    private fun earsFailed(msg: String) {
        if (phase != Phase.LISTENING) return
        micOff()
        backToIdle(msg)
    }

    // ------------------------------------------------------------------ the sheep's own mic and speaker

    /** The sheep's speaker when it is there, else the phone's (chosen per reply). */
    private fun pickVoice() { voice = if (sheepVoice.ok) sheepVoice else mouth }

    private fun stopVoice() {
        mouth.stop()
        sheepVoice.stop()
    }

    private fun micOff() {
        if (!sheepEars) return
        sheepEars = false
        sheepMic.end()
        link.mic(false)
    }

    private fun sheepAudioReady(ready: Boolean) {
        if (!ready) {
            if (voice === sheepVoice) sheepVoice.lost()          // don't wait for a reply that cannot end
            if (sheepEars && phase == Phase.LISTENING) ears.finish()
        }
        (window.decorView.findViewWithTag<TextView>("voiceText"))?.text = if (ready) "🔊 小羊的喇叭" else "🔊 手机"
    }

    // ------------------------------------------------------------------ voice test

    /**
     * Records [fromSheep] = the Yoke Voice microphone, or the phone's microphone, then plays the
     * recording from the Yoke Voice speaker. Press again to stop recording early (8 s at most).
     */
    private fun voiceTest(fromSheep: Boolean, button: Button) {
        if (testRecording) { testRecording = false; return }      // second press: stop and play
        if (phase != Phase.IDLE) { setStatus("懒羊羊在忙，等一下再试"); return }
        if (!audio.ready) { setStatus("测试：小羊的喇叭没连上（Yoke Voice / 热点）"); return }
        if (!fromSheep && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), 1)
            return
        }
        stopVoice()
        testRecording = true
        val label = button.text
        button.text = "⏹ 停止并播放"
        testButtons.filter { it !== button }.forEach { it.isEnabled = false }
        setStatus(if (fromSheep) "测试：对着小羊说话…" else "测试：对着手机说话…")
        link.state("listen")
        Thread({
            val pcm = if (fromSheep) recordSheep() else recordPhone()
            ui.post {
                testRecording = false
                button.text = label
                testButtons.forEach { it.isEnabled = true }
                link.state("idle")
                if (pcm.isEmpty()) { setStatus("测试：没录到声音"); return@post }
                val ms = pcm.size * 1000L / Pcm.RATE
                var peak = 0
                pcm.forEach { peak = maxOf(peak, kotlin.math.abs(it.toInt())) }
                setStatus("测试：录了 ${ms} ms（最大音量 ${peak * 100 / 32768}%），小羊的喇叭在播放…")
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
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.parseColor("#FFF8E1"))
            setPadding(dp(16), dp(20), dp(16), dp(16))
        }

        val top = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        top.addView(TextView(this).apply {
            text = "懒羊羊"
            textSize = 26f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.parseColor("#8A5A00"))
        }, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
        dot = View(this).apply { background = circle("#B0B0B0") }
        top.addView(dot, LinearLayout.LayoutParams(dp(12), dp(12)).apply { rightMargin = dp(6) })
        top.addView(TextView(this).apply {
            id = View.generateViewId()
            tag = "linkText"
            text = "小羊没连上"
            textSize = 13f
            setTextColor(Color.parseColor("#7A6A50"))
        })
        top.addView(TextView(this).apply {
            tag = "voiceText"
            text = "🔊 手机"
            textSize = 13f
            setTextColor(Color.parseColor("#7A6A50"))
            setPadding(dp(10), 0, 0, 0)
        })
        root.addView(top)

        status = TextView(this).apply {
            textSize = 13f
            setTextColor(Color.parseColor("#A0522D"))
            setPadding(0, dp(6), 0, dp(6))
        }
        root.addView(status)

        val tests = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        for ((label, fromSheep) in listOf("🎙 小羊录音 → 小羊播放" to true, "📱 手机录音 → 小羊播放" to false)) {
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
            text = "按一下，跟懒羊羊说话"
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

    private fun circle(color: String) = GradientDrawable().apply {
        shape = GradientDrawable.OVAL
        setColor(Color.parseColor(color))
    }

    private fun showLink(on: Boolean) {
        dot.background = circle(if (on) "#22C55E" else "#B0B0B0")
        (window.decorView.findViewWithTag<TextView>("linkText"))?.text = if (on) "小羊连上了" else "小羊没连上"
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
