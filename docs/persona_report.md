# Joybots Demo Mining, Research Checks & Curated Chat Audit Report

- **Archives scanned:** `main\demos` + `demos` (266 `.dm2` files total, 230 parsed, 36 filtered out as test/non-DM-BM/small; JoyBots cleanly excluded inside mixed human+bot matches)
- **Valid human matches extracted:** **1751** (**1445** Bagman, **306** Deathmatch), recency-anchored at **2026-12-13** (**85-day half-life**, `0.025` floor -> ~70.3% weight in last 6 months)
- **Last-30-day clan-tag window:** **2026-11-13** .. **2026-12-13** (84 matches) — **6** exported personas carry active clan tags
- **Distinct real human names seen:** 312 | **Hambloch-safe prefix:** `0xAB` (`+`, 0 collisions)
- **Data-gated stationary spotting latency check:** stationary/crouched `930.7ms` (`n=16632`) vs moving/firing `900.6ms` (`n=64103`) -> delta **`+30.1ms`** (front-cone delta is ~1 frame; ambush advantage comes from rear/flank FOV + acoustic stealth, NOT artificial front-cone blindness!)

## 1. Skill Model Comparison & Mode Split (Sorted by Pure Bradley-Terry Duel Skill)

| Bot Name | Nick | Active (BM/DM) | Spec% | Raw/SoS K/D | Skill (A:PureBT) | BM / DM Skill | BM Impact (Bal) | BM Win% | KPM | Agg | Hold/Tap Crouches |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `+Rossi` | `rossi` | 965/5 | 23% | 1.73/1.70 | **1.41** | 1.43/1.46 | **1.30** | 56% | 3.99 | 0.82 | 0.03 / 0.57 |
| `+socratez` | `soc` | 111/63 | 14% | 1.75/1.69 | **1.39** | 1.43/1.44 | **1.31** | 61% | 4.36 | 0.92 | 0.03 / 0.02 |
| `+)TPA(TITAN` | `titan` | 1078/91 | 5% | 1.44/1.43 | **1.31** | 1.33/1.31 | **1.27** | 53% | 3.51 | 0.75 | 0.03 / 0.21 |
| `+Joyeuse` | `joy` | 1310/284 | 9% | 1.43/1.35 | **1.28** | 1.29/1.27 | **1.20** | 55% | 3.18 | 0.66 | 0.06 / 0.73 |
| `+hudson` | `hud` | 321/10 | 35% | 1.35/1.30 | **1.25** | 1.26/1.23 | **1.14** | 45% | 3.53 | 0.79 | 0.01 / 0.03 |
| `+willdeharp` | `will` | 16/12 | 87% | 1.58/1.50 | **1.24** | 1.33/1.27 | **1.24** | 48% | 4.03 | 0.86 | 0.06 / 0.18 |
| `+Killa` | `killa` | 568/106 | 51% | 1.31/1.26 | **1.23** | 1.25/1.25 | **1.19** | 52% | 2.75 | 0.55 | 0.02 / 0.04 |
| `+BL00DKL0T` | `bk` | 270/35 | 8% | 1.27/1.19 | **1.20** | 1.21/1.19 | **1.22** | 61% | 2.76 | 0.57 | 0.04 / 0.33 |
| `+TuRNiP` | `turnip` | 83/9 | 9% | 1.41/1.26 | **1.19** | 1.23/1.19 | **1.17** | 51% | 2.87 | 0.56 | 0.01 / 0.03 |
| `+ItzSlayR` | `itz` | 85/21 | 50% | 1.29/1.15 | **1.16** | 1.17/1.25 | **1.12** | 47% | 2.60 | 0.51 | 0.04 / 0.71 |
| `+Krypto` | `krypto` | 32/62 | 6% | 1.31/1.10 | **1.14** | 1.09/1.26 | **1.10** | 49% | 3.77 | 0.88 | 0.01 / 0.01 |
| `+)TPA(LOUIE68` | `lou` | 1070/206 | 3% | 1.01/0.99 | **1.11** | 1.12/1.18 | **1.24** | 52% | 2.81 | 0.69 | 0.09 / 0.08 |
| `+Phoenix` | `phoenix` | 8/27 | 3% | 1.27/1.07 | **1.11** | 1.15/1.17 | **1.12** | 52% | 3.66 | 0.85 | 0.01 / 0.06 |
| `+ThunderGoose` | `goose` | 20/16 | 0% | 1.14/1.02 | **1.11** | 1.10/1.18 | **1.12** | 52% | 3.20 | 0.76 | 0.03 / 0.31 |
| `+Corpus_Cal` | `corp` | 0/84 | 28% | 1.20/0.98 | **1.09** | 1.09/1.16 | **1.09** | 50% | 3.26 | 0.75 | 0.32 / 1.00 |
| `+)TPA(yakumo` | `yak` | 497/43 | 36% | 1.02/0.95 | **1.09** | 1.09/1.04 | **1.06** | 55% | 2.61 | 0.61 | 0.02 / 0.15 |
| `+MDK` | `mdk` | 19/0 | 50% | 1.00/0.98 | **1.09** | 1.11/1.09 | **1.09** | 48% | 1.96 | 0.39 | 0.02 / 0.15 |
| `+willyNelson` | `willy` | 1233/77 | 5% | 0.93/0.92 | **1.07** | 1.08/1.10 | **1.23** | 56% | 2.42 | 0.59 | 0.10 / 1.00 |
| `+n@m` | `nam` | 338/38 | 7% | 0.94/0.91 | **1.07** | 1.08/1.02 | **1.12** | 54% | 2.79 | 0.72 | 0.01 / 0.01 |
| `+Uni` | `uni` | 6/0 | 0% | 1.00/0.83 | **1.04** | 1.03/1.04 | **1.02** | 53% | 2.17 | 0.46 | 0.05 / 0.10 |
| `+Shambler` | `shambler` | 13/0 | 24% | 0.85/0.78 | **1.02** | 1.00/1.02 | **0.99** | 45% | 2.09 | 0.51 | 0.02 / 0.01 |
| `+BLACKIC` | `black` | 18/10 | 26% | 0.89/0.80 | **1.02** | 0.98/1.11 | **1.06** | 48% | 2.00 | 0.45 | 0.01 / 0.10 |
| `+SaintRat` | `rat` | 191/30 | 60% | 0.89/0.81 | **1.02** | 1.02/1.00 | **0.91** | 46% | 1.82 | 0.37 | 0.60 / 0.18 |
| `+stigma` | `stigma` | 9/0 | 10% | 0.71/0.71 | **1.01** | 0.98/1.01 | **0.94** | 49% | 1.26 | 0.24 | 0.01 / 0.00 |
| `+G()^T` | `gt` | 52/10 | 22% | 0.80/0.77 | **1.00** | 0.99/1.03 | **0.97** | 43% | 2.05 | 0.51 | 0.06 / 0.05 |
| `+elfor` | `elf` | 927/244 | 7% | 0.81/0.78 | **1.00** | 1.00/1.07 | **1.01** | 52% | 2.37 | 0.63 | 0.04 / 0.16 |
| `+Cleopatra` | `cleo` | 47/32 | 13% | 0.77/0.73 | **0.99** | 0.97/1.04 | **0.97** | 49% | 1.78 | 0.43 | 0.12 / 0.10 |
| `+Mr.Thug` | `mrthug` | 13/0 | 13% | 0.73/0.66 | **0.98** | 0.93/0.98 | **0.83** | 39% | 1.60 | 0.37 | 0.08 / 0.06 |
| `+UnKnOwN` | `unknown` | 4/0 | 20% | 0.65/0.52 | **0.97** | 0.86/0.97 | **0.87** | 49% | 2.29 | 0.74 | 0.02 / 0.06 |
| `+FREDZ` | `fredz` | 18/0 | 40% | 0.72/0.65 | **0.97** | 0.92/0.97 | **0.97** | 46% | 1.59 | 0.36 | 0.02 / 0.07 |
| `+Trickle` | `trickle` | 106/5 | 53% | 0.73/0.68 | **0.96** | 0.94/0.98 | **1.03** | 53% | 1.98 | 0.53 | 0.07 / 0.16 |
| `+j0rpi` | `j0rpi` | 12/0 | 0% | 0.63/0.60 | **0.96** | 0.89/0.96 | **0.89** | 36% | 2.07 | 0.65 | 0.01 / 0.00 |
| `+baggEd` | `ed` | 90/11 | 33% | 0.69/0.65 | **0.96** | 0.91/1.01 | **0.98** | 50% | 2.12 | 0.63 | 0.06 / 0.23 |
| `+BONK` | `bonk` | 12/0 | 20% | 0.49/0.53 | **0.94** | 0.86/0.94 | **0.93** | 51% | 1.40 | 0.47 | 0.01 / 0.00 |
| `+[OG]KORE` | `kore` | 455/59 | 34% | 0.68/0.66 | **0.94** | 0.92/1.11 | **0.97** | 45% | 2.14 | 0.63 | 0.05 / 0.14 |
| `+SavageKurtai` | `savage` | 10/41 | 4% | 0.64/0.59 | **0.93** | 0.92/0.94 | **0.93** | 49% | 2.07 | 0.65 | 0.01 / 0.05 |
| `+(R2R)CASPER` | `cas` | 95/14 | 28% | 0.63/0.63 | **0.93** | 0.91/0.93 | **0.92** | 40% | 1.87 | 0.55 | 0.02 / 0.49 |
| `+BuLLittSpung` | `bull` | 9/6 | 21% | 0.49/0.48 | **0.92** | 0.92/0.85 | **0.95** | 51% | 1.55 | 0.56 | 0.01 / 0.00 |
| `+ward` | `ward` | 11/32 | 10% | 0.59/0.58 | **0.92** | 0.80/0.95 | **0.81** | 42% | 1.82 | 0.57 | 0.01 / 0.04 |
| `+KUBA18i` | `kuba` | 100/73 | 24% | 0.67/0.62 | **0.92** | 0.87/1.08 | **0.94** | 40% | 1.52 | 0.36 | 0.01 / 0.00 |
| `+TainT` | `taint` | 1053/89 | 14% | 0.61/0.59 | **0.89** | 0.88/0.96 | **1.02** | 50% | 1.60 | 0.44 | 0.10 / 0.34 |
| `+caleb` | `caleb` | 12/9 | 12% | 0.41/0.43 | **0.87** | 0.80/0.85 | **0.94** | 47% | 1.16 | 0.42 | 0.11 / 0.67 |
| `+al0` | `al` | 40/10 | 14% | 0.45/0.41 | **0.81** | 0.75/0.87 | **0.77** | 44% | 1.27 | 0.42 | 0.01 / 0.00 |
| `+[KING]bdub` | `bdub` | 289/139 | 37% | 0.49/0.44 | **0.80** | 0.76/0.85 | **0.86** | 48% | 1.53 | 0.52 | 0.03 / 0.06 |
| `+Homem_Sancto` | `homem` | 80/19 | 53% | 0.32/0.34 | **0.77** | 0.69/0.83 | **0.81** | 48% | 1.12 | 0.54 | 0.01 / 0.05 |
| `+Centurion112` | `cent` | 491/47 | 10% | 0.41/0.39 | **0.76** | 0.73/0.87 | **0.88** | 49% | 1.42 | 0.57 | 0.02 / 0.00 |
| `+Mr.GoodFinge` | `fingers` | 56/1 | 34% | 0.29/0.28 | **0.72** | 0.63/0.74 | **0.65** | 26% | 0.71 | 0.25 | 0.03 / 0.01 |
| `+MrDamage` | `mr d` | 791/166 | 9% | 0.30/0.28 | **0.66** | 0.62/0.82 | **0.80** | 38% | 0.68 | 0.21 | 0.03 / 0.01 |

