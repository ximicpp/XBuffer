# Realistic RPG & iso-byte structural complexity summary (median of 9 processes)

- `byte_serializable: flat_item=1 flat_item_pair=0 flat_pos=1 flat_skill=1 | rich_item=0 rich_equip=0 rich_quest=0`
- `containers/strings count: Flat-3KB=14, Rich-3KB=107, Flat-12KB=38, Rich-12KB=373`

## 1A. L1d-resident iso-byte (3 KB): Flat-3KB vs Rich-3KB (`trusted_reuse`, ns)

| Library | Flat-3KB | Rich-3KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 56.7 | 100.5 | 1.77x | 1.0x | 1.0x | 111.2 | 1.0x | 139.2 | 1.0x |
| zpp::bits | 341.9 | 1,345.6 | 3.94x | 6.0x | 13.4x | 1,850.3 | 16.6x | 2,544.0 | 18.3x |
| FlatBuffers | 464.1 | 2,565.1 | 5.53x | 8.2x | 25.5x | 3,075.0 | 27.7x | 4,390.6 | 31.5x |
| cista raw | 565.7 | 1,213.1 | 2.14x | 10.0x | 12.1x | 1,263.2 | 11.4x | 1,386.2 | 10.0x |
| cista offset | 583.9 | 1,111.3 | 1.90x | 10.3x | 11.1x | 1,147.2 | 10.3x | 1,283.4 | 9.2x |
| Cap'n Proto | 1,300.3 | 2,133.2 | 1.64x | 22.9x | 21.2x | 2,334.7 | 21.0x | 3,515.7 | 25.3x |
| MessagePack | 4,744.2 | 5,430.6 | 1.14x | 83.7x | 54.0x | 5,614.3 | 50.5x | 6,713.9 | 48.2x |
| Protocol Buffers | 6,066.7 | 6,815.6 | 1.12x | 107.0x | 67.8x | 7,106.0 | 63.9x | 8,945.9 | 64.3x |

## 1B. Commercial character (12 KB): Flat-12KB vs Rich-12KB (`trusted_reuse`, ns)

| Library | Flat-12KB | Rich-12KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 282.8 | 458.9 | 1.62x | 1.0x | 1.0x | 440.6 | 1.0x | 475.8 | 1.0x |
| zpp::bits | 1,162.1 | 5,080.7 | 4.37x | 4.1x | 11.1x | 6,684.2 | 15.2x | 8,823.8 | 18.5x |
| FlatBuffers | 1,642.4 | 9,772.9 | 5.95x | 5.8x | 21.3x | 11,320.9 | 25.7x | 15,123.6 | 31.8x |
| cista raw | 2,140.7 | 4,606.7 | 2.15x | 7.6x | 10.0x | 4,753.5 | 10.8x | 4,954.4 | 10.4x |
| cista offset | 2,216.7 | 4,398.2 | 1.98x | 7.8x | 9.6x | 4,423.6 | 10.0x | 4,690.9 | 9.9x |
| Cap'n Proto | 4,671.3 | 7,675.5 | 1.64x | 16.5x | 16.7x | 8,500.1 | 19.3x | 13,122.3 | 27.6x |
| MessagePack | 16,619.3 | 19,855.8 | 1.19x | 58.8x | 43.3x | 19,358.6 | 43.9x | 24,138.9 | 50.7x |
| Protocol Buffers | 24,935.1 | 28,737.8 | 1.15x | 88.2x | 62.6x | 29,996.9 | 68.1x | 36,221.2 | 76.1x |

## 2. Server-to-server handoff (`Receive -> Mutate -> Send`, 16 varied players) & In-place `rw_rich` (ns)

| Library | Rich-3KB hop (trusted) | ratio | Rich-3KB hop (checked) | Rich-12KB hop (trusted) | ratio | Rich-12KB hop (checked) | ratio | Rich-12KB rw_rich |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 188.9 | 1.0x | 803.7 | 521.6 | 1.0x | 2,556.3 | 1.0x | 76.9 |
| zpp::bits | 1,675.3 | 8.9x | 1,675.3 | 5,425.6 | 10.4x | 5,425.6 | 2.1x | 256.6 |
| FlatBuffers | 3,243.0 | 17.2x | 3,694.8 | 11,685.7 | 22.4x | 13,278.4 | 5.2x | - |
| cista raw | 1,561.3 | 8.3x | 3,972.4 | 5,271.7 | 10.1x | 14,202.0 | 5.6x | 301.6 |
| cista offset | 1,482.5 | 7.8x | 4,063.0 | 5,075.7 | 9.7x | 14,585.3 | 5.7x | 380.1 |
| Cap'n Proto | 2,565.9 | 13.6x | 2,565.9 | 8,799.6 | 16.9x | 8,799.6 | 3.4x | - |
| MessagePack | 5,970.6 | 31.6x | 5,970.6 | 19,712.6 | 37.8x | 19,712.6 | 7.7x | - |
| Protocol Buffers | 7,376.3 | 39.0x | 7,376.3 | 29,866.4 | 57.3x | 29,866.4 | 11.7x | 260.7 |

## 3. Equal-check tier: `checked_reuse`, `varied_checked`, and `fresh_checked` (ns)

