# Gravity 0.4.0 (101.209)

**Gravity** is a workshop for building iPhone apps **on your iPhone**, with Google Antigravity
doing the work. You say what you want ("port this open-source game"), Google Antigravity writes the code,
builds it on the phone and fixes the errors. You get an unsigned IPA to sideload.

**New? Read [docs/GETTING-STARTED.md](https://github.com/pusssnpur/gravity/__PROT_BLOB_GRAVITY___1__/docs/GETTING-STARTED.md) first.** It takes you from
install to your first IPA.

## What's new
- New name and icon: **Gravity**. Updating from an older build? Install over it; your files stay.
- **Google Antigravity tab** is the first tab: the Google Antigravity terminal (bring your own `claude` program).
- **Screenshots and files for Google Antigravity:** attach a screenshot or any file in the Google Antigravity tab so
  Google Antigravity can see what went wrong.
- **Dev mode** on by default: clang, Swift, Rust, cmake, meson, GNU make and Python run inside the app.
- Rust works: rustc no longer crashes the app when it exits.
- Helper scripts (shims) for things the phone cannot do on its own: Windows resources
  (`henge-windres.py`), `llvm-readobj` (`readobj_shim.py`), `.a` archives (`ws-pack.py`),
  app icons (`henge-appicon.py`). See `__PROT_TOOLS_GRAVITY___0__`.
- Guides: [GETTING-STARTED](https://github.com/pusssnpur/gravity/__PROT_BLOB_GRAVITY___2__/docs/GETTING-STARTED.md), [BUILD-YOUR-TOOLCHAIN](https://github.com/pusssnpur/gravity/__PROT_BLOB_GRAVITY___3__/docs/BUILD-YOUR-TOOLCHAIN.md),
  [BUILD-NOTES](https://github.com/pusssnpur/gravity/__PROT_BLOB_GRAVITY___4__/docs/BUILD-NOTES.md) (every phone workaround we found).

## What you need
- iPhone/iPad with A14 or M1 or newer, iOS 17+, a sideloader and JIT.
- **Your own AI:** your own Google Antigravity account for the Google Antigravity tab, and/or your own OpenAI-style server or API key for the Chat tab. Gravity ships with no AI account, key or server: see "Use your own AI" in GETTING-STARTED.
- Your own Toolchain folder (not included: it contains Apple's SDK). Make it once with a Mac,
  or with the **macOS VM built into Gravity** if you have no Mac: see BUILD-YOUR-TOOLCHAIN.

## Known issues
- A tool exits with **127**: the code area is full. Close and reopen Gravity. Normal on long builds.
- Keep Gravity **on screen** while building; iOS pauses or drops GPU work in the background.
- Games using MoltenVK may crash when started a second time in one session: reopen Gravity.
- `./configure` scripts that run test programs can crash the app. Google Antigravity uses the recipes in BUILD-NOTES instead.
- One build job at a time (`make -j1`).


## Installation
Sideload __PROT_GRAVITY_IPA___5__ with SideStore or AltStore. If you already have Henge or an older Gravity, install over it; your files stay.

Gravity is built on the engine by Leviidev. Thank you.
