package com.charactertwin.sheep

/**
 * Something that says the sheep's replies: the phone's speaker (Mouth) or the sheep's own speaker
 * (SheepVoice). A reply is begin(), say() per sentence as they arrive, then finish(); the voice
 * calls back when it starts talking, at each sentence's cues, and when it has said everything.
 */
interface Voice {
    val ok: Boolean
    fun begin()
    fun say(text: String, sentenceCues: List<Pair<Int, Brain.Cue>> = emptyList())
    fun finish()
    fun stop()
}
