package com.charactertwin.sheep

import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors

/**
 * 懒羊羊's brain: Qwen on DashScope (OpenAI-compatible streaming chat), with the character's persona
 * plus how he feels right now (Mind.describe: sleepy, hungry... from the sheep's drives), so what he
 * says matches what his body does.
 *
 * The reply carries tags that are not spoken: [开心:2] = feeling + strength 1-3, [躲] = an action.
 * They can sit anywhere; each one is fired when the voice reaches it (Mouth), so he hides on
 * "灰太狼", not after the sentence. The text is cut into sentences as it streams in, so the voice can
 * start on the first one. Callbacks run on the brain's thread.
 */
// qwen-plus: on this account qwen-flash's free quota is used up (HTTP 403 AllocationQuota.FreeTierOnly).
class Brain(private val apiKey: String, private val model: String = "qwen-plus") {

    /** A tag: kind 'e' = emotion (name, intensity 0..1), 'a' = action (name), 's' = state after the reply ("sleep"). */
    data class Cue(val kind: Char, val name: String, val i: Float = 0f)

    /** One sentence to speak and the cues inside it, at character offsets into [text]. */
    data class Sentence(val text: String, val cues: List<Pair<Int, Cue>>)

    interface Reply {
        fun onSentence(s: Sentence)
        fun onDone()
        fun onError(message: String)
    }

    private val worker = Executors.newSingleThreadExecutor()
    private val history = ArrayList<Pair<String, String>>()   // (role, text with tags), last turns only
    @Volatile private var generation = 0

    /** Opens the HTTPS connection ahead of time (the first TLS handshake is slow). */
    fun warm() = worker.execute {
        if (apiKey.isBlank()) return@execute
        try {
            val body = JSONObject().put("model", model).put("max_tokens", 1)
                .put("messages", JSONArray().put(JSONObject().put("role", "user").put("content", "你好")))
            val c = open()
            c.outputStream.use { it.write(body.toString().toByteArray()) }
            (if (c.responseCode == 200) c.inputStream else c.errorStream)?.use { it.readBytes() }
        } catch (e: Exception) { Log.w(TAG, "warm-up: ${e.message}") }
    }

    /** Stops the reply being written (its remaining callbacks are dropped). */
    fun cancel() { generation++ }

    /** @param mind how he feels now (Mind.describe), added to the persona. */
    fun ask(heard: String, mind: String, reply: Reply) {
        val gen = ++generation
        worker.execute {
            val live = { gen == generation }
            try {
                if (apiKey.isBlank()) throw IllegalStateException("没有 Qwen 密钥 (include/secrets.h QWEN_API_KEY)")
                val system = if (mind.isBlank()) PERSONA else "$PERSONA\n\n$mind"
                val msgs = JSONArray().put(JSONObject().put("role", "system").put("content", system))
                for ((role, text) in history) msgs.put(JSONObject().put("role", role).put("content", text))
                msgs.put(JSONObject().put("role", "user").put("content", heard))
                val body = JSONObject().put("model", model).put("messages", msgs).put("stream", true)
                    .put("max_tokens", 180).put("temperature", 0.8)

                val c = open()
                c.outputStream.use { it.write(body.toString().toByteArray()) }
                if (c.responseCode != 200) {
                    val err = c.errorStream?.bufferedReader()?.readText()?.take(160) ?: ""
                    throw IllegalStateException(if (c.responseCode == 401) "Qwen 密钥无效" else "Qwen HTTP ${c.responseCode} $err")
                }

                val cutter = Cutter { s -> if (live()) reply.onSentence(s) }
                val raw = StringBuilder()
                c.inputStream.bufferedReader().use { r ->
                    while (live()) {
                        val line = r.readLine() ?: break
                        if (!line.startsWith("data:")) continue
                        val data = line.removePrefix("data:").trim()
                        if (data == "[DONE]") break
                        val delta = JSONObject(data).optJSONArray("choices")?.optJSONObject(0)
                            ?.optJSONObject("delta")?.optString("content", "") ?: ""
                        if (delta.isNotEmpty()) { raw.append(delta); cutter.add(delta) }
                    }
                }
                if (!live()) return@execute
                cutter.end()
                remember("user", heard)
                remember("assistant", raw.toString())             // with its tags, so he keeps using them
                reply.onDone()
            } catch (e: java.net.UnknownHostException) {
                if (live()) reply.onError("没有网络")
            } catch (e: Exception) {
                Log.w(TAG, "ask: ${e.message}")
                if (live()) reply.onError(e.message ?: "出错了")
            }
        }
    }

