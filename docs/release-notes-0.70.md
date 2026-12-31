# HiFi XI 0.70

Since 0.69. Only `plugins\hifixi.dll` has new code; the `d3d8.dll` and `dxgi.dll` in the zip are the same code as 0.69's, so unzipping the whole zip over 0.69 is safe.

## New

- **Metal that shines.** Armour and weapons the game itself marks as shiny now mirror the place you're standing in: the sky outdoors, dark stone and lamps indoors. The sun and the lamps make glints on them, and standing in shadow takes the sun's glint away. Gold mirrors gold and steel mirrors grey. Skin, cloth, hair and leather stay as they were. It's on by default and needs **Light the characters per pixel**; `/hifi nativechars shine off` turns it off.
- **Fuller grass.** Many thin blades growing in clumps take the place of the old tufts, with thick and thin patches across a field. Each blade is lit by the way it faces, and a low sun shines through the blades from behind. It thins out blade by blade with distance, and takes less GPU time than the old grass did.
- **A progress bar while shaders are prepared.** The first start after an update used to freeze the title screen while HiFi XI compiled its shaders, for over half a minute with this version's. They're now compiled in the background, with a bar low on the screen showing how far along they are. You can play meanwhile: the game draws its own scenery and characters until they're ready. It happens once after an update.

## Changed

- The grass setting **Blades in a tuft** is now called **Thickness**. Your saved value is kept.
- `/hifi gpu` lists what the surroundings for shiny metal cost, and `/hifi status` says whether they're ready.

## Every change since 0.69

- 15e00a3 The offline zone view can stand real characters in the zone.
- 7ea7cca to f2bc50a Shine on metal armour and weapons, and the small picture of the surroundings it mirrors.
- 6c062cf, 894e4d4, 1c9d51f Fuller grass, its wind, cuts and light.
- ea4cff9 The test runner runs 12 suites at once at most.
- 4dea0cd The zone's and characters' shaders compiled in the background, with a progress bar.