| Library | Rich-3KB checked | Rich-3KB varied | Rich-3KB fresh | Rich-12KB checked | Rich-12KB varied | ratio | Rich-12KB fresh | ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 623.9 | 657.6 | 704.5 | 2,191.2 | 2,210.9 | 1.0x | 2,403.4 | 1.0x |
| zpp::bits | 1,345.6 | 1,850.3 | 2,544.0 | 5,080.7 | 6,684.2 | 3.0x | 8,823.8 | 3.7x |
| FlatBuffers | 3,002.7 | 3,502.9 | 4,822.1 | 11,138.7 | 12,969.4 | 5.9x | 16,493.5 | 6.9x |
| cista raw | 3,357.8 | 3,636.4 | 3,565.3 | 12,624.8 | 13,525.4 | 6.1x | 13,021.1 | 5.4x |
| cista offset | 3,464.6 | 3,734.5 | 3,651.1 | 13,031.0 | 13,985.9 | 6.3x | 13,429.0 | 5.6x |
| Cap'n Proto | 2,133.2 | 2,334.7 | 3,515.7 | 7,675.5 | 8,500.1 | 3.8x | 13,122.3 | 5.5x |
| MessagePack | 5,430.6 | 5,614.3 | 6,713.9 | 19,855.8 | 19,358.6 | 8.8x | 24,138.9 | 10.0x |
| Protocol Buffers | 6,815.6 | 7,106.0 | 8,945.9 | 28,737.8 | 29,996.9 | 13.6x | 36,221.2 | 15.1x |

## 4. XBuffer on a trusted link: a message that was changed, one that was only filled, and the compact form (ns)

| Workload | Variant | wire_raw / zstd3 | send_only | recv_trusted | trusted_reuse | varied_reuse | fresh_trusted | hop_trusted |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | XBuffer | 5,216 / 3,155 | 49.4 | 49.8 | 100.5 | 111.2 | 139.2 | 188.9 |
| Rich-3KB | XBuffer (as filled) | 5,608 / 3,076 | 52.9 | 53.0 | 107.5 | 136.6 | 153.2 | 632.8 |
| Rich-3KB | XBuffer (compact) | 4,376 / 3,040 | 483.0 | 42.1 | 530.8 | 571.5 | 624.7 | 716.1 |
| Rich-12KB | XBuffer | 18,984 / 11,305 | 256.5 | 310.2 | 458.9 | 440.6 | 475.8 | 521.6 |
| Rich-12KB | XBuffer (as filled) | 18,992 / 11,082 | 252.2 | 309.1 | 465.8 | 478.4 | 480.2 | 1,936.3 |
| Rich-12KB | XBuffer (compact) | 16,248 / 10,868 | 1,584.6 | 170.8 | 1,915.1 | 1,905.3 | 2,093.6 | 2,252.6 |

## 5. Wire sizes (raw / zstd-3 bytes) and send/recv split (ns)

| Library | Flat-3KB raw/z3 | Rich-3KB raw/z3 | Flat-12KB raw/z3 | Rich-12KB raw/z3 | Rich-3KB send/recv_t/recv_c | Rich-12KB send/recv_t/recv_c |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 3,056/2,971 | 5,216/3,155 | 13,624/11,678 | 18,984/11,305 | 49.4/49.8/131.2 | 256.5/310.2/481.4 |
| zpp::bits | 2,916/2,926 | 3,141/2,704 | 11,460/11,470 | 11,860/9,830 | 614.1/-/365.0 | 2,286.1/-/1,403.6 |
| FlatBuffers | 3,680/3,139 | 4,584/3,282 | 14,240/11,954 | 16,416/11,541 | 2,170.9/359.7/784.2 | 8,214.7/1,346.8/2,830.7 |
| cista raw | 3,216/2,991 | 5,027/3,092 | 12,336/11,496 | 18,450/11,137 | 1,031.8/171.2/2,293.8 | 3,998.0/617.2/8,568.6 |
| cista offset | 3,216/2,991 | 5,027/3,092 | 12,336/11,577 | 18,450/11,157 | 1,049.1/48.8/2,373.7 | 4,110.6/261.9/8,880.6 |
| Cap'n Proto | 3,656/3,129 | 4,432/3,036 | 14,120/11,922 | 16,384/10,783 | 814.2/-/1,305.7 | 2,990.8/-/4,784.6 |
| MessagePack | 3,542/3,390 | 3,258/2,977 | 13,974/13,211 | 12,515/11,029 | 2,083.9/-/3,115.3 | 7,302.7/-/12,114.8 |
| Protocol Buffers | 4,092/3,806 | 3,587/3,355 | 16,149/14,635 | 13,889/12,245 | 1,338.2/-/5,336.2 | 5,284.9/-/22,670.9 |

## 6. Read-only zero-copy view (send + view without unpack, ns)

| Workload | Tier | XBuffer | FlatBuffers | cista raw | cista offset | Cap'n Proto |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | `view_admit` | 51.5 | 2,155.8 | 1,160.8 | 1,044.4 | - |
| Rich-3KB | `view_bounds` | 564.5 | 2,581.8 | 3,332.6 | 3,426.4 | 856.0 |
| Rich-12KB | `view_admit` | 195.3 | 8,128.6 | 4,397.3 | 4,137.4 | - |
| Rich-12KB | `view_bounds` | 1,946.5 | 9,580.0 | 12,515.5 | 12,875.5 | 3,002.9 |
