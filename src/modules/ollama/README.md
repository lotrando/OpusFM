# Ollama tab

A local AI model (Ollama) as a tab of a lister: a conversation with a model that runs on this computer. Files come
with Copy (F5) from the other lister: text as its contents, pictures for the models that see them. The model never
touches the disk itself (no tools). Dictation as in the Claude tab (src/tools/listen, the settings of claudepane).

| | |
|---|---|
| Files | ollamapane.cc / .hh |
| Meson option / USE flag | `ollama` (libsoup 3, json-glib; talks to a running Ollama server) |
| Tab key (`pk`) | `@ollama:` + the folder |
| Settings | buttons.conf `[ollama]`: `url` ("" = http://127.0.0.1:11434), `model` (the model of new tabs) |

How it talks to Ollama: `GET /api/tags` (the models, for the choice in the head), `POST /api/chat` with
`"stream": true` and the whole conversation; the answer comes as JSON lines (`message.content`, `message.thinking`,
the last one with `done` and the counts for tokens/s). `<think> … </think>` in the content (models that write their
thinking into the text) goes into the fold too. Stop cancels the request (GCancellable).

How a module plugs into OpusFM: see `src/modules/claude/README.md`.
