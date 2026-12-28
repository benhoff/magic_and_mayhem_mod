#include "simulation/pe32_lockstep.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <sstream>

namespace mnm::game {
namespace {

constexpr std::uint8_t kWireMagic[4] = {'M', 'N', 'L', '1'};
constexpr std::size_t kWireHeaderBytes = 16; // magic(4), opcode(1), sender(1), eventCount(2), targetFrame(4), sequence(4)
constexpr std::size_t kWireEventBytes = 18;  // opcode(1), peerSlot(1), arg0(4), arg1(4), arg2(4), arg3(4)
constexpr std::size_t kWireTextLenBytes = 2;

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
}

void appendI32(std::vector<std::uint8_t>& out, std::int32_t v) {
    appendU32(out, static_cast<std::uint32_t>(v));
}

void writeU16(std::uint8_t* p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xffu);
    p[1] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
}

void writeU32(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xffu);
    p[1] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
    p[2] = static_cast<std::uint8_t>((v >> 16u) & 0xffu);
    p[3] = static_cast<std::uint8_t>((v >> 24u) & 0xffu);
}

std::uint16_t readU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8u);
}

std::uint32_t readU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) |
           (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::int32_t readI32(const std::uint8_t* p) {
    return static_cast<std::int32_t>(readU32(p));
}

std::string trimAscii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string stripComment(std::string_view line) {
    bool inQuotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            inQuotes = !inQuotes;
        } else if (!inQuotes) {
            if (c == ';' || c == '#') {
                return std::string(line.substr(0, i));
            }
            if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
                return std::string(line.substr(0, i));
            }
        }
    }
    return std::string(line);
}

std::string unquote(std::string s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

std::optional<std::int32_t> parseInt32(std::string_view sv) {
    std::int32_t value = 0;
    const char* first = sv.data();
    const char* last = sv.data() + sv.size();
    auto res = std::from_chars(first, last, value);
    if (res.ec != std::errc{} || res.ptr != last) {
        return std::nullopt;
    }
    return value;
}

std::optional<bool> parseBool(std::string_view sv) {
    std::string lower = toLowerAscii(sv);
    if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
        return true;
    }
    if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
        return false;
    }
    return std::nullopt;
}

} // namespace

std::int32_t pe32ClampMessageDelayFrames(std::int32_t frames) {
    return std::clamp(frames, kPe32MinMessageDelayFrames, kPe32MaxMessageDelayFrames);
}

std::int32_t pe32LockstepDelayMs(std::int32_t delayFrames) {
    return pe32ClampMessageDelayFrames(delayFrames) * kPe32LockstepTickMs;
}

std::uint32_t pe32PrngValidationWord(std::uint32_t rngA, std::uint32_t rngB) {
    return rngA ^ rngB;
}

bool pe32PrngValidationMatches(std::uint32_t localWord, std::uint32_t remoteWord) {
    return localWord == remoteWord;
}

Pe32PlaybackFrameState pe32PlaybackFrameState(std::uint32_t recordedFrame,
                                              std::uint32_t currentFrame) {
    if (recordedFrame < currentFrame) {
        return Pe32PlaybackFrameState::OutOfSynch;
    }
    if (recordedFrame == currentFrame) {
        return Pe32PlaybackFrameState::ExecuteNow;
    }
    return Pe32PlaybackFrameState::WaitFuture;
}

bool pe32HostReceivesOpcode(std::uint8_t opcode) {
    return opcode == 0 || opcode == 1 || (opcode >= 19 && opcode <= 22);
}

bool pe32ClientReceivesOpcode(std::uint8_t opcode) {
    return opcode <= 2 || (opcode >= 16 && opcode <= 18) || opcode == 23 || opcode == 24;
}

bool pe32BattleEventExecutesOpcode(std::uint8_t opcode) {
    return (opcode >= 3 && opcode <= 14) || (opcode >= 25 && opcode <= 27);
}

Pe32WireOpcodeClass pe32ClassifyWireOpcode(std::uint8_t opcode) {
    if (opcode > kPe32LockstepMaxOpcode || opcode == 15) {
        return Pe32WireOpcodeClass::ReservedOrUnknown;
    }
    if (opcode == 1) {
        return Pe32WireOpcodeClass::LockstepFrame;
    }
    if (opcode == 3) {
        return Pe32WireOpcodeClass::PrngValidation;
    }
    if (opcode == 4) {
        return Pe32WireOpcodeClass::SpellCast;
    }
    if (opcode >= 5 && opcode <= 14) {
        return Pe32WireOpcodeClass::BattleOrder;
    }
    if (opcode == 25) {
        return Pe32WireOpcodeClass::PlayerDrop;
    }
    if (opcode == 26) {
        return Pe32WireOpcodeClass::LockstepPause;
    }
    if (opcode == 27) {
        return Pe32WireOpcodeClass::LockstepResume;
    }
    return Pe32WireOpcodeClass::SessionControl;
}

std::string pe32FormatChatLine(std::string_view sender, std::string_view text) {
    std::string out;
    out.reserve(sender.size() + text.size() + 4);
    out.push_back('[');
    out.append(sender);
    out.append("]: ");
    out.append(text);
    return out;
}

std::int32_t Pe32NetworkConfig::delayFramesFor(Pe32LockstepTransport transport) const {
    switch (transport) {
        case Pe32LockstepTransport::IpxLan:
            return pe32ClampMessageDelayFrames(messageDelayFramesLan);
        case Pe32LockstepTransport::TcpIp:
            return pe32ClampMessageDelayFrames(messageDelayFramesNet);
        case Pe32LockstepTransport::Serial:
        case Pe32LockstepTransport::Modem:
            return pe32ClampMessageDelayFrames(messageDelayFramesSerial);
    }
    return pe32ClampMessageDelayFrames(messageDelayFramesNet);
}

