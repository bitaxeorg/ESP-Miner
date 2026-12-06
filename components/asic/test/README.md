# ASIC test support

These modules test job packets, ASIC responses, and result handling while using
the real production code.

BZM tests and their test support live in `bzm/` and run as part of this ASIC
test component. Native tests live in `bzm/host/`; from the repository root,
run `cmake -S components/asic/test/bzm/host -B build/bzm-host`,
`cmake --build build/bzm-host`, and
`ctest --test-dir build/bzm-host --output-on-failure`.

## Test levels

- A **unit test** checks one function or a small module with direct inputs and
  outputs.
- A **component test** runs a driver or task with its related production code.
  Test doubles replace external hardware, timing, and service boundaries.

## How the modules fit together

1. A test case calls a test harness or a test task.
2. The harness creates the required state and test data.
3. A test instance builds the real production source with private test names.
4. A bindings header replaces hardware, timing, and service calls with test
   doubles.
5. The test checks the recorded packets, calls, state, and results.

The bindings replace only code at an external boundary. The driver and task
logic under test is unchanged.

## Support modules

| Module | Purpose |
| --- | --- |
| `bm13xx_test_harness.*` | Creates common state for BM1366, BM1368, BM1370, and BM1373 tests. It provides scripted ASIC responses and records serial packets and delays. |
| `bm13xx_test_bindings.h` | Gives each driver instance private test names. It connects serial, receive, timing, and chip setup calls to test doubles. |
| `bm1366_test_instance.c`, `bm1368_test_instance.c`, `bm1370_test_instance.c`, `bm1373_test_instance.c` | Build isolated instances of the real production drivers. |
| `bm1397_test_harness.*` | Creates BM1397 state, provides scripted ASIC responses, and records serial packets. |
| `bm1397_test_bindings.h` | Gives the BM1397 driver private test names and connects its external calls to test doubles. |
| `bm1397_test_instance.c` | Builds an isolated instance of the real BM1397 driver. |
| `asic_submit_test_instance.c` | Builds the real common-job submission path with private symbols; records owned common jobs through the job pipeline harness. |
| `bitmain_job_test_bindings.h`, `bitmain_job_allocator_fault_injector.*` | Inject isolated adapter allocation failures without affecting unrelated tasks. |
| `result_task_test_bindings.h` | Gives the result task a private test name. It connects ASIC results, share submission, scoring, self-test, and register calls to test doubles. |
| `result_task_test_instance.c` | Builds an isolated instance of the real ASIC result task. |
| `job_pipeline_test_harness.*`, `stubs/` | Run the real create-jobs task and common-job submission with scripted events and application state. |

## Component tests

| File | Production components and behavior |
| --- | --- |
| `test_mining_pipeline.c` | Runs SV1/SV2 job creation through common submission and the packet builders; preserves golden packet fields, version rolling, ownership, and allocation recovery. |
| `test_bm_job_packets.c` | Runs the BM13xx and BM1397 drivers with the active-job store. It checks exact work packets built from common jobs, BM1397 sparse-mask wrap and disabled rolling, slot replacement, share and register responses, inactive jobs, and repeated nonces. |
| `test_version_rolling.c` | Runs the BM13xx drivers, active-job store, and SV1 and SV2 share encoders. It checks version-mask commands, driver setup, response decoding, write retries, and submitted version fields. |
| `test_asic_result_job.c` | Runs all five drivers and checks that each nonce result carries its matched common job through slot replacement, including maximum metadata for all job protocols. It also checks out-of-range response job IDs. |
| `test_asic_result_task.c` | Runs the ASIC result task with embedded job snapshots and mining checks, without an active-job store. It checks all job protocols, register routing, empty responses, share thresholds, self-test results, and repeated results. |

## Unit tests

| File | Unit behavior |
| --- | --- |
| `test_bm_job_packet_building.c` | Golden software midstate, midstate-count limits, zeroed unused entries, and guarded unaligned packet outputs. |
| `test_asic_submit.c` | Common-job ownership, invalid metadata, and submission allocation recovery. |
| `test_pll.c` | PLL divider selection and the calculated ASIC frequency. |
| `test_timeout.c` | ASIC timeout calculation for different chips, chain sizes, version spaces, and the zero-chip default. |
| `test_serial_frame.c` | Calls the production response parser with fake UART and timer functions to check bulk and partial reads, recovery, queued frames, invalid buffers, UART failures, and a shared timeout. |

The BM1397 packet and sparse-mask fixtures use independent OpenSSL SHA-256
states; their frame CRC uses CRC-16/CCITT-FALSE. The BM13xx packet fixtures
retain the original literal bytes for all four drivers.

## Disabled example

| File | Purpose |
| --- | --- |
| `test_job_command.c` | A disabled hardware example for sending a BM1397 job and reading its result. It does not contain an active test. |

## Test double names

- A **fake** returns scripted input, such as an ASIC response.
- A **spy** records a call or its data so a test can check it.
- A **stub** provides a fixed or empty implementation for behavior outside the
  test.
- A **harness** owns shared test state and connects the test doubles.
- A **test instance** builds real production source for use by the tests.
