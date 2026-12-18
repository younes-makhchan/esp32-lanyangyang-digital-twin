package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** Everything he can do by himself (board) has words for the agent, the same in the app and the window. */
class DeedsTest {
    private fun repo(path: String): String {
        var dir: File? = File("").absoluteFile
        while (dir != null && !File(dir, "src/character/character.c").exists()) dir = dir.parentFile
        return File(dir ?: error("repo root not found"), path).readText()
    }

    @Test fun everyBoardDeedHasWords() {
        val c = repo("src/character/character.c")
        val idle = c.substringAfter("static void idle_scene(void)").substringBefore("#undef PICK")
        val moves = Regex("""PICK\(ACT_(\w+),""").findAll(idle).map { it.groupValues[1].lowercase().replace('_', '-') }
        val named = Regex("""own\(ACT_\w+, "([\w-]+)"\)""").findAll(c).map { it.groupValues[1] }
        val all = (moves + named).toSet()
        assertTrue(all.size > 10)
        for (d in all) assertTrue("no words for $d", d in Mind.DEEDS)
    }

    @Test fun windowUsesTheSameWords() {
        val py = repo("tools/sim/sheep_sim.py").substringAfter("DEEDS = {").substringBefore("}")
        val window = Regex("""'([\w-]+)': '([^']*)'""").findAll(py).associate { it.groupValues[1] to it.groupValues[2] }
        assertEquals(Mind.DEEDS.toMap(), window)
    }

    @Test fun deedsSentence() {
        assertEquals("", Mind.deeds(emptyList()))
        val s = Mind.deeds(listOf("belly-rub", "yawn"))
        assertTrue(s.contains("揉了揉肚子（肚子饿了）、打了个大哈欠（好困）"))
    }
}