Pe32NetworkConfig parsePe32NetworkConfig(std::string_view cfgText) {
    Pe32NetworkConfig cfg;
    std::string section;
    std::istringstream iss{std::string(cfgText)};
    std::string rawLine;
    while (std::getline(iss, rawLine)) {
        std::string line = trimAscii(stripComment(rawLine));
        if (line.empty()) {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            section = toLowerAscii(trimAscii(std::string_view(line).substr(1, line.size() - 2)));
            continue;
        }
        if (section != "network" && section != "battle_log") {
            continue;
        }
        std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = toLowerAscii(trimAscii(std::string_view(line).substr(0, eq)));
        std::string val = trimAscii(std::string_view(line).substr(eq + 1));
        if (section == "network") {
            if (key == "messagedelayframes_lan") {
                if (auto n = parseInt32(val)) {
                    cfg.messageDelayFramesLan = pe32ClampMessageDelayFrames(*n);
                }
            } else if (key == "messagedelayframes_net") {
                if (auto n = parseInt32(val)) {
                    cfg.messageDelayFramesNet = pe32ClampMessageDelayFrames(*n);
                }
            } else if (key == "messagedelayframes_serial") {
                if (auto n = parseInt32(val)) {
                    cfg.messageDelayFramesSerial = pe32ClampMessageDelayFrames(*n);
                }
            } else if (key == "messageresenddelay") {
                if (auto n = parseInt32(val); n && *n > 0) {
                    cfg.messageResendDelayMs = *n;
                }
            } else if (key == "validationmessages") {
                if (auto b = parseBool(val)) {
                    cfg.validationMessages = *b;
                }
            } else if (key == "numrandomspells") {
                if (auto n = parseInt32(val); n && *n >= 0) {
                    cfg.numRandomSpells = *n;
                }
            } else if (key == "networklogging") {
                if (auto b = parseBool(val)) {
                    cfg.networkLogging = *b;
                }
            } else if (key == "netrandomlog") {
                if (auto b = parseBool(val)) {
                    cfg.netRandomLog = *b;
                }
            } else if (key == "neteffectslog") {
                if (auto b = parseBool(val)) {
                    cfg.netEffectsLog = *b;
                }
            }
        } else if (section == "battle_log") {
            if (key == "logbuffersize") {
                if (auto n = parseInt32(val); n && *n >= 0) {
                    cfg.logBufferSize = *n;
                }
            } else if (key == "logfilename") {
                std::string unquoted = unquote(val);
                if (!unquoted.empty()) {
                    cfg.logFileName = std::move(unquoted);
                }
            }
        }
    }
    return cfg;
}

Pe32NetPacketHeader pe32MakeSessionSetupHeader0x00() {
    return Pe32NetPacketHeader{
        0u,
        static_cast<std::uint32_t>(Pe32LockstepOpcode::SessionSetup),
        static_cast<std::uint32_t>(kPe32NetPacketSessionSetupBytes),
    };
}

Pe32NetPacketHeader pe32MakePauseHeader0x1a() {
    return Pe32NetPacketHeader{
        0u,
        static_cast<std::uint32_t>(Pe32LockstepOpcode::LockstepPause),
        static_cast<std::uint32_t>(kPe32NetPacketPauseBytes),
    };
}

Pe32NetPacketHeader pe32MakeResumeHeader0x1b() {
    return Pe32NetPacketHeader{
        0u,
        static_cast<std::uint32_t>(Pe32LockstepOpcode::LockstepResume),
        static_cast<std::uint32_t>(kPe32NetPacketResumeBytes),
    };
}

Pe32NetPacketHeader pe32MakeSpellCastHeader0x04() {
    return Pe32NetPacketHeader{
        0u,
        static_cast<std::uint32_t>(Pe32LockstepOpcode::SpellCast),
        static_cast<std::uint32_t>(kPe32PackedCastCommandBytes),
    };
}

std::array<std::uint8_t, kPe32NetPacketHeaderBytes> pe32EncodeNetPacketHeader(
    const Pe32NetPacketHeader& header) {
    std::array<std::uint8_t, kPe32NetPacketHeaderBytes> out{};
    writeU32(out.data() + 0, header.flags);
    writeU32(out.data() + 4, header.opcode);
    writeU32(out.data() + 8, header.length);
    return out;
}

bool pe32DecodeNetPacketHeader(const std::uint8_t* data,
                               std::size_t size,
                               Pe32NetPacketHeader& outHeader) {
    if (data == nullptr || size < kPe32NetPacketHeaderBytes) {
        return false;
    }
    outHeader.flags = readU32(data + 0);
    outHeader.opcode = readU32(data + 4);
    outHeader.length = readU32(data + 8);
    return true;
}

void pe32PackCastCommandPayload(const Pe32CastDescriptor& descriptor,
                                Pe32PackedCastCommand& outPacket) {
    // Exact 0x00533fa0 byte layout (+0x0c..+0x20, 21 B payload; +0x1b untouched; word 9 unread).
    outPacket[0x0c] = static_cast<std::uint8_t>(descriptor[0] & 0xffu);
    writeU16(outPacket.data() + 0x0d, static_cast<std::uint16_t>(descriptor[1] & 0xffffu));
    writeU16(outPacket.data() + 0x0f, static_cast<std::uint16_t>(descriptor[2] & 0xffffu));
    writeU16(outPacket.data() + 0x11, static_cast<std::uint16_t>(descriptor[3] & 0xffffu));
    writeU16(outPacket.data() + 0x13, static_cast<std::uint16_t>(descriptor[4] & 0xffffu));
    writeU16(outPacket.data() + 0x15, static_cast<std::uint16_t>(descriptor[5] & 0xffffu));
    writeU16(outPacket.data() + 0x17, static_cast<std::uint16_t>(descriptor[6] & 0xffffu));
    outPacket[0x19] = static_cast<std::uint8_t>(descriptor[7] & 0xffu);
    outPacket[0x1a] = static_cast<std::uint8_t>(descriptor[8] & 0xffu);
    // outPacket[0x1b] intentionally untouched (padding byte in 0x00533fa0 / 0x00534000).
    writeU32(outPacket.data() + 0x1c, descriptor[10]);
    outPacket[0x20] = static_cast<std::uint8_t>(descriptor[11] & 0xffu);
}

