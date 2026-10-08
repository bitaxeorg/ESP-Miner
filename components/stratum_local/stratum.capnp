# Copyright (c) 2026 The Stratum Local Authors
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

@0xbf812c39e2a4a701;

using Cxx = import "/capnp/c++.capnp";
$Cxx.namespace("stratum::capnp");

# ==============================================================================
# Top-Level Envelope (Single-Port Message Framing)
# ==============================================================================

struct StratumMessage {
    union {
        registerRequest  @0 :RegisterRequest;
        registerResponse @1 :RegisterResponse;
        miningJob        @2 :MiningJob;
        submitShare      @3 :SubmitShare;
        shareResponse    @4 :ShareResponse;
        setTarget        @5 :SetTarget;
    }
}

# ==============================================================================
# 1. Registration (Worker Handshake & ScriptSig Partition Negotiation)
# ==============================================================================

struct RegisterRequest {
    userIdentity      @0 :Text;     # Application-defined worker or account identifier (e.g. "axe01")
    userAgent         @1 :Text;     # Client firmware/hardware model identifier (BIP 14 format recommended,
                                    # e.g. "ESP-Miner/2.15.0 (Bitaxe Gamma 801; BM1370)")
    nominalHashRate   @2 :UInt64;   # Declared physical device hashrate in Hashes/sec (0 for proxies/concentrators)
}

struct RegisterResponse {
    status            @0 :RegisterStatus;
    serverAgent       @1 :Text;     # Server software/version banner (BIP 14 format recommended, e.g. "stratum-locald/0.1.0")
    networkMagic      @2 :UInt32;   # 4-byte Bitcoin P2P message start in consensus wire order (LE: 0xD9B4BEF9 = mainnet)
    initialTarget     @3 :Data;     # 32-byte initial difficulty target (LE) (valid if status == accepted)
    scriptSigBody     @4 :Data;     # Unique session scriptSig body/partition assigned to device (valid if status == accepted)
                                    # (Opaque binary; guarantees zero work collision across fleet)
    maxScriptSigLen   @5 :UInt8;    # Total scriptSig budget ceiling (e.g. 100 for BIP 34 standardness)
    rejectReason      @6 :Text;     # Diagnostic explanation if status != accepted (empty on accept)
}

enum RegisterStatus {
    accepted          @0;           # Handshake accepted; session active
    unauthorized      @1;           # Authentication failed (miner should NOT retry with same credentials)
    rejected          @2;           # Generic or policy rejection (miner inspects rejectReason)
}

# ==============================================================================
# 2. Work Distribution (Candidate Block Template)
# ==============================================================================

struct MiningJob {
    # --- 1. Job Control & Dispatch ---
    jobId                 @0 :UInt64;      # Monotonic job sequence ID
    versionRollingMask    @1 :UInt32;      # Allowed rollable version bits (BIP 320 Overt AsicBoost + voting)

    # --- 2. Candidate Coinbase Assembly (Leaf 0) ---
    scriptSigHead         @2 :Data;        # Mandatory BIP 34 block height push + optional server/fleet graffiti
    coinbaseSequence      @3 :UInt32;      # Coinbase input nSequence in consensus wire order (LE; e.g. 0xFFFFFFFF, or 0xFFFFFFFE for BIP 54)
    templateVouts         @4 :Data;        # Mandatory consensus outputs serialized verbatim as contiguous TxOuts
                                           # (Contains SegWit commitment: OP_RETURN 0xaa21a9ed..., pool fees, server payouts)
    coinbaseLockTime      @5 :UInt32;      # Coinbase transaction nLockTime in consensus wire order (LE; e.g. 0, or height - 1 for BIP 54)

    # --- 3. Merkle Root Construction ---
    merklePath            @6 :Data;        # Contiguous concatenation of 32-byte intermediate transaction hashes in internal SHA256d order
                                           # (Ordered from deepest leaf to Merkle root; branch count is len(merklePath) / 32)