## 2. Continuous Bagman Affinities, Clean Cash Swing (excl. Quick Returns, -Unrec Drops), BSP Habits & Targeting

| Bot Name | Pick / Heist / -Drop (ExclRet) \$/10m | Cash/Raid/Slay/Anch | Stealth | Bank\$ | Camp/Route | HighZ | Voice/10m | CarFoc/ThfCh/Chase/Rev | Top Rivals |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `+Joyeuse` | \$400/\$305/-\$393 (*\$331*) | 0.54/0.69/0.72/0.17 | 0.25 | \$40 | 0.66/0.73 | 0.57 | 6.1 | 0.34/0.56/0.74/0.45 | krypto(1.10x) |
| `+)TPA(TITAN` | \$413/\$349/-\$435 (*\$403*) | 0.54/0.79/0.72/0.23 | 0.12 | \$40 | 0.55/0.78 | 0.67 | 8.1 | 0.57/0.61/0.75/0.50 | socratez(1.11x) |
| `+willyNelson` | \$639/\$248/-\$353 (*\$535*) | 0.92/0.55/0.36/0.31 | 0.32 | \$40 | 0.45/0.63 | 0.31 | 5.8 | 0.83/0.39/0.70/0.95 | j0rpi(1.11x) |
| `+)TPA(LOUIE68` | \$640/\$247/-\$280 (*\$539*) | 0.90/0.51/0.33/0.30 | 0.34 | \$40 | 0.42/0.63 | 0.67 | 7.7 | 0.68/0.42/0.67/0.61 | uni(1.32x), al0(1.14x), g_t(1.13x) |
| `+n@m` | \$448/\$243/-\$396 (*\$382*) | 0.67/0.58/0.45/0.27 | 0.23 | \$40 | 0.44/0.45 | 0.10 | 21.5 | 0.46/0.74/0.82/0.58 | - |
| `+Rossi` | \$473/\$204/-\$195 (*\$440*) | 0.63/0.37/0.84/0.30 | 0.11 | \$50 | 0.60/0.86 | 0.44 | 6.8 | 0.48/0.53/0.64/0.47 | - |
| `+TainT` | \$521/\$125/-\$239 (*\$340*) | 0.89/0.27/0.12/0.35 | 0.67 | \$30 | 0.38/0.54 | 0.18 | 5.6 | 0.95/0.24/0.67/0.62 | al0(1.12x), n_m(1.11x), socratez(1.11x) |
| `+MrDamage` | \$483/\$60/-\$158 (*\$186*) | 0.89/0.11/0.10/0.38 | 0.92 | \$30 | 0.33/0.32 | 0.10 | 4.0 | 0.88/0.39/0.44/0.52 | socratez(1.15x) |
| `+elfor` | \$254/\$372/-\$660 (*\$234*) | 0.28/0.95/0.36/0.16 | 0.38 | \$40 | 0.24/0.26 | 0.87 | 6.7 | 0.23/0.76/0.75/0.91 | - |
| `+)TPA(yakumo` | \$421/\$126/-\$264 (*\$222*) | 0.63/0.32/0.40/0.27 | 0.37 | \$40 | 0.43/0.64 | 0.60 | 18.0 | 0.25/0.47/0.67/0.56 | trickle(1.16x), kuba18i(1.11x), blackic(1.10x) |
| `+[OG]KORE` | \$391/\$338/-\$767 (*\$293*) | 0.62/0.92/0.22/0.22 | 0.41 | \$40 | 0.18/0.09 | 0.54 | 6.5 | 0.53/0.54/0.64/0.31 | homem_sancto(1.24x), titan(1.13x), fredz(1.12x) |
| `+hudson` | \$500/\$192/-\$365 (*\$384*) | 0.72/0.47/0.67/0.29 | 0.13 | \$40 | 0.60/0.52 | 0.41 | 6.0 | 0.38/0.38/0.50/0.50 | - |
| `+Killa` | \$410/\$239/-\$225 (*\$349*) | 0.61/0.46/0.58/0.33 | 0.25 | \$45 | 0.58/0.50 | 0.90 | 5.3 | 0.60/0.54/0.63/0.12 | bl00dkl0t(1.15x), kuba18i(1.13x), ward(1.12x) |
| `+KUBA18i` | \$526/\$130/-\$200 (*\$283*) | 0.91/0.25/0.25/0.28 | 0.64 | \$30 | 0.40/0.45 | 0.76 | 4.5 | 0.62/0.41/0.62/0.83 | mr_goodfinge(1.21x) |
| `+BL00DKL0T` | \$560/\$108/-\$148 (*\$372*) | 0.88/0.19/0.44/0.28 | 0.33 | \$50 | 0.29/0.37 | 0.26 | 5.4 | 0.65/0.38/0.55/0.47 | g_t(1.13x) |
| `+al0` | \$244/\$69/-\$282 (*\$205*) | 0.41/0.20/0.17/0.43 | 0.44 | \$30 | 0.17/0.26 | 0.30 | 4.1 | 0.44/0.46/0.62/0.31 | kore(1.14x) |
| `+SaintRat` | \$279/\$70/-\$238 (*\$205*) | 0.41/0.18/0.44/0.77 | 0.82 | \$35 | 0.64/0.19 | 0.75 | 5.3 | 0.29/0.16/0.53/0.75 | hudson(1.21x), bdub(1.12x), louie68(1.12x) |
| `+Mr.GoodFinge` | \$35/\$41/-\$128 (*\$22*) | 0.08/0.10/0.35/0.41 | 0.90 | \$25 | 0.49/0.19 | 0.22 | 2.1 | 0.10/0.95/0.83/0.10 | - |
| `+(R2R)CASPER` | \$236/\$372/-\$654 (*\$234*) | 0.30/0.95/0.26/0.20 | 0.53 | \$30 | 0.33/0.33 | 0.16 | 5.8 | 0.42/0.23/0.66/0.95 | mrdamage(1.10x) |
| `+socratez` | \$514/\$205/-\$187 (*\$360*) | 0.71/0.38/0.82/0.29 | 0.13 | \$40 | 0.42/0.40 | 0.54 | 2.4 | 0.19/0.79/0.53/0.48 | kuba18i(1.14x) |
| `+Centurion112` | \$383/\$304/-\$797 (*\$328*) | 0.67/0.89/0.08/0.21 | 0.61 | \$40 | 0.18/0.34 | 0.23 | 5.4 | 0.58/0.53/0.75/0.39 | - |
| `+[KING]bdub` | \$303/\$173/-\$565 (*\$199*) | 0.50/0.64/0.12/0.24 | 0.57 | \$35 | 0.34/0.39 | 0.25 | 6.6 | 0.45/0.25/0.72/0.24 | j0rpi(1.21x) |
| `+G()^T` | \$470/\$38/-\$129 (*\$260*) | 0.77/0.06/0.33/0.37 | 0.43 | \$40 | 0.50/0.78 | 0.81 | 8.6 | 0.51/0.45/0.66/0.95 | mrdamage(1.13x), hudson(1.12x), titan(1.11x) |
| `+ward` | \$362/\$176/-\$567 (*\$253*) | 0.66/0.54/0.08/0.22 | 0.79 | \$30 | 0.05/0.05 | 0.57 | 2.1 | 0.95/0.48/0.56/0.70 | louie68(1.14x) |
| `+j0rpi` | \$348/\$135/-\$201 (*\$224*) | 0.53/0.25/0.25/0.27 | 0.37 | \$30 | 0.47/0.81 | 0.10 | 3.7 | 0.37/0.10/0.28/0.88 | bdub(1.13x) |
| `+Trickle` | \$497/\$290/-\$712 (*\$678*) | 0.82/0.87/0.19/0.32 | 0.53 | \$30 | 0.38/0.39 | 0.23 | 4.4 | 0.84/0.10/0.44/0.10 | louie68(1.25x) |
| `+Homem_Sancto` | \$404/\$189/-\$711 (*\$403*) | 0.73/0.72/0.08/0.35 | 0.94 | \$30 | 0.05/0.05 | 0.10 | 2.7 | 0.85/0.16/0.58/0.73 | - |
| `+BLACKIC` | \$396/\$324/-\$351 (*\$232*) | 0.65/0.68/0.35/0.17 | 0.67 | \$30 | 0.38/0.52 | 0.55 | 5.6 | 0.81/0.31/0.52/0.95 | - |
| `+FREDZ` | \$364/\$154/-\$83 (*\$269*) | 0.61/0.24/0.23/0.40 | 0.58 | \$30 | 0.95/0.05 | 0.54 | 7.4 | 0.87/0.24/0.32/0.40 | joyeuse(1.22x) |
| `+ThunderGoose` | \$473/\$292/-\$356 (*\$312*) | 0.74/0.62/0.31/0.22 | 0.43 | \$40 | 0.49/0.13 | 0.82 | 5.0 | 0.26/0.52/0.44/0.40 | louie68(1.12x) |
| `+Mr.Thug` | \$109/\$166/-\$436 (*\$177*) | 0.08/0.50/0.45/0.35 | 0.42 | \$40 | 0.27/0.16 | 0.90 | 7.0 | 0.44/0.86/0.42/0.95 | willynelson(1.10x) |
| `+MDK` | \$443/\$97/-\$99 (*\$342*) | 0.73/0.13/0.18/0.37 | 0.45 | \$40 | 0.05/0.05 | 0.38 | 3.1 | 0.89/0.81/0.70/0.37 | - |
| `+caleb` | \$400/\$360/-\$437 (*\$310*) | 0.72/0.80/0.08/0.31 | 0.61 | \$30 | 0.14/0.25 | 0.62 | 9.8 | 0.95/0.20/0.68/0.95 | - |
| `+ItzSlayR` | \$553/\$27/-\$33 (*\$365*) | 0.91/0.06/0.38/0.34 | 0.36 | \$30 | 0.46/0.18 | 0.33 | 7.4 | 0.87/0.60/0.61/0.76 | - |
| `+Uni` | \$552/\$0/-\$34 (*\$238*) | 0.90/0.06/0.41/0.42 | 0.51 | \$30 | 0.80/0.95 | 0.10 | 3.0 | 0.18/0.10/0.37/0.10 | rossi(1.18x) |
| `+TuRNiP` | \$405/\$118/-\$173 (*\$491*) | 0.59/0.22/0.65/0.37 | 0.23 | \$40 | 0.59/0.76 | 0.40 | 6.7 | 0.59/0.36/0.47/0.58 | - |
| `+Shambler` | \$442/\$39/-\$83 (*\$355*) | 0.72/0.06/0.16/0.32 | 0.36 | \$30 | 0.31/0.62 | 0.59 | 2.8 | 0.60/0.12/0.37/0.63 | willynelson(1.10x) |
| `+SavageKurtai` | \$339/\$309/-\$244 (*\$148*) | 0.65/0.55/0.08/0.22 | 0.69 | \$35 | 0.16/0.26 | 0.55 | 3.9 | 0.50/0.41/0.34/0.68 | - |
| `+willdeharp` | \$659/\$183/-\$250 (*\$142*) | 0.84/0.33/0.69/0.29 | 0.21 | \$60 | 0.86/0.72 | 0.10 | 5.7 | 0.10/0.74/0.63/0.95 | rossi(1.27x), taint(1.10x) |
| `+Krypto` | \$607/\$34/-\$148 (*\$601*) | 0.96/0.10/0.10/0.41 | 0.50 | \$35 | 0.37/0.30 | 0.48 | 6.6 | 0.95/0.19/0.25/0.95 | - |
| `+UnKnOwN` | \$224/\$440/-\$855 (*\$208*) | 0.20/0.96/0.25/0.10 | 0.33 | \$35 | 0.05/0.05 | 0.10 | 1.6 | 0.10/0.34/0.50/0.10 | - |
| `+BONK` | \$323/\$351/-\$521 (*\$396*) | 0.55/0.92/0.08/0.23 | 0.73 | \$35 | 0.46/0.42 | 0.10 | 5.1 | 0.59/0.29/0.55/0.61 | - |
| `+baggEd` | \$440/\$379/-\$756 (*\$351*) | 0.72/0.96/0.11/0.16 | 0.54 | \$40 | 0.27/0.12 | 0.16 | 7.6 | 0.67/0.52/0.64/0.43 | - |
| `+BuLLittSpung` | \$301/\$231/-\$208 (*\$436*) | 0.49/0.44/0.11/0.37 | 0.44 | \$35 | 0.05/0.05 | 0.30 | 23.1 | 0.50/0.62/0.34/0.95 | - |
| `+Cleopatra` | \$420/\$17/-\$75 (*\$216*) | 0.72/0.06/0.09/0.43 | 0.45 | \$40 | 0.36/0.59 | 0.67 | 3.4 | 0.58/0.44/0.41/0.64 | - |
| `+stigma` | \$68/\$111/-\$43 (*\$38*) | 0.08/0.21/0.53/0.37 | 0.72 | \$35 | 0.33/0.07 | 0.40 | 3.2 | 0.14/0.26/0.54/0.89 | - |
| `+Corpus_Cal` | \$340/\$180/-\$180 (*\$320*) | 0.50/0.24/0.35/0.58 | 0.28 | \$45 | 0.07/0.05 | 0.10 | 10.7 | 0.50/0.46/0.30/0.66 | - |
| `+Phoenix` | \$431/\$0/-\$313 (*\$198*) | 0.63/0.14/0.50/0.31 | 0.34 | \$40 | 0.28/0.40 | 0.64 | 6.6 | 0.17/0.41/0.30/0.95 | - |