void pe32UnpackCastCommandPayload(const Pe32PackedCastCommand& packet,
                                  Pe32CastDescriptor& outDescriptor) {
    // Exact 0x00534000 inverse layout; outDescriptor[9] remains caller-owned and untouched.
    outDescriptor[0] = static_cast<std::uint32_t>(packet[0x0c]);
    outDescriptor[1] = static_cast<std::uint32_t>(readU16(packet.data() + 0x0d));
    outDescriptor[2] = static_cast<std::uint32_t>(readU16(packet.data() + 0x0f));
    outDescriptor[3] = static_cast<std::uint32_t>(readU16(packet.data() + 0x11));
    outDescriptor[4] = static_cast<std::uint32_t>(readU16(packet.data() + 0x13));
    outDescriptor[5] = static_cast<std::uint32_t>(readU16(packet.data() + 0x15));
    outDescriptor[6] = static_cast<std::uint32_t>(readU16(packet.data() + 0x17));
    outDescriptor[7] = (packet[0x19] == 0xffu) ? 0xffffffffu : static_cast<std::uint32_t>(packet[0x19]);
    outDescriptor[8] = (packet[0x1a] == 0xffu) ? 0xffffffffu : static_cast<std::uint32_t>(packet[0x1a]);
    // outDescriptor[9] intentionally untouched.
    outDescriptor[10] = readU32(packet.data() + 0x1c);
    outDescriptor[11] = static_cast<std::uint32_t>(packet[0x20]);
}

Pe32PackedCastCommand pe32BuildPackedCastCommand(const Pe32CastDescriptor& descriptor) {
    Pe32PackedCastCommand packet{};
    const auto headerBytes = pe32EncodeNetPacketHeader(pe32MakeSpellCastHeader0x04());
    std::copy(headerBytes.begin(), headerBytes.end(), packet.begin());
    pe32PackCastCommandPayload(descriptor, packet);
    return packet;
}

bool pe32ShouldEnqueueMultiplayerCast(std::int32_t humanPlayerCount) {
    // Exact 0x0057c6e8..0x0057c6eb: `cmp eax, 1; jle direct_local`.
    return humanPlayerCount > 1;
}

Pe32CastDispatchMode pe32DispatchCastOrMpEnqueue(
    std::int32_t humanPlayerCount,
    const Pe32CastDescriptor& descriptor,
    const std::function<void(const Pe32CastDescriptor&)>& directExecute,
    const std::function<void(const Pe32PackedCastCommand&)>& netEnqueue) {
    if (pe32ShouldEnqueueMultiplayerCast(humanPlayerCount)) {
        const Pe32PackedCastCommand packet = pe32BuildPackedCastCommand(descriptor);
        if (netEnqueue) {
            netEnqueue(packet);
        }
        return Pe32CastDispatchMode::MultiplayerNetEnqueue;
    }
    if (directExecute) {
        directExecute(descriptor);
    }
    return Pe32CastDispatchMode::DirectLocalExecute;
}

Pe32NetPacketHeader pe32RequestLockstepPause(Pe32LockstepControlState& state,
                                             std::int32_t showDialogFlag) {
    state.pauseShowDialogFlag = showDialogFlag;
    return pe32MakePauseHeader0x1a();
}

Pe32NetPacketHeader pe32RequestLockstepResume() {
    return pe32MakeResumeHeader0x1b();
}

void pe32ArmHostTimerFlag(Pe32LockstepControlState& state) {
    state.hostTimerArmed = true;
}

std::int32_t pe32DecrementPendingLobbySync(Pe32LockstepControlState& state) {
    --state.pendingLobbyWizardSyncCount;
    return state.pendingLobbyWizardSyncCount;
}

bool encodeLockstepPacket(const Pe32LockstepPacket& packet,
                          std::vector<std::uint8_t>& outBytes,
                          std::string* error) {
    if (packet.opcode > kPe32LockstepMaxOpcode) {
        if (error) {
            *error = "lockstep packet opcode exceeds PE32 range (0..27)";
        }
        return false;
    }
    if (packet.senderSlot > kPe32LockstepMaxPeers) {
        if (error) {
            *error = "lockstep packet senderSlot exceeds maximum peer count";
        }
        return false;
    }
    for (const auto& ev : packet.events) {
        if (ev.opcode > kPe32LockstepMaxOpcode) {
            if (error) {
                *error = "embedded lockstep event opcode exceeds PE32 range (0..27)";
            }
            return false;
        }
    }
    const std::size_t totalBytes =
        kWireHeaderBytes +
        packet.events.size() * kWireEventBytes +
        kWireTextLenBytes +
        packet.text.size();
    if (totalBytes > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "lockstep packet exceeds 1024-byte (0x400) PE32 frame buffer limit";
        }
        return false;
    }
    outBytes.clear();
    outBytes.reserve(totalBytes);
    outBytes.insert(outBytes.end(), std::begin(kWireMagic), std::end(kWireMagic));
    outBytes.push_back(packet.opcode);
    outBytes.push_back(packet.senderSlot);
    appendU16(outBytes, static_cast<std::uint16_t>(packet.events.size()));
    appendU32(outBytes, packet.targetFrame);
    appendU32(outBytes, packet.sequence);
    for (const auto& ev : packet.events) {
        outBytes.push_back(ev.opcode);
        outBytes.push_back(ev.peerSlot);
        appendU32(outBytes, ev.arg0);
        appendI32(outBytes, ev.arg1);
        appendI32(outBytes, ev.arg2);
        appendI32(outBytes, ev.arg3);
    }
    appendU16(outBytes, static_cast<std::uint16_t>(packet.text.size()));
    outBytes.insert(outBytes.end(), packet.text.begin(), packet.text.end());
    return true;
}

