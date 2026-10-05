# Implementation Plan: Utilizing Stratum Local Protocol Fields in ESP-Miner

## Overview
The canonical Stratum Local protocol (BIP-Stratum-Local) introduces several rich telemetry and handshake fields into `esp-miner`:
- **Handshake & Session:** `server_agent`, `network_magic`, `reject_reason`
- **Block Template & Rewards:** `tx_count`, `fees_sats`, `total_reward_sats`, `unallocated_reward_sats`

This plan breaks down how to leverage these fields across `esp-miner` backend, safety validation, API layers, on-device display, and Axe-OS frontend in phased, manageable increments.

---

## Architecture & Integration Diagram

```mermaid
graph TD
    subgraph StratumLocal[Stratum Local Client]
        RegResp[RegisterResponse] -->|networkMagic, serverAgent, rejectReason| HandshakeHandler[Handshake & Safety]
        MiningJob[MiningJob] -->|txCount, feesSats, totalRewardSats, unallocatedRewardSats| JobHandler[Job Activation]
    end

    subgraph State[GlobalState & SystemModule]
        HandshakeHandler -->|network_magic, server_agent| GState[GlobalState]
        JobHandler -->|coinbase_value_total_satoshis, coinbase_value_user_satoshis, block_tx_count, block_fees_satoshis| GState
    end

    subgraph Consumers[Outputs & UI]
        GState --> SysApi[System API JSON /api/system/info]
        GState --> Screen[LVGL On-Device Display screen.c]
        SysApi --> AxeOS[Axe-OS Angular Dashboard]
    end
```

---

## Phase 1: Core State & Immediate Telemetry (Zero-Regression Quick Win)

### 1.1 Populate Existing Reward Fields in `stratum_local_client.c`
Currently, `GlobalState` already has fields consumed by the UI for coinbase reward accounting:
- `coinbase_value_total_satoshis`
- `coinbase_value_user_satoshis`
- `coinbase_others_value_satoshis`

**Actions:**
1. In [`main/tasks/stratum_local_client.c`](file:///home/mutatrum/workspace-mut/esp-miner/main/tasks/stratum_local_client.c#L380-L385), when a new job is activated:
   ```c
   GLOBAL_STATE->coinbase_value_total_satoshis = job.total_reward_sats;
   GLOBAL_STATE->coinbase_value_user_satoshis = job.unallocated_reward_sats;
   if (job.total_reward_sats >= job.unallocated_reward_sats) {
       GLOBAL_STATE->coinbase_others_value_satoshis = job.total_reward_sats - job.unallocated_reward_sats;
   }
   ```
2. **Impact:** Instant out-of-the-box parity with Axe-OS dashboard reward share calculation and warnings (`home.component.ts`) without requiring any frontend or API changes.

### 1.2 Store Network Magic & Block Stats in `GlobalState`
Add fields to [`main/global_state.h`](file:///home/mutatrum/workspace-mut/esp-miner/main/global_state.h#L178):
- `uint32_t network_magic;`
- `char server_agent[64];`
- `uint32_t block_tx_count;`
- `uint64_t block_fees_satoshis;`

Record them when `RegisterResponse` is received and when each `MiningJob` arrives.

---

## Phase 2: Network Validation & Safety Checks

### 2.1 Network Identification & Validation
`network_magic` specifies the exact Bitcoin network:
- `0xd9b4bef9`: Mainnet
- `0x1c163f28`: Testnet4
- `0x0709110b`: Testnet3
- `0x40cf030a`: Signet
- `0xfabfb5da`: Regtest

**Actions:**
1. Map `network_magic` to human-readable network name (`"Mainnet"`, `"Testnet4"`, `"Signet"`, `"Regtest"`).
2. Validate the configured payout address prefix against the detected network:
   - Mainnet: `1...`, `3...`, `bc1...`
   - Testnet/Signet/Regtest: `m...`, `n...`, `2...`, `tb1...`, `bcrt1...`
3. If a mismatch is detected (e.g. mainnet address configured on a testnet4 node):
   - Log a prominent warning: `ESP_LOGW(TAG, "Network mismatch: connected to Testnet4 but payout address is Mainnet format!");`
   - Set an advisory status string or warning flag in `SYSTEM_MODULE`.

---

## Phase 3: REST API & OpenAPI Schema Update

### 3.1 Update `main/http_server/openapi.yaml`
Add optional fields to `SystemInfo`:
- `serverAgent`: `type: string`
- `networkMagic`: `type: integer`
- `networkName`: `type: string`
- `blockTxCount`: `type: integer`
- `blockFeesSatoshis`: `type: integer`

### 3.2 Update `main/http_server/system_api_json.c`
In `system_api_json_get`:
```c
cJSON_AddStringToObject(root, "serverAgent", GLOBAL_STATE->server_agent);
cJSON_AddNumberToObject(root, "networkMagic", GLOBAL_STATE->network_magic);
cJSON_AddNumberToObject(root, "blockTxCount", GLOBAL_STATE->block_tx_count);
cJSON_AddNumberToObject(root, "blockFeesSatoshis", (double)GLOBAL_STATE->block_fees_satoshis);
```

### 3.3 Regenerate Frontend API & Update Mock Data
Following the repository rules:
1. Run `npm run generate:api` in `main/http_server/axe-os`.
2. Update mock data in `main/http_server/axe-os/src/app/services/system.service.ts` to ensure TypeScript compilation succeeds.

---

## Phase 4: On-Device Display (OLED / LCD in `screen.c`)

### 4.1 Block & Network Display
In [`main/screen.c`](file:///home/mutatrum/workspace-mut/esp-miner/main/screen.c#L840):
- If `network_magic != 0` and not Mainnet: display network badge/tag (e.g., `[T4]` or `[SIG]`).
- Expand block height label or alternate with transaction count:
  `Block: 850123 (3.4k txs)` or show fees if display space permits.

---

## Phase 5: Axe-OS Web UI Integration

### 5.1 Dashboard Block Template Widget
In `home.component`:
- Display a "Current Block Template" card or tooltip with:
  - Transaction count (`3,482 txs`)
  - Total block reward & fee breakdown (`3.125 BTC subsidy + 0.485 BTC fees`)
  - Fee percentage of total reward (`13.4% fees`)
- Show a node software badge in the pool card: `Bitcoin Core 28.0` or `mempool v1.0`.

---

## Verification & Test Plan

1. **Unit & Protocol Tests:**
   - Update `components/stratum_local/test/test_stratum_local.c` to test state transitions.
   - Run `bash tools/run_qemu_tests.sh` to confirm all 153 tests pass.
2. **Frontend Tests:**
   - Run `npm run test:ci` in `main/http_server/axe-os`.
3. **Firmware Build:**
   - Run `idf.py build` to ensure size constraints and clean compilation.
