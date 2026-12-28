# Realistic RPG & iso-byte structural complexity summary (median of 9 processes)

- `byte_serializable: flat_item=1 flat_item_pair=0 flat_pos=1 flat_skill=1 | rich_item=0 rich_equip=0 rich_quest=0`
- `containers/strings count: Flat-3KB=14, Rich-3KB=107, Flat-12KB=38, Rich-12KB=373`

## 1A. L1d-resident iso-byte (3 KB): Flat-3KB vs Rich-3KB (`trusted_reuse`, ns)

| Library | Flat-3KB | Rich-3KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 74.9 | 106.0 | 1.42x | 1.0x | 1.0x | 136.5 | 1.0x | 189.5 | 1.0x |
| zpp::bits | 444.3 | 1,094.9 | 2.46x | 5.9x | 10.3x | 1,680.4 | 12.3x | 6,674.6 | 35.2x |
| FlatBuffers | 767.0 | 4,376.3 | 5.71x | 10.2x | 41.3x | 5,102.9 | 37.4x | 9,441.8 | 49.8x |
| cista raw | 788.3 | 1,841.4 | 2.34x | 10.5x | 17.4x | 1,863.2 | 13.6x | 2,186.2 | 11.5x |
| cista offset | 793.6 | 1,700.5 | 2.14x | 10.6x | 16.0x | 1,733.3 | 12.7x | 2,101.1 | 11.1x |
| Cap'n Proto | 2,721.5 | 4,546.3 | 1.67x | 36.3x | 42.9x | 5,143.8 | 37.7x | 9,207.3 | 48.6x |
| MessagePack | 6,989.0 | 6,867.4 | 0.98x | 93.3x | 64.8x | 8,268.8 | 60.6x | 11,239.5 | 59.3x |
| Protocol Buffers | 9,951.7 | 12,387.7 | 1.24x | 132.9x | 116.9x | 14,118.2 | 103.4x | 21,253.8 | 112.2x |

## 1B. Commercial character (12 KB): Flat-12KB vs Rich-12KB (`trusted_reuse`, ns)

| Library | Flat-12KB | Rich-12KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 168.6 | 390.1 | 2.31x | 1.0x | 1.0x | 476.8 | 1.0x | 503.4 | 1.0x |
| zpp::bits | 1,472.6 | 3,565.4 | 2.42x | 8.7x | 9.1x | 6,934.5 | 14.5x | 20,407.4 | 40.5x |
| FlatBuffers | 2,583.9 | 15,186.1 | 5.88x | 15.3x | 38.9x | 20,725.0 | 43.5x | 31,537.2 | 62.6x |
| cista raw | 2,787.7 | 6,394.1 | 2.29x | 16.5x | 16.4x | 6,651.1 | 13.9x | 6,783.6 | 13.5x |
| cista offset | 2,815.4 | 6,080.8 | 2.16x | 16.7x | 15.6x | 6,339.6 | 13.3x | 6,490.8 | 12.9x |
| Cap'n Proto | 9,406.0 | 16,477.3 | 1.75x | 55.8x | 42.2x | 19,823.5 | 41.6x | 35,290.6 | 70.1x |
| MessagePack | 27,455.4 | 24,380.5 | 0.89x | 162.8x | 62.5x | 29,021.2 | 60.9x | 40,232.7 | 79.9x |
| Protocol Buffers | 45,655.2 | 48,492.8 | 1.06x | 270.8x | 124.3x | 61,675.7 | 129.4x | 84,003.2 | 166.9x |

## 2. Server-to-server handoff (`Receive -> Mutate -> Send`, 16 varied players) & In-place `rw_rich` (ns)

| Library | Rich-3KB hop (trusted) | ratio | Rich-3KB hop (checked) | Rich-12KB hop (trusted) | ratio | Rich-12KB hop (checked) | ratio | Rich-12KB rw_rich |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 254.3 | 1.0x | 1,092.5 | 602.1 | 1.0x | 3,027.2 | 1.0x | 139.7 |
| zpp::bits | 1,986.6 | 7.8x | 1,986.6 | 7,855.0 | 13.0x | 7,855.0 | 2.6x | 344.9 |
| FlatBuffers | 5,525.0 | 21.7x | 6,925.2 | 21,399.4 | 35.5x | 25,549.1 | 8.4x | - |
| cista raw | 2,344.9 | 9.2x | 6,906.4 | 7,823.9 | 13.0x | 23,779.7 | 7.9x | 348.8 |
| cista offset | 2,302.9 | 9.1x | 7,561.5 | 7,684.5 | 12.8x | 25,383.3 | 8.4x | 394.4 |
| Cap'n Proto | 5,510.0 | 21.7x | 5,510.0 | 20,882.4 | 34.7x | 20,882.4 | 6.9x | - |
| MessagePack | 8,078.1 | 31.8x | 8,078.1 | 29,785.5 | 49.5x | 29,785.5 | 9.8x | - |
| Protocol Buffers | 14,782.9 | 58.1x | 14,782.9 | 60,834.7 | 101.0x | 60,834.7 | 20.1x | 331.2 |

## 3. Equal-check tier: `checked_reuse`, `varied_checked`, and `fresh_checked` (ns)

