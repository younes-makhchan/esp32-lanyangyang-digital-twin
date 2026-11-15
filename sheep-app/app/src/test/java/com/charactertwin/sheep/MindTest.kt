package com.charactertwin.sheep

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class MindTest {
    @Test fun describesHowHeFeels() {
        val m = Mind()
        assertEquals("", m.describe())                      // nothing from the sheep yet
        m.update("idle", doubleArrayOf(0.8, 0.6, 0.0, 0.0, 0.1))
        val d = m.describe()
        assertTrue(d, d.contains("非常困") && d.contains("肚子饿了"))
    }

    @Test fun keywordsFireOncePerUtterance() {
        val m = Mind()
        m.newUtterance()
        assertEquals("drool", m.reactTo("我想吃蛋"+"糕"))
        assertNull(m.reactTo("我想吃蛋糕和饼干"))
        assertEquals("scared", m.reactTo("我想吃蛋糕和饼干，灰太狼来了"))
        m.newUtterance()
        assertEquals("drool", m.reactTo("蛋糕"))
    }
}
