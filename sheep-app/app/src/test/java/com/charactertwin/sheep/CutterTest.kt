package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** The tags in a reply become cues at the right place in the spoken text. */
class CutterTest {

    private fun cut(vararg chunks: String): List<Brain.Sentence> {
        val out = ArrayList<Brain.Sentence>()
        val c = Brain.Cutter { out.add(it) }
        chunks.forEach { c.add(it) }
        c.end()
        return out
    }

    @Test fun tagsBecomeCuesAtTheirWord() {
        val s = cut("[害怕:3]什么？[躲]灰太狼来了吗？[得意:1]嘿嘿，我才不怕呢！")
        assertEquals(listOf("什么？", "灰太狼来了吗？", "嘿嘿，我才不怕呢！"), s.map { it.text })
        assertEquals(listOf(0 to Brain.Cue('e', "scared", 0.95f)), s[0].cues)
        assertEquals(listOf(0 to Brain.Cue('a', "hide")), s[1].cues)
        assertEquals(listOf(0 to Brain.Cue('e', "smug", 0.35f)), s[2].cues)
    }

    @Test fun tagInsideASentenceKeepsItsOffset() {
        val s = cut("[困:2]好呀，我们[打哈欠]一起数星星。")
        assertEquals("好呀，我们一起数星星。", s[0].text)
        assertEquals(0 to Brain.Cue('e', "sleepy", 0.65f), s[0].cues[0])
        assertEquals(5 to Brain.Cue('a', "yawn"), s[0].cues[1])
    }

    @Test fun tagsSplitAcrossStreamChunks() {
        val s = cut("[开", "心:2]嘻嘻", "！[跳", "]好耶！")
        assertEquals(listOf("嘻嘻！", "好耶！"), s.map { it.text })
        assertEquals(Brain.Cue('e', "happy", 0.65f), s[0].cues[0].second)
        assertEquals(0 to Brain.Cue('a', "jump"), s[1].cues[0])
    }

    @Test fun runOfEndMarksStaysTogetherAcrossChunks() {
        val s = cut("[兴奋:3]真的吗", "！", "！太好了。")
        assertEquals(listOf("真的吗！！", "太好了。"), s.map { it.text })
    }

    @Test fun noFeelingTagMeansCalm() {
        val s = cut("你好呀。")
        assertEquals(0 to Brain.Cue('e', "calm", 0.4f), s[0].cues[0])
    }

    @Test fun unknownTagsAndStageDirectionsAreNotSpoken() {
        val s = cut("[平静:1]我（伸了个懒腰）[乱七八糟]醒啦。")
        assertEquals("我醒啦。", s[0].text)
        assertEquals(1, s[0].cues.size)
    }

    @Test fun sleepTagIsAStateCueNotSpoken() {
        val s = cut("[困:3][打哈欠]晚安，小朋友……明天见。[睡觉]")
        assertTrue(s.none { it.text.contains("睡觉") })
        assertTrue(s.flatMap { it.cues }.any { it.second == Brain.Cue('s', "sleep") })
    }

    @Test fun oldMoodTagStillWorks() {
        val s = cut("[惊讶]哇！")
        assertTrue(s[0].cues.any { it.second == Brain.Cue('a', "startle") })
    }

    @Test fun cannedLinesAllParse() {
        for (ev in listOf("woke_grumpy", "woke", "hungry", "bored")) {
            repeat(10) {
                val line = Mind().lineFor(ev) ?: return@repeat
                val s = Brain.Cutter.split(line)
                assertTrue(line, s.isNotEmpty() && s.all { !it.text.contains('[') })
                assertTrue(line, s.flatMap { it.cues }.isNotEmpty())
            }
        }
    }
}
