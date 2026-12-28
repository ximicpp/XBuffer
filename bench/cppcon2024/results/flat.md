Medians of 9 process runs, each the median of its rounds; ns per message or iteration, bytes.

## Send + receive

| Library | reused | new |
| --- | ---: | ---: |
| xbuffer | 59 (1.0x) | 107 (1.0x) |
| zpp::bits | 433 (7.4x) | 1,265 (11.8x) |
| MessagePack | 6,538 (111.4x) | 7,251 (67.5x) |
| Protocol Buffers | 9,753 (166.2x) | 16,504 (153.7x) |
| FlatBuffers | 748 (12.8x) | 1,393 (13.0x) |
| Cap'n Proto | 2,825 (48.1x) | 3,375 (31.4x) |
| cista raw | 808 (13.8x) | 961 (8.9x) |
| cista offset | 759 (12.9x) | 970 (9.0x) |
| xbuffer, compact form and full check | 172 (2.9x) | 249 (2.3x) |
| FlatBuffers view | 552 (9.4x) |  |

## Read and write in place

| Library | ns |
| --- | ---: |
| xbuffer | 174 (1.0x) |
| zpp::bits, std containers | 380 (2.2x) |
| MessagePack, std containers | 380 (2.2x) |
| Protocol Buffers | 614 (3.5x) |
| FlatBuffers, std containers | 380 (2.2x) |
| Cap'n Proto, std containers | 380 (2.2x) |
| cista raw | 276 (1.6x) |
| cista offset | 318 (1.8x) |
| xbuffer, bulk calls | 146 (0.8x) |
| Protocol Buffers, removed messages kept | 100 (0.6x) |

## Size

| Library | raw | zstd-3 |
| --- | ---: | ---: |
| xbuffer | 3,056 | 2,972 |
| zpp::bits | 2,916 | 2,926 |
| MessagePack | 3,542 | 3,391 |
| Protocol Buffers | 4,095 | 3,802 |
| FlatBuffers | 3,680 | 3,128 |
| Cap'n Proto | 3,656 | 3,131 |
| cista raw | 3,216 | 2,992 |
| cista offset | 3,216 | 2,992 |
| xbuffer, compact form | 3,056 | 2,972 |

## Tuned layout and loop

| Library | tuned | read and write | send + receive, reused | new | raw | zstd-3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| xbuffer inline | inline attributes, bulk calls | 104 (1.0x) | 112 (1.0x) | 172 (1.0x) | 4,232 | 3,015 |
| zpp::bits inline | inline attributes, bulk calls (std containers) | 96 (0.9x) | 433 (3.8x) | 979 (5.7x) | 2,948 | 2,958 |
| cista raw inline | inline attributes, bulk calls | 72 (0.7x) | 774 (6.9x) | 912 (5.3x) | 3,280 | 2,994 |
| cista offset inline | inline attributes, bulk calls | 82 (0.8x) | 730 (6.5x) | 906 (5.3x) | 3,280 | 2,994 |

## XBuffer after the read and write loop, reused buffers

| Row | ns | raw | zstd-3 |
| --- | ---: | ---: | ---: |
| xbuffer | 77 | 3,808 | 3,006 |
| xbuffer checked | 164 | 3,056 | 2,972 |
| xbuffer inline | 83 | 4,624 | 3,159 |
| xbuffer inline checked | 137 | 3,120 | 2,975 |
