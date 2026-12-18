package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MindTest {
    @Test fun describesHowHeFeels() {
        val m = Mind()
        assertEquals("", m.describe())                      // nothing from the sheep yet
        m.update("idle", doubleArrayOf(0.9, 0.6, 0.0, 0.0, 0.1))
        val d = m.describe()
        assertTrue(d, d.contains("有点困") && d.contains("肚子饿了") && !d.contains("非常困"))   // softly
        m.update("idle", doubleArrayOf(0.7, 0.0, 0.0, 0.0, 0.1))
        assertTrue(m.describe(), !m.describe().contains("有点困"))
    }

    @Test fun cuesFireOncePerUtteranceAndNotTooOften() {
        val m = Mind()
        m.newUtterance()
        assertEquals("food", m.cueFor("我想吃蛋"+"糕", 10_000))
        assertNull(m.cueFor("我想吃蛋糕和饼干", 12_000))                         // food again: no
        assertNull(m.cueFor("我想吃蛋糕，灰太狼来了", 10_500))                   // too soon
        assertEquals("scary", m.cueFor("我想吃蛋糕，灰太狼来了", 12_000))
        m.newUtterance()
        assertEquals("food", m.cueFor("蛋糕", 14_000))
        m.newUtterance()
        assertEquals("sad", m.cueFor("我 今 天 好 难 过", 16_000))       // spaced speech-to-text
    }
}