bool decodeLockstepPacket(const std::uint8_t* data,
                          std::size_t size,
                          Pe32LockstepPacket& outPacket,
                          std::string* error) {
    if (data == nullptr || size < kWireHeaderBytes + kWireTextLenBytes) {
        if (error) {
            *error = "lockstep packet truncated below minimum header size";
        }
        return false;
    }
    if (size > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "lockstep packet exceeds 1024-byte (0x400) PE32 frame buffer limit";
        }
        return false;
    }
    if (data[0] != kWireMagic[0] || data[1] != kWireMagic[1] ||
        data[2] != kWireMagic[2] || data[3] != kWireMagic[3]) {
        if (error) {
            *error = "lockstep packet magic/version mismatch";
        }
        return false;
    }
    const std::uint8_t opcode = data[4];
    const std::uint8_t senderSlot = data[5];
    if (opcode > kPe32LockstepMaxOpcode) {
        if (error) {
            *error = "lockstep packet opcode out of PE32 range (0..27)";
        }
        return false;
    }
    if (senderSlot > kPe32LockstepMaxPeers) {
        if (error) {
            *error = "lockstep packet senderSlot out of range";
        }
        return false;
    }
    const std::uint16_t eventCount = readU16(data + 6);
    const std::uint32_t targetFrame = readU32(data + 8);
    const std::uint32_t sequence = readU32(data + 12);

    const std::size_t eventsBytes = static_cast<std::size_t>(eventCount) * kWireEventBytes;
    if (kWireHeaderBytes + eventsBytes + kWireTextLenBytes > size) {
        if (error) {
            *error = "lockstep packet event payload truncated";
        }
        return false;
    }
    std::vector<Pe32LockstepEvent> events;
    events.reserve(eventCount);
    std::size_t offset = kWireHeaderBytes;
    for (std::uint16_t i = 0; i < eventCount; ++i) {
        Pe32LockstepEvent ev;
        ev.opcode = data[offset];
        ev.peerSlot = data[offset + 1];
        if (ev.opcode > kPe32LockstepMaxOpcode) {
            if (error) {
                *error = "embedded lockstep event opcode out of PE32 range (0..27)";
            }
            return false;
        }
        ev.arg0 = readU32(data + offset + 2);
        ev.arg1 = readI32(data + offset + 6);
        ev.arg2 = readI32(data + offset + 10);
        ev.arg3 = readI32(data + offset + 14);
        events.push_back(ev);
        offset += kWireEventBytes;
    }
    const std::uint16_t textLen = readU16(data + offset);
    offset += kWireTextLenBytes;
    if (offset + textLen != size) {
        if (error) {
            *error = "lockstep packet text length does not match remaining frame bytes";
        }
        return false;
    }
    outPacket.opcode = opcode;
    outPacket.senderSlot = senderSlot;
    outPacket.targetFrame = targetFrame;
    outPacket.sequence = sequence;
    outPacket.events = std::move(events);
    outPacket.text.assign(reinterpret_cast<const char*>(data + offset), textLen);
    return true;
}

bool decodeLockstepPacket(const std::vector<std::uint8_t>& bytes,
                          Pe32LockstepPacket& outPacket,
                          std::string* error) {
    return decodeLockstepPacket(bytes.data(), bytes.size(), outPacket, error);
}

bool Pe32LockstepHost::registerPeer(std::uint8_t peerSlot, std::string name) {
    if (peerSlot == 0 || peerSlot > kPe32LockstepMaxPeers) {
        return false;
    }
    PeerState state;
    state.name = name.empty() ? ("Peer" + std::to_string(peerSlot)) : std::move(name);
    peers_[peerSlot] = std::move(state);
    return true;
}

bool Pe32LockstepHost::removePeer(std::uint8_t peerSlot) {
    return peers_.erase(peerSlot) > 0;
}

void Pe32LockstepHost::resetForNewMatch() {
    pendingByFrame_.clear();
    authoritativeHistory_.clear();
    droppedMatchPeers_.clear();
    rejoinStartFrameByPeer_.clear();
    pendingHostEvents_.clear();
    scheduledHostEvents_.clear();
    sessionStarted_ = false;
    for (auto& kv : peers_) {
        kv.second.ready = false;
    }
}

bool Pe32LockstepHost::isPeerConnected(std::uint8_t peerSlot) const {
    return peers_.find(peerSlot) != peers_.end();
}

bool Pe32LockstepHost::isPeerReady(std::uint8_t peerSlot) const {
    auto it = peers_.find(peerSlot);
    return it != peers_.end() && it->second.ready;
}

std::string Pe32LockstepHost::peerName(std::uint8_t peerSlot) const {
    auto it = peers_.find(peerSlot);
    return (it != peers_.end()) ? it->second.name : std::string{};
}

bool Pe32LockstepHost::isPeerDroppedInMatch(std::uint8_t peerSlot) const {
    return sessionStarted_ && droppedMatchPeers_.find(peerSlot) != droppedMatchPeers_.end();
}

std::optional<std::uint8_t> Pe32LockstepHost::findDroppedMatchPeerByName(
    std::string_view name) const {
    if (!sessionStarted_ || name.empty()) {
        return std::nullopt;
    }
    const std::string needle = toLowerAscii(trimAscii(name));
    if (needle.empty()) {
        return std::nullopt;
    }
    for (const auto& kv : droppedMatchPeers_) {
        if (toLowerAscii(trimAscii(kv.second)) == needle) {
            return kv.first;
        }
    }
    return std::nullopt;
}

std::string Pe32LockstepHost::droppedMatchPeerName(std::uint8_t peerSlot) const {
    auto it = droppedMatchPeers_.find(peerSlot);
    return (it != droppedMatchPeers_.end()) ? it->second : std::string{};
}

std::optional<std::uint8_t> Pe32LockstepHost::firstActivePeerSlot() const {
    if (peers_.empty()) {
        return std::nullopt;
    }
    return peers_.begin()->first;
}

std::uint32_t Pe32LockstepHost::latestAuthoritativeFrame() const {
    return authoritativeHistory_.empty() ? 0u : authoritativeHistory_.rbegin()->first;
}

std::uint32_t Pe32LockstepHost::highestKnownFrame() const {
    std::uint32_t highest = latestAuthoritativeFrame();
    if (!pendingByFrame_.empty()) {
        highest = std::max(highest, pendingByFrame_.rbegin()->first);
    }
    return highest;
}

std::vector<Pe32LockstepPacket> Pe32LockstepHost::authoritativeFramesFrom(
    std::uint32_t fromFrame) const {
    std::vector<Pe32LockstepPacket> out;
    for (auto it = authoritativeHistory_.lower_bound(fromFrame);
         it != authoritativeHistory_.end(); ++it) {
        out.push_back(it->second);
    }
    return out;
}