## 3. Complete Curated Non-GG / Non-Join Chat Audit Sheet

Every single kept situational chat line and `{name}` directed template across all 48 personas is listed below with its exact condition tag.

| Persona | Teams | Death | Kill / Multikill | Bagman (Steal/Dep/Raid) | Directed Death (`{name}`) | Directed Kill (`{name}`) |
| --- | --- | --- | --- | --- | --- | --- |
| `+baggEd` | `teams` | `lol`; `crap`; `[melted] bs` | - | - | - | - |
| `+[KING]bdub` | `teams` | `[ambush_camp] camper`; `wow`; `JEEZ`; `whoa`; `[nice_shot] nice`; `[melted] OMFG` | `[close_surprise] oops`; `hehe`; `(MK) [mk3] lol` | - | `[dominated] fu {name}`; `[dominated] damn you {name}`; `lol {name}` | - |
| `+BL00DKL0T` | `teams`; `fix the teams`; `teams?`; `teams!` | `ow`; `grr` | - | - | `[nice_shot] n1 {name}` | - |
| `+BONK` | - | `[nice_shot] nice` | - | - | - | - |
| `+caleb` | - | `LMAO` | `BOOM` | - | `[ambush_camp] lol {name} nice jump scare` | - |
| `+(R2R)CASPER` | `TEAMS` | `[melted] wtf`; `LMAO`; `[ambush_camp] CAMPER` | `LOL` | - | `lol {name}`; `[melted] ffs {name} lmao`; `[nice_shot] ahahah n1 {name}` | - |
| `+Centurion112` | - | `[nice_shot] nice`; `lmao`; `[melted] what?`; `fuck` | `lol`; `(MK) pow` | - | `[nice_shot] nice shot {name}`; `lol {name}` | - |
| `+Cleopatra` | - | `haha` | - | - | - | - |
| `+Corpus_Cal` | - | - | `lol` | - | - | - |
| `+elfor` | `teams`; `switch teams quick`; `to even teams`; `even teams`; `quick to even teams` | `[nice_shot] nice`; `ow`; `damn`; `crap`; `wow`; `[melted] what` | `[close_surprise] oops`; `oof`; `[revenge_kill] denied`; `rip`; `(MK) [mk3] lol`; `(MK) boom`; `(MK) [mk3] haha` | - | `nice {name}`; `lol {name}`; `[dominated] damn {name} hasn't lost a beat`; `[ambush_camp] nice spot {name}`; `lol {name} nice`; `ow {name}` | `lol {name}`; `haha {name}` |
| `+G()^T` | - | `[melted] ffs`; `lol`; `[nice_shot] n1`; `[melted] omfg`; `[melted] wtf` | - | - | - | - |
| `+hudson` | - | `[nice_shot] n1` | - | - | - | - |
| `+ItzSlayR` | - | `lol` | - | - | - | - |
| `+Joyeuse` | `teams`; `the fuck happened to our team?`; `also teams` | `[melted] bs`; `[melted] ya ok`; `[melted] bullshit`; `[melted] horse shit`; `[melted] HOW`; `[melted] what?` | `got em`; `[revenge_kill] denied`; `pow`; `[close_surprise] sorry you spooked me`; `(MK) lol` | `(D) my yoink was cooler`; `(R) on guard` | - | - |
| `+Killa` | `teams`; `teams plz` | - | `nope`; `(MK) [mk3] lol` | `(D) [heist_deposit] easy money` | - | - |
| `+[OG]KORE` | `teams`; `teams btw` | `oof`; `[nice_shot] nice`; `BITCH`; `omg` | `(MK) [mk3] lol` | `(R) that was a yoink` | `[dominated] {name} stop that`; `LOL {name}`; `[weap_grenade] {name} fu and ur nades`; `[dominated] dam {name}`; `[nice_shot] nice shot {name} u bitch`; `[dominated] fu {name} lol` | - |
| `+Krypto` | `hey balance teams` | - | `(MK) lol` | - | - | - |
| `+KUBA18i` | - | `oof`; `[melted] how` | `ouch` | - | - | - |
| `+)TPA(LOUIE68` | `even up`; `even up please`; `um even up`; `teams`; `um teams`; `um nice count on teams` | `ow`; `[melted] ya ok`; `[melted] what`; `[nice_shot] N1`; `[melted] wtf`; `wow` | `hehe`; `[close_surprise] oops`; `haha`; `(MK) [mk3] pow`; `(MK) pow pow`; `(MK) nice try`; `(MK) lol`; `(MK) nope` | `(R) thief` | `[weap_flame] dam {name} just flames today`; `[dominated] dam {name}`; `[nice_shot] n1 {name}`; `[bag_robbed] thats mine {name} lol`; `ow {name}` | `[revenge_kill] got yua {name} lol` |
| `+Mr.GoodFinge` | - | - | `boom`; `yessss`; `haha` | - | - | - |
| `+MrDamage` | `teams terribly uneven` | `[nice_shot] nice`; `damn`; `whoa`; `haha`; `lol` | - | - | - | - |
| `+n@m` | - | `[nice_shot] n1`; `[melted] bs`; `[nice_shot] ns` | `(MK) [mk3] lol` | - | - | - |
| `+Phoenix` | - | `[melted] wtf` | `(MK) lol` | - | - | - |
| `+Rossi` | `tell him to even the teams`; `teAMS`; `ANY CHANCE OF A UNSTACK?`; `a chance to unstack teams` | `[nice_shot] ns` | - | - | - | - |
| `+SaintRat` | `teams`; `still teams`; `also, teams` | `lol` | `(MK) hehe` | `(D) [heist_deposit] yoink achieved`; `(D) [heist_deposit] thats a yoink`; `(R) cynical cash grab` | - | - |
| `+socratez` | `teams?` | - | - | - | - | - |
| `+TainT` | `look at the line up` | - | - | - | - | - |
| `+)TPA(TITAN` | `teams`; `lets even teams up`; `teams blind fucks` | `[melted] bs`; `bitch`; `[melted] ffs`; `dam`; `fucks`; `[melted] wtf` | `pow`; `hehe`; `haha`; `(MK) [mk3] lol`; `(MK) [mk4] haha 4` | `(R) i worked hard for that money` | `[dominated] fuck you {name}`; `[melted] bs {name}`; `[dominated] fuck {name}`; `[dominated] fuck {name} easy there`; `[dominated] fu {name}`; `[dominated] fuck off {name}`; `lol {name}`; `[dominated] fuck u {name}` | `lol {name}` |
| `+Trickle` | - | `[melted] how?!` | `lol` | - | - | - |
| `+willdeharp` | - | `lol` | `(MK) haha` | - | - | - |
| `+willyNelson` | `assholes uneven teams again`; `bs teAMS`; `bruh teams?` | `[melted] bs`; `lol` | - | - | - | - |
| `+)TPA(yakumo` | - | `[nice_shot] n1` | `lmao`; `(MK) [mk3] lol` | - | `[dominated] leave me alone {name}` | - |

