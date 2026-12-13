# Changelog

## 0.1.0

First public release.

* A short per-NPC familiarity section in each SkyrimNet character bio: whether the NPC
  knows your name, optionally when and where you first met, how long it has been since
  you last spoke, and a note from a matching public-standing rule. Line and conversation
  counters are used for forgetting and bonding, not shown in the bio.
* NPCs learn the player's name from conversation, using a decision model with a chat
  fallback, and the wider public can know it through standing rules - guild membership,
  guild leadership, and the nine holds' thane titles - and through a third party naming
  the player to them.
* Bond-based forgetting: a name fades with little history and is kept for good once the
  bond is strong or a pivotal memory names the player. Reunion notices record long gaps.
* A hand-editable per-playthrough JSON mirror and timeline-clear handling.
* A SkyrimNet settings page with 40 fields.
* DLL-only: no ESP, no Papyrus scripts, no BSA, and no load-order position. One DLL,
  tested on Skyrim AE 1.6.1170; SE 1.5.97 and other AE / VR builds are untested.