bool Pe32LockstepHost::admitRejoiningPeer(
    std::uint8_t peerSlot,
    std::string name,
    std::uint32_t rejoinFrame,
    std::vector<Pe32LockstepPacket>& outBroadcasts) {
    if (!sessionStarted_ || peerSlot == 0u || peerSlot > kPe32LockstepMaxPeers ||
        isPeerConnected(peerSlot)) {
        return false;
    }
    if (!authoritativeHistory_.empty() && rejoinFrame <= latestAuthoritativeFrame()) {
        return false;
    }
    const auto droppedIt = droppedMatchPeers_.find(peerSlot);
    std::string effectiveName = std::move(name);
    if (effectiveName.empty() && droppedIt != droppedMatchPeers_.end()) {
        effectiveName = droppedIt->second;
    }
    if (effectiveName.empty()) {
        effectiveName = "Peer" + std::to_string(peerSlot);
    }
    if (droppedIt != droppedMatchPeers_.end()) {
        droppedMatchPeers_.erase(droppedIt);
    }
    PeerState state;
    state.name = std::move(effectiveName);
    state.ready = true;
    peers_[peerSlot] = std::move(state);
    rejoinStartFrameByPeer_[peerSlot] = rejoinFrame;

    Pe32LockstepEvent reclaimEv;
    reclaimEv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop);
    reclaimEv.peerSlot = 0;
    reclaimEv.arg0 = peerSlot;
    reclaimEv.arg1 = 1; // 1 = reclaim wizard control from AI takeover
    scheduledHostEvents_[rejoinFrame].push_back(reclaimEv);

    flushCompletedPendingFrames(outBroadcasts);
    return true;
}

std::optional<std::uint32_t> Pe32LockstepHost::oldestPendingFrame() const {
    if (pendingByFrame_.empty()) {
        return std::nullopt;
    }
    return pendingByFrame_.begin()->first;
}

std::uint32_t Pe32LockstepHost::missingPeerMaskForFrame(std::uint32_t frame) const {
    if (peers_.empty() || authoritativeHistory_.find(frame) != authoritativeHistory_.end()) {
        return 0u;
    }
    const auto pit = pendingByFrame_.find(frame);
    std::uint32_t mask = 0u;
    for (const auto& kv : peers_) {
        if (kv.first == 0u || kv.first > kPe32LockstepMaxPeers) {
            continue;
        }
        const auto rjIt = rejoinStartFrameByPeer_.find(kv.first);
        if (rjIt != rejoinStartFrameByPeer_.end() && frame < rjIt->second) {
            continue;
        }
        if (pit == pendingByFrame_.end() || pit->second.find(kv.first) == pit->second.end()) {
            mask |= (1u << (kv.first - 1u));
        }
    }
    return mask;
}

std::optional<Pe32LockstepPacket> Pe32LockstepHost::cachedAuthoritativeFrame(
    std::uint32_t frame) const {
    auto it = authoritativeHistory_.find(frame);
    if (it == authoritativeHistory_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void Pe32LockstepHost::flushCompletedPendingFrames(
    std::vector<Pe32LockstepPacket>& outBroadcasts) {
    if (peers_.empty()) {
        pendingByFrame_.clear();
        return;
    }
    for (auto it = pendingByFrame_.begin(); it != pendingByFrame_.end();) {
        const std::uint32_t frame = it->first;
        if (authoritativeHistory_.find(frame) != authoritativeHistory_.end()) {
            it = pendingByFrame_.erase(it);
            continue;
        }
        auto& slotMap = it->second;
        bool complete = true;
        for (const auto& peerKv : peers_) {
            const auto rjIt = rejoinStartFrameByPeer_.find(peerKv.first);
            if (rjIt != rejoinStartFrameByPeer_.end() && frame < rjIt->second) {
                continue;
            }
            if (slotMap.find(peerKv.first) == slotMap.end()) {
                complete = false;
                break;
            }
        }
        if (!complete) {
            ++it;
            continue;
        }
        Pe32LockstepPacket auth;
        auth.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
        auth.senderSlot = 0;
        auth.targetFrame = frame;
        auth.sequence = nextSequence_++;
        if (!pendingHostEvents_.empty()) {
            for (const auto& hev : pendingHostEvents_) {
                auth.events.push_back(hev);
            }
            pendingHostEvents_.clear();
        }
        if (const auto schedIt = scheduledHostEvents_.find(frame);
            schedIt != scheduledHostEvents_.end()) {
            for (const auto& hev : schedIt->second) {
                auth.events.push_back(hev);
            }
            scheduledHostEvents_.erase(schedIt);
        }
        // Deterministic merge ordered strictly by ascending surviving peerSlot.
        for (const auto& peerKv : peers_) {
            const auto rjIt = rejoinStartFrameByPeer_.find(peerKv.first);
            if (rjIt != rejoinStartFrameByPeer_.end()) {
                if (frame < rjIt->second) {
                    continue;
                }
                rejoinStartFrameByPeer_.erase(rjIt);
            }
            const auto& evs = slotMap[peerKv.first];
            for (auto ev : evs) {
                ev.peerSlot = peerKv.first;
                auth.events.push_back(ev);
            }
        }
        authoritativeHistory_[frame] = auth;
        outBroadcasts.push_back(std::move(auth));
        it = pendingByFrame_.erase(it);
    }
}

bool Pe32LockstepHost::ingestClientPacket(
    const Pe32LockstepPacket& packet,
    std::vector<Pe32LockstepPacket>& outBroadcasts) {
    if (!pe32HostReceivesOpcode(packet.opcode)) {
        ++ignoredOpcodes_;
        return false;
    }
    switch (static_cast<Pe32LockstepOpcode>(packet.opcode)) {
        case Pe32LockstepOpcode::SessionSetup: {
            if (packet.senderSlot == 0 || packet.senderSlot > kPe32LockstepMaxPeers) {
                return false;
            }
            registerPeer(packet.senderSlot, packet.text);
            Pe32LockstepPacket ack;
            ack.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionSetup);
            ack.senderSlot = 0;
            ack.sequence = nextSequence_++;
            ack.text = peers_[packet.senderSlot].name;
            outBroadcasts.push_back(std::move(ack));
            return true;
        }
        case Pe32LockstepOpcode::HostLobbyReady: {
            auto it = peers_.find(packet.senderSlot);
            if (it == peers_.end()) {
                return false;
            }
            it->second.ready = true;
            Pe32LockstepPacket lobby;
            lobby.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientLobbyState);
            lobby.senderSlot = 0;
            lobby.sequence = nextSequence_++;
            lobby.text = it->second.name;
            outBroadcasts.push_back(std::move(lobby));

            bool allReady = !peers_.empty();
            for (const auto& kv : peers_) {
                if (!kv.second.ready) {
                    allReady = false;
                    break;
                }
            }
            if (allReady && !sessionStarted_) {
                sessionStarted_ = true;
                Pe32LockstepPacket start;
                start.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::SessionStart);
                start.senderSlot = 0;
                start.sequence = nextSequence_++;
                outBroadcasts.push_back(std::move(start));
            }
            return true;
        }
        case Pe32LockstepOpcode::HostChatBroadcast: {
            auto it = peers_.find(packet.senderSlot);
            if (it == peers_.end()) {
                return false;
            }
            Pe32LockstepPacket chat;
            chat.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientChatMessage);
            chat.senderSlot = 0;
            chat.sequence = nextSequence_++;
            chat.text = pe32FormatChatLine(it->second.name, packet.text);
            outBroadcasts.push_back(std::move(chat));
            return true;
        }
        case Pe32LockstepOpcode::HostClientDisconnect: {
            const auto peerIt = peers_.find(packet.senderSlot);
            if (peerIt == peers_.end()) {
                return false;
            }
            const std::string droppedName = peerIt->second.name;
            peers_.erase(peerIt);
            rejoinStartFrameByPeer_.erase(packet.senderSlot);
            if (sessionStarted_) {
                droppedMatchPeers_[packet.senderSlot] = droppedName;
            }
            Pe32LockstepPacket dc;
            dc.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::ClientHostDisconnect);
            dc.senderSlot = 0;
            dc.sequence = nextSequence_++;
            dc.targetFrame = packet.targetFrame;
            Pe32LockstepEvent dropEv;
            dropEv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop);
            dropEv.peerSlot = packet.senderSlot;
            dropEv.arg0 = packet.senderSlot;
            dropEv.arg1 = 0;
            dc.events.push_back(dropEv);
            outBroadcasts.push_back(std::move(dc));
            if (sessionStarted_) {
                // Also attach deterministic PlayerDrop to the next authoritative frame so
                // surviving peers engage AI takeover on the exact same simulation tick.
                Pe32LockstepEvent syncDropEv = dropEv;
                syncDropEv.peerSlot = 0;
                pendingHostEvents_.push_back(syncDropEv);
            }
            // Flush any already-queued frames that are now complete for all surviving peers
            // so mid-battle disconnects never deadlock surviving peers on in-flight turns.
            flushCompletedPendingFrames(outBroadcasts);
            return true;
        }
        case Pe32LockstepOpcode::HostResendRequest: {
            auto it = authoritativeHistory_.find(packet.targetFrame);
            if (it != authoritativeHistory_.end()) {
                ++resendReplies_;
                outBroadcasts.push_back(it->second);
            }
            return true;
        }
        case Pe32LockstepOpcode::LockstepFrame: {
            if (peers_.find(packet.senderSlot) == peers_.end()) {
                return false;
            }
            // If authoritative frame was already emitted (e.g. duplicate arrival), ignore.
            if (authoritativeHistory_.find(packet.targetFrame) != authoritativeHistory_.end()) {
                return true;
            }
            auto& slotMap = pendingByFrame_[packet.targetFrame];
            if (slotMap.find(packet.senderSlot) == slotMap.end()) {
                slotMap.emplace(packet.senderSlot, packet.events);
            }
            flushCompletedPendingFrames(outBroadcasts);
            return true;
        }
        default:
            ++ignoredOpcodes_;
            return false;
    }
}