## 4. Alias Merge Audit Log

### Final Merged Alias Clusters (Top 48 Personas)

- `+baggEd` (`bagged`) <= `baggEd`, `Ed`, `forestEd`, `gunnEd(IDLE)`, `xmasEd`, `powerEd`, `pinnEd`, `flaggEd`, `187'Ed`, `dEd`
- `+[KING]bdub` (`bdub`) <= `[KING]bdub`, `beedubchamp`, `bdubchmp`, `bdbchmp1`, `beedubchump`, `bdbch+#`, `[KPR]beedubch`, `[KPR]beedub`
- `+BL00DKL0T` (`bl00dkl0t`) <= `BL00DKL0T`, `Bloodklot`
- `+caleb` (`caleb`) <= `caleb`, `[TPA]caleb`, `cal`, `(TPA)caleb`
- `+(R2R)CASPER` (`casper`) <= `EoEx//CASPER`, `EoEx//CAS`, `EoEx:CAS`, `(R2R)G()DF@TH`, `(R2R)casperuk`, `(R2R)Casperuk`, `)TPA(CASPERuk`
- `+Centurion112` (`centurion112`) <= `Centurion1121`, `)TPA(CENT`, `)TPA(Cent`
- `+elfor` (`elfor`) <= `elfor`, `elfor2`, `eelfor`
- `+G()^T` (`g_t`) <= `G()^T`, `G()^T 2`
- `+Homem_Sancto` (`homem_sancto`) <= `Homem_Sancto`, `homem sancto`
- `+Joyeuse` (`joyeuse`) <= `Joyeuse`, `KING joyeuse`, `joy exotic`, `BuTSEx//Joy`, `dog`, `BuTSeX//Joy`, `cliff racer`, `)JOY(Joyeuse`, `[NVIDIA]Joyeu`, `(lean(anine`
- `+Killa` (`killa`) <= `Killa`, `killa`, `Killa 2`, `Anon3810`, `Anon6173`
- `+[OG]KORE` (`kore`) <= `[OG]KORE`, `[KING]KORE`, `Muffie`, `[OG]CRAH`
- `+)TPA(LOUIE68` (`louie68`) <= `)TPA(LOUIE68`, `[F^]LOUIE68`, `F^[LOUIE68]`, `F^[LOUIE68`
- `+MrDamage` (`mrdamage`) <= `MrDamage`, `[WPK]MrDamage`
- `+n@m` (`n_m`) <= `n@m`, `t0@st`, `t0aSt`, `n@mco`, `n@m_brb`
- `+Rossi` (`rossi`) <= `*Rossi*`, `*Rossi*AFK`, `#93`, `Cheeze`
- `+SaintRat` (`saintrat`) <= `SaintRat`, `Rat`, `>>FeAr<<Rat`, `/k!nG/Rat`, `EroticRP`, `KingRat`, `Saint Rat`, `BagmanJoe`, `Rat(Saint!)`, `R@`, `Bees?`, `[Thief]Rat`, `ConfirmedJoe`
- `+socratez` (`socratez`) <= `#scrtz`, `=scrtz=`, `scrtz`, `scrtz'`, `socratez`, `scrtz[+]`, `scrtz+#`, `vino`, `scrtz1`, `s.c.r.t.z.`
- `+Trickle` (`trickle`) <= `Trickle`, `Trickle-afk`
- `+ward` (`ward`) <= `[CGF]ward[TD]`, `[CGF]wardiale`
- `+)TPA(yakumo` (`yakumo`) <= `yakumo`, `)TPA(yakumo`, `SoSP`, `jackie`, `hien`, `y@k`, `tpa yakumo`, `SoSP 2`, `yak`, `pissflaps`, `[KPR]yakumo`, `wallyak`, `*Sw3*Yakumo`, `duplicity`, `)TPA(yakumo 2`, `yakumo[ILU]`, `yak attack`, `tears`, `hsienko`, `strider`, `yack`, `itadakimasu`, `yakumo 2`, `shin` + per-match `thug` (101 verified yakumo matches: 2024-08-04(23), 2025-02-09(17), 2025-02-23(2), 2025-03-23(9), 2025-04-07(3), 2025-06-15(12), 2025-06-22(7), 2026-01-19(8), 2026-06-06(6), 2026-09-27(14); 18 non-yakumo `thug` matches excluded)

