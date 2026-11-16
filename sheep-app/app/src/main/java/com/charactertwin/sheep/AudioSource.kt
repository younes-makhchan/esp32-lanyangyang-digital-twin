package com.charactertwin.sheep

/** Where the agent's sound comes from: 16 kHz mono chunks (the sheep's microphone or the phone's). */
interface AudioSource {
    fun open(): Boolean
    /** The next chunk (empty: nothing yet), or null when the sound has ended. */
    fun next(): ShortArray?
    fun close()
}
