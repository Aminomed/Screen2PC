#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <string>
#include "Version.h"

namespace s2p {

constexpr uint32_t kProtocolMagic    = 0x53325031; // "S2P1"
constexpr uint16_t kProtocolVersion  = 3;

constexpr uint16_t kPortDiscovery    = 48210; // UDP Broadcast discovery
constexpr uint16_t kPortControl      = 48211; // TCP Control & Handshake
constexpr uint16_t kPortStreamBase   = 48212; // TCP Stream per monitor (48212 + monitorIndex)
constexpr uint16_t kPortFileTransfer = 48214; // Dedicated bidirectional TCP File Transfer
constexpr uint16_t kPortRealtimeUdp  = 48215; // Ultra-low-latency bidirectional UDP for KvmMouse & CursorUpdate
constexpr uint16_t kPortVideoUdpBase = 48216; // UDP Video + RS-FEC stream per monitor (48216 + monitorIndex)
constexpr uint16_t kPortRemoteConnect = 48218; // UDP Remote-Connect trigger & probe (PC -> Laptop)
constexpr uint16_t kPortAudioUdp     = 48219; // UDP Low-Latency WASAPI Loopback Audio (Laptop -> PC)

constexpr uint32_t kVideoUdpFecMagic      = 0x53325646; // "S2VF"
constexpr uint32_t kHelloReceiverExtMagic = 0x53324944; // "S2ID"
constexpr uint32_t kAudioUdpMagic         = 0x53324155; // "S2AU"
constexpr uint32_t kCryptoExtMagic        = 0x53324352; // "S2CR"
constexpr uint32_t kEncryptedUdpMagic     = 0x53324555; // "S2EU"

constexpr size_t   kMaxMonitors     = 2;
constexpr size_t   kMaxFrameBytes   = 64 * 1024 * 1024; // 64 MB safety cap

enum class CodecType : uint8_t {
    Auto          = 0,
    H264          = 1,
    DeltaLossless = 2,
    HEVC          = 3,
    HEVC10        = 4  // 10-bit HEVC Main10 (P010), automatic fallback to 8-bit HEVC
};

enum class EdgeKvmMode : uint8_t {
    Off    = 0,
    Left   = 1,
    Right  = 2,
    Top    = 3,
    Bottom = 4
};

enum class KvmKeyboardMode : uint8_t {
    ScancodeLaptop  = 0, // Physical scancodes (hardware/game layout matches laptop)
    UnicodePcLayout = 1  // Translated PC layout characters (KEYEVENTF_UNICODE) for typing
};

enum class MsgType : uint16_t {
    // UDP Discovery & Remote-Connect
    DiscoverReq       = 1,
    DiscoverResp      = 2,
    RemoteConnectReq  = 3,
    RemoteConnectResp = 4,

    // TCP Control
    HelloSender       = 10,
    HelloReceiver     = 11,
    StartSession      = 12,
    StopSession       = 13,
    RequestKeyframe   = 14,
    Heartbeat         = 15,
    SessionAck        = 16,
    VersionMismatch   = 17,
    PairChallenge     = 18,
    PairVerify        = 19,

    // TCP Video Stream (on stream socket)
    VideoFrame        = 20,
    CursorUpdate      = 21,
    StreamEnd         = 22,

    // TCP Control - Pairing & Live Reconfiguration
    PairResult        = 23,
    ReconfigureStream = 24,
    HudStreamControl  = 25, // PC Quick-HUD -> Laptop live codec/FPS switch
    NetworkFeedback   = 26, // PC -> Laptop periodic jitter/FEC/loss feedback for adaptive FEC & QoS

    // TCP Control - Shared Clipboard
    ClipboardSync     = 30,

    // Dedicated TCP File Transfer (port 48214)
    FileMeta          = 31,
    FileChunk         = 32,
    FileDone          = 33,
    FileCancel        = 34,

    // TCP Control - Pure User-Mode KVM Input (PC -> Surface)
    KvmMouse          = 40,
    KvmKey            = 41,

