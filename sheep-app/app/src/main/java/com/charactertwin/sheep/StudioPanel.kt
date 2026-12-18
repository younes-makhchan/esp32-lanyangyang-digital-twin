package com.charactertwin.sheep

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.Editable
import android.text.TextWatcher
import android.util.Log
import android.view.View
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * The studio: plays one state (the agent's list), conversation phase or body move on the sheep at a time, so each can be
 * reviewed and improved. Each one gets a note (what to fix), kept on the phone and printed with
 * `adb logcat -s SheepStudio`. Names are the firmware's (src/sheep.cpp, src/character/clips.c).
 */
class StudioPanel(private val a: Activity, private val link: SheepLink, private val busy: () -> Boolean) {

    private val prefs = a.getSharedPreferences("studio_notes", Context.MODE_PRIVATE)
    private var selected: String? = null
    private var selectedButton: Button? = null
    private val buttons = HashMap<String, Button>()
    private lateinit var title: TextView
    private lateinit var note: EditText
    private var loading = false

    val view: View = build()

    private fun play(key: String) {
        if (busy()) { title.text = "End the chat first"; return }
        val (kind, name) = key.split(":", limit = 2)
        when (kind) {
            "state" -> link.feel(name)
            "phase" -> link.state(name)
            "action" -> link.act(name)
            "react" -> link.react(name)
            "cue" -> { link.state("listen"); link.cue(name) }      // cues only play while listening
            "listen" -> { link.state("listen"); if (name == "got-it") link.heard() else link.act(name) }
        }
        Log.i(TAG, "play $key")
        select(key)
    }

    private fun select(key: String) {
        selected?.let { old -> selectedButton?.background = chip(colorFor(old), false) }
        selected = key
        selectedButton = buttons[key]?.also { it.background = chip(colorFor(key), true) }
        title.text = "▶ $key   (tap again to replay)"
        loading = true
        note.setText(prefs.getString(key, ""))
        note.isEnabled = true
        loading = false
    }

    private fun saveNote(text: String) {
        val key = selected ?: return
        prefs.edit().apply { if (text.isBlank()) remove(key) else putString(key, text.trim()) }.apply()
        buttons[key]?.text = label(key)
    }

    private fun allNotes(): String = prefs.all.entries.sortedBy { it.key }
        .joinToString("\n") { "${it.key}: ${it.value}" }

    private fun exportNotes() {
        val text = allNotes()
        if (text.isEmpty()) { title.text = "No notes yet"; return }
        text.lines().forEach { Log.i(TAG, "note $it") }
        (a.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager)
            .setPrimaryClip(ClipData.newPlainText("sheep notes", text))
        title.text = "${prefs.all.size} notes copied (also in the log)"
    }

    // ------------------------------------------------------------------ layout

    private fun build(): View {
        val col = LinearLayout(a).apply { orientation = LinearLayout.VERTICAL; setPadding(0, dp(4), 0, dp(24)) }

        title = TextView(a).apply {
            text = "Tap something to play it on the sheep"
            textSize = 15f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.parseColor("#8A5A00"))
        }
        col.addView(title)
        note = EditText(a).apply {
            hint = "Note: what to improve (saved)"
            textSize = 14f
            minLines = 2
            isEnabled = false
            background = chip("#FFFFFF", false)
            setPadding(dp(10), dp(8), dp(10), dp(8))
            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, st: Int, c: Int, af: Int) {}
                override fun onTextChanged(s: CharSequence?, st: Int, b: Int, c: Int) {}
                override fun afterTextChanged(s: Editable?) { if (!loading) saveNote(s.toString()) }
            })
        }
        col.addView(note, lp().apply { topMargin = dp(6) })

        val tools = row()
        tools.addView(small("↺ Reset (calm, idle)") {
            if (!busy()) { link.feel("calm"); link.state("idle"); title.text = "Reset" }
        }, weight())
        tools.addView(small("📋 Copy all notes") { exportNotes() }, weight())
        col.addView(tools, lp().apply { topMargin = dp(6) })

        section(col, "States (the agent picks)", AgentChat.STATES.map { "state:$it" })
        section(col, "Phases (automatic: the conversation)", PHASES.map { "phase:$it" })
        section(col, "Listening (he reacts to what the child says)",
            Mind.LISTEN_CUES.map { "cue:${it.first}" } + listOf("listen:cup-ear", "listen:got-it"))
        // gestures are off for the agent (2026-12-13): no "Gestures (the agent picks)" section
        // section(col, "Gestures (the agent picks)", AgentChat.GESTURES.map { "action:$it" })
        section(col, "Body (automatic: drives, idle, emotion levels)", AgentChat.BODY.map { "action:$it" })

        return ScrollView(a).apply { addView(col) }
    }

    private fun section(col: LinearLayout, name: String, keys: List<String>) { header(col, name); grid(col, keys) }

    private fun header(col: LinearLayout, name: String) {
        col.addView(TextView(a).apply {
            text = name
            textSize = 14f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.parseColor("#7A6A50"))
        }, lp().apply { topMargin = dp(14) })
    }

    private fun grid(col: LinearLayout, keys: List<String>) {
        keys.chunked(3).forEach { chunk ->
            val r = row()
            chunk.forEach { key ->
                val b = Button(a).apply {
                    text = label(key)
                    textSize = 13f
                    isAllCaps = false
                    setTextColor(Color.parseColor("#4A3000"))
                    background = chip(colorFor(key), false)
                    setOnClickListener { play(key) }
                }
                buttons[key] = b
                r.addView(b, weight())
            }
            repeat(3 - chunk.size) { r.addView(View(a), weight()) }
            col.addView(r, lp())
        }
    }

    private fun label(key: String) = key.substringAfter(':') + if (prefs.contains(key)) " •" else ""

    private fun colorFor(key: String) = when (key.substringBefore(':')) {
        "phase" -> "#E0F2FE"; "state" -> "#FDE68A"; "action" -> "#DCFCE7"; else -> "#FCE7F3"
    }

    private fun chip(color: String, on: Boolean) = GradientDrawable().apply {
        cornerRadius = dp(14).toFloat()
        setColor(Color.parseColor(color))
        if (on) setStroke(dp(3), Color.parseColor("#B45309"))
    }

    private fun small(text: String, f: () -> Unit) = Button(a).apply {
        this.text = text
        textSize = 12f
        isAllCaps = false
        setTextColor(Color.parseColor("#4A3000"))
        background = chip("#FDE68A", false)
        setOnClickListener { f() }
    }

    private fun row() = LinearLayout(a).apply { orientation = LinearLayout.HORIZONTAL }
    private fun lp() = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)
    private fun weight() = LinearLayout.LayoutParams(0, dp(44), 1f).apply { setMargins(dp(3), dp(3), dp(3), dp(3)) }
    private fun dp(v: Int) = (v * a.resources.displayMetrics.density).toInt()

    companion object {
        private const val TAG = "SheepStudio"
        /** src/phone_link.cpp state_from(): what the conversation is doing (the app sets these). */
        val PHASES = listOf("idle", "listen", "think", "talk")
    }
}
