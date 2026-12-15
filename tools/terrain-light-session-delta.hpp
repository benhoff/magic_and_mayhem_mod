#pragma once
#include "../protocols/include/mnm/light_publication_shadow_v2.h"

class LightDeltaSession {
    Bytes committed_, reply_;
    std::optional<TerrainLightingCycle> cycle_;
    TerrainLightingSnapshot snap_;
    std::array<U, 7> shape_{};
    U generation_ = 0;
    std::optional<TerrainLightField> dialogue_;
    U dialogueSequence_ = 0;

    static U word(const Bytes& data, size_t offset) {
        U value;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }

    static void put(Bytes& data, size_t offset, U value) {
        std::memcpy(data.data() + offset, &value, sizeof(value));
    }

public:
    void observe_publication(unsigned char* lane, const Bytes& request, U sequence) const {
        auto* header = reinterpret_cast<U*>(lane);
        header[MNM_LPS_SEQUENCE] = sequence;
        header[MNM_LPS_GENERATION] = generation_;
        header[MNM_LPS_TICK] = word(request, 104);
        header[MNM_LPS_WIDTH] = shape_[0];
        header[MNM_LPS_HEIGHT] = shape_[1];
        header[MNM_LPS_LAYERS] = shape_[2];
        header[MNM_LPS_EXTENT] = shape_[3];
        header[MNM_LPS_DIALOGUE_SEQUENCE] = 0;
        // World reads the original map's first field pointer at map + 0x7cc.
        std::memcpy(lane + MNM_LPS_HEADER, committed_.data(), shape_[3]);
    }

    void observe_dialogue(unsigned char* lane, U last) {
        auto* header = reinterpret_cast<U*>(lane);
        const U count = header[MNM_LPS_DIALOGUE_COUNT];
        if (count >= MNM_LPS_DIALOGUE_RECORDS) return;
        auto* event = reinterpret_cast<U*>(lane + mnm_lps_dialogue_serial(count));
        header[MNM_LPS_DIALOGUE_SEQUENCE] = 0;
        event[MNM_LPD_RESULT] = MNM_LPD_REFUSED;
        if (!last || event[MNM_LPD_SEQUENCE] != last || event[MNM_LPD_GENERATION] != generation_ ||
            header[MNM_LPS_SEQUENCE] != last || event[MNM_LPD_TICK] != header[MNM_LPS_TICK] ||
            committed_.size() != shape_[3] * MNM_LD_FIELDS)
            return;

        try {
            const U extent = shape_[3];
            if (dialogueSequence_ != last) {
                dialogue_.emplace(shape_[0], shape_[1], shape_[2], TerrainLightingConfig{
                    std::int32_t(shape_[4]), std::int32_t(shape_[5]), std::int32_t(shape_[6])});
                std::array<std::vector<std::int8_t>, MNM_LD_FIELDS> buffers;
                for (U i = 0; i < MNM_LD_FIELDS; ++i) {
                    buffers[i].resize(extent);
                    std::memcpy(buffers[i].data(), committed_.data() + i * extent, extent);
                }
                dialogue_->restoreBuffers(buffers);
                dialogueSequence_ = last;
            }
            dialogue_->stamp({event[MNM_LPD_COLUMN],event[MNM_LPD_ROW],event[MNM_LPD_LAYER],17});
            dialogue_->publish();
            std::memcpy(lane + MNM_LPS_DIALOGUE_FIELD, dialogue_->buffers()[0].data(), extent);
            header[MNM_LPS_DIALOGUE_SEQUENCE] = last;
            event[MNM_LPD_RESULT] = MNM_LPD_APPLIED;
        } catch (const std::exception&) {
            // The ordinary committed result still supplies the next lighting step.
            dialogueSequence_ = 0;
        }
    }

