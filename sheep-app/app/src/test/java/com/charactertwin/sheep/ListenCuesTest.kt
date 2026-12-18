package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** The listening cues: same words in the app and the window, and every cue exists on the board. */
class ListenCuesTest {
    private fun repo(path: String): String {
        var dir: File? = File("").absoluteFile
        while (dir != null && !File(dir, "src/character/character.c").exists()) dir = dir.parentFile
        return File(dir ?: error("repo root not found"), path).readText()
    }

    @Test fun windowUsesTheSameCues() {
        val py = repo("tools/sim/sheep_sim.py").substringAfter("LISTEN_CUES = [").substringBefore("\n]")
        val window = Regex("""\('(\w+)', \[([^\]]*)\]\)""").findAll(py).map { m ->
            m.groupValues[1] to Regex("""'([^']*)'""").findAll(m.groupValues[2]).map { it.groupValues[1] }.toList()
        }.toList()
        assertEquals(Mind.LISTEN_CUES, window)
    }

    @Test fun boardKnowsEveryCue() {
        val c = repo("src/character/character.c").substringAfter("const char *ch_cue_name").substringBefore("};")
        val board = Regex(""""(\w+)"""").findAll(c).map { it.groupValues[1] }.toSet()
        assertEquals(board, Mind.LISTEN_CUES.map { it.first }.toSet())
    }

    @Test fun earFollowsTheVoice() {
        val e = Ear()
        val quiet = ShortArray(320) { ((it % 7) - 3).toShort() }
        val loud = ShortArray(320) { (if (it % 2 == 0) 3000 else -3000).toShort() }
        var t = 0L
        repeat(20) { e.level(quiet, t, false); t += 20 }                 // learns the room
        var got: Float? = null
        repeat(10) { e.level(loud, t, true)?.let { got = it }; t += 20 }
        assertTrue("level $got", (got ?: 0f) > 0.5f)
        var last: Float? = null
        repeat(10) { e.level(quiet, t, false)?.let { last = it }; t += 20 }
        assertEquals(0f, last)
    }
}