| Library | Rich-3KB checked | Rich-3KB varied | Rich-3KB fresh | Rich-12KB checked | Rich-12KB varied | ratio | Rich-12KB fresh | ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 772.4 | 747.1 | 931.4 | 2,463.8 | 2,501.7 | 1.0x | 2,767.0 | 1.0x |
| zpp::bits | 1,094.9 | 1,680.4 | 6,674.6 | 3,565.4 | 6,934.5 | 2.8x | 20,407.4 | 7.4x |
| FlatBuffers | 5,806.1 | 6,443.2 | 10,522.8 | 19,292.9 | 24,718.9 | 9.9x | 35,311.8 | 12.8x |
| cista raw | 6,156.0 | 6,407.3 | 6,489.9 | 20,416.5 | 22,596.4 | 9.0x | 20,840.4 | 7.5x |
| cista offset | 6,493.6 | 6,905.4 | 7,103.4 | 21,439.1 | 23,889.0 | 9.5x | 22,095.4 | 8.0x |
| Cap'n Proto | 4,546.3 | 5,143.8 | 9,207.3 | 16,477.3 | 19,823.5 | 7.9x | 35,290.6 | 12.8x |
| MessagePack | 6,867.4 | 8,268.8 | 11,239.5 | 24,380.5 | 29,021.2 | 11.6x | 40,232.7 | 14.5x |
| Protocol Buffers | 12,387.7 | 14,118.2 | 21,253.8 | 48,492.8 | 61,675.7 | 24.7x | 84,003.2 | 30.4x |

## 4. XBuffer on a trusted link: a message that was changed, one that was only filled, and the compact form (ns)

| Workload | Variant | wire_raw / zstd3 | send_only | recv_trusted | trusted_reuse | varied_reuse | fresh_trusted | hop_trusted |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | XBuffer | 5,216 / 3,155 | 46.7 | 48.1 | 106.0 | 136.5 | 189.5 | 254.3 |
| Rich-3KB | XBuffer (as filled) | 5,608 / 3,072 | 45.6 | 51.2 | 94.5 | 140.6 | 166.4 | 1,226.4 |
| Rich-3KB | XBuffer (compact) | 4,376 / 3,042 | 470.6 | 44.0 | 518.1 | 506.8 | 664.1 | 846.1 |
| Rich-12KB | XBuffer | 18,984 / 11,306 | 112.3 | 113.9 | 390.1 | 476.8 | 503.4 | 602.1 |
| Rich-12KB | XBuffer (as filled) | 18,992 / 11,087 | 111.9 | 113.7 | 414.4 | 587.9 | 505.9 | 3,746.7 |
| Rich-12KB | XBuffer (compact) | 16,248 / 10,849 | 1,559.3 | 100.3 | 1,681.3 | 1,675.1 | 1,947.1 | 2,321.1 |

## 5. Wire sizes (raw / zstd-3 bytes) and send/recv split (ns)

| Library | Flat-3KB raw/z3 | Rich-3KB raw/z3 | Flat-12KB raw/z3 | Rich-12KB raw/z3 | Rich-3KB send/recv_t/recv_c | Rich-12KB send/recv_t/recv_c |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 3,056/2,972 | 5,216/3,155 | 13,624/11,629 | 18,984/11,306 | 46.7/48.1/256.0 | 112.3/113.9/845.6 |
| zpp::bits | 2,916/2,926 | 3,141/2,714 | 11,460/11,470 | 11,860/9,834 | 509.0/-/532.0 | 1,666.2/-/1,911.1 |
| FlatBuffers | 3,680/3,128 | 4,584/3,283 | 14,240/11,922 | 16,416/11,544 | 3,624.0/656.5/1,904.4 | 12,529.6/2,417.4/6,279.0 |
| cista raw | 3,216/2,992 | 5,027/3,100 | 12,336/11,493 | 18,450/11,199 | 1,582.7/183.9/4,256.0 | 5,585.8/548.6/14,564.5 |
| cista offset | 3,216/2,992 | 5,027/3,105 | 12,336/11,526 | 18,450/11,211 | 1,634.7/43.6/4,594.6 | 6,092.9/117.5/15,671.2 |
| Cap'n Proto | 3,656/3,131 | 4,432/3,038 | 14,120/11,922 | 16,384/10,777 | 1,575.3/-/2,743.6 | 5,649.1/-/10,132.1 |
| MessagePack | 3,542/3,391 | 3,258/2,977 | 13,974/13,195 | 12,515/11,036 | 1,696.5/-/4,652.0 | 6,278.2/-/18,151.8 |
| Protocol Buffers | 4,095/3,806 | 3,587/3,344 | 16,160/14,633 | 13,889/12,236 | 2,696.9/-/9,414.4 | 10,637.5/-/37,255.5 |

## 6. Read-only zero-copy view (send + view without unpack, ns)

| Workload | Tier | XBuffer | FlatBuffers | cista raw | cista offset | Cap'n Proto |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | `view_admit` | 61.8 | 3,580.0 | 1,855.1 | 1,666.4 | - |
| Rich-3KB | `view_bounds` | 626.5 | 4,895.9 | 6,248.9 | 6,530.7 | 1,659.6 |
| Rich-12KB | `view_admit` | 124.0 | 12,620.4 | 6,087.9 | 5,767.8 | - |
| Rich-12KB | `view_bounds` | 2,166.8 | 16,782.2 | 19,995.6 | 21,423.6 | 5,768.7 |