    # --- 4. Block Header Consensus Fields (80-Byte Block Header) ---
    version               @7 :UInt32;      # Base block version (little-endian)
    prevHash              @8 :Data;        # 32-byte previous block hash in consensus wire order (LE)
    ntime                 @9 :UInt32;      # Base block header timestamp in consensus wire order (LE)
    nbits                 @10 :UInt32;     # Network difficulty target in compact format (LE)

    # --- 5. Block Template Telemetry & Reward Accounting ---
    height                @11 :UInt32;     # Block height being mined
    totalRewardSats       @12 :UInt64;     # Total candidate block reward in satoshis (subsidy + fees = coinbasevalue)
    feesSats              @13 :UInt64;     # Total transaction fees in satoshis
    unallocatedRewardSats @14 :UInt64;     # Remaining unallocated satoshis available for miner's minerVouts
                                           # (Invariant: unallocatedRewardSats = totalRewardSats - sum(templateVouts[i].nValue))
                                           # If 0: server manages payouts; miner submits empty minerVouts
                                           # If > 0: miner specifies minerVouts up to this budget
    txCount               @15 :UInt32;     # Total transactions included in candidate block
    coinbaseWeightBudget  @16 :UInt32;     # Remaining BIP 141 Weight Units (WU) available for miner additions
                                           # (Invariant: (len(scriptSigTail) + len(minerVouts)) * 4 <= coinbaseWeightBudget; 0 defaults to 4000 WU)
    templateVoutCount     @17 :UInt16;     # Number of serialized TxOuts in templateVouts
}

# ==============================================================================
# 3. Share Submission (Proof-of-Work Verification)
# ==============================================================================

struct SubmitShare {
    shareId           @0 :UInt32;      # Client sequence ID for ACK correlation
    jobId             @1 :UInt64;      # References MiningJob.jobId this solve was built upon
    
    # --- Solved Block Header Fields ---
    nonce             @2 :UInt32;      # Winning 32-bit nonce discovered by ASIC (LE)
    ntime             @3 :UInt32;      # Block timestamp used (>= job.ntime, LE)
    version           @4 :UInt32;      # Full 32-bit candidate header version (LE) conforming to versionRollingMask
    minerVoutCount    @5 :UInt16;      # Number of serialized TxOuts in minerVouts (0 if minerVouts is empty)

    # --- Miner's Coinbase Solution ---
    scriptSigTail     @6 :Data;        # Miner's rolled scriptSig tail + optional local graffiti
    minerVouts        @7 :Data;        # Serialized Bitcoin TxOuts paying the miner
                                       # (Sum of values must be <= unallocatedRewardSats; empty if unallocatedRewardSats == 0)
}

# ==============================================================================
# 4. Share Feedback & Telemetry
# ==============================================================================

struct ShareResponse {
    shareId           @0 :UInt32;      # Echoes SubmitShare.shareId
    jobId             @1 :UInt64;      # Echoes SubmitShare.jobId
    status            @2 :ShareStatus;
    blockFound        @3 :Bool;        # True if share met network nBits and was relayed as a block!
    reason            @4 :Text;        # Human-readable diagnostic description (e.g. "stale-prevhash")
}

enum ShareStatus {
    accepted          @0;              # Valid share accepted for accounting
    staleShare        @1;              # Job references prevHash superseded by newer chain tip
    duplicateShare    @2;              # Nonce already submitted
    lowDifficulty     @3;              # Share does not meet worker share target
    invalidCoinbase   @4;              # Coinbase violates reward, scriptSig, or consensus rules
    invalidVersion    @5;              # Version roll exceeds versionRollingMask
    invalidTime       @6;              # Header ntime violates job.ntime or exceeds forward clock skew
    otherError        @7;
}

# ==============================================================================
# 5. Difficulty Management (Vardiff)
# ==============================================================================

struct SetTarget {
    target            @0 :Data;        # Exact 32-byte difficulty boundary (LE)
}
