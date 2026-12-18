package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.io.File

/** The agent's one list of states must be the same in the prompt, the app and the board. */
class StatesTest {
    private fun repo(path: String): String {
        var dir: File? = File("").absoluteFile
        while (dir != null && !File(dir, "src/character/character.c").exists()) dir = dir.parentFile
        return File(dir ?: error("repo root not found"), path).readText()
    }

    @Test fun promptListsTheAppStates() {
        val tags = repo("sheep-app/system_prompt.md").substringAfter("# 样子标签").substringBefore("\n## ")
        // calm is not a tag: it is where he goes back to by himself
        assertEquals(AgentChat.STATES - "calm", Regex("""(?m)^- \[(\w+)]""").findAll(tags).map { it.groupValues[1] }.toList())
    }

    @Test fun boardKnowsTheAppStates() {
        val c = repo("src/character/character.c")
        val table = c.substringAfter("static const feel_t FEELS[] = {").substringBefore("/* old emotion names")
        val names = Regex("""\{ "(\w+)",""").findAll(table).map { it.groupValues[1] }.toList()
        assertEquals(AgentChat.STATES, names)
    }

    @Test fun oldEmotionsBecomeStates() {
        assertEquals("laughing", AgentChat.fromEmotion("happy", 3))
        assertEquals("furious", AgentChat.fromEmotion("angry", 2))
        assertEquals("scared", AgentChat.fromEmotion("scared", 3))
        assertEquals("crying", AgentChat.fromEmotion("sad", 1))
        assertEquals("happy", AgentChat.fromEmotion("smug", 1))
        assertNull(AgentChat.fromEmotion("disgust", 2))
    }
}
