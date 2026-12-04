# player-cores

A map mode of the player's cores, held or lost, written twice:

- **As a plugin** (`player_cores.cpp`, `plugin.toml`): a plugin mode on `anvil-map.modes`, with
  `anvil-game.world` and no game addresses of its own. It colours the player's cores green where the
  player holds them and orange where another country does, other land grey, and writes its own line in
  the province tooltip. It is the example of the C service for plugin authors.
- **As a file** (`mod/anvil/map_modes/player_cores.txt`, Anvil 1.29): the same two colours in a
  mod's map mode file, by the game's own triggers with ROOT the player's country
  ([docs/spec/map-mode-files-v1.md](../../docs/spec/map-mode-files-v1.md)):

  ```
  player_cores_file = {
      label = "Player's cores (file)"
      rule = { trigger = { is_core = ROOT owned_by = ROOT } color = { 46 160 67 } label = "Your core, held by you" }
      rule = { trigger = { is_core = ROOT } color = { 230 120 30 } label = "Your core, held by another country" }
  }
  ```

  A province that passes neither rule keeps the political map's colour, and the tooltip gives the
  rule's label. To use it, enable `mod/` as a local mod in the launcher's playset; Anvil's anvil-map
  reads its `anvil/map_modes` folder at the game's start.

`tests/map_modes_tests.cpp` reads the file and checks its colours against the plugin's.