### Pairwise Union Log

- `Joyeuse` + `KING joyeuse` — same core 'joyeuse'
- `Joyeuse` + `)JOY(Joyeuse` — same core 'joyeuse'
- `)TPA(LOUIE68` + `[F^]LOUIE68` — same core 'louie68'
- `)TPA(LOUIE68` + `F^[LOUIE68]` — same core 'louie68'
- `)TPA(LOUIE68` + `F^[LOUIE68` — same core 'louie68'
- `MrDamage` + `[WPK]MrDamage` — same core 'mrdamage'
- `Killa` + `killa` — same core 'killa'
- `Killa` + `Killa 2` — same core 'killa'
- `[OG]KORE` + `[KING]KORE` — same core 'kore'
- `yakumo` + `)TPA(yakumo` — same core 'yakumo'
- `yakumo` + `[KPR]yakumo` — same core 'yakumo'
- `yakumo` + `)TPA(yakumo 2` — same core 'yakumo'
- `yakumo` + `yakumo[ILU]` — same core 'yakumo'
- `yakumo` + `yakumo 2` — same core 'yakumo'
- `SaintRat` + `Saint Rat` — same core 'saintrat'
- `Homem_Sancto` + `homem sancto` — same core 'homemsancto'
- `G()^T` + `G()^T 2` — same core 'gt'
- `Shavargo` + `shavargo` — same core 'shavargo'
- `SoSP` + `SoSP 2` — same core 'sosp'
- `EoEx//CAS` + `EoEx:CAS` — same core 'cas'
- `#scrtz` + `=scrtz=` — same core 'scrtz'
- `#scrtz` + `scrtz` — same core 'scrtz'
- `#scrtz` + `scrtz'` — same core 'scrtz'
- `#scrtz` + `scrtz[+]` — same core 'scrtz'
- `#scrtz` + `scrtz+#` — same core 'scrtz'
- `#scrtz` + `s.c.r.t.z.` — same core 'scrtz'
- `)TPA(CENT` + `)TPA(Cent` — same core 'cent'
- `caleb` + `[TPA]caleb` — same core 'caleb'
- `caleb` + `(TPA)caleb` — same core 'caleb'
- `Rat` + `>>FeAr<<Rat` — same core 'rat'
- `Rat` + `[Thief]Rat` — same core 'rat'
- `(R2R)casperuk` + `(R2R)Casperuk` — same core 'casperuk'
- `(R2R)casperuk` + `)TPA(CASPERuk` — same core 'casperuk'
- `BuTSEx//Joy` + `BuTSeX//Joy` — same core 'joy'
- `URPOK` + `URPOK 2` — same core 'urpok'
- `#scrtz` + `socratez` — verified community alias -> scrtz
- `#scrtz` + `vino` — verified community alias -> scrtz
- `#scrtz` + `scrtz1` — verified community alias -> scrtz
- `Joyeuse` + `joy exotic` — verified community alias -> joyeuse
- `Joyeuse` + `BuTSEx//Joy` — verified community alias -> joyeuse
- `Joyeuse` + `dog` — verified community alias -> joyeuse
- `Joyeuse` + `cliff racer` — verified community alias -> joyeuse
- `Joyeuse` + `[NVIDIA]Joyeu` — verified community alias -> joyeuse
- `Joyeuse` + `(lean(anine` — verified community alias -> joyeuse
- `Centurion1121` + `)TPA(CENT` — verified community alias -> centurion1121
- `beedubchamp` + `[KING]bdub` — verified community alias -> beedubchamp
- `beedubchamp` + `bdubchmp` — verified community alias -> beedubchamp
- `beedubchamp` + `bdbchmp1` — verified community alias -> beedubchamp
- `beedubchamp` + `beedubchump` — verified community alias -> beedubchamp
- `beedubchamp` + `bdbch+#` — verified community alias -> beedubchamp
- `beedubchamp` + `[KPR]beedubch` — verified community alias -> beedubchamp
- `beedubchamp` + `[KPR]beedub` — verified community alias -> beedubchamp
- `SaintRat` + `Rat` — verified community alias -> saintrat
- `SaintRat` + `/k!nG/Rat` — verified community alias -> saintrat
- `SaintRat` + `EroticRP` — verified community alias -> saintrat
- `SaintRat` + `KingRat` — verified community alias -> saintrat
- `SaintRat` + `BagmanJoe` — verified community alias -> saintrat
- `SaintRat` + `Rat(Saint!)` — verified community alias -> saintrat
- `SaintRat` + `R@` — verified community alias -> saintrat
- `SaintRat` + `Bees?` — verified community alias -> saintrat
- `SaintRat` + `ConfirmedJoe` — verified community alias -> saintrat
- `n@m` + `t0@st` — verified community alias -> nam
- `n@m` + `t0aSt` — verified community alias -> nam
- `n@m` + `n@mco` — verified community alias -> nam
- `n@m` + `n@m_brb` — verified community alias -> nam
- `yakumo` + `SoSP` — verified community alias -> yakumo
- `yakumo` + `jackie` — verified community alias -> yakumo
- `yakumo` + `hien` — verified community alias -> yakumo
- `yakumo` + `y@k` — verified community alias -> yakumo
- `yakumo` + `tpa yakumo` — verified community alias -> yakumo
- `yakumo` + `yak` — verified community alias -> yakumo
- `yakumo` + `pissflaps` — verified community alias -> yakumo
- `yakumo` + `wallyak` — verified community alias -> yakumo
- `yakumo` + `*Sw3*Yakumo` — verified community alias -> yakumo
- `yakumo` + `duplicity` — verified community alias -> yakumo
- `yakumo` + `yak attack` — verified community alias -> yakumo
- `yakumo` + `tears` — verified community alias -> yakumo
- `yakumo` + `hsienko` — verified community alias -> yakumo
- `yakumo` + `strider` — verified community alias -> yakumo
- `yakumo` + `yack` — verified community alias -> yakumo
- `yakumo` + `itadakimasu` — verified community alias -> yakumo
- `yakumo` + `shin` — verified community alias -> yakumo
- `EoEx//CASPER` + `EoEx//CAS` — verified community alias -> casper
- `EoEx//CASPER` + `(R2R)G()DF@TH` — verified community alias -> casper
- `EoEx//CASPER` + `(R2R)casperuk` — verified community alias -> casper
- `[OG]KORE` + `Muffie` — verified community alias -> kore
- `[OG]KORE` + `[OG]CRAH` — verified community alias -> kore
- `*Rossi*` + `*Rossi*AFK` — verified community alias -> rossi
- `*Rossi*` + `#93` — verified community alias -> rossi
- `*Rossi*` + `Cheeze` — verified community alias -> rossi
- `Killa` + `Anon3810` — verified community alias -> killa
- `Killa` + `Anon6173` — verified community alias -> killa
- `twins3n` + `anon3423` — verified community alias -> twins3n
- `twins3n` + `Terminator` — verified community alias -> twins3n
- `twins3n` + `JettO` — verified community alias -> twins3n
- `twins3n` + `anon82761` — verified community alias -> twins3n
- `[KPR]dr.xstep` + `yellow line` — verified community alias -> drxstep
- `mb` + `milton bradle` — verified community alias -> mb
- `baggEd` + `Ed` — verified community alias -> bagged
- `baggEd` + `forestEd` — verified community alias -> bagged
- `baggEd` + `gunnEd(IDLE)` — verified community alias -> bagged
- `baggEd` + `xmasEd` — verified community alias -> bagged
- `baggEd` + `powerEd` — verified community alias -> bagged
- `baggEd` + `pinnEd` — verified community alias -> bagged
- `baggEd` + `flaggEd` — verified community alias -> bagged
- `baggEd` + `187'Ed` — verified community alias -> bagged
- `baggEd` + `dEd` — verified community alias -> bagged
- `elfor` + `elfor2` — verified community alias -> elfor
- `BL00DKL0T` + `Bloodklot` — leet core 'bloodklot'
- `Trickle` + `Trickle-afk` — prefix match 'trickle'~'trickleafk'
- `Shock*VC*` + `Shock` — prefix match 'shock'~'shockvc'
- `meetgrub` + `meetgrub1` — prefix match 'meetgrub'~'meetgrubi'
- `Maligned` + `Maligned-PS4` — prefix match 'maligned'~'malignedpsa'
- `elfor` + `eelfor` — custom head male_thug/hlk
- `[CGF]ward[TD]` + `[CGF]wardiale` — custom head male_thug/cgf
- `[TPA]caleb` + `cal` — custom head male_thug/cal