    // Authenticated AES-256-GCM envelope for all post-handshake TCP traffic
    EncryptedPacket   = 240
};

enum KvmMouseAction : uint8_t {
    kMouseMove      = 0,
    kMouseLeftDown  = 1,
    kMouseLeftUp    = 2,
    kMouseRightDown = 3,
    kMouseRightUp   = 4,
    kMouseMidDown   = 5,
    kMouseMidUp     = 6,
    kMouseWheel     = 7,
    kMouseHWheel    = 8,
    kMouseX1Down    = 9,
    kMouseX1Up      = 10,
    kMouseX2Down    = 11,
    kMouseX2Up      = 12
};

enum FrameFlags : uint32_t {
    kFrameFlagNone       = 0,
    kFrameFlagKeyframe   = 1 << 0,
    kFrameFlagFullRect   = 1 << 1,
    kFrameFlag10Bit      = 1 << 2,
    kFrameFlagHybridMode = 1 << 3
};

enum FileMetaFlags : uint32_t {
    kFileFlagNone              = 0,
    kFileFlagClipboard         = 1u << 0,
    kFileFlagClipboardBatchLast = 1u << 1,
    kFileFlagClipboardBatchMask = 0xFFFF0000u
};

constexpr uint16_t kAudioBitsPcm16    = 16;
constexpr uint16_t kAudioBitsImaAdpcm4 = 4;

enum KvmKeyFlags : uint8_t {
    kKeyFlagNone        = 0,
    kKeyFlagUseScancode = 1 << 0,
    kKeyFlagUnicodeChar = 1 << 1
};

enum RemoteConnectStatus : uint8_t {
    kRemoteConnectAccepted         = 0,
    kRemoteConnectAlreadyConnected = 1,
    kRemoteConnectDisabled         = 2,
    kRemoteConnectNotTrusted       = 3,
    kRemoteConnectBusy             = 4
};

enum RemoteConnectFlags : uint16_t {
    kRemoteConnectFlagNone  = 0,
    kRemoteConnectFlagProbe = 1 << 0
};

#pragma pack(push, 1)

struct AppVersionTuple {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    uint16_t build;
};

struct PacketHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t type;       // MsgType
    uint32_t payloadSize;
    uint32_t reserved;
};

struct MonitorDesc {
    uint32_t index;
    uint32_t width;
    uint32_t height;
    uint32_t refreshHz;
    int32_t  left;
    int32_t  top;
    int32_t  right;
    int32_t  bottom;
    uint8_t  isPrimary;
    uint8_t  pad[3];
    wchar_t  friendlyName[32];
};

struct DiscoverReqPayload {
    uint32_t senderNonce;
    wchar_t  senderName[32];
};

struct DiscoverRespPayload {
    uint32_t        senderNonce;
    uint16_t        controlPort;
    uint16_t        streamBasePort;
    uint32_t        monitorCount;
    wchar_t         pcName[32];
    MonitorDesc     monitors[kMaxMonitors];
    AppVersionTuple receiverVersion;
};

struct RemoteConnectReqPayload {
    uint32_t        nonce;
    uint16_t        controlPort;
    uint16_t        flags;                    // RemoteConnectFlags
    wchar_t         pcName[32];
    uint8_t         pcMac[6];
    uint8_t         pcDeviceId[16];
    uint8_t         targetLaptopDeviceId[16]; // all-zero = any laptop
    uint8_t         targetLaptopMac[6];       // all-zero = any laptop
    AppVersionTuple pcVersion;
};

struct RemoteConnectRespPayload {
    uint32_t        nonce;
    uint8_t         status;                   // RemoteConnectStatus
    uint8_t         allowRemoteConnect;       // 1 = enabled on laptop
    uint8_t         isConnected;              // 1 = already connected
    uint8_t         isTrusted;                // 1 = PC is in laptop's trusted list
    wchar_t         laptopName[32];
    uint8_t         laptopMac[6];
    uint8_t         laptopDeviceId[16];
    uint8_t         pad[2];
    AppVersionTuple laptopVersion;
};

struct HelloSenderPayload {
    wchar_t         senderName[32];
    uint8_t         preferredCodec; // CodecType
    uint8_t         pad[3];
    uint32_t        targetBitrateMbps;
    uint32_t        targetFps;
    uint8_t         senderMac[6];
    uint8_t         senderDeviceId[16];
    uint8_t         pad2[2];
    AppVersionTuple senderVersion;
};

