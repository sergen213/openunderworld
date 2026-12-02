# Editor extension points

The OpenUnderworld Editor lives in its own repository (`openunderworld-editor`, which pins this repository as its
`engine` submodule). This repository only provides engine-side extension points the editor uses. They are opt-in: with
no editor attached the game behaves exactly as before (replays, goldens, self-tests unchanged), and `ou-game` links no
editor code or UI library.

| Extension point | Where | Purpose |
|---|---|---|
| `render::NativeUi`, `Renderer::nativeUi()`, `Renderer::withQueue()`, `FrameOptions::nativeUi` | `src/render/Renderer.hpp` | An app-side UI library draws through the backend's own API after the game UI |
| `FrameOptions::sceneRect` | `src/render/Renderer.hpp` | The scene renders into a sub-rectangle of the window (editor viewport panel) |
| `Renderer::setMeshTransform()` | `src/render/Renderer.hpp` | Move an uploaded mesh without re-sending vertices |

The editor's architecture, audit and progress report are in the editor repository's `docs/`.
