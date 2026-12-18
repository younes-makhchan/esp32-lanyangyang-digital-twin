package com.charactertwin.sheep

import java.util.Calendar

/**
 * One mind for brain and body. The sheep (src/character) owns his drives: sleepy, hungry, bored,
 * fear, joy. It sends them with every status line, and this keeps the latest copy so that:
 *  - the agent knows how he feels (describe() is sent when a conversation starts: a sleepy body gives sleepy words),
 *  - the child's words move him while they are still being spoken (food words, 灰太狼, praise).
 */
class Mind {
    @Volatile var state = "idle"           // the sheep's phase: idle listen think talk
    @Volatile var sleepy = 0.35f
    @Volatile var hungry = 0.3f
    @Volatile var bored = 0f
    @Volatile var fear = 0f
    @Volatile var joy = 0.3f
    @Volatile var known = false            // a status came from the sheep
    @Volatile var did: List<String> = emptyList()   // what he did by himself lately, newest first (the board's diary)

    fun update(st: String, d: DoubleArray, did: List<String> = emptyList()) {
        state = st
        this.did = did
        if (d.size >= 5) {
            sleepy = d[0].toFloat(); hungry = d[1].toFloat(); bored = d[2].toFloat()
            fear = d[3].toFloat(); joy = d[4].toFloat()
        }
        known = true
    }

    /** How he feels now, for the brain's prompt ("" when the sheep never said). */
    fun describe(): String {
        if (!known) return ""
        val p = ArrayList<String>()
        when {
            sleepy > 0.8f -> p.add("有点困")                 // softly: the word "困" made him sleepy all chat long
        }
        when {
            hungry > 0.75f -> p.add("饿坏了，满脑子都是青草蛋糕")
            hungry > 0.5f -> p.add("肚子饿了")
            hungry > 0.3f -> p.add("有点馋")
        }
        if (fear > 0.5f) p.add("还有点害怕") else if (fear > 0.2f) p.add("刚才吓了一跳")
        if (bored > 0.6f) p.add("刚才一个人待着好无聊，很高兴有人来")
        if (joy > 0.6f) p.add("心情特别好") else if (joy > 0.35f) p.add("心情不错")
        val now = timeOfDay()
        val feel = if (p.isEmpty()) "精神还行" else p.joinToString("，")
        return "【你现在的状态】现在是$now。你$feel。这只是背景，不用每句都提：主要好好回答小朋友说的话；困只在小朋友问起、说晚安的时候才说，" +
            "不要每句都说困。" + deeds(did)
    }

    // ------------------------------------------------------------------ the child's words

    private val fired = HashSet<String>()
    private var lastCue = 0L

    /** A new utterance starts: each cue fires once per utterance. */
    fun newUtterance() = fired.clear()

    /** What the child is talking about, from the words so far (the board's ch_cue names), or null:
     *  he reacts softly while listening. One cue per kind per utterance, at most one every 1.2 s. */
    fun cueFor(partial: String, now: Long = System.currentTimeMillis()): String? {
        if (now - lastCue < CUE_GAP_MS) return null
        val text = partial.filterNot { it.isWhitespace() }           // some speech-to-text writes 难 过
        for ((cue, words) in LISTEN_CUES) {
            if (cue in fired) continue
            if (words.any { text.contains(it, ignoreCase = true) }) {
                fired.add(cue)
                lastCue = now
                return cue
            }
        }
        return null
    }

    companion object {
        /** What he did by himself (the board's names, src/character: ch_alone_deeds), told to the agent so he
         *  can answer "why did you rub your belly?". Same words in tools/sim/sheep_sim.py (DEEDS). */
        val DEEDS = linkedMapOf(
            "yawn" to "打了个大哈欠（好困）",
            "stretch" to "伸了个懒腰（好困）",
            "look-around" to "东张西望（一个人好无聊）",
            "sigh" to "叹了口气（一个人好无聊）",
            "scratch-head" to "挠了挠头",
            "belly-rub" to "揉了揉肚子（肚子饿了）",
            "lick" to "舔了舔嘴巴（想吃好吃的）",
            "eat" to "做白日梦，梦见在吃青草蛋糕（饿了）",
            "hum" to "哼了一首小曲（心情好）",
            "shiver" to "还在发抖（刚才吓到了）",
            "laugh" to "想到好玩的事，自己偷偷笑了（心情好）",
            "snack" to "自己找了一点点零食吃（太饿了）",
            "call-hungry" to "揉着肚子喊\"我好饿呀\"（饿了）",
            "call-bored" to "挥手叫小朋友来陪你玩（一个人好无聊）",
        )

        /** "【你刚才一个人做的事】..." or "" when he did nothing by himself lately. */
        fun deeds(did: List<String>): String {
            val words = did.mapNotNull { DEEDS[it] }
            if (words.isEmpty()) return ""
            return "\n【你刚才一个人做的事】（最近的在前）：" + words.joinToString("、") +
                "。小朋友问起来，就照实说你做了什么、为什么。"
        }

        fun hourNow(): Float {
            val c = Calendar.getInstance()
            return c.get(Calendar.HOUR_OF_DAY) + c.get(Calendar.MINUTE) / 60f
        }

        private fun timeOfDay(): String {
            val h = Calendar.getInstance().get(Calendar.HOUR_OF_DAY)
            return when (h) {
                in 5..8 -> "早上"; in 9..10 -> "上午"; in 11..12 -> "中午"; in 13..17 -> "下午"
                in 18..20 -> "晚上"; else -> "深夜"
            }
        }

        const val CUE_GAP_MS = 1200L

        /** Listening cues: what the child talks about -> a soft reaction (board: ch_cue). The same table
         *  is in tools/sim/sheep_sim.py (ListenCuesTest). Order matters: the first match wins. */
        val LISTEN_CUES = listOf(
            "scary" to listOf("灰太狼", "大灰狼", "狼来了", "怪兽", "好怕", "害怕", "好黑", "wolf", "monster"),
            "sad" to listOf("难过", "伤心", "哭", "好疼", "受伤", "生病", "丢了", "不开心", "sad"),
            "food" to listOf("蛋糕", "青草", "好吃", "零食", "饼干", "冰淇淋", "糖果", "巧克力", "吃饭", "饿", "cake", "candy"),
            "funny" to listOf("哈哈", "好笑", "笑话", "funny"),
            "happy" to listOf("好玩", "开心", "高兴", "喜欢", "生日", "爱你", "你真棒", "好可爱", "happy"),
            "wow" to listOf("真的", "好大", "第一次", "厉害", "哇", "wow"),
            "question" to listOf("吗", "为什么", "怎么", "什么", "?", "？", "why"),
        )
    }
}