Pe32LockstepClient::Pe32LockstepClient(std::uint8_t peerSlot,
                                       Pe32LockstepTransport transport,
                                       Pe32NetworkConfig config)
    : peerSlot_(peerSlot),
      transport_(transport),
      config_(std::move(config)),
      delayFrames_(config_.delayFramesFor(transport)) {}

bool Pe32LockstepClient::setPeerSlot(std::uint8_t slot) {
    if (slot == 0u || slot > kPe32LockstepMaxPeers || sessionStarted_ || !turnBuffer_.empty()) {
        return false;
    }
    peerSlot_ = slot;
    return true;
}

void Pe32LockstepClient::resetForNewMatch() {
    sessionStarted_ = false;
    paused_ = false;
    desynced_ = false;
    quitPosted_ = false;
    lastDiagnostic_.clear();
    droppedPeers_.clear();
    outgoingEvents_.clear();
    localPrngRing_.clear();
    turnBuffer_.clear();
    rejoinCommitFrame_.reset();
    lastResendFrame_ = 0xffffffffu;
    lastResendBucket_ = 0;
}

bool Pe32LockstepClient::setDelayFrames(std::int32_t frames) {
    if (!turnBuffer_.empty()) {
        return false;
    }
    delayFrames_ = pe32ClampMessageDelayFrames(frames);
    return true;
}

void Pe32LockstepClient::primeInitialLookahead() {
    for (std::int32_t f = 0; f < delayFrames_; ++f) {
        Pe32LockstepPacket emptyFrame;
        emptyFrame.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
        emptyFrame.senderSlot = 0;
        emptyFrame.targetFrame = static_cast<std::uint32_t>(f);
        emptyFrame.sequence = 0;
        turnBuffer_.emplace(static_cast<std::uint32_t>(f), std::move(emptyFrame));
    }
}

void Pe32LockstepClient::prepareForReconnect(std::uint32_t snapshotFrame, bool paused) {
    sessionStarted_ = true;
    paused_ = paused;
    desynced_ = false;
    quitPosted_ = false;
    lastDiagnostic_.clear();
    outgoingEvents_.clear();
    localPrngRing_.clear();
    turnBuffer_.clear();
    lastResendFrame_ = 0xffffffffu;
    lastResendBucket_ = 0;
    rejoinCommitFrame_ = std::numeric_limits<std::uint32_t>::max();
    const auto primedLimit = static_cast<std::uint32_t>(std::max<std::int32_t>(0, delayFrames_));
    for (std::uint32_t f = snapshotFrame; f < primedLimit; ++f) {
        Pe32LockstepPacket emptyFrame;
        emptyFrame.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
        emptyFrame.senderSlot = 0;
        emptyFrame.targetFrame = f;
        emptyFrame.sequence = 0;
        turnBuffer_.emplace(f, std::move(emptyFrame));
    }
}

void Pe32LockstepClient::setRejoinCommitFrame(std::uint32_t rejoinFrame) {
    rejoinCommitFrame_ = rejoinFrame;
}

bool Pe32LockstepClient::shouldSendFramePacketFor(std::uint32_t currentFrame) const {
    if (!rejoinCommitFrame_.has_value()) {
        return true;
    }
    const auto targetFrame =
        currentFrame + static_cast<std::uint32_t>(std::max<std::int32_t>(0, delayFrames_));
    return targetFrame >= *rejoinCommitFrame_;
}

