# Realistic RPG & iso-byte structural complexity summary (median of 9 processes)

- `byte_serializable: flat_item=1 flat_item_pair=0 flat_pos=1 flat_skill=1 | rich_item=0 rich_equip=0 rich_quest=0`
- `containers/strings count: Flat-3KB=14, Rich-3KB=107, Flat-12KB=38, Rich-12KB=373`

## 1A. L1d-resident iso-byte (3 KB): Flat-3KB vs Rich-3KB (`trusted_reuse`, ns)

| Library | Flat-3KB | Rich-3KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 54.1 | 79.2 | 1.46x | 1.0x | 1.0x | 102.0 | 1.0x | 107.8 | 1.0x |
| zpp::bits | 319.5 | 1,341.5 | 4.20x | 5.9x | 16.9x | 1,791.4 | 17.6x | 2,394.5 | 22.2x |
| FlatBuffers | 440.7 | 2,426.1 | 5.51x | 8.1x | 30.6x | 2,858.0 | 28.0x | 4,160.7 | 38.6x |
| cista raw | 539.0 | 1,147.0 | 2.13x | 10.0x | 14.5x | 1,179.3 | 11.6x | 1,310.1 | 12.2x |
| cista offset | 550.3 | 1,038.7 | 1.89x | 10.2x | 13.1x | 1,088.5 | 10.7x | 1,197.7 | 11.1x |
| Cap'n Proto | 1,255.6 | 2,067.4 | 1.65x | 23.2x | 26.1x | 2,289.8 | 22.4x | 3,348.3 | 31.1x |
| MessagePack | 4,514.5 | 5,209.3 | 1.15x | 83.4x | 65.8x | 5,303.1 | 52.0x | 6,435.6 | 59.7x |
| Protocol Buffers | 4,751.8 | 5,447.4 | 1.15x | 87.8x | 68.8x | 5,734.9 | 56.2x | 7,017.6 | 65.1x |

## 1B. Commercial character (12 KB): Flat-12KB vs Rich-12KB (`trusted_reuse`, ns)

| Library | Flat-12KB | Rich-12KB | Rich/Flat | Flat ratio | Rich ratio | Rich varied | varied ratio | Rich fresh | fresh ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 224.7 | 305.7 | 1.36x | 1.0x | 1.0x | 377.2 | 1.0x | 357.3 | 1.0x |
| zpp::bits | 1,081.2 | 4,941.0 | 4.57x | 4.8x | 16.2x | 6,627.3 | 17.6x | 8,233.4 | 23.0x |
| FlatBuffers | 1,552.7 | 9,224.1 | 5.94x | 6.9x | 30.2x | 10,799.9 | 28.6x | 14,438.6 | 40.4x |
| cista raw | 2,021.2 | 4,378.6 | 2.17x | 9.0x | 14.3x | 4,478.0 | 11.9x | 4,656.2 | 13.0x |
| cista offset | 2,112.8 | 4,183.2 | 1.98x | 9.4x | 13.7x | 4,164.5 | 11.0x | 4,502.4 | 12.6x |
| Cap'n Proto | 4,532.7 | 7,519.1 | 1.66x | 20.2x | 24.6x | 8,501.7 | 22.5x | 12,861.0 | 36.0x |
| MessagePack | 16,451.9 | 19,427.3 | 1.18x | 73.2x | 63.6x | 18,782.5 | 49.8x | 23,439.5 | 65.6x |
| Protocol Buffers | 19,214.8 | 22,703.3 | 1.18x | 85.5x | 74.3x | 24,919.0 | 66.1x | 28,505.3 | 79.8x |

## 2. Server-to-server handoff (`Receive -> Mutate -> Send`, 16 varied players) & In-place `rw_rich` (ns)

| Library | Rich-3KB hop (trusted) | ratio | Rich-3KB hop (checked) | Rich-12KB hop (trusted) | ratio | Rich-12KB hop (checked) | ratio | Rich-12KB rw_rich |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 569.0 | 1.0x | 918.8 | 1,627.3 | 1.0x | 2,871.3 | 1.0x | 182.8 |
| zpp::bits | 1,590.1 | 2.8x | 1,590.1 | 5,272.4 | 3.2x | 5,272.4 | 1.8x | 246.1 |
| FlatBuffers | 3,030.4 | 5.3x | 3,431.8 | 11,203.1 | 6.9x | 12,500.0 | 4.4x | - |
| cista raw | 1,479.1 | 2.6x | 3,748.7 | 5,030.5 | 3.1x | 13,349.8 | 4.6x | 281.6 |
| cista offset | 1,386.8 | 2.4x | 3,825.2 | 4,820.1 | 3.0x | 13,590.9 | 4.7x | 344.9 |
| Cap'n Proto | 2,510.6 | 4.4x | 2,510.6 | 8,761.8 | 5.4x | 8,761.8 | 3.1x | - |
| MessagePack | 5,678.5 | 10.0x | 5,678.5 | 19,145.2 | 11.8x | 19,145.2 | 6.7x | - |
| Protocol Buffers | 5,886.8 | 10.3x | 5,886.8 | 24,659.4 | 15.2x | 24,659.4 | 8.6x | 151.7 |

## 3. Equal-check tier: `checked_reuse`, `varied_checked`, and `fresh_checked` (ns)

