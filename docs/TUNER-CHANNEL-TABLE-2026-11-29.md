# UB320-i ISDB-T channel table recovered from the KWorld driver

Static analysis of the x64 `KWORLD_UB320i.sys` frequency-selection routine at VA `0x1A78C` identifies a 56-record table in `.data`:

- x64 file offset: `0x17610` (VA `0x27610`)
- x86 file offset: `0x13F08`
- Record size: 12 bytes
- Record layout: 32-bit channel number, 32-bit frequency in kHz, two channel-specific bytes, two trailing zero bytes
- The complete 672-byte table is byte-identical in the x86 and x64 driver binaries.

The routine scans the records and selects a channel when the requested frequency is within 1,000 kHz of the stored center frequency. The table spans Japanese ISDB-T UHF channels 13–68, with 6 MHz spacing.

| Channel | Center frequency (kHz) | Byte A | Byte B |
|---:|---:|---:|---:|
| 13 | 473000 | `67` | `A0` |
| 14 | 479000 | `68` | `F0` |
| 15 | 485000 | `6A` | `40` |
| 16 | 491000 | `6B` | `90` |
| 17 | 497000 | `6C` | `E0` |
| 18 | 503000 | `6E` | `30` |
| 19 | 509000 | `6F` | `80` |
| 20 | 515000 | `70` | `D0` |
| 21 | 521000 | `72` | `20` |
| 22 | 527000 | `73` | `70` |
| 23 | 533000 | `74` | `C0` |
| 24 | 539000 | `76` | `10` |
| 25 | 545000 | `77` | `60` |
| 26 | 551000 | `78` | `B0` |
| 27 | 557000 | `7A` | `00` |
| 28 | 563000 | `7B` | `50` |
| 29 | 569000 | `7C` | `A0` |
| 30 | 575000 | `7D` | `F0` |
| 31 | 581000 | `7F` | `40` |
| 32 | 587000 | `80` | `90` |
| 33 | 593000 | `81` | `E0` |
| 34 | 599000 | `83` | `30` |
| 35 | 605000 | `84` | `80` |
| 36 | 611000 | `85` | `D0` |
| 37 | 617000 | `87` | `20` |
| 38 | 623000 | `88` | `70` |
| 39 | 629000 | `89` | `C0` |
| 40 | 635000 | `8B` | `10` |
| 41 | 641000 | `8C` | `60` |
| 42 | 647000 | `8D` | `B0` |
| 43 | 653000 | `8F` | `00` |
| 44 | 659000 | `90` | `50` |
| 45 | 665000 | `91` | `A0` |
| 46 | 671000 | `92` | `F0` |
| 47 | 677000 | `94` | `40` |
| 48 | 683000 | `95` | `90` |
| 49 | 689000 | `96` | `E0` |
| 50 | 695000 | `98` | `30` |
| 51 | 701000 | `99` | `80` |
| 52 | 707000 | `9A` | `D0` |
| 53 | 713000 | `9C` | `20` |
| 54 | 719000 | `9D` | `70` |
| 55 | 725000 | `9E` | `C0` |
| 56 | 731000 | `A0` | `10` |
| 57 | 737000 | `A1` | `60` |
| 58 | 743000 | `A2` | `B0` |
| 59 | 749000 | `A4` | `00` |
| 60 | 755000 | `A5` | `50` |
| 61 | 761000 | `A6` | `A0` |
| 62 | 767000 | `A7` | `F0` |
| 63 | 773000 | `A9` | `40` |
| 64 | 779000 | `AA` | `90` |
| 65 | 785000 | `AB` | `E0` |
| 66 | 791000 | `AD` | `30` |
| 67 | 797000 | `AE` | `80` |
| 68 | 803000 | `AF` | `D0` |

## How the driver consumes the table

The x64 routine at VA `0x1A78C`:

1. Searches the table for the requested frequency, accepting a difference of up to `±1000 kHz`.
2. Loads the two channel-specific bytes from record offsets `+8` and `+9`.
3. Calls a shared helper three times with register selectors `5`, `6`, and `7`. The first value is the constant `0x70`; the second and third values come from the selected table record.
4. Serializes access with a global flag and uses a 30 ms delay in the sequence.

This is strong static evidence for a three-register tuner programming sequence and the exact 56-entry frequency table. The helper's USB control path is still being reconciled with the capture: the x64 disassembly's `bRequest=0x14` builder sets `wIndex=0`, while the captured `bRequest=0x14` packets reported earlier have `wIndex=1`. The shared control helper also marks its transfer as IN, so the table bytes' exact on-wire serialization must not yet be described as a proven OUT payload. Keep the channel table separate from any implementation until that direction/index discrepancy is resolved.

No driver was executed and no hardware was accessed during this extraction.
