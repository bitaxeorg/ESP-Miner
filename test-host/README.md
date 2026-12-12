# Host ASan/UBSan & libFuzzer Tests

Native Linux fuzz targets for ESP-Miner's untrusted-input parsers, built without ESP-IDF or QEMU.

## Targets

- `fuzz_coinbase_decoder`: Bitcoin coinbase transaction decoding, varints, Bech32/Base58Check, and payout verification (`components/stratum/coinbase_decoder.c`).
- `fuzz_stratum_v1`: Stratum V1 TCP stream framing, `coinb2` streaming, `yyjson` JSON-RPC parsing, and `url_decode` (`components/stratum/stratum_rx_stream.c`, `stratum_api.c`).
- `fuzz_sv2_protocol`: Stratum V2 binary frame headers and all 11 message decoders (`components/stratum_v2/sv2_protocol.c`).
- `fuzz_asic_serial_frame`: ASIC UART frame resynchronization (`receive_work_with_io`) and CRC5/CRC16 (`components/asic/asic_common.c`, `crc.c`).

## Build & Run (Clang libFuzzer, recommended)

```bash
cmake -S test-host -B /tmp/esp-miner-host-clang -G Ninja \
  -DCMAKE_C_COMPILER=clang -DENABLE_LIBFUZZER=ON
cmake --build /tmp/esp-miner-host-clang --parallel 4

/tmp/esp-miner-host-clang/fuzz_coinbase_decoder -max_total_time=10
/tmp/esp-miner-host-clang/fuzz_stratum_v1 test-host/corpus/stratum_v1 -max_total_time=10
/tmp/esp-miner-host-clang/fuzz_sv2_protocol -max_total_time=10
/tmp/esp-miner-host-clang/fuzz_asic_serial_frame -max_total_time=10
```

Note: Copy any corpus directory to `/tmp` if you do not want `libFuzzer` to write newly discovered inputs back into `test-host/corpus/`.

## Build & Run (GCC ASan + UBSan smoke mode)

```bash
cmake -S test-host -B /tmp/esp-miner-host-gcc -G Ninja
cmake --build /tmp/esp-miner-host-gcc --parallel 4

/tmp/esp-miner-host-gcc/fuzz_coinbase_decoder 100000
/tmp/esp-miner-host-gcc/fuzz_stratum_v1
/tmp/esp-miner-host-gcc/fuzz_sv2_protocol
/tmp/esp-miner-host-gcc/fuzz_asic_serial_frame
```