struct HelloReceiverPayload {
    wchar_t         pcName[32];
    uint32_t        monitorCount;
    MonitorDesc     monitors[kMaxMonitors];
    AppVersionTuple receiverVersion;
};

// Optional trailing identity block appended after HelloReceiverPayload (backwards-compatible with v3)
struct HelloReceiverIdentityExt {
    uint32_t        magic; // kHelloReceiverExtMagic ("S2ID")
    uint8_t         receiverMac[6];
    uint8_t         receiverDeviceId[16];
    uint8_t         pad[2];
};

// Optional trailing ephemeral ECDH P-256 key exchange block for AES-256-GCM LAN encryption
// (appended after HelloSenderPayload or HelloReceiverPayload+HelloReceiverIdentityExt)
struct HelloCryptoExt {
    uint32_t        magic;     // kCryptoExtMagic ("S2CR")
    uint16_t        flags;     // bit 0 = wantEncryption
    uint16_t        pad;
    uint8_t         ecdhPub[64]; // Uncompressed P-256 public key (X[32] || Y[32])
    uint8_t         nonce[16];
};

struct EncryptedUdpHeader {
    uint32_t        magic;     // kEncryptedUdpMagic ("S2EU")
    uint8_t         channelId; // CryptoChannel
    uint8_t         dirFlag;   // 1 = Sender -> Receiver, 2 = Receiver -> Sender
    uint16_t        reserved;
    uint64_t        counter;   // Monotonic per-channel packet counter (56-bit)
};

struct VersionMismatchPayload {
    uint16_t        protocolVersion;
    uint16_t        pad;
    AppVersionTuple appVersion;
    wchar_t         message[64];
};

struct PairChallengePayload {
    uint8_t         nonce[16];
    wchar_t         pcName[32];
    AppVersionTuple pcVersion;
};

struct PairVerifyPayload {
    char            pinCode[8];
    wchar_t         senderName[32];
    uint8_t         senderMac[6];
    uint8_t         senderDeviceId[16];
    uint8_t         pad[2];
};

struct PairResultPayload {
    uint8_t         accepted;
    uint8_t         remembered;
    uint8_t         remainingAttempts;
    uint8_t         pad;
    wchar_t         message[64];
};

struct StartStreamSpec {
    uint32_t monitorIndex;     // PC target monitor index
    uint32_t width;
    uint32_t height;
    uint32_t refreshHz;
    uint8_t  codec;            // CodecType
    uint8_t  pad[3];
    uint32_t bitrateMbps;
    uint32_t targetFps;        // Effective encode/decode FPS
};

struct StartSessionPayload {
    uint32_t streamCount;
    StartStreamSpec streams[kMaxMonitors];
};

struct ReconfigureStreamPayload {
    uint32_t streamIndex;
    uint8_t  codec;            // CodecType
    uint8_t  pad[3];
    uint32_t bitrateMbps;
    uint32_t targetFps;
};

struct HudStreamControlPayload {
    uint8_t  codec;        // CodecType, or 0xFF = keep current
    uint8_t  profileId;    // 0 = keep/none, 1 = WorkText, 2 = VideoCinema, 3 = BatteryMobile
    uint8_t  audioControl; // 0 = keep, 1 = enable, 2 = disable
    uint8_t  dimControl;   // 0 = keep, 1 = enable, 2 = disable
    uint32_t targetFps;    // 0 = Auto, 30/60/90/120, or 0xFFFFFFFFu = keep current
};

struct NetworkFeedbackPayload {
    uint32_t monitorIndex;
    uint8_t  qualityLevel;      // NetworkQualityLevel (0=Good, 1=Warning, 2=Poor)
    uint8_t  recommendedFec;    // FecRedundancyLevel (0=Minimal, 1=Normal, 2=High)
    uint16_t jitterMsX10;       // Jitter in 0.1 ms units
    uint32_t fecRecoveredDelta; // Packets recovered via RS-FEC since last report
    uint32_t fecDroppedDelta;   // Unrecoverable frames dropped since last report
};

