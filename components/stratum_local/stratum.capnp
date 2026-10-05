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
    nominalHashRate   @1 :Float32;  # Estimated device hashrate in Hashes/sec (for initial vardiff)
    userAgent         @2 :Text;     # Client firmware/hardware model identifier (BIP 14 format recommended, e.g. "ESP-Miner/2.15.0 (Bitaxe Gamma 801; BM1370)")
}

struct RegisterResponse {
    status            @0 :RegisterStatus;
    serverAgent       @1 :Text;     # Server software/version banner (BIP 14 format recommended, e.g. "stratum-locald/0.1.0")
    sessionId         @2 :UInt32;   # Monotonic connection session identifier (valid if status == accepted)
    scriptSigBody     @3 :Data;     # Unique session scriptSig body/partition assigned to device (valid if status == accepted)
                                    # (Opaque binary; guarantees zero work collision across fleet)
    initialTarget     @4 :Data;     # 32-byte initial difficulty target (LE) (valid if status == accepted)
    maxScriptSigLen   @5 :UInt8 = 100; # Total scriptSig budget ceiling (BIP 34 standardness)
    rejectReason      @6 :Text;     # Diagnostic explanation if status != accepted (empty on accept)
    networkMagic      @7 :UInt32;   # 4-byte Bitcoin P2P message start in consensus wire order (LE: 0xD9B4BEF9 = mainnet)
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
    jobId                 @0 :UInt64;   # Monotonic job sequence ID
    cleanJobs             @1 :Bool;     # True = New chain tip, drop work queue immediately!
                                        # False = Minor fee update, finish current nonce slice
    versionRollingMask    @2 :UInt32;   # Allowed rollable version bits (BIP 320 Overt AsicBoost + voting)

    # --- Header Consensus Fields ---
    version               @3 :UInt32;   # Base block version (little-endian)
    prevHash              @4 :Data;     # 32-byte previous block hash in consensus wire order (LE)
    nbits                 @5 :UInt32;   # Network difficulty target in compact format (LE)
    minNtime              @6 :UInt32;   # Minimum allowable block timestamp (unix seconds)
    height                @7 :UInt32;   # Block height being mined

    # --- Block Template Telemetry ---
    txCount               @8 :UInt32;   # Total transactions included in candidate block
    feesSats              @9 :UInt64;   # Total transaction fees in satoshis

    # --- Merkle Path ---
    merklePath            @10 :List(Data);
                                        # Array of 32-byte intermediate transaction hashes in internal SHA256d order
                                        # (Ordered from deepest leaf to Merkle root)

    # --- Candidate Consensus Coinbase Constraints ---
    totalRewardSats       @11 :UInt64;  # Total candidate block reward in satoshis (subsidy + fees = coinbasevalue)
    unallocatedRewardSats @12 :UInt64;  # Remaining unallocated satoshis available for miner's payoutOutputs
                                        # (Invariant: unallocatedRewardSats = totalRewardSats - sum(requiredOutputs[i].nValue))
                                        # If 0: server manages payouts; miner submits empty payoutOutputs
                                        # If > 0: miner specifies payoutOutputs up to this budget
    scriptSigHead         @13 :Data;    # Mandatory BIP 34 block height push + optional server/fleet graffiti
    requiredOutputs       @14 :List(Data);
                                        # Mandatory consensus outputs serialized verbatim
                                        # (Contains SegWit commitment: OP_RETURN 0xaa21a9ed..., pool fees, server payouts)
}

# ==============================================================================
# 3. Share Submission (Proof-of-Work Verification)
# ==============================================================================

struct SubmitShare {
    shareId           @0 :UInt32;   # Client sequence ID for ACK correlation
    jobId             @1 :UInt64;   # References MiningJob.jobId this solve was built upon
    
    # --- Solved Block Header Fields ---
    nonce             @2 :UInt32;   # Winning 32-bit nonce discovered by ASIC (LE)
    ntime             @3 :UInt32;   # Block timestamp used (within minNtime and skew window, LE)
    version           @4 :UInt32;   # Full 32-bit candidate header version (LE) conforming to versionRollingMask

    # --- Miner's Coinbase Solution ---
    scriptSigTail     @5 :Data;     # Miner's rolled scriptSig tail + optional local graffiti
    payoutOutputs     @6 :List(Data);
                                    # Serialized Bitcoin TxOuts paying the miner
                                    # (Sum of values must be <= unallocatedRewardSats; empty if unallocatedRewardSats == 0)
}

# ==============================================================================
# 4. Share Feedback & Telemetry
# ==============================================================================

struct ShareResponse {
    shareId           @0 :UInt32;   # Echoes SubmitShare.shareId
    jobId             @1 :UInt64;   # Echoes SubmitShare.jobId
    status            @2 :ShareStatus;
    reason            @3 :Text;     # Human-readable diagnostic description (e.g. "stale-prevhash")
    blockFound        @4 :Bool;     # True if share met network nBits and was relayed as a block!
}

enum ShareStatus {
    accepted          @0;           # Valid share accepted for accounting
    staleShare        @1;           # Job replaced by new clean template
    duplicateShare    @2;           # Nonce already submitted
    lowDifficulty     @3;           # Share does not meet worker share target
    invalidCoinbase   @4;           # Coinbase violates reward, scriptSig, or consensus rules
    invalidVersion    @5;           # Version roll exceeds versionRollingMask
    invalidTime       @6;           # Header ntime violates minNtime or exceeds timestamp forward skew
    otherError        @7;
}

# ==============================================================================
# 5. Difficulty Management (Vardiff)
# ==============================================================================

struct SetTarget {
    target            @0 :Data;     # Exact 32-byte difficulty boundary (LE)
}
