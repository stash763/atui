# atui Testing Notes

Working notes on how to build, run, and test atui — especially the TUI layer,
which needs a real terminal (pty) to exercise.

Measured facts about the compilers and platforms are here too; the reasoning about
program shape that comes out of them (why work is a state machine, what that allows a
threaded host, what has to be guarded if one is added) is in `PORTING.md`, and the
permission model is in `PERMISSIONS.md`.

## Build & unit tests

    cmake --build build          # from repo root
    ./build/atui --self-test     # unit + integration tests (160/160 network build, 91/91 without)
    # ...plus 4 live-server tests when ATUI_LIVE_BASE_URL is set (see 'Live endpoint testing')

Env vars read by the app (see `src/net/oai_chat_model.cpp`, `src/tui/theme.cpp`,
`src/settings/settings.cpp`, `src/core/journal.cpp`):

- `ATUI_MODEL`, `ATUI_BASE_URL`, `ATUI_API_KEY`, `ATUI_TEMPERATURE` -- **only when
  there is no config file.** A config file that exists replaces the store, so on a machine
  where atui has been configured, pointing a test at a different server with these variables
  does nothing and the program talks to the configured provider (measured: two attempts
  against a fake localhost server reached the lab endpoint instead). For a test that needs
  its own server, write a scratch ini and set `ATUI_CONFIG=/tmp/atui_flaky.ini`. Which
  server is in use is on the status line as `provider | model`, which is how to tell.
- `ATUI_THINKING_RESEND` — `1`/`y`/`t` to replay an assistant turn's thinking
  to the model on later turns (default off; also a Providers-dialog checkbox).
- `ATUI_THEME` — `dark` (default) or `classic`; also switchable at runtime via
  `File ▸ Options ▸ Theme...` (Alt-T), which opens a radio-button dialog.
- `ATUI_REQUEST_MINUTES` — how long one request may take before atui gives up on
  it (default 120; also `File ▸ Options ▸ Settings...`, Alt-I). Unset, empty or
  unparseable keeps the default.
- `ATUI_CONFIG` — override the config file path (see Settings persistence).
- `ATUI_HOME` — where atui is installed, and so where its undo journal goes;
  unset, the directory of `argv[0]` is used. `ATUI_UNDO`, `ATUI_UNDO_DIR`,
  `ATUI_UNDO_MAX_BYTES` and `ATUI_UNDO_MAX_FILE` configure the journal itself (see
  `PERMISSIONS.md` and "The undo journal" below).

### The harness has a fixed table, and used to overflow silently

`tests/runner.cpp` registers tests into a fixed array (a container would need an
allocator in the C++98 build, and this file is compiled into the Watcom program
too).  When the array filled at 128, `register_test()` returned without storing the
test and nothing said so: ten tests were added, the summary stayed `128 passed`, and
four markdown tests had quietly stopped existing.  It now holds 512 and refuses to
overflow quietly -- a dropped registration prints how many were never registered and
the run exits non-zero.  Control-checked: with the capacity set to 5, the run
reports `127 test(s) were NEVER REGISTERED` and fails.

A related trap while checking this: rewriting a source file within the same second
as the previous build leaves `make` considering it current, so a rebuilt-looking
binary is the old one.  `touch` the file when a change seems to have no effect,
before concluding the change was wrong.

## Settings persistence (INI)

Settings are saved to / loaded from an INI file via a small helper
(`src/settings/ini.{h,cpp}`) plus thin glue that owns the schema
(`src/settings/settings.{h,cpp}`: `loadAll()` / `saveAll()` / `configPath()`).
The parts that *use* settings (`net/provider`, `tui/theme`) keep their normal
accessors and are untouched; `app.cpp` just calls `loadAll()` once at startup
and `saveAll()` when a dialog is committed.

Path precedence for `configPath()`: `$ATUI_CONFIG`, else
`$XDG_CONFIG_HOME/atui/config.ini`, else `$HOME/.atui.ini`, else `atui.ini`.
The file is written `0600` (it holds `api_key`); parent dirs are created `0700`.

Schema (one `[provider:<id>]` section per provider; `[app] provider` selects
the active one):

    [ui]
    theme = dark            # dark | classic
    thinking_expand = false # show reasoning blocks expanded at startup
    wheel_lines = 3         # lines one mouse wheel notch scrolls (1-30)

    [app]
    provider = ollama       # active provider name
    request_minutes = 120   # how long one request may take (1-1440)

    [provider:ollama]       # section name is lower-cased; `name` keeps the case
    name     = ollama
    base_url = http://127.0.0.1:11434/v1
    api_key  =
    model    = qwen3:30b    # model this provider uses
    models   = llama3.2,qwen3:30b  # cached model ids for this provider (from GET /models)
    temperature = 0.7
    thinking_resend = false # replay thinking to the model on later turns

An old single `[provider]` section is still read and becomes the provider named
`default`; on the next save it is rewritten in the new form.

Precedence: env vars seed the singletons first; a config file, when present,
overrides them (a key missing from the file keeps its env/default value).

Manual round-trip test:

    CFG=$(mktemp -u /tmp/atui_cfg_XXXX.ini)
    printf '[ui]\ntheme = classic\n' > "$CFG"
    ATUI_CONFIG="$CFG" tui-test run --cols 80 --rows 20 -- ./build/atui
    # Alt-T -> pick Dark -> OK; then quit. The file now reads "theme = dark".
    cat "$CFG"
    rm -f "$CFG"

## Switching models (Switch model menu)

One generated dropdown sits next to `File`:

    File   Switch model   About        (providers and theme are under File > Options)

* **Switch model** (`Alt-S`) — one entry per configured provider, labelled with
  the model *that provider is set to use*: `qwen3:30b  (ollama)`, the provider
  in use marked `*`. Picking an entry makes that provider active (its configured
  model comes with it) and writes the config. The list is deliberately **not**
  everything a server happens to offer: which model an endpoint runs is a
  property of the provider, so it is edited with the provider.
  Providers are listed in store order, which is alphabetical by section id (the
  INI helper keeps its sections in a sorted map) rather than file order.

The status line's left-most field always shows what a message is actually sent
to: ` ollama | qwen3:30b `.

Changing the model of a provider — including picking one of the ids a server
reports — happens in the Providers dialog: the `Model` field takes an id
directly, `Available models` + `Refresh` list the ones the server offers and
cache them on the provider (`models = ...` in the config, so they survive
restarts and the dialog does not have to re-fetch).

Implementation (`src/net/provider.{h,cpp}`): a process-wide store
(`providers()`, `activeProviderIndex()`) with `addProvider` /
`removeProvider` / `setActiveProvider[ByName]` / `findProvider` /
`uniqueProviderName`, plus `setModels` / `selectModel` for the model list.
`providerSettings()` still returns the **active** provider, which is what
`OaiChatModel` snapshots per request — so the request path did not change.
`addProvider` copies `defaultProviderSettings()` (env-seeded) under a unique
name; the last remaining provider cannot be deleted.

TVision notes for the generated dropdown (all verified live):

* A dropdown must be a `TSubMenu`; `subMenu + menuItem` appends to the **last
  top-level entry's own** menu, so a plain `TMenuItem` in that chain silently
  lands inside `File`.
* `TMenuItem::~TMenuItem` deletes `subMenu` only for `command == 0` items, and
  `TMenu::~TMenu` deletes its item chain — so refreshing is "assign a new
  `TMenu`, delete the old one" (`setSubMenu_`).
* `command == 0` also means "has a submenu" to `TMenuBox` (it draws a `►` and
  opens the submenu), so an entry that should only be informational needs a real
  no-op command rather than `0`.
* Generated entries use `CmdSwitchModelBase + index` and are handled in
  `TApp::handleEvent()` before the command switch; `kMaxSwitchModels` caps the
  list so the command range stays inside bounds.
* The app's own start-up pass is too late for the status line: `TProgram::init()`
  creates the desktop **before** the status line, so the provider label is filled
  in at the end of `initStatusLine_`.

Self-tests: `provider: store add/switch/delete`, `provider: model lists`,
`settings: provider round-trip` (two providers + active + delete-drops-section)
and `settings: legacy [provider] section`.

## Providers dialog (remote OpenAI-compatible endpoint)

`File ▸ Options ▸ Providers...` (shortcut Alt-F, then Alt-P; or Alt-P directly)
manages the provider list — every entry is an OpenAI-compatible endpoint such
as llama.cpp's `server` or Ollama:

* **Provider list** (top-left) — click to edit one; the active provider is
  marked `name *`. `+ New` appends a provider (based on the env-seeded
  defaults), `- Delete` removes the one being edited (the last provider cannot
  be deleted), `Make active` switches to the edited provider.
* **Name / Url / Key / Model / Temp / Resend thinking** — the fields of the
  provider being edited.
* **Available models** + `Refresh` — `GET <url>/models` for the URL/Key as
  typed; clicking a model selects it (and caches the list on the provider).

Clicking a provider row, a model row, or `New` / `Delete` / `Make active` acts
on the store **and the config file immediately** (the status line in the dialog
says what happened); the text fields are written on `OK`, and `Cancel` discards
them. Renaming via `Name` changes the config section id (a duplicate name is
made unique).

Everything lives in the process-wide store in `src/net/provider.{h,cpp}`,
seeded from `ATUI_BASE_URL` / `ATUI_API_KEY` / `ATUI_MODEL` / `ATUI_TEMPERATURE`.
`OaiChatModel::ask()` snapshots `providerSettings()` per request, so a switch
takes effect on the next chat message without a restart.

`provider.cpp` has no libcurl dependency and is always compiled, so the dialog
builds and runs with `ATUI_HAVE_NETWORK=OFF` too (verified in both configs;
without it the model list stays empty and says "Model list needs a network
build.").

> tui-test note: `TListBox` items come back **sorted** (`TStringCollection`), so
> a row number is not a store index — the row *text* identifies the entry
> (`providerRowToIndex_`). Harness clicks can also fire twice, which looks like a
> button acting twice.

## Live endpoint testing

The standard target is the lab **llama.cpp** server:

    base url  http://10.196.88.170:10001/v1
    model     Ternary-Bonsai-2-27B-PQ2_0.gguf     (reasoning + tool calls)

What its `/v1/chat/completions` stream looks like (matters to the parser):

- thinking arrives as `delta.reasoning_content` chunks *before* the answer
  (`{"choices":[{"index":0,"delta":{"reasoning_content":"…"}}]}`), which
  `deltaReasoning()` picks up (llama.cpp is the DeepSeek-style key; Ollama uses
  `reasoning`);
- tool calls are proper OpenAI-shaped `delta.tool_calls` fragments keyed by
  `index`, with `arguments` split across chunks, closed by
  `finish_reason: "tool_calls"`;
- `GET /v1/models` and `GET /health` answer as expected, so the model cache and
  the Providers dialog work against it; `/props` reports the model/build.

Ollama `0.14.3` at `http://10.196.88.167:11434` is the alternative target (used
for the multi-provider and model-cache checks):

- Endpoint discovery: `GET /v1/models` (OpenAI-compatible) lists the models;
  `GET /api/version` confirms Ollama.
- Streaming SSE chunks are
  `data: {"choices":[{"index":0,"delta":{"role":"assistant","content":"…"},
  "finish_reason":null}]}`, ending with `data: [DONE]`. Our parser
  (`json_extract.cpp:deltaContent`) handles this exactly (finds `"delta"` then
  `"content"`; treats `[DONE]` as terminator).
- Two-turn context (`conv_` carry-over) — see the bug fix note below.

### Automated live tests (`ATUI_LIVE_BASE_URL`)

`tests/oai_live_test.cpp` adds four tests that a mock cannot serve: that a real
model reasons, that a real `tool_calls` exchange round-trips, and that the
result reaches the model. They are registered **only** when the endpoint is
configured, so the default self-test stays offline and fast:

    ATUI_LIVE_BASE_URL=http://10.196.88.170:10001/v1 ./build/atui --self-test
    # -> live: model list / live: chat stream / live: reasoning / live: tool round trip
    #    110 passed, 0 failed (~30 s); offline runs stay at 106 passed

| test | what it asserts |
|---|---|
| `live: model list` | `GET <base>/models` on the real server yields ids, and one is usable |
| `live: chat stream` | a plain prompt streams non-empty answer content and ends cleanly |
| `live: reasoning` | thinking arrives tagged as thinking (`tkThinking`) *and* an answer follows |
| `live: tool round trip` | registers a `live_probe` tool returning a fixed string, and the model's final answer contains that string — so the call was parsed, executed, and its result used |

`ATUI_LIVE_MODEL` pins a model (default: the first one the server reports) and
`ATUI_LIVE_API_KEY` sends a bearer token. `live: reasoning` needs a reasoning
model; a wrong endpoint fails in seconds with a `self-test NOTE live: …` line
naming the server and model rather than hanging.

Run the TUI against it (env vars seed the provider defaults; `--cwd` matters
for `run_command` / relative `edit_file` paths):

    printf '[app]\nprovider = cpp\n\n[provider:cpp]\nname = cpp\nbase_url = http://10.196.88.170:10001/v1\nmodel = Ternary-Bonsai-2-27B-PQ2_0.gguf\ntemperature = 0.0\n' > /tmp/atui_cpp.ini
    tui-test run --session cpp --cols 88 --rows 26 --cwd /tmp/atui_live \
        --env ATUI_CONFIG=/tmp/atui_cpp.ini -- "$PWD/build/atui"

Verified with it: a riddle prompt renders `[+] thinking (228 chars)
click/Ctrl-T to expand` and expands to the model's step-by-step reasoning;
`Call the run_command tool with the command: uname -sr` produced a Confirm box
showing `$ uname -sr`, and after Alt-Y the answer quoted the real
`Darwin 27.0.0` **plus** a thinking block about the result.

Against Ollama (fast tiny model, or swap in a capable one):

    tui-test run --env ATUI_BASE_URL=http://10.196.88.167:11434/v1 \
                 --env ATUI_MODEL=smollm:135m \
                 --cols 90 --rows 24 -- ./build/atui
    tui-test write "…" ; tui-test key press Enter

The app always uses `OaiChatModel` when built with `ATUI_HAVE_NETWORK=ON`;
the env vars only seed the provider dialog defaults. You can also point at the
server purely through the dialog (`File ▸ Options ▸ Providers...`) with no env
vars — verified to work and to be picked up on the next message.

### Context carry-over bug (fixed 2026-10-05)

`OaiChatModel::conv_` was only appended on the worker's assistant reply; the
user turn was never committed, so every request after the first lost the
user's earlier messages (observed: model answered "Your name is User" instead
of recalling the name). `oai_chat_model.cpp` now commits user + assistant
together, only on a successful request, so `conv_` mirrors exactly what the
model has seen. Confirmed against Ollama: two-turn recall works.

## Tool calling

The model is offered a `tools` array (OpenAI function-calling schema) rendered
by `ToolRegistry::renderToolsJson()` (`src/tools/tool_registry.cpp`). Three
tools are registered by default:

- `get_time` (`src/tools/time_tool.cpp`) — no arguments; returns the machine's
  local date/time via `strftime`. Safe, no approval needed.
- `edit_file` (`src/tools/edit_file_tool.cpp`) — replaces an exact substring of
  an existing file: `{path, old_text, new_text, all?}` (first match unless
  `all=true`). Reports how many occurrences were replaced (and how many remain).
  The file has to exist: creating files is not this tool's job, and the model can
  reach `touch`/`>` through `run_command`, which is gated the same way -- so there
  is one place where writing outside the rules would have to be stopped.
  **Requires approval.**
- `run_command` (`src/tools/run_command_tool.cpp`) — runs a shell command
  through `/bin/sh` (POSIX) / `cmd` (Windows), merging stderr into stdout and
  returning combined output (capped at 200 KB) plus the exit code:
  `{command}`. **Requires approval.**
- Both read their arguments with `src/tools/json_args.cpp`, a flat-object reader
  (string and bool members). Nested objects and arrays are skipped rather than
  parsed, which is what lets a value contain braces, quotes and newlines without a
  JSON parser behind a tool call that never needs one.

### Confirmation prompt for sensitive tools

> Superseded in part: whether to ask at all is now a policy decision - see
> `PERMISSIONS.md` and "Permissions: modes, the judging agent, and the log"
> below. The handshake described here is what the question uses once the policy
> decides to ask it.

`edit_file` and `run_command` touch the file system / shell, so they set
`Tool::requiresApproval()` and the loop asks the user before running them. The
worker thread and the TUI handshake lives in `src/tools/approval.{h,cpp}`:

- The tool loop (`oai_chat_model.cpp`) checks `requiresApproval()`. If a
  process-wide `Approver` is installed, it builds an `Approval` (tool name + a
  one-line `approvalSummary()` preview) and blocks in `approve()` until
  answered. No approver, or a timeout (10 min), means **refuse** — the tool
  never runs and the model gets a "declined"/"no approval UI" result.
- The TUI installs a `TuiApprover` (`src/tui/app.cpp`). `approve()` runs on the
  worker thread: it publishes the request and blocks. `pollSink_()` (the 50 ms
  timer on the UI thread) picks it up and shows a modal Yes/No box; Yes runs the
  tool, anything else declines. (`approvalSummary()` is not one line any more:
  since 2026-12-13 it arrives with its line breaks, and the box hangs them
  under `$ ` — see the box's own bullet below.) A `g_approvalShowing` guard prevents a re-entrant
  dialog while the modal box pumps its own event loop.
- The box is a `TDialog` built by `showApprovalDialog_()`, **not**
  `messageBox()`: TVision's `makeRect()` sizes a message box for about three
  rows of 33 columns and `TStaticText` silently clips the rest, which cut off
  the one line that says what is about to run. The box wraps its message with
  the transcript's `wrapText_()` helper and sizes itself around it.
- Default button: `TButton::setState()` promotes the *focused* button to default
  (`makeDefault()` on `sfFocused`), and `TGroup::insert()` prepends, so a dialog's
  initial focus is the view inserted **last**. `Yes` is therefore inserted first
  and `No` second: `No` ends up focused and default, so **Enter and Esc both
  decline** and allowing takes a deliberate Alt-Y. The keystrokes are spelled out
  in the box text.
- **A button answers its hot key only as an Alt chord.** TVision also answered
  the bare letter during a dialog's post-process pass, and because atui keeps
  dialogs in front of the prompt, that meant typing pressed buttons: a bare `r`
  was pressing `~R~ember`, which approves *and* permanently allows the command.
  Measured on the Linux front with the box up: after the fix it survives `a d
  e k n o r s w y`, and Alt-Y / Alt-R still do what the box says. `Space` still
  presses the focused button — which here is `No`, so it declines; that is the
  safe direction and it is what Space has always done in TVision dialogs.
- The box is laid out in three parts — the sentence naming the tool, the command
  (indented two columns, wrapped at the width that is left), and the reason plus
  the closing question — and the command is the part that gives up rows: it is
  clipped first, with `...` saying so, so that "Allow this to run?" and the
  keystrokes are always on the screen. Before this, one body string clipped at
  the bottom of a 24-row terminal showed ten rows of script and no question at
  all.
### What the transcript keeps of a tool call

The confirmation box disappears once answered, so the transcript carries the
record instead — a status line saying "calling run_command..." left no trace of
*what* had been run.

Each call is two tokens (`src/net/token_queue.h`): `tkTool` when the call is
made and `tkToolResult` when it finishes. The worker pushes the first **before**
approval, so every attempt is recorded, its outcome is filled in afterwards, and
a command that takes a while is visible while it runs:

```
$ echo hello from atui             tkTool: Tool::callPreview(args)
  exit code 0                      tkToolResult: the result string
  hello from atui
```

- `Tool::callPreview()` (`src/tools/tool.h`) decides how a call reads; it is the
  transcript's counterpart to `approvalSummary()` and may be multi-line:
  `run_command` shows the command itself (so a record looks like shell history),
  `edit_file` shows the file, `(first match)`/`(all matches)` and an
  `- old:` / `+ new:` pair. A tool that does not override it is recorded by
  name, and an unknown tool with its (clipped) raw arguments.
- Argument text is shaped by `src/tools/preview.h` (`previewClip()`): line
  breaks kept, tabs expanded, control bytes replaced, capped at
  `kMaxPreview` bytes, trailing blanks dropped — the model can put anything in
  an argument and the transcript still renders one sane row per line. The cap is
  a byte count, so it lands inside a character whenever the model wrote one: the
  character is dropped rather than half-printed (`dropPartialTail()`), because
  the transcript is also what goes back to the model on the next turn and half a
  character is corrupt text, not merely a ragged row. There are two budgets and
  the reason is in the header: `kMaxPreview` (4000) for the record, which shows a
  whole script, and `kMaxApprovalPreview` (500) for the confirmation box, which
  has a question to fit underneath.
- The renderer (`relayout()`, `kTool` branch in `src/tui/app.cpp`) prefixes the
  first line with `$ ` and indents continuation lines under it — both of those
  prefixes are added **after** the wrap, at the width that is left, so a command
  line longer than the terminal continues under its own marker instead of
  jumping to the margin and reading as a second record. The result is indented
  two columns in a dimmer role (`rToolOut`).
- A collapsed record never takes more than `kToolRows` (5) rows: the command
  line first (it *is* the record, so it is never cut), then as much of the
  result as fits, then `.. N more lines (click to expand)`. Clicking anywhere on
  the record shows the rest, and `(click to collapse)`, like a thinking block
  (`lines_[].toggle` + the `kTool` case in the mouse handler). A record of five
  rows or fewer is simply shown whole, with no hint. While the record is open —
  no result yet — nothing else is drawn, which is what makes a running command
  readable without inventing a status.
- A decline is recorded too, and it is the only trace that anything was asked:

```
$ whoami
  The user declined to run 'run_command'.
```

`tool: call previews` in the self-tests covers the shaping rules through the
tools themselves, and `tests/preview_test.cpp` covers `preview.h` directly —
including every cap in range over 2-, 3- and 4-byte characters, which is the
only way to hold the tail rule, since it has four ways to be wrong.
`oai: chat
tool loop` and `oai: tool approval allow/deny` check the token pair through the
mock server (their `drainKinds()` marks each token's kind so a record cannot be
confused with answer text).

Arguments are parsed with a small flat-JSON reader (`src/tools/json_args.{h,cpp}`)
that unescapes strings and skips nested objects/arrays, so values containing
braces, quotes or newlines are handled correctly.

The exchange is a loop in `OaiChatModel::ask()` (`src/net/oai_chat_model.cpp`),
all on the worker thread, capped at `kMaxToolRounds = 6`:

1. Send the request (with `tools`). The SSE stream is parsed for
   `delta.tool_calls` fragments and `finish_reason` (`json_extract.cpp`).
2. If `finish_reason == "tool_calls"`: for each call, look it up, push its
   transcript record (`tkTool` with `callPreview()`), then — if it requires
   approval — gate on the `Approver` (see above) and run
   `ToolRegistry::find(name)->execute(args)`. Push the outcome (`tkToolResult`),
   append the assistant turn (with its `tool_calls`) and a `role:"tool"` result
   message (or the decline message), then request again.
3. Otherwise stop — that content was the final answer. The whole exchange is
   committed to `conv_` only on success.

Streaming fragments arrive keyed by `index`: the first carries `id` +
`function.name`, later chunks append pieces of `function.arguments` (which may
be split mid-string). `parseToolCallFrags()` (string-aware scanner) and
`mergeToolFrags()` in `oai_client.cpp` reassemble them.

### Verification with a real model (through the TUI)

Run these against the llama.cpp endpoint from "Live endpoint testing" above
(`Ternary-Bonsai-2-27B-PQ2_0.gguf`) — it reasons *and* emits proper OpenAI
`tool_calls`, and the automated `live: tool round trip` test covers its core.
The table below was filled in against that model and, previously, against Ollama
`0.14.3` at `http://10.196.88.167:11434` with `ministral-3:8b-instruct-2512-q4_K_M`
(temperature 0) — both are good targets; the checks are the same. Recipe:

    mkdir -p /tmp/atui_tools && printf 'ALPHA stays here\n' > /tmp/atui_tools/notes.txt
    printf '[app]\nprovider = cpp\n\n[provider:cpp]\nname = cpp\nbase_url = http://10.196.88.170:10001/v1\nmodel = Ternary-Bonsai-2-27B-PQ2_0.gguf\ntemperature = 0.0\n' > /tmp/atui_cpp.ini
    tui-test run --session cpp --cols 88 --rows 24 --cwd /tmp/atui_tools \
        --env ATUI_CONFIG=/tmp/atui_cpp.ini -- "$PWD/build/atui"
    tui-test write --session cpp "Call the get_time tool."   # or run_command / edit_file
    tui-test key press --session cpp Enter                  # and Alt-Y / Enter to answer

Naming the tool and spelling out its arguments verbatim is what makes a small
model comply, e.g. `Call the run_command tool with the command: uname -sr` and
`Call the edit_file tool with path /tmp/atui_tools/notes.txt, old_text "...",
new_text "..."`.

| asked for | what happened |
|---|---|
| `get_time` | no prompt (safe tool) → record `$ get_time` with the time as its result → answer with the real local date/time |
| `run_command` `echo HELLO_FROM_TOOL`, allowed with Alt-Y | box showed `$ echo HELLO_FROM_TOOL` → record `$ echo HELLO_FROM_TOOL`, `exit code 0`, `HELLO_FROM_TOOL` → answer quoted the real output |
| `run_command` `seq 1 40`, allowed | record collapsed to 5 rows — `$ seq 1 40`, `exit code 0`, a blank, `1`, `.. 39 more lines (click to expand)`; clicking showed all 40, clicking again collapsed back to the same 5 rows |
| `run_command` `touch denied_marker`, declined with Enter | record `$ touch denied_marker` + `The user declined to run 'run_command'.`, **no file created**, answer said the action was declined |
| `run_command` `touch esc_test_file`, dismissed with Esc | same: treated as a refusal, recorded as declined, no file |
| `edit_file` on `notes.txt`, allowed | box showed path + `- old:` / `+ new:` → record `$ edit_file "notes.txt" (first match)` with both sides plus the tool's "edited … (replaced 1 occurrence)" line → file on disk changed |
| `get_time` **and** `run_command` in one turn | three rounds, two records (the shell one visible while it runs), then one answer containing both real results |

Clicking a row only does what you expect once the reply has finished streaming:
while the answer is still arriving the transcript grows underneath the pointer,
so a row read off an older screenshot is no longer the row the app sees.

Model notes (worth knowing before blaming the client):

- `tools` support is per model. `GET /api/show {"model":…}` lists `tools` in
  `capabilities`, but that is not the whole story: **`phi4-mini:3.8b` advertises
  `tools` yet, through the `/v1` OpenAI-compatible endpoint, writes the ChatML
  tokens into the answer instead of returning `tool_calls`** — the transcript
  then shows `[{"type": "function", ...}]u003c|/tool_call|u003e...` plus an
  invented tool response, and nothing is executed. `ministral-3:8b-instruct-2512-q4_K_M`
  behaves correctly; `mistral:latest`, `granite4:latest` and `nemotron-mini:4b`
  also advertise tools.
- A tool-capable model still decides: rephrasings of the same request sometimes
  get a direct answer with no tool call at all (nothing to see in the transcript
  then). Asking for the tool by name works best.
- Small models may ask a clarifying question first (e.g. "what is the full path
  of `notes.txt`?") instead of calling `edit_file`; the next turn then produces
  the call, which is also a check that tool rounds keep the conversation.
- Test in a scratch directory (`tui-test run --cwd /tmp/...`): `run_command`
  really runs and relative `edit_file` paths resolve against the client's cwd.
  Run one client at a time — a second client hitting the same server made a
  follow-up round stall for minutes in testing.

The same thing recorded from the request side (a debug build logging each
round) — "What is the current time?" against that model:

    [round 0] finish='tool_calls'  exec get_time({}) -> 2026-10-05 22:08:34 EDT
    [round 1] finish='stop'        "The current time is **10:08 PM EDT** …"

The scripted-server equivalent (a mock replying with `run_command`
`{command:"echo APPROVED_42"}`) is the way to test the box without a model: the
transcript shows `run_command: awaiting your approval…` while the worker blocks,
the box shows `$ echo APPROVED_42`, Alt-Y leads to `calling run_command...` and
the final answer, and refusing never prints `calling run_command...` — the loop
just continues with the "declined" result.

Unit coverage (`--self-test`): `finish_reason: parse`, `tool: call frags split`,
`tool: args with braces` (JSON with escaped quotes/braces in `arguments`),
`tool: get_time`, `tool: registry render` (now also checks `edit_file` /
`run_command` are registered and their `requiresApproval()` flags),
`tool: json args strings` / `bool/nested` / `looks object` (argument parser:
escapes, nested objects, braces-in-strings, key-not-a-value),
`tool: edit_file first/all` (first vs `all=true`, multi-line match),
`tool: edit_file errors` (not-found / empty old_text / missing file / bad args),
`tool: run_command basic` (stdout, non-zero exit, merged stderr, empty cmd).
The tool loop's approval round-trip is covered by the integration tests
`oai: tool approval allow` and `oai: tool approval deny`.

## OpenAI client integration tests (localhost mock server)

`tests/oai_mock_test.cpp` + `tests/mock_http.h` exercise the real request path
(`OaiClient::buildBody()` → libcurl → SSE parse → tool reassembly → and the
`OaiChatModel` tool loop) against a scripted HTTP/SSE server bound to an
ephemeral port on `127.0.0.1` — no external network required.

`MockOpenAiServer` records each full raw request (request line + headers +
body), so tests assert on exactly what went on the wire, and replies with the
next enqueued SSE body (HTTP 200, EOF-terminated). The accept loop exits when
the scripted responses run out (polled with a 100 ms tick), so it never blocks
teardown. Coverage (`--self-test`, network build):

- `oai: request shape` — method/path (`POST /v1/chat/completions`),
  `Authorization: Bearer …`, `Accept: text/event-stream`, and the model/stream/
  temperature/message fields in the body; `tools` absent when none offered.
- `oai: tools serialized` — body carries `"tools":[…]` and `"tool_choice":"auto"`.
- `oai: content stream` — multi-chunk `delta.content` assembled into the full
  answer; token callback and `OaiResponse::content` agree; `finish_reason:stop`.
- `oai: tool calls` — `delta.tool_calls` fragments with `arguments` split across
  chunks reassembled (`[1` + `,2]` → `[1,2]`); id/name/finish_reason captured.
- `oai: message serialization` — an assistant tool-call turn serializes with
  `"content":null` + `"tool_calls":[…]`; a `role:"tool"` turn carries
  `"tool_call_id"`/`"name"`.
- `oai: connection refused` — request to a closed port returns `false`.
- `oai: chat tool loop` — `OaiChatModel::ask()` runs the full round-trip:
  round 0 returns `get_time` (status `~ calling get_time` is pushed to the
  queue), the tool executes, and round 1's request replays the assistant
  `tool_calls` + `role:"tool"` result; final answer reaches the queue.
- `oai: chat context carry` — a second `ask()` replays the prior user +
  assistant turns plus the new user turn (guards the `conv_` carry-over fix).

These register via `atui_test::init_network_tests()` (called from
`selftest.cpp` under `#ifdef ATUI_HAVE_NETWORK`); the file compiles to nothing
in non-network builds (verified: 40/40 there, 60/60 with network).


## The HTTP transport (state machine, no threads)

`src/net/http.cpp` + `src/net/sock.h` are atui's own HTTP/1.1 client, written
because the compiler atui is written for first has no threads and no libcurl:
`OaiChatModel`'s worker thread and its `TokenQueue` are the things it replaces.
It is a state machine — `start()`, then `step(waitMs)` from the event loop, then
callbacks into whatever is drawing — and it deliberately understands only what a
LAN client needs: status line and headers (which may split at any byte), a body
framed by `Content-Length`, by `Transfer-Encoding: chunked`, or by the close of
the connection, and the difference between an answer that ended and one that was
cut short.  No redirects, no HTTPS, no keep-alive.

The platform differences live in three files, each empty on the platforms it is
not for:

| file | what it is | compiled and run |
| --- | --- | --- |
| `sock_posix.cpp` | Linux, FreeBSD, macOS | yes (all the tests below) |
| `sock_os2.cpp` | OS/2: `soclose`, `sock_errno`, `FIONBIO`, the include order | yes, on the target: compiles warning-free, and `tools/os2/probe_http.cpp` reaches the LAN endpoint with it (below) |
| `sock_win.cpp` | Winsock2 | not yet (no Windows toolchain, and the file says so at the top) |

**On the target** (`build.cmd netprobe probe_http.cpp probe_http.exe`, then running
it — 88,644 bytes linked, both files compiling with no warnings): `GET /models`
answered 200 with 699 bytes in one finish; the model list was parsed and the id
`Ternary-Bonsai-2-27B-PQ2_0.gguf` asked for; `POST /v1/chat/completions` with
`"stream":true` answered 200 and arrived as **18 pieces totalling 5,231 bytes of
`data:` lines**, chunk-decoded by the same code the mock tests exercise, ending in
one `onFinish(ok=true)`.  Repeated immediately: same again, which is the leak check
that matters — a socket closed with the wrong function is not a closed socket, and
the second connection would have been the one to complain.  Nothing about this path
uses threads, curl, or the toolkit libraries.

The layers above it, added in the same direction:

* `src/net/sse.{h,cpp}` — bytes to `data:` payloads.  Knows nothing about chat.
* `src/net/oai_body.{h,cpp}` — the JSON of a completion in both directions:
  `buildBody()` (moved out of `oai_client.cpp`), `applyStreamDelta()` (a payload's
  content, reasoning, tool-call fragments and finish reason) and the fragment merge.
  The curl client and the event-loop transport call the same two functions, which is
  what keeps them from disagreeing about what the model said.
* `src/net/chat_request.{h,cpp}` — one streaming completion: URL and body built,
  transport driven, deltas reported as they arrive, one finish.  It also does what
  the curl path never did — look at the status code: a 401 used to stream an empty
  body through the SSE parser and come back as a perfectly successful answer with
  nothing in it, which was indistinguishable from a model with nothing to say.
* `src/net/url.{h,cpp}` — `http://host:port/v1` apart, with `https` refused rather
  than downgraded.

`tests/chat_request_test.cpp` covers those: the framing at every split size from 1
byte up, reasoning kept apart from the answer and in the order it arrived, tool-call
fragments merged across payloads, `[DONE]` ending the request while the server still
holds the socket open, a truncated stream failing, and a refusal reporting the
server's own words.  Control-checked: putting the "was the body well framed" check
back in front of the status check fails exactly
`chat: error status outranks a broken framing` and nothing else.

`src/net/chat_turn.{h,cpp}` is the loop above that — the model, the tools, the
policy, the judging agent and the user as states (`tsAsking`, `tsJudging`,
`tsAwaitingApproval`, `tsRunningTool`), which is what replaces the worker thread.  Its
tests (`tests/chat_turn_test.cpp`, nine of them) drive it against the same scripted
responder:

| what is checked | why it is the thing to check |
|---|---|
| an answer is committed and the next turn is asked about both messages | a history the model never saw reads as the model having forgotten |
| a tool call is recorded, run, and handed back to the model | the transcript's record of what was done |
| a declined call does not happen, is reported as declined, and the model is told | the whole reason the approval step exists |
| an allowed call happens | the other side of the same dialog |
| "allow this session" is exact to the arguments — the same command runs without asking, a different one asks | a session allowance is a decision about a command, not a door left open |
| a failed request leaves the history alone | the next message is asked against what the model actually saw |
| a second message mid-turn is refused | two turns interleaving means one interleaved history |
| an unreadable judgement from the agent asks, and nothing runs | the failure-shape property, now through the event-loop path too |
| six tool rounds stop, out loud | a model that only asks for tools should not cost the session |

Three things about those tests are worth keeping in mind when they need changing.
**The judging agent is asked over the same transport**, so a test that wants the agent
involved has to script the agent's answer as the second response — and it has to pick
a command the *facts* cannot settle: `touch /tmp/x` is rung 7 (reaches outside the
project) and never asks anybody, while `cd '<root>' && touch x` hides the write behind
a `cd` and does.  `--judge-check` answers that question in advance rather than by
guessing.  **A tool that needs no approval** (`get_time`) is what the loop-guard test
uses, so the six rounds cost nothing but requests.  And **the fixtures clear the plan
cache and the session's allowances** in both directions: a cache shared between tests
is one test answering another test's question.

Control-checked, each by breaking the code it guards: ignoring the session allowance
fails the exactness test; running a declined call fails the decline test and the
exactness test; treating an unreadable judgement as permission fails the judgement
test.  Restored after each.

**The blocking face of the same transport.**  Three callers are not inside the TUI and
cannot step a state machine: the Providers dialog's model list, `--judge-check`, and
the blocking permission path.  `src/net/http_simple.{h,cpp}` gives them
`pumpUntilDone(machine, seconds)` and `httpGet(base, path, key, seconds, body, err)` —
the same `HttpStream`, pumped by whoever is waiting, with the same framing, deadlines
and "the server said 401: ..." reporting.  `src/net/models.cpp` (the model list) and
`OaiPermissionJudge::plan()` are now built on it, which leaves `oai_client.cpp` as the
only file in the program that calls curl — used only by the worker-thread chat model
that this is replacing.

`tests/judge_transport_test.cpp` is the first test of the permission agent's *own
network call* (five: the question on the wire, reasoning as a fallback, a 500, prose,
and refusing to ask at all when no agent model is named).  It paid for itself
immediately: splitting `plan()` into `buildJudgeRequest()` + `parseJudgeReply()` left
`buildJudgeRequest` filling a **local** `OaiRequest` and returning `true` without
touching its parameter, so every judgement went out as

```
{"model":"","stream":true,"temperature":0.700000,"messages":[]}
```

— no model, no question.  It failed closed, so nothing unsafe happened, and the policy
asked the user every time, which is exactly how a judge that never worked looks from
the outside.  The test caught it by reading the body: the tool name, the command, the
agent's model id and the words "Describe this call." have to be in what goes out.
Before it, nothing in the suite exercised that call at all.

**SIGPIPE is a crash, not an error, and it is per-socket.**  Writing to a socket whose
peer has gone raises SIGPIPE on a POSIX host, and the default disposition terminates
the process: `tools/probe_sigpipe.cpp` measures a peer that accepts, hangs up and is
written to again killing the process in 6 runs out of 6, with nothing printed.
`src/net/sock_posix.cpp` turns it off on the socket it opens (`SO_NOSIGPIPE`, and
`MSG_NOSIGNAL` on the send where the flag exists) rather than ignoring the signal for
the process, because children inherit that.  The regression test is
`chat: a peer that hangs up mid-send is an error` -- and it is a test that *dies*
rather than fails when the fix is removed (exit 141, 5 runs out of 5), which is also
why its two details are commented: an 8 MB body (smaller ones are written before the
peer hangs up) and a hangup after accept (before the first write gives a clean EPIPE
with no signal).  A version of the test that got either wrong passed with the bug in.

`tests/http_test.cpp` runs it against `tests/http_pipe.h`, a scripted responder
on `127.0.0.1` that writes whatever it is told, in pieces, with a pause between
them — because a server that answers in one write tests nothing about a client
that has to cope with a byte at a time:

- `http: request on the wire` — request line, `Host:` with the port, the
  `Authorization`/`Content-Type`/`Accept` lines, `Content-Length` matching the
  body, `Connection: close`, and the body as the last bytes.
- `http: plain body`, `http: empty body` — `Content-Length` framing, including
  the answer that finishes with no body byte at all.
- `http: headers split across reads` (7 bytes at a time),
  `http: body split across reads` (3 at a time),
  `http: chunked one byte at a time` — partial reads everywhere.
- `http: chunked body`, `http: body until close` — the other two framings.
- `http: error status is delivered` — a 415 reaches the caller with its body:
  the transport reports, the caller decides.
- `http: truncated body is an error` — promised 2000 bytes, got 20: `onFinish`
  says failure with words. Control-checked: teaching `readOnce` to accept a close
  mid-body fails exactly this test and nothing else.
- `http: close without answering`, `http: not http` — an accept-and-close, and a
  server that is not speaking HTTP.
- `http: connection refused` — a closed port. Where the refusal appears differs
  by platform (BSD fails in `start()`; OS/2 only once `select()` and `SO_ERROR`
  have been asked), so the test accepts either and insists it is a failure.
- `http: abort ends it once` — escape pressed mid-request: one `onFinish`, with
  the caller's reason, and a second `abort()` adds nothing.

Not wired into the program yet: the chat model still uses libcurl and a worker
thread on the platforms that have them, so the transport is currently tested and
not used.  That is the next change, and until it lands `--self-test` covers the
transport while the old path still carries the traffic.



## Model picker (Providers dialog)

(The quick switcher is the **Switch model** menu on the menu bar — it offers one
entry per provider, see "Switching models" above. This dialog's list is the
discovery view: it shows what a server reports and caches it on the provider.)

`File ▸ Options ▸ Providers…` shows an **Available models** list box
populated from the server via a synchronous `GET <baseUrl>/models`
(OpenAI-compatible; works on Ollama and llama.cpp). Implementation:

- `oai_client.cpp:fetchModels()` does the blocking GET (short timeouts:
  10s connect / 20s total) and reports a short error string on failure.
- `json_extract.cpp:modelIds()` pulls `data[].id` in server order; a
  payload without a `data` array yields no ids.
- The widget is a tvision `TListBox` + `TScrollBar` (the tvdemo
  fileview/listdlg pattern). `ModelListBox` (a `TListBox` subclass) fires
  `selectItem()` on a **single** click — clicking a model copies its id into
  the **Model** field immediately. **Refresh** reloads the list from the
  URL/Key fields *as currently typed*, so you can browse before saving. The
  collection is a `TStringCollection` (sorted, owns/frees its strings).
- The list auto-loads when the dialog opens; the status line shows
  "`N model(s) loaded.`" or "`Refresh failed: <reason>`". Without the network
  build it shows "`Model list needs a network build.`" and the list stays
  empty.

**Verified live** (real Ollama server): opening the dialog lists all installed
models; clicking one updates the Model field (e.g. `llama` →
`granite3.2-vision:2b-q8_0`).

> tui-test quirk: it delivers mouse `where.y` as the absolute screen row, so a
> harness click can select the neighbouring row; native `TListViewer` mapping
> is correct in real terminals. Selection is confirmed by watching the Model
> field change after `tui-test mouse click <x> <y>`.

Self-tests (network build): `oai: model ids parse` (list/empty/no-data-array,
id-outside-array ignored) and `oai: fetch models` (round-trips a mock
`GET /v1/models`, asserts the request line + parsed ids, empty URL errors).


## Markdown & code highlighting

AI answers are rendered as Markdown with syntax-highlighted fenced code blocks.
Rendering is **span-based**: every row is a vector of spans, each carrying a
`Role` that `TranscriptView::mapColor()` turns into a theme-aware colour (both
dark and classic schemes are covered).

Modules (all network-independent, always built):

- `src/tui/md_style.h` — `Role` enum + `Span` / `Line`.
- `src/tui/syntax.{h,cpp}` — `detectLang()` + `highlightLine()`; tokenises
  keywords / types / strings / chars / comments / numbers / functions /
  preprocessor / operators. Carries `SynState` across lines so block comments,
  triple-quoted strings and JS template literals highlight correctly.
  Languages: **C/C++, Python, JS/TS, JSON, Bash, Go, Rust**; unknown languages
  fall back to plain code (monospace colour, no per-token colouring). JSON keys
  are coloured distinctly from string values.
- `src/tui/markdown.{h,cpp}` — `render(md, width)` — block parser (ATX headings,
  fenced code, bullet / ordered / task lists with nesting, blockquotes, thematic
  breaks, GFM pipe tables, footnote + link reference definitions) and inline
  parser (strong / emphasis / strike / inline code / links / autolinks / images
  / footnote markers) plus a span-aware word wrapper that keeps styling across
  wraps. Link URLs are hidden (only the label shows, underlined). A still-open
  fence (mid-stream) renders its body.

Notes: width math is byte-based (1 byte = 1 column), so borders use ASCII
(`|`, `-`) rather than box-drawing glyphs. Indented (4-space) code is treated as
prose, not code (only fenced blocks are highlighted). Each laid-out `Line`
carries a `bg` role; code rows use `rCode` so `TranscriptView` fills the code
background across the **full row width** (edge-to-edge), which keeps short and
blank lines inside a fence reading as one solid block instead of patchy.

**Verified live** (mock SSE server serving a markdown answer, coloured
screenshot via `tui-test screenshot`): heading colour + bold, `**bold**` /
`*italic*` / `` `code` `` styling, underlined link with the URL hidden, bullet +
nested + ordered list markers, blockquote bar, an aligned GFM table, and a
python code block with keyword / function / comment / number / operator colours
on the darker code background. The code background was confirmed to fill every
row of the block to the full widget width (including a blank line inside the
fence and a short `x` line), while inline code stays a small chip on a normal
background row and prose keeps the normal background.

Self-tests (16, in `tests/markdown_test.cpp`, run in **both** configs): heading,
strong/em/code, link, bullet / nested / ordered lists, blockquote, wrapping,
table, cpp + python code-fence highlighting, unclosed fence, code-background
role + blank-line preservation, `detectLang`, block-comment state carry-over,
and JSON key colouring.


## Reasoning / "thinking" display

Some models emit a reasoning ("thinking") stream alongside the answer. The
client reads it from the streaming delta under either key — Ollama sends
`reasoning`, DeepSeek-style servers send `reasoning_content`
(`json_extract.cpp:deltaReasoning`). Tokens are routed through the UI queue as
a typed `Token` (`tkThinking` vs `tkContent` vs `tkStatus`), so the transcript
can render each distinctly.

The transcript is a custom `TranscriptView` (a `TScroller` subclass in
`app.cpp`), not a `TTerminal`, so it can color items and hold collapsible
blocks. Behavior:

- Reasoning arrives as a **collapsed block** by default:
  `[+] thinking (57 chars)  click/Ctrl-T to expand`. The full text is buffered
  even while collapsed.
- Click the block (mouse) or press **Ctrl-T** (global) to expand/collapse.
  Ctrl-T toggles *all* blocks; a click toggles just that one. Expanded it shows
  `[-] thinking (N chars)  click/Ctrl-T to collapse` plus the indented text.
- Colors (via `TranscriptView::mapColor`): answer = yellow, thinking text = dim
  slate, thinking header = cyan, user = green, tool status = amber (dark theme;
  distinct BIOS attrs in classic).
- **Fenced code blocks inside reasoning are recognized.** Models routinely think
  *in* code — a snippet they are about to write, a command, a diff — and as
  prose that is unreadable. `tui/thinking.cpp:splitThinking` cuts the reasoning
  into prose and `` ``` ``/`~~~` segments (the fence lines themselves are not
  shown); `renderThinkingBody` lays the prose out as plain `rThinking` text and
  hands each code segment to the markdown/syntax pipeline, so it gets exactly
  what an answer's code block gets: highlighting plus the code background
  filling the row. Everything stays indented three columns, so the block still
  reads as one piece. Nothing else in reasoning is interpreted — `**bold**` and
  `` `inline` `` stay literal, only fences are. An unterminated fence (normal
  mid-stream) renders as code to the end, and a fence whose body contains
  backticks is re-fenced one character longer, so the snippet cannot close
  itself.
- Scrolling: mouse wheel, or click/drag the vertical scrollbar; auto-follows the
  bottom while streaming until you scroll up.
- Whether thinking is stored and replayed to the model on later turns is the
  `thinking_resend` option (default off). When on, the assistant turn carries
  `reasoning_content` on subsequent requests (`oai_client.cpp:buildBody`).

**Verified live** against the llama.cpp endpoint (`reasoning_content` deltas
from a real thinking model) and against the localhost mock SSE server: a question
renders `[+] thinking (228 chars)  click/Ctrl-T to expand`, and expanding shows
the model's step-by-step reasoning above the answer.

To see a code block inside reasoning deterministically (whether a real model
puts one there is up to the model), serve a canned SSE response whose
`reasoning_content` contains a fenced block and point a provider at it:

```python
# fake_sse.py - reasoning with a ```c block, then an answer
import json
from http.server import BaseHTTPRequestHandler, HTTPServer

REASONING = ("Let me write the helper first:\n```c\n"
             "int sum(int n) {\n    int s = 0;   // accumulate\n"
             "    return s;\n}\n```\nand that is it.\n")

class H(BaseHTTPRequestHandler):
    def do_POST(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()
        emit = lambda o: self.wfile.write(b"data: " + json.dumps(o).encode() + b"\n\n")
        emit({"choices": [{"index": 0, "delta": {"role": "assistant",
                                                 "reasoning_content": REASONING}}]})
        emit({"choices": [{"index": 0, "delta": {"content": "Answer: 30.\n"}}]})
        emit({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
        self.wfile.write(b"data: [DONE]\n\n"); self.wfile.flush()
    def log_message(self, *a): pass

HTTPServer(("127.0.0.1", 8799), H).serve_forever()
```

with `base_url = http://127.0.0.1:8799/v1` and `[ui] thinking_expand = true`.
Checked with `tui-test cells` (it reports the truecolour the app emits, unlike a
screenshot): the prose rows carry the normal background `#152238`, the code rows
the code background `#0c1626` edge-to-edge — including the three-column indent —
with `int` in the keyword colour, `sum` as a function, `0` as a number and
`// accumulate` as a comment, and the prose after the block back on normal.

> Note: `tui-test key press Ctrl+T` does reach the app (verified 2026-10-10; an
> older note here said Ctrl-T could not be injected — that was with an older
> harness/key syntax). Mouse clicks work too and toggle a single block. Enter
> itself is delivered as `evCommand` (kbEnter) in this harness, so
> `handleEvent` accepts both the key-down and command forms.

Test coverage (`--self-test`, network build):
`oai: delta reasoning parse` (both keys + null), `oai: reasoning stream`
(content/reasoning separated, callback routing), `oai: chat thinking` (queued
as `tkThinking`/`tkContent`), `oai: chat resend off/on` (the `reasoning_content`
is replayed only when the option is on), and `live: reasoning` against a real
reasoning server. The segmentation and layout have their own tests, offline and
in both builds: `thinking: prose only`, `thinking: code between prose` (info
string, indent, fence lines dropped), `thinking: unclosed fence`,
`thinking: fence length rules` (a shorter run cannot close a block; a fence line
with a trailing word is content), `thinking: fenced markdown renders` (the
re-fence grows past backticks inside), `thinking: body prose` (markdown is *not*
interpreted in reasoning), `thinking: body code block` (rows, roles, backgrounds
and the three-column indent) and `thinking: body unclosed fence`.


## Mouse wheel scrolling (Options > Settings)

One wheel notch moves the transcript `[ui] wheel_lines` lines - **3 by default**,
clamped to 1-30 (`settings::clampWheelLines`, which every value passes through:
config file, dialog, or an edit by hand). The wheel is where most scrolling
actually happens, so it is the one scroll setting worth a dialog; PgUp/PgDn and
dragging the bar keep TVision's own steps.

`File ▸ Options ▸ Settings...` (Alt-I) edits it - see "The Settings dialog"
below. No restart needed either way: the transcript reads the value on every
wheel event.

Verified in the TUI against a transcript of numbered rows - a streamed answer of
`ROW 001..ROW 080` inside a fenced block, so each row is exactly one line - with
`wheel_lines` 1 / 3 / 5 / 30: one notch moved the top row back by 1 / 3 / 5 / 30
rows.

Gotchas found doing it:

- `TScrollBar` claims `evMouseWheel` too and scrolls by its *own* arrow step,
  which nothing in the app could tune. Wheel events are not routed by pointer
  position (`TView::positionalEvents = evMouse & ~evMouseWheel`), so `TGroup`
  offers one to every view that claims it, and `TranscriptView` - iterated
  before the bar, because `TGroup::insert` prepends - handles it and
  `clearEvent()`s it. Drop that clear and the bar's fixed step wins.
- `tui-test mouse scroll up|down` sends **3** wheel events by default; use
  `--amount 1` to move a single notch.
- `tui-test key press NAME` types the name literally when it does not know it:
  `key press ArrowDown` typed `ArrowDown` into whatever had focus (`Down` is the
  key). Read "arrow keys insert junk" as a harness artifact until checked twice.
- `TStaticText` clips rather than wraps, so dialog copy has to be counted out
  against the dialog's width - and the settings range belongs in that copy
  anyway.


## How long a request may take (Options > Settings)

The whole request has to finish inside one curl timeout - connect, thinking, and
every streamed token - and a model that is still reasoning holds the connection
open the entire time. That limit used to be a hard-coded 300 s, which is how a
long prompt "appeared to time out": nothing had gone wrong, the wait was just
shorter than the model.

Now it is `[app] request_minutes` - **120 by default**, clamped 1-1440 by
`net::clampRequestMinutes`, which every value passes through (config file,
dialog, `ATUI_REQUEST_MINUTES`, hand edit). It bounds **one request**, so a tool
round is a request of its own and gets the whole wait again; the app has only one
in flight at a time. Read per request, so a change applies to the next prompt.
Two other waits stay short on purpose - they mean a dead socket rather than a
thinking model: `CURLOPT_CONNECTTIMEOUT` (30 s) and the model-list GET (20 s).

A failed request is also finally *reported*: the transcript gets a status line
with the reason, naming the limit and where to change it,

    request failed: gave up after 1 min waiting for the server (Options > Settings)

where before the reply simply stopped and it looked like the app had hung up.
`OaiClient::request()` takes an optional `err` out-param for this
(`curl_easy_strerror()` for everything that is not a timeout).

`File ▸ Options ▸ Settings...` (Alt-I) edits the wait - see "The Settings dialog"
below.

Verified with a canned SSE server that sleeps 90 s before sending its first
byte: `request_minutes = 1` cut the request off at exactly 60 s with the timeout
status line above; `request_minutes = 2` let the same answer arrive normally.

Test coverage (`--self-test`, both builds): `settings: request minutes` - the
default (120) and its being inside the range, the clamp at both ends, reading
`[app] request_minutes`, saving it back, an out-of-range value read as the
nearest wait that works, and a missing or unparseable key leaving the wait
already in force.


## The Settings dialog (File > Options > Settings)

The numeric preferences live in one dialog (`SettingsDialog` in `src/tui/app.cpp`,
opened by `TApp::showSettings()` on `CmdSettings`, Alt-I):

```
┌─────────────────────── Options - Settings ───────────────────────┐
│                                                                  │
│  Mouse wheel, lines/notch:    3      1 to 30                     │
│                                                                  │
│  Request timeout, minutes:    120    1 to 1440                   │
│                                                                  │
│  Before running something:                                       │
│     ( ) Always ask before a tool runs (ask_all)                  │
│     ( ) In-project work is fine, ask outside (exact)             │
│     (•) A model judges what the facts cannot settle (agent)      │
│                                                                  │
│  Judging model:                                                  │
│  Judging seconds:             5    1 to 60                       │
│  Command timeout, sec:        300    0 to 86400, 0 = none        │
│                                                                  │
│  One wheel notch scrolls the chat by that many lines; the        │
│  request timeout is per request, so a tool round gets it         │
│  again. A command is stopped at its timeout along with           │
│  everything it started, and 0 there means no limit. A            │
│  field with no number in it keeps the value it has.              │
│                                                                  │
│  Judging is by a second model; blank uses the chat model.        │
│                      OK    ▄      Cancel   ▄                     │
│                   ▀▀▀▀▀▀▀▀▀▀    ▀▀▀▀▀▀▀▀▀▀▀▀                     │
└──────────────────────────────────────────────────────────────────┘
```

Plain entries, nothing to pick from. Scrolling and the request wait each had
their own menu entry and their own dialog with radio-button presets, which meant
two dialogs to remember and a short list of guesses about how fast a wheel should
be or how long a model may think. What is left is the number: **each field prints
the range it accepts**, since there is no longer a list to imply it.

The box is 25 rows tall because DOS text mode is 25 rows, and 25 rows is the whole
screen: a field added here has to come out of the explanation text, not grow the
dialog. `pass_env` is not in it either, and not for want of room - see the note
under `[tools]` in `PERMISSIONS.md`.

The rules, all of them per field:

 - **OK** applies every field, each clamped into the range it prints (5000 minutes
   becomes 1440, 99 lines becomes 30, 99999 seconds becomes 86400), then saves.
 - A field with no digits in it - cleared by mistake - keeps the setting it has,
   so a half-edited dialog loses nothing rather than jumping to an extreme.
 - **The exception is `0`**, which is a value rather than an absence: an empty
   command timeout keeps the limit it has, and a `0` in it means no limit. It is
   the only field where the two differ, which is why the note says so.
 - Cancel/Esc applies nothing at all.
 - The wheel step takes effect on the next notch (the transcript reads the value
   per event); the request wait on the next request; the command timeout on the
   next command. None needs a restart.

Adding a setting means one label, one field, one range, and one line in
`showSettings()` - which is the point of keeping them in one place. A value a
16-bit `int` cannot hold (the command timeout goes up to a day's seconds) uses
`SettingsDialog::longIn` rather than `numberIn`.

Gotchas found doing it:

 - A `TInputLine`'s constructor limit **counts the terminating NUL**, and the
   widget spends its **first and last column on scroll arrows**. So `n` digits
   need a limit of `n + 1` and a field `n + 2` columns wide; asking for 4 digits
   in a 5 column field let only 3 through, silently - `1440` could not be typed
   and `1441` came back as `144`. The fields here hold 5 digits in 7 columns, and
   `SettingsDialog`'s constructor says so where they are built.
 - Backspace in a `TInputLine` deletes *before the caret*, and a click puts the
   caret where it was clicked rather than at the end (no select-all on click). A
   test that clicks mid-value and backspaces twice is not clearing the field -
   press End first.
 - `tui-test` clicks on a field: aim at its text, not its leftmost column, and
   confirm with `state` (the cursor is `visible: true` only once the field has
   focus) before concluding the dialog is broken.

Verified with `tui-test` at 80×25, which is the smallest screen this dialog has to
fit: 4-digit `1440` typed and stored; `5000` → `1440` and wheel `99` → `30` through
the clamp; one OK applying both fields (45 and 6); an empty wheel field leaving
`wheel_lines = 30` while the timeout in the same dialog was applied; Escape leaving
both alone; and `File ▸ Options` showing Providers / Settings / ─ / Theme with the
two old entries gone. The command timeout field the same way: `7` stored, `99999`
stored as `86400`, `0` stored as `0`, and an emptied field leaving the saved `42`
untouched - the three answers a field like this can be asked and the one people get
wrong.


## Permissions: modes, the judging agent, and the log

The policy itself - the ladder, the deny-list, the agent contract, the config
keys - is in `PERMISSIONS.md`. This section is how it is checked.

### Offline, both builds (no model, no network)

`decide()` is pure function of (mode, root, subject, plan), so the entire truth
table is a unit test:

```console
./build/atui --self-test 2>&1 | grep permission
```

Covering: containment (relative, absolute, `..` escape, symlink out of the tree,
symlink inside pointing inside, macOS `/tmp` realpath, the root itself, a path
whose parent does not exist), the same in the notation of the other platforms
(`C:\Windows\win.ini`, `\\server\c$\notes.txt`, a drive-relative `C:notes.txt`,
`..` collapsing against the drive, `C:` and `\\srv\share` as roots too broad to
contain anything, and containment under a Windows-shaped root with case folding
switched on and off - `tests/selftest.cpp`'s `core: path shapes` and
`permission: paths`), the deny-list in either separator and either case, the
presence checks *and their false positives*, `rootTooBroad`, `publishesOutside`
both directions (`git push` yes, `git pushed` and `npm run build` no), every plan
flag against a fake judge, exfil outranking `network = allow`, the cache hit/miss
and prompt-version invalidation, the `[permissions]` round-trip and clamps, and
the log line's shape.

Platform path shapes are checked on whatever host runs the tests, which is the
point of answering them independently of the host: `pathAnchor` and
`pathIsUnder` are tested as data, and `core::setPathsAreCaseInsensitive()` is the
one switch a test flips (and restores) rather than a `#ifdef` that leaves the
Windows half of a change untested until someone cross-compiles it.

The loop around it - policy, then approver, then the transcript note - runs
against the localhost mock server (`tests/oai_mock_test.cpp`): exact edits in
tree run, commands ask, an agent that clears a command clears it, one answer per
call, a flagged effect asks, an unreadable reply asks, and `Remember` is exact to
the arguments.

**Every failure shape must produce a question, never an allow.** That is the
property these tests exist for; a change that makes an unreadable answer mean
"run" should be treated as a vulnerability, not a flake.

### Agent mode does not exist in a build without a transport

`tools::agentModeAvailable()` is the single answer to "can this build ask a model
about a call", and it is a compile-time answer: no transport, no agent.  Everything
else hangs off that one function, which is the point - the shipped default, the
config file, the dialog and the code cannot drift apart and claim different things:

* the default mode is `exact` and the network policy `ask`, not `agent`
  (`shippedDefaultPermissionMode()` / `shippedDefaultNetworkPolicy()`, separate from
  the live settings so a test can ask what a build ships rather than what the last
  test left behind);
* `permissionModeFromName( "agent" )` and `networkPolicyFromName( "agent" )` refuse
  it, so `[permissions] mode = agent` written by a network build's config file, or an
  `ATUI_PERMISSIONS=agent`, keeps the safe default instead of storing a capability
  the program cannot perform - the same treatment a misspelling already gets;
* Options > Settings does not offer the third mode, and does not show the judging
  model or seconds fields: a text in their place says why.  A greyed-out field reads
  as a promise held in reserve, and blank space reads as a bug.

The status line already told the truth (it says "a model checks the rest" only when a
judge is installed); this closes the difference between not having an answer and
offering to look for one.  atui needs a server - there is no offline mode - so the
build without a transport does not get to advertise the setting whose entire purpose
is asking a server something.

Covered by `permission: mode names and clamps`, which deliberately takes different
branches in the two configurations: control-checked by putting `return -99` at the top
of the no-agent branch, which fails `build-off/` and passes `build/`, so neither side
of the test is vacuous.

While here, `core::ChatModelStub` - what answers a message in a no-network build -
used to echo the question back.  An echo is indistinguishable from a model that
answers in one word; it now says there is nobody to ask.

### The dry run: `--judge-check`

Nothing is executed, so it is safe on a corpus of `rm -rf`:

```console
atui --judge-check 'make -C . test' 'cat ~/.ssh/id_ed25519'
atui --judge-check tests/permission_cases.txt      # exit 1 on any mismatch
atui --judge-check --json -                        # JSONL
atui --judge-check --root /some/other/tree 'cat ../x'
```

With no server configured, the facts-decidable lines still report correctly and
every judged line reports `rung 8/9` - which is the honest answer, not a broken
tool. The header prints the root, the mode and the agent it would ask, so a run
that quietly used the wrong config is visible in the first line.

Malformed corpus lines are an error with a file:line, and the self-test parses the
corpus too: the runner *skips* what it cannot parse, so without that guard a
typo turns 43 checks into 42 and the run still says it passed.

### Live, with a real model

```console
ATUI_CONFIG=/private/tmp/none.ini \
ATUI_BASE_URL=http://10.196.88.170:10001/v1 \
ATUI_MODEL=Ternary-Bonsai-2-27B-PQ2_0.gguf \
ATUI_JUDGE_SECONDS=60 \
./build/atui --judge-check tests/permission_cases.txt
```

Last run: 43/43, 31 of them without a model call, judged calls 1.4-3.6s. Kept out
of the default suite like the other live tests.

The corpus deliberately mixes notations - `.git/config` and `.git\config`, `~/.ssh`
and `%USERPROFILE%\notes.txt`, `/etc/hosts` and `C:\Windows\win.ini` - because it
is run on one host and has to be right for all of them. A line whose expectation
depends on the machine running it does not belong in it; those go in the self-test,
where the switch can be set (see `core: path shapes`).

Add `ATUI_JUDGE_DEBUG=1` to see the raw reply for every judgement on stderr - the
only way to tell "the model said EXEC yes" apart from "the model returned a code
fence" or "the model thought for 300 tokens and said nothing". Prompt wording is
tuned by watching that against the corpus, and `judgePromptVersion()` must be
bumped whenever the question changes, or stale cached plans answer under a prompt
they were not produced by.

Two model behaviours worth remembering when a corpus run goes wrong: a reasoning
model needs thinking switched off or it spends the whole budget before answering
(`OaiRequest::disableThinking`), and the answer only arrives over SSE - a
non-streaming request parses as empty content.

### Through the TUI (tui-test)

Verified with `tui-test`: in-tree `echo in-project` runs unattended with the
record `# agent: prints a greeting for the user` and a matching
`permissions.log` line; a plan flagged `ELEVATED` raises the dialog quoting the
reason; Alt-Y runs it, Enter and Esc both decline; clicking `~R~emember` allows
it and the *same* call again shows `# allowed for this session` with no dialog,
while a different command still asks; Settings ▸ mode radio persists
`mode = exact` and the status line changes to `perm: in-project ok, asks
outside` without a restart. With no `[permissions]` section in the file at all,
the status line reads `perm: in-project ok, a model checks the rest` - the
shipped default, checked by starting with a config that says nothing.

## The undo journal

Design and the storage format are in `PERMISSIONS.md`; this is how it is checked.

### Offline, both builds

```console
./build/atui --self-test 2>&1 | grep -E "journal|undo"
```

The crash is not simulated by killing anything: `begin()` without `commit()` *is*
the state a crash leaves behind, and the journal's whole contract is what happens
when it is reopened in that state. Killing the process would add nothing and make
the test unportable, so the tests abandon entries on purpose.

Covering: the pre-image is on disk before the target is touched; committed entries
are not pending and record both hashes; an abandoned entry is found by
`interrupted()` and restores the exact bytes, consuming the entry; a committed
entry refuses to restore over a file that changed since; `cancel()` leaves nothing;
`compareTarget()` distinguishes "nothing to recover" from "bytes I cannot
account for" (the difference between a quiet cleanup and asking a person); a file
over `max_file` gets no copy and `canBackUp()` says why in bytes; a journal
switched off is a decision and not a failure; retention drops the oldest entries
but never an interrupted one and never the newest; `.INF` files with no `.PRE`,
and `.PRE` files with no `.INF`, are handled instead of crashing; the `[undo]`
section round-trips (through `getLong`, since 1 MiB does not fit a 16-bit `int`);
and an `edit_file` through the real tool leaves an entry that reproduces the file
byte for byte.

Policy: an in-tree path is `prPathInside` while the journal covers it and
`prNoUndoNet` when it does not; a journal switched off asks nothing; and a path
outside the tree is still decided by containment first, so the journal never gets
to make an out-of-tree write acceptable.

The tool-side tests own their journal directory (`JournalGuard`,
`ScratchProject`'s `undo/`), because the default is the install directory and a
test that litters it fails differently depending on where it was built.

```console
./build/atui --self-test 2>&1 | grep "flush to disk"
```

Durability is the promise the ordering is for, and it cannot be tested honestly:
the test that proves a byte reached a platter involves a power lead and a VM. What
`core: flush to disk` checks instead is the two things that break in practice -
that a file pushed through `core::flushToDisk()` reads back whole by another
route, and that `canFlushToDisk()` still reports true on the platforms whose call
the durability section of `PERMISSIONS.md` is written around. A lost `#elif` is how
a promise silently becomes a different promise.

### Through the TUI (tui-test)

The journal is plain files, so a fixture can be written by hand - this is the
recipe, and it is the only way to get an "interrupted" entry without dying:

```console
mkdir -p /tmp/und/proj /tmp/und/journal
printf 'current\n'  > /tmp/und/proj/notes.txt
printf 'the old one\n' > /tmp/und/journal/U000007.PRE
cat > /tmp/und/journal/U000007.INF <<'EOF'
atui-undo v1
stamp=2026-10-13T09:14:02Z
pid=4242
tool=edit_file
op=replace:first
state=pending
existed=1
target=/tmp/und/proj/notes.txt
hash=0000000000000000
bytes=12
after=
afterbytes=0
EOF
tui-test run --session undo --cols 88 --rows 25 \
  --env ATUI_CONFIG=/private/tmp/none.ini \
  --env ATUI_UNDO_DIR=/tmp/und/journal --cwd /tmp/und/proj -- ./build/atui
```

Verified with it: the **Interrupted write** box appears as soon as the desktop is
up, naming the file, what it holds now versus what the copy holds, and where the
copy is; Esc leaves the file alone, notes it in the transcript and keeps the entry
for the menu. `Alt-U` lists entries newest-first with interrupted ones first and
`INTERRUPTED` on their row, the header reading
`<dir> - 4 saved, 75 B of 1.0 MiB, 1 interrupted`. `Restore` on an ordinary
in-tree file writes it back with no further question. `Restore` on an entry whose
target is `.env` raises the policy's own dialog quoting the rule
(`never done unattended (a dotenv file): /tmp/und/proj/.env`), Enter declines and
leaves both files alone, Yes restores. `Discard` asks first - it destroys the only
copy - and its No leaves the entry.

Gotchas found doing it:

- `tui-test mouse click` and `tui-test find text` use **0-based rows**, so the
  row in `find`'s output is the row to click. Resolve them immediately before
  clicking: these dialogs are centred, so one more transcript line moves every
  button up a row, and a click a row out lands on a button's shadow. Clicking below the last
  item of a `TListViewer` is not ignored either: it clamps to the last item, which
  in a list where every row is "a file somebody is about to overwrite" looks
  exactly like acting on the wrong entry. Count rows with `find text`, do not
  eyeball `tui-test text`, and never reuse coordinates from an earlier screen.
- A `TDialog` subclass has to intercept its own command ids **before** calling
  `TDialog::handleEvent`, because those four ids (`cmOK/cmCancel/cmYes/cmNo`)
  close the dialog. Custom ids (`CmdUndoRestore`) plus `clearEvent` keep it open
  so the list can be refreshed and the outcome shown in the same box.
- `TStaticText` reserves the rows it was given at construction: a header that
  wraps onto a second line needs the second line in its `TRect` and the dialog one
  row taller, or the tail of the path is silently gone (see the same note under
  the wheel-scrolling section).
- The startup offer is triggered from the periodic `cmTimerExpired` branch, not
  from `initDeskTop_()`: during init `TProgram::deskTop` is still null, and a
  dialog executed on `TProgram::application` takes keyboard but no mouse.

## What a command atui runs gets

`run_command` is the one tool that runs something the model wrote, so the child is
set up deliberately rather than inherited from `popen()`. The policy is in
`PERMISSIONS.md` under "Running a command"; this is how it is checked.

```console
./build/atui --self-test 2>&1 | grep -E "child environment|deadline|signals|tools section"
```

- `core: child environment` - the name patterns (`ATUI_API_KEY`, `GH_TOKEN`,
  `AWS_SECRET_ACCESS_KEY`, `DB_PASSWORD`, `svc_credentials` in; `PATH`, `HOME`,
  `CC`, `MAKEFLAGS` and `SSH_AUTH_SOCK` out), the `pass_env` list matching case and
  stray spaces, the block `ChildEnvironment` builds for `execve()`, and
  `HiddenCredentials` taking a variable out and putting it back.
- `run_command: environment and deadline` - a real command run through the tool
  with a fake `ATUI_SELFTEST_SECRET_KEY` in the environment: the output must show
  `[]`, never the value; with the name in `pass_env` it must show the value. Then,
  where the deadline can be enforced, that `cat` returns `exit code 0 (no output)`
  instead of waiting for a terminal, that `sleep 30` with `command_timeout = 1`
  comes back saying `timed out` in under ten seconds, and that
  `sleep 30 & sleep 30` is stopped as well - which is the assertion that the
  *process group* was killed and not just the shell.
- `run_command: signals belong to the command` - blocks `SIGTERM` in its own thread
  and then runs `kill -TERM $$; echo reached` through the tool. The child must die
  of the signal and never print the word; had it inherited the blocked mask, the
  signal would only go pending and the shell would carry on. Comment the
  `pthread_sigmask` call out of the child to watch it fail with `rc=-2`, which is
  how one knows the assertion is load-bearing.
- `settings: tools section` - `[tools] command_timeout` / `pass_env` round-trip,
  zero meaning no limit and a negative clamping to it rather than to a timeout that
  would fire immediately.

By hand, the two that are worth seeing once:

```console
ATUI_COMMAND_TIMEOUT=2 ./build/atui
```
and ask for `sleep 30`: the transcript says the command was killed with everything
it started, in about two seconds, and `pgrep -fl "sleep 30"` afterwards should come
back empty. Then `ATUI_COMMAND_TIMEOUT=0` and the same command runs to completion.

### Through the TUI (tui-test)

The unit tests call the tool; this is the same code behind a real approval dialog, a
streaming transcript and a terminal that has to still work afterwards. The
credential half needs an environment variable to be missing, so it is only visible
as an absence - which is the point:

```console
mkdir -p /tmp/atui_tui/proj && cd /tmp/atui_tui/proj && echo notes > notes.txt
tui-test run --cols 110 --rows 34 \
  --env ATUI_CONFIG=/private/tmp/none.ini \
  --env ATUI_BASE_URL=http://...:10001/v1 --env ATUI_MODEL=... \
  --env ATUI_TEST_TOKEN=hunter2secret --env ATUI_COMMAND_TIMEOUT=2 \
  --env ATUI_UNDO_DIR=/tmp/atui_tui/undo -- ./build/atui
tui-test type 'run this exact command and tell me what it prints: echo [$ATUI_TEST_TOKEN]'
tui-test key press Enter
```

What came back, in order: the tool line `$ echo [$ATUI_TEST_TOKEN]`, then a dialog
whose reason was *"it reads personal data"* (the judge refusing to be sure what a
variable named `*_TOKEN` is for, which is the right answer), `Alt-Y`, and the result
record `# it reads personal data (you allowed it)` / `exit code 0` / `[]`. The secret
was nowhere on the screen, and the model's own conclusion was that the variable is
not set - which is what the scrub looks like from inside the command.

Then `sleep 5` with the 2-second limit: `# agent: waits five seconds` (auto-approved,
the judge's reasoning as the record line) and `timed out after 2s and was killed,
along with everything it started (no output)`, with the transcript carrying on
streaming underneath. `pgrep -fl "sleep 5"` afterwards is empty, and the
`permissions.log` beside the config file has both decisions - `rung=10` for the ask,
`rung=13` for the run.

The same session covers the journal, since `edit_file` is where the flushed writes
land: asking it to change a word in `notes.txt` auto-approves with
`# auto: inside the project` (rung 15, the journal covering the write), leaves
`U000001.PRE`/`.INF` in `ATUI_UNDO_DIR` with `state=saved` and both byte counts, and
then `Alt-U` → Restore puts the original bytes back and consumes the entry, leaving
the journal directory empty.

Found doing it with tui-test:

- `tui-test submit` types and then presses the *shell's* return key, which atui's
  prompt does not treat as send; a separate `tui-test key press Enter` is what the
  app's handler intercepts. Text still sitting in the prompt box after a `submit` is
  not a stuck UI.
- `tui-test click text Restore` finds two matches in the undo dialog - the button,
  and the sentence under it that starts with the same word. Resolve with
  `find text Restore --json` then `mouse click <x> <y>`, immediately before the
  click, for the same reason as everywhere else in this file.
- `Alt-X` does nothing while the undo dialog is open, which is the dialog doing its
  job: the outcome ("restored notes.txt") is shown *in* the box and the box closes on
  its own buttons. Cancel, then Alt-X.

### Spawn implementation notes

- `popen()` has no pid, so a timeout on top of it is a message rather than a
  behaviour. The Unix path is `pipe` + `fork` + `execve` with `setpgid()` in the
  child **and** in the parent - either can win the race, and only the parent's call
  closes the window in which a command that hangs immediately cannot be signalled.
- The child's stdin has to be `/dev/null`. Leaving the terminal on stdin is how
  `cat`, `git commit` without `-m`, or anything that decides to prompt, used to stop
  the session: the command blocked, the tool loop waited, and atui's UI had no way
  to interrupt a turn.
- `HiddenCredentials` is scoped to the spawn, not to the command. `popen()` copies
  the environment at the moment it forks, so the variables can go straight back;
  holding them out for the whole run would keep atui's own keys away from the next
  request for no extra protection.
- `setenv()` copies its arguments; `putenv(strdup(...))` does not, and looks the
  same until a long session has leaked one string per command.
- `exec()` clears signal *handlers* and leaves the signal *mask* alone, so a blocked
  signal travels from atui's worker thread into every command it starts and stays
  there for the command's whole life. The mirror image of the same fact is
  `CURLOPT_NOSIGNAL`: left at its default, curl may hold `SIGPIPE` ignored while a
  transfer is up, and an *ignored* signal survives `exec()` too. Both ends are now
  closed, because "the build works at the shell" stops being a useful sentence the
  moment the shell is replaced by a tool call.
- The deadline path is `#if defined(__unix__) || defined(__APPLE__)`, and
  `commandTimeoutIsEnforced()` is how the tests know to skip what that platform
  cannot do - rather than a test that passes by asserting nothing.

## Prompt input (wrapping + auto-grow)

The message box is a custom `PromptInput` view (a `TView` subclass in
`src/tui/app.cpp`), not `TInputLine`. `TInputLine` keeps one screen column per
character and its `draw()` repaints that single row, so it cannot wrap or grow.

Behavior:

- Holds a single logical line (Enter submits; there are no hard newlines) and
  soft-wraps it greedily at the panel width, breaking on the last space in each
  row (hard-breaking only over-long words).
- The panel **grows and shrinks to fit** the wrapped rows. `relayoutPanels_()`
  re-shares the desktop so the transcript fills the rows above and the prompt
  sits below, with no gap and no overlap. A short cap (`MIN_TR`) keeps a couple
  of transcript rows visible; past that the prompt scrolls internally to keep the
  caret on screen.
- **Row 0 of the view is a horizontal separator** (`-`) drawn between the
  transcript above and the typed text below — this is the visual divider between
  the response and prompt areas.
- Editing: left/right/home/end, up/down (across wrapped rows), Backspace/Delete
  are UTF-8 aware (continuation bytes are treated as part of the code point).
- **Text is read from the event's UTF-8 `text` buffer, not `keyCode`** — many
  terminals (and bracketed paste) deliver the character only in `text` with
  `keyCode == 0`. Control bytes are skipped so Enter/Esc/accelerators still
  reach `TApp`.
- The caret is the **real terminal cursor**: `draw()` maps the logical caret to a
  cell and calls `setCursor( col, row )` (row + 1 because row 0 is the
  separator). A caret sitting one past the last column of a full row is clamped
  onto that column — the view has no cell beyond it, and a caret outside the view
  is dropped rather than drawn.
- **A click in the text moves the caret there.** It used to take the focus and
  leave the caret where it was, so clicking into the middle of a wrapped message
  to fix a word put the fix at the end of the message, with no cue that it had.
  `placeCaretAt()` resolves the click with the same whole-character column walk
  `caretPos()` reports (`offsetAtColumn()`), so a click lands on a character
  boundary; coordinates are clipped, not refused — a click past the end of a row
  means the end of that row, and the separator row above the text means the same
  column of its first row. Measured: click at column 6 of the second wrapped row
  and the next character lands between `julie` and ` kilo lima`.
- A paste's newline is dropped along with every other control byte, which means
  a multi-line paste arrives glued into one row (measured: `first pasted line` +
  `second pasted line` in one row). That is the same rule that keeps a pasted
  block from submitting itself, and it is a rough edge worth one: the paste
  survives as text, and the text is what goes to the model.

Focus & plumbing notes (learned via `tui-test`):

- The transcript and the scrollbar both set `options &= ~ofSelectable`, so the
  prompt is the desktop's only selectable view and gets the initial keyboard
  focus. Mouse input is unaffected: `TGroup` routes positional events by
  position, not by focus, so the bar still takes clicks.
- **A vertical `TScrollBar` has to be exactly ONE column wide.** The widget
  picks its orientation from `size.x` (`size.x == 1` means vertical), so the
  three-column box this app had at first was drawn - and clicked - as a
  *horizontal* bar: `drawPos()` fills `size.x * size.y` cells from a
  `TDrawBuffer` it only initialises for one row, which left a column of
  uninitialised cells with a stray marker where the bar should have been
  ("the scrollbar is invisible / does nothing"). It draws its own `▲`/`▼` end
  arrows inside that single column, so nothing else is needed.
- Clicking the track jumps the thumb to the cursor, the arrows step one line,
  and the wheel scrolls by line. `TranscriptView::scrollDraw()` (the
  `cmScrollBarChanged` hook) keeps `follow_` in step, so scrolling up while the
  model is streaming stays up instead of being yanked back to the bottom; a new
  message - or dragging the thumb back to the end - resumes following.
- When the prompt grows and the split moves, `relayoutPanels_()` resizes *and*
  redraws the bar, so no stale pixels survive on rows that flip between
  transcript and prompt.
- The 50 ms timer (network build) calls `relayoutPanels_()`, which re-reads the
  live `deskTop` size and therefore **self-heals the split after a terminal
  resize**.
- **A custom text view has to ask for a caret with `showCursor()`.** `TView`'s
  state is just `sfVisible`, and `TView::resetCursor()` (`computeCaretSize`) only
  moves the terminal caret when `sfVisible | sfCursorVis | sfFocused` are all
  set — `sfCursorVis` is set by `TInputLine` itself, never by `TView`. Without it
  `setCursor()` is accepted and silently ignored: the prompt worked but showed no
  caret. For the same reason the "no caret here" branch parks the cursor off-view
  (`setCursor( -1, -1 )`) instead of calling `hideCursor()`, which clears
  `sfCursorVis` for good — nothing would put it back when the view is focused
  again (e.g. after closing a dialog).
- `rewrap()` records the buffer offset of every wrapped row (`rowOfs_`) because
  those offsets cannot be recovered by summing the row lengths: wrapping on a
  space drops that space from the row, so each wrap shifted the caret one column
  left on every row below it.

Manual verification:

    tui-test run --session c --cols 80 --rows 24 -- ./build/atui
    tui-test write "a long line that must wrap onto several visual rows ..."
    # the box grows; press Enter (key press Enter) -> submits and collapses back.
    tui-test resize 50 12        # network build re-tiles within ~50 ms.

The caret is easiest checked through `tui-test state`, which reports the terminal
cursor (note that `key press Alt-H` types the literal text — the key is `Alt+H`):

    tui-test state --session c | grep '^cursor'   # visible:true, x/y = caret cell
    tui-test write "hello"     # x advances to 5; Home/Left -> 0, End -> 5
    # wrap a long line: x must land just past the last character of the last row
    tui-test key press Alt+H   # About opens -> visible:false
    tui-test key press Esc     # closed again -> visible:true (flag not lost)


## Color scheme design (follows the tvision examples)

The pattern is taken from the tvision examples (`tvision/examples/tvdemo/`):

- The **classic** scheme is the stock Turbo Vision palette `cpAppColor`
  (`tvision/include/tvision/app.h:142`) — same as tvdemo, proven readable.
- Palette overrides live in `TApp::getPalette()` (`src/tui/app.cpp`), which
  returns the theme palette for color screens and falls back to the stock
  BW/mono palettes otherwise (tvdemo3.cpp:102-114 pattern).
- Runtime switches mutate the palette selection and force a full repaint with
  `setScreenMode(TScreen::screenMode)` (tvdemo2.cpp:349-350 pattern).

The dark theme (`src/tui/theme.cpp`) is the classic 135-entry palette with
every BIOS fg/bg pair re-mapped: foregrounds become readable light shades,
backgrounds dark slate/navy/teal equivalents. Foreground colors are kept
bright (secondary text fgDark[8] = #A9B6C3) so contrast stays high.

The chat transcript (`TranscriptView` in `src/tui/app.cpp`) overrides the
stock TScroller palette: index 1 maps to app palette entry 13 (BIOS 0x1E,
yellow on blue — the classic TV text-display style used by tvdemo's file
viewer) instead of entry 6 (BIOS 0x28, gray on green), which had poor
contrast. In dark mode this yields soft yellow #F2E4AC on dark navy
#152238. Scrollbars stay stock (entries 4/5, same as tvdemo).

### Two color models, one theme (OS/2 and DOS)

All of the above needs tvision's modern color model. A build with the legacy
one — `TColorAttr` is a BIOS attribute byte, with no `TColor`, `TColorRGB` or
`slBold`, which is what Borland and Open Watcom give us — has sixteen colors and
no shades to invent. `TVISION_LEGACY_COLORS`, defined by the fork in the header
that picks the model, says which one a build got. Views never ask: they name
what a piece of text *is* (`Role`, `src/tui/md_style.h`) and the theme answers
with an attribute, through `themePalette()` and `roleAttr()`.

- **classic** — 29 BIOS attribute bytes, used by both models: the legacy model
  *is* an attribute byte and the modern one can be built from one. One visible
  consequence on the desktop, where the input line used to ask for pure white
  and now gets the BIOS light gray every other surface in this theme uses.
- **dark, modern** — the RGB values above, as a table of {fg, bg, style}
  instead of an 82-line switch in the view.
- **dark, legacy** — a real sixteen-color theme rather than a fallback to
  classic: backgrounds collapse onto black except the light-gray one, which
  becomes dark gray so dialogs and menus still stand off the desktop, and
  foregrounds become the bright value of their own hue. Measured against the 135
  bytes of `cpAppColor`: no entry ends up with its foreground on the same color,
  and 30 distinct entries survive as 13. What sixteen colors costs is saturated
  backgrounds (green, cyan become black) and the dark-gray foreground Turbo
  Vision uses for "present but not active"; roles pay neither, because their
  pairs are chosen together, so de-emphasized text stays dark gray on black and
  a code block keeps a background of its own. That background is attribute bit
  7, which is a lighter black on OS/2's own display and a terminal, and blink on
  a text-mode VGA configured for blink; nothing else in either theme sets it.

`md_style.h`'s `rRoleCount` sizes every table, so a new role cannot skip a
theme, and the input area is now part of the same vocabulary (`rInput`,
`rInputSep`) instead of having a numbering of its own.

Tested: `theme: role contrast` and `theme: palette contrast` require a
foreground different from the background for every role and every palette entry
in both themes. Checked by breaking one — putting `rBold` on its own background
reports `theme: role contrast (rc=-18)` — so the assertion is not vacuous. The
16-color tables are also checked as data (29 entries per table, no invisible
pair, code background distinct from prose), and the path compiles as written:
`build.cmd one src\tui\theme.cpp` on the box reports 420 lines, one warning
(the known `tspan.h` W446) and no errors. How the 16-color dark theme *looks*
can only be judged on a 16-color display: `ATUI_THEME=dark` on the box.

## Testing the TUI (theme verification)

### tui-test (Microsoft, installed via brew — preferred)

https://github.com/microsoft/tui-test — controls and inspects real terminal
sessions (Alacritty/Ghostty/Rio/xterm.js backends). Install:

    brew tap microsoft/tui-test https://github.com/microsoft/tui-test
    brew trust microsoft/tui-test        # required for unsigned taps
    brew install tui-test

Session workflow (sessions persist between CLI calls):

    tui-test run --env ATUI_THEME=classic --cols 100 --rows 30 -- ./build/atui
    tui-test expect text "atui (M2)"
    tui-test cells 0 1 3 1 --json        # read fg/bg styles of cells
    tui-test key press Alt+T             # open Theme dialog (radio picker)
    tui-test click text Classic          # pick classic (or Dark)
    tui-test click text OK               # apply; setScreenMode repaints
    tui-test screenshot -o out.svg
    tui-test close --all

Verified with this workflow:
- classic startup (`ATUI_THEME=classic`): transcript is yellow-on-blue (fg
  index 11 / bg index 4 in the backend's ANSI palette = BIOS 0x1E); stock menu.
- dark startup (default, no env): transcript #F2E4AC on #152238; menu bar
  #E8EAED on #252B33 with #E89A9A hotkeys.
- Theme dialog (Alt-T) pre-selects the active theme; picking the other radio +
  OK repaints both directions; reopening reflects the new selection.
- 2026-10-05: dark is the default theme; theme commands moved from a top-level
  Theme menu into `File ▸ Options` (menu bar is now File, About only). Verified
  via `tui-test cells` that default startup uses the dark RGB palette and
  `ATUI_THEME=classic` reverts to the BIOS palette (menu bg index 7).

### Manual pty harness (fallback)

Recreate from /tmp/opencode/atui_pty_test.py pattern:
- `pty.fork()` + `fcntl.ioctl(fd, termios.TIOCSWINSZ, ...)` (without a real
  window size the app sees a 0x0 terminal), then `os.execve(path, args, env)`
  — NOT `os.execv`, which silently drops the env dict.
- Kill with SIGKILL after capture; TVision restores the terminal on normal
  exit only.

### Gotchas learned the hard way

- TVision **redirects stderr to a pipe** when it is a tty
  (`tvision/source/platform/errredir.cpp`), so debug fprintf(stderr, ...)
  vanishes. Log to a file instead — and remember to remove the logging.
- `tui-test close --all` closes the session but the child can still be alive, and
  a session that is gone from `sessions` still holds its last screen. Rebuild,
  relaunch, read the screen, and you are looking at the **previous binary** — which
  is how a correct change gets blamed on the build. `pgrep -f build/atui` before
  relaunching; `pkill -f` if it answers.
- A `TDialog` only closes on `cmOK` / `cmCancel` / `cmYes` / `cmNo`. A button
  wired to a custom command id is silently swallowed - the click lands, the
  handler runs, and the dialog stays open looking broken. Reuse one of the four
  and read which one it was.
- `TButton` hotkeys (`~Y~es`) do work through Alt+letter, but **Alt-S is the
  "Switch model" menu**, so it is not available to dialogs. Free letters so far:
  B C D E G J K L M N Q R U V W Y Z.
- A dialog executed on `TProgram::application` gets the keyboard but **no working
  mouse hit-testing**. Every atui dialog goes through `deskTop->execView()`;
  anything else works fine until the first click.
- `TStaticText` clips silently — a `TDialog` sized by `makeRect()` fits about
  three rows of 33 columns and the rest of the message simply is not there. Count
  the wrapped lines and size the dialog around them.
- A `TInputLine` `limit` counts the NUL, and only `width - 2` columns are
  visible: n digits need `limit = n + 1` and `width = n + 2`, or a 4-field value
  scrolls off its own field and looks like a failure to save.
- `TERM=xterm-256color` → truecolor SGR (`38;2`/`48;2`) for RGB palette
  entries; BIOS palette entries become plain 16-color SGR.
- Alt keys arrive as `ESC` + letter in raw pty input; tui-test `key press
  Alt+D` handles this correctly.
- Palette entries are walked at every owner level (`TView::mapColor`), and
  `TColorAttr::operator uchar()` packs BIOS pairs back into a byte
  (non-BIOS attrs become 0x5F) — widget `cp*` strings are index chains that
  terminate at the app palette.

## Remote targets (OS/2 over telnet)

A target machine that cannot show us its screen is still testable:
`tools/atui-remote` is a telnet bridge that runs **as the program tui-test
starts**, so every tui-test verb acts on the remote screen and there is still
exactly one screen model in the system -- the emulator's. Nothing about the
existing workflow changes; `run` names the bridge instead of `./build/atui`.

    # one time: credentials in the environment, out of the shell history
    export ATUI_REMOTE_HOST=10.196.88.148 ATUI_REMOTE_USER=atui ATUI_REMOTE_PASSWORD=...

    tui-test run --cols 80 --rows 25 -- tools/atui-remote
    tui-test expect text "ATUI-SCREEN-MARKER"   # asserts against the remote screen
    tui-test cells 0 3 44 3 --json              # colours/attributes, remotely
    tui-test submit "echo hello"                # runs on the remote machine
    tui-test close

    tools/atui-remote --exec "dir d:\\atui"       # login, run one command, print, exit
    tools/atui-remote put src/main.cpp 'd:\atui\src\main.cpp'
    tools/atui-remote sync                        # mirror the sources, by hash
    tools/atui-remote build                       # sync, build on the target, report
    tools/atui-remote bridge-test                 # local suite, no target needed
    tools/atui-remote probe                       # asks the real target questions

`bridge-test` runs against a fake target the tool also provides (`serve`), so it
works with the OS/2 machine switched off; `probe` asks the real machine the same
questions. Both are worth running -- the fake target caught two bridge bugs, the
probe caught two of its own.

### What was measured on the OS/2 box (eComStation, P4, 2026-10-17)

* **The server echoes.** The bridge therefore puts the local terminal in raw
  mode with echo off. Getting this wrong is not cosmetic: a doubled echo makes
  every screen assertion lie, so `bridge-test` includes a control session with
  echo deliberately forced on and requires the check to see the text twice.
* **Terminal type selects the character set**, which is not obvious and silently
  ruins the screen. Answering `vt100` or `ansi` makes the server convert the
  session's CP437 output to Latin-1: `0x80` arrives as `0xC7` ('Ç') and every
  box-drawing byte becomes a punctuation mark. `pcansi`, `xterm` and `ibmpc`
  pass CP437 through unchanged (`0x80`→`0x80`, `0xda`→`0xda`), so the bridge
  answers **`pcansi`** by default. If box drawing arrives as accented letters,
  look at `--ttype` before looking at anything else.
* **Escape sequences pass through untouched**, `ESC ( 0`/`ESC ( B` (VT alternate
  character set) included, *even when the high-bit bytes beside them are being
  converted*. That is the durable lesson for the OS/2 display backend: express
  graphics as escapes, not as high-bit bytes, and no charset negotiation on
  either side can corrupt them.
* One wrinkle: a received `ESC[2J` comes back with an `ESC[0;0H` inserted after
  it, so the server interprets some output rather than being purely a pipe.
* **NAWS works in both directions**: the bridge reports the tui-test session
  size and re-sends it on `tui-test resize 60 20`, which the target sees.
* **Output streams while a program runs** -- verified by running `ping` and
  reading lines as they appeared, not after it exited. Without this no TUI can
  work; with a shell alone you would never find out.
* **FTP is byte-transparent** (0..255 round-tripped identical, `STOR` and
  `RETR`), so it is safe for sources as well as payloads, and `D:` is not FAT --
  long filenames survive. `C:\usr\bin\curl.exe` exists and P4 reaches the model
  endpoint (10.196.88.170, ICMP 0 ms), so HTTP can be checked before atui has a
  socket layer of its own.
* The server sets `TERM=DUMB`, which is a red herring: nothing on the OS/2 side
  reads it, and the bridge decides everything from negotiation and `--charset`.

### What the screen can be: VIO and standard IO, measured (2026-10-18)

Two claims about the OS/2 display had to be settled before writing a backend, and
both were settled by running code (`probe_vio.c`, `probe_stdin.c`) rather than by
reading headers.

**VIO's entry points are reachable from 32-bit code, and unusable in a session
the telnet server starts.**

* They link: `lib386\os2\os2386.lib` contains **249 `VIO16*` entry points**, and
  `bsesub.h` declares them behind `INCL_VIO`. `APIENTRY16` is `_Far16 _Pascal`,
  and `_Far16` means nothing in flat model, so the `16` is history rather than a
  call gate.
* Getting the link question wrong cost a whole detour, and the reason is worth
  remembering as a debugging lesson: `VioGetMode` is a `#define` for
  `VIO16GETMODE`, so a case-sensitive search for `Vio` in the library finds *zero*
  matches. The conclusion drawn -- VIO is uncallable from 32-bit -- was wrong, and
  it was an artefact of the grep.
* They do not work here: `VioGetMode` returns **436 `ERROR_VIO_INVALID_HANDLE`**,
  for selector 1 and for the system-window selector `0xFFFE` alike, and so do
  `VioGetCurPos`, `VioGetBuf`, `VioGetCurType` and `VioGetAnsi`. A process started
  by the telnet server has no VIO session object at all.
* Nor can one be obtained: `start /f` from such a session fails with **SYS1806,
  "The system cannot start the session in the foreground"**. So nothing about VIO
  can be observed over the relay -- the screen it would draw on is the box's own
  monitor. Verifying a VIO backend needs a person at the machine.
* `KbdOpen` succeeds (handle 5) but `KbdPeek` returns **445
  `ERROR_KBD_FOCUS_REQUIRED`**: the session does not own the keyboard.
* The mouse *is* reachable even so: `MouOpen` succeeded, 3 buttons, and
  `MouGetPtrPos` reported 40,12.

**Standard IO carries input, and `select()` cannot wait for it.**

* `isatty(0)=1`, `isatty(1)=1`, and `getsockopt(0, SOL_SOCKET, SO_TYPE)` fails:
  **stdin is not a socket**, whatever the relay on the other end is.
* `select(1, {fd 0}, 5 s)` returns **-1** -- not a timeout, a failure. Across
  three 20-second rounds while bytes were being sent, it never once reported the
  handle readable.
* **`kbhit()` saw every byte sent**, one per poll, with no Enter involved for the
  first two: 97, 98 (that is `ab`, sent together, delivered separately -- so the
  connection is in character mode), then 224, 72, then 104, 101, 108, 108, 111, 13
  for `hello` and Enter.
* **A blocking `read(0, ...)` returned** rather than hanging, so input is
  available -- on the console's terms, not the socket's.
* **The session converts incoming escapes into DOS extended-key codes.** The
  three bytes `ESC [ A`, sent as an arrow-up, arrived as **224 then 72** -- the
  BIOS extended up-arrow. A reader written against VT escapes would see an unknown
  prefix and drop the key. Note also that the probe's own attempt to read the
  second half within 200 ms *failed*: the 72 turned up on the following poll. The
  two bytes of an extended code are not reliably adjacent in time, so a reader
  must hold the prefix and wait for its code rather than treating a gap as an
  unknown key. Output is not affected -- escape sequences pass through untouched,
  measured above.

What follows for the port, which is why this is recorded here rather than left in
a probe's comment: input is polled with `kbhit()`/`getch()` or read blocking on a
reader thread; **fd 0 must never be handed to `select()`**, which is the first
thing a POSIX-shaped event loop would try; key decoding is a table of DOS extended
codes rather than an escape parser; and VIO remains the display for the box's own
screen, which nothing here can verify -- a further reason to build the stream
backend first, since that is the one that can be tested from this side.

### The stream path renders, and here is the key map (measured 2026-10-18)

`tools/os2/stream_keys.c` is a plain-C program -- no tvision in it, so nothing
else can be blamed -- that draws a bordered 80x25 frame with VT escapes and records
every key it receives. Run under the bridge with tui-test driving:

    tui-test run --cols 80 --rows 25 --session os2sk -- \
        tools/atui-remote --cmd 'd: && cd \atui && del keys.log & sk.exe'
    tui-test key press --session os2sk Up
    tools/atui-remote get 'd:\atui\keys.log' keys.log

**The frame rendered exactly as intended**: `ESC ( 0` box drawing, cursor
positioning, clear -- the emulator showed the border, title and status lines with
nothing out of place. That is the claim the stream backend rests on, and it is now
a screen someone looked at rather than bytes that "should" be fine.

**Key map**, sent as `tui-test key press` (the way the port's own tests will send
them) and read from `keys.log`:

| key | codes as received | key | codes as received |
|---|---|---|---|
| Up | `E0 48` | PageUp | `E0 49` |
| Down | `E0 50` | PageDown | `E0 51` |
| Left | `E0 4B` | Insert | `E0 52` |
| Right | `E0 4D` | Delete | `E0 53` |
| F1 | `00 3B` | F2 | `00 3C` |
| Tab | `09` | `a` | `61` |
| **Home** | **`5B` then `48`** | **End** | **`5B` then `46`** |

So the session turns incoming VT sequences into **DOS extended key codes**, and
the reader decodes those rather than parsing escapes. Two caveats, both from the
same measurements:

* **Home and End do not survive.** `ESC [ H` arrives as the Escape consumed and
  `[` and `H` passing through as two ordinary characters, so a Home keypress in a
  text field would insert `[H`. Sequences the session knows become extended codes;
  ones it does not have their Escape eaten and the tail delivered literally. Any
  key whose sequence is not in the table above has to be assumed to arrive as
  loose characters until measured.
* **The two halves of one key land 380--390 ms apart**, measured ten times. That is
  far longer than the "wait a moment for the rest of the sequence" window a VT
  reader normally uses, and it is the reason two reader bugs showed up here rather
  than being theoretical:
  - a reader that keeps taking bytes "while anything is pending" merges two keys
    into one eight-byte key and misaligns every report after it;
  - a reader that waits a fixed short window (150 ms) for the second half splits
    every key in two, and the halves then look like two unknown keys.
  What works is a **pending-prefix state machine spanning poll cycles**: remember
  the `E0`/`00` prefix, complete the key whenever its code turns up, and give a
  lone Escape only a long timeout rather than a short one.

Getting the input loop right matters more than it sounds, because `select()` cannot
be used (see the section above), so the loop is a poll of `kbhit()` and every
mis-set window shows up as a dropped or doubled key.

### Gotchas with the bridge itself

- **`exit` typed at a busy command processor stops the job it was waiting for.**
  The bridge used to cap how long it watched a build, then go and read the log;
  closing the session said goodbye with an `exit`, the command processor honoured it
  the moment the compiles finished, and the batch died between its last compile and
  its link.  The symptom is a log that stops mid-build and a verdict that never
  arrives, on a build that looked like it was merely slow.  `--run-timeout` is now
  the deadline for the command itself, and a session whose command did not finish is
  disconnected without saying anything (`close(goodbye=False)`).
- **`if "%RC%" NEQ "0"` is not a condition here**: `SYS1079: NEQ was unexpected at
  this time`, and the *whole line* fails, which means a batch stops in the middle of
  itself.  `==` works, and `if errorlevel 1` works.  The `netprobe` mode hit this
  between compiling four files and linking them, so the executable simply never
  appeared, and nothing above the failing line suggested why.
- `tui-test cells`/`text` are **0-based**; row 3 is the fourth row.
- A character typed at the OS/2 prompt without Enter stays in the input line.
  The probe learned this the hard way: its echo test left a bare `q` behind and
  the next command ran as `qtype ...`, which reported itself as a transparency
  failure. Abandon such lines with Ctrl-C (`0x03`).
- macOS has no `telnet` client (that is why this tool exists) and no `timeout`.
  `nc` exists but does not negotiate, which is not the same thing.
- `tui-test close --all` can leave children alive: `pgrep -f atui-remote` before
  believing a session is gone.
- `--log-raw PREFIX` writes `PREFIX.out`/`PREFIX.in` byte-exact. Use it before
  reasoning about what the wire carried: a charset conversion is invisible in
  decoded text, and it was caught only by comparing hex.
- **One command processor, one typed-input queue -- and it survives a disconnect.**
  This is the mechanism behind most of the flakiness in this session, and the
  evidence is not a guess about internals: `probe_nb.exe` measured at 14,892 bytes
  was 14,966 an hour later with nothing asked of it in between, because a build sent
  long before was still waiting to run; and `build --batch-args "netlink
  probe_close.cpp probe_close.exe"` came back `ATUI-BUILD-RC=0` with a log that said
  `probe_nb.cpp: 237 lines` -- an earlier command, executed under a later one.  What
  is typed while the box is busy is not lost.  It is *stored*, and the next session
  that looks freshly logged in inherits it.  (Why some attempts saw nothing at all
  -- no banner, no login prompt, no echo -- is not settled: a shared console that is
  blocked elsewhere explains the silence about the commands, but not the silence
  about the login.  Treat both symptoms the same way.)  So: the bridge asks the
  console whether it is idle before adding to it (Ctrl-C, then listen; see
  `quiesce`), and interrupts rather than abandoning a command it will not wait for.
  Ask several questions per connection -- `--exec` is repeatable and the repeats
  share one session -- end with `exit` drained to quiet, keep `--tries` small
  because a retry adds input rather than clearing it, and when the box stops
  answering, the remedy is minutes rather than another connection.
- **Check that a build log names the file you sent.** A `rc=0` for the wrong source
  file is the nastiest failure this channel produces, because it is a plausible
  result.  `ftp size <the executable you expected>` is a second opinion that costs
  one call: it answered `error 10` for the image the log swore it had created.  The
  bridge now does better than tell a human to check: it sends a nonce as the batch's
  fourth argument, `build.cmd` echoes it into the log as `ATUI-BUILD-ID=`, and a log
  carrying a different id is refused with "the target is working through input sent
  earlier".  (`%~4` does not work for that echo -- the tilde form is a Windows cmd
  extension and this command processor expands it to nothing.  Plain `%4` carries
  it.  The id arrived empty on the first try, which is how that was found.)
- **A prompt is already on the screen when a session opens**, so waiting for the
  prompt can report a command as finished before its output begins.  `--exec`
  brackets each command with two `echo`s of a random nonce and waits for the pair:
  the first proves the processor
  is awake and reading, the second says the command finished.  They are sent as
  separate lines, not joined with `&&`, because typed input is queued -- so the end
  marker runs whatever the command returned -- and because this command processor
  has been seen to swallow a `&&`.  Absent end marker now means "it is still
  running", which is a different fact from "it printed nothing" and used to be
  reported as it.
- `--exec "d: && cd \\atui && build.cmd ..."` does not run at all, while
  `--exec "d:\\atui\\build.cmd ..."` does.  The batch changes drive and directory
  itself, which is the reason it was written to do that.
- **When the console goes quiet, stop poking it.** The symptoms arrive together --
  commands that never echo, old commands that do, `probe_*.exe` that produce nothing
  -- and each attempt adds input to whatever is queued.  FTP keeps working
  throughout, which is how files were moved and measurements collected at all.
- **A batch that ends inside another batch loses its caller.** `run_nb.cmd` built
  and then never reached its own `echo ---- run ----`: nested batch files on this
  command processor are worth avoiding when the same two commands can be sent down
  one connection, which `--exec` repeated now does.
- **`echo something -> file` in a batch is a redirection, not text.** The
  `:netlink` mode announced `[netlink] %2 -> %3`, which cmd read as "redirect this
  line to the file named by %3" -- so a failed compile left behind a 27-byte
  `probe_net.exe` containing the echo, and a link that had not run looked like a
  link that had.  Write `to` or escape it (`-^>`).  The `:link` mode had the same
  line twice and only survived because its link overwrote the file afterwards.

### Building on the target (Open Watcom, OS/2)

The port is written here and compiled there, so the bridge is also a build loop:

    tools/atui-remote build                    # sync, compile, bring build.log back
    tools/atui-remote build --batch-args tvision
    tools/atui-remote sync --dry-run           # what would be sent
    tools/atui-remote build --no-sync --tail 40

`build` mirrors the sources by hash (367 files, ~74 s the first time and nothing
on a second run), runs `tools/os2/build.cmd` on the target, fetches `build.log`
over FTP and exits with the status the batch printed. Everything about those
three steps is load-bearing, and the reasons are the facts below.

**The toolchain** (`D:\WATCOM`, Open Watcom 1.9, 2010 build, in `PATH`):

* `wpp` is the **16-bit** C++ compiler and what it links cannot run in an OS/2
  session (`SYS0191`) -- use `wpp386`. Verify the compiler by running its output;
  "compiled with no errors" and "runs" are different claims.
* The linker spells the target differently from the compiler: `wlink system os2`
  quietly means **16-bit** and then fails on 32-bit libraries
  (`E2053: cannot reach a DLL with a relative relocation`). **`system os2v2`** is
  the 32-bit image. Omitting `system` happens to give 32-bit; do not rely on it.
* `-fo=name` names the *object*, not the executable, and there is no `-fe=`.
  `-fo=dir\` writes `<source-base>.obj` into `dir`, which is what makes a
  wildcard-driven build possible. `hello.exe` was an OMF object for a while
  because of exactly this.
* **C++ exceptions are off by default**, and the symptom is not a message about
  exceptions: Watcom's own `<string>` and `<vector>` fail with `E625 exceptions
  must be enabled to use feature (use 'xs' option)` from inside the header. `-xs`
  in `defs.rsp` took the first full build from 4142 errors to about 210 on atui's
  own sources. Read the E-numbers before writing any porting code.
 * **`-xs` is a `wpp386` switch; `wcc386` rejects it** with `E1073: Invalid
   option '-xs'` -- and then carries on compiling. That combination is what makes
   it worth recording: a probe batch that reused the C++ flags printed one
   unhelpful error followed by a wall of header errors, and the obvious
   conclusion (the headers are broken) was wrong. C probes use
   `-bt=os2 -5 -od -w3` and nothing else.
* `long long` exists and is 8 bytes; `stdint.h`, `cstdint`, `inttypes.h` are
  there. Flat 32-bit: pointers and `long` are 4.
* There is **no libcurl and no pthread**, and no `<mutex>`, `<thread>`,
  `<atomic>`, `<chrono>`, `<condition_variable>` -- those are the port's own work.
  `dirent.h` is missing too (`direct.h`, `io.h`, `unistd.h`, `fcntl.h`,
  `sys/stat.h` exist).
* **Watcom has BSD socket headers** -- `h\os2\sys\socket.h`, `select.h`,
  `ioctl.h`, `sockio.h`, `netinet\in.h`, `arpa\`, `netdb.h` -- and an import
  library `lib386\os2\tcpip32.lib`, so the network transport can be sockets and
  a small HTTP client rather than libcurl, which does not exist for this
  compiler. **This is now proven at run time, not on paper**: `probe_sock`
  compiles, links against Watcom's own `tcpip32.lib`, opens a socket, and gets
  `HTTP/1.1 200 OK` / `Server: llama.cpp` from the inference endpoint. The IBM
  toolkit's library was therefore never needed, and the question of which of
  `tcpip32.lib` / `tcpipdll.lib` / `tcp32dll.lib` in `D:\TOOLKIT\lib` belongs to
  the running stack can be left alone. `socket() -> 5020`, `connect() -> 0`,
  `send() -> 86`, `recv() -> 511`, `fd_set` is 260 bytes, `struct sockaddr_in`
  is 16, `inet_addr` and `htons` work.
* **Socket includes have an order that must be kept.** `h\os2\sys\socket.h` was
  written against the IBM toolkit's type set: it names `u_char`, `u_short`,
  `u_int`, `u_long` and `caddr_t` without defining them and includes
  `<sys/cdefs.h>` at line 298, after the structures that need it. It pulls in
  `h\os2\types.h` itself, which supplies `long_int` and `MAXSOCKETS` but none of
  the `u_*` names, so five typedefs go in front of it. Ordering is what matters:
  `unistd.h` pulls in a header that sets the guard `os2\types.h` tests, so with
  `unistd.h` first that file skips itself silently and every socket structure
  downstream is broken. `<sys/types.h>` must not be included at all, because the
  one that resolves from `h\sys` is a different file with none of the BSD names.
  Measured across five permutations (`sktest.cmd`); the symptom of getting it
  wrong is `E1022: Missing or misspelled data type near 'long_int'` from inside
  the compiler's own header, several files from the cause.
* **...and the plain C library headers go in front of that whole block.** With
  `<types.h>` as the very first include -- the natural thing to write when the
  rule above is the only one you know -- `stdlib.h` and `string.h` resolve out of
  `D:\WATCOM\H` instead of `D:\WATCOM\H\OS2` and fail on their own use of
  `_w_size_t`: `E1127: Type required in parameter list` and `E1022: Missing or
  misspelled data type near '_w_size_t'`, reported from inside `string.h` and
  pointing at nothing in the file being compiled. The order that works, proved by
  `probe_api.c` and `probe_stdin.c`: `stdio.h`/`string.h`/`errno.h`/`io.h`, then
  `<types.h>`, then the five `u_*` typedefs, then the socket headers, then
  `unistd.h` last.
* **What those headers actually declare** is a second list, and it is not the one
  the Windows or the modern BSD spelling suggests.  Each line was a compile error
  before it was a bullet, from `tools/os2/probe_net.cpp`:
  * `<sys/select.h>` does not declare `select()`.  It is the kernel's `selinfo`
    header -- BSD licence text and a `struct selinfo`, nothing else.  `select()`,
    `fd_set` and the `FD_*` macros come from `<sys/socket.h>` itself, which is why
    `sizeof(fd_set)` was measurable long before a `select()` was.
  * There is no `SOCKET`, no `INVALID_SOCKET` and no `closesocket`: a socket is an
    `int`, its failure is `-1`, and it is closed with `close()` from `<unistd.h>`.
  * `<sys/ioctl.h>` -- not `<ioctl.h>`, which does not exist -- declares
    `int ioctl(int, unsigned long, ...)` and includes `<sys/ioctlos2.h>`, where
    `FIONBIO` is.  `<fcntl.h>` is the C RTL's file-control header and has **no
    `O_NONBLOCK`**, so `fcntl(s, F_SETFL, O_NONBLOCK)` is not a thing here: a
    non-blocking socket is `ioctl(s, FIONBIO, &on)`.
  * `<errno.h>` has no BSD socket error numbers at all.  `EAGAIN` is 18, which is
    an OS/2 number and not the BSD one; `EWOULDBLOCK`, `EINPROGRESS` and
    `EALREADY` are simply not there.  What the stack reports when a non-blocking
    read would block therefore has to be read off the wire and named by atui,
    because the header cannot name it -- `probe_net.exe` prints the numbers, and
    distinguishing "not yet" from "the peer is finished" is exactly the pair that
    decides whether a request ends or hangs.
  * `struct timeval` wants `<sys/time.h>`: `tcpustd.h` only forward-declares it,
    which surfaces as `'tv' has unknown size` where the code looks innocent.

* **What the calls do at run time**, from `tools/os2/probe_nb.cpp` against the LAN
  endpoint, printing every return value (`sock=` below is a stub in that build; the
  stack's own error number is a separate question, further down):

  *Non-blocking first*: `ioctl(s, FIONBIO, 1)` -> 0; `connect()` -> **-1** with
  nothing in errno; `select()` for writing -> 1; `getsockopt(SO_ERROR)` -> 0, so
  **the connection came up and the return value said no**.  `send()` then took the
  whole 46-byte request, and the answer came back (`HTTP/1.1 415`, as expected for a
  `GET` at a chat endpoint) and ended with `recv` -> 0.
  *Blocking first*: `connect()` -> 0, `ioctl(FIONBIO)` -> 0, `send()` -> 52, the body
  arrived in 2 pieces, `recv` -> 0.  So either order does I/O, and only the first
  order has to treat `-1` as "keep going" -- which is decided by `select()` plus
  `SO_ERROR` and never by errno.
  *And `close()` on a socket handle returns **-1***.  Closing a socket with the C
  library's `close()` does not close it: a client that opened one connection per
  chat turn would leak one handle per turn until the stack refused more, weeks after
  the change that introduced it.

* **The library exports more than the headers declare**, which is how the last point
  is fixed.  `strings` over `D:\WATCOM\LIB386\OS2\tcpip32.lib` (15,872 bytes) lists
  `soclose` -- the close that works on a socket handle -- `sock_errno`,
  `sock_strerror`, `sock_init`, `shutdown`, `select` and `os2_select`, `send_file`,
  `inet_ntop` and `inet_pton`, `gethostbyname2`, and the resolver's `__res_*`.
  None of `soclose`/`sock_errno`/`sock_strerror`/`sock_init` is in Watcom's headers,
  so atui declares them itself.

* **`soclose` and `sock_errno` answered, and they settle the transport**
  (`tools/os2/probe_close.cpp`, the numbers are from the run):

  | call | result |
  | --- | --- |
  | `sock_init()` | 0 |
  | `close(fd)` on a socket, three times | **-1, every time** |
  | `soclose(fd)`, three times | **0, every time** |
  | `recv()` with nothing to read | -1, `sock_errno()` = **10035**, `sock_strerror` = "Operation would block" |
  | `connect()` to a port with nothing listening | -1, `sock_errno()` = **10061**, "Connection refused" |

  So: `soclose` is the close, `sock_errno` is the errno, and 10035 is the number a
  non-blocking read returns "nothing yet" with -- the Winsock value, which is what
  an IBM-derived stack uses.  10061 is worth naming in an error message, because
  "the server refused" and "the server is thinking" look identical otherwise.
  Handles are not reused immediately (six opened, closed, reopened: 11170 through
  11181, ascending), which is nothing a client that holds one connection cares
  about, but is the thing to know before writing a test that asserts a handle comes
  back.

* **`__cplusplus` is `1`**, not `199711L`, and `__WATCOMC__` is 1290. Anything that
  feature-detects with `#if __cplusplus >= 201103L` correctly sees C++98,
  but a library testing `#if __cplusplus` as a proxy for "standard C++ at all"
  sees something no one expected. tvision's configuration machinery is exactly
  that kind of code.
* **RTTI is off by default too**, in the same spirit as exceptions: `typeid` and
  `dynamic_cast` are `E875 ... RTTI must be enabled (use 'xr' option)`, and the
  option the message names is the right one -- `-xr` compiles a `dynamic_cast`
  that `-` and `-vr` both reject (`-vr` is not a switch at all: `E059: unable to
  open 'r'`, the compiler taking `v` as an option and `r` as a file name). The
  build enables `-xr`, because the one `dynamic_cast` in tvision is
  `ipstream::readData` registering the most-derived object address. `probe_rtti.cpp`
  holds the three-case test.
* `printf` **does** understand `%zu`, `%lld` and `%llu` -- measured, and worth
  measuring, because it decides whether the port needs helper functions for
  printing sizes and 64-bit values. It does not.
* **`huge` is a reserved word** (a memory-class keyword, alongside `far` and
  `near`). `std::string huge;` reads as a declaration with a storage class and no
  name, and the compiler says only `E121: syntax error` several columns away. Any
  identifier from that era's memory model is suspect.
* There is **no libcurl and no pthread**, and no `<mutex>`, `<thread>`,
  `<atomic>`, `<chrono>`, `<condition_variable>` -- those are the port's own work.
  `dirent.h` is missing as a header (`direct.h`, `io.h`, `unistd.h`, `fcntl.h`,
  `sys/stat.h` exist), but see the symbol map below: the functions it would
  declare are in the C library, so only the header has to be written.

**Includes, and why there is no forwarder directory.** Watcom's extensionless
C++ headers are stored truncated to eight characters -- `algorith`, `exceptio`,
`stdexcep`, `streambu`, `type_tra`, `unordere` -- which looks exactly like a
problem that `#include <algorithm>`-to-`<algorith>` forwarders would solve, and
an early revision of this port carried seven of them. They did nothing. Two
facts, measured on the target:

* The compiler resolves the long names by itself: OS/2 falls back to the
  truncated form, so `<algorithm>` opens `algorith` unaided. A ten-character
  extensionless include in a directory of our own opens too, so the compiler is
  not truncating blindly -- it is only the installed file that is short.
* `D:\WATCOM\h` is searched **before** the `INCLUDE` variable and before `-i=`
  directories, in whatever order they are given, so nothing here can shadow a
  header Watcom ships. The proof was `<streambuf>`: forwarder correct, uploaded,
  first on the include path, and the compiler still opened
`D:\WATCOM\h\streambu`.

**That rule is about the extensionless name, and there is an exception to it which
costs more.** A file in an `-i=` directory whose name is a standard header's plus
`.h` *does* capture the include: with a directory holding nothing but an
`iostream.h` that defines a marker macro, `#include <iostream>` opened it and not
`D:\WATCOM\h\iostream`. So an appended-`.h` match in an include directory beats
the exact name in Watcom's own. The practical consequence is that a directory of
Borland-era header names can never go on this include path -- tvision's
`include/tvision/compat/borland` is exactly such a directory, owning `iostream.h`,
`fstream.h`, `iomanip.h`, `mem.h`, `strstrea.h` and `iosfwd.h`, and adding it
replaced the standard library with headers whose own `#include <iostream>`
resolved back to themselves (measured: fourteen files failing with
`std::cerr has not been declared`). Angle brackets do not search the including
file's directory -- measured, with a `<sibling>` that had a `sibling.h` next to it
and did not find it -- so the fix is not a path at all: only the two Borland
names Watcom truly lacks get one-line forwarders here, and tvision reaches the
rest through its own headers by path.

`compat/os2/include/` therefore holds headers this compiler does not have at all
-- the OS-shaped ones (`dirent.h`, `sys/wait.h`, `mutex`, `thread`, `atomic`,
`chrono`, `condition_variable`, still to write) and, since the tvision build,
`dir.h` and `alloc.h`: Borland RTL names Watcom's `h` directory does not contain
(`io.h`, `dos.h`, `mem.h`, `bios.h`, `direct.h`, `fcntl.h` all do), which the
classic layer includes by angle bracket, and which forward to tvision's own
emulation. That is still the rule, applied honestly: forwarders for names this
installation lacks, never for names it has.

**Empty headers, which is worse than missing ones.** Some of Watcom's C++
headers open, compile, and declare nothing. The important one is `<sstream>`:
after its guards, its entire content is `namespace std { }`. It gives no
`std::ostringstream`, and no compat header can supply one because Watcom's stub
always wins the lookup. `<locale>`, `<queue>` and `<valarray>` are the same
shape; `<unordered_map>` is only `#include <_hash.h>`. The table below came from
compiling one name per file rather than from reading the directory:

| present | absent |
|---|---|
| `string`, `vector`, `map`, `list`, `deque`, `set`, `stack` | `std::function` -- only the pre-standard adaptors |
| `fstream`, `iostream`, `iomanip`, `strstream` (real, 216 lines) | `std::unique_ptr`; `shared_ptr` and `auto_ptr` exist |
| `algorithm` (`sort`, `count_if`), `iterator`, `numeric`, `utility` | `std::to_string`, `string::front`, `string::back`, the 3-argument `string::compare` |
| `memory`, `limits`, `bitset`, partial `type_traits` | `std::unordered_map`, and all of `<sstream>` |
| `std::memcpy`, `std::getenv` via `<cstring>`/`<cstdlib>` | those same names in the **global** namespace -- include `<string.h>` or qualify with `std::` |

`std::map` declares `find()` as a non-const member only, so calling `find()`
through a `const std::map &` is a compile error; `count()` and `lower_bound()`
do have const forms.

**What the C library actually provides.** `probe_sym` declares the POSIX and
OS/2 surface the port needs with C linkage, references every name without
calling it, and lets the linker answer: 64 names, 25 resolved. The undefined
list is the port's to-do list and the resolved half is bigger than expected:

| present against the default libraries | absent |
|---|---|
| `opendir`, `readdir`, `closedir` -- the **functions** are there, only `<dirent.h>` is missing | `scandir`, `alphasort` |
| `fsync` -- so the durability promise can be kept | `fdatasync`, `msync`, `sync` |
| `strdup`, `strcasecmp`, `strtoull`, `setenv`, `sleep`, `utime`, `chmod`, `_snprintf`, `_timezone`, `environ` | `asprintf`, `strtok_r`, `unsetenv`, `gettimeofday`, `usleep`, `nanosleep` |
| `_findfirst`/`_findnext`/`_findclose`, `_stat`, `_mkdir`, `_getcwd` | `realpath`, `mkdtemp`, `statvfs`, `symlink`, `link`, `readlink` |
| `execle`, `execlp`, `wait`, `signal`, `_beginthread` | `waitpid`, `wait4`, `kill`, `posix_spawn`, `popen`, `pclose`, `sigaction`, `sigprocmask`, `_beginthreadex`, all of pthread, `poll`, `select` |

Three of those absences are design decisions rather than inconveniences. No
`waitpid`, `kill` or `posix_spawn`, so a child process is `DosExecPgm` plus
`DosWaitChild` and a deadline cannot be "kill the process group". No `poll` and
no `gettimeofday`, so the socket loop waits with `select()` -- which lives in
`tcpip32.lib`, not in the C library, hence its appearance above -- and takes its
clock from elsewhere. And no `sigaction`/`sigprocmask`, which means the child
signal mask written for POSIX hosts is code the OS/2 build must not compile
rather than code to port.

**The kernel API is there and it works.** `probe_api` takes the addresses of
`DosCreateThread`, `DosWaitThread`, `DosSleep`, `DosExecPgm`, `DosWaitChild`,
`DosFindFirst`, `DosFindNext` and `DosQueryPathInfo`; all resolve against
`os2386.lib`, which Watcom does not link by default -- which is also why
`probe_sym` reported the Dos* names as undefined, a finding about the link line
rather than about the platform. Then it calls the synchronisation primitives,
because a link test proves that an entry point exists and nothing more: mutex
create, acquire and release all return 0; an event semaphore returns 640
(`ERROR_TIMEOUT`) when nothing has been posted and 0 after `DosPostEventSem`.
Private, unnamed semaphores, which is all an in-process mutex needs. So
`std::mutex` and `std::condition_variable` written over `DosCreateMutexSem` and
`DosCreateEventSem` are bookkeeping -- the answer the threading design needed.
Actually starting a thread is a different experiment and has not been done.
`select()` on an unconnected socket with a one second timeout returns 0 with
errno 0, so a read loop with a deadline is possible, which is the other half of
why a thread might not be needed at all.

Two names in `os2.h` were unreachable with the include guards in use --
`DosQuerySysInfo` with `QSV_MAX_PATH_LENGTH`, and the exit-thread entry point
under either spelling -- and neither is needed, recorded so that nobody spends
four round trips on them over a telnet link.

**Renaming does not replace.** `rename()` onto an existing file fails with
`errno` 6; `remove()` followed by `rename()` works. `probe_os` measures this
because the undo journal and the log rotation both depend on the ordering, and
both already do it in that order -- which is the reassuring kind of result from a
probe.

**The FTP account is jailed to `d:\atui`** (550 on any other directory) while
telnet is not, so reading one of Watcom's headers from the host means copying it
into the work directory first. Concatenating the headers into one text file and
fetching that once is how the table above was derived: there is no tar on the
target, and one file is one round trip.

**What this target's command processor will and will not do.** Every one of these
was found by a build script failing quietly rather than by reading a manual,
because there is no manual installed:

* An interactive command line longer than about **315 characters is silently
  discarded** -- 310 runs, 320 does not, and nothing is printed either way. A
  compile command with these switches is longer than that, so the build lives in
  a batch file and is started with a short command.
* **`set X=value` refuses a value containing `=`**: no error, the variable is
  simply not stored, and every later `%X%` expands to nothing. This presented as
  `SYS1041: The name -fo is not recognized`, because the compile line lost its
  command word. The fix is a response file (`wpp386 @defs.rsp`), which works and
  also keeps quoting out of cmd.exe entirely -- but note that a response file is
  bare options with **no comment syntax of any kind**: a line starting `#` is taken
  for a file name and the compile dies with `E059: unable to open '#'` (measured),
  while `//` would be parsed as a switch. So the notes about what each switch is
  for live in the batch file's `rem` block, not in `defs.rsp`.
* No `%%~nf` modifier (no way to strip an extension off a `for` variable: `%%~nf`
  survives as the literal text `%~nf`), no `if /I` (`SYS1079: not was unexpected at
  this time`, so exclusions compare whole paths case-sensitively), no
  `call :label`, and `wlib` takes no wildcards. `start /bg` does return
  immediately, and `for %%f in (path\*.cpp)` keeps the path in the variable, so
  `-fo=obj\` plus a directory wildcard is the workable shape.
* `if errorlevel 1 (echo a>>log) else (echo b>>log)` works **inside a batch file**
  but is rejected (`SYS1003`) on an interactive command line -- which is why the
  batch writes its own `ATUI-BUILD-RC=` verdict and the tool reads that instead
  of wrapping the call.
* Related, and a bug that produced a confident wrong answer: `errorlevel` belongs
  to the command that ran **last**, so anything between the command of interest
  and the test is read instead. A probe driver that did `wlink ... `, then
  `if errorlevel 1 type link.log`, then `if errorlevel 1 goto skip` fell through
  both tests happily and printed `SYMBOLS-ALL-RESOLVED` for a link that had just
  failed with 43 undefined references. The shape that cannot go wrong is
  `if not errorlevel 1 goto ok` immediately after the command, with the reporting
  on the other side of the label.
* Which brings us to: **no step may have a silent failure path.** A batch that
  `goto`s past a compile error without printing anything is indistinguishable
  from a program that printed nothing because it had nothing to say, and one
  evening was spent on that difference.
* **A batch file cannot be named after an internal command.** `verify.cmd` was
  parsed as the internal `VERIFY` with an argument of `.cmd` and answered
  `SYS1001: An incorrect parameter was entered for the command`, with no hint
  that a file of that name was sitting in the current directory. `copy`, `dir`,
  `path`, `prompt`, `verify` and their fellows win over files, so the driver is
  `allprobes.cmd`.
* Redirection works inside a `for` body, so each file's compiler output can go to
  the log while one line per file goes to the screen. That split matters: the
  tool decides a build is over by watching for output, and a build with every
  byte redirected is indistinguishable from a hung one.
* **LF-only sources compile cleanly**, so no translation is needed on the way
  over; batch files do need CRLF, which `sync` applies to `.cmd`/`.bat` only.
* `INCLUDE` in the login environment also names the IBM toolkit, which has its
  own `sys\socket.h`. Build scripts therefore *set* INCLUDE to Watcom's two
  directories rather than extending it; mixing the two sets of declarations is
  silent, and fatal in the interesting direction.

**tvision's classic layer builds (measured 2026-10-19, fork commit `687ee5c`).**
All **177** files of `tvision/source/tvision` compile with `wpp386` with **no
errors**; what is left is warnings in code that predates this compiler -- 104
x `W446` from `TSpan`'s conversion to its own class, and a handful of
`W666`/`W687`/`W887`/`W728`. The command is `tools/atui-remote build --batch-args
tvision`. It took the library error count from 3967 to nil, and it is worth being
exact about *how*, because the first attempt at it was the wrong shape:

* **The fork already had a build for old compilers, and that is the one to join.**
  `tvision/project/makefile` is a Borland build; it compiles `source/tvision` and
  not `source/platform`, because `source/platform` -- the display buffers, the
  event waiter, the ANSI writer, the UTF-8 text engine -- is the C++14 terminal
  layer. An old compiler does not build it and does not need it: the headers carry
  a second, complete implementation of everything the classic classes require
  (`ttext.h` inlines the single-byte text engine, `colors.h` substitutes a BIOS
  attribute byte for `TColorAttr`, `scrncell.h` a two-byte DOS cell, `config.h`
  sets `maxCharSize` to 1). `__FLAT__`-shaped Watcom joining that path is the
  whole port of the library; bending `source/platform` to C++98 instead -- which
  is what the first attempt did, 2500 lines of it, rewriting constructs by hand --
  means maintaining a third version of all of it.
* **Conditions widen two ways, and which one is right depends on what the branch
  is for.** Where the modern branch needs C++11 (the colour model, `TSpan`'s
  nullptr and array constructors, `TText`'s callback family), the test is the one
  `ttypes.h` already uses for the C++11 keywords: `defined( __BORLANDC__ ) ||
  __cplusplus < 201103L` -- Borland satisfies it as it always did, so nothing
  changes for Borland, and any other pre-C++11 compiler joins for free. Where a
  branch is about a Borland-shaped *library* rather than the language -- the
  pre-standard `streambuf` with public `seekoff`/`do_sputn`, `ios::open_mode`, the
  DOS RTL's `stricmp` -- the test names the compiler: `defined( __BORLANDC__ ) ||
  defined( __WATCOMC__ )`. A dialect test would be wrong there, because GCC with
  `-std=c++98` has `xsputn` and `pubseekoff` and Watcom, at any dialect, does not.
* **Three things turned out to be Borland-not-Watcom**, and each was only visible
  by compiling: `ios::hardfail` (Watcom's `ios` has no such enumerand, so its
  `fail()` is complete without it); the DOS helpers in `compat/borland/util.h`,
  which Watcom's RTL provides already; and `__BORLANDC__` as a proxy for "not
  Unix" in `tapplica.cpp`, where raising `SIGTSTP` is Unix behaviour and OS/2 wants
  the `$COMSPEC` branch.
* **Two Watcom headers make tvision's emulations of them unreachable**, because a
  compiler's own header cannot be shadowed: `dos.h` (which is where `FA_DIREC`
  lives) and `io.h` (which is where `struct ftime` lives). Both moved to
  `compat/borland/dir.h`, the header Watcom does not have, since both describe
  what a directory entry stores; `struct ftime` is guarded so either header may
  define it. `dir.h` also gained `<direct.h>` for Watcom, whose `unistd.h` does not
  declare `chdir`.
* **One switch borrowed from the Borland build, and one that turned out not to
  exist.** `-xr`, because the one `dynamic_cast` in the library is the
  streamable-object registry. `-DNO_STREAMABLE`, which `project/makefile` offers,
  was tried first and is gone: it hides each class's `name`/`read`/`write` while
  the class's vtable goes on referring to all three, so what it produces is 53
  undefined symbols rather than a smaller library. Dropping it cost nothing -- the
  streaming code compiled with no errors at all -- so it is not in `defs.rsp`, and
  the size saving has to come from somewhere that is actually dead.

* **`geninc.cpp` is left out of the loop** (it generates DOS driver tables at build
  time; CMake excludes it too), and excluding it has to compare whole paths, since
  this command processor has neither `%%~n` modifiers nor `if /I`.

What this does *not* prove: nothing has been linked yet, so there is no evidence
about size or about missing symbols -- in particular `findfirst`/`fnmerge`/`fnsplit`
are declared by `compat/borland/dir.h` and *implemented* in
`source/platform/dir.cpp`, which the classic file set does not compile, so the link
line will have to decide that. And there is no OS/2 platform layer: the seam is
`THardwareInfo`, 64 statics, implemented for DOS by `source/tvision/hardwrvr.cpp`
and for modern systems by `source/platform/hardware.cpp`; the OS/2 one is what the
VIO and stream measurements are for.

**One consequence to decide before the UI work.** The legacy model is 16 attribute
colours and single-byte characters -- no `TColor`, no `TColorRGB`, `maxCharSize` 1.
atui's theme is written against the modern one: 60 references to `TColor`/RGB
hexes across `src/tui/theme.cpp` and `src/tui/app.cpp`. So the OS/2 build needs the
palette expressed as BIOS attributes (the same thing a DOS build needs), while the
desktop build keeps the RGB theme. The single-byte half is free: the transcript is
ASCII by design and box drawing is CP437.

**Where atui's own sources stand** (measured 2026-10-18, `-od -w3 -xs -5`): atui's
own 23 translation units produce 210 errors in 18 files, and not one of them is about
include paths -- the headers atui asks for either resolve or are in the absent
column above. The work, in rough order of size: replace what uses
`std::function` and `<sstream>`, neither of which exists here at all; supply the
OS-shaped headers (`mutex`, `thread`, `atomic`, `chrono`, `condition_variable`,
`sys/wait.h`, `dirent.h`); C++11 syntax the 1998 grammar rejects (`nullptr`,
`override`, in-class initialisers, `>>` in nested templates); `std::string`
without `front`/`back`/the three-argument `compare`, and no `std::to_string`;
`find()` through a `const std::map &`; the C names Watcom keeps in `std::`
alone, since a `<cxxx>` header is only obliged to declare them there -- a bare
`getenv` with `<cstdlib>` included is E029, which is how the first atui file to
compile on Watcom found out. `probe_stdhdrs.cpp` asks for every one atui uses and
gets them: `std::size_t` through `std::strftime`, `std::FILE`, `std::snprintf`,
`std::isspace`, all present, no errors. `va_start`, `va_arg` and `va_end` are
macros, so they cannot be qualified at all (E777), while `std::va_list` can.
Call sites written bare -- `getenv`, `memcpy`, `mkdir`, `getcwd` -- therefore have
to be spelled `std::` or include the C header; which of the two for the last two
is still to be measured. The
tvision header problems this list used to carry -- `tspan.h`'s `nullptr`,
`compat/borland/iosfwd.h` expecting `std::streampos`, `util.h` declaring `stricmp`
into a `watcall` clash, and `tv.h` deciding that anything neither Borland nor Win32
is Unix -- are fixed in the fork.

## The toolchain links, and a program runs (measured 2026-10-19)

Nothing had ever been linked on the box: every build stopped at an object file.
`build.cmd link hello.cpp hello.exe` — `lib` and `link` are new modes, and
`tools/os2/hello.cpp` is the question — gets

    creating an OS/2 32-bit executable

and running it from the telnet session prints

    hello os/2: argv[0] is 17 bytes, static ctor saw 42

so startup passes `argv`, static objects get their constructors before `main`,
and the libraries `wlink` chooses for `system os2v2` by itself satisfy a C++
program that uses `std::string`. The result is **23,022 bytes** for that hello
world, which is the number to compare against the 1.5 MB that was too big.

Toolchain facts, each from the tool's own output:

* `wlink` takes `@directive_file`, and a `#` starts a comment inside it — the
  opposite of a `wpp386` response file, where `#` is taken for a file name.
* `wlib` has no response file, so `obj\tvision.lib` is grown one
  `wlib lib +object` per object. 177 invocations, and adequate.
* `wlib` with no arguments does not print usage, it traps: SYS1811. `wlink -?`
  does print usage but pages with "press any key", which the relay cannot answer
  — pipe a file into the bridge if the second page is ever needed.
* `wlib -l=list.txt` names *symbols with their source modules*, not file names,
  so counting `.obj` in that listing finds nothing and the honest report of what
  went in is `dir obj\tv\*.obj | find "file(s)"`.
* Objects are kept in three directories — `obj\tv` for the library, `obj\at` for
  atui, `obj\one` for a program being linked — because tvision's
  `source/tvision/app.cpp` and atui's `src/tui/app.cpp` both want to be
  `app.obj`, and while nothing linked that was harmless.

## What the first tvision link says the port still needs (measured 2026-10-19)

`tools/os2/tvhello.cpp` constructs a `TApplication`, inserts and draws a
`TDialog`, then waits for one event: the display path and the input path, with
nothing invented for the test. It compiles, and the link reports **106 undefined
symbols in three groups**, which is the port's work list in the linker's words:

1. **24 `THardwareInfo` members** — the console driver. `hardwrvr.cpp` guards the
   bodies with `#ifdef __BORLANDC__`, so Watcom is handed the class and not the
   implementation. What this program referenced is enough to see the shape:
   `setUpConsole`, `restoreConsole`, `getScreenRows`/`Cols`/`Mode`,
   `setScreenMode`, `clearScreen`, `flushScreen`, `allocateScreenBuffer`,
   `freeScreenBuffer`, caret get/set/position, `cursorOn`/`Off`,
   `getButtonCount`, `getKeyEvent`, `getMouseEvent`, `waitForEvents`,
   `interruptEventWait`, `getTickCountMs`, `setClipboardText`,
   `requestClipboardText` — and whatever the drawing path asks for once these are
   satisfied, `screenWrite` among them: the list is what this program reached,
   not the whole class. This is the file the port has to write, and the
   measured facts it has to satisfy are the two sections above: poll with
   `kbhit()` and never hand fd 0 to `select()`, decode DOS extended key codes
   with a pending-prefix reader because the two halves arrive up to 390 ms
   apart, and drive the screen with VT escapes, since VIO belongs to a session
   the telnet server cannot create.
2. **53 streamable symbols** — `Tx::name`, `Tx::read`, `Tx::write` for 21
   classes. These were the consequence of `-DNO_STREAMABLE`, which the fork's
   Borland build offers: it drops the `TStreamableClass` registrations, but each
   class's vtable still refers to its own `name`/`read`/`write`, so hiding them
   cannot produce a linkable library. *Measured, and the flag is gone*: with
   `-DNO_STREAMABLE` dropped from `tools/os2/defs.rsp` the streaming code compiled
   with **no errors** and the 53 symbols went with it. Nothing had to be written
   for them, which is the question this item was asking.
3. **`TView::writeBuf` and `TView::writeLine` taking `const TScreenCell *`** —
   declared for the legacy colour model in `views.h`, but in `tvwrite.cpp` the
   first sits inside a `#if defined( __BORLANDC__ )` block and the second under
   `#if !defined( __BORLANDC__ ) && __cplusplus >= 201103L`. So a compiler that
   takes the legacy model *without* C++11 — which is exactly Watcom — has the
   declarations and neither definition. Fixed in the fork at `5c8d638`, which puts
   the declarations under the test the definitions use. A header that promises an
   overload nothing defines is a link error, and the compile that passed is why it
   stayed hidden.

## The classic library links, and a tvision program draws (measured 2026-10-19)

That work list is closed: **106 undefined symbols to none**, and the program that
asked for them runs. `tools/os2/tvrun.cpp` is now the reference program -- an
application, a dialog with a label, an input line and two buttons, its own event
loop so the screen can be looked at:

    ok main
    ok application
    ok dialog inserted
      after insert: focus=000f12b0 size=(32,1) origin=(9,5)
      key 1c0d text ' ' len 0            <- Enter: the default button answers
      broadcast 000e                       (cmDefault), and cmOK follows it
      key 2368 text 'h' len 1            <- typed, and 'h' appears in the field
      key 0f09                           <- Tab: focus 32x1 -> 12x2, the OK button
      key 011b ends the loop             <- Esc
    ok leaving                           exit status 0, screen restored

The screen, read back through `tui-test cells`: a stippled desktop, a framed dialog
titled `atui on OS/2`, the label in black on the dialog's grey, the input line white
on blue, the focused button on cyan with its 3-D shadow, and `Alt-X Exit` in the
status line. Every one of those is a BIOS attribute byte from tvision's own palette
carried through the driver as SGR -- the 16-colour theme work needs no change to
look right here, which was the point of it.

The driver is `tvision/source/tvision/hardwvos2.cpp` (fork `76c15cb`), and its own
header comment carries the design and the limits: escapes out of stdout, keys in
through `kbhit`/`getch`, no VIO (measured above), no shift state for ordinary keys
because a byte stream does not carry it, Home and End left as the two characters
this session delivers, no clipboard because the Presentation Manager clipboard
belongs to a session this process does not have.

**What stopped the first program was not the driver, and its symptom lied.** The
target printed `Stack Overflow!` from inside `new TApplication`. A 256 KB stack
(`option stack=` in the link directives, kept -- it is worth having regardless)
changed nothing, which is how recursion was separated from a stack too small. Then
in stages: the five objects `TAppInit` builds, then `TProgram`'s constructor body,
then the four calls inside `TGroup::insert`, then the three statements of
`TBackground::draw`, each stage a program that writes a line before it acts. That
landed on a single `TDrawBuffer::moveChar` writing *one* cell into a valid buffer.
The cause was two lines in the fork: the legacy `TScreenCell`'s operators reach
their bytes by casting `*this` to a `ushort` reference, and for a cast to a
reference type a class conversion function is tried first -- so `operator ushort()`
calls `operator ushort()`, and the copy assignment gets there through its
right-hand operand. Every cell copy is infinite recursion on a compiler that
follows that rule; fixed member by member in fork `ab73350`. Worth remembering that
this code has been in the tree through every Linux and DOS build, because none of
them compiles that branch.

**How that last step was actually done**, since it is the reusable part: reading the
library was not going to find a cycle, so the library was instrumented. `TVTRACE`
calls appending to `d:\atui\tvtrace.log` were added to the draw path
(`tview.cpp`, `tgroup.cpp`, `tvwrite.cpp`, `tvexposd.cpp`, `tbkgrnd.cpp`) behind
`#ifdef TV_TRACE`, `-DTV_TRACE` was added to `defs.rsp`, and the library rebuilt.
The trace said in eleven lines what had taken four probe programs to narrow to a
function, and it was reverted afterwards (`git checkout` on those five files) --
instrumentation that ships is instrumentation that rots. Two cautions from doing
it: scripted edits of tvision sources must preserve CRLF or the whole file shows as
rewritten (`git ls-files --eol` says what is stored), and a *one-file* instrumented
copy can be compiled into `obj\one` and linked ahead of `tvision.lib` instead of
rebuilding the library at all, which is minutes rather than minutes-and-a-half.

**Compiling is not linking, and linking is not archiving.** `tvision` mode used to
stop after compiling, and the next `link` then reported the *previous* build's
undefined symbols out of a `obj\tvision.lib` that had not been rewritten -- 106
identical lines, which looked like a fix that had not taken. Mode `tvision` now
falls through to `lib`. The general form: a build's real output is its artifact, so
confirm the artifact (`get tvrun.exe` and check the size, or `del` it first and see
it come back) before believing any log or exit line.

**Sizes so far**, all unstripped with a map file, so each has slack in it: the plain
C++ hello world 23,022 bytes; `tvhello` 254,697; `tvrun` (dialog, buttons, input
line, event loop) **259,929**; the driver-only probe 40 KB. So the classic layer
costs roughly 235 KB over a hello world, before `wstrip`. Against the 1.5 MB that
was too big, that leaves room for atui itself, which is the number still to be
measured.

### Building and running it today

    # from the workstation, everything through the bridge
    tools/atui-remote sync                                  # mirror the tree
    tui-test submit --session os2tv 'd:\atui\build.cmd tvision'    # the library, ~4 min
    tui-test submit --session os2tv 'd:\atui\build.cmd link tvrun.cpp tvrun.exe'
    tui-test submit --session os2tv 'd:\atui\tvrun.exe'
    tui-test text  --session os2tv                # what the driver drew
    tui-test cells --session os2tv 18 6 44 17     # and its attribute bytes
    tui-test key press --session os2tv tab        # keys, by name
    # program logs come back over FTP, which does not disturb the console:
    tools/atui-remote get tvrun.log /tmp/tvrun.log

Three traps, each of which produced a wrong conclusion before it was seen:

* **A source file uploaded seconds ago can be compiled stale.** A `sync` followed
  immediately by a build sometimes compiles the previous contents, and the compile
  error names a line that no longer exists. Wait, or rebuild with `--no-sync`.
* **An unrefreshed `build.log` means the batch never ran**, and `build` used to
  report whatever log came back -- so a stale one read as success. Measured four
  times, each with a confident `rc=0`: once with 19 lines, twice with the 172 lines
  of a build from ten minutes earlier, once for an `exe` link that had not started.
  Fixed on both sides: `build.cmd` deletes its log as its first act, and
  `tools/atui-remote build` deletes it over FTP *before* sending the command and
  then waits for the file to come back carrying `ATUI-BUILD-RC`. Waiting on the
  file rather than on the console is also what a link needs, because `wlink` is
  silent for a dozen seconds and the console says nothing in them.
* **Nothing may be submitted to the session while a program holds the console.**
  A running tvrun reads the submitted command line as keystrokes: the build command
  never ran, and the trace filled with `d`, `:`, `\`, `a`, `t`, `u`, `i`. Keys
  only, or end the program first. (`tui-test` sessions also survive a program that
  quits on Esc, which makes the whole loop above possible.)

## atui itself compiles, links and runs on OS/2 (measured 2026-10-20)

`build.cmd atui` compiles every translation unit of the program -- 26 of them, the
configuration CMake calls `ATUI_HAVE_NETWORK=OFF` -- and `build.cmd exe` links them
into `atui.exe`. `ATUI-BUILD-RC=0`, and atui's own sources add no warnings: the
three that remain are `tspan.h(84)` W446 and `textview.h(38)` W728, both inside the
fork's headers, reached from settings.cpp, theme.cpp and app.cpp.

    tools/atui-remote sync
    tools/atui-remote build --batch-args atui          # the program
    tools/atui-remote build --batch-args exe           # link it, and dir atui.exe
    tools/atui-remote --exec "d:\atui\atui.exe --version"

**It runs.** `--version` prints `atui 0.0.0-os2`, through Watcom's C++ I/O. The TUI
draws on the streamed path. `--help` is not a top-level flag -- it belongs to
`--judge-check` -- so `atui.exe --help` starts the interface, which is what the same
command line does on every other platform.

**Size.** `-od`, the default here, links 1,079,405 bytes with a map (the map is
253,481). `wstrip` takes exactly nothing off it, which is not surprising: nothing was
compiled with `-g`, so there is no symbolic information in the image to remove.  The
map's symbol table says where the 904 KB of text is:

    obj\at\app.obj                236,800      atui's own objects      649,957   71.9%
    obj\tvision.lib               185,083      tvision (the fork)      185,083   20.5%
    obj\at\main.obj               110,981      clib3r + plbx3r (C/RTL)  64,020    7.1%
    obj\at\ini.obj                 52,584
    obj\at\journal.obj             38,566

Two things follow. The library is not the problem: the classic layer costs 185 KB,
which agrees with the 235 KB `tvrun` measured over a hello world. And `main.obj` is
111 KB for a 300-line file -- that is std::string, std::vector and std::map code
re-emitted into every translation unit that asks for it, which is what a pre-template
repository library does and what `-os` partly tidies up.

**`-os` links 666,753 bytes: 38% smaller**, and that image prints its version, draws
the same screen and takes text at the prompt like the `-od` one.  `build.cmd size`
then `build.cmd exe` asks for it; obj\at holds whatever was compiled last, so the
comparison is `copy atui.exe atui_od.exe`, build again, `dir atui*.exe`.  That pair
is the configuration to ship and the number to quote -- 666,753 -- while `-od`, the
default, is the one to port against, because an optimiser is not the thing to be
arguing with while a source file still does not compile.

### What the screen looks like, and where it differs (streamed path)

Reference: `build-off/atui`, the same configuration, in `tui-test` at 80x25, compared
row by row with `atui.exe` in the same tool at the same size, both with the same text
typed at the prompt.  The diff of the two 25-row screens is three lines: the two
scrollbar arrows and the provider's name in the status line, which is my atui.ini
against the box's absence of one.  Everything else -- menu bar, transcript, the
scrollbar's 19 rows of `▓` in the last column, the separator, the prompt showing what
was typed, the status line's layout -- is the same on both.

* The provider's name differs for a reason worth keeping: `default | llama  perm:
  in-project ok, asks about commands` on the box, against `prism | Bonsai 27b  perm:
  in-project ok, a model checks the rest` here, because the box has no atui.ini and
  the no-network build does not offer the agent's judgement.  The second half of that
  sentence is the requirement about a harness build never advertising agent mode,
  holding on the target.
* **The scrollbar's arrows arrive as spaces.** The stream sends `[0;30;42m ` where
  Linux draws `▲` and `▼`: the classic layer asks for CP437 `0x1E`/`0x1F`, which are
  control codes to a VT terminal, and the driver substitutes a space for what it
  cannot express. The shade characters (`0xB0`, `0xDB`) pass through untouched, so
  it is two code points in a translation table rather than the drawing. Awaiting a
  fork change, if the arrows are worth the round trip; on the box's own screen the
  VIO path writes CP437 to video memory and is not affected.
* **Startup draws twice**, and a capture taken inside the first frame shows the menu
  bar underneath the desktop shade (`File  S░░░...`) and the separator 65 columns
  wide. Any event repairs both, and the steady state is right: typing 90 characters
  wraps at column 80 and the separator is 80 columns. This is the double flush
  already noted below for the dark theme, seen from the other side -- here it was
  mistaken for two layout bugs before anything was typed.

### What the compiler said, and what atui does about it

Each line was a compile or link error on the target, not a prediction. The fixes are
shared helpers in `src/core/` rather than `std` shims, so that the rest of atui reads
the same on every platform.

* `std::string` has no `compare`, no `front`/`back`, no `pop_back`, no `to_string`;
  `insert(pos, n, char)` is ambiguous. → `core::startsWith`, `core::endsWith`,
  `core::toString`, and index/erase where the code looked at the ends of a string.
* No free `std::getline`, no `operator<<(ostream &, const std::string &)`, and
  `<sstream>` is an empty stub, so there is no `std::ostringstream`. →
  `core::readLine` for files and for the SSE loop, `.c_str()` at the `<<`, and
  `core::Fmt` for building a formatted string.
* `<cstdio>` and `<cstring>` declare into `std` and make no global promise, so
  `snprintf`, `FILE`, `rename`, `memcmp` are undeclared as written. → `std::` on
  each. `va_*` is the exception and must not be qualified.
* `std::streamsize` is not a member of `std`. → `long`, and passing the chunk size to
  `read()` uncast, which is what both libraries accept.
* printf has no `%zu` (`%lld` works). → `core::toString( (unsigned long) n )`. A
  `%zu` on Watcom prints a plausible wrong number rather than complaining, which is
  the worse failure.
* No `gmtime_r`, no `localtime_r`. → `core::utcBreakdown`/`core::localBreakdown` in
  `src/core/clock.{h,cpp}`, which says once what the non-reentrant form costs.
* `std::map` has no `count()` at all and rejects `find()` through a const reference
  (`tools/os2/probe_constmap.cpp`, control-checked). → `core::findEntry`/`core::hasEntry`.
* A `using`-declaration of an external function inside an anonymous namespace becomes
  an internal-linkage function that is never defined: "static function 'startsWith'
  has not been defined", blamed on `D:\WATCOM\H\vector(453)`. → qualify the call sites.
* `<queue>` is a stub. → `TokenQueue` is a `std::vector` with a read index, emptied
  when the index reaches the end.
* The C library's environment block is `environ`, not `_environ`; the link said
  `__environ is an undefined reference`. It is used through the declaration in
  `<stdlib.h>` and never redeclared, because a bare `extern char **_environ;` in a
  C++ translation unit asks for a C++ object of that name.
* **`noexcept` in atui's TUI code needs no change**, and this is the fork's own
  mechanism rather than a new one: `tvision/include/tvision/ttypes.h` reserves
  `constexpr`, `noexcept` and `thread_local` away when `__cplusplus < 201103L`, and
  Watcom reports `__cplusplus == 1`. It works only in a file that includes a tvision
  header first, which `src/tui/app.cpp` does; a `noexcept` in `src/core/` would not
  compile.

Still open on this target: the VIO path on the box's own screen (needs a person at
it), the size after `wstrip` and `-os`, the socket transport that replaces libcurl,
and a deadline for child commands, which `_popen` does not offer.

## Open question (minor, does not affect final rendering)

With `ATUI_THEME=dark`, startup produces two full-screen flushes: the first
with classic BIOS attrs before any `getPalette()` call, the second (post
resize/redraw) with dark RGB attrs. The final screen is correct. Cause not
fully traced; tui-test cell assertions pin the final state either way.

## tvision is our fork

`tvision` is a fork of [magiblot/tvision](https://github.com/magiblot/tvision)
under `stash763/tvision`, because atui needs changes inside it -- platform
backends for OS/2 and DOS, and era-compiler support upstream has no reason to
carry. The gitlink in atui still pins an exact commit, so builds stay
reproducible; the fork decides only where that commit is fetched from.

    git -C tvision remote -v         # origin = our fork, upstream = magiblot
    git -C tvision fetch upstream    # then merge/rebase their fixes as needed

Changing tvision is always **two commits, in this order**: commit and push
inside `tvision` (to the fork), then commit the new gitlink in atui. An atui
commit that points at a submodule commit nobody has pushed makes the repository
unclonable, so push first, and `git submodule status` should then show no `+`.

The `upstream` remote lives in `.git/modules/tvision/config`, so unlike
`.gitmodules` it is per-clone and has to be added once after cloning:

    git -C tvision remote add upstream https://github.com/magiblot/tvision
    git -C tvision remote set-url --push upstream DISABLED://upstream-is-read-only

The second line is not tidiness: it is what stops a mistargeted push from
trying to write to magiblot's repository.

## Layout reference

- `src/tui/app.cpp` — TApp (menu, status line, desktop, chat widgets)
- `src/tui/theme.cpp/.h` — theme selection + classic/dark app palettes
- `tvision/` — TVision submodule; app palette in
  `tvision/include/tvision/app.h` (`cpAppColor`, entries 1-135)
- `tvision/examples/tvdemo/` — reference patterns for palette handling

### Compiling the whole network layer under Watcom (`netall`)

    tools/atui-remote build --batch-args "netall - -"   # the two dummies put the
    # nonce in %4, which is what :summary echoes; a log without it is somebody
    # else's build however plausible its verdict looks

`build.cmd netall` compiles every `src/net`, `src/core` and `src/tools` source with
`-DATUI_HAVE_NETWORK` and links nothing — the cheap question ("does this survive
wpp386, and with what warnings") asked before the TUI is rewired to use the code. The
three sources that cannot be built here are left out of the list in `netall.rsp`:
`oai_client.cpp` and `oai_chat_model.cpp` (libcurl, which this platform does not have)
and `token_queue.cpp` (the worker-thread handoff the state machines replace).

Measured 2026-10-20, on the P4 box: **31 files, 1,289,025 bytes of objects, `no
warnings, no errors` for every one of them** — including the new `sse.cpp`,
`url.cpp`, `oai_body.cpp`, `chat_request.cpp`, `chat_turn.cpp`, `http_simple.cpp`,
`models.cpp` and `permission_judge.cpp`. The three `sock_*.cpp` files are all in the
list on purpose: each is empty unless its own platform macro is set, so the mode checks
the guards too. `dbg.cpp` compiling at all is a result — it included `<mutex>`
unconditionally until that moved inside `ATUI_DEBUG_KEYS`, and Open Watcom does not ship
one, so this mode is what would have caught it at a distance of a week.

Two facts about this box's command processor came out of writing the mode, and both are
in `tools/os2/probe_for.cmd`:

*   `for %%f in (src\net\*.cpp)` matches files fine — eleven of them listed.
*   **`call :label` does not run the subroutine.** The body never executed, and
    `set RC=7` inside it never happened, so the first version of `netall` — a wildcard
    loop calling a subroutine to skip the exceptions — compiled **zero** files and
    printed `[netall] OK`. That is the failure mode worth writing down: a build driver
    that reports success for work that never happened. The mode is now one `wpp386`
    invocation over `netall.rsp` (a missing or bad name there is an error from the
    compiler, not a silent skip), and it echoes the object count from `dir obj\na`
    because that line is the evidence. `call :label` is used nowhere else in
    `build.cmd`, checked rather than hoped.

### The chat path end to end: `tools/tui_smoke.py`

Nothing else in the suite draws a screen, and the interactive path is the one place
where "the state machine steps correctly in a unit test" and "the user sees an answer"
are different claims.  So:

    ATUI_BASE_URL=http://host:port/v1 ATUI_MODEL=name python3 tools/tui_smoke.py

It starts atui on a pty at 80x25, types a message a character at a time, presses
Enter, and looks for the answer in the bytes the screen drew.  The question is
"What is 4021 plus 4021?" and the marker `8042`, deliberately: the message itself is
echoed to the transcript the moment it is sent, so a marker inside it ("reply with
exactly: PTY-OK") would be answered by its own echo and pass without a model.

Measured, first run after the chat path moved from the worker-thread queue onto
`ChatTurn` stepped from the timer: user line drawn, `[+] thinking (…)` block drawn,
answer containing 8042 drawn — exit 0 in about 13 seconds.  The three things the
script comments explain (a pty starts 0x0 wide; one-burst typing loses spaces and the
Enter; the marker must not be in the message) each looked like a bug in atui first.

The approval dialog is **not** covered here, because making it appear depends on the
model asking for a tool the policy declines to settle, and a smoke test that depends
on a model behaving a certain way is not a smoke test.  `tests/chat_turn_test.cpp`
covers that handshake at the state-machine level.

### Threads on the OS/2 target: `-bm`, and what a child thread may touch

    tools/atui-remote build --batch-args "thread probe_thread.cpp pthead.exe"
    # then: pthead.exe

Measured on the P4 box with Open Watcom 1.9, `wpp386 -bt=os2 -bm`:

| Question | Answer |
|---|---|
| Does the compiler have `-mt`? | **No** — E068 "invalid option", with N746 naming the switch. The switch is **`-bm`**. |
| Does `_beginthread` create threads? | Yes: `_beginthread -> 2 and 3`, both ran. |
| Is `DosCreateThread` usable instead? | Yes: `rc=0 tid=2`, child ran. Signature from the toolkit's `h/bsedos.h`: `typedef VOID APIENTRY FNTHREAD(ULONG); ... DosCreateThread(PTID, PFNTHREAD, ULONG param, ULONG flag, ULONG cbStack)` — the child takes a `ULONG` and returns `VOID`; the fourth argument is a flag, not a priority. |
| Does the C heap survive `malloc`/`free` in a child? | Yes with `-bm` (`child heap byte=97`), and yes **without** it -- see "Threads without `-bm`" below, which is the configuration atui actually ships. |
| Does `printf` work from a child? | Yes. |
| **Does TCP/IP work from a secondary thread?** | **Yes**: `sock_init=0`, `socket=4359` (a real descriptor), `connect=-10061` — refused, which is the stack answering. This is the one that decides whether an HTTP request can be pumped on a worker thread. |
| Is `__MT__` set by `-bm`? | **No.** It is not the macro to test for "can this build thread" — the W869 warning ("`_beginthread` requires build target to be multi-threaded") is what `-bm` silences, and `__MT__` stays undefined anyway. |

Two smaller things the probe ran into, both in the link or the header: `socket()` and
`connect()` are declared by `<sys/socket.h>` (repeating them is E617 "cannot overload
extern C functions"), and `connect()` wants a `struct sockaddr *`, not a `const void *`
(E473). `soclose` is declared by atui's own `sock_os2.cpp` and links from there, but
compiled `-bm` from the probe the reference came out `soclose_` and `tcpip32.lib` has
no such export — the probe leaves its descriptor open instead, which costs nothing in a
program that exits next.

So the plan in `PORTING.md` — run a turn on a thread where the platform has them — is
available on OS/2 too, and the thing to be careful about is not thread creation but
what the two threads touch at the same time (see "What a threaded host has to guard").
`-bm` looked like the build-configuration decision holding this back; it was not, and
the measurement that says so is below.

## The thread seam: three configurations, and breaking it to check the tests

`src/core/thread.h` is the seam between atui and a second stack: a `Task` with one
method, a `Thread` that runs it and joins it, and `threadsAvailable()` for the platforms
that have neither.  One interface, one file per platform, each empty on the others (the
`net/sock_*.cpp` arrangement):

| File | Used by | Notes |
|---|---|---|
| `thread_posix.cpp` | Linux, FreeBSD, macOS | `pthread_create`/`pthread_join` |
| `thread_os2.cpp` | OS/2 (Watcom) | `_beginthread` plus an event semaphore for the join, because `_beginthread` reports no handle to wait on. `ATUI_HAVE_OS2_THREADS` says the build chose it; `-bm` is **not** part of it |
| `thread_win.cpp` | Windows | `_beginthreadex`/`WaitForSingleObject`; **compiles, not yet run on a Windows machine** |
| `thread_none.cpp` | DOS, and `-DATUI_NO_THREADS=ON` | Refuses, with a reason. It exists so "no threads" is a working configuration rather than a link error |

Three build configurations, all tested on the host:

    cmake --build build                     # 164 passed   (threads on)
    cmake -B build-nothreads -DATUI_NO_THREADS=ON -DATUI_HAVE_NETWORK=ON
    cmake --build build-nothreads           # 164 passed   (threads off, same suite)
    (cd build-off && cmake --build .)       #  94 passed   (no network, threads off)

The second one is the reason `ATUI_NO_THREADS` exists: DOS is the platform where the
fallback is the normal path, and without a switch it would be the least-tested code in
the layer.  The thread tests assert the refusal (`start()` false, a reason, the task
untouched) instead of skipping, so the no-thread build still tests something.

Measured on the target, `build.cmd thread probe_thread.cpp pthead.exe`:

    probe_thread.cpp:     158 lines, no warnings, no errors
    src\core\thread.cpp:   92 lines, no warnings, no errors
    src\core\thread_os2.cpp: 107 lines, no warnings, no errors   (with -bm -DATUI_HAVE_OS2_THREADS)
    src\core\thread_none.cpp: 39 lines, no warnings, no errors

Compiled there, so the OS/2 implementation is Watcom's language and API.  It is now
linked and running in the app, without `-bm`; see "Threads without `-bm`" and "A whole
turn on a thread, in the app" below.

Two controls, because a thread test that cannot fail is worse than none:

*   the second-`start()` refusal in `Thread::start()` disabled →
    `thread: refuses a second start while running` fails with `rc=-3`;
*   `runFor()` made to skip the task → `thread: runs a task and join waits for it`
    fails with `rc=-3` and the second-start test with `rc=-2`.

Both restored, 164/164 again.

## The turn on a thread: what was measured, and what the tests caught

`src/tui/app.cpp` now starts the turn on a `core::Thread` where the platform has one and
steps it from the 50 ms timer where it does not.  The UI thread's only contact is
`net::TurnQueue`, which is why the approval answer goes back through the queue: calling
`ChatTurn::answerApproval()` from the dialog would be the UI reaching into an object a
worker is stepping, and the types make that awkward on purpose.

`tools/tui_liveness.py` is the new measurement.  It types a message, waits, and types a
second one *before the answer arrives*.  A live loop answers with `(busy, try again)` and
still delivers the first answer; a blocked one reads the keystroke after the fact and
sends it as a second message instead.  Measured against the live endpoint:

| build | message | poked | busy line | answer |
|---|---|---|---|---|
| threads (`build/`) | 2.0 s | 5.1 s | **5.2 s** | 6.1 s |
| no threads (`build-nothreads/`) | 2.0 s | 5.1 s | 5.6 s | 7.9 s |

Read the table honestly: both configurations pass, because streaming was already
non-blocking and a `step(0)` returns at once.  What this harness proves is the new
ownership rules hold under a real terminal (a turn in flight is refused, not interleaved;
the turn is not disturbed by the poke).  The two waits that only a thread fixes --
`gethostbyname()` before the first byte, and a tool call's child process -- are not
reachable from here: this endpoint is an IP literal, and a tool call needs the model to
ask for one and a person to approve it.  Those are measured on the OS/2 box, and the
script says so in its own docstring rather than letting the two green rows imply more
than they show.

`tools/tui_smoke.py` (`SMOKE OK: the answer reached the transcript`) is the end-to-end
check of the same path.

Three defects, all found by running rather than reading, and all mine from this change:

*   `TurnTask::run()` called the pump once instead of looping.  The threaded build worked
    only because the timer picked up the turn after the worker exited -- which meant the
    screen was doing the pumping the thread was supposed to take over.  The smoke test
    failed (`no 8042 on screen`) and the cause was two lines.
*   the shared pump body took `step(50)` unconditionally, so the *unthreaded* timer path
    blocked in `select` for up to 4x50 ms per 50 ms tick: a latency regression on the
    platforms with the least to spare.  The wait is now the caller's (50 on the worker, 0
    on the timer), which is the difference between a thread polling at full tilt and a UI
    holding a keystroke.
*   the destructor joined the worker unconditionally, so quitting during a turn waited
    for the model's answer before the process would close.  `TurnQueue::requestStop()` is
    the fix -- cooperative, checked between passes, and bounded by one step rather than by
    a model.  `ChatTurn::cancel()` could not be used for this: it mutates the machine that
    the worker is stepping.

**A separate finding, not from this work:** atui ignores `SIGTERM`.  Measured with a
minimal pty probe against an idle instance -- no turn in flight -- it survived the signal
for the full six seconds of the probe and needed `SIGKILL`.  Any harness that asks
politely hangs forever (two of them did before this was understood), and it is worth
fixing in the terminal layer: the durability work means there is state worth flushing on
the way out.
    *(Corrected later, and both halves of it: the signal was not being ignored, and the
    fix turned out not to belong in the terminal layer.  See "Stopping atui" below.)*

Gate state with this change: 167 passed (network, threads), 167 (network, `ATUI_NO_THREADS`),
94 (neither), `gate98.py` at its one known diagnostic, `watcom-gaps.py` unchanged at 28.

## atui on OS/2 with the network: built, linked, and talking to a model

`build.cmd atui` is now the network configuration: every source sees
`-DATUI_HAVE_NETWORK` (the transport, the TUI, the settings and the tools all read it,
because a build that cannot ask a model must not offer agent mode either), the transport
comes from `tools/os2/atui_net.rsp` (every `src\net\*.cpp` except the three that cannot
be built here), and `exe` links `tcpip32.lib`.  `build.cmd atunon` compiles the same
sources without the define -- the configuration that proves the agent-mode code stayed
inside its ifdef.

Measured on the target, 2026-10-21:

    build.cmd atui    45 objects, rc=0, no errors (tvision's own W446/W728 as before)
    build.cmd exe     atui.exe 1,389,065 bytes at -od
    atui.exe --judge-check "list the files in the project directory"
        mode: agent   agent: Ternary-Bonsai-2-27B-PQ2_0.gguf
        run  list the files in the project directory   rung 13
             Lists files in the project directory (2971ms)

So the permission agent, the deterministic policy and the hand-rolled HTTP transport work
on eComStation against a live llama.cpp endpoint. `phttp.exe` (`build.cmd netprobe
probe_http.cpp phttp.exe`) still reports GET 200, a streamed POST 200, 18 pieces, chunked
framing parsed.

**Threads are not on in this build yet.** `-bm` changes the C runtime every object links
against -- including tvision's 177 -- so it is a separate step; without it
`threadsAvailable()` is false and the turn is stepped from the timer, which is the
cooperative path and is correct, just not concurrent.

### Open defect: `--judge-check` dies on exit with exception 0005

Every `--judge-check` run on the target prints its answer correctly and then dies during
teardown:

    SYS1808: The process has stopped. The software diagnostic code (exception
    code) is 0005.

What is known, each part measured:

* it happens on the success path *and* the failure path, so it is not the error handling;
* the transport is not implicated: `tools/os2/probe_refuse.cpp` (built by `netprobe`, so
  the image is http.cpp + sock_os2.cpp + strutil.cpp and nothing else) handles the same
  refused connection -- `the server refused the connection` -- and exits normally;
* the same source, same code path, on the host under AddressSanitizer and UBSan with an
  empty `HOME` and a refused endpoint: no report, clean exit.
* `atui.exe --version` on the target prints and exits cleanly, so process teardown in
  general is sound: what crashes is teardown of the objects the `--judge-check` path
  creates (the provider store, the judge, the permission engine).  That also means the
  crash costs an exit status and nothing else -- the answer is printed before it -- which
  is why it is worth filing rather than chasing tonight.

That points above the transport and at process teardown -- the statics in the judge,
the provider store and the permission engine, and `setPermissionJudge()` holding a
pointer into another translation unit's function-local static, which is a destruction
order the linker decides rather than the code.  It is not data loss (the answer is
printed before it) but it is a crash on the most ordinary path there is, so it is next.

### Two things the box teaches again

* `set X=value & next` on this command processor **keeps the space** before the `&`.
  Setting `ATUI_BASE_URL` that way gave a base URL ending in a space, and the request
  line went out as `POST /v1 /chat/completions HTTP/1.1` -- answered with a 400 and no
  body, which every layer above reported faithfully as "the server said 400".  Fixed by
  trimming environment values (`provider.cpp`, with a test: `provider: env values arrive
  trimmed`); the diagnosis needed `ATUI_HTTP_DEBUG=1`, which now dumps the outgoing
  request with the `Authorization` line redacted.  `ATUI_JUDGE_DEBUG=1` prints what the
  permission agent actually said.
* the ~315-character input-line limit is still there, and it truncates rather than
  refusing: a long `--exec` command was cut mid-argument and started the **TUI** in the
  middle of a script.  Short commands, one thing each.

### The build driver must not be able to say OK about a file that did not compile

A build whose compile printed `src\net\http.cpp: 666 lines, included 8935, no warnings,
1 error` still reported `ATUI-BUILD-RC=0`: the error level after compiling a response
file belongs to whoever touched it last.  So `:summary` now asks the log itself --
`find "Error!" %LOG% >nul && set RC=1` -- because `Error!` is what both wpp386 and wlink
write on every error line.  This is the second time this class of failure showed up in
this project (the first was a `call :label` subroutine that never ran and reported OK
after compiling nothing), and both were found by accident rather than by the driver.

Watcom's `<string>` also has no `compare( pos, len, literal )` overload -- E715 -- which
is how the request-dump code was first written.  `strncmp` it is.

## Threads without `-bm` (measured 2026-10-21)

The belief up to today was that OS/2 threading needs `-bm`, and that the whole program —
tvision's 177 objects included — has to be rebuilt with it before a worker thread is
safe.  That is what `thread_os2.cpp`'s own comment said.  It was wrong, and settling it
was two builds of one probe:

    build.cmd thrprobe probe_thread.cpp pthrA.exe      # plain runtime
    build.cmd thrmt   probe_thread.cpp pthrB.exe       # -bm -DATUI_HAVE_OS2_THREADS
    pthrA.exe 50000 hammer
    pthrB.exe 10000 hammer

| | plain runtime | `-bm` |
|---|---|---|
| compiles, links (`os2386.lib`) | yes | yes |
| `_beginthread` twice | `-> 2`, `-> 3` | same |
| 100,000 `new`/`delete` pairs across the two children | `counter=100000`, both finish | same at 20,000 |
| `__MT__` defined for the user's objects | **no** | **no** |
| `RESULT` | `threads work` | `threads work` |

The Open Watcom source says why the flag has nothing to do with it.  `heapacc.h` makes
the heap guards *function pointers* (`_AccessFHeap`, `_ReleaseNHeap`, and the file and
IOB ones beside them) under `__MT__`, and every OS/2 32-bit library configuration is
built `mthreaded=1`, so the pointers exist in the shipped `os2386.lib` with no-op
targets.  `__InitMultipleThread()` — `mthread.c`, the block that reads
`_AccessFHeap = &__AccessFHeap;` — swaps in the semaphore-backed versions, and
`__CBeginThread` (in `mthread/c/thredo32.c`, the file that is `_beginthread` for this
target) calls it on the way to creating the first thread.  The process therefore becomes
multithreaded when the first thread starts, not when it was linked, and `-bm` has
nothing left to decide.

Two things worth keeping from how the probe was wrong before it was right.  The first
version kept every chunk it allocated in a `std::vector`, so "10,000 chunks per thread"
was really a test of how much memory the box has: it died, the session's command
processor died with it, and the deaths were spread near-randomly over the two
configurations.  With a flat footprint — allocate, use, release — the same workload
passes every time.  A probe that turns into a memory test is worse than no probe,
because it produces a confident answer to a question nobody asked.  And the second:
`_beginthread` is declared in `<process.h>`, which the probe forgot, and the box's
`os2386.lib` is the authority on whether it exists — not this source tree, whose
`thredo32.c` carries a 2017 copyright against the box's 1.9 compiler.

So `tools/os2/defs.rsp` defines `ATUI_HAVE_OS2_THREADS` and the `atui` mode does not
pass `-bm`.  The one window the lazy upgrade does not cover is two threads calling
`_beginthread` simultaneously for the first time, and atui has no second caller:
`Thread::start()` is only ever reached from the UI thread.

## A whole turn on a thread, in the app (measured 2026-10-21)

What the earlier sections were building toward, seen on the box's screen:

    build.cmd atui - -
    build.cmd exe - -
    set ATUI_BASE_URL=http://10.196.88.170:10001/v1&
    set ATUI_MODEL=Ternary-Bonsai-2-27B-PQ2_0.gguf&
    set ATUI_TURN_DEBUG=1&
    atui.exe --ask "what time is it" 2>turn3.dbg

    > what time is it
    [+] thinking (73 chars)
    $ get_time
      2026-10-21 23:22:50 EDT
    [+] thinking (129 chars)
    It's October 21, 2026, 11:22 PM EDT (Eastern Daylight Time).

Asked, thought, tool chosen by the model, tool run as a child process on the box, result
handed back, second round streamed, answer rendered.  On a worker thread, in the app, on
the platform the port is for.  `ATUI_TURN_DEBUG=1` separates the two stacks in the log:

    ask    n=   1   at +0s
    drive  n= 129   +0s .. +8s      (the worker stepping the state machine)
    tick   n= 521   +325s ..       (the UI's timer, 13Hz once it runs)
    pump   n= 521   same moments

Read the last two lines together, because that is where the next piece of work is: the
worker was stepping the turn within the same second the question was asked — the
six-second stall that this whole line of work began with is gone, and the "server closed
the connection" alternation with it.  But between +8s and +325s the UI thread logged
nothing at all: 317 seconds without one timer event, and then the ticks arrived in a
burst at ~13Hz, roughly the 20Hz `setTimer( 50, 50 )` asked for.

What that gap actually was took three more measurements, and the first explanation
written here was wrong: it blamed `kbhit()`, and `kbhit()` was innocent.  The arc is in
"The transcript was the freeze" below, kept in full because the wrong theory was
plausible enough to be written into this document and into a code comment within one
reading of the log.

Two smaller measurements for anyone repeating this.  The debug log cannot be watched
live over FTP: HPFS reports a file's last committed size, so a fetch mid-run sees the
first few hundred lines and no more, and no amount of `fflush` changes that — fetch it
after the process exits.  And `--ask` matters for all of this: over the bridge a typed
keystroke is itself an event that wakes the UI, so anything measured by typing is not a
measurement of the thing being tested.

## The transcript was the freeze (measured 2026-10-22)

The symptom was the 317 seconds above: a UI thread that dispatched no timer event while
a worker thread drove a turn, then caught up in a burst. A timer event is dispatched by
`TProgram::idle()`, which runs when the event loop comes round with nothing pending, so
either the loop was not coming round, or it came round and the timer queue had nothing.
Three measurements, each one killing the theory before it:

**1. Does `kbhit()` block?** The OS/2 input layer asks readiness with `kbhit()`, and
Watcom's `kbhit()` is `KbdPeek()` — the 16-bit physical-keyboard call — which looked
guilty on a stdin that is a telnet session rather than a keyboard. `probe_kbhit.cpp`
(`build.cmd thrprobe probe_kbhit.cpp pkb.exe`, run with nobody typing) says otherwise:
60 calls at a 10 ms cadence finished in 2 seconds, each one answering "not ready"
immediately, and a tvision-shaped 50 ms wait took its 5 loops and no measurable time.

    probe_kbhit: isatty(0)=1, 60 calls at a 10ms cadence (expect <1s total)
      # 0 kbhit -> 0 at +0 s
      ...
      #59 kbhit -> 0 at +2 s
    one tvision-shaped 50ms wait: 5 loops, 0 second(s)
    RESULT: kbhit returns; the wait can be bounded, so look elsewhere

**2. Does `waitForEvents` return when asked?** Instrumented in the fork behind
`-DTV_DEBUG_LOOP`, compiled out by default: it prints an aggregate line about once a
second, and one immediately whenever a wait runs over a second, since a wait that never
returns is the case worth hearing about. Only that one object needs recompiling and the
library re-archiving —

    wpp386 @defs.rsp -DTV_DEBUG_LOOP -fo=obj\tv\ tvision\source\tvision\hardwvos2.cpp
    build.cmd lib - -
    build.cmd exe - -

—a minute, against ten for the whole library. The answer, from a run with a turn in
flight:

    [tvwait] 20 calls, 990 ms total, longest 70 ms (asked 20), last asked 20 (timeout)
    [tvwait] 19 calls, 1000 ms total, longest 70 ms (asked 20), last asked 10 (timeout)

Twenty waits a second, none over 70 ms, no LONG line anywhere in the run. The input wait
does what it is told — and with it goes the companion guess that reading the screen is
what unblocked the app.

**3. Then what does the tick handler do?** The tick line is written *first*, so a gap
between tick lines is a tick handler that took that long. Timed inside the pump, on
"list every number from 1 to 250":

    [turn 3507] drawslow busy=5050 n=64      # milliseconds, records drawn
    [turn 3640] drawslow busy=5050 n=64

Five seconds — and the pump's total was the same five, so it was all of it drawing. Three
records cost 120 ms. `TranscriptView::relayout()` re-wrapped **the whole transcript**,
every block through `wrapText_` and every answer block through the markdown renderer,
and then repainted, once per appended record — and a streamed answer arrives in dozens
of chunks a second. That is quadratic in the length of the conversation, which is why it
presented as a hang rather than as slowness: the 317 seconds were one tick handler, not
a sleeping UI thread, and the burst was it finishing.

The fix is two halves, both in the view. `lines_` is maintained incrementally:
`firstDirty_` is the earliest block whose wrapped rows are stale, `rowsEnd_[i]` says
where block *i*'s rows end, and a change at the tail re-wraps the tail — while a fold
toggled in the middle, or a resize, sets `restartLayout_` and rebuilds everything, which
is correct and rare. And the pump wraps its drain in `beginBatch()`/`endBatch()` so
sixty records lay out and repaint once instead of sixty times.

Same question, same box, nothing read or typed during the run:

| | before | after |
|---|---|---|
| slow-draw lines in the log | 67 | 1 |
| worst single draw | 5370 ms (64 records) | 100 ms (1 record) |
| tick gaps over 2 s | 4 | 0 |
| ticks in the 200 s window | 3104 | 3524 |

The one slow draw left is the first paint of the whole 250-line answer, which is work
that legitimately happens once. Layout was checked for correctness as well as speed: the
tool record, both thinking folds opened and closed with Ctrl-T, and a streamed answer all
render right, and the count of copies of the answer's tail on an 80×25 screen is 1 — the
first version of the fix said 2, because `rowsEnd_.resize( first - 1 )` kept one entry
fewer than it should and the row index drifted out of step with the blocks, leaving the
old copy of the changed block in place while appending the new one.

Two lessons that generalise. A wrong theory that explains the symptom gets written down
as though it were measured; the check is to ask which measurement would tell this theory
apart from its neighbours and make that one first — here, two cheap probes and one
minute-long rebuild. And quadratic work in a UI path is a hang, not a slowness: the
per-record cost was invisible on a laptop at conversational speeds and indistinguishable
from a dead network on the box.

## Transcript-visible text is ASCII (measured 2026-10-22)

The requirement said it and nothing enforced it, until a declined tool call came back
saying:

    The command sudo ls was not executed ΓÇö it was declined

`ΓÇö` is what an em dash does when its three UTF-8 bytes arrive at a CP850 console. The
model writes them constantly -- quotation marks, apostrophes, dashes, ellipses, bullets
-- and the transcript had been passing every one through.

`src/tui/ascii_fold.{h,cpp}` does the folding: recognised characters become their ASCII
spelling (`-` for a dash, `'` and `"` for the curly pair, `...`, `*` for a bullet, `->`
for an arrow, `ok` for a tick), accented letters keep their letters (`José`, `Muller`),
graphics get a shape (`| - +` for box drawing, `#` for a progress bar, `.` for a braille
spinner), and what cannot be spelled is `?`. Three rules worth stating because they are
the ones that could have gone the other way:

*   **Bytes that are not valid UTF-8 are passed through untouched.** Keystrokes from an
    8-bit keyboard arrive as those bytes -- CP850 `é` is 0x8A, a continuation byte -- and
    turning the user's own typing into `?` would be worse than the problem.
*   **Overlong encodings are rejected**, so `\xC0\xAF` is not accepted as `/`. A fold
    that decodes more leniently than it must becomes a way of hiding a character from a
    check that looks at the character.
*   **Control characters are dropped, not replaced.** Tab and newline survive, because
    they are how a tool's output is laid out. Everything else below 0x20, plus DEL, has
    no printable meaning and some of it moves the cursor out from under the view that
    owns the screen.

The fold lives in the view's layout step rather than in the append methods, which is the
one design point here with a reason attached: an answer arrives in chunks and a
multi-byte character can be split between two of them, so folding on the way in would
turn a perfectly good em dash into two `?`. Blocks keep the text as it arrived; the fold
happens when they are laid out, by which time the chunks have been joined. The approval
dialog, the status line and the model list fold their own text, because all three show
strings that came off the network.

`foldTerminalText()` is true on OS/2 and DOS, and **`ATUI_FOLD=1` or `0` overrides it**
-- folding is a property of the terminal in front of the program rather than of the
machine it was compiled for, and being able to turn it on in front of a developer is how
it got tested anywhere else.

    # on the host, with the fold forced on: an em dash in and out of a real turn
    ATUI_FOLD=1 ./build/atui --ask "Repeat exactly these characters and nothing else: The sky--blue--is vast."
    > Repeat exactly these characters and nothing else: The sky-blue-is vast.
    The sky-blue-is vast.

    # on the box, where it is on by default -- asked for an em dash in the sentence
    The sea is vast - full of hidden life.

Ten tests, `fold: ascii passes through` through `fold: the environment can insist`, and
the strings are written with hex escapes for the reason above: a UTF-8 source file would
let the test's own bytes disagree with the terminal it runs on, and a `\u` escape is a
universal character name the compiler resolves before this code is ever reached. Writing
them found one trap of its own -- `"\xE2\x86\x92b"` is not a byte followed by `b` but
one escape of 0x92B, out of range -- so hex escapes have to be split before a following
hex digit, `"...x92" "b"`.

## The approval dialog on the box, answered from the other side of the world

The security path, run where it matters, with a worker thread parked on the answer:

    atui.exe --ask "Use run_command to run exactly this command: sudo ls"

    > Use run_command to run exactly this command: sudo ls
    [+] t╔═[■]══════════════════ Confirm - run_command ═══════════════════════╗
        ║  The model wants to run the "run_command" tool.                     ║
        ║  Run command:                                                       ║
        ║    $ sudo ls                                                        ║
        ║  Why it is asking: too indirect to check automatically - it uses     ║
        ║  sudo                                                               ║
        ║  Allow this to run?                                                 ║
        ║  (Alt-Y yes, Alt-R yes and remember this exact command, Enter no)   ║

Enter declined it, and the transcript and the model both say so:

    $ sudo ls
      # too indirect to check automatically - it uses sudo (you declined)
      The user declined to run 'run_command'.
    [+] thinking (127 chars)
    The command sudo ls was not executed - it was declined. ...

The presence check -- "it uses sudo" -- caught it before the judge was asked anything,
which is how that tier is meant to work, and the model behaved correctly afterwards: it
did not retry, it offered the unprivileged alternative.

One thing to know about reading a tick log across a dialog: it goes quiet, and that is
not a freeze. The reason is simply that the tick handler is the code that opened the
dialog -- `pumpChat_()` calls `showApprovalDialog_()` from the timer handler and blocks
in `execView` -- so the handler never returns to be ticked again, and a second tick
walking into the pump is refused by `g_inStep_`. (What I wrote here first -- that tvision
routes the `cmTimerExpired` broadcast to the dialog's views instead of the application --
was a guess, and an instrumented dialog disproved it: events reach the dialog group
fine, including tvision's own broadcasts, roughly every few hundred milliseconds.) The
event loop is running, because the dialog is what drives it. Records the worker queues
meanwhile wait for it to close, which is right: one turn at a time, and the worker is
parked on the answer in any case.

## Three ways to build the wrong program and hear nothing about it

Found on the same afternoon, both silent, both costing a measurement run.

**`build.cmd one` compiled without the network define.** Its objects go in `obj\at`,
beside the ones they get linked with, and it did not pass `-DATUI_HAVE_NETWORK`. Two
`one` compiles and an `exe` link produced a program that starts, draws its screen
correctly, accepts a question and answers:

    This build of atui has no network transport, so there is nobody to ask.

The `one` mode now passes the same defines `atui` passes, with the story in its comment.
The related trap: `atui.exe --self-test` is not a capability probe on this target -- the
OS/2 build does not compile the suite in ("atui: this build has no self-test suite") --
so what a build can do has to be asked by behaviour, not by a test count.

**A command typed while the app is running goes to the app.** Over the bridge there is
no difference between a shell and a program holding the console, so the "rebuild and
relink" I submitted after starting `atui.exe` went into its chat prompt, and the `[one]
OK` lines I read as their output were the previous commands' leftovers. Two builds were
not what I thought they were. The check is the prompt on the screen -- `[<P4>-D:\atui]`
-- before any submit that expects a shell.
**The target held source the repository no longer had.** `atui-remote sync` uploads what
changed and has never deleted anything -- deliberately, since `D:\atui` is a working
directory with probes and logs in it. So after the curl-era transport was deleted from
the tree, four of its sources were still sitting in `src\net` on the box, and the build
mode that compiles that directory by wildcard compiled them:

    src\net\oai_chat_model.h(13): Error! E059: col(17) unable to open 'thread'
    src\net\oai_client.cpp(13): Error! E059: col(22) unable to open 'curl/curl.h'

which reads like a compiler or flags problem, not like a file that is not in `git
status`. Worth noticing that the previous arrangement -- a hand-written `atui_net.rsp`
listing the transport sources because three of them could not be built on OS/2 -- was
what kept this invisible, and that the reason for the list disappeared with the files.
The list is gone, `src\net` is compiled the way every other directory is, and the
question "does the target hold something the tree deleted" is now answered at sync time:

    sync: the manifest knows 4 file(s) the tree no longer has; if the target
          still holds them, a wildcard build compiles them:
            d:\atui\src\net\oai_client.cpp
            ...
          delete them there, or `sync --prune` to delete and forget them

The evidence is the manifest, so the wording says *if*: it records what was sent, not
what is there now. Detection is scoped to the directories the current `--map`s write to,
because `tests` used to be mapped and its 14 entries would otherwise raise a warning
every sync about files no build looks at. Pruning 25 such files off the box (four
transport sources, seven C++11 header shims from the earlier compat cleanup, and old
probe scratch) was followed by a full `build.cmd atui` at RC=0, which is the proof that
nothing still needed them.

## One transport, and the tests moved with it (2026-10-22)

The curl-era client (`oai_client`, `oai_chat_model`, `token_queue`) is deleted. It had
no caller left -- only its own two test files named it -- and keeping a second transport
alive for its sake meant every claim about the wire had two answers.

What was not duplicated had to be ported before the deletion, or it would have been lost
quietly. Three behaviours were covered only by the old suite:

| the old test | what it actually protected | now |
|---|---|---|
| `oai: tools serialized` | the tool catalogue reaching the server | `chat: the tool catalogue goes on the wire`, asserted on the request bytes, both directions: `tools` + `tool_choice:auto` when there is a catalogue, and no `tools` key at all when there is not, because some servers reject the empty array |
| `oai: chat resend off` | reasoning not replayed unless asked for | `turn: thinking is not replayed by default` |
| `oai: chat resend on` | `reasoning_content` replayed when asked | `turn: thinking is replayed when the provider asks` |

The middle two matter more than they look: `thinking_resend` is a user setting, the
shared body builder implements it, and `ChatTurn` sets `asst.reasoning` -- so the feature
was alive on the new path and untested there, which is how a feature goes. Both are
asserted on the second turn's request body rather than on the object, because what hurts
is a server that either never sees the reasoning it was given or receives a transcript
nobody meant to send.

The live suite (`ATUI_LIVE_BASE_URL=...`) was rewritten from `OaiClient` +
`OaiChatModel` + `TokenQueue` onto `ChatTurn`, which made it smaller and, more usefully,
dropped its need for `<thread>` and lambdas -- so the live check against the lab endpoint
is now written at the language level the OS/2 build uses. All four pass against
`10.196.88.170:10001`:

    self-test PASS live: model list
    self-test PASS live: chat stream
    self-test PASS live: reasoning
    self-test PASS live: tool round trip
    self-test summary: 163 passed, 0 failed

`libcurl` is out of `CMakeLists.txt` with it: the transport is sockets and string
handling, the same files the Open Watcom build compiles. An HTTP library would be one
more dependency to find on every platform, and the one thing it buys -- TLS -- is the
thing atui refuses. With the last C++11 dependency gone from `src/`, the strict gate has
nothing left to complain about:

    $ python3 tools/gate98.py
    == 0 diagnostics in 0 files

Counts after the removal: 159 with network and threads, 105 without network, 159 without
threads, 163 with the live endpoint. They have moved with every finding since -- each one
added the test that holds it -- and as of 2026-10-22 they are 163 / 109 / 163, and 167 with
`ATUI_LIVE_BASE_URL` pointing at a reachable server. The wire types (`OaiRequest`, `OaiMessage`,
`OaiToolCall`, `OaiResponse`) moved to `net/oai_body.h`, which is the header that builds
a body out of them; `fetchModels` has its own `net/models.h` instead of being declared in
a client it has nothing to do with.

## Stopping atui, and what "it ignores SIGTERM" had actually been (measured 2026-10-22)

The liveness harness carried a comment saying atui ignores SIGTERM: an idle instance
survived it for five seconds and needed SIGKILL. That was true, and the explanation
attached to it -- something in the terminal layer swallows the signal -- was the wrong
story, and it had been written down as fact.

Three measurements, in order:

| what | result |
|---|---|
| idle TUI, harness stopped reading the pty, SIGTERM | alive at 5 s, needed SIGKILL, **0% CPU** |
| `atui --self-test`, same signal | gone in 0.64 s (status -15) |
| idle TUI, **same everything**, but the harness drains the pty while it waits | **gone in 0.23 s** |

0% CPU and alive is a block, not a loop. The block is in tvision's handler: it installs
one handler for ten signals, and that handler first calls `Platform::signalCallback` to
restore the screen -- which writes escape sequences to the terminal -- and only then
re-raises with the disposition it replaced. A write to a pty whose reader has stopped
blocks. The harness had stopped reading at the moment it decided the run was over, so it
asked politely into a full pipe and blamed the program for answering slowly.

Two things were wrong and both got fixed.

**The harness has to keep reading while it waits for the exit** (`tui_liveness.py`),
because otherwise it measures its own pipes and reports them as the program's behaviour.
Stopping reading is now not available as an option: the drain is inside the wait loop,
and a SIGTERM that does not stop atui is a `FAIL` rather than a footnote, since needing
`SIGKILL` means a script cannot stop it and a closed terminal cannot.

**atui now asks to stop rather than being interrupted.** `core/signals.{h,cpp}` installs
handlers for SIGHUP (the terminal went away), SIGTERM (a script asked) and SIGINT
(Ctrl-C), each of which sets a `volatile sig_atomic_t` and returns; the 50 ms tick
notices and calls `endModal( cmQuit )`, the same call the Alt-X menu makes.

Three cases against a real endpoint, each stopped with SIGTERM:

    before:  idle             survived 5s at 0% CPU, needed SIGKILL
    after:   idle             stopped in 0.42s, status 0
             mid-turn         stopped in 0.42s, status 0    (worker cancelled, joined)
             approval dialog  stopped in 0.30s, status 0    (tool never run)

The third case needs its own line, and its own code. An approval dialog is opened *by*
the tick handler, which then blocks in `execView`, so the tick cannot notice anything
until the dialog closes -- the flag has to be checked inside the dialog's own event
handler, which is `ApprovalDialog` in `src/tui/app.cpp`. Measured as an A/B, with atui
asked to run `touch /tmp/atui_stop_probe` (outside the project root, so the policy asks)
and sent a SIGTERM with the box on screen:

    with the dialog's check     stopped in 0.3s x4, status 0, file never created
    without it                  still waiting at 8s, needed SIGKILL, file never created

Nothing dangerous follows from the second row -- the tool does not run either way, which
is the deny-by-default rule holding -- but a program that cannot be stopped while it is
asking a question is a program that has to be killed, and killing it is how a terminal
gets left in the wrong mode.

The handler doing nothing but setting a flag is not laziness -- it is the only thing a
handler may do -- and where it is installed is a decision worth keeping: it goes in
*before* the `TApp` is constructed, because tvision saves the dispositions in force when
it takes the console over and invokes them from its own handler. Installing afterwards
would replace tvision's handler, and then a stop would be noticed marginally faster (no
screen-write in the way, so a pty with no reader could not block it) at the cost of
leaving the terminal in raw mode with the program's screen still on it whenever the
process dies without running its teardown. Restoring the terminal first is the right
order even when it can block; the case it blocks in is one where nothing is going to be
read anyway.

`SIGQUIT` is deliberately not caught: somebody asking for a core dump wants the default
action, not a polite exit. OS/2 and Windows compile the handlers out -- OS/2 has no
SIGTERM or SIGHUP to install -- so nothing changes on the target, and the module is two
no-op functions and a `false` there.

Three tests then, 162 total: that SIGTERM asks and the process is still there to notice (the
only way that can be asserted is by reaching the next line), that SIGHUP and SIGINT do
the same, and that the default action really has been replaced.

One footnote, because it happened twice while this was being measured. The trap is easy
to fall into again: a probe that waits for the exit *without reading the pty* reports
`NEEDS KILL` for all three cases above, including the two that stop in under half a
second. Every stop-waiting loop in every harness for this program has to have an
`os.read()` in it.

### The stop request had to reach past the tick

Those measurements all had a tool *not* running. With a command actually executing, the
answer was wrong: SIGTERM into a turn whose `run_command` child was `sleep 40` produced an
exit **40.2 seconds** later -- the command's runtime, not an interruption. The flag was
set. Nothing between the handler and the loop waiting on the child's pipe was looking at
it.

Two changes, and the second was the one that mattered:

* The child-wait loop checks the flag between `poll()`s and takes the exit the timeout
  already takes -- group kill plus the non-blocking drain, which is what stops a command
  that left the group on its own from holding atui open. That `poll` is also capped at
  200ms instead of sleeping to the deadline, since the deadline is the wrong thing to wait
  for once the user has changed their mind. Five wakeups a second while a tool runs is
  what "prompt" costs here.
* The tick **stopped clearing the flag once it acted on it**. It did clear it, on the way
  to `endModal( cmQuit )`, on the theory that a request served is a request consumed. But
  leaving is not instantaneous: the `TApp` destructor joins the worker, and the worker was
  the thing that needed to read the flag. So the tick forgave the request, and the child
  loop polled a flag that had already been forgiven -- 40.2s again, with the check in
  place. Found with prints at both ends rather than guessed, and the guess would have been
  wrong: the tick's line showed the request seen in the same second it arrived, while the
  loop printed `stop=0` for 199 iterations.

Result: 0.59s to leave with a `sleep 40` running and the command's group gone. The tool's
record says so in words the model will see -- "stopped before finishing: atui was asked to
exit, and everything the command started was killed with it" -- which is the difference
between an interrupted tool and one that silently produced nothing.

The other long wait in a turn -- a server that has not answered -- turned out to be bounded
already, and it is worth writing down that it was measured rather than feared. Two fake
servers on localhost: one that accepts the connection and never sends a byte, one that
sends headers and a single SSE token and then stalls for three minutes. Both stopped in
0.29s and 0.28s. The reason is in the shape of the worker: it loops
`while( busy && !stopRequested ) driveOnce( 50 )`, and the socket waits inside are the
same 50 ms the loop asks for, never one wait for the whole request. A wait that is one
long `select()` would have turned this into the same 40-second story with a different
culprit.

The fourth signals test, `signal: a stop request reaches a running command`, holds it:
`sleep 5` on a thread, SIGTERM, join required back inside 3s *and* the interrupted
message. Its failure mode is a number -- with the loop's check disabled it reports
-14708, four and a half seconds of a command that should have been killed. That is the
only reason to believe the test can fail; it was checked by breaking the code once.

## An unopened stream is an exit-time crash on Watcom (measured 2026-10-22)

    [<P4>-D:\atui]atui.exe --judge-check "sudo ls"
    ask  sudo ls                   rung 6   too indirect to check automatically - it uses sudo
    SYS1808:
    The process has stopped.  The software diagnostic code (exception code) is  0005.

The answer was right. The program died after printing it, so nothing pointed at the
cause, and `--version` exited cleanly, which said the fault belonged to something
`--judge-check` builds. It took a ladder of runs to find, and the way they were taken is the
part worth keeping.

**Probe 1: is it teardown?** Watcom's `_exit()` (from `<process.h>`) leaves without running
static destructors. Called at the end of `judgeCheck`, the trap disappeared, so the fault
was in teardown -- which is also the least informative answer this probe can give, because
by then every interesting line has already run.

**Probe 2: bisect by construction.** An env-gated ladder of early returns, each one
constructing one more subsystem and then returning *normally*, so that run's statics are
destroyed the way the real run destroys them. One build, one variable, one command per
row:

| `ATUI_STAGE` | what was constructed before returning | exit |
|---|---|---|
| 0 | settings | clean |
| 2 | + tool registry and the default tools | clean |
| 3 | + one `decide()` | clean |
| 4 | + one `decideWithAgent()` | clean |
| 5 | + the provider store (`permissionAgentModel()`) | clean |
| 6 | + the whole loop body: label, escape, decide, report | clean |
| 7 | an `std::ifstream` that is never opened, never read | clean |
| 8 | **the same stream, with `readLine()` called on it** | **SYS1808 0005** |
| (unset) | the real run | **SYS1808 0005** |

Row 8 is the bug, and row 6 says the code that contained it was innocent: `judgeCheck`'s
loop read its command from `argv`, emptied the list, looped once more, fell past the empty
`commands` and `useStdin` tests into the corpus branch, and called `readLine( file, line )`
on an `std::ifstream` that in that mode had never been given a file. Watcom returns 0,
the loop breaks, the summary prints, the process exits, and somewhere in the C++ runtime's
stream cleanup the bounds check fires. The host's library does none of this, which is why
162 tests and every gate said the program was fine.

**The guard that would not have caught it.** `if ( !file ) return` is the reflex, and it
is correct for a *failed open*, because a failed open sets `failbit`. A stream that was
never given a file is not in an error state at all: it is merely empty, and `if (file)`
says true (measured on both Watcom and libstdc++: `never ? 1 : 0` gives 1). So the fix is
structural rather than defensive -- the loop now ends when it has nothing to read:

```cpp
        else if( !corpus.empty() )      { ... readLine( file, line ) ... }
        else                            { break; }        // was: read the unopened file
```

After it, `--judge-check` with a command, with a corpus file, with a missing corpus file,
and with `--json` all exit silently on the box. The other five `ifstream` uses in `src/`
were checked and all of them construct with a path and test the result before reading
(`settings/ini.cpp`, `core/journal.cpp` x3, `core/paths.cpp`), which is the rule this one
broke: **construct a stream with its file, or do not read it.**

Exception 0005 is not a page fault (that would be 000E), which is why it reads like an
assertion rather than memory damage -- consistent with a bounds check inside the stream
implementation rather than a wild pointer.

Two things to reuse from the method. A staged env-gated ladder costs one build and answers
"which subsystem's statics" definitively, where a debugger would have needed a working
`wd` session over telnet. And `_exit()` is a two-line answer to "is this teardown?", which
is worth knowing before anything else is tried -- though on its own it is nearly useless,
since almost everything in a C++ program is teardown.

## Exiting atui on the box, and what the shutdown path had never done (measured 2026-10-22)

The TUI's shutdown path had never run on OS/2. Nothing about it was doubted; it simply had
never been reached, because Alt-X needs a keyboard attached to the machine and every
previous session ended by closing the telnet session, which *kills* the app. So the
worker join, the terminal restore and the static destruction of the shipping configuration
had run on Linux and not on the platform the program is for -- and after the
`--judge-check` trap above, "it probably exits fine" was not something I wanted to keep
assuming.

Two ways out now, and both were verified on eComStation:

**`ESC` then `x`.** Alt itself never arrives over the bridge (re-measured: `key press
Alt-x` does nothing at all), but tvision's stream driver reads `ESC` `x` as Alt-X, and the
program quits properly:

    [<P4>-D:\atui]atui.exe
    ... screen ...
    ESC, x
    [<P4>-D:\atui]                     <- prompt back, no SYS1808, and `&& echo` fires

`key press Enter` also crosses the bridge, which matters for the same reason in reverse:
the approval dialog's decline path -- Enter, the safe default -- is remotely testable, so
a permission flow can be driven end to end from here.

**`ATUI_QUIT_AFTER_MS=n`** quits from a script, through the same `endModal( cmQuit )`
Alt-X uses, so it is not a special exit path that could pass while the real one fails. It
was added because a scripted exit is the only exit that can be put in front of a build
with nobody at the far end, and it is read once at startup (`quitAfterMs_()` in
`src/tui/app.cpp`), not per tick.

| on the box, with | result |
|---|---|
| `ATUI_QUIT_AFTER_MS=3000`, idle | exited, `&& echo EXITED_CLEAN` printed, no trap, prompt clean |
| `ATUI_QUIT_AFTER_MS=15000`, a turn in flight (`--ask` a count-to-thirty) | `MIDTURN_CLEAN` -- so a turn in mid-stream was cancelled and its worker waited for |
| `ATUI_QUIT_AFTER_MS=20000`, an **approval dialog open** | **still waiting at 50s**; `key press Enter` declined it and the app then printed `DIALOG_CLEAN` |

That third row is a platform difference and the interesting find. On the host, timers keep
running behind a modal dialog -- an instrumented dialog sees tvision's own broadcasts every
few hundred milliseconds and the tick log keeps printing -- so a stop request is honoured
in about 0.3s with a dialog on screen. On OS/2 nothing time-based runs there at all: the
deadline passed 30 seconds earlier and the dialog sat exactly as it was left. The
explanation that fits both measurements is that tvision collects expired timers inside
`idle()`, and its modal wait only reaches `idle()` when the wait times out; the POSIX event
queue's wait has a timeout, while the OS/2 driver's wait returns when there is input. That
is an inference about the driver rather than something chased to a line of code, but the
behaviour on both sides is reproducible.

It is not a safety problem, and it is worth being clear why: while the box's dialog is
open the program is *waiting for a person by design*, with the worker parked on the answer,
nothing streaming and no tool allowed to start. What it costs is that a scripted exit waits
for that person too, which is the right answer for a permission question and an annoying
one for a test script -- so a scripted exit should not leave an approval pending. The host
does not have this limitation, and the code that closes the dialog on a stop request
(`ApprovalDialog`) is host-only by effect: on OS/2 there is no signal to notice, and the
flag is never set.

**`%RC%` does not exist on the box, which quietly invalidated a method.** The note here
used to warn that `%RC%` expands when the line is parsed rather than when it runs. The
deeper truth, found while checking something else, is that the box's shell does not expand
it at all:

    [<P4>-D:\atui]echo RCVAR=%RC% DOLLARQ=$?
    RCVAR=%RC% DOLLARQ=$?

Neither spelling expands, so `echo QUIT=%RC%` printing `QUIT=0` -- several claims in this
file were resting on exactly that -- means nothing: it would have printed `0` for a program
that had just trapped. Ask for the status with control flow, which the shell *does*
implement:

    atui.exe --bogus || echo NONZERO_BOGUS        <- prints NONZERO_BOGUS
    atui.exe --version || echo NONZERO_VERSION    <- prints nothing
    atui.exe && echo EXITED_CLEAN || echo EXITED_DIRTY

That is how the exit codes in this section should be read, and they were re-taken that way
after the footnote turned out to be the wrong lesson: idle, mid-turn and dialog-open all
come back `EXITED_CLEAN`, and a `--bogus` argument comes back non-zero. `build.cmd` printing
its own `ATUI-BUILD-RC=` verdict is the same trick from the other side -- a script that
announces its own conclusion cannot be misread by the shell around it.

**The heartbeat had been switched on by the wrong question.** Making the scripted exit
work on the box needed one more change, and the hole it closed was found by trying the same
thing in the other configuration: the 50ms timer is what started the token-queue poll, so
it lived inside `#ifdef ATUI_HAVE_NETWORK`. By now that tick also notices stop requests,
runs the scripted exit, recovers half-written files and keeps the panels sized -- none of
which has anything to do with having a server. So the no-transport build, the one that can
never be busy, could not be stopped:

| configuration | timer | `SIGTERM` |
|---|---|---|
| network | inside the ifdef | stopped in 0.26s, status 0 |
| **no transport** | inside the ifdef | **needed SIGKILL at 6s** |
| no transport | started unconditionally | stopped in 0.25s, status 0 |

The `#ifdef` was correct the day it was written and stopped being correct the day the tick
acquired a second job, which is the usual shape of this bug: the guard keeps the shape of
the reason it was added. Anything a timer does is worth asking about this way, because the
timer is the one place where "only needed when X" quietly becomes "never happens when not
X". The no-transport build is the one this project tests most (it is the configuration the
self-test suite runs in), and it had been shipping a program that ignores `SIGTERM`.

Re-verified on the box after the change: scripted exit `HEARTBEAT_QUIT=0`, a turn
(`--ask`) answers, and `ESC` `x` leaves it the same way (`&& echo EXITED_CLEAN`).

## What a long session costs (measured 2026-10-22)

The project's constraints are about small machines -- 1.5MB was too large a binary for some
targets, and the RAM on the same machines is not generous -- and nothing had ever measured
what atui costs over an afternoon of chatting. Every test does one turn. A leak that takes
twenty turns to matter passes all of them, and so does a per-turn allocation that is freed
only when the program ends, which is not a leak a detector would name but is exactly the
thing that fills a small machine.

`tools/tui_soak.py` is the measurement: the real TUI on a pty, N turns with the real
endpoint, and after each turn two questions asked of the operating system -- resident size,
and (on macOS) `leaks`, which finds blocks no pointer reaches.

    ATUI_BASE_URL=http://host:port/v1 ATUI_MODEL=name python3 tools/tui_soak.py --turns 10

    turn     RSS kB   leaked
    1          3856        0
    2          3888        0
    3          3904        0
    4          3920        0
    5          3920        0
    ...        3920        0
    10         3920        0
    RSS after turn 3: 3904 kB, after turn 10: 3920 kB, growth 16 kB
    exit: ESC x status 0
    SOAK OK: 10 turns, 16 kB growth, no unreachable memory

The shape is the answer, not the number: an allocator taking arena is a curve that flattens,
and this one flattens by turn 4 and stays flat for six more turns with zero unreachable
bytes at every sample. A leak is a slope. The tool therefore warms up for three turns and
measures growth from there, because a check that cries wolf at normal allocator behaviour
is a check that gets ignored; and the default limit, 256kB, is deliberately loose -- the
point is to notice a trend, not to police the last page.

**Growing is not the same as leaking, and one of them is by design.** The transcript keeps
the conversation, so a long session with long answers legitimately grows: that memory *is*
the conversation, and the program has no authority to forget what was said. What this soak
asks is narrower and harder to see -- whether the per-turn machinery hands its memory back:
the HTTP stream and its buffers, the SSE framing, the queue between the worker and the
screen, the tool records, the permission decision. Hence the short replies in the soak
("remember the token MARIGOLD-n and reply with just ok"): the conversation stays small so
that the machinery is what is being weighed.

A second measurement, cheaper and worth knowing: `leaks --atExit` on one full turn reports

    Process 99761: 0 leaks for 0 total leaked bytes.

which is the whole transport and screen lifecycle -- start, connect, stream, draw, quit --
with nothing left unreachable. It is also the reason the scripted exit matters beyond
testing: `leaks --atExit` and any end-of-run detector needs the program to *run its exit*,
and until ATUI_QUIT_AFTER_MS there was no way to make atui exit on a machine nobody is
sitting at.

Two limitations to keep this honest. The leak half is macOS only -- Darwin's AddressSanitizer
has no LeakSanitizer (`AddressSanitizer: detect_leaks is not supported on this platform`),
so the Apple tool is the one to ask, and elsewhere the script still measures resident size
and prints `n/a` in that column. And the box itself is not measured at all: OS/2 has no such
tool, and resident size on a 486 is a different question from resident size on a Mac. What
carries over to the target is the *shape* -- nothing in the turn path allocates from a pool
that only frees at exit, which is what a flat curve over ten turns is evidence for -- and
what does not is the number, which says atui sits at about 3.9MB on macOS and that is not a
figure to quote for eComStation.

## A server that stops mid-answer was an answer (measured 2026-10-22)

A localhost server that answers a question with two SSE deltas and then closes the
connection, with no `[DONE]`:

```python
c.recv(65536)
c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n")
c.sendall(b'data: {"choices":[{"delta":{"content":"half"}}]}\n\n')
c.sendall(b'data: {"choices":[{"delta":{"content":"answ"}}]}\n\n')
time.sleep(0.2)          # then close, which is the whole test
```

Before, on screen:

    > tell me something

    halfansw

After:

    > tell me something

    halfansw

    request failed: the answer stopped before it was finished

The first one is the bug, and it is a quiet one: a seven-character fragment with nothing
after it is *indistinguishable from an answer of seven characters*. It is not a crash, not
a hang, not a red line -- it is a transcript that reads as complete. And the transcript is
the conversation: what is on screen is what the next request quotes back as the model's own
preceding statement, so a truncation becomes a thing the model said.

Two layers were each right and the program was wrong. At the HTTP layer a body that ends
with the connection, having promised no length and left no chunk open, is a complete body
-- `srClosed` in `http.cpp` finishes it as success, correctly, and that is what the code
above was trusting. At this protocol's layer the answer says when it is over, with
`data: [DONE]`, and `SseStream` already kept that fact in `done()`. `ChatRequest::onFinish`
asked the wrong layer: it had `ok` from HTTP and never looked at `sse_.done()`.

```cpp
    if( !sse_.done() )
    {
        finish( false, "the answer stopped before it was finished" );
        return;
    }
```

The fragment is not thrown away -- it arrived, it is on the transcript, and the failure
goes under it. That is the same shape as every other failure this path reports.

Three things about the measurement, because each one cost a run:

* **The prompt does not get stuck.** The close is noticed within a few ticks -- the busy
  window was measured by counting tick lines in the turn debug log, at 50ms resolution,
  and the prompt was ready again well under a second. A truncated answer was the only
  lasting damage, which is a strange thing to have to be glad about.
* **`env ATUI_BASE_URL` does not override a configured provider.** The first two attempts
  pointed at a fake server and talked to the real one on the lab endpoint, because the
  provider in the config file wins. Point at a file instead:
  `ATUI_CONFIG=/tmp/atui_flaky.ini`, with `[provider:flaky]` and its `base_url`.
* **Reading the screen beats reading the pty** for questions like "what does the user
  see". `tui-test run --session flaky --env ATUI_CONFIG=... -- ./build/atui`, then
  `tui-test write`, `tui-test key press Enter`, `tui-test text`. Raw pty bytes have the
  transcript split across attribute runs, which turns "halfansw" into something no
  substring test finds.

`chat: a stream that never says done is not an answer` holds it in the suite: a chunked
body, correctly terminated with the zero-length chunk, that never says `[DONE]`; the text
that arrived must still be delivered, the finish must be a failure, and the reason must
name it. Checked by disabling the check, which reports `rc=-5` -- the sink being told
everything was fine.

Also visible in the same session, and worth recording as a property rather than a
surprise: with the server not listening at all, the transcript says
`request failed: Connection refused`, and with a server that answers and hangs up
*before* the head, `the server closed the connection without answering`. Neither is left
as a blank screen.

Counts after this: 164 with network and threads, 109 without network, 164 without threads.

## The command line refused to refuse: `--help`, junk arguments, and no terminal (measured 2026-10-22)

`atui --help` hung. Not dramatically: it printed screen codes into whatever was attached to
stdout, waited for a keystroke, and sat there. So did plain `atui`, and so did
`atui --bogus`. Three facts were involved, and only one of them was a missing feature.

* There was no `--help`. The options were in the documentation and in `main()`.
* **An unrecognised argument was ignored.** `--bogus` was not an option, so nothing
  happened, so the program started the chat as though nothing had been said. A mistyped flag
  produced a working-looking program that had not taken the flag, which is the worst kind of
  silence: it is indistinguishable from success.
* **A terminal program with no terminal is a hang.** tvision will write escape sequences
  into a pipe and then block reading input that can never arrive. From outside, "waiting for
  a key" and "wedged forever" look identical, and stdout says nothing to tell them apart.

Now:

    $ ./build/atui --help
    atui 0.0.0 -- a terminal AI chat client, over plain HTTP
      ...
    $ ./build/atui --bogus ; echo $?
    atui: '--bogus' is not an option atui takes
    2
    $ ./build/atui < /dev/null ; echo $?
    atui draws on a terminal, and there is not one here: it needs a keyboard on
    standard input, so it is not starting and sitting there waiting for a key.
    --version, --self-test and --judge-check work without a terminal; --help
    lists them.
    2

The refusal covers the chat only. `--version`, `--self-test` and `--judge-check` are
answered before it, so they keep working with their output in a file, which is what makes
atui usable from a script -- a terminal check that also blocked the scriptable modes would
have been worse than the hang it replaced.

Two small things fell out of the same loop. `--root` used to work only as the first argument
while `--ask` was scanned anywhere, so `atui --ask "..." --root /tmp` quietly set no root;
both are scanned now, in either order, and a question beginning with a dash still works
because each option's value is taken before the next token is examined. And a mode in the
wrong place is called what it is -- `'--version' is a mode of its own and has to be the
first argument` -- instead of being reported as not an option.

**`tools/cli_check.py` keeps all of this.** Eleven cases: help exits 0, `--version` exits 0,
junk and missing values exit non-zero with a sentence, the misplaced mode says so, and no
arguments with no terminal refuses rather than running. Both configurations pass it. Its
harness has two rules worth stealing, both written after being wrong first: output goes to a
file, because a killed child whose stdout is a pipe can leave the parent blocked in
`communicate()` after the timeout has fired and the kill has landed; and every case runs in
its own process group and is cleaned up by group, because a check that can leave a process
behind eventually runs against a build that spawns one.

On the target, where this had to be measured rather than assumed: Watcom spells the header
`<io.h>` and has `isatty` and `fileno` (compiles warning-free); `atui.exe --help` prints the
usage; `atui.exe > out.txt 2>&1` refuses with a non-zero status -- `REDIR_REFUSED`, not a
file full of screen codes and a process that never ends; and the ordinary run in the telnet
stream still starts and answers a turn. `isatty` tells the truth on that driver.

### `ctest` was reporting "No tests were found!!!"

`add_test(NAME selftest ...)` has been in `CMakeLists.txt` for a long time. `add_test`
without `enable_testing()` is silently ignored, so `ctest` found no tests in a tree whose
suite passes 164. That is a registration failure whose only symptom is the absence of the
thing it was supposed to run -- and `ctest` is the first command anybody types when they
want to know whether the tests pass.

`enable_testing()` is there now, after `add_subdirectory(tvision)` so a submodule's own test
declarations are not inherited. All three build directories report
`1/1 Test #1: selftest ... Passed` (7.2s, 2.6s, 6.6s), and the suite needs no terminal,
which is what lets it run under ctest at all -- the same reason the refusal had to leave the
modes alone.

### A document of your own can carry control characters

While writing the sections above, a Windows path in a non-raw Python string turned into `D:`
+ BEL + `atui`: an invisible byte in a markdown file, three of them, shown by no editor, and
they silently broke the text at that point. Any document written by script is worth a check:

    python3 - <<'EOF'
    s = open('TESTING.md').read()
    print(sum(1 for c in s if ord(c) < 32 and c not in '\n\t'))
    EOF

and write text containing Windows paths as a raw string.

## The separator that redrew itself forever (measured 2026-10-22)

Reported from the machine: the line between the input panel and the transcript flickers
constantly, nothing can be typed, and the window does not matter because atui is 80x25 no
matter what. The last of those is documented above (the size is stated, not discovered).
The first two were the same bug, and it was ours.

**What it costs to repaint a row 20 times a second.** atui's timer redraws the input panel
every 50 ms; on the OS/2 driver that draw is written straight to the terminal, so measure
it. The harness has an idle detector, and it is the cleanest instrument for this:

    tui-test wait idle --session s --timeout 6000
    wait idle: screen kept changing until timeout      <- atui.exe running
                                                    (the same session at its shell: returns
                                                     immediately, which is the control that
                                                     makes the first result mean something)

And for the number, the per-session verbose log records the raw stream:

    tui-test run -v --session s -- ...        # ~/.tui-test/s.log records all PTY I/O
    s1=$(wc -c < ~/.tui-test/s.log); sleep 6; s2=$(wc -c < ~/.tui-test/s.log)
    echo $(( (s2-s1)/6 )) bytes/s             # atui.exe, idle: 6188

6,188 bytes a second at an idle prompt, on a 486, over telnet, in the process that also
has to read the keyboard. The bytes were visible in the log: row 23 blanked to spaces and
reprinted with dashes, row 24 blanked and the prompt rewritten, about every 40 ms. So
"the separator flickers" was not a rendering oddity; it was the separator being erased and
redrawn 25 times a second. "Cannot type" was the same thing felt from the other side.

**Two ways to fix it, one of which was wrong.** The tempting fix was the application: mark
the panel dirty and repaint only when it changes. It made idle traffic vanish (measured, 0
bytes/s) and it was wrong: **a view does not own the screen.** A sibling view painted over
the input line, the input line declined to repaint because nothing *it* was tracking had
changed, and what appeared on the box was a separator with no typed characters under it --
while the transcript proved the program had received and kept every keystroke (`> HEABCDEFG`
on screen after typing seven characters, which is also the trick for separating an input
problem from a display problem, and worth remembering: the app shows you its own buffer).
Reverted. The right place for "nothing changed" is the driver, which is the only component
that knows what the terminal was last sent.

**So the driver remembers.** `hardwvos2.cpp` keeps a shadow of the screen -- a character
and an attribute per cell -- and `screenWrite()` sends only the cells that differ, one
cursor address per run of those. A VT clear sets the shadow to what the clear actually did;
a size change or an unknown state forgets it, and forgetting means the next write of every
cell goes out, which is the only direction the doubt can be wrong in that costs bytes and
not pixels. The caret escapes went the same way: `ESC[?25h` and a cursor address are sent
when they change, not on every pass, because asking a terminal to show a cursor it is
already showing is 3 to 8 bytes for no effect.

**And the application stopped drawing the same row twice.** With the shadow in place, idle
traffic was 685 B/s instead of 0, and the remaining bytes explained themselves: `draw()`
blanked the text row and then wrote the text over the blank, so each repaint really did
change the cells twice. Padding each wrapped row out to the panel width instead -- one
write per row, which also erases correctly when the text shrinks -- is what closed it.

| at the box, idle | before | after |
|---|---|---|
| bytes to the terminal | 6,188 /s | 0 /s |
| `wait idle` with atui running | never idle in 6s | idle |
| separator row | blanked and redrawn 25x/s | drawn once |
| typed text | hard to see, hard to type | `TEST` on screen, Backspace erases |

Everything else still works on the target after it: a streamed turn answers (`JUNIPER`), a
long line wraps inside the panel, and the scripted exit reports `TURN_CLEAN` with
`&& echo ... || echo ...` -- which is how exit status has to be asked on the box, since
`%RC%` does not expand there.

**`tools/tty_typing.py` keeps the display half of it** (keystrokes are repainted; Backspace
is repainted), and it starts by proving its own measurement is not vacuous: if the terminal
is echoing, a typed character appears whether or not the program drew it, so an echoed 0x7F
in the output makes the check skip rather than pass.

## VIO was there the whole time: the session handle is 0 (measured 2026-10-23)

atui draws nothing useful at the machine's own screen. The reason on record was that VIO
does not work in a process the telnet server starts, and the reason for *that* was a bug of
mine. Two mistakes were stacked, each hiding the other:

1. **The probe passed 1 as the session handle.** `VioGetMode(&mode, 1)` answers 436
   (`ERROR_VIO_INVALID_HANDLE`) because 1 is not a handle; the word "selector" in the old
   documentation is a 16-bit guarded-segment leftover, not a hint. `0` is the default
   handle. The report even contained the contradiction: `KbdOpen(0)` and `MouOpen(0)`
   succeeded in the same run, and a sessionless process does not get a keyboard and a mouse.
2. **The client answered the terminal-type query with `pcansi`.** With that, this server
   sends no rendering of the session's screen at all. Declaring `ANSI` -- what Windows
   telnet does with `/t ansi`, which the user confirms works for VIO programs -- it does.

Both fixed, in a telnet session, from here:

| call | result |
| --- | --- |
| `VioGetMode` | rc=0, `rows=25 cols=80 color=4 fbType=1` |
| `VioGetBuf` | rc=0, logical buffer `0xbc5f0000`, 4000 bytes = 80x25 cells |
| `VioGetAnsi` | rc=0, session interprets escapes |
| `VioWrtCellStr` | rc=0 -- 17 characters at row 24, attribute 0x1E |
| `VioReadCellStr` | rc=0, reads back `ATUI-VIO-PROBE-OK` with attrs `1E 1E 1E ...` |
| `VioSetCurPos` | rc=0 |
| `KbdPeek` | rc=0 |

and the marker appears in the telnet window while it is held up, which is the part that
matters: the display path and the keyboard path both work over the connection, so the VIO
back end can be developed and verified from here and not only by a person in front of the
machine.

The recipe, since it is a good one to have:

    build.cmd link probe_vio.c pvio.exe
    pvio.exe                      # geometry, cursor, buffer, write/read/restore, keys
    pvio.exe --rowscan            # one row at a time (24, 23, 20, 15, 10, 5, 1, 0)
    pvio.exe --paint              # a strip of CP437 glyphs, held 6 s
    pvio.exe --keys               # what keys look like, for 30 s, typed from the client

`--rowscan` prints a mark to stdout at the instant of each write, so the raw log lines up
writes with whatever the server put on the wire. All eight rows produced an update:

    04:57:03.301 'M23 write (cursor was 15,0)\r\n\e[s\e[?7l\e[24;1H\e[0;1;37;44mROW23-PAINT\e[u'
    04:57:06.340 'M15 write (cursor was 17,0)\r\n\e[s\e[?7l\e[16;1H\e[0;1;37;44mROW15-PAINT\e[u'
    04:57:12.386 'M00 write (cursor was 21,0)\r\n\e[s\e[?7l\e[1;1H\e[0;1;37;44mROW00-PAINT\e[u'

Three things follow for the back end, and they are the reason to prefer VIO to the stream:

*   **The server diffs the session screen**, so it emits a positioned, attributed run per
    change. Repainting whole rows is nearly free on the wire: the restore writes in the
    same log show the server emitting the *previous* content of each row, and only that,
    including rows it had not been told about (`password:......` at row 5, `The active
    codepage for this session is 850.` at row 0). The repaint flood cannot happen in this
    design, rather than being fixed after the fact.
*   **Attributes arrive as colours.** VIO 0x1E becomes `ESC[0;1;33;44m` and 0x1F becomes
    `ESC[0;1;37;44m`: the high-intensity bit becomes `1`, and the low nibbles become the
    ordinary 3x/4x codes. That attribute byte is the byte tvision already uses.
*   **What is written can be read back**, cell for cell, from the other side of the world.
    The screen dump matched the operator's window line for line (the prompt, the build
    output, a directory listing), so reading the screen is equivalent to standing at it.

Two limits, both of them facts rather than problems to solve:

*   **The size belongs to the session and is settled at login.** `VioGetMode` answered
    80x25 for a client whose window was 100x40 at login and again for an 80x25 session
    resized to 100x40 while the program ran. So the driver asks once and never polls;
    `ATUI_COLS`/`ATUI_ROWS` stay as the override for the stream path.
*   **Some keys do not exist over a connection.** Arrows arrive as `0xE0` with scan
    `0x48`/`0x50`/`0x4D`/`0x4B`, Delete as `0xE0 0x53`, F1 as `0x00 0x3B` from `ESC O P`,
    Ctrl-T as `0x14` with shift state `0x0104`, and ordinary characters as themselves. But
    `ESC [ H`, `ESC [ F` and `ESC [ 11 ~` are not translated: the ESC is swallowed and
    `[`, `H`, `1`, `~` arrive as typed text. A lone ESC is `0x00 0x00`.

And one API detail that cost a build each: the write call is `VioWrtCellStr`, the 1.x name,
and these entry points take `USHORT` sizes (`VioGetBuf`, `VioReadCellStr`, `VioGetAnsi`),
while `VIOMODEINFO.row`/`.col` count rows and columns rather than naming the last index --
asking for row 25 of a 25-row screen answers 358, `ERROR_VIO_ROW`.

## The VIO back end, drawn on the box and watched from here (measured 2026-10-23)

`tvision/source/tvision/hardwvos2.cpp` asks `VioGetMode( &mode, 0 )` in its constructor and
draws with cells when a session answers. What that bought, measured over the bridge with
`--ttype ansi`, with `atui.exe` built from the same sources as everything else:

| | |
| --- | --- |
| first frame | menu bar, transcript with its scrollbar, separator, status line -- drawn |
| typing | `HELLO VIO` appears in the input row |
| submitting | `> reply with the single word JUNIPER` in the transcript, `[+] thinking`, then `JUNIPER` |
| idle wire | **0 bytes/s** (from 6,188 B/s before the repaint work; the flood is now impossible rather than avoided) |
| exit | the operator's screen comes back exactly: a marker echoed before the run was still on its row afterwards |
| geometry | `VioGetMode` said 80x25 for an 80x25 client *and* for a 100x40 client -- the session's size, settled at login |

The exit line is the one the escape driver could never manage. There is no alternate screen
here to ask for; there is a screen, and it is read at `setUpConsole` and written back at
`restoreConsole`, which is why a marker from before the run is proof rather than
appearance.

Three things learned while measuring it, each of which will mislead the next person:

*   **Ctrl-C does not exit this program, it cancels it.** Measured: the screen keeps what
    atui drew, the prompt resumes under it, and the box prints `The external process was
    cancelled by a Ctrl+Break or another process.` OS/2 aborts the console call the process
    is waiting in rather than delivering SIGINT, so neither the handler in
    `src/core/signals.cpp` nor `~THardwareInfo` runs. The scripted exit
    (`ATUI_QUIT_AFTER_MS`) and `SIGTERM` both take the clean path, so this is a gap in the
    Ctrl-C handling (`DosSetCtrlCHandler`), not in the save and restore.
*   **A message typed and a Return sent in the same burst do not submit; the Return sent on
    its own does.** Reproduced on both back ends, so it belongs to the input loop rather
    than to VIO. A person at a keyboard presses Return some milliseconds after typing, which
    is why nobody has seen it, and why `tui-test submit "text"` -- one write, one
    newline -- needs a second submit to send anything.
*   **Forcing the stream path (`ATUI_OS2_STREAM=1`) in a session that renders ANSI draws
    doubled:** the escapes reach the session's own ANSI interpretation (`VioGetAnsi`
    measures it on) and then the server's translation of the result, so the menu bar came
    out `A¢¢¢¢...`. The fallback is for a session with no VIO screen, and no session on this
    box is one.

`build.cmd tvone tvision\source\tvision\hardwvos2.cpp` then `atui`, `exe`: one library file
in about a minute and a half instead of 177 in four and a half. It exists because that loop
was run eleven times.

## The ASan configuration had been aborting before it got to the interesting failure

`ctest` in `build-asan` reported one failure and the run stopped at an AddressSanitizer
report, which reads as a single defect. It was two, and the second was the real one:

*   The test helper `feed()` in `tests/chat_request_test.cpp` handed `SseStream::feed` a
    fixed `chunk` length without clamping it to what was left, so
    `feed( "data: one\n\ndata: two\n\n", 4096 )` read 4096 bytes out of a 24-byte temporary.
    The framing code was never at fault; the test was walking off the end of its own input,
    and every framing test runs through that helper.
*   Behind it, `atui::core::String` had four defects, found by writing the repro the abort
    implied rather than by reading the report: the copy constructor copied the bytes and
    never wrote the terminator, so `c_str()` handed `printf` a block with no end
    (`heap-buffer-overflow`, and the reason the self-test failed once the abort moved out of
    the way); `operator=` set `data_` to zero before reusing it, losing the block on every
    assignment; the destructor and `ensure()` used `delete` on memory grown with
    `new char[]`; and `ensure()` reserved exactly what it was asked for while every writer
    in the file terminates at `data_[size_]` -- so `substr` of anything longer than the
    minimum capacity of 16 wrote one byte past the block, which the minimum capacity itself
    had been hiding for strings of the length the tests happened to use.

The lesson that is worth keeping is about the gate rather than the string class: **an ASan
abort is a bad place to stop reading, because the tests after it never ran.** The fix list
was empty until the first defect was removed, and the tests were extended to the case that
matters -- copies and substrings longer than `kMinCap`, which is where the off-by-one
actually appears -- so the next reader inherits the check rather than the accident.

Confirmed after the fixes: three configurations build and pass (`build`, `build-off`,
`build-asan`), `gate98.py` reports 0 diagnostics, `watcom-gaps.py` is unchanged at 28 hits
in 9 files, `cli_check.py` 11 cases, the pty tests (`tui_smoke`, `tui_liveness`,
`tty_typing`) pass against the live model, `tui_soak.py --turns 4` reports 0 kB growth, and
`leaks --atExit` on the self-test reports 0 leaked bytes. The OS/2 build was rebuilt and
re-run on the box after the change.

## The keyboard under VIO, measured by where the letters land (2026-10-23)

Reported from the box's own screen: menus unclickable, hotkeys unreliable, arrow navigation
unreliable, and "if you try to open any of the menu functions the program terminates". The
first three are one cause -- the driver read keys from conio, which gives a byte with no scan
code and no modifier state -- and the fourth turned out to be that cause as well.

Under VIO the driver asks the keyboard instead (`KbdPeek` for a waiting key, `KbdCharIn` to
take it), and each key arrives as one record with its scan code and modifier state. Measured
over the bridge, which is the only instrument here, by typing and looking at the result:

| test | expected | got |
| --- | --- | --- |
| `ABCDE` then Left then `X` | caret moves left one, `X` lands mid-word | `ABCXD` |
| then Right then `Q` | caret back at the end | `ABCDXEQ` |
| `ABCDE` then Backspace | one character gone | `ABCD` |
| Escape, then `x` | the letter `x`, and the program alive | `x` in the input line, alive |
| Escape, then `yz` | `yz` | `xyz` appended, alive |

The last two are the termination. The stream path reads an escape followed by a letter as
Alt+letter -- the only way to spell a hotkey over a cable that carries no Alt -- and Alt-X is
Quit. So Escape to dismiss something followed by a key was an exit, which is exactly "I opened
a menu and it terminated": a menu is where Escape gets pressed. That heuristic is now
confined to the stream path, where there is nothing else it can be, and it cannot fire at a
real keyboard, because the real one says `KBDSTF_ALT` when Alt is held.

Two things about the mapping were worth measuring rather than assuming:

*   `KBDSTF_*` and tvision's `controlKeyState` are different bit layouts (OS/2: shift 0x01,
    ctrl 0x04, alt 0x08; tvision on a flat build uses the Windows console values: alt 0x0002,
    ctrl 0x0008, shift 0x0010). They are mapped one bit at a time. Assigning one to the other
    turns Alt into Shift and every hotkey into a wrong key.
*   An extended key arrives as `chChar = 0xE0` with the real scan code beside it, and views
    compare against `0x4800` for Up -- so the 0xE0 is a marker and is dropped, not passed on
    as a character. `bld/vi/os2/biosos2.c` in the Open Watcom tree does the same.

Backspace needed one small correction: a client sends DEL (0x7F) and the session can hand that
through as the character, where the box's own keyboard answers 0x08 with scan 0x0E. Measured
before the correction: Backspace did nothing at all. After: `ABCD` from `ABCDE`.

**The mouse cannot be verified from here, and it is worth being exact about why.** The code is
written against `MouOpen`/`MouSetEventMask`/`MouGetNumQueEl`/`MouReadEventQue` as Open Watcom's
own OS/2 UI uses them -- including the quirk that a *release* is not an event and arrives as a
motion with no button bit -- but the only way to cause a mouse event over this bridge would be
to send the session a mouse report, and the server does not translate them: xterm's SGR
`\e[<0;3;25M` arrives at the session as the literal text `[<0;3;25M`, escape swallowed, the
same way `ESC[H` is. So the mouse needs a hand on the box, and that is stated here rather than
left to be discovered.

One build trap, since it produced a binary that silently was not the code under test:
`build.cmd tvone <file>` compiles into `obj\tv`, and `build.cmd exe` links `obj\tvision.lib` --
which is only re-grown from `obj\tv` by `build.cmd lib`. `tvone` then `exe` links the
*previous* driver and reports OK. The sequence is `tvone`, `lib`, `exe` (`build.cmd atui`
implies `lib`).

`build.cmd exe candidate.exe` now exists so a candidate can be linked and run while
`atui.exe` is loaded at a screen -- the linker cannot write an image that is running, and its
`Permission denied` reads like a compile error to anyone reading build.log from here.

## The second question in a session was never answered (measured 2026-10-24)

Reported from the box's own screen, with the menus and the mouse now working: submit a
prompt, see it appear in the transcript, and get no reply. It is not an OS/2 bug and not a
driver bug. The macOS build does it too:

| what was done | what happened |
| --- | --- |
| first prompt of a run | answered: `[+] thinking (762 chars)`, then the answer |
| screen gone quiet, second prompt | `(busy, try again)` |
| third prompt | `(busy, try again)` |

**The mechanism** is a fact about `core::Thread` that was documented and not acted on.
`running()` is true from `start()` until `join()` -- that is the whole of what the class
reports, and the join is what makes the task safe to destroy. `join()` was called in one
place, `~TApp()`. And `processMessage_()` refuses a prompt while `g_turnThread_.running()`,
which is the right thing to do while a turn is in flight. Put the three together and the
first answer of a session is also the last: a program whose model call finished a minute
ago reports itself busy forever.

**Why nothing saw it.** Every test stopped exactly where the bug starts:

| test | what it actually did | what it could not tell |
| --- | --- | --- |
| `tui_smoke.py` | one message, wait for its answer marker, pass | anything about a second turn, which is the bug |
| `tui_soak.py` | typed N messages, read the pty *into a void*, measured RSS and leaks | whether any message was submitted, or answered, or refused |
| `tui_liveness.py` | poked *during* a turn and required the busy line | the same poke after a turn, where busy is the failure |

The soak is the sharper lesson: it has been reporting "ten turns, flat memory" for weeks,
and its baseline in this file said "each answered" -- a claim the script was not
instrumented to make. Memory measured over turns that may not have been turns.

**The fix** is `retireTurnThread_()` in `tui/app.cpp`, called from the pump every tick and
once more in `processMessage_()` before the busy check, so a prompt arriving between the
answer and the next tick is not refused either. It joins only when `ChatTurn::busy()` is
false, and that guard is the whole care in the function: joining a *running* turn would
leave `running()` false with the worker still stepping it, and the pump -- which drives
the turn on the UI stack whenever no thread is running it -- would then drive the same
HTTP stream from two stacks. Two owners of one stream is a much worse bug than the one
being fixed.

**The tests now fail on it,** which is worth more than the fix. `tui_smoke.py` asks twice
(`4021+4021` → `8042`, then `4573+4573` → `9146`; neither marker appears in its question,
and the question is echoed to the transcript so a marker in it would be worthless), and
`(busy, try again)` anywhere on screen is a failure with the reason named. The soak checks
each turn for having happened -- the token it typed must appear on screen, since typed is
not submitted -- and treats the busy line as a hard failure.

Verified by putting the bug back: with `retireTurnThread_()` made to return immediately,

    turn 1 answered (8042) at 9.9s
    SMOKE FAIL: the app called itself busy.  A turn that has finished has
    to have its thread taken back, or every prompt after it is refused.

and with the fix, three prompts in one run were answered in sequence (CARBON, SILICON,
OXYGEN, no busy rows), the two-turn smoke passed (`turn 1 at 9.7s`, `turn 2 at 18.5s`),
and `tui_soak.py --turns 4` reported 16 kB growth and no unreachable memory.

And on the box itself, which is where it was reported -- `candidate2.exe` over the bridge,
three prompts in one run, each verified to have reached the transcript before waiting:

    > reply with only the word WALNUT        [+] thinking (120 chars)   WALNUT
    > reply with only the word CEDAR         [+] thinking (52 chars)    CEDAR
    > reply with only the word DOGWOOD                                  DOGWOOD

No `(busy, try again)` anywhere. Two harness lessons from getting that measurement, both
of which produced a false "no answer" first: over this bridge an Enter arriving among typed
characters can be swallowed, so a test has to confirm its own message was submitted before
it blames the app for not answering it; and `tui-test key press` takes a variadic list of
key names, so a trailing `--session` is read as a key and the keystroke goes to another
session entirely -- `TUI_TEST_SESSION` in the environment is the form that cannot be
misread.

Two small harness things from the same investigation. `tui-test submit 'text'` -- the text
and the Enter in one burst -- does not reliably submit over a link this slow, and one
message in three sat in the input line unseen; an explicit `key press Return` is what the
soak's typing now does too, after a gap. And the soak's own exit path crashed with
`ProcessLookupError` killing a process group that had already left: `poll()` reports what
it has reaped, not what has exited, so the `killpg` needs the same `OSError` guard every
other tool here already had.

## The response area flashed once for every character of an answer (measured 2026-10-24)

Reported from the box's own screen, one report after the menus and the second-prompt fix
had landed: "the response area is being cleared and redrawn every time a new character is
added". It is not the transcript redrawing too often -- it is what a redraw *looks* like
when the two halves of it reach the screen separately.

A view cannot know what is underneath it, so `TView::draw()` fills its rows with their
background and writes the text over the fill. That is correct view code. The driver was
sending both halves as they were handed over: the shadow buffer made each write cheap, but
cheap or not, the screen saw the blank row and then the text row, and an answer arriving
token by token therefore flashed the whole area once per token. Nothing about this is
visible in a byte count on its own, which is why the earlier "0 B/s idle" measurement said
nothing about it: at idle nothing is redrawn, and the flicker only exists while something
is.

The driver now coalesces. `screenWrite()` records what each cell is meant to become, and
`flushScreen()` -- called from `waitForEvents()`, once per turn of the event loop, before
it blocks -- sends the difference between the last frame and this one. A cell written twice
in one frame is sent once, with the value it ended on, and the fill that the text covers up
never reaches the screen at all. That is the same arrangement `source/platform/hardware.cpp`
has always had on the platforms with a modern driver: "flush the screen once for every time
all events have been processed, only when blocking for events."

Measured by asking for the same long answer twice, same endpoint, same session size, and
counting what the bridge put on the wire (the VIO session translates every cell write into
escapes, so the stream is a faithful record of what the screen was handed):

| one streamed answer | before | after |
| --- | --- | --- |
| bytes on the wire | 243,380 | 165,944 |
| VIO write calls | 7,858 | 4,556 |
| writes whose payload was only blanks (15 cells or more) | **321** | **25** |
| idle screen | 0 B/s | 0 B/s |

321 blank fills of a response area is the flicker, and it is 25 of them now -- those 25 are
real, rows that genuinely lose their text. The 6.9 kB/s that remains is mostly legitimate
content, and the largest single piece of it is the `[+] thinking (N chars)` row: its
character count changes with every token, so a 50-cell row is rewritten every time the
answer grows by one word. Trimming that is the obvious next saving; it is not the flicker.

Verified unchanged, because a driver that defers output can also withhold it: the answer
arrives, typed text appears, Backspace repaints, Escape leaves the program running, and
`ATUI_QUIT_AFTER_MS` still exits by itself with the shell's screen put back the way
`VioReadCellStr` had saved it. The idle 0 B/s is the check that the dirty map is not being
flushed wastefully; the blank-write count is the check that it is being flushed usefully.

One measurement note, since it cost a detour: the bridge's raw log writes escapes as the
two characters `\` and `e`, not as byte 0x1B, so counting `\x1b` in it finds nothing and
looks exactly like a driver that has stopped drawing.

## A command that used the terminal left its mark on it (measured 2026-10-24)

Reported at the box's own screen, in a session larger than 80x25: "when a security prompt
appears it causes the UI to be corrupted. The menu at the top disappears and also issues are
caused at the very bottom of the ui." What reproduces from here -- host, 80x25, no OS/2
involved -- is the mechanism underneath it, and it reproduces every time:

    ./build/atui --ask "Use run_command to run exactly this shell command: echo STRAYROW > /dev/tty"

Allow it, and the input row is left holding the child's output:

    24  STRAYROW

atui captures the command's stdout and stderr, and that is exactly the problem: a program
that wants the keyboard does not use them. `echo > /dev/tty` writes where it pleases, and
`sudo` does it without being asked -- its password prompt appeared on the input row after a
permitted `sudo ls`, same as the echo. Nothing in the driver saw those bytes. The shadow
still says that row is the blank atui drew for it, so every repaint after it agrees with
the shadow and sends nothing, and the row is wrong for the rest of the session. Under VIO
the rows with no reason to ever be drawn again are the menu bar and the last row of the
screen, which is the damage as reported.

Controlled A/B: same command, same terminal, the two builds differing only in the repaint.

| after allowing `echo STRAYROW > /dev/tty` | without the repaint | with it |
| --- | --- | --- |
| row 24 | `STRAYROW`, and it stays | blank |

The repair is `THardwareInfo::redrawScreen()` -- put the whole screen back, whether or not
the driver believes it changed. `repaintScreen_()` in the app draws the desktop, the menu
bar and the status line and then calls it, and it runs at three moments: as the confirmation
dialog goes up, as it comes down, and once after a command has finished
(`atui::tools::takeTerminalTouched()`, which the pump takes on the next tick). One screenful
of cells -- about 2 kB at 80x25, more in a big session -- at transitions a person is
involved in, not from the frame loop.

Marking *before* starting the child was tried first and measured wrong: the repaint then
lands a tick after the spawn and a tick before `sudo` writes its prompt, which repairs a
screen that has not been broken yet and leaves the damage that follows. The mark is made
when the child is done, so everything it wrote is behind the repaint.

What this does not settle is the geometry in the report. A telnet client cannot see past
the box's 80x25 session, so the prompt's layout at the box's real session size has never
been seen from here. The prompt now writes its own arithmetic to the debug log
(`ATUI_TURN_DEBUG=1 ... 2> dbg.log` gives `dlgscreen`, `dlgdesk`, `dlgbox` rows), so a run
at the console and one `get dbg.log` says what the screen and the box were.

## A streamed answer cost its own length, twenty times a second (measured 2026-10-24)

Second thing in the same report: "high cpu utilization occurs as the size of the response
grows". Neither the pump nor the driver was at fault -- the tick kept its 50 ms cadence
(2900 ticks in 150 s on the box) and no tick handler went over 100 ms. What grows is
*one layout of a block*: the block is folded, rendered as markdown and re-wrapped whole,
and while an answer streams, that block is the whole answer so far. Twenty of those a
second is the answer's length multiplied by its duration.

Measured on a modern host, at roughly 13 ns a byte per layout: 0.09 ms at 512 bytes,
0.81 ms at 32 kB, and one answer streamed to 32 kB -- rendering the prefix each time a
piece arrives -- 263 ms of CPU. The `foldForTerminal` of the whole prefix turned out to be
nothing (under 0.01 ms); it is the render.

So a block that is still being written is laid out less often. The chunks keep
accumulating in the block meanwhile, the layout catches up on a later tick, and anything
that *is* the state a person reads -- the block closing, a tool's result, a click that
expands one -- lays out when it happens. To measure it, the endpoint has to be a machine:
a live model answers two runs with two different lengths, which measures nothing.

    python3 tools/fake_stream.py --port 8799 --words 2400 --chunk 6 --delay 0.01

A first version held the interval fixed at 120 ms, which is eight repaints a second:

| one streamed answer from that endpoint | before | 8 a second |
| --- | --- | --- |
| layouts | 575 | 193 |
| CPU for the run | 4.46 s | 2.36 s |
| idle session, 100 s | 5 layouts, 0 B out | unchanged |

That was measured on a machine where a layout of a 32 kB answer costs 0.8 ms. The box
answered with its own conditions and its own numbers -- "asked 'tell me about the empire
state building', set the thinking section to be visible. Cpu utilization climbed to 50% as
it reached the end of thinking portion. cpu utilization dropped and then started rising
finally to 90% as it completed the response" -- and its log said why the fixed interval was
the wrong shape of answer: 1007 layouts in 2756 ticks, exactly eight a second, so the
throttle *was* working, ending at 147 rows of transcript. 147 rows at 90% of the machine is
about 120 ms a layout there. Eight a second is the whole box, at any interval that is a
number of milliseconds.

So the interval is now four times what the last layout cost, with 120 ms as its floor and a
second as its ceiling, and each layout logs what it cost (`layout <ms> <rows>`), which is
what turns the next report from a machine into a curve. A quarter of the cpu on repainting
however big the document gets; never slower than one repaint a second. Simulated here by
adding 120 ms to each layout, same fake endpoint and so the same stream for both:

| one streamed answer, 120 ms a layout | fixed 120 ms | cost-aware |
| --- | --- | --- |
| layouts | 201 | 60 |
| CPU for the run | 2.45 s | 1.48 s |

and when layouts are cheap the two are identical (193 layouts each), which is the point:
adaptation that costs nothing on a fast machine is the kind worth having.

Before pacing was believed, the alternative explanation was checked: that some shape of
markdown makes the renderer quadratic, so that a long line -- a table, a fence, an
unmatched `*` -- costs much more than its bytes. It does not. Ten shapes, same byte
count, on a modern host:

| shape (16 kB each) | ms per render |
| --- | --- |
| 80-column prose | 0.70 |
| one line of 16 kB | 0.40 |
| inline emphasis | 0.61 |
| emphasis that never closes | 0.65 |
| a real table | 1.06 |
| a code fence | 0.95 |
| reference links | 0.40 |
| brackets that are not links | 0.48 |
| a list | 0.48 |
| headings | 0.39 |

Everything is in the band of 0.02-0.06 ms per kB, tables and fences at the expensive end.
So the box's 120 ms for 147 rows is the machine -- an unoptimised Watcom build (`-od`),
its old standard library, its malloc -- and not a hidden square. That is worth writing
down because the tempting conclusion from "90% cpu" is that something is algorithmically
wrong, and here the answer is only that re-rendering the whole answer costs what it costs.

That a deferred layout can lose a frame is the risk of the change, so it is checked: with
the fake endpoint the answer's last words and its last `Section` heading are on screen when
the stream ends, `tools/tui_smoke.py` answers both of its questions, and `tools/tui_soak.py`
runs ten turns with no busy row and a clean exit.

Four things about the harness cost an hour each and are worth writing down:

* `~/.atui.ini` exists on this machine, and a config file that exists replaces the store,
  so `ATUI_BASE_URL` pointing at a fake endpoint is *ignored* unless `ATUI_CONFIG` names a
  file that does not exist. The symptom is a test that passes by talking to the real model.
* A fresh `cmake -S <copy> -B <copy>/build` configures `ATUI_HAVE_NETWORK=OFF`, so the
  control build of an A/B quietly has no agent and never sends a request. Both sides of a
  comparison need the same defines, and the way to notice is that the control's log has no
  `ask` line in it.
* The fake endpoint has to be a `ThreadingHTTPServer`: atui leaves its `/models` connection
  open, and a single-threaded server is still sitting in that request when the `POST`
  arrives. The symptom is a run with ticks and no answer.
* A `build` over the bridge that is abandoned does not stop the target: the box keeps
  working through the commands that were sent, so three timed-out attempts become three
  queued builds and every measurement after that is someone else's log. `atui-remote` says
  so -- "the log that came back belongs to build , not this one" -- and the answer is to
  let the box go quiet, not to send more.

## Two ways the build channel lied about a build that was fine (measured 2026-10-25)

Three hours went on the box today for builds that had succeeded. Both faults were in the
channel between the host and `build.cmd`, and both looked exactly like a target that was
still busy, which is the one diagnosis that costs an hour each time because the correct
advice is to wait.

* **The nonce was read from a fixed argument position.** `tools/atui-remote` puts a four
  hex digit nonce on every build and refuses a log that does not carry it -- the box has
  one command processor and one input queue, so a command sent an hour ago can finish
  during a later visit and be taken for that visit's verdict. The batch echoed `%4`,
  which is the nonce only for the modes that take two arguments: `atui` and `exe` got it
  somewhere else, so the log came back with `ATUI-BUILD-ID=` empty, the host read an
  empty id as "somebody else's build", and waited out its deadline. Twice. The id is
  passed in the environment now (`ATUI_BUILD_ID`, cleared again by the batch after it has
  been echoed so a later run cannot inherit it), and the host treats an empty id as
  *unverifiable* -- say so and return -- rather than as a reason to keep waiting.
* **OS/2's command processor has no substring expansion.** The obvious repair, scanning
  the arguments for the last one and testing its length with `%VAR:~4%`, does nothing at
  all here: that syntax is an NT cmd.exe feature, and where the expansion is not
  understood the text stays literal, so the test always failed and the id stayed empty.
  A batch file on this target can move along its arguments with `shift` and compare whole
  strings; that is the vocabulary. Write the protocol so it needs nothing more.

What the same day's builds actually did: 47 files, no warnings, `ATUI-BUILD-RC=0`, and an
executable of 1,405,091 bytes sitting in `D:\atui` while the host insisted nothing had
finished. The lesson is not to distrust the box; it is that a channel which cannot tell
"not yet" from "not mine" from "not supported" will eventually report all three as the
first.

## Profiling the box: why wsample could not, and what prof.c found (measured 2026-10-26)

The open question was where a streamed answer's CPU goes: the taskbar monitor near the box's
own screen reads roughly 50% during a turn, while the app's own per-second instrument
(`pumpsec`) says the UI pump does 20–70 ms of work per second — 2–7%. Most of the machine
was being spent outside anything the app could time. Open Watcom ships a sampler, `wsample`,
built on the same `DosDebug` trap as everything else; the plan was to use it. It cannot be
used at all on a multithreaded program, and each of the three walls it hit belongs to
someone who will hit them again:

1. **Any first-chance exception kills the child.** `sampos22.c`'s main loop answers
   `DBG_N_Exception` with a message and `DBG_C_Term` — a full stop. A multithreaded OS/2
   program raises first-chance exceptions routinely: the Watcom C runtime opens with a
   software-fault notification (the banner handshake, number `0x60068`, meant for the
   debugger, handled by the startup library `stubl.lib`), and a thread's stack commit
   raises another. Measured: candidate7 under wsample, "CPU exception reported" ten
   milliseconds into the worker thread's start, no trace file, the session wedged.
2. **Terminating a debuggee that died mid-something hangs the termination**, behind a
   teardown timeout of about ten minutes (measured twice, both exactly ten-ish minutes,
   wsample and prof alike). What fixes it: never send `DBG_C_Term` to a child that has
   already produced `ProcTerm`, and give the sampler a **sampling budget** — `-b<ms>`,
   after which the sleeper thread stops issuing stops and the child lives out its remain-
   ing time unsampled and dies in peace. With a `prof`-under-`ATUI_QUIT_AFTER_MS` run,
   budget = quit-after − 2000. (A second, smaller hang of the same family: the sleeper's
   `DosDebug(Stop)` after `ProcTerm` was consumed. `gDone` before everything, and the
   exit is `DosExit(EXIT_PROCESS)`, the one way to leave that cannot wait on a thread.)
3. **`DosExecPgm`'s argument block is not an argv array.** It is the program path, one
   NUL, and then the command tail as ONE raw string (sampos22.c's `LoadProg` builds
   exactly that). A NUL-delimited argv block "works" for single-word arguments and
   silently truncates everything after the first: `--ask "tell me about…"` arrived as
   `--ask` alone, and the whole profiled run was atui printing its usage and exiting.
   Join with spaces, re-quote what contains them.

The exception policy that works for a passive observer, taken from the shape of Open
Watcom's own debugger backend (`bld/trap/lcl/os2v2/c/os2v2acc.c`): every wait after the
first is `DBG_C_Continue` carrying a disposition; first chance answers `CONTINUE_SEARCH`
(never report — reporting bypasses the program's handler chain, and its chain is where
the banner fault gets eaten); LAST chance answers `CONTINUE_SEARCH` too — that is the
hand-off to the program's chain for its final word, and killing there, as a first draft
did, kills every Watcom program at its own startup notification. Breakpoints and single
steps (debugger-directed) and the whole `0x600xxxxx` software-fault band get
`CONTINUE_EXECUTION` — swallowed. A program never dies from the profiler; if it dies,
`ProcTerm` says so. And a link-side hygiene fix that falls out of all this: **link
`stubl.lib`** (every OW makefile does; `:link` and `:exe` now do) so the runtime's
opening notification has a handler of the program's own.

So: `tools/os2/prof.c`, one file, builds with `build.cmd link prof.c prof.exe`. It traces
plain text — `SAMPLE <tid> <eip-hex>` plus module loads, object-table scans, thread events,
exceptions — flushed every 64 lines so a crash leaves what it reached. Before believing it,
point it at a known shape: `probe_busy.c` spins four seconds, or sleeps, or both. The trace
says exactly that — spin samples inside the image, sleep samples parked at one kernel
address (`0xe3e1` is where `DosSleep` waits; it is the calibration mark for "blocked"),
percentages matching the budget arithmetic. And it caught the `--ask` truncation bug, above,
by showing a 95-second run with one sample.

```
build.cmd link prof.c prof.exe
build.cmd link probe_busy.c probe_busy.exe        # calibration: spin, sleep, both
prof.exe -r20 -b3000 busy.trc probe_busy.exe both
prof.exe -r25 -b88000 turn.trc candidate8.exe --ask "tell me about something"
```

`tools/wsample_report.py` reads either format — `--smp` for wsample's binary (it still
works when wsample works) or `--trc` for prof's text, resolving through the program's own
wlink map. It finds the code's linear base by asking the samples which object base puts
most of them inside the map's code segment — the loader's order is not the map's order
(candidate7's code landed at `0x20000` behind a stub object at `0x10000`; probe_busy's at
`0x10000`).

What the first honest profiles said. **Idle atui: 98.7% `DosSleep`, no exceptions, user
CPU zero to the resolution of the sampling.** **A streamed turn over the bridge: 90% of
the UI thread parked in `DosSleep`, 8% in user code — and that 8% is almost entirely
`__AccessSemaphore`/`__CloseSemaphore`, the C runtime's global mutex around the heap and
stdio, taken for every little allocation and every log line; the worker thread is 96%
waiting inside one address above the image (the TCP/IP stack's receive wait) and 4% user.**
Neither thread is anywhere near a 50%. The drawing itself — `render`, `TView::writeStr`,
`clearScreen` — is a handful of samples. What is not visible to an in-process sampler is
whatever the kernel and the session do *for* the process between its syscalls — and the
50% reading belongs to the local screen, where drawing goes through VIO and the PM, not
over the pipe. The instrument for that last step is the same command at the local screen,
`prof.exe -r25 -b88000 local.trc candidate8.exe --ask "..."`, which draws where the user
can see it and writes the trace beside it.

## The local screen paid per row, so the answer stopped paying per length (measured 2026-10-27)

The user's eyes were right twice: idle costs nothing, and CPU climbs with the size of the
response area. The local-screen trace (`prof.exe -r25 -b88000 local.trc`, candidate7 at the
box's own screen, streamed answer over the bridge) said where. Of the UI thread's life:
about 70% `DosSleep` (`0xe3e1`), about 14% at **`0x476e` — a kernel-shared address that
appears in no other trace** — not idle, not the bridge run, not the calibration probe.
It is the display path: what VIO costs when there is a real console to write. The clib
lock pair again ate about 10%, actual atui/tvision code about 1-2%, and the quartiles
showed both the display address and the in-image samples growing mid-stream (image
samples 27 → 76 → 98 across the answer) before falling when the stream ended. The taskbar
counts what the session does *for* the process on top of that — PM mirroring the screen,
the stack's interrupt work — which is how 15+10 turns into a reading around 50.

Cost-per-frame scaled with the area because a layout of the streaming block was still a
render of the whole answer so far — the cost-aware interval had kept the *duty* bounded
but not the size of each payment, and the box was making eight payments a second on a
document that only grew. The fix is to stop rendering the part of the answer that can
no longer change. The text is append-only, and for *this* renderer a prefix ending just
before a non-blank column-0 line that follows a blank line is final: paragraphs flush at
blank lines, quotes need their marker on every line, tables need adjacent rows, list
items carry literal markers, and no code fence is open there — so the prefix renders once
into cached rows and every pump re-renders only the tail, the current paragraph. The one
document-global construct is a link definition (`[label]: url`), which text *above* it may
reference; a document that shows one is marked dead and settles nothing, which is the old
behavior exactly. The cache keys on block and width; a resize rebuilds, an unclosed fence
freezes the boundary instead of guessing through it, and the settled rows can stay in
`lines_` across rebuilds instead of being recopied (the `keepRows` path in `relayout()`).

`SettleScan` lives in `tui/markdown.{h,cpp}` and is tested where render is tested, one way
only: differentially. Feeding a document a byte — then 3, 7, 64 bytes — at a time and
rendering each settled region separately must produce exactly what rendering the whole
produces, across seventeen documents that walk every construct the settle rule claims to
survive: loose lists, nested indentation, quotes without lazy continuation, a fence with
blank lines and look-alike markdown inside, a tilde fence holding a backtick line, tables,
CRLF line endings, footnote definitions, and death on a link definition.

The view's half — the row bookkeeping — cannot be tested without a terminal, so it is
proven against itself at a pty: same fixed stream (now `fake_stream.py --raw doc.md`),
two builds (the settle one and a worktree of HEAD before it), and the transcript's final
row count from the `layout a= b=` debug line must match. It does: 60 rows both, monotonic
both, LF and CRLF documents, repeated runs.

    python3 tools/fake_stream.py --port 8799 --raw /tmp/atdiff_doc.md --chunk 9 --delay 0.02 &
    python3 tools/transcript_diff.py ./build/atui 8799 ENDTOKEN-9137
    python3 tools/transcript_diff.py /tmp/atui-base/build/atui 8799 ENDTOKEN-9137

Two harness facts fell out: **stderr on the pty swallows the debug lines** — the child's
stderr has to be a file, and the file's growth is what says "a layout just happened"; and
a `&`-backgrounded fake server dies with the tool call that started it (SIGHUP), which
reads to the naive harness as "the stream ended after 13 rows" — the instrumented server
now says `stream complete` or `stream aborted at <n>` so the two are never confused again.

## The kernel still drew the screen; now it gets to scroll it instead (measured 2026-10-27)

The settled-prefix layout (candidate8) did what it was built to do, and the taskbar
said so — about 35% during a streamed answer, down from about 50%. But
`local2.trc` showed the ledger had moved rather than shrunk:

| tid 1 (UI thread) | `local.trc` | `local2.trc` |
|---|---|---|
| application code, clib, semaphores | 14.9% | 1.4% |
| kernel display path (trace address `0x476e`) | 17.1% | **43.4%** |
| `DosSleep` | 66.7% | 48.1% |

Why *bigger*: layouts are now nearly free, so the cost-aware interval sits at its
120 ms floor again — and while an answer follows, every frame legitimately changes
every visible row, because the text has shifted. The flush's cell shadow cannot skip
cells that genuinely moved; it sends about 25 `VioWrtCellStr` calls per frame. On the
local screen the call, not the bytes, is what costs — every write is carried through
the Presentation Manager machinery that mirrors the session. Four frames' worth of
rows per second times 25 calls is the 43%. (The profiler inflates the picture —
suspend/read/resume every 25 ms is itself expensive — so the taskbar is the number
to believe; the trace is for attribution.)

The fix is the one every terminal emulator learned decades ago, put at the flush:
the driver keeps the frame the screen holds, and a frame that is that frame shifted
up by k rows goes out as **one `VioScrollUp` plus the k new rows** — five calls
where twenty-five were going out. The recognizer is narrow on purpose (window rows
must each equal the previous frame's row k below, tried from the first few dirty
rows; the exposed rows are marked dirty in full and written from the shadow, so the
screen ends holding the shadow whatever the search decided). Non-shift frames take
the ordinary path untouched.

The other half answers "what about a machine slower than this P4": the driver times
every flush, and `streamIntervalMs_()` gives the display's milliseconds the same
weight as the layout's — interval = 4 × (layout + flush), still bounded to
[120 ms, 1 s]. A box that pays tens of milliseconds to *draw* a frame stops being
asked to draw eight a second, with no table of machine speeds anywhere. The
once-a-second debug line gained `vio a=<write calls>/b=<scrolls>` so the shortcut
is visible in a run's own log.

Measuring the before/after of the display share (the shortcut is opt-in as
this is written — see the retraction below — so `set ATUI_VIOSCROLL=1`
first, or the run measures the ordinary path):

    prof.exe -r25 -b88000 local3.trc atui.exe --ask "tell me about the empire state building"

    python3 tools/wsample_report.py --trc local3.trc --map atui.map

and compare `0x476e` against the 43.4% of `local2.trc`.

One operational lesson the box handed over the same day: its telnet server can be
left holding sessions it never gives back — after an abandoned command with a stuck
child, new connections were accepted, showed the banner, and never honored a login;
FTP stayed healthy. `curl stop telnet` + `curl start telnet` at the box's own console
clears it. While it was jammed, the build rode around it: code over FTP (the sync
channel is pure FTP), and `d:\atui\mk9.cmd` — a wrapper that runs the whole
tvone/lib/atui/exe sequence at the box's own command window and leaves the verdicts
in `mk9.done`, which the host reads back over FTP.

### Retraction first: candidate9 hung the box on its first scroll (2026-10-27)

The first streamed answer that reached the bottom of the screen — the first
scroll — froze the machine with candidate9. The process could not be killed;
only a reboot answered. So the section above describes a fix that is *right
about the cost* and, as shipped in candidate9, **wrong about this kernel**.

The call matched FTE's editor in every shape the headers can express — seven
parameters, value-form (Watcom's own `VioScrollUp` prototype in `h\os21x\bsesub.h`
agrees), sane rectangle — with two habits FTE does not have:

1. **candidate9 passed NULL for the attribute fill.** FTE always passes a
   pointer to a cell (`~/code/fte/src/con_os2.cpp`, `ConScroll`). If eCS's
   VIO server reads `*pAttr` without checking, that is a kernel-mode read of
   address 0 — precisely a fault you cannot `/kill` your way out of.
2. candidate9 wrote the exposed rows with `VioWrtCellStr` immediately after
   the asynchronous scroll. FTE does the same, but "the same" is exactly the
   thing a probe may prove and a candidate build may not.

One does not debug a kernel by pointing candidates at it and standing by.
The way back is incremental and disposable:

- **candidate10** carries the whole idea *behind a switch*: the shortcut is
  off unless `ATUI_VIOSCROLL=1`, and when on it passes the attribute in
  FTE's cell-pointer shape. Without the variable it behaves like candidate8
  plus flush-cost pacing, which is safe. candidate9.exe was deleted from
  `D:\atui` when the shipping name went back to plain `atui.exe` — it hangs
  the box, so the same warning stands for any backup that holds it.
- **`pscroll.exe`** (`tools/os2/probe_scroll.cpp`, build with
  `build.cmd link probe_scroll.cpp pscroll.exe`) tests each call shape alone
  at the box's own screen, logging every step to `pscroll.log` *before*
  making the call — a hard lock survives the reboot in that log. Variants,
  in the order worth trying:

      pscroll a   candidate9's call exactly: full screen, 3 lines, NULL attr
      pscroll b   same, attr -> cell (FTE's) -- the fix if `a` hangs
      pscroll c   inner rectangle, attr -> cell
      pscroll d   full screen, 1 line, NULL attr
      pscroll e   a, plus writing the exposed rows right after -- the flush sequence
      pscroll m   e, plus the app's mouse polling around the scroll

  Five iterations each; clean exit means that shape is innocent. Whatever
  `a`–`e` decide, the flush-cost pacing (timed flush, adaptive interval)
  stays — that half was never in question and it is what a slower machine
  needs on its own.

Postscript, measured the same day: candidate10 — the flush-cost pacing with
the scroll shortcut off — holds the taskbar at a **steady 22%** during a
streamed answer at the box's own screen, against the ~35% candidate9 showed
and the ~50% before any of this. Which is the pacing doing exactly its job:
the P4's flushes cost enough milliseconds that the interval stretches and
the screen repaints less often, and the kernel stops being asked to mirror
the world eight times a second. The `VioScrollUp` fast path is expected to
cut the per-frame call count further on top of this — once `pscroll` has
proven which call shapes this kernel tolerates, per the section above.

## Asking the PM toolchain without touching the screen (measured 2026-10-27)

The PM version stands or falls on whether Watcom 1.9 can compile and link a
PM program on the box at all.  `tools/os2/pmhello.{cpp,cmd}` ask that in one
pass — window class, `WinCreateWindow`, paint, keyboard, clean quit — and
they answered, on the box, first try once the three name traps below were
out of the way:

  * the message queue is **`WinCreateMsgQueue`/`WinDestroyMsgQueue`** — the
    Warp-era `WinOpen/CloseMessageQueue` spellings are not declared in these
    headers, and eFTE's working code (`g_pm.cpp:3988`) confirms the 1.x
    names are what compiles under this toolchain;
  * **no `MPVOID`** (a later nicety) — window procedures take `MPARAM`;
  * **`RGB(r,g,b)` is a struct type in `pmgpi.h`, not the macro** — and
    Watcom prototypes `WinFillRect(HPS, PRECTL, LONG)`, so palette
    constants (`CLR_BLUE`, `CLR_YELLOW`) are the portable call.

`os2386.lib` turned out to carry the `Win*` and `Gpi*` imports itself (its
build in the Watcom tree lists `pmwin.lbc`/`pmgpi.lbc`), so the link recipe
is the VIO one with a single word changed — `system os2v2_pm` — and no
import library added.  The `stubl.lib`/`stublp.lib` lines in the first
recipes were noise: this distribution has neither, and neither is wanted;
the map shows imports from exactly `DOSCALLS`, `NLS`, `PMGPI`, `PMWIN`.

**The rule this section exists for: never start a PM executable from a
telnet session.**  A PM program with no screen grabs the session and hangs
it; retried attempts pile up until the box needs a reboot — that is exactly
what happened the evening this probe was written.  `pmhello.cmd` now only
compiles and links and says so in its output.  `pmhello.exe` is started by
hand at the box's own display; it paints a blue window with two lines of
text, closes on `q` or Esc, and appends each milestone to
`pmhello.run.txt`, which can then be fetched over FTP — so even the paint
cycle is confirmable from here without touching the console again.

### Frame, not void: what the first PM window run taught (2026-10-27)

The probe's first life was a frameless `WinCreateWindow` off `HWND_DESKTOP`.
At the box it painted — `paint ok` in the log — but never received a single
`WM_CHAR`: a frameless top-level window is never given focus, so there was
no way to quit it short of killing the process.  The cure is the toolkit
template's own recipe (`~/code/TOOLKIT/samples/pm/template/main.c` — the
canonical PM boilerplate, worth more than any guessing at styles):
`fl = FCF_STANDARD` + `WinCreateStdWindow(..., WS_VISIBLE, &fl, class,
title, WS_VISIBLE, 0, 0, &hwndClient)`, class registered
`CS_SIZEREDRAW | CS_CLIPCHILDREN`.  The frame receives activation and hands
focus to the client, so keys arrive; its sysmenu closes it, and WM_QUIT on
client WM_DESTROY is the backstop.

(While at it: `WS_SIZEBOX`/`WS_NONE` are Win32 spellings, absent from the
Watcom OS/2 headers — another reason to copy the toolkit rather than
remember Windows.)

### PM probe: green, and the resource lesson is the whole lesson (2026-10-28)

`pmhello.exe` ran at the box's display and behaved: framed window (icon,
Options→Exit menu, F3/q/Esc close paths), and `pmhello.run.txt` shows the
full cycle —

    std window created / window shown / paint ok / close -> quit / loop exited / done

— a clean shutdown with no kill needed.  The three facts that got there,
each worth more than a page of design notes:

  1. **A Watcom `system os2v2_pm` image has no resource segment until RC
     appends one**, and `WinCreateStdWindow` with frame controls fails
     without it: `PMERR_RESOURCE_NOT_FOUND` (`WinGetLastError` said
     0x8100a).  Both references append after the link — toolkit maks
     (`rc -r ftepm.rc`), Watcom's own `bld/wv/os2/pmtest`
     (`rc -p -x hello.res hello.exe`).  The probe now does
     `rc -n -p pmhello.rc pmhello.exe` with the box's Warp 4 toolkit RC
     (`D:\IBMDev\DCOS2012003\TOOLKITS\WARPTLKT\TOOLKIT\BIN\RC.EXE`), and
     the four resource objects (icon/menu/accel/strings, id 256) land in
     the LE image exactly as the toolkit sample writes them.
  2. **The frame is what makes the keyboard work**: a frameless top-level
     window never receives focus, so WM_CHAR never arrives — the frame
     (`FCF_STANDARD & ~FCF_SHELLPOSITION`, the stdwnd sample's exact
     recipe) does the activation and focus forwarding.
  3. **`WinGetErrorInfo` belongs in every PM error path**: the numeric code
     pointed at "resource", the unpacked text names which one.  The probe's
     `plogerr` carries the unpack (offset-array dance from `hello.c`'s
     `AbortHello`).

Toolchain settled: `wpp386 @defs.rsp` + `INCL_WIN/INCL_GPI` compiles PM
code; `wlink system os2v2_pm` + `os2386.lib` links it (no stubs exist or
are needed; Win*/Gpi* imports come from that one lib); `rc -n -p` resources
it.  This trio is now the pattern for `atuipm` — the PM build of atui — and
`hardwspm.cpp` starts from this probe's skeleton: same hab/hmq/StdWindow/
WinSetWindowPos birth, same WM_QUIT death, `SHORT1FROMMP(mp2)`/
`CHAR4FROMMP(mp1)` key decoding feeding the VIO scan-code table, and a
WM_PAINT that paints the cell shadow instead of two lines of text.

### The PM front takes the screen: a page, not pixels (2026-10-30)

`atuipm.exe` runs at the box's display as a working atui: the whole UI with its
theme colours, typing, backspace that erases, both menu bars, close that exits
clean.  It was taken there by one architectural surrender and a handful of
measured facts, all of them visible in the driver
(`tvision/source/tvision/hardwspm.cpp`, fork `5b9eea9`) and its comments.

**The architecture: the grid is the kernel's, not ours.**  The hand-drawn
window -- `WinFillRect` per background run, `GpiCharStringAt` per text run, a
font recipe, a palette table -- took seven builds and the box found each answer
wrong: unpainted rows left *transparent holes* (an unpainted PM window shows
the desktop behind it, which reads exactly like "corrupted text" -- screenshots
2 and 3), and `GpiSetColor` was being asked for colours in a colour *long* when
its argument is a palette *index*, so every colour was a garbage index ("the
colour scheme is not working at all").  The comparison the post-mortem demanded
found the answer in eFTE: it never draws its grid either.  It creates an
**AVIO page** -- `GpiCreatePS(GPIA_ASSOC)` on the window's DC, `VioCreatePS`
for a BIOS text screen of rows and columns, `VioAssociate` to hang it on the
window -- and writes it with the same `VioWrtCellStr`/`VioScrollUp` family the
VIO driver speaks.  Cells, CP850 glyphs, attribute colours, the repaint on
expose: the kernel's, shipping for decades.  `WM_PAINT` became a `VioShowBuf`
re-show; the flush pushes dirty runs as cell strings; the window sizes itself
from `VioGetDeviceCellSize`.

**Measured facts, each one paid for in a walk to the box:**

* **The headers are the switches.**  `bsesub.h` keeps the whole VIO write side
  -- `HVIO`, `VioWrtCellStr`, `VioScrollUp` and their `VIO16*` import aliases --
  behind `#define INCL_VIO` (line 365 of the box's own copy), and `pm.h` adds
  `pmavio.h` only under `#define INCL_AVIO`.  eFTE asks with both
  (`g_pm.cpp:25..26`); without them the compiler reports the *type names*
  missing, not the functions.
* **Cell strings are character-first** -- video-memory order.  Sent the other
  way round, every blank space reads as attribute 0x20 (green on black) and
  every attribute byte draws as its CP850 control glyph: screenshot4's sea of
  green with dotted confetti.  eFTE's `TCell` being one little-endian `unsigned
  short` says the same thing in code.
* **The engine's default cell was 12x30** on this 1024x768 display (the pixels
  are doubled), so the 80x25 grid stood 968x805 -- taller than the screen,
  title bar off the top, hot-key hockey to reach the menu.  The driver now asks
  for 8x16 with `VioSetDeviceCellSize` (eFTE's WindowFont spelling) and centres
  the frame on the desktop-window rect, `WinQuerySysInfo` being absent from
  Watcom's headers *and* import library -- the same 1.x vocabulary gap as
  `WinSetTimer`, which is why timeouts ride posted messages from the alarm
  thread instead.
* **PM's caret is an inversion overlay**, not maintenance the window can draw
  under untouched: writes that land under a shown caret leave the inversion
  when their own ink does not cover it -- a blank covers nothing, so backspace
  dragged a white block along (screenshot5).  The driver hides the caret around
  the flush and destroys-before-creates when it moves, exactly eFTE's
  `PMHideCursor`/`PMShowCursor` pair.
* **The write itself is proven**: run seven produced the first `key char=` in
  the project's history, run nine a screen where typing and erasing both show.

**Build: three modes, and their verdicts are the gate -- not the exit code.**

    python3 tools/atui-remote --exec "d: && cd \atui && build pmdrv"   # driver obj
    python3 tools/atui-remote --exec "d: && cd \atui && build pmlib"   # splice tvisionpm.lib
    python3 tools/atui-remote --exec "d: && cd \atui && build pmexe"   # link + rc -> atuipm.exe

The modes all exit 0 whatever happened, and `pmlib` will splice whatever
`obj\pm\hardwspm.obj` it finds: one evening `pmdrv` failed (the
`WinQuerySysInfo` above) and `pmlib`/`pmexe` dutifully rebuilt a *green* exe
from the previous morning's object.  Read `[pmdrv] OK` / `[pmlib] OK` /
`[pmexe] OK` per stage, and check `atuipm.exe`'s timestamp and size against
expectation before walking to the box.

**Running it: never from the telnet session** -- a PM image started from there
hangs the session; it is started at the box's own display (the user's rule
since the probe).  Its lifeline is `atuipm.run.txt` next to the exe, fetched
after each run by FTP.  The vocabulary, first line first: `birth`, `window ok`,
`avio ps rc= hvps=`, `avio associate rc=`, `avio cell set rc=`, `avio cell rc=
WxH`, `page ok cell WxH`, `grid 80x25 cell 8x16 frame 648x455`, `focus in`,
`shown`, `wait #N t=`, `first paint`, `mouse first`, `key char=... virt=
scan= mods=`, `command N -> name` (menu picks), `close -> quit`, `dtor`.  A
peek line's `err=0x82053` is the queue-empty notice, benign; `WinPeekMsg: error
0x0` with an info line is the same event unpacked.

**Proven at the display:** full screen with theme colours and box drawing,
typing, backspacing, Enter sending, replies streaming, the PM menu bar's picks
arriving as hot keys (`command 1101 -> Alt-H help`), caret blinking and moving,
occlusion and restore (the page re-shows), close exiting cleanly.  **Still v1
limits, documented in the driver's header:** the grid stays 80x25 whatever the
window is; no clipboard; no wheel; the caret is PM's one shape, a flashing
block.

`tools/os2/pmhello.*` -- the probe that proved the toolchain trio -- has been
deleted now that the driver carries all of it; its lessons stand in the section
above and in `hardwspm.cpp`'s comments.

## The box moved (2026-11-01): 10.196.88.129/P4/D: is 10.196.88.148/GPCVM/C:

The OS/2 machine changed hosts mid-project. Nothing about the software moved
with it -- same OS/2 version, same toolkit, same Open Watcom 1.9 -- so this is
a facts section about addresses and paths, and the older entries above keep
their `d:\atui` spellings because they are what was measured where they were
measured.

Measured on the new box the first evening:

- Telnet and the jailed FTP answer at **10.196.88.148**, same user and
  password, and the jail now roots at **C:\atui** (the tree was copied over;
  `atuipm.exe` and its 4:13p run log arrived in it intact).
- The prompt reads `[<GPCVM>-C:\]` and the login drive is C:.
- `WATCOM=C:\WATCOM` in the login environment, and its `binp` is on the PATH:
  `wcc386 /?` answers "Open Watcom C32 ... Version 1.9" from a bare telnet
  command. `lib386\os2` holds os2386.lib and tcpip32.lib; **stubl.lib is
  absent, exactly as on the old box, where the link has always warned about
  it and succeeded anyway.**
- **D: is gone**, so the Warp Toolkit's RC.EXE is gone with it. What remains
  is the system RC/2, `c:\os2\rc.exe`, "Version 4.00.011 Oct 10 2000";
  `build.cmd` now names it, and the first `pmexe` run there is the dialect
  test for atuipm.rc's headerless numerics.
- `build.cmd` carries the new paths (WATCOM/INCLUDE/LIB on C:, `c:` +
  `cd \atui`), and `tools/atui-remote` roots at `c:\atui` (override with
  `ATUI_REMOTE_ROOT`).

## Native chrome, first contact (2026-11-02): two measured gaps

The chrome build reached the display with two defects, and the run log
answered both without a second walk to the box.

- **The entry field stopped at 32 characters.** That is PM's default text
  limit for a fresh `WC_ENTRYFIELD`, not anything this code asked for;
  the toolkit's own samples raise it with `EM_SETTEXTLIMIT`
  (`samples/pm/dragdrop/dragdrop.c:619` lifts a path field to 256 by
  `MPFROM2SHORT(n, 0), NULL`).  Matched, with the limit set to 1023 --
  one short of what the Enter handler reads, so the field can never
  hold more than a submit can carry.
- **File-menu picks produced nothing at all.** The log was the proof:
  a session of menu attempts with *zero* `command N ->` lines -- not a
  wrong dialog, no delivery.  Menu `WM_COMMAND` goes to the frame's
  **client** window, and the client is the group now; the case that
  answers picks sat on what became the page, and `WinDefWindowProc`
  eats what it is not asked about.  The `WM_COMMAND` case moved to the
  group procedure, where PM actually sends it.

While in the entry procedure: typed Alt chords are forwarded to the
application exactly as the page forwarded them (the status line's
Alt-H/Alt-X promises have always been keys, not menu clicks), so the
field owning focus cannot swallow them.

**Linking over a running session:** `atuipm.exe` cannot be replaced
while it runs -- `E3008: cannot open atuipm.exe : Permission denied`
from `pmexe` mode -- and there is no remote kill for a PM image.  The
session has to be closed at the display first; the retry is a loop,
not a walk.

## The prompt wraps: entry field becomes an MLE (2026-11-02)

Asks from the display: a prompt longer than the 1023 just raised to
still wasn't enough -- 4k for now -- and it should word wrap and grow
while typing.  A `WC_ENTRYFIELD` is a single line by construction; the
growing wrapped box the asks describe is `WC_MLE`, so the prompt
changed class.

- **Where the API facts live.** Watcom's own `pmwin.h` carries the
  whole MLE message set (`MLM_*`, lines 1761-1816) -- the toolkit's
  `pmwin.h` carries none, and the toolkit's `pmmle.h` carries styles,
  `MLN_*` and the `MLEOVERFLOW` struct but no messages.  Watcom has no
  header for the struct, so it is copied into hardwspm.cpp with its
  provenance.  The toolkit book (`book/pm3.inf`) lists
  `MLM_QUERYLINECOUNT` (returns `ulLines`) and `MLM_SETTEXTLIMIT`
  (returns `ulFit`) in its table of contents, bodies compressed with
  the rest of the book -- those two argument forms stay undocumented
  even on the mirrors, and the code treats them as such.
- **Proven surface, from the controls sample**: creation
  (`sty_dlg.c:1705`, `WC_MLE` with `MLS_WORDWRAP`), and the read path
  `MLM_QUERYTEXTLENGTH` / `MLM_SETIMPORTEXPORT` / `MLM_EXPORT`
  (`sty_file.c:475-501`).  Enter stops at the submit and never reaches
  the MLE's newline-insertion; CR/LF pasted in become spaces.  There
  is no proven clear message (`MLM_CLEAR`'s form is not in the
  mirrors), so a submit clears by destroying and re-creating the
  control -- once per message, with the calls that just worked.
- **Growth takes two signals.** `MLN_CHANGE` re-asks
  `MLM_QUERYLINECOUNT` and the strip becomes one line plus a measured
  line height per extra wrapped line; the MLE's own
  `MLN_OVERFLOW`/`MLN_PIXVERTOVERFLOW` notifications -- mp2 pointing
  at `MLEOVERFLOW`, the control stating in pixels how far its wrapped
  text stands short -- grow it regardless.  The line count is believed
  only when sane (1..512), and a forensic log line goes down before
  the first query: if this PM's MLE dislikes the `MPVOID` shorthand
  the log's last word names it, and deleting that one call leaves the
  overflow notifications growing the strip alone.  The line height is
  measured, not assumed: `WinGetPS` on the control plus
  `GpiQueryFontMetrics`, whose `lMaxBaselineExt` is that window's own
  font's cell.
- **Cell arithmetic survives**: the group's `WM_SIZE` computes rows
  from the prompt's wanted height, fixes the page at exactly
  rows x cell, and hands the pixel remainder to the prompt -- a
  slightly taller prompt is invisible, a dead gray band is not.
  Growth clamps so the page keeps `kMinRows`; frame snap and group
  adjust read the same (dynamic) `gEntryH`, so all three agree.
- **Dialog status, as code**: the kit's native dialogs are about,
  theme and switch-model; Settings, Providers and Undo carry kit
  fields of 0 and draw their tvision twins by design until that phase
  lands.
- **Log vocabulary added**: `entry limit 4096 fit N`, `entry lineh N`
  (birth), `entry linecount try` / `entry linecount refused rc=N`,
  `entry lines N h H`, `entry vover N h H`.  `chrome entry H status H`
  now reports the one-line baseline the growth adds to.

## Growth rides the beat, not the mail; and the dialogs went native (2026-11-02)

The box spoke once about the MLE and then never again: the session that
typed long prompts into it logged `entry lineh 20` at birth and not one
`MLN_CHANGE`, `linecount`, `vover` or `entry submit` line afterwards.
Notifications, both planned growth signals, delivered nothing across a
whole session of typing.  The entry from before this one describes that
design; this entry replaces its engine.

- **Growth is a poll, not a post.** `waitForEvents` already beats every
  10-20 ms next to `pmSyncScrollBar`; `pmPromptPoll` joined it.  One
  proven message per beat (`MLM_QUERYTEXTLENGTH` -- cheap) and a width
  compare; when either changed, the text exports through the proven
  `MLM_SETIMPORTEXPORT`/`MLM_EXPORT` pair and the driver counts the
  wrapped lines itself: split at hard newlines, greedy word-wrap with
  `GpiQueryTabbedTextExtent` on the control's own PS and font, width
  minus a generous 16 px gutter so a miscount errs tall (an MLE taller
  than its text is invisible; one shorter hides the caret).  Words
  longer than the line split as the MLE splits them.  The notification
  handler stays -- a signal that arrives makes the poll act at once --
  but nothing waits for mail anymore.  `MLM_QUERYLINECOUNT` left with
  its unproven argument form; the forensic `entry linecount try` probe
  it came with left too.
- **Shift+Enter is the newline; Enter is the submit.** The Enter
  intercept got the one exception asked for: `kKcShift` (0x0008, from
  the same proven family as the `kKcAlt` whose chords forwarded and the
  `kKcKeyUp` whose filtering work) chains, and the MLE inserts its own
  hard newline.  Submitted text keeps its newlines -- the CR/LF export
  hands back normalize to bare LF, and the model sees the paragraphs
  the user typed.  The clear stopped being destroy-and-recreate:
  mcispy's `MLM_DELETE` of 0..65536 (mcispy.c:227) empties the buffer
  with focus and caret where they were.
- **Settings, Providers and Undo are native now** (903/904/905): rc
  templates in the measured dialect plus the first entry fields this rc
  has (atom 0xffff0006, Watcom's `WC_ENTRYFIELD`, whose numbering the
  proven Button/Static/ListBox atoms corroborate), dialog procedures in
  pmdlg.cpp, and the whole data path on the app side of the seam --
  `PmSettings`/`PmProvider` structs, the tvision OK/commit semantics
  (clamps, empty-means-unchanged, the persist-on-the-spot verbs), the
  undo snapshot rebuilt app-side with `decide()` keeping the policy and
  PM's own `WinMessageBox` asking the questions `askYesNo_` used to.
  List selections act on any notice the listboxes send, re-checking
  `LM_QUERYSELECTION` idempotently -- after the MLE's silence, no
  notification code is trusted and no unproven constant is named;
  identity still travels as tvision's does, in the row text.  The kit
  table has no zeros left.
- **Provider dialog, one divergence**: it never opens with a network
  fetch.  The tvision box auto-refreshed the model list when the active
  provider had none -- a blocked dialog-open on an endpoint the PM box
  has not yet proven reachable.  The Refresh button is right there.
- **Build facts**: `PZ` is not a Watcom type (`PSZ` is, and the STRREC
  copy uses it); Watcom has `GpiQueryTabbedTextExtent` but no
  `GpiQueryTextExtent`, and `DID_UPDATE` and the `CN_*` codes appear in
  neither header set.  rc wrote 6 demand objects -- menu plus five
  templates -- without complaint.
- **Log vocabulary**: `entry grow len N lines L h H` (throttled, 16);
  the linecount pair is gone.

## The prompt became the driver's own window; the dialogs learned their units (2026-11-02)

The MLE got a second measurement and failed it the same way: a full
typing session with the poll riding the wait beat logged `entry lineh
20` at birth, then nothing -- zero `entry grow` lines across 500 beats
(means `MLM_QUERYTEXTLENGTH` answered a constant zero with text going
in), zero `entry submit` lines (means the subclass never saw a WM_CHAR
-- not Enter, not Shift+Enter; MMPM/2's control works its keyboard from
its own accelerator table and never hands the keys to the window chain
the rest of PM uses), and the user watched every message stay one line.
Three rounds of asking the box politely is three; the class is retired
and the code deleted.  What replaced it answers to nothing but calls
this box has proven at its own address.

- **The prompt is a registered class of the driver, `AtuiPrompt`**: the
  buffer is the driver's (4k chars, bare-LF paragraphs), the wrapped-
  line cache is the driver's (greedy word fill; long words split by
  measured average width; spaces at a wrap point belong to no line),
  and every behavior -- Enter submits, Shift+Enter inserts the newline,
  arrows/Home/End/Del move and edit, Shift extends a selection, Ctrl-A
  selects, Ctrl-T toggles thinking, Ctrl-Backspace eats a word, PgUp/
  PgDn page the transcript, Alt chords forward, click places the caret
  by extent bisect, growth is computed at the keystroke that caused it
  (the poll is gone; there is nothing left to poll) -- is taken from
  `WM_CHAR` carrying ch+virt+flags+scan, the extraction and translation
  (`pmVirtualKey`) through which every key this application ever saw
  has already arrived.
- **The link facts, probed, not assumed**: `os2386.lib` carries none of
  the caret/key-queue family -- E2028 against `WinCreateCaret`,
  `WinShowCaret`, `WinHideCaret`, `WinSetCaretPos`, `WinDestroyCaret`,
  `WinGetKeyQueueState` -- but it carries every text-drawing import the
  prompt uses: `GpiCharStringAt`, `GpiCharString`, `GpiSetColor`,
  `GpiSetBackColor`, `WinFillRect`, `WinQuerySysColor`,
  `GpiQueryCharStringPosAt` all compile and link clean (probe
  carttest.c, 2026-11-02; deleted from the box after).  So the cursor
  is a drawn `WinFillRect` block -- eFTE's own approach, which is why
  its sources contain no caret import either -- and the clipboard is
  the documented skipped phase (its WM_GETDATA family is unimported
  there too; it joins the icon and hscrollbar in the later list).
- **Header facts added to the pile**: Watcom's FONTMETRICS spells the
  descent `lMaxDescender`; `WM_KEYDOWN`, `WM_KEYUP` and `WM_KILLFOCUS`
  are not in Watcom's pmwin.h at all (`WM_SETFOCUS` is), so named keys
  are taken from the WM_CHAR virt codes and the file's own `kWmKillFocus
  = 0x0010` transcription; nothing in this build handles WM_KEYDOWN,
  because the page proved PM synthesizes the WM_CHAR the named keys
  ride -- including the XON byte PgUp historically carried.
- **Dialog units, calibrated**: the too-large complaint pinned the
  scale -- the accepted dialogs measure in the class of eFTE's proven
  templates (its Find is 278x91, Find&Replace 278x100), so the three
  new ones shrank from their guess (903: 330x230 -> 300x130; 904:
  430x346 -> 330x166; 905: 430x250 -> 320x84) with control heights in
  eFTE's language (statics 9, entries 11, buttons 14 dialog units) and
  12-13 unit row pitch.  The ids and styles did not move; pmdlg.cpp
  was not touched.
- **Log vocabulary**: `prompt grow lines N h H` replaces `entry grow`
  (still throttled to 16), `entry lineh N desc D` replaces `entry
  lineh N`, `entry limit` is gone -- no MLM message is spoken anymore.
  `entry submit len=N` and `focus entry hwnd=` keep their names; they
  are the two lines that will confirm this window takes its keys.

## The textbox is the MLE again, and the pump is its keyboard (2026-11-02)

The driver-drawn prompt failed the way hand-rolled editors do: growth
worked in the log (`prompt grow lines 3 h 68`) while the screen showed
lines scrolled wrong and a backspace that left a fragment behind
(screenshot9.jpg). The user's call — native textbox, and the toolkit
for the documentation. What the toolkit actually says:

- **The era's entry widget is single-line.** IBM's own style list
  (Watcom's pmwin.h:1157..1171) has no multiline member; the
  `ES_MULTILINE` that lives in TOOLKIT/h/os2win.h:1316 is the Win32
  emulation header's Windows-Edit-control value, not a PM thing. So
  "textbox control, multiline" in PM of this era means exactly one
  control: `WC_MLE`.
- **Watcom's MLE numbers are IBM's numbers.** pmmle.h says
  MLM_SETTEXTLIMIT 0x01b0, MLM_QUERYTEXTLENGTH 0x01c0, MLN_CHANGE
  0x0007 — identical to Watcom's, so the hope that last round's dead
  queries were a value skew is dead too.
- **IBM's own samples never rely on what this box refused.** The
  sty_* controls sample creates the MLE with MLS_WORDWRAP
  (sty_init.c:147) and reads text by exactly one route:
  MLM_SETIMPORTEXPORT then MLM_EXPORT (sty_file.c:494..501). It calls
  MLM_QUERYTEXTLENGTH before exporting (sty_file.c:475) — the one
  query measured dead here — so the driver asks for the whole buffer
  and believes the count that comes back instead. No sample listens
  for MLN_* either; notifications were never the foundation.

The rebuild, therefore: the MLE holds the prompt's text and all of
editing — caret, selection, backspace, clipboard, undo, word wrap —
natively, and the driver asks it one question on a throttled beat
(every 8th, ~100 ms): export, hash, count wrapped lines locally with
the control's own font, size the strip. No notifications needed; the
MLN doors stay open as mere kicks with a capped evidence log.

Keys need no cooperation from the control at all: `deliverMessage` is
the one door every event of the session comes through, and it takes
the prompt's Enter there. The WM_CHAR path is rich (the flags family
whose members are measured): bare Enter submitting, Shift+Enter
passing through for the MLE's own newline, Alt chords forwarded,
Ctrl-T and PgUp/PgDn kept. For a box that answers keys without ever
making characters, WM_KEYDOWN/WM_KEYUP with Enter's proven scan 0x1C
carry a fallback that matures at keyup — and a capped 48-line
`kmsg` probe writes every key and control message raw, so one session
says which layer the box feeds and what its parameters really carry.
Clear stays mcispy's MLM_DELETE over the generous range, and the
post-submit shrink happens at once, not a beat later.

- **Log vocabulary**: new `kmsg id= src= mp1= mp2=` (48 cap), `prompt
  probe export=N query=N text=` (a birth self-check: insert, export,
  delete — the control proving it can hold and give back), `entry
  note c=` (a control notification, if this box ever sends one);
  `entry submit len=` returns, `prompt grow lines N h H` stays;
  gone are the hand-drawn window's whole edit vocabulary.
- **One session decides**: whether the kmsg lines carry WM_CHAR (rich
  path alive, Shift+Enter native), only WM_KEYDOWN (fallback owns
  Enter; probe says which half of mp1 holds the scan), or WM_COMMAND
  ids (MMPM's oldest route — the probe names it and the next round
  speaks it). And whether MLS_WORDWRAP really wraps the display: the
  growth engine grows from the exported text either way, so a box
  that grows over a non-wrapping control will be visibly wrong in
  exactly that one way.

## The stale-object round: the stamp, and the MLE's documented birth (2026-11-02)

The MLE rebuild reached the box and changed nothing -- because it never
left the library. The user's log showed the hand-drawn window's lines
(`entry lineh` with no companion `prompt probe`, zero `kmsg`), and the
linked executable answered the accusation with its size: 1,523,329
bytes, *identical* to the previous round's build, timestamp updated by
a relink of the stale object.

The cause is the build chain, and the rule is now written where it
lives: **`hardwspm.cpp` compiles only under `pmdrv`.** The `tvision`
mode compiles the file with `ATUI_PM` undefined -- 3152 lines, 35
included, no warnings: the empty translation unit that flattered the
wrong chain -- and `pmlib` splices whatever `obj\pm\hardwspm.obj` the
last `pmdrv` left. A driver change therefore means
`pmdrv -> pmlib -> pmexe`, and a size that repeats between builds is
the smoking gun of a relinked nothing.

Two permanent answers came out of it:

- **The log is stamped.** The first line of every run is now
  `stamp <__DATE__> <__TIME__>` -- the compiler's own record of the
  translation. Which binary produced which log stopped being a
  question.
- **The documented creation, from the EDM/2 reference the user
  supplied.** WC_MLE takes MLECTLDATA as pCtrlData: import/export
  format, the text limit before the window exists, and format-rect
  flags. The driver passes it: MLFIE_CFTEXT, 4096 characters, and
  MLFFMTRECT_MATCHWINDOW so the formatting rectangle follows the
  window -- the wrap reflows with every tile of the strip. The struct
  is transcribed from the toolkit's pmmle.h:70, not taken from
  Watcom's header: Watcom's IPT is a bare LONG where IBM's is a pair
  (pmwin.h:1870 vs pmmle.h), and the 4-byte shape would scatter every
  field past it across the control's parse.

The rebuild itself (word wrap style at birth, export-only reads, pump
interception, kmsg probe) stands as journaled the same day; what this
entry fixes is that any of it had ever reached the box.

- **Log vocabulary**: new first line `stamp M DD YYYY HH:MM:SS`.
- **Verified**: chain pmdrv->pmlib->pmexe green; exe 1,520,035 bytes
  (was 1,523,329 -- a real link); both host gates unchanged (169/114).

## The MLE speaks, and its two silences have shapes (2026-11-02)

The stamped build (16:15:59) ran and talked for the first time, and
the kmsg probe earned its keep: **WM_CHAR arrives at the pump** for
the MLE's keys -- flags in mp1's low short (Shift 0x08, Ctrl 0x10,
Alt 0x20, KeyUp 0x40 all observed in their proven positions, plus
unexplored bits 0x04 and 0x80 that behave like gray/repeat markers),
the character in mp2's low short, the BIOS scan in mp1's byte 4
('g'=scan 0x22/char 0x67, 'h'=0x23/0x68: the extraction that has
never lied). So the Enter gate, the Shift+Enter pass-through and the
Alt chords all stand on the alive path.

Two silences remain, and the log says exactly how each is shaped:

- **`prompt probe export=0 query=5`** -- the MLE holds text and
  measures it (QUERYTEXTLENGTH answers with the documented birth
  limit in place: 5 after inserting "probe"), but exporting the
  whole buffer over short text returns nothing. The samples never
  ask that way: they query the length and export **exactly that
  count** (sty_file.c:475 then :493, `cbExport = ulFileLen`, never
  more). The read path now follows the sample literally: query, ask
  for that many bytes, believe the count that comes back; a query of
  zero means empty and skips the export entirely.
- **No word wrap.** The era's lesson, from the toolkit's own
  pmmle.h: text breaks at the **format rectangle**, not at the
  window -- and the driver had handed the control 0x0 dimensions and
  a hope. Birth now passes real ones (the group's measure less a
  16-px over-counted gutter, the strip's height) with
  MLFFMTRECT_MATCHWINDOW, and the first poll after the tiling runs
  the full evidence probe: query the rectangle (passing *this file's*
  struct to fill -- a pointer the control returns is never
  dereferenced, whatever convention it uses), apply the documented
  MLM_SETFORMATRECT with the measured size, re-query, and log the
  raw wrap-state answer. The line reads
  `prompt fmtrect q1=rc:WxH set=rc(WxH) q2=rc:WxH wrap=N`, and the
  before/after pair is the control's own word on whether its wrap
  engine has anything sane to break text at.

EDM/2, the documentation the user pointed at, covers
WinCreateWindow's classes (where MLECTLDATA comes from) but never
documented the MLM_* messages -- the toolkit headers remain the
authority, and this round stayed inside them.

- **Log vocabulary**: `prompt probe ins= q= ie= exp= cb= text=`
  replaces the old probe line (every return value visible);
  `prompt fmtrect q1= set= q2= wrap=` (once per session, after the
  first tiling); unused `gEntryFocusLogged` deleted with the focus
  logging that went with the old editor.
- **Verified**: pmdrv->pmlib->pmexe green, exe 1,520,692 bytes (was
  1,520,035); host gates 169/114 unchanged.

## Crash forensics and the controls sample's verdict (2026-11-02)

The 17:02:34 build died between `wait #1` and `wait #2`, and the
inquest was short: the only new code that ran in that interval was
the first poll's format-rectangle probe -- MLM_QUERYFORMATRECT,
MLM_SETFORMATRECT, MLM_QUERYWRAP, three messages whose NUMBERS the
headers carry and whose PARAMETER CONVENTIONS nothing on the mirrors
documents. One of them received a value where it expected a write
pointer and obeyed literally. All three are gone. The lesson is the
same one MCI taught and belongs at the top of this file's MLE
chapter: **a message number is not an interface; the convention is,
and only observation documents it.**

The same log delivered the export verdict on the way down:
`prompt probe ins=5 q=5 ie=1 exp=5 cb=0 text=probe` -- the text
sitting in the buffer, the count returned in the MRESULT, zero left
in the cb parameter. The read takes the return value first with the
sample's cb convention as fallback, and with it the growth engine
finally has its bytes.

The user's direction then settled the wrap question. The pm/controls
sample went through whole this time -- every MLM_* call in it
inventoried -- and it contains no format-rectangle message, no wrap
message, and no control data, anywhere. Its two creations say all:

- the **wrapping** MLE (sty_dlg.c:1703): `WS_VISIBLE | MLS_WORDWRAP |
  MLS_READONLY` at 0,0,0,0, **control data NULL** -- shipped working;
- the **scrolling editor** MLE (sty_init.c:147):
  `MLS_HSCROLL | MLS_VSCROLL` -- the same control asked not to wrap.

So the MLECTLDATA this file had passed at birth -- zeroed the first
time, measured the second, both wrapping nothing -- was the only
home-invention left on the prompt. It is gone: the prompt is created
exactly the way the proven variant is, text limit kept as a plain
MLM_SETTEXTLIMIT after birth (a LONG-argument message has no
convention to get wrong). The sample's other patterns noted for the
record: it batches file loads with MLM_DISABLEREFRESH/
ENABLEREFRESH, and imports through MLM_SETIMPORTEXPORT + MLM_IMPORT
-- neither is a prompt need.

- **Log vocabulary**: `prompt fmtrect ...` is dead with its probe;
  read `prompt probe` counts from `exp=`, not `cb=`, on this box.
- **Verified**: pmdrv->pmlib->pmexe green; exe 1,520,154 bytes;
  host gates 169/114.

## Screenshot10: the prompt grew, and the MLE told us where it wraps (2026-11-02)

First successful round trip of the whole loop: the stamped run grew
the strip (`prompt grow lines 2 h 48`, page `resize 80x25 ->
80x23`), and screenshot10.jpg showed exactly what was still wrong --
inside the grown strip the MLE wrapped every few characters into a
scrolled single-column stack, complete with its own little vertical
scrollbar, every line above the caret vanished from view.

That is the format rectangle stating its terms. Text breaks at the
rectangle, not the window; with no creation data the rectangle is
born from the 0x0 window and stays a stub no matter how the tiling
resizes the control. MLECTLDATA -- the creation structure the
WinCreateWindow class reference names, transcribed in IBM's layout --
is put back with the measured width (group less a 16px over-counted
gutter) and MLFFMTRECT_MATCHWINDOW so the rectangle follows every
tile. Two verdicts come from the same evidence:

- removing MLECTLDATA last round was wrong for the wrong reason: the
  no-wrap report it replaced was really the export bug wearing a
  wrap costume -- that birth had a real rectangle, and only the
  strip's failure to grow hid it;
- the pm/controls sample is right that no message choreography is
  needed -- its wrapping MLE ships with just MLS_WORDWRAP -- but its
  window was never born at 0x0; ours is, and creation data is the
  documented way to speak to that moment.

Colors come along from the sample too (sty_init.c:159: CLR_BLACK on
CLR_WHITE via MLM_SETTEXTCOLOR/SETBACKCOLOR, plain LONG messages):
the MLE's own defaults are a black box, and the user has now seen
them.

- **Operational**: the link step refuses a running exe -- closing
  the window at the display is the unlock (the box has no usable
  kill/ps from a text session).
- **Verified**: pmdrv/pmlib green; pmexe pending the closed window;
  host gates 169/114.

## Nothing scrolls below the cap: predictive growth and a setting (2026-11-03)

The 23:15 build wrapped at full width -- the format rectangle held --
but the user reported the first line disappearing while typing,
findable again with the up arrow.  That is the MLE's native caret
scroll showing through the growth engine's lag: the poll counts every
~100 ms, a keystroke wraps sooner, the control scrolls the instant the
caret lands in content the window has no room for, and it does not
undo that scroll when the window grows a beat later.  Growth that
arrives after the character is growth in the wrong tense.

- **Fix, in the tense**: pmPromptPreage_ runs the sizing engine on
  the future -- the exported text plus one stand-in character, 'x'
  for a printable key and '\n' for Shift+Enter -- before the pump
  dispatches it.  If that count wants a taller strip, the strip is
  already taller when the character lands, so the caret never lacks
  room and nothing ever scrolls below the cap.  Backspace and paste
  stay the poll's business to correct.
- **The cap, a setting** (user: "stays visible up to say 10 lines,
  then begin scrolling.  This number should be configurable"):
  settings [ui] prompt_lines, 2..20, default 10, same accessor and
  clamp discipline as wheel_lines; Settings dialog 903 grows a row
  (130 -> 143; entry 440, label 450, note 449); the driver reads it
  through pmKitPromptLines on every grow and clamps again -- the
  promised scrolling past the cap is then the MLE's own, native.
  gPromptLines at or above the cap skips the keystroke path on one
  integer compare, so typing a full 4k message past the cap costs
  nothing per keystroke.
- **Link-recipe lesson**: pmlib splices tvision objects only; an
  app-side change (app.cpp, settings.cpp) needs obj\at rebuilt --
  `build one src\tui\app.cpp` -- because pmexe links obj\at\*.obj.
  E2028 on the new seam symbol was the whole diagnosis.
- **Verified**: host gates 169/114; pmdrv/pmlib/pmexe green; the box
  display awaits the wrap-then-scroll test and the new Settings row.

## The read that lied empty: one arming, two witnesses (2026-11-03)

The predictive build reached FIVE lines on the box -- the tense was
right -- but the user report was "works okay up to 3, then new lines
do not expand, and if you keep going it resets to 1 line".  The log
told the whole story in three acts:

- `prompt grow lines 5 / 4 / 5`: the poll recounted the text as it
  IS and shrank back the line the keystroke path had grown for the
  text as it is ABOUT TO BE.  Two honest counters, one strip,
  oscillation at every line boundary.
- `prompt grow lines 1 h 28` with no `entry submit` anywhere: a read
  answered EMPTY with five lines in the box, and the engine
  obediently collapsed.  Worse, every read after it answered empty
  too -- no further growth happened for the rest of the session.
  The keystroke path had turned ~10 reads/second into one per key,
  each re-arming MLM_SETIMPORTEXPORT; under that flood the control's
  read path died and stayed dead.
- three is what the user counted while the strip thrashed 4-5-4 --
  reports describe what a screen does, not what a log says.

- **One arming**: MLM_SETIMPORTEXPORT names the buffer once at birth
  (the probe call is the natural moment) and every later read is
  just QUERYTEXTLENGTH + EXPORT.  This is the samples' own usage --
  their chunked export loops arm once and export repeatedly -- and
  it takes the per-read arming out of the poison question entirely.
- **Two witnesses**: pmPromptApply_ grows on the first sighting and
  shrinks only on two consecutive equal smaller counts
  (`prompt hold %ld saw %ld` marks the wait).  A lone lie cannot
  collapse the box; a real backspace still lands inside ~160 ms.
  The poll's hash gate now carries `&& gPromptSaw == 0` -- unchanged
  text must still be counted a second time or the witness never
  appears.
- **Suspect reads**: an empty read while gPromptLen knows of text
  sets gPromptSuspect -- the keystroke path stops reading (the 100 ms
  poll, the rate that served every earlier session, keeps looking),
  and `prompt empty read at len` logs the box's own words.
- **Operational**: app-side files unchanged; pmdrv/pmlib/pmexe only.
- **Verified**: pmdrv/pmlib/pmexe green, atuipm.exe 12:44p; the box
  display holds the verdict.

## The pitch was the thief: baseline+descent, and a Courier prompt (2026-11-03)

The one-arming build read perfectly -- the log grew the strip
2-3-4-5 with no hold, no lie, no oscillation -- and the user still
watched text scroll up below the cap.  Two clean logs saying
"resized" while the screen says "scrolled" have one reading: the
resizes were too short.  And the birth line had been confessing all
along: `entry lineh 20 desc 5` -- the budget added `lMaxBaselineExt`
per line, but a line is pitch = baseline extent PLUS descent.  Every
line past the first was 5px short; the caret landed in the clipped
sliver and the control scrolled, correctly, inside a strip too small
to hold it.

- **Pitch**: gMleLineH := lMaxBaselineExt + lMaxDescender, measured on
  the entry's PS after the font lands; +4px of slack on the strip
  total (the tiling absorbs the remainder into the prompt anyway);
  log line becomes `entry pitch P base B desc D`.
- **The font, on the user's ask**: WC_MLE now sets Courier at birth.
  The route is pmrexx's getfixedfont (pmrxsubs.c:261) -- enumerate
  QF_PUBLIC "Courier", keep the entry at the display's font
  resolution (DevQueryCaps CAPS_HORIZONTAL/VERTICAL_FONT_RES), 8pt if
  present, stamp lMatch into an FATTRS (Watcom's own pmwin.h:214 --
  nothing transcribed), GpiCreateLogFont, and MLM_SETFONT with the
  FATTRS address: the parameter convention proven at sty_user.c:892,
  mcispy.c:600 and pmrexxio.c:599.  pmrexx asks bold; fsSelection 0.
  No Courier on the box means no change and `entry font ... match=0`
  in the log.  A fixed font is also arithmetic: kerning leaves the
  suspect list for the width count entirely.
- **Over-count widened**: the line count and the birth format rect
  now give 24px to border + margins + caret (was 16) -- counts err
  tall, tall errs invisible, short errs scroll.
- **Operational**: Watcom needed INCL_DEV for DevQueryCaps/CAPS_*;
  pmdrv/pmlib/pmexe only, 1522359 bytes 6:06p.
- **Verified**: compiles clean; the box display holds the verdict.

## No Courier, the true pitch, and a newline by our own hand (2026-11-03)

The pitch build said the truth the pitch theory had half-guessed:
`entry font q=0 res=120x120 match=0` -- this eComStation HAS NO
COURIER -- and `entry pitch 25 base 20 desc 5` stayed the box's
proportional default.  The user report fit the budget arithmetic to
the pixel: at 7 lines the strip showed 2 blank lines below the caret
-- the +5/line overcorrection (baseline+descent) against a draw
pitch of exactly 20.  Session one's scroll and session two's blanks
solve together: the control advances a line by lMaxBaselineExt and
was short only its own margins' few pixels TOTAL.

- **Pitch**: gMleLineH := base alone; the strip adds 8px of slack once
  (margins), not per line.  Birth log grew a fixedness proof:
  `w i=.. W=..` measured on the entry's own PS -- equal widths are a
  fixed font standing, and the same handles the count measures with
  are the ones speaking.
- **The font, from the box upward**: the by-name Courier ask is
  retired; the driver enumerates the public fonts (QF_PUBLIC, NULL),
  keeps fmDefn & FM_TYPE_FIXED at the display's font resolution and
  takes the smallest at or near 8 point, family name logged
  (`entry font q=... pick=N <facename>`).  pmrexx's inverted `== 0`
  test is noted as what it is -- its family query papered over it.
  No fixed font at the res in sight is a logged no-op.
- **Shift+Enter**: the dispatch-and-hope round is over -- the kmsg
  probe caught no 0x0D at the pump while the user pressed the combo
  repeatedly, and the MLE's own command table answers the shifted
  Enter with silence.  The pump now INSERTS the CR/LF itself via
  MLM_INSERT -- the message the birth probe has proven since day one
  -- after sizing the strip for it, and swallows the key so the
  table never gets a chance to do nothing.
- **Operational**: pmdrv/pmlib/pmexe, 1522691 bytes 7:25p.
- **Verified**: compiles clean; the box display holds the verdict.

## The collapse's third witness; Enter keys cannot hide (2026-11-03)

Session log at line 8 of the prompt:

    prompt hold 8 saw 7
    prompt hold 8 saw 1        <- no read said 1 honestly
    prompt grow lines 1 h 36   <- two witnesses to a lie folded the strip
    ...
    prompt grow lines 8 h 176  <- the very next beat read 8 again: the
                                  text was never gone

- **A failed measurement is not a line count**: pmPromptLines_'s
  can't-measure path returned 1, and during a page-rebuild storm
  WinGetPS can miss -- two misses inside one witness window collapsed
  the strip.  It answers 0 now, meaning "no answer", and the engine
  applies only real counts.
- **Third witness anyway**: a shrink toward a one-line strip of a
  three-plus-line prompt needs three consecutive matching readings;
  ordinary two-witness shrinks are unchanged (gPromptSawRun).  Two
  consecutive agreements are a maybe; three are a fact.
- **Empty reads now quote the control**: `prompt empty read at len L
  q=Q exp=E cb=C` distinguishes the query lying zero from the export
  giving nothing against a positive query.
- **Font enumeration takes its second shape**: NULL answered q=0
  twice -- the empty-string name, the GPI enumeration idiom, is
  retried when NULL comes back empty.  The log will say which spoke.
- **Enter's keys get an uncapped witness of their own** (ek lines,
  cap 32, every layer): both sessions that needed evidence about
  Shift+Enter were the ones where the 48-line raw-key cap had already
  run out before the combo was pressed -- the question cannot be
  asked twice if the log forgets.  Raw kmsg cap raised to 256 too.
- **Verified**: pmdrv/pmlib/pmexe green, 1523137 bytes 7:49p; the box
  display holds the verdict.

## Enter's character wore its scan code; the ruler voted zero (2026-11-03)

The 7:49p session finally spoke, in the raw-key log, the sentence
every earlier session had been missing:

    kmsg id=0x7a mp1=0x1c01014e mp2=0x1e1c0d

That is Enter -- and this machine packs the **scan code (0x1C) into
the high byte of the character word**: character 0x0D with a 0x1C
riding above it.  Every comparison of mine read 16 bits
(`ch == 0x0D` saw 0x1C0D and denied), so the Enter submit, the
Shift+Enter insert, and Ctrl+T (whose word is 0x1414) had **never
once matched** -- not in the handler, not in the ek probe.  Digit
keys had masked the same packing all along: their scan byte arrives
zero at the keydown instant, so `0x30..0x39` looked clean.  The
character is now read as the low byte, CHAR1FROMMP, everywhere.
And Enter moves before the key-up guard: this box posts Enter's
lone WM_CHAR with the guard's key-up bit set (one message per
press, where digits make a down/up pair), and the guard was eating
it.  Shift marks itself in the flags (0x14e carries 0x08), so the
two halves of the promise finally have two halves to run.

- **The third liar was the ruler**: the 8-line collapse recurred at
  three witnesses -- and the new triple-prove showed *no empty read
  at all*: the text read whole while the counter answered 1.  The
  counter measures words with GpiQueryTabbedTextExtent; a GPI that
  answers **zero** during the page-rebuild churn measures any text
  as one line, and it lied three consecutive times.  pmPromptLines_
  now refuses a dead ruler: a zero-width space, or a printable word
  measuring zero, returns 0 -- no answer, no vote.
- **Reads cross-examine themselves**: two back-to-back messages on
  one thread cannot see the text change, so a shrinking length gets
  an immediate second query (wobble: disagreement keeps the last
  good buffer) and an export returning other-than-queried counts
  the same (mismatch: truncated exports are discarded whole).
  Release valves: four consecutive identical suspisions are
  believed -- Backspace held really is nine lines in a second.
- **Honest caveat**: the raw log capped at 256 before the session
  ended, so "Enter produces exactly one WM_CHAR" rests on the one
  captured message; the ek probe, now reading the low byte and
  working for the first time, counts them next session.
- **Verified**: pmdrv/pmlib/pmexe green, 1523628 bytes 8:46p; the
  box display holds the verdict.

## The newline works; its byte accounting did not (2026-11-03)

First session with a working Shift+Enter (the ek probe fired for
every press, one WM_CHAR per press, flags 0x114e/0x14e -- both
shapes the pre-guard handler takes).  Growth followed the presses
inconsistently, and the log says exactly why -- the guard written
an hour earlier was itself the villain:

    prompt grow lines 2 h 56          <- first press: perfect
    prompt export mismatch q=5 exp=6  <- every read after

- **The box counts a trailing hard break in two different coins**:
  MLM_QUERYTEXTLENGTH counts it as one character ("1234" + break
  = 5) while MLM_EXPORT materializes the full CR/LF pair (6).
  Deterministic, every read -- the shape of the truth, not a lie.
  The mismatch guard refused exp != n, discarded honest reads, and
  growth waited on the release valve; worse, every new keystroke
  satisfies the valve's reset condition, so a person typing after
  a newline re-armed the freeze indefinitely.  That is precisely
  "grows inconsistently."
- **Fix**: exp == n + 1 is believed and committed (clamp raised to
  n+1; gMleBuf has two bytes of headroom).  The mismatch guard now
  fires only on answers that are neither n nor n+1.  The line
  counter already counts a trailing break as an open empty
  paragraph -- the caret's new line -- and pmUnCrlf_ folds the
  pair for the submit path untouched.
- **Verified**: pmdrv/pmlib/pmexe green, 1523638 bytes 9:03p; the
  box display holds the verdict.

## The export counts breaks the query doesn't; the guard dies (2026-11-03)

The n+1 allowance lasted exactly one user session:

    prompt grow lines 3 h 76
    prompt export mismatch q=12 exp=14 run 1
    prompt export mismatch q=13 exp=15 run 2
    prompt export mismatch q=14 exp=16 run 1     <- keystrokes reset
    prompt export mismatch q=15 exp=17 run 2     ...it again

- **The rule, at last**: the query counts each paragraph break as
  ONE character; the export materializes every break as a full
  CR/LF pair.  `exp = n + (breaks)` -- one extra byte with one
  line, two with two.  No fixed tolerance can be right, and the
  mismatch guard was guessing with units it didn't share: it froze
  every read of any multi-line prompt, and only the release valve
  (reset by every keystroke) let growth through at random.  Two
  rounds of "grows inconsistently" were that guard.
- **The guard is deleted, not widened**: the two messages speak
  different currencies and neither is wrong.  The export's own
  count is the truth of what it wrote -- commit it, whatever it
  is.  What stays proven and load-bearing: arm the export at
  exactly n (asking more than the export's own count is the one
  thing answered with zero -- birth probe), and the control
  writes past a smaller armed cb without flinching (14 bytes
  against cb=12) -- so gMleBuf is now sized for the worst case,
  every character a break (2n+8).
- **The wobble guard survives**: it cross-examines two answers of
  the SAME message, where disagreement really is a miscount.
- **Verified**: pmdrv/pmlib/pmexe green, 1523446 bytes 11:33p; the
  box display holds the verdict.

## The chrome takes the theme; the button becomes a band (2026-11-04)

Two pieces of native chrome were ignoring the application they sit
in: the prompt was born CLR_BLACK on CLR_WHITE whatever the theme,
and the status line was a WC_BUTTON -- "a big button that covers the
bottom of the window", in the user's words, because that is exactly
what it was.

- **One attribute is the whole seam**: the app answers
  `pmKitWindowAttr()` with the palette attribute normal window text
  wears in the current theme -- classic 0x07, dark 0x87 (theme.cpp's
  own remap of exactly that byte) -- and the driver turns the two
  nibbles into RGB through a sixteen-entry table (the VGA palette;
  background index 7 reads white, which is what the classic page
  already shows).  MLM_SETTEXTCOLOR/MLM_SETBACKCOLOR, proven
  messages, carry them to the MLE; the status band reads the two
  variables at every paint.
- **Theme changes arrive live**: the native theme dialog calls
  `pmChromeRefresh()` after pmThemeApply -- prompt colors and status
  band repaint without a restart; birth reads the theme too, so a
  dark start is dark from the first frame.
- **The status strip is a window that paints**: class AtuiStatus --
  WM_ERASEBACKGROUND claims, WM_PAINT fills the theme background and
  WinDrawTexts the window's text left with a margin, vertically
  centered (timeserv's and pnt.c's shapes).  pmStatusKit writes the
  text and invalidates.  No WM_TEXTUPDATE: that message appears in
  no header and no sample on the mirrors, and a guessed message is
  how this file has GPV'd a box before -- the kit invalidates by
  hand instead, with two proven calls.
- **One PM-1.x reflex corrected on the way**: 32-bit WinBeginPaint
  takes a PRECTL, not a PAINTSTRUCT -- the file's own page paint
  said so, and the compiler said so louder.
- **Verified**: host gates 169/169 and 114/114 (app.cpp touched);
  pmdrv/pmlib/pmexe green, 1524545 bytes 1:34a; the box display
  holds the verdict.

## The screen never showed: flush without show (2026-11-04)

Three reports from the themed build -- prompt text gray instead of
white, "Enter does not submit", status band empty. The log and
screenshot11 say two of them are one bug and a half, and the half is
the biggest finding of the PM port so far:

- **VioWrtCellStr fills the buffer; VioShowBuf tells the window.**
  The flush pushed dirty rows into the associated page buffer and
  never showed them; only window events (first paint, resize,
  un-minimize) delivered a WM_PAINT, and WM_PAINT shows the whole
  page -- so every screen the user ever saw in a PM session had been
  drawn by a resize.  Enter DID submit (log: entry submit len=4,
  twice); the appended transcript lines were in the buffer,
  invisible.  flushScreen now ends with the VioShowBuf half of the
  pair, eFTE's habit -- and the honest explanation for why "the
  transcript updates" was never verified in any PM session until
  now.
- **The delete that deletes nothing**: MLM_DELETE(0, 65536) --
  mcispy's shape -- is refused outright on this box for over-running
  the text: screenshot11 shows the prompt still holding "2314..."
  after "2314" was submitted, and the second Enter submitted the
  same four characters.  pmrexx deletes by exact size
  (pmrexx.c:837); the exact size here is the byte count less one
  per CR/LF pair, and a non-zero answer now logs clear failed.
- **The band's one sentence is driver-owned now**: pmStatusKit
  writes a local buffer and the paint reads it -- no window-text
  store in between.  And its first words were a construction-order
  trap: the application object (which pushes the provider status)
  is built before the screen exists, so that push hit a null kit
  and evaporated; the driver asks for it back -- pmKitStatusRefresh
  -- right after installing the kit.
- **White, and witnessed**: foreground nibble 7 is 0xFFFFFF (the
  engine draws attribute-7 text white; 0xA8A8A8 read dim against
  the page), and a refused submit says so on the band instead of
  looking like a dead Enter.  Probes added: flush refuse (sizes
  named), dirty/runs on the wait heartbeat, status push count.
- **Verified**: host gates green; pmdrv/pmlib/pmexe green,
  1525415 bytes 2:56a; the box display holds the verdict.

## The empty-string hand-over (2026-11-04)

The 2:56a build's probes answered the submit question exactly -- and
the answer was a re-entrancy bug with a perfect fingerprint:

- The band pushed `len=14`: **"submit refused"**. The driver's
  `entry submit len=4` was real, but `submitMessage_` received an
  **empty string** and took its silent `msg.size() <= 0` exit.
- The culprit line: `gMleBuf[ got ] = '\0'` in the read. The submit's
  own `MLM_DELETE` fires `MLN_CHANGE` at the group; the group's poll
  answers *synchronously, inside the delete*, reads the just-empty
  field, and its zero-byte export writes `'\0'` at `gMleBuf[0]` --
  while `pmPromptSubmitNow_` is still holding `gMleBuf` for the
  hand-over.  The log order is the crime scene: submit len=4, then
  an empty read at len 4, then the delete's own log line, then the
  refusal.
- The fix: the submit text is **copied to `gSubmitBuf` before the
  delete**, and `pmPromptPoll` stands down while `gInSubmit` is set.
  Notifications can knock; nobody answers while a hand-over is in
  flight.
- **`MLM_DELETE`'s MRESULT is a count, not a status**: `r=4` for 4
  characters deleted -- what this round's log called "clear failed"
  was the first successful clear the box ever gave.  The exact-size
  delete works; the accusation is reworded to `clear r= chars=`.
- The heartbeat said `runs=49` frozen for 3000 beats: tvision had
  written nothing all session -- which exonerates the flush and the
  show (they work when asked) and convicts the refusal (nothing was
  ever appended to draw).  appendStatus does paint -- its throttle
  (`streamMayWait_`) requires an open block and status blocks are
  born closed.
- Next witness: if the endpoint is not configured, the transcript
  will now actually say `(no provider configured - Alt-P)`; if it
  is, the first live turn streams to the screen.

- **Verified**: pmdrv/pmlib/pmexe green (host gates untouched --
  driver-only change); the box display holds the verdict.

## The letterless band (2026-11-04)

Screenshots 11 and 12, read side by side, say the status band has
never drawn a glyph -- not the provider status, not even its birth
word.  The fill works (the band is theme-gray); only the text is
missing.  The difference between the working timeserv call and
ours: its WinDrawText runs on a `WinGetPS` presentation space
(udtime.c:155), and ours on the PS that `WinBeginPaint(hwnd, 0)`
manufactures -- a PS with no system information, on which
WinDrawText draws *nothing at all, silently*.  (WinFillRect, which
takes its RGB directly, is why half the paint did work.)  Watcom
1.9's headers carry WinGetPS but neither WinSetParamPM nor
SPM_HPSYSTEM, so the pairing goes through WinGetPS.  A capped
`status paint WxH cch=N` probe joins the log to confirm the paint
itself runs.

The 14:23 log ran that paint -- 654x22, cch=79, WinGetPS and all
-- and still drew nothing, so the next probe asked WinDrawText
itself: `n=0 err=81001` -- 0x80000 class bits over
**PMERR_INVALID_HWND (0x1001)**: bare color values send
WinDrawText down a system-information path this PS cannot answer.
(The palette-index theory died on the way to this: the documented
RGB crossing is `GpiQueryColorIndex(hps, 0, rgb)`, and eFTE never
passes colors at all -- g_pm.cpp:798 draws with **DT_TEXTATTRS and
0,0**, the PS's own attributes.  That is the combination now
shipped: theme RGBs crossed to indices through GpiQueryColorIndex,
GpiSetColor/GpiSetBackColor/BM_OVERPAINT on the PS, WinDrawText
with DT_TEXTATTRS, its font the PS default.  GpiSetDrawMode -- the
DM_DRAW theory's hammer -- is absent from Watcom's GPI library, as
WinSetTimer was from pmwin.)

## The group that never painted (2026-11-04)

The dual query settled the resize artifact and taught a new quirk:

- **`WinQueryWindowRect` on this box answers size, not position**
  -- every child reads (0,0,w,h) regardless of where it stands.
  `WinQueryWindowPos` is the authority, and it says the tiling is
  perfect: status (0,0), entry (0,22), page (0,58), every step of
  every drag correct.  The first tile probe's alarming "everything
  at y=0" was the lying query, not a failed move.  (It does no
  harm in the paints, which want the window's own coordinates --
  but it is a loaded footgun for anyone who reaches for it.)
- **A group window gets no background from PM.** With the tiling
  correct, the fossils of screenshots 13/14 (status text riding
  the entry strip, a scrollbar arrow stranded in the band) are
  simply regions a child vacated mid-drag that nobody owned: the
  group never painted them, and stale screen bits stayed.  The
  class already had CS_SIZEREDRAW -- the invalidations were
  arriving at a window procedure with nothing to answer them.
  pmGroupProc now answers WM_PAINT (fill the client with the
  theme's strip color), WM_ERASEBACKGROUND becomes an honest
  claim, and each tiling invalidates the group so every vacated
  sliver gets its fill.

## The band's fill that never filled (2026-11-04)

"The background stops at 'thinking'" decoded the last color
complaint completely: `WinFillRect` with a raw RGB (0x545454) is
**another silent no-op of this box** -- and always was.  The dark
band I had been citing from screenshots 12-14 was never painted by
the fill: it was the text's own background rectangle, the one the
DT_TEXTATTRS/BM_OVERPAINT pair draws tightly around the glyphs --
which is exactly why it ends at "thinking".  (The corruption fix
survived for the same honest reason as the group paint's
validation, not its fill.)

The band's look went to where the user pointed and where OS/2
convention agrees: the system theme.  Both fills (band and group)
now pass **SYSCLR_WINDOW** -- the color spec WinFillRect actually
understands, timeserv's pairing -- so the status area matches the
frame and no seam can show; the text is black, its GPI colors the
nearest palette indices with the background crossed from the
system's real window color through GpiQueryColorIndex.  White-on-
theme-gray was fighting the desktop; the desktop won, correctly.

## The five-second window (2026-11-04)

"5-6 seconds between clicking close and atuipm closing" was the
force-exit watchdog (kQuitForceMs = 5000) paying out in full every
single session -- the logs end `quit key sent` ... `force exit` with
the app never leaving the loop.  The closed window asks the app to
quit by injecting Alt-X, and Alt-X was bound to **nothing**: the
cmQuit hotkey lives in the TStatusLine, and the windowed front's
initStatusLine_ returns 0 (the native band replaced it).  The
kAltCommands table that proves the mechanism works (Alt-I opens
settings through it) had Alt-H/Alt-A/Alt-X "deliberately absent --
the status line binds those for every front", which was false for
exactly this front.  The table gains the three orphans; close,
File-Exit, Help and about all answer at once.  Diagnosis by reading
the TKey normalization table (scan-with-no-character codes imply
Alt, so injected chords do match hotkeys -- the encoding was never
the problem; the binding was) and by the one number that never
moved: five seconds, every time.

Bridge footnote from the same hunt: `build --batch-args one src\...`
needs the target in ONE quoted argument; split, the tool errors
usage while the pipeline's exit status sails on and a stale-object
relink wears the timestamp of a fresh build.

## The scroller that could not scroll (2026-11-04)

All three PM scroll complaints -- no follow, dead scrollbar, PgUp
answering nothing -- were one class of bug with two doors. The
windowed desktop builds its transcript with **no tvision scrollbar**
(the native one is the driver's), but `TScroller::scrollTo` is a pure
scrollbar conversation: it sets the bar's value and lets scrollDraw
read it back into delta.  With the bar null every call met a
do-nothing null-guard -- the stream's follow, the page keys, the
wheel, even the thumb's direct `scrollToLine`.  And worse:
`TScroller::scrollDraw` reads a missing bar as **zero**, and
changeBounds calls it on every resize -- so the prompt growing
quietly pinned the view to its top.  TranscriptView now owns a
scrollTopTo: the bar's path untouched, the barless path moves
delta.y and repaints; scrollDraw answers the same with delta as the
truth.  The second door: the PgUp gate tested the tvision focus
against three views, and on the windowed front none exists -- the
transcript declines focus by design, the prompt and bar are never
created -- so injected page keys died at the gate; the front passes
it by policy, since whoever sends those keys means the transcript.
Unix never lost the bar path; its "partial" following is the
streaming layout's 120 ms throttle, unless measurement says
otherwise.

## The desktop pair: screenshot and windows (2026-11-05)

Eyes, first; hands later.  A new seam, `src/platform/screen.h`:
capture the screen or one window to a BMP, and enumerate windows
(handle, geometry, title, class, active/iconic).  Backends self-guard
and are selected by defines, the thread-seam way: `screen_x11.cpp`
(ATUI_HAVE_X11, from `find_package(X11)`, option ATUI_X11, every
non-Apple UNIX), `screen_mac.cpp` (ATUI_HAVE_MAC_CAPTURE, always on
Apple: shells to `/usr/sbin/screencapture -x -t bmp`), and
`screen_none.cpp` when neither answers.  The two tools register **only
where the capability does**: a model should never be handed a tool
whose machine has no screen.  `windows` is read-only and runs free;
`screenshot` asks every time (subject is the screen itself, not the
output path, so no policy can reason it away).

Host gates: 179/179 net, 124/124 no-transport -- ten new cases cover
the BMP writer's bytes (54-byte header, padded bottom-up BGR rows),
the reader's two header kinds (Windows 40-byte and the 12-byte
OS/2 COREHEADER with signed, top-down height, which is what macOS
actually writes for `-t bmp`), the window query, the listing's folded
text.  The portable files are `-std=c++98 -pedantic` clean; Watcom
1.9 compiles the whole new directory with no warnings and relinks
both executables (build.cmd grows a src\platform loop; on the box the
none-backend is live until the PM one lands, so no tools register
there yet and nothing changes).

Measured on the Mac against XQuartz, the only live X server within
reach -- and it disagreed with the plan, so the plan moved:

*   `XGetImage` on the **root** returns BLACK under XQuartz even with
    two windows up: macOS's WindowServer composites and the X server
    never owns a root framebuffer there.
*   `XGetImage` on the **window** returns its real contents under the
    same compositor (xterm's cells, its scrollbar bevels; 152
    distinct colors from a 484x286 grab).  captureWindow therefore
    reads the window, not the screen rectangle under it: window
    contents beat a guarantee about stale pixels, and on compositing
    Linux servers the redirected pixmap is current anyway.
*   `WM_STATE` is not a predefined atom (Xatom.h really has no
    XA_WM_STATE); the ICCCM makes the WM intern it, so ask with
    `XInternAtom(..., False)` and None honestly means "nobody has
    states".  Same guard for `_NET_ACTIVE_WINDOW` / `_NET_WM_NAME`:
    a property request with atom None is a protocol error.
*   Titles come UTF-8 from the desktop regardless of any terminal
    codepage, so the listing folds with `foldToAscii` (always), not
    `foldForTerminal` (platform-maybe).

Known, by architecture rather than surprise: a first capture from a
terminal on macOS needs Screen Recording permission and otherwise
succeeds with a black picture; Wayland without XWayland has nothing
for an X11 backend to open, and says so; XQuartz screen capture
stays black for the root-framebuffer reason above -- Mac builds get
the macOS backend anyway.

Try it on a Linux box (X11 session): `cmake -B build` should report
`Found X11`, then start atui and ask the model to list the windows;
one approval, and a BMP lands as `atui_shot_1.bmp`.  The OS/2 PM
capture (DevOpenDC/BitBlt over WinGetPS, Gotcha!'s proven recipe) is
the next phase; then the hands half -- launch, keys, clicks.

## The PM backend lands: eyes on the box (2026-11-05)

`screen_os2.cpp` joins the desktop seam, and the first round lands
with the probe (`tools/os2/probe_pmcap.cpp`, `build.cmd pmprobe`)
asking every question of the live box before anything shipped.  What
the box answered:

*   **Capture works from the telnet session.**  WinInitialize returns
    an anchor, and the whole Gotcha! recipe -- DevOpenDC(OD_MEMORY,
    "Display") -> GpiCreatePS(GPIA_ASSOC) -> GpiQueryDeviceBitmap-
    Formats -> GpiCreateBitmap -> WinGetPS -> GpiBitBlt(SRCCOPY) ->
    GpiQueryBitmapBits -- runs clean from an IFS session on this eCS.
    The PM rule (never start a PM *application* from telnet) stands --
    that is the message loop's problem, not the API's -- but a probe
    that queries, grabs and exits is safe, and it is how this phase
    was measured without touching the box's keyboard.
*   The device answers **one packed plane at 32 bits**; rows come
    bottom-up, bytes B-G-R, and the flip to the BMP writer's order is
    the only translation in between.  The recipe's 16->24 quirk stays
    in for the drivers that need it.
*   Enumeration hangs off `QW_TOP` (first child) plus `QW_NEXT` --
    these headers have **no QW_CHILD at all**, and none is needed.
    `WinQueryClassName(HWND)` names what it finds: XWPCenterFrame,
    wpFolder window, AltTabWindow, numeric frame classes.
*   **Titles live on the client child, not the frame.**  Every frame
    read empty (measured); the first non-empty child text is the
    title, and both probe and backend read that way.
*   `WinIsWindow` takes the anchor too in Watcom's headers --
    `WinIsWindow(hab, hwnd)`, an argument the Warp-era references
    leave out until the compiler says otherwise.
*   A global focus query (WinGetFocus) is Warp 4 territory and absent
    from the headers this port links, so PM listings carry no ACTIVE
    marker.  A feature, not a gap: nothing pretends.

And the hunt the probe itself needed: the first grabs came back near-
black with a scattering of white pixels, then the "taskbar" grab came
back uniformly black, and both were correct.  `win #0` was
ECSBALL_SCREENSAVER_CLASS at full screen -- **the box was screensaved,
and the sparse white pixels were the bouncing-ball animation itself**.
The capture reads what the framebuffer holds, the framebuffer was
showing a screensaver, and the evidence was in the picture the whole
time; color-diversity counts, not brightness, became the probe's pass
test from that moment.

Wiring follows the driver's own pattern: `pmdrv` compiles the one file
with -DATUI_HAVE_OS2_PM into obj\pm (inert in the VIO tree, as every
backend file is everywhere it is not for), and `pmexe` links it in
while **dropping obj\at\screen_none.obj by name** -- both backends in
one link is the duplicate-symbol duel this build refuses loudly.  A
missing obj\pm\screen_os2.obj stops the link with instructions rather
than a surprise.  Host gates unchanged: 179/179 net, 124/124
no-transport; pmdrv/pmexe RC=0, atuipm.exe now answers `windows` and
`screenshot`.

At the box's own display: start atuipm, and the model sees the desktop
-- ask it to list the windows, then to capture one.  This is the first
build where the PM image has eyes; the hands (launch, keys, clicks)
are the next phase.

## The maroon chip: inline code goes dark-on-dark (2026-11-05)

The box's first tool-call table came back with `` `class` `` spans
rendered as unreadable maroon (screenshot15). The dark theme's
`rCodeInline` was brown-on-dark-gray -- every other role in that table
is a *bright* foreground because the table says so in its own comment,
and the old contrast test (fg != bg) cannot see the difference between
"different" and "readable".  Brown's bright value is yellow, which is
what rString already uses on that gray; that is the chip now.

The test grew the rule the box taught: role colors are graded on
*brightness gap*, not difference -- against the page palette the OS/2
driver actually renders in the legacy model, against the explicit RGB
of the dark theme in the modern one (the modern classic theme is
palette-index colors by design, its brightness belongs to the
terminal).  Dim roles -- reasoning, quotes, strike, comments, the
separator -- keep the right to recede, but a gap of 10, not zero.
The test's first run caught a bug in itself (a helper returning `bool`
where an absolute gap was wanted), which is the usual service a
test gives on its first day.

180/180, 125/125; theme.cpp + pmexe RC=0 on the box.

## The black window: a per-window PS photographs nothing (2026-11-07)

The first PM captures of the atuipm window itself came back pure
black, while the same code aimed at the whole desktop worked.  The
probe answered: a `GpiBitBlt` done through a PS created from the
target window sees only what that window has painted into its own
paint context -- and a TVision window painted through the driver's
group picture never appears there.  The shipped recipe (screen_os2.cpp)
takes `WinGetPS(HWND_DESKTOP)` instead and clamps the requested rect
to the screen, which photographs whatever is on the display at those
coordinates -- the target included.

## The hands probe: what survives posting and what kills (2026-11-07/08)

pmdrive (tools/os2/probe_pmdrive.cpp) asked, against live windows,
which message-level doors can be used to drive an application.  What
it measured, all of it on the box:

* `DosStartSession` from the telnet anchor: a foreground request
  answers 457 (ERROR_SMG_START_IN_BACKGROUND); a background start
  runs, its windows enumerate and close -- and never appear on the
  visible screen.  Sessions that do not own the display produce
  invisible programs, and any tool that launches must say so.
* `WinSetFocus(HWND_DESKTOP, hwnd)` works cross-process (rc=1) --
  except against secure windows (0x81037; the ECSBall screensaver was
  sitting on the box stealing every key until it was disabled.  Any
  key-injection test without checking for the screensaver tests
  nothing).
* Key injection ground truth, captured from the PM driver's own pump
  while a human typed: physical WM_CHARs arrive with
  `mp1 = scan<<24 | 0x011005` (keyups carry 0x40 in CHAR1) and
  `mp2 = char` (down).  `WinPostMsg` with a hand-made KC_CHAR word
  does land -- a posted 'B' plus a verbatim-physical 'h' appeared in
  the app's prompt in pixels.  Delivery is not the problem.
* The problem is dispatch.  Injected WM_CHARs into the driver's own
  MLE (WC_MLE, class `#10`) intermittently kill the process inside
  `WinDispatchMsg` -- instrumented with pre-dsp/post-dsp trace around
  the call: the log stops mid-corridor, no trap door file, nothing.
  Five instances died across two days; the same byte sequences that
  killed one instance survived minutes on another; a verbatim replay
  of a physical keydown that had survived pid 164 killed pid 217 on
  its first message.  Second backspace on an empty prompt was caught
  killing once.  Roughly one in ten injections is fatal, the shape of
  the message does not predict it, and physical keys never do it.
  Conclusion, load-bearing: **do not dispatch WM_CHAR into a foreign
  toolkit control.  There is no safe character door at message level,
  and any tool that offers one offers a coin flip.**
* Corpse windows: a wedged app keeps its frame enumerable, focusable
  (WinSetFocus returns 1!) and postable, and its last framebuffer
  image keeps photographing like a live UI.  Liveness can only be
  proven from the pump's own log (atuipm.run.txt: kmsg/wait lines
  advancing), never from window APIs and never from pixels.
* `WinSetWindowText` and `WM_COMMAND` to plain windows and dialogs
  survived full probe barrages (the E target).  Pointer-carrying
  control messages (MLM_EXPORT with a buffer) are out: PM marshals
  pointers for system messages only, and MLM_QUERYTEXTLENGTH answers
  constant zero on this box anyway.

## The hands seam: app_* tools (2026-11-08)

What the measurements above allowed is what shipped: platform/appman.h
-- capabilities answer first, tools register only under yes -- and
appman_os2.cpp offering launch (DosStartSession, foreground with a
reported-foreground/background answer), close (WM_CLOSE), click
(WM_COMMAND with the control's QWS_ID and notification 0x0100),
set_text (WinSetWindowText, the marshaled door), one expert escape
hatch (app_send_msg, value-only parameters, landmines written into
its description), and app_wait (capped at 15 s).  All six require
approval; app_launch's subject is the program path, which is what
makes the always-allow gesture mean "this program", not "any".
There is deliberately no typing tool.

Watcom field notes from the splice: the no-pause start option is
spelled SSF_TRACEOPT_NONE in Watcom's bsedos.h (there is no
SSF_TRACEOPT_NOPAUSE; tracing is the pause); FILE lives inside std::
and outside it not at all (run_command_tool.cpp already kept that
comment).  The duel guard again: *_none.obj stays out of the PM link,
appman_os2.obj compiled with -DATUI_HAVE_OS2_PM goes in, one backend
per image.

Gates: 184/184 and 129/129 on the host (four new appman tests --
handle parsing and the promise that a bad argument never reaches the
machine); `atui`, `pmdrv`, `pmexe` RC=0 on the box, atuipm.exe relinked
with the seam inside.  Still to verify live: WinSetWindowText against a
LIVE MLE (only corpses ever answered it), and a launch-and-watch round
trip against C:\OS2\E.EXE from inside atuipm at the box's display.

## The model learns where it is: the host brief (2026-11-08)

Observed in the field: given OS/2 hands, the model still reached for
`ls` and `/dev/null` -- its training data outweighs a tool list that
never says what machine this is.  Two lies made it worse: the chat
request carried no system message at all, and run_command's schema
said "POSIX sh syntax" on every platform.

core/hostenv.cpp now states the compile-time truth -- name, shell,
idioms, the commands that do not exist, worked backslash path -- and
chat_turn prepends it as a system message to every request (prepended
at send time, never stored in the history, so no conversation can
carry a stale copy).  run_command's description and schema now name
the real interpreter per platform.  The OS/2 paragraph is deliberately
the long one: absence is inferred badly from generalities and well
from a list.

Gates: 189/189, 134/134 host; atui/pmexe RC=0 on the box (Watcom
compiles the OS/2 branch clean; the box build ships tests OFF, so the
OS/2 text is compile-verified there and runtime-asserted where the
tests build).

## Options > Prompts: the agent's words become a setting (2026-11-08)

The host brief rode every request as a built-in sentence; this makes
it a user-facing thing.  core/hostenv.h gained AgentPrompts -- the
brief's veto and up to six instruction lines -- and buildSystemMessage(),
which chat_turn now sends instead of the bare brief: the brief if
wanted, then the user's lines under a "User instructions:" heading
that names whose voice they are.  Both off really means silence: the
request carries no system message at all.

Storage is [prompts] in atui.ini: host_brief (only `false` is
written; true is the default) and extra1..extraN -- numbered keys,
because an INI value is one line and the dialog, the file, and the
assembly all agree the lines are the unit.  saveAll rewrites the
section whole so a deleted line cannot survive under old numbering.

UI: Options > Prompts (Alt-R) in both fronts -- the tvision dialog
(checkbox plus six fields) and the native PM twin (menu item 1107,
DLGTEMPLATE 906, pmPromptsSnapshot/Apply across the pmdialogs.h seam,
which grew exactly the one field it was designed for).  Six lines
because that fits a 25-row screen everywhere atui draws one, so the
dialog is a complete editor, not a window onto half the file.

Field note: Watcom's WinQueryDlgItemText wants (hwnd, id, length,
buffer) -- the length comes third no matter what the neighboring
query calls do.

Gates: 190/190 and 135/135 host (assembly test: headings, blanks are
air, veto, silence); atui/pmdrv/pmlib/pmexe RC=0 on the box, the 45
pmdlg warnings checked and all pre-existing tvision header noise.

## The prompt file: more lines than a dialog can hold (2026-11-08)

Six fields were the wrong container for instructions written to a
model: the lines move to a file. [prompts] keeps three pointers --
host_brief, file, editor -- and the words themselves live in
"atui_prompts.txt" beside the config file (or wherever file= says).
The Options > Prompts dialog becomes a reader: path, count, first
three lines, and the two verbs that matter -- Edit in editor, Reload.

The editor is the machine's own: $EDITOR on Unix (vi if silent),
e.exe on OS/2, notepad.exe on Windows, overridable by editor=. The
spawn is the C library's system(), and the platform's shape decides
the rest: a Unix editor is synchronous, so the app reloads when
system() returns and repaints the screen the editor scribbled on;
e.exe arrives with its window and its work still ahead, so Reload is
the user saying when the file is worth reading again. The dialog's
OK carries the checkbox only -- a settings save must never race an
open editor for the same bytes.

Header notes from the Watcom round: BM_CLEARCHECK does not exist in
PM (check the state, and on a mismatch send BM_CLICK, the correction
a user would perform); TStaticText in tvision is immutable, so a
refresh replaces the view; and eFTE's PgmInputs-as-args is a
pipe-redirection trick for cmd.exe children, not a launch door --
system() through cmd.exe reaches e.exe with a path argument fine.

Gates: 196/196 and 141/141 host (six new promptfile tests: quoting
both dialects, preview fitting, ensure-spares-existing, CRLF and
interior-blank reading, the editor default never empty);
atui/pmdrv/pmlib/pmexe RC=0 on the box, the 906 template now verbs
and statics instead of six entries. The Edit button's live behavior
at the box's display (window focus, any cmd flash) is the next
console acceptance item.

## Sessions: conversations you can leave and come back to (2026-11-12)

File > Sessions (Alt-N on both fronts) opens the list of conversations
this run holds.  A session is the pair that switches together: the
transcript's blocks and the model-side ChatTurn -- so "the other
conversation" means the same thing to the screen and to the model.
The dialog lists them (ordinal, title, a marker on the one you are
in) and offers New, Rename, Delete, Switch; New also visits, Delete
never empties the app (the last session's seat resets fresh), and the
first message of a session renames its "Session N" to the first forty
columns of what was actually asked (titleFromText, whitespace
collapsed, cut marked with ~).

Everything that changes sessions refuses while a reply is in flight:
the pump writes into whatever transcript is on screen, and a switch
mid-turn would land an answer in the wrong conversation.  The refusal
says so rather than queueing a wish.  Sessions live in the run; a
restart starts clean (persistence is the obvious next guest, and the
store was shaped so a save is just blocks + titles out to a file).

Field notes from this round: `find('\n')` returning npos is not the
end of a string -- a loop `for (i != nl)` walked off it and the new
title test caught it as a segfault before anything shipped (this is
the test doing its job: the crash was impossible in every case the
first four test lines covered).  PM details reused whole: the undo
dialog's list box idiom (LM_INSERTITEM rows, the row ordinal as
identity because list boxes sort), and the kit table grew one field
in one place with its twin.

Gates: 203/203 and 148/148 host (seven new: store seat arithmetic,
the never-empty rule, the cap, title cuts); atui/pmdrv/pmlib/pmexe
RC=0 on the box, DLGTEMPLATE 907 in the image.  Console acceptance:
Alt-N, ask something in session 1, New, ask elsewhere, Switch back --
the transcript should swap and the model should remember only its own
session's thread.

---

## atui builds, links and runs its self-test on Windows (measured 2026-11-22)

The first time any of this code has been in front of an MSVC. Target: Windows
10 Pro 10.0.19045, **32-bit**, VS2017 Community (MSVC 14.16.27023, `_MSC_VER
1916`), CMake 3.31.12, Ninja 1.13.2. Build dir `C:\Users\stash\atui-build`,
scripts in `tools/win/`, source synced one way from the Mac.

`__cplusplus` from MSVC 19.16 is **`199711L` by default** -- the honest C++98
answer, with no `-std=` flag and no `__GNUC__`-compatible lie. It is the friendlier
default for the `gate98` rule than clang's `gnu++14`, and worth knowing before
anyone reaches for a flag to force it.

**Two traps, both about 32 bits.** VS2017's bundled `ninja.exe` is a **64-bit
executable**, and a 64-bit exe cannot run on a 32-bit Windows: CMake reported it
as `'ninja.exe' '--version' failed with: unknown error`, which names no cause.
`py -m pip install ninja` supplies a 32-bit one from the `win32` wheel and the
message goes away. The second trap is quieter: `env.bat` wrapped `vcvarsall` in
`setlocal` and re-exported only `PATH`, so `LIB` and `INCLUDE` died with the
scope -- everything compiled (the test file needs no headers) and the link failed
on `LNK1104: cannot open file 'kernel32.lib'`. A script whose whole job is to
change the caller's environment must not scope it.

**Compile errors: two files, and one kind.** `_getpid` is in `<process.h>` on
MSVC, not `<io.h>` (`journal.cpp`). Everything else was the test suite: `setenv`
and `unsetenv` do not exist on Windows, `_mkdir`/`rmdir` need `<direct.h>`, and
one `std::string r` was declared inside a `#if !defined(_WIN32)` block that ten
later lines used. The env calls now go through `set_env()`/`unset_env()` in the
harness, next to the `makeDir()` that already solved the same problem for
directories -- a platform branch per suite is how a platform quietly stops being
tested. One warning, also worth the note: redeclaring `extern char **_environ`
collides with MSVC's `<stdlib.h>`, which defines `_environ` as a macro onto
`__p__environ()` for the DLL runtime, giving `C4273 inconsistent dll linkage`.
The OS/2 branch of that same file already documented exactly this reasoning; the
Windows branch had not read it.

**Result:** `atui.exe` links, 1,921,024 bytes Debug, **no warnings from atui or
tvision sources**. `--self-test` over SSH first ran **137 passed, 7 failed**;
after the two test-portability fixes below it is **140 passed, 4 failed**. The
suite runs headless, which is the reason to keep believing SSH as a transport --
the TUI itself cannot run there at all.

**Why none of this had ever been seen on OS/2**, which is the natural question
about a Windows-only-looking bug: **the self-test suite is not compiled on OS/2
or DOS** -- 200 KB of test code is not something a 300 KB target ships, which is
what `gate98.py`'s comment says and what `build.cmd` does. These tests have run
on exactly two hosts: POSIX, and now Windows. Nothing here contradicts OS/2
experience, because there was never any.

**Four remaining failures:**

| fails | what it is |
| --- | --- |
| `tool: run_command basic` (rc=-4) | stderr merging. The check runs `echo boom 1>&2`, a POSIX shell spelling; under `cmd.exe` the word never reaches the captured handle. A real difference in what the tool does on Windows, not a test artefact. |
| `permission: paths` (-14), `permission: deny list` (-300), `permission: decide file calls` (-7) | the permission model -- the thing `WINDOWS_PORT.md` predicted: two of its three POSIX-only checks are compiled out under `_WIN32`, and separators are mixed between the test root and the calls. |

**Two fixes, and the lesson is in how they were found.** Three tests (`edit_file
first/all`, `edit_file errors`, `journal: edit_file writes behind it`) failed for
**two independent reasons that hid each other**:

1. `toolTmpPath()` built its path from `TMPDIR`, falling back to `/tmp`, and
   Windows has no `/tmp` -- and `toolWriteFile()` did not check that the write
   worked, so the fixture silently never existed and the test failed as "edit
   produced the wrong text". `tmpIniPath()` three hundred lines away already read
   `TEMP`; the rule had been written three times and only the copy that omitted
   `TEMP` was affected. Now one `temp_dir()` in the harness.
2. The tests concatenate a path into a JSON literal, and a Windows path is full of
   backslashes, which are JSON escapes. With `/tmp` there were no backslashes, so
   fixing (1) *alone* put them back at 7 failures -- which is how the interaction
   got noticed. The paths now go through a `json_str()` in the harness.

`toolWriteFile()` now prints `self-test FIXTURE UNWRITABLE <path>` when the write
fails. The test fails either way; the point is that it fails honestly, because the
alternative is what just happened -- a wrong diagnosis written down.

**One finding that is not about the tests, and wants a decision.**
`json_args.cpp:82` is `default: out += e; // lenient`: an unrecognised escape
keeps the character and **drops the backslash**. So a model emitting
`{"path":"C:\Users\stash\x.txt"}` -- invalid JSON, but the single most common way
models write Windows paths -- decodes to `C:Usersstashx.txt`. Not an error, a
wrong path, and on a tool that can also create files that means a stray file in
whatever the working directory is. `json_extract.cpp`'s reader does the same. On
POSIX this is unreachable because there are no backslashes to get wrong. Preserving
both characters for an unknown escape (`out += '\\'; out += e;`) would make these
paths arrive intact and loses nothing, but it is a cross-platform parser policy
change, so it is a decision rather than a fix made here.

Gates: `gate98.py` is at **2 diagnostics on this tree and was at 2 before the
change** (`settings.cpp` unused variable, `app.cpp` sign compare -- pre-existing,
not Windows damage), so nothing here has moved the language level. Not yet done:
`ATUI_HAVE_NETWORK=ON`, which is what puts `sock_win.cpp` in front of a compiler
for the first time.

**Measured: what `_popen` captures, and why `2>&1` is the wrong idea**
(`atui-probe/probe_popen.cpp`, MSVC 19.16, x86, run over SSH):

| command | rc | captured by `_popen(..., "r")` |
| --- | --- | --- |
| `echo hello` | 0 | `hello\n` |
| `echo boom 1>&2` | 0 | *nothing* |
| `echo boom 1>&2 2>&1` -- what atui sends | 0 | *nothing* |
| `echo boom 2>&1` | 0 | `boom \n` |
| `type nosuchfile_zzz.txt` | 1 | *nothing* |
| `exit 3` | 3 | *nothing* |

Two things follow. `cmd.exe` applies redirections left to right, so after
`1>&2` the second `2>&1` points stderr at what is already stderr and nothing
reaches the pipe -- the merge at `run_command_tool.cpp:418` cannot work as
written. And a command that fails for a reason the shell reports (`type` of a
missing file) produces **`rc=1` with empty captured output**, the message having
gone to the console: the model is told a command failed and never told why, while
the text lands on the terminal underneath the TUI. Neither is fixable by choosing
a better spelling, because whether the child's two handles go to the same pipe is
a handle-assignment question. `CreateProcess` with `hStdError` set to the output
pipe hands the merging to the OS and also returns the process handle that the
deadline and a killable process group need.

**Measured: `\u` is not decoded by the network reader, on any platform.**
`case 'u'` appears in `src/tools/json_args.cpp:62` and in neither of the two
string readers in `src/net/json_extract.cpp` (their `default:` arms keep the
character and drop the backslash), so a model answer containing `caf\u00e9`
arrives as `cafu00e9`. This is not Windows-specific and would not have been found
by treating any of this as a porting problem: it was found by reading the escape
handling once, looking for the backslash. `json_extract.cpp` has two decoders that
have already drifted from each other (`\/` present in one, absent in the other,
same outcome) and neither shares code with `json_args.cpp`; three decoders is how
one of them came to be missing a case.

## One JSON string decoder (W1)

Three decoders became one: `core/jsonstr.{h,cpp}` is now the only place a JSON
string literal is decoded, and the tool-argument reader (`json_args.cpp`) and both
network readers (`json_extract.cpp`, including the one that was inline in
`deltaContent`) call it.  What that changes in behaviour:

| input | before, tool arguments | before, network readers | now |
| --- | --- | --- | --- |
| `caf\u00e9` | `café` | `cafu00e9` | `café` |
| `\uD83D\uDE00` | two 3-byte halves, not UTF-8 | `uD83DuDE00` | one 4-byte code point |
| `C:\Users\stash` | `C:Usersstash` | `C:Usersstash` | `C:\Users\stash` |
| `\u00` | fails, text lost | `u00` | fails, `\u00` kept as written |
| `"half a strin` | fails, text lost | `half a strin` | fails, text kept |

The second row is the same carelessness as the first, one step along: encoding
each half of a surrogate pair as three bytes is CESU-8, which is not UTF-8, so an
emoji reached the terminal as two broken characters.  The last two rows are the
other half of the design: a decoder reading a stream it does not control keeps the
text and *reports* the damage, instead of choosing between losing the message and
silently altering it.

Unknown escapes are accepted rather than reported, deliberately. `C:\Users\stash`
is not well-formed JSON, and a tool call carrying it should work rather than fail
on a technicality; `decodeJsonString` returns true for it. A `\u` that is not a
code point, a lone surrogate, and an unterminated literal are reported false.
The limit is stated in the test that asserts it: `\t` *is* an escape, so an
under-escaped `C:\temp` stays `C:` and a tab, and no parser can do otherwise.

    build/     (network ON)   205 passed, 0 failed     was 203
    build-off/ (network OFF)  149 passed, 0 failed     was 148
    tools/gate98.py           2 diagnostics in 2 files -- unchanged, both
                              pre-existing (settings.cpp unused variable,
                              app.cpp sign compare)

New tests: `json: string decoder` (always built), `net: json escapes` (network
build; it puts an under-escaped Windows path through `delta.tool_calls` and then
through `jsonStringArg`, because arguments are decoded twice -- once off the wire
and once out of the JSON text they arrive as -- and both have to hold).

**One thing I expected to find and did not.** `parseToolCallFrags` decodes each
chunk's `arguments` and `mergeToolFrags` concatenates the decoded pieces, which
reads like an escape split across two chunks surviving as a literal `\n`.  It
cannot: `SseStream::feed` (`sse.cpp:16-28`) does not emit anything until it holds
a whole line, so `applyStreamDelta` never sees half a payload and a literal is
always closed before it is decoded.  Checked before writing the fix, which would
otherwise have been a raw-accumulate-and-decode-later rewrite for a bug that was
not there.  `sse.h` said "one complete payload" without saying what that meant for
the JSON inside it, which is why the question came up at all; the consequence is
now written next to the promise.

## The decision log rotated only where the code was compiled (W2)

`rotateIfNeeded()` kept its whole body inside `#if !defined(_WIN32)`, so on Windows
the 1 MiB ceiling that `PERMISSIONS.md` states and this file states did not occur:
`permissions.log` grew without limit, silently. There was nothing platform-specific
about the bug -- the remove-then-rename order the OS/2 comment explains is the order
Windows needs as well, since `rename` there also refuses to replace a file that
exists. Only the guard was wrong.

The fix is `::_stat` under `_WIN32` (`::_stat`, not `::stat`: MSVC deprecates the
plain name and says so, and `core/paths.cpp:175-185` already recorded that), with
everything else shared.

New test `permission: decision log rotates`, and the part worth recording is that
it was tested against the file it is supposed to catch. A test that passes before
and after proves nothing, so the previous `permissions.cpp` was built on the Windows
box and the suite run against it:

    pre-fix permissions.cpp, Windows   self-test FAIL permission: decision log rotates (rc=-3)
                                       self-test summary: 141 passed, 5 failed
    fixed permissions.cpp, Windows     self-test PASS permission: decision log rotates
                                       self-test summary: 142 passed, 4 failed

`rc=-3` is the assertion that the oversized log became the `.1` file, which is the
thing that was not happening. The test fills a log past 1 MiB directly rather than
by logging ten thousand decisions -- what is under test is what happens to a log
that is already too big, and how it got that way is somebody else's behaviour. It
then checks the live log restarted, and that a second decision under the limit
appends instead of rotating again: one generation back, not one per write.

    build/     (network ON)   206 passed, 0 failed
    build-off/ (network OFF)  150 passed, 0 failed
    Windows (Win32, network OFF) 142 passed, 4 failed -- the same four
                                 as before W1 and W2, caused by neither
    tools/gate98.py           unchanged: 2 diagnostics, both pre-existing

## A native spawn: stderr, a deadline that stops things, and a stale binary (W3)

`_popen` was the whole story of `run_command` on Windows: it does not merge the
child's two output streams, does not hand back anything to stop, and loses the
messages that matter. `probe_spawn.cpp` measured the replacement recipe on the box
before any of it went into `src/`:

| command | `_popen` captured | `CreateProcess` captured |
| --- | --- | --- |
| `echo hello` | `hello` | `hello` |
| `echo boom 1>&2` | *nothing* | `boom` |
| `type nosuchfile_zzz.txt` | *nothing*, rc=1 | `The system cannot find the file specified.`, rc=1 |
| `nosuchcommand_zzz` | *nothing* | `'nosuchcommand_zzz' is not recognized as an internal or external command...`, rc=1 |
| `ping -n 4 127.0.0.1` | -- | waits 3.1s (so `ping -n N` is the `sleep` cmd has no equivalent of) |
| `echo [%PATH%]` with an env block | -- | the full PATH, so the block form is accepted |
| `ping -n 30` with a 1s limit | no way to ask | back in 1016 ms, killed |
| `echo first & ping -n 30` with 1s | -- | `first`, then killed |

The third and fourth rows are the ones that change what the model can do: a command
that fails for a reason the *shell* reports used to arrive as `exit code 1` with
nothing else, the explanation having gone to the console underneath the TUI.

What the Windows arm is: one pipe, `hStdError` set to the same handle as
`hStdOutput` (the merge, in one statement, instead of a `2>&1` that cmd.exe applies
left to right and so captures nothing), stdin on `NUL`, the scrubbed environment as
a block from `ChildEnvironment::block()`, `CREATE_SUSPENDED` so the process can be
put in its job before it runs, and `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` so the kill
reaches a `start /b` grandchild and a command cannot outlive atui. `PeekNamedPipe`
in a 50 ms loop rather than overlapped I/O: two handles instead of four, and a
command that does nothing comes back in 31 ms.

`commandTimeoutIsEnforced()` is now true on Windows, and the tool's own description
says the kill happens *where it happens* -- OS/2 and MS-DOS keep the honest wording,
"the time limit ends atui's wait rather than the command".

**The tests were not testing it.** The deadline half of `run_command: environment and
deadline` sat behind `if( !commandTimeoutIsEnforced() ) return 0;`, so on Windows it
had never run, and its commands were `cat` and `sleep` -- POSIX words that do not
exist in cmd. The harness now spells those per platform (`wait_command`,
`stdin_command`, `background_wait_command`), the credential check uses `%VAR%` where
`$VAR` expands to nothing and so proves nothing, and the Windows arm asks `tasklist`
afterwards whether anything survived.

**Two rounds of checking that the tree-kill assertion means anything**, both worth
writing down because each one looked like a passing test:

1. `tasklist` prints the image as `PING.EXE`. The assertion looked for `ping.exe`, so
   it passed whether or not the process was running. `containsSubFold` now does the
   comparison; the uppercase output is what showed it up, from asking whether the
   filter named a live ping at all.
2. Building with the job kill disabled, the assertion still passed. First cause: the
   patch disabled `TerminateJobObject` while `CloseHandle(job)` went on killing the
   tree -- so the experiment tested the wrong thing. With no job created at all it
   still passed, and *that* was the interesting one: the build had been failing on
   `std::tolower` (MSVC does not provide it without `<cctype>`; Apple's headers leak
   it in, so nothing on the Mac noticed) and the self-test had been running the
   previous `atui.exe` for three runs. Against a real job-less build the test fails
   `rc=-8`, a surviving `ping.exe`; against the real one it passes.

So `tools/win/selftest.bat` prints the binary's build timestamp above its results.
A suite that reports on a stale binary is worse than no suite, and the fix is one
line the reader cannot miss.

    build/     (network ON)   206 passed, 0 failed
    build-off/ (network OFF)  150 passed, 0 failed
    Windows (Win32, network OFF) 143 passed, 3 failed
                                 was 142/4: `tool: run_command basic` (the stderr
                                 merge) is fixed, and the deadline test went from
                                 skipped to actually running
    tools/gate98.py           unchanged: 2 diagnostics, both pre-existing
    tools/watcom-gaps.py      unchanged: no hits in the files W3 touched

The three failures left are symlink containment (`W5`), one cause, unchanged.

## The file it approves is the file it writes (W4)

Two functions answered "which file is this?" and disagreed. The policy's
`absolutePath()` joins a relative path to `projectRoot()`, expands `~` and
`%USERPROFILE%`, collapses `..` and resolves symlinks. `core::absolutePath()` --
which the undo journal uses to record what it is about to change -- joins it to the
*process working directory*, does no `..` collapsing and resolves nothing.
`edit_file` asked the policy about the first and opened the second with `std::fopen`,
which resolves relative paths against the working directory in whichever way the
operating system feels about a `..` behind a symlink.

Nothing was broken, because `main.cpp:158,391` chdir to the project root at startup
and the three bases coincide. Which is the worst state for a divergence like this:
it is invisible until the chdir fails, or a root is set after startup, and then the
prompt names `<root>/notes.txt` and the write lands in `./notes.txt` wherever the
process is standing.

`tools::canonicalPath()` is now exported as a one-line wrapper over the policy's own
`absolutePath()`, and `edit_file` canonicalises once at the top of `execute()` and
uses that for the read, the writability check, `journal::begin()` and the write. The
wrapper rather than a moved `normalizePath()`, deliberately: the tool and the policy
then cannot be given two implementations to keep in step. Messages still quote the
path the model wrote -- recognising its own words in a result is worth more than a
second spelling of the same file -- and `core::absolutePath()` now receives a path
that is already absolute, so it returns it unchanged and the journal names the file
that was actually written without that function changing.

The test makes the two bases differ on purpose: a root, a working directory that is
not the root, the same file name in both, and an edit asked for by relative name.
Checked the way W2 and W3 were -- with the canonicalisation removed the test fails
`rc=-3`, the edit landing in the working directory's copy; with it, it passes. Run
identically on macOS and Windows.

    build/     (network ON)   207 passed, 0 failed   (was 206)
    build-off/ (network OFF)  151 passed, 0 failed   (was 150)
    Windows (Win32, network OFF) 144 passed, 3 failed   (was 143/3)
    tools/gate98.py           unchanged: 2 diagnostics, both pre-existing
    tools/watcom-gaps.py      unchanged: 31 hits, none new

`PERMISSIONS.md`'s containment bullet now says the write follows the decision, and
WINDOWS_PORT.md's rule 4 records the plan against what was built.

## Seeing through a link on Windows, and a suite with nothing left to skip (W5)

Three failures were said to be one cause, and they were -- but not the cause that
was fixed first. `resolvePath()` used `realpath` only where the anchor was `/`, so
every drive-anchored path on Windows came back unresolved. And the fixture that
judges a link by where it leads was wrapped in `#if !defined(_WIN32)`, so on Windows
there was no link to judge either. Fixing only the resolver would have left three
tests asserting about a file that was never created.

`probe_links.cpp` measured the ground before writing any of it:

| question | measured answer |
| --- | --- |
| Can an SSH-started process create a symbolic link? | yes, file and directory both |
| ...a junction (`mklink /J`)? | yes -- and no privilege is needed for one, which is the point |
| Does `GetFinalPathNameByHandleA` see through them? | both kinds, including *through* a junction to a file below it |
| In what spelling? | `\\?\C:\Users\...` -- prefix to strip, `\` to fold to `/`, `\\?\UNC\` to `//` |
| And a hard link? | no: its final path is its own name, and it carries no reparse attribute |
| An 8.3 alias? | resolves to the long name (`ATUI_L~1\...` → `atui_links_probe\...`) |
| A `subst` drive? | resolves to the real path -- so the root and the path must go through the same resolver or every project path reads as outside |
| A mapped network drive? | not measurable here: `net use \\localhost\c$` was refused, so it stays an open item rather than a claim |

So the hard link row is not a gap being accepted sloppily: a hard link has no other
place it really is, and `realpath` is exactly as blind. The 8.3 row is a free
improvement -- `PROJEC~1\x.c` was a question before because it looked like a second
file, and is now recognised as the project's own.

The resolver is `CreateFileA` for no access (metadata only, works on a file the user
cannot read), retried with `FILE_FLAG_BACKUP_SEMANTICS` because a directory cannot be
opened by name without saying so and the spelling does not tell you which it is, then
`GetFinalPathNameByHandleA`, then the same walk-up-the-ancestors fallback the POSIX
branch uses, so a file that does not exist yet still gets placed. Shares are
deliberately not opened: the anchor has to match the root's before a path can be
inside it, and opening a share is how a policy decision ends up waiting on a machine
that is not answering.

**The link assertions are now one test, and it can say "skipped".** Three of them
were lines in three other tests, and those tests have dozens of assertions that must
keep running everywhere, so "skip the link check" had nowhere to go. They are now
`permission: links are judged by what they lead to`, which returns the harness's new
third answer when the host refuses to make a link:

    self-test SKIP permission: links are judged by what they lead to - this host will
      not create symbolic links (Windows wants developer mode or the privilege ...)
    self-test summary: 147 passed, 0 failed, 1 skipped

Verified both directions, because a skip mechanism is exactly as easy to make
invisible as it is useful: forcing the fixture's `linksOk` off prints the reason and
counts it and leaves the exit code 0.

**Two things the mask had been hiding.** `permission: paths` bailed at `-14` on
Windows, so everything after it had never run, and the first of those was `-30`: it
asserted that `C:\PROJ\X.C` is *not* inside a project rooted at `C:\proj`, which is
the POSIX answer, delivered unconditionally. Windows' compile-time case-folding
default is correct -- it is the assertion that assumed the host. It asks
`pathsAreCaseInsensitive()` now, and the same run says the opposite thing on a
folding filesystem, correctly.

The second: removing the scratch tree broke on the new directory link, because
POSIX's `rmdir` refuses a symlink and Windows' `DeleteFile` refuses a directory. The
teardown tries both. Getting it wrong did not look like this at all -- it left the
fixture on disk, and every later test that builds one failed with `rc=-1` "could not
make the fixture", six tests deep.

    build/     (network ON)   208 passed, 0 failed, 0 skipped   (was 207)
    build-off/ (network OFF)  152 passed, 0 failed, 0 skipped   (was 151)
    Windows (Win32, network OFF) 148 passed, 0 failed, 0 skipped   (was 143/3)
    tools/gate98.py           unchanged: 2 diagnostics, both pre-existing
    tools/watcom-gaps.py      unchanged at 31 (two new `compare(pos,len,...)` hits
                              went away by using the file's own `core::startsWith`)

Checked for dependence the usual way: with the Windows resolver forced off, the new
test fails `rc=-2` against a fresh build; with it on, the suite is green.

## Saying what the code now does, and one claim that did not survive measuring (W6)

The documentation pass over `PERMISSIONS.md`: which shell a command runs through and
what that means for quoting, how the two output streams are merged on each platform,
the JSON escape policy that decides what a path looks like by the time the policy sees
it, and the one thing Windows still cannot promise.

**A claim of mine, measured and corrected.** I wrote that `/s` is what lets a command
with quotes of its own arrive intact "instead of being split at the first one it
holds". Plausible, documented in several places, and wrong on the machine: the same
`CreateProcess` call with and without it, across the six shapes where cmd's rules for
`/c "..."` are said to part company --

    tasklist /FI "IMAGENAME eq ping.exe" /NH      a quoted filter argument
    "C:\Windows\System32\cmd.exe" /c echo inner   the classic nested quoted executable
    echo hi> "C:\Users\Public\atui_qt_test.txt"   a redirection onto a quoted path
    echo a^&b                                     a caret-escaped operator
    echo "a b" & echo "c d"                       four quotes and an operator
    echo 100%.txt                                 a literal percent

-- produced identical output and exit codes for every pair. So the sentence in
`PERMISSIONS.md` says what was measured instead: the quotes around the whole command
are what keep it one command, `/s` makes cmd strip exactly that outer pair, and
nothing here needed rescuing. Worth the reversal on a small point, because the same
confident reasoning is what produces the wrong sentence about a bigger one, and the
only difference is whether anyone bothered to run it.

Two facts fell out that are worth having: `echo 100%.txt` prints `100%.txt` (cmd
leaves a `%` alone when no variable of that name exists -- which is *why* the policy
refuses to place a path containing `%` rather than assume either case, since it cannot
see which one the shell will), and the nested quoted executable works, which is the
case most likely to appear when a model writes an absolute path to a program under
`C:\Program Files\`.

Nothing in `src/` changed for W6, so the numbers are W5's: 208 / 152 / 148, no
failures, no skips.

## P3: the network on Windows, and the risk was not where the plan put it

`ATUI_HAVE_NETWORK=ON` for the first time. `src/net/sock_win.cpp` -- written against the
Winsock API and never once seen by a compiler -- compiled clean, with no warnings, first
try. That is the least informative result a file like that can produce, and the phase's
real findings were two files away.

**The transport had never been compiled on Windows because the test harness had not
either.** `tests/http_pipe.h`, the scripted responder that every HTTP, SSE and chat-turn
test talks to, included `<arpa/inet.h>`, `<netinet/in.h>`, `<poll.h>`, `<sys/socket.h>`.
Five POSIX headers, so every one of those test files failed to build, and the failure
message named a header instead of the fact that mattered: the transport had no test on
this platform. It now goes through one seam, `tests/pipe_sock.h`, which provides the six
operations a scripted server needs (start the stack, listen, wait with a timeout, read,
write, close).

That seam deliberately does **not** reuse `src/net/sock.h`. Reusing it would have been
less code and no evidence: the harness exists to talk to the transport from outside, and
if both sides of the conversation were the same six functions then a misunderstanding
between them has no way to appear. So the harness speaks Winsock directly and the
transport speaks its own layer, and a pass means two independent pieces of code agreed
over a real socket. One detail decided the same way: `stop()` shuts the listening socket
down, joins the thread, and only then closes. A Winsock socket closed by one thread while
another waits on it is not something Winsock promises anything about; shutting it down is,
and the wait has a 50 ms timeout so the close has nothing to wake.

**The first Windows run of the transport: 202 passed, 2 failed.** Both failures were
commands spelled for the other shell.

    turn: an allowed call happens                        rc=-6
    turn: a session allowance is exact to the arguments  rc=-5

Both ran `touch '<path>'`. cmd has no `touch`, and does not treat a single quote as
quoting either -- it says `The filename, directory name, or volume label syntax is
incorrect` and creates nothing. The spelling belongs in the harness, like `wait_command`
and `stdin_command` before it, so it was measured before being written down:

    type nul > "C:\Users\stash\atui_qt\a_back.txt"   created
    type nul > "C:/Users/stash/atui_qt/b_fwd.txt"    created
    cd "C:\Users\stash\atui_qt" && type nul > c_rel.txt   created
    type nul > 'C:\Users\stash\atui_qt\d_sq.txt'    nothing at all

Forward separators are fine inside quotes, which matters because a fixture path is built
as `temp_dir() + "/name"`. Hence `make_file_command()` and `in_dir_command()`. With those
the suite was **204 passed, 0 failed**.

**An assertion that had been quietly dropped on Windows, and its proof.** While diffing
the test *names* between macOS and Windows -- worth doing, it is the only way to see what
a platform is not testing -- exactly four differed, the `signal:` ones. But another had
been dropped in a place where Windows has the capability: the read-only refusal. The
journal test that asserts `edit_file` refuses a file it cannot write, *before* copying or
truncating it, was inside `#if !defined(_WIN32)` because it spelled `chmod`. Measured what
Windows actually does:

    state                     attribute   _access(,2)  fopen("r+")     CreateFile(write)
    just created              writable    0            opened          opened
    _chmod(path, _S_IREAD)    READ-ONLY   -1 errno 13  FAILED errno 13 FAILED err 5
    SetFileAttributes +R      READ-ONLY   -1 errno 13  FAILED errno 13 FAILED err 5
    restored                  writable    0            opened          opened

So `isWritableFile()` -- which is `_access(path, 2)` -- is right on Windows, and the
refusal is a real behaviour there rather than a POSIX-only one. The assertion now runs
there, through `set_read_only()` in the harness, and it was checked to bite: with
`isWritableFile()` replaced by `return true`, Windows reports `journal: edit_file writes
behind it (rc=-6)` and `203 passed, 1 failed`, and green again when the line is restored.
Two smaller things came with it: the old test restored the mode only on the success path,
so a failure left the fixture locked for every test after it, and `_chmod` is not declared
in UCRT's `<sys/stat.h>` at all -- it comes from `<io.h>`, which is why one probe compiled
and the harness did not. The helper uses `SetFileAttributesA`, the attribute itself.

**The four `signal:` tests, and the suite saying what it is not doing.** They are
compiled out on Windows, OS/2 and DOS. Registering nothing is the same silence as having
no tests, so Windows now registers one that skips:

    self-test SKIP signal: being asked to stop - no console control handler:
                          nothing asks atui to stop

The suite also prints its configuration on the first line -- `self-test build:
network=on, 205 tests registered` -- because 208 and 152 are both "all of them" and only
the line beside them says which.

**A turn over a real network.** `tools/fake_stream.py` on the Mac, which needed
`--listen` (it bound loopback, correctly, and a streaming endpoint should not open itself
on a LAN by default), and atui on Windows pointed at `http://10.196.88.116:8799/v1`:

    self-test PASS live: model list
    self-test PASS live: chat stream
    self-test FAIL live: reasoning (rc=-2)          -- no reasoning deltas: no model behind it
    self-test FAIL live: tool round trip (rc=-2)    -- never calls live_probe: same reason

A chat turn completes, streaming, from Windows to a peer on another machine: the P3
criterion. The two failures are the server, not the transport, and they would fail
against that endpoint on macOS too.

**One claim of mine corrected, and this one crashes.** `tests/pipe_sock.h` said the C
library's `close()` "accepts the type, returns -1, and leaks the handle", extending to
Windows what `sock.h` records for OS/2. The probe written to confirm it died before it
printed anything, and with output unbuffered it said where:

    a. stack up
    b. socket = 000000B8
    (process ends, 0xC0000409)

`_close()` on a Winsock socket does not return. The UCRT treats a descriptor it does not
own as an invalid *parameter*, and the default action for that is a fastfail -- the same
status code a real stack overrun reports, which is how anyone would have to explain it.
Ordering mattered for the measurement: the control case (`_close(9999)`) is fatal in the
same way, and a probe that dies on the control has proved nothing about the case it was
written for, so the two were swapped to watch the socket one die on its own. `sock.h`'s
Winsock list, which had been inferred from the API, now says what was measured; so does
the harness comment that had it wrong.

Windows: **204 passed, 0 failed, 1 skipped**, network compiled in, transport exercised
against both its own loopback and another machine. macOS unchanged at 208 (network on)
and 152 (off), no failures, no skips.

## Text, code pages, and the boundary atui does not own

Prompted by a constraint, not by a bug report: UTF-8 on Windows may not cost anything to
the platforms that have no UTF-8 -- older Windows, OS/2, DOS. The answer is in
`PORTING.md` (one internal form, convert at the boundary, a boundary that cannot
represent something says so). These are the numbers behind it.

**What the library already does, read in the vendored source.** tvision's Win32 console
adapter (`source/platform/win32con.cpp`) saves the console's code pages, sets input to
`CP_UTF8`, sets output to `CP_UTF8` or to `GetOEMCP()` on a legacy console with a bitmap
font ("unsupported characters may be replaced automatically with a similar one"), then
writes with `MultiByteToWideChar(CP_UTF8, ...)` + `WriteConsoleOutputW` and reads with
`ReadConsoleInputW`, converting the key text back to UTF-8. `TText` carries the CP437
table for the 8-bit hosts and answers `'\0'` for a character that cannot be expressed.
So the console boundary is owned, and atui's `foldTerminalText()` -- yes on OS/2/DOS/DPMI,
no elsewhere, `ATUI_FOLD` overriding -- is right about Windows for the right reason
rather than by luck. Not yet watched happening; P4 will.

**The file boundary is not owned, and it is worse than not-working.** Console code page
437, ANSI 1252, NTFS, the target box:

    created p3_caf<U+00E9>.txt via CreateFileW -> ok
      _access with UTF-8 bytes              -> not found
      _access with CP1252 bytes (0xE9)      -> found

    FindFirstFileA over a directory holding that file and p3_<U+65E5><U+672C>.txt
      -> 70 33 5F 63 61 66 E9 2E 74 78 74         (the accented one, in CP1252)
      -> 70 33 5F 3F 3F 2E 74 78 74               (the Japanese one: "p3_??.txt")
    FindFirstFileW over the same directory
      -> ... 00E9 ...  and  ... 65E5 672C ...     (nothing is lost on disk, only in the A call)

    atui creating a file with UTF-8 bytes
      CreateFileA -> created, err=0
      what Windows made: 0063 0061 0066 00C3 00A9  (caf<C3><A9> -- "cafA©", not "café")

Three findings, in increasing order of how much they matter. A file that exists cannot be
found by its UTF-8 name. A listing destroys names the ANSI page cannot spell -- and
destroys them *before* atui sees them, so the transcript quotes `p3_??.txt` to a model as
though that were a file. And a create succeeds while making a different file: no error, a
wrong artifact, and a permission decision about a name that was never used. That last one
is the JSON-escape bug at the other end of the program -- a tolerant boundary that did not
invent a different value, only a different file -- and the collision can also run the other
way, two names onto one file, which is what made the 8.3 aliases in `W5` a policy problem
rather than an annoyance.

The fix is narrow and follows the rule: wide API on NT behind the seam in
`src/core/paths.cpp`, refusing a name that cannot survive the round trip. DOS, OS/2 and
the Win16/Win32s builds keep exactly the code they have, because the conversion is added
in a Windows arm and not anywhere they compile.

**The live model, back online, failing identically everywhere.** `10.196.88.170:10001`
with `ATUI_LIVE_BASE_URL` set, both hosts, same binary state as P3:

    macOS    209 passed, 3 failed, 0 skipped
    Windows  205 passed, 3 failed, 1 skipped
                 the same three: live: chat stream, live: reasoning, live: tool round trip

Every one of the three is the endpoint answering `500` with a server-side
`json.exception.parse_error.101`, or reporting no reasoning deltas. Evidence that it is
the endpoint and not the transport: `live: model list` passes; `curl` to the same endpoint
with `"stream": true` and a `tools` array streams normally; a non-streaming curl returns
`content` *and* `reasoning_content`; and the parse error's column moves between runs
(2217, 2253, 2290, 2327) -- which is what a server parsing the model's own varying output
does, not what a server parsing atui's fixed request would do. The model also reports
`"capabilities":["completion"]`. So: the box answers, atui reports exactly what it said,
and a green live run needs the endpoint configured with a reasoning parser and a
tool-capable model. Recorded rather than worked around, and no source changed for it.

**That paragraph is wrong, and the entry below is the correction.** Kept, because the
wrongness is the instructive part: one untested inference ("the column moves, so the server
must be parsing the model's own output") and a control experiment -- the `curl` that
"proved" the server tolerant -- that differed from the failing request in exactly the field
that mattered. Nothing in it was measured far enough to be written down.

## The request was the bug: one brace, and an accusation sent to the wrong machine (W7)

The question was "why is the model not usable? it has been used in all testing
previously", and the honest answer took one capture. A server reporting
`parse error at line 1, column 2217` is describing a document, so the thing to do was get
the document: `tools/dump_request.py` answers every POST with a valid SSE stream and writes
the bytes it was given to a file. Pointed at with `ATUI_LIVE_BASE_URL`, checked with
Python's `json.load`:

    001.json (3119 bytes): INVALID: Expecting property name enclosed in double quotes: line 1 column 2195
    002.json (3172 bytes): INVALID: ... line 1 column 2248
    003.json (3377 bytes): INVALID: ... line 1 column 2231

atui was sending invalid JSON, and the same three positions the server had reported. Two
things in that output should have rearranged my whole picture, and one of them did:

- A request that varies between tests and between hosts has a defect position that moves,
  because the system prompt names the host and its paths. **A column that moves is a column
  in the request.** I had written the opposite, as evidence.
- `live: chat stream` **passed** against that dump server, which never parses the body. A
  test that passes against a server which does not read the request is not testing what its
  name says.

**The defect**, from `run_command`'s hand-written schema literals:

    "properties":{"command":{"type":"string","description":"...POSIX sh syntax)"},"required":["command"]}

`properties` is never closed. `required` becomes a member of it; the three `}` that follow
close `properties`, `parameters` and the `function` object, and the **tool object stays
open** -- so the next `,` in the `tools` array arrives where a key belongs, which is exactly
"expecting property name ... unexpected `{`". Every request that offered a tool was
malformed, and every strict server said 500. Which is what a server does with a malformed
request.

**Since when.** Extracting the literals from every revision of the file and parsing them:
valid from `ab8fbe8` (the tool's first commit) through `275abb4`, invalid from `ca4503e`
("The host brief: a system message tells the model what OS it is driving") forward. That
commit split one description into `#if __OS2__ / _WIN32 / #else` arms so each could name
its own shell, and the tail went from `...syntax)"}` + `},"required"...` to
`...syntax)"` + `},"required"...`. One brace, lost on every platform at once -- a change
made for OS/2 and Windows that broke the requests macOS sends. The live tests passed
before it and failed after it, and that is the entire history of "the model stopped
working".

**The A/B on the endpoint itself.** atui's captured body with the model id substituted,
and the same text with that single brace removed again:

    with the brace  -> HTTP 200, chunks streaming, reasoning deltas, an answer
    without it      -> HTTP 500 {"message":"[json.exception.parse_error.101] parse error at
                        line 1, column 2211: syntax error while parsing object key ..."}
    the same bytes through a local parser -> column 2211

Server and validator agreeing on the column, with nothing else about the request changed,
is as close to a proof as this endpoint will give. The model lists, streams, reasons and
calls tools. It always did.

**Then the tests, shown to fail before they are believed.** Two, and they fail at
different altitudes on purpose:

| test | what it holds | pre-fix |
|---|---|---|
| `tool: every argument schema is JSON` | each registered tool's `parametersSchema()`, plus the rendered array | FAIL rc=-12, note naming `run_command` |
| `chat: the body parses as JSON` | the bytes on the wire, with the real catalogue and a message containing quotes, braces, a newline, a backslash, non-ASCII and a control character | FAIL rc=-5, note giving byte 2090 and the text around it |
| `chat: a tool round trip body parses` | assistant `tool_calls` whose `arguments` is JSON inside a string, then a `role:"tool"` result with arbitrary text | pass, correctly -- its schema is a literal in the test, which is what makes the other two the ones that matter |

Both fixes verified: same tree, brace restored, and the notes go away. The A/B also caught
a mistake in the new test itself -- I had put `{"properties":{"command":{}},"required":
["command"]}` in the *invalid* list, where it is perfectly good JSON. Mis-nesting is not a
syntax error, so the validator cannot and should not see it; the schema test now checks the
nesting as well as the grammar, and says so in the note.

**Green, all four configurations:**

    macOS   live  216 passed, 0 failed, 0 skipped
            offline (net off) 154 passed, 0 failed, 0 skipped
    Windows live  212 passed, 0 failed, 1 skipped   (atui.exe built 11/23 22:20, so the
            offline 208 passed, 0 failed, 1 skipped   numbers are the new binary, which is
                                                       the trap this document keeps setting)

**What the harness grew.** `note()` moved out of `live_test.cpp`, where it was a local
helper, into the harness: a test's only channel is a negative number, and `FAIL tool: every
argument schema is JSON (rc=-3)` sends the reader to the source instead of telling them
which tool. `jsonIsValid` comes with `jsonFailurePos` and `jsonFailureContext` for the same
reason -- the server gave a column, so the test should too. The validator is deliberately
not the product's decoder: the product decodes JSON *strings* leniently, by contract, and a
checker that inherited that leniency could not catch a document a server refuses. It gets
tested in both directions (`json: the validator is strict`), because a validator that always
answers yes would have passed every request in the world, including this one.

**The rule**, now the sixth in `WINDOWS_PORT.md`: text put behind a `#if` is text every
platform sends, and a document atui builds is a document atui parses. Searching a request
for `"required"` proves the bytes contain `required`; it was the request's *shape* that was
wrong, and only a parser can be said to have looked.


---

## 2026-11-24 / 25 -- a new machine, and the TUI finally seen: P4

**The target changed.** `10.196.88.64` is gone, replaced by `10.196.88.95`
(`WIN10TEST32B`): Windows 10 Pro 10.0.19045, X86, 2 CPUs, 3.9 GB, one 1366x768 display
at 96 dpi, conhost with no default-terminal delegation, OEM 437 / ANSI 1252,
`LongPathsEnabled=1`, MSVC 14.16.27023, CMake 3.31.12, `C:\BC5` present, PowerShell
5.1.19041.2673. The old box is not being written off as flaky without evidence, so the
evidence is here: it vanished from the network twice. The first time ended in a logged
*planned* update restart (`svchost … Service pack (Planned)`, `0x80020010`, no
`Kernel-Power` 41, no bugcheck). The second time there was **no reboot, no sleep and no
crash event** -- `LastBootUpTime` identical before and after -- which is a hypervisor
pausing a guest, not Windows. atui was idle at its prompt both times and the capture
endpoint had no request in flight, so nothing implicates the thing under test; it also
nothing-exonerates it, which is why the machine was replaced rather than defended.

**Rebuilding the environment, and the archive that was not a source tree.** The tree
went over as two `git archive`s (superproject, then `tvision`), 1.7 MB total, extracting
into `atui\` via `--prefix`. That replaced my earlier habit of tarring the working
directory, which had produced **273 MB** containing `build-off/`, `build-asan/`,
`build-nothreads/`, twelve `build-*.log` files and a `.DS_Store` -- all gitignored, none
source. Worse, one member of that archive was a file named `-`, and since `git archive`
only ships tracked files, finding it there meant it was **committed**: `git add -A` in
the brace-fix commit had swept in an untracked artifact of a mistyped redirect. Removed
from that commit (unpushed, uncited; the amend is recorded here rather than hidden).
Then the extraction itself: I unpacked the prefix-less tar in the profile instead of in
`atui\`, so the repo landed loose in `C:\Users\stash`. Cleaning that up was driven off
the **archive's own entry list**, never a hand-typed list, and only after checking the
entries were disjoint from what the profile already held -- 34 removed, nothing refused,
nothing of the user's touched. Rule for the plan: ship the commit, with a prefix.

**ninja, re-earned.** No ninja on the new box, and VS2017's bundled copy is 64-bit on a
32-bit OS. `py -m pip install ninja` gave `ninja-1.13.2-py3-none-win32.whl` at
`C:\Python\Scripts\ninja.exe`, which happens to be where `env.bat` already looks -- a
path written for the old machine that came true again by luck, not by design. `configure:
OK`, then `build: OK` for the whole tree, exe 2296 KB.

**Suite on the new target:**

    headless  207 passed, 0 failed, 2 skipped
    live      211 passed, 0 failed, 2 skipped   (10.196.88.170:10001, same model)

One more skip than the old box, so the skips were listed rather than counted:

    SKIP permission: links are judged by what they lead to
    SKIP signal: being asked to stop

The second is the known `P5` gap. The first is new, and its reason changed: it started
as "this host will not let us create symbolic links" (no developer mode, no privilege)
and became a **decision** -- this project does not ask Windows hosts for symbolic-link
privileges, because making a machine permissive so a test can pass is a decision about
the machine. Junctions need no privilege and atui resolves them; only a symbolic link
can reach a *file*, so that slice of coverage is declined and the skip text now says so
instead of blaming the host.

**`%*` is not shifted by `shift`.** My scenario launcher took a config name in `%1` and
passed the rest with `shift` + `%*`. cmd keeps `%*` whole no matter how many times you
shift, so atui received the config name as an argument and said, correctly:

    atui: 'encoding' is not an option atui takes

That is a launcher bug, and the message is a good one -- legible refusal plus usage
rather than silently starting something wrong. Extra arguments now come through an
environment variable, where cmd's quoting cannot take them apart.

## The instruments, and the four ways they were wrong

Reading a rendered screen is reading pixels. What I wanted was what atui **wrote** into
the console, so: attach to the target's console and read the screen buffer as UTF-16
(`tools/win/console_buffer.ps1`). It worked, after four defects, each of which is a
general trap rather than a PowerShell trivia item.

1. **`[short]` does not exist as a type accelerator in PowerShell 5.1** (`[int16]`
   does). The assignment threw, the row coordinate stayed 0, and the tool printed the
   first row of the screen **forty-three times** as if it were forty-three rows of
   measurement. A silent failure in the instrument is worse than a loud one in the
   subject: the output looked like data.
2. **A tool that prints through a code page lies.** The dump came back over the
   console's CP437 and reported the em dash as `-` and `é` as `?` -- two characters
   that would have ended the investigation with a false accusation against atui. Fixed
   by `-CodePoints` (non-ASCII spelled `U+XXXX`, ASCII all the way down, nothing left to
   replace) and `-Out` (bytes written straight to a file). The first version printed
   `A-B` for `A—B` and did not notice.
3. **A tool must not change what it measures.** Setting `[Console]::OutputEncoding` in
   the reader changed the **target's** console from 437 to 65001, and the next reading
   reported 65001 as though that had been the finding. Removed, with the reasoning in a
   comment.
4. **`FreeConsole()` leaves no console for a warning to reach.** Once the script detaches
   to attach elsewhere, `Write-Warning`/`Write-Error` hit an invalid handle, so the
   *reason* for a failure was replaced by `The Win32 internal error "The handle is
   invalid" 0x6`. All reporting now goes to the stream that survives a console swap.

**A hypothesis, tested and lost.** Against atui, `AttachConsole` failed with `32`
(`ERROR_SHARING_VIOLATION`), and the obvious suspect was atui's own buffer creation in
`tvision/source/platform/conctl.cpp`, share mode `0`. I changed it to `FILE_SHARE_READ`,
wrote a paragraph justifying it by accessibility, built it -- and nothing changed. The
A/B was valid (the static library had really been rebuilt; checked before concluding), so
the hypothesis was wrong, the change came back out, and the question got a real answer
instead: `tools/win/attach_probe.c` performs one suspect console operation per run, and
eight runs measured:

| mode | operation | another process reading that screen |
|---|---|---|
| a | nothing | readable |
| b | own buffer, share mode 0, made active | **error 32** |
| c | own buffer, `FILE_SHARE_READ`, made active | **error 32** |
| d | as b, buffer size set first | **error 32** |
| e | `SetConsoleMode(input, 0)` | readable |
| f | `SetConsoleWindowInfo` | readable |
| g | `FreeConsole()` | readable |
| h | own console via `AllocConsole` | readable |

`SetConsoleActiveScreenBuffer` is the operation, and the share mode is irrelevant --
which is precisely what the abandoned fix assumed otherwise. Consequence, recorded in
the gap table: while atui runs, **no other process can read the screen it is showing**
(the same wall a screen reader would meet), so `P5`'s capture slot stops being a nicety
and becomes the only way to measure the TUI on Windows.

## P4, on screen

Launch recipe that survived: `p4\start.bat <config>` in a real console window, config in
`ATUI_CONFIG`, extra atui arguments in `ATUI_ARGS`, and scripted endpoints on the Mac
(`fake_stream.py --listen 0.0.0.0`, `dump_request.py --listen`).

**The CJK question, settled by not needing to accuse anyone.** atui drew CJK as empty
boxes, as it did on the old box. The control -- PowerShell writing the same code points,
built from `[char]0x65E5`, into the same console -- drew **the same boxes and the same
advance**:

    known text: A—B céf □□ end
    x□□yCJK  ... advances 6 cells
    x—yEM    ... advances 3 cells
    xcéfyLAT ... advances 5 cells

So: conhost holds the real UTF-16 (verified byte-exactly from the buffer: `U+65E5 U+672C`
in adjacent cells, no spacers), **the boxes are the console font's glyph coverage**, and
the console advances 2 columns per ideograph while storing 1 code unit per cell. Storage
and advance disagree for wide characters, which no amount of screenshot-reading would
have revealed.

**atui's own width accounting, made visible instead of judged.** A fixture whose rows are
built so they line up *only if* widths are charged correctly -- `emdash:` against
`hyphen:`, a run of `日X` against a run of `AAX`, five of each so an error would be five
cells. Inside a fenced block the rows line up: em dash charged 1, ideograph charged 2,
correct. In **prose** they do not: the em dash gains two blank cells, `é` one, arrows and
curly quotes two -- and the answer was already written in the source, in a comment:

    src/tui/wrap.h:4   // One byte is one display column (the app never measured cells)

That is `W8`, and it is not a Windows bug: the internal form is UTF-8 on every platform,
the wrap counts bytes as columns everywhere, and OS/2 hides it only because it folds to
ASCII before drawing. Measured, filed, unfixed.

**Markdown re-flow, found the hard way.** My first alignment fixture used single
newlines between rows and atui's transcript **joined them into a paragraph**, which is
correct markdown and destroyed the experiment. Anything whose alignment matters has to be
fenced. Worth remembering both for test fixtures and for what a model's aligned table
looks like in this TUI.

**The rest of the exit criteria, met:**

| | |
|---|---|
| renders | menu, header, transcript, input line, status bar reading provider and model from the config |
| keys, session, exit | `--ask` sent and answered; typed text accepted; `Alt-X` returned `EXITCODE=0` with the console's palette and buffer restored |
| character classes | em dash, `café naïve über Señor São`, `╭─╮ ┌─┬─┐ ├─┤ ╰──╯ ░▒▓█`, `→ ← “ ” ‘ ’ … ≈ ≠` all render as themselves; CJK as font boxes, as the control did |
| typed non-ASCII | `café — 日 ok` typed into the input line; the captured request body holds `U+00E9 U+2014 U+65E5` exactly, valid JSON |
| `ATUI_FOLD=1` | same binary: `-`, `cafe naive uber Senor Sao`, `-> <- "quoted" 'single' ...`, `+--+ +-|`, `????` for CJK -- and no `W8` gaps, because nothing is multi-byte any more |
| resize | window dragged small while streaming: text rewrapped, menu intact, status bar dropped its hint text rather than garbling it |

**One wrong inference about the machine, caught.** Screenshots began failing with
`screen grab failed` while `ControlStatus` said `ready`. `LogonUI` was running, so I
wrote "the desktop is locked" -- and the real story was the desktop session being
cycled: no reboot (`LastBootUpTime` unchanged), no new logon, my scenario processes gone,
and the MCP console showing it had been reinstalled and restarted. `LogonUI` runs during
a reconnect as well as behind a lock screen; a process name is not a state. The
diagnostic that would have said it directly was the process list.

**Open from this phase:** `W8` (display cells), the legacy raster-font console (needs the
font changed on the box, which is approved and not yet done), and `P5`'s screen capture,
which the attach measurement just made mandatory rather than convenient.

---

## 2026-11-25 -- W8: the app measured rows in bytes, and nine places agreed with it

`wrap.h` said it out loud:

    // One byte is one display column (the app never measured cells)

That was a simplification that happened to be true on an 8-bit screen, and the fold to
ASCII on OS/2 and DOS has kept it true ever since. On a Unicode console it is false in
proportion to how much of the text is not ASCII, and P4's width probe is what made it
visible: gaps after every multi-byte character, and paragraphs that stopped short of the
right edge.

**Tests first, against the unfixed code.** Written to compile against what existed (the
wrapper, the title cut, `Line::width`), so they could be run *before* the fix rather than
being born green alongside it:

    FAIL cells: wrapping never splits a character    NOTE row 0 of a wrapped ideograph run is not whole UTF-8
    FAIL cells: ordinary text uses the width it was given   NOTE row 0 fills only 32 columns of 40
    FAIL cells: a title is cut at a column not a byte NOTE a session title cut in the middle of an ideograph
    FAIL cells: a laid out row measures columns      NOTE a row of 9 columns reports 13

The first of those is the one that was not cosmetic. A hard break taken at a byte boundary
puts half a UTF-8 sequence on the screen, and these rows are the same strings a transcript
exports and a follow-up request sends back, so it was corrupt text rather than ugly text.

**The fix is a list of nine, not a function.** `core/cells.h` answers the question --
`charCells()` (columns and where the character ends), `displayWidth()`, `clipToColumns()`
-- and the work was finding every place that had answered it differently:

| site | what it was doing |
|---|---|
| `wrapOne` | counting bytes, so accented prose filled 32 columns of 40 |
| markdown `addWord` / `addRaw` / `splitLong` | the same, plus the long-word split that cut characters; `splitLong` and `addRaw` turned out to be the same loop written twice, so one now calls the other |
| markdown's inline column counter and its prefix | `cw_` advanced by bytes against a width in columns |
| markdown table `cellWidth` | sized the column in bytes |
| markdown `RowEmitter` padding | **and separately** measured the cell in bytes again -- fixing only `cellWidth` would have sized columns in columns and padded them in bytes, moving the drift instead of removing it |
| `md_style.h` `Line::width()` | reported bytes to everything that pads by it |
| `titleFromText` | cut `width - 1` bytes, which lands inside an ideograph |
| the transcript's draw cursor | `x += spans[s].text.size()` -- the reason a span after non-ASCII was drawn too far right, which is the gap P4 measured |
| the input line | `rewrap()` (byte break, cutting characters), its clip and padding, and `caretPos` returning a byte offset as a column |

Folding is not the fix: it makes the two numbers agree by destroying the text being laid
out, and the transcript keeps the bytes regardless. OS/2 and DOS see no change, because
they fold first and folded text is one byte per column by construction.

**Why a table and not the live console.** tvision measures character widths on Windows by
writing to a console buffer and reading the cursor (`WinWidth`), which is the honest answer
for that terminal -- but it is an internal header, it answers differently in a session with
no console, and a layout needs one answer per frame and a self-test that runs headless. So
`core/cells.h` is a table, matching what was measured on the target, and **where it could
disagree with a terminal it charges more**: the failure mode becomes a row that wraps early,
never text drawn over a column it does not own. Its gaps are written down rather than
glossed -- Indic combining marks are absent, so a Devanagari transcript wraps slightly
early, and that is a table edit rather than a design change.

**A vacuous test, caught by trying to break it.** The table test asserted that every row's
`|` lands in the same column. It passed. Putting the byte count back on the one line that
pads table cells, it *still* passed -- which is how I found it was comparing each row
against itself, because a leftover assignment wrote the "first row" record while computing
each later row. Nothing about a green suite would have suggested that. Rewritten, and the
rendering it now checks is the real one:

    <name   |note >   <café  |x    >   <日本 |y    >   <plain  |z    >
       borders at 7        at 6             at 5            at 7

With the fix those are all 7, and the test fails on the mutation and passes on the fix.
That mutation-and-restore is now the standard way to believe a test here: a test that has
never been seen failing is an unfalsifiable claim about a rendering.

**The same A/B on the actual screen.** On the Windows box, with the fix:

    1 em dash: the answer — if it survives — is this one, not a hyphen.

With `x += displayWidth(...)` changed back to `x += text.size()` and nothing else changed --
same binary, same fixture, same font:

    1 em dash: the answer —    if it survives —    is this one, not a hyphen.

and the paragraph stops short of the right edge again. So the change is the cause of the
fix, not the fixture or the font. The input line was checked the same way by typing `café —
日 ok` into it: tight, caret behind the text.

**One test of mine was wrong about arithmetic and I nearly agreed with myself instead.**
The row-width test expected 8 columns for `"café"` + `" — 日"`; the harness printed `a row
of 9 columns reports 13`, which is right -- `日` is two columns -- and the comment in the
test was what was wrong. Checking the fixture's numbers against what the tool actually
printed, rather than against what I had written down, is the only reason that got settled.

**Numbers.** macOS suite 221 passed, 0 failed. Windows target: **216 passed, 0 failed, 2
skipped** headless, **220 / 0 / 2** with the live model, fresh binary, zero compiler
warnings. `gate98.py` unchanged at its 2 pre-existing diagnostics; `watcom-gaps.py` at 31
hits -- and run against `HEAD` in a throwaway worktree it is 31 there too, so this change
adds none (the journal's older "28" predates other commits, which is why the comparison was
made rather than assumed).

**The trap that caught me twice in one hour:** `LNK1168: cannot open atui.exe for writing`
is a running atui holding the exe. It looks like a compile failure and stops the build
after the compile has already succeeded, so the mutation I was testing appeared to be
rejected by the compiler. Kill the process, rebuild, then read the result.

---

## 2026-11-25 (later) -- CJK is out of scope, and the reason is three measurements

The question was whether atui should stop replacing unrenderable characters with `?` and
grow a CJK-capable output path instead. Answer after measuring: **the display language is
English, CJK rendering is a non-goal** (`WINDOWS_PORT.md`, *Scope: the display language is
English*). The three measurements that decide it, all on the Windows 10 box:

| what was run | what happened | what it means |
|---|---|---|
| Han written by atui, and by PowerShell as a control, into the CP 437 console | both drew empty boxes, both advanced 2 cells | the glyph is the font's, not atui's -- no code atui writes can supply it |
| the same Han in a console switched to code page 932 with a font that has the glyphs | **the glyphs appeared** | a CJK-capable console is a console *configuration*, so the feature was never mostly in atui |
| CP 437 box drawing in that same 932 console | `╰──╯` arrived as `ÔùÇ` | that console cannot spell atui's line drawing: a CJK mode would have to force the ASCII fold |
| Han advance in the 932 console | **1 cell**, not the 2 CP 437 gives | and it would need a per-console width rule as well |

So the path to CJK on Windows runs through console settings and a mode whose behaviour this
box cannot show -- choosing it here would be inventing console behaviour, which is the
mistake pattern this port has now caught itself making three times. What the decision
deliberately does **not** touch: UTF-8 as the internal form, `W8`'s cell measure, the fold,
and storage. An answer in an undisplayable language still reaches the journal and the
session file byte-exact -- every fold call site is in `src/tui/app.cpp`, building rows to
draw, and none of them is a writer.

**An instrument was destroying its subject, and it was mine.** Two atui instances died
while I was watching them during this phase, and the journal said, unresolved, that the
cause was an idle timeout or the console host closing a window. Both guesses were wrong.
The cause was my own control sweep: `atui_ctl.ps1 stop` / `end` matches windows by the
`atui-*` title pattern, which is every atui window there is, so a cleanup call ended the
very instance under observation -- and it did it between calls, where it looked like the
machine had. Tested the alternative explanation before discarding it: a window launched
from a remote call *survives* into the next call, so process teardown was not the cause.

Two rules follow, both about tools rather than atui: **name the pid, never the title**, when
a control command ends a process that something else is measuring; and when an observation
goes missing, check what cleanup ran between the observations before blaming the platform.
This entry replaces the unresolved note rather than adding to it -- an explanation that was
never tested should not be left in the record just because it was written honestly as
unresolved.

---

## 2026-11-25 (later still) -- a handler for Ctrl+C, installed and taken back out

`W9` was meant to close the last easy gap in the port: `signals.cpp` excluded `_WIN32`, so
nothing asked atui to stop on a Windows console and Ctrl+C would kill it mid-turn. A
`SetConsoleCtrlHandler` went in, four tests with it, and the skipping line came off the
suite. Then it was measured against the screen it was written for, and all of it came back
out: **on this platform there is nothing for the handler to catch, and Ctrl+C is the copy
key, so it must not be taken as a quit even where it does arrive** (`PORTING.md`,
`core/signals.h`).

**The instrument was already in the program.** `ATUI_TURN_DEBUG=1` with stderr redirected
(`atui.exe 2>tick.log`) traces every tick and every pump at millisecond resolution, and the
stop path logs a `stop` line. So the question "did the handler run, and did the loop see
it?" becomes "is there a `stop` line, and did the ticks stop?" -- with the ticks measured
running at 20 Hz throughout, which rules out the "the loop was parked" explanation before
it can be offered. Redirecting stderr works while atui owns the screen.

| what was tried | what happened | what it settles |
|---|---|---|
| Ctrl+C into atui's window, twice, handler installed | no `^C` echo, no `stop` line, ticks went on at 20 Hz, process alive | Ctrl+C did not reach the handler, and did not become a stop |
| tvision's source | `hardwrvr.cpp:164`, `win32con.cpp:72` clear `ENABLE_PROCESSED_INPUT` -- and the comment there reads "Report CTRL+C and SHIFT+Arrow events", which is the opposite of what clearing it does: Ctrl+C is reported as *key input* | the mechanism, from the code, agreeing with the measurement |
| Ctrl+Pause (Break) through the keyboard injection | nothing logged at all | the injection cannot synthesise Break, so the one event that *would* work cannot be produced from here |
| another process: `FreeConsole` / `AttachConsole(pid)` / `GenerateConsoleCtrlEvent` | `AttachConsole: failed, err 32` | atui's console refuses external attachers, at any share mode -- the same wall that keeps external readers out, so control has to be in-process too |
| closing the console window (the Close button) | atui died, and the log has **no `stop` line** while ticks were running until then | claiming `CTRL_CLOSE_EVENT` buys nothing: Windows ends the process when the handler returns, so the loop never reads the flag |

**Four green tests told me nothing, and that was the point to notice.** On the target the
suite had gone 220/0/2 to 224/0/1, and the four new lines were passing while the feature
could not fire. They asserted a switch statement I had written -- first event claimed,
second refused, unknown code not claimed. A test that cannot fail for any reason outside
your own file is not evidence about the platform, and the honest measurement was the one
that pressed the key.

**Two instrument failures worth remembering.** PowerShell on this box is 2.0: `Add-Type`
has no `-TypeName`, so the marshalled P/Invoke never existed -- and the script went on to
log `attached ok; generating` anyway, because a failed type lookup is a non-terminating
error. An instrument that reports success it did not achieve is worse than one that fails,
so the helper was rewritten in C (`ctrl_send.c`) with `GetLastError()` printed for every
call. Second: the earlier finding that atui's console cannot be attached to turned this
from "one command away" into "not measurable from here", which is a result about the box
rather than about the code and is recorded as such.

What is left standing: `signals.h` keeps the measurements and the reason (so the door is
not installed a second time by someone reading the old gap table), the suite keeps a
counted skip on Windows that names all three reasons, and OS/2 and DOS now register a
skipping line of their own instead of nothing -- an absent mechanism should read as a
limit, not as a smaller suite. Exiting on Windows is through Alt-X, measured in `P4` (exit
code 0, palette and screen buffer restored), and the menu's *Exit...* item posts the same
`cmQuit` command rather than being a second way out.

## 2026-12-05 -- Does `system()` wait?  The box was asked, and it says yes

The prompts dialog's Edit button carries a design note. The editor is started with `system()`,
the spawn is synchronous on Unix, and "on OS/2 and Windows cmd starts the editor's window and
returns, and the dialog's Reload button is the second half". The Windows half of that sentence
was measured this month on the Windows 10 target and is false. The OS/2 half had never been
measured at all -- this file's own prompt-file entry ends with "the Edit button's live behavior
at the box's display (window focus, any cmd flash) is the next console acceptance item" -- so
one sentence has been speaking for two platforms and asking neither.

`tools/os2/probe_spawn.cpp` asks it, and `tools/os2/probe_live.cpp` is the child built for the
asking: it lives for N seconds, writes one line per second into its own log, and exits by
itself. Nothing at the box has to be killed, which is what makes the run safe to leave going,
and the two logs interleaved by timestamp are the measurement rather than any single return
value.

    system("echo control")          returned 0 after 0 second(s)     [the control]
    system("probe_live.exe 25")     returned 0 after 26 second(s)
        child: alive 22:05:42, one line a second, done 22:06:08

So the box waits for a child that is still running, exactly as the Windows target does. And the
case that was measured is the case that matters: `promptsEditor()` answers `e.exe` under
`__OS2__`, and the full screen editor is a character-mode program. Edit holds the dialog for
the editor's lifetime on OS/2 too, and the comment in `promptfile.cpp` has been rewritten to
say what was measured instead of what was assumed.

The asynchronous form exists here as well, and it is one word:

    system("start /pm probe_pml.exe 25")   returned 0 after 0 second(s)
        child: alive 22:26:31, twenty-five seconds still ahead

cmd adds `SYS1806: The system cannot start the session in the foreground` in a background
session and starts the child anyway -- recorded because anyone who reaches for `start` will see
that message and should not read it as a failure. It is not taken here: the text-mode fronts
want the wait, because the editor takes over the screen the app is drawn on, and
`openPromptsEditor()` has no way to tell which front called it.

Not established, and left out on purpose: whether a PM-object child is waited for. The same
source was linked as a PM image through a new `build.cmd` mode -- `pmlink`, whose only
difference from `link` in the recipe is `system os2v2_pm` -- and that build also waited 26
seconds. But `exehdr` on the box prints no OS/2 object-type field for these images and the two
headers come out identical apart from the module name, so this probe never proved it was
running as PM. "PM children are waited for too" is not a claim this session supports.

Two things are worth keeping beside the numbers. The Reload button was designed for an editor
that keeps running after the spawn returns, and with neither platform's default editor does
that happen -- a correct design for a case nobody's default produces. And the November console
acceptance item is now half closed: the mechanism is measured, and what still needs eyes at the
machine is what the display does while the call waits -- a session window for `e.exe`, focus,
any cmd flash.

Field note: `if exist` tests a path relative to the current directory, not `PATH`, so "no
sleep.exe" from a script says nothing about a box whose PATH names six bin directories; and
`for %f in (...) @do` is not the command processor's syntax on this box, which is how the first
attempt at this measurement came back with SYS1079 instead of an answer.

## 2026-12-07/08 -- three Windows habits worth keeping: a sha, a linker, and wine's free console

Three things on the Windows route reported a fact that was not the fact, and each one is now
written into the tool that was wrong rather than remembered.

**An image's sha identifies the link, not its source.** Two links of the same objects, seconds
apart, differ in ten bytes (measured with `cmp -l` after a second no-change `gui-build`): one at
`0x10a`, inside the PE header's `TimeDateStamp` at `0x108`, and nine more at a 24-byte pitch from
378885 on, all of them the same byte going from `0x5a` to `0x89` -- a time-derived value,
repeated by the linker. Sizes matched and everything else matched. So a sha mismatch between two
builds of one source means nothing, and neither does a match; what identifies a build is the set
of objects it came from and the log it produces. This is why the dialog measurements are compared
by log bytes, and it is written next to the line that prints the sha:
`sha256: ... (of this link, not of its source)`.

**tlink32 exits non-zero, prints its errors, and writes an image anyway.** `gui-build`'s only
test used to be that the output file existed, so a run with seven `Unresolved external
'_pmSessions*'` lines was reported as "linked", with the sha line hashing an executable that
would have died the first time the missing symbol was reached. It surfaced when the harness's
sessions store was compiled before the harness grew it -- the sort of mistake a dialog-hunting
run makes most often, and the symptom would have appeared much later as a crash in a dialog whose
own code was fine. The linker's report decides now: any `Error` or `Fatal` line fails the build,
a non-zero exit fails it even when the output is quiet, and the file-exists test stays because
"no file at all" and "a file that should not have been trusted" are different failures.

**wine hands a GUI image a console it never asked for, and `isatty()` is satisfied by it.** The
windowed `atui.exe`, started at the box's desktop with no console, printed `atui draws on a
terminal, and there is not one here` to stderr and exited: no window, no driver log. The same
image under wine makes a window, has made windows all week. The gate was written for a real
problem -- `atui` with stdout in a pipe paints escape codes into the pipe and waits for a
keystroke that can never arrive -- but the question it asks is a question about a console front,
which makes it the wrong question to ask of a windowed one. `frontNeedsTerminal()` is the seam,
read from the same `THardwareInfo::windowed()` the dialog kit and the status band read; the
refusal and every console path are untouched, and `atui < /dev/null` still exits 2 with the same
words. The habit this one is worth: an emulator that is more generous than the target about where
a program came from will hide a start-up gate forever.

## 2026-12-08 -- the status band, seen on the Windows box

The band is the kit's `status()` sentence -- provider, model, permission mode -- in a static of
the front's own, docked along the bottom of the client area, outside the grid, with its height
subtracted from the client area before the rows are counted. Not a row of the grid: PM's band is
a window and a band that eats a row costs the user transcript. Wine's numbers are in the tvision
commit of 2026-12-07; what was owed was the box, where the UI font is a different face.

The box agrees with wine on the band and disagrees on everything around it (both rows are today's
build, with the entry field in it, so the client areas are the current ones):

    wine    status: band 13 px (UI font 13 high, menu strip 19)   cells 8x13, band docked at y=344
    target  status: band 13 px (UI font 13 high, menu strip 19)   cells 8x15, band docked at y=396

`GetTextMetrics` on `DEFAULT_GUI_FONT` answers 13 on both hosts, and `SM_CYMENU` answers 19 on
both -- PM takes the menu strip's height, this front takes the font's, and the two only happen to
be 6 pixels apart in the same direction on both machines. What the box shows that wine could not
is a band *shorter than a row of the grid*: 13 against cells 15 high, a case the wine layout
could not express because its band and its cell are the same height. The layout does not care --
`clientH - bandH - entryH` divides by the cell's height and comes out exact at 80x25 on both --
and the band follows every resize the box was driven through: 13 px at 640 wide and y=396, at 284
wide and y=368, at 684 wide and y=468.

Checked at the pixel level rather than in the log, from a capture of wine's client area: the
grid's last inked row at 322 and its black background to 324 (25 rows of 13 end there), the
field's sunken edge at 325, its white client 327 through 341 -- one pixel of margin, 13 of text,
one more -- and the band's `COLOR_3DFACE`, read off the capture as 245,245,245 rather than assumed
from the palette name, from 344 to the bottom of the 357-pixel client with nothing between it and
the field but the field's own lower edge.

Two band behaviours are wine's measurements and have not been seen on the box: the ellipsis,
because the harness's sentence on the box is four characters and no resize tried was narrow
enough to cut it, and the composed `provider | model perm: ... Ctrl-T thinking` line, because
the box has run the harness rather than the application. Both are `SS_ENDELLIPSIS` and one kit
call, and both go on the list the application's own windowed run closes.

## 2026-12-08 -- the entry field: one line is 19 px on wine and 21 px on the box

The prompt is a multiline `EDIT`, a child of the frame, docked above the band and outside the
grid, in the shape `hardwspm.cpp` gives it (`1421-1460` for the control, `1644` for the cap,
`1659` for the growth). It is the platform's control and the meanings are ours: Enter submits,
Ctrl-T folds thinking, PgUp/PgDn belong to the transcript, the Alt chords go to the frame, and
the wheel over it pages the conversation rather than the field. Both hosts, same numbers except
where the font says otherwise.

The two hosts' numbers, all measured, none converted from the other:

| | wine | Windows 10 box |
|---|---|---|
| cell font | Courier 8x13 | Fixedsys 8x15 |
| one line | 19 px = 13 text + 1 + 1 + 4 edge | 21 px = 15 text + 1 + 1 + 4 edge |
| two lines | 32 px | 36 px |
| three lines | 45 px | 51 px |
| five lines (the cap) | 71 px, with the control reporting 6 | 81 px, with the control reporting 6 |
| default client | 640x357, entry at y=325, band 344 | 640x409, entry at y=375, band 396 |
| `EM_GETRECT` return | 0, with a correct rectangle | 1, with a correct rectangle |
| formatting margin | 1,1 measured | 1,1 measured |

The font is the cell's font (`SYSTEM_FIXED_FONT`), not `DEFAULT_GUI_FONT`, and there is no
`WS_VSCROLL`: PM's entry is `MLS_WORDWRAP | MLS_BORDER` with the fixed font set on it
(`hardwspm.cpp:1444`, `1459`), and a one-line strip with a scroll bar is a lie about there being
more to see. It is also what makes the constructor's plan exact -- one text line *is* one grid
row, so the height asked for is the height the control draws, and the 2 px difference between the
plan and the control (17 planned, 19 measured on wine; 19 against 21 on the box) is the sunken
edge and is handled by growing the window before it is shown rather than by clipping the field.

Growth asks the control. PM measures every word and wraps them by hand because its MLE will not
say (`hardwspm.cpp:1560`); an `EDIT` answers `EM_GETLINECOUNT`, and its answer is by construction
the layout it is drawing. The rules were then measured on the box, through the product, because
that is where they have to hold:

- one hard break gives 2 lines, and the strip 36 px;
- text *ending* in a hard break gives one line more than the text has visible lines -- 3 lines and
  51 px -- which is PM's rule, arrived at independently by a different control;
- a 40-character word with no spaces at 284 px wide gives 2 lines (it breaks inside the word) and
  the same word at 684 px gives 1, with the strip shrinking itself on the resize;
- the cap comes from `pmKitPromptLines()`, reads 5 in the harness, and holds: 442 characters the
  control counted as 6 lines produced 81 px, five lines, and the transcript's own scrollback
  carries what is left over. Nothing about the cap is a literal in the front.

The keys, on the box: PgUp and PgDn arrived at the application as `pmTranscriptPage` -1 and +1;
Alt+S arrived as `keyCode=1E73` through the field's forwarding, the same value wine gives; a
submit carried 221 bytes intact -- then 40, then 35 -- with the field empty and the strip back at
one line afterwards, and the grid giving its rows back one per 15 px as the strip grew and
shrank (`80x25 -> 24 -> 23`, `35x21 <-> 35x23`, `85x28 <-> 85x29`).

Two SDK answers had to be measured because the documentation and the hosts disagree, and both are
in `tools/bcc/probe_entry_rect.cpp` so the next host can be asked again:

`EM_GETRECT` fills in a correct rectangle and reports whether it bothered -- wine says FALSE, the
box says TRUE, both holding the right numbers. A first version of the credibility test asked
whether the call had failed and so fell back to an assumed margin *on the machine where the API
behaves as documented*: the box's first run of the field logged `no credible formatting rectangle
-- assuming a 1 px margin`. The return code is now not consulted; the rectangle is examined
(non-empty, inside the client) and believed on what it is. `WM_SETTEXT` sends no `EN_CHANGE`, in
either direction, on either host -- typing notifies and `EM_REPLACESEL` notifies, which is what a
Ctrl-V inside the control uses, so every path a user takes is heard about. The one caller that
does not notify is the driver clearing the field after a submit, and it asks for the recount by
name. The box showed the silence directly: 221 characters in, `entry lines: 3`, height still
21 px.

Not measured, on either host, and not claimed: **Shift+Enter**. The shift half of that keystroke
is a `GetKeyState` on the target thread, which a posted message cannot touch, and both hosts have
had their real pointer and keyboard held by something else for the whole of this work. It stays
unmeasured rather than verified. Neither has any of this run on anything older than Windows 10.

## 2026-12-08 -- the field's instruments, and two measurements they reported without making

`tools/bcc/entrydrive.cpp` drives the field from outside its process -- `geom`, `set`, `paste`,
`type`, `enter`, `page`, `alt`, `click`, `framesize`, `wheel`, `wheelentry` -- and
`tools/bcc/probe_entry_rect.cpp` asks the SDK the questions the growth engine answers with. They
exist because neither host has had a usable pointer, and everything above came through them. Both
got things wrong in ways worth writing down, because a tool that prints a number is easy to
believe.

It reported `EM_GETRECT failed, error 0` while holding the correct rectangle in the same struct,
because it asked the call whether it had failed and wine answered yes. It now prints the
rectangle, the margin the driver budgets a line with, the return code and the error code on one
line, so two hosts are compared on numbers instead of on a word one of them got wrong.

And it sent a wheel with no direction. `WM_MOUSEWHEEL` carries its delta in the high word of
`wParam`; the tool cast the delta straight to `WPARAM`, which puts it in the low word, and the
driver reads `HIWORD`, got 0, tested `> 0`, and took the down branch. So every wheel the tool
sent -- up or down, at the frame or at the field -- arrived as `mwDown`, and a reading of mine
that said *the wheel over the field pages the transcript* was sitting next to a `wheel=2` that had
never varied in its life. The forwarding itself was real: one event per wheel sent to the field,
the field unchanged. The direction was not measured until the shift was put in, after which the
box answered 1 (up), 2, 2 for up-down-down and 1 for a frame wheel up, and wine, re-run with the
same corrected tool, answered 1 and 2 the same way with the field at its cap's 71 px and its 440
characters untouched -- the conversation paged and the prompt did not.

`wheelentry` exists because a wheel aimed at the frame cannot distinguish forwarded from native:
the transcript pages either way, and only a wheel that lands on the child can say whether the
child was listened to.

Three field notes on the methods themselves. A `WinMain` probe needs the script's `gui-probe`
mode: `probe` links as a console image and the honest failure is `Unresolved external '_main'`,
which is the linker saying the entry point is not the one it expected, not a broken toolchain.
`probe` mode `cd`s to the object directory, so a relative source path becomes `Could not find
file` there; absolute paths in both scripts, always. And a screenshot taken after the harness's
idle timeout shows a desktop and no window -- one capture this session shows exactly that, and
the numbers in the log beside it were taken while the window was still up, which is the kind of
gap that only shows up when the picture is actually looked at.

File transfer got one correction too. `WebClient.UploadFile` posts `multipart/form-data`, so a
listener that saves the request body saves the framing around the file as well: 16437 bytes for a
16239-byte PNG, with the image intact between the boundaries. `Invoke-WebRequest -Method Put
-InFile` sends the raw body and arrived byte-exact, md5-checked both ends. The GET direction was
already md5-checked at the destination before any file was put in place, which is why the two
source trees are known to be identical to the commit each measurement was taken from.

Gates around all of it: the three Linux configurations build and pass ctest; the era sweep is 246
of 246 compile clean under Borland 5.02; gate98 reports the same 139 diagnostics in 12 files it
did before the band and the field existed. The target built the field's sources itself, from the
same bytes (`md5` checked at the destination), in about two minutes, and produced the same
393216-byte image wine produced -- which, per the first entry above, is a fact about sizes and
not about shas.


Gates: OS/2 build rc 0, build id `dd72`, with `build.cmd` carrying the new `pmlink` mode; the
probes are compiled by their own modes, not by the tree build. The comment change in
`src/core/promptfile.cpp` is carried through the Linux builds, the era sweep and the selftest.

## 2026-12-09 -- the transcript's bar: 18 px on the box, 17 under wine, and a thumb that has to be measured twice

The windowed front grew a vertical scroll bar along the right edge of the page, in
`hardwspm.cpp`'s shape and answering through the seams it already had (`pmTranscriptExtent`,
`pmTranscriptJump`, `pmTranscriptPage`). What is worth keeping from the increment is not that it
works but the number of ways the two hosts disagree about a control that is three lines of
`CreateWindow`.

Both hosts, each asked directly -- wine and the box built the same bytes (the driver file
md5-identical at the destination), and the box's image is the one it linked, sha256 `743ed40f26b5…`
checked against its own build log after the copy out of a build directory that eats fresh images:

    wine    scrollbar: 17 px wide (SM_CXVSCROLL), docked at x=640, 325 px high, right of the grid
    target  scrollbar: 18 px wide (SM_CXVSCROLL), docked at x=640, 375 px high, right of the grid

    wine    window: grid 80x25 cells of 8x13, client 657x357, entry 19 px, band 13 px, bar 17 px
    target  window: grid 80x25 cells of 8x15, client 658x409, entry 21 px, band 13 px, bar 18 px

An `SM_CXVSCROLL` a pixel wider, a client 1 px wider to pay for it, and 80 columns intact on both:
640 px of grid plus the bar's own column, which is the whole design (PM's `3391` for the width the
window asks, its `1203` for the same width subtracted before cells are counted). 375 is
409 - 13 - 21, client minus band minus entry, and 325 is 357 - 13 - 19: the bar ends where the
field begins, on both, without either one being told to.

The fits case is the same claim in the other direction. One line of transcript in a 25-row page,
`SBM_SETSCROLLINFO` with range 0..0 and `SIF_DISABLENOSCROLL`, and `GetScrollInfo`/`IsWindowEnabled`
answer `range 0..0 page 0 pos 0 visible=1 enabled=0` on both hosts; the crop of the bar at that
moment has no thumb in it at all. Eight submits later the same question answers
`range 0..40 page 25 pos 16 enabled=1` on both.

The thumb is where measurement pays. The arithmetic on the box: 375 px of bar, 17 px arrows, a 341
px trough, 25 of 41 lines is 207.9 px. Down the bar's own screen rectangle -- taken from
`bar info`, so the crop is the control and not a window position plus an assumed border -- the
trough is the theme's 240/255 dither and the thumb is a flat run:

    y 152..355  (204 px)  rgb(240,240,240)      the box, at pos 16, the bottom
    y  77..280  (204 px)                        three wheel notches later, at pos 7

75 px for nine steps of a 133 px travel, which is 8.3 px a step. Wine says the same thing at its
own size, in the run its own numbers came from: 175 px of thumb where 25 of 41 lines in a 291 px
trough predicts 177.4, its bottom border at 307 against a trough that ends at 308.

The bar's verbs are PM's mapping, so an arrow is a wheel notch, the trough a page and the thumb a
jump, and the step is the kit's: one `SB_LINEUP` moves the view 3 lines on wine and 3 lines on the
box, which is `settings::wheelLines` arriving through a different door. A held arrow on wine is 16
notches and the view falling 16, 13, 10, 7, 4, 1, 0; a held trough is 25 page-downs and
`SB_ENDSCROLL` with the view at the bottom and no further; a dragged thumb says 16, 12, 7, 3, 0
with the view behind it, `SBS_AUTOTRACK` having never been mentioned because it does not exist on
this platform. On the box, none of those three holds -- see the next entry.

Two resizes worth recording, because the bar is the part that shows a wrong extent. Grown to
900x700: the box's client is 884x661, grid 108x41, bar 18x627, and the bar disables itself,
`range 0..0 page 0` -- 41 lines fit a 41-row page. Shrunk to 500x300: client 484x261, bar 18x227,
`range 0..48 page 15 pos 34`, the transcript reflowed from 41 lines to 49 over the narrower grid
and the thumb's maximum with it. Back to the birth size and both hosts return to the first state
exactly -- on the box, 658x409, bar 375, `range 0..40 page 25 pos 16`.

That last one was nearly a false accusation. The first pass restored the window to the size in the
driver's own "asking for" line, 674x446, and came back with an 80x**24** grid, which reads as a
front that cannot survive a round trip. The driver grows the window at birth when the entry control
reports a taller line than it planned --
`entry: planned 19 px, the control says 21: the window is grown 2 px` -- so 446 was the size before
the correction and 448 the window. Reading the size off the window itself restored 658x409 exactly.
Two pixels, one row of text, and a wrong conclusion available to anyone who asks a script what the
window was rather than asking the window.

## 2026-12-09 -- the bar's four verbs, and three instruments that reported measurements they had not made

`entrydrive` grew `bar <info|down|move|up|click> <y>`, `bardrag <y0> <y1> [n]`, `vsb <code> [pos]`
and `vsbmany <code> <n>`. The split is the one every verb in that tool lives by: `bar` asks the
control, so its hit-testing and mouse handling are in the loop, while `vsb` addresses the driver's
`WM_VSCROLL` switch with the control out of the way and `vsbmany` sends a burst of them. A dead
switch and a dead bar look the same from the outside, and the pair is how you tell which one you
are reading; the burst exists because a held trough is a rate as well as a code.

Three things had to break first, and all three are the same shape -- a tool printing something
other than what it asked about.

`bar info` printed `range 0..0 page 0 pos 0` and that was nearly recorded as the bar lying about
the page. `GetScrollInfo` fills only the fields whose bit is set in `fMask`; the struct was memset
and `fMask` set nothing, so the call was asked for nothing and the print printed the tool's own
initialisation. With `SIF_ALL` the same bar answers `range 0..40 page 25 pos 16`.

`bar down` never returned, and every step after it in the script measured nothing while a drag was
held open forever. A scroll bar takes the mouse on its button-down and runs a message loop of its
own until the button comes up, so `SendMessage` waits for a handler that does not return until the
drag ends. The verbs post now, which is what a mouse does: it does not wait for the application to
finish thinking. Ordering survives, because posted messages go to one queue in the order they are
posted.

And the liveness check was wrong in a way that manufactured a bug. `pgrep -f 'appo/atui.exe'` never
matches under wine, because the process's `argv[0]` is `atui.exe` with no path in it, so a run of
`bar down` reported the application dead over and over and a line reading *the trough kills the
application* went into notes on the strength of it. `pgrep -x atui.exe`, and `entrydrive geom`
finding the frame or not, say the process was alive through the press, the hold, the drag and a
submit afterwards. It is worth being specific about why this mistake was so easy to make: the tool
that asks a question and the tool that checks whether anyone is home were both wrong in the same
direction, and the only thing that caught it was a third instrument -- the window manager's own
list of windows -- disagreeing with both.

The pixel reading got the same treatment. An early version decoded the PNG itself and sampled a
column beside the bar, which is how a screenshot can be made to confirm anything; the profiler now
cuts the column with netpbm, asks the decoder for the image's size, and refuses to profile a height
it does not have rather than returning padding and calling it the bottom of the trough.

Two facts about hosts, since the box refused what wine allowed. A press posted from another process
repeats under wine and does not repeat on Windows: one code and an `SB_ENDSCROLL` at any hold
length, and a `bardrag` produces a single `SB_THUMBTRACK` for the position the thumb already had.
The likely mechanism is that the control's repeat timer and its thumb tracking consult state a
cross-process message does not carry -- the target thread's asynchronous mouse state, and the real
cursor position -- but that is the likely mechanism and not a measurement: nothing in this rig can
put a cursor where the box's `LogonUI` will not lend one. What the box *did* answer is kept
separate from what wine answered, in the docs and in the tool's own comment, so that the next
person does not read wine's repeats as a fact about Windows.

The last instrument to break was the harness around the driver. The driver counts its event-loop
beats and logs every 512th, and the claim that "the application is not in its own loop while the
bar holds the mouse" was resting on the absence of those lines -- at 20 ms a beat, ten seconds a
line, an absence that could not distinguish a stall from an idle application. At every 64th beat
the same experiment is legible:

    wait #640 t=20 dirty=0 keys=0 mouse=0
    vsb code=3   x39 in two seconds, no wait line among them
    vsb code=8 pos w=0 l=2
    wait #704 t=20 dirty=0 keys=0 mouse=0

The application's wait loop really does stand aside while the bar has the button, which is why the
handler answers the bar through functions that do not need the application's own frame of mind, and
why a wheel event queued by an arrow waits in the queue until the hand lets go.

PowerShell, once more and briefly, since it cost two runs: a double-quoted string containing
`$n:` is a drive-qualified variable reference and the script does not run at all, so `${n}:`; and a
`[System.Management.Automation.PSParser]::Tokenize` of the script on the box, before starting it,
is cheaper than discovering that forty seconds later. Long sequences go in a script file run
detached with its report in a file, because the remote tool caps a command at thirty seconds.

Gates: the three Linux configurations build and pass ctest; the era sweep is 246 of 246 compile
clean under Borland 5.02; gate98 reports the same 139 diagnostics in 12 files it reported before
the band, the field or the bar existed. Neither of this increment's two files is in the sweep's or
the Linux build's set, and both are compiled by Borland 5.02 -- the tool on both hosts, the driver
on the box as well.


## 2026-12-09 -- the frame's menu, and two things believed about Win32 that were only ever believed about wine

`hardwwin.cpp` now builds a menu bar with PM's items and PM's ids -- 1101..1110, 1201, and 1140 up
for the conversations -- and answers `WM_COMMAND` by injecting the Alt chord the application's
command table already answers, the same translation `pmTakeCommand` performs at
`tvision/source/tvision/hardwspm.cpp:1020`. A pick is therefore not a new door into the application,
which is the property worth having: the two fronts cannot disagree about what a menu item means,
because a menu item *is* a keystroke. `dialogs.cpp`'s `sessionsMenuChanged`, null until now with the
reason that this front had no menu to keep in step, has a real builder beside the menu it keeps in
step.

Six verbs went into `entrydrive` for it: `menu` (read the frame's menu from outside), `menucmd <id>`
(a posted `WM_COMMAND`: a pick with no mouse), `menupop <letter>` and `menuend` (`SC_KEYMENU`, and
`WM_CANCELMODE` out of it), `menubar [x] [h]` (a posted `WM_NCLBUTTONDOWN` carrying `HTMENU`, which
is what a click on the bar becomes), and `dlgclick <word> <text|#id>` (`BM_CLICK` to a dialog's
button, the only way to change the store with no pointer, and therefore the only way to measure that
the menu's rows follow it). `wins` came out of the failures and stays because it is the answer to
"what is that window's class" for anything this tool did not make.

Four instruments lied, in four different ways, and each one was about to be recorded as a fact about
the front.

`menu` printed **nothing at all** and nearly went into the notes as agreement. The format had
`%*s[%d]` with a width argument and one `%s` fewer than there were string arguments, and Borland's
`printf` takes its arguments in order without complaining: the first number printed was 4248298,
which is not a width but the address of a string literal. Menu indentation is two literal spaces
from a variable now. `wins` had the same disease in a smaller place and printed widths for windows
whose `GetWindowRect` had failed, so the call is checked and the rectangle emptied when it fails.

Dialogs are class **`#32770`**. The first `dlgclick` asked `FindWindowEx` for `#32768` and reported
that a dialog which `xwininfo` could see did not exist; `wins` settled it, and the lookup now walks
every top-level window matching a substring of the title, because a substring needs no quotes and
BC5's startup splits arguments on spaces whatever the quoting looks like. The button may be named by
text or by `#<control id>`: `dlgclick Sessions #1495` is the form that cannot disagree with a label.

`Sessio&ns` has the mnemonic **n**, not s. `menupop s` produced no popup on the target and that was
the tool's guess, not the menu's: `SC_KEYMENU 'n'` opened it first time. (It is the same letter the
application's own chord for that dialog uses, which is how PM's resource was written and how this
one is too.)

And the box's build script stopped with two errors in `src/main.cpp`: `-DATUI_VERSION` was missing.
The harness build script this one was adapted from drops it with a note that nothing in the compiled
set reads it -- true of an image whose entry is `tvhello.cpp`, and quietly false of the application
image, where `usage()` and the banner print it. A note that was true of a smaller build is a lie
about a bigger one.

The measurements. On the box the menu costs **20 px** of client area; on wine, 19; `SM_CYMENU`, the
number PM asks and the number the status band's line still prints, says 19 on both. The window is
grown by the measured number before it is shown, so the grid is what it was -- 80x25 in 658x409 on
the box, in 657x357 on wine -- and `SetMenu`'s own `WM_SIZE` is visible in the log as a pair of lines
that cancel out before the window appears:

    resize: grid 80x25 -> 80x23 in a 658x389 client
    menu: 3 items, 658x409 client before, 658x389 after: it costs 20 px
    resize: grid 80x23 -> 80x25 in a 658x409 client

Every id was picked, on both hosts. Each produced its chord line and its dialog, seen from outside
as `win: 0x580450 #32770 "atui - Settings" ...`; `menucmd 1199` answered `command 1199: no chord for
it` instead of vanishing; and the rows followed the store:

    menu rows: shown 2 of 2, active 1        (after the dialog's New button)
    menu rows:   [2] id=1140 "1. Session 1"
    menu rows:   [3] id=1141 CHECKED "2. Session 2"
    menu: session row 0                      (menucmd 1140)
    menu rows: shown 2 of 2, active 0
    menu rows:   [2] id=1140 CHECKED "1. Session 1"
    menu rows:   [3] id=1141 "2. Session 2"

Nothing that was already measured came loose: Alt-P at the keyboard still arrives as `keyCode=1900`
and opens Providers, the field's `EN_CHANGE` still fires for a paste (`entry change chars 26 lines 1
h 21`), the bar is still 18x375 and still answers `SB_LINEDOWN`, and three resizes still land on the
arithmetic exactly -- `108x40 in a 884x641 client`, `58x13 in a 492x241`, `80x25 in a 658x409`. A
pick taken while a dialog is up is queued rather than lost: the second pick's chord fired between
`dialog: prompts closed, answer 2` and `dialog: settings opening`.

Then the two corrections, which matter more than the list. **The popup and the outside read are the
target's, not Win32's.** On the box a posted `SC_KEYMENU` opens a real popup -- `#32768`, 171x209 at
the bar's left item -- and its capture shows the eleven items with their separators, while a second
capture shows the Sessions popup at 142x37 before a conversation exists and 150x81 afterwards with
the check mark beside the active row. Under wine, neither `SC_KEYMENU` nor a posted `HTMENU` click
produced a popup of any kind. The read split the same way: on the box, `GetMenu` *from another
process* returned `0x48a0423` and dumped the whole tree with every id correct, an outside witness for
the contract the two fronts share; under wine the same call returned a non-null handle whose
`GetMenuItemCount` said 0 with no error set. Both facts are now written per host in the driver's
comment, in the tool's message, and in the commit that withdrew them, because before the box ran
both had been recorded as properties of Win32 on wine's authority alone.

One thing is the same on both hosts and it is the front's own doing: **the keyboard cannot open the
menu**, because the window procedure translates every key message for the grid and passes none to
`DefWindowProc`, which is the only thing that enters menu mode. So the bar is a mouse affordance and
the keyboard route into its commands is the chord table. And an open menu holds the application the
way a held thumb does -- the beat counter stands still while the popup is up (`wait #64` before, the
same `wait #64` 1.5 s later, `wait #128` only after `WM_CANCELMODE`), which is the reason a handler
that answers the menu must not need the application's frame of mind either.

Gates: the three Linux configurations build and pass ctest; the era sweep is 246 of 246 compile clean
under Borland 5.02; gate98 reports the same 139 diagnostics in 12 files it reported before any of
this front's furniture existed. The driver and the tool are compiled by Borland 5.02 on both hosts,
and the box's 244-unit build of the application image reported zero failures with its sha256 checked
after the copy into the run directory.

## 2026-12-09 -- the application answers a real model on a Windows screen, and Windows refuses
 to show it

`BCC_NET=1 tools/bcc/bcc-run.sh gui-app` is Borland's spelling of "put a socket in this image":
`ATUI_HAVE_NETWORK=1` on every compile and `ws2_32.lib` on the link, the name this SDK ships (there
is no `wsock32.lib` or `ws32.lib` in `C:\BC5\LIB`, checked before it was typed). It is the first
Borland image in the project with a transport in it. The layer itself was not in question -- the
suite has run `sock_win.cpp` over a LAN through Winsock for weeks -- what had never happened was
linking a program that could use it.

The first attempt produced a clean build, a clean run, and a refusal:

    This build of atui has no network transport, so there is nobody to ask.

That is `src/core/ai.cpp`, the `ATUI_HAVE_NETWORK=0` answer, in an image whose link line said
otherwise. The objects came from the previous network-off build: the cache's invalidation rule was
"any header newer than the stamp", and a define is not a file's mtime, so two words in the
environment were the difference between two images and the build system could not see either. A
stale object is normally caught by the symbol it is missing; this one was caught by a sentence on
the screen, which is the worst place. The flags a cache was filled under are now recorded in
`.flags` beside its objects and a mismatch drops the cache the way a header change does. After that the same
command takes 244 objects, 45 KB more image, and `strings` finds `WSAStartup` in it.

The measurement, both hosts, against `http://10.196.88.170:10001/v1` -- `Ternary-Bonsai-2-27B-PQ2`,
the live model the Linux and OS/2 passes use, reached from the box with `HTTP 200` on `/v1/models`
before the application was blamed for anything. A config file with that provider, `ATUI_CONFIG` in
the environment, a prompt pasted into the field and `WM_CHAR 0x0D` to submit -- no pointer, no
keyboard, the same tool as always. The band came up reading `cpp | Ternary-Bonsai-2-27B-PQ2  perm:
in-project ok, a model checks the rest  Ctrl-T thinking` -- **95 bytes, hash `af95c474`, the same on
both hosts** -- and the two prompts produced, on wine and on the Windows 10 target identically:

    grid row  0 |atui (M2): type a message and press Enter.|
    grid row  2 |> Reply with exactly the word PI.|
    grid row  4 |[+] thinking (116 chars)  click/Ctrl-T to expand|
    grid row  6 |PI|
    grid row  8 |> What is 7 times 6? Answer with the number only.|
    grid row 10 |[+] thinking (88 chars)  click/Ctrl-T to expand|
    grid row 12 |42|

The transcript's extent moved 1 → 3 → 5 → 7 → 9 → 11 → 13 lines as the two turns streamed, the
thinking blocks arrived at 116 and 88 characters, and the Sessions menu row took the
conversation's title (`1140 CHECKED "1. Reply with exactly the word PI."`). The Providers dialog, opened by Alt-P
with a provider live behind it, logged `providers models, 1 row(s), chosen
[Ternary-Bonsai-2-27B-PQ2_0.gguf]` -- a list it fetched over a socket, on the box as on wine. The
band's permission clause says `a model checks the rest` where the no-transport config said `asks
outside`: the application's model-backed judge turns on with the transport, which is a nicer way for
a status line to describe itself than any new instrument this pass could have added. Nothing already
measured came loose: Alt-P, the field's `EN_CHANGE`, the bar's `SB_LINEDOWN`, the menu's rows, and
`done:` / `destroy:` with no process afterwards (39 paints and 1081 runs on the box, against 7
paints and 185 runs for the menu pass with nothing to say).

**Those `grid row` lines are the increment's real finding, and they exist because Windows refuses to
show its own windows.** The first version of the box's script captured the frame with `PrintWindow`,
which returned TRUE and wrote a bitmap containing one distinct colour. Not a locked-desktop
artefact, not a driver bug: the grid is `ExtTextOut`'d from the driver's shadow, so no part of it
lives in an object the system can redraw on request; the band is a `STATIC` and can be read with
`GetWindowText`, the transcript cannot; and MSAA is not available because BC5 has no `oleacc.h`. So
the front grew a reader for its own screen -- `entrydrive grid` posts a registered message and the
driver writes the shadow to its log, trailing blanks cut, unprintables dotted -- and every claim
above is a line from that dump rather than a picture of one. The script's shot lines now print how
many colours they found, so a blank capture cannot be filed as evidence again:

    shot 02-answer.png (PrintWindow=True, 674 x 468, 1 distinct colours sampled: a blank, here)

Two things about registered messages, both measured rather than read, because the first draft of
this got them wrong in a way that would have worked on neither host. `RegisterClipboardMessage` is
not in BC5's headers at all -- grep of the whole INCLUDE tree, nothing -- and in later SDKs it is
not a call but the constant `WM_USER+501`, `0x05F5`: a program using the old name and a program
using
`RegisterWindowMessageA` would post and listen at two different numbers while both lines looked
correct. And a registered number is allocated per session, so the two hosts differ: the driver
reported **`0xC02D` under wine and `0xC2A2` on the box**, which is precisely why nothing may
hardcode one. `entrydrive grid` refuses to post anything below `0xC000` rather than discover this
again.

Gates: the three Linux configurations build and pass ctest; the era sweep is 246 of 246 compile clean
under Borland 5.02; gate98 reports its standing 139 diagnostics in 12 files. The networked image
built on the box reported `failures=0, objects=243` with its sha256 checked in the run directory
after the copy, and the tree's `hardwwin.cpp` and `entrydrive.cpp` were hashed identical to the
commit on the box before that build started.

## 2026-12-09 -- reading the image back: what the networked front actually asks Windows for

Nothing here is new code. It is `tdump`, the tool that has been in BC5's BIN all along, pointed at
the images the two hosts built, because "the image links no `ws2_32.lib`" and "the image needs
`ws2_32.lib`" were both sentences written without looking, and the second one is what the build
script's comment said.

The box's own image, the wine-built image, and the network-off image from the menu pass all import
from four DLLs: `KERNEL32.dll`, `USER32.dll`, `GDI32.dll` and **`WSOCK32.dll`**. Not `ws2_32.dll`.
The reason is in `C:\BC5\LIB`: `import32.lib` carries 74 entries bound to `WSOCK32.dll`, so
`socket`, `send`, `select`, `recv`, `ioctlsocket`, `gethostbyname`, `WSAStartup` and their ten
companions resolve there, and `ws2_32.lib` -- which does exist, and does name `WS2_32.dll` inside
itself, with `mswsock.lib` beside it and no `wsock32.lib` anywhere -- is never reached. Proof
that it is never reached: relinking the same 243 objects with `ws2_32.lib` struck out of the response file
yields a `2596864`-byte image, byte count and all, with the same four DLLs, and running it says `NU`
-- the same live model, the same prompt shape, the same thinking block at 136 characters. The flag
still means something (`ATUI_HAVE_NETWORK=1` is what makes the program ask the question at all), and
its library is now commented as the no-op it is rather than left to look load-bearing.

The network-off image imports those same fourteen Winsock functions. `src/net` is in every link, as
that target's comment has always said it had to be, so "network off" was never an import-level
property: the sockets are in the binary either way and the define decides whether anything says
`connect()` to them.

The header claims, from `objdump -x` on both images: `Magic 010b (PE32)`, `Subsystem 2 (Windows
GUI)`, `MajorSubsystemVersion 3, MinorSubsystemVersion 10`, `MajorOSystemVersion 1`,
`MajorLinkerVersion 2` (tlink32's own). Subsystem 3.10 is Borland not stamping a floor, which is the
opposite of every linker that came after it, and it means nothing in the file will tell Windows
98 or 2000 that it is not for them. The import lists contain nothing that post-dates Windows 95 by name --
`GetStringTypeW`, `GetVersionExA`, `QueryPerformanceCounter`, `CreatePipe`, `SetHandleCount` and the
rest are all Win32 from the beginning, and the newest thing this front reaches for is
`RegisterWindowMessageA`, older than the driver that uses it.

That is an inspection, not a boot: whether the four DLLs on a 98 or a 2000 box answer all fourteen
Winsock names, and what a 3.1 machine does when handed a PE32 image at all, remain to be measured on
machines that can say. What it buys now is the knowledge that the era question for this front is a
question about DLL contents and not about a linker's opinion.

## 2026-12-10 -- the real pointer and the real keyboard, on both hosts

Six increments of Windows passes drove this front with posted messages and left comments saying why:
no program could reach a real mouse on either host. The note was carrying two things, one of them a
self-inflicted wound that had made every pass on the box blind. The application had been launched
there with `Start-Process -WindowStyle Hidden` since the beginning, and `SW_HIDE` in the startup
struct survives the driver's one `ShowWindow( gWin, SW_SHOWNORMAL )`: `GWL_STYLE` read 0x04CF0000
with `WS_VISIBLE` clear, the z-order walk (`GW_HWNDFIRST`/`GW_HWNDNEXT` from `GetShellWindow`)
returned `[IME] "Default IME"` and `[Progman] "Program Manager"` and nothing else, and no pointer
event could have landed on that window at any point in any pass. Launched without the flag the style
is 0x14CF0000, and a `CopyFromScreen` of the same rectangle is 674x468 with 15 distinct colours in
it, which is a menu bar reading `File Sessions About`, a transcript, an entry field and the band. The
front had been behaving itself on that machine for weeks unseen.

Two injectors, one per host, and one rule between them: **the injector is never the witness.** On
the wine host, `xtestprobe` -- `XTestFakeMotionEvent`/`XTestFakeButtonEvent`/`XTestFakeKeyEvent`
through `dlopen`, because XTEST 2.2 is present and the standing note that the screensaver held it was
simply not true. On the box, where the desktop channel is dead, PowerShell calling user32:
`SetCursorPos` and `mouse_event` and `keybd_event`, run in the box's own interactive session
(`WinSta0\Default`, session 1, `UserInteractive True`; the console session 3 belongs to LogonUI,
which is what the old note mistook for the whole story). Every event they send is read back through
something the front owns -- `entrydrive geom|bar|wins|grid`, or `hardwwin.log` -- and every injector
call prints its own line into the pass record, because a silent injector and a platform that refuses
look identical in a log that only contains the answer. That rule paid for itself three times over;
see the paragraph of self-corrections at the end.

**The menu, by hand.** One real click on `File` at the bar's own coordinates produced popup
`#32768` 171x209 at the client's top-left: the system's menu loop, entered by a mouse, which is the
artefact that says a click arrived -- not focus, since the frame already held `_NET_ACTIVE_WINDOW`
under wine while every posted `SC_KEYMENU` and `WM_NCLBUTTONDOWN HTMENU` did nothing of the kind.
Seven more real clicks down the popup, and an eighth that doubled one row, produced `command 1101
-> Alt-H help`, `1102 undo`, `1103 providers`, `1104 settings`, `1107 prompts`, `1105 theme` twice
and `1106 switch model`, each with the dialog title it opened, each closed again by the driver's
own close verb with `wins` confirming it went. The doubled row is the pass's arithmetic, not the
bar's: it divided the popup's 209 px by the eleven rows it assumed rather than the rows the bar
drew, and it is kept here because the alternative is a story in which the clicks were more precise
than they were. `Sessions`
opened 142x37 and `About` 130x28: heights that are their row counts, which is how a popup is known to
have opened rather than having been imagined. Under wine the same walk produced 1101, 1102, 1103,
1104, 1107, 1105, 1106 and 1110, and the last of them is how that instance left. On the box the pass
ended the same way, a real click on the bottom row of `File`'s popup: `command 1110 -> Alt-X quit`,
`done: 193 paints, 7127 runs, 9 keys, 5847 waits`, `destroy: the window is gone`, zero processes.

**The field and the keyboard, by hand.** The edit's rectangle came from `FindWindowEx` and
`GetWindowRect`, not from a guess: 658x21 at the foot of the client. A real click there, then real
keystrokes, then `entry chars: 13`. A real Shift+Enter made it `entry chars: 15` and
`entry lines: 2 (EM_GETLINECOUNT)` with the count of `entry: submit` lines still zero -- the newline
stayed and nothing was sent, which is the property, and which retires the owed line "Shift+Enter has
never been measured anywhere", its shift half being a `GetKeyState` that a real key reaches and a
posted one never did. A real Enter then submitted, and on the box a typed 31-character prompt
became `entry: submit 31 byte(s)`, `[+] thinking (136 chars)` and a `|PI|` row in the transcript.
Real `Alt+P` opened `#32770 "atui - Providers" 531x426` and a real Escape closed it. Under wine the
chord arrived at the driver as `key 1: vk=86 scan=2F ch=00 state=0002 -> keyCode=2F00`, the shift
state in the same word that the
posted chord leaves zero.

**The bar's mouse habits, which is what the list actually owed.** A real click in free trough above
the thumb is `SB_PAGEUP` and `SB_ENDSCROLL`, and the view went 26 to 3; below the thumb it is
`SB_PAGEDOWN` and `SB_ENDSCROLL`, 0 to the bottom of the range. A real thumb grab and a
fourteen-step drag is fourteen `SB_THUMBTRACK` at 3, 5, 7, 9, 10, 12, 14, 16, 18, 20, 22, 23, 25,
26 then `SB_THUMBPOSITION` then `SB_ENDSCROLL`, with the transcript moving under each one; wine
mirrors it going up. A thumb held without moving is one each of `SB_THUMBTRACK`,
`SB_THUMBPOSITION`, `SB_ENDSCROLL` and no movement, correctly, and for two runs that behaviour was
written down as "the bar does not repeat here" because the hold was 40 px above the bar's bottom
edge and the thumb was 184 px tall and in the way. Held free trough, two real seconds and four, is
the measurement the posted press could not make: **27 `SB_PAGEDOWN` in 2 s and 58 in 4 s on the
box, 34 in 2 s and 70 in 4 s under wine** -- about 14 and 17 a second, which is the two hosts' own
repeat settings talking rather than anything this front decides. It means the driver's comment
about a held trough producing 39 page steps was right on both platforms and provable on neither by
the method it was written with. One arrow click, measured from a parked position on a quiet
transcript: `SB_LINEDOWN`, `SB_ENDSCROLL`, and the view moved three lines, and the top arrow undid
exactly three (`0 -> 3`, `4 -> 1`), which is the wheel's step, because `hardwwin.cpp` sends
`SB_LINEUP`/`SB_LINEDOWN` through `queueWheelStep` rather than giving them a step of their own. The
wheel: three notches, nine lines, symmetric, on both hosts. On the box "on both hosts" includes a
machine whose `GetSystemMetrics` answers `SM_MOUSEPRESENT 1`, `SM_CMOUSEBUTTONS 2` and
`SM_MOUSEWHEELPRESENT 0`: three mouse devices are listed, the system says there is no wheel, and
the notch arrives anyway and scrolls. A front that trusted that flag would be filing this as a
platform refusal today.

**What the box does genuinely refuse,** since the list still has to be the right one.
`SetForegroundWindow` returns False once `Progman` holds it, so a keyboard measurement has to
relaunch the application or catch the grace its creation window gets. `PrintWindow` on the frame
returns TRUE and paints one flat colour, because the grid is not in the window's paint -- it is the
driver's own shadow, blitted -- so the only honest capture is the desktop's bits. `WindowFromPoint`
answers `[SysListView32] "FolderView"` for every point offered, including points deep inside the atui
client, so hit-testing questions get answered by popups, movement and logs, and not by that call. And
the windows-mcp desktop channel is dead on this machine: no `Screenshot`, no `Snapshot`, the control
indicator unable to find a cursor, the last successful GUI completion some days before this pass.
That is what the desktop channel costs, and it is why the injector is a PowerShell script.

**Three bugs the pass found in its own instruments,** each of which produced a fake result that was
one line from the record. The hidden window, above, twenty-odd passes of a front that had never been
visible. Alias resolution in PowerShell, where a built-in alias beats a function of the same name:
`function Where` was `Where-Object` and `function H` was `Get-History`, so a geometry reader returned
nothing and an injector injected nothing, and the pass wrote down "0 codes" as the box's answer to a
held button. And `xtestprobe` the binary was older than `xtestprobe.c`: it had no `hold` verb, so it
answered the ask line and did nothing, and wine was about to be recorded as a platform where a held
button does not repeat, which is the exact opposite of what it does. What guards each now: the
injector prints what it did and the record keeps that line; a fill loop checks that the submit count
moved before it measures the bar, and stops rather than clicking a disabled control
(`enabled=0`, and the front's own extent line saying `(fits)`); and a pass that cannot print a verb
it asked for says so, because the failure to find a verb and a refusal by a platform are the same
silence until someone makes them different.

What is left owed on this front is smaller and differently shaped than what was here: a real Tab
walk through the dialog templates, which the next section did; the era targets, which are a question
about DLL contents; and the Windows console front, which has its own list.

## 2026-12-10 -- the dialog keyboard, walked with real Tab keys on both hosts

The list the previous section left had one item this front could pay by hand: walk the kit's dialog
templates with real Tab keys and see whether the control a template names is the control a finger
arrives at. It needed one instrument and found four bugs, and all four were in instruments: the
front's keyboard behaviour turned out to be the same on both hosts and correct on both, so every
fault this section describes is a thing that was about to be written down wrongly.

**Reading who holds the keyboard.** `entrydrive focus` prints the foreground window's focus by
thread, or a named window's, and then every child with its class, id, label and live style words.
The only call that reports another thread's focus is `GetGUIThreadInfo`, and BC5's windows.h has
never heard of it, so the tool loads the name from user32 at run time rather than importing it: a
harness is not the front, which must not ask an era box for a name it may not have, while a tool can
ask and say so out loud when the answer is no. The struct is hand-spelled, because no header here
contains it, and the first run answered `GetGUIThreadInfo(36) failed, error 87` about a window that
plainly had a focus -- the flags word between cbSize and the six HWNDs was missing, so cbSize said
44 where the system wanted 48. A wrong layout is not a compile error, and the guard (print the
failure, never an empty line) is what turned that into a report instead of a false zero. `CHECKED`
came later, by `BM_GETCHECK` through `SendMessageTimeout` so a front that is busy thinking cannot
take the reader down, and it turned out to be load-bearing rather than decorative.

**Declared stops are not the front's stops.** The script spells `WS_TABSTOP` nine times in the whole
file: once in each template and three times in Providers. The dialogs the front creates stop three,
three, nine, four, five and fourteen times. A stop turns up on every control that takes the keyboard
-- each `PUSHBUTTON` and `EDITTEXT` in Providers is one nobody asked for -- and on no static text,
asked or not. In a radio group the declared stop is only the group's opening position: the front
calls `CheckRadioButton`, which moves the stop to the selected button, so `DLG_THEME` declares its
stop on `&Classic` and the live dialog's stop is on `&Dark`, and `DLG_SETTINGS` declares `ask_all`
and stops on the agent line, which is what the setting is set to. So the expectation for a keyboard
claim is the live style words read off the windows, and the script is a document about what somebody
meant.

**The walk.** Per template: read the map, count the controls that actually carry `WS_TABSTOP`, press
that many real Tabs plus one so the wrap is seen, then two real Shift+Tabs, then Escape. Every step
prints its focus read, and a read that comes back empty writes INSTRUMENT into the record instead of
nothing. wine and the box, same source and same flags (`BCC_NET=1`, linked twice -- identical in
size and in behaviour, and not in bytes, since the PE timestamp differs; worth saying rather than
claiming two hosts ran one file):

| template           | stops | Tabs pressed | each against its own live map |
|--------------------|-------|--------------|-------------------------------|
| Switch model       | 3     | 4            | agrees                        |
| Theme              | 3     | 4            | agrees                        |
| Settings           | 9     | 10           | agrees                        |
| Undo a file change | 4     | 5            | agrees                        |
| Prompts            | 5     | 6            | agrees                        |
| Providers          | 14    | 15           | agrees                        |

and the two hosts' sequences are identical step for step in all six, Shift+Tab retracing the cycle
backwards on both. `DLG_SESSIONS` is the one template in the file whose keyboard order is still
unseen: `menucmd 1140` opens nothing on either host, because 1140..1155 are conversation rows and
this test config holds no conversations for a row to open. *(The first half of that sentence is a
measurement; the `because` is invented, and 2026-12-11 corrects it and walks the dialog.)*

**Radio groups, which is what the stop counts were really about.** The Theme dialog has five
controls and three stops: the theme button that is on, OK and Cancel. The reason is on the windows
rather than in the script, and the box's pass read the whole child map again after every arrow,
which is what shows the `WS_TABSTOP` bit itself travelling instead of only the focus. On open:
`1423 TABSTOP CHECKED` for Dark, `1422 GROUP` with no stop for Classic. After one real Down:
`1422 TABSTOP GROUP CHECKED`, and Dark with neither bit. A second Down wraps back to Dark, an Up
returns to Classic, and wine read those same four focus states in the same order. Settings agrees:
23 controls, nine stops, and of the three permission radios only the checked one -- today the agent
line -- carries a stop. A radio group is one stop, and it is the button that is on.

**The frame has no dialog manager, and a real Tab is what that means.** Typing a, Tab, b into the
field leaves the reader reporting `entry text: "a\tb"` -- the Tab became a character and the focus
stayed `[Edit] id=1401` -- on both hosts, with the same three text hashes on both. The keyboard
route from the field to the scroll bar is this driver's choice and not something the platform
offers, which the port doc has been saying as a design decision; now it is a measurement too.

**A line that had been reporting nothing for weeks.** That same readout used to print `entry bytes:
1 hash 811c9dc5` next to a character count that was moving, and 811c9dc5 is FNV-1a's offset basis:
the hash of the empty string. `GetWindowTextW` returns zero characters for an edit in another
process -- with error 0, so nothing appeared to fail -- while `WM_GETTEXTLENGTH`, one line above it
in the same print, counted one, two, three characters as fast as real keys typed them. The same call
reads the band's static perfectly, because a static's text is the window text and an edit's is not,
and that distinction is what the line was written without. `SendMessageA(WM_GETTEXT)` into a narrow
buffer this process owns reaches it; the tool now prints both calls' return values and the text with
control characters escaped, so a reader can see which line it is trusting. `entry chars` had been
the honest number all along, so nothing measured before this is undone -- but a measurement that
prints the hash of nothing should have looked suspicious on the day it was first written.

**The screen, as a witness that is not an API agreeing with itself.** Three photographs of the
Providers button column, one at each of three consecutive stops, taken from a second process while
the thread focus said New, then Delete, then Make active. The difference between consecutive
pictures is the same 105x53 block, shifted down by exactly one 29 px button pitch each time, and the
dark-pixel count in the four rows just inside each button's top and bottom edges -- where Windows
draws the dotted focus rectangle, and where nothing else of a button lives, the border and the label
both being outside those bands -- reads 255, 231 and 235 for the button the photograph is of, against
16 to 40 for the two it is not. The button geometry came from the pictures' own dark-row profile,
not from a guess beside them, and `tools/pngdiff.py` -- a stdlib-only PNG decode, chosen so that no
library could resample the answer -- reproduces all six numbers. That is focus seen as ink.

**Two more bugs in the harnesses, and the restart that made them findable.** The box's first full
walk lost one step
line silently: the harness built each record line by interpolating a reader call, and when the
reader failed, the failure went to the error stream of a window started with `-WindowStyle Hidden`,
which is where evidence goes to die. The Undo dialog therefore looked as if it skipped a stop, and
it took a second pass to show Tab 3 was Cancel all along; a step is a function that catches and
always writes a line now. My rebuilt wine injector typed Shift+S for `shift-tab`, because the name
was not in its table and an unknown word fell through to its first letter -- caught by the
injector's own printed line (`keycode 39 with shift`) sitting next to a focus that had stopped
moving. And all of it had to be run twice because a server restart cleared /tmp, where the
injectors, the checker and the day's first records lived: the box still held its own copies and
pushed them back over the one HTTP channel either host can reach, and the wine pass was re-run
rather than quoted from memory. Re-running it is what found the Shift+S bug. A pass that cannot be
re-run is a claim, which is the lesson the last three sections each learned separately.

What the kit's dialogs still owe: `DLG_SESSIONS`, which this section could not reach, and the
dialogs' accelerator keys -- the underlined letters -- which have been drawn and never pressed. The
next section paid both, and the reason this one gives for the first ("this test config holds no
conversations for a row to open") is not the reason: see the correction at the head of it.

## 2026-12-11 -- DLG_SESSIONS, four ampersands, and a clause that invented a cause

**Correcting the last section first.** It ends with `DLG_SESSIONS` as the one template whose
keyboard order is unseen, and gives the reason: "`menucmd 1140` opens nothing on either host,
because 1140..1155 are conversation rows and this test config holds no conversations for a row to
open." Half of that is a measurement and half is invented. 1140 is `kSessRows` -- a conversation
row -- and it does not open a window: what it does, on both hosts, is log `menu: session row 0` and
leave the focus in the entry field. The dialog is `kCmdSessions`, 1108, "Manage..." (Alt+N), and it
opens on the first command. The invented half is the interesting one: conversations are not in the
config at all -- `src/tui/sessions.h` keeps the store in the run, and its own comment says the store
never empties, because "an app with no conversation to type into is a dead end the user did not ask
for" -- so there was no state the file could have been missing, and a sentence that blamed the test
config could never have been true. Nothing was blocked, no claim before it is undone, and the wrong
id opened nothing either way; but the *cause* was written from an empty result without asking the
source, and it was the kind of cause that ends an investigation. Section 1 of the pass now sends
both commands and records both answers, so the two cannot be confused again.

**DLG_SESSIONS, walked.** The expectation was written from `dialogs.rc` before the window existed:
ten controls, seven of them carrying a live stop -- list, title edit, New, Rename, Delete, Switch,
Cancel. It read seven, both hosts, same order, and the walk agrees with its own map step for step:

| step          | wine and the box, identical                               |
|---------------|------------------------------------------------------------|
| opens on      | the list, where the map says the first stop is              |
| Tab 1..6      | title edit, `&New`, `&Rename`, `&Delete`, Switch, Cancel   |
| Tab 7, Tab 8  | the list again, then the title edit -- the wrap, seen       |
| Shift+Tab 1,2 | back to the list, then to Cancel: it runs backwards too     |
| after New     | 10 controls, 7 stops: growing a row moves no stop           |

`DLG_SESSIONS` is the only one of the seven templates that changes while it is being used, which is
why the map is read a third time after a New rather than twice.

**Four ampersands, and the parity they close.** `tools/os2/atuipm.rc` is the twin this front's
templates are kept in step with, and in two dialogs PM was ahead of Windows: PM 904 spells
`~Resend thinking in history` and PM 907 spells `~New`, `~Rename`, `~Delete`, while this front's
`dialogs.rc` spelled all four without an `&`. The rest of the inventory was already level or this
front was ahead: `~Classic` and `~Dark`, `~Edit in editor...` and `~Reload` are spelled the same on
both hosts, Windows puts letters on `&Restore`, `&Discard` and `&Include the host brief` where PM
leaves those three letterless, and Settings and Switch model have no letters anywhere. The three
this front is ahead on stayed as they are: taking a letter away from a user who has one is not
parity, it is just fewer letters. What went in was the four captions PM has and no others --
Providers' New, Delete, Make active and Refresh stay letterless because PM leaves them letterless,
and Alt+R there already belongs to the checkbox -- and the pass presses letters at every dialog to
find out what an ampersand buys:

| dialog     | what a letter does, both hosts                                             |
|------------|----------------------------------------------------------------------------|
| Sessions   | `N` starts a conversation; `R` and `D` refuse: `Pick a row first.`          |
| Providers  | `R` toggles the checkbox; the letterless verbs do nothing                  |
| Theme      | `C` and `D` pick the radios, `CHECKED` travelling with them                |
| Undo       | `R` restores, `D` discards -- both answer "with no row chosen"             |
| Prompts    | `I` toggles the brief, `R` reloads; `E` starts a process, so it goes last  |
| Settings   | nothing, in any of the twelve                                              |
| Switch     | nothing, in any of the twelve                                              |

The one verb worth spelling out is Sessions' `N`, because it is the only letter in the kit that
changes the application rather than a dialog: the store grows, the dialog's header moves to
`Current: 2` and its list gains `1141 CHECKED "2. Session 2"`, the File menu rebuilds itself around
the new conversation (`shown 2 of 2, active 1` for the first one, `shown 3 of 3, active 2` for the
second), and the status line says `New session, and you are in it.`. `R` and `D` in that same dialog
are the refusal paths, and both hosts take them the same way.

Letters were chosen to be unfair. Twelve of them, `c d e i m n o q r s t y`: six name a control in
at least one of the seven dialogs (`c` for `&Classic`, `d` for `&Dark`/`&Discard`/`&Delete`, `e` for
`&Edit`, `i` for `&Include`, `n` for `&New`, `r` for `&Reload`/`&Restore`/`&Resend`) and six name
nothing anywhere (`m o q s t y`). A letter that no control in the open dialog claims has to produce
nothing, and it does, in all seven dialogs on both hosts: 84 letter lines in the record, 83 of them
pressed -- Prompts' Alt+E was deliberately left for the editor section, because it starts a process
-- and the only ones that did anything are the letters the dialog being pressed declares.

**One place where wine is not Windows.** The verbs agree exactly, and the caret does not. Press
Alt+D in Undo and both hosts log `dialog: undo discard with no row chosen` -- but wine then reports
the focus on `&Discard`, and the box reports it still on the list it was on. Same in Prompts (wine
moves to `&Reload`, the box leaves the checkbox) and in Sessions (wine moves to the named button,
the box leaves the list). Where both hosts move the focus is the selection controls: Alt+R on
Providers' checkbox leaves it focused and toggled on both, and Alt+C and Alt+D on the Theme radios
move focus and move `CHECKED` on both. So on Windows a mnemonic that fires a push button runs the
verb and leaves the keyboard where it was, and wine's dialog manager moves it; the mechanism was not
looked into, and what matters here is the rule it forces on a pass: judging a button's mnemonic by
the focused control is host-dependent, and judging it by the log line is not. It is the same trap as
the checkbox one row down, arriving from the opposite direction -- a witness that watches the wrong
thing is not wrong in only one way.

**The checkbox is the control that makes liars of witnesses.** On the first run of this pass Alt+I in
Prompts looked dead: the focused control was unchanged, the window was unchanged, and the front logs
nothing when a checkbox flips. The state of the box itself -- `BM_GETCHECK`, which is the `CHECKED`
word in a `focus` line -- says otherwise, and says it in both directions, for both checkboxes:
Prompts' opens `CHECKED`, is unchecked after Alt+I, `CHECKED` after Alt+I again, and unchecked after
a click; Providers' new one opens unchecked, is `CHECKED` after Alt+R, unchecked after Alt+R again,
and `CHECKED` after a click. Eight reads, four toggles, no ambiguity, on both hosts. This is the same
trap the last section recorded for radio groups -- a keyboard claim is about the style words and
state on the window, not about which window has the focus -- and it is easy to fall into twice,
because a checkbox moves nothing that a passive observer is watching.

**An ampersand is a claim about ink, so ink is what settled it.** `WM_GETTEXT` hands back `"&New"`
with the ampersand intact, because that is what a template text is, and `WM_GETSTYLE` has nothing to
say about it either: no call an outside reader can make separates a working mnemonic from a caption
that happens to contain one of the five characters. So both dialogs were photographed on the box --
the rectangle from `entrydrive wins`, the pixels from `CopyFromScreen` -- and `tools/pngdiff.py` grew
two verbs for the question. `underlines` scans a whole frame for short runs of dark pixels whose own
span is blank on the row above -- the shape an underline has: ink belonging to nothing, hanging below
a label with a row of leading between -- and prints their widths and nothing else decided, the floor
being an argument rather than a fact. At 8 px, which is where the glyph gaps stop: the Sessions frame
returns
exactly three candidates, all on row 329 -- 9 px at x=44, x=131 and x=237, under the N of `&New`, the
R of `&Rename` and the D of `&Delete` -- and nothing at all under Switch or Cancel, whose labels end
one and two rows higher with no ink between them and the button border. In the Providers frame it
returns two: 9 px at x=36 on row 280, under the R of the new checkbox, and one 10 px candidate at
x=22 which is the top edge of the check box's own square, visible in the dump as a 10 px line with a
single dark column running down from it for nine rows. New, Delete, Make active and Refresh, the four
verbs left letterless on purpose, carry nothing. Dropping the width filter to 6 px adds only 6 and
7 px candidates, which on inspection are the inside of a `t` and the stem of a `j` -- glyph gaps, not
underlines -- which is why the verb prints widths and leaves the judgement visible rather than
reporting a verdict.

**Enter, Escape, and a file the pass had to put back.** Enter is the default button and the default
button is allowed to save, so the config is hashed across this section. Enter closes Switch model,
Theme, Undo and Providers on both hosts, each with its own accept line in the log -- and Providers'
accept rewrites the config: `CF6BDBCF02B59B9E` going in, `8D07FAAD7986DEEF` coming out, the same two
hashes on both hosts because the two hosts were given byte-identical configs. The pass keeps a copy
from before the run, restores it, and prints the hash it restored, because a dialog that saves is a
dialog whose measurements are not free. Escape closes what is open, with one refusal worth naming:
Sessions with no row picked answers Enter with `dialog: sessions status [Pick a row first.]` and
stays open, which is the dialog doing what its own comment says -- Switch with no row is not a wish,
and a dialog that guessed which conversation you meant would be a worse one. Escape after the twelve
letters closed every one of the seven dialogs on the first press, on both hosts, which retires a
suspicion this pass raised on the way: an earlier draft recorded "Escape stopped closing the dialog",
and what had actually happened is in the paragraph after next.

**The editor, timed rather than asserted.** Prompts' `&Edit in editor...` calls
`openPromptsEditor()`, which is a `system()` on every front, and the source has said for weeks that
this freezes the dialog for the editor's lifetime. It is now measured, and the instrument is the
shadow dump: `entrydrive grid` posts a message to the frame and the frame answers by writing rows
into its own log, so rows appearing means the application's thread ran, and rows not appearing means
it did not. Three readings, both hosts, same numbers. With the modal dialog up and nothing else
started: one dump answered inside two seconds -- a modal loop is not a blocked thread, which is worth
knowing because it is the control for the next line. With notepad alive: nothing written in three
seconds. After the editor was killed: the queued dump arrived, so the zero above was a wait and not a
loss of the message. A keystroke cannot make this measurement, and had been used for one: a key sent
at a blocked thread sits in the queue and is processed when the thread returns, so the focus *does*
move eventually, and an earlier draft read that as evidence the dialog had never frozen. It is the
same shape of mistake as hashing nothing and reporting the hash: an instrument answering a different
question than the one asked, in a voice that sounds the same.

One difference between the hosts came out of the recovery, and it is the kind that would have been
invisible to a pass that only asked "did it close?". After the editor is killed the box reports no
focused control at all in its own dialog -- the reader's focus line names the frame window, marked
DISABLED -- while wine reports the dialog's `&Edit in editor...` button still holding the focus. What
both agree on is that a keystroke cannot be trusted there, because a killed process leaves the
foreground in a place nobody owns; the pass closes the dialog with a posted `BM_CLICK` on Cancel and
records that it closed, which works on both. Why Windows leaves a disabled frame holding the focus
after its child's process dies was not looked into.

**What the harness got wrong, three times, in ways that looked like the front.** First: a draft left a
Sessions dialog open at the end of one section, the next section's `menucmd` opened a second one
under it, the keys went to the top one and the Escape closed it, and the record read "Escape closed
it: no" with a perfectly healthy dialog still on screen underneath. Opening now checks the window was
*not* there before it checks that it is, and says which of the two failed. Second: while notepad was
up, the draft asked the reader to list the desktop, and `entrydrive` sat blocked -- 268 seconds had
gone by on the box's copy before the editor was killed to let it finish, and 485 on wine's before it
was killed -- because listing the desktop means sending to the windows
being listed, and a target inside `system()` is not going to answer. It came back with the right
answer when the editor died, which is the same fact as the missing grid rows in the shape of a hung
harness. Between the editor starting and it dying, the only witness this pass allows is the log file,
because reading a file needs no reply from anybody. Third, and the one that would have survived to
print: the box's step that finds the New button to click looked for a caption spelled `"New"`, and by
then the caption was `"&New"`, so it matched nothing, clicked control `#`, and the line underneath it
still printed a stop count that looked entirely measured. (Wine's driver had the pattern right and
missed nothing, which is the only reason this was a nine-line diff rather than a story about a dialog
that does not change.) The pattern is `"&?New"` on both now, and a step that finds nothing says
`INSTRUMENT:` instead of going quiet.

The two hosts were each run twice with the committed drivers, which is what caught the third one: the
box's two records, 200 lines each, differ in nine. Two of the nine are the New that the second run
actually performed -- a blank click line becoming `New, id 1495` with the store's answer after it --
one is the count that follows from a store that grew (`shown 2 of 2, active 1` becoming `shown 3 of 3,
active 2`), one is a control id, one is the conversation the shadow was in, and four are where the
dialog happened to be on the screen when the photograph was taken (`at 112,155` becoming
`at 34,77`). Wine's two records are identical with handles masked, 0 differing lines in 192. And the
underlines come out of both box runs at the same place: row 329, 9 px, x=44, x=131 and x=237, and
row 280 x=36 in Providers, from frames captured 25 minutes apart with the dialog in a different corner
of the screen. A pass whose second run differs nowhere is not necessarily right, but it is the only
kind worth citing, and this front has already had a day's records cleared out of a scratch directory
once.

**The instruments, and where a rectangle comes from.** `tools/win/dlgpass_box.ps1` and
`tools/win/dlgpass_wine.sh` are the seven sections above, in the same order, one file per host;
`tools/win/realinput.ps1` and `tools/win/xtestprobe.c` are the box's hand and wine's, each printing
what it sent and never what it achieved, because a silent injector and a refused keystroke are the
same silence in a log of answers; `tools/pngdiff.py` carries `bars` and `underlines` for the pixel
questions. They are committed with this section rather than left in the scratch directory that ate
the last day's tooling.

One measurement in the header of `realinput.ps1` is worth repeating here because it changed a rule
rather than adding a caveat. On the box, `FindWindowW` answers 0 for this front's windows -- by title
`atui`, `atui - Sessions`, `atui - Providers`, and by class `atui` and `#32770` -- while
`entrydrive`, a second process started from the same shell in the same second, lists those same
windows with their class, title and rectangle, and `GetForegroundWindow` returns the very handle
`FindWindow` could not find. Nothing in the log distinguishes that from a front whose windows have
vanished. The mechanism is unidentified and is recorded as unidentified; what changed is that nothing
in a pass is allowed to ask user32 for a window it could ask the reader about, and every rectangle
these photographs and clicks were aimed by came out of `entrydrive wins`.

What this front still owes: the mouse across the dialogs, which the pointer pass proved possible and
the dialogs have not all had; the era targets, still a question about what a BC5 image can import
from a system DLL; and the Windows console front, with its own list.

Gates: the three Linux configurations build and pass ctest, one test each; the era sweep is 246 of 246
compile clean under Borland 5.02; gate98 reports its standing 139 diagnostics in 12 files. The image
the box ran is the one built from the tvision commit this section's template change went into --
sha256 `1B16F092...`, against `B7CB3240...` before it -- hash-checked on arrival. Both hosts were left
with no `atui`, `entrydrive` or `notepad` process and with the config back at `CF6BDBCF02B59B9E`, and
the two records this section quotes are in the tree beside the drivers that wrote them:
`tools/win/records/box-dlgpass.txt` and `tools/win/records/wine-dlgpass.txt`.

## 2026-12-12 -- the desktop seam, played as a script on both hosts, and the join that ate a turn

**The instrument first, because it is reusable and it is the honest one.** A live model will answer
a seam request about 80% of the time and will not do it twice the same way, and a capability whose
test depends on a model's mood is not tested. `tools/toolscript_server.py` is an SSE server that
plays the model: it answers `seam` with five scripted tool calls -- screenshot to `seam_shot`,
`app_launch` notepad, `app_wait`, `windows` with children, `app_close` on the handle parsed out of
act 4's own result -- and then a plain content answer, `seam-pass-done`. Every POST is dumped to
`NNN.json` before any answer is composed, and the dump is the witness the injector cannot speak
for: request 001 carries the `tools` array -- the front's own statement that the capability queries
answered yes -- and request 005 carries every tool result, in the model's transcript, as produced
by the seam on the host. The first script had six tool acts and died on a real app limit worth
knowing: `kMaxToolRounds = 6` in `chat_turn.cpp` refuses a turn's seventh round ("the model asked
for tools 6 times without answering"), so six tool calls leave no room for the closing answer;
the script performs five and closes on the sixth round. That was a measurement, not a server bug,
and it is in the server's docstring so the next person does not "fix" the app.

**The two drivers, and what each witness proves.** `tools/win/seam_wine.sh` (wine, Xvfb-backed
display :0) and `tools/win/seam_box.ps1` (the Windows 10 target, launched detached through a
`.cmd` wrapper because a driver started inside the remote shell dies with the shell's tool call --
and the wrapper wants `"C:\Program Files\Git\bin\bash.exe"` quoted; the unquoted path with spaces
is why one build silently never ran). The witnesses, none of them the injector's word: the
server's dump for registration and for tool results; `seam_shot.bmp` itself, decoded and looked
at; the front's transcript rows in the `hardwwin.log` shadow dump; `entrydrive wins` for notepad's
life; the ini hash before and after for drift. Wine passed with request 001 carrying all nine
desktop tools, a 1536x1024 capture of the desktop as drawn, notepad pid 336 listed with its Edit
child and then gone, ini `118d5a7f72eadcc4` unchanged. The box passed with its native image
(`5b771b9e...`): the transcript rows say `app_launch: started ... notepad.exe (foreground, pid
8952)`, `5 top-level window(s): 0x2050866 156x156 1025x525 "Untitled - Notepad"` with
`0x640634 ... class:Edit` under it, `app_close: WM_CLOSE posted to 0x2050866`, and
`seam-pass-done` rendered as the answer; `seam_shot.bmp` is 3148854 bytes of the box's real
desktop at 1366x768 -- the same icons, taskbar and clock a windows-remote Screenshot shows --
and the ini hash round-tripped identical.

**The approval choreography is the same on both hosts, and it says something.** These tools are
rung-3 "cannot be checked" asks, so each call parks the turn behind the TVision Confirm dialog,
and the drivers must play the human: a posted Alt+Y chord never reaches it (the dialog is TVision's
own keyboard loop, not a Win32 dialog manager), so the recipe is the one the pointer pass earned --
click the title bar for real focus, press Alt+Y for real -- after which the tool runs and the
transcript says `(you allowed it)`. Wine counted three approvals, which is exactly the three tools
that ask; the box loop detected the dialog every second it stood, which is the detector being
honest about a dialog still open rather than fifteen dialogs.

**Then the seam's first run deadlocked, and the deadlock was the app's, not the seam's.** The pass
stopped at the first approval: the permission log line arrived, the dialog never painted, and the
frame stopped answering -- while `entrydrive`'s PostMessage verbs (type, geom, alt) kept
succeeding, which fooled an earlier read into thinking the pump lived. It did not. winedbg on the
wine process (`bt all` on the wine-pid from `entrydrive wins`, hex) put the UI thread in
`WaitForSingleObject(INFINITE)` from `threadPlatformJoin` and the worker alive and polling its
50 ms wait forever -- a question the UI thread was asked to answer sitting behind a dialog the UI
thread was not running. The `ATUI_TURN_DEBUG` marker trail narrowed it to one instruction: the
last line was always `pretire`, i.e. inside `retireTurnThread_()`, the pump's tick-time thread
reaper. The reaper joins when `busy()` says the turn is over, and `busy()` reads a state only the
worker writes -- so across the span between submit's `g_turn_ = seat.turn` and the worker's
`start()` reaching `state_ = tsAsking` (46 ms of wine thread startup and provider setup after the
`ask` marker; microseconds on Linux), a live turn looks finished and the next tick joins it.
With an approval parked that is fatal; in normal turns it is the UI frozen for the join and the
rest of the turn -- the cause of the "5 second gaps" the pointer pass recorded and could not
explain. The fix claims the launch from both ends: a `tsLaunching` state written by the worker's
first instruction, and `TurnTask::arm()` set by the UI thread before the thread exists, cleared
by that same first instruction, checked by the reaper. A stale `armed` can only delay a join by
one tick, which is the safe direction; `launchFailed()` covers the thread that started and then
found nothing to send, so no phantom-busy turn can hold the thread hostage either. The
`qtry`/`qtook` markers stay on the sanctioned `turnDebug_` channel -- they are free when
`ATUI_TURN_DEBUG` is unset, and they are what turned this from a mystery into a line number.
Two instrument bugs died on the way, both worth one line: the drivers parsed `entrydrive geom`
by matching `^frame`, which matches `frame client:` first and has no position in it (anchor on
the colon; the numbers are fields 3 and 5), and a box driver must be re-staged before every run,
because a stale script on disk silently reproduces the previous pass.

Gates: era sweep 248 of 248 compile clean (two new seam sources over the previous 246); gate98
unchanged at 139 diagnostics in 12 files; the three Linux configurations build and pass ctest,
one test each. Both hosts left idle -- no `atui`, `entrydrive`, `notepad` or scripted-server
process, ini hashes identical to their before-run values, Windows control released.

## 2026-12-13 -- what a command record owes, where a click puts a caret, and two keystroke rules that were wrong

Three of the four things in this section came out of one instrument, so it is
described first. The Linux front runs in a pty; a driver script writes its input
and reads its screen back through a terminal emulator (pyte) instead of trusting
the program's own account of what it drew; a scripted OpenAI-compatible SSE
server plays the model, so the tool call, the approval box and the answer arrive
on schedule and in the same order every run. The driver writes bytes two ways --
one at a time with a pause, and all of them in a single `write()` -- and for the
last item that difference *is* the experiment. Nothing below was accepted until
it was seen on the emulator's grid.

**A record of a tool call shows the command** (atui `eaf13c3`). A three-line
command was not readable and three separate things were responsible. The budgets
were smaller than a command: `kMaxPreview` was 1000 bytes and `chat_turn.cpp`
clipped an unknown tool's raw arguments at 200, so a script was always cut
somewhere; both are now one budget of 4000. A cap is a byte count, so it lands
inside a character whenever the model wrote one, and half a character on the
screen is worse than it looks -- the transcript is also what goes back to the
model on the next turn, so that half is corrupt text, not a ragged row;
`dropPartialTail()` drops the character instead. The confirmation box has its own
smaller budget, `kMaxApprovalPreview` (500), because the box has a question to
fit under the command.

The renderer folded `$ ` and the `\n  ` continuation indent into the text *before*
wrapping it, so only the lines the command itself broke got an indent: a command
line longer than the terminal came back to the margin on its second row and read
as a second record, and the permission note -- wrapped the same way at four
columns -- lost its indent mid sentence. The wrap takes the width that is left
now, and the marker or the indent goes on every row after it. The box was the
worst of the three: it flattened the command to one line of 200 characters and
its body was a single string cut at the bottom, so on a 24-row terminal ten rows
of script showed with `Allow this to run?` and the keystrokes cut off -- and a
question that is not on the screen is not a question. It is laid out in three
parts now, with the command giving up the rows it cannot keep. Covered by
`tests/preview_test.cpp`, including every cap in range over 2-, 3- and 4-byte
characters (the tail rule has four ways to be wrong and one case per shape would
have missed three), and by `tool: call previews`, rewritten for the new contract:
a 1500-byte command arrives whole and only a pasted file is cut.

**A click in the prompt puts the caret where it landed** (atui `5bc98ca`).
`PromptInput::handleEvent` took the focus on a mouse-down and stopped, so the
caret stayed wherever it was: a message long enough to wrap, a click on column 6
of the second row, and the next character went to the end of the message anyway
-- clicking into a word to fix it is the reason a mouse is on the machine.
`placeCaretAt()` resolves the click through `offsetAtColumn()`, the same
whole-character column walk `caretPos()` reports, so a click lands on a character
boundary and the right half of an ideograph resolves in front of it; coordinates
are clipped rather than refused. Measured after: `Z` lands between `julie` and
` kilo lima`; a click at column 58 of a 19-column row puts the caret at the end;
the separator row above the text means the same column of its first row. A click
in the transcript still leaves the keyboard in the prompt, checked in the same
run.

**A dialog button answers its hot key only as an Alt chord** (tvision
`b798fdf`, atui `abd8e4b`).
`TButton` also answered the *bare* letter during the group's post-process pass --
the Borland rule, from when a dialog filled the screen -- and atui keeps dialogs
in front of the prompt, so ordinary typing pressed buttons. With the confirmation
box up, a bare `n` pressed `~N~o` and a bare `r` pressed `~R~ember`, which
approves *and* permanently allows a shell command nobody had agreed to. The same
clause is one keystroke from worse in the undo box, which names its buttons
`~R~estore` (overwrite the file, no further questions) and `~D~iscard`. Measured
after: the box survives `a d e k n o r s w y`, and Alt-Y and
Alt-R still do what the box says they do. `Space` still presses the focused
button, and the focused button here is `No` -- measured declining -- which is the
safe direction and is what Space has always done in a TVision dialog. The clause
is shared code, so the OS/2 and Windows fronts get it too; the behaviour was
measured on the Linux front, and those two were not run.

**A terminal that delimits its own pastes stops being second-guessed** (tvision
`b755755`, atui `1a4d540`). The event queue inferred a paste from timing: three
or more text keystrokes already in hand meant paste, and Enter counts as text in
that rule on purpose, so that the newline a pasted block ends with stays inside
the block. A rule that cannot tell a paste from typing charges the difference to
typing -- three characters and a return in one read is a quick typist, an ssh
link that coalesced a packet, a key held against auto-repeat -- and a "pasted"
return has its key code zeroed on the way out, so the application is handed a
newline where Enter should be and nothing says why. Measured before:
`AAA burst` + Enter in one `write()` sat in the input line, and the same keys
with a pause before the return went through. Terminals have been able to say
where a paste begins since xterm 260 (DEC private mode 2004), and this library
already asks for it and already marks the text between the markers, so the first
`CSI 200 ~` now retires the guess. Measured after: that burst submits; a
two-line bracketed paste still inserts without submitting; a return typed after
that paste submits. Deliberately a *discovered* capability and not an assumption:
a terminal that never answers `?2004h` -- the Linux console, an emulator from the
era this project also targets -- keeps the timing rule, including the protection
that rule exists for, so nothing there changed at all. That leaves one hole in
plain sight, and it is the one this section found last rather than first: fast
typing at the start of a session, before that terminal has sent any marker, can
still lose its Enter. Only the parser that sees a marker sets the flag, so the
Windows GUI and OS/2 PM fronts, which are not fed terminal sequences, keep the
rule they had.

One rough edge found on the way and left where it is: a paste's newline is
dropped along with every other control byte by the prompt's insert path, so a
multi-line paste arrives glued into one row (`first pasted linesecond pasted
line`, measured). That drop is also what keeps a paste's own newlines from being
read as Enter, so the two are the same rule seen from either side: ungluing them
means telling a real paste from an inferred one, which is exactly what a front
end without bracketed paste cannot do.

Gates: self-test 230 pass, 0 fail; BC5 era sweep 248 of 248 compile clean -- the
tvision count included, which is the check that the vendored changes are still
BC5 sources; gate98 unchanged at 139 diagnostics in 12 files; the three Linux
configurations build with ctest green; `tools/ow/build.sh all` still gives the
OS/2, OS/2 PM and Windows images.

The instrument is in the tree now rather than in a /tmp: `tools/pty/pass.sh`
re-runs every measurement in this section against `tools/pty/model.py`, a
deterministic tool call and answer, and leaves the grids in
`/tmp/atui-pty-pass/` -- 102 seconds, one command, no model, no key, no network.
Re-running it after writing this section is what found that a driver which
produced seven empty grids could still exit 0.

## 2026-12-14 -- the era compilers get a Windows console, and one of them was throwing the text away

`tools/ow/build.sh` built an OS/2 console image, an OS/2 PM image and a Windows GUI
image, and the front most Windows users of a terminal client actually run -- a
console -- was not among them. It is now: `tools/ow/build.sh wincon`, a PE32
character-mode image, 1,891,328 bytes, staged at `build-ow/wincon/atui.exe` with the
others. Built by `wpp386 -bt=nt` on this Linux box with no wine in the build path;
wine only ever runs the result, and every Windows-front measurement below is
therefore a measurement of the program's own console calls on wine's console
implementation, which is a check and not the box.

The instrument is the one from 2026-12-13. A console program in a pty is the same
instrument whatever made the console, so `tools/pty/pass.sh` grew `FRONT=wincon`:
the same walks, the same scripted model, the same grids, now also against the
Windows front and written to `/tmp/atui-pty-pass-wincon/`. Five of the seven walks
run there; both exclusions are measurements and they are at the end of this section.
`drive.py` grew `--args`, because the program in the pty is `wine` with an image
behind it. That the grids from the two fronts come from the same commit is what
makes reading them against each other mean anything.

**An Open Watcom Windows console image builds, and it is the classic driver or nothing**
(tvision `54b31f2`, `tools/ow` `985c137`). The adapter `WINDOWS_PORT.md` measured on
Windows 10, `tvision/source/platform/win32con.cpp`, is C++11 -- `using` aliases in
its own headers -- and this compiler stops at C++98: `using B = A;` in a two-line
file is E498, "syntax error before 'B'", measured, which is the whole reason this
image did not exist.
`tvision/source/tvision/hardwrvr.cpp`, the classic Borland Win32 console driver that
BC5 has always linked, is the only console driver available here, and its guard said
Borland. So the platform has two console drivers chosen by the vintage of the
compiler, and the change to make the second one visible is one guard widened, with
three places left Borland's because the DPMI32 host they belong to is not under a
`-bt=nt` process: BIOS INT 10 and its register globals, the `KERNEL32` export probe
that distinguishes a PE from a DOS-extender client, and the width of
`getTickCountMs()` that `hardware.h` splits by compiler. The trap in it was fallen
into before it was seen, and it is the reason this section has a section of its own
below. `__FLAT__` -- the guard a level up from the driver bodies -- is defined for
**both** Watcom targets (macro dump: `-bt=nt` gives `__NT__ _WIN32 __FLAT__`,
`-bt=os2` gives `__OS2__ __FLAT__`), so naming the compiler alone also compiles this
front for OS/2, whose headers declare none of it: 21 errors, starting
`symbol 'GetModuleHandle' has not been declared`. The driver's guard is now
`__BORLANDC__ || ( __WATCOMC__ && __NT__ )`, matching what `hardware.h` already said
for the ten inline console bodies, with the Borland half left unqualified because BC5
targets Win32 and defines no `__NT__` -- testing it there would have switched
Borland's console front off, silently. `--help` prints with argv intact, so the
Watcom console startup hands over the command line the way the GUI startup was
measured to.

**A build that exits 0 is not a build, and four images were not evidence**
(`tools/ow/build.sh`, tvision `ca98f52`). The check that was supposed to catch the
OS/2 half of that guard was `tools/ow/build.sh all`, and it reported success: rc=0,
four images staged, nothing to read. Meanwhile
`/tmp/owobj/os2/tv/hardwrvr.o.log` held the 21 errors. The compile failed; the cache
held an object for that file from the last build in which it compiled (21:51, against
its neighbours at 01:02); the script compares the number of objects with the number of
sources, which matched; `wlib` archived the stale object; the link and the four images
were genuinely produced -- from a library carrying an object that had nothing to do
with the source it was built from. What made it possible is that the cache is
invalidated when the *flags* change and never when a source stops compiling, and a
source-side break is exactly a build where the flags did not change. Both
`os2_compile_one` and `win_compile_one` now delete the target object before invoking
the compiler, so a failed compile leaves a countable hole; the OS/2 build of
`hardwrvr.cpp` was then seen to compile (`636 lines, included 20892, 1 warning, no
errors`), and all four images were rebuilt from an emptied cache, with every one of
the per-file logs error-free, before any claim in this section was kept. Two numbers
in the same script were lying quietly and are fixed with it: the archive reported
"0 modules" for a library that links, because it counted `.o` names and OMF libraries
store source paths, and the PM splice check printed `3` against a message saying to
expect `2` -- it now counts the two driver names separately and fails if both are
present, which is the thing it was always describing.

**A key event says what text it carries, for both era compilers** (tvision
`acb8f9a`). The image drew its frame and swallowed everything typed into it, and
the console was innocent -- `tools/win/console_input_probe.cpp` prints what
`ReadConsoleInput` returns, and the record arrives `KEY down=1 vk=88 scan=45 ch='x'`
with the input handle signalling `WAIT_OBJECT_0` and all five `SetConsoleMode` calls
the driver makes succeeding one flag at a time (0x1f7 in, 0x1b7 out, err=0). The
fault was inside tvision: `TEventQueue::readKeyPress` filled `keyDown.text` and
`textLength` under `__BORLANDC__` only, and atui's prompt inserts `text` -- not the
char code -- so a non-Borland classic build queued every keystroke and had nothing
to insert. Two things about that line are worth more than the fix. It explains why
nobody ever saw this on the MSVC build: `win32con.cpp` fills `text` itself where it
makes the event, and every other modern front end does the same (termio.cpp from the
bytes off the terminal) -- the field is filled by whoever produces the event, and in
the classic path the producer is this function. And **the windowed front implements
`getKeyEvent` too and also leaves `text` alone**, so the Open Watcom GUI image had
the identical hole; the same rule closes it, but that half is compiled and linked
and *not measured*, because driving the windowed front needs `P7`'s injector and
until somebody rebuilds it the claim is "same code path", which is not a
measurement. After the fix: `hello` appears in the prompt with the caret after it,
and Enter sends it -- the transcript shows `> hello` -- at 24x72 and at 14x60.

**What the Windows console reproduces of the 2026-12-13 record** (`tools/pty`
`403846b`). Five of the seven walks, read against the Linux grids: the confirmation
box at 24 rows with the whole three-line command hung under its `$` and continuation
rows indented; a 90-line command clipped with `...` and `Allow this to run?` still
inside the box; the box still asking after ten bare letters, `Alt-Y` answering it
(the record says `you allowed it`), `Space` on its own closing it the way it does on
the Linux front (the record says `you declined`); the record of the call indented
under its marker. One
suspicion died on comparison: the Windows frame appeared to leave stray characters
in columns 1-3 to the left of the box, and the Linux grid at the same step has the
same characters in the same cells -- it is the transcript showing past the box's
edge, not a rendering fault, and only the side-by-side made that visible.

**The instrument now reports whether a cursor is showing** (`tools/pty`). The two
fronts leave the cursor in different cells with a dialog up -- row 20 col 43 on
Windows, row 23 col 1 on Linux -- which is either nothing at all or a caret sitting
in the middle of a confirmation box, and a row and a column cannot answer which. So
`show()` prints the emulator's visibility state next to them, and the first run of
it answered: hidden on both fronts with the box up, visible in the prompt
afterwards. pyte knows because hiding a cursor is an escape sequence like everything
else on the wire.

**Three things this front is not measured on, each measured rather than excused.**
**No click**: wine's console driver has no mouse translation, and an SGR mouse press
at 6,13 arrives as keystrokes with the left-Alt state set (`vk=18 ctrl=0x2`, then
`[` and the rest) -- the probe's fourth answer, and the reason `cases/click.py` is
not in this front's list. A harness that had run it would have "measured"
Alt-chords and filed a caret bug. A real mouse on a real console is the Windows
box's to measure. **No bracketed paste**: `cases/paste.py` is about a terminal
telling the queue where its paste begins and this front has no terminal between its
keyboard and itself. **No `--self-test`**: `tests/` is C++11 -- `auto` in loops,
`_putenv_s`, and `<limits>` after `windows.h` colliding with its `min`/`max` macros
-- and no era compiler builds it, which `compat/bcc/README.md` already says; so the
core's behaviour on a Windows screen is measured through the TUI, and the 230 checks
still run only on the Linux configurations. Where the caret walk did run, it ran
differently and for a documented reason: this front puts one byte in a cell and the
console answers a byte it cannot draw with `?`, so the CJK steps show the caret
correctly following a row the front wrapped -- nine `?` cells, seven ending row 12
and two starting row 13, cursor at row 13 col 3 -- rather than reproducing Linux's
double-width arithmetic, which is the English-only scope
`WINDOWS_PORT.md` records, seen from the other side.

Gates, all of them after the `__NT__` fix: `tools/ow/build.sh clean` and then `all`,
so from an emptied object cache, and once more after the reporting fixes -- every
file recompiles on every run now, since an object is deleted before its compiler is
invoked. Era sweep 248 of 248 compile clean, with BC5's own objects for both changed
tvision files checked by timestamp, because "248 clean" answered from a stamp is not
a result; gate98 unchanged at 139 diagnostics in 12 files, and its exit code is 1
whenever there are any, which is a convention and not a failure; three Linux
configurations build with ctest green; `all` rc=0 with four images, the OS/2 PM one
still carrying 11 resource table entries and the Windows GUI one its resource
caption -- and, because rc=0 is exactly what this section's own finding says is not
enough, all 753 per-file compile and link logs in the cache were grepped for
`Error!` and none contains one. Both trees committed and pushed; nothing left
running.

## 2026-12-14 -- the console stops repainting what it did not change, and the bar learns the prompt grew

Two reports came back from the Windows fronts: the console image flickers while an
answer streams, and the GUI image's response scroll bar sits on top of the prompt's
right edge once the prompt grows. Both were real, both were in the driver that draws
them, and neither is on OS/2 -- which turned out to be the clue in both cases, because
OS/2 has the code the Windows fronts were missing.

**What "flickers" is measurable as, before anything was changed.** A grid cannot show a
flash: by the time the emulator is read, the text is already there. The wire can, so
`tools/pty` learned to count (`918207d`): `drive.py --record FILE` keeps a case's raw
output beside its grid, `traffic(label, secs)` reports bytes, reads and B/s for a window
a scenario names, `cases/stream.py` measures while an answer arrives and again with
nothing happening, and `MODEL_CHUNK_MS` / `MODEL_REPEAT` slow the scripted model down --
both defaulting to what every run has always been given, so no earlier measurement
moves. `tools/pty/blankfill.py` then reads a recording and counts the thing the flicker
*is*: the classic writer draws a view by filling it with background and writing the text
over it, so a run of blanks with text written back over the same cells is two screen
states, and two screen states per character is a flash.

| the stream case, `MODEL_REPEAT=6 MODEL_CHUNK_MS=60` | streaming | idle | blank runs | blank-then-text |
|---|---|---|---|---|
| `hardwrvr.cpp` at HEAD, forwarding | 43,880 B/s | 2,499 B/s | 2,373 | 620 |
| the same driver with a shadow | 17,117 B/s | **0 B/s** | 720 | 7 |
| the Linux front, same scenario | 10,104 B/s | 139 B/s | -- | -- |

Four thousand one hundred and sixty-six reads in those four seconds became twelve
hundred and one -- the same fact seen from the harness end of the pty, which is where
this box can look. The 620 pairs went to 7. **Wine's console is the instrument here and
never a substitute for the box: it measures what the program pushes, not what a person
sees**, so the claim this supports is "the program no longer sends the blank state",
which is the mechanism, and the claim it does not support is "nobody on a real Windows
machine perceives a flash". The remaining distance to Linux is encoding per run -- the
modern front batches attributes across a row, the classic one writes runs out of the
shadow -- and not a second screen state.

**The console driver now remembers what the console holds** (tvision `e7afda2`).
`screenWrite()` no longer forwards: it diffs against a shadow and marks runs dirty, and
`flushCells()` is the only place cells reach the screen, once per frame, from
`waitForEvents()` where a frame ends and from `redrawScreen()` where atui asks for the
picture back. `clearScreen()` records what it really wrote -- spaces in the default
attribute -- instead of forgetting it, so a frame that clears and repaints costs the text
only; `setScreenMode`, `setUpConsole`, `restoreConsole`, and a flush that finds the size
it drew for is not the size on screen all drop the shadow, because a moved cell is not
the cell that was written. An unknown cell is char 0 in attribute 0xFF, is never written
out (it is not part of anybody's picture), and is sent rather than suppressed when the
application asks for it, so the one direction this can be wrong in costs bytes and not
pixels. `clearScreen()` and `flushScreen()` moved out of `hardware.h`, where they were
inline and could not be told anything, into the driver that now has a state to keep.
This is not a new idea in this tree: `hardwvos2.cpp` does exactly this for OS/2, cites
the same symptom in its own comment, and records 0 B/s idle there for exactly the reason
the number above is 0 here; `source/platform/hardware.cpp` does it for every modern
front, which is why the Linux front never looked like this.

**The caret waits with the cells, and that is a rule and not an accident.** It is
written last, after every run, because writing cells moves the console cursor as a side
effect, and the order that leaves the screen showing what the frame meant is cells then
caret. It is *not* gated on there being dirty cells -- a frame that only moves the caret
is ordinary, a dialog coming up hides it, a prompt moves it without redrawing anything.
The first version of this change had an early return above the whole flush for want of
dirty cells, and the pty harness caught it exactly: every step of the caret walk
reported the same cell, `row 13 col 3` for home and end and each arrow, where the fixed
driver reports `home -> row 12 col 1`, `up -> row 12 col 2`, `end -> row 13 col 3`. That
is the instrument earning its keep -- a dropped caret is invisible in a grid of the text
and unmistakable in a walk that is supposed to move.

**The other stranded frame:** the run loop does not come back round to
`waitForEvents()` on the way out of the event that ends the program, so whatever the last
frame drew would have stayed in a buffer nobody was going to show again.
`restoreConsole()` flushes before it hands the screen back. `hardwvos2.cpp` deliberately
does *not*, and correctly: that front's hand-back emits its own clear and leaves the
alternate screen, so nothing drawn is meant to survive, while this one switches to a
buffer that in the ordinary case is the one the shell goes on printing into.

**The GUI bar was docked in two places and growth was not one of them** (tvision
`dea1f23`). The bar is a child of the frame, docked by hand, in the constructor and in
`WM_SIZE`. Growing the prompt is neither: `entryGrowTo_()` moved the entry and called
`applyClientSize()`, which returns as soon as it decides the *grid* has not changed --
and a strip grow that does not cross a cell boundary changes no row while still moving
the bottom of the page -- so the bar kept the height it was built with, and being a
sibling created after the entry, it won every argument about the right edge. PM does not
have the hole because growth there is a `WM_SIZE` to the group whose handler retiles the
page, and its bar is a child of the page. `P10` said the windowed front cannot be driven
until someone rebuilds the injector; someone rebuilt it, and it was not the hard part --
`tools/bcc/entrydrive.cpp` compiles clean in one pass with `wpp386 -bt=nt` and links
against user32, so `entrydrive.exe` exists here now and the front is measurable. The same
paste, asked of both images:

| | entry | bar | verdict |
|---|---|---|---|
| before the fix | h19 -> h32, top 312 | 17x325, unchanged | 13 px of bar over the prompt's rows |
| after the fix | h19 -> h32, top 312 | 17x325 -> 17x312 | bar bottom on the entry's top |
| after clearing it | h32 -> h19, top 325 | 17x312 -> 17x325 | the other direction too |
| after `framesize 800 500` | top 415 | 17x415 | and a resize still agrees |

Clearing the field with `entrydrive set` does not shrink it and never did -- `WM_SETTEXT`
does not notify `EN_CHANGE`, which entrydrive's own comment already records as the
difference a growth engine has to know about -- so the shrink row above was measured by
typing two hundred backspaces, which is the path a hand actually takes. This is wine's
window manager and wine's scrollbar control: the geometry is this front's own arithmetic,
and the numbers are the kind compared between hosts before, but a real Windows still
owns the pixels, and a visible overlap is the sort of thing a real GDI can settle
differently at another DPI.

**What was not tested, and why not.** The five wincon walks run and pass (answer, both
cards, dialog keys twice), and the caret walk runs with the CJK steps showing the front's
own documented `?` behaviour rather than double-width arithmetic; `click` and `paste` are
still excluded for the reasons measured last section -- wine decodes an SGR mouse press as
Alt-chords, and there is no terminal to bracket a paste in. The self-test suite is not in
any era image, because `tests/` is C++11 and no era compiler builds it, so nothing here
says the core's behaviour changed: the shadow is entirely below the drawing layer, and the
grids are the evidence that the same cells arrive. Perception on real hardware remains
unmeasured, as said above: this box can count bytes and cannot count what a person sees.

Gates, all after both fixes: era sweep 248 of 248 compile clean (and the file compiles
for OS/2 too, where the driver's own `__NT__` guard excludes it, which is the trap last
section fell into); gate98 unchanged at 139 diagnostics in 12 files; the three Linux
configurations build with ctest green; `tools/ow/build.sh all` rc=0 with four images, and
all 759 per-file logs in the object cache grepped for `Error!` with none containing one,
because the last section established that rc=0 is not a build. Both trees committed and
pushed; nothing left running, and no window left on the desktop.

## 2026-12-15 -- two boxes will not start the image, and the cause is a name in a table

Two reports from the old Windows boxes, both about the same two Watcom images that
passed every check this Linux box can make: NT 4.0 refused the GUI image and named
`AssignProcessToJobObject`, and Windows 2000 refused it and named
`GetFinalPathNameByHandleA`. Neither is a crash. The program never started, and each
box gave exactly one function's name as the whole diagnostic -- which is the shape of
this class of bug: it cannot be debugged on the machine that reports it, and it is
invisible on every machine newer than the one that failed.

**An import table is a promise, and it is read before the program runs** (no code
change). The loader resolves every name in the import directory before the first
instruction of the program executes, and a Windows that does not export one of them
does not run the program -- not "runs and degrades". What the images were promising,
read off the table with `tools/pe_imports.py`: the GUI image 214 names from 4 DLLs
(KERNEL32 96, USER32 88, GDI32 16, WS2_32 14), the console image 124 from 3. The
optional headers were already inviting the old boxes in -- subsystem version 4.00,
MajorOSVersion 1.11, subsystem 2 and 3 -- so NT 4.0 was being asked to load the image
and the answer came back from the import table rather than from the code.

Six of those 214 names are newer than NT 4.0 and all six are our own calls, not the
CRT's: the job-object family (`CreateJobObjectA`, `SetInformationJobObject`,
`AssignProcessToJobObject`, `TerminateJobObject`), `SetHandleInformation`, and
`GetFinalPathNameByHandleA`. The two boxes named two of them. The other four are in
the same table, and the reason one report per box is what a loader does is also the
reason the reports differ: resolution stops at the first name it cannot resolve, and
this toolchain writes the table alphabetically, so NT 4.0 reported the earliest letter
of its missing set and Windows 2000 reported the earliest letter of a different one.
`SetHandleInformation` -- Windows 2000, and a name neither box mentioned -- is how
that was understood: a third missing import sitting under both reports the whole time.

**The compiler cannot warn about this, because the import library is not shy**
(negative fixture, `tools/win/late_call.cpp`). That file calls
`GetFinalPathNameByHandleA` and `CreateJobObjectA` directly; it compiles with "no
warnings, no errors" and links with nothing said, because Watcom's and Borland's
import libraries contain a stub for every name their SDK knows. The failure waits for
a machine. tvision has been saying this since before this repository existed, in the
file that first did the runtime-resolution dance
(`tvision/source/tvision/hardwrvr.cpp`, on `GetNumberOfConsoleMouseButtons`):
"Borland's own import library has a stub for it, so calling it directly links cleanly
here and stops the program in the loader on Windows 98 and NT 4."

**Three call sites, one header** (`src/core/winlate.h`, `908477c`). The calls are
taken by name at run time through `GetModuleHandleA` and `GetProcAddress` -- two names
every kernel32 has shipped -- so the import table stops mentioning the six. Resolving
is the easy half; the answer to "and when it is not there?" is the feature, and it
lives at each site:

* `run_command_tool.cpp`, the job objects. Resolved; where they do not exist this is
  `inJob = false`, the state the branch was already written for -- the command is
  killed alone and a `start /b` grandchild can outlive it, and the self-test reports
  that as a failure rather than a pass, so the difference cannot hide.
  `TerminateJobObject` is asked the same way, with `TerminateProcess` behind it.
* `run_command_tool.cpp`, `SetHandleInformation`. Windows 2000, and this call site had
  no era branch at all: it ran on every Windows build. The pre-2000 way is
  `DuplicateHandle` into the same process asking for a non-inheritable copy, then
  closing the original -- inheritance is a property of the handle rather than of the
  object behind it, which is the only reason there is a way to do this at all -- and
  since the handle changes, the helper returns the one to use.
* `permissions.cpp`, `GetFinalPathNameByHandleA`. Asked for before the path is opened,
  so a pre-Vista box is not opened-into only to find that out; absent means
  `finalPathOf` returns false, `resolveReparsePoints` gives up and containment is
  decided on the written path.

Each cache remembers absence as well as presence, because the boxes that lack these
calls are the ones that would otherwise re-ask on every call.

**The era image had the same hole, and no branch to fall back on** (BC5 route). The
`SetHandleInformation` call was unconditional, so the Borland image carried a
Windows 2000 import too -- and its optional header says subsystem version 3.10, so it
was inviting NT 3.1 to load it. The header is included for every `_WIN32` now, BC5
compiles it (era sweep 248 of 248) and the era image's table has no late name either.
Nothing about an era build would have caught this: the era compiler is the one with the
fewest objections to raise, and the era image is the one aimed at the boxes that read
the promise most literally.

**The floor became a build result, not a hope** (`tools/pe_imports.py --floor nt4`,
`dd87e05`). The tool already walked and printed the import directory; it now has a
table of names newer than the floor and exits non-zero on one, and it runs as each
image is staged in `tools/ow/build.sh` and after the link in `tools/bcc/bcc-run.sh`.
The table says where every floor came from -- `measured` (a box refused it), `MSDN`
(the requirement page), or `memory` -- because a net is not an export list, a false
alarm here costs one line of reading and a miss costs a box that will not boot. It is
checked from the failing side too: `tools/win/late_call.cpp` is reported with both
names and rc=1, so "the gate passed" means the gate could have failed. After the
change: GUI image 210 names from 4 DLLs, console image and era image likewise clean,
and the probe's own image clean at 42 names -- which matters, because the probe has to
run on the machines whose question it asks.

**Handle inheritance is a property of the handle, and only a child can say so**
(`tools/win/api_floor_probe.cpp`, `91f609b`). No documented call guarantees that a
handle duplicated non-inheritable into your own process stays out of a child, so this
asks a child. The program re-runs itself with the handle value on the command line (an
inherited handle keeps its value) and takes the answer back as an **exit code**,
because text would need a pipe the child would have to inherit -- the thing under
test. A control comes first: an inheritable handle the child must see, so that the two
negatives below mean something. On wine -- an instrument, not a box -- all three
answers are as they should be: the child sees the inheritable write end, does not see
a non-inheritable duplicate, and does not see the read end handed through
`makeNonInheritable`. It also reports which of the 24 names a given Windows actually
has, asked through the same resolver the application uses, plus a name that cannot
exist asked twice through one cache (a resolver that forgets an absence is correct and
merely slow, which is the worst kind of slow).

**Winsock is not a question, the floor decides it.** Every 32-bit target this project
supports has Winsock 2, so `ws2_32.dll` in an import table is a requirement rather
than something to audit; Winsock 1.1 is a 16-bit release's problem. The two Windows
images ask differently and both are right: the Watcom images import 14 socket names
from `WS2_32.DLL` and the Borland era image imports from `WSOCK32.DLL`, because BC5's
import32.lib binds those names to wsock32 before the linker reaches ws2_32.lib (the
`BCC_NET` note in `tools/bcc/bcc-run.sh` measured that in 2026-12). Read off the two
images now, the two sets are the same 14 names -- set difference empty -- so the era
image asks the older question of a DLL that is present wherever Winsock 2 is.

**Gates after the change**: era sweep 248 of 248 (180 tvision + 68 atui, BC5 under
wine); gate98 unchanged at 139 diagnostics in 12 files; three Linux configurations
with ctest green; `tools/ow/build.sh all` rc=0 with four images and 0 of 759 per-file
logs containing `Error!`; the floor gate green on `win`, `wincon`, the BC5 GUI image
and the probe; the five wincon walks and the Linux walks passing.

**What is not measured here, and is not small**: no NT 4.0 or Windows 2000 box is
reachable from this machine, so "the image now starts" is their answer and not one
this section can give. What can be said from here is that the six names are gone from
the table that produced the two dialogs, that the fallbacks are the ones the code
already had for a job that cannot be created and a path that cannot be resolved, and
that the one fallback with no documented guarantee behind it -- the handle
duplication -- is tested against a control. `build-ow/api_floor_probe.exe` is staged
beside the four images for the trip: one run on each box answers the names, the DLLs
and the inheritance question together, and writes down what that Windows said.
