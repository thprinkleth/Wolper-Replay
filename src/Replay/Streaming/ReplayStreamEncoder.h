#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <vector>

#include "src/Replay/Streaming/ReplayStreamValidation.h"

namespace ReplayStreamEncoder {
    using Bytes = std::vector<std::uint8_t>;
    template<class T>
    T Read(const Bytes& bytes, std::size_t offset) {
        T value;
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    }
    template<class T>
    void Append(Bytes& bytes, T value) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(&value);
        bytes.insert(bytes.end(), p, p + sizeof(value));
    }
    // Owns bytes only. An upload must commit successfully before encoder state advances.
    class Encoder {
        Bytes pending;
        int metadata = -1, lastFrame = 0, chunkFrame = 0;
        float lastDelta = 0;
        double elapsed = 0, chunkSeconds = 0;
        double chunkLength;

    public:
        explicit Encoder(const double chunkLength) : chunkLength(chunkLength) {}
        std::uint64_t offset = 0;
        int chunks = 0;
        bool finished = false;
        using Reader = std::function<Bytes(std::uint64_t, std::size_t)>;
        using Emit = std::function<void(int, const Bytes&)>;
        void Poll(std::uint64_t size, const Reader& read, const Emit& emit) {
            if (finished) return;
            if (size < offset || size > 2000000000) throw std::runtime_error("Recording was truncated or is too large.");
            auto header = read(0, 16);
            if (header.size() != 16) return;
            const int declared = Read<int>(header, 8), meta = Read<int>(header, 12);
            if (Read<int>(header, 0) != 10897 || Read<int>(header, 4) != 1532151 || declared < -1 || meta != 0) throw std::runtime_error("Unsupported recording header.");
            if (!offset) {
                auto initial = read(16, meta);
                if (initial.size() != static_cast<std::size_t>(meta)) return;
                const int growing = -1;
                std::memcpy(header.data() + 8, &growing, 4);
                pending = std::move(header);
                pending.insert(pending.end(), initial.begin(), initial.end());
                metadata = meta;
                offset = 16 + meta;
            }
            if (meta != metadata) throw std::runtime_error("Recording metadata changed.");
            const auto publish = [&](bool final) {
                Bytes body;
                Append(body, static_cast<float>(chunkSeconds));
                Append(body, static_cast<float>(elapsed));
                Append(body, chunkFrame);
                Append(body, lastFrame);
                Append(body, int(final));
                body.insert(body.end(), pending.begin(), pending.end());
                emit(chunks, body); // Retry this identical chunk if the server response was lost.
                ++chunks;
                chunkFrame = lastFrame;
                chunkSeconds = elapsed;
                pending.clear();
                finished = final;
            };
            for (int i = 0; i < 100000 && offset < size; ++i) {
                auto record = read(offset, 12);
                if (record.size() != 12) {
                    if (declared >= 0) throw std::runtime_error("Incomplete final replay record.");
                    return;
                }
                const auto delta = Read<float>(record, 0);
                const int frame = Read<int>(record, 4), length = Read<int>(record, 8);
                if (!std::isfinite(delta) || delta < 0 || delta > 60 || frame < lastFrame || frame > lastFrame + 1 || frame > ReplayStreamValidation::MaxFrame || length < 0 || length > 512 || (frame == lastFrame && delta != lastDelta) || (frame > lastFrame && delta < ReplayStreamValidation::MinFrameDelta)) throw std::runtime_error("Invalid replay record.");
                auto payload = read(offset + 12, length);
                if (payload.size() != static_cast<std::size_t>(length)) {
                    if (declared >= 0) throw std::runtime_error("Incomplete final replay packet.");
                    return;
                }
                if (frame > lastFrame) {
                    if (elapsed + delta > ReplayStreamValidation::MaxSeconds) throw std::runtime_error("Live recordings cannot exceed 35 minutes.");
                    if (elapsed - chunkSeconds >= chunkLength) publish(false);
                    elapsed += delta;
                    lastFrame = frame;
                    lastDelta = delta;
                }
                if (pending.size() + record.size() + payload.size() > 4 * 1024 * 1024) throw std::runtime_error("Replay chunk exceeds 4 MiB.");
                pending.insert(pending.end(), record.begin(), record.end());
                pending.insert(pending.end(), payload.begin(), payload.end());
                offset += record.size() + payload.size();
            }
            if (declared >= 0 && offset == size) {
                if (declared != lastFrame) throw std::runtime_error("Final replay frame does not match its header.");
                if (!chunks) publish(false);
                if (pending.empty()) {
                    Append(pending, lastDelta);
                    Append(pending, lastFrame);
                    Append(pending, 0);
                }
                publish(true);
            }
        }
    };
} // namespace ReplayStreamEncoder
