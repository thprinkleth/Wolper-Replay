#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ReplayStreamValidation {
    constexpr int Protocol = 5;
    constexpr int TickRate = 30;
    constexpr int MinDelaySeconds = 3, MaxDelaySeconds = 60, DefaultDelaySeconds = 5;
    constexpr int ChunkHalfSeconds(const int delaySeconds) {
        return std::clamp(delaySeconds / 5, 1, 8);
    }
    constexpr int ChunkFrames(const int delaySeconds) {
        return ChunkHalfSeconds(delaySeconds) * TickRate / 2;
    }
    constexpr std::size_t MaxChunk = 4 * 1024 * 1024;
    constexpr std::uint64_t MaxStream = 128 * 1024 * 1024;
    constexpr int MaxChunks = 32768, MaxFrame = 4000000;
    constexpr float MaxSeconds = 35 * 60;
    constexpr float MinFrameDelta = 0.0001f;
    constexpr double TimingTolerance = 0.001;
    enum class Kind {
        Start,
        Header,
        Data
    };
    struct Route {
        int id = 0, index = 0;
        Kind kind = Kind::Start;
    };
    inline Route ParseRoute(std::string_view path) {
        const auto number = [](std::string_view value, int maximum) {
            int n = -1;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), n);
            if (value.empty() || (value.size() > 1 && value.front() == '0') || result.ec != std::errc{} || result.ptr != value.data() + value.size() || n < 0 || n > maximum) throw std::runtime_error("Invalid stream route number.");
            return n;
        };
        if (!path.starts_with('/')) throw std::runtime_error("Invalid stream route.");
        path.remove_prefix(1);
        const auto slash = path.find('/');
        if (slash == std::string_view::npos) throw std::runtime_error("Invalid stream route.");
        Route route;
        route.id = number(path.substr(0, slash), 2000000000);
        if (!route.id) throw std::runtime_error("Invalid stream identifier.");
        path.remove_prefix(slash + 1);
        if (path == "_start.bin") return route;
        const auto dot = path.find('.');
        if (dot == std::string_view::npos) throw std::runtime_error("Invalid stream filename.");
        route.index = number(path.substr(0, dot), MaxChunks - 1);
        if (path.substr(dot) == ".hdr.bin")
            route.kind = Kind::Header;
        else if (path.substr(dot) == ".data.bin")
            route.kind = Kind::Data;
        else
            throw std::runtime_error("Invalid stream filename.");
        return route;
    }
    template<class T>
    T Read(std::span<const std::uint8_t> data, std::size_t offset) {
        if (offset > data.size() || sizeof(T) > data.size() - offset) throw std::runtime_error("Truncated replay field.");
        T value;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }
    // Validates the outer demo envelope only. Actor/RPC packet payloads still
    // enter the game's parser and MUST come from a trusted publisher and relay.
    class Validator {
        int id = 0, next = 0, frame = 0;
        float seconds = 0;
        float lastDelta = 0;
        double elapsed = 0;
        std::uint64_t total = 0;
        bool started = false, finished = false;
        std::vector<std::uint8_t> header;

    public:
        void Accept(const Route& route, std::span<const std::uint8_t> body) {
            if (id && route.id != id) throw std::runtime_error("Stream identity changed.");
            if (route.kind == Kind::Start) {
                if (next || body.size() != 12) throw std::runtime_error("Unsupported stream timing header.");
                const int delay = Read<int>(body, 8);
                if (Read<int>(body, 0) != TickRate || delay % TickRate || delay < MinDelaySeconds * TickRate || delay > MaxDelaySeconds * TickRate || Read<int>(body, 4) != ChunkFrames(delay / TickRate)) throw std::runtime_error("Unsupported stream timing header.");
                id = route.id;
                started = true;
                return;
            }
            if (!started || finished || route.index != next) throw std::runtime_error("Unexpected replay chunk sequence.");
            if (route.kind == Kind::Header) {
                if (body.size() != 20) throw std::runtime_error("Invalid replay chunk header size.");
                const auto begin = Read<float>(body, 0), end = Read<float>(body, 4);
                const int first = Read<int>(body, 8), last = Read<int>(body, 12), final = Read<int>(body, 16);
                if (!std::isfinite(begin) || !std::isfinite(end) || begin < 0 || end < begin || end > MaxSeconds || std::abs(begin - seconds) > 0.01f || first != frame || last < first || last > MaxFrame || (final != 0 && final != 1) || (final && next == 0)) throw std::runtime_error("Invalid replay chunk bounds.");
                if (!header.empty() && !std::equal(header.begin(), header.end(), body.begin(), body.end())) throw std::runtime_error("Replay chunk header changed during retry.");
                header.assign(body.begin(), body.end());
                return;
            }
            if (header.empty() || body.empty() || body.size() > MaxChunk || total + body.size() > MaxStream) throw std::runtime_error("Replay payload has no header or exceeds a size limit.");
            std::size_t offset = 0;
            int observed = frame;
            float observedDelta = lastDelta;
            double observedSeconds = elapsed;
            if (!next) {
                if (body.size() < 16 || Read<int>(body, 0) != 10897 || Read<int>(body, 4) != 1532151 || Read<int>(body, 8) != -1 || Read<int>(body, 12) != 0) throw std::runtime_error("Unsupported streamed demo header or metadata.");
                offset = 16;
            }
            while (offset < body.size()) {
                const auto delta = Read<float>(body, offset);
                const int number = Read<int>(body, offset + 4), length = Read<int>(body, offset + 8);
                if (!std::isfinite(delta) || delta < 0 || delta > 60 || number < observed || number > observed + 1 || number > MaxFrame || length < 0 || length > 512 || std::size_t(length) > body.size() - offset - 12) throw std::runtime_error("Invalid replay packet envelope.");
                if (next == 0 && offset == 16 && number != 0) throw std::runtime_error("Replay does not start at frame zero.");
                if (number > observed) {
                    // Tiny deltas can fail to advance the native float timing loop.
                    if (delta < MinFrameDelta) throw std::runtime_error("Replay frame delta is too small.");
                    observedSeconds += delta;
                    observedDelta = delta;
                } else if (delta != observedDelta) {
                    throw std::runtime_error("Replay frame delta changed within a frame.");
                }
                observed = number;
                offset += 12 + length;
            }
            if (observed != Read<int>(header, 12)) throw std::runtime_error("Replay payload does not match its chunk header.");
            if (observedSeconds > MaxSeconds || std::abs(observedSeconds - Read<float>(header, 4)) > TimingTolerance) throw std::runtime_error("Replay record timing does not match its chunk header.");
            lastDelta = observedDelta;
            elapsed = observedSeconds;
            total += body.size();
            frame = observed;
            seconds = Read<float>(header, 4);
            finished = Read<int>(header, 16) != 0;
            ++next;
            header.clear();
        }
    };
} // namespace ReplayStreamValidation
