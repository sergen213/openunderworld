# Changelog

All notable changes to OpenUnderworld are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and versions follow [Semantic Versioning](https://semver.org/).
`tools/release.sh` publishes the section of the version being released as the GitHub release notes.

## [Unreleased]

- Faster: the game no longer draws what is outside the camera's view, about 4 to 9 % less time per frame in large levels with the same picture. New graphics setting Culling (launcher, `--culling off|basic|full`): Basic is the default; Full also skips hidden objects and triangles on the graphics card, which was slower than Basic on the card we tested

## [0.85.0] - 2026-12-23

- New graphics setting: Bloom, on by default. Turn it off under Graphics > Quality, in the launcher or with `--bloom off` to remove the soft glow around bright areas, under water too. The image is then sharper but darker, most of all near fire (issue #1).

## [0.84.1] - 2026-12-22

- Fixed: with ray tracing and FSR on, soft shadows on Lara and other moving characters flickered in blotches while they moved.

## [0.84.0] - 2026-12-21

- New upscaler: AMD FSR 4.1 INT8, the machine-learning one, next to FSR 3.1 (Vulkan). Pick it under Graphics > Upscaling, in the launcher or with `--upscaler fsr4`. It works with every FSR quality mode and with frame generation. Graphics cards that cannot run it keep using FSR 3.1.
- Fixed: with ray tracing on, distant rock faces flashed black for a moment while the camera turned, most visibly on the cliffs of Coastal Thailand.

## [0.83.3] - 2026-12-20

- Lara now pulls herself onto narrow shelves instead of flipping onto them. When jumping up from a shelf she turns toward the next grip before her hands reach it.
- Fixed lost sideways movement when Lara starts or speeds up a shimmy, including consecutive taps of Interact at the Manor. A corner ending over open space now leads into a free hang.
- Fixed Lara snapping sideways at the end of a pull-up on the rotating tower in Jan Mayen.
- The full campaign replay still needs a fresh end-to-end pass. The last run missed the upper serpent ledge in Mexico.

## [0.83.2] - 2026-12-20

- Fixed chapter openings showing the previous level and outfit when loaded from the menu. Jan Mayen now opens on the snowfield with Lara in her winter gear.

## [0.83.1] - 2026-12-20

- Jan Mayen: older chapter shortcuts now play the opening ride and start Lara on the tunnel bike. Existing mid-level saves keep their progress.
- Both halves of the sliding door stop the motorcycle when shut. Open the door on foot before riding through.

## [0.83.0] - 2026-12-20

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Mediterranean: the grapple now catches the surface of the serpent ring instead of a point behind it.
- Thailand: Lara follows the original catch motion when dropping between the map-room grips, including the dip before she settles.
- Southern Mexico: fixed a death during the Xibalba entrance cutscene that could leave the motorcycle behind at an earlier checkpoint.
- Climbing: restored the upward lean and sideways stop while hanging free. Pull-ups now let Lara move as soon as her feet settle, and handstands no longer skip the start of the lift.
- Jumping off a rope now plays the release before the leap. On a pole, Jump follows the current swing into a fling or flip instead of always cutting to the same pose.
- Loading a save during a repeating puzzle hint keeps its timing, including the flashing grapple in Bhogavati.
- Reduced memory use across long sessions by releasing level files once their sound graphs are read.
- Fixed dark flashes on the Mexico temple walls with FSR, with or without ray tracing.
- Verified a full campaign route from the prologue to the monastery, including 12 saves and reloads.

## [0.82.3] - 2026-12-20

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Manor fires now stay lit when you leave the next room. Heat haze no longer paints over flames on the stairs in gameplay or cutscenes.
- The ship’s burning barrels and Mexico’s raised braziers carry their flames with them. Scripted flame jets stop independently.
- Revisiting the solved Mediterranean eye door no longer replays its opening sounds.

## [0.82.2] - 2026-12-20

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Fixed jitter during slow camera pans in in-game cutscenes, particularly on the Mediterranean and Thailand yachts. Camera cuts and playback speed are unchanged.

## [0.82.1] - 2026-12-19

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Mediterranean: older yacht saves and checkpoints now show the correct eyes and dashes on the underwater door. Each side handle appears only when inserted. No need to restart the chapter.

## [0.82.0] - 2026-12-17

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Mediterranean: approaching the potion shelf from the side no longer starts a climb that leaves Lara below the ramp. Swim along the edge to a supported landing.
- Thailand: dropping between straight handholds on the carved panel now uses the short and long catch timings measured in the Windows game.
- Arctic Sea: entering from Thin Ice no longer creates a second copy of the gate controller. Old saves discard the extra copy when loaded.
- Valhalla: a returning hammer no longer hits Lara’s previous position while she rides it. Letting go in its path is still dangerous.
- Arctic Sea: the final socket now signals its listeners on the insertion tick. Engine posts in old saves still resume.
- Moving mechanisms keep their animation position when a section changes state or pauses.
- Added replays for returning past the fallen pillar, shooting the Kraken chains in reverse order, and reloading during the opposite chapel switch’s third pull.

## [0.81.0] - 2026-12-17

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Mediterranean: Lara now reaches for the handle in its current position on repeat turns, including after a reload. The solved eye door still opens fully.
- Southern Mexico: jump with the chin ring attached, climb without swinging, then jump forward to the handhold. The alternate route to the relic in Thor’s eye is open.
- Jan Mayen: a fall after lighting the fourth beam no longer leaves movement locked on respawn. Start before the last beam if an older save already lost control.
- Thailand: a long jump from the beam takes a full arc instead of crossing the gap in a single tick. Aligning Shiva’s beams triggers the reveal music.
- The puzzle tests now cover a missed Xibalba deadline, the alternate relic route, death after the fourth beam and both timed vaults. The uninterrupted campaign comparison is still in progress.

## [0.80.0] - 2026-12-17

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Southern Mexico: the council gate remembers that you solved the trials when you return with Thor’s belt. The motorcycle can carry you back through the pits to Jan Mayen.
- Thailand: jumping from the beam catches the horizontal pole. Catching the map room ring without holding a direction now lets you rappel instead of hanging motionless in midair.
- Jan Mayen: hanging from the fixed wall lever now lowers it and opens the timed treasure door. Park the bike nearby before you jump.
- Helheim: repeated bursts from the waterfalls no longer slow the game down over time. Existing particles finish normally.
- Treasure Hunt: pickups taken before a region’s first checkpoint survive a restart, including the early Thailand treasure.
- This build also includes the Mediterranean valve-door fix from 0.79.1. Try the Mexico return trip from before the council plates. An older save that already lost the unlock may require parking the bike on the south plate and standing on the north plate again.
- The chapter routes have separate checks. A single uninterrupted prologue-to-ending comparison with the PC original is still open.

## [0.79.1] - 2026-12-17

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- At the underwater cave entrance in the Mediterranean, the right circle now keeps both turns. The three openings line up and leave a clear passage.
- Returning to the cave no longer resets the solved circles. Loading at the end of a camera reveal no longer triggers its completion twice.
- To check the fix, load a save before the last valve turn, finish the puzzle and swim through. If a previous version already reset the circles on a revisit, use a save from before that revisit.

## [0.79.0] - 2026-12-14

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- The prologue bedroom door responds to the grapple at the point where the hook lands. Its hinge and sliding mount move together as the door comes down.
- At the Mediterranean serpent gate, give the ring several distinct tugs. Holding Interact produces one stroke. The freed head can now land on the pressure plate after the rope releases.
- In Southern Mexico, hook the post from the temple window and back over the sill to lift the gate. Adjust the rope, run along the wall and jump right through the opening to reach the Jaguar Head. Pulling from the porch below no longer opens the gate.
- Save and load now preserve more of the moving mechanisms, grapple contact and camera transitions. The puzzle inspector and input replays cover the new interactions.

Known limit. The temple replay starts at the window. Wall contact, animation timing and the lowest jump still differ from Windows. Full campaign parity remains unverified.

## [0.78.1] - 2026-12-14

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Fixed the extra valve that remained visible after fitting a handle into a Mediterranean eye disc. Loading an existing save also removes the duplicate without resetting the puzzle.
- Fixed parts that appeared on mechanisms before you installed them, including the Jaguar Head in Mexico and the gems in Shiva's hands. Save files now remember which parts each section shows.
- Reduced pauses when entering the prologue hallway and swimming through the eye door. The game prepares the next room's graphics, sounds and Jolt collision shapes in the background. Scripts and checkpoints still switch rooms at the same time.

## [0.78.0] - 2026-12-14

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- Fixed Lara's position while fitting the Mediterranean handles. Dive keeps the handle in her grip. Fire releases it underwater and she can pick it up again, including after aiming.
- Running jumps can clear the stone step from the tight corner by the Mediterranean pool. The airborne collision shape now follows the player chart.
- Both thralls now descend into the Croft Manor study after the tape sequence. Enemy paths use the navigation layer stored in the game data.
- Restored moving gate collisions before the first frame after loading. Saves also retain the grip on inserted poles and more of the movement state during jumps. Older saves remain readable.
- Improved beam somersaults, pole turns and transitions between ledges and handholds. Corrected underwater switch refusals and the order of scripted events on the Arctic dive.
- Added a second eye-door solution and a route from the ice to the four stone sockets. The puzzle inspector now records repeated events, input, loose bodies and the conditions blocking a mechanism. Full campaign parity remains unverified.

## [0.77.0] - 2026-12-14

Experimental. Requires your own copy of Tomb Raider: Underworld (GOG build). No game data is included.

- The Mediterranean eye door now shows the individual eyes and dashes on each disk in Vulkan and OpenGL. The symbols change as the handles turn.
- Lara reaches for the loose handles, holds them while swimming, fits them into the sockets and pushes away after turning a disk. Treasure and health pickups use their own animations and award items at the corresponding animation events.
- Fixed the low pool exit and the backward jump to the horizontal bar. Releasing a chest can no longer return Lara to a previous pickup.
- Improved checkpoint restoration for moving mechanisms, inventory, inserted items and treasure urns. Improved script event ordering and several beam, pole and ledge transfers.
- Breaking the deck crate in the Andaman Sea now clears the obstruction and enemy cover after the scripted delay. Fixed a missing camera query in Xibalba.
- Fixed the alignment of FSR 3 upscaler data on 64-bit Linux. Underwater particle emitters now follow the simulation camera even when a frame is skipped.
- Added puzzle inspection and input replay reports. A continuous run from the burning manor reached Niflheim with all ten Avalon treasures. See `docs/puzzles/TEST_RESULTS.md` for the commands. Full campaign parity remains unverified.

Known differences in this build include Lara ending about 45.5 game units farther forward than on Windows after inserting either handle. The eye door can be solved from the yacht. The separate software Vulkan ray-tracing check exceeded its test memory budget. The Radeon ray-tracing checks passed.

## [0.76.1] - 2026-12-13

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Vulkan strand hair: reduced sudden stretching and bouncing when walking, running, jumping or changing direction. The braid now rests on Lara's right side and swings after a turn.
- The loose fringe moves independently of the crown. Hair around the temples and neck has better coverage, with finer stray hairs from High quality up.
- Fixed original hair showing through the strands. Hair now hides with Lara when the camera gets too close.
- Original hair is still the default. To try the changes, choose **Audio/Visual → Appearance** or launch with `--renderer vulkan --hair high --hair-style braid`.


## [0.76.0] - 2026-12-13

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added (Vulkan, off by default): strand hair for Lara. Her hair can now be drawn as thousands of individually simulated strands (about 8 000 at Low up to 112 000 at Cinematic) instead of the game's hair cards. It swings, collides with her head and shoulders, gets wet, floats under water and moves in the wind. It casts a soft, see-through shadow on her face and the scene, and shows in ray-traced lamp shadows and reflections when ray tracing is on. Choose it under "Hair quality" in the launcher's Graphics page, in game under QUALITY > HAIR QUALITY, with `--hair`, or with `"graphics": {"hair": "high"}`. Original (the default) keeps the game's hair exactly as before. OpenGL always keeps the original hair. Details and known limits: `docs/hair/TRESSFX_5_INTEGRATION.md`, `docs/hair/KNOWN_ISSUES.md`.
- Added: see-through strand edges for strand hair (`hair_transparency blended`, the default on Ultra and Cinematic). Thin strands and the ends of the locks now fade out softly instead of breaking into one-pixel lines, without dark or bright halos. It costs more GPU time, so Low to High keep the opaque strands by default; choose it with `--hair-transparency blended` or `"hair_transparency": "blended"`.
- Added: Adaptive hair quality, which thins the strands to stay within a GPU time budget (`hair_budget_ms`, default 0.8 ms). Every quality also draws fewer strands when Lara is far from the camera, with no visible popping.
- Added: a braid hairstyle for Lara, like the classic games, as an alternative to her Underworld ponytail. With strand hair it is a simulated three-strand plait. With the original hair it is the Doppelgänger's braid, recoloured to Lara's hair. Choose it under "Hair style" in the launcher, with `--hair-style braid`, or in game.
- Added: an APPEARANCE page in the pause menu (AUDIO/VISUAL > APPEARANCE) to change outfit, hairstyle and hair quality without reloading the level. The first switch to a new outfit or hairstyle can pause for a moment while its hair is built.

## [0.75.0] - 2026-12-12

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: the yacht in Coastal Thailand (Chapter 2) can be driven. Press Interact at the foot of the helm steps in the cabin (or at the wheel on the upper deck), steer with the move stick (forward and back = engine, left and right = rudder), Interact again to leave the wheel. The yacht stops softly before shallows, cliffs, rocks and the edge of the playable sea, and stays where you leave it, also across saves. A save made while holding the wheel does not load in 0.74.0 and older. Known limits: Lara sits in the motorcycle's pose and the wheel does not turn; the edge of the sea is invisible; the engine sound is a loop taken from a cutscene's sound track; the chapter's end cutscene shows the yacht at its anchorage wherever it was left.
- Added: camera assist, on by default. When a wall holds the camera close to Lara and it is not behind her, it swings back behind her one second after you let go of both sticks, if there is clearly more room there (the original game leaves it stuck close, for example in the yacht's cabin). `"game": {"camera": "original"}` in the config or `--camera-rule original` keeps the original rule.
- Added: with ray-traced reflections on, window glass (the yacht's windscreen, cabin doors and upper-deck panes, and other glass with an original environment reflection) mirrors the scene around it, from both sides and at any distance. The yacht in the Mediterranean cutscenes, which the original game draws with open window holes, gets the window glass of the yacht you walk on (with Enhanced water, the Enhanced preset's default).
- Fixed: after the start of the first chapter the camera sat at deck level looking up at Lara; inside the yacht's cabin it looked down at her hips, jerked at the door, and looked at the floor with Lara filling the view after it was turned to face her.
- Fixed: with ray-traced reflections on, polished walls, floors and furniture acted like mirrors (picture frames showed as ghost images on the yacht's cabin walls). Such surfaces now only darken where something is close to them; only glass shows a mirror image.
- Fixed: with Enhanced water or ray tracing on, the sea and sky showed through Lara's ponytail in cutscenes.

## [0.74.0] - 2026-12-12

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

This release reworks ray-traced lighting (Vulkan, Enhanced preset, `graphics.rt full` with `graphics.ao rt` and `graphics.rt_gi`). With ray tracing off, and in the Original preset, nothing changes.

- Changed: ray-traced bounced light (GI) now comes from the game's own lights. Torches, lamps, fires and cutscene lights light the room around them with their original colours and falloff, the sun's bounce uses the level's real sun, and open sky adds fill light outdoors. Light bounces more than once (a world-space probe volume around the camera). Before, only an approximated sun bounced, so interiors got no bounced light at all.
- Changed: bounced light no longer adds to the lighting the original artists baked into a level; where the traced light is brighter it takes the baked light's place. Sunlit rooms keep their contrast instead of washing out.
- Changed: ray-traced sun and lamp shadows are traced once per frame at half resolution and accumulated over frames, with soft edges; sharp edges, foliage and hair still trace per pixel. In the jungle hub at 4K output this takes the frame from 20.4 ms to 10.7 ms on an RX 7900 XTX (temple: 14.8 to 10.9).
- Added: materials the original game gave an environment reflection (polished tables, wet stone, metal) now mirror the real scene around them up to about 8 m away, lit by the same lights; farther away they keep the original reflection.
- Added: glowing surfaces (lamp glass, screens, embers) light their surroundings. Glows that pulse or scroll over time, and glows drawn through a mask texture, do not yet.
- Added: RT profile setting: `--rt-profile quality|balanced|high_refresh`, config key `graphics.rt_profile` (default `quality`), in the launcher and the in-game RAY TRACING menu next to RT quality; the RT overlay line ends in `| profile <name>`. `balanced` and `high_refresh` trace fewer rays per frame and update the probe volume less often; no feature is silently switched off. They are faster (jungle hub: about 10.7, 8.9 and 8.4 ms per frame) but do not yet reach their 4K / 120 Hz and 4K / 240 Hz targets.
- Added: `OU_VK_PRESENT_STATS=1` prints GPU time per ray-tracing pass, ray counts and ray-tracing memory; `OU_RT_DEBUG=7..12` debug views (docs/RENDERING.md "RT screen pass").
- Fixed: with ray tracing and MSAA on, distant ground seen at a shallow angle could shadow itself in a band.
- Known limits: reflections are mirrors (no blur by roughness) and only on materials with an original environment reflection; a mirrored room shows no baked light-map light; bounced light can leak through walls thinner than about 1.3 m on its second bounce; shadows from the half-resolution pass take a few frames to settle after a fast camera cut.

## [0.73.0] - 2026-12-11

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: with ray tracing on, small props now cast shadows everywhere, from the sun and from lamps, torches and cutscene lights. The original game leaves most small props out of its shadows (the steering wheel, throttle levers and instrument hood on the yacht's upper deck, clutter on shelves), so they looked flat. Large parts that the original lets light pass through (hulls, walls, roofs) still do, so characters in cutscenes stay lit as before. `OU_RT_DETAIL=0` in the environment turns this off.
- Fixed: with ray tracing on, triangle-shaped patches of light and shadow on characters in close-ups (Lara's sleeve, shoulder and chest, the corner of her eye, her neck at the collar, under her nose in the first Mediterranean yacht cutscene). The cost: a character's own shadows closer than about 10 cm to the surface that casts them (under the nose, a collar on the neck) are no longer drawn.

## [0.72.0] - 2026-12-11

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the explosion in the ship cutscene where Lara is shot at (and the other big fireball explosions: the barrel blast on the sinking ship, the explosion in Baldr's tomb) drew at half brightness and half see-through, so the smoke and dust in front of them turned the fire grey. Their material ignores the particle colour in the original; they now draw their fire texture as it is.
- Fixed: overlapping particle effects now draw in the original's order. The original draws each effect's particles together, in the order the effects started, back to front within an effect (effects marked as shared sort with each other by distance); ours sorted every particle by distance alone.
- Fixed: sparks and other plain effect sprites whose colour is more than half opaque (the sparks over the fires on the sinking ship, gun smoke, fire smoke) drew their soft edges too faint. The original doubles the sprite's opacity together with its colour, as it does for brightness; ours now does too.
- Fixed: characters in cutscenes came out too bright where their light probes are dimmed (the yacht cabin in the cutscene where Lara leaves the yacht). The probe light's darkening offset was dimmed along with the probe; the original adds it after.
- Fixed: cutscene characters were lit by the sun even where the original keeps the sun off them, so Lara, the laptop and the yacht cabin looked about twice as bright as the original in the cutscene where Lara leaves the yacht. The sun now lights only the characters its level setting names, as other level lights already did.
- Fixed: level lights that the original switches on only for cutscenes stayed off. In the cutscene where Lara leaves the yacht, the lab seen on the laptop screen (Zip and the walls) was nearly black; it is now lit as in the original.
- Changed: the Original graphics preset now uses the original game's field of view, 45°, unless you have picked one; Enhanced keeps 60°. The launcher and the in-game FIELD OF VIEW setting show the preset's value and follow a preset switch until you change it; a field of view you picked is kept. Settings saved with exactly 60° (the old default every earlier version wrote) now follow the preset.
- Fixed: the dark wisps Amanda throws in the Helheim thralls cutscene showed as long dark streaks across the doorway. They are now drawn facing their direction of travel, as in the original, and show as a dark smear under the thralls.
- Fixed: effects fixed to part of an object now move with that part. Thor's hammer glow in the Helheim gate cutscene sat about 60 units off the hammer head; it now sits on it and turns with it.
- Fixed: the seated statue on the Xibalba trap-room throne now holds its sceptre, as in the original (it was missing).
- Fixed: in the Helheim thralls cutscene a dark-red cloud of smoke covered the bottom of the picture. The smoke belongs to the thralls and now rises around them in the doorway.
- Fixed: effects that a cutscene starts on a character or object (Thor's hammer glowing and arcing in Lara's hand, gun flashes) appeared at the object's starting spot or not at all. They now start on the object where the cutscene holds it, and lightning that ends on another object (the arcs to the hammer at Helheim's gate) reaches it.
- Fixed: playing a cutscene from the command line (`--cine`) in which the original leaves Lara where she was (the Helheim thralls cutscene) now starts her where the original's level load does, at the level's start checkpoint. She now stands in the doorway in front of the thralls, as in the original.
- Fixed: Lara's grapple now hangs at her right hip, in cutscenes and in play, as in the original. It was never drawn before (seen in the Thailand yacht cutscene).
- Fixed: Lara now holds the grapple only while she throws it and puts it back on her hip as soon as the rope holds, as in the original; it stayed in her hand the whole time she was on the rope.
- Fixed: the four stone thrones in the Xibalba trap rooms now face the middle of the room, as in the original. They stood turned a quarter away, so in the cutscene where the lords appear the seated statue was seen side-on and looked like a broken slab.
- Fixed: the camcorder viewfinder's scan lines in the Thailand yacht cutscene sat between the original's lines; they now line up with the original.
- Fixed: when play starts in the Helheim hall after Lara is saved, a giant yeti and a viking stood in a T-pose around Lara. They were the far-away enemies of the next halls, drawn at the level's origin before they had ever been posed. Enemies are now posed once before they are drawn; the hall is empty around Lara, as in the original.
- Fixed: screen effects no longer blur the distance unless depth of field is on. The original draws that blur only with its hidden Enable Depth of Field setting, which is off by default; ours drew it for water (under the surface), torches and fires, glare and light rays, and Lara's cutscene grades. The cutscene depth of field option is unchanged.
- Fixed: objects placed in a level now stand in the pose their first animation gives them, as in the original, instead of the model's raw T-pose. A T-posed woman stood behind the fighters in the Helheim cutscene where Lara is saved (and next to Lara where play starts in that area); in the original she stands far out of view.
- Fixed: in cutscenes that do not animate Lara herself (the thralls cutscene in Helheim), Lara is now drawn where she stood when the cutscene started, in her play pose, as in the original. She was missing from them.
- Fixed: scenes whose screen grade carries a feedback block (the yeti cutscene in Jan Mayen) were smeared over the whole frame. The block's two strengths were read the wrong way round; the frame is sharp again, as in the original.
- Fixed: a blue rectangle over the horizon in the opening yacht cutscene. Neighbouring levels no longer draw their outdoor ground and sky pieces; only the level Lara is in does, as in the original.
- Fixed: Lara and the motorbike were too bright in the Mexico ball court exit cutscene. A spot light with a cone wider than half a turn now lights nothing, as in the original.
- Fixed: when the game starts a cutscene while another one is playing, the playing one now stops at once and the new one plays, as in the original game (before, the new one waited until the first had ended).
- Fixed: rooms whose screen glow has no colour curves (the Natla room and the engine hall on the ship, the sea top, the Mexico ball court and trail tube) were too bright in play and cutscenes: the Natla room by about half again, the others by up to a tenth. The glow now uses the original's own drawing for that case; the Natla room's walls measure 29.5 against the original's 29.2 at the same camera (ours was 43.5).
- Fixed: fires, steam and other effects drawn with a material (the burning manor's flames, heat shimmer) are no longer twice as bright and fully opaque. The original passes their colour to the screen as is; ours doubled it, so the fire behind the bedroom arch after the opening cutscene filled the arch with solid flame where the original shows flames among the rubble.
- Fixed: the cutscene that opens the Jan Mayen Island chapter (Lara on the motorbike) plays on the open snow plain in the blizzard, as in the original. Ours placed it in the ice cliffs of the next area, with no snowfall and a dark slab under the jumping bike.
- Fixed: screen effects that draw a picture over the whole screen now show, as in the original: the camcorder viewfinder (REC / battery icons, scan lines and colour fringes) and the warm colour grade of cutscenes and of adrenaline mode. The grade was drawn as a flat added colour before, and the viewfinder not at all.
- Fixed: cutscenes now run the effects each cutscene file schedules on its own timeline, as the original does: the camcorder viewfinder over the first shot of the Thailand yacht cutscene, muzzle flashes, sparks, smoke, lights and screen grades placed on cutscene frames, and the script events tied to frames (the corridor rubble in the prologue). As in the original, the level's own glow, haze and colour filter is switched off while a cutscene plays and the cutscene's own grade takes its place (the Natla cutscene was washed out white).
- Fixed: a chapter's loading screen stays up until the chapter's opening cutscene starts and then fades out over its first second (0.85 s), as in the original, instead of vanishing the moment the cutscene starts. Starting a chapter directly with `--chapter` shows it too.
- Fixed: cutscenes draw the screen glow and haze of running effects (the fires burning in the manor hall cutscene, rain flashes), as play and the original do. At most five such screen filters count per frame, as in the original; next to many fires the glow is weaker than before and no longer washes out.
- Fixed: the hair, dresses and rags of the other characters in cutscenes (Amanda's hair, Natla's cloth, the doppelganger's ponytail) now move as in the original. They run the original game's own cloth solver instead of the one Lara's hair uses in play, so they hang, swing and settle after a cut as the original does: measured against the original under Wine, each hair bone rests within a tenth of a unit of where the original keeps it (before: up to 25 units off). Lara's hair is unchanged.
- Fixed: Lara's hair in cutscenes moves as in the original: her ponytail and front strands run the original's cloth solver with her outfit's own settings, as the other characters' hair now does. Measured against the original under Wine in the prologue corridor and the ship escape, each hair bone rests within a third of a unit of the original's place (before: up to 13 units off). Her hair in play is unchanged.
- Fixed: in the Thailand cutscene filmed through the camcorder, the two macaws on the ledge fly away partway through, as in the original. They used to stay on the ledge for the whole cutscene.
- Fixed: cutscene lights that cast shadows in the original now cast them in the Original preset too. Their light no longer reaches what is hidden from it, such as the photo close-up in the Mediterranean yacht cutscene and the cabin wall behind Lara, which were far too bright. Both renderers; the Enhanced preset keeps its ray-traced light shadows.
- Fixed: in the yacht cutscene that opens the Mediterranean Sea chapter, Lara no longer wears the dive harness and tank. The cutscene's start hides them, as in the original (measured under Wine); ours drew Lara as she was just before that, harness included.
- Fixed: Lara carries her weapons in cutscenes, as in the original: her secondary weapon sits where she carries it in play (the speargun or the assault rifle on her back, the uzis), and her pistols and Mjolnir are put away as the original does. Cutscenes drew no weapon on her at all.
- Fixed: the video call on the yacht laptop shows the picture the right way round, as in the original (it was mirrored: the hooded figure stood on the wrong side of Zip).
- Fixed: characters in large cutscenes get their light from the level's light probes, as in the original. In the yacht cutscene in the Andaman Sea and in the Mexico temple exit cutscene, ours ran out of room for probe light before reaching the characters and lit them with the flat ambient light only. Play is unchanged.
- Fixed: cutscene characters keep all of their fill lights. Only the cutscene lights that cast shadows count against the original's limit of three shadow lights per object; ours counted every cutscene light, so characters lost up to three soft fill lights (Lara on the bike leaving the Mexico temple, Zip and Lara in the burning manor).
- Fixed: the level's lamps no longer light the characters in cutscenes. In the original each lamp only lights the things its mask allows, and cutscene characters are lit only by the cutscene's own lights; ours let every lamp light them, so faces and clothes looked too bright (most visible on the yacht deck). Play is unchanged.
- Fixed: characters in cutscenes are no longer lit too brightly by the level's light probes. The original dims the probe light by a colour each cutscene stores with its lights (about a quarter of full strength in the Andaman Sea yacht cutscenes, full in others); ours used full strength. Measured against the original under Wine.
- Fixed: seagulls fly over the sea again, in the Mediterranean level and its opening cutscene. Effects that start through an animation of their object (instead of a list of effects) never started, so the gulls, and also many flying bugs, butterflies, surf splashes, bubbles, falling dust and snow and spark trails, were missing.
- Fixed: animated things in the level keep moving during cutscenes, as in the original. Birds, crates, gears, fish and switches were frozen in the pose they had when the cutscene started; the parrots on the ledge in the Thailand yacht cutscene stood with their wings spread flat. Their animation sounds and effects now also play during the cutscene.
- Fixed: the door between the ship's engine hall and Natla's room stands open, as in the original. The level opens it when it loads; ours left it shut, so in the Natla cutscene it blocked the view.
- Fixed: the yeti cutscene in the Jan Mayen valley no longer shows two yetis lying inside each other. The game hides the level's own yeti when the cutscene starts and the cutscene brings its own; the cutscene kept drawing the level's copy. Cutscenes now follow what the game hides or shows while they play, as the original does.
- Fixed: a cutscene's fog, draw distance and ambient light follow where Lara is in the cutscene, as in the original, instead of staying as they were where she stood when it started. The difference is small: a slightly different ambient light on the characters in some Helheim cutscenes.
- Fixed: with the Enhanced preset, cutscenes show the Enhanced rain and snow (the 3D raindrops and flakes, and the wet look) that play shows. Cutscenes only had the game's original flat rain streaks, so the weather changed look as soon as a cutscene started. The Original preset is unchanged.
- Fixed: other characters' hair and clothes move in cutscenes. Only Lara's hair was simulated, so Amanda's, Natla's and the doppelganger's hair, Amelia's dress and the other loose parts of characters stayed stiff in their modelled shape. The original simulates every character that has cloth data, with the gravity, damping and body collision stored in that character; cutscenes now do the same (17 cutscenes affected, from the prologue to Helheim).
- Fixed: characters' hair and clothes in cutscenes start every shot already hanging, as in the original. At each camera cut the original puts the hair back on the character and lets it settle for half a second before the shot shows; ours kept the swing from the previous shot unless the character jumped far, and after a reset showed the hair stiff for a moment. Measured against the original under Wine (all 27 cuts of the Andaman Sea escape cutscene).
- Fixed: cutscene characters' hair hangs as loosely as in the original. The body shapes the hair collides with are now used at their stored size (they were shrunk) and the pull towards the animated shape is converted exactly from the original's solver; Amanda's hair now rests about 9.8 units off her head shape (original 11.3, before 6.4).
- Fixed: rain falls in cutscenes where the game has rain. Cutscenes never ran the game's weather, so the storm over the sea in the Andaman Sea cutscene had no rain (the prologue manor's rain was missing too); the original keeps its weather running while a cutscene plays. The rain now falls in cutscenes, seen from the cutscene camera.
- Fixed: cutscene shots filmed from a neighbouring area no longer show an empty void. The cutscene drew the world as seen from the area the cutscene belongs to, so when the camera moved into the next area (Lara falling through the ice in the Arctic Sea cutscene) that area was cut away. Cutscenes now draw from the area under the camera, as the original does.
- Fixed: water moves in cutscenes. Every cutscene drew the sea, rivers and pools frozen (its frames never got the game's clocks or water volumes), and with Enhanced water it drew the Original water instead. Cutscene frames now take the world's water, waves and clocks from the same code as play, so the sea keeps its swell, Enhanced water shows in cutscenes, and the water carries on from play.
- Fixed: cutscenes use the same upscaler (FSR, its quality and sharpening) as play. They dropped it and rendered at full resolution, heavier and sharper than the game around them. Frame generation stays off in cutscenes.
- Changed: the cutscene camera's near clip plane is 16 units, as the original builds it (was 2); measured from the original's projection under Wine.
- New (debug): `--cine-frames F,F,...` writes the listed cutscene frames as screenshots (with `--screenshot`), `--cine-dump` records each frame's clocks and water, and `tools/cine-compare.py` compares two frames (SSIM, difference, side by side) for original-vs-ours checks.

## [0.71.0] - 2026-12-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New (debug): a cutscene inspector. Press F9 while a cutscene plays (or start with `--cine-inspect`, or `--cine-inspect-at FRAME` to open it held at a frame) to see the stream's frame and length, the active camera with its field of view and cut / depth-of-field flags, the current shot and the next cut, the subtitles, pending events and one row per actor, with the actors' skeletons, their lights and the shot's camera path drawn over the picture. While it is shown, Space pauses, the arrow keys step a frame, Page Up / Down jump 30 frames, typing a frame number and Enter seeks there, and R restarts from the beginning with sound; Esc pauses as in play. With the inspector off nothing changes.
- Changed: cutscenes skip and pause as in the original. The game keeps running under a cutscene (script fades, timers, effects and physics go on, so fades
  and events land when the original's do). Crouch/Roll (Left Ctrl, pad B) opens a "SKIP CINEMATIC?" prompt once the cutscene has played for a second; Jump
  (Space, pad A) then skips it and play fades back in where the cutscene would have left Lara; Crouch/Roll again closes the prompt. The game's opening cutscene
  cannot be skipped, as in the original. Esc / Start now pauses the cutscene (Space or A resumes) instead of skipping it.
- Fixed: in the prologue cutscene the rubble on the stairs comes back at the original's moment (frame 85, unseen by the camera either way).
- New (debug): `--cine-dump FILE.json` writes what a cutscene showed, frame by frame: the camera (position, rotation, field of view, cut and depth-of-field flags), every actor's root position and rotation, bone count, object and model, the events sent and the subtitles shown. Use it with `--cine NAME --render-hz 30` to compare a cutscene with the original game's; values ours does not know are left empty (null). The picture is unchanged.
- Changed: cutscenes no longer cut all music and sound the moment they start and bring them back at once. As in the original, each cutscene's own script lowers the
  game music, world sounds and Lara's sounds (the yacht opening of chapter 1 cuts the sea and Lara's sounds at once and stops the music; most others fade them out over 2 s) and
  brings them back over 2 seconds when it ends; voices, help lines and the cutscene's own sound track are never lowered. The end of the prologue now keeps the
  music and sounds playing into chapter 1, as the original does.
- Cutscene camera and character movement now matches the original game's own numbers, compared frame by frame in two cutscenes (the opening corridor and the yacht scene). Three small differences are fixed: very slow camera or body turns now step the way the original's do instead of gliding (under 0.03 degrees a frame), the first moment of a cutscene and every held shot before a cut now show the same pose as the original.
- Cutscene inventory: `ou-asset cine-inventory <game folder>` lists all 53 cutscenes and the 5 movies (what starts each one, length, voice languages, cuts, actors and the model the game draws for each). The tables are in docs/formats/cinematics/ and a test keeps them in step with the game data.
- Cutscene mirrors and the yacht laptop now show the live scene, as in the original: the mirrors in the cutscenes 060_med_natla, 160_man_shot and 270_shp_escape reflect the room (fading as Lara moves away from the glass), and Zip's laptop in the yacht cutscenes (030_med_yacht, 080_tha_yacht, 110_tha_yachtexit) shows the video call from the level's own camera instead of a small drawn stand-in. Both renderers, Original shaders.

## [0.70.1] - 2026-12-09

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Known gap (let-go from a pole): on Baldr's tomb's thick pole ours lets go 193 units out as the original does, then she ends a further ~10 out (original: none), probably ours' wider collision there [I: not isolated], so she lands about 10 units further out. The clip's way out follows the pole's width by a line through two measured poles (caverns, Baldr's tomb); a third pole was not measured. Disabled test `GameReal.DISABLED_BaldrsTombLetGoEndsWhereWineDoes` keeps the original's number.
- Fixed: a running jump at a vertical pole (pillar) now catches it in the air, as the original does, instead of kicking off it like a wall (chapter 11's pole,
  the Temple's columns). Measured under tru.exe on chapter 11's pole from 244 to 896 units away and on a second, thicker pole (Baldr's tomb): the jump is aimed at the
  pole (16 ticks up to ~700 out, 35-36 ticks from ~790 out) and she lands on it 173-256 units from its axis, then the grab carries her to the shaft. Where exactly the
  original ends the flight is interpolated from those measurements (a guess in between). A jump with the stick (Forward + Jump together) is caught too when it starts
  far enough from the pole (launch 473-623 out measured, 433 and nearer wall-jumps as before; the 450 threshold is a guess); a standing jump is never aimed at it.
- Fixed: letting go of a pole (Ctrl) now plays the original's let-go as it does: she moves away from the shaft by the clip's own motion (out 155, down 111, 25 ticks)
  before she falls, instead of falling at the shaft with her hands still gripping it and through the column; next to the ground she no longer ends up inside the pole.
  Ctrl at the pole's foot after a slide is the foot exit (turn round, 150 out, standing on the floor), as the original's. How far she moves off follows the pole's
  thickness (the radius + 101; 155 on chapter 11's pole, 193 on the thicker one), and she is not caught by the pole again while she falls.
- Fixed: on the Realm of the Dead valve wheels, pushing the stick straight at a hold beside you now climbs to that hold: from the hold at the left end of a row, a pure Right used to go to the hold up and to the right instead of the level one (and one wheel over, to the one below instead), because two holds met the search arc at the same time and the tie went to whichever was met first. The search now scores the holds' positions along the arc as the original does (checked against tru.exe with the analogue stick written at every 15 degrees).
- Fixed: free-climb hops straight up or sideways no longer stand still for 8 ticks (0.13 s) at every hold: the original starts the next hop the tick its root motion ends (52 ticks per 158-unit hop). Diagonal hops still end 8 ticks later than the original's, which snaps the last 21 units in one tick [I].

## [0.70.0] - 2026-12-08

- Changed: in the chart drive the player's collision capsule now follows the chart state in force with the original's own data: every state's capsule record (lara.drm property 1301, the table 0x8B2640 kPlayerPropertyHandlerTable handler 0x766C50 PSCPF_ProxyShapeBlock_Apply) sets the radius and cylinder, and the shape grows or shrinks towards it by at most 20 / 40 units per 30 Hz frame as the original's resize does. Before, only the hang leap and the fall after it had a hand-copied shape. Upright shapes are used in the air (push-out and wall stops); the tilted ones (swimming, crawling, the 10-degree free-climb holds) still use the standing capsule. The ground check also starts its ray as high as the original's (the capsule's centre height less its lower sphere), which only differs in the hang-leap shapes.
- Known gaps (not fixed): the right hang jump still ends in the landing state 21 ticks later than the original, which falls at the leap's top (a chart transition on the jump target's markup being disabled by its owner object, not the ground check); the push-out is still not used on legacy jumps and falls (it moved her off the wall at the take-off of the Realm of the Dead valve-wheel jump; the original's rule for that jump is unproven).
- Changed: on a balance beam, Shift now sprints (the sprint clip at the original's speed, stopping with a wobble short of an open end); Jump uses the beam's own jump clips (straight up when you stand, a leap with the stick), and Crouch drops onto a ledge beside the beam instead of falling past it. Start of the sprint and the stop distance are partly estimated.
- Fixed: at the start of chapter 11 (the vertical pole in the caverns) Lara no longer rises out of the ground when she grabs a pillar from
  the floor. Her body now stays standing on the floor while the grab carries her to the shaft (the original does this in a straight 0.14 s),
  instead of her feet sinking up to 190 units below the floor for half a second.
- Changed: ladder jumps (back, left, right) now leave the rungs as late as the original (13 ticks after the press for the jump back, 17 for the
  sideways ones; they used to go after 10 and 9).
- Changed: the jump straight up from a pole top now also pushes her about 90 units off the pole, as in the original, so she no longer
  lands on the pole top again.
- Fixed: free climbing on the Coastal Thailand rock now follows tru.exe's hold search alone (the +-0.2 rad fan guess is gone). Three inputs of the
  original's drop-down target query were wrong and are now read off tru.exe under Wine: the velocity it tests holds against is the query's
  own (not Lara's), the hold's centre is measured from the start of the search (not from the arc's point), and the hold's facing is its
  triangle's winding. Up and Up + Left from the low hold now climb to the hold 156 up / 154 left of it, and Down, Down + Left and Down + Right
  no longer climb to a hold the original does not move to. Where several holds qualify the best-scoring one is taken (terms 0 and 1 are ported, the position terms 2-4 are not).
- Changed: the Realm of the Dead valve wheels of the second shaft are climbed by the original's exact diagonals (measured under tru.exe: plain Up, Right or
  Down at the bottom wheel of the second group moves nowhere, Up + Right goes to the next wheel; the top wheel has no hold up or left of it). The self-tests'
  stick routes follow them. A plain Up + Jump from the first group's top still reaches the second group (tru.exe lands on its bottom wheel 70 ticks after the
  press; ours within 8 ticks of that), a jump with no target (neutral, Left) falls as in tru.exe. Known gap: tru.exe's Right + Jump from that top catches the
  same wheel again (a saving grab), ours falls.
- Fixed: exactly diagonal keys on a free-climb hold take the stick class tru.exe gives them (Up + Right is Up, Up + Left is Left, Down + Left is Down, Down + Right
  is Right): Up + Right + Jump from the first valve-wheel group's top now makes the up jump to the second group instead of a left-right leap into the shaft.
- Added: the climbing moves are now checked at 30 to 240 fps for corners, hurdles, ladder jumps, pole flings, balance beams, Interact on the cliff's free climb and a 30 s shimmy, and the ledge hustle checks no longer tolerate a one-tick pose difference between frame rates. No play changes: a quick tap shorter than one frame is missed by the original too (it reads the keys once per frame), so nothing was changed.
- Changed: the original's animation layer starts every request of Lara's at (start frame - blend frames), never cut at 0 (decoded from tru.exe
  0x4428A0 AnimLayer_PlayPattern / 0x441FB0 AnimLayer_StartClip; her layer's fade weight reads 1.0 in all 7 anim traces, so the cutting branch never runs for her), a negative time
  held on the first frame. Ground and air moves (`ng_*` clips: running jump, roll, landings, stumble, swan landing, the fall's first stages) now
  follow it: the running jump leaves the ground 100 ms after the key (3 frames; Wine: 6 ticks of 60 Hz), the forward roll holds its first
  frame 2 frames (Wine: 53 ticks), landings and the stumble play their whole clip. Only `ng_*` clips changed; ledge, beam, pole, ladder, pillar,
  perch and free-climb clips keep their start frames.
- Changed: a jump (standing, with the stick, or from the perch) whose arc meets a balance beam or a jump-landing line now lands on it by the
  original's own search (jump class record 0x2AB8C: the capsule 252.84 round the arc, entries 0 and 3) instead of "the nearest point within 300
  of the natural landing"; the capsule's size for jump-landing lines is the beam record's [I].
- Changed: ledge hang (matched to tru.exe under Wine and its animation graph): the pull-up from a hang now plays the original's "jump up to stand" clip and ends 231 units in and 494 up like the original (it used the quick climb-up clip, which ended 18 units too far in and teleported on its first frame).
- Changed: shimmying along a ledge: a right shimmy starts at once with the original's third shimmy clip (no turn-around clip); only the left shimmy plays the turn clip first. A chained hand-over-hand (Interact) hustle now picks its clip at random like the original, and the ledge-end clip only plays after the original's second hustle clip. A convex corner runs its two halves back to back, and the hand-over-hand corners use the original's own hustle clips.
- Changed: the idle hang now and then plays the long "idle B" fidget (about one pass in five; the original's share is measured, its trigger is not decoded).
- Changed: free hang: a ledge with open air under it (no wall within 150 units under the hang line) uses the original's "ledgeu" clip set and hand positions and has no hang jumps, like the original's unbraced hang.
- Changed (documentation only, no play change): every tru.exe function the source, tests, tools and docs cite now carries its name next to the address (`0x4428A0 AnimLayer_PlayPattern`); 419 names were added to
  `tools/ghidra/names/tru_gog_b20.csv`, applied to the Ghidra project and the function database, and five wrong older names were corrected (for example 0x6F1270 is the proxy-capsule shape setter, 0x6ECAF0 sets the sensor type enables).
- Known gaps in this batch (not fixed): free-climb score terms 2-4; Right + Jump from the valve wheels' top (a saving grab in tru.exe); the free-climb hold search re-runs every tick where tru.exe decides at the press; pad tilts were not driven under Wine; the free hang's probe reach (150, the original's is 20) changes the class of 170 ledges; free-hang corners and the up lean, the concave corner hustle clips; beam Crouch back / left and the beam stop distance; wall hug; the wrestle clips; the pillar and perch saving grab; the stair sprint blend.

## [0.69.0] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: on the free-climb rock (Coastal Thailand) the next hold now comes first from the original's own search (the drop-down target
  query, lara.drm profile 27, run along the stick). On the holds checked a straight Left or Right no longer reaches for the hold up-left or up-right and a
  diagonal stick finds the diagonal holds of the grid, as tru.exe does (hold 11 stays put on Up or Right alone and goes to hold 38 on
  Up + Right). Where that search finds nothing (straight up or down, and the jumps on the Realm of the Dead valve wheels) the previous
  +-0.2 rad fan round the stick is kept, so there a straight Left or Right can still reach a diagonal hold (a guess, labelled in the code;
  removing it breaks the second shaft of Realm of the Dead).
- Fixed: in the chart drive a hang jump into a wall now stops 76 units off it (Wine 76.2; it was 79) and the fall after it rests 95 off it. Known gap: the original also changes the capsule's size and
  offset with each chart state (measured: standing 79, hanging 40, hang-jump flight 30, the fall after it 50); only the hang leap and the fall after a hang jump are ported (chart drive only), the other states and the size ramp between them are not (their source records are not decoded).
- Fixed: the jump straight up from the top of a pole now plays its whole take-off clip first and rises to the original's height (147 units over the pole top, it was 252); the sideways pole-top jumps and the ladder jump back also wait out their take-off clip as the original does.
- Added: catching a pillar or a perch after a long fall is now the "saving grab" like ladders and ledges (pull yourself up with Interact, or let go). Chart-derived, no Wine trace, untested [I].
- Added: Crouch on a balance beam plays the original's drop to the right (or the forward somersault with the stick forward) instead of a plain fall; the beam sprint, the beam jumps and the drop onto a ledge beside the beam are still not ported.
- Fixed: hanging from a ledge now plays the original's clips and transitions. Shimmying starts with the short hand-reach transition
  instead of jumping straight to full speed, cycles through the three original shimmy clips, and a hustle (Interact while shimmying) uses the
  original's second hustle clip after one of the shimmy clips and chains the other hustle clip when pressed again in the last 8 frames.
  Reaching the end of a ledge with the stick held no longer plays a lean: the idle hang stays (after a hustle the short "end of ledge" clip
  plays first). Leaning up, back or sideways now only plays the lean animation when the hang jump has a target, as the original does (measured
  under Wine); a back lean without a target loops the original's separate "untargeted" lean clip. The ledge clips now start where the
  original's animation layer starts them (start frame minus blend frames).
  Known issue: ledges with no wall under them (the original's "free hang", `ledgeu_*` clips), the hustle clips for corners, the random
  choice of the shimmy clip (ours steps through them by position) and the idle-variant clips are not ported.
- Changed: landings, the running stop and the forward roll now play from their first frame, as the original does: its state lengths
  (stop 33 ticks, landing 44, hard landing 66, roll 53) equal the whole clips, not the clips from their later "start" frame.
  The other ground clips keep their old start; the same rule is decoded for every request in `0x4428A0` but only these were measured.

## [0.68.0] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: on the free-climb rock (Coastal Thailand), pressing exactly Left, Right, Up or Down on the keyboard no longer makes Lara
  reach into the air where a gamepad stick pushed the same way a little off-axis moves her to the next hold. Known issue: this is
  a stand-in, not the original's rule. The search for the next hold now sweeps a small fan (about 11 degrees either side of the
  stick) instead of one thin line; the original's exact hold volume is not decoded yet, so which hold a tilted stick or diagonal
  picks may still differ from the original.
- Fixed: Lara's jump, landing, climb and effort voices no longer sound a whole octave too deep and masculine. About 190 of her
  sounds (jump and landing efforts, hard and light breaths, grunts, scuba breaths) are stored with a 22 050 Hz rate in their
  header but play at 44 100 Hz in the original game; we used the header rate and played them at half speed. Every sound now plays
  at the rate the original game uses, so Lara's grunts and efforts are back in a female pitch and half as long.
- Fixed: sounds that the original game varies in pitch with a semitone range (Lara's voice, many footsteps) now vary the same way.
- Added: `ou-lara-voice` lists every Lara movement voice event with its sound, rate and pitch, so the voice mapping can be checked.
- Changed: while a pistol or Uzi is drawn on a ledge hang the ledge hand lock fades out as the gun comes up (it dragged the aiming hand onto the ledge).
- Known issue: with a gun drawn while hanging, a target passing her left side or a corner turn flips the one-handed aim pose in one tick
  (the arm jumps). How the original moves between its one-handed aim poses is not decoded, so this is left as it is.
- Checked (no change): the free-climb hold types 16-20 -> stances B, L, LW, R, RW, as in the code. Over the 315 holds in the 8 climbable units the
  left hand of each stance's idle pose lies on average 22-36 units from the hold's first point and the right 26-39 from its second.
- Added (self-tests): the probes `pose.arms.hand` / `.wrist` / `.elbow` give how far Lara's left hand, forearm and upper arm are
  to the left of the right ones across her chest (negative = crossed arms). Every traversal self-test, the ledge hang
  and shimmy, corners, jumps and a sweep of 1356 hangs on the temple, bedroom and pool ledges keep all three positive.

- Fixed: shimmying left along a ledge no longer plays the right-hand clip backwards, which led with the wrong hand and put her
  arms about 49 units off the original's pose; the left shimmy is the right one mirrored, as in the original, and pressing E (the fast
  hand-over-hand move) plays the original's own clip for it (`ledgeb_right_hustle2`) from its first frame instead of one
  cut short by three frames.
- Fixed: pressing E again during the fast ledge or ladder move no longer cuts the move off in the middle. The press is
  held for the move's last 8 (ledge) / 10 (ladder) frames and the move starts over when it ends; earlier presses do nothing.
- Added: E with the stick up on a pillar climbs fast (the original's `pillar_climb_up_fast_init` and `_fast` clips).
- Fixed: jumping sideways out of a ledge shimmy now aims at the far end of the same ledge and catches it, as in the original,
  instead of leaping free off the end and falling.
- Fixed: a fall onto free-climb rock now attaches to the hold the original picks (its own falling-grab search) rather than the
  nearest-looking one, which could put her on a different stance than the original.
- Fixed: in the chart-driven replay, the sideways leap off a ledge now launches along the ledge, as the original does, instead of
  turned aside by the take-off clip's movement.
- Fixed: falling past free-climb rock handholds that sit beside a ledge no longer fails to catch the rock; the ledge only wins
  when Lara can actually still grab it.

## [0.67.2] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: Lara can climb the prologue main hall's burning staircase again. Its risers are 103 / 115 / 129 / 132 units high, more
  than her 110-unit step, so after the grapple swing she stopped against the riser at x 988 and stood in the fire until she
  died ("dies after the swing"). The original runs up them (Wine: the root hops up a tick each); ground flagged as stairs
  (0x100) now takes a step of up to 150, ground without the flag (the bedroom's 121-unit hearth) still stops her at 110.
  New self-tests `prologue_hall_stairs` and `prologue_hall_swing_walk`.
  Known issue: a run-off at an angle to the balcony edge can still brush the hall's north wall and rappel onto it; the
  original's swing past the wall is not measured yet.

## [0.67.1] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: on the grapple rope a swing no longer stands Lara up on a floor she meets while swinging in toward the pivot
  (the prologue main hall's burning staircase landing, halfway down the arc); she lands from the rope only swinging out.
  Known issue, not fixed: in the prologue main hall Lara can still die after the swing. Running off the balcony with
  Forward held makes her brush the hall's north wall, rappel onto it and slide down onto the burning staircase; the
  original's swing past the wall and the staircase's far landing has not been measured yet.

## [0.67.0] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: AMD Anti-Lag now stays on together with FSR frame generation (it used to switch itself off). Anti-Lag here is the game-integrated "Anti-Lag 2" API (`VK_AMD_anti_lag`).
- Cutscene characters' limbs and faces no longer tear: their bone orientations were applied turned the wrong way, crumpling Zip's face, sleeves and hands and distorting Lara's face and the other actors in the cutscenes.
- In fullscreen, the game window no longer stays minimized after the New Game explosion video (or any other video) ends.
- The prologue's opening cutscene (`001_pro_corridor`) now brings the rubble back: the stairs stay clear through the whole first shot, and from the explosion shot on (frame 70) the collapsed rubble pile fills the corridor behind her, so it is there when the camera turns back to Lara, as in the original; it is solid in play afterwards too (it stayed gone for good in 0.66.0 / 0.66.1). Not fixed here: the explosion's fireball is still larger than the original's and the soft shadow under Lara is missing in this cutscene.
- The Mediterranean chapter's opening cutscene no longer shows two yachts: the level's own yacht, which the game hides while the cutscene's yacht is on screen, was still drawn beside it.
- Fixed: the laptop in the yacht cutscenes (the Mediterranean chapter opening `030_med_yacht`, the Thailand yacht cutscenes `080_tha_yacht` and `110_tha_yachtexit`) now shows the video call with Zip and Alister instead of a flat blue-grey rectangle. The original has no movie file for it: the cutscene animates both of them far above the yacht, out of sight, and the laptop screen shows them; ours draws those two into a small picture (15 per second, in step with the cutscene) and puts it on the screen, in Vulkan and OpenGL. The camera angle is our own choice.

## [0.66.1] - 2026-12-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: starting a New Game from the menu after pulling the prologue's bedroom door off its slide (same session) no longer starts with the door half-gone: the ring was no grapple target ("no target offered") and the old door leaf shook in the doorway. A New Game now builds every object afresh (doors, urns and their treasures, placed items), as loading a save does. A save made in the broken state still holds it: start a new game.

## [0.66.0] - 2026-12-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Fixed

- Cutscene stutter: the frame clock followed the sound card's 21 ms chunks (steps of 5 / 21 / 21 / 17 ms at 60 Hz); it now runs smoothly (±1 ms) and still follows the voice track. The track starts after the first frame is drawn, so the opening no longer skips 4-10 frames.
- Fixed: the screen fades the scripts start (after a cutscene, level starts) now last as long as the original's: they ran twice as fast (a fade of N frames is N / 30 s, as the death fade already was), and a one-frame fade is instant, so the first frame after a cutscene no longer shows the world before the black.
- Fixed: a cutscene is drawn with the scripted screen fade over it (a fade-in from black starts with the cutscene), and keys or buttons released during a cutscene no longer stay held afterwards (Lara kept walking).
- Cutscenes and gameplay honour a `terraingroup` SetEnabled(false) in the render scene too: 001_pro_corridor no longer shows the rubble pile (render terrain 12029 of l3_main_bedroom) from frame 0, the stairs show as in tru.exe. `--cine-shots` also works with `--chapter`.

## [0.65.0] - 2026-12-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: with the grapple attached, holding forward now runs (after a short walk) instead of crawling at walking pace, and running off a ledge
  drops her into the swing on the rope instead of catching the ledge.
- Fixed: wall switches and levers (all six in the prologue) now rest in the raised position like the original, instead of
  the middle one, so Lara's pull starts from the top without the lever jumping first.
- Fixed: a push block (the prologue chest) that was resting a little above the floor made Lara let go of it a moment after she grabbed it, so it could not be pushed. She now keeps hold while it settles down, as the original does; she still lets go when the block is carried away from her.
- Fixed: the grapple rope is a dark braided cord instead of a thin pale line: it sags while the hook flies out, runs
  from her hand through its bends to the hook, ripples when the hook lands or the rope is tugged, hangs straight once taut
  and the hook comes back to her hand when she lets go (OpenGL and Vulkan). Lara no longer stands with both arms straight out
  after throwing it; her throwing and holding arm now points at the ring.
- Known issues: the grapple is closer to the original but not finished. The rope's width, texture, sag and ripple are approximations, the swing after running off a ledge still differs from the original (she can land on a step the original swings past), and the chapter 13 pull and the put-away are not compared. Resetting switches snap back instead of playing their reset animation.

## [0.64.0] - 2026-12-05

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the prologue's jump back off the molding after the grapple door lands instead of stopping in mid-air: an
  invisible helper wall that only keeps the pushable chest out of the fire pit no longer blocks Lara. Lara now meets
  placed objects by the original's rule (an object is solid to her only when it carries the solid-to-player flag), so
  she can stand on a health pack and the eye door closes its doorway again.
- Fixed: Lara walks or turns to a switch, a pick-up or an item slot before using it, then plays the animation, as in
  the original (it was played where she stood). The stand point is the object's own marker; wall switches, rune
  symbols, buttress mounts, artifacts, treasures, calendar and gem holes, statue arms and keyholes all use it. Items
  go in at the insert animation's own frame (a pole into a high hole plays the high-insert clip), poles come out with
  the remove animation, and pick-ups blend low / mid / high by the item's height.
- Fixed: the grapple. The hook now flies to the ring (the rope holds 18 ticks after the press, as in the original), the
  swing runs on Jolt Physics with the original's rope numbers and gravity, and the original's clips play: raise and
  aim, hanging, swinging, sliding down, climbing up, the leap off, recoil, putting the grapple away, the roped step and
  wall turn. Jumping from the rope into the gap runs on 14 ticks and hangs at the original's height, the swing is
  stopped by the stairhall door, and a roped jump-off at the end of the chapel swing is fatal as in the original. The
  camera on the rope follows the original's rope camera.
- Fixed: the prologue fire. Sparks and embers are back, the fire flickers the screen, flames and smoke grow to the
  original's size, the stair hall's wrong pillar flames are gone, and lights in other levels flicker at the speed the
  level data gives (58 of 106 flickering lights were up to 64 times too slow or too fast).
- Added: the interaction hand over things you can use (pots, urns, switches, pick-ups, item slots, push blocks), drawn
  as the original's own glow effect with its size and fade. GAME OPTIONS > HELPER BUTTONS turns it off; a gamepad shows
  the Y button.
- Known issues: the grapple's swing period (about 3-4 % slower than the original's on the prologue hall and chapel
  ropes) and the rope length after a roped jump (our rest height is about 70 units low) still differ from the original
  (OU-GRP-002, OU-GRP-006); the stair and strip of the prologue still spark more than the original (OU-REN-019); the
  hand shows over a few things the original hides it on (OU-UI-004).

## [0.63.0] - 2026-12-04

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the pistols fire at the original's rate (every 267 ms plus a frame, as tru.exe's ~281 ms; they fired every
  333 ms), and every enemy now takes the original's share of each hit (a panther 80 % of a bullet, head shots far
  more), so fights last as long as in the original.
- Fixed: a running jump at a ledge far ahead is aimed and timed as in the original: Lara rushes onto the hang only when
  the ledge is close, otherwise she jumps in an arc, and she catches ledges as far as the original allows (measured
  from where you press Jump). The container climb on the ship in chapter 6 now works.
- Fixed: the importer no longer misreads an executable whose header is cut short.
- Fixed: self-tests never touch your own saves or settings (a relative save folder is refused, and the test runs get
  their own folders).
- Changed: the game's reverse-engineering notes are human-readable: 12 000 of the original's functions, its globals,
  classes and structure fields now carry names (docs/re/NAMES.md); the docs and code comments show the names next to
  the addresses they cite.
- Known issues: the rope jump-off of the grapple-swing test does not yet end in the original's fatal fall (Lara's
  roped take-off is still missing, OU-GRP-006); the chapter 4 panther still charges from too far (OU-CMB-006); the
  poachers there don't fight the panther, walk too fast and fire a different pattern (OU-CMB-009 to 012).

## [0.62.2] - 2026-11-23

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: when a fall kills Lara, her body now goes limp at once with the death animation, as in the original (it
  waited for the animation to end, so the level reset first). Her joints knocking against their limits now play the
  original's impact sounds, louder and higher the faster the joint swings.
- Changed (chart traversal): ladders follow the original's timing. She holds at the original's height and distance
  (decoded, no longer fitted), climbs rung to rung without pauses, and the top exit lands on the last rung.
- Changed (chart traversal): dropping from a ledge into a hang below now blends onto the hang the way the original
  does; three of the bedroom drop recordings now match the original in full.
- Changed (chart traversal): free-climb handholds: the jump to a handhold must be clear, as in the original (the
  hold-up replay now follows the original's path), the jump when she lets go of a handhold matches the original's,
  and she turns onto a handhold's angle. Two free-climb reach replays still pick a different handhold.
- Changed (chart traversal): in the air, touching a wall or overhang keeps her speed instead of stopping her, and
  ground too steep to stand on is reported to the chart.
- Fixed (self-tests): seven later-chapter routes ran straight into walls, which now stop Lara in chart mode as in the
  original; they now turn before the wall. Chart mode passes 86 of 135 gameplay self-tests (79 in 0.62.1); the
  default controller passes 133 of 135, the same two as before.
- Known issues (chart traversal, off by default): of 0.62.1's nine regressed self-tests, two remain: running up the
  slope-slide face climbs too high (the original's slide speed control is not yet applied there), and the maproom
  rope step's expected rope length still needs the original's value. The ring-door roll under the beams needs a
  different input in chart mode.

## [0.62.1] - 2026-11-23

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: hand-set settings in config.json were overwritten. The game rewrote the file on every start without the
  traversal setting (resetting `"traversal": "chart"` to the default), and the launcher could write an old copy over
  it. Both now change only the settings you changed and keep everything else, including keys they don't know.
- Added (launcher): a Traversal choice on the Game tab (Default / Chart, experimental) and a Launch options box whose
  arguments are passed to the game on Play; the full command is shown in the status line and the game log.
- Fixed: Lara's arms twisted in mirrored animations (the left/right bone pairs now come from the model's own mirror
  table, as in the original). Chart mode mirrors her run, so this showed there most.
- Fixed (chart traversal): hurdles, steps and rubble dropped Lara far below the floor; hurdles now use the original's
  hurdle target. Steps that need the higher hurdle animation are climbed again (the jump target was invisible).
- Fixed: Lara's movement sounds (efforts, landings, falls) fired several times over, most of all in chart mode, and
  one tick late. They now fire once per animation pass on the original's tick, use "no surface" in the air, and use
  the worn outfit's own sound set and variants, matched against the original under Wine.
- Changed (chart traversal): many more moves follow the original: ledge classes and searches, free-climb holds and
  the climb-up clearance, beam walking and turning on the beam, wall jumps off chimney walls, and walls met head on.
  79 of 135 gameplay self-tests pass in chart mode; see Known issues.
- Known issues (chart traversal, off by default): 9 self-tests in later chapters regressed against 0.62.0 (interaction
  and route timeouts in ch04, ch09, ch10, ch11, ch13, ch16, ch20 and the slope slide); being fixed for 0.62.2. The
  default controller passes 133 of 135 (the same two as 0.62.0: gate-room roll timing, grapple-swing jump-off).

## [0.62.0] - 2026-11-22

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added (experimental, off by default): a new traversal controller that runs Lara's climbing and movement from the
  original game's own player state chart instead of our hand-written controller. Turn it on with `--traversal chart`
  or `"game": { "traversal": "chart" }` in `~/.config/openunderworld/config.json`. It is far from finished: ledge
  catches, hangs and pole grabs mostly work, ladders, beams and free climbing are rough, and 85 of 133 gameplay
  self-tests pass in this mode. Reports of what breaks are welcome.
- Changed: the movement stick now follows the original's input filter. Buttons act at once; an arrow key or a fast
  stick flick reaches Lara one frame later, as in tru.exe. Movement can feel a frame softer than in 0.61.
- Changed: after a spawn or load the camera starts as if it had already been idle for 7 seconds, as in the original.
- Changed: the camera on horizontal poles uses the pole's own camera settings from the level (a fixed distance of
  about 1738 units with a slight downward tilt).
- Fixed (chart traversal): streaming in a level section or a script switching collision no longer restarts the chart.
- Known issues: two self-tests fail with the default controller (the gate-room roll reaches the closing door one
  frame late; the grapple-swing jump-off lands differently), both from the new stick timing.

## [0.61.0] - 2026-11-22

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed (Enhanced preset): rain and snow now fall in the world instead of moving with the camera. Turning or moving
  the camera leaves the drops and flakes where they are. The Original preset keeps the original's camera-tied look.
- Changed (Enhanced preset): rain falls as short individual drops instead of long streaks, with a ring and droplets
  where each drop lands; roofs and overhangs keep it off.
- Added (Enhanced preset): snow builds up on open, upward-facing ground and objects while it snows, and melts away
  a few minutes after it stops. It never settles under roofs, in caves or on walls. Lara leaves a trodden trail in
  deep snow that fills in again.
- Added (Enhanced preset): snow collects on Lara's head, shoulders, arms and legs while she stands in the open.
  Walking slowly brushes it off; running, jumping, landing and climbing shed it in clumps that fall to the ground.
- Added: GRAPHICS > SNOW BUILD-UP turns the settling snow on or off (applies at once; on by default in Enhanced).
  Command line: `--snow-accumulation on|off`.
- Fixed: snowflakes in the thin-ice level drew as dark grey dots; they are white now.
- Changed: the rain and snow work runs on a background thread, so it costs the main thread well under 0.2 ms a frame
  (it was about 2.3 ms).

## [0.60.4] - 2026-11-21

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the rain and lightning of the prologue's mansion no longer follow Lara into every later chapter. As in the
  original, every level load now clears the weather.
- Changed: where a raindrop splashes, and the Enhanced preset's "under a roof" test, now use Jolt Physics ray
  queries against the level (the original's only geometry check in its weather; snow flakes never collide in the
  original either).
- Added: the original's scripted snowfall (a flake pool shared with the rain drops), ready for any level that turns
  it on; the shipped levels use placed snow emitters, which already match the original's counts, sizes and blending.

## [0.60.3] - 2026-11-21

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: the loading screen is animated as in the original: the emblem in the middle turns slowly clockwise, and
  the chapter title and story are written in letter by letter from left to right, each letter wiping in from its
  left edge (speeds measured from the Windows game). The screen now stays up until the whole text has appeared; press
  any key, mouse button or pad button to go on sooner. It then fades out over the game as the game fades in.

## [0.60.2] - 2026-11-21

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: the loading screen (New Game, PLAY GAME, LOAD GAME, the next chapter) now stays on screen and keeps
  drawing until the level has finished loading, as in the original, instead of freezing after one frame. The window
  stays responsive and can be closed while it loads. When the load is done the game fades in from black over a
  second, as the original does.

## [0.60.1] - 2026-11-20

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: chapter 2, no flat light band along the horizon where the sea meets the sky (Enhanced water): the sea's
  upturned far rim is laid flat, so the water runs out to the horizon under the distant islands.

## [0.60.0] - 2026-11-20

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: chapter 13, the statue head in the temple can be pulled off its pillar with the grapple rope wrapped round
  it (rope bends now pull objects as in the original); every chapter-blocking puzzle scenario now passes.
- Fixed: chapter 21, the running jump onto Natla's passing platforms works from the walkway's edge as in the original
  (jumps now aim at where a moving ledge will be).
- Fixed: a missed jump from a hang lands with the original's higher fall-damage heights.
- Fixed: respawning at an under-water checkpoint keeps Lara afloat where she was, instead of dropping her to the floor.
- Fixed: help on demand in the prologue gives the burning-manor hints instead of Croft Manor's.
- Fixed: a fire volume entered after an overlapping flinch volume burns again each time its sizzle ends, as in the
  original; scripted waits no longer drift (the jellyfish now stings exactly every 2 seconds).
- Fixed: rendering closer to the original: stronger bloom (it was up to half as strong), brown lit smoke instead of
  grey, two-sided transparent meshes drawn back then front, and terrain normal maps decoded correctly (cliffs and
  walls show their relief; the Original-preset sea breaks into waves instead of a mirror).

## [0.59.0] - 2026-11-20

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: chapter 4, the running jump from the column hall ledge now reaches perch 30 (jumps can target perches as in
  the original).
- Fixed: chapter 6, from the top valve wheel Lara reaches the bar by holding the direction (the lean carries on by
  itself as in the original), and dropping from the bar lands her on the beam below instead of sliding off it.
- Fixed: chapter 9, a grapple ring on a moving statue follows the statue, so the shaft descent plays as in the original.
- Fixed: chapter 10, throwing the grapple in mid-air keeps Lara's jump and takes up the slack rope, so the leap to the
  map room wall ring holds her above the pool.
- Fixed: chapter 17, Lara can pull up onto the hammer chamber block.
- Fixed: climbing out of the water onto a high ledge plays the original's three-part climb-out; the wall-hug
  climb-out added in 0.58.0 was removed (the original does not do it there).
- Fixed: a camera cut trigger no longer pops the camera in close and back out.
- Fixed: four Vulkan validation errors (water wave field, ambient occlusion filter feature, two synchronisation
  issues).
- New: a progress site (https://sergen213.github.io/openunderworld/) with badges and a chapter map in the README.

## [0.58.0] - 2026-11-20

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: swimming at the surface no longer tints the whole view blue-green as if under water; the tint now only
  appears when the camera looks steeply down into the water, as in the original.
- Fixed: swimming turns like the original: steady circles turn at the same rate both ways (within about 2 % of the
  original at the surface and under water), the stick is read against where the camera looks, and Lara's motion lags
  her heading by the original amount.
- Fixed: a pole fling now lands Lara on the ledge's edge instead of 79 units past it.
- Fixed: running off an edge with a ledge below, Lara carries on briefly over the drop before catching the ledge and
  is drawn back onto it smoothly, as in the original.
- New: Lara can climb out of the water straight into a wall hug on a narrow shelf (`swim_climbout_to_wallhug`).
- New: camera trigger volumes can cut the camera straight to its new angle and distance, and pull the view towards
  points of interest after a few seconds without camera input (focus points), as in the original.

## [0.57.1] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the dark round shape in the middle of the chapter 1 horizon is gone; the view no longer stopped short of the
  sea's sky dome.
- Fixed: the flat beige band between the sea and the horizon (with the atmosphere effect on) is gone.
- Fixed: at night, stars no longer shine through the islands, mountains and clouds painted on the horizon.
- Fixed: a sky from a previous level (for example chapter 2's islands) no longer carries over into the next level.

## [0.57.0] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the sky is back in the coastal Thailand, Mexico jungle, Jan Mayen and Croft Manor bedroom areas. The game's
  sky domes (clouds, distant islands and mountains on the horizon) were never drawn, leaving a dark grey sky; they now
  follow the camera as in the original, which switches the sky as Lara moves between areas.

## [0.56.2] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: at night, sun rays no longer shine down through the water. The light shafts and the shimmering light pattern
  on the seabed fade out with the sunset and return at sunrise; moonlight is too weak to make them.

## [0.56.1] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: with the night or day-night cycle time-of-day setting, the sea is now dark at night. Under water the haze,
  the sky seen through the surface, the sun shafts and the floating specks and bubbles were still lit like midday;
  they now follow the time of day (moonlight at night).

## [0.56.0] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: Lara no longer slips through walls and objects when she brushes another surface while moving. Walls block
  her from the side they face, and she is pushed back out every moment she ends up inside one, as in the original
  game (measured under Wine). Rolling under a low beam ends in a crouch instead of standing up inside it.
- Fixed: Lara stands where the original puts her when she uses a switch (measured under Wine).
- Added: walking or standing in fire, Lara flinches with her upper body, front, left or right, as in the original.
- Changed: camera zones can now tilt or turn the camera to a set angle, limit how far you can look around, and apply
  in the order Lara entered them, as in the original.
- Fixed: parts of puzzle machinery move with whatever they are attached to, and stay attached when that part is
  knocked loose; the prologue door's ring now falls with its door.
- Fixed: chapter 13's grapple ring above the temple's east ledge can be targeted.

## [0.55.0] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: camera zones in the levels now do everything the original game uses them for: they can switch to the
  level's own fixed camera setups, ease the camera with the original's springs, move the point the camera looks at,
  and turn off its wall probe. Zones on moving objects, such as the chapter 2 yacht, now travel with them. On the
  yacht deck the camera now looks level, as in the original.
- Changed: chapter 2 shark passes and circling now follow the original game's own combat timer, and a bite needs the
  shark as close as in the original. In deep water they bite about once a minute each.
- Fixed: level scripts can now work with positions and directions. Many scripts that used to stop part-way now run to
  the end (43 fewer stops across the game), and script variables start at their declared values as in the original.
  The prologue fire now works out which side of Lara it is on; Lara's matching flinch animation is not played yet.

## [0.54.0] - 2026-11-19

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: on the chapter 2 yacht the camera now sits at the original game's distance (948 instead of 1264 units) and
  height. Camera zones placed in the levels now set the camera distance and tilt, as in the original. This also
  changes the camera in the other places where the levels define such zones.
- Fixed: Lara no longer stumbles into a landing for a moment while the yacht deck drops under her.
- Fixed: the sharks in the chapter 2 bay leave Lara alone while she treads water at the surface, as in the original.
  Below their reach they circle and make passes at her about every 14 seconds instead of biting non-stop, and a bite
  costs what the game data says (200).
- Fixed: fire in the prologue burns Lara once when she walks in, as in the original, instead of draining health on
  every frame when the game runs without sound. Level scripts now keep the same timing with or without audio.
- Fixed: a crash when an area unloaded while one of its sounds was still fading out.
- Fixed: Lara is pushed out of a wall when she is placed inside one, for example after loading a save or at a
  checkpoint, instead of being stuck.
- Fixed: the log no longer warns about a missing "texture 2" for materials that read the screen.
- Added: docs/REFERENCE_LEVELS.md compares each chapter with the original game (generated by
  tools/re/ref_levels.py).

## [0.53.0] - 2026-11-18

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: with Enhanced water the open sea sat about 70 units too low. Its average level now matches the original
  game's (measured against tru.exe under Wine): Lara treads water at the right height, and the yachts ride where they
  should. The FFT swell keeps its look.
- Fixed: the camera now rides along with whatever Lara stands on, such as a heaving yacht deck, sinking pressure
  plates or moving platforms. It no longer stays put for a moment and then lags behind.
- Fixed: swimming turns the same way in both directions and is relative to the camera, as in the original. Releasing
  the stick no longer snaps her round, and her swimming direction trails her heading slightly, as in tru.exe. Starting
  and stopping at the surface follows the measured original curves.
- Fixed: chapter 9's shrine slabs fall away when you pull the statue, as fixed links between parts of puzzle objects
  are now simulated and released.
- Fixed: chapter 15's rune block in the pool room can be dragged out of its corner.
- Fixed: Lara grabs a moving ledge a little more forgivingly when she arrives fast, as in the original.
- Fixed: chapter 15's ballcourt exit switch stays locked until the key is in its keyhole, as in the original; switches
  that a level script locks or frees now obey it everywhere, not only the Arctic Sea wheels.
- Fixed: in chapter 12 the grapple lever at the trail start swings back when Lara lets go of the rope, so the gate
  closes again as the level intends; she stays on the rope as long as you hold Interact.
- Fixed: the chapter 9 map room's planes now really lock their mechanism, and the chapter 13 temple floor breaks when
  its script breaks it.
- Note: 0.52.0 already contained, without listing them, the script fix for Croft Manor's fire volumes (the burning
  rooms in the prologue now run their scripts fully) and several other level scripts that used to stop part-way
  (float properties on objects, "is this area loaded" checks, colour ramps on the ship), plus new self-tests of the
  engine, HUD, inventory, camera and save/load, ambient-occlusion and reference-image tests, and byte-exact round
  trips of all game archives, containers, textures and text.

## [0.52.0] - 2026-11-18

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: time of day for the outdoor levels: DEFAULT (the game's own lighting), DAY, NIGHT and a day-night CYCLE, in
  DISPLAY SETTINGS > WATER & SKY > TIME OF DAY (DAY LENGTH sets how many real minutes a cycle day lasts: 12, 24, 48 or
  96), in the launcher and as `--time-of-day default|day|night|cycle` / `--day-length MINUTES`. The sun travels a daily
  arc through each level's own sun direction, turns golden at sunrise and sunset, and at night the moon lights the level
  in cool moonlight and casts shadows; the sky gets stars and a moon disc when it is not raining or snowing. Ambient
  light, light maps, foliage, fog and the sky darken toward night while torches, lamps and the flashlight keep their
  strength. Works with both presets and both renderers, with TRU's shadows, our shadows and ray tracing. Croft Manor
  (the prologue and chapter 3), caves, tombs and ship interiors keep their own lighting. Switching in the menu applies
  at once, mid-game.
- Note: the Original preset does draw tru.exe's own sun shadows in OpenGL and Vulkan. On the chapter 2 yacht deck they
  are as faint as in the original game (checked against tru.exe under Wine: same shader inputs, same lights, same
  contrast), so they are easy to miss. The Enhanced preset's shadows are the stronger ones.

## [0.51.0] - 2026-11-16

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: CORTAO ambient occlusion (Daniel Isheden's screen-space ray-traced AO, MIT) in both Vulkan and OpenGL, on by
  default with the Enhanced preset. Corners, crevices, the feet of walls and the ground under Lara, enemies and objects
  get soft contact shading at full render resolution, so it stays sharp and never blocky, and it works without a ray
  tracing GPU. It only darkens ambient light, never the sun, lamps or the flashlight. Costs about 0.2-0.5 ms per frame.
- Changed: AMBIENT OCCLUSION moved to DISPLAY SETTINGS > QUALITY with the choices AUTO / OFF / CORTAO / RAY TRACED,
  plus a new AO QUALITY (LOW / MEDIUM / HIGH / ULTRA). Ray-traced AO is still available on ray tracing GPUs and now
  also darkens only ambient light instead of the whole image. Command line: `--ao off|cortao|rt` and
  `--ao-quality low|medium|high|ultra` replace `--rt-ao`; the launcher has the same two options. An old `rt_ao`
  setting in your config is ignored, so AO is on by default again.

## [0.50.1] - 2026-11-16

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the water barely reacted to Lara's dives and falls (Enhanced water). An entry now punches a crater about half
  a metre deep that collapses, throws the water back up about 20 cm a third of a second later and sends out rings up
  to 10 cm high that keep spreading for seconds (they were 2-4 cm, with no rebound). Lara swimming no longer acts as
  a wall in the middle of her own splash, the open crater shows as clear water instead of a white disk, and the
  finely detailed surface no longer flattens out 12 m from the camera. The splash spray still covers the very centre.

## [0.50.0] - 2026-11-16

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

Water simulation: the interactive waves now run on the GPU with real wave physics, splashes are a real particle fluid,
and Lara, the yacht and the sea now agree with each other and with the original game.

- Changed: Lara's ripples (Enhanced water) are a GPU wave simulation 40 m around her with real water-wave behaviour:
  long waves run ahead of short ripples, swimming leaves a V-shaped wake, waves reflect off walls and ride on the
  ocean swell. Dives, falls, shots, bodies and falling objects open a crater that collapses into rings, and white water
  forms where the water breaks or churns. Near the camera the water surface is now finely subdivided, so the craters,
  rings and wakes are real shape, and the short wind chop calms where the water is stirred, as behind a swimmer.
  About 0.5 ms per frame.
- Changed: splashes (Enhanced water) are a particle fluid (Position Based Fluids): a crown, droplets and, for fast
  entries, a central jet, scaled by how fast Lara hits the water; swan dives throw a thinner crown and a taller jet.
  The drops refract the scene and fall back into the water, where they make small rings. About 0.5-1.2 ms per frame
  while a splash is on screen. The game's own splash effect still adds its white water on top.
- Changed: foam, white water and whitecaps are white instead of taking the level's light colour (the Thailand sea's
  whitecaps were yellowish). The yellow-green seen around Lara in the Mediterranean is her wetsuit through the water.
- Fixed: jumping or falling into deep water took Lara far too deep before she shot back up. She now slows down as in
  the original game (measured under Wine: 12.5 % speed loss per frame, eased to treading depth 44 units under the
  waves), so a short drop ends treading at the surface.
- Fixed: a swan dive into water slammed Lara onto the surface. She now goes in head first and on into under-water
  swimming, as in the original; hitting a rock or the floor on the way in floats her up.
- Fixed: the yacht bounced. The sea waves were a quarter wave out of step with the original game (it uses sine waves,
  we used cosine), the yacht dropped onto the sea after loading a save without its physics state, it ignored the FFT
  ocean swell you see, and it was drawn without smoothing between game ticks. It now floats at rest from the first
  frame, rides the swell you see and rocks as in the original (up and down 231 vs 239 units on l1). With Enhanced water
  and the FFT ocean, the swell is also part of the water Lara swims in; boat decks stay dry while she stands on them.
- Changed: loose objects (crates, weights, debris) slow down as in the original game (its physics damping, 0.3/s).
- Fixed: under water, the surface outside the bright window to the sky was black (copied from the abyssal-garden demo).
  It now mirrors the water and the scene below, as real water does, with no hard horizon.
- Fixed: palm kelp under water rendered black: its model has no light-map coordinates, so it read the black padding
  of its light texture. It now gets the texture's average lighting. Other plants are unchanged.

## [0.49.2] - 2026-11-16

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: with AMD Anti-Lag on, the game crashed a few frames into a cutscene (the prologue corridor, the chapter 1
  yacht). Cutscenes and the loading screen showed frames without telling Anti-Lag a frame had started, which filled
  its 8-frame queue. Every frame shown now pairs its markers. Anti-Lag switches itself off while frame generation is on.

## [0.49.1] - 2026-11-15

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: Enhanced water's caustics on sea beds, rocks and pool floors are now formed the way real ones are: sunlight
  bent by the moving wavy surface gathers into a network of thin bright lines over dimmer cells. They replace the white
  sheet with dark blotches. Overall brightness is unchanged. They are soft right under the surface, sharpest a few
  metres down, and blur into even light from about 10 m (gone by 35 m and 100 m away). Shallow beds seen from above the
  water show the same lines through the waves. They cost about 0.07 ms per frame.
- Changed: rock faces turned away from the sun, and sea beds far away, keep their average sunlight under water instead
  of going dark.

## [0.49.0] - 2026-11-15

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

Enhanced water under water is now a 1:1 copy of Noniv's abyssal-garden (MIT): its own formulas and constants for the
water, light, caustics, shafts, particles and final image. Original water is unchanged.

- Changed: new caustics on everything under water: the demo's animated caustic pattern, sharp near the surface, fading
  to an even glow 35-100 m away. The old caustics looked like crumpled foil. Seen from above the water the same
  pattern lies on shallow sunlit beds, faint under the level's own water colour.
- Changed: under-water objects are lit like the demo's: sunlight falls off with depth, red goes first, with sky light
  from above and blue-green light on walls. The water is the demo's clear cyan-blue in every level: neither each
  level's own water tint nor the water colour presets apply under water any more (they still colour the water seen
  from above).
- Changed: the sun shafts are the demo's: half-resolution god rays with its moving streak pattern, blocked by
  geometry, added after the glow as in the demo.
- Changed: the surface seen from below is the demo's: a bright rippling window to the sky with the sun's glint, and
  dark water outside it that fades into the blue with distance. The yacht, the shore and anything above the water
  still show through the window.
- Changed: marine snow and bubbles are the demo's: 9000 small twinkling specks around you (no more bright cyan blobs
  near the camera), and round rimmed breath bubbles that sway as they rise.
- Changed: under water the picture goes through the demo's own glow, exposure (slightly brighter deeper down),
  vignette, tone curve and contrast instead of the game's tone map.
  The game's own under-water blur, bloom and light rays no longer stack on top, so the water is clear and contrasty
  instead of hazy, and the sun shafts are shadowed along the sun's under-water angle (the yacht cuts dark gaps).
- Changed: below 20 m the light fades more slowly than in the demo (whose floor is at most 56 m), so the Mediterranean
  sea bed at 139 m stays readable in teal instead of turning black.
- Fixed: diving deep in the Mediterranean (and any sea built from stacked water areas), below about 30 m the scene
  lost all its water look and became bright and unlit. The water now stays dark, blue and fogged all the way down,
  in Original and Enhanced water, as in the original game.
- Fixed: a smoke puff high above the sea showed as a pale disc on the surface when looking up from under water. Effects
  above the water are still seen through the bright window (splashes, fire within 60 m).
- Fixed: the yachts in chapters 1 and 2 floated in the air above the sea. They now float in the water as in the
  original: they rise and fall, roll and pitch on the waves, settle on a heading, and Lara rides the moving deck
  (the air tank on the chapter-1 stern rides along). Measured in the original under Wine.

## [0.48.0] - 2026-11-15

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

A new under-water look for Enhanced water, after the techniques of Noniv's abyssal-garden (MIT). Original water is
unchanged.

- Changed: the water now fogs like real sea water: it darkens and turns bluer with depth, distant shapes fade into
  it, and looking up is brighter than looking down. Each level keeps its own water colour, and the water colour
  presets still apply. Rocks and walls under water lose their red and get dimmer the deeper they are.
- Changed: new sun shafts: soft god rays fan down from the surface, move with the waves and the caustics on the
  sea floor, and are blocked by rocks and boats.
- Added: drifting specks in the water (marine snow), lit by the sun and darkened in shadow, giving a sense of depth.
- Added: Lara breathes out bubbles while her head is under water; the game's own bubble effects are drawn as round
  bubbles with bright rims and highlights.
- Changed: looking up from under water shows a bright, rippling window to the sky with the sun's glint, surrounded
  by a mirror of the water's own colour.
- Added: a soft glow, vignette and contrast curve while under water.
- Fixed: with Vulkan, the water surface was not drawn at all when seen from below.

## [0.47.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: the Arctic sea's drawbridge wheel is locked until the puzzle frees it; a try rattles the chains and the
  bridge stays up, as in the original.
- Added: key items (the Xibalba key, the mask, the headdress, the trap house keys, the gems) are stowed when Lara
  picks them up and travel with her from level to level, as in the original; the Xibalba key can be taken to the
  keyhole in the ball court's entrance room and set in. Saves keep them.
- Added: the motorcycle follows Lara: the scripts of the later Xibalba levels find it again, and the trap rooms
  place it on its marker when she arrives.
- Added: push blocks slide on the physics scene and move at the speed measured in the original (they speed up
  over the first second instead of moving at once at a fixed speed); Thor's heavy mechanisms use the same rule.
- Added: the eitr in the Norse underworld kills, as in the original (the pit below the Yggdrasil hall's slide).
- Added: rune symbols and wall switches are used through their own use areas, so Lara has to stand in front of
  them; the Helheim entrance's rune symbols can now be used.
- Changed: a jump off a slope launches as the original's slope jump does; the Yggdrasil hall's slide jump now
  clears the pit.
- Fixed: the tower's base cog wheel in Valgrind stopped turning short of its solved position.
- Added: the map room's cutscene hands the left gauntlet over when it plays, and the map room's hub turns when
  its panel is pushed sideways with the gauntlet.
- Added: from a hang, a jump up now takes free-climb holds above the ledge (the ship's second shaft).
- Added: Natla can be hit. Mjolnir's bolts reach her script, which counts them (three end the lower ring's
  phase); the floating stones of the final arena ride round on their orbits instead of snapping back.
- Changed: Lara lets go of the grapple rope when she ends up in deep water.
- Changed: enemies' ground blows only land when Lara is within their reach in height (they hit her on ledges
  above them before).
- Changed: some level surfaces that are collision only for enemies or the camera no longer stop Lara, as in the
  original (for example the crusher house doorway in Xibalba could not be entered).
- Fixed: the prologue's doors. The bedroom door pulled off by the grapple is thrown clear of its frame, and the
  hall door blown off by the explosion no longer sometimes lands on the ledge Lara has to climb; the way from the
  bedroom into the burning hall and on to the main hall can be walked.
- Fixed: a level start on the lower ring of the final arena killed Lara (she rode the pool's surface down as it
  dropped away); a swimmer whose water drops away now falls.
- Fixed: jumping onto or off a pillar inside a narrow shaft could start inside the wall; Lara could attach to a
  pillar through a floor.
- Fixed: Lara riding a door or platform could play the wrong animation (the sinking ship's hall door).
- Fixed: a motorcycle placed by a level's script stood in the air next to its marker; the temple reveal in the
  jungle now sets Lara down from the bike she rides.
- For testers: chapter walkthrough scenarios now exist for sections 1 to 20, played by input (see
  docs/SELFTEST.md). No section plays from start to end yet; docs/GAMEPLAY_DEVELOPMENT_REPORT.md lists what stops
  each one. Known regression: the exit switch of the ball court's entrance room opens the way without the key
  (the original locks it until the key is in). The autopilot can swim to a point and ride with a capped brake
  steer.

## [0.46.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: slopes follow the original's rule, measured in the original. What decides is the face's own marking,
  not one angle: marked slide faces between 28 and 52 degrees are slid down (they cannot be walked up), unmarked
  faces are stood on up to 52 degrees, anything steeper is fallen along. Slides run at the original's speed, end
  in a stumble on the ground or a ledge catch at an edge. Some slopes that could be stood on before now slide (for
  example before the eitr pit in the Yggdrasil hall), and some rubble that slid can now be walked.
- Changed: jumps take off when the original's do. A standing jump leaves the ground a third of a second after the
  press, a jump with the stick held takes a short run-up first (and lands where the original's lands), a running
  jump is nearly immediate. Runs start a touch later, as in the original. Pole-to-pole and replay timings moved
  with it.
- Changed: chimney jumps rise by the original's amount per rebound (about 360 units, was 435) and Lara stays on the
  wall for the original's time; a press while she is still being drawn onto the wall does nothing.
- Added: Thor's free-standing pillars. The manor pillar (right gauntlet) and the Xibalba pool pillar (belt) slide
  in any direction when pushed or pulled; the pool pillar drops into its hollow. The Valgrind gate opens once the
  four cog wheels are solved and then slides with the gauntlets.
- Added: Lara's limb locks as in the original: her hands close on the ledge line while she hangs, her feet settle
  on moving platforms and plates, her head follows the enemy she targets, and with two targets the left arm aims
  at the second. (The original has no foot placement on ordinary slopes or stairs, so neither have we.)
- Fixed: fire and trigger volumes of three cutscene areas reached into unrelated levels and hurt Lara there (300
  health per visit on a platform in the kraken's entrance).
- Fixed: after loading a save, moving scenery could jump for one tick in rooms with Thor's pillars.
- For testers: the first chapter walkthrough scenarios (`ch01_*`, `ch02_*`, `ch03_*`: eight legs of the prologue
  and the Mediterranean played by input), plus `slide`, `jump_timing`, `gauntlet_pillar`, `ik_pose`, `ik_feet`.
  Legs that cannot be played yet are kept under `tests/selftests/known_gaps` with the reason noted (two prologue
  legs today: the ring door's leaf and the blown hall door can stay standing in their frames).

## [0.45.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Changed: dying restores the last checkpoint as the original does. The world goes back to how it was when the
  checkpoint was reached (doors, puzzles, enemies, pickups, ammunition, water levels, music); Lara stands on the
  checkpoint at full health with empty hands. Before, only Lara was moved back and the world stayed as it was.
  Checkpoints are also taken at a level's start and when a treasure or relic is collected. Save games carry the
  checkpoint (older saves still load).
- Added: weapon choice when revisiting a location from the PDA (a WEAPONS page), and the levels start with the
  original's loadout (full ammunition; the prologue's second weapon is the shotgun).
- Added: Player Tailoring. The original's four settings (enemy health, ammunition, damage to Lara, saving grabs)
  work from the options scripts and from the config key `game.tailoring`; the defaults are the original's.
- Added: traps hurt. Spear and blade rows, rollers, flame jets, crushers, the weights' under-plates and the other
  damaging parts of trap objects now hit Lara with the original's amounts when she touches them (solid ones only
  while they move), with the half-second of grace between hits, and the trap scripts' sounds and follow-ups run.
- Added: ledges, poles, ladders and handholds on moving objects move with them. Lara rides the thing she hangs on
  (the Valgrind cog wheel's rim, sliding chains, the final tower's turning handholds), a jump or drop takes the
  carrier's speed along, and a save made while riding restores her grip.
- Added: Natla's fireballs. In the final fight she throws them at where Lara stands (no homing): the blast hurts
  and throws Lara off her feet, the slow charged ball kills on a direct hit, and the patches she sets alight burn.
  Every explosion now knocks Lara down when it is close enough. The arena's pool no longer floods the lower ring.
  The fight is not yet playable to the end by hand: Natla cannot be hit and the way down to the lower ring is
  missing.
- Changed: the motorcycle follows measurements of the original. Vehicle Brake is on Jump (Space) and the made-up
  hop is gone; revving against the brake and letting go launches the bike; holding the brake at a standstill
  engages reverse; acceleration from a standing start matches. Still open: brake strength, slopes, coasting.
- Fixed: scripts that poll for a long time (kill volumes, timers) stopped after about a minute and a half.
- Fixed: loading a save into a running game could crash in rooms with hinged doors or levers.
- For testers: self-test scenarios `checkpoint_respawn`, `hazards`, `moving_markup`, `natla_fight`, `bike_ride`.

## [0.44.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: Thor's gauntlets and belt work as in the original. The heavy stone slide doors and rubble blocks can only
  be moved while Lara carries the piece of Thor's gear each one asks for: stand at the handle, hold Interact and
  push, pull or sidestep with the stick. Without the gear nothing happens. (Before, any such object slid when she
  merely stood next to it.) The free-standing pillars, which slide in two directions, are not movable yet.
- Added: breakable scenery: floors that give way under Lara and props that break, and explosive fuel tanks: two
  pistol hits set one off, the blast hurts Lara and enemies nearby and sets off the next tank.
- Fixed: the prologue's burning floor collapses under Lara and the door ahead is blown off; the ring door is
  pulled off its slide with the grapple (hold Interact). Known issue: the freed door leaf stays standing in its
  doorway.
- Fixed: ladders stood turned a quarter turn in their walls in every level; they now face the right way, so the
  ladders of the sinking ship and the Arctic sea can be climbed where they are drawn.
- Fixed: one-way trigger planes fired from the wrong side. Pits and falls that should kill now do, and several
  scripted events start where the original starts them.
- Changed: landings follow the original. By the height of the fall Lara lands, stumbles or lands hard; pressing
  Crouch as she lands (a fresh press, with the stick forward) rolls out of it, holding Crouch crouches out of the
  landing, and Jump or a roll can cut the landing short.
- Changed: jumps follow the original's air control: pulling the stick back during a jump shortens it (down to 40 %
  of its length); nothing else steers a jump, holding Jump does not make it higher, and a jump from a sprint is the
  running jump.
- Changed: ledges. Tap Jump while hanging and Lara pulls up when you let go; hold it with the stick neutral for the
  handstand; with the stick up she pulls up at once. Interact while shimmying moves her hand over hand faster, and
  on a ladder (with Up) she climbs four rungs at a time.
- Changed: running and sprinting turn at the original's rates, and letting go of the stick early in a run stops
  Lara on the spot; the sliding stop only comes after she has been running for half a second.
- Fixed: a standing jump next to a wall no longer starts a chimney jump (the original needs a jump toward the
  wall), and a jump started right at the wall now does.
- Documented: docs/REFERENCE_COMPARISON.md compares each mechanic with the original (161 rows: the original's
  numbers and their source, ours, the difference). 58 rows rest on live measurements of the original; the rows
  still unmeasured and the differences still to fix are listed there.
- For testers: 6 more self-test scenarios (Thor's gear, the ring door, jump brake, fast ladder, chimney floor
  jumps, landings).

## [0.43.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: close combat. Interact next to an enemy kicks (low, middle or high by the enemy's height; a moving kick
  out of a run or a sprint), Interact over a downed thrall finishes it, and Jump with Forward while running at an
  enemy in a fight vaults over it. Kicks break treasure urns. Explosions now knock Lara off her feet and she gets
  up again.
- Changed: carried objects use the original's keys. Interact picks up, inserts or swings; Crouch puts the object
  down; Grenade throws it. Carrying a stone weight or a power gem slows her to a heavy walk, the object collides
  with walls instead of passing through them, and a thrown weight flies, lands and can press a plate.
- Changed: the Mediterranean puzzles work as in the original. Pressure plates need the right weight (one stone
  block is not enough for the tomb plates, two are; Lara alone presses the pad), the tomb gate needs both blocks on
  the far plate and a grapple pull from the pad, the sea-floor eye door takes its pieces one at a time, and grapple
  pulls move the real hinged object (the gate, the kraken gear and pillar) while Interact is held.
- Changed: grapple controls follow the original. Standing roped, Lara walks freely and Jump leaps into the gap
  keeping the rope; hanging, hold Interact with Forward / Back to climb or descend the rope and Left / Right to turn;
  Forward builds the swing on every pass (no timing needed); Jump leaps off, on a wall to the side the stick points
  or back off it. The prologue's swing across the burning staircase works.
- Added: saving grab as in the original. A catch after a long drop leaves Lara hanging by one hand; press Interact
  within about a second and a half to recover, or she falls. Short drops catch firmly. It no longer depends on fall
  speed, and Jump no longer recovers.
- Added: safety drop. Walking or running off an edge that has a ledge, Lara turns and catches it by herself.
- Fixed: dropping from a pole over uneven ground no longer left her sliding against the pole.
- Fixed: Natla's buttress mounts are used from the place the original marks (the far end of each trunk).
- For testers: 7 more self-test scenarios (close combat, urn kick, carry and throw, saving grab, safety drop, pole
  drop, the prologue swing); the grapple swing, rappel and wall run scenarios use the original's inputs.
- Documented: the evaluation of Jolt's character controller for Lara's movement (docs/formats/PHYSICS.md
  "Character controller"). Measured against the original on stairs, step heights, slopes, replays and saves, Lara's
  own mover stays: it matches the original's traces and the Jolt controller did not.

## [0.42.0] - 2026-11-10

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: chimney jumps. Jump at a wall in a narrow shaft and Lara plants her feet on it; press Jump again within
  about half a second and she turns and kicks off to the opposite wall, gaining height each time, up to five times in
  a row, and grabs the ledge at the top. Without the second press she lets go and falls. Try the stone columns in the
  Thailand jungle hub or the Jan Mayen halls. Walls the original marks as unusable refuse the move.
- Added: every treasure of the original is in the game: 179 treasures and 6 relics (before, only the 78 lying in the
  open). The 101 others are inside treasure urns: shoot an urn open and the treasure is left standing where it was.
  The PDA's AREA INFO totals are now the original's (26 / 30 / 13 / 50 / 30 / 0 / 30 by area).
- Added: relics make Lara stronger, as in the original. Each one raises her maximum health by a sixth of the starting
  bar (all six double it) and heals her.
- Added: manual aim (Z, or click the right stick). The camera moves over her shoulder and shots go where the reticle
  points, also at things the target lock never picks. The kraken can now be killed the original way: raise the spiked
  platform, then shoot the two chain links with manual aim.
- Changed: adrenaline works as in the original. With a full meter, the Grapple button next to a locked enemy starts
  the head shot move; Manual Aim during a fight spends the meter on slow motion (Lara slows down with the world).
  With two enemies in front of her, each pistol takes its own target. Lara can fire her pistols or the Uzis with one
  hand while hanging from a ledge, climbing, on a ladder, a pole or a pillar.
- Added: scripted slow motion ("situational adrenaline") runs where the levels ask for it, for example when the
  kraken's tentacle strikes.
- Added: swimming moves. Hold target lock and press Crouch or Jump under water for an evasive dodge (the stick picks
  the direction). Press Crouch during a forward jump for a swan dive: into deep water she enters unhurt, on land she
  rolls out of it. At a pool's edge she now climbs out by herself when you keep swimming into it. Under water she
  swims where the camera looks.
- Changed: with the diving gear (the wetsuit levels) Lara never runs out of air and the breath meter stays hidden.
  Without it the meter takes the place of the adrenaline meter under water, and sprint-swimming uses air half again
  as fast. Every weapon can be drawn and fired while swimming.
- Added: jellyfish sting (the Mediterranean sea floor): each touch costs health and they cannot be killed.
- Changed: health packs follow the original's rules: a pack is left lying when the pack bag is full, and each new
  area starts without the packs of the last one.
- Changed: the Change Target key is gone from the default bindings; the PC original has none (its key is Manual Aim).
- For testers: `ou-game --self-test FILE.json` plays a scripted scenario in the real game and reports what actually
  happened (positions, speeds, jump heights, states, animations) as JSON; 25 scenarios ship in `tests/selftests`.
  New documents: the chapter-by-chapter gameplay matrix for all 21 sections of the campaign and the gameplay audit.

## [0.41.0] - 2026-11-09

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: music tracks crossfade as in the original. The game's music has separate slots, each fading on its own, so
  a new area's track fades in while the old one fades out (for example the Mexico pool into the Ragnarok staircase:
  3 s out, 2 s in) instead of cutting over. Asking for the track that is already playing no longer restarts it, the
  music keeps its place in the piece across loops, and saves bring back every playing track.
- Added: Lara can lose her balance on balance beams. Holding the direction off the beam for a few seconds makes her
  wobble (about-to-fall); push towards the beam, or briefly the other way, to recover. If she goes, she falls to the
  side she leans and grabs a ledge beside the beam if there is one (the Croft Manor chapel scaffold, the Mexico
  temple beam), otherwise she drops.
- Added: wall hugging along narrow shelves now goes round corners, inside and outside, with the original animations.
  Jump with a direction held to leap forward or sideways to a ledge in reach; jump with no direction to twist round
  onto a ledge above you, or somersault and land back on the shelf if there is none. Over water, the drop button lets
  her fall into it.
- Added: the camera swings back behind Lara like the original's. Five seconds after you last moved the camera
  yourself it starts turning back behind her while she runs or swims across the view (never while she stands still or
  heads straight away), and on ledges and climbing walls it slowly leads the way she shimmies. On ladders it tilts up
  while she climbs up and down while she climbs down. Speeds and delays are the original's (checked side by side under
  Wine). Recenter Camera still snaps it behind her at once.
- Fixed: swimming in circles at the surface tipped the camera until it looked straight down into the water. Lara now
  turns and carries her speed through turns like the original (measured under Wine), and the camera levels out to
  the horizon as the original's does.

## [0.40.1] - 2026-11-08

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: the Enhanced FFT ocean looked low resolution. Near the camera the finest ripples were magnified blobs and
  beyond ~25 m the sea turned smooth. The waves are now filtered properly with distance (mipmaps, anisotropic), the
  finer ripple layers of NeuralSpecOcean are added near the camera. Whitecaps are no longer big flat white plates:
  they are sparse, broken-up flecks along the small wave folds with crisp edges, thinner as they age, and lit by the
  sun. Vulkan and OpenGL, both water detail settings; applies live. Costs about 0.25 ms more GPU time at 1080p.
- Fixed: black, sharp cliff-texture patches on the sea with ray-traced reflections (Enhanced water). Reflections on rough
  water are now soft and wave-smeared, fade at the screen edge and with distance like the non-RT water, and surfaces
  reflected from off screen no longer mirror near black.

## [0.40.0] - 2026-11-08

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

New Enhanced-water and image features adapted from NeuralSpecOcean by Sheng Choi (MIT); Original water is unchanged.

- Added: water colour per chapter (Enhanced water). Each chapter gets its own water type: clear at Croft Manor,
  deep cobalt in the Mediterranean and Andaman seas, a clear coral lagoon in Coastal Thailand (now clearer than
  before, as in the original), jade in the Mexican cenotes and cold slate at Jan Mayen and in the Arctic. The colour
  follows the chapter live. Settings: WATER & SKY > WATER COLOUR, `--water-color auto|original|clear|emerald|
  coral_lagoon|pelagic_cobalt|mineral_jade|subpolar_slate`, launcher, config `water_color`.
- Added: chromatic caustics. Each colour focuses at its own depth, using water's real refractive index per colour,
  and deep caustics fade to blue-green. The sun shafts under water match them.
- Added: optional AgX tone mapping with Oklab gamut compression (softer highlights, deeper shadows). Settings:
  QUALITY > TONE MAPPING, `--tonemap original|agx`, launcher, config `tonemap`. Off by default; the default image is
  unchanged.
- Added: FFT ocean on the open seas (Enhanced water; Mediterranean, Andaman and Arctic seas): three wave bands
  (240 m swell, 28 m waves, 11 m chop) computed on the GPU every frame, with whitecaps where crests fold over. The
  caustics follow the same surface. Gameplay still uses the original's waves (swimming, the yacht). Settings: WATER
  & SKY > OCEAN WAVES, `--ocean fft|procedural`, config `ocean`. Costs about 0.02 ms per frame.

## [0.39.1] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: climbing up from a hang onto a narrow beam (such as the Croft Manor chapel scaffold) dropped Lara off the far
  side. She now climbs onto the beam and balances on it, as in the original. Climbing up from a hang follows the
  original's room check: where there is only crouching room she climbs up crouching, onto a narrow shelf she goes to
  the wall hug, and where there is nothing to stand on she stays hanging.
- Fixed: grapple targets are hidden only by the walls and objects that hide them in the original, and their range is
  measured from the grapple on Lara's hip, as in the original.
- Note: Q is both Grapple and Recenter Camera in the original too; a press recenters only when no grapple target is
  in reach. The Croft Manor chapel ring is reached from the top of the column by the stone angel, during the timed run
  to the doors (not from the chapel floor). The game log now records every grapple press and why nothing was thrown.

## [0.39.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: Lara can climb onto push blocks and other objects that carry ledges in the original (block tops, breakable
  ledges, cog rings, poles on objects), and those ledges move with the object. In the Mexico ballcourt this opens the
  way: push the block under the inserted pole, climb onto it, jump to the pole and hang, and the door rises.
- Added: panthers and tigers follow you across gaps and drops, jumping down, up or across the level's jump links with
  their own animations. Soldiers still go round.
- Added: more automated tests run the real game through puzzles and check what the puzzle does next (trap-room seal,
  puzzle-room elevator, Valgrind cog wheel, Baldr's tomb plates and gate, the ballcourt pole lever and door, a calendar
  push handle). New `ou-game --report-objects` option prints chosen objects' state at exit.
- Fixed: grapple targets use their own throw range and rope length from the level data, as in the original (for
  example the Croft Manor hall ring is shorter, the Mexico temple post longer). The Croft Manor chapel ring is thrown
  at from the top of the column by the stone angel, as in the original.
- Checked against the original: an inserted pole sits exactly on its socket's attach point.

## [0.38.1] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: jumping from the top of a pillar (a perch, such as the one in the Croft Manor caverns) was far too short and
  dropped Lara to the floor. It now uses the original's speeds and carries her about 4 m across, onto the next floor
  or ledge; jumping with no direction held goes straight up and lands back on the perch.
- Fixed: with GAME OPTIONS > HELPER BUTTONS on, the grapple button (Q, or pad X) is shown above a grapple target in range.
- Fixed: Q is both Grapple and Recenter Camera, as in the original, but a press that throws or releases the grapple no
  longer also swings the camera round.
- Fixed: the F1 overlay's help line shows your actual key bindings.

## [0.38.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: running jumps reach ledges exactly as far as in the original (measured: caught from up to 4.4 m away). Close
  ledges are reached with a quick straight leap, farther ones with an arc onto the ledge, as the original does.
- Fixed: jumping up from the top hold of a climbing wall onto the ledge above uses the original's quick straight leap.
- Fixed: doors, gates, elevators and drawbridges move by their own animations, as in the original. The chapel shadow
  door opens by its two halves sinking into the floor instead of the whole frame sliding. Every moving part has its
  own collision, so lowered ramps and bridges can be walked on.
- Added: objects can switch to another model when their state changes (the ship's break pipes become broken,
  steaming pipes), and every animated part of an object fires its own sound and particle events.
- Added: `ou-game --no-cinematics` skips showing cutscenes while keeping their effects (Lara's placement, events, level
  changes). New automated tests run the real game through four pick-up/insert puzzles (trap-room throne, Valaskjalf
  pole lever, puzzle-room pole, Valgrind cog wheel).

## [0.37.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: puzzle machinery animates like the original: the chapel shadow pillars rise and turn, the Kraken room's gears
  and sun-sphere platform play their idle motions, and other multi-part objects (calendar clamps, light beams, naga
  statue pieces) play their own animations instead of standing frozen. The empty throne visibly sinks under the
  scepter weight. Saves remember which animation each part was playing.
- Added: the Mexican calendar push handles work: grab one and push or pull to turn the calendar ring, let go to lock it.
- Fixed: where Lara can pick up, insert and take out objects now matches the original (measured from the original
  game), and when several are in reach she uses the one she faces and is closest to.
- Fixed: jumps from a hanging ledge, a ladder and a free-climb hold pick their target with the original's own catch
  rules: a side jump from a ledge only reaches ledges at least 2 m away, back and side jumps no longer catch the edge
  of a waist-to-chest-high block, and no jump grabs a ledge more than 5.7 m below her.

## [0.36.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: Shiva's arms, the Mexican calendars, the empty throne, the Valgrind cog wheel, the Thor statue arms and the
  Arctic Sea gem holes take their gems, masks, weight and gears and react as in the original. The scepter weight
  presses the empty throne down, and the Valgrind cog wheel's mechanism now works at all (it was ignored before).
- Added: Lara can pick up, carry and insert items while swimming (Arctic Sea gears and gems).
- Fixed: standing jumps reach high ledges exactly as far as in the original (about 1.5 m out for ledges up to about
  3.2 m above her, only close in for higher ones), using the original's own ledge tests.
- Fixed: the Mexico ballcourt pole lever lifts its door straight up, twice as far as Lara pulls the lever down, as in
  the original.
- Fixed: horizontal poles show their bar again, and other multi-part objects (Kraken-room gears and sun-sphere
  platform, puzzle-room scales, calendars, chapel pillars) draw all their parts as in the original; the shrine-room
  naga statue no longer shows an extra model the original never draws.

## [0.35.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: doors, gates, levers, cog wheels and press plates make their sounds while they move, with a clunk when they
  hit their stop, from each object's own sound as in the original. They are silent at rest.
- Fixed: scripted sounds the original waits on now hold their script until they finish, so sequences such as the
  Valaskjalf and trap-room sounds play in order and at the right moment.
- Added: poles, keys and gems can be taken back out of their holes and holders, and every pole hole, keyhole and gem
  holder that uses an animation graph now accepts what the original accepts, and only that. Ones that start filled
  (Thailand puzzle room, Croft Manor chapel, Mexico temple, Norse gems) start with their piece in place; pulling the
  puzzle-room pole out runs its elevator.
- Changed: the Mexico ballcourt pole lever needs its pole: insert it and hang on it to open the door, as in the
  original (a plain use no longer opens it).
- Fixed: jumps find ledges with the original game's own hit test and no longer grab a ledge from behind its wall.
- Added: Lara jumps straight up onto high ledges just in front of her (up to about 3.2 m above her feet) with a quick
  direct leap, as in the original. A ladder side jump onto a balance beam lands on the beam.

## [0.34.0] - 2026-11-07

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Added: Lara can jump left or right off a ladder, or jump back from it, onto nearby ledges, ladders and balance
  beams. Holding the stick sideways on a ladder makes her lean ready to jump, or reach across to a ladder right
  beside her. At the bottom of a ladder over a drop she leans back instead of stepping off into thin air.
- Added: hanging from a ledge, Lara shimmies round inside and outside corners, and can lean up or back at a corner.
- Fixed: the grapple handles on walls (Coastal Thailand and the Norse areas) are now visible, hang down as in the
  original and swing toward Lara on the rope. They are swing and wall-run points again, not things to pull. Some
  grapple points switch on and off as Lara moves around, as in the original (the shiva arms wait for their puzzle step).
- Fixed: at the end of a level, the previous level's sounds, echo and music no longer carry over into the next chapter.
- Fixed: loading a save (Continue, Load, quick load) brings back the level's music and room echo, instead of silence
  in places like the Southern Mexico jungle start. Saves made before this version still load.
- Fixed: in Valaskjalf, freeing the jammed gear now starts the last two chains, so the detach spots near them work.
- Added: Lara can carry a pole to a pole-hole lever and push it into the hole; hanging on the inserted pole pulls the
  lever down. In Valaskjalf's entrance this opens the hidden reward door.

## [0.33.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: jumps from a pole (the swing fling and the jumps from the pole's top) now reach a ledge or the next platform
  ahead, not only another pole. As in the original (measured under Wine in l3_main_hall), she lands on a platform
  edge or catches the ledge.
- Fixed: running and standing jumps toward a ledge on a higher platform are now aimed onto it, the way the
  original's jump queries aim them, so she catches it instead of falling short.
- Added: jumping up from a ladder. On the top rungs, stick up makes her lean; jump then leaps onto the floor above,
  or up to a ledge over the ladder.
- Added: on a free-climb rock, jumping up or sideways can now reach a ledge as well as a hold. Holding the stick
  makes her lean toward the jump first; the old automatic top-out is gone, so press jump.
- Added: when hanging from a ledge, holding the stick up, back or sideways makes her lean before the jump, as in the
  original.

## [0.32.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: jumps from a ledge hang now match the original (back and side leaps play their take-off first, with the
  original's arcs; ledge-to-ledge jumps use the original's launch speeds and land on the target).
- Fixed: pole and pillar climbing measured against the original: higher, delayed pole flings, faster catches and
  turns, straight-line jumps onto poles, pillar controls relative to the screen, pillar climb / slide / round speeds,
  pillar jumps in every direction. New: standing on top of a pole, with jumps off it.
- Fixed: turning the camera no longer gets stuck against objects (it goes round them as in the original).
- Fixed: ray-traced ambient occlusion and bounce light flickered and popped in and out; much steadier now.
- Fixed: underwater bubble effects appeared when firing guns out of water.
- Fixed: enemies that the original only brings in during an encounter (for example the ballcourt panthers and
  poachers) were already standing there when the level loaded.
- Cutscenes: all 53 checked to the end; removed stray grey planes and white placeholder boxes, a wrong model in the
  kraken's death, a stray T-posed figure in 275, and effects (fire, smoke) now keep running during cutscenes.
- Models switch between their detail levels by distance as in the original (enemies drew all three at once), also in
  the ray-traced scene.
- Built as C++23 with link-time optimisation. The AppImage now needs glibc 2.38 and GCC 14's libstdc++ (Ubuntu
  24.04, Debian 13, Fedora 40 or newer).

## [0.31.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New traversal moves from the original: hanging along poles hand over hand with turns, the proper stops when letting
  go mid-swing, ladders climbed rung by rung, pillar tops and perch turning, and the wall hug along narrow ledges.
- New: controller vibration and camera shake from the game's own rumble and shake data (GAME OPTIONS > GAMEPAD
  CONFIGURATION > VIBRATION, or the launcher).
- New: CONTROL CONFIGURATION and GAMEPAD CONFIGURATION screens in GAME OPTIONS; sticks, pause and menu keys can be
  rebound; Steam Deck back paddles can be bound; gamepads can be plugged in and swapped while playing.
- Progression: triggers now react to other objects, not only Lara, and the Valaskjalf falling bridge works; the blue
  goo in the pool room is deadly as in the original.
- Launcher: every page tested and several fixes (safer save restore, export location, no double updates); updates
  download to disk and resume after a dropped connection.
- The AppImage now runs on older distributions (glibc 2.38+: Ubuntu 24.04, Debian 13, Fedora 39 and newer).
- Fixed: the Vulkan renderer crashed on software Vulkan (lavapipe) and could on some APUs / Resizable BAR setups.

## [0.30.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Original preset closer still to the original: fog, ambient light, shadow distances and draw distance now blend
  between neighbouring areas as you move; the distant sky scenery follows the camera as in the original; the original's
  rain (stopping under roofs, with splashes and lightning) is back in the jungle. Fixed: rain and lightning from a
  cutscene area were running on every level, making snowy and other areas far too bright.
- Combat uses the game's own numbers: fire rates from the weapons' animations (the uzi fires faster), the speargun
  and tranquilizer fire real projectiles (spears hit harder under water), adrenaline mode (lock on, then E) slows time,
  the death fade and respawn take 3 seconds, hits from the left mirror Lara's reaction, and Mjolnir's ground pound
  knocks enemies back.
- Water: breath lasts as long as in the original (about 2 minutes 13 seconds), currents pull Lara along, she wades in
  waist-deep water, loose objects float or sink, and scripts can raise and lower water levels.
- Effects: lights and fires switch with their animations, glows are sized as in the original, the screen feedback
  effect uses the previous frame, and Lara's animations play their start sounds.

## [0.29.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Original preset looks much closer to the original: each area's own haze and bloom (its screen filter) now run, so
  outdoor levels are no longer too dark and saturated; sun shadows use the original's split shadow maps; lights switch
  off with distance as in the original.
- New: enemies move on the levels' own navigation meshes: they path around walls, flank you after firing, investigate
  your gunshots, and cats and other creatures sidestep when you come close. Bats, sharks and spawned enemies follow
  their patrol routes.
- New: the grapple rope wraps around corners and edges, the hook is drawn at the anchor, Lara can shoot one-handed
  while hanging on the rope, and she drops into a free swing or onto a wall at overhangs. Target choice uses the
  game's own rules.
- New: free climbing: a catch that comes in too fast slips (jump to recover), jumping left from a ledge plays the
  mirrored clip, and Lara wobbles on balance beams when you steer across them.
- `ou-game --camera` accepts an up vector, field of view and near plane.

## [0.28.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New: music changes like the original: the game's music scripts now run on the original's beat clock, so timed
  music cues land on time (they were 20% late) and loops, fades and mutes work.
- New: language setting (Pause > AUDIO/VISUAL > LANGUAGE, the launcher, or `--lang`): text, subtitles, voices and
  movie audio switch live for the languages your installation has.
- New: tutorial hints appear at the places the levels show them (GAME OPTIONS > TRAINING TEXT).
- New: recenter camera (Q / left stick click) and field camera binoculars (T / d-pad down).
- New: all text, including movie subtitles, uses the game's own font; button prompts name your actual keys, or show
  controller icons when you use a gamepad. Cutscene subtitles were not drawn at all; fixed.
- New: cutscenes are lit by their own light rigs, stay in sync with their sound, and Lara's hair moves in them.
  Optional cutscene depth of field (DISPLAY SETTINGS > Water & Sky), off by default as in the original.
- Fixed (Original shaders): objects and characters pick their lights the way the original does, spot lights project
  their light patterns, and level geometry no longer gets light leaking through walls from the next room.

## [0.27.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New: Lara collapses as a ragdoll when she dies. Enemies go limp after the game's own death delay (not only after
  their death animation), and thralls killed by Mjolnir break apart into pieces as in the original.
- New: pressure plates are weighed physically: they sink under Lara, push blocks and dropped objects and rise when
  free. Lara now shoves small loose objects she walks into.
- New: the motorcycle leans into turns (Lara leans with it), can be steered in the air, and does burnouts (W + Ctrl
  standing still), donuts (add A/D) and power slides, from the game's own bike data.
- Fixed: saving while hanging, shimmying, climbing, swinging on the grapple, on ladders and beams, under water, on
  the bike, after a cutscene or during a reveal camera now continues exactly where you were after loading.
- Saving is refused while Lara is dead.

## [0.26.0] - 2026-11-06

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New: physics now runs on Jolt Physics (MIT), replacing our simple stand-in for the original's Havok. Doors, levers
  and moving mechanisms use the game's own joint limits and motors; pulled weights and loose objects really fall,
  tumble and stack.
- New: the motorcycle is physically simulated from the game's own bike data (wheels, suspension, engine, 40 mph top
  speed): jumps, ramps, landings and crashes come from the simulation.
- New: killed enemies collapse as ragdolls built from the game's own ragdoll data and fall onto stairs and ledges.
- Fixed: Lara, enemies and moving objects were black in dark areas (for example the kraken entrance). They are now
  lit from the levels' own light probes, the way the original lights them.
- Fixed: loading a save now continues exactly where the game was: running scripts, enemies, mechanisms, combat,
  camera and physics are restored instead of restarting (a mechanism or enemy could come back in the wrong state).
- Faster: walking into a new area no longer stutters; areas stay on the GPU and only the new one is added.

## [0.25.0] - 2026-11-05

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: muzzle flashes. Every gun's flash now sits on its own barrel tip and points along the barrel (Lara's guns,
  enemy rifles, the speargun and the tranquilizer were off or pointing the wrong way); the shotgun no longer makes a
  giant flash per pellet; Lara holds her guns on the game's own grip points; enemies now visibly hold their rifles.
- New: enemies patrol their original routes, pause at points, search for Lara after losing sight of her, and go back
  to their posts.
- New: urns and other breakable objects shatter from shots, Mjolnir and its ground pound, and stay broken after
  loading a save. The ground pound now does the game's own damage.
- New: the combat crates break from Mjolnir hits; lever 7188 in Valaskjalf now opens its reward door.
- Faster: neighbouring areas load in the background. The long stutter when walking into a new area is gone (a
  shorter one remains when it joins); `--sync-loads` restores the old behaviour. l2_cliffhall_b and l2_hubhall now
  load together.
- Fixed: some area scripts restarted repeatedly.

## [0.24.0] - 2026-11-05

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- New: Lara animates when she interacts. She steps up to switches and plays each switch's own pull/press clip, grips
  push blocks and pushes or pulls them (she moves with the block, release lets go), and bends to pick items up.
  Fixed on the way: one block type moved twice as far as it should.
- New: shooting from the motorcycle. Draw (F) or fire while riding: Lara aims one pistol or the uzi with her right
  hand using the game's own bike aiming poses, while steering with the left.
- New: EXTRAS > OUTFITS. Choose Lara's outfit; outfits unlock as you finish chapters (two more when you finish the
  game). The choice applies at once and stays over level and save loads; DEFAULT goes back to each level's outfit.
- New: sound effects and reverb. Rooms whose scripts set reverb (caves, tombs) now echo, using the original's reverb
  values; the game's lowpass/highpass and equaliser effects and per-animation sound volume/pitch are applied.
  Reverb is an approximation of the original's, not identical.

## [0.23.0] - 2026-11-02

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Fixed: turning on frame generation after loading a save (or after the main menu) could switch FSR off entirely, so
  the game rendered at full resolution and got slower instead of faster. On Mesa/RADV the FSR libraries reserved far
  more descriptor memory than they use and ran out of room; they now reserve what they need.
- New: AMD Anti-Lag (Vulkan) for lower input latency, in the launcher (Graphics) and in the game's DISPLAY SETTINGS >
  Upscaling. Off by default; applies immediately. On Mesa it uses the anti-lag layer Mesa ships.
- Fixed: after updating from the launcher, Play started the old game version until the launcher was restarted; it now
  starts the updated one.

## [0.22.1] - 2026-11-02

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- The FPS counter now includes the frames made by frame generation, so turning it on shows the higher frame rate you
  actually see (with the rendered rate in brackets). Before, it counted only rendered frames, which drop slightly
  because frame generation itself takes GPU time.

## [0.22.0] - 2026-11-02

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Enhanced water: splashes now look like liquid instead of loose white dots. Droplets that overlap merge into
  connected water that reflects the sky and sun and lets light through where it is thin (both renderers). Adapted
  from talvinckb's OpenGL-Water-Simulation (MIT).

## [0.21.1] - 2026-11-02

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Security: release signing key rotated. This update is signed with the previous key and installs the new key; later updates are signed with the new key only. Please update to this version to keep receiving automatic updates.
- License: OpenUnderworld is now source-available, all rights reserved (see LICENSE); earlier releases keep their old license.

## [0.21.0] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- All of the launcher's display and graphics settings are now in the game's own menus, drawn with the original menu art: AUDIO/VISUAL > DISPLAY MODE SELECTION (renderer, resolution, fullscreen, VSync, field of view) and DISPLAY SETTINGS (quality, ray tracing, water & sky, upscaling). Every change applies immediately, including switching between Vulkan and OpenGL, and is saved to the config the launcher reads. Settings that can't apply (ray tracing on the original preset or without RT support, FSR options with FSR off) are dimmed.
- Changing graphics settings on Vulkan no longer smears the previous look into the new one for a moment (FSR and RT AO/GI history are reset).

## [0.20.0] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- The camera no longer bumps into things the original lets it pass through. It now collides only with what tru.exe's camera does: the terrain groups the game marks camera-transparent (scenery like the Kraken entrance and chapel pieces) and small objects such as poles, gears, breakables and pickups no longer pull it in, while level walls and large doors or towers still do.
- Ray-traced local-light shadows (Vulkan, `rt: full`, or `--rt-lights on|off` / `rt_lights` / launcher checkbox): the point and spot lights the original marks as shadow casters (lamps, torches, the flashlight's spot) now cast soft shadows of Lara and the scenery, as tru.exe's light shadow maps did; until now every local light shone through walls and Lara.
- Ray-traced water reflections (Vulkan, `rt: full`, or `--rt-reflections on|off` / `rt_reflections` / launcher checkbox): Enhanced water now mirrors what screen-space reflections missed, such as cliffs above the frame, things behind Lara and the yacht's hidden side, with shadowed rock reflecting dark. The sea no longer reflects itself. Reflections from below the surface and OpenGL still use SSR.
- Vulkan ray tracing now adds ray-traced ambient occlusion and sun bounce light (global illumination): contact shadows under benches, in corners and around Lara's feet, and warm light bounced from sunlit surfaces into shade. On with `rt full`; switch each with `--rt-ao on|off` / `--rt-gi on|off`, `graphics.rt_ao` / `rt_gi`, or the launcher's checkboxes. Costs about 1-2 ms of GPU time at 1080p.

## [0.19.0] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Obstacles follow the original's player state chart (decoded from lara.drm): height classes, which move plays (climb onto, vault over, hang on the far side, step down, cancel by pulling back) and when a jump is needed now come from the game data. Low obstacles are climbed or vaulted straight off a walk or run; mid and high ones from a jump. Moves blend between the original's animation pairs by obstacle height and depth.
- No more sinking into rock during pull-ups: ledges whose top isn't a hurdle in the original (e.g. the l4_pool rock) are grabbed and climbed like the original instead.
- Free climbing: hold choice uses the original's per-direction markup queries; long DICE jumps to far holds (lean, launch, ballistic flight, catch, air attach), jump back to a hold behind, and free leaps with the original's launch velocities.
- Camera ported from the original's gameplay camera: pivot on Lara's camera bone with per-mode offsets, distance 1264, trailing focus, the original's collider and floor probe, per-state modes (on foot, free climb, hang, ladder, swim, underwater, beam, pole...) with their limits and distances, the idle auto-swing after 5 s, and the levels' own camera records on climbing walls. The camera now drags after Lara like the original instead of keeping its own yaw. The original's field of view is 45° (`--fov 45`); the default stays 60.

## [0.18.1] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Climbing: the screen no longer goes white. On bulging rock and corners the orbit camera's pivot ended up touching the rock, the camera collapsed onto it and the view became invalid; the pivot now keeps clear of the rock Lara faces, and a camera on its target keeps its last direction instead of breaking the view.
- Lara clears basic obstacles: chest- and head-high blocks with a walkable top (up to about 2 m) are pulled up onto with the jump using the original's pull-up animations, and a running jump straight into a wall below a ledge now catches it instead of sliding down.

## [0.18.0] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Lara no longer shakes when the camera moves. The view matrix was built from a look-at point rounded to the world position's float grid, turning a moving camera by up to ~0.2° per frame; it is now built from the exact direction (FSR on or off). Same fix for the PDA sonar view.
- FSR: no more flickering on the Coastal Thailand cliffs. RT shadow rays started from un-jittered camera rays, so whole rock triangles shadowed themselves in some jitter phases; depth-writing cliff plants are no longer marked reactive and stop shimmering.
- Free climbing reworked to move hold to hold like the original: each step is carried by its climb animation's root motion, no sliding or snapping to rock faces, smooth corners, reach animations toward no hold, jump up onto ledges above, step off at the foot. Ladders use their animations' root motion and the climb-off-top no longer teleports.
- Swimming: shark bites and other light hits no longer put Lara in a T-pose; light hit reactions now play as overlays on top of the current pose (on land too).
- Lara's breath condensation no longer appears in every level. The original only shows it with its snow effect active, which no shipped level turns on.
- Enhanced water: underwater caustics and sun shafts toned down to half strength.

## [0.17.1] - 2026-10-31

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- FSR: the ground, cliffs and other static scenery no longer shake. The camera motion vectors were computed in single precision from matrices that carry the world position, and the error (up to a pixel in the distance) changed with every FSR jitter step; FSR followed it, so the scenery wobbled sideways every frame even with a still camera, more visibly at high frame rates. Now computed in double: a still scene is pixel-stable (docs/RENDERING.md "FSR").

## [0.17.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Performance at 4K/FSR with full ray tracing (RX 7900 XTX): Coastal Thailand deck 81 → 170 fps (its yacht cinematic's scene pass 18.2 → 5.3 ms), jungle hub 9 → 81 fps, Mexico on the motorcycle 28 → 169 fps, ball court 32 → 91 fps. Shadow rays no longer walk through non-shadow-casting geometry, static scenery is traced through merged BLASes, the motorcycle's sound bank is no longer re-read every tick (the engine sound now plays), and plants / scripted objects that did not move are no longer re-uploaded (docs/RENDERING.md "Performance pass"). Original output unchanged.

## [0.16.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Under-water sun rays look natural. The original's light rays now hang around Lara as in tru.exe (its records centre the ray grid on her; we used a fixed point up to 13000 units away, so they only showed as far streaks), and the Enhanced shafts are rebuilt as the continuation of the caustics: a few distinct beams under the waves' focusing crests, strongest looking toward the sun, turning blue-green and fading with depth, blocked by the scenery, and steady, with no dither or black checker pattern (docs/RENDERING.md "Under water").
- Enhanced water caustics are now cast by the water's own waves: the open sea's swell, the small surface ripples and Lara's own ripples and splashes focus the sunlight into bright moving lines on the sea bed, matching the waves above them, seen both under water and from above. No more cracked-mud network or worm pattern on deep sea floors; they are crisp on shallow beds, softer in deep water and never shimmer in the distance. Original water is unchanged.
- Loading a save taken while Lara was in mid-air now resumes at its checkpoint, the way the original's loads do. This fixes the chapter-1 start slot written by an older build, which dropped her through the empty sky far from the yacht; she now stands on the yacht's stern.
- Water now drips from Lara's head and shoulders for about two seconds after she climbs out, as in tru.exe; effect emitters follow the bone they start on (the original re-reads it every frame), so the drips no longer stay behind in the sea. She starts chapter 1 dry on the yacht's stern instead of soaked, and her drying matches the original's timeline measured under Wine: head first, the feet last, fully dry after about 5.5 minutes.

## [0.15.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Kelp, sea fans and jungle plants (`bend_*` objects) now sway in each level's wind and bend away when Lara swims or walks through them, as in tru.exe (its "Bendie" springs and pulsing unit wind, reverse-engineered); both presets.
- Enhanced water: new natural caustics replace the harsh sine stripes. They are an animated, world-anchored light network projected from the sun through the surface onto the submerged scene, seen both under water and from above on shallow beds. They respect sun shadows (the yacht's shadow stays clean) and surfaces facing away from the sun. They soften with depth and are absorbed and fogged by the water like the rest of the scene. Original water is unchanged.
- The original game's water rings around a treading Lara and swimming sharks now lie flat on the water and spread outward, as in tru.exe; they were drawn facing the camera and stood up around Lara like a halo. They are refraction rings: with Vulkan they no longer show the seabed through the sea as dark brown rings, but a faint ripple of the water around her, as in the original. Treading Lara also makes visible soft ripples in the Enhanced wave field; before, her own body swallowed them.
- Holding Shift (sprint) while swimming makes Lara swim 1.2 times as fast, at the surface and under water, with the original's sprint strokes; as in tru.exe it uses the run sprint's stamina (about 10 s, then a tired stroke at normal speed and short bursts while Shift stays held). Normal surface swimming now plays the original's surface stroke (`swim_surface_fast_forward`), which fits tru.exe's swimming Lara far better than `swim_sub` did.
- Under water, the reef plants are back: sea fans, seaweed bushes, kelp, coral and other alpha-blended foliage now write depth as in tru.exe (blend modes 2-3 belong to its opaque pass). Before, the water effects looked through them at the seabed, so with Enhanced water the Thailand reef under the yacht showed only the plants' shadows.
- Sun rays under water: the original's light rays are back in both water qualities. They are tru.exe's soft light columns hanging from the waving sea along the refracted sun, each one fading in and out on its own clock, in the Mediterranean, Thailand, Arctic and other sea units. Enhanced water also adds volumetric sun shafts that follow the sun, flicker with the waves and stop at sun shadows (about 0.17 ms).

## [0.14.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- `tools/release.sh` no longer runs the test suite by default (releases are hand-tested; `--test` runs the full Debug + ASan ctest) and reuses an incremental Release build in `build-release/appimage`: the AppImage step takes ~11 s after a small change instead of the ~35 min test run plus a full rebuild.
- Enhanced water: objects just under the surface (the yacht hull, sharks, Lara's body) no longer show as pale flat silhouettes; foam and the reflection fade now only act where something actually crosses the surface.
- Enhanced water takes each level's own water colours and clarity from the original (Coastal Thailand is clear again: the reef and bed show through a light teal tint) and submerged objects darken with depth like the original's.
- Enhanced water: swimming Lara no longer drags a fan of straight bright streaks (a Mach cone: she swims faster than the ripples travel) that read as an upright halo; each stroke now leaves a flat ring spreading on the surface, and ripple crests shade in proportion to their size.
- Lara gets wet like in the original: swimming soaks her (darker skin and clothes with a wet sheen, Original shaders) and out of the water she dries from the head down over about three minutes, the feet last (tru.exe's wetness regions, drying rate and bone chains).
- Swimming Lara sits in the water like in the original instead of floating on it: her root rides 44 units under the wave surface (measured in tru.exe) and surface swimming plays the original's level stroke (`swim_sub`) rather than the high crawl, so only her head and shoulders break the surface, treading or swimming.

## [0.13.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Enhanced water has a new surface look (both renderers). It is a translation of smallcableboi's Godot shader
  "Realistic Water with Traced and Simple Reflection and Refraction V2" (CC0): Fresnel reflection, two scrolling
  wave layers, colour absorbed with depth along the refracted view, traced refraction with a simple fallback, traced
  screen-space reflections, edge foam and, from under water, Snell's window with total internal reflection outside it.
  Its bugs are fixed (Fresnel, the marches' never-updated depth, unbounded and 512-step loops, refraction artifacts
  behind foreground objects) and it gains teal-to-deep-blue in-scattering, anti-aliased and distance-faded waves,
  sun and lamp glints and a soft waterline. Open seas (chapter 2 yacht, the Mediterranean and Thailand seas) add
  afl_ext's "Very fast procedural ocean" waves (MIT) for the surface and its shape, with brighter crests, a sharp sun
  in the reflection and a sky that brightens toward the horizon; the look also takes cues from TDM's "Seascape" (no
  code used). The waves are centred on the gameplay surface and never rise above the original's crest, so the yacht
  deck stays dry. Lara's wakes and ripples (the wave field) still show on top. The Original water preset is
  unchanged. Credits: docs/RESEARCH.md §8.8.
- Chapter sounds are audible again: 3D sounds used the mixer's FMOD-style default rolloff (1 / distance from 1 unit)
  heard at the camera, so footsteps came out near −50 dB and ambiences below that. They now use tru.exe's rolloff
  (globalsoundinfo: full within 158 units, (max − d)² / (max − min)² to 3160 units or the sound's own distance) heard
  from halfway between camera and Lara. Envelopes keep their sustain loops (ambience loops were cut after about a second)
  and fade out with their release when stopped; script Play / Play3D no longer restart a sound that still plays (the
  bedroom fire restarted 80 times a second); object SoundComponent loops play (waterfalls, gutters, gates, gears,
  grinders, ignitables, bats, thralls, motorcycle). Sfx mix RMS over 30 s: chapter 0 −99 → −30 dB, chapter 1 −77 →
  −20 dB, chapter 2 −71 → −15 dB. Evidence: docs/formats/AUDIO.md §9.12–9.14.
- Menu audio as tru.exe: the main menu plays the title music (`music\tomb_raider_underworld_main_theme`, what the
  original's main menu script asks GameGlobals for) and `medsea_loop.bik`'s own sea sound looped with the picture,
  from the first frame; both stop when a game starts or a movie plays and come back on the main menu. Every menu
  screen has its click sounds from generalbank (move, accept, back, value change). The pause menu and the PDA now
  hold in-world sounds and music as the original does (voice lines and menu sounds keep playing). Quitting to the main
  menu, New Game, Continue, Load and quick load stop every chapter sound and the music first (the chapter's loops kept
  playing on the main menu before), and the unit music starts afresh instead of staying on the previous track.
  Evidence: docs/formats/AUDIO.md §9.11.
- Enhanced water is now the water of our Wars and Warriors: Joan of Arc port (same author, GPLv3), replacing the
  previous Enhanced ripples and shading. The wave field (`game::WaveField`, Joan's `water_waves`) is a damped wave
  equation around Lara whose waves interfere, reflect off shores, rocks, hulls and pool sides and bend around
  bodies: Lara, enemies and animals wading or swimming at the surface leave wakes (standing, a faint bob), diving in,
  climbing out, shots through the surface, an enemy dying in the water, debris falling in and splash droplets kick
  it. The surface shading is Joan's `shade_water`: teal shallows to deep blue absorption over the refracted bed,
  crests catching the sky and troughs darkening along the wakes, Fresnel reflection (ours stays screen-space), GGX
  sun glints and shoreline lace foam. Joan's lengths are × 6.4 for TRU's units (body heights). The Original water
  preset is unchanged. Tests `WaveField.*` (Joan's wave tests in TRU units). Credit: docs/RESEARCH.md §8.7.

## [0.12.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Prologue: Lara climbs onto low ledges. Running or walking into a ledge 110..340 above her feet (the corridor's
  253-high debris slab) plays tru.exe's hurdle clips (`hurdle_low_onto` / `_100` running, `hurdle_onto` walking), the
  rise scaled to the ledge; the original does it without a jump in 0.27 s (Wine trace). Since the measured jump
  heights (0.11.0) she could neither jump onto the slab nor hang from it. After `001_pro_corridor` she now stands on
  the player intro facing down the corridor with the camera behind her, as in the original (she faced the side wall).
  Test `StreamReal.PrologueCorridorToStaircase`: New Game, down the corridor, onto the slab (running and walking),
  over the rubble and the high wall, up the bedroom staircase.
- AppImage self-update renames the file: the update lands as `OpenUnderworld-<new>-x86_64.AppImage` next to the old
  one (atomic rename), the old file is kept as `<old>.bak` (older OpenUnderworld `.bak` files are removed) and its
  old name is deleted. Before, the file kept its first name forever (0.11.0 still ran as `…-0.10.0-…AppImage`).
  `.desktop` entries in `$XDG_DATA_HOME/applications` that launched the old path get Exec / TryExec /
  X-AppImage-Version rewritten and are renamed when named after the old file. The launcher follows the new path
  (`$APPIMAGE`, a new **Restart** button, the next rollback); "Roll back to previous" restores the old name and
  desktop entry. Tests `AppImageUpdateTest.*`; verified end to end in a temp HOME with a test-key-signed manifest
  (docs/UPDATES.md).
- Chapter 2 start: the yacht no longer sits in the sea. The sea program never got its waves in game: l2_cliffclimb's
  sea is part of one terrain mesh (radius ~176000) centred outside the sea box, and `fillWaves` picked the volume by
  the mesh centre, so the drawn sea stayed at its static z 107.8, above the 71..87 deck (the 0.11.0 test checked only
  the simulated surface). Waves now go to meshes whose bounds reach a waved volume. The under-water look (0x5EA200)
  now needs Lara in the water (`game::eyeWater`) and measures the eye against the wave surface, not the box top: the
  deck lies inside the sea's box, which tinted the whole view teal. Test `StreamReal.YachtRenderedSeaBelowDeck`
  (`--chapter 2` and a save loaded there: drawn sea under the deck at every phase, no water look).
- Default controls are tru.exe's (its defaults at 0x487710, the registry `Input` keys and its Control Configuration
  screen): Left Shift sprints and Left Alt walks (they were swapped since the start of the port), Q grapple, E
  interact, Left Ctrl crouch / roll / drop, G / mouse right target lock, H / mouse left fire, R change weapon, V health
  pack, F light, Caps Lock grenade, Tab PDA; pad A jump, B drop, X grapple, Y interact, LB sprint, RB grenade, LT / RT
  lock / fire, Back PDA, d-pad up / left / right health / light / weapon. Ours where the original has no key: X draw /
  holster, Z / right stick click change target, F2 / F3 hint / answer, F5 / F9 quick save / load. Target lock now
  draws the weapon, as in the original. A config.json still holding the old defaults gets the new ones per action;
  rebound actions are kept. The launcher's Controllers tab names the actions as the original does; docs/GAMEPLAY.md
  "Controls" has the full table.
- Sprint: holding sprint while running plays tru.exe's `sprint_loop` (1927 units/s) for 9.7 s of stamina, then the
  exhaustion clips; stamina refills a second per second (measured under Wine on l4_trailstart; test
  `SprintStaminaMatchesTru`). The sprint action did nothing before.

## [0.11.0] - 2026-10-30

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

- Lara's jump take-offs are tru.exe's, measured under Wine: standing 1441 up (apex 201.6), with the stick 1499 up +
  1200 along it (leaving at 0.26 s), running 1276 up + 1975 forward (was 1803 up, 637 / 1274 forward); the stick
  behind her turns her round into the running jump, to a side a standing jump that way. Poles are caught rising or
  falling with the hands up to 138 above the axis (`Hpole_perp_attach_M`'s start pose), so l4_traprooms' standing
  jump to pole 1336 still connects (docs/GAMEPLAY.md Numbers; test `JumpTakeOffsMatchTruTraces`).
- Lara's collision capsule is tru.exe's standing Havok proxy, measured under Wine: radius 79.01 (was 100), top 489.2
  (was 512); the 121-unit Croft Manor hearth now stops her one radius short (tru.exe: 38..72); walls she climbs or
  hangs on keep the old 100-unit root offset.
- Swimming is tru.exe's speed, measured in the l2_cliffclimb sea under Wine: 1348.6 units/s at the surface and under
  water (was 562), ramping up at 2475 units/s² and coasting to a stop at 3760 units/s² (test `SwimSpeedMatchesTru`).
- Slides accelerate by gravity along the slope without friction or cap, as tru.exe on the l3_main_bedroom roof (was
  2500 units/s² capped at 1400); a slide running off an edge keeps its descent (test
  `SlideAcceleratesAtGravityAlongSlope`).
- The follow camera rests where tru.exe's does (Wine): 1261 from a point 462.6 above Lara's feet at pitch −0.0225
  (was 700 / 450 / −0.25); a looked-up or -down pitch eases back to rest while she moves (no yaw recentring, as
  tru.exe) (test `CameraRestAndPitchReturn`).
- The planar reflection pass (GL and Vulkan) draws exterior terrain first and clears the depth after it, as the main
  pass does: panorama cylinders / sky domes no longer occlude reflected geometry.
- Spline (reveal) cameras of a neighbour unit render: the portal walk starts from the spline's unit, not Lara's; the
  l2_hubhall shiva-scales reveal (l2_puzzleroom spline 4) was an empty frame. The empty l2_hubhall default spawn after
  1 s was that reveal fired by the old 1 s uber timers (gone since the joint simulation).
- Shadow-only terrain groups (group +0x0C bit 1; tru.exe's colour pass 0x511810 skips them, the shadow pass 0x511E20
  keeps them) are no longer drawn but still cast sun shadows (map and RT): the grey rock sheets hanging over the
  l2_junglehub canopy are gone.
- Exterior terrain (unit cell group +0x14: panorama cylinders, sky domes) is drawn behind all other geometry as tru.exe
  does (far 2 % of the depth range, PCRenderTerrain +0xC8 / 0x51D0A0): the l2_junglehub start shows the temple behind
  the pillars instead of the painted hillside card 10540; l2_norsehub, l2_cliffhall_b, l3_main_hall and l4_traprooms
  no longer hide rooms behind their backdrops. Exterior meshes are not ray-traced.
- Translated shaders get SkinMatrices bone 0 = identity (c85-c87, bend vector c88 = 0): the bend_* foliage vertex
  shaders read it statically and collapsed to a point, so l1_seafloor's kelp and the jungle's bend broadleaf / bamboo
  were invisible with the original shaders (rest pose, no sway).
- Sun shadows (shadow map and RT) use tru.exe's caster rule: only materials with blob +0x44 bit 0x40000000 and blend
  mode < 4, and terrain groups without the +0x0C no-shadow bit, cast; backdrop cards, light cards and tree IMFs no
  longer put the l2_junglehub start ledge in shadow (docs/RENDERING.md "Visual sweep").
- Enhanced weather `auto` shows a unit's snow / rain only inside its weather objects' particle columns (spawn radius +
  drift, fall depth), not across the whole unit: l5_valaskjalf's hall stays dry outside the columns under its broken
  roof (docs/RENDERING.md "Weather").
- Original shaders: tru.exe's planar water reflection (0x5CE800: the scene from the camera mirrored in the sea's
  plane, half size, global texture class 5, PS InstanceParams c132–c134) in GL and Vulkan; the l1_seatop /
  l2_cliffclimb sea reflects the cliffs (docs/RENDERING.md "Planar reflection").
- Uber objects simulate their physics joints (docs/formats/PHYSICS.md "Uber joints"): state entry actions create /
  remove hinge and prismatic joints (frame from the object model's marker, body = the section's model), set their
  limits and motors and register range watches; triggers 14 / 15 fire when a joint's position or velocity enters /
  leaves a watched range, replacing the 1 s timers (l4 hallway ramps fall and rise on their joint, the l1 kraken
  entrance gate opens when its halves reach the range, the l4 grapple post's linked joint fires as it is pulled out,
  the shot l1 column slides out of its range). Link joints couple two joints by their ratio; model 0 follows its
  section's joint when it has no travel clip; Lara grips and pushes such a body on a level prismatic joint (the l7 Thor
  towers, which the fight retracts, are pushed back out to lock the buttress mounts); every uber object starts its
  sections at spawn (and gets its collision; the grapple's line of sight ignores the target's own). Joints and watches are saved and part of `World::stateHash`. Tests
  `ProgressionReal.HallwayRampsJoint`, `GameReal.GrappleLeverJointIndependentOfRenderRate`, `StreamReal.UberJointSaveLoad`.

### Fixed

- The open seas have tru.exe's waves (water volume data +0x4E bit 1: four long swells, 0x69DA80 / 0x69DFB0): the sea
  shader lowers its surface by them and Lara swims on the same surface, so the ch1 / ch2 yachts float with their decks
  above the water and Lara starts dry instead of standing in the sea (docs/GAMEPLAY.md "Water").
- Original shaders: D3D9 `vFace` was inverted; two-sided shaders now light the correct side, and the l1_seatop sea
  no longer shows l1_seafloor's backdrop / seabed and light streaks through its near-camera refraction (it took its
  under-water branch from above).
- Lara walks and runs up and down stairs without jumping (the Croft Manor prologue staircase's 97..100-unit risers and every staircase surveyed in seven units): step up / down raised from 70 to 110 units, measured in tru.exe under Wine (she climbs the 100-unit risers, the 121-unit hearth stops her); docs/GAMEPLAY.md Numbers.
- Under water looks like the original in both presets and renderers (docs/RENDERING.md "Under water"): tru.exe's full-screen water pass (unit data +0x160 records, 0x6D8C20 drawing the unit's water material: deep-to-surface blue by view direction, alpha 0.6 at the eye to 1 at 45000 / 60000 units, fading out up to 600 units above the surface), the render settings' water fog set and the deep / surface screen filters with their fog blocks by depth (0x5C78A0), and the enter / leave water effect lists on Lara (motes, 0x5C7CA0). l1_seafloor is no longer bright cyan, l7_arctic_sea / the ch7 start is blue instead of flat teal (Enhanced) or untinted (Original); Enhanced keeps faint caustics and drops its fitted Beer-Lambert tint. Confirmed in tru.exe under Wine (ret-patching 0x6D8C20 removes the blue). Test `FxReal.UnderwaterSettings`.

## [0.10.0] - 2026-10-29

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Object anim state graphs (physical class 6, ObjectBase +0xC8; `src/formats/AnimGraph.*`, docs/formats/ANIMGRAPH.md): scripted objects with a `modifiable` / `animated` member get their skeleton, clips and state machine; states and transitions play their clips, the timer stimulus runs each tick, Lara's use is stimulus 1, scripts hear transitions (vt 19) and states (vt 20); `modifiable` 0-8 and `animated` 1 bound; saved and hashed. l4_ballcourt switch 5469 now opens the temple reveal 5464 (test `ProgressionReal.TempleRevealReopens`); the Natla fight's buttress mounts 8362-8364 lock when the fight starts and break when Lara uses them, so `ProgressionReal.EndgameCredits` plays the ending without calling any handler directly; combat crates, flame traps and `ca_ani_*` props take their state clips
- The ending runs from its scripts: in l7_yggdrasil_end the buttresses' reveals play 330_hel_thralls, the last one 340_hel_endgame, whose end warps Lara to l7_monastery and plays 342_hel_endgame; its end handler requests the end game save (`uisavemenu` 6, ou-game's autosave) and plays the credits (`unlockablemovie` 3 "credits", Runtime::takeMovies), after which ou-game marks the game finished and opens the main menu with TREASURE HUNT (before, the ending waited for a cinematic in l7_himalaya_end, which the route never enters); `larabase` 31 / 61, `cinematic` 1, `hudscreenmgr` 4, `uigamedata` 43, `uisavemenu` 9 bound; test `ProgressionReal.EndgameCredits`
- `uberobjectbase` 3 (AttachTo anchor, 0x79D0D0 -> 0x4A4490): the ~30 l1 ship props and l7's endgame gun run their constructors to the end
- Shooting uber physics objects: a bullet on an uber object's collider starts its sections' physics-limit (trigger 15) transitions; l1_kraken_room's column falls and switch 57 turns tentacle gear 32 (test `ProgressionReal.KrakenColumnShot`); `Runtime::call` runs a handler at the next tick (gate tests); the GateSweep counts a change at any tick (tentacle hazards swing back to rest)
- Script startup runs a type's first function only when it is vt -1 (a vt 20 handler at birth made l7 puzzle_cheat_button 9279 lower drawbridge 9116 at load; switch 9103 now lowers it); killed objects (instance 10) stop triggering (saved); `uberobjectbase` 0 queries an uber object's condition lists (data +0x28); larabase 53 re-mounts larabase 52's bike; the ch4 chapter-end gate now goes through the Xibalba exit switch 5469 and 190_mex's plane 6410.
- Chapter starts after their cutscene as the original: `uisavemenu` 5 (the cinematic bases' autosave request, 0x7A4620 -> 0x77D880) triggers ou-game's autosave, so ch6's end handler reaches its fade-in (the start was black); `uigamedata` 17 / 18 (the white-fade flag byte 0xFAE8DB); `uberobjectbase` 2 is the model-marker anchor (0x79D090 -> 0x4AB800, HInfo marker by id) that `instance` 26 places Lara on: ch1 now stands on ms_uo_yacht's stern deck (marker 13) after `030_med_yacht` instead of treading water; script teleports leave her standing (ng_idle) with the camera behind her. Test `StreamReal.ChapterStartIntros` extended (ch1 deck, ch6 clip / autosave / fade).
- Script stickies notify their owner on Set as the original (corebase vt 6 bool / 7 int / 5 float with the sticky and the value; not again from the owner's own handler), and sticky equality compares identity: the l4_traprooms plates count on seal 5701, which opens with both held (Lara on one, the scepter weight 5883 on the other; test `ProgressionReal.TraproomsSeal`). Set-down portables fall from above her feet onto raised plate tops.
- Saves keep uber objects' section state machines (states, running transitions, timers, once-events, travel) and the portable Lara carries (save field `objects`, `World::serializeObjects`); a load no longer replays their default-state events, and `World::stateHash` covers them (test `StreamReal.UberStateSaveLoad`).
- Uber objects run their original section state machines (tru.exe 0x4D7550): per section states, transitions started by commands (by table index from the `uberobjectcommand` word), timers, condition lists on other sections' states and joint-limit callbacks [I: 1 s], transition clips, and events that run the object script's vt 54 (`uberobjectevent` 0). Script functions now return their values (local 0 = the caller's result address). Resetting switches return to idle after their data delay (one-way ones stay). The l3_chapel shadow-pillar puzzle works end to end (switches 4819-4822 turn the pillars, plate 4834 lights the fire, shadow door 4835 opens). Tests `ProgressionReal.ChapelShadowPillars`, `CriticalGates` (chapel case).
- Mercs: each one guards the zone its script sets (enemybase 27 GuardNode: a planner node of the unit, decoded from the unit data, with its inner / outer radii), walks back into it and stops chasing at its edge; after a burst a soldier runs to a nearby planner node hidden from Lara, crouches there, then stands and fights on; the soldier that spots Lara barks and alerts the others within 30 m; the ships' merc chatter lines play on spotting, cover, a squad mate's death and losing her. Spiders and nagas on walls and ceilings now walk down to the floor (or across the ceiling) instead of dropping.
- Menus: GAME OPTIONS > PLAYER TAILORING is the original per-option list (enemy health, ammunition capacity, damage to Lara, time for saving grabs; LESS / NORMAL / EXTRA, the capacity and grab time reversed), each level set on its own; START NEW GAME keeps the preset panel. Test `Menus.PlayerTailoringOptions`.
- PDA: Tab opens the PDA as in the original (config `controls.pda` still rebinds it); the JOURNAL page lists the journal entries reached so far (1145-1189, by chapter) with each entry's text beside, as the original's list page; the PDA shows the JOURNAL / REVISIT LOCATION pictures (693 / 694) and prompts. Test `Menus.PdaJournal`.
- Stowed weapons as the original: each weapon's data +0xB9 / +0xBB names Lara's HInfo stow marker and the model takes the marker's frame (pistols on the thighs 6 / 4, uzis on her back 36 / 37, shotgun / speargun / rifle / tranquilizer across her back 15, Mjolnir stowed 31, in hand 5); the secondary shows on her back while not in hand (speargun in ch1, rifle in ch6). After a script mount (ch4 / ch5 starts) the camera looks along the bike. Test `CombatReal.WeaponData`.
- Original chapter-start flow: starting a chapter sends id = chapter on channel `mc_CinematicData` to script listeners (OnMessage, queued per tick; channels are now named as the original, `messagechannel` init {mode, name}, with its listen modes); the start units' scripts play their intro cinematics (ch2-ch7) with cinematic events 0/1; World places Lara and bikes at the stream tails; ch4/ch5 start riding (larabase 52), ch6 warps onto the deck (cine object +140, `instance` 8/26), ch7 swims under the ice in l7_arctic_sea. Fixes: water boxes of offset units kept their half extents / rotation; teleports no longer cross trigger planes; the ch4 intro no longer replays every tick (channels compared equal). Natives larabase 67, uitext 4/54/57, uigamedata 3/106, uiscreen 6/7/22/90/92, uicolortimeline 0/10/12/13, uivec3timeline 15 (chapter title / letterbox screens, not drawn by ours). Test `StreamReal.ChapterStartIntros`.
- Menus: EXTRAS as the original: the mirrored category ring (environment, character, gear concepts, storyboards, trailers & credits), each category's list with the preview frame, LOCKED rows and five-row scrolling, full-screen view of unlocked images, and the trailers / credits through the Bink player. Unlocks follow the rewards' codes against `profile.json` (chapters ended, the ending, every treasure / relic found). Tests `Menus.ExtrasRingCategoriesAndUnlocks`, `MenusReal.RawImagesAndPdaArt`.
- Physical pressure plates (script base 3938: `multibody` 1, `joint` 17, `limit` 3 / `multibody` 79 ranges): weight on the plate (Lara, push blocks, loose rigid bodies) drives its prismatic joint down at a fixed 60 Hz rate, entering a range runs vt 34 (pressed id 8 / released 12) as the original; joint position saved. Rigid-body grapple targets (`*_rb_grapple*`) fall when pulled (l1_kraken_entrance snake head onto plate 752); `portablebase` objects (ms_pt_weight_c) are carried with interact and set down. Unblocks l1_kraken_entrance gate 743 (snake head + weight on 753 + switch 748), Baldr's tomb plates 219/221/222 and the l3_chapel plates 4832-4834. Tests `ProgressionReal.CriticalGates` (new cases), `GameReal.PressurePlateIndependentOfRenderRate`, `ProgressionReal.ChapterSixShipDoorsOpen`.
- Menus: the main menu centre is RESUME GAME (122) when an autosave exists and TREASURE HUNT (49) once the game is finished, as the original. ou-game autosaves (slot `autosave`) at chapter starts and checkpoints of a game started from the menu; `profile.json` (`save::Profile`) records chapter ends and the ending (credits.bik, then the main menu). Treasure Hunt starts l1_seatop keeping what was found (saved as `treasureHunt`) and enables the PDA's REVISIT LOCATION list of chapters. Tests `Menus.MainCentreTreasureHuntAndRevisit`, `Progress.ProfileAndTreasureHuntSave`.
- Enemies: Thailand's nagas spawn (`naga_red` / `naga_green`: 29 placed in l2_norsehub / l2_puzzleroom) with their bite records, the green naga's spit (`spit_attack`, 150) and tranquilizer sleep; nagas and spiders placed on walls and ceilings cling there (drawn with their intro tilt) until they see Lara or are shot, then drop, land and hunt; viking / mayan / yeti / panther thralls regenerate as the original's death record says (tru.exe 0x620380 / 0x67ED20): bullets, blows and grenades only knock them down at full health for 15 / 15 / 7 / 13.3 s, they get back up (`death_reanimate`, `regenerate_01`, `death_thrall_regen`), and only Mjolnir (hit class 13 / type 3, from the ammo records) kills them for good. Replays `thrall_regenerate.txt`, `naga_drop.txt`, `spider_drop.txt`; tests `AiReal.NagasClingDropBiteSpitAndDie`, `AiReal.SpidersClingDropAndBite`, `AiReal.ThrallsGetUpUnlessMjolnir`; survey of every unit's enemies in docs/GAMEPLAY.md.
- Weapons: the assault rifle (wp_assault_rifle / pr_akriflebullet: 30-round clip, 27 / 27 / 21 damage, 3-frame refire, reserve 300 / 210 / 120 by ammunition capacity) and the tranquilizer gun (wp_tranq / pr_tranquilizerdart: one dart, 500 dose, reserve 25 / 15 / 10) with Lara's combat_rifle_* clips; darts put cats to sleep (sleep_start / loop / end) instead of hurting them; HUD icons 100 / 101; per-chapter secondary from the units' weapon objects (Mexico tranquilizer, Andaman Sea rifle, ...) with every secondary full at a chapter start; ammunition from wp_* / wp_akrifle intros and armed enemies' bodies; weapons, clips and reserves saved; `--weapon rifle|tranquilizer`. Tests `CombatReal.RifleAndTranquilizerClips`, `CombatReal.PoolRifleAndTranquilizer`, `Save.CombatAndRevealRoundTrip`.
- PDA: SONAR MAP (the area's map meshes with the original's grid look, Lara / bike pawns, free camera, reveal of where Lara has been, saved), WEAPON SELECTION (secondaries with reserve / max, EQUIP without refilling, the weapon's 3D model on the grid panel) and INVENTORY (backpack, gear, weapons, treasures with pictures, models and descriptions), drawn on the CPU so GL and Vulkan match. Test `Menus.PdaWeaponsInventoryAndSonar`, `PdaReal.SonarMapFrameRevealAndModels`.
- Menus: filled Load / Save slots as the original: the used-slot icon carries its number, the selected slot opens a panel with the save name (cut with "..."), "<AREA>:" and level title (locals 386-407 by unit, `ui::levelTitle`), time and date; the autosave is named "<AREA> - <TITLE>" and cannot be overwritten (17); new saves are `savegame-<n>` ("Savegame <n>"). Test `Menus.SaveSlotsAndLevelTitles`.
- Menus: the original YES / NO confirmation dialogs (box 106, bars 107 / 108, NO selected, Esc ignored): QUIT GAME (494), loading a slot (12), START NEW GAME from the pause menu (154), overwriting (16) or deleting (10) a save. Test `Menus.ConfirmDialogs`.
- `ou-game --fx on|off` (config `graphics.effects`, default on): off starts no original effect (particles, ribbons, lightning, glows, effect lights, screen filters) and skips the effect draw, keeping instance fades and the clips' sounds; with `--frames`, ou-game prints the mean / p95 wall time per frame. Effects cost 0.04-0.2 ms (Vulkan) / 0.13-0.4 ms (GL) per frame at 1080p in l6_ship_exterior, l5_valaskjalf and l2_junglehub (docs/formats/EFFECTS.md "Performance"). Test `FxReal.LaraRibbonsAreOnUnfiredEventsAndVisualsOffStartsNothing`.
- progression: docs/PROGRESSION.md (per-chapter routes, gates and their status, remaining blockers) and `ou_gates_tests`: `ProgressionReal.CriticalGates` places Lara at 19 critical-path gates (switches, push blocks, grapple pulls, trigger volumes / planes, all chapter ends 0-6), performs the original interaction and asserts the door / uber / block / cinematic / chapter change; `GateSweep` (OU_PROGRESSION_SURVEY=1) runs all 289 candidate gates found in the data; `Survey` and `DumpScripts` (bytecode dump) research tools.
- scripts (progression fixes): plane vs volume follows the script's native base (l3_main_hall 4128/4129 are plane scripts): the prologue now ends through 4129 → cinematic 010 → chapter 1 (it could only end through 4137 → chapter 4); cinematic vt 63 only preloads (only vt 57 plays), so preload volumes 1082 / 4137 / 7566 no longer end chapters early; unit callbacks vt 11/12/13 (player enters a stream unit / level load, unitref 0 equality), listener-only unit scripts, `instance` 26 placing Lara on an object, SSEQU on a completed native resumes after the call: the Mediterranean ending now runs as the original (plane 1074 → l1_cine_ship_sinking unit script plays 1005); the Thailand ending's BeatLevel plane 2542 → volume 2564 → chapter 3 works; `health` 3 (heal), `unlockable`, `cinematic` 0/2 bound.
- Instance fades (effect class 7, commands 0x21 / 0x22, tru.exe 0x52C920 / 0x5B55D0): picked-up treasures, relics and health packs fade out over their record's 35 frames before vanishing, as in the original, instead of disappearing at once; keys and other script objects with fade clips fade too. Both renderers draw a fading object through the translucent pass (opaque materials alpha-blended, no depth writes; `FrameOptions::meshOpacity`); its glows fade with it. Tests `Fx.InstanceFadeClass7Curve`, `FxReal.RewardPickupFadesOut`.
- audio: animation-event sounds (event records info&3 0/3, tru.exe 0x5B99C0 / 0x5B2820): Lara's footsteps / efforts by surface material, combat reload / equip from the weapon objects' lists, enemy vocals, weapon fire and bullet impacts, motorcycle mount clips, switch / door clips; SoundPlex MaterialList / Selector / Envelope / Reaction nodes; bike engine (motorcycle DTP 13589 Reactions on rpm); script `music` natives request tracks by slot (pool -> ragnarok room switches to l4_staircase_upper_mus_01 on soundvolume 5674), replacing the volume-name heuristic; natives on null receivers skipped as in the exe, messagechannel Send without subscribers no-op; cinematics restore music/sfx volumes (not the cinematic volume); hard-coded footstep / shot waves removed; tests SoundPlex.ReactionAndEnvelopeShapeVolume, AudioReal.MaterialListAndEngineReaction, ScriptRealData.RagnarokVolumeRequestsStaircaseMusic
- game: Mjolnir (`wp_thorhammer` / `pr_thorbolt`) as Lara's weapon: acquired by larabase 37 at the end of l5_valaskjalf's 250_val_hammer (carried from chapter 6), Change Weapon cycles pistols -> secondary -> hammer (0x704930); fire throws a bolt (1000 damage, no clip) on the swing's frame 10, lock + interact ground pound knocks enemies back; original mounts (Lara markers 5 / 31: left hand, back), the hammer's `fire` / swing effects (class 3 bolt to the target, bullet_hit_thor), HUD icon 97; under-water fire records (+0x84) for every weapon; `ou-game --weapon thorhammer`; tests Combat.MjolnirCycleSwingAndGroundPound, StreamReal.ChapterThorGear; replay tests/replays/mjolnir_thralls.txt (l7_yggdrasil_hall01)
- audio/script: unit scripts (Level+0x70 DTP +0x1C0) start with their unit, so help-on-demand conditions are set: l1_seafloor volume -> `hint_05`, T/Y play `sc_01_05_hint/answer` with subtitle; soundvolumes track Lara (triggervolumebase Add) and get vt 58/59 on enter/exit, writing music variable 0x7D (pool -> ragnarok: 0 -> 8); symbol local initial values, string locals stay strings, instanceref receivers held as object values, reverb/experience-menu natives; test ScriptRealData.SeafloorVolumeSetsHelpCondition
- Original ribbons and lightning (effect classes 1 and 3): ribbons follow their owner's segments; weapon tracers run from the muzzle to the hit; Thor's-hammer bolts, the Valaskjalf door beam, light shafts and sun-glare beams draw as jittered camera-facing bands (docs/formats/EFFECTS.md "Ribbons", "Lightning and beams"). Every effect command tru.exe dispatches is listed with its use in the data ("Commands and classes"); the original has no decals.
- Switches, doors and uber objects run their animation clips' effect events (sparks, dust, light switches) like characters.
- Remaining screen-filter parts: tints (Lara burning, pickups), sun-glare filters by screen position with an occlusion fade, PCFeedback (zoomed / turned scene trails: Lara's damage, death, adrenaline, fireballs) and PCNoise (film grain: cinematics, panther thralls) in the GL and Vulkan post pass.
- Line emitters scale their rate by line length (def +0x164, tru.exe 0x5386F0); point sets are centred and run as event sequences as in tru.exe 0x53F430.
- Original screen filters (class-5 effects, command 0xB): filter resources (DTP rtype 16) summed by weight (fades, radius around Lara) into tru.exe's ColorDOF (scene / overlay curve matrices, tinted blurred overlay, depth curve) and Finish (blurred scene added: bloom) effects, drawn in the GL and Vulkan post pass. The burning-manor corridor now has the original's strong amber glow on the walls and Lara near the fire; Lara's death / damage clips, pickups and explosions run theirs.
- PLAYER TAILORING now changes the game, from tru.exe's five tailoring levels and generalbank's difficulty table: Casual Explorer / Tomb Raider / Master Survivalist set Lara's max health (1300 / 1000 / 800, her health keeps its fraction), enemy health (each enemy's own three-level health block), ammunition capacity (uzi 400 / 240 / 160, shotgun 90 / 72 / 42, speargun 40 / 25 / 15, grenades 10 / 6 / 4) and the time for saving grabs (3 / 1.67 / 0.5 s). Falling up to twice as fast as a normal grab allows now catches a ledge one-handed; jump pulls Lara up before the time runs out, else she falls. The levels are saved with each game (test `Tailoring.PresetsScaleHealthAndCapacity`).
- In-game settings persist: volumes, subtitles, combat reticles, helper buttons and training text (new `game` section of config.json), look Y inversion and brightness are written back to the config ou-game was started with and read at start; the launcher keeps what the game changed instead of overwriting it on Play.
- Material particles and unit FX point sets: particle defs with a material (`+0x168` / `+0x16C`) draw as soft additive flipbook flames (depth fade) or screen-space refraction of the scene (heat haze, muzzle distortion) in GL and Vulkan; the unit data's FX point sets (+0x120/+0x124) start their effects, so the prologue corridor fire burns on the rubble (docs/formats/EFFECTS.md "Material particles", "FX point sets"); test `FxReal.MaterialParticlesAndUnitPointSets`.
- Original glows and effect lights: class 2 glow records (muzzle and impact flashes, lamp glows, sun glares, light rays) drawn as sprites with their colour cycles, growth, fades, facing threshold and depth bias, untextured ones with `particle.drm` texture 130; class 6 effect lights (muzzle flash and metal-impact lights) lit through 4 reserved scene-light slots, endless ones of placed objects as scene lights with their light DTP; effect-map and stop-by-id commands; every weapon's ammo hit objects are preloaded so their sprites no longer draw white after a shot, GL + Vulkan (docs/formats/EFFECTS.md "Glows", "Lights").
- Grapple: pulling levers, statues and other movable targets (hold E: the target's own script handler runs), rappelling on walls (up, down, kick off) and wall-running along the rope's arc, also from the ground; swinging onto a floor lands Lara, and on the ground she stands holding the rope instead of being dragged. Tested on l4_trailstart, l2_norsehall, l2_puzzleroom, l1_kraken_room and l5_valaskjalf (replays in tests/replays).
- Free climbing uses all five of Lara's hand stances (the hold's type picks one) and plays the original hold-to-hold transition animations when she moves between holds of different types.
- Reveal cameras: unit camera splines (unit data +0x68/+0x6C) decoded and played like tru.exe's AutoSplineCamera — Hermite camera track with key times / ease curves / constant speed, slerped key orientations or a look-at target track (may follow Lara), FOV events, pause and spline-switch key events, dispatcher done callbacks; `autosplinecamera` 0, `cameraspline` 0, `gamebase` 52/43 (camera switch / current type), `larabase` 56 (Lara's stick zeroed while a reveal camera plays), `microphone` 1-7; 0.5 s blend back to the orbit camera. Engine-created globals objects (type 74 etc.), `instance` 27 GetUnit, clock alarm callbacks (corebase prototype 25), enemybase 18/27, gamebase 2/23/24/30. Script survey 265 -> 183 handler stops (`GameReal.RevealCameraPlaysUnitSpline`).
- Original combat and animation-event effects: muzzle flashes from the weapon objects' `fire` clip events at their muzzle markers, bullet impacts from the ammo's hit object (`bullet_hit`, ...) picked by the hit surface's collision material (stone dust, sparks, water spray, blood on bodies), casings as small sprites, and Lara's / enemies' clip events (footstep dust, splashes) on their posed bones, GL + Vulkan; the placeholder line muzzle flashes/impacts are gone (docs/formats/EFFECTS.md "Animation events and combat").
- Spline movers: intro +0x68 paths (Bezier/Hermite position, slerped rotation, 30 Hz keys) move their objects with the original play modes (once, loop, loop count, ping-pong, clip, play-to-key, key-range callbacks) and all `spline` script natives; moved objects with collision carry Lara. The l7_yggdrasil_end Natla movers and l1_seafloor fish now move.
- Script VM: array opcodes (DREF/BOUNDS) and thread blocks (TSSTART/TPSTART/TEND, run inline); `playersensor`, `instance` 18/21/23, `modifiable` 1, `unitref` 2 and `larabase` 25/27/29/55/56 natives. Script survey stops 472 → 265 (with more code now reached).
- Script function arguments are placed at their prototype byte offsets (from 0) instead of after a `this` slot; handlers that read their arguments (e.g. Lara's reveal control toggle, mover PlayFromKey) got the object's own id before.

### Fixed
- Neighbour stream units are drawn only through their portals, as tru.exe binds stream portals as scene portals (0x5CEC60 / 0x5CF070): each loaded unit gets a screen scissor from its projected portal quads (GL and Vulkan scene, pre-pass, screen-reader, water and FSR-mask passes; shadows and ray tracing unchanged); units seen through no portal are not drawn. l1_cineseatop (relocated by (−166366, 0, −2), its portal a quad in l1_seatop's sky) no longer floats its dome and yacht over the ch1 sea. Test `PortalClips.NeighbourSeenOnlyThroughItsPortal`.
- Enhanced water under water: the post pass no longer hazes the submerged scene (exp(-0.0009 d) into the tint up to 92%); it adds thin red-first absorption over TRU's own unit fog and fainter caustics, so l7_arctic_sea's ice and rocks and l1_seafloor's ruins stay visible as in the original.
- Script VM: START with a function word calls it (tru.exe 0x57CE50 switch case 0x76 = op − 1), so subclass state 0 runs the base constructor; CALL3 (0x68) is a virtual this-call (base templates reach the subclass's reveal vt 64 / trigger vt 72); inline BOOL/INT/FLOAT member defaults are applied to every instance. Consequences: ship hall doors open on modifiable 1 (vt 54) and close on 2/3; gamebase 53 switches cameras as 52; the l1_kraken_room reveal keeps Lara's control (its flag +42 = 1). Uber object parser no longer rejects ma_uo_shadow_pillars / ms_uo_kraken_door_oil (unused query table dropped, per-read bounds on sections).
- Chapter 6's script-less ship hall doors (l6_ship_upper_hallway_a/b) stand open.
- Enemies: a clip change made by a hit between ticks (hit reaction, death, knock-down) now restarts the enemy's pose; before, killed enemies kept playing their previous clip on screen. Thralls (stagger damage 0) no longer replay a full hit reaction for every round, which kept them pushed back from Lara under pistol fire; a running hit reaction is not restarted by further hits.
- Open sea is water: water volume boxes come from each `watervolume` intro's data (half extents +0x54, rotated with the intro; tru.exe 0x5D7130 / 0x69D350), so Lara swims at l2_cliffclimb, l1_seatop and l7_arctic_sea instead of falling through; the box top is the surface (l4_pool 2661.5). Freshly loaded units get their objects' colliders before Lara's first tick (the l2_cliffclimb start stays on the yacht deck below sea level). Test StreamReal.OpenSeaWater
- Chapter starts compared with the original under Wine (outfit, position, nearby enemies; docs/GAMEPLAY.md "Chapter starts vs the original"): sharks only notice Lara while she swims, so l2_cliffclimb's sharks no longer leave the sea and land on the start boat's deck; the wetsuits no longer wear the diving mask on dry land (it goes on when Lara swims, the stowed gear stays hidden, as the original's draw-group mask). Every chapter's outfit was confirmed as each start unit's (the casual outfit an earlier capture showed in Thailand came from the original carrying the prologue's checkpoint outfit into a debug level change).
- Lara no longer wears Thor's gauntlets and belt before she has them: the outfit models' gear primgroups (draw groups 10-12) start hidden and only Lara's own gear scripts (instance native 61, carried `g_*` objects) show them; state saved; a chapter start gives Lara the gear she carries by then (both gauntlets and the belt from Jan Mayen on, as the original does); checked against tru.exe under Wine that carried gear stays hidden in every chapter. Script INT/FLOAT/BOOL member defaults (stored inline in the member record) are now parsed; instances do not apply them yet.
- Lara's hand is no longer a big white glove in the Mexico outfit (`lara_jungle_heavy`, e.g. l4_ballcourt; OpenGL and Vulkan): that outfit keeps one of Thor's gauntlets as a model of its own, and hiding the gauntlet left an empty model that was drawn whole and untextured. Such models are now dropped; a test checks every outfit's visible parts have real textures and materials.
- Particle effects no longer depend on the frame rate: emitters' camera-range check used the last rendered (in-between) camera, so at different frame rates different effects spawned; it now uses the game tick's camera. Audit of every simulation path for frame-time use (docs/GAMEPLAY.md "Timing"): physics, movers, scripts, enemies and effects all run in fixed 60 Hz ticks, checked bit-identical tick by tick on real puzzles at 24-1000 Hz and irregular frame times; render rates dividing 60 Hz (120, 240) now land exactly on each tick.
- The sea is no longer white at the l1_seatop and l2_cliffclimb starts (OpenGL and Vulkan): TRU's water materials read the back buffer and depth buffer, which are now copied after the opaque scene and fed to them, so the sea shows refraction, reflections and depth fade.
- The l2 elevator only starts when Lara pulls its switch: objects now start in state 0 of their script, as the original does, and switches whose script handles the use itself get it.
- Scripted screen fades (fade to/from black) are now drawn in OpenGL and Vulkan.
- Lara can no longer free-climb any wall: she now only climbs where the level places the original's free-climb holds (eight areas, such as the Thailand cliff climb), and stops where the holds end.
- Much higher frame rates in busy levels (Vulkan): l4_ballcourt at 1440p went from about 22 to 45 fps. Enemies the camera can't see are no longer re-skinned every frame, the original shaders' lighting variants are compiled while the level loads instead of when materials first come into view (which also removes stutter), and animated characters' vertex uploads no longer stall the GPU.
- FSR is now faster than native rendering (1440p: Quality 16.4 ms and Performance 15.0 ms per frame against 19.6 ms native; 4K: 20.8 / 17.8 ms against 28.1 ms), and frame generation no longer halves the real frame rate: it now nearly doubles the frames shown (1440p Quality: 97 per second from 48 real ones; before, 26 from 13). Torch and other effect sprites, water splashes and rain/snow are now marked for FSR so they should ghost less. Fixed Vulkan validation errors with frame generation on.
- Faster again, same image: l4_ballcourt at 1440p 50 → 67 fps native, 59 → 83 fps with FSR Quality, 65 → 94 fps with FSR Performance (4K: 36 → 44, 47 → 62, 55 → 77), 111 → 151 shown frames per second with FSR Quality + frame generation; l4_pool 269 → 445 fps. The sun shadow map skips objects outside each shadow cascade, animated objects' ray-tracing updates are batched, visible enemies are animated on several CPU cores (OpenGL too: 51 → 65 fps), and all original-shader pipelines are built before the first frame instead of when materials come into view (no stutter even on a fresh install). Levels load faster (l4_ballcourt 19 → 13 s). With FSR, textures are now sampled at display-resolution detail (negative mip bias) instead of looking blurrier than native.
- Vulkan with ray tracing no longer hangs the GPU (device lost) on the first frames of l4_ballcourt, the l1_kraken_room spawns and other views: the original shaders could start shadow rays from non-finite positions, which the Vulkan spec forbids and RADV hangs on; such pixels now take no ray. Also fixed three Khronos synchronization-validation hazards in the water/depth copies (MSAA depth resolve, and the colour reload without MSAA as with FSR). New ctest `game_vulkan_rt_smoke` runs both spawns with RT.
- Vulkan no longer loses the device (crash) entering l4_pool, and no longer writes to freed GPU memory in water levels (l1_seatop, l1_seafloor, l7_arctic_sea): the Enhanced water ripple texture was kept across a level change while the memory under it was released.
- The sea is drawn again in OpenGL (l1_seatop, l2_cliffclimb and other TRU water): the water pass had been dropped, leaving a grey-beige seabed instead of the sea; its refraction now also reads the right (not upside-down) part of the screen.

### Added
- Original particle effects (torches, splashes, ambient fx objects): the objects' own GenericFXObject particle definitions and birth events are simulated at 60 Hz and drawn as sprites in OpenGL and Vulkan, with the original depth bias and HInfo marker emitters; fx proxy boxes are no longer drawn (docs/formats/EFFECTS.md). `ou-game --camera X,Y,Z,TX,TY,TZ` fixes the view for screenshots.
- AMD FSR upscaling and frame generation (Vulkan): the launcher's Upscaler setting (or `--upscaler fsr`) renders the 3D scene at a lower resolution and lets FSR 3.1.6 rebuild a sharp full-resolution image (Native AA, Quality, Balanced, Performance, Ultra Performance; adjustable sharpening); menus and HUD stay at full resolution. Frame generation (`--frame-generation on`) shows an extra generated frame between real ones for smoother motion. Built from AMD's FSR SDK 2.4.0 (MIT); FSR 4 is not possible on Linux (AMD ships it only as Windows DLLs). OpenGL is unchanged; off by default.
- Flashlight and sticky grenades. L (d-pad left) toggles Lara's personal light: the original's omni light everywhere, plus its long spot beam in the levels whose data asks for it. R (d-pad down) throws a sticky grenade at the locked target or where the camera points; it sticks to walls and enemies and goes off after four seconds, hurting everything (Lara included) within the original's blast radius and pushing loose objects. Lara carries six; the HUD shows the grenade row and lights the d-pad item. Both are saved.
- Level scripts now run their state machines: a script that switches state starts that state's code, and several handlers of one object run side by side as in the original. Script calls on enemies and enemy generators (enable, disable, spawn, kill, behaviour) reach the enemy system, scripted damage hurts enemies, and the l1 Kraken room's tentacle commands run. Script handler stops in the all-level survey fell from 404 to 314.
- Enhanced water, atmosphere and weather (on with the Enhanced preset, each switchable in the launcher or with `--water-detail`, `--atmosphere`, `--shafts`, `--weather`): water gets rolling swell and flowing currents, glittering sun glints that disappear in shade, steadier reflections with a sky fallback and reflections of nearby torches; F7 / `--water-debug` cycles water debug views. Height fog and ground mist settle into valleys and stop at the water surface, and sunlight streams through foliage and around buildings. Snow falls on Jan Mayen and in the Arctic and Himalaya levels and rain on the Andaman Sea ship where the original has them, hidden under roofs; rain leaves splash rings on the ground. The Original preset is unchanged.
- The pause, save/load, options, player tailoring, PDA and loading screens now look like the original's, drawn with its own art and font at layouts measured from the Windows game. Pause is the main menu's ring with RESUME GAME in the centre; LOAD GAME and SAVE GAME open the original's second ring of save slots on the right (page arrows, four slots per page; Backspace deletes a save). GAME OPTIONS, AUDIO/VISUAL and VOLUME SETTINGS are the original list screens with their sliders and selection bar, and they work: combat reticles, view inversion, subtitles, brightness, and SFX, music and cutscene volume. START NEW GAME first asks for the PLAYER TAILORING preset. Key 1 opens the PDA (Croft VX 2 frame, picture windows, AREA INFO with this chapter's relics and treasures found out of its total, FIELD ASSISTANCE playing Lara's hint or task). Chapter loads show the original loading screen with the chapter's title and story.
- The original in-game HUD, drawn with the game's own art at the original layout: Lara's health silhouette (coloured by health) and meter, the adrenaline bar (which doubles as the breath bar under water, replacing the old AIR bar), the current weapon with its clip rounds, and the health-pack/flashlight/weapon/grenade d-pad. Each group appears when it matters (damage, weapon drawn, d-pad use) and fades out after a few seconds. Lock-on reticles and the grapple target marker use the original reticle art; pickup and save notifications, chapter title cards and subtitles use the game's font. The HUD stays inside a 5 % safe margin at any resolution, including ultrawide.
- In-game sound events: ambient sound emitters placed in the levels now play as Lara approaches and stop as she leaves, level scripts start their music stingers, effect and Kraken sounds, Lara gasps when she runs out of air, and T / Y (Hint / Answer) play Lara's help-on-demand line with its subtitle once a level has given a hint. Gameplay subtitles use the same two-line display as cutscenes. Script-set music variables now drive the music mix.
- Lara wears each level's own outfit, as the original picks it from the level data: casual at Croft Manor, the warm wetsuit in the Mediterranean, jungle outfits in Thailand, Mexico and on the Andaman Sea ship, the snow gear on Jan Mayen and the cold wetsuit in the Arctic. The outfit changes with the chapter, is kept in saves and is the one cutscenes show (skeleton, hair and sounds from the outfit too).
- Configurable controls: every gameplay action (move, walk, sprint, jump, drop, interact, draw, fire, aim, switch target, weapon, health pack, grapple, quick save/load) can be bound to any keys, mouse buttons, gamepad buttons or triggers in `config.json` (`controls`) or on the launcher's Controllers tab, which captures the pressed input. Also mouse sensitivity and inverted look. Defaults are unchanged.
- Saves now include the enemies: every enemy's position, health, animation and AI state (also in streamed-out areas), fired spawn generators and the checkpoint's dead set. Loading no longer revives enemies you killed or resets ones mid-fight. Older saves still load (their enemies stay as they are).
- More level scripts run as in the original: timers (clocks), screen fades, death volumes and kill planes that hurt Lara, ledges that scripts switch off, objects scripts remove, triggers that wait for another area to load, and scripts that touch objects not loaded yet. The three chapter ends that only scripts reach (the sinking ship, the Croft Manor fire, the Natla ship) now run their real trigger scripts. Fixed a hang when two triggers linked to each other.
- Lara's motorcycle: the bike waits where the original parks it (Mexico's trail start, Jan Mayen). Press E beside it to get on with the original mount animation, then ride with the move stick (forward throttle, back brake/reverse, left/right steer) and Space to hop; slopes, steps, ramps and jumps follow the terrain, big drops hurt as in the original (its fall-damage numbers), and riding into enemies knocks them down. E near standstill gets off. Steering and top speed come from the bike's own data; acceleration and braking are approximations. Wheels spin and the handlebars turn, the camera follows behind the bike, the first ride in Mexico plays "Lara's new bike", and saves keep the bike and whether Lara is on it.

## [0.9.0] - 2026-10-28

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- The main menu now reproduces the Windows game's: its own art and font from `generalbank.drm` (glyph overlay, ring shadow, discs, icons, label bars, footer lines) at the layout measured from the original running at 1024×768 and 1920×1080, the full item set (PLAY GAME in the centre continues the newest save; START NEW GAME, GAME OPTIONS, LOAD GAME, SAVE GAME, AUDIO/VISUAL, EXTRAS, QUIT GAME on the ring), the original navigation (Left/Right between centre and ring, Up/Down along it), selection growth and label fade, the "Return SELECT" prompt, the "only in gameplay mode" message box for SAVE GAME, and `medsea_loop.bik` fitted to the window width behind it. Widescreen keeps the 4:3 layout centred, as the original. The pause menu uses the same radial art. EXTRAS (rewards) is not ported and shows "Unavailable".
- Native uber-object command dispatch and section state: the Kraken tomb door opens through its original command, and the l2 adrenaline elevator now moves its collision and carries Lara using the actual `falling` animation travel. Unit startup waits for all intros, and added the observed `instance` and two-argument `modifiable` bindings required by the elevator chain.
- Terrain-group SetEnabled/IsEnabled now reach the addressed streamed unit and preserve group state in merged collision, so trigger planes can enable or disable the terrain Lara queries.
- Script-controlled lights now enable/disable their rendered unit lights and invalidate the streamed scene. Added the original health getter and persistent `gamebase` global-byte get/set/add/subtract, allowing the l2 tutorial trigger and cinematic scripts to complete without unsupported-native fallbacks.
- Uber state-thread initialization now completes, duplicate command IDs retain member identity, and translational/rotational clip travel drives moving collision. The Mexico hallway ramps raise through their real `raising` animation; a real-data regression covers the second same-ID command.
- Added instance Reset, engagement selection, and hidden-state natives. Hidden intros are removed from the streamed render scene, visibility changes trigger rebuilds, and hidden/engagement state survives save/load.
- Added the original `unit.fn15` post-effect scalar binding; observed zero-valued reset calls now complete instead of falling back.
- Native SCMD script VM for common scalar opcodes, arithmetic, raw-word branches, nested/virtual calls and instance type checks. Real intro handlers now run with `instanceref`, `unitref`, `globalsref`, sticky boolean/integer and modifiable bindings; the Croft Manor electric switch opens its door through the original bytecode. Unsupported paths keep the previous static-link fallback.
- Level scripts now compare, copy and convert constant strings, preserve object references across moves, suspend on SLEEP/WAIT and resume nested handlers on later game ticks, and run sequential calls without returning to the parent handler. `MOVEU` copies the eight observed native value layouts at their actual widths. Dirty scalar and string script fields survive save/load.
- Script construction and WAIT-based multibody polling loops run for level objects. Native `multibody` enable/limit/read/drive calls connect to the hinge solver: the Mexico ballcourt pole lever now turns and its original script drives the door at twice the lever angle instead of using the old open-fully fallback. Also corrected SCMD local byte addressing, move stack order, CALL3 receiver semantics and null-call continuation.
- Added `playerref` lookup/loaded wait, loaded `instanceref` waits, dynamic instance property get/set and native instance-interface getters. Lara's actual type-205 script is returned to scripts, and dynamic properties persist in saves.
- START now launches a fresh fiber at the next statement boundary with clean locals/stack and returns to the caller when it finishes, instead of dropping the fiber. Real `l2_shrineroom` and `l2_towerroom` constructors now reach their field initialization.
- Every scripted intro, including cinematic objects, now reaches the runtime. Added native message-channel delivery, checkpoint events, target-load waits, sticky floats and additional instance/sensor/marker interfaces; original constructors continue through those calls instead of falling back to simplified links.
- Rail slides: type-8 markup now attaches from ground or air, accelerates downhill along the real polyline, and detaches on jump, drop or the endpoint. Verified on Valaskjalf rail 1562 in a real-data test and a rendered native descent.
- Sharks now spawn and swim in 3D using their original locomotion, bite, hit and death/floating clips. Restored 6 Mediterranean and 4 Thailand bluesharks plus 8 Arctic Greenland sharks; verified a Thailand shark chasing, biting and dying. Bite damage remains inferred because shark DRMs have no attack records.

## [0.8.0] - 2026-10-27

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Ladders, pillars and perches: Lara climbs ladders with the original animations (push into them, climb off at the top or bottom, jump off), rotates around pillars, and balances on perches before jumping off. Verified on the sinking ship's ladder in chapter 1. Object-DRM markup was investigated: no extra traversal markup exists in this data.

## [0.7.0] - 2026-10-27

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Grapple: G (or the right shoulder button) throws at the original `*_ei_grapple_*` anchors — a crosshair marks a hookable target. Lara swings on the rope with stick pumping, climbs up/down it (E / Shift), and jumps off with her momentum (Space or G/Ctrl to let go). Rope and target rendering, line-of-sight and range checks. Wall-running and pulling objects are still to come.

## [0.6.0] - 2026-10-27

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Free climbing: Lara now climbs the original game's climbable rock faces (the walls whose collision faces carry the climb flags, e.g. the cliffs in `l2_cliffclimb` and `l1_baldrsstairs_a`) with the original DICE animations. Push into a wall to attach (or fall onto it), climb up/down/sideways with the stick, climb onto the top, jump off (Space) or let go (Ctrl/C). Ledge and pole grabs keep priority.

## [0.5.0] - 2026-10-27

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included. Enhanced water is now on by default (Vulkan or OpenGL).

### Added
- Enhanced water shading in both renderers (`--water original|enhanced`, `graphics.water`; the enhanced preset uses it, the original preset keeps TRU's own water shaders): animated waves, screen-space refraction with depth-based absorption, screen-space reflections with Fresnel, sun glints, shoreline and crest foam, caustics on the pool floor, and an underwater fog/caustics view. Written for this project (no third-party water shaders).
- Water reacts to the world: a deterministic ripple simulation spreads rings from Lara diving in, her surface swimming and wading, nearby enemies and moving objects, and gunshots hitting the surface, with ballistic splash droplets. Original water rendering is unchanged.
- Oxygen: an air meter while Lara's head is under water (AIR bar next to the HUD), refilling at the surface; when it runs out she takes drowning damage until she surfaces or dies. Rates are inferred (45 s of breath), not yet read from the original executable.

## [0.4.0] - 2026-10-18

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included. Now defaults to Vulkan + original shaders + ray-traced sun shadows + 4x MSAA.

### Added
- Original Fidelity shading: level geometry now draws with Tomb Raider: Underworld's own shaders, translated from the game's Direct3D 9 shader bytecode to OpenGL and Vulkan at load time — baked light maps, the original multi-layer terrain blending, fog, the level's ambient and sun light, wind-animated foliage and environment reflections. Choose with `--shaders original|generic` or `graphics.original_shaders` (original is the default). Cube-map textures now load. `ou-asset shaders` surveys and `ou-asset shader-dis` disassembles the game's shader libraries.
- Object collision and physics doors: doors and push blocks now block Lara (and enemies and the camera) with their original collision boxes, and stop blocking once they open; the Mexico ballcourt's lever-driven door swings open on its hinge when Lara uses the pole lever; Lara is carried by objects she stands on.
- Optional hardware ray tracing in the Vulkan renderer (Enhanced preset): `--rt shadows` for soft ray-traced sun shadows (alpha-tested foliage included, no distance limit), `--rt full` adds water reflections; `--rt-quality low|medium|high`, config keys `graphics.rt` / `graphics.rt_quality`, status in the overlay. Falls back to the shadow map on GPUs without ray queries. `ou-game` now takes the graphics flags too (`--preset`, `--msaa`, `--shadows`, `--fxaa`, `--hdr`, `--rt`, `--rt-quality`).
- In-engine cutscenes: the 53 cinematic streams are decoded (camera with field of view and cuts, Lara's and the other actors' animation) and play in `ou-game` with their sound track and subtitles; chapter-closing cinematics play before the next chapter, script-triggered ones where the level activates them; Esc skips; `--cine NAME` plays one cutscene.
- Lara's combat: health packs (H / d-pad up: heal 640, 2 s cooldown, uses the packs she picked up), the uzi, shotgun (7 pellets) and speargun (also under water) with original stats, clips, reserve ammo and reloads, weapon switching (X / d-pad right) with each weapon's equip / unequip animations and models, hit reactions when enemies strike her, and adrenaline head shots (fill the meter by damaging enemies, then lock on close and press E: time slows, steer the pip into the reticle and fire). `ou-game --weapon uzi|shotgun|speargun` gives a secondary weapon for testing. Grenades are not in yet.
- Enemies: poachers now fight with rifles (bursts with the original shot count, spacing and damage, line of fire, reloads, rifle-butt melee) and bats fly at Lara and bite; every enemy sees and hits with its own data (sight cones, per-attack damage) instead of guessed values and dies with a hit-direction / head-shot / running death animation. Enemy shots draw tracers. Sharks are not in yet.
- Best look by default: the game, viewer and launcher now start with Vulkan (falling back to OpenGL with the reason logged when no Vulkan device works; `--renderer auto|opengl|vulkan`), the Enhanced preset (original TRU shaders, 4x MSAA, sun shadows, 16x anisotropic filtering) and ray-traced sun shadows on GPUs with ray queries (`--rt auto`). `--preset original` keeps the purist look. New brightness setting (`--brightness`, `graphics.brightness`, launcher), like the original game's brightness option.
- Sun shadows and ray tracing now work inside the original shaders: the level's real sun casts the shadow-map or ray-traced shadow onto the original terrain and foliage shading, and `--rt full` water reflections show on the original water shader. The shadow map is cascaded (three cascades out to 16000 units) instead of one map ending 8000 units away, in both OpenGL and Vulkan.
- Launcher: the Graphics page now has renderer, preset, ray tracing (+ quality), MSAA, sun shadows, shaders and brightness; the main **Play** button starts the game (main menu) with these settings, **Viewer** opens the level viewer.
- Original lighting: the levels' own point and spot lights (torches, lamps) now light the original shaders — positions, colours, radii, falloff curves, spot cones and torch flicker from the level data, each object getting its own nearest lights as the original engine does — so torch-lit interiors such as the opening bedroom are no longer near black. The sun's dappled-light cookie texture is applied in the levels that have one. Lara, enemies and cutscene actors now use their original shaders too, lit by the level ambient, nearby lights and the sun.

### Fixed
- Natla's and Amanda's faces and hands no longer render green (a detail normal map was taken for their skin colour).
- Rotating doors and other rigid moving objects, guns and cutscene props now turn their shading normals with them.
- Ray-traced alpha-tested shadow casters and water reflections read the wrong texture coordinates since the original-shader vertex inputs were added.

## [0.3.0] - 2026-10-18

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Health and damage from the original data: 1000 max health, fall-damage curve (safe below 1280 units, lethal at 2215), hit invulnerability, regeneration to 25%, death animation and checkpoint respawn.
- Dual pistols with original stats (12-round clips, range-dependent damage), upper-body aim poses, lock-on and soft targeting, target switching, reload, HUD (health bar, reticle, ammo). F draw, LMB fire, RMB aim, Q switch.
- Enemy AI: panthers, thralls, tigers, spiders spawn from level intros and pool generators with original hit points; sight/chase/attack/hit-reaction/death; `--show-enemies`.
- Main menu (START NEW GAME / LOAD GAME / GAME OPTIONS / QUIT GAME, original strings), pause menu (Esc / pad Start), load menu listing saves, options (SFX / music volume), PDA page with treasures/relics/health packs found; keyboard and gamepad navigation.
- New Game plays `explode.bik` and starts the prologue in Croft Manor; the original chapter sequence (Mediterranean Sea … Arctic Sea) with title cards, `--chapter N`, and level-to-level transitions at each chapter's closing cinematic.
- Treasures, relics and health packs can be picked up (E / pad West) with an on-screen notification; collected items, found counts and the chapter are saved.
- Music: the `.mus` sequencer is decoded and mixes the music stems; the track changes with the unit and with sound volumes; `--music-wav` captures the mix.
- Traversal: balance beams (walk, turn round, jump along, step off), jumps pulled onto jump-landing and beam markup as the original's jump-to-target solver does, dropping off an edge into a hang (Ctrl/C), jumping from ledge to ledge (stick + Space: up, sideways, back), horizontal poles (grab, swing, fling to the next pole), crouch/crawl and roll (Ctrl/C), sliding down steep slopes.

### Fixed
- Walking slowly off an edge no longer flickers between falling and landing; small steep floor bumps (e.g. `l4_ragnarok_room`) no longer interrupt running with a fall.
- Lara's body now tilts with the swim direction under water.

## [0.2.0] - 2026-10-18

Experimental. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build); no game data is included.

### Added
- Swimming: surface swim, tread, dive, underwater swim, surfacing and climb-out, using the level's water volumes (`l4_pool`).
- Original Lara tuning read from `lara.drm` (capsule, ledge-grab speeds, water test box); turning in place follows the clip's root rotation.
- Animation crossfades driven by the original anim-request table (fade lengths, start frames, walk/run phase matching); simulated hair cloth from `lara.drm` parameters.
- Level streaming across unit portals (e.g. `l4_pool` → `l4_ragnarok_room`), checkpoints/respawn, versioned atomic saves with F5/F9 quicksave/quickload and `--load`.
- Script runtime: trigger volumes and planes, switches (E / pad West), animated doors, push blocks, script state saved with the game; `--show-triggers`.

### Fixed
- Ledge climb-up no longer snaps ~150 units at the end (now under 10).

## [0.1.0] - 2026-10-18

First experimental build. Requires your own legally owned copy of Tomb Raider: Underworld (GOG build, `tru.exe` 1.1.0.0); no game data is included.

### Added
- cdc container parsers: bigfile (with `patch.000` in front and the exe spec-mask selection), CDRM, DRM v19 sections and relocations.
- Asset formats: PCD9 textures (BC1/2/3, A8R8G8B8), render models, terrain, full level scenes (unit terrain, stream groups, IMF placements, intro instances), TRU material state (blend mode, alpha test, two-sided).
- `ou-viewer`: SDL3 viewer with OpenGL 4.6 and Vulkan 1.3 backends, fly camera, overlay, screenshots, Original/Enhanced presets (MSAA, sun shadow map, FXAA, HDR framework).
- Animation: skeletons, skin weights, animation clip decoding and sampling, CPU skinning.
- Collision: unit terrain collision meshes, markup polylines, own BVH with raycast/sweep/ground-probe queries; `--show-collision` overlay.
- `ou-game`: playable Lara in `l4_pool` (idle/walk/run/turn, jumps, fall, land, ledge hang/shimmy/climb-up) on a fixed 60 Hz tick, follow camera, keyboard/mouse/gamepad, deterministic `--input-script` replays, `--intro` movie, footstep audio and music.
- Audio: `.mul` IMA ADPCM, FMOD FSB4 banks, DRM Wave sections, SDL3 mixer; `ou-audio`.
- Video and text: Bink playback via libav (`ou-movie`), `locals.bin` strings and movie/voice subtitles (`ou-text`).
- `ou-import`: read-only install inventory and GOG hash check; `ou-asset` CLI with OBJ export.
- `ou-launcher` (Qt 6): game directory validation, graphics, controllers, save backups, diagnostics, signed updates.
- Signed updater (Ed25519, staged swap with journal recovery, anti-rollback) and `ou-sign`.
- AppImage packaging (`packaging/appimage/build-appimage.sh`), AppImage self-update in the launcher (`--check-update`, `--update`), local signed release script `tools/release.sh`, CI AppImage artifact.

[Unreleased]: https://github.com/sergen213/openunderworld/compare/v0.9.0...HEAD
[0.9.0]: https://github.com/sergen213/openunderworld/compare/v0.8.0...v0.9.0
[0.4.0]: https://github.com/sergen213/openunderworld/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/sergen213/openunderworld/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/sergen213/openunderworld/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/sergen213/openunderworld/releases/tag/v0.1.0