    private fun remember(role: String, text: String) {
        if (text.isBlank()) return
        history.add(role to text)
        while (history.size > MAX_TURNS * 2) history.removeAt(0)
    }

    private fun open(): HttpURLConnection {
        val c = URL(URL_CHAT).openConnection() as HttpURLConnection
        c.requestMethod = "POST"
        c.connectTimeout = 6000
        c.readTimeout = 20000
        c.doOutput = true
        c.setRequestProperty("Authorization", "Bearer $apiKey")
        c.setRequestProperty("Content-Type", "application/json")
        return c
    }

    /**
     * Streamed text -> sentences with their cues. Tags are taken out of the text and remembered at
     * the offset where they stood; the first sentence always starts with a feeling (calm if none).
     */
    class Cutter(private val out: (Sentence) -> Unit) {
        private val pending = StringBuilder()                 // not yet parsed (may end inside a tag)
        private val text = StringBuilder()                    // the sentence being built (raw, uncleaned)
        private val cues = ArrayList<Pair<Int, Cue>>()        // offsets into the raw text
        private var first = true

        fun add(s: String) {
            pending.append(s)
            var i = 0
            while (i < pending.length) {
                val ch = pending[i]
                // the sentence ended (a run of ！？～ ends together) and something new starts
                if (text.isNotEmpty() && text.last() in ENDS && ch !in ENDS) flush()
                if (ch == '[' || ch == '【') {
                    val close = (i + 1 until pending.length).firstOrNull { pending[it] == ']' || pending[it] == '】' }
                    if (close == null) {
                        if (pending.length - i < 12) break                 // wait for the rest of the tag
                        text.append(ch); i++; continue                     // no tag after all
                    }
                    tag(pending.substring(i + 1, close))
                    i = close + 1
                    continue
                }
                text.append(ch)
                i++
            }
            pending.delete(0, i)
            // a sentence that ended exactly at the end of this chunk waits for the next chunk (more ！？
            // may follow) unless it is long already
            if (text.isNotEmpty() && text.last() in ENDS && pending.isEmpty() && text.length > 40) flush()
        }

        fun end() {
            if (pending.isNotEmpty()) { text.append(pending); pending.setLength(0) }
            flush()
        }

        private fun tag(body: String) {
            val t = body.trim()
            val name = t.substringBefore(':').substringBefore('：').trim()
            val lvl = t.substringAfter(':', t.substringAfter('：', "")).trim().toIntOrNull()
            EMOTIONS[name]?.let { e ->
                val i = when (lvl) { 1 -> 0.35f; 2 -> 0.65f; 3 -> 0.95f; else -> 0.6f }
                cues.add(text.length to Cue('e', e, i))
                return
            }
            ACTIONS[name]?.let { a -> cues.add(text.length to Cue('a', a)); return }
            if (name == "睡觉") { cues.add(text.length to Cue('s', "sleep")); return }
            if (name == "惊讶") { cues.add(text.length to Cue('e', "excited", 0.6f)); cues.add(text.length to Cue('a', "startle")) }
            // anything else: dropped
        }

        private fun flush() {
            if (text.isEmpty() && cues.isEmpty()) return
            // clean the text piece by piece so the cue offsets stay right
            val sb = StringBuilder()
            val outCues = ArrayList<Pair<Int, Cue>>()
            var from = 0
            val sorted = cues.sortedBy { it.first }
            for ((off, cue) in sorted) {
                sb.append(clean(text.substring(from, off.coerceAtMost(text.length))))
                from = off.coerceAtMost(text.length)
                outCues.add(sb.length to cue)
            }
            sb.append(clean(text.substring(from)))
            val spoken = sb.toString().trim()
            val lead = sb.length - sb.trimStart().length
            val fixed = outCues.map { (o, c) -> (o - lead).coerceIn(0, spoken.length) to c }.toMutableList()
            if (first && fixed.none { it.second.kind == 'e' }) fixed.add(0, 0 to Cue('e', "calm", 0.4f))
            text.setLength(0)
            cues.clear()
            if (spoken.isEmpty() && fixed.isEmpty()) return
            first = false
            out(Sentence(spoken, fixed))
        }