| Library | Rich-3KB checked | Rich-3KB varied | Rich-3KB fresh | Rich-12KB checked | Rich-12KB varied | ratio | Rich-12KB fresh | ratio |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 413.0 | 452.7 | 446.7 | 1,423.6 | 1,551.9 | 1.0x | 1,474.2 | 1.0x |
| zpp::bits | 1,341.5 | 1,791.4 | 2,394.5 | 4,941.0 | 6,627.3 | 4.3x | 8,233.4 | 5.6x |
| FlatBuffers | 2,843.5 | 3,252.0 | 4,546.3 | 10,358.1 | 12,308.4 | 7.9x | 15,681.0 | 10.6x |
| cista raw | 3,163.3 | 3,418.0 | 3,350.8 | 12,126.3 | 12,720.4 | 8.2x | 12,220.0 | 8.3x |
| cista offset | 3,229.4 | 3,497.4 | 3,435.1 | 12,405.9 | 13,061.4 | 8.4x | 12,611.2 | 8.6x |
| Cap'n Proto | 2,067.4 | 2,289.8 | 3,348.3 | 7,519.1 | 8,501.7 | 5.5x | 12,861.0 | 8.7x |
| MessagePack | 5,209.3 | 5,303.1 | 6,435.6 | 19,427.3 | 18,782.5 | 12.1x | 23,439.5 | 15.9x |
| Protocol Buffers | 5,447.4 | 5,734.9 | 7,017.6 | 22,703.3 | 24,919.0 | 16.1x | 28,505.3 | 19.3x |

## 4. XBuffer arena layout variants (reserved vs compacted vs unreserved)

| Workload | Variant | wire_raw / zstd3 | trusted_reuse | varied_reuse | fresh_trusted | fresh_checked | hop_trusted | hop_checked | varied_checked |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | XBuffer | 4,384 / 3,074 | 79.2 | 102.0 | 107.8 | 446.7 | 569.0 | 918.8 | 452.7 |
| Rich-3KB | XBuffer (compacted) | 4,560 / 3,094 | 82.8 | 92.6 | 111.1 | 268.5 | 243.9 | 425.8 | 250.3 |
| Rich-3KB | XBuffer (unreserved) | 5,944 / 3,220 | 105.8 | 153.5 | 134.6 | 478.9 | 326.7 | 691.3 | 509.6 |
| Rich-12KB | XBuffer | 16,256 / 10,857 | 305.7 | 377.2 | 357.3 | 1,474.2 | 1,627.3 | 2,871.3 | 1,551.9 |
| Rich-12KB | XBuffer (compacted) | 17,224 / 10,968 | 419.4 | 408.1 | 433.3 | 894.0 | 621.0 | 1,214.5 | 935.3 |
| Rich-12KB | XBuffer (unreserved) | 20,872 / 11,415 | 339.9 | 475.0 | 524.0 | 1,654.7 | 697.0 | 1,961.7 | 1,734.1 |

## 5. Wire sizes (raw / zstd-3 bytes) and send/recv split (ns)

| Library | Flat-3KB raw/z3 | Rich-3KB raw/z3 | Flat-12KB raw/z3 | Rich-12KB raw/z3 | Rich-3KB send/recv_t/recv_c | Rich-12KB send/recv_t/recv_c |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| XBuffer | 3,160/3,023 | 4,384/3,074 | 11,896/11,562 | 16,256/10,857 | 38.5/39.0/374.7 | 192.6/170.4/1,305.5 |
| zpp::bits | 2,916/2,926 | 3,141/2,704 | 11,460/11,470 | 11,860/9,830 | 601.4/-/342.0 | 2,169.4/-/1,322.0 |
| FlatBuffers | 3,680/3,139 | 4,584/3,282 | 14,240/11,954 | 16,416/11,541 | 2,086.6/339.3/751.5 | 7,780.0/1,300.4/2,660.4 |
| cista raw | 3,216/2,991 | 5,027/3,092 | 12,336/11,577 | 18,450/11,164 | 974.1/162.8/2,172.6 | 3,794.4/557.6/8,157.0 |
| cista offset | 3,216/2,991 | 5,027/3,092 | 12,336/11,496 | 18,450/11,164 | 984.8/44.3/2,228.6 | 3,917.5/218.7/8,382.2 |
| Cap'n Proto | 3,656/3,129 | 4,432/3,036 | 14,120/11,922 | 16,384/10,783 | 782.4/-/1,278.9 | 2,892.6/-/4,696.8 |
| MessagePack | 3,542/3,390 | 3,258/2,977 | 13,974/13,211 | 12,515/11,029 | 1,966.8/-/3,054.5 | 6,819.0/-/11,992.9 |
| Protocol Buffers | 4,092/3,803 | 3,587/3,357 | 16,149/14,649 | 13,889/12,250 | 1,330.1/-/3,979.1 | 5,351.4/-/16,770.0 |

## 6. Read-only zero-copy view (send + view without unpack, ns)

| Workload | Tier | XBuffer | FlatBuffers | cista raw | cista offset | Cap'n Proto |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Rich-3KB | `view_admit` | 41.8 | 2,056.2 | 1,087.2 | 981.4 | - |
| Rich-3KB | `view_bounds` | 128.8 | 2,421.6 | 3,109.7 | 3,181.8 | 832.5 |
| Rich-12KB | `view_admit` | 168.3 | 7,611.7 | 4,170.8 | 3,931.7 | - |
| Rich-12KB | `view_bounds` | 455.1 | 9,036.9 | 11,692.7 | 12,081.4 | 2,944.7 |