## 5. Movement Tech & Signature Map Trick-Jumps (Phase 1C)

- **Offline `.jbt` trick hints exported:** **2621** recurring human shortcuts across **297** maps (strictly BSP-filtered against `trigger_push`, `trigger_teleport`, `func_plat`/`func_train`, and `CONTENTS_LADDER`).

### Top Movement-Tech Personas (Overspeed >315u/s, Ramp/Curved/Double & Long Gap Jumps)

| Bot Name | `movement_tech` | Overspeed/obs-min | Ramp+Curved+Double/obs-min | Gap/obs-min | Raw Tricks | Obs Min |
| --- | --- | --- | --- | --- | --- | --- |
| `+KUBA18i` | **0.85** | 30.0 | 1.24 | 3.10 | 1318 | 107.5 |
| `+Shambler` | **0.84** | 41.4 | 0.99 | 0.92 | 34 | 7.2 |
| `+elfor` | **0.83** | 25.3 | 1.64 | 1.22 | 6055 | 255.0 |
| `+)TPA(LOUIE68` | **0.77** | 20.3 | 1.62 | 1.41 | 10638 | 556.0 |
| `+baggEd` | **0.73** | 27.1 | 1.14 | 1.04 | 690 | 7.5 |
| `+Centurion112` | **0.67** | 31.7 | 0.91 | 0.74 | 2211 | 49.7 |
| `+j0rpi` | **0.65** | 35.0 | 0.63 | 1.08 | 39 | 15.8 |
| `+[OG]KORE` | **0.65** | 22.3 | 1.10 | 1.10 | 1894 | 148.9 |
| `+ItzSlayR` | **0.64** | 28.0 | 0.95 | 0.75 | 376 | 7.6 |
| `+)TPA(yakumo` | **0.63** | 28.4 | 1.01 | 0.44 | 1875 | 256.5 |
| `+Joyeuse` | **0.63** | 29.0 | 0.92 | 0.64 | 9363 | 1751.5 |
| `+[KING]bdub` | **0.61** | 33.7 | 0.69 | 0.70 | 961 | 43.7 |
| `+Rossi` | **0.61** | 26.2 | 0.98 | 0.61 | 4481 | 562.7 |
| `+socratez` | **0.59** | 32.1 | 0.65 | 0.87 | 637 | 57.1 |
| `+ThunderGoose` | **0.58** | 26.7 | 0.87 | 0.69 | 104 | 11.8 |
| `+caleb` | **0.55** | 26.7 | 0.76 | 0.85 | 35 | 8.8 |
| `+al0` | **0.54** | 30.4 | 0.77 | 0.26 | 125 | 107.6 |
| `+Krypto` | **0.54** | 34.7 | 0.44 | 0.78 | 169 | 5.2 |
| `+G()^T` | **0.53** | 31.6 | 0.58 | 0.70 | 185 | 25.9 |
| `+BLACKIC` | **0.53** | 22.6 | 0.85 | 0.90 | 104 | 13.8 |
| `+)TPA(TITAN` | **0.52** | 29.2 | 0.68 | 0.56 | 4132 | 635.8 |
| `+n@m` | **0.51** | 31.9 | 0.59 | 0.42 | 940 | 499.0 |
| `+TuRNiP` | **0.47** | 22.4 | 0.74 | 0.82 | 341 | 6.6 |
| `+FREDZ` | **0.47** | 24.6 | 0.63 | 0.92 | 46 | 9.3 |
| `+UnKnOwN` | **0.47** | 14.4 | 1.13 | 0.47 | 21 | 8.5 |
| `+Killa` | **0.46** | 23.0 | 0.78 | 0.48 | 1537 | 112.9 |
| `+BONK` | **0.44** | 30.0 | 0.53 | 0.32 | 18 | 6.7 |
| `+SavageKurtai` | **0.43** | 25.0 | 0.64 | 0.44 | 44 | 4.4 |
| `+Corpus_Cal` | **0.42** | 19.9 | 0.62 | 1.07 | 224 | 3.0 |
| `+Phoenix` | **0.40** | 25.5 | 0.59 | 0.30 | 16 | 2.8 |
| `+Trickle` | **0.38** | 23.7 | 0.49 | 0.73 | 395 | 28.3 |
| `+Mr.Thug` | **0.38** | 16.5 | 0.67 | 1.03 | 78 | 19.9 |
| `+Cleopatra` | **0.37** | 21.6 | 0.66 | 0.36 | 99 | 4.0 |
| `+Homem_Sancto` | **0.36** | 16.5 | 0.54 | 1.29 | 253 | 22.4 |
| `+(R2R)CASPER` | **0.35** | 21.1 | 0.49 | 0.84 | 227 | 59.3 |
| `+willyNelson` | **0.35** | 21.7 | 0.56 | 0.48 | 3615 | 620.1 |
| `+hudson` | **0.35** | 26.4 | 0.45 | 0.26 | 470 | 124.5 |
| `+willdeharp` | **0.30** | 10.6 | 0.88 | 0.38 | 80 | 9.9 |
| `+TainT` | **0.30** | 15.9 | 0.64 | 0.50 | 2975 | 480.7 |
| `+MrDamage` | **0.28** | 20.6 | 0.47 | 0.29 | 1318 | 334.4 |
| `+BL00DKL0T` | **0.26** | 21.9 | 0.37 | 0.35 | 508 | 94.4 |
| `+BuLLittSpung` | **0.22** | 20.1 | 0.36 | 0.33 | 5 | 2.4 |
| `+ward` | **0.19** | 20.4 | 0.30 | 0.23 | 23 | 15.7 |
| `+MDK` | **0.15** | 15.5 | 0.28 | 0.55 | 32 | 11.5 |
| `+stigma` | **0.11** | 16.7 | 0.24 | 0.23 | 11 | 6.9 |
| `+Uni` | **0.10** | 17.3 | 0.15 | 0.15 | 2 | 12.1 |
| `+Mr.GoodFinge` | **0.10** | 13.8 | 0.32 | 0.20 | 61 | 70.2 |
| `+SaintRat` | **0.05** | 11.3 | 0.23 | 0.15 | 206 | 75.7 |