    /* An empty result asks for a dense seed with the same sequence. */
    const Bytes& step(const Bytes& packed, U last) {
        static const Bytes kEmpty{};
        if (packed.size() < 300 || packed.size() > MNM_LIGHT_V1_MAX_BYTES ||
            std::memcmp(packed.data(), MNM_LIGHT_V1_MAGIC, 8) ||
            word(packed, 8) != 1 || word(packed, 12) != 128 ||
            word(packed, 16) != packed.size() ||
            word(packed, 112) > 1 ||
            word(packed, 120) != mnm_light_checksum(packed.data(), U(packed.size())))
            throw std::runtime_error("Lighting delta request header");

        std::array<U, 7> shape;
        for (size_t i = 0; i < shape.size(); ++i) shape[i] = word(packed, 32 + 4 * i);
        const U w = shape[0], h = shape[1], layers = shape[2], count = shape[3];
        const U cc = word(packed, 76), cs = word(packed, 80);
        const U oc = word(packed, 84), os = word(packed, 88);
        const U generation = word(packed, MNM_LD_REQUEST_GENERATION);
        const U base = word(packed, MNM_LD_REQUEST_BASE);
        if (!w || w > 128 || !h || h > 128 || !layers || layers > 32 ||
            count != w * h * ((layers + 1) / 2) ||
            cc > MNM_LIGHT_V1_MAX_SOURCES || cs > MNM_LIGHT_V1_MAX_SOURCES ||
            oc > MNM_LIGHT_V1_MAX_SOURCES || os > oc ||
            word(packed, 68) > 1 || word(packed, 72) > 1 ||
            word(packed, 272) > 1 || word(packed, 292) > 1 || word(packed, 296) > 1 ||
            !generation || generation < generation_ || generation - generation_ > 1)
            throw std::runtime_error("Lighting delta request domain");
        const U prefix = 300 + cc * 28 + oc * 32;
        const U dense = count * MNM_LD_FIELDS;
        if (prefix > packed.size() || prefix + dense > MNM_LIGHT_V1_MAX_BYTES)
            throw std::runtime_error("Lighting delta request extent");
        const U size = U(packed.size()) - prefix;
        const auto* fields = packed.data() + prefix;
        if (!mnm_ld_valid(fields, size, count) || (!base && size != dense))
            throw std::runtime_error("Lighting delta field encoding");
        if (base && (base != last || generation != generation_ || shape != shape_ ||
                     committed_.size() != dense || !cycle_))
            return kEmpty;
        if (!base && generation == generation_ && shape != shape_)
            throw std::runtime_error("Lighting shape changed without a new generation");

        snap_.player = std::int32_t(word(packed, 60));
        snap_.changed = std::int32_t(word(packed, 64));
        snap_.creaturesEnabled = word(packed, 68) != 0;
        snap_.objectsEnabled = word(packed, 72) != 0;
        snap_.creatureScan = cs;
        snap_.objectScan = os;
        snap_.view = {word(packed, 92), word(packed, 96), word(packed, 100)};
        snap_.spectator = TerrainSpectatorLight{word(packed, 92), word(packed, 96)};
        for (U a = 0; a < 8; ++a) {
            std::memcpy(snap_.relations.first[a].data(), packed.data() + 128 + a * 16, 8);
            std::memcpy(snap_.relations.second[a].data(), packed.data() + 128 + a * 16 + 8, 8);
        }
        snap_.creatures.clear();
        snap_.creatures.reserve(cc);
        size_t at = 300;
        for (U i = 0; i < cc; ++i, at += 28) {
            const U active = word(packed, at), enabled = word(packed, at + 4);
            if (active > 1 || enabled > 1 || word(packed, at + 24))
                throw std::runtime_error("Creature flags/reserved");
            snap_.creatures.push_back({active != 0, enabled != 0, std::int32_t(word(packed, at + 8)),
                                       word(packed, at + 12), word(packed, at + 16), word(packed, at + 20)});
        }
        snap_.objects.clear();
        snap_.objects.reserve(oc);
        for (U i = 0; i < oc; ++i, at += 32) {
            const U active = word(packed, at);
            if (active > 1 || word(packed, at + 28))
                throw std::runtime_error("Object flags/reserved");
            snap_.objects.push_back({active != 0, word(packed, at + 4), word(packed, at + 8),
                                     word(packed, at + 12), word(packed, at + 16),
                                     word(packed, at + 20), word(packed, at + 24)});
        }

        const TerrainCreatureLightState cstate{
            word(packed, 256), word(packed, 260), word(packed, 264), word(packed, 268), word(packed, 272) != 0};
        const TerrainStaticLightState ostate{
            word(packed, 276), word(packed, 280), word(packed, 284), word(packed, 288),
            word(packed, 292) != 0, word(packed, 296) != 0};

        if (!cycle_ || shape != shape_) {
            cycle_.emplace(w, h, layers, TerrainLightingConfig{
                std::int32_t(shape[4]), std::int32_t(shape[5]), std::int32_t(shape[6])});
            committed_.resize(dense);
        }

        unsigned char* committedPtrs[MNM_LD_FIELDS];
        unsigned char* cyclePtrs[MNM_LD_FIELDS];
        auto& cycleBuffers = cycle_->mutableBuffers();
        for (U i = 0; i < MNM_LD_FIELDS; ++i) {
            committedPtrs[i] = committed_.data() + i * count;
            cyclePtrs[i] = reinterpret_cast<unsigned char*>(cycleBuffers[i].data());
        }
        mnm_ld_apply(fields, size, committedPtrs, count);
        mnm_ld_apply(fields, size, cyclePtrs, count);

        try {
            cycle_->restoreStates(cstate, ostate);
            cycle_->step(snap_);
        } catch (...) {
            cycle_.reset();
            committed_.clear();
            throw;
        }

        const unsigned char* next[MNM_LD_FIELDS];
        for (U i = 0; i < MNM_LD_FIELDS; ++i)
            next[i] = reinterpret_cast<const unsigned char*>(cycle_->field().buffers()[i].data());

        reply_.resize(MNM_LD_REPLY_PREFIX + dense);
        std::memcpy(reply_.data(), MNM_LIGHT_V1_REPLY, 8);
        put(reply_, 8, 1);
        put(reply_, 16, word(packed, 20));
        put(reply_, 20, word(packed, 24));
        put(reply_, 24, word(packed, 28));
        put(reply_, 28, word(packed, 120));
        const auto& c = cycle_->creatures();
        const auto& o = cycle_->objects();
        const std::array<U, 12> state{0, c.phase, c.remaining, c.quota, c.cursor, c.published,
                                      o.phase, o.remaining, o.quota, o.cursor, o.active, o.requested};
        std::memcpy(reply_.data() + 32, state.data(), 48);

        const U encoded = mnm_ld_encode(reply_.data() + MNM_LD_REPLY_PREFIX, next,
                                        committed_.data(), count);
        reply_.resize(MNM_LD_REPLY_PREFIX + encoded);
        put(reply_, 12, U(reply_.size()));
        put(reply_, MNM_LD_REPLY_GENERATION, generation);
        put(reply_, MNM_LD_REPLY_CHECKSUM, mnm_ld_reply_checksum(reply_.data(), U(reply_.size())));

        mnm_ld_apply(reply_.data() + MNM_LD_REPLY_PREFIX, encoded, committedPtrs, count);
        shape_ = shape;
        generation_ = generation;
        return reply_;
    }
};
