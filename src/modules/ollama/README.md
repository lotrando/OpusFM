# Ollama and Radiance tabs

A local AI model as a tab of a lister: a conversation with a model that runs on this computer. Two kinds of servers,
each a tab of its own with its own settings, the same code and look:

| | Ollama | Radiance |
|---|---|---|
| API | Ollama's own | OpenAI (radiance, llama-server, LM Studio, vLLM …) |
| Tab key (`pk`) | `@ollama:` + the folder | `@radiance:` + the folder |
| Models | `GET /api/tags` (names, sizes, quantisation) | `GET /v1/models` (names) |
| Chat | `POST /api/chat`, JSON lines (`message.content`, `message.thinking`, `done` + counts) | `POST /v1/chat/completions`, server-sent events (`choices[0].delta.content`, `reasoning_content` / `reasoning`, `usage`) |
| Pictures | `images`: base64 | content parts `image_url` with `data:` addresses |
| Download | `POST /api/pull` (the Ollama library, `hf.co/USER/REPO:QUANT` of Hugging Face); search: `huggingface.co/api/models?filter=gguf&search=…`, the files of one: `/api/models/ID?blobs=true` | in the server's own configuration |
| Settings | buttons.conf `[ollama]`: `url`, `model` | `[radiance]`: `url`, `model`, `key` (Bearer) |

Files come with Copy (F5) from the other lister: text as its contents, pictures for the models that see them. The
model never touches the disk itself (no tools). `<think> … </think>` in the content goes into the fold too. Stop
cancels the request (GCancellable). Dictation as in the Claude tab (src/tools/listen, the settings of claudepane).

| | |
|---|---|
| Files | ollamapane.cc / .hh |
| Meson option / USE flag | `ollama` (libsoup 3, json-glib) |

How a module plugs into OpusFM: see `src/modules/claude/README.md`.