struct AudioPacketHeader {
    uint32_t magic;            // kAudioUdpMagic ("S2AU")
    uint32_t seq;              // Monotonic packet sequence number
    uint32_t sampleRate;       // 48000 Hz
    uint16_t channels;         // 2 (Stereo)
    uint16_t bitsPerSample;    // 16 (PCM S16LE) or 4 (IMA-ADPCM)
    uint16_t frameCount;       // Number of audio frames (e.g. 240 = 5 ms @ 48 kHz)
    uint16_t dataBytes;        // Payload bytes following this header
};

struct SessionAckPayload {
    uint32_t accepted; // 1 = OK, 0 = rejected
    uint32_t errorCode;
    wchar_t  message[64];
};

struct RequestKeyframePayload {
    uint32_t monitorIndex;
};

struct VideoFrameHeader {
    uint32_t monitorIndex;
    uint64_t frameIndex;
    uint64_t timestampUs;
    uint32_t width;
    uint32_t height;
    uint8_t  codec;   // CodecType
    uint8_t  pad[3];
    uint32_t flags;   // FrameFlags
    uint32_t dataSize;
};

constexpr size_t kUdpVideoMaxPayloadBytes = 256 * 1024; // Large frames (>256 KB) fall back to reliable TCP
constexpr size_t kUdpVideoShardSize       = 1360;       // Fits comfortably inside 1500B LAN/Wi-Fi MTU

struct UdpVideoShardHeader {
    uint32_t magic;        // kVideoUdpFecMagic ("S2VF")
    uint32_t monitorIndex;
    uint64_t frameIndex;
    uint32_t frameBytes;   // Total serialized [VideoFrameHeader + encoded video bytes]
    uint16_t groupIndex;   // FEC block index within frame (0..)
    uint8_t  groupDataK;   // Data shards K in this block (1..12)
    uint8_t  groupParM;    // RS-FEC parity shards M in this block (0..4)
    uint8_t  shardInGroup; // 0..K-1 = data shard, K..K+M-1 = parity shard
    uint8_t  flags;        // bit 0 = keyframe
    uint16_t shardBytes;   // Exact payload bytes following this header (padded to kUdpVideoShardSize inside FEC math)
};

struct CursorUpdateHeader {
    uint32_t monitorIndex;
    uint8_t  visible;
    uint8_t  shapeChanged;
    uint8_t  shapeType; // DXGI_OUTDUPL_POINTER_SHAPE_TYPE (1=Mono, 2=Color, 4=MaskedColor)
    uint8_t  pad;
    int32_t  x;
    int32_t  y;
    uint32_t shapeWidth;
    uint32_t shapeHeight;
    uint32_t shapePitch;
    uint32_t hotX;
    uint32_t hotY;
    uint32_t dataSize;
};

struct ClipboardHeader {
    uint32_t kind;     // 1 = UTF-16LE text, 2 = CF_DIB image
    uint64_t hash64;
    uint32_t dataSize;
};

struct FileMetaHeader {
    uint32_t transferId;
    uint64_t fileSize;
    uint32_t flags;
    uint32_t nameUtf8Bytes;    // followed by UTF-8 sanitized filename
    uint32_t relPathUtf8Bytes; // followed by UTF-8 sanitized relative subdir path
};

struct FileChunkHeader {
    uint32_t transferId;
    uint64_t offset;
    uint32_t chunkSize;
    uint32_t crc32; // CRC32 of chunk bytes
};

struct FileDonePayload {
    uint32_t transferId;
    uint64_t totalBytes;
    uint32_t totalCrc32;
    uint8_t  ok;
    uint8_t  pad[3];
};

struct FileCancelPayload {
    uint32_t transferId;
    uint32_t reason; // 1 = sender canceled, 2 = receiver canceled
};

struct KvmMouseEvent {
    uint32_t monitorIndex;
    uint8_t  action;     // KvmMouseAction
    uint8_t  isRelative; // 0 = normX/normY in [0..1] of monitorIndex; 1 = normX/normY are pixel deltas (dx, dy) across full Virtual Desktop
    uint8_t  pad[2];
    float    normX;      // 0.0 .. 1.0 inside streamed monitor (or deltaX in pixels when isRelative != 0)
    float    normY;      // 0.0 .. 1.0 inside streamed monitor (or deltaY in pixels when isRelative != 0)
    int32_t  wheelDelta;
};

