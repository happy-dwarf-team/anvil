# The CJK fonts of the overlay and the Manager

The overlay and the Manager draw Latin text with Segoe UI from Windows (or ImGui's own
font). Chinese, Japanese and Korean come from these four fonts, which `fonts.rc` links into
`anvil_overlay.dll`, `AnvilManager.exe` and `anvil_i18n_tests.exe` (design §15). Only the
player's language's font is loaded, merged into the Latin font, and ImGui rasterizes a glyph
when a text first needs it. A character the font does not have is drawn as a missing glyph.

| File | Language | Face of Source Han Sans 2.005R |
| --- | --- | --- |
| `anvil-cjk-sc.otf` | Simplified Chinese (`translations/zh-Hans.toml`) | SC Regular |
| `anvil-cjk-tc.otf` | Traditional Chinese (`translations/zh-Hant.toml`) | TC Regular |
| `anvil-cjk-jp.otf` | Japanese (`translations/ja.toml`) | J Regular |
| `anvil-cjk-kr.otf` | Korean (`translations/ko.toml`) | K Regular |

Each is a subset with the characters beyond Latin Extended-A of the language's texts (a few
hundred, 45–140 KB): its catalog, the summaries and notes of `catalog/plugins.json` (the
Catalog page) and Anvil's own plugins, whose `translations/<code>.toml` (descriptions and
settings), panels' tables of words (`src/texts.cpp`) and "What's new" lines (`whats-new.json`) the
overlay and the Manager draw with the same font. The subsets have no hinting and no OpenType layout, which ImGui does not use. A
region's own face gives each language its own forms of the ideographs it shares with the
others.

## Source and licence

The fonts are subsets of [Source Han Sans](https://github.com/adobe-fonts/source-han-sans)
by Adobe, under the SIL Open Font License 1.1 (`OFL.txt`, installed as
`anvil/docs/third-party/SourceHanSans-OFL.txt`; the Manager's About tab names it). A subset
is a Modified Version, which may not use the Reserved Font Name "Source": their family is
"Anvil CJK SC", "Anvil CJK TC", "Anvil CJK JP" and "Anvil CJK KR", and `anvil_i18n_tests`
checks that their names do not contain it. The copyright notice stays in each font.

## When a CJK text changes

`anvil_i18n_tests` fails while one of those texts in Chinese, Japanese or Korean uses a
character its font does not have, while a plugin has a `src/texts.cpp` the test does not link,
and while a CJK catalog leaves out a text that French, German, Spanish and Polish translate, so
leaving the translation out is no way around it. Write the fonts again from `SourceHanSans.ttc`
of the release's `01_SourceHanSans.ttc.zip`, which the script checks by SHA-256 (fontTools
4.55.3):

```
pip install fonttools==4.55.3
python -I tools/i18n/cjk-fonts.py <folder>/SourceHanSans.ttc
```

The script prints each font's characters, glyphs and size; commit the fonts with the texts.
