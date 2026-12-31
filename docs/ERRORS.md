# Errors and codes

`n` is the battery (1 or 2). The screen shows the code to the left of each message. These are this
display's own codes, not Epoch's. "Wakes" means the alert turns a sleeping screen on.
The limits come from ratings retailers publish or are our own choices, not an Epoch datasheet.

## Charge

| Code | Screen says | When | Level | Wakes |
|---|---|---|---|---|
| C1 | BAT n: Low charge | under 20% | warning | yes |
| C2 | BAT n: Critically low | under 10% | critical | yes |
| C3 | BAT n: Full, unplug the charger | 99% or more and charging | info | no |
| C4 | Batteries uneven | more than 10% apart, at rest, 30 s | warning | no |

## Temperature

| Code | Screen says | When | Level | Wakes |
|---|---|---|---|---|
| T1 | BAT n: Running hot | over 122°F, not charging | warning | yes |
| T2 | BAT n: Overheating | over 140°F, not charging | critical | yes |
| T3 | BAT n: Hot while charging | over 113°F, charging | warning | yes |
| T4 | BAT n: Too hot to charge | over 131°F, charging | critical | yes |
| T5 | BAT n: Very cold | under 14°F, not charging | warning | yes |
| T6 | BAT n: Too cold to drive | under -4°F, not charging | critical | yes |
| T7 | BAT n: Too cold to charge | 14°F to 32°F, not charging | info | no |
| T8 | BAT n: Charging when frozen | under 32°F, charging | critical | yes |

## Current

| Code | Screen says | When (per battery) | Level | Wakes |
|---|---|---|---|---|
| A1 | BAT n: High current | over 60 A for 30 s | warning | yes |
| A2 | BAT n: Current over limit | over 100 A for 10 s | critical | yes |
| A3 | BAT n: Charging too fast | over 32 A for 10 s | warning | yes |

## Voltage and cells

| Code | Screen says | When | Level | Wakes |
|---|---|---|---|---|
| V1 | BAT n: Cell # overvoltage | over 3.65 V | warning | yes |
| V2 | BAT n: Cell # overvoltage | over 3.75 V | critical | yes |
| V3 | BAT n: Cell # low | under 2.80 V for 10 s | warning | yes |
| V4 | BAT n: Cell # low | under 2.50 V for 10 s | critical | yes |
| V5 | BAT n: Cells uneven | over 0.10 V apart, at rest and under 95%, 30 s | warning | yes |
| V6 | BAT n: Cells uneven | over 0.30 V apart, at rest and under 95%, 30 s | critical | yes |
| V7 | BAT n: Overvoltage | over 58.4 V | warning | yes |
| V8 | BAT n: Overvoltage | over 60 V | critical | yes |
| V9 | BAT n: Undervoltage | under 44.8 V for 10 s | warning | yes |
| V10 | BAT n: Undervoltage | under 42 V for 10 s | critical | yes |

## Connection and data

| Code | Screen says | When | Level | Wakes |
|---|---|---|---|---|
| L1 | Bluetooth module not found | never connected since power up | warning | no |
| L2 | Bluetooth connection lost | was connected, then dropped | warning | no |
| L3 | Module linked, no readings yet | connected, neither battery answers | warning | no |
| L4 | BAT n: No readings | one battery silent | warning | no |
| L5 | BAT n: Unreadable data | replies make no sense for 12 s | warning | no |

## SD card and display

| Code | Screen says | When | Level | Wakes |
|---|---|---|---|---|
| D1 | SD card problem, history not saving | card missing or a write failed | info | no |
| D2 | SD card almost full | under 200 MB free when the card is opened | info | no |
| D3 | Display restarted after a crash | shown for the first minute | info | no |
| D4 | Display restarted: it froze | shown for the first minute | info | no |
| D5 | Display restarted: power dipped | shown for the first minute | info | no |
| D6 | Display is low on memory | under 10 KB free | warning | no |

Unless a time is given, a condition must last 5 s to show. It clears 10 s after it goes away.
C4, V5 and V6 are only rechecked at rest (V5 and V6 also below 95%), so they stay up until then.

## Other text on the screen (not alerts)

| Screen says | Meaning |
|---|---|
| NO LINK | not connected to the module |
| looking for the battery module | still searching |
| no readings from the batteries yet | connected, waiting for data |
| BAT n only | just one battery is reporting |
| All systems normal | no active alerts |
| +N more alerts | more alerts than fit; the most serious are shown |
| -- | no value to show |
| No drive recorded yet | nothing on the card to summarize |
| No SD card: drives are not saved | Drive page without a card |
| demo data has no history | demo build, not real data |
| Drive for a minute and the summary appears here | no drive long enough yet |

## What is not covered

The module's own protection flags are not decoded. If the battery's BMS cuts power or trips on a
short circuit, the screen will not name it.
