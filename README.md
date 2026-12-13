# Familiarity

Familiarity is a SkyrimNet companion SKSE plugin that gives every NPC a small, evolving
memory of you. It tracks when you first met, when you last spoke, and how much you have
talked; adds a short familiarity section to each NPC's character bio; and decides whether
a given NPC actually knows your name. It listens to both vanilla dialogue and
SkyrimNet-generated dialogue (SkyrimNet's `dialogue`/`dialogue_npc` event stream). It ships
as one DLL plus a SkyrimNet content bundle - no ESP, no Papyrus scripts, no BSA, and no
load-order position.

> **A new or recent save is recommended.** Familiarity cannot know what happened before
> it was installed. An existing save works without breaking, but the first-meeting dates,
> names and history it shows may be incomplete or inaccurate.

> **Disable similar features in other mods.** If another plugin also learns the player's
> name, tracks first meetings, or manages NPC familiarity or memory, turn that feature off
> (or turn Familiarity off) so the same interaction is not counted twice and the bio does
> not carry contradictory text.

## Status

- **Skyrim AE 1.6.1170 is the only runtime played and tested.**
- Other Skyrim versions are untested. The plugin is built with CommonLibSSE-NG, which
  supports SE, AE and VR, so SE 1.5.97, other AE 1.6.x/1.7.x builds, and VR should work
  in theory; use them at your own risk.
- This is the first public version (0.1.0). It should already be relatively polished; the
  least-tested features are name forgetting and the bond/memory system.

> **Unsupported workflow: do not reuse one Skyrim process for more than one playthrough.**
> Do not load a save, quit to the main menu, and start a new game (or switch playthroughs)
> without fully restarting Skyrim. Familiarity keeps runtime state, like most SKSE mods,
> and a new game in the same process can inherit the previous playthrough's records.
> Fully restart Skyrim between playthroughs.

## Requirements

- Skyrim SE, AE or VR (only AE 1.6.1170 tested; see Status).
- SKSE64 for SE/AE, or SKSEVR for VR, matching the exact game version.
- Address Library for SKSE Plugins (matching the runtime).
- SkyrimNet 1.3.1 or newer (plugin API v12 or newer; tested with API v15 and v17), configured and
  working.
- [PapyrusUtil SE](https://www.nexusmods.com/skyrimspecialedition/mods/13048) (the StorageUtil functions).
- No Microsoft Visual C++ Redistributable is needed: the DLL links the C/C++ runtime
  statically.
- No ESP, Papyrus script, BSA/BA2, or load-order position. Familiarity is a DLL plus
  SkyrimNet content.

## Installing

1. Install with MO2 or Vortex and enable the mod.
2. Launch the game through SKSE.
3. On the SkyrimNet dashboard's plugin settings page, Familiarity appears with its 40
   settings; **Enabled** is on by default.

On the first save Familiarity writes its per-playthrough mirror under
`Data/SKSE/Plugins/Familiarity/data/`. Under MO2, game writes there go to the MO2
overwrite folder. The default `config.json` ships at
`Data/SKSE/Plugins/Familiarity/config.json`; the SkyrimNet dashboard writes
`Data/SKSE/Plugins/SkyrimNet/config/plugins/Familiarity/settings.yaml` (see Settings).

Because there is no ESP, there is nothing to sort and no load-order position to set.

## What it does

- **Per-NPC history.** For every tracked NPC, Familiarity records when you first met
  (`firstMet`), when you last spoke (`lastSpoke`), the number of `lines` and `convos` you
  have shared, and where you met. The counters and place feed forgetting, bond scoring
  and the bio's first-met line; the bio does not display the line or conversation counts.
- **Character bio.** When the NPC knows your name, the bio adds a short familiarity
  section: it says they know you by name, and optionally how long ago you first met (and
  where) and how long it has been since you last spoke. If they do not know your name,
  the section says so instead (or is omitted, depending on the stranger-fallback
  setting). The line and conversation counters feed forgetting and bond scoring, not the
  bio. A matching public-standing rule can add that rule's short note (see Public
  standing).
- **Name learning.** An NPC can learn your name when you say it in conversation. A
  decision model decides whether the mention really taught them; if the model is
  unavailable, a chat-prompt fallback does the same job. You can turn the LLM check off
  (`verifyWithLLM: false`) and let the plugin spot a clear name mention without any model
  call. Another NPC can also introduce you by name.
- **Public standing.** Standing rules can teach an NPC your name from broader public
  knowledge: membership in the Companions, College of Winterhold, Thieves Guild and Dark
  Brotherhood; leadership of a guild (Harbinger, Arch-Mage, Guild Master); and the thane
  title of each of the nine holds. A matched rule also writes that rule's short note to
  the bio (for example, that they know you as a fellow Companion). The 16 shipped rules
  are guild/leadership/thane examples; add or edit rules in `config.json` (the rules list
  is not on the settings page).
- **Forgetting and reunion.** A name fades when an NPC has little history with you, and is
  kept for good once the bond is strong enough or a pivotal memory names you. After a long
  gap, the next conversation also emits a reunion notice so the NPC's model knows how long
  it has been (see Reunion notices below).
- **Skip lists and capacity.** You can exclude actors by faction, editor ID, race or
  keyword, and cap how many NPCs are tracked (the least recently spoken unpinned NPC is
  evicted first).
- **JSON mirror.** A hand-editable per-playthrough JSON file mirrors the tracked data (see
  The JSON mirror).

### Reunion notices

When you start a new conversation with an NPC after at least **Days Before a Reunion
Notice** (default 7) without contact, Familiarity writes a SkyrimNet event such as *"It has
been 7 days since Hulda last spoke with you."* Only that NPC sees the event in their
history; it is not broadcast to nearby NPCs or bystanders. The NPC's model can use it to
acknowledge the time apart.

The notice is context, not a forced line: it does not insert dialogue on its own. It fires
once per gap per NPC; the next conversation sets a new last-spoken time, so a later gap can
fire again. Current followers are skipped. Turn it off with **Reunion Notices**, or change
the threshold with **Days Before a Reunion Notice**.

## Settings

Familiarity adds 40 settings to the SkyrimNet settings page, grouped into General, Name
Learning, Forgetting, Reunion, History, Public Knowledge and Skipped Actors. Every setting
is documented inline on the page.

- The shipped `config.json` (`Data/SKSE/Plugins/Familiarity/config.json`) holds the
  defaults. The SkyrimNet dashboard persists changes to
  `Data/SKSE/Plugins/SkyrimNet/config/plugins/Familiarity/settings.yaml`.
- **Precedence:** for a given key, the dashboard's `settings.yaml` value wins over
  `config.json` while the dashboard is writing that key. The page writes all 40 fields, so
  editing `config.json` aliases or skip lists alone has no effect once the dashboard has
  written them - change those on the page instead.
- Debug logging is **off** by default; turn it on only while diagnosing a problem.
- **Prompt changes need a full restart.** Prompt text is loaded at startup.
- Ordinary setting changes apply on the next relevant event or the next load, not
  instantly.

### All settings

The page groups these as below; each row is a field on the SkyrimNet settings page. The
`path` is its `config.json`/`settings.yaml` key, and the default is the shipped value.

#### General
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Enabled (`enabled`) | on | Master switch. Off stops tracking and the bio section; records are kept, and a timeline clear is ignored while disabled. |
| Debug Logging (`debug`) | off | Detailed line, rule, bond and assessment diagnostics in Familiarity.log. |
| Max Tracked Actors (`maxTrackedActors`) | 2000 | Upper bound on tracked NPCs; at the cap the least recently spoken unpinned NPC is evicted; 0 disables the limit. Range 0-10000. |
| Metrics Timing Lines (`metricsEnabled`) | off | Write timing lines (Project, ProjectAll, mirror, bond, Drain) to Familiarity.log. Diagnostic only. |

#### Name Learning
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Learn Names From Conversation (`learningEnabled`) | on | NPCs can learn the player's name when the player says it. |
| Verify Names With the Decision Model (`verifyWithLLM`) | on | LLM checks whether the NPC really learned the name. Off = spot a clear mention only, no model call. |
| Use Decision Model (`useDecisionModel`) | on | When Verify is on, use the decision model; off uses the chat prompt only. |
| Stranger Fallback (`strangerFallback`) | on | Render 'you do not know their name' for an NPC with no record yet. |
| Name Assessment Variant (`learningVariant`) | "familiarity_assess" | OpenRouter variant for the chat fallback; must exist in your config. |
| Transcript Lines Before (`windowBefore`) | 10 | Dialogue lines before the name mention included in the transcript. Range 0-50. |
| Transcript Lines After (`windowAfter`) | 1 | Lines after the mention collected before asking (1 = the NPC's reply). Range 0-10. |
| Quiet Seconds (`quietSeconds`) | 5 | Fallback wait if no further line arrives. Range 1-60. |
| Min Name Word Length (`minNameWordLength`) | 3 | Shortest word of a multi-word player name used for matching. Range 1-20. |
| Player Aliases (`aliases`) | "" | Extra names the player may be called, comma-separated. |
| Per-NPC Cooldown (game minutes) (`cooldownGameMinutes`) | 60 | Game minutes before the same NPC can be assessed again. Range 0-1440. |
| Global Cooldown (game minutes) (`globalCooldownGameMinutes`) | 5 | Game minutes between assessments across all NPCs. Range 0-1440. |
| Max Assessments Per Conversation (`maxPerConversation`) | 1 | Assessments per NPC per conversation. Range 0-10. |
| Chat Prompt Fallback (`chatFallback`) | on | Fall back to the chat prompt when the decision model is unavailable. |
| Learn Names From Other NPCs (`learnFromOthers`) | on | An NPC can learn the name when another names the player to them. |

#### Forgetting
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Forget Names Over Time (`forgettingEnabled`) | on | Names fade when an NPC has little history with the player. |
| Days Before a Name Fades (`baseForgetNameDays`) | 21 | Game days after the last conversation before a name starts to fade. Range 0-365. |
| Extra Days Per Bond Point (`bondDaysPerPoint`) | 18 | Extra game days before fading granted per bond point. Range 0-365. |
| Bond Needed to Never Forget (`neverForgetBond`) | 6 | Bond score from which the name never fades. Range 0-100. |
| Qualifying Memory Importance (`qualifyingMemoryImportance`) | 0.5 | Minimum importance for a memory naming the player to count toward the bond. Range 0-1. |
| Pivotal Memory Importance (`pivotalMemoryImportance`) | 0.85 | A memory at or above this importance naming the player means the name is never forgotten. Range 0-1. |
| Memory Window (`memoryWindow`) | 25 | Recent memories examined per bond refresh. Range 1-100. |
| Refresh Hours (`refreshGameHours`) | 24 | Game hours before an NPC's bond is recalculated. Range 0-720. |
| Reset On Timeline Clear (`resetOnTimelineClear`) | on | Reset names learned after the loaded save when SkyrimNet clears the timeline; names in the loaded baseline, imports, external grants (`nameSrc`) and pinned records are kept. |

#### Reunion
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Reunion Notices (`reunionEnabled`) | on | After a long gap, record that it has been a while so the model can allude to it. |
| Days Before a Reunion Notice (`reunionDays`) | 7 | Game days without contact before a reunion notice is written. Range 1-365. Default: 7. |

#### History
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Flush Last-Spoken After (seconds) (`flushAfterSeconds`) | 30 | Real seconds of silence before the displayed last-spoken time is updated. Range 10-600. |
| Show First Meeting (`showFirstMet`) | on | Render how long ago the first meeting was. |
| Show Last Spoken (`showLastSpoken`) | on | Render how long it has been since the last conversation. |

#### Public Knowledge
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Grant Names From Titles and Guilds (`rulesGrantNames`) | on | Titles and guild knowledge also teach the NPC the player's name. |
| Record Meeting Place (`placeEnabled`) | on | Remember where the first meeting happened and mention it in the bio. |
| Meeting Place Blacklist (`placeBlacklist`) | "Skyrim, Wilderness, Tamriel" | Place names never recorded as a first meeting, comma-separated. |

#### Skipped Actors
| Setting (`path`) | Default | What it does |
| --- | --- | --- |
| Skip Factions (`skipFactions`) | "" | Faction identifiers whose members are excluded, comma-separated. |
| Skip Editor IDs (`skipEditorIds`) | "" | NPC EditorIDs or Plugin.esp:0xFORMID references to exclude, comma-separated. |
| Skip Races (`skipRaces`) | "" | Race identifiers to exclude, comma-separated. |
| Skip Keywords (`skipKeywords`) | "" | Keyword identifiers; actors carrying any are excluded, comma-separated. |

## What can be turned off

Most switches are on the SkyrimNet settings page; the rules list and its notes are in
`config.json`.

- **Master switch (`Enabled`)** off: no tracking and no bio section; existing records are
  kept, and a timeline clear is ignored while the mod is disabled.
- **Name learning** off: no new names; existing knowledge remains.
- **LLM verification (`verifyWithLLM`)** off: spot a clear name mention only, no model
  call.
- **Decision model** off: use the chat prompt instead. **Chat fallback** off: skip the
  extra chat call after a failed decision.
- **Learn from others** off: no NPC-to-NPC introductions.
- **Forgetting** off: names never fade; the bond no longer schedules a fade.
- **Reset on timeline clear** off: keep names through a SkyrimNet timeline clear.
- **Rule name grants** off: rule notes still apply; titles do not grant names.
- **Reunion notices** off.
- **Show first met** / **Show last spoken** off: those bio lines are not rendered.
- **Stranger fallback** off: do not add the section for an unmet, unrelated stranger
  whose name is not otherwise known.
- **Place capture** off and the **place blacklist**: no place is stored/shown; the
  blacklist hides listed locations.
- **Skip lists** (factions, editor IDs, races, keywords) and **Max tracked actors**
  (`0` = no cap).
- **Debug** and **Metrics** are off by default.
- Individual rules can be disabled with `"enabled": false` in `config.json`.

## The JSON mirror (advanced)

Familiarity exports a per-playthrough JSON file on save:

```
Data/SKSE/Plugins/Familiarity/data/<saveUniqueId>.json
```

It is keyed by the playthrough's unique id, so it is **per playthrough, not per save
file**. The file is overwritten on each save unless an import is pending (a pending edit
is protected from export). On load, Familiarity imports it **only** when the file's
`"import"` flag is `true` and the loaded playthrough is the one the file belongs to;
after a successful import the flag is reset to `false`. To persist an imported edit, save
the game once after loading.

Fields (one object per tracked NPC):

| Field | Meaning |
| --- | --- |
| `name` | Informational display name; not used for identity. |
| `plugin`, `localId` | Identity of the NPC (defining plugin and local FormID). |
| `firstMet`, `lastSpoke` | Raw game-time values (`GameDaysPassed + 1`); `0` means unset. |
| `forgetAt` | `-1` unknown, `0` permanent (never fades), `> 0` the game day the name fades. |
| `nameKnown`, `nameSrc`, `pinned` | Whether the name is known, its source, and whether the record is pinned. |
| `lines`, `convos` | Lifetime line and conversation counts. |
| `note` | The note shown in the bio; usually the matching public-standing rule's note, overwritten by rule evaluation. |
| `metPlace` | Where you first met. |

Rules of the format:

- `nameSrc = 1` forces the name known and permanent.
- An explicit `forgetAt = -1` or `nameKnown = 0` clears the name, unless `nameSrc` is 1;
  set `nameSrc = 0` as well to clear a rule-granted name.
- An imported permanent name change is auto-marked `nameSrc = 1`.
- A `pinned` record is never forgotten or pruned.
- **Import never deletes.** Deleting an entry or a field does nothing, and a JSON `null`
  or wrong-typed value is ignored. To clear a value, use its clearing value: an empty
  string for `note` and `metPlace`, `0` for dates and counters, `-1` for `forgetAt`, and
  `nameSrc = 0` for a granted name.
- Dates are raw v2 values. A bare v1 file is converted by adding `1`; the next save
  rewrites it as v2.
- Backdating is limited by the save's own clock: a value earlier than the save is clamped,
  and "several months ago" only works if the save really is that old.
- `note` is overwritten whenever a rule is evaluated for that NPC, and a blacklisted place
  is hidden from the bio.
- A timeline clear keeps names that exist in the loaded baseline or in an import, plus
  external grants (`nameSrc = 1`) and pinned records, and resets names learned after the
  load (a faded imported name survives in the baseline but still fades on its own
  schedule). This runs only while `resetOnTimelineClear` is on; with the mod disabled,
  the clear is ignored.

**Back up the file before editing.** Imports apply only as described above, and any edit
is lost if you do not save the game afterward.

## Compatibility and known limitations

| Item | Status |
| --- | --- |
| Skyrim VR | Untested; the DLL is built with CommonLibSSE-NG, which supports VR in theory. Use at your own risk. |
| Nether's Follower Framework / Amazing Follower Tweaks followers | May not be detected as expected. |
| Renamed homes or player homes | The first-meeting place may not read as you expect. |
| Non-English names | Name matching and display are tuned for English; non-ASCII names may not match or may be handled imperfectly. |
| Base bio prompt | SkyrimNet's base bio always renders the player's `player.name`; Familiarity's section can instruct the model not to use it, but it cannot hide the name from the base prompt. |
| `note` field | Overwritten by rule evaluation, so hand edits to it are not durable. |
| Record deletion | Not possible via import; clear fields instead. |
| New game without a restart | Unsupported; see the Status workflow note. |
| Mirror scope | Per playthrough, not per save file. |
| ESP / plugins | None; nothing to sort. |

## Troubleshooting

- **Log:** `Documents/My Games/Skyrim Special Edition/SKSE/Familiarity.log` (the GOG path
  differs). Under MO2 the mirror and SkyrimNet `settings.yaml` are written to the
  overwrite folder; the SKSE log stays in the Documents SKSE folder. Set `debug: true`
  for detailed line, rule, bond and projection logging.
- **SkyrimNet missing or too old:** Familiarity needs SkyrimNet 1.3.1+ with plugin API
  v12+. The log reports whether SkyrimNet resolved at startup.
- **PapyrusUtil missing:** the StorageUtil calls that feed the bio silently do nothing
  without PapyrusUtil SE.
- **Settings page empty:** confirm the mod is enabled and SkyrimNet loaded its content
  bundle from `SKSE/Plugins/SkyrimNet/`.
- **Bio section not showing:** check PapyrusUtil, that the NPC is tracked (not skipped),
  and that the master switch is on.
- **Name not learned:** learning must be enabled and the decision model or chat fallback
  available (or LLM verification off for spot-only); a per-NPC and a global cooldown
  apply.
- **Mirror not importing:** the file must have `"import": true`, belong to the loaded
  playthrough, and you must save after loading to keep the result.
- **Timeline behavior:** a timeline clear resets names learned after the load; names in
  the loaded baseline or an import are kept.
- **Prompt changes not taking effect:** prompt text is loaded at startup, so fully restart
  Skyrim.

When reporting a problem, include the game version, SKSE64 version, Address Library
version, SkyrimNet version, PapyrusUtil version, `Familiarity.log`, and what you were
doing.

## Building

See [BUILD.md](BUILD.md). In short: Visual Studio 2022 with the C++ workload, CMake 3.21
or newer, and vcpkg. Clone CommonLibSSE-NG (alandtse/CommonLibVR, branch `ng`) to
`refs/CommonLibVR`, then:

```
cmake --preset vs2022
cmake --build --preset vs2022-release
```

The output is `Familiarity.dll` (plus a PDB that is not shipped). There is no GitHub
Actions workflow; builds are local.

Repo layout:

- `src/` - C++ sources.
- `mod/` - Data-shaped SkyrimNet content (manifest, settings manifest, prompts, default
  config).
- `LICENSE`, `THIRD_PARTY_NOTICES.md` - license and third-party attributions.
- `cmake/deploy.cmake`, `CMakeLists.txt`, `CMakePresets.json`, `vcpkg.json` - build files.
- `BUILD.md` - build instructions.

## License

Familiarity is licensed GPL-3.0-or-later; see [LICENSE](LICENSE).

CommonLibSSE-NG is GPL-3.0-or-later WITH Modding Exception AND GPL-3.0 Linking Exception. The SkyrimNet public API headers in `src/vendor/skyrimnet/` are MIT, Copyright 2025-2026 Fateless.Ai. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

No Bethesda assets are redistributed. Familiarity is an independent add-on and not part of SkyrimNet.

See [CHANGELOG.md](CHANGELOG.md) for release notes.

## Credits

- SkyrimNet (Fateless.Ai / MinLL) for the public C++ API and the character-bio system.
- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) (alandtse) for the SKSE plugin framework.
- [PapyrusUtil SE](https://www.nexusmods.com/skyrimspecialedition/mods/13048) for StorageUtil - maintained by exiledviper, original by meh321; [source](https://github.com/eeveelo/PapyrusUtil).
- Bethesda for Skyrim.