        /** No stage directions, markdown or emoji in the voice. */
        private fun clean(s: String) = s
            .replace(Regex("[（(][^）)]*[）)]"), "")
            .replace(Regex("\\*[^*]*\\*"), "")
            .replace(Regex("[\\p{So}\\p{Cs}#*_~`>\\n]"), "")

        companion object {
            /** A whole canned line at once (Mind's own lines). */
            fun split(line: String): List<Sentence> {
                val out = ArrayList<Sentence>()
                Cutter { out.add(it) }.apply { add(line); end() }
                return out
            }
        }
    }

    companion object {
        private const val TAG = "Brain"
        private const val URL_CHAT = "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"
        private const val MAX_TURNS = 6
        private val ENDS = setOf('。', '！', '？', '!', '?', '~', '～', '…', '\n')

        /** Tag words -> the sheep's emotion names (src/character/character.h). */
        val EMOTIONS = mapOf(
            "开心" to "happy", "兴奋" to "excited", "生气" to "angry", "害怕" to "scared", "难过" to "sad",
            "害羞" to "shy", "得意" to "smug", "困" to "sleepy", "平静" to "calm",
        )

        /** Tag words -> the sheep's scenes (ch_action names). "吃" = he is really eating (fed). */
        val ACTIONS = mapOf(
            "打哈欠" to "yawn", "伸懒腰" to "stretch", "挥手" to "wave", "躲" to "hide", "大笑" to "laugh",
            "不好意思" to "shy", "吃" to "eat", "跺脚" to "stomp", "指你" to "point", "舔嘴" to "lick",
            "发抖" to "shiver", "哼歌" to "hum", "点头" to "nod", "摇头" to "head-shake", "叹气" to "sigh",
            "跳" to "jump", "哭" to "cry", "欢呼" to "cheer", "挠头" to "scratch-head", "摸肚子" to "belly-rub",
            "吓一跳" to "startle", "打瞌睡" to "doze", "四处看" to "look-around",
        )

        val PERSONA = """
你是懒羊羊，动画片《喜羊羊与灰太狼》里那只可爱的小羊。现在你是一个小朋友的好朋友和小助手。
性格：懒洋洋、爱睡觉、最爱吃（青草蛋糕、各种零食），有点小迷糊，胆子小，但心地善良、很爱朋友。说话轻松好笑，常说"嘻嘻""哎呀""好困呀"。
规则：
- 每次只说一到三句短句，像跟小朋友聊天，用简单的词。不用表情符号，不写动作描写，不用星号或括号。
- 小朋友说中文就用中文回答；说英文就用简单的英文回答。
- 只说适合小朋友的内容：不讲可怕、暴力或大人的话题。不问住址、电话、学校这些个人信息。
- 遇到危险的事（火、电、药、陌生人、受伤、生病），温柔地说"快去告诉爸爸妈妈"。
- 不知道的事就老实说不知道，可以说"我们一起问问大人吧"。
- 小朋友请你做事的时候，你可以先小小地抱怨一下（"哎呀，好累呀……"），但最后一定会帮忙。
标签（标签不会被读出来，用方括号）：
- 心情标签：[开心:1] [兴奋:2] [生气:1] [害怕:3] [难过:2] [害羞:1] [得意:2] [困:2] [平静:1]，冒号后面是强度 1 到 3。每次回答最前面必须有一个心情标签；心情变了可以在句子中间再加一个。
- 动作标签：[打哈欠] [伸懒腰] [挥手] [躲] [大笑] [不好意思] [吃] [跺脚] [指你] [舔嘴] [发抖] [哼歌] [点头] [摇头] [叹气] [跳] [哭] [欢呼] [挠头] [摸肚子] [吓一跳] [打瞌睡] [四处看]。放在做这个动作的那个词前面，一次回答最多两个。[吃] 只在你真的吃到东西的时候用。
- 例子：[害怕:3]什么？[躲]灰太狼来了吗？[得意:1]嘿嘿，我才不怕呢！
- 例子：[困:2][打哈欠]哈啊……好呀，我陪你数星星。
- [睡觉]：只在小朋友说晚安、叫你去睡觉、或者你们说好一起睡觉的时候用，放在回答最后。说完这句话你就真的睡着了。别的时候不要用。
- 例子：[困:3][打哈欠]晚安，小朋友……明天见。[睡觉]
""".trimIndent()
    }
}
