# Changelog

## [1.29.0](https://github.com/happy-dwarf-team/anvil/compare/v1.28.0...v1.29.0) (2026-12-11)


### Features

* **anvil-game:** answer world reads at a Day end and inside an effect ([#714](https://github.com/happy-dwarf-team/anvil/issues/714)) ([7a2fdad](https://github.com/happy-dwarf-team/anvil/commit/7a2fdadb917c3f064da21e52a0c2a5644788600a))
* **anvil-game:** anvil-game.peace, from the game's peace treaty ([#779](https://github.com/happy-dwarf-team/anvil/issues/779)) ([0e59c35](https://github.com/happy-dwarf-team/anvil/commit/0e59c3581d1b5aa56b691ffb17417b5bd892a17b))
* **anvil-game:** anvil-game.primitives, the game's allocator, strings, root and console ([#768](https://github.com/happy-dwarf-team/anvil/issues/768)) ([5251f54](https://github.com/happy-dwarf-team/anvil/commit/5251f5429b18fce61d6780705302b7d96247337f))
* **anvil-game:** anvil-game.province_owner, a province changing owner ([#763](https://github.com/happy-dwarf-team/anvil/issues/763)) ([09b4a08](https://github.com/happy-dwarf-team/anvil/commit/09b4a085b336e91faeaab3f80f576884e358317a))
* **anvil-game:** anvil-game.save and anvil-game.load, from the game's save and load ([#777](https://github.com/happy-dwarf-team/anvil/issues/777)) ([26d6505](https://github.com/happy-dwarf-team/anvil/commit/26d650521b500098093b166a952462634fcde571))
* **anvil-game:** console_as, the primitives' console for a plugin, with the checks of commands ([#827](https://github.com/happy-dwarf-team/anvil/issues/827)) ([25995c4](https://github.com/happy-dwarf-team/anvil/commit/25995c4b6126170e4d3538b6533279cdf37bcc3a))
* **anvil-game:** countries, the game's country list ([#756](https://github.com/happy-dwarf-team/anvil/issues/756)) ([5ba24f3](https://github.com/happy-dwarf-team/anvil/commit/5ba24f390d0dc11f31aba49d22803e613c806baf))
* **anvil-game:** country names, adjectives and localised text ([#761](https://github.com/happy-dwarf-team/anvil/issues/761)) ([d79c1b0](https://github.com/happy-dwarf-team/anvil/commit/d79c1b0348399b7ade3473889984b3049e1812ab))
* **anvil-game:** post a fleet's sea and coast exploration of a listed region ([#774](https://github.com/happy-dwarf-team/anvil/issues/774)) ([1c99ffb](https://github.com/happy-dwarf-team/anvil/commit/1c99ffb970c1ed4e45131e30864e081f66efcaf1))
* **anvil-game:** supports on the game, world and commands services (ADR 0024) ([#754](https://github.com/happy-dwarf-team/anvil/issues/754)) ([0afc4a0](https://github.com/happy-dwarf-team/anvil/commit/0afc4a02e910d6c797b4807844d0a8dabaf1b118))
* **anvil-map:** a map mode file can use a game trigger ([#797](https://github.com/happy-dwarf-team/anvil/issues/797)) ([edd94ef](https://github.com/happy-dwarf-team/anvil/commit/edd94eff28429b39ea4f01e6998c0c7084e83216))
* **anvil-script:** effects that take a block ([#716](https://github.com/happy-dwarf-team/anvil/issues/716)) ([4963823](https://github.com/happy-dwarf-team/anvil/commit/49638231ea6b019abb16cec50d439aacf58ccd96))
* **anvil-script:** game triggers on a province or a country ([#732](https://github.com/happy-dwarf-team/anvil/issues/732)) ([691627f](https://github.com/happy-dwarf-team/anvil/commit/691627fe7429ea3243a547af51a7958de3211674))
* **anvil-script:** run a mod's scripted effects on a province or a country ([#715](https://github.com/happy-dwarf-team/anvil/issues/715)) ([46facab](https://github.com/happy-dwarf-team/anvil/commit/46facabd2fc6b7c098ba9992d188d1b4b545023c))
* **anvil-update:** the standard plugin that checks and stages Anvil updates (ADR 0026 U3) ([#845](https://github.com/happy-dwarf-team/anvil/issues/845)) ([390affe](https://github.com/happy-dwarf-team/anvil/commit/390affed20279d9b158690b20914ca0b65fcad84))
* **api:** the panel's supports, Rust subscriptions that end, and anvil-game's fallback in C++ ([#890](https://github.com/happy-dwarf-team/anvil/issues/890)) ([2bae862](https://github.com/happy-dwarf-team/anvil/commit/2bae862f56a960850fd222d106efaf5b92b3744d))
* **api:** the panel's supports, Rust subscriptions that end, anvil-game's fallback in C++ ([#821](https://github.com/happy-dwarf-team/anvil/issues/821)) ([2bae862](https://github.com/happy-dwarf-team/anvil/commit/2bae862f56a960850fd222d106efaf5b92b3744d))
* **catalog:** harmful and cleared marks in the team's list (ADR 0016 A1, A5) ([#762](https://github.com/happy-dwarf-team/anvil/issues/762)) ([6080be9](https://github.com/happy-dwarf-team/anvil/commit/6080be9e3c6570406445454707ec6d1a1d307845))
* **catalog:** pin the stable Anvil release in catalog/anvil.json ([#830](https://github.com/happy-dwarf-team/anvil/issues/830)) ([7ea2f6e](https://github.com/happy-dwarf-team/anvil/commit/7ea2f6e335d6f820383fdedf4ce305657daeb19c))
* **catalog:** the team's list, the catalog and Anvil's own updates are read only with the maintainer's signature (ADR 0021) ([#757](https://github.com/happy-dwarf-team/anvil/issues/757)) ([855548b](https://github.com/happy-dwarf-team/anvil/commit/855548b07a6c2ffaa79c10869d2bee0ec11d03c4))
* **cli:** anvil check --fill writes symbols.toml in the digest form ([#708](https://github.com/happy-dwarf-team/anvil/issues/708)) ([13a125d](https://github.com/happy-dwarf-team/anvil/commit/13a125d55150ef946d66ac32c286ad9acf49e686))
* **cli:** anvil check --game lists anvil.toml warnings and the next start's safe start ([#736](https://github.com/happy-dwarf-team/anvil/issues/736)) ([df447dd](https://github.com/happy-dwarf-team/anvil/commit/df447ddcd3dca2c0e93f554216908fce09c33065))
* **cli:** anvil load-test loads a plugin as the loader does, without the game ([#712](https://github.com/happy-dwarf-team/anvil/issues/712)) ([5f49732](https://github.com/happy-dwarf-team/anvil/commit/5f497324bac50cbfbf5fa833307a205d86a90a36))
* **control:** writes carry the caller ([#699](https://github.com/happy-dwarf-team/anvil/issues/699)) ([d773965](https://github.com/happy-dwarf-team/anvil/commit/d7739652fda1e7ddb1fe0acec125a959bd530ee1))
* **core:** a player's choices are layers in the loader, anvil.control and both apps (ADR 0023) ([#770](https://github.com/happy-dwarf-team/anvil/issues/770)) ([a0249e6](https://github.com/happy-dwarf-team/anvil/commit/a0249e688426c0344ea400e1d156ab07679ccb28))
* **core:** an unknown game build says why and what fixes it ([#831](https://github.com/happy-dwarf-team/anvil/issues/831)) ([b33ae4b](https://github.com/happy-dwarf-team/anvil/commit/b33ae4b985869b05293d65bf30b99022cbd7d866))
* **core:** approvals by the team's list in the core and anvil.control ([#677](https://github.com/happy-dwarf-team/anvil/issues/677)) ([b0b6e53](https://github.com/happy-dwarf-team/anvil/commit/b0b6e5309a8e67c0fdbb874a76967972de9e5c8d))
* **core:** read a plugin's player file as layers (ADR 0023) ([#751](https://github.com/happy-dwarf-team/anvil/issues/751)) ([47c4225](https://github.com/happy-dwarf-team/anvil/commit/47c42253a34feefa9e1f510742a27e95d1b03699))
* **core:** read the team's list and compute source levels ([#672](https://github.com/happy-dwarf-team/anvil/issues/672)) ([531d6ee](https://github.com/happy-dwarf-team/anvil/commit/531d6ee46e0fe2d6218b170ab5c2b6ac6177fc3d))
* **core:** swap staged catalog plugins in at start, before the inventory ([#835](https://github.com/happy-dwarf-team/anvil/issues/835)) ([db643ed](https://github.com/happy-dwarf-team/anvil/commit/db643eddeb34cdcc93aef482f2cda201f10e6d8d))
* **core:** unsubscribe, a publish that neither allocates nor copies, and no events for suspended plugins ([#695](https://github.com/happy-dwarf-team/anvil/issues/695)) ([d83b40e](https://github.com/happy-dwarf-team/anvil/commit/d83b40e5833678d41d5238d9ca7d4eb6db19b387))
* **core:** write a plugin's player file in format 2 (ADR 0023) ([#758](https://github.com/happy-dwarf-team/anvil/issues/758)) ([a2ec26e](https://github.com/happy-dwarf-team/anvil/commit/a2ec26e10b1c05c8df6671b7a06ddb8b02b46eb2))
* **crash:** write the minidump from a helper process ([#710](https://github.com/happy-dwarf-team/anvil/issues/710)) ([b5e6651](https://github.com/happy-dwarf-team/anvil/commit/b5e6651330a3ce618229287c65fc14023999a41b))
* **gen:** split the C++ symbols into one header per symbol ([#882](https://github.com/happy-dwarf-team/anvil/issues/882)) ([fb49caf](https://github.com/happy-dwarf-team/anvil/commit/fb49caf51281636e4911a0bf7154acf5d1154989))
* **loader:** a hold in trust.toml keeps a harmful plugin from loading (ADR 0016 A2) ([#764](https://github.com/happy-dwarf-team/anvil/issues/764)) ([bba5f87](https://github.com/happy-dwarf-team/anvil/commit/bba5f879973926bc47f6c3021fa217b10fb0b838))
* **loader:** a start leaves a withdrawn Anvil for the version it keeps ([#891](https://github.com/happy-dwarf-team/anvil/issues/891)) ([c384143](https://github.com/happy-dwarf-team/anvil/commit/c3841434066551bec2668bc05746dacdc365d7bd))
* **loader:** version.dll loads anvil_core.dll from a version folder (ADR 0026 U1) ([#832](https://github.com/happy-dwarf-team/anvil/issues/832)) ([82a8ee9](https://github.com/happy-dwarf-team/anvil/commit/82a8ee914e04303566be21a7e1950c6ba111a363))
* **manager:** ANVIL_MANAGER_SETTINGS names the Manager's settings file for a test on a copy ([3804dac](https://github.com/happy-dwarf-team/anvil/commit/3804dacc6cf9994ae48f3cdc4dd5fb7bf0845d40))
* **manager:** approve from the team's list in Anvil Manager ([#681](https://github.com/happy-dwarf-team/anvil/issues/681)) ([8df8d48](https://github.com/happy-dwarf-team/anvil/commit/8df8d488f169c0023f77542dd3b76b064112a310))
* **manager:** colour the title bar by the window's activity and show running work in it ([#840](https://github.com/happy-dwarf-team/anvil/issues/840)) ([99beae9](https://github.com/happy-dwarf-team/anvil/commit/99beae9e91394da8fbcb7024029cbfd570ff418f))
* **manager:** fetch the team's list with the catalog ([#674](https://github.com/happy-dwarf-team/anvil/issues/674)) ([e165410](https://github.com/happy-dwarf-team/anvil/commit/e165410f759817705a8ab5fa680a0f04b13a91a5)), closes [#658](https://github.com/happy-dwarf-team/anvil/issues/658)
* **manager:** hold versions the team's list marks harmful and let the player load one anyway ([#789](https://github.com/happy-dwarf-team/anvil/issues/789)) ([245fbdd](https://github.com/happy-dwarf-team/anvil/commit/245fbddb20abb582b700dccbfd5cf2007f1715a3))
* **manager:** name the Manager's settings file with ANVIL_MANAGER_SETTINGS for a test on a copy ([#848](https://github.com/happy-dwarf-team/anvil/issues/848)) ([3804dac](https://github.com/happy-dwarf-team/anvil/commit/3804dacc6cf9994ae48f3cdc4dd5fb7bf0845d40))
* **manager:** offer the pinned Anvil release on Overview and share the updates choice with the game (ADR 0026 U3) ([#847](https://github.com/happy-dwarf-team/anvil/issues/847)) ([d4c47fe](https://github.com/happy-dwarf-team/anvil/commit/d4c47fe2e93a83a87ed118f42de31e0b811a8523))
* **manager:** refuse to install a catalog pin the team's list withdrew ([#679](https://github.com/happy-dwarf-team/anvil/issues/679)) ([403e58c](https://github.com/happy-dwarf-team/anvil/commit/403e58cfb976ddd8a79c95f23b4248f4ac07a4a1))
* **manager:** retry approvals, revocations, kept versions and removals as administrator ([#771](https://github.com/happy-dwarf-team/anvil/issues/771)) ([1f53840](https://github.com/happy-dwarf-team/anvil/commit/1f5384002e15fdda8b8765129c3c783ce8ab6c05))
* **manager:** rollback card, Try again and Go back to the kept version (ADR 0026 point 7) ([#850](https://github.com/happy-dwarf-team/anvil/issues/850)) ([9de5b70](https://github.com/happy-dwarf-team/anvil/commit/9de5b704dc0f9d358935b49bd1f055b309c2c129))
* **manager:** show the overview page in place of the Anvil page, with the sidebar's new order ([#841](https://github.com/happy-dwarf-team/anvil/issues/841)) ([15572c0](https://github.com/happy-dwarf-team/anvil/commit/15572c09f90781174b1befc1a4496387864f713c))
* **manager:** the update card on Overview updates Anvil step by step (Forge 2 step 4) ([#842](https://github.com/happy-dwarf-team/anvil/issues/842)) ([cd13b33](https://github.com/happy-dwarf-team/anvil/commit/cd13b336037d8af9fb9a1ba365126045c19827ff))
* **manager:** update itself from the Anvil pin (ADR 0026 point 14) ([#836](https://github.com/happy-dwarf-team/anvil/issues/836)) ([e62bfc8](https://github.com/happy-dwarf-team/anvil/commit/e62bfc834227d967548f56b4866364da8c672ff0))
* **overlay:** approve from the team's list in the game ([#682](https://github.com/happy-dwarf-team/anvil/issues/682)) ([d58af08](https://github.com/happy-dwarf-team/anvil/commit/d58af082c9966021b4e76f019501cc9e582fbf6a)), closes [#661](https://github.com/happy-dwarf-team/anvil/issues/661)
* **overlay:** ask how Anvil updates, offer Update now, and tell a rollback (ADR 0026 U3, U4) ([#846](https://github.com/happy-dwarf-team/anvil/issues/846)) ([c12a449](https://github.com/happy-dwarf-team/anvil/commit/c12a4490809db436964f68c99159dc01e2251ee8))
* **overlay:** Forge 2 notices: three at most, a bar for the time left, and a Notices tab ([f7ecaf6](https://github.com/happy-dwarf-team/anvil/commit/f7ecaf6bd081844c7a26ed15a56878b2e5580cd2))
* **overlay:** offer a catalog plugin's update in the game, staged for the next start ([#862](https://github.com/happy-dwarf-team/anvil/issues/862)) ([1d8ae87](https://github.com/happy-dwarf-team/anvil/commit/1d8ae872d1f39d1e4e9900a2813b11f3fedeceb3))
* **overlay:** one grouped notice of the plugins that need a look ([#678](https://github.com/happy-dwarf-team/anvil/issues/678)) ([ee0f467](https://github.com/happy-dwarf-team/anvil/commit/ee0f46768b8ea55173e0f24093fefbffcaf47764))
* **overlay:** panel events, headings, checkboxes and columns ([#724](https://github.com/happy-dwarf-team/anvil/issues/724)) ([4cb7740](https://github.com/happy-dwarf-team/anvil/commit/4cb7740a3d63c9ebf67beaf5253f4e8fc0eb6d83))
* **overlay:** point the safe-mode notice to the Manager's "Go back" ([#861](https://github.com/happy-dwarf-team/anvil/issues/861)) ([585f915](https://github.com/happy-dwarf-team/anvil/commit/585f9158cce0c6492e004befaaa6da0c1393daf2))
* **overlay:** show at most three notices, with a bar for the time left and a Notices tab (Forge 2 step 8) ([#844](https://github.com/happy-dwarf-team/anvil/issues/844)) ([f7ecaf6](https://github.com/happy-dwarf-team/anvil/commit/f7ecaf6bd081844c7a26ed15a56878b2e5580cd2))
* **overlay:** the Anvil badge in the game's in-game menu ([#829](https://github.com/happy-dwarf-team/anvil/issues/829)) ([bf47333](https://github.com/happy-dwarf-team/anvil/commit/bf47333679cb4972bd9b3993c8c8ca4b9ddef963))
* **overlay:** what's new after an update, once per version ([#833](https://github.com/happy-dwarf-team/anvil/issues/833)) ([a55cb12](https://github.com/happy-dwarf-team/anvil/commit/a55cb12f56df1566230fc8cf992b4e3b7b116634))
* **overlay:** write holds through anvil.control and tell the player when a hold stops a plugin ([#790](https://github.com/happy-dwarf-team/anvil/issues/790)) ([f712a44](https://github.com/happy-dwarf-team/anvil/commit/f712a44ccfb5666d280097cbca4a3cc06dbe92d0))
* **safe-mode:** decide safe starts from a start journal ([#706](https://github.com/happy-dwarf-team/anvil/issues/706)) ([df5a70d](https://github.com/happy-dwarf-team/anvil/commit/df5a70ddb94dcba05a886f1416123bef09895116))
* **sdk:** guarded service tables, module hosts in callbacks, typed Rust ids ([#713](https://github.com/happy-dwarf-team/anvil/issues/713)) ([72889a0](https://github.com/happy-dwarf-team/anvil/commit/72889a005d71d91c715ab88e2ecd0ca069d56751))
* switch between Anvil and EU4 Harmony in one game folder ([#896](https://github.com/happy-dwarf-team/anvil/issues/896)) ([e037c75](https://github.com/happy-dwarf-team/anvil/commit/e037c7585215b95d12727842eda21b90cd3c5a68))
* **ui:** draw the Manager and the overlay in Forge 2's colours, type and components ([#839](https://github.com/happy-dwarf-team/anvil/issues/839)) ([a9dfe06](https://github.com/happy-dwarf-team/anvil/commit/a9dfe062a980b1e16fd9be2a15633c6c62f16b49))
* **ui:** origin card, danger button and the Needs a look strip ([#669](https://github.com/happy-dwarf-team/anvil/issues/669)) ([6880f87](https://github.com/happy-dwarf-team/anvil/commit/6880f878ef722bc7393d3f5573ae20fdf5a6b15c))
* **update:** anvil_update library for ADR 0026 updates ([#834](https://github.com/happy-dwarf-team/anvil/issues/834)) ([1591e6e](https://github.com/happy-dwarf-team/anvil/commit/1591e6efc20d87f85d1463c2c35567ebcbe4eb2f))
* **update:** automatic updates stage a signed Anvil pin without a click (ADR 0026 U5) ([#878](https://github.com/happy-dwarf-team/anvil/issues/878)) ([0d5928e](https://github.com/happy-dwarf-team/anvil/commit/0d5928ef4932a2aafaf320714b350665e96f4326))
* **update:** pace the test source's downloads with ANVIL_UPDATE_TEST_PACE_MS ([#851](https://github.com/happy-dwarf-team/anvil/issues/851)) ([533e522](https://github.com/happy-dwarf-team/anvil/commit/533e522d621a327f48b3a876f39848b1d5eabd33))
* **update:** stage a catalog plugin's update for the next start (ADR 0026 point 10) ([#860](https://github.com/happy-dwarf-team/anvil/issues/860)) ([81230a6](https://github.com/happy-dwarf-team/anvil/commit/81230a6e8ad38f77f93b1b1e1975e655b0fccdbe))
* warn about withdrawn and harmful plugins on the Plugins page ([#675](https://github.com/happy-dwarf-team/anvil/issues/675)) ([1268370](https://github.com/happy-dwarf-team/anvil/commit/1268370647b300d52ae81ab7fa5a25401009ba4e))


### Bug Fixes

* **anvil-game:** explore STOP posts the game's stop-mission command ([#798](https://github.com/happy-dwarf-team/anvil/issues/798)) ([3533f1a](https://github.com/happy-dwarf-team/anvil/commit/3533f1aca61a0d1c97c2503a1e1039448dca6d0a))
* **anvil-game:** give a sized struct back with the size that was written ([#739](https://github.com/happy-dwarf-team/anvil/issues/739)) ([111060d](https://github.com/happy-dwarf-team/anvil/commit/111060df50fd0430b55a08080112dfbc72f2604e))
* **anvil-game:** let a fault in a call that changes the game reach the crash report ([#744](https://github.com/happy-dwarf-team/anvil/issues/744)) ([32d3eca](https://github.com/happy-dwarf-team/anvil/commit/32d3eca7544d29f73e3421d0ad54b3f1db1fcf86))
* **anvil-game:** look a unit or a war up without reading its whole list ([#741](https://github.com/happy-dwarf-team/anvil/issues/741)) ([6d75be6](https://github.com/happy-dwarf-team/anvil/commit/6d75be662a2cf7c6cdaad92c57b8ea9e6e619caf))
* **anvil-map:** load only where the map mode enum has the 85 modes it lends from ([#733](https://github.com/happy-dwarf-team/anvil/issues/733)) ([b55c77a](https://github.com/happy-dwarf-team/anvil/commit/b55c77a8e91397ac4f6f098f97f9d720674ad9a9))
* **anvil-script:** copy a vtable only when the slots it replaces are the known functions ([#734](https://github.com/happy-dwarf-team/anvil/issues/734)) ([3d5d0c9](https://github.com/happy-dwarf-team/anvil/commit/3d5d0c9886ba99620b42f5088890033809e356b2))
* **anvil-script:** keep the Day end and has_dlc when the effect vtable is unknown ([#688](https://github.com/happy-dwarf-team/anvil/issues/688)) ([1c317c1](https://github.com/happy-dwarf-team/anvil/commit/1c317c1eec9d8690919b9bdc84ba12119c6bbffe))
* **build:** the release's zip holds the files Anvil Manager installs, and no others ([#894](https://github.com/happy-dwarf-team/anvil/issues/894)) ([e579572](https://github.com/happy-dwarf-team/anvil/commit/e579572a1b86a457419bc66e094f4585597f9391))
* **build:** write the version manifest for a relative install prefix ([#849](https://github.com/happy-dwarf-team/anvil/issues/849)) ([dda1288](https://github.com/happy-dwarf-team/anvil/commit/dda1288e14fc952aeedbd9852b85694443084754))
* **control:** a refused setting change leaves the profile alone ([#683](https://github.com/happy-dwarf-team/anvil/issues/683)) ([90ca917](https://github.com/happy-dwarf-team/anvil/commit/90ca917140fc32cbe17e0f9f0cefe1ff646844c2))
* **control:** find a plugin id written with escapes in anvil.toml ([#698](https://github.com/happy-dwarf-team/anvil/issues/698)) ([7b2ee7b](https://github.com/happy-dwarf-team/anvil/commit/7b2ee7bab796f078787f580aad862e31c3f290a3))
* **control:** make the multiplayer code cover the bytes that load and Anvil's version ([#725](https://github.com/happy-dwarf-team/anvil/issues/725)) ([cbd76ba](https://github.com/happy-dwarf-team/anvil/commit/cbd76ba225c8a17d6d47661a3628a334c177e646))
* **core:** a call stub its site could not use serves the next site in reach ([#784](https://github.com/happy-dwarf-team/anvil/issues/784)) ([e80c1ff](https://github.com/happy-dwarf-team/anvil/commit/e80c1ff42188ca68a1c1ceb85bb261b6bdf52e6f))
* **core:** a call that ends a hook's stolen bytes returns into the game's code ([#775](https://github.com/happy-dwarf-team/anvil/issues/775)) ([5718dfe](https://github.com/happy-dwarf-team/anvil/commit/5718dfe925b2aa972ca1581e480b5793fd2b519f))
* **core:** a hook switched on again no longer sends threads back from its trampoline ([#687](https://github.com/happy-dwarf-team/anvil/issues/687)) ([0fc1914](https://github.com/happy-dwarf-team/anvil/commit/0fc1914664c73fb3168ea235b187a211731114c6))
* **core:** a plugin name with DEL no longer makes its player file unreadable ([#826](https://github.com/happy-dwarf-team/anvil/issues/826)) ([ff10d2b](https://github.com/happy-dwarf-team/anvil/commit/ff10d2b6a43689a81abec770bc95d9d943d3987d))
* **core:** bind a plugin's DLL to the symbols.toml it was built from ([#692](https://github.com/happy-dwarf-team/anvil/issues/692)) ([003439c](https://github.com/happy-dwarf-team/anvil/commit/003439cb21ff4fcac52e0fa4cd463359110846ef))
* **core:** keep a player's choices in effect when a plugin's profile selector is new; departs from [#776](https://github.com/happy-dwarf-team/anvil/issues/776) in one condition ([#781](https://github.com/happy-dwarf-team/anvil/issues/781)) ([9bd9a7d](https://github.com/happy-dwarf-team/anvil/commit/9bd9a7d95406725c052d5b490ba1df4006352eba))
* **core:** keep the pins of a plugin with a selector when its player file is not read ([#825](https://github.com/happy-dwarf-team/anvil/issues/825)) ([1283084](https://github.com/happy-dwarf-team/anvil/commit/12830845b1b12ac68c54147b2b5db0f6a062d735))
* **core:** make every run-time change one transaction with the other threads stopped ([#711](https://github.com/happy-dwarf-team/anvil/issues/711)) ([93875fa](https://github.com/happy-dwarf-team/anvil/commit/93875fa4abafe3772b823132179919f7b69984d2))
* **core:** one rule set for a hook's stolen instructions, and hooks that stay out over changed bytes ([#718](https://github.com/happy-dwarf-team/anvil/issues/718)) ([dbf57ad](https://github.com/happy-dwarf-team/anvil/commit/dbf57ad4b6cc7e4633b8ac475fa03b36d5857932))
* **core:** reserve the plugin id anvil and keep standard ids from mods ([#702](https://github.com/happy-dwarf-team/anvil/issues/702)) ([39d417e](https://github.com/happy-dwarf-team/anvil/commit/39d417e6a465d461e28eb18b0640f03c1628183b))
* **core:** retention keeps a staged version and leaves a folder another writer holds ([#863](https://github.com/happy-dwarf-team/anvil/issues/863)) ([5ffcf02](https://github.com/happy-dwarf-team/anvil/commit/5ffcf023bdd21bd645888d6301012cca1543d2a3))
* **core:** retry an atomic replace while a reader has the file open ([#783](https://github.com/happy-dwarf-team/anvil/issues/783)) ([6bcc7ce](https://github.com/happy-dwarf-team/anvil/commit/6bcc7ce3d8f41e22f191cc02659b2c31d4bf55c6))
* **core:** say to update Anvil when a newer Anvil's settings file refuses a change ([4cd9bea](https://github.com/happy-dwarf-team/anvil/commit/4cd9beab1f511d20c9f7afe88c5320d163167342))
* **core:** say to update Anvil when a newer settings file refuses a change ([#886](https://github.com/happy-dwarf-team/anvil/issues/886)) ([4cd9bea](https://github.com/happy-dwarf-team/anvil/commit/4cd9beab1f511d20c9f7afe88c5320d163167342))
* **core:** the crash walk passes a call stub, the scan knows a hooked call ([#786](https://github.com/happy-dwarf-team/anvil/issues/786)) ([37e4654](https://github.com/happy-dwarf-team/anvil/commit/37e465452395a18c2a7699bf87cf4854f2ec9cc0))
* **core:** the plugin swap at start leaves out a held or not newer staged update ([#875](https://github.com/happy-dwarf-team/anvil/issues/875)) ([e1238df](https://github.com/happy-dwarf-team/anvil/commit/e1238dfad63167c5306bd473ad5fa9b81f3dcc9b))
* **core:** two games of one folder keep each other's start journal lines ([#824](https://github.com/happy-dwarf-team/anvil/issues/824)) ([f1dc565](https://github.com/happy-dwarf-team/anvil/commit/f1dc5654c6a0cc5975a31ce97be17a03b499a435))
* **crash:** a plugin only scanned frames name is possibly on the stack ([#691](https://github.com/happy-dwarf-team/anvil/issues/691)) ([b39b742](https://github.com/happy-dwarf-team/anvil/commit/b39b742152baf2d5b3528551c42da1cfc9f23af8))
* **crash:** keep the last exceptions, report later crashes, skip crashes at exit ([#704](https://github.com/happy-dwarf-team/anvil/issues/704)) ([16e9ea8](https://github.com/happy-dwarf-team/anvil/commit/16e9ea8abac19224dd1539cc0b50618ee18100eb))
* **crash:** write the minidump again without the extended CPU state when the writer fails on it ([#788](https://github.com/happy-dwarf-team/anvil/issues/788)) ([b6f80c2](https://github.com/happy-dwarf-team/anvil/commit/b6f80c2fe1e488f2b2d9982f8d17ca861b814c87))
* harden hooks beside other hookers, and the overlay's input, languages and fonts ([#887](https://github.com/happy-dwarf-team/anvil/issues/887)) ([21b620b](https://github.com/happy-dwarf-team/anvil/commit/21b620b82f42f0567eb7bf33c6cfae61d65ede8d))
* **i18n:** make the CJK fonts cover every text of Anvil and its standard plugins ([#792](https://github.com/happy-dwarf-team/anvil/issues/792)) ([850f7e6](https://github.com/happy-dwarf-team/anvil/commit/850f7e6a3c56f527503a8cafda4b692dd009d6fa))
* **manager:** approve from the team's list only into an Anvil that reads it, and write nothing beside a list approval ([#816](https://github.com/happy-dwarf-team/anvil/issues/816)) ([54d8f68](https://github.com/happy-dwarf-team/anvil/commit/54d8f68e1cbf92787782c824aa8ec1bd3bc6e428))
* **manager:** ask one folder write gate at every click, also before saving settings ([#800](https://github.com/happy-dwarf-team/anvil/issues/800)) ([c7fdae0](https://github.com/happy-dwarf-team/anvil/commit/c7fdae0859759caef1d484e0333fe30ba5ace4de))
* **manager:** do not save a player's settings over a file saved since it was read ([#705](https://github.com/happy-dwarf-team/anvil/issues/705)) ([90f2453](https://github.com/happy-dwarf-team/anvil/commit/90f245316bacec7808921e357ddc19f0b238ed51))
* **manager:** hand Play's steam:// link to Linux under Proton ([#567](https://github.com/happy-dwarf-team/anvil/issues/567)) ([2b939a0](https://github.com/happy-dwarf-team/anvil/commit/2b939a0fc33431d1f13501542710ad95566c85ff)), closes [#494](https://github.com/happy-dwarf-team/anvil/issues/494)
* **manager:** hold the elevated step's folders in place, and keep a reinstalled Manager at restart ([47c1a0d](https://github.com/happy-dwarf-team/anvil/commit/47c1a0dbe82b9efed5ead536aab3900a6a47c71c))
* **manager:** hold the elevated step's folders, and keep a Manager installed before the restart ([#889](https://github.com/happy-dwarf-team/anvil/issues/889)) ([47c1a0d](https://github.com/happy-dwarf-team/anvil/commit/47c1a0dbe82b9efed5ead536aab3900a6a47c71c))
* **manager:** run only the refused step as administrator ([#729](https://github.com/happy-dwarf-team/anvil/issues/729)) ([7dab7db](https://github.com/happy-dwarf-team/anvil/commit/7dab7db5966cf34f58266f20e131937f67c227f4))
* **manager:** wait for the crash helper process before giving up on a file in use ([#738](https://github.com/happy-dwarf-team/anvil/issues/738)) ([2326e43](https://github.com/happy-dwarf-team/anvil/commit/2326e43dd8225b6fb04ea572aab03680234df491))
* **manifest:** report the anvil requirement before the schema ([#686](https://github.com/happy-dwarf-team/anvil/issues/686)) ([90129b0](https://github.com/happy-dwarf-team/anvil/commit/90129b034b29550d25c1eb27d4c22e7d79d1ff2b))
* **overlay:** check every local plugin the team's list names ([#813](https://github.com/happy-dwarf-team/anvil/issues/813)) ([9c8202a](https://github.com/happy-dwarf-team/anvil/commit/9c8202aae944ce8a3eb162031d44e9ddbfd300b0))
* **overlay:** fit a column to its header's text ([#799](https://github.com/happy-dwarf-team/anvil/issues/799)) ([e49b33c](https://github.com/happy-dwarf-team/anvil/commit/e49b33c7ef1d98d5974eb48707bed8ad3568ba3b))
* **overlay:** keep the notice time bar inside the rounded corners ([#872](https://github.com/happy-dwarf-team/anvil/issues/872)) ([1d75054](https://github.com/happy-dwarf-team/anvil/commit/1d750540d4689c365cca8b67a6004c6466e5ad53))
* **overlay:** let raw input releases reach the game ([#693](https://github.com/happy-dwarf-team/anvil/issues/693)) ([8731740](https://github.com/happy-dwarf-team/anvil/commit/87317402b18ff9614f347399d262d93ef9fae0b8))
* **overlay:** load Windows' CJK fonts for warnings and notices too ([#812](https://github.com/happy-dwarf-team/anvil/issues/812)) ([251aca1](https://github.com/happy-dwarf-team/anvil/commit/251aca134157b1e9b750dfc62f9a48f4830a3d39))
* **overlay:** open the panel inside the game window ([#843](https://github.com/happy-dwarf-team/anvil/issues/843)) ([b618f79](https://github.com/happy-dwarf-team/anvil/commit/b618f79fdd1fca3818f61ccffb3df229bebd032a))
* **overlay:** show a local plugin's description and authors ([#765](https://github.com/happy-dwarf-team/anvil/issues/765)) ([472acb1](https://github.com/happy-dwarf-team/anvil/commit/472acb16d1cdc5a170f005976b77a4fd3f6b41fc))
* **overlay:** show start notices at once and count their time while seen ([#689](https://github.com/happy-dwarf-team/anvil/issues/689)) ([243a66e](https://github.com/happy-dwarf-team/anvil/commit/243a66e7c779328a1ca564b84aa1b63f2da7b9fc))
* **overlay:** the safe start notice says failed starts and names the plugins left out ([#737](https://github.com/happy-dwarf-team/anvil/issues/737)) ([37ee86b](https://github.com/happy-dwarf-team/anvil/commit/37ee86bba0bdc30279db110314fa29bc86c48084))
* **overlay:** warn when a mod presents itself as a listed plugin ([#753](https://github.com/happy-dwarf-team/anvil/issues/753)) ([0cbab66](https://github.com/happy-dwarf-team/anvil/commit/0cbab66ad09498e18d7f397db11ecc35ee8b4b96))
* **overlay:** what's new shows after an update from an Anvil before 1.29 ([#895](https://github.com/happy-dwarf-team/anvil/issues/895)) ([6df87c7](https://github.com/happy-dwarf-team/anvil/commit/6df87c74c9748df826beb91e96b9c8a1a40db78d))
* **safe-mode:** a crash after a game ran is no failed start, and journal writes wait for a reader ([#815](https://github.com/happy-dwarf-team/anvil/issues/815)) ([77f7a56](https://github.com/happy-dwarf-team/anvil/commit/77f7a56eb73d1137b9345bee23b32a82a0ddf9e0))
* **safe-mode:** count a game ended before the main menu as a failed start, unless Windows ended it ([#796](https://github.com/happy-dwarf-team/anvil/issues/796)) ([e3acf38](https://github.com/happy-dwarf-team/anvil/commit/e3acf382117b2c2c9510b6ef6b1112a4555b3d5d))
* **safe-mode:** the safe start notice names what counts, and the Manager says when the game cannot write ([#893](https://github.com/happy-dwarf-team/anvil/issues/893)) ([be5ab53](https://github.com/happy-dwarf-team/anvil/commit/be5ab53bcaa1f034f6bb73994e6ffd3db0bd3012))
* **settings:** never save over an unreadable player's file, and keep unknown names ([#694](https://github.com/happy-dwarf-team/anvil/issues/694)) ([368c69b](https://github.com/happy-dwarf-team/anvil/commit/368c69b8e014c39d9c5201996cd37742f5554477))
* **settings:** warn about unknown anvil.toml keys and values not understood ([#690](https://github.com/happy-dwarf-team/anvil/issues/690)) ([6b64653](https://github.com/happy-dwarf-team/anvil/commit/6b646536ddc3caa68153680f8a99651705b5f116))
* show the plugins' texts in the overlay's own language ([#814](https://github.com/happy-dwarf-team/anvil/issues/814)) ([b53d1c8](https://github.com/happy-dwarf-team/anvil/commit/b53d1c85503030f3f97ab7d110e4bf303a029606))
* suspend gameplay plugins from the multiplayer lobby on, also for a host alone ([#888](https://github.com/happy-dwarf-team/anvil/issues/888)) ([95a558e](https://github.com/happy-dwarf-team/anvil/commit/95a558e3587797a3a47d88ba59872d621779a7a4))
* **trust:** read a format number in trust.toml ([#696](https://github.com/happy-dwarf-team/anvil/issues/696)) ([f2798a5](https://github.com/happy-dwarf-team/anvil/commit/f2798a515de52d3d36ba218d93ec75be364f4cb6))
* **trust:** the team's list leaves trust.toml readable by Anvil 1.28, and five smaller points ([#819](https://github.com/happy-dwarf-team/anvil/issues/819)) ([a01dc4e](https://github.com/happy-dwarf-team/anvil/commit/a01dc4e266841d549d28b55d9ac72b339291577c))
* **trust:** the team's list leaves trust.toml readable by Anvil 1.28, and five smaller points ([#892](https://github.com/happy-dwarf-team/anvil/issues/892)) ([a01dc4e](https://github.com/happy-dwarf-team/anvil/commit/a01dc4e266841d549d28b55d9ac72b339291577c))
* **ui:** a warning's lines start under its buttons ([#801](https://github.com/happy-dwarf-team/anvil/issues/801)) ([e12c8c6](https://github.com/happy-dwarf-team/anvil/commit/e12c8c673d17cc742fc430f21840f75e70e5e357))
* **ui:** say in the team's list opt-in which versions the team read ([#823](https://github.com/happy-dwarf-team/anvil/issues/823)) ([0f32878](https://github.com/happy-dwarf-team/anvil/commit/0f328781abc7c69982f02379ed13f9e053ae798d))
* **ui:** show a plugin's declaration as its own claim outside the team's list ([#722](https://github.com/happy-dwarf-team/anvil/issues/722)) ([a54fb42](https://github.com/happy-dwarf-team/anvil/commit/a54fb42fc3d238095f0fc57268c3b1e0dc25e6d2))
* **ui:** word the player's own choices over a profile as Forge 2 does (ADR 0023) ([#780](https://github.com/happy-dwarf-team/anvil/issues/780)) ([28faace](https://github.com/happy-dwarf-team/anvil/commit/28faace4a20fe07439bf303b6f1edc50adcfea1b))
* **update:** a mode chosen while a check runs counts when it ends ([#870](https://github.com/happy-dwarf-team/anvil/issues/870)) ([2c1c466](https://github.com/happy-dwarf-team/anvil/commit/2c1c4662d66d917ce13fa82ee6eab595d689b5a2))
* **update:** a plugin swap writes its mark first and keeps one replaced copy ([#873](https://github.com/happy-dwarf-team/anvil/issues/873)) ([32d7281](https://github.com/happy-dwarf-team/anvil/commit/32d72811105cee829c80c768611ad5c0c7046f86))
* **update:** a setting change checks again without the player's gates; a second rollback is told ([#864](https://github.com/happy-dwarf-team/anvil/issues/864)) ([ce14b18](https://github.com/happy-dwarf-team/anvil/commit/ce14b18c6e299c06aa1e9a7946838bdf6205af8b)), closes [#854](https://github.com/happy-dwarf-team/anvil/issues/854) [#855](https://github.com/happy-dwarf-team/anvil/issues/855)
* **update:** findings of the 1.29 review (install switch, loader swap, Manager self-update) ([#853](https://github.com/happy-dwarf-team/anvil/issues/853)) ([ac9d87c](https://github.com/happy-dwarf-team/anvil/commit/ac9d87ce1a0939e6f0c544a8b06b3c89ac8f66b5))
* **update:** say where Anvil cannot go back on its own (admin-only folder) ([#877](https://github.com/happy-dwarf-team/anvil/issues/877)) ([a2fafab](https://github.com/happy-dwarf-team/anvil/commit/a2fafab4adc8acc497ff8cae6e06c593be10d89b))
* **update:** say where Anvil cannot go back on its own (an admin-only game folder) ([a2fafab](https://github.com/happy-dwarf-team/anvil/commit/a2fafab4adc8acc497ff8cae6e06c593be10d89b))


### Performance

* **anvil-game:** find a variable in its hash bucket, as the game does ([#697](https://github.com/happy-dwarf-team/anvil/issues/697)) ([57b3098](https://github.com/happy-dwarf-team/anvil/commit/57b3098c619e3b11229cd94256e2a31082adc48a))
* **anvil-map:** read the playset once and keep the evaluator between passes ([#723](https://github.com/happy-dwarf-team/anvil/issues/723)) ([a1a2ec2](https://github.com/happy-dwarf-team/anvil/commit/a1a2ec21dbe614907647913182c55391c182d39d))


### Build

* bump Dear ImGui to 1.93.1 ([#804](https://github.com/happy-dwarf-team/anvil/issues/804)) ([825ef65](https://github.com/happy-dwarf-team/anvil/commit/825ef6533868546f75752462b4e54a4a9968801a))
* bump miniz to 3.1.2 ([#805](https://github.com/happy-dwarf-team/anvil/issues/805)) ([0cdf363](https://github.com/happy-dwarf-team/anvil/commit/0cdf363a9ec52daa8baa5f918615464411cc4c31))
* bump toml++ to 3.5.1 ([#802](https://github.com/happy-dwarf-team/anvil/issues/802)) ([b2e0971](https://github.com/happy-dwarf-team/anvil/commit/b2e0971b83ea68c3edb827bd5a530f8235a9d0ce))
* bump Zydis to 4.1.1 ([#803](https://github.com/happy-dwarf-team/anvil/issues/803)) ([447a30c](https://github.com/happy-dwarf-team/anvil/commit/447a30c8a1211771d5f6b02135bc439e3b9844a4))
* pin the fetched dependencies to commits ([#684](https://github.com/happy-dwarf-team/anvil/issues/684)) ([1113f9f](https://github.com/happy-dwarf-team/anvil/commit/1113f9f6747b6b8bb9965041c212a9e0679b544b))
* stop patching SafetyHook's trap handler ([#747](https://github.com/happy-dwarf-team/anvil/issues/747)) ([b0c4a85](https://github.com/happy-dwarf-team/anvil/commit/b0c4a85faa1ddf325a30b5b4f31ccb61640abd54))

## [1.28.0](https://github.com/happy-dwarf-team/anvil/compare/v1.27.0...v1.28.0) (2026-12-01)


### Features

* Anvil's standard plugins and examples check the game's code by its digest (`sha256` and `size`) instead of a copy of its bytes; nothing changes for players ([#619](https://github.com/happy-dwarf-team/anvil/issues/619)) ([891b8c7](https://github.com/happy-dwarf-team/anvil/commit/891b8c7c398773ef05dbeb739055e7ec1f3af955))
* **api:** innermost function hooks ([#629](https://github.com/happy-dwarf-team/anvil/issues/629)) ([77404cf](https://github.com/happy-dwarf-team/anvil/commit/77404cf5b9706264d18f50c6f6725a52465edcad))
* **cli:** `anvil check <plugin> --exe <eu4.exe> --dump-bytes <file>` writes the bytes of each symbol that verified to a file of your own outside the plugin folder, for porting or writing a symbol; it holds the game's code, so keep it out of Git ([#616](https://github.com/happy-dwarf-team/anvil/issues/616)) ([255c2bf](https://github.com/happy-dwarf-team/anvil/commit/255c2bf67fa93388a0f1d470491c1d4c0adb6c2d))
* **core:** allow up to 128 modules in one plugin.toml ([#634](https://github.com/happy-dwarf-team/anvil/issues/634)) ([9e3bcbf](https://github.com/happy-dwarf-team/anvil/commit/9e3bcbf9a69847bbe938f162e973f08c9590f1ef))
* **core:** settings profiles that follow the mod set ([#633](https://github.com/happy-dwarf-team/anvil/issues/633)) ([faa5dd4](https://github.com/happy-dwarf-team/anvil/commit/faa5dd4ebf56c9e12eedac7e601c3c6d5d3be458))
* **sdk:** Rust plugins: `anvil-sdk` 0.4.1 names every mission `world::Mission` can read, such as `PATROL`, `BLOCKADE` and `EXPLORE_LAND` ([#622](https://github.com/happy-dwarf-team/anvil/issues/622)) ([64dec0e](https://github.com/happy-dwarf-team/anvil/commit/64dec0ee91504abaa2efe3aa39541229e479016f))


### Bug Fixes

* **cli:** anvil check --dump-bytes no longer writes over an existing file that is not an earlier dump (it could replace eu4.exe itself), refuses a link inside the plugin folder, says when Anvil does not know the exe's build, and the text report says when nothing was written ([ad523e7](https://github.com/happy-dwarf-team/anvil/commit/ad523e789f3cba40c595419c45f8f0e6176ff508))
* **core:** log a change refused on an absent symbol at info, with that reason ([#628](https://github.com/happy-dwarf-team/anvil/issues/628)) ([b2bad24](https://github.com/happy-dwarf-team/anvil/commit/b2bad243e49f806bb0542f0923fee05c5673960a)), closes [#627](https://github.com/happy-dwarf-team/anvil/issues/627)
* **sdk:** the SDK archive ships `tools/symbols-to-digest.py`, which turns the `bytes` of a `symbols.toml` into `sha256`, `size` and `any` before a commit ([#621](https://github.com/happy-dwarf-team/anvil/issues/621)) ([0d48500](https://github.com/happy-dwarf-team/anvil/commit/0d4850053fde1799739eb241b6b5fefe2d32b307))
* **sdk:** tools/symbols-to-digest.py also rewrites bytes written in single quotes ('…' and '''…'''), and when it cannot rewrite a bytes it now changes nothing and stops with an error naming the symbol, instead of leaving game bytes in the file ([1da3137](https://github.com/happy-dwarf-team/anvil/commit/1da3137f28bc9cb61f30c4e38a6e4cd7c608d225))

## [1.27.0](https://github.com/happy-dwarf-team/anvil/compare/v1.26.0...v1.27.0) (2026-11-24)


### Features

* **Map mode files:** rules can read a province's local autonomy, devastation and trade power (`value = local_autonomy`, `devastation` or `trade_power` with `at_least`, `below` or a colour scale), and `state = yes` / `no` tells states from territories. ([#599](https://github.com/happy-dwarf-team/anvil/pull/599))
* **Plugins:** `anvil-game.world` gives the same four province values to plugins. Rust plugins need `anvil-sdk` 0.4.0, whose `world::Province` has four new fields: code that builds a `Province` itself must set them. ([#599](https://github.com/happy-dwarf-team/anvil/pull/599), [#601](https://github.com/happy-dwarf-team/anvil/pull/601))
* **Anvil Manager:** the plugin catalog offers Bellows 2.2.0 and Hamweard 1.7.1. ([#597](https://github.com/happy-dwarf-team/anvil/pull/597), [#614](https://github.com/happy-dwarf-team/anvil/pull/614))


### Bug Fixes

* **Map mode files:** a mod whose `.mod` file was saved in an encoding other than UTF-8 no longer stops every other mod's map modes from loading, and a file full of mistakes logs 20 lines and a count instead of one line per mistake. ([#602](https://github.com/happy-dwarf-team/anvil/pull/602))
* **Map mode files:** a mod's `.mod` file is read the way Anvil reads it for plugins, so a mod whose plugins load also gets its map modes: `path` without quotes or with a comment after it, and a `#` or `path =` inside a quoted name, no longer hide the mod's files. ([#602](https://github.com/happy-dwarf-team/anvil/pull/602), [#605](https://github.com/happy-dwarf-team/anvil/pull/605), [#608](https://github.com/happy-dwarf-team/anvil/pull/608))
* **Map mode files:** a mod listed in `dlc_load.json` with JSON escapes (`\/`, `é`) or with a `]` in its file name no longer loses its map modes while its plugins load. ([#612](https://github.com/happy-dwarf-team/anvil/pull/612))
* **Map mode files:** a quoted text wrapped over two lines (a long `description`) or left without its closing quote no longer makes the modes after it disappear; the log names the line of the mistake. ([#609](https://github.com/happy-dwarf-team/anvil/pull/609), [#610](https://github.com/happy-dwarf-team/anvil/pull/610))
* **Map mode files:** with an older anvil-game (a hand-mixed install), rules it cannot answer (`hre`, `city`, `coastal`, `state`, `subject`) no longer colour every province as "no"; they colour none. ([#607](https://github.com/happy-dwarf-team/anvil/pull/607))
* **Crash reports:** the hint about an idea count past its group (anvil#426) shows only when the crash went through the game's idea loop, not when an old copy of its address was left on the stack. ([#604](https://github.com/happy-dwarf-team/anvil/pull/604), [#606](https://github.com/happy-dwarf-team/anvil/pull/606))

## [1.26.0](https://github.com/happy-dwarf-team/anvil/compare/v1.25.0...v1.26.0) (2026-11-22)


### Features

* **anvil-game:** crash reports name an unchecked province ID and an idea count past its group ([#569](https://github.com/happy-dwarf-team/anvil/issues/569)) ([18d600a](https://github.com/happy-dwarf-team/anvil/commit/18d600a286bf0d6feacdf416d65c557baab03adc)), closes [#426](https://github.com/happy-dwarf-team/anvil/issues/426)
* **anvil-map:** a legend for map modes, and map modes from mod files; Rust plugins get them in anvil-sdk 0.3.0, which breaks code that matches every panel::Row kind or builds a world::Province itself ([#592](https://github.com/happy-dwarf-team/anvil/issues/592), [#594](https://github.com/happy-dwarf-team/anvil/issues/594)) ([e4944e2](https://github.com/happy-dwarf-team/anvil/commit/e4944e231174b96449860fbe8c1194472478bbed))
* **anvil-map:** area, region, superregion and continent rules, with the province's place keys in anvil-game.world ([#590](https://github.com/happy-dwarf-team/anvil/issues/590)) ([7658668](https://github.com/happy-dwarf-team/anvil/commit/7658668c01c583a51a47633754ee4be840f9be16))
* **anvil-map:** capital = yes and no rules in map mode files ([#591](https://github.com/happy-dwarf-team/anvil/issues/591)) ([7c4a2a2](https://github.com/happy-dwarf-team/anvil/commit/7c4a2a269a727c2d02d72058403220c42ee592bb))
* **anvil-map:** coastal = yes and no rules in map mode files ([#594](https://github.com/happy-dwarf-team/anvil/issues/594)) ([ee8ca52](https://github.com/happy-dwarf-team/anvil/commit/ee8ca5251a2450e91a590a2b460ff3c1bd9e1964))
* **anvil-map:** controlled_by, core = TAG and subject_of rules in map mode files ([#586](https://github.com/happy-dwarf-team/anvil/issues/586)) ([7dd8614](https://github.com/happy-dwarf-team/anvil/commit/7dd8614c77c19178fd6423fcb4c9a074ec7c8084))
* **anvil-map:** hre, city and trade_node rules in map mode files ([#592](https://github.com/happy-dwarf-team/anvil/issues/592)) ([cb8325d](https://github.com/happy-dwarf-team/anvil/commit/cb8325da7f6be4037828a1080c00d444858b02d2))
* **anvil-map:** map mode files read the owner and the game's own values, and colour scales ([#581](https://github.com/happy-dwarf-team/anvil/issues/581)) ([a17b3ed](https://github.com/happy-dwarf-team/anvil/commit/a17b3eddf45f7362b347e7173fce43e8cf621da7))
* **anvil-map:** owned_by, core, occupied and subject rules in map mode files ([#584](https://github.com/happy-dwarf-team/anvil/issues/584)) ([a337f90](https://github.com/happy-dwarf-team/anvil/commit/a337f90c2c13798fbdca1a2cbddb0e13981f6cc3))
* **anvil-map:** read map mode files again after an edit, without a restart ([#582](https://github.com/happy-dwarf-team/anvil/issues/582)) ([2fcc0dd](https://github.com/happy-dwarf-team/anvil/commit/2fcc0dd02640a3a9804cad81577bd18c1b787047))
* **anvil-map:** religion_group and culture_group rules, with the group keys in anvil-game.world ([#588](https://github.com/happy-dwarf-team/anvil/issues/588)) ([a8be507](https://github.com/happy-dwarf-team/anvil/commit/a8be5073ee3b1fcd3668495d822715c9578009c3))
* **anvil-map:** religion, culture and trade_goods rules, with their keys in anvil-game.world ([#587](https://github.com/happy-dwarf-team/anvil/issues/587)) ([1f36f58](https://github.com/happy-dwarf-team/anvil/commit/1f36f58cb6b8df05f60a55a6a0de13cec9dfdf84))
* **manager:** say "Try again tomorrow" when a daily limit of the receiver refuses a report ([#566](https://github.com/happy-dwarf-team/anvil/issues/566)) ([11362fd](https://github.com/happy-dwarf-team/anvil/commit/11362fd46d5d56221819246c3d1e36b7f02dddb8))


### Bug Fixes

* **anvil-map:** a lexer fault outside any block no longer stops map mode files in a loop ([#595](https://github.com/happy-dwarf-team/anvil/issues/595)) ([66d02b0](https://github.com/happy-dwarf-team/anvil/commit/66d02b0803426c16ddfe2f7ce34fb67bb76977d8))
* **anvil-map:** start a plugin mode's tooltip lines on a line of their own after the game's ([#585](https://github.com/happy-dwarf-team/anvil/issues/585)) ([ac8f96c](https://github.com/happy-dwarf-team/anvil/commit/ac8f96c6ca3512f1410242fcd04ac2662d5edadb))
* **anvil-script:** answer has_dlc for plugins no while a save loads ([#575](https://github.com/happy-dwarf-team/anvil/issues/575)) ([e116ccd](https://github.com/happy-dwarf-team/anvil/commit/e116ccdc201c4261b26acd46245267b9412c70eb))
* **api:** a reused hook object gets its next before the change is enabled ([#555](https://github.com/happy-dwarf-team/anvil/issues/555)) ([b6c32eb](https://github.com/happy-dwarf-team/anvil/commit/b6c32eb94e50a08ccc1605ef505f491b3dbcd59d)), closes [#534](https://github.com/happy-dwarf-team/anvil/issues/534)
* **api:** an atomic accessor for the game's hash in the C++ SDK ([#560](https://github.com/happy-dwarf-team/anvil/issues/560)) ([c139f0d](https://github.com/happy-dwarf-team/anvil/commit/c139f0ddbe2b17bdfd5e0745486a0ec35cfcdf1f))
* catch only access violations in game calls, range-check the tooltip province, show an unsaved setting ([#557](https://github.com/happy-dwarf-team/anvil/issues/557)) ([a18523c](https://github.com/happy-dwarf-team/anvil/commit/a18523c33896535ba3c5e18bc27052ef4eefc856))
* **cli:** judge anvil check --game against the installed Anvil's version ([#552](https://github.com/happy-dwarf-team/anvil/issues/552)) ([73a0f27](https://github.com/happy-dwarf-team/anvil/commit/73a0f27c198b6c7804483ad3e3859666ee6709eb)), closes [#544](https://github.com/happy-dwarf-team/anvil/issues/544)
* **cli:** keep symbols.lock on an undeclared exe and hold table ids to the hash in port ([#558](https://github.com/happy-dwarf-team/anvil/issues/558)) ([01b16e0](https://github.com/happy-dwarf-team/anvil/commit/01b16e05be8298e0c954a7819f094b10e2f4bddc))
* **core:** a -userdir folder that does not exist yet means an empty playset ([#550](https://github.com/happy-dwarf-team/anvil/issues/550)) ([de72518](https://github.com/happy-dwarf-team/anvil/commit/de7251873e65bace7f5884648ab4c520a15d2fdf)), closes [#542](https://github.com/happy-dwarf-team/anvil/issues/542)
* **core:** a broken anvil.toml loads no plugin and keeps last-start.toml ([#547](https://github.com/happy-dwarf-team/anvil/issues/547)) ([3a02abd](https://github.com/happy-dwarf-team/anvil/commit/3a02abdd7dba12c3fa6cb0c34f0a5ef4cf3a3ed0)), closes [#537](https://github.com/happy-dwarf-team/anvil/issues/537)
* **core:** check a mod's plugin from the bytes its hash covered ([#574](https://github.com/happy-dwarf-team/anvil/issues/574)) ([5a8bd33](https://github.com/happy-dwarf-team/anvil/commit/5a8bd3356ef486ca7325ca0c57c183c4fa564238))
* **core:** hook and memory low findings of the 19.11 run (C5, Y2, Y4) ([#565](https://github.com/happy-dwarf-team/anvil/issues/565)) ([a91cb72](https://github.com/happy-dwarf-team/anvil/commit/a91cb72442a88e7ddaea43bef1ddff1e12bf1776)), closes [#545](https://github.com/happy-dwarf-team/anvil/issues/545)
* **core:** leave a plugin's crash note out of the report when it wrote nothing ([#573](https://github.com/happy-dwarf-team/anvil/issues/573)) ([d2797d9](https://github.com/happy-dwarf-team/anvil/commit/d2797d9078452f09df0faac12c95286f9d13060f))
* **core:** make a damaged approved copy again when its mod still has the approved files ([#553](https://github.com/happy-dwarf-team/anvil/issues/553)) ([68b9a65](https://github.com/happy-dwarf-team/anvil/commit/68b9a6507e93b7c7e0f9366655e71d378e9a748c)), closes [#543](https://github.com/happy-dwarf-team/anvil/issues/543)
* **core:** refuse hook sites a short branch or "??" bytes make unsafe ([#562](https://github.com/happy-dwarf-team/anvil/issues/562)) ([1eac519](https://github.com/happy-dwarf-team/anvil/commit/1eac51909391a08679e8679c264b2fa1428166e4)), closes [#535](https://github.com/happy-dwarf-team/anvil/issues/535) [#536](https://github.com/happy-dwarf-team/anvil/issues/536)
* **core:** shared setting variables, prerelease ranges and partial hashes ([#559](https://github.com/happy-dwarf-team/anvil/issues/559)) ([64c90d3](https://github.com/happy-dwarf-team/anvil/commit/64c90d37baac2b95511cfe6efff3b88009f5bda4))
* **game:** a new war at a reused address gives ENDED and STARTED ([#554](https://github.com/happy-dwarf-team/anvil/issues/554)) ([baef6d7](https://github.com/happy-dwarf-team/anvil/commit/baef6d71f7efa6fc9d545d2f7264d545d7936e3d)), closes [#538](https://github.com/happy-dwarf-team/anvil/issues/538)
* limit network requests with WinHTTP timeouts, a deadline and a stall limit ([#549](https://github.com/happy-dwarf-team/anvil/issues/549)) ([6541c37](https://github.com/happy-dwarf-team/anvil/commit/6541c379b896ba7004083cf7567df6af4f0b20c9)), closes [#540](https://github.com/happy-dwarf-team/anvil/issues/540)
* low findings in the manager and the crash history (MU3-MU8, T5) ([#561](https://github.com/happy-dwarf-team/anvil/issues/561)) ([4ffddb8](https://github.com/happy-dwarf-team/anvil/commit/4ffddb8dcc674d239364777f50c0cf828270d435))
* **manager:** finish an interrupted EU4DLL or Unicode Patch replace in its own backup ([#551](https://github.com/happy-dwarf-team/anvil/issues/551)) ([adfcd55](https://github.com/happy-dwarf-team/anvil/commit/adfcd5568b92d8b8d6b17c259c04eea4d5c239cf)), closes [#541](https://github.com/happy-dwarf-team/anvil/issues/541)
* **manager:** no benchmark series without random bytes for its id ([#556](https://github.com/happy-dwarf-team/anvil/issues/556)) ([7274b19](https://github.com/happy-dwarf-team/anvil/commit/7274b196c76d398cbd04341ffd101359c92f140b))
* **manager:** show the system error when the receiver's status cannot be read ([#570](https://github.com/happy-dwarf-team/anvil/issues/570)) ([6066303](https://github.com/happy-dwarf-team/anvil/commit/60663032550023de8f25156ef9a1600a48176d6a))
* **sdk:** a group's record of filled hooks belongs to its owner handle ([#563](https://github.com/happy-dwarf-team/anvil/issues/563)) ([93d0dcc](https://github.com/happy-dwarf-team/anvil/commit/93d0dcce4f479bac8ac35847624dda46a0c156cb)), closes [#533](https://github.com/happy-dwarf-team/anvil/issues/533)

## [1.25.0](https://github.com/happy-dwarf-team/anvil/compare/v1.24.0...v1.25.0) (2026-11-19)


### Features

* add anvil-model-reload, a modders' window that reloads saved model files in the running game ([#482](https://github.com/happy-dwarf-team/anvil/issues/482)) ([bdde30f](https://github.com/happy-dwarf-team/anvil/commit/bdde30ff965ac07a8447d7d2053a5edea1944f75)), closes [#470](https://github.com/happy-dwarf-team/anvil/issues/470)
* anvil-model-reload creates cities, ports and flags on the map again after reload assets ([#489](https://github.com/happy-dwarf-team/anvil/issues/489)) ([051723d](https://github.com/happy-dwarf-team/anvil/commit/051723d72d51586fea47807308e66463080a680a))
* anvil-model-reload creates envoys, trade goods and ambient objects again, and leaves out damaged files ([#501](https://github.com/happy-dwarf-team/anvil/issues/501)) ([92eae52](https://github.com/happy-dwarf-team/anvil/commit/92eae5270c93f7cbc8952b3ee118d7ec452b4180))
* anvil-model-reload creates the units on the map again after reload assets ([#485](https://github.com/happy-dwarf-team/anvil/issues/485)) ([881b5b8](https://github.com/happy-dwarf-team/anvil/commit/881b5b8701517531310978704c779b075de07533))
* **api:** add anvil-game.camera, the map camera's view and an arrow-key pan ([#447](https://github.com/happy-dwarf-team/anvil/issues/447)) ([ba8698f](https://github.com/happy-dwarf-team/anvil/commit/ba8698f3ec70ea1a0b906a9749d8b2e1f4b7c411))
* **api:** province triggered modifier keys in anvil-game.world ([#448](https://github.com/happy-dwarf-team/anvil/issues/448)) ([1cacfa3](https://github.com/happy-dwarf-team/anvil/commit/1cacfa3aabe96c89d4fce409277e0fda68bab0f2))
* **api:** the regions a fleet may explore in anvil-game.world ([#443](https://github.com/happy-dwarf-team/anvil/issues/443)) ([707eaea](https://github.com/happy-dwarf-team/anvil/commit/707eaea5555d2b111e0c39fab224094167e7d127))
* **api:** typed function symbols for anvil-sdk from anvil gen --lang rust-sdk, and a safe Host::hook_symbol ([#474](https://github.com/happy-dwarf-team/anvil/issues/474)) ([7e55796](https://github.com/happy-dwarf-team/anvil/commit/7e557962371694c13de3b6f9c1c5fd79688fea76))
* **core:** name the owners of script in crash reports ([#442](https://github.com/happy-dwarf-team/anvil/issues/442)) ([ae65c0d](https://github.com/happy-dwarf-team/anvil/commit/ae65c0d130f42951c2f0faf6fc900f3d71c1682c))


### Bug Fixes

* **anvil-game:** refuse a move to a province the map does not have ([#452](https://github.com/happy-dwarf-team/anvil/issues/452)) ([39d7637](https://github.com/happy-dwarf-team/anvil/commit/39d76375ebbfbc009165aea3f37195dd0148f463))
* **anvil-game:** refuse an unsized unit, reach the map without the view symbols, find duplicate flags in one pass ([#473](https://github.com/happy-dwarf-team/anvil/issues/473)) ([f5e4503](https://github.com/happy-dwarf-team/anvil/commit/f5e4503a89683eb34c63784c2564a599e2333d6d))
* **anvil-game:** the world and commands are closed while the old session ends, and non-ASCII flag and variable names round-trip ([#499](https://github.com/happy-dwarf-team/anvil/issues/499)) ([2d0e432](https://github.com/happy-dwarf-team/anvil/commit/2d0e432d672a7f742838123fd4f24a9d358a4799))
* **cli:** let port --out name a file in the current folder ([#523](https://github.com/happy-dwarf-team/anvil/issues/523)) ([9d2e43f](https://github.com/happy-dwarf-team/anvil/commit/9d2e43fb10e1d3f14f45bc5f9ee4e3aec590b8c9))
* **cli:** write files in one step, read a malformed build within its bytes, and refuse names C++ cannot hold ([#492](https://github.com/happy-dwarf-team/anvil/issues/492)) ([bab24d7](https://github.com/happy-dwarf-team/anvil/commit/bab24d7516274a49b517edc63b989c4341735d12))
* **core:** a bad pointer in a change request no longer leaves the registry locked ([#512](https://github.com/happy-dwarf-team/anvil/issues/512)) ([34f8e41](https://github.com/happy-dwarf-team/anvil/commit/34f8e418583f83d34d3aa183f1f8cd1fb656232a))
* **core:** a dependency cycle skips only its members ([#509](https://github.com/happy-dwarf-team/anvil/issues/509)) ([aae2941](https://github.com/happy-dwarf-team/anvil/commit/aae294163de3161ae277c31ce373a4163d8c2c10))
* **core:** a failed pointer swap leaves the plugin's previous cell as it was ([#495](https://github.com/happy-dwarf-team/anvil/issues/495)) ([e947988](https://github.com/happy-dwarf-team/anvil/commit/e94798846d5a9d2cdc8c381f6adc094f40d5b361))
* **core:** a file name that is not valid Unicode refuses its plugin, not the start ([#526](https://github.com/happy-dwarf-team/anvil/issues/526)) ([9d75175](https://github.com/happy-dwarf-team/anvil/commit/9d75175fb22613d6b2433999248872e6526d6e6a))
* **core:** a hook needs code even when an export declares no memory ([#528](https://github.com/happy-dwarf-team/anvil/issues/528)) ([f5e23dd](https://github.com/happy-dwarf-team/anvil/commit/f5e23dd1d36289a65a8a8a85a3529b5c287d42ec))
* **core:** a plugin whose detour only passed the call on is not "on the stack" of a crash ([#481](https://github.com/happy-dwarf-team/anvil/issues/481)) ([a34c5a1](https://github.com/happy-dwarf-team/anvil/commit/a34c5a1cc4b4906e7541182cfa0211c576250237))
* **core:** a removal that cannot restore the memory keeps the change ([#519](https://github.com/happy-dwarf-team/anvil/issues/519)) ([12393c6](https://github.com/happy-dwarf-team/anvil/commit/12393c67338b642d195f53f6636ba3c79dc654e3))
* **core:** free the plugin inventory's parsed symbols once the plugins have theirs ([#462](https://github.com/happy-dwarf-team/anvil/issues/462)) ([ce387bc](https://github.com/happy-dwarf-team/anvil/commit/ce387bc196933d6f80e9725cc887004fd57a0c77)), closes [#461](https://github.com/happy-dwarf-team/anvil/issues/461)
* **core:** keep a player's settings file that does not parse ([#514](https://github.com/happy-dwarf-team/anvil/issues/514)) ([32b2c10](https://github.com/happy-dwarf-team/anvil/commit/32b2c10ef625962d81dff0e5dae6c248e1b64ad6))
* **core:** keep crash reports for broken frame pointers and caught stack overflows ([#455](https://github.com/happy-dwarf-team/anvil/issues/455)) ([522e374](https://github.com/happy-dwarf-team/anvil/commit/522e3745de2de6b7fd859d290095273913d6d905))
* **core:** let no C++ exception leave the core's C API ([#460](https://github.com/happy-dwarf-team/anvil/issues/460)) ([24a600a](https://github.com/happy-dwarf-team/anvil/commit/24a600a6642a3d9957f03c709e0ca8c669abac95)), closes [#457](https://github.com/happy-dwarf-team/anvil/issues/457)
* **core:** read plugin file names as UTF-8 so one plugin cannot end the start-up ([#451](https://github.com/happy-dwarf-team/anvil/issues/451)) ([c13fd60](https://github.com/happy-dwarf-team/anvil/commit/c13fd6087b5dff401218bd91e2b7aaa13db621d8))
* **core:** refuse changes from a plugin whose load failed ([#454](https://github.com/happy-dwarf-team/anvil/issues/454)) ([ba9890d](https://github.com/happy-dwarf-team/anvil/commit/ba9890df556b45ddfc553ab903c73a4e8b257fa4))
* **core:** refuse hooks whose stolen bytes branch back into themselves ([#453](https://github.com/happy-dwarf-team/anvil/issues/453)) ([f377c7e](https://github.com/happy-dwarf-team/anvil/commit/f377c7e600338a79485619f71da5f0d7516b2ee6))
* **core:** restore each page's own protection after a write across pages ([#515](https://github.com/happy-dwarf-team/anvil/issues/515)) ([7a76c49](https://github.com/happy-dwarf-team/anvil/commit/7a76c49e518052e3b93d37a1e39cc76ad1c77ef8))
* **core:** send anvil.suspended and anvil.resumed after the gameplay policy's lock ([#513](https://github.com/happy-dwarf-team/anvil/issues/513)) ([27be6b7](https://github.com/happy-dwarf-team/anvil/commit/27be6b7f7946fd9080b2412af70621601e6b8130))
* **core:** version ranges below 1.0, partial bounds and an upper bound's prereleases ([#518](https://github.com/happy-dwarf-team/anvil/issues/518)) ([3617288](https://github.com/happy-dwarf-team/anvil/commit/3617288bf5a10c1f6f260c483eb36cbd8341c94d))
* **core:** write anvil.log as UTF-8 and read a cut-off crash report only within its bytes ([#471](https://github.com/happy-dwarf-team/anvil/issues/471)) ([e7736d9](https://github.com/happy-dwarf-team/anvil/commit/e7736d94faa7bf516ddd7c5b7637f736b39d57bf))
* **core:** write the crash report before the plugins' notes ([#445](https://github.com/happy-dwarf-team/anvil/issues/445)) ([3a23a86](https://github.com/happy-dwarf-team/anvil/commit/3a23a864ee40a7cdcd15cf8c3122f366323fd932))
* **core:** write the crash report while the process heap is locked ([#459](https://github.com/happy-dwarf-team/anvil/issues/459)) ([07be0b3](https://github.com/happy-dwarf-team/anvil/commit/07be0b3022fc2c22b9c27ed63414939b94cb14db))
* follow-ups to [#505](https://github.com/happy-dwarf-team/anvil/issues/505) and [#507](https://github.com/happy-dwarf-team/anvil/issues/507) from a second review ([#508](https://github.com/happy-dwarf-team/anvil/issues/508)) ([22640fd](https://github.com/happy-dwarf-team/anvil/commit/22640fd9bd1b117310253191bb8f00dadfd4653d))
* **game:** the world stays closed for the rest of a frame in which a save was loaded ([#511](https://github.com/happy-dwarf-team/anvil/issues/511)) ([197f163](https://github.com/happy-dwarf-team/anvil/commit/197f16399f5d7ac5d822ac0d6f9b301380135375))
* **inspector:** a name longer than a panel row takes no longer stops the window's refresh ([#490](https://github.com/happy-dwarf-team/anvil/issues/490)) ([8476913](https://github.com/happy-dwarf-team/anvil/commit/8476913c75f5637562b446681fae7888dcf990cc))
* **log-throttle:** a very long event target, file or game file no longer stops the error panel's refresh ([#487](https://github.com/happy-dwarf-team/anvil/issues/487)) ([b792f07](https://github.com/happy-dwarf-team/anvil/commit/b792f07018c684cc771882520a8a3bb1134e7785))
* **log-throttle:** reports go only into their own log, and the panel starts once the plugin is active ([#505](https://github.com/happy-dwarf-team/anvil/issues/505)) ([7cf21ea](https://github.com/happy-dwarf-team/anvil/commit/7cf21ea2295fbf65442f4b20c2e803d85d201000))
* **manager:** a crash report rotated out is no longer selected, a download ends unused after a folder change, a module's default from the entry that declares it ([#484](https://github.com/happy-dwarf-team/anvil/issues/484)) ([2819ee2](https://github.com/happy-dwarf-team/anvil/commit/2819ee2bac4cd68529282ea746a0a12a6404002d))
* **manager:** an eu4.exe that is exiting runs nowhere, so another game closing no longer makes this one read-only ([#480](https://github.com/happy-dwarf-team/anvil/issues/480)) ([121ac21](https://github.com/happy-dwarf-team/anvil/commit/121ac2165405f1aea944e2c71f7687abb932928c))
* **manager:** check the game at Revoke, and keep zips out of a benchmark series ([#525](https://github.com/happy-dwarf-team/anvil/issues/525)) ([e3b7f60](https://github.com/happy-dwarf-team/anvil/commit/e3b7f607b05a67d91e1059b728b1b1eb6ae3156c))
* **manager:** closing ends running transfers, so the process does not stay on without a window ([#491](https://github.com/happy-dwarf-team/anvil/issues/491)) ([acb63ee](https://github.com/happy-dwarf-team/anvil/commit/acb63ee53b348d2c69cc4a818ae305328c945271))
* **manager:** cut the receiver's message at a whole character ([#529](https://github.com/happy-dwarf-team/anvil/issues/529)) ([5e0097c](https://github.com/happy-dwarf-team/anvil/commit/5e0097c970c619530555c35e629cd4eb6ceda09d))
* **manager:** move back a plugin folder moved aside when the next move fails ([#521](https://github.com/happy-dwarf-team/anvil/issues/521)) ([edea82f](https://github.com/happy-dwarf-team/anvil/commit/edea82fde1d597b5bc4f0a25646cb77dc273fd8f))
* **manager:** no empty optional in the plan dialog, benchmark checks again before a series, no approval under a running game ([#483](https://github.com/happy-dwarf-team/anvil/issues/483)) ([d730146](https://github.com/happy-dwarf-team/anvil/commit/d73014654cda08d419dfb4e616c26ab55296138a))
* **manager:** remove a plugin folder in one move, and not while the game runs ([#522](https://github.com/happy-dwarf-team/anvil/issues/522)) ([6b1c077](https://github.com/happy-dwarf-team/anvil/commit/6b1c077f2840a6920e938da0ec3824f88aea5252))
* **manager:** Repair removes a junctioned plugin folder's link, not the files behind it, and keeps a file named in another case ([eeb18d9](https://github.com/happy-dwarf-team/anvil/commit/eeb18d980f2d462a597518ad277f7151789f16f6))
* **manager:** repair removes a junctioned plugin folder's link, not the files behind it, and keeps a file named in another case ([#500](https://github.com/happy-dwarf-team/anvil/issues/500)) ([eeb18d9](https://github.com/happy-dwarf-team/anvil/commit/eeb18d980f2d462a597518ad277f7151789f16f6))
* **overlay:** a key recording ends with the panel, a notice's Disable keeps its plugin id, Shift+Insert and Alt+F4 with a field focused ([#486](https://github.com/happy-dwarf-team/anvil/issues/486)) ([7733330](https://github.com/happy-dwarf-team/anvil/commit/7733330acbd7a313867b599b71202bb53bcea974))
* **overlay:** end a frame that an exception left half drawn, so no pushed style stays in force ([#478](https://github.com/happy-dwarf-team/anvil/issues/478)) ([f951be7](https://github.com/happy-dwarf-team/anvil/commit/f951be7c3e26d20b1fd4a562f4a8a743fa908a86))
* **overlay:** let go of ImGui's device before the game creates another ([#506](https://github.com/happy-dwarf-team/anvil/issues/506)) ([e331f72](https://github.com/happy-dwarf-team/anvil/commit/e331f723d20c3cc7809ab00dcbb848ba5f0161b7))
* **overlay:** no mouse capture, drag or hover left over after the overlay hides or the cursor leaves ([#488](https://github.com/happy-dwarf-team/anvil/issues/488)) ([28a4bbb](https://github.com/happy-dwarf-team/anvil/commit/28a4bbb33413da1ffb6bc869b291d3f6d1a86d79))
* **plugins:** let no exception leave the panels' clicks, anvil-script's C entries and two thread bodies ([#464](https://github.com/happy-dwarf-team/anvil/issues/464)) ([0570c51](https://github.com/happy-dwarf-team/anvil/commit/0570c511c7e8ffae3bd70a71c77df3c8b5a659cc))
* **plugins:** run each queued work item once, keep the tally's lists in step, log profiler paths as UTF-8 ([#463](https://github.com/happy-dwarf-team/anvil/issues/463)) ([02a8311](https://github.com/happy-dwarf-team/anvil/commit/02a831122b6f716cad7924a3d8e94267dd472677))
* **plugins:** start helper threads inside try ([#456](https://github.com/happy-dwarf-team/anvil/issues/456)) ([5414f1a](https://github.com/happy-dwarf-team/anvil/commit/5414f1af4228320ca4d1975b010f51fe6f3f2a70))
* **proxy:** look up the real version.dll exports without a static's init guard ([#477](https://github.com/happy-dwarf-team/anvil/issues/477)) ([5a833d1](https://github.com/happy-dwarf-team/anvil/commit/5a833d1ca1c47e862dabf056e9bb63616c3538c1))
* refuse a release link with dot segments or percent escapes ([#517](https://github.com/happy-dwarf-team/anvil/issues/517)) ([bec6880](https://github.com/happy-dwarf-team/anvil/commit/bec6880bb18a78ae30b9d5356ca8b48f24739787))
* refuse device names as plugin ids, and zip names that NTFS takes for one file ([#520](https://github.com/happy-dwarf-team/anvil/issues/520)) ([4ec1d81](https://github.com/happy-dwarf-team/anvil/commit/4ec1d819bffc74499dc207be59c1a96abde497e8))
* **script-profiler:** write the CSV to the game's own user folder, also with userdir.txt ([#502](https://github.com/happy-dwarf-team/anvil/issues/502)) ([064dfaf](https://github.com/happy-dwarf-team/anvil/commit/064dfafbd36e19289d3405c54ccd52e850791d7f))
* **script:** a plugin's effect or day-end callback that throws no longer ends the game ([#510](https://github.com/happy-dwarf-team/anvil/issues/510)) ([1299b7a](https://github.com/happy-dwarf-team/anvil/commit/1299b7ac12c47afe06c3427a293ffc6c221b3392))
* **sdk:** a C++ group whose changes are dropped frees the hooks it filled, so the profiler starts again after a refused Start ([#504](https://github.com/happy-dwarf-team/anvil/issues/504)) ([6e303a0](https://github.com/happy-dwarf-team/anvil/commit/6e303a063d7b7b56b44ff924cb51fb80fa6c54a2))
* **sdk:** a detour entered as soon as its first change is enabled has next ([#507](https://github.com/happy-dwarf-team/anvil/issues/507)) ([34e916a](https://github.com/happy-dwarf-team/anvil/commit/34e916a64a84f73941e5b562fac03c608784c9a8))
* **sdk:** a failed request on a reused C++ FunctionHook keeps next, and one request claims a hook at a time ([#497](https://github.com/happy-dwarf-team/anvil/issues/497)) ([e679736](https://github.com/happy-dwarf-team/anvil/commit/e6797360866d5f62e16ffbd5a371b9dfa75ec259))
* **sdk:** a failed request on a reused FunctionHook keeps next, and one request claims a hook at a time ([#479](https://github.com/happy-dwarf-team/anvil/issues/479)) ([7098c58](https://github.com/happy-dwarf-team/anvil/commit/7098c58d97b305644af2552beaaf439578a8414e))
* **sdk:** a Rust group whose changes are dropped frees the hooks it filled ([#503](https://github.com/happy-dwarf-team/anvil/issues/503)) ([2e66997](https://github.com/happy-dwarf-team/anvil/commit/2e669979ca38203d7b7407ed42051bdd555fdcf4))
* **sdk:** log a panic out of Host::group that no adapter catches ([#475](https://github.com/happy-dwarf-team/anvil/issues/475)) ([28e7d0c](https://github.com/happy-dwarf-team/anvil/commit/28e7d0cb62174ca3a7ee6e1c805e72658d1ec5b1))
* **sdk:** make Host::hook and publish_raw unsafe, read service tables only as far as their size ([#467](https://github.com/happy-dwarf-team/anvil/issues/467)) ([faea1be](https://github.com/happy-dwarf-team/anvil/commit/faea1be0ec5fe06d9fb121470d7f0ef8ed0e1c6c))
* **sdk:** read anvil-script's call and day only as far as their size ([#476](https://github.com/happy-dwarf-team/anvil/issues/476)) ([c726e45](https://github.com/happy-dwarf-team/anvil/commit/c726e45f744c61940611263b6e005cf3b3c12c27))
* **sdk:** read the game's SHA-256 atomically in Host::game ([#465](https://github.com/happy-dwarf-team/anvil/issues/465)) ([dd6a762](https://github.com/happy-dwarf-team/anvil/commit/dd6a7620e746c4e245f0271f813a2a4923a89a3e))

## [1.24.0](https://github.com/happy-dwarf-team/anvil/compare/v1.23.0...v1.24.0) (2026-11-15)


### Features

* **api:** show a plugin map mode through anvil-map.modes ([#404](https://github.com/happy-dwarf-team/anvil/issues/404)) ([0601961](https://github.com/happy-dwarf-team/anvil/commit/06019619e7da3ce6c73943eb3cd0e1b46014f632)), closes [#380](https://github.com/happy-dwarf-team/anvil/issues/380)
* **api:** the game speed and the pause in anvil-game.game ([#400](https://github.com/happy-dwarf-team/anvil/issues/400)) ([c82f43a](https://github.com/happy-dwarf-team/anvil/commit/c82f43aa36ef40016552e425fcd827024ef2498f)), closes [#378](https://github.com/happy-dwarf-team/anvil/issues/378)
* **api:** the game's write folder in anvil-game.game ([#405](https://github.com/happy-dwarf-team/anvil/issues/405)) ([3090b01](https://github.com/happy-dwarf-team/anvil/commit/3090b01a5bc055eb38606fcd0b7b0b7f7fe6e6ce)), closes [#381](https://github.com/happy-dwarf-team/anvil/issues/381)
* **api:** the selected province and the province under a point in anvil-game.world ([#408](https://github.com/happy-dwarf-team/anvil/issues/408)) ([4fedda1](https://github.com/happy-dwarf-team/anvil/commit/4fedda191aa087cbcb1b678f4afeeaf755eeefca)), closes [#379](https://github.com/happy-dwarf-team/anvil/issues/379)
* **cli:** anvil check --game shows the next start's plan, its safe mode and the writes it makes first; the JSON report gains next_start ([048da8b](https://github.com/happy-dwarf-team/anvil/commit/048da8b74007464476036fc100c2fa7f5937bae1))
* **manager:** the Plugins tab shows each plugin as the next start will load it, with a banner when the next start is in safe mode and one for what it writes first, such as retired settings that become module switches ([048da8b](https://github.com/happy-dwarf-team/anvil/commit/048da8b74007464476036fc100c2fa7f5937bae1))
* the overlay's Plugins tab shows what changes from the next start apart from what runs in this game ([048da8b](https://github.com/happy-dwarf-team/anvil/commit/048da8b74007464476036fc100c2fa7f5937bae1))
* **ui:** module rows that open, and a toggle for what acts at once ([#391](https://github.com/happy-dwarf-team/anvil/issues/391)) ([f33462f](https://github.com/happy-dwarf-team/anvil/commit/f33462fe18d693fe8c5bb148d0221e17fde4fbd0))


### Bug Fixes

* **core:** a plugin from a mod whose approved copy cannot be made now fails with the reason, with the plugins that need it, instead of being skipped ([048da8b](https://github.com/happy-dwarf-team/anvil/commit/048da8b74007464476036fc100c2fa7f5937bae1))
* **core:** a retired value switches its module at this start when anvil.toml cannot be written ([#411](https://github.com/happy-dwarf-team/anvil/issues/411)) ([10eaeac](https://github.com/happy-dwarf-team/anvil/commit/10eaeaca33a2eeecf3160112b778ac99b98a77f3))
* **core:** a retired value that waits for its move survives a settings save ([#402](https://github.com/happy-dwarf-team/anvil/issues/402)) ([3f620c5](https://github.com/happy-dwarf-team/anvil/commit/3f620c551d3608fb4424712748863649bb17bd65))
* **core:** an environment variable of a retired setting is a warning, not silence ([#397](https://github.com/happy-dwarf-team/anvil/issues/397)) ([36645ed](https://github.com/happy-dwarf-team/anvil/commit/36645edeed5e76400f44caea0434ff7b066d3980))
* **core:** keep a module switch made after a retired value could not leave the player's file ([#436](https://github.com/happy-dwarf-team/anvil/issues/436)) ([da66f5d](https://github.com/happy-dwarf-team/anvil/commit/da66f5dfcf94c5e0999d7c713f6fabb425d6d140))
* **core:** let off win when two retired settings of one module disagree ([#437](https://github.com/happy-dwarf-team/anvil/issues/437)) ([f5c8c03](https://github.com/happy-dwarf-team/anvil/commit/f5c8c038276fade06da6c4379c56c6b30c2f37d6))
* **core:** record retired values a start moved but could not remove from the player's file ([da66f5d](https://github.com/happy-dwarf-team/anvil/commit/da66f5dfcf94c5e0999d7c713f6fabb425d6d140))
* **core:** refuse to disable the overlay or what it needs at the next start ([#430](https://github.com/happy-dwarf-team/anvil/issues/430)) ([e55a29d](https://github.com/happy-dwarf-team/anvil/commit/e55a29d09c5e6bba69cbe9bf2b419c37d511c6b1))
* **core:** retired settings move from one folder of an id, and none when one loads ([#410](https://github.com/happy-dwarf-team/anvil/issues/410)) ([9d7b6c0](https://github.com/happy-dwarf-team/anvil/commit/9d7b6c01b729626c62bfb713c7ab2da2a67b605f))
* **core:** retired settings write no file at a benchmark start, nor for a duplicate id ([#396](https://github.com/happy-dwarf-team/anvil/issues/396)) ([3bc9014](https://github.com/happy-dwarf-team/anvil/commit/3bc901456996d134a37b6be59008ab1d7ab39711))
* **core:** the player's settings file is flushed before it replaces the old one ([#412](https://github.com/happy-dwarf-team/anvil/issues/412)) ([7d0c412](https://github.com/happy-dwarf-team/anvil/commit/7d0c41213a939626c414f57ba05e0c4ca1cac093))
* **game:** unit_at answers not found for a pick that is not a unit ([#417](https://github.com/happy-dwarf-team/anvil/issues/417)) ([0470304](https://github.com/happy-dwarf-team/anvil/commit/04703047c85b2f9d6e19984f75360c9b38a5623a))
* **game:** user_dir() gives a long write folder whole and stays valid at exit ([#409](https://github.com/happy-dwarf-team/anvil/issues/409)) ([3ddffac](https://github.com/happy-dwarf-team/anvil/commit/3ddffac1f18e91ed4e12eae8b760acf60a513621))
* **game:** user_dir() keeps no NULs when the folder got shorter ([#421](https://github.com/happy-dwarf-team/anvil/issues/421)) ([9c97ab3](https://github.com/happy-dwarf-team/anvil/commit/9c97ab3c1c6336e1b5caa79383a1f92ea80d9367))
* **log-throttle:** Find skips a subfolder that a later mod replaces ([196baca](https://github.com/happy-dwarf-team/anvil/commit/196bacac1b7063ebf6adadaf17f7826483fd52c0))
* **log-throttle:** keep a replaced folder's subfolders in Find ([#431](https://github.com/happy-dwarf-team/anvil/issues/431)) ([30d9b4f](https://github.com/happy-dwarf-team/anvil/commit/30d9b4f5a638fe01a306ec1a65090271fb93372d))
* **log-throttle:** the errors panel's Find skips a subfolder that a later mod replaces ([#399](https://github.com/happy-dwarf-team/anvil/issues/399)) ([196baca](https://github.com/happy-dwarf-team/anvil/commit/196bacac1b7063ebf6adadaf17f7826483fd52c0))
* **manager:** before the first start after an update that retires a setting, the Plugins tab shows the module as the start will switch it and no longer calls the retired setting unknown ([048da8b](https://github.com/happy-dwarf-team/anvil/commit/048da8b74007464476036fc100c2fa7f5937bae1))
* **manager:** keep --lang to the Manager, not the game it starts ([#432](https://github.com/happy-dwarf-team/anvil/issues/432)) ([fce73c9](https://github.com/happy-dwarf-team/anvil/commit/fce73c9b17711531aef79cbab15b3e673a35eccc))
* **manager:** read a crash report again when it was not whole ([#419](https://github.com/happy-dwarf-team/anvil/issues/419)) ([894db06](https://github.com/happy-dwarf-team/anvil/commit/894db06ee16cdb7056e38429f30958ccaba7872f))
* **manager:** the Undo of the Plugins page writes back the last start's value ([#393](https://github.com/happy-dwarf-team/anvil/issues/393)) ([34f8401](https://github.com/happy-dwarf-team/anvil/commit/34f84013d69f5de42fc6b35f0e5840933ea0d702))
* **manager:** turn Play off when Steam would start another folder ([#438](https://github.com/happy-dwarf-team/anvil/issues/438)) ([d3a7ffb](https://github.com/happy-dwarf-team/anvil/commit/d3a7ffbeda62ed49fc14afe3f4b3cc69b3254a76))
* **manager:** Undo writes back the last start's value of a setting ([34f8401](https://github.com/happy-dwarf-team/anvil/commit/34f84013d69f5de42fc6b35f0e5840933ea0d702))
* **map:** a show request never outlives the session it was asked in ([#407](https://github.com/happy-dwarf-team/anvil/issues/407)) ([a95ed59](https://github.com/happy-dwarf-team/anvil/commit/a95ed59b5ea94f53e265d84e35ce9c3089f4a8f8))
* **map:** set_colors drops a buffer of a session that ended during the call ([#416](https://github.com/happy-dwarf-team/anvil/issues/416)) ([840c413](https://github.com/happy-dwarf-team/anvil/commit/840c4134106225f74717b4b0b9d07284f62bf788))
* **overlay:** open a plugin's repository only at an https address ([#418](https://github.com/happy-dwarf-team/anvil/issues/418)) ([c7b0b71](https://github.com/happy-dwarf-team/anvil/commit/c7b0b71b1323bf7a532a7ecf8d2cb5215cbe746d))
* **overlay:** Open its repository opens the mod plugin's repository ([c7b0b71](https://github.com/happy-dwarf-team/anvil/commit/c7b0b71b1323bf7a532a7ecf8d2cb5215cbe746d))
* **overlay:** stop a dependency chain at its first refusal ([#428](https://github.com/happy-dwarf-team/anvil/issues/428)) ([95eac82](https://github.com/happy-dwarf-team/anvil/commit/95eac825d477f1d7298e46accb5f92474ce3bbc8))
* **ui:** a module row stays as it opened, and counts its locked changes ([#415](https://github.com/happy-dwarf-team/anvil/issues/415)) ([9e18a66](https://github.com/happy-dwarf-team/anvil/commit/9e18a66a8601e90844d23b7af3ee9fcc6391ee35))
* **ui:** a module that is off names the opt-ins it keeps ([#435](https://github.com/happy-dwarf-team/anvil/issues/435)) ([c370330](https://github.com/happy-dwarf-team/anvil/commit/c370330dcec36cf2a41cfe5f5f583f873115bb32))
* **ui:** keep a changed yes/no setting's note beside its long label ([#394](https://github.com/happy-dwarf-team/anvil/issues/394)) ([56433a4](https://github.com/happy-dwarf-team/anvil/commit/56433a48a00d647695a93536fd57d945fd5e7be3))
* **ui:** keep a notice's title off its close button and the plugin switch off its buttons ([#433](https://github.com/happy-dwarf-team/anvil/issues/433)) ([61a9f6e](https://github.com/happy-dwarf-team/anvil/commit/61a9f6e9d84477de96fde4e252fe086072a873b4))
* **ui:** resets and Undo leave locked settings alone, and Undo shows only when it can act ([#395](https://github.com/happy-dwarf-team/anvil/issues/395)) ([75fdedf](https://github.com/happy-dwarf-team/anvil/commit/75fdedf307780d81db601d8121f8ec6cb34af256))
* **ui:** settings of a second entry of an id are read-only, its approval counts ([#429](https://github.com/happy-dwarf-team/anvil/issues/429)) ([44903ec](https://github.com/happy-dwarf-team/anvil/commit/44903ec3d43c382bb046a613a9c70f06d759f316))
* **ui:** show a switch's refusal over its track, not only its word ([#424](https://github.com/happy-dwarf-team/anvil/issues/424)) ([ef47e86](https://github.com/happy-dwarf-team/anvil/commit/ef47e8644cc75e41b600fe857b2c36dff5d02070))
* **ui:** two entries of one id in the Plugins list each open their own detail ([#401](https://github.com/happy-dwarf-team/anvil/issues/401)) ([dc63436](https://github.com/happy-dwarf-team/anvil/commit/dc63436ce910ace91a4b2a0984cdf9d742a44fa0))

## [1.23.0](https://github.com/happy-dwarf-team/anvil/compare/v1.22.0...v1.23.0) (2026-11-15)

### Features

* Anvil Manager and the in-game overlay share a new warm dark look, with an ember accent on the selected tab and the main button of each view, and every text meets a 4.5:1 contrast, on every page of the Manager and in the overlay's badge, notices, crash report and log. ([#368](https://github.com/happy-dwarf-team/anvil/issues/368)) ([a30ad31](https://github.com/happy-dwarf-team/anvil/commit/a30ad3123f3d938fdbaad88653172c46bd85da06)) ([#384](https://github.com/happy-dwarf-team/anvil/issues/384)) ([9fa2f42](https://github.com/happy-dwarf-team/anvil/commit/9fa2f424cd603cc66902b730a1425d091517c8cc)) ([#387](https://github.com/happy-dwarf-team/anvil/issues/387)) ([e23fdea](https://github.com/happy-dwarf-team/anvil/commit/e23fdeac7c496ded4ce053c47c60719a071bf226)) ([#386](https://github.com/happy-dwarf-team/anvil/issues/386)) ([1a85972](https://github.com/happy-dwarf-team/anvil/commit/1a85972625cb56cbcca400b15212e19be92a26a9)) ([#388](https://github.com/happy-dwarf-team/anvil/issues/388)) ([a9f940c](https://github.com/happy-dwarf-team/anvil/commit/a9f940ce0dff6d53ab22b2b9d6342a58e486e5e5))
* Anvil Manager has a new layout: a sidebar with Play EU4 on top and the pages under it, folding to icons in a narrow window, and a dark title bar with the Anvil icon on Windows 11. ([#383](https://github.com/happy-dwarf-team/anvil/issues/383)) ([b0af31e](https://github.com/happy-dwarf-team/anvil/commit/b0af31e8e7dc6d9cecb8f6967beba78db5f1ad1a))
* The Manager's Mods and Settings tabs become one Plugins page: each plugin with its modules, settings and dependencies, a search and filters, and a mark on changes that wait for the next start. Its new texts in other languages are drafts, not yet checked by native speakers. ([#375](https://github.com/happy-dwarf-team/anvil/issues/375)) ([f943441](https://github.com/happy-dwarf-team/anvil/commit/f9434418e7e7c6d8ad099ab78adc4f6baf989c76)) ([#371](https://github.com/happy-dwarf-team/anvil/issues/371)) ([67c0af1](https://github.com/happy-dwarf-team/anvil/commit/67c0af1c842f23726ffc8f3b38a6ae6e33cb3e7f))
* The overlay's Status, Settings and Mods tabs are now one Plugins tab, as in the Manager. From the game you can turn plugins and modules on or off and allow them in ironman or multiplayer for the next start, also for a plugin that is off now. ([#382](https://github.com/happy-dwarf-team/anvil/issues/382)) ([79fc8e6](https://github.com/happy-dwarf-team/anvil/commit/79fc8e6c9806f6e8e098051ddad5455fd008bbb8)) ([#389](https://github.com/happy-dwarf-team/anvil/issues/389)) ([735e5ab](https://github.com/happy-dwarf-team/anvil/commit/735e5abec343c20789bbb1853400ee9c94bf2eca)) ([#370](https://github.com/happy-dwarf-team/anvil/issues/370)) ([f130ef1](https://github.com/happy-dwarf-team/anvil/commit/f130ef159f725727a7b3e0fc3006c906146eede1)) ([#377](https://github.com/happy-dwarf-team/anvil/issues/377)) ([e06963c](https://github.com/happy-dwarf-team/anvil/commit/e06963cf86690f21d936b0e3d2b8680f35c1b8d5)) ([#369](https://github.com/happy-dwarf-team/anvil/issues/369)) ([1d935d1](https://github.com/happy-dwarf-team/anvil/commit/1d935d19b1837e63438ba50f6856e90761fb3de1))
* A Restart game button in the Anvil panel restarts EU4 with the same mods and launch options, after a confirmation. A campaign first closes as at Exit to Menu (ironman saves), and it is off in multiplayer. Plugins get `restart` in `anvil-game.game` (Rust: `anvil-sdk` 0.1.11). ([#362](https://github.com/happy-dwarf-team/anvil/issues/362)) ([fe27e12](https://github.com/happy-dwarf-team/anvil/commit/fe27e1296defc491027054dfe32c2890b940320a))
* Settings that change the game now count in the multiplayer code and are locked during a multiplayer game, and the overlay shows the code a game started now would have, so players can compare it in the lobby. ([#373](https://github.com/happy-dwarf-team/anvil/issues/373)) ([d4db69b](https://github.com/happy-dwarf-team/anvil/commit/d4db69bad998a247da7273420f97726f7d30e54b))
* For modders: the script errors panel shows the game's own Context of an error (the event, option or mission that was running) and a Find that opens that event's definition. ([#376](https://github.com/happy-dwarf-team/anvil/issues/376)) ([8269a3b](https://github.com/happy-dwarf-team/anvil/commit/8269a3b08a2775c6a91f752e9bca81bd35b2ef63))
* For plugin authors: a setting takes `module`, `advanced` and `affects_gameplay`, `[[modules]]` a `group`, and `[retired.<name>]` moves a dropped setting into a module's switch or opt-ins, so players keep their choice. They need `anvil = ">=1.23.0"`; `anvil check` warns. ([#367](https://github.com/happy-dwarf-team/anvil/issues/367)) ([7bd1ed3](https://github.com/happy-dwarf-team/anvil/commit/7bd1ed30b21931eb56bbf47b144f203535c64ea0)) ([#374](https://github.com/happy-dwarf-team/anvil/issues/374)) ([3ea0b05](https://github.com/happy-dwarf-team/anvil/commit/3ea0b05cac3ea929716395581730b11686848574))
* For plugin authors: `player_tags` in `anvil-game.world` gives the player's own tag, the observed tag and whether the player observes (Rust: `anvil-sdk` 0.1.11). ([#364](https://github.com/happy-dwarf-team/anvil/issues/364)) ([ef610c3](https://github.com/happy-dwarf-team/anvil/commit/ef610c3c4981cd1ba565a0e3dbe3babc55a1ee58))

### Bug Fixes

* Installing a plugin zip whose modules change the game now says so before you confirm. ([#372](https://github.com/happy-dwarf-team/anvil/issues/372)) ([8cc18c0](https://github.com/happy-dwarf-team/anvil/commit/8cc18c03cefbaadec0dc97f6a31bf05d20312402))
* A crash inside a module's change is named after the right plugin, and a module of a plugin that failed before loading shows as failed instead of pending. ([#359](https://github.com/happy-dwarf-team/anvil/issues/359)) ([f505a0d](https://github.com/happy-dwarf-team/anvil/commit/f505a0d914e41270f7556a56ea39440ff959adc7)) ([#365](https://github.com/happy-dwarf-team/anvil/issues/365)) ([1340dc2](https://github.com/happy-dwarf-team/anvil/commit/1340dc22cffcda184dfb2f8375eeb735555b85ea))

## [1.22.0](https://github.com/happy-dwarf-team/anvil/compare/v1.21.0...v1.22.0) (2026-11-13)

### Features

* Plugins can split their features into modules, each with its own switch: the Manager's Plugins tab and the overlay's Status tab show them, ironman and multiplayer are allowed module by module, and approving a plugin from a mod lists what each module does to the game. ([0103a0c](https://github.com/happy-dwarf-team/anvil/commit/0103a0ca1e4592a50487def8bde2416e5226dcf3)) ([95ae765](https://github.com/happy-dwarf-team/anvil/commit/95ae7650401a3f0e85467b909948ca7cf1cc7964)) ([3c1e28d](https://github.com/happy-dwarf-team/anvil/commit/3c1e28dbd812991585eed08d8536636e3d03a2f7))
* **api:** For plugin authors, `[[modules]]` in `plugin.toml` and `host->module` (in Rust through `anvil-sdk` 0.1.10); `anvil check` lists a plugin's modules. ([5f07509](https://github.com/happy-dwarf-team/anvil/commit/5f07509931ec4cac53b60b18655f8123e814d3fc)) ([f9d82f7](https://github.com/happy-dwarf-team/anvil/commit/f9d82f7d39705d46469d6457c61ac7257be20739))
* Modders get a script profiler, the new standard plugin `anvil-script-profiler`: **Start** in its window (Status tab) times the triggers and effects of each event, decision, mission, scripted trigger and church aspect and writes a CSV. It is idle until started and slows the game while it measures. ([#345](https://github.com/happy-dwarf-team/anvil/issues/345)) ([cf7a59d](https://github.com/happy-dwarf-team/anvil/commit/cf7a59df3a1a41a909f5428e9886b75ae8eb0d84)) ([#352](https://github.com/happy-dwarf-team/anvil/issues/352)) ([f46abc7](https://github.com/happy-dwarf-team/anvil/commit/f46abc7967bf82afeec9eb2cab34754183e7fa45))
* **api:** `anvil-game.world` reads diplomacy and the opinion the game shows. ([#344](https://github.com/happy-dwarf-team/anvil/issues/344)) ([cb06407](https://github.com/happy-dwarf-team/anvil/commit/cb06407505b4c3adb7dbb28de5beb101b5f624d5))
* **api:** `anvil-game.commands` version 3 sets the game speed, sends armies and fleets exploring or moving, and adds a map area to an army's siege or rebel hunt (`anvil-sdk` 0.1.10). ([77c924e](https://github.com/happy-dwarf-team/anvil/commit/77c924e44c9d4c28bf49b2b3b6d8791687f5642b)) ([614b31e](https://github.com/happy-dwarf-team/anvil/commit/614b31e48a6aa43fa7ff0291aae5fd03c3f9baae)) ([91e53b0](https://github.com/happy-dwarf-team/anvil/commit/91e53b0ae6523e64947dcdaa1c8af1803667bdec))

### Bug Fixes

* **api:** `anvil::result_name` names `ANVIL_ERROR_DISABLED`, a module the player turned off, instead of "unknown result". ([#356](https://github.com/happy-dwarf-team/anvil/issues/356)) ([a7c152d](https://github.com/happy-dwarf-team/anvil/commit/a7c152dccb7c500f333066290c7b14250271ca69))

### Build

* Plugin authors on Linux can build Anvil and their plugins with clang-cl and run the tests under Wine; the SDK carries the toolchain file. Windows builds are unchanged. ([#355](https://github.com/happy-dwarf-team/anvil/issues/355)) ([1dd8d91](https://github.com/happy-dwarf-team/anvil/commit/1dd8d91603fe35ffde4bfe0f401dda6a6739fd58))

## [1.21.0](https://github.com/happy-dwarf-team/anvil/compare/v1.20.0...v1.21.0) (2026-11-12)

### Features

* Modders get an inspector window from the new standard plugin `anvil-inspector`: turn on **Inspector window** (off by default) to see the flags, variables and timed modifiers of the open province, its owner and the player's country. Its texts in other languages are drafts. ([#330](https://github.com/happy-dwarf-team/anvil/issues/330)) ([6ee5c01](https://github.com/happy-dwarf-team/anvil/commit/6ee5c01a4ffd8355607bdd394f1b2c5fcc1caf49))
* **api:** `anvil-game.world` also reads the events waiting for a country's choice and the statistics of the game's graphs, in Rust through `anvil-sdk` 0.1.9. ([#329](https://github.com/happy-dwarf-team/anvil/issues/329)) ([df11a93](https://github.com/happy-dwarf-team/anvil/commit/df11a9386f95018b6ddc34226767155438b1c095))

## [1.20.0](https://github.com/happy-dwarf-team/anvil/compare/v1.19.0...v1.20.0) (2026-11-12)

### Features

* Modders can see the game's script errors in a panel while the game runs, from the standard plugin `anvil-log-throttle`. Turn on its new `panel` setting (off by default) in the overlay or Anvil Manager: the window then opens at each start, and once closed it comes back from the Status tab. It groups the errors by kind with their counts. First come the few that name a file and line, which *Open in VS Code* and *Copy* take you to. Last comes the start-up noise of missing files, folded into one item per kind; in Anbennar that was 18,740 of 18,831 messages. An undefined event target is one row, and *Find* looks for event targets and unknown tags in the playset's files. Plugins can read the same table through the new service `anvil-log-throttle.messages` (`anvil::log_throttle::Messages` in `anvil-sdk` 0.1.8). Tested in the lab on Steam 1.37.5: the panel's counts matched `error.log` for all 159 messages of a base-game campaign and all 18,760 of Anbennar's start-up, with the panel in Polish and Simplified Chinese. With the panel off, no cost against 1.19.0 was found, though two starts each cannot show one below a few per cent. Not tried in the game: *Open in VS Code*, *Copy*, *Find*, *Show only new* and *Mark all seen*, turning the setting on while the game runs, a save load with the window open, and OpenGL. The panel's texts in languages other than English are drafts that native speakers have not checked yet ([#318](https://github.com/happy-dwarf-team/anvil/issues/318)) ([5890af6](https://github.com/happy-dwarf-team/anvil/commit/5890af68ae66c3e6ebc46924ab52f88ae412c080))
* **api:** A mod can ask whether a plugin is running with the game's own trigger: `has_dlc = "anvil:<plugin id>"` (quoted, with the id as the plugin's `plugin.toml` writes it) is true when that plugin is loaded and not suspended in the current game. Without Anvil, outside a game, or with any other spelling, the game answers false and logs nothing, so a mod can gate on it and work unchanged for players without the plugin. No file the game loads changes, so the checksum stays the same. In multiplayer it is false on every machine, so all of them take the same branch. Tested in the lab on Steam 1.37.5 and GOG 1.37.5.2: an installed plugin answered true, a missing one false and a wrongly capitalised id false, real DLCs were still answered by the game, and without Anvil the mod loaded with no line in `error.log`. Not tested in the game: multiplayer (false there by design), ironman and a suspended plugin ([#321](https://github.com/happy-dwarf-team/anvil/issues/321)) ([e035589](https://github.com/happy-dwarf-team/anvil/commit/e03558908277bb1b543eb673a90e0b53bb611f27))
* **api:** Plugins can read rulers, heirs and consorts, flags and variables from `anvil-game.world`. `monarch` gives a ruler's, heir's or consort's id, skills, sex, regency, birth date, an heir's claim and the id of the leader the person also is, and `monarch_name` and `monarch_dynasty` give the names. A country without one answers `ANVIL_ERROR_NOT_FOUND`, never the game's shared stand-in. Flags of countries, provinces, rulers and the whole world come as lists with the date each was set, and country and province variables by name (×1000). Everything only reads, and Rust plugins get the same in `anvil-sdk` 0.1.8. Tested in the lab on Steam 1.37.5 and GOG 1.37.5.2 with the Russia save of 1719: the rulers, heirs and consorts of 15 countries, their flags and variables matched the save, and flags and variables set by an event showed up with their date and value. Flag ids differ between the builds, so a plugin looks them up by name in each game. On GOG 1.37.5.0 only the game addresses were checked; a regency council, an interregnum and a second campaign in the same process were not tried in the game ([#320](https://github.com/happy-dwarf-team/anvil/issues/320)) ([076f28b](https://github.com/happy-dwarf-team/anvil/commit/076f28b51cf1299246415d4dba91fce8e45b19a3))
* The overlay and Anvil Manager show plugins' settings and descriptions in the player's language. A plugin can ship `translations/<code>.toml` for French, German, Spanish, Simplified and Traditional Chinese, Japanese, Korean and Polish. An older Anvil ignores the folder, so a plugin needs no newer Anvil for it. The standard plugins have all eight, and so do the catalog's summaries of Bellows, Tongs, Hamweard and Mei; Chinese, Japanese and Korean are drawn with Windows' fonts. `anvil check` reports a broken or stale file, and with `--complete-translations` a missing one. Tested in the lab: in the game on Steam 1.37.5, the settings showed in Polish and Simplified Chinese; in the Manager, the settings in Simplified Chinese and the catalog in Korean. Not checked in the game: the other six languages, and a mod plugin's description in the approval dialog. All these translations are an agent's drafts that native speakers have not checked yet ([#322](https://github.com/happy-dwarf-team/anvil/issues/322)) ([00053d9](https://github.com/happy-dwarf-team/anvil/commit/00053d924a0878d6619765489f105da839c8746d))

### Bug Fixes

* **sdk:** The SDK zip now has `anvil_log_throttle.h`, the header of the new service `anvil-log-throttle.messages`, which the SDK's install list had left out, so a C or C++ plugin can include it. ([#324](https://github.com/happy-dwarf-team/anvil/issues/324)) ([a617cb7](https://github.com/happy-dwarf-team/anvil/commit/a617cb7f4a6e616212f15f260b74fceb894a66c3))

## [1.19.0](https://github.com/happy-dwarf-team/anvil/compare/v1.18.0...v1.19.0) (2026-11-10)

### Features

* **api:** Rust plugins can add script effects. `anvil-sdk` 0.1.7 wraps `anvil-script.effects` as `anvil::script::Effects`: `register` and `register_with_tooltip` take a handler that gets the effect's value and the province and country it runs in, and a tooltip handler whose first line goes into the game's tooltip. A panic in a handler is logged once and the game goes on. Tested with the crate's unit tests against a stand-in service; not run in the game, since the handlers reach the same C service as the C++ example `hello-script`, which was tested in the game for Anvil 1.16. ([#310](https://github.com/happy-dwarf-team/anvil/issues/310))

### Bug Fixes

* **api:** a script effect's tooltip line now shows exactly what the plugin wrote, as a map mode's lines do. The game's colour sign `§`, which the game cannot escape, shows as `?` instead of being dropped with the letter after it kept (`§Yred` showed as `Yred`), `$` is no longer dropped, and text that is not valid UTF-8 is cut at the first bad byte. Line breaks still end the line. Tested with Anvil's unit tests; not seen in the game yet: whether a decision's or an event's tooltip replaces a `$…$` in a plugin's line (a map mode's tooltip shows it as written). ([#311](https://github.com/happy-dwarf-team/anvil/issues/311))
* **api:** in `anvil-sdk`, a key binding whose key another plugin already holds is no longer lost. The new `Input::bind_or_inert` keeps it, inert, so the plugin can give it a free key later with `set_code`, for example when the player picks another key in the panel; `Input::bind` still answers `Conflict` as before. Each lost binding used to take one of the 256 a game may have. Tested with the crate's unit tests. ([#308](https://github.com/happy-dwarf-team/anvil/issues/308))

Nothing changes for players without plugins that use these services. The C and C++ interface is unchanged.

## [1.18.0](https://github.com/happy-dwarf-team/anvil/compare/v1.17.0...v1.18.0) (2026-11-10)


### Features

* **api:** add the anvil-overlay.input service for plugin keys ([#249](https://github.com/happy-dwarf-team/anvil/issues/249)) ([1f1c43c](https://github.com/happy-dwarf-team/anvil/commit/1f1c43c02f3b8606cabf187690858911afffffca))
* **api:** call gameplay plugins back at the day end through anvil-script ([#296](https://github.com/happy-dwarf-team/anvil/issues/296)) ([83eb418](https://github.com/happy-dwarf-team/anvil/commit/83eb41853c67e5535cd1adb5a6c7293b94d2f9d1))

## [1.17.0](https://github.com/happy-dwarf-team/anvil/compare/v1.16.0...v1.17.0) (2026-11-09)


### Features

* **api:** add anvil-game.commands, the unit panel's commands for gameplay plugins ([#297](https://github.com/happy-dwarf-team/anvil/issues/297)) ([014231a](https://github.com/happy-dwarf-team/anvil/commit/014231a7ff3496f2971d2133324b19d79e294e38))
* **api:** choose an event option through anvil-game.commands (version 2) ([#298](https://github.com/happy-dwarf-team/anvil/issues/298)) ([478df38](https://github.com/happy-dwarf-team/anvil/commit/478df3860b7037cb96a2b950fe3fd11d87890e3e))


### Bug Fixes

* **overlay:** subclass the game window before the device is made ([#292](https://github.com/happy-dwarf-team/anvil/issues/292)) ([dcad034](https://github.com/happy-dwarf-team/anvil/commit/dcad0349ef78c2cb0a8d80c749e29adc12b5fac7))

## [1.16.0](https://github.com/happy-dwarf-team/anvil/compare/v1.15.0...v1.16.0) (2026-11-09)


### Features

* **api:** add anvil-map, the standard plugin of plugin map modes ([#290](https://github.com/happy-dwarf-team/anvil/issues/290)) ([d9d8ff1](https://github.com/happy-dwarf-team/anvil/commit/d9d8ff1830f62e586147f7bc2f86a2bab508af44))
* **api:** safe Rust crate anvil-sdk with typed service wrappers ([#281](https://github.com/happy-dwarf-team/anvil/issues/281)) ([acb13e1](https://github.com/happy-dwarf-team/anvil/commit/acb13e1ced3200a56110d150442d8f3d48be389b))
* let gameplay plugins add script effects through anvil-script ([#282](https://github.com/happy-dwarf-team/anvil/issues/282)) ([4335f41](https://github.com/happy-dwarf-team/anvil/commit/4335f41afa5fc4bcc6836e15787ecf3b00db64b2))
* **log:** name the Wine and the d3d9.dll the game runs on in anvil.log ([#279](https://github.com/happy-dwarf-team/anvil/issues/279)) ([bbe0d88](https://github.com/happy-dwarf-team/anvil/commit/bbe0d88619d0d858fa8adca9d00d3bb8ad064be0))
* **manager:** replace EU4DLL and EU4 Unicode Patch with a backup ([#280](https://github.com/happy-dwarf-team/anvil/issues/280)) ([d2df34b](https://github.com/happy-dwarf-team/anvil/commit/d2df34b9782bac769f4b7a9538e6f25e3c1e6f88))
* **manager:** speak Chinese, Japanese or Korean from the first start ([#283](https://github.com/happy-dwarf-team/anvil/issues/283)) ([fa4dd22](https://github.com/happy-dwarf-team/anvil/commit/fa4dd2276604b45bd9b7d588ca7acffa86df9142))
* speak Polish in the Manager and the overlay ([#275](https://github.com/happy-dwarf-team/anvil/issues/275)) ([1bb0ea6](https://github.com/happy-dwarf-team/anvil/commit/1bb0ea67f4265020d4810c8877c02df48b85be0b))


### Bug Fixes

* **overlay:** say the crash in a whole sentence for each level ([#278](https://github.com/happy-dwarf-team/anvil/issues/278)) ([d4ea6c9](https://github.com/happy-dwarf-team/anvil/commit/d4ea6c9fdb1b4cbc278a169371a9265c15f93895))

## [1.15.0](https://github.com/happy-dwarf-team/anvil/compare/v1.14.1...v1.15.0) (2026-11-09)


### Features

* **api:** read modifiers from anvil-game.world ([#246](https://github.com/happy-dwarf-team/anvil/issues/246)) ([6b816e0](https://github.com/happy-dwarf-team/anvil/commit/6b816e0f59c130f1344a7b373df97694adf853df))
* **api:** read units and the selection from anvil-game.world ([#252](https://github.com/happy-dwarf-team/anvil/issues/252)) ([d26c34e](https://github.com/happy-dwarf-team/anvil/commit/d26c34eeaab95aacd304bfce2b0532c32a17639b))
* know the GOG build 1.37.5.0 ([#273](https://github.com/happy-dwarf-team/anvil/issues/273)) ([880da87](https://github.com/happy-dwarf-team/anvil/commit/880da87d4fa472871d6fea5cd34d86509d28a5ce)), closes [#187](https://github.com/happy-dwarf-team/anvil/issues/187)
* **manager:** read the plugin catalog at start and show plugin updates ([#270](https://github.com/happy-dwarf-team/anvil/issues/270)) ([9676b2b](https://github.com/happy-dwarf-team/anvil/commit/9676b2b67fee26c5647ba6c0d55f0556079bec1a))

## [1.14.1](https://github.com/happy-dwarf-team/anvil/compare/v1.14.0...v1.14.1) (2026-11-09)


### Bug Fixes

* **overlay:** show each settings group once, in the overlay and the Manager ([#266](https://github.com/happy-dwarf-team/anvil/issues/266)) ([9c7e115](https://github.com/happy-dwarf-team/anvil/commit/9c7e115208e28e0a06c758b2ddcdcb5514fb6f24))

## [1.14.0](https://github.com/happy-dwarf-team/anvil/compare/v1.13.0...v1.14.0) (2026-11-09)


### Features

* **api:** report out-of-sync state from anvil-game ([#244](https://github.com/happy-dwarf-team/anvil/issues/244)) ([8dd2e76](https://github.com/happy-dwarf-team/anvil/commit/8dd2e76c9b790429af3da0461d570812679355f2))
* **manager:** say when the game ran but Anvil did not load ([#254](https://github.com/happy-dwarf-team/anvil/issues/254)) ([8e3a386](https://github.com/happy-dwarf-team/anvil/commit/8e3a3864d30da67d2048145cc9f15b6fc8542967)), closes [#253](https://github.com/happy-dwarf-team/anvil/issues/253)
* **overlay:** tell the player about a newer Anvil release ([#260](https://github.com/happy-dwarf-team/anvil/issues/260)) ([b5ab3bc](https://github.com/happy-dwarf-team/anvil/commit/b5ab3bc878ef34428c7793354ff0fea55aa3b36c))


### Bug Fixes

* **overlay:** let the player close the multiplayer notice ([#257](https://github.com/happy-dwarf-team/anvil/issues/257)) ([f8f4338](https://github.com/happy-dwarf-team/anvil/commit/f8f4338927901f65e338bb2073cf3ab2605d7cda))

## [1.13.0](https://github.com/happy-dwarf-team/anvil/compare/v1.12.0...v1.13.0) (2026-11-06)


### Features

* **manager:** add a Start menu shortcut and bring back the dark background ([#239](https://github.com/happy-dwarf-team/anvil/issues/239)) ([b91ec3d](https://github.com/happy-dwarf-team/anvil/commit/b91ec3d918d0cd2b2744d71bca752d4779d899bb))

## [1.12.0](https://github.com/happy-dwarf-team/anvil/compare/v1.11.0...v1.12.0) (2026-11-06)


### Features

* **cli:** make anvil port take --build from the table of builds ([#232](https://github.com/happy-dwarf-team/anvil/issues/232)) ([f6e2cce](https://github.com/happy-dwarf-team/anvil/commit/f6e2cce527048b7262983def2a2de13802b6efc5))


### Bug Fixes

* **cli:** port a digest whose value moved instead of leaving it by hand ([#236](https://github.com/happy-dwarf-team/anvil/issues/236)) ([2911a02](https://github.com/happy-dwarf-team/anvil/commit/2911a02b7ded7461a8b0d0d1a41d10fb6d0b4b6c))
* **i18n:** say that a plugin does not support the game version yet ([#235](https://github.com/happy-dwarf-team/anvil/issues/235)) ([0750ac2](https://github.com/happy-dwarf-team/anvil/commit/0750ac2a1742191efa141136df3457b6a251d2a6))
* limit what is read of a plugin, and warn when a mod presents itself as a catalog plugin ([#233](https://github.com/happy-dwarf-team/anvil/issues/233)) ([ecea7e2](https://github.com/happy-dwarf-team/anvil/commit/ecea7e23aa93459f16f4eb93fb6e7797c637f737))
* **manager:** show an update's own files in the approve dialog ([#226](https://github.com/happy-dwarf-team/anvil/issues/226)) ([7c62d0d](https://github.com/happy-dwarf-team/anvil/commit/7c62d0d3a8de61dbfb8ecdecf02953a0a760ef56))
* **manager:** show an update's own problems on the Mods tab ([#229](https://github.com/happy-dwarf-team/anvil/issues/229)) ([f610229](https://github.com/happy-dwarf-team/anvil/commit/f610229043f6866191574000bf0754278f788892))
* **overlay:** say in one notice that stays which plugins wait for this game version ([#231](https://github.com/happy-dwarf-team/anvil/issues/231)) ([7435ca3](https://github.com/happy-dwarf-team/anvil/commit/7435ca3529b09254903db6a3c923f616a76822b4))


### Build

* **manager:** build anvil-log-throttle before the package ([#230](https://github.com/happy-dwarf-team/anvil/issues/230)) ([b47d17a](https://github.com/happy-dwarf-team/anvil/commit/b47d17ae50e750271ddb56e0a901fb261b02a320))

## [1.11.0](https://github.com/happy-dwarf-team/anvil/compare/v1.10.1...v1.11.0) (2026-11-05)


### Features

* **api:** add plugin windows to the overlay ([#225](https://github.com/happy-dwarf-team/anvil/issues/225)) ([b8136b2](https://github.com/happy-dwarf-team/anvil/commit/b8136b2d8a3fc57ba9b6cc1001dab233c6c76f07))
* **api:** read the world and hear the date in anvil-game ([#219](https://github.com/happy-dwarf-team/anvil/issues/219)) ([a6d5f12](https://github.com/happy-dwarf-team/anvil/commit/a6d5f12f96468f00bd22e4c631c055e90c799e59))
* **api:** report wars in anvil-game ([#223](https://github.com/happy-dwarf-team/anvil/issues/223)) ([e76bb87](https://github.com/happy-dwarf-team/anvil/commit/e76bb878650f329ba7cf3e8088e15ef28be4f176))
* **cli:** add anvil port to place symbols in a new game build ([#218](https://github.com/happy-dwarf-team/anvil/issues/218)) ([02c43e9](https://github.com/happy-dwarf-team/anvil/commit/02c43e93dba0fbf2f5898ab15908d57efcc2bcdd))


### Bug Fixes

* **overlay:** say once that the game build is unknown and keep it until closed ([#220](https://github.com/happy-dwarf-team/anvil/issues/220)) ([c8b1bd6](https://github.com/happy-dwarf-team/anvil/commit/c8b1bd6651fd10e7f41481881fc6937ee2885adf))
* read a -userdir whose path alone is in quotes ([#222](https://github.com/happy-dwarf-team/anvil/issues/222)) ([0091a96](https://github.com/happy-dwarf-team/anvil/commit/0091a963d7747456c9feff1cfb057208227ddfee))


### Build

* **overlay:** update Dear ImGui to 1.93.0 ([#224](https://github.com/happy-dwarf-team/anvil/issues/224)) ([a419ef7](https://github.com/happy-dwarf-team/anvil/commit/a419ef78137367d345f17e31ef92150fae5d9f2a))

## [1.10.1](https://github.com/happy-dwarf-team/anvil/compare/v1.10.0...v1.10.1) (2026-11-04)


### Bug Fixes

* **cli:** do not warn about plugins that declare the same address ([#209](https://github.com/happy-dwarf-team/anvil/issues/209)) ([10ff00e](https://github.com/happy-dwarf-team/anvil/commit/10ff00e4fe94f4179955613c56761691eb36c4a8))
* **manager:** say what Play does on GOG ([#211](https://github.com/happy-dwarf-team/anvil/issues/211)) ([c89792c](https://github.com/happy-dwarf-team/anvil/commit/c89792c8813b4e813e10d55fdd12531d1857ce55))
* **manager:** show a scrollbar when a tab does not fit ([#213](https://github.com/happy-dwarf-team/anvil/issues/213)) ([37e4e50](https://github.com/happy-dwarf-team/anvil/commit/37e4e500de2e6e3fce9e6a082503f3bd2a91cb5c))

## [1.10.0](https://github.com/happy-dwarf-team/anvil/compare/v1.9.0...v1.10.0) (2026-11-04)


### Features

* **cli:** verify symbols by SHA-256 instead of public bytes ([#203](https://github.com/happy-dwarf-team/anvil/issues/203)) ([3ca95f7](https://github.com/happy-dwarf-team/anvil/commit/3ca95f7ec0ffb27f9e232c2bc14ab11677859395))
* **manager:** find and start a GOG install ([#199](https://github.com/happy-dwarf-team/anvil/issues/199)) ([c66abba](https://github.com/happy-dwarf-team/anvil/commit/c66abba7e96e089d298c0e2eded2266aaebe9668))
* run anvil-log-throttle on the GOG build 1.37.5.2 ([#205](https://github.com/happy-dwarf-team/anvil/issues/205)) ([ff34e66](https://github.com/happy-dwarf-team/anvil/commit/ff34e66c44993e37f14c00942bd79d1c3e9b1f84))
* tell a GOG player how to get a build Anvil knows ([#200](https://github.com/happy-dwarf-team/anvil/issues/200)) ([72a3c39](https://github.com/happy-dwarf-team/anvil/commit/72a3c39baaab4bc4ab5760fa5a9fd837075ec4fb))


### Bug Fixes

* **manager:** clearer messages without a game or a known build ([#206](https://github.com/happy-dwarf-team/anvil/issues/206)) ([56ba08b](https://github.com/happy-dwarf-team/anvil/commit/56ba08b1ade99ab6d302acd7ca339b8f76456edf))
* **manager:** offer the administrator when a plugin cannot be installed for lack of rights ([#198](https://github.com/happy-dwarf-team/anvil/issues/198)) ([16e2b04](https://github.com/happy-dwarf-team/anvil/commit/16e2b04cca83b0341453b066f7424b9b805fc990))
* read a GOG install's own user folder ([#197](https://github.com/happy-dwarf-team/anvil/issues/197)) ([0040050](https://github.com/happy-dwarf-team/anvil/commit/0040050830b1bed3502e11556ac74a0e04042c55))
* read the mods and the language from the folder -userdir names ([#207](https://github.com/happy-dwarf-team/anvil/issues/207)) ([a5ddc6f](https://github.com/happy-dwarf-team/anvil/commit/a5ddc6f97a218ebb95a30218512e9445e36a01e4))

## [1.9.0](https://github.com/happy-dwarf-team/anvil/compare/v1.8.0...v1.9.0) (2026-11-03)


### Features

* let a symbol be absent on one of several builds ([#194](https://github.com/happy-dwarf-team/anvil/issues/194)) ([bbe3f0d](https://github.com/happy-dwarf-team/anvil/commit/bbe3f0de47c747023a36acfa14c21eec6a8b5924))
* **manager:** copy a problem report for an issue from the Log tab ([#190](https://github.com/happy-dwarf-team/anvil/issues/190)) ([88fba77](https://github.com/happy-dwarf-team/anvil/commit/88fba7719ba812effd34f576e8f5aa9b113ee07a))
* **manager:** install the team's plugins from a catalog tab ([#189](https://github.com/happy-dwarf-team/anvil/issues/189)) ([bd8f12e](https://github.com/happy-dwarf-team/anvil/commit/bd8f12e3a07685a174fde72f2ddab71ff2d6d91b))
* show the overlay and the Manager in Chinese, Japanese and Korean ([#192](https://github.com/happy-dwarf-team/anvil/issues/192)) ([71baccb](https://github.com/happy-dwarf-team/anvil/commit/71baccbcfd5398af41d0deefe1d35c876421d828))

## [1.8.0](https://github.com/happy-dwarf-team/anvil/compare/v1.7.0...v1.8.0) (2026-11-02)


### Features

* show Anvil's version in the game's main menu and open the panel with a click ([#184](https://github.com/happy-dwarf-team/anvil/issues/184)) ([4d757a2](https://github.com/happy-dwarf-team/anvil/commit/4d757a2ae2734edad417573be86836d74bb8a43b))

## [1.7.0](https://github.com/happy-dwarf-team/anvil/compare/v1.6.1...v1.7.0) (2026-11-02)


### Features

* show player messages in the player's language ([#181](https://github.com/happy-dwarf-team/anvil/issues/181)) ([16d37cd](https://github.com/happy-dwarf-team/anvil/commit/16d37cdbb0bd7c97fd1d60fbfaf7fe1a475d5779))
* support the GOG build 1.37.5.2 and symbols for several builds ([#182](https://github.com/happy-dwarf-team/anvil/issues/182)) ([37350be](https://github.com/happy-dwarf-team/anvil/commit/37350be27a945410b2a27a130168b21af0c77d28))

## [1.6.1](https://github.com/happy-dwarf-team/anvil/compare/v1.6.0...v1.6.1) (2026-11-02)


### Bug Fixes

* **log-throttle:** name a message in anvil.log without its line break ([#176](https://github.com/happy-dwarf-team/anvil/issues/176)) ([f8673e6](https://github.com/happy-dwarf-team/anvil/commit/f8673e6b79919750082726040d5d78fc1fdaa701))

## [1.6.0](https://github.com/happy-dwarf-team/anvil/compare/v1.5.2...v1.6.0) (2026-11-01)


### Features

* **api:** offer the current game date in anvil-game.game ([#171](https://github.com/happy-dwarf-team/anvil/issues/171)) ([fdf3f4e](https://github.com/happy-dwarf-team/anvil/commit/fdf3f4e32c035c4c21bbc8f5c6b002c134784892))
* **log-throttle:** throttle repeated lines of the game's logs ([#173](https://github.com/happy-dwarf-team/anvil/issues/173)) ([6110566](https://github.com/happy-dwarf-team/anvil/commit/6110566324ed4faf4f1b5e8ca666e9ff1bb6a71d))

## [1.5.2](https://github.com/happy-dwarf-team/anvil/compare/v1.5.1...v1.5.2) (2026-10-26)


### Bug Fixes

* **core:** write the exit work from the game's ExitProcess ([#165](https://github.com/happy-dwarf-team/anvil/issues/165)) ([4155d4f](https://github.com/happy-dwarf-team/anvil/commit/4155d4f7614872b13a3c4af0d34ed61dc754d814)), closes [#164](https://github.com/happy-dwarf-team/anvil/issues/164)
* **game:** publish the session events of a save loaded from the game menu ([#169](https://github.com/happy-dwarf-team/anvil/issues/169)) ([13e5a4b](https://github.com/happy-dwarf-team/anvil/commit/13e5a4b7b0f1ab0e2517a8e7d5a7643f516eb365))

## [1.5.1](https://github.com/happy-dwarf-team/anvil/compare/v1.5.0...v1.5.1) (2026-10-26)


### Bug Fixes

* **manager:** open the privacy note on anvil.happydwarf.dev ([#156](https://github.com/happy-dwarf-team/anvil/issues/156)) ([a93a07e](https://github.com/happy-dwarf-team/anvil/commit/a93a07e97a00b651dec0f68200e707b8f11af951))

## [1.5.0](https://github.com/happy-dwarf-team/anvil/compare/v1.4.0...v1.5.0) (2026-10-26)


### Features

* **manager:** add the Benchmark tab ([#151](https://github.com/happy-dwarf-team/anvil/issues/151)) ([b0f2dae](https://github.com/happy-dwarf-team/anvil/commit/b0f2daef32f401f5f7792bb2276618c5220ceaa7))
* **manager:** run a benchmark series of game starts ([#149](https://github.com/happy-dwarf-team/anvil/issues/149)) ([aa867f3](https://github.com/happy-dwarf-team/anvil/commit/aa867f34d7a7d8c4b2dc7bf9efd66c9e5a28cedb))
* **manager:** send a benchmark report to the receiver ([#152](https://github.com/happy-dwarf-team/anvil/issues/152)) ([bc8ce69](https://github.com/happy-dwarf-team/anvil/commit/bc8ce693c5253afef5b567ce336180bd5f2b44d8))
* **manager:** write and keep the benchmark report format 1 ([#148](https://github.com/happy-dwarf-team/anvil/issues/148)) ([168744b](https://github.com/happy-dwarf-team/anvil/commit/168744b7c8f8c2f862e28336190bd03c338c7a6d))

## [1.4.0](https://github.com/happy-dwarf-team/anvil/compare/v1.3.0...v1.4.0) (2026-10-25)


### Features

* **api:** add the anvil.benchmark v1 service for plugin fields ([#138](https://github.com/happy-dwarf-team/anvil/issues/138)) ([12386e7](https://github.com/happy-dwarf-team/anvil/commit/12386e7861b4ed64eba7784191a163cc344336b7))
* **core:** read the benchmark arm and leave the compared plugin out ([#141](https://github.com/happy-dwarf-team/anvil/issues/141)) ([f751cff](https://github.com/happy-dwarf-team/anvil/commit/f751cff8b9274d69b26e2dd2b8f73a7b70192842))
* **core:** write the benchmark start record with open cost and labels ([#142](https://github.com/happy-dwarf-team/anvil/issues/142)) ([f26c978](https://github.com/happy-dwarf-team/anvil/commit/f26c97803ac7f062af4e38fdeb88008ae8bcefc0))
* **game:** quit a benchmark start once every participant is done ([#143](https://github.com/happy-dwarf-team/anvil/issues/143)) ([e5559b3](https://github.com/happy-dwarf-team/anvil/commit/e5559b3c8a7ccb8b29fe27fd2da8f0a0cbbf9325))
* **manager:** classify benchmark starts and compute the series result ([#147](https://github.com/happy-dwarf-team/anvil/issues/147)) ([9e97c38](https://github.com/happy-dwarf-team/anvil/commit/9e97c38c40b8f1f5c4a11a14d68317d9be12600f))

## [1.3.0](https://github.com/happy-dwarf-team/anvil/compare/v1.2.1...v1.3.0) (2026-10-20)


### Features

* **core:** discover plugins in enabled mods and load approved ones ([#113](https://github.com/happy-dwarf-team/anvil/issues/113)) ([74fce2d](https://github.com/happy-dwarf-team/anvil/commit/74fce2d96c1a3a7eb0584fd0c01786e88ca4fb49))
* **manager:** approve, revoke and show plugins from mods ([#116](https://github.com/happy-dwarf-team/anvil/issues/116)) ([2484cc2](https://github.com/happy-dwarf-team/anvil/commit/2484cc219a5091eb081ca3ab2d6d26df5ce2daab))
* **overlay:** approve and revoke plugins from mods in the panel ([#114](https://github.com/happy-dwarf-team/anvil/issues/114)) ([e825771](https://github.com/happy-dwarf-team/anvil/commit/e8257713824c1b5f9bedf61ccbbcad47bb6a422d))


### Bug Fixes

* **crash:** report a stack overflow on the game's other threads where Windows enables AMX ([#119](https://github.com/happy-dwarf-team/anvil/issues/119)) ([baf9bc8](https://github.com/happy-dwarf-team/anvil/commit/baf9bc8784c438be53249236aba08ea058fb64cd))

## [1.2.1](https://github.com/happy-dwarf-team/anvil/compare/v1.2.0...v1.2.1) (2026-10-20)


### Bug Fixes

* **manager:** accept posted mouse messages from automated tests ([#111](https://github.com/happy-dwarf-team/anvil/issues/111)) ([11243d0](https://github.com/happy-dwarf-team/anvil/commit/11243d0bd5d69988668074af00d648d3aa087bfa))
* **manager:** remove an empty anvil/crashes folder on uninstall ([#110](https://github.com/happy-dwarf-team/anvil/issues/110)) ([245935e](https://github.com/happy-dwarf-team/anvil/commit/245935e273c7c0f9358077309314f4fe06282d31))
* release the standard plugins at Anvil's version ([#109](https://github.com/happy-dwarf-team/anvil/issues/109)) ([be510e8](https://github.com/happy-dwarf-team/anvil/commit/be510e89b5c2defb550611080f8082987761ce23))

## [1.2.0](https://github.com/happy-dwarf-team/anvil/compare/v1.1.0...v1.2.0) (2026-10-20)


### Features

* **manager:** add AnvilManager.exe, the player's installer and management tool ([#101](https://github.com/happy-dwarf-team/anvil/issues/101)) ([5f57b1a](https://github.com/happy-dwarf-team/anvil/commit/5f57b1a0079326df8ad3e436f5ad6ce77275cf57))
* **manager:** add the Manager's core with game detection, install plans and plugin zips ([#100](https://github.com/happy-dwarf-team/anvil/issues/100)) ([a0981fa](https://github.com/happy-dwarf-team/anvil/commit/a0981faa4fb0ed402c95702d441582664c3297a4))
* **release:** ship AnvilManager.exe as an asset and in the Anvil zip ([#102](https://github.com/happy-dwarf-team/anvil/issues/102)) ([ef139a9](https://github.com/happy-dwarf-team/anvil/commit/ef139a9d0d77c154d1c0fee6373bd7e826dfe493))

## [1.1.0](https://github.com/happy-dwarf-team/anvil/compare/v1.0.0...v1.1.0) (2026-10-20)


### Features

* **core:** add the private anvil.control service for the overlay ([#93](https://github.com/happy-dwarf-team/anvil/issues/93)) ([46f611e](https://github.com/happy-dwarf-team/anvil/commit/46f611e40fab81f3b8edc5fe37d6ec76dc5fb199))
* **overlay:** add the anvil-overlay standard plugin ([#96](https://github.com/happy-dwarf-team/anvil/issues/96)) ([bb19b7a](https://github.com/happy-dwarf-team/anvil/commit/bb19b7a0dfeab2d75e9596f36e7dfa4c4eae9984))


### Bug Fixes

* **core:** report a crash in a mid hook's or block replacement's callback ([#95](https://github.com/happy-dwarf-team/anvil/issues/95)) ([3d292de](https://github.com/happy-dwarf-team/anvil/commit/3d292deca5e72b469ab0355e3b18d4deda9eceb1))


### Performance

* **core:** share one context stub so mid hooks and block replacements fit 1 KB ([#97](https://github.com/happy-dwarf-team/anvil/issues/97)) ([3ccf840](https://github.com/happy-dwarf-team/anvil/commit/3ccf840845168b01c6451ada3ffcafc0ce6c820c)), closes [#90](https://github.com/happy-dwarf-team/anvil/issues/90)
* **core:** trim the heap of every change, most of all mid hooks and block replacements ([#92](https://github.com/happy-dwarf-team/anvil/issues/92)) ([c4582f3](https://github.com/happy-dwarf-team/anvil/commit/c4582f33a881bdaf0d430774db3e903ff9d5830d)), closes [#90](https://github.com/happy-dwarf-team/anvil/issues/90)

## [1.0.0](https://github.com/happy-dwarf-team/anvil/compare/v0.2.0...v1.0.0) (2026-10-20)


### ⚠ BREAKING CHANGES

* **api:** plugin API 1 is removed. Plugins include the new anvil_plugin.h (or anvil.hpp), declare every eu4.exe address in symbols.toml and pass symbol ids (SYM_* / sym::*) instead of RVAs with expected bytes; hook_function, redirect_call and replace_import return their own `next`; expect_bytes, alloc_near_image, ANVIL_EVENT_GAME_READY and the PE fields of AnvilGameInfo are gone; result codes are renumbered.
* **core:** changes an API 1 plugin requests in anvil_plugin_load are enabled only after it returns ANVIL_OK. A second hook, redirect or import replacement at the same address joins a chain instead of failing with ANVIL_ERROR_CONFLICT, expected bytes are compared with the original bytes, and an overlap with the plugin's own change at another address is refused.
* **manifest:** plugin.toml must declare api = 2 and affects_gameplay, and must not use game_builds, [[expect]] or any other unknown key. Plugins with api = 1 are skipped.

### Features

* **anvil-game:** readiness, frame, main-thread work and the gameplay policy ([#77](https://github.com/happy-dwarf-team/anvil/issues/77)) ([376bc82](https://github.com/happy-dwarf-team/anvil/commit/376bc82a70f6c3e64117bd2f2151b5145a9bc7c0)), closes [#54](https://github.com/happy-dwarf-team/anvil/issues/54)
* **api:** plugin API 2 header, C++ wrapper and hello examples ([#74](https://github.com/happy-dwarf-team/anvil/issues/74)) ([5ba11a1](https://github.com/happy-dwarf-team/anvil/commit/5ba11a193802f973effd7100b6ed24b49971abeb)), closes [#46](https://github.com/happy-dwarf-team/anvil/issues/46)
* **cli:** anvil check --game ([#68](https://github.com/happy-dwarf-team/anvil/issues/68)) ([ab63642](https://github.com/happy-dwarf-team/anvil/commit/ab6364209627634d6b5669d6edb5946395db83fa))
* **cli:** anvil gen and anvil check ([#67](https://github.com/happy-dwarf-team/anvil/issues/67)) ([63da5a4](https://github.com/happy-dwarf-team/anvil/commit/63da5a4c18c8bb364c184abae15fe5e2535cdc9e)), closes [#41](https://github.com/happy-dwarf-team/anvil/issues/41)
* **core:** change registry with Anvil-owned chains, staging and handles ([#66](https://github.com/happy-dwarf-team/anvil/issues/66)) ([245591c](https://github.com/happy-dwarf-team/anvil/commit/245591c8539c0741ea3c601a5384fbad182d1c09))
* **core:** crash capture and attribution with safe mode ([#79](https://github.com/happy-dwarf-team/anvil/issues/79)) ([7fae2b5](https://github.com/happy-dwarf-team/anvil/commit/7fae2b57a7b092b6106f55d88437eadcb8e91a49))
* **core:** mid hooks with AnvilCpuContext and block replacement ([#69](https://github.com/happy-dwarf-team/anvil/issues/69)) ([6988aef](https://github.com/happy-dwarf-team/anvil/commit/6988aef9eaef1594517a16d1f4893443b5b1e04b)), closes [#43](https://github.com/happy-dwarf-team/anvil/issues/43)
* **core:** optional per-change call counters ([#73](https://github.com/happy-dwarf-team/anvil/issues/73)) ([1440cd5](https://github.com/happy-dwarf-team/anvil/commit/1440cd57d4ae664fc8ca25f4052d450fed3964ac))
* **core:** plugin settings ([#78](https://github.com/happy-dwarf-team/anvil/issues/78)) ([893b3ce](https://github.com/happy-dwarf-team/anvil/commit/893b3ce258e270d6eb5760c1a2e7138f5cdba8cb)), closes [#48](https://github.com/happy-dwarf-team/anvil/issues/48)
* **core:** pointer swap ([#71](https://github.com/happy-dwarf-team/anvil/issues/71)) ([c3d7c0f](https://github.com/happy-dwarf-team/anvil/commit/c3d7c0febe229873a75b2791555a2b30130e942d))
* **core:** skip plugins that declare a conflict with an enabled plugin ([#65](https://github.com/happy-dwarf-team/anvil/issues/65)) ([f657df5](https://github.com/happy-dwarf-team/anvil/commit/f657df5175c823c92a7423656c35264129989f66))
* **core:** suspend and resume all changes of a plugin ([#72](https://github.com/happy-dwarf-team/anvil/issues/72)) ([9dc06ce](https://github.com/happy-dwarf-team/anvil/commit/9dc06ce117391054fc099220d652300ea7c7eeb2))
* **manifest:** manifest v2 ([#62](https://github.com/happy-dwarf-team/anvil/issues/62)) ([800232b](https://github.com/happy-dwarf-team/anvil/commit/800232bbc4a45f6a42f25ef565c6538b54a5df97))
* **rust:** anvil-sys, anvil gen --lang rust and a Rust hello ([#76](https://github.com/happy-dwarf-team/anvil/issues/76)) ([ab8f7e6](https://github.com/happy-dwarf-team/anvil/commit/ab8f7e699b408e94f117f2b8d5f89e19773d0114))
* **symbols:** parse and verify symbols.toml ([#64](https://github.com/happy-dwarf-team/anvil/issues/64)) ([8b8b50f](https://github.com/happy-dwarf-team/anvil/commit/8b8b50fce06f6abce5fae940d331b487f583368e))


### Bug Fixes

* **build:** let the SDK from source work without the C language ([#85](https://github.com/happy-dwarf-team/anvil/issues/85)) ([51c8ac4](https://github.com/happy-dwarf-team/anvil/commit/51c8ac46350f2598c800c7f52bf85d21ec163b39)), closes [#81](https://github.com/happy-dwarf-team/anvil/issues/81)
* **cli:** check value names the generators reject ([#84](https://github.com/happy-dwarf-team/anvil/issues/84)) ([f56b442](https://github.com/happy-dwarf-team/anvil/commit/f56b442287c6901b493ad3bb7975ac40e9bbd397)), closes [#80](https://github.com/happy-dwarf-team/anvil/issues/80)
* **core:** keep the safe-mode count and finish the minidump after a crash ([#83](https://github.com/happy-dwarf-team/anvil/issues/83)) ([13db38d](https://github.com/happy-dwarf-team/anvil/commit/13db38d7aeefd731c6b468844a16f30b67b1de61)), closes [#82](https://github.com/happy-dwarf-team/anvil/issues/82)
* **examples:** add the symbols.lock of hello-rust ([#88](https://github.com/happy-dwarf-team/anvil/issues/88)) ([e38435e](https://github.com/happy-dwarf-team/anvil/commit/e38435eee4d4aae795c91ff8c4c951a0f96394d6)), closes [#86](https://github.com/happy-dwarf-team/anvil/issues/86)


### Build

* add the SDK archive and CMake package ([#75](https://github.com/happy-dwarf-team/anvil/issues/75)) ([cc84234](https://github.com/happy-dwarf-team/anvil/commit/cc84234980b6e02649b2a68c7befffb6de793063)), closes [#53](https://github.com/happy-dwarf-team/anvil/issues/53)


### Documentation

* give mid hooks and block replacements a 2 KB memory budget ([#89](https://github.com/happy-dwarf-team/anvil/issues/89)) ([f25b1d7](https://github.com/happy-dwarf-team/anvil/commit/f25b1d703262668beb76bfd4a1b3407ef7dd7f08)), closes [#57](https://github.com/happy-dwarf-team/anvil/issues/57)

## [0.2.0](https://github.com/happy-dwarf-team/anvil/compare/v0.1.0...v0.2.0) (2026-10-15)


### Features

* **api:** verify dependency bytes before patching ([#1](https://github.com/happy-dwarf-team/anvil/issues/1)) ([b78072d](https://github.com/happy-dwarf-team/anvil/commit/b78072df7c38374024526a2858fe8ca8ad899ea5))
* **manifest:** let plugins require a minimum Anvil version ([#3](https://github.com/happy-dwarf-team/anvil/issues/3)) ([668ff79](https://github.com/happy-dwarf-team/anvil/commit/668ff79d9c8a5617c7848b3bca8bdcd738346def))


### Build

* read the version from version.txt only ([#2](https://github.com/happy-dwarf-team/anvil/issues/2)) ([f24ae77](https://github.com/happy-dwarf-team/anvil/commit/f24ae770930af446c490f83b53b096d949982e07))
