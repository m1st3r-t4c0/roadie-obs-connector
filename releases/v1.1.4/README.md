# Roadie connector 1.1.4 for Windows

Windows x64 · OBS 30 or newer · OBS plugin 1.0.1 · Roadie connector 1.1.4

## What's new

- **Set OBS text now works on Markdown sources** from the Markdown plugin, as well as Text (GDI+)
  and Text (FreeType 2). Roadie writes the step's text into the source, and the source draws it
  with its own font, colors and CSS. Write the step's text in Markdown: a blank line starts a new
  line on screen.
- A Markdown source set to read a file still says it reads from a file, because the Markdown plugin
  reloads the file over anything Roadie writes. Set it to Text in OBS.
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## Update

**From the dock:** press **Update** in the Roadie Signal dock when Roadie offers 1.1.4, then restart OBS.
The Update button works from Roadie connector 1.1.1 and newer.

**By hand** (Roadie connector 1.0.0 or 1.1.0): close OBS, download the ZIP for your OBS version below,
copy `roadie-signal-core.dll` from it over the one in this folder, and start OBS. The OBS plugin file stays as it is.

| OBS | Copy `roadie-signal-core.dll` to |
|---|---|
| OBS 33 and newer | `C:\ProgramData\obs-studio\plugins\roadie-signal\data\core` |
| OBS 30 to 32 | `C:\Program Files\obs-studio\data\obs-plugins\roadie-signal\core` |

## New install

Check your OBS version in **Help → About**, then download the ZIP for it under **Assets** (not **Source code**).

### OBS 33 and newer: `roadie-signal-1.1.4-windows-x64-obs33-and-newer.zip`

1. Close OBS.
2. Open `C:\ProgramData\obs-studio\plugins` in File Explorer (paste it into the address bar; create the `plugins` folder if it is missing).
3. Extract the ZIP there. It puts `roadie-signal.dll` in `roadie-signal` and `roadie-signal-core.dll` in `roadie-signal\data\core`.
   **Check the path before you press Extract.** Windows' **Extract All** adds a folder named after the ZIP to the end of the path it suggests (`C:\ProgramData\obs-studio\plugins\roadie-signal-1.1.4-windows-x64-obs33-and-newer`). Delete that last part, so the path is exactly `C:\ProgramData\obs-studio\plugins`. OBS does not look inside that extra folder, so the dock never shows up.
4. Start OBS, open **Docks → Roadie Signal** and log in to Roadie.

When it is right, the Roadie files sit like this:

```text
C:\ProgramData\obs-studio\plugins\
└── roadie-signal\
    ├── data\
    │   └── core\
    │       └── roadie-signal-core.dll
    ├── INSTALL.txt
    ├── LICENSE
    └── roadie-signal.dll
```

If you see `C:\ProgramData\obs-studio\plugins\roadie-signal-1.1.4-windows-x64-obs33-and-newer\` instead, close OBS, move everything inside that folder up into `C:\ProgramData\obs-studio\plugins`, delete the empty `roadie-signal-1.1.4-windows-x64-obs33-and-newer` folder, and start OBS again.

### OBS 30 to 32: `roadie-signal-1.1.4-windows-x64-obs30-to-32.zip`

1. Close OBS.
2. Open `C:\Program Files\obs-studio` in File Explorer.
3. Extract the ZIP there (Windows asks for administrator permission). It puts `roadie-signal.dll` in `obs-plugins\64bit` and `roadie-signal-core.dll` in `data\obs-plugins\roadie-signal\core`.
   **Check the path before you press Extract.** Windows' **Extract All** adds a folder named after the ZIP to the end of the path it suggests (`C:\Program Files\obs-studio\roadie-signal-1.1.4-windows-x64-obs30-to-32`). Delete that last part, so the path is exactly `C:\Program Files\obs-studio`. OBS does not look inside that extra folder, so the dock never shows up.
4. Start OBS, open **Docks → Roadie Signal** and log in to Roadie.

When it is right, the Roadie files sit like this (beside the rest of OBS, which stays as it is):

```text
C:\Program Files\obs-studio\
├── data\
│   └── obs-plugins\
│       └── roadie-signal\
│           ├── core\
│           │   └── roadie-signal-core.dll
│           ├── INSTALL.txt
│           └── LICENSE
└── obs-plugins\
    └── 64bit\
        └── roadie-signal.dll
```

If you see `C:\Program Files\obs-studio\roadie-signal-1.1.4-windows-x64-obs30-to-32\` instead, close OBS, move everything inside that folder up into `C:\Program Files\obs-studio`, delete the empty `roadie-signal-1.1.4-windows-x64-obs30-to-32` folder, and start OBS again.

**Tools → Roadie Signal…** then shows "OBS plugin 1.0.1 · Roadie connector 1.1.4". Never put
`roadie-signal-core.dll` beside `roadie-signal.dll`: OBS would load it as a second plugin. Portable OBS and
other installs: see the [README](../../README.md#install-on-windows).

## Release files

| File | For |
|---|---|
| `roadie-signal-1.1.4-windows-x64-obs33-and-newer.zip` | A new install or a hand update on OBS 33 and newer. Extract into `C:\ProgramData\obs-studio\plugins`. |
| `roadie-signal-1.1.4-windows-x64-obs30-to-32.zip` | A new install or a hand update on OBS 30 to 32. Extract into `C:\Program Files\obs-studio`. |
| `roadie-signal-core-windows-x64.dll`, `manifest-windows-x64.json`, `manifest-windows-x64.sig` | The dock's Update button. The manifest names the core's SHA-256, size and minimum OBS; the signature is ECDSA P-256 by the release key built into the plugin. |
| `SHA256SUMS.txt`, `build-report.json` | Checksums and build record. |