### Signature Map Tricks (Spot-Check: `team_dead_things` & `team_combat`)

#### `team_dead_things` (24 tricks)

| Subtype | Takeoff | Apex/Bend | Landing | dz | d2d | Bend | Spd/Vz | N | Near | Performed By |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `curved_ramp` | `(309,168,214)` | `(207,233,285)` | `(129,307,248)` | +34 | 228 | 24° | 309/368 | 36 | `hmg` | `rossi, joyeuse, kore, louie68, elfor, yakumo, socratez, taint` |
| `curved_ramp` | `(-68,230,190)` | `(-23,183,261)` | `(59,263,248)` | +59 | 131 | 115° | 320/369 | 37 | `hmg` | `joyeuse, louie68, elfor, n_m, yakumo, killa, thundergoose, socratez` |
| `curved_ramp` | `(250,183,244)` | `(241,275,320)` | `(362,296,323)` | +79 | 159 | 130° | 283/380 | 11 | `cooling` | `yakumo` |
| `curved_ramp` | `(490,-874,187)` | `(443,-847,248)` | `(388,-906,244)` | +57 | 106 | 87° | 307/352 | 26 | `bazooka` | `joyeuse, rossi, louie68, elfor, killa` |
| `curved_ramp` | `(200,-823,245)` | `(203,-920,316)` | `(106,-942,323)` | +78 | 152 | 118° | 331/322 | 6 | `cooling` | `yakumo` |
| `ramp` | `(-611,-326,180)` | `(-455,-313,263)` | `(-430,-313,260)` | +80 | 182 | 9° | 309/353 | 44 | `none` | `louie68, taint, elfor, bagged, titan, socratez, centurion112, casper` |
| `ramp` | `(123,-799,206)` | `(189,-845,265)` | `(257,-890,252)` | +47 | 162 | 31° | 220/318 | 23 | `bazooka` | `louie68, mdk, joyeuse, elfor, n_m, thundergoose, bagged, centurion112` |
| `ramp` | `(116,-806,203)` | `(219,-885,285)` | `(289,-997,248)` | +45 | 259 | 22° | 320/358 | 14 | `bazooka` | `louie68, centurion112` |
| `ramp` | `(-235,-293,331)` | `(-103,-225,416)` | `(-102,-224,416)` | +85 | 150 | 3° | 330/369 | 19 | `none` | `louie68, elfor, yakumo, casper, trickle, rossi, bagged, bdub` |
| `ramp` | `(-47,255,177)` | `(-23,150,254)` | `(23,120,251)` | +74 | 152 | 41° | 302/370 | 18 | `none` | `louie68, elfor, taint, joyeuse, rossi` |

#### `team_combat` (24 tricks)

| Subtype | Takeoff | Apex/Bend | Landing | dz | d2d | Bend | Spd/Vz | N | Near | Performed By |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `curved_ramp` | `(-303,-936,46)` | `(-235,-875,131)` | `(-128,-915,120)` | +74 | 176 | 91° | 336/375 | 498 | `hmg` | `joyeuse, rossi, n_m, elfor, kore, killa, hudson, yakumo` |
| `curved_ramp` | `(734,292,50)` | `(705,364,135)` | `(797,420,128)` | +78 | 142 | 112° | 335/372 | 503 | `hmg` | `joyeuse, rossi, hudson, n_m, killa, casper, yakumo, elfor` |
| `strafe` | `(585,297,135)` | `(697,345,188)` | `(813,410,128)` | -7 | 255 | 20° | 305/312 | 239 | `hmg` | `titan, louie68, willynelson, mrdamage, joyeuse, n_m, bl00dkl0t, kuba18i` |
| `ramp` | `(-57,370,0)` | `(50,348,60)` | `(59,349,61)` | +61 | 118 | 12° | 303/255 | 70 | `armor` | `joyeuse, killa, titan, yakumo, elfor, taint, willynelson, louie68` |
| `strafe` | `(-318,-751,120)` | `(-250,-812,152)` | `(-127,-920,120)` | -0 | 255 | 34° | 334/309 | 61 | `hmg` | `willynelson, mrdamage, louie68, rossi, yakumo, kore, n_m, centurion112` |
| `ramp` | `(905,129,0)` | `(979,49,55)` | `(984,41,56)` | +56 | 118 | 13° | 310/248 | 156 | `none` | `joyeuse, louie68, n_m, titan, taint, centurion112, elfor, yakumo` |
| `ramp` | `(949,-516,0)` | `(976,-404,57)` | `(982,-390,56)` | +56 | 131 | 10° | 307/252 | 100 | `tommy` | `rossi, taint, joyeuse, elfor, kore, killa, yakumo, bl00dkl0t` |
| `curved_ramp` | `(-304,-975,5)` | `(-310,-831,136)` | `(-373,-724,120)` | +116 | 260 | 45° | 312/391 | 63 | `shotgun` | `willynelson, mrdamage, titan, louie68, j0rpi, centurion112, kore, taint` |
| `curved_ramp` | `(673,-601,241)` | `(602,-493,278)` | `(588,-359,225)` | -16 | 256 | 36° | 324/241 | 17 | `cooling` | `titan, louie68, killa, elfor, yakumo` |
| `ramp` | `(584,309,133)` | `(716,362,221)` | `(725,370,220)` | +87 | 154 | 5° | 305/285 | 19 | `hmg` | `titan, louie68, joyeuse, mrdamage, bl00dkl0t, willynelson` |


