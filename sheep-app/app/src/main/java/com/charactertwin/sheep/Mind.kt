package com.charactertwin.sheep

import java.util.Calendar

/**
 * One mind for brain and body. The sheep (src/character) owns his drives: sleepy, hungry, bored,
 * fear, joy. It sends them with every status line, and this keeps the latest copy so that:
 *  - the brain knows how he feels (describe() goes into the prompt: a sleepy body gives sleepy words),
 *  - the things he does by himself (fell asleep, bored, hungry, woken up) get his own short lines,
 *  - the child's words move him while they are still being spoken (food words, 灰太狼, praise).
 * Lines carry the same tags as the brain's replies ([困:2] [打哈欠]), so body and voice stay together.
 */
class Mind {
    @Volatile var state = "idle"           // the sheep's state: idle listen think talk sleep happy
    @Volatile var sleepy = 0.35f
    @Volatile var hungry = 0.3f
    @Volatile var bored = 0f
    @Volatile var fear = 0f
    @Volatile var joy = 0.3f
    @Volatile var justWoke = false         // the child woke him up: the next answer is a bit dazed
    @Volatile var known = false            // a status came from the sheep

    fun update(st: String, d: DoubleArray) {
        state = st
        if (d.size >= 5) {
            sleepy = d[0].toFloat(); hungry = d[1].toFloat(); bored = d[2].toFloat()
            fear = d[3].toFloat(); joy = d[4].toFloat()
        }
        known = true
    }

    val asleep get() = state == "sleep"

    /** How he feels now, for the brain's prompt ("" when the sheep never said). */
    fun describe(): String {
        if (!known) return ""
        val p = ArrayList<String>()
        when {
            sleepy > 0.75f -> p.add("非常困，眼睛都快睁不开了")
            sleepy > 0.5f -> p.add("很困")
            sleepy > 0.3f -> p.add("有点困")
        }
        when {
            hungry > 0.75f -> p.add("饿坏了，满脑子都是青草蛋糕")
            hungry > 0.5f -> p.add("肚子饿了")
            hungry > 0.3f -> p.add("有点馋")
        }
        if (fear > 0.5f) p.add("还有点害怕") else if (fear > 0.2f) p.add("刚才吓了一跳")
        if (bored > 0.6f) p.add("刚才一个人待着好无聊，很高兴有人来")
        if (joy > 0.6f) p.add("心情特别好") else if (joy > 0.35f) p.add("心情不错")
        if (justWoke) p.add("刚刚在睡觉被叫醒，还有点迷糊")
        val now = timeOfDay()
        val feel = if (p.isEmpty()) "精神还行" else p.joinToString("，")
        return "【你现在的状态】现在是$now。你$feel。说话的语气和标签要符合这个状态（很困就懒懒地说、会打哈欠；饿了会想到吃的），" +
            "但还是要好好回答小朋友的话。"
    }

    // ------------------------------------------------------------------ his own lines

    /** The line for something he did by himself, or null when he says nothing. */
    fun lineFor(event: String): String? = when (event) {
        "woke_grumpy" -> GRUMPY.random()
        "woke" -> if (Math.random() < 0.5) WOKE.random() else null
        "woke_hungry", "hungry" -> HUNGRY.random()
        "bored" -> BORED.random()
        else -> null
    }

    /** Lines he says unprompted are kept quiet at night (21:00-7:00): the family is sleeping. */
    fun quietHours(): Boolean {
        val h = Calendar.getInstance().get(Calendar.HOUR_OF_DAY)
        return h >= 21 || h < 7
    }

    // ------------------------------------------------------------------ the child's words

    private val fired = HashSet<String>()

    /** A new utterance starts: each reaction fires once per utterance. */
    fun newUtterance() = fired.clear()

    /** The reaction the words so far call for (src/character: ch_react names), or null. */
    fun reactTo(partial: String): String? {
        for ((react, words) in KEYWORDS) {
            if (react in fired) continue
            if (words.any { partial.contains(it, ignoreCase = true) }) {
                fired.add(react)
                return react
            }
        }
        return null
    }

    companion object {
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

        // order matters: the first match wins for one stretch of words
        private val KEYWORDS = listOf(
            "scared" to listOf("灰太狼", "大灰狼", "狼来了", "怪兽", "wolf"),
            "drool" to listOf("蛋糕", "青草", "好吃", "零食", "饼干", "冰淇淋", "糖果", "巧克力", "吃饭", "饿", "cake", "candy"),
            "love" to listOf("喜欢你", "爱你", "你真棒", "好可爱", "真厉害", "好厉害"),
            "giggle" to listOf("哈哈", "好笑", "笑话"),
            "worried" to listOf("难过", "好疼", "受伤", "生病", "哭了"),
        )

        private val GRUMPY = listOf(
            "[生气:1]啊？我没睡！[得意:1]我只是在闭目养神……",
            "[困:2]呼……嗯？[吓一跳]我、我没睡着！我在想问题呢。",
            "[困:2][打哈欠]哈啊～谁叫我呀？我醒着呢，醒着呢……",
            "[生气:1]哎呀，人家刚梦到青草蛋糕……[困:1]好吧好吧，我醒了。",
        )
        private val WOKE = listOf(
            "[困:1][伸懒腰]呼啊～睡得好香呀！",
            "[开心:1]嗯～睡饱了！[舔嘴]有没有吃的呀？",
        )
        private val HUNGRY = listOf(
            "[难过:1][摸肚子]肚子咕咕叫了……好想吃青草蛋糕呀～",
            "[困:1][舔嘴]嗯……青草蛋糕的味道……好饿呀。",
            "[难过:1]哎呀，饿得走不动了……小朋友，有好吃的吗？",
        )
        private val BORED = listOf(
            "[平静:1][叹气]好无聊呀……小朋友，来陪我玩嘛～",
            "[平静:1][挥手]喂～有人吗？懒羊羊好无聊哦。",
            "[难过:1]一个人好没意思……你在哪儿呀？",
        )
    }
}
