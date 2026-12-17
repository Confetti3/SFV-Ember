# SFV Ember

- x64 only. Build and test with `scripts/build.ps1`; the build tree is
  `D:\sfv-ember-build`. Never build on C: and stop if C: is under 120 GB free.
- SFV must stay offline from Capcom. Never launch the game without the maintainer's OK,
  never without the network guard, and never use its online modes.
- `sfvrproject/sfv-rollback` has no licence: read it as a map only. Copy no
  code, offsets, signatures or data from it; derive every address from the
  installed exe yourself.
- Ember's code comes from the Ember library checkout the build names
  (`scripts/build.ps1 -EmberRoot`, docs/design/EMBER_LIBRARY.md). Change it in
  the library, never by copying it here. `vcpkg-overlays/ports/ggpo` is Ember's
  GGPO port plus `ignored-inputs.patch`, `confirmed-input-frame.patch` and
  `pose-hold.patch` (docs/design/beta9/pose-hold.md).
- SFV ownership is real again, in Ember's rooms and in the game's own modes
  (Story, Arcade, Training, menus), judged by the account's entitlement cache
  in the save (EMBER_LIBRARY.md section 69; the maintainer, 2026-12-17).
  Ember's ownership gate is on by default (`kOwnershipGateByDefault`);
  `-sfve_ownership=0` is a development flag. Ember still keeps the game
  offline from Capcom and never writes the cache: after buying DLC a player
  starts Street Fighter V once from Steam without SFV Ember, online, so the
  game saves what the account owns. The opponent's look still plays as
  picked on any copy that has it installed.