struct KvmKeyEvent {
    uint16_t vk;
    uint16_t scanCode; // Hardware scancode or UTF-16 code unit when kKeyFlagUnicodeChar is set
    uint8_t  isDown;
    uint8_t  isExtended;
    uint8_t  flags;    // KvmKeyFlags
    uint8_t  pad;
};

#pragma pack(pop)

static_assert(sizeof(HudStreamControlPayload) == 8, "HudStreamControlPayload size must remain 8 bytes");
static_assert(sizeof(KvmKeyEvent) == 8, "KvmKeyEvent size must remain 8 bytes");
static_assert(sizeof(HelloCryptoExt) == 88, "HelloCryptoExt size mismatch");
static_assert(sizeof(EncryptedUdpHeader) == 16, "EncryptedUdpHeader size mismatch");
static_assert(sizeof(NetworkFeedbackPayload) == 16, "NetworkFeedbackPayload size mismatch");

inline AppVersionTuple CurrentAppVersionTuple() {
    AppVersionTuple t{};
    t.major = static_cast<uint16_t>(SCREEN2PC_VERSION_MAJOR);
    t.minor = static_cast<uint16_t>(SCREEN2PC_VERSION_MINOR);
    t.patch = static_cast<uint16_t>(SCREEN2PC_VERSION_PATCH);
    t.build = static_cast<uint16_t>(SCREEN2PC_BUILD_NUMBER);
    return t;
}

inline std::wstring FormatVersionTuple(const AppVersionTuple& t) {
    return std::to_wstring(t.major) + L"." +
           std::to_wstring(t.minor) + L"." +
           std::to_wstring(t.patch) + L"." +
           std::to_wstring(t.build);
}

inline PacketHeader MakeHeader(MsgType type, uint32_t payloadSize, uint32_t reserved = 0) {
    PacketHeader h{};
    h.magic = kProtocolMagic;
    h.version = kProtocolVersion;
    h.type = static_cast<uint16_t>(type);
    h.payloadSize = payloadSize;
    h.reserved = reserved;
    return h;
}

inline bool ValidateHeader(const PacketHeader& h) {
    return h.magic == kProtocolMagic &&
           h.version == kProtocolVersion &&
           h.payloadSize <= kMaxFrameBytes;
}

inline bool CheckHeaderVersion(const PacketHeader& h, uint16_t& outRemoteVersion) {
    outRemoteVersion = 0;
    if (h.magic != kProtocolMagic || h.payloadSize > kMaxFrameBytes) {
        return false;
    }
    outRemoteVersion = h.version;
    return h.version == kProtocolVersion;
}

constexpr uint32_t kMaxCursorDimension = 1024;

inline bool ValidateCursorShapeBuffer(uint8_t shapeType,
                                      uint32_t width,
                                      uint32_t height,
                                      uint32_t pitch,
                                      size_t dataSize,
                                      uint32_t& outActualHeight) {
    outActualHeight = 0;
    if (width == 0 || height == 0 ||
        width > kMaxCursorDimension || height > kMaxCursorDimension) {
        return false;
    }

    if (shapeType == 1) {
        if (height < 2) return false;
        uint32_t actualH = height / 2;
        size_t minPitch = (static_cast<size_t>(width) + 7) / 8;
        if (pitch < minPitch) return false;
        size_t maskBytes = static_cast<size_t>(actualH) * pitch;
        if (maskBytes > dataSize / 2) return false;
        outActualHeight = actualH;
        return true;
    }

    if (shapeType == 2 || shapeType == 4) {
        size_t minPitch = static_cast<size_t>(width) * 4;
        if (pitch < minPitch) return false;
        size_t lastRowOffset = static_cast<size_t>(height - 1) * pitch;
        if (lastRowOffset > dataSize || minPitch > (dataSize - lastRowOffset)) {
            return false;
        }
        outActualHeight = height;
        return true;
    }

    return false;
}

} // namespace s2p
