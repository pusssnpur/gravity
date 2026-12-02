# Getting started with Gravity

Gravity lets you build and port apps **on your iPhone**, with Google Antigravity doing most of the work.
You describe what you want ("port this game to iPhone"), Google Antigravity writes the code, builds it
right on the phone and fixes the errors. No Mac needed once the toolchain is set up.

This page is for beginners. You do not need to know C, Swift or build systems to start.

---

## 1. What you need

- An iPhone or iPad with an **A14 or M1 chip or newer**, on iOS/iPadOS 17 or later.
- A sideloader: SideStore, AltStore, Feather, FlareStore or similar.
- A way to turn on **JIT**: StikDebug, TrollStore, or Gravity's own helper on iOS 26 or later.
- A Mac with Xcode **once**, to make the toolchain (step 3). No Mac? Use the **macOS VM built into
  Gravity** instead: install Xcode inside it (see BUILD-YOUR-TOOLCHAIN).
- **Your own AI.** Gravity comes with no AI account, key or server. Bring one of these:
  - your own Google Antigravity account and the macOS `claude` program from Anthropic's download (not included), or
  - your own AI server for the **Chat** tab (see "Use your own AI" below).
- About **8 GB free** storage for the toolchain and your projects.

## 2. Install Gravity

1. Download `__PROT_GRAVITY_IPA___2__` from the Releases page.
2. Install it with your sideloader. If your certificate allows it, add the **increased memory limit** entitlement.
3. Open Gravity, go to Settings and **set up JIT**. The first screen says **JIT on** when it works.
   Do this every time you open Gravity. Without JIT, compilers cannot run.

## 3. Add the toolchain

Gravity needs a folder of compilers (clang, Swift, Python, cmake and more) called the **Toolchain**.
We cannot ship it, because it contains Apple's iPhone SDK. You make your own once:
see **[BUILD-YOUR-TOOLCHAIN.md](BUILD-YOUR-TOOLCHAIN.md)**.

When it is done you will have this inside Gravity's Documents folder (Files app > Gravity):

```
Documents/
  Projects/       your code goes here; Projects/Toolchain holds the compilers
  Shared/         files you want to move in or out (IPAs, zips, logs)
```

## 4. Start Google Antigravity

1. Turn on Settings › **Mac apps without macOS**.
2. Bring in Google Antigravity: put the macOS arm64 `claude` program file in Files › Gravity › Mac Apps.
   It is Anthropic's program, so it is not included.
3. Open the **Google Antigravity** tab and sign in the way it asks.
4. Type what you want in plain words. Examples:
   - "Make a hello world iPhone app and build an IPA into Shared."
   - "Download the source of <open-source game> and port it to iPhone."
   - "This build failed, here is the log, fix it."

Google Antigravity reads `Projects/CLAUDE.md` and the build notes before each build. Keep those files:
they are how Google Antigravity remembers the phone's quirks between sessions.

## Use your own AI

Gravity does not include or pay for any AI. Everything below uses **your own** account or server,
and your keys stay on your phone (the Chat key is kept in the iPhone Keychain).

**Google Antigravity tab (Google Antigravity):** sign in with your own Google Antigravity account when `claude` asks, or set your
own API key the way Anthropic's Google Antigravity docs describe. Your usage is billed to you.

**Chat tab (any OpenAI-style server):** the Chat tab talks to any server that speaks the
OpenAI `/v1/chat/completions` API. Open Chat › gear › **Server settings** and fill in:

- **Server**: your server's address, for example:
  - `http://127.0.0.1:8080/v1`: a model running on this phone (for example `llama-server`). This is the default.
  - `https://your-pc.example/v1`: your own PC running `llama-server`, Ollama or LM Studio, reached
    through your own tunnel (for example Cloudflare Tunnel or Tailscale).
  - a hosted AI provider's OpenAI-style address, with your own API key.
- **Model**: the model name, or leave it blank for the server's default.
- **API key**: your own key (leave blank if your server needs none).

"Share chats with PC" is off by default. Turn it on only if you run your own chat hub on your PC
and put its address in the hub box.

## 5. Get your app out

Builds end as an **unsigned IPA** in `Shared/`. Install it with your sideloader.
Gravity never signs or installs apps by itself.

---

## Tips that save hours

| If you see | Do this |
|---|---|
| A tool exits with code **127** | The phone's code memory is full. **Close and reopen Gravity** (and turn JIT on again). This is normal. |
| Gravity closes during a build | Reopen it, tell Google Antigravity "Gravity crashed during the build". It will resume from where it stopped. |
| A build hangs in the background | Keep Gravity **on screen** while building. iOS pauses apps in the background. |
| `./configure` crashes or hangs | Never let configure run test programs. Ask Google Antigravity to use the recipes in the build notes. |

Rules Google Antigravity already follows (good to know):

- **One job at a time.** Use `make -j1`. Parallel builds run out of memory.
- **No spaces** in project folder names.
- Run shell scripts as `nbash script.sh`, not `./script.sh`.
- Use GNU make by its full path: `Projects/Toolchain/bin-next/gnumake`.
- A compiled program cannot start another program on the phone. Shims in `__PROT_TOOLS_GRAVITY___0__`
  work around the common cases (for example `henge-windres.py`, `readobj_shim.py`).
- Large downloads: use Gravity's download tool, not `curl` or `git clone` inside a build.

## Where to read more

- [BUILD-NOTES.md](BUILD-NOTES.md): every phone workaround we found, with the reason.
- [BUILD-YOUR-TOOLCHAIN.md](BUILD-YOUR-TOOLCHAIN.md): how to make the Toolchain folder.
- [install.md](install.md): more install detail.
- [mac-apps-terminal.md](mac-apps-terminal.md): how the Google Antigravity terminal works.
- [../RELEASES.md](../RELEASES.md): what changed in each version.

Have fun, and share your ports.
