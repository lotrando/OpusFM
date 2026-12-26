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
Ollama tab's model never touches the disk itself.

The Radiance tab has **Tools** (agenttools.cc): `tools` in the request (OpenAI function calling: list_dir, read_file,
find_files, search, write_file, edit_file, run_command) and a system prompt with the folder of the tab. The pieces of
`delta.tool_calls` are joined by `index`; at the end of the answer the assistant message with its `tool_calls` goes into
the history, each call becomes a row (an expander with what the tool gave), the tools run one after another in a GTask
thread (a command: `timeout 120 bash -c`, Stop sends SIGTERM), their results go back as `role: tool` with the
`tool_call_id`, and the request is sent again, until an answer without tools (at most 30 steps). write_file, edit_file
and run_command wait for Yes / No / Always (a preview: the lines, a diff, the command). Old tool outputs, then the
oldest questions, leave the history when it is over about 70 000 characters (radiance: 32k context). `<think> … </think>` in the content goes into the fold too. Stop
cancels the request (GCancellable). Dictation as in the Claude tab (src/tools/listen, the settings of claudepane).

| | |
|---|---|
| Files | ollamapane.cc / .hh, agenttools.cc / .hh (the tools of the agent) |
| Meson option / USE flag | `ollama` (libsoup 3, json-glib) |

How a module plugs into OpusFM: see `src/modules/claude/README.md`.
