# Shirotsume Translation Patch

This subproject builds an x86 patch DLL and a launcher for the Shirotsume game
executable. The DLL uses Microsoft Detours to hook imported ANSI Win32 calls and
routes Shift-JIS text through UTF-16 Win32 APIs where equivalent wide APIs exist.

## Build

Build from a Visual Studio developer prompt configured for x86:

```powershell
cmake -S translation_patch -B translation_patch/build -A Win32 -DDETOURS_ROOT=C:\path\to\Detours
cmake --build translation_patch/build --config Release
```

When using the checked-in vcpkg manifest, pass the Visual Studio vcpkg toolchain
file instead of `DETOURS_ROOT`.

The Release outputs are:

- `translation_patch/build/Release/shiro_patch.dll`
- `translation_patch/build/Release/shiro_launcher.exe`

## Run

Run the launcher from the build output directory:

```powershell
translation_patch\build\Release\shiro_launcher.exe
```

By default it looks for the game executable in the current directory, beside the
launcher, and in parent project directories. You can also pass the game path
explicitly:

```powershell
translation_patch\build\Release\shiro_launcher.exe .\game.exe
```

The launcher starts the game through Detours and injects the adjacent
`shiro_patch.dll`.

The launcher links against `shiro_patch.dll` and calls its exported
`ShiroLaunchWithPatch` function. Detours is linked only into the patch DLL, not
duplicated into the launcher executable.

Detours still accepts the injected DLL path through an ANSI parameter. The
launcher therefore prepares an ANSI-safe path before launch: it uses the original
path when strictly representable, falls back to the filesystem short path when
available, and otherwise copies `shiro_patch.dll` to an ASCII temp staging path.
The launcher also starts the game through a CP932-safe executable path and
working directory when the filesystem provides short names.

The patch keeps the game's ANSI-facing ABI intact. Inputs supplied by the game
are decoded as CP932/Shift-JIS, wide Win32 APIs are called, and any text returned
to the game is encoded back to CP932 unless the original API contract requires a
different binary structure.

## Script translation workflow

Extracted script replacements are staged under the game directory as:

```text
patch\S\*.txt
patch\shiro_patch_charmap.json
```

For example, a game request for `S\1-01.txt` is replaced only by
`patch\S\1-01.txt` beside the injected DLL.

The Python translation agent uses the OpenAI API to translate script dialogue in
file order, writes replacement CSV files, and can immediately emit patched
CP932-compatible scripts using the custom character map:

```powershell
$env:OPENAI_API_KEY = '...'
$env:PYTHONPATH = (Resolve-Path .\shirotsume_tools-0.1.2).Path
.\.venv-tools\Scripts\python.exe -m shirotsume_tools translate-scripts .\S --limit 20
```

For an OpenAI-compatible endpoint, pass a custom base URL:

```powershell
.\.venv-tools\Scripts\python.exe -m shirotsume_tools translate-scripts .\S --limit 20 --api-base-url https://example.com/v1 --model your-model
```

To use the Chinese system prompt variant:

```powershell
.\.venv-tools\Scripts\python.exe -m shirotsume_tools translate-scripts .\S --limit 20 --prompt-language zh
```

For long scripts or smaller-context models, lower the request budget:

```powershell
.\.venv-tools\Scripts\python.exe .\translation_patch\translate_one_by_one.py --batch-size 20 --max-source-chars 3000
```

By default this writes CSVs to `translation_patch\translations` and patched
scripts to `translation_patch\scripts\S`. Characters that cannot be encoded as
CP932 are assigned private Shift-JIS-compatible codes and recorded in
`translation_patch\scripts\shiro_patch_charmap.json`.

Translation consistency is controlled by
`translation_patch\translation_memory.json`. The agent sends this file with
every request and treats its glossary, character notes, style rules, and prior
decisions as binding. New durable terminology is written to
`pending_suggestions` for review; move accepted entries into `glossary`,
`characters`, `style`, or `decisions` before running more batches.

Run `launch_patched_game.ps1` to copy the built DLL/launcher and patch data into
the game directory before launching.

## Current hook surface

The first pass covers imported text/path/window/font/IME APIs from:

- `KERNEL32`: file/path/resource/process-environment string APIs.
- `USER32`: window creation, titles, messages, dialogs, class/resource APIs.
- `GDI32`: font creation/measurement/drawing APIs.
- `IMM32`: composition font/string APIs.
- `SHELL32`, `ADVAPI32`, `COMDLG32`, `VERSION`, `AVIFIL32`, `WINMM`: imported
  ANSI APIs whose parameters are file names, registry names, version strings, or
  mixer text structures.

Some structure-heavy APIs still preserve ANSI output layouts while translating
the fields that are known to contain text.
