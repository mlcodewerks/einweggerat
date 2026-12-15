# Dependency provenance

The upstream sources below were checked on 14 December 2026.
These pinned source subsets build offline and require no parent checkout.

| Component | Upstream revision | Notes |
| --- | --- | --- |
| Dear ImGui core and Win32/OpenGL/Vulkan backends | [`1ddd7ee13d12cf2663ca175141e38398fab39711`](https://github.com/ocornut/imgui/commit/1ddd7ee13d12cf2663ca175141e38398fab39711) | 1.93.1 |
| ImGuiColorTextEdit | [`17981ba721317e27b84f5c0e1db7b9c53a1cdb55`](https://github.com/goossens/ImGuiColorTextEdit/commit/17981ba721317e27b84f5c0e1db7b9c53a1cdb55) | 1.93.1 |
| Volk | [`74227e5643a11e91c2c804c1fb06bbd3ce8b7ebe`](https://github.com/zeux/volk/commit/74227e5643a11e91c2c804c1fb06bbd3ce8b7ebe) | Vulkan 1.4.371 |
| Vulkan headers | [`27673755cc88467e5d201001df7152475275a97f`](https://github.com/KhronosGroup/Vulkan-Headers/commit/27673755cc88467e5d201001df7152475275a97f) | 1.4.371, Win32 C headers and video declarations |
| GLAD generator | [`0a7cf1af9e25e02821587bd4095807fc90b6426a`](https://github.com/Dav1dde/glad/commit/0a7cf1af9e25e02821587bd4095807fc90b6426a) | 2.0.8; OpenGL 4.6 compatibility, no extensions, application-supplied loader |
| Libretro headers/DSP | [`ae22debd425c33fe355ac2e51d9a140d7e8b3fa6`](https://github.com/libretro/libretro-common/commit/ae22debd425c33fe355ac2e51d9a140d7e8b3fa6) | with einweggerat DSP adaptations |
| SpessaSynth C, including embedded JSON | [`da2483b51d80b1522a48e5e9882575e5141f8926`](https://github.com/kode54/spessasynth_core_c/commit/da2483b51d80b1522a48e5e9882575e5141f8926) | 4.4.15 |
| miniz | [`347653fb1b4dec254f71cebe3b6ca40fdaeab458`](https://github.com/richgel999/miniz/commit/347653fb1b4dec254f71cebe3b6ca40fdaeab458) | 3.1.2 development snapshot with the ZIP64 offset fix |
| Librashader C header | [`07ac790cdb9826f37cf8e1daf5011f03e3c4daa7`](https://github.com/SnowflakePowered/librashader/commit/07ac790cdb9826f37cf8e1daf5011f03e3c4daa7) | 0.12.1 |
| Roboto Regular | [`38062f4b4a0be4346d07a928408da21602545e9e`](https://github.com/googlefonts/roboto/commit/38062f4b4a0be4346d07a928408da21602545e9e) |  |
| Fork Awesome font | [`28e69719d9e5a0840d6d90b50898bcc2761531ff`](https://github.com/ForkAwesome/Fork-Awesome/commit/28e69719d9e5a0840d6d90b50898bcc2761531ff) |  |
| Fork Awesome icon definitions | [`210b5a399a64270674560d633638952d1e8d804d`](https://github.com/juliettef/IconFontCppHeaders/commit/210b5a399a64270674560d633638952d1e8d804d) |  |

Local integration notes:

- ImGui's OpenGL backend shares the frontend's GLAD loader; its Vulkan backend
  uses Volk. All three backends now come from the same ImGui revision, including
  the upstream Win32 process DPI awareness fix. No SDL or Direct3D backend is bundled.
- GLAD 2 replaces the generated 0.1.36 loader. The frontend supplies its existing
  WGL resolver through the GLAD 2 callback API. OpenGL and Vulkan remain loaded
  at runtime without loader DLL imports. Generated includes retain the flat
  `graphics/` layout. Generate with the pinned GLAD tree and
  `python -m glad --api gl:compatibility=4.6 --extensions= --reproducible --out-path OUTPUT c`.
  The generator uses its bundled Khronos registry; generated sources are bundled,
  so Python generator dependencies are unnecessary for normal builds.
- ImGuiColorTextEdit includes its language registry header and language definitions.
  Shader editors select GLSL through `TextEditor::LookupLanguage("GLSL")`.
- Libretro DSP includes the frontend's filter fixes, additional filters and presets.
  The frontend advertises the VFS version it implements, currently version 4.
- SpessaSynth builds statically from the upstream core source list. Its optional
  SF3 codecs are disabled in the Meson build.
- The miniz amalgamation uses the existing ZIP read configuration.
- The bundled MemoryModulePP implementation includes project-specific Windows x86
  and x64 loader support. See `../loader/README.md` for build and test details.

See `../THIRD_PARTY.md` for license locations.

Verification on 14 December 2026 used a clean Windows x64 release build. All
23 frontend tests and all 4 standalone x64 loader tests passed. The Librashader
OpenGL checks passed, and the Vulkan shader run verified all 120 frames.
