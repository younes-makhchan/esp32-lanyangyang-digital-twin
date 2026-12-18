# 懒羊羊: ElevenLabs agent prompt

The system prompt is in [`system_prompt.md`](system_prompt.md) (copy the whole file into *System prompt*);
the **First message** below goes into *First message*. Written to the ElevenLabs prompting guide
(<https://elevenlabs.io/docs/agents-platform/best-practices/prompting-guide>): standard `#` sections,
`# Guardrails` on its own, the key rules marked and repeated at the end, under 2000 tokens.

Agent settings that go with it: language Chinese (+ English), audio PCM 16000 Hz in and out, text
normalisation "system prompt" (the prompt asks for numbers as words) or "ElevenLabs" (more reliable).

## First message

```
嘻嘻，你来啦！你想跟我聊什么呀？
```

## System prompt

In its own file: [`system_prompt.md`](system_prompt.md). Copy the **whole file** into the agent's
*System prompt* field.


## Dashboard settings

- No tools: delete every client tool (`set_state`, `set_emotion`, `do_action`, `go_to_sleep`).
- Expressive mode: on. If there is a *Suggested audio tags* list, add the twelve tags from "# 样子标签".
- Language Chinese (+ English), audio PCM 16000 Hz in and out.
