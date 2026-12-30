# AGENTS.md

Conventions for anyone, human or automated assistant, working in this repository.

---

## Rule 1: no automatic git operations

**Never run a command that changes repository state unless the user has explicitly asked for
that specific action in that specific message.**

> **Forbidden without an explicit request:** `git add`, `git commit`, `git push`,
> `git stash`, `git rebase`, `git reset`, `git revert`, `git merge`, `git cherry-pick`,
> `git tag`, `git branch -d`/`-D`, any `git checkout`/`git switch` that discards changes,
> `git clean`, `git submodule update`, and any `gh pr create` / `gh pr merge`.
>
> **Always permitted:** `git status`, `git log`, `git diff`, `git show`, `git blame`,
> `git ls-files`, `git grep`: anything read-only.

- "Make this change" means edit the files. It does not imply staging or committing.
- Permission for one commit does not carry to the next.
- Finishing a task is not a trigger to commit. A dirty working tree is the expected outcome.

## Rule 2: no AI attribution anywhere

**Nothing this project produces may advertise the tools used to produce it.**

> **Forbidden** in commit messages, PR titles and bodies, code comments, documentation and
> release notes: `Co-Authored-By:` naming an AI tool, `Generated with ...`,
> `Written with the help of ...`, robot emojis, "AI-assisted", or any tool or vendor name
> used as an attribution.

Commit messages describe **the change**, not how it was written. The same restriction covers
advertisements and commercial references.

---

## 1. What this project is

**VVI** is a video restoration and scaling tool built on the FFmpeg libraries: its own program,
not a fork of FFmpeg.

- **Type:** C11, libavformat / libavcodec / libswresample / libswscale / libavutil (all FFmpeg,
  LGPL or GPL)
- **Build system:** CMake 3.22+, Ninja
- **Reproducible environment:** Nix flake (`flake.nix`), used by the Linux CI gate
- **Packages:** Nix, Linux tarball, macOS tarball, Windows ZIP (built by CI)

```
include/vvi/   public headers of libvvi
src/core/      images and their information, GPU context, processing chain
src/io/        reading, decoding, encoding, writing (libav)
src/filters/   processing, one directory per idea
src/cli/       the vvi program
tests/         unit/ (library) and functional (the program end to end)
tools/         repository scripts run by CI
```

`docs/cadre.md`, `docs/roadmap.md` and `docs/fonctions.md`, when present, are **local notes**: never
commit them, never quote them in committed files.

## 2. Design rules

- Algorithms live in `libvvi`, independent of any interface; `src/cli/` only parses and calls.
- An image carries its information from end to end: timestamp and duration, colorimetry,
  interlacing, block grid.
- Colours are never converted behind the user's back: the chain, every step and the encoder keep
  the layout, depth and colorimetry of the source. An encoder that does not take them gets a better
  layout, never a worse one unless the user accepts it.
- The chain knows the format of the source and the one wanted. Every step may convert between them
  or pass the pictures on; what is left goes to the first of our converters whose conditions are
  met, else to our default conversion at the end of the chain (chroma subsampling), else to FFmpeg.
- Between the steps, samples are 32-bit integers (64 on request), shifted up at the start and
  rounded once at the end. White leaves room above it; see `include/vvi/picture.h`.
- The output conversion takes the fewest bits that lose nothing, or the depth it is given. It knows
  nothing of encoders: what they accept is asked by `src/core/transcode.c`.
- What processing pushes beyond black and white is never clipped, whatever the depth of the output:
  `src/core/rolloff.h` is the curve, `src/core/window.h` when it applies.
- One GPU context per instance, no global state.
- The recommended path is the shortest to type; leaving it takes a longer command line.
- Every processing step works on its own and every parameter is reachable.
- What the user writes overrides what the analysis found.
- Usable in a script: pipes, reliable exit codes, no prompt while running.
- A processing step goes in only after it has been measured **and** judged by eye.

### The list of features

`docs/fonctions.md` lists what the program does and will do, as the user sees it. It shows whether
the work still follows their vision, and whether they were understood. When it is present:

- Update it as the code advances: add what is new, correct what changed, remove what is dropped.
- It is a list of features, not a log: no history, no rejected ideas, no reasons.
- Write it in French, in short and simple words, the way the user puts things. No technical detail
  they did not bring up.
- List only what the user asked for or approved. An idea of yours stays out until they say yes.
- Before writing a new or changed rule, check that it does not stray from what is already in the
  list, show it, and wait for the user to validate it.
- When the code differs from what they asked, say it in the conversation.

## 3. Do not hand-edit reference files

Expected test values and reference images are never changed to make a test pass. A change that
legitimately alters output updates them, with the reason in the PR.

## 4. Coding standards

### 4.1 C

- C11. No formatter gate: match the style of the file you are editing, and do not reformat code
  you are not otherwise changing.
- Portable across Linux (GCC), macOS (Clang) and Windows (MSVC and MinGW): CI builds all
  platforms. No POSIX-only headers without a Windows counterpart.
- Name constants in signal-processing code and cite the standard where one applies.

### 4.2 Licence headers

The project is **GPL-3.0-or-later**. New source files (`.c .h .cl .cpp .hpp .py .sh`) must carry
an SPDX header; CI enforces it on added files (`tools/check-spdx-new-files.sh`).

```c
/*
 * filename.c - one-line purpose
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Contributor Name
 */
```

### 4.3 Naming

Never name a file, symbol, branch or target after a plan step or iteration (`phase0`, `v2`,
`new`, `final`). Name things after what they do.

### 4.4 Exit codes

**0** when the program did what it was asked, **2** when the command line is wrong, **1** when
the work failed.

## 5. Testing

See [TESTING.md](TESTING.md). Every `add_test()` carries exactly one label, `unit` or
`functional`; CI fails on an unlabelled test.

## 6. CI/CD

All in `.github/workflows/`, entered through `main.yml`:

| Workflow | When | What |
| --- | --- | --- |
| `main.yml` | push (all branches, `v*` tags), PR, dispatch | Orchestrates everything below |
| `build-and-test.yml` | always | SPDX on new files, flake eval, `nix build`, tests, install |
| `package-linux.yml` | push / dispatch | vcpkg FFmpeg, tarball |
| `package-macos.yml` | push / dispatch | vcpkg FFmpeg, tarball |
| `package-windows.yml` | push / dispatch | MSVC + vcpkg FFmpeg, ZIP |
| `release-from-artifact.yml` | `v*` tags | One GitHub release with every platform's package |

Keep `vcpkg.json`, `flake.nix` and the workflows in step. Say what was validated locally and
what only CI can show.

## 7. Licensing

New dependencies must be GPLv3-compatible. State the licence of any dependency you add.

## 8. Contribution hygiene

- One problem per PR; no unrelated refactors.
- Update `docs/` and `README.md` when user-visible behaviour or options change.
- Never hard-code secrets; validate external input (paths, arguments, media files).

## 9. Ask first when

- a change affects CLI options, defaults or output compatibility;
- several approaches have materially different trade-offs;
- a change has licensing, security or performance implications;
- a choice changes how the video looks or what it holds: the user validates each one.

## 10. Communication

Be concise. Cite files and lines when referring to code.
