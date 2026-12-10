# Hazir beceriler (bundled skills)

Bu klasordeki beceriler **degistirilmeden** kopyalandi. Kaynak: Hermes Agent v0.23.6
(Nous Research, MIT) — `hermes-agent/skills/<kategori>/<ad>/`. Her beceri kendi
`SKILL.md` on yuzundeki `author`/`license` alanlarini korur; ayrica `references/`,
`templates/`, `scripts/` ve `assets/` alt klasorleri oldugu gibi alindi.

- Secim olcutu: Windows'ta (XP SP3+ / 2000 SP4) yalniz talimat + terminal/dosya
  araclariyla isleyen beceriler. Tarayici, web arama, gorsel uretimi, MCP, alt ajan,
  cron/zamanlayici veya dis hesap/OAuth gerektiren beceriler v0.1'e ALINMADI.
- Kopyalama zamani (UTC): 2026-12-07
- Hash bicimi: beceri agacindaki dosyalarin goreli yollari (NUL ayirici) ve icerikleri
  uzerinden SHA256 (dosyalar goreli yola gore sirali).
- Rasat'ta `rasat skills sync` bu agaci `RASAT_HOME\skills\` altina manifest tabanli
  olarak kopyalar (bkz. `src/app/skills_bundle.cpp`); kullanici degistirdigi becerinin
  uzerine YAZILMAZ.

| Beceri | Dosya | SHA256 (agac) | Yazar | Lisans |
| --- | --- | --- | --- | --- |
| `creative/architecture-diagram` | 2 | `8a82f6499641b52f7dabbf9d9c64d351dc4a71e229744e91e5398d535f5e86ba` | Cocoon AI (hello@cocoon-ai.com), ported by Hermes Agent | MIT |
| `creative/ascii-video` | 10 | `37bd05240f122c2fdd82ed6a69837dad8b2de0987b8773438ba52298d69db8d8` | SHL0MS, Hermes Agent | MIT |
| `creative/claude-design` | 1 | `3c670105d28c2cd22aca4bf3f40c9ff0ab10e290051ebe6ad3311a9e5f8b05ed` | BadTechBandit | MIT |
| `creative/humanizer` | 2 | `8bbe930d1db4de26d65015657446de221f01c75ba1ad9170bea1efad92a4917d` | Siqi Chen (@blader, https://github.com/blader/humanizer), ported by Hermes Agent | MIT |
| `creative/manim-video` | 17 | `b81950ba813f2ff9a11db16a9f5c1a1d60700b81f5a7a2e770e50b36bd97ae5d` | SHL0MS, Hermes Agent | MIT |
| `creative/p5js` | 17 | `e7444f1eb82f4c20eeca095ae8ae35316d7121c0f4c4e1fd302c3218bb6125d3` | SHL0MS, Hermes Agent | MIT |
| `creative/popular-web-designs` | 55 | `839f6618bf0d56e01ee082de30be24ef3ac97561036e63ea477c00b9c77396c1` | Hermes Agent + Teknium (design systems sourced from VoltAgent/awesome-design-md) | MIT |
| `creative/songwriting-and-ai-music` | 1 | `0edb1a4802adf4c6fd72f9b974b233c12d5d60b4cc31f8680cbce3588a5adff7` | Teknium (teknium1), Hermes Agent | MIT |
| `note-taking/obsidian` | 1 | `b83644894c9386963183cd0fbb1ce497972a901eba8d30603cecaac2d261b97b` | Teknium (teknium1), Hermes Agent | MIT |
| `productivity/document-to-action-items` | 1 | `23e180884a521b1676b8b6f2a52a709bb3922ab25763ba4b262618e740b4ba2e` | Ben Barclay (benbarclay), Hermes Agent | MIT |
| `productivity/maps` | 2 | `aa0571be0ac9f7bb14dfef9e6ad87fb48b981e444cdce49cca1d899912af26f3` | Mibayy | MIT |
| `productivity/meeting-action-items` | 1 | `43b04c01162f7adc91958bd34da2390609177bd153c57077ce6afe0afe0e74f5` | Ben Barclay (benbarclay), Hermes Agent | MIT |
| `productivity/microsoft-office` | 30 | `060ce8593c89bef81766f1fc0e529c032de42fec32439c1559490a2e48698375` | Nous Research | MIT |
| `productivity/pdf` | 21 | `b1afbb3477f7d4900387f131001c058f8fd50ce9f5a38989777698d87a0e412f` | Nous Research | MIT |
| `productivity/weekly-review-planning` | 1 | `d96fbcac7d01a628861c6e78bf8464546d80a23db37554e73ea14d873e499a99` | Ben Barclay (benbarclay), Hermes Agent | MIT |
| `research/arxiv` | 2 | `b65e3ead2171a88286040340c38cbf97a9ce6f0aed4b834928de9cc746f943c4` | Hermes Agent | MIT |
| `research/grounded-citations` | 5 | `3bfc59f79947430c66e180cb263bd1c562d1a2ff52fdf7eec07bf391583eeb70` | Hermes Agent + Teknium | MIT |
| `software-development/codebase-inspection` | 1 | `01ed1d0f2f2cb67528110cc0265672cd1b0c7f57fd7f88fe9c4a1c6e95dfbaea` | Hermes Agent | MIT |
| `software-development/github` | 17 | `2cca890318afb93dc0f95f42c6b68ee6a39e20ae5f95d8c53a3435ad5626284b` | Ben Barclay (benbarclay), Hermes Agent | MIT |
| `software-development/requesting-code-review` | 1 | `a219c2579a2e9864921e5dcbcab38591806870c932aa3eb7bab80a98d5d48978` | Hermes Agent (adapted from obra/superpowers + MorAlekss) | MIT |
| `software-development/spike` | 1 | `066170469f240523e62074d1ac911e8c1c93d3be73ba1b3d6a2471b2fb757e04` | Hermes Agent (adapted from gsd-build/get-shit-done) | MIT |
| `software-development/systematic-debugging` | 1 | `e78a8b274163862f65bea937f6ef7c133615f36a6e76014544a955738a50fbb2` | Hermes Agent (adapted from obra/superpowers) | MIT |
| `software-development/test-driven-development` | 1 | `c296cecadf093b407efa36463827331abbac2e44a085592a357b257bc8ad6e6e` | Hermes Agent (adapted from obra/superpowers) | MIT |
| `web/blocked-page-recovery` | 2 | `9859c9c4d9b4fefceeeb31bae64151c965fe3d0d32d29492e5ea9771bb015954` | Hermes Agent | MIT |

Toplam: 24 beceri, 193 dosya.