## 6. Crash Squad 0.6 Isolated Demo Profiles (Phase 2 — Strict Mode Isolation)

- **Archives scanned:** `crash\demos` + `crash_xmas\demos` + `crash_classic\demos` (117 `.dm2` files, 117 parsed, 0 errors)
- **Valid Crash matches:** **557** (**370** Bomb, **180** VIP, **7** Crash DM; newest date: **2026-12-16**; 0% mixed into DM/Bagman stats)

| Bot Name | Crash Matches | Raw/SoS K/D | `cr_skill` | Agg / Pat | Plant / Defuse | Top Crash Weapons | VIP (Caut / Pace / Agg) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `+willdeharp` | 328 | 2.12/1.93 | **1.28** | 0.74/0.54 | 0.81/0.64 | m4a1(65%), dragunov(30%), awsm(4%) | 0.63/0.94/0.45 |
| `+BL00DKL0T` | 4 | 2.20/1.66 | **1.19** | 0.51/0.61 | 0.32/0.60 | m4a1(73%), uzi(17%), dragunov(8%) | 0.58/0.92/0.37 |
| `+socratez` | 10 | 1.08/1.07 | **1.16** | 0.62/0.49 | 0.69/0.38 | dragunov(45%), m4a1(36%), shotgun(7%) | 0.58/0.92/0.37 |
| `+TuRNiP` | 56 | 1.62/1.35 | **1.13** | 0.47/0.56 | 0.49/0.44 | dragunov(49%), m4a1(46%), awsm(2%) | 0.60/0.93/0.39 |
| `+Joyeuse` | 508 | 1.37/1.30 | **1.13** | 0.55/0.59 | 0.71/0.90 | m4a1(49%), dragunov(28%), awsm(11%) | 0.66/1.02/0.30 |
| `+Krypto` | 85 | 1.31/1.27 | **1.11** | 0.57/0.48 | 0.44/0.52 | m4a1(66%), dragunov(29%), awsm(3%) | 0.52/0.99/0.28 |
| `+ItzSlayR` | 10 | 1.13/1.04 | **1.10** | 0.51/0.56 | 0.42/0.41 | m4a1(48%), dragunov(37%), awsm(4%) | 0.56/0.96/0.34 |
| `+hudson` | 55 | 0.95/1.01 | **1.09** | 0.54/0.57 | 0.59/0.39 | dragunov(41%), m4a1(38%), uzi(10%) | 0.59/0.94/0.34 |
| `+Killa` | 125 | 1.14/1.11 | **1.08** | 0.41/0.58 | 0.61/0.45 | m4a1(60%), dragunov(30%), awsm(4%) | 0.64/0.86/0.25 |
| `+)TPA(LOUIE68` | 17 | 1.35/1.10 | **1.07** | 0.60/0.49 | 0.31/0.57 | m4a1(93%), dragunov(5%), awsm(1%) | 0.64/0.95/0.43 |
| `+ThunderGoose` | 17 | 1.10/1.05 | **1.06** | 0.74/0.50 | 0.40/0.50 | m4a1(69%), dragunov(24%), awsm(3%) | 0.58/1.18/0.42 |
| `+SaintRat` | 318 | 1.12/1.04 | **1.05** | 0.53/0.62 | 0.49/0.46 | m4a1(61%), dragunov(35%), awsm(1%) | 0.58/1.00/0.29 |
| `+elfor` | 494 | 0.94/0.96 | **1.03** | 0.73/0.51 | 0.90/0.23 | dragunov(66%), m4a1(14%), uzi(8%) | 0.50/1.14/0.49 |
| `+)TPA(TITAN` | 205 | 0.96/0.92 | **1.02** | 0.58/0.54 | 0.29/0.60 | m4a1(76%), shotgun(10%), dragunov(6%) | 0.57/0.82/0.34 |
| `+n@m` | 52 | 0.86/0.90 | **1.01** | 0.53/0.44 | 0.78/0.27 | dragunov(57%), m4a1(26%), uzi(11%) | 0.44/0.90/0.43 |
| `+[KING]bdub` | 404 | 0.97/0.92 | **1.01** | 0.47/0.53 | 0.55/0.68 | m4a1(58%), dragunov(36%), awsm(2%) | 0.54/0.89/0.34 |
| `+baggEd` | 23 | 0.86/0.93 | **1.01** | 0.56/0.61 | 0.45/0.40 | m4a1(50%), dragunov(34%), uzi(4%) | 0.56/0.98/0.35 |
| `+Trickle` | 230 | 0.94/0.89 | **1.00** | 0.64/0.49 | 0.58/0.60 | m4a1(57%), dragunov(37%), awsm(3%) | 0.61/1.01/0.29 |
| `+[OG]KORE` | 100 | 0.83/0.89 | **1.00** | 0.60/0.47 | 0.59/0.29 | dragunov(73%), m4a1(21%), uzi(3%) | 0.66/0.90/0.32 |
| `+G()^T` | 27 | 0.75/0.78 | **0.99** | 0.42/0.55 | 0.40/0.49 | m4a1(70%), dragunov(20%), awsm(3%) | 0.60/0.93/0.43 |
| `+SavageKurtai` | 7 | 0.88/0.96 | **0.99** | 0.57/0.53 | 0.42/0.41 | m4a1(52%), dragunov(34%), shotgun(5%) | 0.58/0.93/0.40 |
| `+(R2R)CASPER` | 20 | 0.80/0.83 | **0.98** | 0.57/0.48 | 0.44/0.30 | dragunov(47%), m4a1(37%), uzi(8%) | 0.61/0.83/0.47 |
| `+Cleopatra` | 51 | 0.65/0.71 | **0.97** | 0.44/0.54 | 0.65/0.32 | dragunov(69%), m4a1(15%), shotgun(13%) | 0.59/0.92/0.35 |
| `+al0` | 1 | 1.09/0.94 | **0.97** | 0.46/0.48 | 0.37/0.51 | m4a1(64%), dragunov(17%), mp5(14%) | 0.58/0.92/0.37 |
| `+)TPA(yakumo` | 61 | 0.67/0.68 | **0.96** | 0.62/0.47 | 0.72/0.31 | m4a1(53%), dragunov(34%), shotgun(12%) | 0.52/0.84/0.42 |
| `+caleb` | 7 | 0.61/0.71 | **0.95** | 0.43/0.44 | 0.31/0.64 | m4a1(86%), dragunov(9%), grenade(2%) | 0.58/0.92/0.37 |
| `+KUBA18i` | 67 | 0.66/0.68 | **0.94** | 0.61/0.44 | 0.90/0.26 | dragunov(64%), m4a1(26%), shotgun(6%) | 0.64/1.17/0.29 |
| `+Mr.GoodFinge` | 24 | 0.48/0.54 | **0.88** | 0.57/0.42 | 0.64/0.28 | dragunov(69%), m4a1(30%), awsm(0%) | 0.53/1.00/0.53 |
| `+Centurion112` | 242 | 0.45/0.49 | **0.86** | 0.65/0.49 | 0.33/0.44 | m4a1(49%), dragunov(23%), shotgun(19%) | 0.58/0.99/0.36 |
| `+MrDamage` | 251 | 0.43/0.44 | **0.83** | 0.44/0.45 | 0.90/0.40 | dragunov(48%), m4a1(41%), uzi(5%) | 0.53/0.93/0.33 |

### Crash Handle Mappings Applied

- `MrDamage` <= `MrDamage 2`
- `SaintRat` <= `[KING]Rat`
- `Spike` <= `{NK}Spike*`
- `TITAN` <= `(ACE) TITAN`, `)TBH(TITAN`
- `Trickle` <= `[KING]Trickle`
- `bdub` <= `beedubAFK`
- `caleb` <= `[TPA]cal`
