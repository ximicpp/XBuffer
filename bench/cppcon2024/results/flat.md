Medians of 9 process runs, each the median of its rounds; ns per message or iteration, bytes.

## Send + receive

| Library | reused | new |
| --- | ---: | ---: |
| xbuffer | 56 (1.0x) | 93 (1.0x) |
| zpp::bits | 194 (3.5x) | 690 (7.4x) |
| MessagePack | 4,428 (78.8x) | 4,798 (51.6x) |
| Protocol Buffers | 6,231 (110.9x) | 8,000 (86.1x) |
| FlatBuffers | 469 (8.3x) | 873 (9.4x) |
| Cap'n Proto | 1,378 (24.5x) | 1,627 (17.5x) |
| cista raw | 588 (10.5x) | 683 (7.4x) |
| cista offset | 580 (10.3x) | 685 (7.4x) |
| xbuffer, compact form and full check | 136 (2.4x) | 198 (2.1x) |
| FlatBuffers view | 373 (6.6x) |  |

## Read and write in place

| Library | ns |
| --- | ---: |
| xbuffer | 95 (1.0x) |
| zpp::bits, std containers | 387 (4.1x) |
| MessagePack, std containers | 387 (4.1x) |
| Protocol Buffers | 465 (4.9x) |
| FlatBuffers, std containers | 387 (4.1x) |
| Cap'n Proto, std containers | 387 (4.1x) |
| cista raw | 325 (3.4x) |
| cista offset | 333 (3.5x) |
| xbuffer, bulk calls | 94 (1.0x) |
| Protocol Buffers, removed messages kept | 58 (0.6x) |

## Size

| Library | raw | zstd-3 |
| --- | ---: | ---: |
| xbuffer | 3,056 | 2,971 |
| zpp::bits | 2,916 | 2,926 |
| MessagePack | 3,542 | 3,390 |
| Protocol Buffers | 4,092 | 3,804 |
| FlatBuffers | 3,680 | 3,139 |
| Cap'n Proto | 3,656 | 3,129 |
| cista raw | 3,216 | 2,991 |
| cista offset | 3,216 | 2,991 |
| xbuffer, compact form | 3,056 | 2,971 |

## Tuned layout and loop

| Library | tuned | read and write | send + receive, reused | new | raw | zstd-3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| xbuffer inline | inline attributes, bulk calls | 70 (1.0x) | 80 (1.0x) | 127 (1.0x) | 4,232 | 3,009 |
| zpp::bits inline | inline attributes, bulk calls (std containers) | 55 (0.8x) | 161 (2.0x) | 534 (4.2x) | 2,948 | 2,958 |
| cista raw inline | inline attributes, bulk calls | 52 (0.7x) | 521 (6.5x) | 637 (5.0x) | 3,280 | 2,975 |
| cista offset inline | inline attributes, bulk calls | 58 (0.8x) | 530 (6.6x) | 634 (5.0x) | 3,280 | 2,975 |

## XBuffer after the read and write loop, reused buffers

| Row | ns | raw | zstd-3 |
| --- | ---: | ---: | ---: |
| xbuffer | 68 | 3,808 | 3,001 |
| xbuffer checked | 136 | 3,056 | 2,971 |
| xbuffer inline | 87 | 4,624 | 3,158 |
| xbuffer inline checked | 102 | 3,120 | 2,972 |
