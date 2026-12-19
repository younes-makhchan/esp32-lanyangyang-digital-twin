package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

/** Expressive mode: his state comes from the tags he writes, timed to his speech; the text shown has none. */
class TagsTest {
    private fun repo(path: String): String {
        var dir: File? = File("").absoluteFile
        while (dir != null && !File(dir, "src/character/character.c").exists()) dir = dir.parentFile
        return File(dir ?: error("repo root not found"), path).readText()
    }

    @Test fun statesTimedToTheSpeech() {
        // what the agent really wrote in the first try (2026-12-14)
        val (clean, plan) = AgentChat.readTags("[excited] 哇！说到吃的，懒羊羊的肚子立刻咕咕叫了！[happy] 我最想吃青草蛋糕，还有香喷喷的零食！[hungry] 你有带好吃的给我吗？嘿嘿！")
        assertEquals("哇！说到吃的，懒羊羊的肚子立刻咕咕叫了！ 我最想吃青草蛋糕，还有香喷喷的零食！ 你有带好吃的给我吗？嘿嘿！", clean)
        assertEquals(listOf("excited", "happy", "hungry"), plan.map { it.second })
        assertEquals(listOf(0L, 4444L, 8444L), plan.map { it.first })
    }

    @Test fun voiceTagsAreNotStates() {
        val (clean, plan) = AgentChat.readTags("嘻嘻 [laughs] 好好笑！")
        assertEquals("嘻嘻 好好笑！", clean)
        assertEquals(emptyList<Pair<Long, String>>(), plan)
    }

    @Test fun cakeTagIsKeptButNeverShown() {
        val (clean, plan) = AgentChat.readTags("[excited] 真的吗？谢谢你！[cake]")
        assertEquals("真的吗？谢谢你！", clean)
        assertEquals(listOf("excited", AgentChat.CAKE_TAG), plan.map { it.second })
        assert(repo("sheep-app/system_prompt.md").contains("[${AgentChat.CAKE_TAG}]")) { "the prompt must teach [cake]" }
        assert(repo("tools/sim/sheep_sim.py").contains("CAKE_TAG = '${AgentChat.CAKE_TAG}'")) { "the window must know [cake]" }
    }

    @Test fun windowReadsTagsTheSameWay() {
        val py = repo("tools/sim/sheep_sim.py")
        assert(py.contains("SPEAK_CPS = ${AgentChat.SPEAK_CPS}")) { "SPEAK_CPS differs" }
    }
}