void Pe32LockstepClient::recordLocalPrngWord(std::uint32_t sampledFrame,
                                             std::uint32_t prngWord) {
    localPrngRing_[sampledFrame] = prngWord;
    // Keep ring bounded (retain generous window beyond max lookahead).
    while (localPrngRing_.size() > 64) {
        localPrngRing_.erase(localPrngRing_.begin());
    }
}

std::optional<std::uint32_t> Pe32LockstepClient::localPrngWord(
    std::uint32_t sampledFrame) const {
    auto it = localPrngRing_.find(sampledFrame);
    if (it == localPrngRing_.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool Pe32LockstepClient::queueLocalEvent(Pe32LockstepEvent event) {
    if (!pe32BattleEventExecutesOpcode(event.opcode)) {
        return false;
    }
    event.peerSlot = peerSlot_;
    outgoingEvents_.push_back(event);
    return true;
}

Pe32LockstepPacket Pe32LockstepClient::buildClientFramePacket(
    std::uint32_t currentFrame,
    std::uint32_t localPrng) {
    recordLocalPrngWord(currentFrame, localPrng);

    Pe32LockstepPacket pkt;
    pkt.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::LockstepFrame);
    pkt.senderSlot = peerSlot_;
    pkt.targetFrame = currentFrame + static_cast<std::uint32_t>(delayFrames_);
    pkt.sequence = nextSequence_++;
    if (config_.validationMessages) {
        Pe32LockstepEvent prngEv;
        prngEv.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::PrngValidation);
        prngEv.peerSlot = peerSlot_;
        prngEv.arg0 = localPrng;
        prngEv.arg1 = static_cast<std::int32_t>(currentFrame);
        pkt.events.push_back(prngEv);
    }
    const std::size_t maxBatch =
        std::min(outgoingEvents_.size(), kPe32LockstepMaxEventsPerClientFrame);
    for (std::size_t i = 0; i < maxBatch; ++i) {
        pkt.events.push_back(outgoingEvents_[i]);
    }
    outgoingEvents_.erase(outgoingEvents_.begin(),
                          outgoingEvents_.begin() + static_cast<std::ptrdiff_t>(maxBatch));
    return pkt;
}

bool Pe32LockstepClient::ingestHostPacket(const Pe32LockstepPacket& packet) {
    if (!pe32ClientReceivesOpcode(packet.opcode)) {
        ++ignoredOpcodes_;
        return false;
    }
    switch (static_cast<Pe32LockstepOpcode>(packet.opcode)) {
        case Pe32LockstepOpcode::SessionSetup:
        case Pe32LockstepOpcode::ClientLobbyState:
        case Pe32LockstepOpcode::ClientResendNotify:
        case Pe32LockstepOpcode::ClientSessionControl:
            return true;
        case Pe32LockstepOpcode::SessionStart:
            sessionStarted_ = true;
            return true;
        case Pe32LockstepOpcode::ClientChatMessage:
            chatLog_.push_back(packet.text);
            return true;
        case Pe32LockstepOpcode::ClientHostDisconnect:
            for (const auto& ev : packet.events) {
                if (ev.opcode == static_cast<std::uint8_t>(Pe32LockstepOpcode::PlayerDrop)) {
                    droppedPeers_.insert(static_cast<std::uint8_t>(ev.arg0));
                }
            }
            return true;
        case Pe32LockstepOpcode::LockstepFrame:
            turnBuffer_[packet.targetFrame] = packet;
            if (packet.targetFrame == lastResendFrame_) {
                lastResendFrame_ = 0xffffffffu;
                lastResendBucket_ = 0;
            }
            return true;
        default:
            ++ignoredOpcodes_;
            return false;
    }
}

bool Pe32LockstepClient::canAdvanceFrame(std::uint32_t currentFrame) const {
    if (desynced_ || quitPosted_) {
        return false;
    }
    return turnBuffer_.find(currentFrame) != turnBuffer_.end();
}

std::optional<Pe32LockstepPacket> Pe32LockstepClient::pollResendRequest(
    std::uint32_t currentFrame,
    std::uint32_t elapsedStallMs) {
    if (canAdvanceFrame(currentFrame) || desynced_ || quitPosted_) {
        return std::nullopt;
    }
    const std::uint32_t resendDelay =
        static_cast<std::uint32_t>(std::max<std::int32_t>(1, config_.messageResendDelayMs));
    if (elapsedStallMs < resendDelay) {
        return std::nullopt;
    }
    const std::uint32_t bucket = elapsedStallMs / resendDelay;
    if (currentFrame == lastResendFrame_ && bucket <= lastResendBucket_) {
        return std::nullopt;
    }
    lastResendFrame_ = currentFrame;
    lastResendBucket_ = bucket;
    ++resendRequests_;

    Pe32LockstepPacket req;
    req.opcode = static_cast<std::uint8_t>(Pe32LockstepOpcode::HostResendRequest);
    req.senderSlot = peerSlot_;
    req.targetFrame = currentFrame;
    req.sequence = nextSequence_++;
    return req;
}

