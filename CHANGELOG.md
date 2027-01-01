# Changelog

All notable changes to **GoldSrc Reborn** are documented here.
See [GitHub Releases](https://github.com/Orstkhoy/goldsrc-reborn/releases) for downloadable builds across Windows x64, Linux x64, and Android arm64-v8a. macOS packages are paused until `v1.0.0`; the last one is in `v0.11.4`.

---

## v0.11.7: Soldiers Who Think
Soldiers fight as a squad, everybody who fights thinks like the deathmatch bots, rounds of Counter-Strike start clean, and a loaded game is the game you saved.

**In short:** the second small campaign update on the way to a playable campaign in `v0.12.0`. Careful: soldiers go around you now. You can sneak, hide, and get out of the way of an attack.

### Soldiers (`#202`)
- **They need a moment to see you,** and only in front of them. They also hear shots and steps.
- **They shoot in bursts** and have to reload. They throw grenades, run away from yours, and kick when you are close.
- **They work as a squad:** one sees you and the others hear about it. Two shoot at a time while the others move.
- **They shout,** with the voices of the original game.
- **Soldiers and aliens fight each other.**
- **The dead leave their weapons behind.**

### Everybody thinks (`#205`, `#204`)
- **The AI of the deathmatch bots** now also drives soldiers, assassins, guards, aliens and turrets. They notice you later in the dark and far away, aim like a person, strafe, go around you and take cover.
- **Lightning and other attacks take time to charge,** so you can step aside.
- **Better bots in multiplayer:** teams hear about an enemy while the fight goes on, rivals in deathmatch no longer help each other, and you can hide behind a crate.

| First hit after they see you | Before | Now |
| :--- | :--- | :--- |
| Alien slave | 0.06 s | 1.4 s |
| Alien grunt | 0.06 s | 1.1 s |
| Assassin | 0.05 s | 0.3 s |
| Sentry gun | at once | 0.7 s |

### Counter-Strike rounds (`#206`)
- **A new round starts clean:** no bullet holes, blood or soot from the round before. Logos that players sprayed stay.
- **Who survives** no longer starts in the scope or in the middle of a reload, and sounds that somebody switched are back to normal.
- **On a server everybody plays the same round.** Before, the host and every guest had a clock and a score of their own.
- **Bullet holes stay on the thing they hit:** they move along with a door, and are gone with the glass. This is for all games, not only Counter-Strike.

### Saved games (`#207`)
- **Loading brings back everything:** lamps, sounds, glowing sprites, messages, and the item in a crate. Before, 54 maps kept the lamps of the game you had just left.
- Nobody goes on talking about something that has not happened yet.
- Saves from older versions still work.

### Maps (`#203`)
- **Water rises and falls:** the pump on `c2a1a` and the valve on `c2a5`.
- **Belts change their direction** with their levers (`c2a4b`).
- **Snark nests are no longer empty,** and cockroaches and rats appear where the map wants them.

### Known limits
- **The campaign is not playable from start to end yet.** That is the goal of `v0.12.0`.
- **A map forgets what you did there when you leave it.** If you walk back, the enemies and items are there again.
- Aliens think, but do not have attacks of their own yet. That is the topic of `v0.11.8`.
- There is no choice between easy, normal and hard yet.
- Guests on a Counter-Strike server do not see the planted bomb.
- macOS is paused until `v1.0.0`.

### For developers
- `npc_brain.hpp` and `world_sim_brains.cpp` connect the characters with `gsr_ai`, and `world_sim_places.cpp` finds cover and ways around corners on maps without `info_node`.
- `world_sim_restore.cpp` puts a map back to its start, for a new round and before a game is loaded. A save has one `switch` line for each thing that a trigger can switch.
- `engine_cs_rounds.cpp` has the rounds of Counter-Strike. On a server the game follows `CsRoundState`.
- Android `versionCode = 71`.

### How it was tested
- All engine and QA tests pass on Windows. Without the fixes, the new tests fail.
- Every squad and every kind of enemy on all campaign maps against a player, before and after.
- All 25 Counter-Strike maps of a normal installation: the whole state before a fight and after a new round. Nothing is left over now.
- All 103 campaign and training maps: save, trigger everything, load, and compare.
- **Not checked:** nobody has played this version for long, also not with Vulkan or on Linux in the window.

### Updating from `v0.11.6`
- Your saves and settings keep working. On Windows and Linux, unpack the new version into its own folder and start it from there.
- On a Counter-Strike server, the host and all guests should use `v0.11.7`.

**All changes:** [`v0.11.6...v0.11.7`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.6...v0.11.7)

---

## v0.11.6: Characters That Look Right
Scientists sit on their chairs, soldiers aim at you, turrets unfold, and the lift of On A Rail finally goes up.

**In short:** the characters of the campaign move like they should. This is the first of the small campaign updates on the way to a playable campaign in `v0.12.0`. Careful: soldiers and many aliens run much faster than before.

### Characters (`#200`)
- **The right animations:** the models say what each animation is for, and the game now listens to them. Before, it guessed by the name. That is why soldiers fired while hanging on a rope that was not there.
- **Soldiers** stand and aim when they shoot, with the pose for their gun.
- **Alien slaves** charge their lightning before they shoot. Aliens with different attacks for close and far use both.
- **Everybody walks and runs as fast as their feet go,** so nobody glides over the floor. Who chases you runs. Friends walk with you, and run when they fall behind.
- **Scientists sit on their chairs.** Before, they stood in the air or sank into the floor.
- **Turrets** unfold before they shoot and fold up again. The small turret has its own model.
- **Dead bodies lie on the floor,** in the pose that the map asks for. 27 of 133 hung in the air.
- Nobody turns around in a single frame any more, and baby headcrabs look like baby headcrabs.

### Lift and crates (`#199`)
- **The lift on `c2a2e` (On A Rail) works.** It never left. Now it goes up, waits, and comes down again.
- **Crates stay where they are** until you walk into them. Before, they slid away from everybody who stood next to them. Heavy crates are slower, as the map says.

### How fast they are now
| Character | Before | Now |
| :--- | :--- | :--- |
| Soldier | 130 | 304 |
| Houndeye | 140 | 410 |
| Alien slave | 115 | 172 |
| Zombie | 82 | 72 |
| Headcrab | 120 | 50 |
| You, running | 320 | 320 |

### Known limits
- **The campaign is not playable from start to end yet.** That is the goal of `v0.12.0`.
- Soldiers with a shotgun hold it the right way, but it still looks like an MP5. Soldiers and their weapons are the topic of `v0.11.7`.
- There is no choice between easy, normal and hard yet.
- macOS is paused until `v1.0.0`.

### For developers
- `npc_animation.cpp` chooses the animations by the activities in the models, and `npc_pace_of` reads how fast their feet go.
- `WorldSimulation::settle_bodies` puts dead bodies and sitting characters in place, after the movable things of a map exist.
- The small structs of `world_simulation.hpp` moved to `world_events.hpp`.
- Android `versionCode = 70`.

### How it was tested
- All engine and QA tests pass on Windows. Without the fixes, the new tests fail.
- All 120 walks of the scripted scenes on the 96 campaign maps, each started on its own: 118 arrive within 30 seconds, and the other two only have a long way.
- A player next to every crate of 43 maps: 399 of 511 slid away before, none does now.
- Scientists, soldiers, a turret and bodies compared with `v0.11.5.1` in the real window (DirectX 12), and played by hand before the release.
- **Not checked:** Vulkan and Linux in the window, and the whole campaign in one go.

### Updating from `v0.11.5.2`
- Your saves and settings keep working. On Windows and Linux, unpack the new version into its own folder and start it from there.

**All changes:** [`v0.11.5.2...v0.11.6`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.5.2...v0.11.6)

---

## v0.11.5.2: Playing Together Hotfix
You can see what the other players do, jump pads throw you into the air on a server, and Counter-Strike can start a server from its menu.

**In short:** this update fixes what came up while playing together. If you play with friends, all of you should update, because an older version does not show the new effects.

### You see what the others do (`#197`, issue `#194`)
- **Where they look:** other players stood turned in a wrong direction. Now they face where they look and shoot, and so do their hit boxes on the server.
- **What they shoot:** the beams of the Tau and Gluon guns, bullets, sparks, bullet holes and the light of their guns are there. Before, there was only the sound.
- **Rockets** fly the same way for everybody and follow the laser on the server too. Before, a rocket on the server was almost four times slower than the one the shooter saw, and flew through other players without exploding.
- **Blood:** a player who is hit bleeds.
- **No more bots inside each other:** the host drew each of their own bots twice.

### Jump pads, teleports and the long jump (`#195`)
- **On a server, all of them did nothing,** and neither did air vents, belts and zones with another gravity. The server did not know about them and pulled every player back to the floor. That also hit the host.
- **Alone, a push depended on your frame rate** and was several times too strong or too weak. Now it is the same for everybody.
- **A saved game keeps the long jump module** and the low gravity of Xen. Saves from Xen that lost the module get it back.
- **You start looking in the right direction.** On 93 of 116 maps, the view at the start was mirrored. The same was true after a teleport.

### Menu and console (`#196`)
- **Counter-Strike can start a server:** "New Game" opens Create Server. Before, it started the first map of the list. The menu also goes away when the server runs.
- If a server cannot start, for example because its port is taken, the menu says so.
- **The console opens with the key left of 1,** so with ^ on a German keyboard and ~ on an American one. You can choose another key in Options > Controls. That list now accepts all keys on Windows.
- **No cheats on the servers of others:** `god`, `noclip`, `impulse 101`, the commands for bots and the settings of the server only work for the host.

### Known limits
- Guests do not see the shots of bots yet, and cannot break crates or glass on a server.
- A host cannot allow cheats for guests.
- **There is no public server list yet.** To play with friends, use a room code, "Add Server" or your local network. Original Half-Life and Counter-Strike servers cannot be joined.
- macOS is paused until `v1.0.0` and keeps its old menu and console key.

### For developers
- `WorldSimulation::zone_effects` is the one rule for pushes, gravity and friction. The player, the server, the correction of a guest and the bots all ask it.
- `Console::set_statement_guard` checks a line before it runs, and `Engine::why_not_as_guest` holds the rules for guests.
- `tests/two_players.hpp` runs a host and a guest as two real engines in one test.
- Android `versionCode = 69`.

### How it was tested
- All engine and QA tests pass on Windows. Each fix was taken out once, and a test noticed it every time.
- Two game windows side by side (DirectX 12) on `crossfire` and `bounce`: the direction of the other player, the Tau Cannon, rockets and blood, compared with `v0.11.5.1`.
- In the window: the console with the codes of a German keyboard, another console key from the options, and a Counter-Strike server with bots, started from the menu.
- The jump pads of `bounce` and `xen_dm`, the long jump of `crossfire` and the big fan of Blast Pit (`c1a4e`), with two engines.
- **Not checked:** two PCs over the real internet, and Linux in the window.

### Updating from `v0.11.5.1`
- Your saves and settings keep working. On Windows and Linux, unpack the new version into its own folder and start it from there.

**All changes:** [`v0.11.5.1...v0.11.5.2`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.5.1...v0.11.5.2)

---

## v0.11.5.1: Menu & Server List Hotfix
The buttons that were missing in the main menu are back, and the server list says what is going on.

**In short:** you can start a new game, find servers and create one from the menu again, and joining a server no longer gives up too early on fast PCs.

### The main menu has all its buttons (`#192`, issue `#151`)
- **New Game, Find Servers and Create Server** were missing in Half-Life. You could only start through "Maps" or the console.
- **Why:** the menu file of the game hides these buttons during a single player game. The engine also hid them when no game was running at all.
- During a game, the menu now shows what its file asks for, for example no "Save Game" on a server.

### Joining no longer gives up too early (`#192`)
- The clock of the network counted every frame as at least one millisecond. A menu with 5,000 frames per second made it run five times too fast.
- So a search for servers ended after one second instead of five, and joining gave up after about two seconds instead of twelve.

### The server list explains itself (`#192`)
- Every search now ends with a result, for example "2 servers found". Before, "Querying master server..." stayed there forever.
- **The Internet tab says why it is empty:** there is no public server list yet, the list does not answer, or nobody has a public server open. The text is also readable now.
- When a server does not answer, the message adds that only GoldSrc Reborn servers can be joined.

### Known limits
- **There is no public server list yet,** so the Internet tab stays empty unless you run your own (`gsr_relay` and `sv_master`). To play with friends, use a room code, "Add Server" or your local network.
- Original Half-Life and Counter-Strike servers cannot be joined.
- The menu of the macOS version still hides the buttons. macOS is paused until `v1.0.0`.

### For developers
- `formats::is_game_menu_entry_shown` decides which entries of `GameMenu.res` are shown.
- New regression tests for the menu, the clock and the Internet tab. Each of them fails without its fix.
- Android `versionCode = 68`.

### How it was tested
- All engine and QA tests pass on Windows.
- In the game window (DirectX 12): the menus of Half-Life and Counter-Strike, New Game starts the tram ride, Find Servers and Create Server open, and a dedicated server on the same PC shows up in the Internet tab when `gsr_relay` runs.
- **Not checked:** two PCs over the real internet, and Linux in the window.

### Updating from `v0.11.5`
- Your saves and settings keep working. On Windows and Linux, unpack the new version into its own folder and start it from there.

**All changes:** [`v0.11.5...v0.11.5.1`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.5...v0.11.5.1)

---

## v0.11.5: Monsters, Bosses & Helicopters
The biggest step for the Half-Life campaign so far. The bosses fight, the helicopters fly, characters open doors and find their way, and the game has an ending again. It is the first of several campaign updates on the way to `v0.12.0`.

**In short:** the Gonarch, the Nihilanth, the tentacles, the Apache and the Osprey are here, and many small things that the maps ask for finally happen. The campaign is still **not** fully playable, see "Known limits".

### Monsters and bosses (`#178`, `#180`, `#182`)
- **The tentacles of Blast Pit** hear you, strike at noises, and can only be beaten by the rocket engine.
- **The Gonarch** fights across all three of its maps (`c4a2`, `c4a2a`, `c4a2b`). Her end opens the way to `c4a1a`.
- **The Nihilanth** can be beaten, and its last scene takes you to the end of the game.
- **The Apache** flies its route, fires its gun and rockets, and crashes when you shoot it down. It does not come back on the next map.
- **The Osprey** brings new soldiers down on ropes when others have died.
- **New:** barnacles, tripmines, leeches, alien controllers, vortigaunts, the Ichthyosaur and the birds of Xen.
- Monsters have to see you before they attack, and wait when the map says so. Spawners (`monstermaker`) work.

### Characters find their way (`#178`, `#181`)
- **They open doors.** Scientists, guards, soldiers, zombies and alien slaves use the doors that you can use. Before, they stood in front of them.
- **They walk around corners** along the points that the mappers put there (89 maps have them).
- **Companions come along** to the next map, and so do crates.
- Many scripted scenes keep their poses now, for example the guard at his desk.

### The game has an ending again (`#184`)
- On the last map (`c5a1`) you reached the second scene and were thrown back to the start, forever. Now the ride goes through all its scenes to the credits.
- **Why:** after a teleport, the game acted as if you had walked through everything in between, and touched the trigger that leads back.
- **The HEV suit stands on its platform** on `c1a0d`. Before, it floated above it.

### Found by playing it (`#187` to `#191`)
- **The tram ride ends the way it should (`#187`).** The guard comes along to `c0a0e` and opens the tram for you. Before, nobody came, and you were stuck. The tram also stands straight at the station, and its door fits.
- **Every scientist is there once (`#188`).** Before, a second one stood sunken inside each of them.
- **Carts can be driven (`#190`),** on the training course and in On a Rail.
- **Zones have their real shape (`#191`).** The game used the box around a zone. On `c2a2a` that box covered nearly the whole map, and you died within seconds. 285 zones on 66 maps were clearly too big.
- **The guard on the training course (`#190`)** no longer aims at a turret that is switched off, and he draws his pistol before he shoots.
- **Holograms and single models are there once (`#190`),** without a solid copy inside.
- **Short map sounds stop (`#189`),** for example the gears from issue `#186`. They only repeat if their file says so.

### Small things (`#183`)
- **Soda machines** give you a can that is good for one point of health.
- **Bubbles** rise in the water of 16 maps, and particles fly into the portals.

### Known limits
- Soldiers and aliens are still simple. They have no grenades, no cover and no special attacks, nobody drops a weapon, and some animations are wrong. That is the plan for `v0.11.6` to `v0.11.8`.
- All health and damage values are our own. There are no difficulty levels yet.
- Nobody has played the whole campaign from start to end yet, and On a Rail has not been played as a whole.
- The lift for people on `c2a2e` does not move, and some crates slide away when you stand next to them.

### For developers
- `NpcEntity` lives in `npc_types.hpp`, and the monsters have files of their own (`world_sim_monsters.cpp`, `world_sim_bosses.cpp`, `world_sim_flyers.cpp`, `world_sim_paths.cpp`, `world_sim_effects.cpp`).
- The roadmap goes to `v0.12.0` in small campaign updates now. Demo recording comes after it.
- Android `versionCode = 67`.

### How it was tested
- All engine and QA tests pass, and every pull request passed the checks on Windows, Linux and Android.
- All 103 campaign maps load and run without a crash. A test player met the characters on them 642 times.
- Without a window: a new game from the first second of the tram ride to the lab (`c1a0`), a cart ride around `c2a2a`, the whole Gonarch fight from `c4a2` to `c4a1a`, and the last map from its first scene to the credits.
- In the game window: tentacles, Gonarch, Nihilanth, Apache, Osprey, Ichthyosaur, birds, portal particles, the HEV suit, the guard at the tram, the scientists, the holograms and the guard on the training course.
- **Not checked:** the stopped map sounds by ear, a playthrough of the whole campaign by a person, and how the new things look with Vulkan.

### Updating from `v0.11.4.5`
- **Start your chapter again instead of loading an old save.** Many maps have more monsters now, so characters from an old save can stand in the wrong place.
- Neither the network code nor your settings changed. On Windows and Linux, unpack the new version into its own folder and start it from there.

Thanks to **leonburt** and **MahanYTT**, whose work is the base of `#178`.

**All changes:** [`v0.11.4.5...v0.11.5`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.4.5...v0.11.5)

---

## v0.11.4.5: Lifts, Airlocks & Crates Hotfix
Four fixes for places in the Half-Life campaign where the player got stuck, was sent back or was pushed around. The test bots of [goldsrc-gym](https://github.com/Orstkhoy/goldsrc-gym) found all of them while playing `v0.11.4.4`.

**In short:** lifts work, Blast Pit can be walked in both directions, the use key pulls one crate, and nobody slides around on the tram any more.

### Lifts go where they should (`#173`)
- **They go up when the map says up.** Some lifts have a negative height in the map, which means that the second stop is above the first one. The engine ignored the minus sign and moved them the wrong way.
  - `c1a0b` and `c1a0c` (Anomalous Materials): the lift sank 432 units into the ground, and a player who walked into it on `c1a0b` never got free.
  - `c4a1e` (Xen): the third lift moved 16 units instead of 976, so nobody could reach the top.
- **They face the right door.** Lifts that turn on their way were turned at the wrong stop. On `c1a0b` you now walk in at the lower door, ride up, and walk out at the upper one.
- **A call does not disturb them.** A lift that is already moving finishes its way first. The lifts of `c4a1e` are called every 5 to 6 seconds, but the longest ride takes 6.5.
- **They turn back when they meet you.** Before, a lift moved right through the player. Now it does 1 point of damage and goes back where it came from, like in the original game.

### Blast Pit works in both directions (`#174`)
- Three airlocks connect `c1a4b` and `c1a4i`. Going through worked, but on the way back you were thrown into the other map again at once.
- **Why:** closing an airlock door changes the map, and the door on the other side should then open. On the way back that door already stood open, so the game closed it, and that changed the map again.
- Now the door is closed when you arrive, opens in front of you, and you stay where you are. Other doors behave as before.

### The use key pulls one crate (`#175`)
- Holding the use key took hold of **every** crate within reach, and they jammed each other, for example on `c2a5d` (Surface Tension).
- Now it takes the one you look at most directly, and keeps it as long as you hold the key and the crate stays in view.
- This counts for every map with crates, also in Counter-Strike. In Half-Life alone, 54 maps have more than 300 of them.

### Standing still on the tram (`#176`)
- A player who leaned on the front wall of the moving tram (`c0a0d`) slid along it with 100 units per second, without pressing a key.
- **Why:** a tiny rounding error put the player inside the wall in every tick, and the game freed them with a step that was far too big. Now it tries very small steps first.

### For developers
- `gsr_qa_worker` raises no false alarm any more when a round barrel or a door handle blocks a crate, or when a crate breaks while it is pushed (`#175`).
- Every fix has new regression tests. Two old tests expected lifts to be turned at the wrong stop and were corrected.
- Android `versionCode = 66`.

### How it was tested
- All engine and QA tests pass, and every pull request passed the checks on Windows, Linux and Android.
- 45 stored bug reports of the bots were replayed three times each. None of them happens any more.
- On the real maps, all three airlocks of Blast Pit worked back and forth four times.
- The lifts and crates were also checked in the game window. The airlocks and the tram were only checked without a window, and nobody has played the whole campaign with this version yet.

### Updating from `v0.11.4.4`
- Neither the format of saved games nor the network code changed.
- On Windows and Linux, unpack the new version into its own folder and start it from there.
- If Android does not accept the update, remove the old app first. That may also remove its settings and saved games.

### Known gaps
- **The campaign cannot be played from start to end yet.** That is the goal of `v0.12.0`, see the [roadmap](https://github.com/Orstkhoy/goldsrc-reborn/blob/main/docs/ROADMAP.md).
- Monsters notice the player through walls and from behind.
- Still missing: monster spawners, barnacles, tentacles, tripmine walls, the bosses, helicopters, and companions who follow you into the next map.
- Signs on doors and on glass are not shown, and the plants on Xen only stand there.

**All changes:** [`v0.11.4.4...v0.11.4.5`](https://github.com/Orstkhoy/goldsrc-reborn/compare/v0.11.4.4...v0.11.4.5)

## v0.11.4.4: Campaign Repairs & Scenery Hotfix (fixes #46, #48, #49, #65)
- **Nobody Gets Stuck in the Floor (`#166`):** 37 of the 71 teleports of the campaign put the player into the floor, among them those of the Lambda Core and Xen. Now they put the feet on it. A place where something is in the way is moved a little, also at the start of a map.
- **Tilting Floors, Pipes and Hatches (`#167`):** Things that tip over keep their real shape. Before, they blocked a big box around themselves, and the falling pipe on `c1a4j` held the player forever. A player on a train or lift is no longer pulled through walls.
- **Scientists, Guards and Monsters Walk Again (`#159`):** Every character stood in its own way and never took a step. Now they follow, chase and climb stairs, and they stop in front of the player instead of walking into them.
- **The HEV Suit, Elevators and the Firing Range (`#165`):** The suit stands in its chamber on `c1a0d`. The elevators of the Hazard Course take you to the next map and leave you there, and the targets of the firing range can be hit and open the exit.
- **The Bridge of the Hazard Course (`#157`):** It turns with its wheel and stays where you stop.
- **Titles, Music and Automatic Saves (`#168`):** Chapter names, credits and the key hints of the Hazard Course appear on the screen. Maps play their music, save the game by themselves, and the Hazard Course ends in the main menu. `cd play` plays the right track for each number.
- **Signs, Blood and Scorch Marks (`#169`):** 1,359 pictures on the walls of the campaign are there, with the light of their wall. Some appear when something happens.
- **Plants, Cockroaches and Furniture (`#170`):** About 400 things that nobody could see: the plants of Xen, cockroaches, rats and models that stand alone.
- **A Sky Without Edges (`#171`):** Its front and back had swapped places, and top and bottom were turned. On Xen it looked like the inside of a box.
- **Broken Crates (`#155`):** The items inside can be seen, are saved with the game and no longer fall through the floor.
- **For Developers (`#152` to `#154`, `#156`, `#158`, `#160`):** `gsr_qa_worker` notices buttons, wheels, doors and lifts that do not do their job, and its jump check understands steering and walls. The world simulation is split into smaller named parts.
- **Known Gaps:** Monsters notice the player through walls and from behind. Spawners, barnacles, tentacles, tripmine walls, the bosses, helicopters and companions who follow into the next map are still missing. A sign on a door or on glass is not shown, and plants on Xen only stand there. A full playthrough of the campaign is not possible yet.

## v0.11.4.3: Campaign, Aiming & Joining Hotfix (fixes #145, #146)
- **Guns Shoot Where You Aim (`#145`):** Every shot counted its own recoil as inaccuracy, so even the first bullet of a standing player flew far off. An AK-47 spread almost five times as much as in the original, and a Scout with its scope could miss what it aimed at. All 24 CS 1.6 guns now have the original spread for standing, ducking, moving and jumping, and for sprays, pauses, silencers, bursts and shooting without the scope. Half-Life guns use the numbers of the public SDK, and bullets gather near the middle like in both games.
- **Working Second Zoom (`#145`):** The renderers never drew less than 50 degrees, so both zoom steps looked the same. Now all zooms are real: 40 and 15 degrees, 10 for the AWP, 20 for the crossbow. The mouse is slower while zoomed in (`zoom_sensitivity_ratio`, default 1.2 like in the original).
- **Aligned Scopes (`#145`):** The lines of the scope picture do not cross in its middle. They now meet exactly where the bullet goes, and there is no second line next to them.
- **Joining a Server Works from the Main Menu (`#146`):** Joining with a room code, an address or the server list froze the screen when no map was loaded, because the network only ran inside a map. Now the menu says how joining goes, loads or downloads the map of the server and starts the game. If a server does not answer for 12 seconds or closes, the menu says so.
- **The Menu No Longer Stops a Server (`#146`):** A hosted game goes on while the host is in the menu or has minimized the window. The server list also fills by itself, without a map and without a second click on refresh.
- **Room Codes for the Internet (`#146`):** With `sv_lan 0` and a relay, the code shown right after hosting had the home address in it and could not work for others. The game now makes a new code as soon as it knows the outside address, and shows it in the chat.
- **Walk, Climb and Swim Like the Original (`#143`):** Crouch walking, ladders and swimming have the speed of the original game. You fall when you walk off an edge or down stairs instead of being pulled down, and you climb out of water by swimming to the edge.
- **The Tram Ride of the Intro (`#136`, `#140`):** It works from `c0a0` to `c0a0e`. You keep your place when you jump, and the tram keeps its track, takes both big elevators and arrives. Trains, their doors and track elevators follow the rules of Half-Life.
- **Crates (`#132`, `#139`, `#141`):** Crates can be pushed and pulled again, fall, float in water, and ride on lifts, trains and conveyor belts. They no longer push you into walls.
- **Doors, Lifts and Falling Rocks (`#130`, `#134`):** A door that hits you stops, hurts as much as the map says and turns around instead of moving into you. Doors that start open stay open, and lifts with a name start at the top.
- **Buttons, Triggers and Explosions (`#133`, `#138`):** Doors with several switches open only when all are on. Delays, buttons that stay pressed, repeating triggers, explosions and lasers do what the map asks for.
- **Hurting Areas and the HEV Suit (`#135`):** Areas that hurt no longer hurt twice as much, and some heal. The suit survives a level change, and suit chargers need it.
- **Turrets, Crate Contents and Slippery Floors (`#137`, `#139`):** Enemy turrets aim and turn all the way around, and gun controls work from a distance. Broken crates drop their items, weapon boxes can be picked up, and ice is slippery.
- **HD Texture Packs in the Windows Launcher (`#108`):** Choose a pack for each game with one click. It loads before the first map.
- **Record Your Play (`#147`):** `goldsrc_reborn --record=<file>` writes down where you go, where you look and which keys you hold, also over map changes. [goldsrc-gym](https://github.com/Orstkhoy/goldsrc-gym) learns from it. While recording, you move by the same rules as its bots.
- **For Developers (`#128`, `#129`, `#131`, `#142`):** `gsr_qa_worker` notices players who slide on moving platforms, and crates and glass that do not do what the map asks for. It can also put the player at an exact place to compare with the original game. The docs match the code again (`#127`, `#144`).
- **Known Gaps:** Joining was tested on one PC, not over the real internet. Bots still aim with their own numbers, and some Half-Life guns do not have their slightly different multiplayer spread yet. The CS tactical shield cannot be raised or lowered yet, guns placed on maps with `armoury_entity` do not appear, and guns dropped by online players still disappear.

## v0.11.4.2 — Gun Animation, Sound & Model Hotfix
- **Grenades & Shotguns (`#124`):** Grenades pull their pin and are thrown. The M3, XM1014 and SPAS-12 load one shell at a time and can fire between shells.
- **Complete Animations (`#124`):** Draw, shoot and silencer animations play to their end instead of being cut short. Dual Elites alternate between both guns, and empty pistols lock back.
- **Half-Life Weapons (`#124`):** The snark, satchel (now with its radio), hand grenade, Hivehand, Tau Cannon, MP5 grenade launcher and SPAS-12 double shot use their own animations.
- **Weapon Sounds (`#124`):** Reload and silencer sounds no longer play twice. Guns with several recorded shots use all of them, and sounds that pointed to missing files now play. Online loadout updates no longer replay the draw animation.
- **Third-Person Poses (`#125`):** Players and bots hold every gun in its own pose. Before, CS grenades were held like the C4 and most rifles like an MP5.
- **Tripmines (`#125`):** Placed tripmines and tripmine pickups show their real model instead of a box.
- **Replays & QA Worker (`#122`, `#123`):** `goldsrc_reborn --replay=<file>` plays a [goldsrc-gym](https://github.com/Orstkhoy/goldsrc-gym) recording in the game window. Developers can build `gsr_qa_worker`, a windowless engine that goldsrc-gym can play. It is not part of the packages.
- **Known Gaps:** The CS tactical shield cannot be raised or lowered yet, guns placed on maps with `armoury_entity` do not appear, and guns dropped by online players still disappear.

## v0.11.4.1 — Sniper Scope, Dropped Guns, Relay & Map Download Hotfix (fixes #109, #110, #111, #112)
- **Sniper Scope & Glowing Crates (`#109`, `#110`, `#114`):** The Scout, AWP, G3SG1 and SG550 show the original CS 1.6 mil-dot reticle once, centered in a full-height round scope, instead of four small mirrored copies. Crate textures such as `SandCrtLrgSd` no longer glow like CRT monitors when ray tracing is on.
- **Dropped Guns Stay for the Whole Round (`#111`, `#115`):** Bots drop pistols when killed and swap guns instead of deleting their old one. The local player's best gun, C4 and defuse kit drop on any death. Dead and spectating players no longer pick guns up. Bot bodies stay for 10 s instead of 3.5 s. Guns dropped by other online players are not replicated yet.
- **Legacy Built-In Launcher Removed (`#112`, `#116`):** `goldsrc_reborn` starts in the game's own main menu. **Change Game** is a normal menu page that lists installed games, detects Steam and picks a folder. The Windows Rust launcher (`goldsrc_launcher.exe`) is unchanged.
- **Working `gsr_relay` & Stricter Network Checks (`#117`):** The v0.11.4 relay ignored its own packets, so heartbeats, STUN, hole punching and `RelayForward` never worked. **Relay operators need to update.** Relay, server and client also check more strictly whom they accept relay messages from, and repeated failed join attempts are locked out for a minute.
- **Map Downloads No Longer Freeze the Game (`#118`):** HTTP map downloads (`sv_downloadurl`) run in the background with a 120 s limit, validate the server's URL, and fall back to the in-game transfer.
- **macOS Paused Until `v1.0.0`:** This release has no macOS package, and macOS is no longer built or tested in CI, because GitHub rarely has free Apple Silicon runners. The Metal source stays in the repository.
- **Developer Tooling (`#113`):** Test suites no longer load a local Steam install, and `preflight.py` also rejects `.mp3` files and applies the line cap to `tests/`. Android `versionCode = 62`.

## v0.11.4 — Combat & Hostage Fixes, All 14 HL1 Weapons, Authoritative CS 1.6 & HL1 Multiplayer, Stateless Room Codes & Desktop Mic Voice (fixes #99, #100)
- **CS 1.6 Combat Ballistics, Hostage Rescue Zones & Complete 14-Weapon HL1 Arsenal (`#99`, `#100`, `#103` — `engine/world/`, `engine/runtime/`, `engine/formats/`):**
  - **Hitbox, Armor, Falloff & Dropped Weapon Fixes (`#99`):** Gated `kHitGroupShield` (`group == 8`) strictly behind active shield carriers (`allow_shield_hitbox`) so unshielded CS models with embedded shield sub-meshes never trigger phantom `0x` deflections; added forearm-to-torso ray re-trace penetration (`LeftArm`/`RightArm` → `Chest`/`Stomach`/`Head`); exempted `LeftLeg`/`RightLeg` from Kevlar damage absorption; implemented authentic CS 1.6 exponential distance falloff (`pow(flRangeModifier, dist_units / 500.0f)`); and persisted `silenced` / `burst_mode` flags on dropped USP/M4A1/Glock/FAMAS pickups plus CT `item_thighpack` defuse kit drops on death.
  - **Hostage Rescue Zone Reliability (`#100`):** Expanded `func_hostage_rescue` / `info_hostage_rescue` trigger bounds by `±32u` XY and `±46u` Z hull padding, added a `260u` CT-spawn fallback when maps omit explicit rescue zone entities, added `18u`/`148u` escort pull-in when an escorting CT enters a rescue zone, and re-evaluated `all_hostages_rescued` when remaining unrescued hostages die so rounds never stall.
  - **Complete 14-Weapon Half-Life 1 Arsenal:** Implemented **`weapon_hornetgun` (Hivehand)** (regenerating 8-hornet pool, primary homing hornets, fast unguided secondary fire), **`weapon_tripmine`** (`128u` wall-planted laser mine with `2.0s` arming beam, ray-trip detonation, shootable body, and out-of-reach ammo refund), and **`weapon_snark`** (deployed hopping/biting biological critter with `15s` acid-pop lifetime), completing all **14 Half-Life 1 weapons** alongside modular `engine_combat_damage.cpp` decomposition.
- **Friends Social Layer Retirement & Stateless 1-Click Room Codes (`#104` — `engine/net/include/gsr/net/invite_code.hpp`, `engine/ui/`, `platform/`, `docs/archive/FRIENDS_AND_INVITES.md`):**
  - Archived `docs/specs/FRIENDS_AND_INVITES.md` into `docs/archive/FRIENDS_AND_INVITES.md` and removed the runtime Friends/account social layer (`friends.hpp/.cpp`, `gsr_identity.json`, `gsr_friends.json`, `RelayMsgType 10..14`, `FriendsDialogState`, launcher Friends tabs, and invite toasts — `-1,532` net lines).
  - Extracted zero-account header-only **`invite_code.hpp`** (`GSR-XXXX-XXXX-XXXXX` Crockford Base32 + `goldsrc-reborn://join/` links backed by 256-bit OS CSPRNG ephemeral session secrets and 5-minute `#GSRTOK:` tokens) with 1-click **Copy Room Code** / **Join by Code** across VGUI2 Server Browser, Desktop Launcher, Windows Rust Launcher (`goldsrc_launcher.exe`), Android **Network** tab, and console (`room_code`, `join_code`).
- **Authoritative CS 1.6 & HL1 Multiplayer, Lerped Lag Comp, `RelayForward` NAT Tunneling & FastDL (`#105` — `engine/net/`, `tools/gsr_relay.cpp`, `platform/desktop/main.cpp`):**
  - **Unified 44-Weapon Registry & CS 1.6 Match Director (`net_weapons.hpp`, `server_cs_rules.cpp`):** Unified all 14 HL1 (`0..13`) and 30 CS 1.6 (`14..43`) weapons on the wire (`active_net_weapon_code()`) for 3rd-person `p_*.mdl` models, kill icons, and 3D gunfire audio; implemented server-authoritative CS 1.6 `Freeze` → `Live` → `RoundEnd` phases (`CsRoundState`), buy-zone/buy-time `BuyRequest` → `LoadoutSync` economy (`$800..$16,000` + loss-streak bonuses, Kevlar/Helmet/Defuse Kit), team elimination, and C4 plant/defuse/detonation across both `--host` and drift-compensated `sv_tickrate` `--dedicated`.
  - **Interpolated Multi-Hitgroup Lag Compensation & Server Projectiles (`server_gameplay.cpp`, `server_projectiles.cpp`):** Added linear pose & yaw interpolation across 64-tick history rings at `clamp(0.5 * RTT + cl_interp, 0, 250 ms)` for both human players and replicated server bots with full yaw-oriented GoldSrc hitgroup evaluation, plus authoritative server simulation of rockets, grenades, bolts, satchels, hornets, tripmines, snarks, and 20s/30s DM pickup respawns (`PickupState`).
  - **Same-Socket STUN, `RelayForward (24)` & CRC32 Map Downloads (`client_transfer_relay.cpp`, `tools/gsr_relay.cpp`):** Bound `StunPing`/`HolePunchRequest` directly on the game UDP socket, added registered-host-gated & token-bucket-rate-limited `RelayForward (24)` symmetric-NAT UDP tunneling in `gsr_relay`, and shipped IEEE `CRC32` `.bsp` verification with path-sanitized `http://` FastDL (`sv_downloadurl`) and 4-chunk pipelined UDP map downloads (`sv_allowdownload`).
- **Native Desktop Mic Voice, Unified Spectator, `RTV`/Admin, `impulse 201` Sprays & Input/Config Parity (`#106` — `engine/audio/`, `engine/net/`, `engine/rhi/`, `engine/runtime/`, `platform/desktop/`):**
  - **Zero-Dependency Desktop 16 kHz Microphone Capture (`audio_capture_desktop.cpp`):** Added native 16 kHz mono PCM microphone capture on Windows (`waveIn`), Linux (`dlopen("libasound.so.2")` ALSA), and macOS (`AudioQueueNewInput` CoreAudio) wired into `+voicerecord` (`K`) with a live HUD `(MIC)` speaker nameplate.
  - **Unified Human+Bot Spectator, Rolling 3s `NetGraph` Loss & `mapcycle.txt` / `RTV` / Expanded RCON:** Extended spectator target cycling across both live remote human players and bots; upgraded `NetChannel` with a `6 x 0.5s` rolling 3-second packet-loss ring (`remote_ack_bits` + inbound sequence gaps); added automatic `mapcycle.txt` parsing + `rtv` (60% threshold), `nominate <map>`, `nextmap`, `timeleft`, `*DEAD*`/`*SPEC*`/`(Terrorist)` chat prefixes, `hud_saytext_time` (`6.0s`) expiration, and expanded RCON (`unban`, `mp_timelimit`, `mp_fraglimit`, `mp_friendlyfire`, `sv_alltalk`, `sv_password`, `decalfrequency`, `maps`, `bot_quota`/`bot_add`/`bot_kick`).
  - **Classic `impulse 201` Sprays, X11/macOS `MOUSE4`/`MOUSE5` & Legacy `config.cfg` Fallback:** Expanded the procedural decal atlas to `128x128` (`4x4`) adding 4 Row-2 GoldSrc stencil emblems (`cl_logo 0..3`: Amber Lambda, CT Crest, Crimson Star, 90s Smiley) + `tempdecal.wad` `{LOGO` check and `MsgType::SprayEvent (20)` replication (`T` default); added Linux X11 (`Button 8`/`9`) and macOS Cocoa (`NSEventTypeOtherMouse*`) `MOUSE3..5` parity; and added non-destructive fallback bind/sensitivity/`m_pitch` import from `config.cfg` & `userconfig.cfg`.
- **Full 19-File Markdown Documentation Sync & Verification (`#107`, `Android versionCode = 61`):** Authored [`docs/specs/MULTIPLAYER_AND_RELAY.md`](docs/specs/MULTIPLAYER_AND_RELAY.md), synchronized all 19 repository Markdown files to `v0.11.4`, passed `tools/preflight.py --clippy` (`<= 1,350` lines across all 250 source files), and verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android `arm64-v8a` APK.

## v0.11.3 — Android Mobile TBDR Vulkan Ray Tracing, Desktop Engine/VFS/MP3 Parity & Comfortable `#11151B` Touch UI (`#101`)
- **End-to-End Mobile TBDR & Linux Vulkan Ray Tracing (`r_rt_mode 1/2` — `engine/rhi/src/vulkan/`, `shaders/rt/`):**
  - **2x `<= 4`-MRT Mobile TBDR G-Buffer & Guide Finalize RenderPasses (`vk_rt_gbuffer_pass.cpp` + 6 SPIR-V 1.0 shaders):** Replaced desktop-only narrow storage-image guide writes with two Vulkan Table-50-compliant `<= 4`-attachment RenderPasses (`Pass 1`: `classic_scene_color`, `world_normal_roughness`, `diffuse_albedo`, `specular_albedo` + `D32_SFLOAT` depth with `independentBlend` masking Attachments 1–2 on translucent/decal/sprite draws; `Pass 2`: `rt_gbuffer_finalize` writing `linear_depth`, `motion_vectors`, `reactive_mask`, and `transparency_mask` via `COLOR_ATTACHMENT_BIT`).
  - **Pre-Rotated Swapchain Composite Before Viewmodels & 2D HUD (`vk_frame_record.cpp`):** Isolated RT G-buffer, inline `GL_EXT_ray_query` lighting, SVGF temporal/à-trous denoising, and compositing in unrotated landscape space (`output_srgb = true`), then composited `hudless_color` as a pre-rotated (`ROTATE_90`/`ROTATE_270`/`ROTATE_180`) fullscreen quad inside the swapchain RenderPass *before* crisp native-resolution 3D weapon viewmodels, PiP cameras, and the `v0.11.1` 1:1 original GoldSrc 2D HUD.
  - **Mobile Driver Hardening, Spatial RT Scaling & `O(1)` Bloom:** Promoted `specular_hit_distance` to `VK_FORMAT_R32_SFLOAT` (`r32f`), bound `clamp_point_sampler_` on `R32_SFLOAT` and `clamp_linear_sampler_` on filterable targets, guarded all `pow(x, y)` calls across RT and world shaders against Adreno/Mali `pow(0, y)` NaNs, aligned static BLAS Geometry 0 1:1 with `g_tri_surfaces[prim_id]`, replaced `ALL_COMMANDS_BIT` barriers with tight stage masks, unified `kMaxFramesInFlight = 2`, and added built-in spatial RT scaling (`Native` / `Quality` / `Balanced` / `Performance`) plus `O(1)` 8-tap HDR bloom in `rt_composite_debug.comp`.
- **Android Engine, NDK Hardware MP3 & SAF `.pak`/`.zip` VFS Parity (`engine/audio/`, `platform/android/`):**
  - **NDK `AMediaCodec` MP3 Decoding (`mp3_decode.cpp` + `mediandk`):** Decodes Half-Life and CS 1.6 `.mp3` music and ambient tracks via `AMediaExtractor` + `AMediaCodec` (`memfd_create` with app-cache `TMPDIR` `mkstemp` fallback), honoring `MP3Volume`.
  - **SAF `.pak` & `.zip`/`.pk3` HD Pack Mounting (`SafRepository.kt`, `android_main.cpp`):** Streams `pak0.pak`/`pakN.pak` and `.zip`/`.pk3` HD texture packs into app storage and mounts them directly into `Engine::vfs()` and `Engine::mount_hd_pack`, supports `gsrpak://` O(1) BSP map loading from inside `.pak` archives, indexes `.mp3` and `lights.rad`, preloads CS 1.6 `hostage_entity` models/sounds, raises single-asset limits to `16 MB`, and persists `gsr_engine.cfg` plus per-mod `gsr_config.cfg`.
- **Comfortable `#11151B` Dark-Glass UI, Direct VGUI2 Touch Bridge & Gyroscope Aiming (`platform/android/`):**
  - **Desktop `#11151B` Dark-Glass Theme & Cutout Fullscreen:** Matched Android's Compose theme (`GoldSrcTheme.kt`) 1:1 with Desktop's `#11151B` dark-slate glass palette and enabled API 28+ `shortEdges` display-cutout fullscreen (`values-v28/themes.xml`).
  - **Direct Touch -> In-Engine VGUI2 & CS 1.6 Menus (`EngineVguiTouchBridgeLayer`):** Routed touch taps, drags, two-finger scroll wheel gestures, and Android Back (`ESCAPE`) directly into the in-engine 6-tab VGUI2 Options dialog and authentic CS 1.6 VGUI2 Buy/Team/Class/Radio menus when `nativeIsEngineUiOpen` is active, removing the duplicate blind Compose `CsBuyOverlay` and `CsTeamOverlay` number pads.
  - **Unobstructed 1:1 HUD, Pinned Multi-Touch & Gyro (`GameHostScreen.kt`, `GyroAimManager.kt`, `LauncherSettingsTabs.kt`):** Cleared all four screen corners for the `v0.11.1` 1:1 HL1/CS 1.6 HUD, pinned multi-touch `PointerId`s across thumbstick/look/fire, switched thumbstick geometry to `dp` with push-to-edge auto-sprint and hold/toggle crouch, added a 1–5 quick weapon slot strip and rotation-aware `Sensor.TYPE_GYROSCOPE` aiming, and exposed full Ray Tracing, Graphics, HUD/Crosshair, Audio, Touch/Gyro, and Quick Save/Load settings.
- **Verification (`Android versionCode = 60`):** Validated all 6 TBDR G-buffer/Finalize SPIR-V 1.0 + 4 RT compute SPIR-V 1.4 shaders, added spatial RT scaling, VGUI2 touch pointer hit-test, `.pak` VFS coexistence, and MP3 regression tests, passed `tools/preflight.py --clippy` (`<= 1,350` lines across all 243 source files), and verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android `arm64-v8a` APK.

## v0.11.2 — CS 1.6 Blood/Shooting Feel, Round Respawn & Team Spawns, Bot Difficulty, Smart Hostage AI, Mouse VGUI2 Buy Menu & HL1 Tram/HEV Fixes (fixes #37, #38, #65, #78, #89, #92, #93, #94, #95, #96)
- **CS 1.6 Blood Splatter, Decal Projection, Tagging & Hit Audio (`#96` — `engine/rhi/`, `engine/runtime/`, `engine/world/`):**
  - Expanded the procedural decal atlas from `64x64` (`2x2`) to `128x64` (`4x2`) with crimson blood splatter and heavy arterial headshot splatter tiles, added `Engine::spawn_blood_decal` & `spawn_blood_fx` (blood mist, gravity droplets, and HLSDK `TraceBleed` wall/floor projection behind hit targets), and replaced yellow wall sparks on flesh hits across player, bot, and turret ballistics.
  - Added CS 1.6 horizontal bullet **tagging velocity slowdown** (`0.38x..0.62x` synced directly to `PlayerMove`), upper-body hit-flinch torso recoil, `player/bhit_kevlar-1.wav` / `bhit_helmet-1.wav` / `headshot1..3.wav` / `bhit_flesh-1..3.wav` hit audio, and Hor+ 4:3 vertical FOV frustum-culling alignment (`default_fov=129`).
- **CS 1.6 Round-End Bot Respawn, Team Spawns & Condition-Zero Bot Difficulty (`#92`, `#89`, `#94` — `engine/world/`, `engine/ai/`, `engine/net/`, `engine/runtime/`):**
  - **Round Respawn & Economy (`#92`):** Reset `player_move_synced = false` plus water/fall/ground/satchel state in `CsMatchSystem::reset_bots_for_new_round()` so tick 1 after `mp_freezetime` never snaps bots back to previous-round death/corpse positions, and preserved `last_winning_team_` across `CsRoundManager::start_next_round()` so winning bots receive `$3,250` round-win awards.
  - **Strict Team Spawn Separation (`#89`):** Aligned player and bot spawn slot reservation (`reserved_ct_slot` / `reserved_t_slot`) and updated `NetServer::spawn_player()` to filter spawn points by team whenever `cl.team` is `Red` or `Blue`.
  - **Bot Difficulty Curve & Crouched Aim Fix (`#94`):** Registered `bots_difficulty`, `bots_diffuclty`, and `bot_diff` console aliases, prevented per-frame personality wipes, recalibrated `Easy (0)`..`Expert (3)` to Condition-Zero reaction/spread/recoil curves, and normalized crouched player Hull-3 (`feet+18u`) origins to `feet+36u` so Easy bots aim chest instead of auto-headshotting crouched players.
- **CS 1.6 Hostage StudioMDL Variants & Fear/`PlayerMove` AI (`#95` — `engine/world/`, `engine/runtime/`):**
  - Parsed both `hostage_entity` and CS `monster_scientist` with `body`/`skin` StudioMDL submodel selection (`select_mdl10_body_batches`, `hostage01..04.mdl` fallbacks, case-insensitive `*T.mdl` external textures) and floor-normalized spawn origins so floor-authored hostages never sink `36u`.
  - Implemented `CsHostageState` (`Idle`, `Following`, `Hesitant`, `Cowering`, `Rescued`, `Dead`) driven by nearby gunfire/explosion fear with CT `+use` reassurance, migrated hostage locomotion onto `physics::PlayerMove` (stairs, crouch vents, auto-opening doors), and fixed double `+$1,000` rescue cash payouts.
- **Authentic Mouse-Driven CS 1.6 VGUI2 Buy Menu & Cursor Relock (`#93` — `engine/ui/`, `engine/runtime/`, `platform/desktop/`):**
  - Rebuilt `HudRenderer::draw_cs_buy_menu_vgui` in authentic CS 1.6 Steam olive-charcoal VGUI2 style (preserving the `v0.11.1` 1:1 original in-game HUD untouched) with beveled item/price rows, `clear_buy_preview_texture()` TGA cache reset, Equipment category previews, 7-row weapon specification table (`Origin`, `Caliber`, `Clip`, `Rate of Fire`, `Weight`, `Special`), and clickable 4-button Quick-Buy footer (`Auto-Buy F1`, `Re-Buy F2`, `Primary Ammo ,`, `Pistol Ammo .` + default `O`/`,`/`.`/`F1`/`F2` keybinds).
  - Wired full mouse hover, left-click selection, right-click Back/Close across Buy/Team/Class/Radio menus on Win32, Linux X11, and macOS Cocoa, and fixed automatic Win32 cursor relock when closing gameplay overlays.
- **Half-Life 1 Campaign (`c0a0d`, `c0a0e`, `c1a0d`) & MP5 M203 Fixes (`#37`, `#38`, `#65`, `#78` — `engine/world/`, `engine/runtime/`):**
  - **Moving Tram 1:1 Carry (`#37`):** Removed grounded `base_velocity = carry / dt` double-integration while translating riders on moving `func_tracktrain` platforms (`c0a0d.bsp`).
  - **Parented Tram Cabin Door & Barney Script (`#38`):** Attached enclosed `func_door` / `func_door_rotating` / `func_wall_toggle` cabin brushes (`parent_mover_id >= 0`, including `mover.id == 0`) across spawn snap, frame movement, and `apply_landmark_transition()`, prevented tunnel blast-door heuristics from auto-opening parented cabin doors, and added underscore-insensitive Barney `scripted_sequence` matching (`c0a0e.bsp`).
  - **HEV Suit Pedestal (`#65`):** Added pre-suit campaign map gating (`c1a0d.bsp`), pedestal glass LOS obstruction checks before `item_suit` pickup, and `fvox/bell.wav` + `HEV_AAx` boot sequence playback.
  - **MP5 M203 40mm Projectile (`#78`):** Bound nose-forward `models/grenade.mdl` (`+X` 40mm AR shell) for player and bot MP5 M203 grenades, preloaded `dm_projectiles()` before entity atlas rebuilds, and fixed non-FFA bot `weapon_9mmar` alt-fire (`rapidcore.bsp`).
- **Architecture & Verification (`Android versionCode = 59`):** Split `ui.rs`, `vgui_resources.hpp`, `engine_remote_models.cpp`, and `engine_commands.cpp`, enforced a repository-wide `<= 1,350`-line source cap in `tools/preflight.py`, added `tests/test_v0112_gameplay_ai_ui.cpp`, and verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android APK.

## v0.11.1 — Exact 1:1 Original HL1/CS 1.6 Player HUD & Modern Dark-Glass Menus / Settings Overhaul (`#90`)
- **Exact 1:1 Original Half-Life 1 & Counter-Strike 1.6 In-Game Player HUD (`#90` — `engine/ui/`, `engine/runtime/`, `shaders/ui/hud_2d.frag`):**
  - **Gamma-Accurate `SPR_ADDITIVE` Composition & Canonical `640x480` Scale:** Added `is_additive` sRGB shader conversion (`srgb_to_linear(col.rgb * col.a)`) so GoldSrc amber `(255, 160, 0)` additive HUD sprites keep exact CRT color and scanline detail without red-shift or highlight blowout, paired with quantized `640x480` HUD scaling (`compute_goldsrc_hud_scale` + `hud_scale` CVar) anchored at `(10, 10)` top-left.
  - **Unified HL1 & CS 1.6 `640hud` Weapon Selection Buckets:** Rendered native `20x20` `bucket1..5` headers & `bucket0` pips, native `170x45` weapon cards with zero dark backing boxes, `selection` corner brackets, and HLSDK two-part bright-green + translucent-amber `20x4` inline ammo bars at `(x + 10, y + 2)` and `(x + 35, y + 2)` across Half-Life 1 and all 28 Counter-Strike 1.6 `sprites/weapon_*.txt` scripts, displayed transiently on weapon selection/cycling (`weapon_hud_flash_timer_`).
  - **Authentic Vitality, Flashlight, Ammo, Pickup History & Scope HUD:** Added top-right `flash_empty`/`flash_full`/`flash_beam` flashlight battery HUD, bottom-left `cross` + `divider` + bottom-up `suit_empty`/`suit_full`, CS `number_0..9` round timer, bottom-right `clip | reserve + <weapon>_ammo` sprites (hidden on melee/empty hands, with zero invented `"RELOADING"`, `"CROWBAR"`, or `"[E] USE"` text prompts), right-edge fading `pickup_history` sprites, circular `sniper_scope.spr` / 64-band lens mask, and pill-free floating death notices.
- **Modern Dark-Glass Menus, Proportional Typography & 6-Tab Settings Overhaul (`#90` — `engine/ui/`, `engine/rhi/`, `engine/runtime/`, `platform/desktop/`):**
  - **Proportional Mixed-Case Font & Multi-Backend 2D Scissor Clipping:** Added a `1024x512` 4x4-supersampled quadratic-Bezier proportional sans-serif font (`ui_font.hpp/.cpp`) with true `a-z`, `A-Z`, tabular digits, and pixel-exact `measure_text`/`clip_text`, plus per-batch hardware 2D scissor clipping (`rhi::HudDrawBatch` `clip_x/y/w/h`) across **Vulkan** (Android rotation-aware), **DirectX 12**, and **Apple Metal**.
  - **Modern Widget Kit & 6-Tab Options Overhaul:** Built `#11151B` dark-glass UI controls with `#FFAE19` GoldSrc amber accents (`ui_widgets.hpp/.cpp`: draggable horizontal sliders, pill toggles, top-Z dropdown popovers, keybind badges, and scrollbars), fixed the 7-row `Mouse` tab cutoff so `HL1 Shift Key Mode` is visible and interactive, added a Live Crosshair Preview on `Mouse`, added a 19-action click-to-rebind `Controls` tab with keyboard/mouse/wheel capture and `Reset Defaults`, and upgraded Main/Pause Menu, Console, In-Engine Launcher, Server Browser, Create Server, Friends, and CS Buy/Team/Class/Radio menus.
- **Verification (`Android versionCode = 58`):** Expanded `tests/test_v01101_hud_vgui.cpp` (`test_v0111_authentic_hud_and_modern_settings`) and `tests/test_multiplayer_ui_v09.cpp`, confirmed every `.cpp`/`.hpp`/`.mm`/`.rs` file stays `<= 1,350` lines, and verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android APK.

## v0.11.0.1 — Bot `PlayerMove` Physics, In-Game Graphics API Switcher, Original HL1 Crosshairs & `640hud` Weapon UI, Vanilla Shift Switch & Hazard Course Fixes (`#85`–`#87`)
- **Complete Bot `PlayerMove` Physics Rework (`#77`, `#85` — `engine/world/`, `platform/windows/launcher/`):**
  - Migrated Counter-Strike 1.6 and Half-Life 1 DM bot movement, gravity, friction, `18u` step-up, standing/crouched Hull-1/Hull-3 transitions (`32x32x72` / `32x32x36`), ladders, and water buoyancy completely onto `physics::PlayerMove`, making bot hull collision and movement physics 1:1 identical to the human player (`de_dust2.bsp` flying/hovering bot fix).
  - Resolved a Linux/macOS `clippy -D warnings` unused `hidden` parameter warning in `platform/windows/launcher/src/sdks.rs`.
- **In-Game VGUI2 Graphics API Switcher, Authentic HL1 Crosshairs, Original `640hud` Weapon Selection UI & Pre-Suit HEV Gate (`#79`, `#80`, `#81`, `#62`, `#86` — `engine/ui/`, `engine/runtime/`, `platform/desktop/`, `tests/`):**
  - **VGUI2 Graphics API Selector (`#79`):** Added a `GRAPHICS API (RHI)` selector (`Auto` / `DirectX 12` / `Vulkan` / `Metal`) to in-game VGUI2 `OPTIONS -> VIDEO` and wired immediate `save_desktop_settings()` persistence on `APPLY`/`OK` across Win32, Linux X11, and macOS Cocoa so `r_backend` is written directly to `gsr_engine.cfg` / `gsr_settings.cfg`.
  - **Original Half-Life `crosshairs.spr` Reticles (`#80`):** Parsed per-weapon `sprites/weapon_*.txt` (`640`/`320` resolution blocks) and `sprites/hud.txt` `crosshair` entries (`sprites/crosshairs.spr`), suppressed reticles on empty hands, melee, and throwables (`weapon_crowbar`, `weapon_handgrenade`, `weapon_satchel`, `weapon_tripmine`, `weapon_snark`), and rendered authentic `crosshairs.spr` sub-rectangles on HL1 firearms while preserving dynamic CS 1.6 crosshairs in `cstrike`.
  - **Original Half-Life `640hud1..7.spr` 5-Bucket Weapon Selection Bar (`#81`):** Added `hud_hl1_weapons` (`engine/ui/src/hud_hl1_weapons.cpp`) rendering authentic `bucket1..5` slot headers, collapsed `bucket0` pips, expanded `weapon` / `weapon_s` silhouettes with additive `selection` frames, inline green primary/secondary reserve ammo bars, and red empty-weapon tinting across both `hud_fastswitch 0` preview and `1`–`5` / wheel switches.
  - **Pre-Suit HEV HUD Gate (`#62`):** Hid Half-Life Health, Armor/Suit battery, damage directional indicators, and weapon selection HUD elements prior to equipping `item_suit` (`!is_cstrike && !has_suit`) on `t0a0` and `c0a0`–`c1a0d`.
- **Vanilla HL1 Shift-Run Switch & Server Sprint Rule, `func_pushable` `+use` Pulling/Sweep & `t0a0d` Elevator Button Fix (`#82`, `#63`, `#64`, `#87` — `engine/world/`, `engine/ui/`, `engine/net/`, `engine/runtime/`):**
  - **Vanilla HL1 Always-Run & Shift Mode Switch (`#82`):** Removed the non-vanilla `1.25x` HL1 `Shift` sprint multiplier so Half-Life runs at vanilla GoldSrc `sv_maxspeed` by default, added client CVar `cl_hl1_shift_mode` (`0` = `OFF (VANILLA)`, `1` = `SHIFT TO WALK`, `2` = `SHIFT TO SPRINT`) in VGUI2 `OPTIONS -> MOUSE`, and added server rule `sv_allow_sprint` (`0/1`, default `0`) in VGUI2 `Create Server` replicated via `MsgType::MatchState`.
  - **`func_pushable` `+use` Pulling & Swept Solid Hull Separation (`#63`):** Implemented HLSDK `CPushable::Use` (`+use` + movement pulling crates backward, sideways, or forward within `64u` reach) alongside swept AABB box collision against static BSP world hulls, dynamic brushes, and `resolve_player_pushable_separation` against the player's `32x32` hull (`t0a0b1.bsp`).
  - **Hazard Course `t0a0d` Level-Changing Elevator Button (`#64`):** Prevented non-talkable/hologram `monster_generic` guides from hijacking `+use` near buttons, prioritized aimed buttons (`facing > 0.72`) over nearby NPCs, added inflated (`+5u`, `<= 96u`) look-ray AABB intersection for thin/recessed `func_button` brushes, and attached interior elevator buttons (`parent_mover_id`) so they travel cleanly with moving platforms.
- **Verification (`Android versionCode = 57`):** Added `tests/test_v01101_hud_vgui.cpp` (`v01101_hud_vgui` CTest target), expanded bot `PlayerMove` physics & Hazard Course pushable/elevator/shift unit tests, confirmed every `.cpp`/`.hpp`/`.mm`/`.rs` file stays `<= 1,350` lines, and verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android APK.

## v0.11.0 — Hardware Ray Tracing (DX12 / Vulkan / Metal), AI Denoising & Upscalers (DLSS / FSR) & Native HD Texture Packs (`#83`)
- **Hybrid & Full Inline RayQuery Ray Tracing (`r_rt_mode 0/1/2` — `engine/rhi/`, `engine/formats/`, `engine/runtime/`, `shaders/rt/`, `docs/specs/RAY_TRACING.md`):**
  - Implemented optional compute **Inline RayQuery** ray tracing across **DirectX 12** (DXR Tier 1.1 / SM 6.5 DXIL), **Vulkan 1.2+** (`GL_EXT_ray_query` / SPIR-V 1.4), and **Apple Metal** (`MTLAccelerationStructure`), while keeping default `r_rt_mode 0` untouched classic raster with zero RT VRAM allocation.
  - Added static & dynamic brush BLAS/TLAS construction with `ALLOW_COMPACTION`, per-frame scratch rings, contiguous opaque Geometry 0 (`1:1` `g_tri_surfaces[prim_id]` lookup) + non-opaque Geometry 1 for architectural glass/water, and full MRT guide buffers (`LinearDepth`, `MotionVectors` with real per-vertex skinned entity motion, `WorldNormalRoughness`, `DiffuseAlbedo`, `SpecularAlbedo`, `SpecularHitDistance`, `ReactiveMask`, `TransparencyMask`, and isolated `ViewmodelDepthHw`) plus `r_rt_debug 1..10` visualizers and `kViewMaskMain` coexistence with AI Studio Live PiP Bot Camera.
  - Built physical BSP light & PBR material extraction (`rt_scene_extract.cpp`: `light_environment`, `light`, `light_spot`, `lights.rad`, and recessed-aperture-offset `AreaEmissive` clustering including static `func_wall`/`func_illusionary` fixtures), visibility-aware Top-8 -> 4 shadowed direct lighting, shadowed 1-bounce diffuse GI with NEE emissive energy conservation, glossy GGX reflections, Fresnel architectural glass pane RT reflections (`trace_translucent_pane`), volumetric sun/flashlight shafts, procedural sky/clouds, and ACES Filmic HDR bloom/composite.
  - Shipped a clean-room built-in **SVGF** temporal reprojection + 3-iteration A-Trous spatial denoiser as the cross-platform baseline fallback.
- **Runtime-Loaded Vendor Upscaler, AI Denoiser & Frame Generation Adapters (`engine/rhi/src/upscalers/`, `platform/windows/launcher/`):**
  - Added an isolated, runtime-loaded plugin adapter layer (`StreamlineAdapter`, `FidelityFxAdapter`, `UpscalerRegistry`) with zero proprietary DLLs or vendor headers committed to Git and strict mutual exclusion (built-in SVGF never stacks with DLSS Ray Reconstruction or FSR Ray Regeneration).
  - **NVIDIA Streamline 2.14 (`DX12` + `Vulkan` manual hooking):** `DLSS-RR` (`sl.dlss_d`), `DLSS-SR` (`sl.dlss`), `DLSS-G` (`sl.dlss_g` with upgraded DXGI swapchain & post-tonemap `HudlessColor`), `Reflex` + official `PCL` lifecycle markers (`0..5`), and a capability-gated `DLSS 5` (`kFeatureDLSS_NR`) hook.
  - **AMD FidelityFX SDK 2.4 (`DX12` + `Vulkan`):** FSR Upscaling (`4.1.2` with `3.1.6` fallback), FSR Frame Generation (`4.0.2`), and capability-gated FSR Ray Regeneration (`1.2.1`, DX12 + Win11 + RX 9000+).
  - Added a VGUI2 **Ray Tracing** Options tab (`RtOptionsModel` / 12 RT CVars), Windows Rust Launcher RT/Upscaler/Denoiser/Frame Gen/HD Pack controls, and optional verified runtime SDK download scripts (`platform/windows/launcher/src/sdks/`).
- **Native `.zip` HD Texture Pack Loader & Offline AI/PBR Upscaler Tool (`engine/core/`, `engine/formats/`, `engine/runtime/`, `tools/gsr_upscale_pack.py`):**
  - Implemented clean-room `ZipArchive` VFS mounting (`Engine::mount_hd_pack`, `r_hd_textures 0/1`) so TrueColor 4×/8× HD texture packs load directly from `.zip` archives under `<mod>_addon/` without unpacking thousands of loose files.
  - Normalized BSP v30 texture UVs against original miptex header dimensions so 4×/8× HD external overrides render with zero UV stretching, and shipped `tools/gsr_upscale_pack.py` for offline GPU AI/PBR texture pack generation.
- **Verification (`Android versionCode = 56`):** Added `tests/test_rt_foundation.cpp` covering RT denoiser mutual exclusion, Halton jitter/mip-bias, embedded DXIL SM 6.5 & SPIR-V 1.4 canary validation, BLAS opaque/translucent partition ordering, `AreaEmissive` aperture offset & deduplication, `func_wall` vs `func_door` extraction, `.zip` VFS HD overrides, and RT Options UI CVar round-trips; verified 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android APK.

## v0.10.5 — Smart Bot AI, Posed StudioMDL OBB Hitboxes, Live PiP Bot Camera, Puppeteer Debugger, Bot Physics & Net Bot Replication (`#72`–`#75`)
- **Live Picture-in-Picture (PiP) Bot Camera, 1st-Person Self-Culling, Player 3D Model & Bot Puppeteer (`#72` — `engine/rhi/`, `engine/world/`, `engine/runtime/`, `platform/windows/launcher/`):**
  - Added a multi-backend secondary 3D sub-viewport (`PipCameraDesc` + per-batch `view_mask` filtering across **Vulkan**, **DirectX 12**, **Apple Metal**, and **Null** RHI backends) with a 2D HUD tactical monitor bezel, bot state header, and mini aim reticle (`bot_pip 0/1/2`, `bot_pip_scale`, `bot_pip_corner`, `bot_pip_fov`, `bot_pip_next`/`bot_pip_prev`), dual-frustum culling, and full-world BSP batch fallback when viewing remote bots across PVS leaves.
  - Culled a watched bot's own `.mdl` character and `p_*.mdl` weapon when viewing through *that* bot's 1st-person eyes (`AiStudioCamMode::BotFirstPerson`, dead `SpectatorCamMode::FirstPerson`, or `bot_pip 1`), rendered the **local human player's 3D character `.mdl` + bone-merged `p_*.mdl`** in PiP and external/bot cameras, and fixed inverted 1st-person bot pitch (`-motor().pitch_deg()`) and crouched player head aim-overshoot (`+18u` Hull-3 canonical Z normalization + `-5u` crouched head offset).
  - Added pose-preserving mid-action freeze (`bot_pose_freeze 1` / `bot_pose_toggle`), synced evaluated two-layer `Mdl10Model` + `MdlBoneMatrix` transforms into `CsBot` every frame for authentic per-bone posed StudioMDL OBB hitbox raycasting, added a 12-edge color-coded 3D OBB wireframe overlay (`bot_debug_hitboxes 1/2`), and shipped the full **Bot Puppeteer & Teleport Suite** (`bot_tp`, `bot_bring`, `bot_goto`, `bot_cmd reload|crouch|stand|jump|crouchjump|shoot|altfire|use|weapon|throw|plant|defuse|fake_defuse|move_here|look_me|look_here|anim|freeze_pose|stop|resume`) mirrored across C-ABI FFI (`opcodes 14..18`) and the native Rust AI Debug Studio (`ai_studio.rs`).
- **Shot-Time 3D Raycast Ballistics, Lightmap Stealth & Unified `UtilityBrain` / `HumanMotor` Execution (`#73` — `engine/ai/`, `engine/world/`, `engine/runtime/`):**
  - Replaced RNG `hit_prob` dice-rolls with shot-time 3D bullet raycasting (`cs_match_bot_ballistics.cpp`: `trace_hull(0)` + CS 1.6 wallbang penetration up to `48u` + multi-pellet shotgun cones + intermediate teammate/hostage/enemy body-blocking with `mp_friendlyfire` + live player OBB hitgroups), eliminating behind-wall jiggle-peek hit desync and spawning authentic bullet decals, impact sparks, and breakable brush damage (`BotBulletImpact`).
  - Fed live player `velocity_goldsrc` (LKP sprint extrapolation), HP/armor, weapon threat, and BSP `R_LightPoint` ambient stealth + muzzle-flash/flashlight reveal into `PerceptionSystem`, wired `UtilityBrain` winners and `HumanMotor` (`compute_lead_aim`, `compute_separation`, `air_strafe`, `update_stuck_watchdog`) into active locomotion/aim, and fixed `CLEARED_SECTORS` simulation clock + `bot_debug 3` `BRAIN` HUD output.
- **Bot Physics, Solid Actor Hull Collision, Deep-Water Swimming/Drowning, Hazards/Platforms & CS 1.6 Tactical Fixes (`#74` — `engine/ai/`, `engine/world/`, `engine/runtime/`):**
  - Implemented solid `32x32x72` / `32x32x36` actor-vs-actor & player-vs-bot hull collision (`cs_match_bot_physics.cpp` with crouched bot head-boosting), deep-water buoyancy + 3D swimming + `12s` breath drowning (`10 HP/s`), GoldSrc fall damage (`> 580 u/s` impact curve, lethal `>= 980 u/s`), `WorldSimulation` `trigger_hurt`/lava/slime/`trigger_push`/`func_conveyor` integration, smooth `func_plat`/`func_tracktrain`/`func_door` mover delta carry, and higher A* pathfinder throughput (`10` + `8` solves/tick).
  - Included the live human player in `alive_t_members()` / `alive_ct_members()` (fixing 1v1 post-plant fake-defuse baits and 1vX weapon-save decisions), enforced `<= 96u` + `on_ground` + unobstructed Hull-0 LOS + single-defuser lock + live HUD `defuse_progress` on C4 defusals (`cs_match_tactical.cpp`), added hostage & escorting-CT A* routing avoiding `kNoHostage | kLadder` edges, and added per-weapon CS 1.6 reload durations (`AWP 3.60s`, `AK-47 2.45s`, `M4A1 3.05s`, `M249 4.70s`, per-shell shotguns), finite reserve ammo + sidearm fallback, eco dropped-rifle scavenging, and CT Tactical Shield front-arc bullet deflection.
- **Half-Life 1 DM Physical Projectiles & Energy Beams, Wall Chargers, `crossfire` Siren & Multiplayer Bot Snapshot Replication (`#75` — `engine/world/`, `engine/net/`, `engine/runtime/`):**
  - Replaced frame-0 hitscan on HL1 DM projectile weapons with physical 3D projectiles rendered across Main & PiP viewports (`hl1_dm_bot_weapons.cpp`: `RpgRocket` `1200 u/s` + `120 HP` / `250u` LOS splash, `CrossbowBolt` `2000 u/s`, arcing contact `M203Grenade` `800 u/s`, bouncing `3.0s` `HandGrenade`) plus crossed 3D quad `DmBeamSegment` ribbons for `weapon_gauss` (with thin-wall penetration) and `weapon_egon`.
  - Exported `func_healthcharger` and `func_recharge` wall stations from `WorldSimulation` so injured/low-HEV HL1 DM bots route to wall chargers and channel `+use` (`12 HP/s`, `10 AP/s`), and wired `crossfire` airstrike button activation to `trigger_dm_crossfire_siren` (`BUNKER_RUSH`) + bunker blast-door `+use`.
  - Added Listen/Dedicated Server bot entity snapshot replication (`MsgType::BotSnapshot = 15`, virtual slots `>= kBotSlotBase`) and server-side remote client hitscan hit resolution (`BotHitEvent` + `HitConfirm`) so connected multiplayer clients see, fight, and kill server bots.
- **Verification (`Android versionCode = 55`):** Added `test_v0105_batch1_pip_puppeteer_hitboxes()`, `test_v0105_batch2_ballistics_stealth_brain()`, `test_ai_bots_physics.cpp`, `test_cs_tactical_v0105.cpp`, and `test_hl1_dm_track4.cpp`; verified `preflight.py --clippy`, `ASan/UBSan` CTest, and 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal, and Android APK.

## v0.10.4 — GoldSrc Engine Parity Overhaul: Core Spine, Studio/BSP Formats, CS 1.6 Gunplay, Controllable Vehicles & Turrets, Dynamic Lighting, Environmental DSP/MP3 Audio, VGUI2 Menus & Modular Codebase (`#61`, `#66`–`#70`)
- **Core Engine Spine, VFS Search Chain, Flagged CVars & Live Keybinds (`#61` — `engine/core/`, `engine/runtime/`):**
  - Implemented GoldSrc fixed-point/angle math (`AngleVectors`, `VectorAngles`, `AngleMod`, `BoxOnPlaneSide`), `FCVAR_ARCHIVE` / `FCVAR_SERVER` / `FCVAR_USERINFO` / `FCVAR_CHEAT` / `FCVAR_PROTECTED` CVar flags with numeric `[min, max]` clamping and change callbacks, and a frame-queued command buffer (`Cbuf` with `wait`, `;` tokenization, `exec`, and recursion-guarded `alias`).
  - Upgraded `Vfs` with the authentic GoldSrc priority search chain (`<mod>_downloads` → `<mod>_addon` → `<mod>_hd` → `<mod>` → `fallback_dir`/`valve` → `platform`, loose files over `pak0.pak..pakN.pak`) and case-insensitive POSIX path resolution.
  - Added full GoldSrc keybinding & `+/-` hold-action routing (`bind`, `unbind`, `unbindall`, `binddefaults`, `writecfg`, mouse buttons & wheel) and `config.cfg` archival.
- **StudioMDL v10, BSP30 64-Lightstyles, WAD3 Fonts/Decals, Sprites & Aux Formats (`#66` — `engine/formats/`):**
  - Expanded `mdl10` with per-bone OBB hitboxes (`mstudiobbox_t`), bone controllers (`0..3` + mouth `4`), attachments (`mstudioattachment_t`), bodyparts/submodels (`CalcBodygroup`), skin family remapping, and animation events (`mstudioevent_t`).
  - Added BSP v30 4-layer (`face.styles[0..3]`) 64-lightstyle (`0..63`) dynamic block restaging, recursive `R_LightPoint` world ambient/direct sampling, `+0..+9` / `+a..+j` / `-0..-9` / `scroll` texture animation groups, WAD3 `TYP_QPIC` (`0x42`), `TYP_FONT` (`0x46` `qfont_t`), and `decals.wad` index-alpha decoding, all 5 GoldSrc `.spr` orientations & frame groups, and `sound/materials.txt` + `titles.txt` + `skill.cfg` parsers (`goldsrc_aux`).
- **23-Monolith Modular Decomposition (`#67` — `engine/`, `platform/`, `tests/`):**
  - Split 23 oversized translation units into cohesive, single-responsibility modules so every `.cpp`/`.mm` file in the repository stays strictly `<= 1,350` lines without altering public behavior or C++/Rust FFI contracts.
- **Entity Physics (`sv_physics`), 7-Hitgroup OBB Raycasting, CS 1.6 `FireBullets3` Gunplay & Controllable Vehicles/Turrets (`#68` — `engine/physics/`, `engine/world/`, `engine/runtime/`):**
  - Added `sv_physics` movetypes (`MOVETYPE_PUSH`, `STEP`, `TOSS`, `BOUNCE`, `FLY`, `FLYMISSILE`, `NOCLIP`) with 3-axis brush mover push/carry & `blocked` reversal, plus authentic `PlayerMove` duck-hull transitions (`0.4s` spline, eye `28u`/`12u`), jump stamina, `PM_CheckFalling` fall damage (`> 580 ups`), drowning (`12s` air supply), slime/lava damage, and `trace_texture` material footsteps.
  - Implemented 7-hitgroup StudioMDL per-bone OBB raycasting (`3.0x` head, `1.25x` stomach, `0.75x` leg), CS 1.6 `FireBullets3` multi-surface wallbang penetration, 2D `KickBack` recoil & `2.0x punchangle`, `3.0x` knife backstabs, pin-pull grenade hold & `env_Explosion`/smoke occlusion, functional Nightvision (`N`), full `$1400..$3400` loss-streak economy & round-reset cleanup.
  - Added controllable **`func_tracktrain` / `func_vehicle` + `func_traincontrols`** (`+use` boarding, throttle gears `-1..4`, steering, crush damage) and **`func_tank`, `func_tankmortar`, `func_tanklaser`, `func_tankrocket`** mounted/autonomous turrets (`+use` mount, yaw/pitch cones, laser/rocket/mortar ballistics).
- **Dynamic Point/Entity Lighting, Render Modes, Surface-Lit Decals, Fog & Vulkan/DX12/Metal Visual Parity (`#69` — `engine/rhi/`, `shaders/`, `engine/runtime/`):**
  - Added up to 16 GPU dynamic point lights (`dlight_t` muzzle flashes, explosions, RPG rockets, projected HEV flashlight), live 64-lightstyle (`light_environment` + switchable `light` `32..63`) lightmap atlas restaging, and `R_LightPoint` ambient shading on StudioMDL props, bots, pickups, and viewmodels.
  - Implemented all 6 GoldSrc `rendermode`s (`Normal`, `Color`, `Texture`, `Glow`, `Solid`, `Additive`) and `renderfx` pulses/strobes/flickers/hologram, all 5 3D sprite orientations, `TE_BEAMPOINTS` / `env_beam` / `env_laser` camera-facing ribbons, depth-biased lightmap-tinted impact/scorch decals (`r_decals`), `STUDIO_NF_CHROME` view-normal UVs, `env_fog` (`gl_fog`), `gamma`/`brightness`, `V_CalcRoll` strafe roll, underwater wave warp, CS NVG phosphor post-FX, true `cl_righthand 0` viewmodel mirroring + front-face winding swap, and sRGB swapchain parity across Vulkan, DirectX 12, and Apple Metal.
- **`CHAN_*` Audio Engine, `room_type` Reverb DSP, ADPCM/MP3 Music Bus, VGUI2 Options/MOTD/Class/Radio Menus & Console UX (`#70` — `engine/audio/`, `engine/ui/`, `engine/runtime/`, `platform/desktop/`):**
  - Upgraded `AudioEngine` with entity-tracked `CHAN_AUTO..CHAN_STATIC` channel replacement, `SND_STOP` / `SND_CHANGE_VOL` / `SND_CHANGE_PITCH`, 29-preset (`room_type` `0..28`) Schroeder-Moorer stereo reverb + underwater 2-pole low-pass filter + `env_sound` spatial radius/LOS triggers, Microsoft & IMA ADPCM WAV decoding, cross-platform + clean-room portable MP3 decoding (`MP3Volume`, `bgmvolume`, `mp3` & `cd` commands), native macOS CoreAudio `AudioQueue` output, and rich `sentences.txt` VOX `(p..)(v..)(s..)(e..)(t..)` modifiers & pauses (`speak`/`spk`/`stopsound`).
  - Added the 4-tab VGUI2 **Options** dialog (Audio, Video, Mouse & Crosshair, Multiplayer & HUD), scrollable **MOTD / Map Briefing** window (`maps/<map>.txt` / `motd.txt`), CS 1.6 **Team → Class Appearance** selector (`joinclass`), CS 1.6 **`Z`/`X`/`C` (`radio1..3`)** radio menus with voice/chat & allied bot tactical acknowledgments, live `cl_crosshair_*` CVars, `hud_fastswitch 0` two-step weapon bucket preview (`+attack` confirm), and Console `PageUp`/`PageDown`/wheel scrollback, `map`/`exec`/`mp3` argument Tab-completion, `clear`, and `condump`.
- **Verification (`Android versionCode = 54`):** Added comprehensive unit & integration test suites (`test_core_formats_v010.cpp`, `test_v0104_batch3.cpp`, `test_v0104_batch4.cpp`, `test_v0104_batch5.cpp`); verified `preflight.py --ci`, `check_ffi_abi.py`, and 5/5 green CI across Linux Release, Linux ASan/UBSan, Windows MSVC + DX12 + Rust Launcher `--self-test`, macOS Metal + CoreAudio, and Android APK.

## v0.10.3 — Smart Bot Scavenging, HL1/CS Split, Two-Layer MDL Animation, Native Rust AI Debug Studio & Hazard Course Fixes (fixes #39, #44–#50)
- **Authentic HL1 DM Bot Scavenging, HL1 vs. CS 1.6 Feature Split & Smooth Traversal (`#50` — `engine/ai/`, `engine/world/`, `engine/runtime/`):**
  - HL1 Deathmatch bots spawn with the authentic Crowbar + 9mm Handgun (`17/68`) instead of free endgame weapons (`#50`), actively scavenging ground `weapon_*`, `ammo_*`, `item_healthkit`, and `item_battery` pickups (`WorldSimulation::try_collect_pickup_for_actor()`) with real respawn timers and per-slot reserve ammo tracking.
  - Strictly decoupled **Half-Life (`valve` FFA Deathmatch & Campaign)** from **Counter-Strike 1.6 (`cstrike` `T`/`CT` rounds)**: Half-Life uses `kCsTeamNone` (`0`), classic HL1 DM rosters and player models (`gordon`, `helmet`, `barney`, `gina`, `hgrunt`, `recon`, `robo`, `scientist`, `zombie`), continuous arena movement while firing (no CS counter-strafe/tap pauses), and a clean `HL1 DM BOT DEBUG | FFA BOTS=...` HUD & 3D beacon layout with zero `T`/`CT` team labels or cash metrics.
  - Eliminated bot back-and-forth radius oscillation and corner-ambush freeze loops via `2.0s` goal commitment + `+20%` pickup hysteresis, preserved in-progress A* path waypoints across periodic re-plans, map-wide distant waypoint patrol selection, progressive stuck waypoint skipping, and a `10.0s` ambush cooldown consuming heard sound timestamps.
  - Added a 5-factor **Dynamic Confidence (`0–100%`)** model (vitals, weapon tier & ammo, backup, terrain, momentum, plus live `AUTO` / `0%..100%` override) and normalized `NavGraph` Hull-3 vent/duct crouching (`36u` crouched hitboxes, breakable vent-grate shattering, mid-air crouch-jumps).
- **Two-Layer MDL v10 Gait/Aim Skeletal Animation & `STUDIO_MERGE` Hand Weapons (`engine/formats/`, `engine/runtime/`):**
  - Implemented GoldSrc two-layer skeletal blending (`evaluate_mdl10_layered_pose` — lower-body `gaitsequence` legs blended with weapon-grip-matched `ref_aim_*` / `ref_shoot_*` / `ref_reload_*` upper-body spines), `mstudioseqdesc_t::numblends` multi-blend pitch interpolation, real-time velocity-matched gait clocks (eliminating hyper-fast foot sliding), `0.0s`-triggered shoot/reload action clocks, and `STUDIO_MERGE` (`evaluate_mdl10_merged_pose`) bone-merging of `models/p_*.mdl` world weapons directly onto `Bip01 R Hand` for both bots and remote multiplayer players.
- **Native Rust `eframe`/`egui` AI Debug Studio (`platform/windows/launcher/`, `engine/runtime/`):**
  - Replaced the legacy in-game C++ HUD overlay with a native **Rust `eframe`/`egui` AI Debug Studio** (`AI Studio` launcher tab, detachable pop-out OS window, and `goldsrc_launcher --ai-studio` companion mode) backed by lockstep `#[repr(C)]` C-ABI Direct FFI (`gsr_ffi_get_ai_studio_snapshot` / `gsr_ffi_send_ai_studio_command`) and an automatic `127.0.0.1:27099` localhost UDP loopback fallback (zero FPS mouse capture interference when toggling `F4` / `ai_debug_studio 1` 3D overlays):
    - Mode-aware Half-Life FFA vs. CS 1.6 `T`/`CT` roster & badges, live **Bot Camera** (`Player`, `1st-Person POV`, `Chase`, `Free-Cam`), `Pause` / `Resume`, deterministic **`Step +1 Tick`**, continuous **`0.05x..2.0x` Time-Scale** slider, `Freeze Bots`, `Bounty Coalition`, and `Sound Ping`.
    - Live **Dynamic Confidence** 5-factor bars + continuous `0..100%` override slider, rolling 120-sample Confidence/Speed sparkline chart, top-6 IAUS Utility AI bars, weapon/scavenge inventory, perception/geometry telemetry, and an interactive zoomable/clickable **2D Tactical Radar**.
- **Half-Life 1 Hazard Course & Campaign Fixes (`#39`, `#44`–`#49` — `engine/formats/`, `engine/world/`, `engine/runtime/`, `engine/rhi/`):**
  - **Spinning Bridge Crankwheel (`#46`, `t0a0a.bsp`):** Blocked direct `+use` on `momentary_rot_button`-driven bridges (`SF_MOMENTARY_DOOR` / `spawnflags & 2` and target-linked `momentary_door`), synchronized dynamic collision hull rotation & standing rider yaw/orbital carry with the crankwheel, and restricted wheel auto-return strictly to `SF_BUTTON_AUTO_RETURN` (`spawnflags & 16`).
  - **Empty-Handed Spawn & Clean HUD (`#39`, `#44`):** `t0a0` Hazard Course and `c0a0*` intro maps start empty-handed without phantom ammo counters, single-player pickups no longer respawn on multiplayer timers, and `WeaponArsenal::reset_empty_loadout()` auto-equips the first weapon collected.
  - **Obstacle Progress Wall Lights, Sprites & Firing Range (`#45`, `#48`):** Fixed canonical GoldSrc `+0..+9` (inactive) <-> `+a..+j` (active) brush texture toggling, `update_sprite_vertices` dynamic `env_sprite` visibility updates across Vulkan/DX12/Metal, `button_target` latching, `multi_manager` `#N` suffix stripping (`ts = 1`), and `multisource` range gate activation.
  - **Breakable Pushable Crates (`#47`) & Elevator `trigger_changelevel` (`#49`):** Added floor-bouncing gravity debris chunks (`WorldFxKind::Debris`), prevented broken `func_pushable` ghosts, refreshed post-transition dynamic collision brush transforms before spawn rescue, and prevented empty parked elevators from re-triggering level transitions.
- **Verification (`Android versionCode = 53`):** Added `test_v0103_bot_scavenging_and_confidence()`, `test_v0103_bot_crouching_and_vents()`, `test_v0103_ai_debug_studio()`, `test_v0103_hl1_cs_split_and_bot_traversal()`, `test_v0103_hazard_course_weapons_changelevel_crates()`, `test_v0103_hazard_course_bridge_lights_range()`, and two-layer/merged MDL v10 unit tests; all 5 CI jobs (Linux Release, Linux ASan/UBSan, Windows MSVC + Rust `--self-test`, macOS Metal, Android APK) green.

## v0.10.2.3 — Engine Architecture, RHI, Bot AI, Netcode & Platform Stability Hotfix (fixes #42)
- **Core, Formats, Physics, Audio & UI Hardening (`engine/core/`, `engine/formats/`, `engine/physics/`, `engine/audio/`, `engine/ui/`):**
  - Eliminated duplicate CVar registration drift, added atomic VFS/PAK lookup safety, and hardened `mod_manifest` parsing and BSP30 alpha-test vs. opaque batching.
  - Optimized `BspCollisionWorld` dynamic solid broadphase filtering and unified coordinate-space handling.
  - Hardened `AudioEngine` lock-free voice lifecycle and UI menu/dialog hit-testing and input state transitions.
- **Multi-Backend RHI & Shader Pipeline Parity (`engine/rhi/`, `shaders/`):**
  - Split alpha-tested world geometry (`{`-prefixed grates/ladders) into a dedicated `shaders/world/bsp_world_alphatest.frag` pass so `WorldOpaque` runs discard-free with full Early-Z / TBDR Hidden Surface Removal across Vulkan, DirectX 12, and Apple Metal.
  - Fixed canonical render pass ordering (Opaque → AlphaTest → Skybox → Translucent/Additive → Viewmodel/HUD) so skybox depth no longer overwrites translucent/additive geometry, and aligned sRGB/linear output handling across all three GPU backends.
- **Smart Bot Perception, `NavGraph` & Coalition Polish (`#42` — `engine/ai/`, `engine/world/`, `engine/runtime/`):**
  - Removed the 360° omniscient bounty vision override so all bot sight routes through `PerceptionSystem`'s forward elliptical FOV, fixed Hull-1/Hull-3 center LOS & aim heights, added `view_dot` flashbang turn-away attenuation, and wired local player footsteps, jumps, landings, gunshots (HL1 DM + CS), reloads, and explosions (`source_entity_id = 0`) into `emit_ai_sound()` for reliable corner hearing and Bounty Coalition focus.
  - Upgraded `NavGraph` to a flat dense CSR spatial grid with generation-stamped A* scratch, 3-solves/tick budget, water/teleporter/platform edges, and wired both bot `+use` (`WorldSimulation::trigger_nearby_use`) and breakable ray-damage into `world_sim_`.
  - Fixed `bot_quota` being clobbered on map load, wired live `bot_aggression`, `bot_teamwork`, and `bot_custom_names` CVars through `Engine` and the Windows Rust Launcher, and completed `CsMatchSystem` round/map teardown.
- **Networking & Engine Runtime Stability (`engine/net/`, `engine/runtime/`):**
  - Hardened `NetChannel` fragment reassembly against stale out-of-order resets and added standalone reliable ACK transmission on idle ticks.
  - Expanded snapshot delta ring to 32 slots, guarded `S2C_Reject` to `Connecting` state, authenticated `C2S_Disconnect` with per-session challenge tokens, decoupled `ServerConfig::updaterate` (`sv_updaterate`) from simulation tickrate, and added `#GSRTOK:` invite-token authentication.
  - Deduplicated CVars and `status` command, added recursion/hijack protection to `alias`, cached viewmodel animation poses, staged save-state weapon deserialization, removed duplicate listen-server ticks, enabled non-blocking async DNS resolution, and wired smooth client prediction reconciliation into `render_frame()`.
- **Platform Hosts (`platform/windows/launcher/`, `platform/desktop/`, `platform/android/`):**
  - Made Windows Rust Launcher LAN UDP discovery ignore `WSAECONNRESET` (`10054`), wrapped worker threads in `catch_unwind`, and forwarded bot customization CVars.
  - Cached desktop launcher mod discovery per root directory, fixed Win32 `WM_CHAR` name editing and fullscreen client-rect resizing, fixed macOS window double-release (`setReleasedWhenClosed:NO`) and CLI argument sanitization, and hardened Android `LauncherViewModel` engine rebinding/detachment and `GamepadHandler` deadzone clamping.
- **Verification (`Android versionCode = 52`):** Verified all 4 CTest suites under both Release and ASan+UBSan (`4/4` pass, zero sanitizer errors) and `tools/check_ffi_abi.py`.

## v0.10.2.2 — Multiplayer, Bot NavGraph, Audio & Launcher Hotfix (fixes #36, #40, #41)
- **Windows Launcher In-Process Relaunch, Half-Life Direct Launch & UI Contrast (`#36` — `platform/desktop/main.cpp`, `platform/windows/launcher/`):**
  - Fixed Win32 window-class (`UnregisterClassW` + `ERROR_CLASS_ALREADY_EXISTS`), Raw Input (`RIDEV_REMOVE`), `WM_DESTROY` / `WM_QUIT`, cursor/clip, `Win32MicCapture::stop()`, and `thread_local` high-res timer teardown so stopping a game and relaunching in `goldsrc_launcher.exe` succeeds repeatedly instead of exiting with code `1`.
  - Tracked explicit `--game=<mod>` CLI arguments in `gsr_desktop_entry` so launching Half-Life (`--game=valve`) from `goldsrc_launcher.exe` opens Half-Life's `Page::Main` title screen directly (matching `cstrike`), while standalone `goldsrc_reborn.exe` without `--game=` still opens the built-in launcher.
  - Fixed dark-on-dark inactive tab text contrast (`theme::TEXT_SECONDARY` and `widgets.active.fg_stroke = TEXT_PRIMARY`) in `goldsrc_launcher.exe` and added a consecutive 2-launch re-entry check to `--self-test`.
- **Indoor & Walkable-Glass Bot `NavGraph` Fixes (`#40` — `engine/ai/`, `engine/physics/`, `engine/world/`):**
  - Added `NavSolidFlags` (`kDoor`, `kBreakable`, `kStatic`, `kPlatform`) on `DynamicSolidBox` and exposed `BspCollisionWorld::dynamic_solids()` / `ladder_volumes()` so `NavGraph` walks on top of static glass/grate surfaces (`func_wall`, unbreakable `func_breakable`) while treating closed doors (`kDoor`) and destructible panes (`kBreakable`) as traversable and static glass walls as solid barriers.
  - Replaced fixed `+24/+42u` ground probing and unconditional `+18u` sweeps with adaptive ceiling-aware multi-height probing, ceiling-safe sweeps (`+2u` flat, `+18u` step-up, crouch fallback), closed-door step-past, and explicit `ladder_volumes()` bottom/rung/top-dismount seeding and bidirectional `kLadder` linking.
  - Seeded `CsMatchSystem::build_nav_graph()` from indoor entities (`info_player_coop`, `info_teleport_destination`, `info_node`, `weapon_*`, `item_*`, `ammo_*`, `func_plat`/`func_platrot`) using `grid_step = 64u` and `max_nodes = 4096`.
  - Sorted `NavGraph::collect_debug_edges()` nearest-first and preserved one-way high-to-low edges so `bot_debug 2` immediately displays indoor nodes around the player instead of consuming its draw budget on distant edges through walls.
- **Tau Cannon ALT & Gluon Gun Looping Audio Fix (`#41` — `engine/audio/`, `engine/world/src/weapons.cpp`, `engine/runtime/`):**
  - Fixed `AudioEngine::play()` auto-looping any GoldSrc `'cue '`-marked WAV on one-shot playback (`slot->loop = desc.loop;`), preventing permanent leaked voices from player, bot, and remote weapon SFX while keeping `clip.loop_start_sample` seamless when `desc.loop == true`.
  - Added `AudioEngine::set_voice_pitch()`, `is_voice_active()`, `WeaponArsenal::cancel_active_actions()`, and tracked `gauss_charge_voice_` / `egon_beam_voice_` handles in `Engine` that stop cleanly on fire release, ammo empty, weapon switch, death, menu/console open, disconnect, map load/unload, save load, or mod switch.
- **Tests & Version (`tests/core_tests.cpp`, Android `versionCode = 51`):** Added `test_v01022_multiplayer_bot_hotfix()` covering in-process FFI relaunch, cue-marked WAV one-shot retirement vs explicit loop, Tau Cannon ALT / Gluon Gun tracked loop teardown, walkable glass under `80u` low ceiling, ladder `kLadder` linking, nearest-first `collect_debug_edges()`, and indoor entity seeding.

## v0.10.2.1 — Bugfix & Stability Hotfix (fixes #32, #33, #34, #35)
- **Windows Rust Launcher Direct FFI ABI Fix & CI Self-Test (`platform/windows/launcher/`, `.github/workflows/`):**
  - Aligned all four mismatched `extern "C"` declarations in `ffi.rs` (`gsr_ffi_probe_mod`, `gsr_ffi_default_launch_options`, `gsr_ffi_run_headless_smoke`, `gsr_ffi_launch_desktop`) and their callers (`steam_discovery.rs`, `ui.rs`) with `engine/runtime/include/gsr/runtime/engine_ffi.h`, fixing the instant `0xC0000005` startup crash in `goldsrc_launcher.exe`.
  - Added `#[repr(C)]` struct layout assertions (`GsrModInfo == 328` bytes, `GsrLaunchOptions == 8*ptr+8` bytes) and `goldsrc_launcher.exe --self-test` executed directly against `gsr_engine_ffi.dll` in Windows CI and Release workflows.
  - Added `tools/check_ffi_abi.py` (enforced in CI across Linux, Windows, and macOS) and `tools/bump_version.py` for single-command version bumping across CMake, Cargo, Android Gradle (`versionCode = 50`), and C++ labels.
- **Counter-Strike Coalition Leak & Bot Persistence Fix (`#32` — `engine/ai/`, `engine/world/`, `engine/runtime/`, `platform/desktop/`):**
  - Strictly gated Anti-Snowball Bounty Coalition activation (`set_bounty_coalition_enabled()` / `is_bounty_coalition_active()`) to Half-Life 1 Deathmatch (`valve`), preventing coalition targeting and HUD callouts from leaking into Counter-Strike (`cstrike`).
  - Added `SquadBlackboard::clear_bounty()` and ensured `CsMatchSystem::clear()`, `load_from_bsp_entities()`, `Engine::unload_world()`, map changes, and `Engine::set_game_folder()` completely tear down bots, `SquadBlackboard` threats/death memory/bounty state, `local_kill_streak_`, and `bot_quota`.
- **DirectX 12 & BSP30 World Lightmap Artifact Fix (`#33` — `engine/formats/src/bsp30.cpp`, `engine/rhi/src/dx12/dx12_device.cpp`, `shaders/`):**
  - Mapped `hlrad`-shadowed opaque faces (`lightofs < 0 || styles[0] == 255`) in lit BSP maps to a reserved pure black `(8.5, 2.5)` texel instead of fullbright white `(2.5, 2.5)` (eliminating razor-sharp bright yellow floor slivers under crates/archways on `de_dust2.bsp`), while keeping white fallback for unlit maps, special faces, glass, and additive light cones.
  - Added multi-lightstyle compositing across `face.styles[0..3]`, exact local-vertex lightmap extent evaluation on brush submodels, dynamic power-of-two atlas height growth up to `4096`, and half-texel UV clamping.
  - Replaced manual DX12 lightmap staging row-pitch math with `ID3D12Device::GetCopyableFootprints` + zeroed padding, added a dedicated mip-0 clamped lightmap sampler (`s1`), and switched world shaders (HLSL, GLSL, MSL) to explicit mip-0 lightmap sampling (`SampleLevel(..., 0.0)` / `textureLod(..., 0.0)` / `level(0.0f)`).
- **Kill Log Redesign with Original `sprites/hud.txt` Icons & Game-Switch Reset (`#34` — `engine/formats/`, `engine/ui/`, `engine/runtime/`, `engine/world/`):**
  - Parsed `d_*` death-notice sprites from `sprites/hud.txt` (`640hud*.spr` with automatic `320hud*.spr` fallback and case-insensitive lookup) and mapped all CS 1.6 and HL1 weapons (`resolve_death_notice_weapon`) + `d_headshot` to authentic kill feed icons with clean compact fallback tags.
  - Redesigned the top-right kill feed with right-aligned non-clipping bounds, team-colored killer/victim names, spectator top-bar clearance, smooth fade-out (`6.0s` lifetime, `1.2s` fade), and automatic clearing on map change, disconnect, unload, and game/mod switch.
- **Live Scoreboard Bot Kills & Half-Life 1 Deathmatch Scoreboard (`#35` — `engine/world/`, `engine/ui/`, `engine/runtime/`):**
  - Added `CsMatchSystem::record_bot_kill_on_player()` and attacker metadata in `CsMatchEvents` so bot kills on the local player (gunfire, melee, HE grenades, HL1 Satchels) update bot frags, streaks, economy, and kill log in real time; included bots on Listen Server scoreboards and sorted rows via `sort_scoreboard_entries()`.
  - Enabled the `TAB` scoreboard for Half-Life 1 Deathmatch (`valve`), displaying all players and bots (`BOT` tag, frags, deaths, and `[BOUNTY]` highlight + active Bounty Coalition banner).
- **Tests (`tests/core_tests.cpp`):** Added `test_v01021_bugfix_hotfix()` covering FFI struct sizes/version, `#32` coalition gating & teardown, `#33` shadowed-face black block / unlit fallback / multi-lightstyle compositing, `#34` `d_*` icon resolver / `640->320` fallback / right-edge bounds / kill log reset, and `#35` bot kill crediting / scoreboard sorting / HL1 DM scoreboard rendering.

## v0.10.2 — Smart Bots, Detailed Map Learning & Windows Launcher Startup Fix
- **Windows Rust Launcher Startup Fix & Bots Tab (`CMakeLists.txt`, `platform/windows/launcher/`):**
  - Enabled static MSVC CRT (`/MT` via `CMAKE_MSVC_RUNTIME_LIBRARY` and `+crt-static` in `.cargo/config.toml`) so `goldsrc_launcher.exe` and `gsr_engine_ffi.dll` start without requiring external `VCRUNTIME140_1.dll` / `MSVCP140.dll`.
  - Added `std::panic::set_hook` and `eframe::run_native` error handling writing `goldsrc_launcher.log` and displaying a native Win32 `MessageBoxW` dialog, plus `HardwareAcceleration::Preferred`.
  - Added the **Bots & AI** tab (`BotProfileConfig`) for bot count, difficulty, `bot_debug 0..3`, aggression/teamwork, and custom names.
- **Better Bot Paths, Detailed Map Learning & GoldSrc Movement (`engine/ai/`):**
  - Lowered default `NavGraph` grid step to `64.0f` with `nudge_corner_clearance()`, added Hull 1 + floor-continuity `smooth_path()` string-pulling, exposure/danger-weighted routing, and `kBreakable` / `kDoor` / `kLongJump` / `kLadder` / `kDrop` edge tags + `half_cover` / `exposure_score` node attributes.
  - Added `NavSectorCallout` clustering (`Chokepoint`, `SniperNest`, `CoverCluster`, `HighGround`, `ItemStation`, `Bunker`) and `MapLearningReport` logging at map load.
  - Added skill-gated `HumanMotor::execute_long_jump()`, `air_strafe()`, `stealth_walk`, `crouch_cover` during reloads, and `interact_obstacle` (`+use` on doors, fire on breakables).
- **Tactical Utility, Anti-Pattern Memory & `bot_debug 1/2/3` (`engine/ai/`, `engine/world/`):**
  - Added `SquadBlackboard` anti-pattern death memory (`report_bot_death()`, `is_angle_recently_punished()`), `Trade` shadow double-peeks, and expanded `BarkEvent` callouts.
  - Added CS 1.6 pop-flashes, sniper-lane smokes, HE-flushes, fake/stick-defuse, and weapon-saving; added HL1 DM item respawn timers, `crossfire` bunker rush, and `weapon_satchel` traps.
  - Upgraded `bot_debug 1/2/3` with Map Learning stats, color-coded edges, labeled Sector Callout pointers, and the per-bot AI Brain Inspector.
- **Android Compose Launcher (`platform/android/`):**
  - Added **Bots & AI** configuration card (`BotConfig`, `PreferencesRepository`, `LauncherViewModel`, `LauncherHub`) and bumped `versionCode = 49` (`0.10.2`).

## v0.10.1 — Kotlin Compose Android Launcher & Rust Direct FFI Windows Launcher
- **C-ABI Direct FFI (`engine/runtime/`, `gsr_engine_ffi`):**
  - Added `engine/runtime/include/gsr/runtime/engine_ffi.h` and `engine/runtime/src/engine_ffi.cpp` exporting `gsr_ffi_version`, `gsr_ffi_default_launch_options`, `gsr_ffi_probe_mod`, `gsr_ffi_run_headless_smoke`, and `gsr_ffi_launch_desktop`.
  - Refactored `platform/desktop/main.cpp` to expose `gsr_desktop_entry` so `gsr_engine_ffi` shares the full desktop/headless/dedicated runner without duplicating host code.
  - Added `test_v0101_engine_ffi()` in `tests/core_tests.cpp`.
- **Windows Rust Launcher (`platform/windows/launcher/`, `goldsrc_launcher.exe`):**
  - Built a standalone Rust `eframe`/`egui` launcher (`goldsrc_launcher.exe`) linked directly against `gsr_engine_ffi.dll`.
  - Added Steam Registry (`HKCU`/`HKLM`) & `libraryfolders.vdf` Half-Life/mod auto-discovery enriched via `gsr_ffi_probe_mod()`, `.bsp` map browser, RHI selector (`Auto`/`Vulkan`/`DX12`), UDP `A2S_INFO` server browser, Listen/Dedicated server controls, headless RHI smoke test (`gsr_ffi_run_headless_smoke()`), `gsr.log` diagnostics, Safe Mode relaunch, and persistent `%APPDATA%/GoldSrcReborn/launcher_profile.json`.
- **Android Kotlin + Jetpack Compose Launcher (`platform/android/`):**
  - Replaced the imperative `MainActivity.kt` monolith with Jetpack Compose (Material 3, Compose BOM `2024.10.01`), `LauncherViewModel` (`StateFlow`), and Kotlin Coroutines (`versionCode = 48`).
  - Added `SafRepository` async folder scanning with progress, `PreferencesRepository`, 5-tab landscape `LauncherHub` (**Play**, **Maps**, **Multiplayer**, **Controls**, **Settings & Logs**), `GameHostScreen` (`SurfaceView` + Compose HUD overlay), Touch Layout Editor, `GamepadHandler`, `VoiceCaptureManager`, and slide-out console drawer while preserving all 38 `android_main.cpp` JNI bindings.

## v0.10.0.2 — Full-Engine Hardening, Security, RHI, Physics & Netcode Hotfix
- **Security & Process Hygiene (`platform/`, `engine/net/`, `tools/gsr_relay.cpp`):**
  - Replaced `std::system()` in `open_url_in_browser()` with `fork`/`execvp` (`open`/`xdg-open`) + `http://`/`https://` allowlist; sanitized CLI args, Android LAN browser entries (`\r`/`\n`/`|`/`:`), Direct Connect addresses, `MapChange`, and `rcon changelevel` map names.
  - Enforced `is_ip_banned()` before `C2S_Rcon`, added per-IP RCON failure lockout and constant-time comparison, removed the `challenge == 0u` bypass, seeded challenges from OS CSPRNG, and consumed challenge tokens on use.
  - Hardened `gsr_relay` (map caps, per-IP rate limits, MTU-capped `FriendsQuery`, `0x31` amplification guard, `--port` validation) and `friends.cpp` (`src == relay_addr_` verification, `0600` atomic secret save, OS CSPRNG keys, hardened JSON parsing).
  - Hardened GitHub Actions workflows (`env:` indirection for tags, scoped `contents: write`, Android release signing support) and `CMakeLists.txt` (`FATAL_ERROR` if `GSR_ENABLE_VULKAN=ON` without `glslang`).
- **Thread Safety & Lifecycle (`engine/core/`, `engine/audio/`, `engine/runtime/`, `platform/android/`):**
  - Fixed `Console::history()` and `CVar` mutex races, unlocked `CommandCallback` invocation, locale-independent `std::from_chars` CVar/BSP parsing, `JobSystem` teardown ordering (`job = nullptr` before `idle_cv_`), and `Vfs` canonical root caching + `O_NOFOLLOW`/`fstat` TOCTOU protection.
  - Eliminated real-time heap deallocations (`VoiceRingBuffer` + main-thread retired-clip GC) in `AudioEngine::mix_stereo_f32()`, wired WAV `'cue '` loop points, and added ALSA `-ESTRPIPE` / `reopen_if_needed()` and WinMM error recovery.
  - Completed `unload_world()` / `set_game_folder()` / `refresh_mod_from_assets()` cache resets, fixed `trigger_changelevel` `pending_transition_` ordering, unified dead-player `step_player()` world/net event draining, eliminated full `registered_assets_` map copies, and added Android `lifecycle_mutex` + `@Volatile surfaceReady` + `AudioRecord.stop()`.
- **RHI & Shaders (`engine/rhi/`, `shaders/`):**
  - **DX12:** Signaled fence before `Present()`, guarded `ALLOW_TEARING` against exclusive fullscreen, tracked `swapchain_valid_`/`depth_valid_` across `resize()`, added `w * h * 4` overflow guards, gated unused DLSS 5 targets, and added CPU mipmaps + batched texture uploads.
  - **Metal:** Used `MTLStorageModePrivate` + staging blit for discrete macOS GPUs, drained `frame_semaphore_` cleanly in `~MetalDevice()`, enabled `MTLStorageModeMemoryless` depth on Apple Silicon, tracked dirty world VB byte slices, and added encoder `nil` / `vm_batches_` bounds checks.
  - **Vulkan & Shaders:** Enabled `TRANSIENT_ATTACHMENT` + `LAZILY_ALLOCATED` depth on TBDR GPUs, isolated dynamic sprite vs. decal error teardown, added Flag 5 MDL lighting to `bsp_translucent.frag` across all 3 backends, and synced `shaders/world/bsp_world.hlsl`.
- **Physics, Formats, World, AI & Netcode (`engine/physics/`, `engine/formats/`, `engine/world/`, `engine/ai/`, `engine/net/`):**
  - Added Hull 2 (`64×64×64`), submodel/rotated `point_contents()`, `trace_dynamic_solids()` `head >= 0`/exit/normal-backoff fixes, Hull 0 `kContentsSky` solid handling, `PlayerMove::base_velocity_` ground/air carry, `kOverbounce = 1.0f` surf parity, and `step_slide_move()` short-circuiting.
  - Added OOM amplification caps and miptex deduplication in `wad3.cpp`/`bsp30.cpp`/`spr.cpp`/`tga.cpp`/`wav.cpp`, `f64` BSP lightmap extent math, per-batch `rendermode 4` scoping, and out-of-order bone + $O(F)$ RLE support in `mdl10.cpp`.
  - Fixed `SF_DOOR_USE_ONLY (256)`, `func_tracktrain` 180° landmark yaw flip, non-Z rotating brush AABBs, `multisource`/`multi_manager` semantics, `scripted_sequence` timeout, `world_sim_` Save/Load forwarding + `saved_map` validation, `weapon_shield` ID collision, CS loss streaks/smokes/chicken filtering, DM FFA team checks, `NavGraph` scratch buffers/LOS pruning, and `wrap_angle_deg` `±inf`/`NaN` guards.
  - Fixed `NetServer` delta compression (`baseline_seq`), `NetClient::reconcile_local_player` historical `cmd_seq` matching, `NetChannel` 31-bit wraparound, 0-byte UDP datagram handling (`try_recv_from`), and `kMaxCmdDtPerTick = 0.05f`.

## v0.10.0.1 — Smart Bots, Coalition, Weapon Slots & Satchel Hotfix (fixes #26, #27, #28, #30, #31)
- **HL1 Multi-Weapon 1–5 Bucket HUD & Keybinds (`#26`, `#28`):**
  - Replaced sequential weapon-index keybinding with authentic Half-Life 1 5-bucket slot selection (`WeaponArsenal::select_slot(1..5)`): Slot 1 (Crowbar), Slot 2 (9mm Handgun / .357 Magnum), Slot 3 (MP5 / SPAS-12 / Crossbow), Slot 4 (RPG / Tau Cannon / Gluon Gun), Slot 5 (Hand Grenade / Satchel Charge). Pressing a slot key repeatedly cycles owned weapons inside that bucket.
  - Upgraded `HudRenderer` weapon bar to render all 5 numbered buckets and stack every owned weapon in the active bucket vertically instead of truncating at 5 total weapons.
- **Usable Satchel Charge (`#26`):**
  - Added `WeaponId::Satchel` (`weapon_satchel`) and `ProjectileKind::SatchelCharge` — `LMB` places a charge (or remotely detonates all placed charges with explosive splash damage) and `RMB` places additional charges before detonation.
- **Bot ALT-Fire & Authentic HL1 Bot Weapon Sounds (`#27`):**
  - Fixed `CsMatchSystem::resolve_bot_sound()` overwriting HL1 weapon sounds (`weapons/gauss2.wav`, `weapons/sbarrel1.wav`, `weapons/xbow_fire1.wav`, etc.) with `weapons/hks1.wav`.
  - Added tactical bot ALT-fire for HL1 Shotgun (double-barrel `weapons/dbarrel1.wav`), MP5 (M203 underbarrel grenade `weapons/glauncher.wav`), Tau Cannon (charged blast `weapons/electro4.wav`), Crossbow (scoped precision), and CS Glock/FAMAS (3-round burst).
- **DM Bounty Coalition Strict Truce & Cooperative Search (`#30`):**
  - Enforced a strict coalition truce in both LOS scans and cached target tracking so coalition bots never kill each other even when the runaway leader is out of sight.
  - Added shared cleared-sector negative intel (`SquadBlackboard::report_cleared_sector` / `is_sector_recently_cleared`) so coalition bots fan out and sweep uncleared sectors together while converging on shared LKP sightings.
- **Game Switch Bot Cleanup, Wall/Ledge Navigation & Upgraded `bot_debug` (`#31`):**
  - `Engine::set_game_folder()` now immediately kicks all active bots and resets `bot_quota` to `0` when changing games/mods.
  - Tightened `NavGraph` hull edge clearance (`>= 0.98f` + low-height walk sweep), added bot ledge-jumping (`vel_g.z = 275 u/s`), 2-pass corner wall sliding, 4-ray obstacle steering, and reachable-node stuck recovery.
  - Improved `bot_debug` HUD (up to 16 bots with weapon, speed, state, and coalition cleared-sector count) and 3D overlay (overhead status beacons and denser path breadcrumbs).

## v0.10.0 — Next-Gen Smart Bots Overhaul

### Added
- **Shared C++20 AI Core (`engine/ai/`, CMake target `gsr_ai`):**
  - Spatial-hashed `NavGraph` (`1,500–4,000+` floor-grounded nodes, 8-way BSP flood-fill, Standing/Ducked/Jump/CrouchJump/Drop/Ladder/`NoHostage`/`Narrow` edge flags, decaying team danger heatmaps + killer-node tracking, in-flight path reservation, CSR A*, and load-time cover/sniper heuristics).
  - Human-like `PerceptionSystem`: 3-point LOS (head/chest/pelvis), elliptical FOV, foveal/peripheral awareness accumulator, lightmap/muzzle-flash/smoke attenuation, wall-attenuated hearing bus (`ReactionQueue`, silent Shift-walk), damped LKP velocity extrapolation, and hysteresis target selection.
  - `HumanMotor`: critically-damped spring aim controller, 16-slot tracking-lag ring buffer, Ornstein-Uhlenbeck micro-sway, delayed recoil pull-down, CS counter-strafe gate, 2-iteration projectile velocity-lead + self-splash guard, priority `LookArbiter`, tiered stuck-recovery FSM, and narrow-corridor separation suppression.
  - Zero-allocation IAUS `UtilityBrain` (normalized response curves, Dave Mark's compensation factor, `1.18x` inertia, `min_commit_s` + `InterruptBits`) and `SquadBlackboard` (`150–350 ms` delayed radio comms, `TacticalSlot` reservations, `GrenadeFlush`, `Trade` window, and `BarkArbiter`).
- **CS 1.6 Tactical Adapter (`cs_tactical_adapter`):** Team-aware FullBuy/Eco/ForceBuy economy planner (`plan_cs_buy`), distance-banded spray/burst/tap fire discipline (`evaluate_cs_fire_discipline`), CS utility action table, and tactical radio bark mapping.
- **HL1 Deathmatch Arena Adapter + Anti-Snowball Bounty Coalition (`dm_arena_adapter`):**
  - Two-tier utility item routing (`select_dm_pickup`) connected to live `WorldSimulation::pickups()` (HEV `< 20` armor & `< 45` HP priority spikes, `3.0s` wall-charger channel penalty gated under fire).
  - **Anti-Snowball Bounty Coalition:** When any Deathmatch player or bot hits a dominant lead (`>= 8` frags with `>= 6` lead or `>= 5` kill streak), AI bots temporarily team up against the top fragger with a HUD callout, shared LKP intel, and temporary coalition truce until dethroned.
  - Decoupled `CombatMover`, `crossfire` bunker shelter helper, and HL1 DM bot teleporter support (`check_teleport_overlap`).
- **Live Debug Overlay (`bot_debug 1` / `bot_debug 2`):** HUD telemetry, 3D active bot paths, LKP markers, nearby NavGraph danger-heatmap edges, and active DM Bounty Coalition readout across Vulkan, DirectX 12, and Metal.
- **Design Doc & Automated Tests:** Added `docs/specs/BOT_AI_DESIGN.md` plus `test_v0100_shared_ai_core()` and `test_v0100_phase3_bot_adapters()` in `tests/core_tests.cpp`.

### Fixed
- Separated `bot_freeze` from `bot_stop`: `bot_freeze 1` now freezes movement while still allowing smooth spring-aim target tracking.

## v0.9.7.1 — Multiplayer, Deathmatch & Spectator Hotfix

### Fixed
- **Half-Life 1 Deathmatch Loadout, Bots & Cheats (#21):**
  - Added `WeaponArsenal::reset_deathmatch_loadout()` so HL1 Deathmatch players spawn with authentic **Crowbar + 9mm Handgun (17/68)** instead of every HL1 weapon.
  - Added HL1 Deathmatch weapons (`Crowbar`, `9mm Handgun`, `MP5`, `Shotgun`, `.357 Magnum`, `Crossbow`, `Tau Cannon`) to `CsMatchSystem::weapon_stats_for()` and `equip_bot_for_round()` so DM bots fight with real HL1 weapons and report HL1 weapon names in the kill feed instead of `USP .45`.
  - Gated the `noclip` console command behind `sv_cheats 1` (turning `noclip` off remains allowed anytime).
- **Unbreakable Glass (`matUnbreakableGlass`) (#22):** `func_breakable` entities with GoldSrc `material == 7` (`matUnbreakableGlass`) are now marked indestructible and ignore weapon and touch damage (fixing `rapidcore.bsp`).
- **Counter-Strike Commands Restricted in Half-Life (#23):** Guarded CS-only commands (`bot_add_t`, `bot_add_ct`, `cs_team`, `chooseteam`, `jointeam`) behind `ModKind::CounterStrike` while keeping generic `bot_add` working in Half-Life Deathmatch.
- **Spectator 3rd-Person PVS Culling (#24):** Applied the spectator camera override (`spec_cam_eye_yup_`) **before** `update_pvs_if_needed()` in `Engine::render_frame()` so 3rd-person and Free-Look spectator cameras compute BSP PVS from the actual camera position instead of leaving geometry missing.
- **Multiplayer `host` Spawns & Combat (#25):**
  - Tagged CS 1.6 `mp_spawn_points_` with `TeamId::Blue` (`info_player_start` = CT) and `TeamId::Red` (`info_player_deathmatch` = T) so Terrorists and Counter-Terrorists spawn at their own team spawns instead of sharing CT spawn.
  - Mapped active CS `mod_arsenal_` weapons to matching `world::WeaponId` in `net_client_.send_user_cmd()` (`active_net_weapon_id()`) so `NetServer` fires full-auto rifles/SMGs, shotguns, snipers, and melee cleanly in CS multiplayer.
  - Added `NetServer::apply_external_damage()` and forwarded local host damage (`apply_damage` / `apply_cs_damage`) to `NetServer` so the listen-server host can properly take damage and die to bots and hazards.

### Documentation
- Updated **Half-Life 1 Deathmatch** compatibility status to **🟢 Mostly Playable** in `README.md` and `docs/COMPATIBILITY.md`.

## v0.9.7 — Multiplayer, Friends & CS 1.6 Overhaul *(2026-12-13)*
- **CS 1.6 Multiplayer Physics & Team State (`#8`):** Added `NetServer::set_move_params()` and synced CS 1.6 `PlayerMoveParams` (`cs_movement = true`, Shift-walk, `sv_accelerate 5.0`) to the server so CS multiplayer no longer uses HL1 speed/Shift-sprint; defaulted CS 1.6 servers to `TeamDeathmatch` and wired `M` Team Select to `NetClient::send_team_select()` so players spawn on T/CT instead of showing up as Spectator.
- **Launcher Edit Name & Working Friend Invites (`#8`):** Added an **EDIT NAME** button + inline nickname bar to the Launcher Friends profile card (persisted to `gsr_identity.json` and `name` CVar), fixed `FriendInvite` to generate a real `GSR-XXXX-XXXX-XXXXX` invite code with LAN IP + clipboard copy, and wired Launcher invite code submission to `join_by_invite_code()` closing cleanly into the match.
- **CS 1.6 Grenades, Tactical Shield & Equipment Menu (`#18`):** Captured the active weapon classname before `ModArsenal::step()` auto-switches away on the last grenade so Flashbang, Smoke, and HE grenades all trigger their proper CS behavior and render `w_flashbang.mdl` / `w_smokegrenade.mdl` / `w_hegrenade.mdl` (never HL1 `w_grenade.mdl`); hid Defusal Kit for Terrorists and added CT-only **Tactical Shield** (`$2200`, Primary slot paired with any Pistol).
- **Hide `[E] USE` Prompt in CS 1.6 (`#17`):** Suppressed the non-vanilla floating `[E] USE` HUD prompt when playing Counter-Strike 1.6.
- **Grounded Slope Walking (`#20`):** Added GoldSrc `PM_WalkMove` ramp adhesion in `PlayerMove::step_slide_move()` so players walk up, down, and stand firmly on walkable ramps (`normal.z >= 0.7`) without sliding down while keeping surf ramps (`normal.z < 0.7`) untouched.
- **Modular & Hardened Bot C4 Plant/Defuse (`#19`):** Extracted `CsMatchSystem::step_bot_plant()` and `CsMatchSystem::step_bot_defuse()`, added bombsite edge margin + nearby-threat check, and added automated `v0.9.7` regression tests.

## v0.9.6.3 — Physics & Map Hotfix *(2026-12-13)*
- **High-Resolution Windows Frame Limiter (`#14`):** Replaced `std::this_thread::sleep_for` (~15.6 ms Windows timer tick) in `pace_frame_if_capped()` with Win32 `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` + short spin finish so capped `fps_max` (e.g. `360`) hits its true target instead of locking around ~65 FPS.
- **Surf Boosters & CS 1.6 Movement Physics (`#11`, `#16`):** Added `PlayerMove::apply_trigger_push_goldsrc()` which clears `on_ground` on upward pushes so `surf_ski_2`'s main-tower booster lifts players cleanly, caps continuous push smoothly at authored map speed instead of `8×` runaway acceleration (fixing the Mario tower booster), and applies authentic CS 1.6 `sv_accelerate = 5.0` by default in CS mode.
- **Unrestricted `sv_stepsize` (`#12`):** Raised the `sv_stepsize` clamp from `64.0` to `4096.0` so `sv_stepsize 99999` works as expected on surf and custom maps.
- **Rotating Drop-Gate Collision (`#13`):** Updated `collect_solid_boxes()` to rotate all 8 AABB corners around the entity pivot for X/Y-axis `func_door_rotating` / trapdoors and fall back to the rotated AABB (`model_index = 0`) when rotated off-Z so open drop-gates no longer leave an invisible wall.
- **`crossfire` Nuke Post-Blast Safety (`#7`):** Parsed `triggerstate` (`0=Off`, `1=On`, `2=Toggle`) on `trigger_relay` and propagated it through `fire_target_impl` / `activate_entity` so `triggerstate 0` forces `trigger_hurt` OFF cleanly after the airstrike instead of toggling it back ON.
- **Killable `cs_italy` Chickens (`#9`):** Detected chicken `hostage_entity` / `monster_generic` models (`models/chick.mdl`), added a ground-level chicken hitbox, and removed the `-$1500` hostage penalty (playing `misc/killChicken.wav`).
- **CS 1.6 Spawn Overlap Prevention (`#10`):** Reserved team spawn slot `0` for the local player in `CsMatchSystem::reset_round()` so bots never spawn inside you on `de_dust2`.
- **Bot `trigger_teleport` Support (`#15`):** Added `WorldSimulation::check_teleport_overlap()` and `CsMatchSystem::teleport_bot()` so bots falling into `surf_ski_2`'s jail trigger teleport into the cage.

## v0.9.6.2 — Multiplayer Hotfix *(2026-12-13)*
- **High-FPS Multiplayer Physics Parity (`#6`):** Replaced per-frame `dt` `UserCmd` sends with a 100 Hz (`10 ms`) fixed-step accumulator and transient button latching matching GoldSrc `PlayerMove`, eliminating movement slowdowns and physics breakdowns at `240`–`360+` FPS.
- **Authentic CS 1.6 & HL1 Remote Player Models (`#6`):** Remote players in Counter-Strike 1.6 now render using team-appropriate CS 1.6 models (`urban`, `gsg9`, `sas`, `gign`, `terror`, `leet`, `arctic`, `guerilla`) instead of Half-Life's Gordon Freeman, while HL1 Deathmatch honors each player's `cl_model`.
- **Multiplayer Netcode & CI Stability:** Raised server per-tick `UserCmd` burst cap (`4` → `8` while keeping the `150 ms` anti-speedhack cap), widened client reconciliation replay buffer, and stabilized macOS loopback handshake tests.

## v0.9.6.1 — Gameplay Hotfix *(2026-12-13)*
- **HL1 Deathmatch Bot Combat & Audio (`#1`):** Enabled hitscan bot kills in HL1 DM (`crossfire`) with 2× headshot multiplier, audible hit/pain feedback, and authentic `/valve/sound/` gunfire/reload/death audio.
- **Spawnpoint Rotation (`#2`):** Added farthest-from-bots rotating spawnpoint selection across `info_player_deathmatch` spawns for both players and bots, plus individual 3.0s bot auto-respawn.
- **DM Map Entity Filtering (`#3`):** Honored `SF_NOTDEATHMATCH` and suppressed `monster_*` NPCs on Deathmatch maps unless `mp_allowmonsters 1`.
- **MP5 Grenade Ammo (`#4`):** Mapped `ammo_argrenades` / `ammo_mp5grenades` to MP5 secondary grenades (max 10) instead of hand grenades.
- **Authentic CS 1.6 HUD (`#5`):** Added `cl_hitmarker` cvar defaulting to `0` so the crosshair stays vanilla without hit/kill markers.

## v0.9.6 — Modern Launcher Redesign, Friends Tab, Bug Reporter & Window Title Fix

- **Complete Modern Launcher Redesign (4-Tab Dark-Slate Desktop UI):** Replaced the old floating text box and blocky 8×8 pixel font with a full-window modern dark-slate launcher rendered with a crisp **512×256 smooth anti-aliased stroke font**, left navigation sidebar (**Library**, **Friends**, **Graphics**, **Bug Report**), game hero banner, 3-column installed game cards with per-game accents, and **removed `Bundled Test Chamber`** from the launcher.
- **Clean Modern Friends Tab in the Launcher:** Displays your local identity card (`Player#XXXX`) with one-click **Copy Tag**, an inline **+ Add Friend / Invite Code** bar (`Name#XXXX` or `GSR-XXXX-XXXX-XXXXX`), incoming friend request cards (**Accept** / **Decline**), and sleek horizontal friend cards with colored live presence dots (**Online** / **In Game** / **In Menu** / **Offline**) and **Join** / **Invite** / **Remove** pills.
- **Integrated Dark-Slate Graphics Tab & Steam Auto-Detection:** Graphics Settings now live cleanly inside the Launcher's 2-column dark-slate cards (no more jumping into a neon-green debug box) with a one-click **Reset Engine Graphics** button, and the launcher automatically detects standard Steam Half-Life installations (`libraryfolders.vdf` + `steamapps/common/Half-Life`) on Windows, Linux, and macOS.
- **In-App & In-Game (`F10`) Bug Reporter + GitHub Issue Forms:** Press **`F10`** in-game, use **Pause Menu → Report a Bug**, or open the Launcher's **Bug Report** tab to save a complete diagnostic file (`bug_reports/gsr_bug_<map>_<timestamp>.txt` with exact `setpos` coordinates, active RHI backend, resolution, CVars, and console log), copy Markdown system info to the clipboard, or open a **pre-filled GitHub Bug Report** in your browser. Added structured `.github/ISSUE_TEMPLATE/` YAML forms, PR template, `docs/COMPATIBILITY.md`, and `CONTRIBUTING.md`.
- **Fixed Window Title Bar Backend Mismatch:** Removed the hardcoded `[Vulkan]` title text on Win32 and X11—the window title bar now always displays the real active GPU backend (`[DirectX 12]`, `[Vulkan]`, or `[Metal]`) and shows `GoldSrc Reborn v0.9.6 [<Backend>] - Launcher` while in the launcher.

## v0.9.5 — Neutral Launcher, Split Configs, Mouse Scaling Fix & 16 HL1/CS 1.6 Fixes

- **Neutral GoldSrc Reborn Launcher & Game-Native UI Takeover:** Starts in a clean, game-agnostic launcher that auto-discovers all installed GoldSrc games/mods (`valve`, `cstrike`, `gearbox`, `bshift`, `tfc`, and custom `liblist.gam` mods), lets you configure **Graphics Settings** directly from the launcher, and hands off seamlessly to each game's native `BackgroundLayout.txt` / `GameMenu.res` / `ClientScheme.res` / `sprites/hud.txt` UI — with a clean **Change Game** button to return to the launcher anytime.
- **Two-Layer Settings Isolation:** Engine-wide video, audio, and renderer settings are stored in `gsr_engine.cfg` (with automatic migration from legacy `gsr_settings.cfg`), while per-game bindings, sensitivity, FOV, and mod CVars live separately in `<mod>/gsr_config.cfg`.
- **Fullscreen & Resolution Mouse Cursor Fix:** Maps Win32 and X11 client cursor coordinates into the active HUD render resolution (`hud_w / client_w`, `hud_h / client_h`) and updates HUD extents immediately on `Engine::resize`, so menu clicks hit the exact button under your cursor at every resolution in both Fullscreen and Windowed modes.
- **High-FPS Physics Parity (100 Hz Fixed-Step):** `PlayerMove` now runs a fixed **100 Hz (`0.01s`)** GoldSrc physics accumulator with smooth visual eye interpolation and jump-edge latching, ensuring identical jump height, air acceleration, friction, and surfing at 30, 100, 300, or 2000+ FPS.
- **HL1 Campaign (`c0a0`–`c1a0e`) & NPC Fixes:** Fixed `c0a0` tram orientation (`func_tracktrain` `-X` front convention so the door faces the platform), kept `item_suit` on its pedestal, wired `multisource` HEV suit check so Barney lets you through in `c1a0`, added eye scanner locked/access sounds, fixed `c1a0b` `func_plat` trigger pad and `c1a0e` `func_button` travel/direction animation, fixed `c1a0c` crystal cart `SF_TRIGGER_NOCLIENTS`/`SF_TRIGGER_PUSHABLES` triggers, added solid player-vs-NPC hull collisions, added `MDL v10` `body` bodygroup selection so scientists render all 4 heads (`Walter`, `Einstein`, `Luther`, `Slick`), and enabled walking leg animations for moving NPCs.
- **Authentic Movement Audio, Sprite Weapon Bucket HUD & CS 1.6 Spectator:** Replaced synthetic jump/land placeholders with authentic 4-variant GoldSrc `player/pl_step1..4.wav`, `pl_ladder1..4.wav`, `pl_wade1..4.wav`, `pl_splash1..2.wav`, and `pl_fallpain1/3.wav`; upgraded the weapon selection bar to render original `sprites/hud.txt` / `640hud*.spr` weapon icons and ammo bars for both HL1 and CS 1.6; and added a full CS 1.6 Spectator mode with **First-Person**, **Third-Person Chase Cam** (wall-clamped orbit), and **Free Look** (`Space` cycles mode, `LMB`/`RMB` cycles alive players/bots).

## v0.9.4 — Major CS 1.6 & HL1 QA Bugfix Pass

Fixes all **13 gameplay, rendering, campaign, and UI bugs** reported across Counter-Strike 1.6 (`surf_ski_2`) and Half-Life 1 (`crossfire`, `c0a0`, `c1a0`):

- **CS 1.6 Surf & Teleporters:** Added `info_target` / `misc_teleporter_dest` destination support, applied destination yaw on teleport, lowered cooldown to `0.15s`, and added swept previous-to-current player hull AABB overlap so fast surf players never tunnel through thin `trigger_teleport` brushes (e.g. `surf_ski_2`).
- **MDL Chrome Shading & Weapon Visuals:** Implemented authentic GoldSrc `STUDIO_NF_CHROME` (`0x0002`) sphere-mapped UV generation so the `.357` Python barrel and HEV grenade gloves render with proper metallic sheen instead of solid black, and removed the legacy 2D orange placeholder muzzle-flash square.
- **HL1 Projectiles, Respawn & Deathmatch Bots:** Fixed `rpgrocket.mdl` and `crossbow_bolt.mdl` orientation so rockets and bolts fly nose-first; kept projectiles ticking after player death and refreshed the dynamic texture atlas + cleared stale trails/viewmodel cache on respawn; blocked bots from spawning in HL1 singleplayer campaign chapters (`c0a*`–`c5a*`, `t0a*`) while enabling full bot AI, combat, explosion splash damage, and auto-respawn in HL1 Deathmatch (`crossfire`).
- **HL1 Campaign (`c0a0` / `c1a0`) & Grounding:** Added `DROP_TO_FLOOR` grounding for world pickups and standing NPCs so items and scientists never float; fixed `path_track` `message` ("Fire on Pass") firing and auto-opening of blast doors ahead of moving `func_tracktrain` trams in `c0a0`; fixed `scripted_sequence` arrival/completion + stuck recovery so Barney reliably opens the `c0a0e`/`c1a0` tram door; preserved `scripted_sequence` idle pose/yaw so sitting NPCs (Barney at the `c1a0` reception desk) stay seated instead of rotating through desks.
- **UI & Display Fixes:** Wired `Leave Game` / `Disconnect` (and console `disconnect`) to cleanly unload the active map back to the main menu, and fixed fullscreen resolution switching so changing `r_width x r_height` in Graphics Settings resizes the render surface in Fullscreen mode too.

## v0.9.3 — Classic CS 1.6 Create Server, Server Browser & Friends

> **Notice on DLSS 5:** Experimental NVIDIA Streamline / DLSS 5 support has been **temporarily removed** in `v0.9.3` so DirectX 12 stays lean, fast, and rock-solid while we focus on core multiplayer, classic CS 1.6 UI, and stability. We plan to revisit DLSS / neural rendering in a later update.

- **Classic CS 1.6 Tabbed "Create Server" Dialog (`VGUI2`):** Full authentic olive-drab VGUI2 modal with **`Server`**, **`Game`**, and **`CPU Player Options`** tabs — map dropdown (`< Random Map >` + all discovered `.bsp` maps), quick bot toggle (`Include CPU players`), bot count (`0–31`), 4 difficulty levels (`Easy`/`Normal`/`Hard`/`Expert`), `hostname`/`sv_password`/`sv_lan`, CS 1.6 match rules (`mp_timelimit`, `mp_winlimit`, `mp_roundtime`, `mp_freezetime`, `mp_startmoney`, `mp_friendlyfire`), and bot weapon/behavior controls.
- **Classic CS 1.6 5-Tab "Find Servers" Server Browser:** **`Internet`**, **`Favorites`**, **`History`**, **`LAN`**, and **`Friends`** tabs with 6 sortable columns (`PW`, `Servers`, `Game`, `Players` + bot count, `Map`, color-coded `Latency`), map/latency/not-full/has-players/no-password filters, persistent `gsr_favorites.json` & `gsr_history.json`, direct Add-by-IP & password popups, and classic Valve/GoldSrc `0x31` + `gsr_relay` master server querying.
- **Finalized Friends, Presence & Invite System:** Persistent local player identity (`Player#XXXX` in `gsr_identity.json`) and friend graph (`gsr_friends.json`), in-game **`Friends`** VGUI2 window (live presence dots, requests, one-click Invite / Join, clipboard-copied `GSR-XXXX-XXXX-XXXXX` codes & `goldsrc-reborn://join/` deep links), short-lived signed invite tokens bypassing `sv_password`, and non-intrusive live **Lobby Invite toast** (`F1` Accept / `F2` Decline).
- **Self-Hostable `gsr_relay` Server (`tools/gsr_relay.cpp`):** Zero-dependency C++20 UDP server combining Master Server heartbeats/queries, Friends presence/invite signaling, and STUN / UDP hole-punching (`sv_master` / `sv_relay`).

## v0.9.2 — NVIDIA DLSS 5 (3D-Guided Neural Rendering) Support via Streamline (Windows DirectX 12)

- **Native Streamline DLSS 5 (`kFeatureDLSS_NR`) Runtime Bridge:** Dynamically loads NVIDIA-signed `sl.interposer.dll`, `sl.common.dll`, `sl.dlss_nr.dll`, and `nvngx_dlssnr.dll` (placed by the user in `<game_dir>/streamline/` or next to `goldsrc_reborn.exe` — zero proprietary binaries bundled; keep `sl.interposer.dll` + `sl.common.dll` ABI-matched with `sl.dlss_nr.dll`, e.g., 2.12.x/2.13.x together or 2.14.x together) on Windows DirectX 12, querying `slIsFeatureSupported(kFeatureDLSS_NR)` and falling back cleanly when absent or on non-RTX 50-series hardware.
- **Pre-UI Offscreen Scene + Per-Pixel Motion Vector Pipeline (`Dx12Device`):** When DLSS 5 is active, `Dx12Device` renders all 3D passes (world, skybox, entities, sprites, decals, viewmodel) to an offscreen `R8G8B8A8_UNORM` scene buffer + `R32_TYPELESS`/`R32_FLOAT` readable depth buffer, runs a fullscreen HLSL depth-reprojection pass to generate exact `R16G16_FLOAT` screen-space motion vectors (`clipToPrevClip`), evaluates `slEvaluateFeature(kFeatureDLSS_NR)`, copies the uplifted frame to the swapchain, and composites crisp native-resolution 2D HUD & VGUI2 menus on top (with automatic temporal resets on map loads and window resizes).
- **In-Settings Toggle (`r_dlss5`) & Live Status:** Added **`DLSS 5 (NEURAL)`** to **Settings → `GRAPHICS SETTINGS...`** (persisted in `gsr_settings.cfg`) showing real-time readiness (`ON (ACTIVE)`, `OFF (READY)`, `SWITCH TO DX12`, or missing DLL diagnostics) plus a `[DLSS5]` badge in `net_graph` and `r_speeds 1`.

## v0.9.1 — In-Settings Renderer Backend Selector (DirectX 12 / Vulkan / Metal)

- **Switchable Renderer in Graphics Settings (`Settings → GRAPHICS SETTINGS...`):** Added a **`RENDERER`** toggle at the top of Graphics Settings so you can switch between **`AUTO`**, **`DIRECTX 12`**, and **`VULKAN`** on Windows (and **`AUTO`** / **`METAL`** / **`VULKAN`** on macOS) directly from the in-game menu without needing command-line flags.
- **Persistent Startup Config (`r_backend` in `gsr_settings.cfg`):** Selecting a renderer immediately saves `r_backend` (`auto`, `dx12`, `vulkan`, or `metal`) to `gsr_settings.cfg` and displays `(RESTART)` when a restart is required to apply the newly chosen API. On next launch, `gsr_settings.cfg` is read before RHI initialization (while explicit `--rhi=` / `--backend=` CLI flags still override for a single session).
- **Live Active Backend Badge:** The Main Menu subtitle now dynamically displays the active GPU backend (`[DIRECTX 12]`, `[VULKAN]`, or `[METAL]`) alongside `net_graph` and `r_speeds 1`.

## v0.9.0 — Native DirectX 12 & Metal RHI Backends, Unified-Memory Performance, `cl_showfps`, `net_graph 0..3` & Resolution Switching

- **Native DirectX 12 Backend (`--rhi=dx12`, Windows x64):** Full `gsr::rhi::Device` implementation (`Dx12Device`) using DXGI 1.6 flip-model swapchain (`ALLOW_TEARING` for uncapped FPS), shader-visible SRV/sampler descriptor heaps with live Linear/Nearest + 1×–16× Anisotropy, and embedded HLSL shaders (`D3DCompile`) covering BSP world + lightmaps + flashlight, translucent/additive brushes, 6-sided skybox, animated dynamic entities/bots, cleared-depth 3D viewmodels, sprites/decals, and multi-texture 2D VGUI2/HUD.
- **Native Apple Metal Backend & macOS App (`--rhi=metal`, macOS Apple Silicon):** Full Objective-C++ `gsr::rhi::Device` implementation (`MetalDevice`) with `CAMetalLayer`, triple-buffered rendering, GPU mipmap generation (`MTLBlitCommandEncoder`), live sampler switching, embedded MSL shader library, native Cocoa windowing (`main_macos.mm`), and automated macOS arm64 CI & Release packages.
- **Unified-Memory Fast Path & Smart Batch Merging:** Vulkan now detects `DEVICE_LOCAL | HOST_VISIBLE` unified/ReBAR VRAM (Android Adreno/Mali, Intel/AMD iGPUs, Resizable-BAR GPUs) for zero-staging direct world updates, and dynamic entity batch merging skips sorting/compaction whenever all visible entities already use distinct textures.
- **Authentic `cl_showfps 1` & Fixed `net_graph 0..3`:** Added classic top-left color-coded `cl_showfps 1` FPS counter and fixed `net_graph` to work both **offline and online** across all 3 modes (`net_graph 1` compact text + live 64-frame colored bar graph, `net_graph 2` detailed graph with 60/120 FPS reference lines + 3-line telemetry, `net_graph 3` classic compact text-only readout) with active RHI backend (`vulkan`/`dx12`/`metal`) displayed in both `net_graph` and `r_speeds 1`.
- **Live Desktop Resolution Switching (`r_width`, `r_height` & Graphics Settings):** Added 8 standard resolution presets (`800×600` through `3840×2160`) in **Settings → `GRAPHICS SETTINGS...`** (plus live `r_width`/`r_height` console sync, `cl_showfps`, `net_graph`, and `r_speeds` toggles), persisted automatically to `gsr_settings.cfg`.

## v0.8.21 — Major Performance & Optimization Pass (Vulkan, Skinning, Bot AI & Frame Loop)

- **Batched Vulkan Texture Uploads & Hardware Mipmaps:** Replaced per-texture synchronous `vkQueueWaitIdle` stalls with a batched staging uploader (`create_texture_images_batch`, up to 64 MB per single command buffer submission) and automatic GPU `vkCmdBlitImage` mipmap chains (`minLod = 0`, `maxLod = VK_LOD_CLAMP_NONE`) for world, bot, weapon, and viewmodel textures — dramatically speeding up map loads and boosting texture cache locality on Adreno/Mali mobile GPUs.
- **`DEVICE_LOCAL` VRAM World Buffers:** Moved BSP static world vertex and index buffers into `VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT` VRAM with race-free per-frame staging uploads for dynamic PVS index updates and animated brush/studio slices.
- **Frustum Culling, Cached Sequences & Dynamic Batch Merging:** Bots, hostages, and dropped weapons outside the camera view frustum now skip skeletal skinning and vertex emission completely; `.mdl` animation sequence IDs are pre-cached once on load (zero per-frame string scanning); and dynamic entity draw batches sharing the same texture are automatically merged to collapse Vulkan draw calls and descriptor binds.
- **Zero-Allocation MDL10 Skinning, A\* Pathfinding & Frame Loop:** Replaced per-call heap allocations in `evaluate_mdl10_pose` with a 128-bone stack buffer (`std::array<BoneTransform, 128>`), promoted A\* pathfinding buffers (`nav_g_score_`, `nav_came_from_`, `nav_closed_`, `nav_open_`) and PVS/HUD upload buffers to persistent scratch storage, and staggered bot LOS scans (~13 Hz round-robin with fast squared-distance early-out and instant wake on damage or gunfire) + throttled A\* re-pathing for smooth frame pacing with high bot counts.
- **Live Renderer Profiler (`r_speeds 1`):** Added `rhi::FrameStats` and the classic `r_speeds` CVar to display live smoothed CPU frame time (`ms`), draw calls (world + dynamic), triangle count, and frustum-culled entity count directly on the HUD.

## v0.8.20 — Dedicated Bot Models & Tactical AI, Graphics Settings & Desktop Fullscreen

- **Authentic Animated CS 1.6 Bot & Hostage Models + Held Weapons:** Replaced blocky placeholder bot boxes with real skeletal-animated GoldSrc `.mdl` player models (`urban`, `gsg9`, `sas`, `gign` for Counter-Terrorists; `terror`, `leet`, `arctic`, `guerilla` for Terrorists) and hostage models (`hostage.mdl` / `scientist.mdl`), complete with automatic floor alignment, full animation state transitions (`Idle`, `Run`, `Crouch`, `Shoot`, `Reload`, `Plant`, `Defuse`, and `Dead` corpse animations held for 3.5s), and each living bot holding its real equipped `models/w_*.mdl` weapon (or `w_c4.mdl` while planting).
- **BSP NavGraph A* Pathfinding & Tactical Bot Behaviour:** Added automatic BSP walkable navigation graph generation (`build_nav_graph`, flood-fill up to 384 nodes with stair step-up validation) and A* pathfinding (`find_nav_path`) so bots route around walls, corridors, bombsites, and hostage zones cleanly instead of walking into obstacles. Upgraded combat AI with difficulty-tuned reaction times (`Easy`–`Expert`), realistic magazine tracking & 2.1s reload cycles (`items/9mmclip1.wav`), controlled 3–5 shot rifle bursts, lateral combat strafing with collision checks, tactical crouching (+18% accuracy), strategic HE/Flashbang throws, gunfire sound awareness (`alert_sound`), and team CS radio callouts (`enemys`, `fireinhole`, `ct_inpos`, `stormfront`).
- **Desktop Fullscreen Toggle (Windows & Linux):** Added instant borderless fullscreen support on Windows (Win32 `WS_POPUP` monitor-aware sizing + `ClipCursor` preservation) and Linux (X11 EWMH `_NET_WM_STATE_FULLSCREEN`), controllable anytime via **`F11`**, **`Alt+Enter`**, console (`r_fullscreen 0`/`1`), or the new **Graphics Settings** menu.
- **Live Graphics Settings Menu & Persisted Config (`gsr_settings.cfg`):** Added a dedicated **Settings → `GRAPHICS SETTINGS...`** page on desktop (and matching graphics options in Android **Options**) with live Vulkan sampler switching (no map reload required!): **Display Mode** (`r_fullscreen`), **VSync** (`gl_vsync`), **FPS Cap** (`fps_max`), **Field of View** (`default_fov`), **Texture Filtering** (`r_texture_filter`: Linear vs Retro Nearest), **Anisotropic Filtering** (`r_anisotropy`: 1x–16x), **Overbright Lighting** (`r_overbright`), **Dynamic Lights** (`r_dynamic`), **Fullbright Mode** (`r_fullbright`), **Viewmodel Hand** (`cl_righthand`), and **Viewmodel FOV** (`vm_fov`), saved automatically to `gsr_settings.cfg`.

## v0.8.19 — Full-Codebase Audit Fixes, Radar/HUD, Bots, Vulkan Shaders, Voice & Android Controls

- **Counter-Strike 1.6 Gameplay & Bot AI Overhaul:** Fixed CT bots getting stuck on walls en route to planted C4 (lateral detour routing + alternating corner steering), preserved C4 on `bot_kick`/`bot_kill`/`bot_quota` reductions, taught T bots to pick up dropped C4, floor-snapped bot-dropped gear, unified the dual C4 timers so detonation always triggers VFX/damage, fixed hostage-map timeouts awarding Terrorist wins, fixed hostage gravity/escort/reward rules, eliminated the infinite-ammo drop/pickup exploit, fixed wall-clipping grenades and HE friendly-fire/LOS rules, enforced CS 1.6 armor penetration + Helmet math, blocked firing during freeze time/defusal, fixed Spectator mode & `cs_team` slaying, and fixed Buy Menu / console `buy` loopholes (`$350` Helmet upgrade, slot-specific ammo refills, buyzone enforcement).
- **CS 1.6 Radar, Flashbang, Scoreboard & HUD Fixes:** Fixed CS radar blip orientation (90° CCW & inverted yaw bug) and removed the fake static C4 fallback dot; moved flashbang whiteout to draw *on top* of sniper scope, crosshair, radar, and HUD; added Spectator HUD banners and CS scoreboard Spectator rows; fixed right-edge `$16000` cash/ammo clipping, console text wrapping/truncation, and overlapping menus.
- **Vulkan Renderer, Shaders & Asset Formats:** Raised dynamic entity (`262K` verts), decal (`256` quads), and sprite (`8K` verts) caps; respected alpha/additive blend modes on dynamic entities & viewmodels; fixed `{` alpha-masked fences/grates/ladders to receive lightmaps instead of rendering fullbright; added animated water UV warp & flashlight support to `bsp_translucent.frag`; eliminated bright blue chroma-key fringes on WAD3/MDL/SPR alpha-masked textures; fixed additive SPR double-attenuation, legacy 32-bpp TGAs, `"angles"` parsing, and VGUI2 `ClientScheme.res` / `BackgroundLayout.txt` / platform conditionals.
- **Half-Life 1 & Physics Polish:** Added wall LOS occlusion to HL1 explosions (RPG, M203, Hand Grenade), fixed C4 viewmodel animation & USP/M4A1 silencer sounds, fixed bolt-action sniper unscoping and HL1 `.357` Magnum zoom, smoothed ladder pitch & ground crouch camera transitions, added water-jump ledge mantling, unstuck nudging, NPC stair step-up, `func_rotating` 360° wrap fix, and `SF_DOOR_START_OPEN` on rotating doors.
- **Multiplayer, Multi-Speaker Voice & Audio:** Fixed delta-snapshot baseline desyncs, passworded server `challenge == 0` bypass, gunfire direction quantization, high-FPS `UserCmd` flooding, listen/dedicated server map changes, and dead-player voice muting; upgraded `AudioEngine` to 8-channel per-speaker voice mixing with continuous-phase resampling (no 50 Hz clicks), 3D-weighted voice stealing, and Android AAudio disconnect auto-recovery.
- **Windows, Linux & Android Platform Fixes:** Fixed Win32/X11 mouse/keyboard suppression during Buy/Team/Chat overlays, chat `'y'`/`'u'` character leak, Team Menu `Enter` selection, WinMM/X11/Android mic & PTT lifecycle leaks, Android `ALT` (Alt-Fire) + `WALK` touch buttons, `VIEWMODEL HAND` Android option, multi-touch fire-aim tracking, CS player model SAF preloading, and C-ABI compat bridge fixes.

## v0.8.18 — Playtest Bugfixes, Real World Models, Explosions & Viewmodel Handedness

- **Right-Handed CS 1.6 Viewmodels & `cl_righthand` Toggle:** CS 1.6 viewmodels now render **right-handed by default** (`cl_righthand 1`), with live X-axis mirroring + triangle-winding preservation so you can switch between Right and Left hand anytime via console (`cl_righthand 0`/`1`) or the **Options → `VIEWMODEL HAND`** menu.
- **Authentic C4 Bomb Planting, Detonation & World Model:** Planting C4 now immediately removes `weapon_c4` from your hands and switches to your next weapon, freezes movement during the 3.2s plant animation, renders the real textured `models/w_c4.mdl` snapped cleanly to the floor with a blinking red LED, keeps the C4 countdown ticking even if you die, and detonates with a massive multi-layer 3D fireball/shockwave and authentic lethal CS 1.6 blast damage (`1750u` radius, Gaussian falloff).
- **Real `.mdl` World Models & Floor-Snapped Dropped Items:** Dropped weapons, planted C4, thrown CS grenades (`w_hegrenade.mdl`, `w_flashbang.mdl`, `w_smokegrenade.mdl`), HL1 RPG rockets (`rpgrocket.mdl`), HL1 grenades (`w_grenade.mdl`), and crossbow bolts now load and render their real textured `.mdl` world models (with detailed 3D silhouette fallbacks when assets are absent) via mixed-texture Vulkan Pass 1.5 batches, snapped cleanly onto floor geometry.
- **HL1 & CS 3D Explosions, RPG Trails & Translucent Smoke:** Added animated 3D fireball + shockwave + rising smoke-puff explosion FX for HL1 RPG rockets, M203 grenades, HL1 hand grenades, CS HE grenades, and CS C4, plus live RPG exhaust smoke trails and translucent billowing CS smoke clouds (replacing the opaque smoke box).
- **Authentic Jump Physics (No Auto-BHop by Default):** Fixed holding `Space` continuously chaining bunnyhops — jumping is now edge-triggered by default (`sv_autobunnyhopping 0`), with an opt-in `sv_autobunnyhopping 1` CVar and **Options → `AUTO BHOP`** toggle for surf/bhop servers.
- **Team-Change Death, Buy Zone Enforcement & Bot Polish:** Switching teams (`M` / `jointeam`) while alive now properly kills your player and drops C4; `func_buyzone` and `mp_buytime` are now enforced across the Buy Menu and `buy`/`buyammo`/`autobuy`/`rebuy` commands (with `mp_buyanywhere 1` override); CS flashbangs hold peak whiteout before smoothly fading; and offline bots emit spatial footsteps while moving.

## v0.8.17 — Offline CS Bots, Bomb Plant/Defuse, Hostage Rescue, Grenades & Voice Chat

- **Offline Counter-Strike 1.6 Bots (`CsMatchSystem`):** Full clean-room offline bot AI with 4 difficulty tiers (`bot_difficulty 0..3`: Easy, Normal, Hard, Expert), team auto-balancing (`bot_quota`, `bot_add`, `bot_add_t`, `bot_add_ct`, `bot_kick`, `bot_kill`, `bot_knives_only`, `bot_pistols_only`, `bot_stop`, `bot_freeze`), round-start economy buying, objective navigation (planting/defusing C4, escorting/guarding hostages), line-of-sight combat with head/body hitboxes, killfeed & CT/T scoreboard integration, and Host Server menu + Android `BOTS` quick-toggle support.
- **Bomb Planting & Defusal (`de_*`):** Parses `func_bomb_target` volumes directly from BSP maps, gives Terrorists C4 in slot 5, plays 3.2s planting with a centered VGUI2 progress bar + flashing C4 HUD icon, accelerates C4 beeps until detonation (`mp_c4timer`), and supports CT defusal with `E` (10s without kit, 5s with Defuse Kit) plus classic radio announcements (`bombpl`, `bombdef`, `terwin`, `ctwin`).
- **Hostage Rescue (`cs_*`):** Parses `hostage_entity` and `func_hostage_rescue` zones; CTs press `E` to lead hostages to the rescue zone for `+$1000` each (winning the round when all living hostages are rescued), with HUD hostage counters and live blue radar blips.
- **Buy Zones, Dropped Weapons & CS Grenades:** Parses `func_buyzone` (with `mp_buyanywhere` override), physically drops weapons and C4 into the world (`G` / `drop` or on death) for walk-over pickup, and simulates HE Grenade splash damage, Flashbang view-angle whiteout, and Smoke Grenade clouds that block bot line of sight.
- **Multiplayer Voice Chat (IMA-ADPCM UDP + Live Mic Capture):** Added 16 kHz mono 4:1 IMA-ADPCM voice codec (`voice.hpp`), authoritative UDP server relay (`sv_voiceenable`, `sv_alltalk`, team-filtered or all-talk), resampled stereo voice mixing in `AudioEngine` (`voice_enable`, `voice_scale`), `K` Push-To-Talk with Windows WinMM live microphone capture, Android `MIC` hold-to-talk with `AudioRecord` capture, and bottom-right HUD speaker badges.
- **Live CS 1.6 Radar & Objective HUD:** Top-left yaw-rotated radar now plots live blips for teammates, hostages, and planted/dropped C4 alongside left-edge Buy Zone, flashing C4, Defuse Kit, and Hostage status indicators.

## v0.8.16 — Auto-Audio, Authentic CS Movement, Raw Input & Android Mod Auto-Detect

- **Automatic Gun & Mod Audio (`play_sound_auto`):** On-demand layered WAV loader and cache across `<mod>/sound/`, `/valve/sound/`, and Android SAF — fixes missing gunshots, silenced fire, reloads, knife hits, and MDL `5004` animation sounds in Half-Life 1, Counter-Strike 1.6, and third-party mods automatically.
- **Round Win/Loss Spawn Reset & CS 1.6 Economy:** Winning, losing, or expiring a round now cleanly teleports players back to team spawns (`info_player_start` CT / `info_player_deathmatch` T), snaps view angles, resets HP/freeze-time, preserves surviving weapons/armor, and awards authentic CS 1.6 win (`+$3250`) and loss-streak (`+$1400`–`+$3400`) cash.
- **Authentic Mod-Driven Movement & `.cfg` Auto-Loader:** Automatically executes `server.cfg` / `game.cfg` / `listenserver.cfg` from the mounted mod folder. Counter-Strike 1.6 now uses **no sprint** (`Shift` = Silent Walk at `52%` speed with silent footsteps), per-weapon max speeds (`210`–`260 ups`, `150 ups` zoomed), crouch scaling, landing stamina slowdown, and `mp_freezetime` movement lock, while Half-Life 1 preserves `320 ups` + Long Jump physics.
- **Complete CS 1.6 Console Commands & CVars:** Added `sv_restart` / `sv_restartround`, `mp_freezetime`, `mp_roundtime`, `mp_buytime`, `mp_c4timer`, `mp_startmoney`, `sv_gravity`, `sv_maxspeed`, `sv_accelerate`, `sv_airaccelerate`, `sv_friction`, `sv_cheats`, `buy`/`buyammo1`/`buyammo2`/`buyequip`/`rebuy`/`autobuy`, `chooseteam`/`jointeam`, `drop` (`G`), `lastinv` (`Q`), `slot1`–`slot5`, `kill`, `cl_crosshair_*`, `hud_fastswitch`, `exec`, `alias`, `bind`, and `impulse 101` (`$16,000` in CS).
- **PC Raw Input Mouse-Look Fix & HUD Polish:** Switched Win32 FPS mouse look to `WM_INPUT` Raw Input + `ClipCursor` (and filtered X11 warp spikes) to eliminate horizontal-turn flicker and vertical jitter; updated window titles to show the active mod and weapon, fixed CS 0 starting armor, and widened top weapon slot boxes.
- **Android Automatic Mod Detection & CS Touch Controls:** Android SAF now automatically indexes `liblist.gam`, `.cfg` files, `resource/`, `gfx/vgui/`, `sprites/`, `models/v_*.mdl`, and `sound/weapons/`, updates the launcher title/theme automatically, supports switching mods inside a parent Half-Life folder, and displays auto-toggled CS 1.6 touch controls (`BUY` + `1`–`8` keypad, `TEAM`, `DROP`, `Q`).

## v0.8.15 — Original Half-Life 1 & Counter-Strike 1.6 UI

- **Data-Driven Original VGUI2 & GoldSrc UI Loader (`vgui_resources.hpp`):** Always reads authentic UI files directly from your mounted `/valve/` (Half-Life 1) and `/cstrike/` (Counter-Strike 1.6) folders — including stitched `resource/BackgroundLayout.txt` + `resource/background/800_*_loading.tga` menu artwork, `resource/GameMenu.res` menu items and `#GameUI_*` tokens, `resource/ClientScheme.res` / `TrackerScheme.res` color schemes (CS 1.6 olive-green `#4C5844` vs. HL1 charcoal/amber), `sprites/hud.txt` + `640hud*.spr` / `radar640.spr` HUD sprite atlases, `gfx/vgui/*.tga` weapon previews, and `sound/UI/buttonrollover.wav` / `buttonclick.wav`.
- **Multi-Texture & Additive-Blend Vulkan 2D UI Pass:** Added 4 dedicated UI texture slots (`Font`, `Background`, `HudSprites`, `Preview`) plus an additive-blend HUD pipeline inside the single Vulkan render pass for authentic glowing `640hud*.spr` digits and icons on Android and Desktop.
- **Authentic Original Menus & In-Game HUDs:** Bottom-left `GameMenu.res` main menu over the stitched TGA background, beveled VGUI2 sub-dialogs and console (`~`), sprite-driven Health/HEV/Kevlar+Helmet/Ammo/`$` Cash/Round Timer HUD, CS 1.6 top-left Radar, full-vignette Sniper Scope, categorized **CS 1.6 VGUI2 Buy Menu (`B` + `1`–`8`)** with `gfx/vgui/*.tga` previews, **Team Select (`M`)**, and **CT/T Split Scoreboard (`TAB`)**.

## v0.8.14 — Universal GoldSrc Mod Auto-Loader & Counter-Strike 1.6 Runtime

- **Universal GoldSrc Mod Auto-Loader (`liblist.gam` + Layered VFS):** Select `/cstrike/` (or `/gearbox/`, `/bshift/`, `/tfc/`, `/dod/`, or any custom mod folder) on Desktop or Android — the engine automatically parses `liblist.gam`, mounts `<mod>/` on top of `/valve/`, updates the game title/menus, and discovers all maps and weapons with zero manual config.
- **Data-Driven Weapons & Embedded MDL v10 Events (`mstudioevent_t`):** Replaces fixed HL1 slots for mods with `ModArsenal` + `discover_mod_weapons()`, reading `sprites/weapon_*.txt` and `models/v_*.mdl` sequences (`draw`, `idle`, `shoot`, `reload`, `add_silencer`, `detach_silencer`, `stab`) and firing authentic `5004` WAV reload/bolt/clip sound triggers baked inside each `.mdl`!
- **Authentic Counter-Strike 1.6 Gameplay Runtime:** Full 28-weapon CS 1.6 catalog (AK-47, M4A1, AWP, Deagle, USP, Glock-18, MP5, P90, FAMAS, Galil, Knife, HE/Flash/Smoke, C4) with USP/M4A1 attachable silencers, Glock/FAMAS 3-round burst, AWP/Scout/AUG/SG552 dual-stage scopes, dynamic expanding crosshair (`cl_dynamiccrosshair`), `cl_righthand`, `$` Buy Menu (`B` key), and Round/C4 timer (`CsRoundManager`).

## v0.8.13 — Upgraded Multiplayer Game Modes, RCON & Friends Roots

- **Upgraded Multiplayer Game Modes & Match Rules:** Full support for **Deathmatch**, **Team Deathmatch** (Red vs. Blue auto-balance, `mp_friendlyfire`, team scoring), and **Co-op**, plus `mp_fraglimit`, `mp_timelimit`, intermission winner banners, automatic `mp_mapcycle` rotation with `MapChange` broadcast, multi-spawn anti-telefrag selection (`info_player_deathmatch`/`info_player_coop`), and **Spectator mode** (`spectate`).
- **Combat Feedback, Projectiles & Netcode Polish:** Added networked projectile replication (`ProjectileEvent`), hitmarker HUD flash + audio confirmation (`HitConfirm`), a **16-snapshot `cl_interp` interpolation ring buffer** with smooth reconciliation blending, live **`net_graph 1`** telemetry overlay, **challenge-response + `sv_password`** handshake, and **RCON** (`rcon_password`, `rcon`, `kick`, `status`, `mp_restart`).
- **Upgraded Multiplayer UI & Chat:** Added **Host Server Lobby** menu (mode, frag/time limits, friendly fire, max players), in-game chat input bar (`Y` All Chat / `U` Team Chat), team-colored `TAB` scoreboard (`[RED]`/`[BLU]`/`[SPEC]`), and mode/lock badges in the LAN browser.
- **Friends & Invites Foundations (`v0.8.15+`):** Added architecture spec ([`docs/specs/FRIENDS_AND_INVITES.md`](docs/archive/FRIENDS_AND_INVITES.md)) and C++20 roots (`engine/net/include/gsr/net/friends.hpp` — `InviteCode` `GSR-XXXX-XXXX-XXXXX` codec + `IFriendService`/`LocalFriendService` + `invite_code`/`join_code` console commands).

## v0.8.10 – v0.8.12 — Campaign Transitions, Hazard Course Parity & Engine Hardening

Recent releases (`v0.8.10` → `v0.8.12`) focused on **full-codebase hardening**, **Hazard Course parity**, and **Half-Life 1 campaign reliability**:

- **Seamless Level Transitions (`c0a0` ↔ `c0a0a` Fix):** Exit-gated `trigger_changelevel` suppression + transition cooldown prevents bidirectional map ping-pong lag, with destination `changetarget` firing and cross-level `env_global` state persistence.
- **Authentic Tram & Platform Physics:** Jumping inside a moving `func_tracktrain` now inherits horizontal/vertical base velocity (`PlayerMove`), and `SV_PushMove`-style moving-solid push resolution keeps airborne players inside moving trams and elevators.
- **Hazard Course End-to-End Parity:**
  - `sound/sentences.txt` parser + sequential voice queue for Gina's hologram narration (`scripted_sentence`, `speaker`, triggered `ambient_generic` with looping stop handles).
  - Invulnerable `holo.mdl` / `monster_gman`, brush + NPC `env_render` visibility control, and `scripted_sequence` smooth walk/run + animation chaining.
  - `item_longjump` & `item_suit` pickups with authentic HL1 crouch+forward+jump Long Jump physics (`560` ups horizontal / `299.33` ups vertical).
  - Working cranks & bridges (`momentary_rot_button`, `momentary_door`, `func_rot_button`, rotated-hull `func_door_rotating` collision), Weapon Range targets (`button_target`, `trigger_counter`, `game_counter`, multi-input `multisource`), and elevators (`path_corner` `WAITFORTRIG`, `func_plat` toggle, `func_trackchange`).
- **Campaign Entities & FX:** `func_wall_toggle`, universal `killtarget`, `func_conveyor`, `trigger_push`, `trigger_gravity`, `func_rotating`, `func_pendulum`, `func_pushable` (gravity + trigger activation + breakable), `func_breakable` (`explodemagnitude` chain explosions), toggleable `trigger_hurt`, `env_explosion`/`env_shake`/`env_fade`/`env_beam`/`env_laser`/`env_spark`, `player_weaponstrip`, NPC death triggers, and missing campaign weapon/ammo pickups.
- **Engine Hardening (`v0.8.10`):** Full-codebase audit fixing memory/UB/bounds safety across BSP/WAD/MDL/SPR/TGA/WAV parsers, Vulkan RHI resource teardown, audio mixer lock discipline, and UDP netcode hardening (ASan + UBSan clean).

## Foundation Milestones (v0.1.0 – v0.8.9)

- **`v0.8.8` – `v0.8.9` — Pre-0.9.0 Gate, Projectiles & Landmark Transitions:** Toggleable HEV flashlight, full 10-weapon HL1 arsenal + secondary fire, RPG/grenade/crossbow/M203 projectiles, `info_landmark` tram chapter transitions, locked-cursor desktop FPS look, and complete removal of legacy `v0.1.0` demo pipelines.
- **`v0.8.5` – `v0.8.7` — Authentic MDL v10 Sequences, FPS Uncapper & `VkPipelineCache`:** Fixed GoldSrc `mstudioseqdesc_t` binary offsets (`v0.8.6`), live viewmodel debugger, dynamic `gl_vsync` / `fps_max` pacing, persistent disk `VkPipelineCache`, and 8x anisotropic texture filtering.
- **`v0.8.2` – `v0.8.4` — Trams, Translucent Brushes, NPCs & `GSR_SAVE_V1` Save/Load:** `func_tracktrain` (`wheels` lookahead), `func_train`, `trigger_auto`/`trigger_relay`/`multi_manager`, submodel clip hulls, `rendermode 2/4/5` glass & additive passes, 3D `w_*.mdl` pickups, impact sparks/decals, `monster_*` NPCs with `*01.mdl`–`*08.mdl` seqgroups, and `F6`/`F9` Save/Load.
- **`v0.8.0` – `v0.8.1` — Authoritative UDP Multiplayer & Starter Half-Life Menu:** Cross-platform UDP `NetChannel` with reliable fragmentation, 60 Hz delta-snapshot server, client prediction + remote `.mdl` interpolation, `A2S_INFO` discovery, and Half-Life starter menu with persisted Android SAF `/valve/` mounting.
- **`v0.6.0` – `v0.7.0` — C-ABI Compat Bridge, 2D HUD, 5-Weapon Combat & Cleared-Depth Viewmodels:** Isolated `engine/compat` C-ABI loader, orthographic 2D HUD & bitmap font, Newell polygon winding for real HL1 maps, Crowbar/9mm/.357/SPAS-12/MP5 combat, health/HEV/chargers/breakables, and 3D `v_*.mdl` viewmodels.
- **`v0.3.0` – `v0.5.0` — GoldSrc Hull Physics, MDL v10, Skyboxes, PVS, Console & 3D Spatial Audio:** BSP Hull 1/3 collision, `pm_shared` movement (18u steps, air-strafe, water, ladders), skeletal `MDL v10` RLE + SLERP, 6-sided TGA skyboxes, `SPR` v2 sprites, PVS culling, `Console`/`CVar` `.cfg` parser, 32-voice 3D WAV mixer (AAudio/WinMM/ALSA), and interactive doors/buttons/plats/teleporters.
- **`v0.1.0` – `v0.2.0` — Clean-Room C++20/Vulkan Foundation & BSP v30 World Renderer:** Modular CMake C++20 architecture (`Vulkan-Headers` + `volk`), embedded SPIR-V shader build pipeline, Windows/Linux/Android hosts, and full `BSP v30` + `WAD3` + `2048x2048` RGB lightmap atlas renderer.
