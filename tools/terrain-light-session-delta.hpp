#pragma once
#include "../protocols/include/mnm/light_publication_shadow_v2.h"

class LightDeltaSession {
    Bytes committed_, expanded_;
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
    Bytes step(const Bytes& packed, U last) {
        if (packed.size() < 300 ||
            std::memcmp(packed.data(), MNM_LIGHT_V1_MAGIC, 8) ||
            word(packed, 8) != 1 || word(packed, 12) != 128 ||
            word(packed, 16) != packed.size() ||
            word(packed, 120) != mnm_light_checksum(packed.data(), U(packed.size())))
            throw std::runtime_error("Lighting delta request header");

        std::array<U, 7> shape;
        for (size_t i = 0; i < shape.size(); ++i) shape[i] = word(packed, 32 + 4 * i);
        const U w = shape[0], h = shape[1], layers = shape[2], count = shape[3];
        const U creatures = word(packed, 76), objects = word(packed, 84);
        const U generation = word(packed, MNM_LD_REQUEST_GENERATION);
        const U base = word(packed, MNM_LD_REQUEST_BASE);
        if (!w || w > 128 || !h || h > 128 || !layers || layers > 32 ||
            count != w * h * ((layers + 1) / 2) ||
            creatures > MNM_LIGHT_V1_MAX_SOURCES || objects > MNM_LIGHT_V1_MAX_SOURCES ||
            !generation || generation < generation_ || generation - generation_ > 1)
            throw std::runtime_error("Lighting delta request domain");
        const U prefix = 300 + creatures * 28 + objects * 32;
        const U dense = count * MNM_LD_FIELDS;
        if (prefix > packed.size() || prefix + dense > MNM_LIGHT_V1_MAX_BYTES)
            throw std::runtime_error("Lighting delta request extent");
        const U size = U(packed.size()) - prefix;
        const auto* fields = packed.data() + prefix;
        if (!mnm_ld_valid(fields, size, count) || (!base && size != dense))
            throw std::runtime_error("Lighting delta field encoding");
        if (base && (base != last || generation != generation_ || shape != shape_ ||
                     committed_.size() != dense))
            return {};
        if (!base && generation == generation_ && shape != shape_)
            throw std::runtime_error("Lighting shape changed without a new generation");

        expanded_.resize(prefix + dense);
        auto& input = expanded_;
        std::memcpy(input.data(), packed.data(), prefix);
        if (size < dense) std::memcpy(input.data() + prefix, committed_.data(), dense);
        unsigned char* decoded[MNM_LD_FIELDS];
        for (U i = 0; i < MNM_LD_FIELDS; ++i) decoded[i] = input.data() + prefix + i * count;
        mnm_ld_apply(fields, size, decoded, count);
        put(input, 16, U(input.size()));
        put(input, MNM_LD_REQUEST_BASE, 0);
        put(input, MNM_LD_REQUEST_GENERATION, 0);
        // The V2 checksum already covers the prefix and encoded fields.
        // The private expansion needs no second wire checksum.
        const Bytes result = evaluateTerrainLighting(input, LightingChecksum::validated_delta);
        const unsigned char* next[MNM_LD_FIELDS];
        for (U i = 0; i < MNM_LD_FIELDS; ++i) next[i] = result.data() + 80 + i * count;
        Bytes reply(MNM_LD_REPLY_PREFIX + dense);
        std::memcpy(reply.data(), result.data(), 80);
        const U encoded = mnm_ld_encode(reply.data() + MNM_LD_REPLY_PREFIX, next,
                                        input.data() + prefix, count);
        reply.resize(MNM_LD_REPLY_PREFIX + encoded);
        put(reply, 12, U(reply.size()));
        put(reply, MNM_LD_REPLY_GENERATION, generation);
        put(reply, MNM_LD_REPLY_CHECKSUM, mnm_ld_reply_checksum(reply.data(), U(reply.size())));
        committed_.assign(result.begin() + 80, result.end());
        shape_ = shape;
        generation_ = generation;
        return reply;
    }
};