Pe32FrameExecuteReport Pe32LockstepClient::executeFrame(
    std::uint32_t currentFrame,
    const EventCallback& callback) {
    Pe32FrameExecuteReport report;
    if (desynced_ || quitPosted_) {
        report.status = Pe32FrameExecuteStatus::AlreadyAborted;
        report.diagnostic = lastDiagnostic_;
        return report;
    }
    auto it = turnBuffer_.find(currentFrame);
    if (it == turnBuffer_.end()) {
        report.status = Pe32FrameExecuteStatus::MissingFrame;
        return report;
    }
    const Pe32LockstepPacket frame = std::move(it->second);
    turnBuffer_.erase(it);

    for (const auto& ev : frame.events) {
        if (!pe32BattleEventExecutesOpcode(ev.opcode)) {
            continue;
        }
        switch (static_cast<Pe32LockstepOpcode>(ev.opcode)) {
            case Pe32LockstepOpcode::PrngValidation: {
                if (config_.validationMessages) {
                    const std::uint32_t sampledFrame = static_cast<std::uint32_t>(ev.arg1);
                    auto localWord = localPrngWord(sampledFrame);
                    if (localWord.has_value()) {
                        ++report.validatedPrngChecks;
                        if (!pe32PrngValidationMatches(*localWord, ev.arg0)) {
                            desynced_ = true;
                            quitPosted_ = true;
                            lastDiagnostic_ = kPe32LockstepPrngDesyncMessage;
                            report.status = Pe32FrameExecuteStatus::PrngDesync;
                            report.diagnostic = lastDiagnostic_;
                            return report;
                        }
                    }
                }
                ++report.executedEvents;
                break;
            }
            case Pe32LockstepOpcode::PlayerDrop: {
                if (ev.arg1 == 1) {
                    droppedPeers_.erase(static_cast<std::uint8_t>(ev.arg0));
                } else {
                    droppedPeers_.insert(static_cast<std::uint8_t>(ev.arg0));
                }
                ++report.executedEvents;
                if (callback) {
                    callback(ev);
                }
                break;
            }
            case Pe32LockstepOpcode::LockstepPause: {
                paused_ = true;
                ++report.executedEvents;
                if (callback) {
                    callback(ev);
                }
                break;
            }
            case Pe32LockstepOpcode::LockstepResume: {
                paused_ = false;
                ++report.executedEvents;
                if (callback) {
                    callback(ev);
                }
                break;
            }
            default: {
                ++report.executedEvents;
                if (callback) {
                    callback(ev);
                }
                break;
            }
        }
    }
    report.status = Pe32FrameExecuteStatus::Executed;
    return report;
}

bool encodeBattleLogRecord(const Pe32BattleLogRecord& record,
                           std::vector<std::uint8_t>& outBytes,
                           std::string* error) {
    std::vector<std::uint8_t> payload;
    if (!encodeLockstepPacket(record.framePacket, payload, error)) {
        return false;
    }
    if (payload.size() > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "battle log payload exceeds 1024-byte (0x400) limit";
        }
        return false;
    }
    // Exact 20-byte (0x14) header matching 0x005383c0..0x00538488 stride.
    std::vector<std::uint8_t> encoded;
    encoded.reserve(kPe32LockstepEventHeaderBytes + payload.size());
    appendU32(encoded, record.recordedFrame);
    appendU32(encoded, static_cast<std::uint32_t>(payload.size()));
    appendU32(encoded, static_cast<std::uint32_t>(record.framePacket.events.size()));
    appendU32(encoded, record.prngWord);
    appendU32(encoded, record.flags);
    encoded.insert(encoded.end(), payload.begin(), payload.end());
    outBytes.insert(outBytes.end(), encoded.begin(), encoded.end());
    return true;
}

bool decodeBattleLogRecord(const std::uint8_t* data,
                           std::size_t size,
                           Pe32BattleLogRecord& outRecord,
                           std::size_t* bytesConsumed,
                           std::string* error) {
    if (data == nullptr || size < kPe32LockstepEventHeaderBytes) {
        if (error) {
            *error = "battle log record truncated below 20-byte (0x14) header";
        }
        return false;
    }
    const std::uint32_t recordedFrame = readU32(data + 0);
    const std::uint32_t payloadSize = readU32(data + 4);
    const std::uint32_t eventCount = readU32(data + 8);
    const std::uint32_t prngWord = readU32(data + 12);
    const std::uint32_t flags = readU32(data + 16);
    if (payloadSize > kPe32LockstepFrameBufferBytes) {
        if (error) {
            *error = "battle log payload exceeds 1024-byte (0x400) limit";
        }
        return false;
    }
    if (kPe32LockstepEventHeaderBytes + payloadSize > size) {
        if (error) {
            *error = "battle log payload truncated";
        }
        return false;
    }
    Pe32LockstepPacket pkt;
    if (!decodeLockstepPacket(data + kPe32LockstepEventHeaderBytes, payloadSize, pkt, error)) {
        return false;
    }
    if (pkt.events.size() != eventCount) {
        if (error) {
            *error = "battle log header eventCount mismatch";
        }
        return false;
    }
    outRecord.recordedFrame = recordedFrame;
    outRecord.prngWord = prngWord;
    outRecord.flags = flags;
    outRecord.framePacket = std::move(pkt);
    if (bytesConsumed) {
        *bytesConsumed = kPe32LockstepEventHeaderBytes + payloadSize;
    }
    return true;
}

bool Pe32BattleLogPlayer::loadStream(const std::vector<std::uint8_t>& streamBytes,
                                     std::string* error) {
    records_.clear();
    cursor_ = 0;
    desynced_ = false;
    quitPosted_ = false;
    lastDiagnostic_.clear();

    std::size_t offset = 0;
    while (offset < streamBytes.size()) {
        Pe32BattleLogRecord rec;
        std::size_t consumed = 0;
        if (!decodeBattleLogRecord(streamBytes.data() + offset,
                                   streamBytes.size() - offset,
                                   rec,
                                   &consumed,
                                   error)) {
            records_.clear();
            return false;
        }
        records_.push_back(std::move(rec));
        offset += consumed;
    }
    return true;
}

void Pe32BattleLogPlayer::appendRecord(Pe32BattleLogRecord record) {
    records_.push_back(std::move(record));
}

Pe32PlaybackFrameState Pe32BattleLogPlayer::stepPlayback(
    std::uint32_t currentFrame,
    Pe32BattleLogRecord* outRecord,
    std::string* diagnostic) {
    if (desynced_ || quitPosted_) {
        if (diagnostic) {
            *diagnostic = lastDiagnostic_;
        }
        return Pe32PlaybackFrameState::OutOfSynch;
    }
    if (cursor_ >= records_.size()) {
        return Pe32PlaybackFrameState::WaitFuture;
    }
    const auto state = pe32PlaybackFrameState(records_[cursor_].recordedFrame, currentFrame);
    if (state == Pe32PlaybackFrameState::OutOfSynch) {
        desynced_ = true;
        quitPosted_ = true;
        lastDiagnostic_ = kPe32LockstepPlaybackDesyncMessage;
        if (diagnostic) {
            *diagnostic = lastDiagnostic_;
        }
        return Pe32PlaybackFrameState::OutOfSynch;
    }
    if (state == Pe32PlaybackFrameState::ExecuteNow) {
        if (outRecord) {
            *outRecord = records_[cursor_];
        }
        ++cursor_;
        return Pe32PlaybackFrameState::ExecuteNow;
    }
    return Pe32PlaybackFrameState::WaitFuture;
}

} // namespace mnm::game
