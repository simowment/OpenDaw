# OpenDaw integration tests

`OpenDawTests` is one Qt Test executable that links `OpenDawCore` (engine, AI
tools and agent API, no widgets). It starts the engine once, headless, with
no system audio device types at all: only a virtual output (a thread calling
the audio callback at the real-time rate) and Tracktion's settings in the
temporary folder, so no real device is ever opened or reconfigured and the
user's `Settings.xml` is never written. Then it runs every test class in turn:

| Class | What it covers |
|---|---|
| `TestSchemaValidator` | `AiSchemaValidator`: types, integer vs fractional, required, unknown properties, enum, min/max, nested arrays/objects, oneOf |
| `TestToolExecutor` | tools/list completeness, stable `track:`/`clip:` ids, `NOT_FOUND` / `INVALID_ARGUMENT` errors, MIDI clip round trip, `run_batch` (success, atomic rollback, non-batchable tools), undo/redo |
| `TestMcpProtocol` | MCP over `CommandGateway` (initialize, notifications, ping, tools/list annotations, errors, JSON-RPC batches), `LocalApiServer` over a local socket (token auth, partial lines), and the `opendaw-mcp` stdio bridge when it was built |
| `TestPatterns` | pattern tools: steps, placements as linked MIDI clips, regeneration, undo, deleting a placement clip, save/reload |
| `TestPlaylistLanes` | playlist lanes: default lane = pattern index, `movePlacement` (all clips, one undo step), duplicate / make unique, save/reload, legacy clips, the lane tools; the playlist itself offscreen (`TimelineView`: one block per placement, hidden channel tracks, header alignment, drag / Ctrl+drag / double-click / Eraser on blocks) |
| `TestPlaylistLaneSettings` | playlist lane settings (name, colour, mute, solo in `OpenDaw_PLAYLIST_LANES`): defaults, one undo step each, save/reload; mute/solo mute the placement clips and stay applied after pattern edits (regeneration) and block moves onto/off the lane; a clip leaving its placement drops the lane's mute (undo restores it without writing), pasted copies take their lane's mute in the paste step, freeze / unfreeze and lane mute keep their own clip mutes; insert / move / delete lanes (one undo step, settings follow); `set_playlist_lane` / `list_playlist_lanes` incl. validation errors; the lane header offscreen (name, colour, mute LED, solo, in-place rename with Enter / Esc, double-click) |
| `TestPlayheadSeek` | moving the playhead in the playlist offscreen with real mouse events: ruler click / drag seeks (nothing lies over the ruler, the engine does not take it back), lane / block / clip-area clicks keep it working, a ruler click in Pattern mode switches to Song mode, the end-of-song stop only when playback runs across the end (not on a scrub or a short click across it while playing; still when the end moves behind the playhead), ruler and scene lined up after zoom / scroll |
| `TestAudioDevices` | audio output handling over a fake device backend (no hardware): the device choice (saved device present / missing → system default → first available / other types, nothing available), the fallback never overwriting the preferred device, switching back when it returns, device lost / replaced by JUCE / erroring / stalled mid-session, a preferred device that will not open, engine off and Audio Settings open; the transport stopping on device loss and Play being refused without a device; Tracktion's playback re-attached after a switch; `get_transport_state` `audio_device`; no autosave while recovery is unresolved nor of an untouched Untitled project |
| `TestRenderAnalysis` | `AudioFileAnalyzer` on synthesized WAVs (sine, silence, clipped square, inverted stereo), `render_region`, `export_stems` |
| `TestPluginScanner` | crash isolation through the `OpenDawPluginScanner` helper, blacklist persistence, a full scan |

## Build

Configure with `-DOPENDAW_BUILD_TESTS=ON` (and usually
`-DOPENDAW_BUNDLE_SURGE_XT=OFF`), then build the `OpenDawTests` target:

```powershell
# Windows, from a VS Developer prompt (see CLAUDE.md for the full configure line)
cmake -B build -G Ninja -DOPENDAW_BUILD_TESTS=ON -DOPENDAW_BUNDLE_SURGE_XT=OFF ...
cmake --build build --target OpenDawTests
```

```bash
# Linux / macOS
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENDAW_BUILD_TESTS=ON -DOPENDAW_BUNDLE_SURGE_XT=OFF
cmake --build build
```

## Run

```bash
ctest --test-dir build --output-on-failure          # what CI runs
build/OpenDawTests                                    # everything, verbose output
build/OpenDawTests --list-classes
build/OpenDawTests --class TestPatterns               # one class (repeatable)
build/OpenDawTests --class TestToolExecutor runBatchAtomicRollback   # one function
OPENDAW_TEST_CLASS=TestSchemaValidator,TestMcpProtocol build/OpenDawTests
```

Any argument other than `--class` / `--list-classes` goes to QTest (`-v2`,
`-o file,junitxml`, a test function name, ...). The exit code is non-zero when
any class failed.

On Windows the Qt DLLs must be on `PATH`
(`$env:PATH = "c:\qt\6.10.2\msvc2022_64\bin;" + $env:PATH`), or run
`windeployqt` on `OpenDawTests.exe`.

`QT_QPA_PLATFORM` defaults to `offscreen`, so no display is needed.

## Optional parts

Some tests skip (QSKIP) when a piece is missing, instead of failing:

- **Built-in SoundFont** (`soundfonts/GeneralUser-GS.sf2` next to the
  executable, as the app's POST_BUILD step places it): without it,
  `render_region` still has to produce a file with analysis, but the
  "the render is not silent" checks are skipped.
- **`opendaw-mcp`**: looked up next to the test executable and in
  `OpenDaw_artefacts/<config>/`, or set `OPENDAW_MCP_BRIDGE=/path/to/opendaw-mcp`.
- **`OpenDawPluginScanner`**: looked up the same way.
- **Plugin cache / blacklist tests** write the per-user files under JUCE's
  application data folder (`%APPDATA%\OpenDaw`, `~/.config/OpenDaw`, ...),
  which PluginScanner cannot redirect. They run only on CI (`CI` set) or with
  `OPENDAW_TESTS_ALLOW_PLUGIN_STATE=1`, and restore the files afterwards.

## Isolation

- Organisation name `OpenDaw-tests` (separate QSettings) and
  `QStandardPaths::setTestModeEnabled(true)` (autosave folder and other app
  data go to the Qt test locations).
- Every file a test writes lives in a `QTemporaryDir`.
- The agent API listens on `opendaw-test-<pid>` and writes its discovery file
  to the temporary directory (`OPENDAW_AGENT_API_FILE`), so a running OpenDaw
  is not affected.
- No audio device is opened; rendering is offline.

## Writing a test

Add `tests/tst_Something.cpp` with a `QObject` test class, end it with

```cpp
OD_REGISTER_TEST(TestSomething)
#include "tst_Something.moc"
```

and list the file in the `OpenDawTests` sources in `CMakeLists.txt`. Reach the
engine through `OpenDaw::Test::harness()`; call tools with
`OD_CALL_OK(result, "tool_name", (QJsonObject{...}))` /
`OD_CALL_ERR(...)`. The project is reset (`newEdit()`) before each class;
call `harness().resetProject()` in `init()` for a fresh project per test.
Never block on `waitFor*()` for something the harness serves (the socket
server and JUCE run on this thread): use `QTRY_VERIFY_WITH_TIMEOUT` or
`QTest::qWait`.
