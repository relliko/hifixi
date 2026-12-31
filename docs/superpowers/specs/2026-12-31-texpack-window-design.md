# hifixi-texpack v0.3: a window that makes the pack and sets it up

Approved by Alex 2026-12-31.

**Why.** Players should get the same textures Alex has without a command prompt. v0.2 has no `heights`, so no relief.

**What.** Double-clicking `hifixi-texpack.exe` (or running it with no command, or `gui`) opens a window: the game folder,
one button, a progress bar with the time left, Stop. The button runs four steps: get-upscaler (after a yes/no question),
make (HDCube, BC7, zones 2x, models 4x), heights (scenery only, as Alex's pack), setup.

**Setup** (`setup`, also a command): the pack is in `bootloader\hifixi-pack`, HiFi XI's only place for it; `[textures]`
`pack=1` and `height=1` in `config\hifixi\settings.ini`; the old `hifi-textures` overlay taken out of XIPivot's list, the
others kept in order. Each file is copied beside itself before it's changed. The pack isn't an XIPivot overlay and is
never listed as one. Depth (`parallax`, experimental) is left as the player has it.

**Rules.** Stop and closing keep the finished work. While the game runs, making waits, and so does setup (HiFi XI and
XIPivot read their files when the game starts). HiFi XI must be one that reads heights (0.68), seen from its DLL, which
has no version number to read. Problems are said in the window.

**Approaches.** A window in the same exe (picked): nothing more to install, one version to keep. A separate program: two to
keep matched. A script window: rough, and Windows warns about it.

**How.** The window runs its own exe as a child for each step and reads progress.txt, so making is exactly the command
line's. The child is in a job that ends with the window.
