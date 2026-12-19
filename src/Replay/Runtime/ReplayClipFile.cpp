#include "src/Replay/Runtime/ReplayClipFile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include <windows.h>

namespace ReplayClipFile {
    namespace {
        using Bytes = std::vector<std::uint8_t>;

        constexpr std::size_t kHeaderBytes = sizeof(std::int32_t) * 4;
        constexpr std::size_t kRecordHeaderBytes = sizeof(float) + sizeof(std::int32_t) + sizeof(std::uint32_t);
        constexpr std::size_t kMaximumPacketBytes = 512;

        // UNetConnection packet fields. Each limit is a power of two, so every
        // field has a fixed width and can be rewritten in place.
        constexpr unsigned kPacketIdBits = 14;
        constexpr unsigned kChannelBits = 11;
        constexpr unsigned kSequenceBits = 10;
        constexpr unsigned kChannelTypeBits = 3;
        constexpr unsigned kBunchSizeBits = 12;
        constexpr std::uint32_t kPacketIdCount = 1u << kPacketIdBits;
        constexpr std::uint32_t kSequenceCount = 1u << kSequenceBits;
        constexpr std::size_t kChannelCount = std::size_t{1} << kChannelBits;

        constexpr std::int32_t kSentinelFrame = 1;
        constexpr std::int32_t kFirstClipFrame = 2;

        struct Header {
            std::int32_t version = 0;
            std::int32_t changelist = 0;
            std::int32_t frames = 0;
        };

        struct Record {
            float delta = 0.0f;
            std::int32_t frame = 0;
            const std::uint8_t* payload = nullptr;
            std::uint32_t length = 0;
        };

        struct Bunch {
            // Header start (after the item's acknowledgement flag) and the bit
            // after its data.
            std::size_t begin = 0;
            std::size_t end = 0;
            std::size_t sequenceBit = 0;
            std::uint32_t channel = 0;
            std::uint32_t sequence = 0;
            bool open = false;
            bool close = false;
            bool reliable = false;
        };

        template<typename T>
        T ReadUnaligned(const std::uint8_t* bytes) {
            T value{};
            std::memcpy(&value, bytes, sizeof(value));
            return value;
        }

        template<typename T>
        void Append(Bytes& bytes, const T value) {
            const auto* const raw = reinterpret_cast<const std::uint8_t*>(&value);
            bytes.insert(bytes.end(), raw, raw + sizeof(value));
        }

        void AppendRecord(Bytes& bytes, const float delta, const std::int32_t frame, const std::uint8_t* payload, const std::size_t length) {
            Append(bytes, delta);
            Append(bytes, frame);
            Append(bytes, static_cast<std::uint32_t>(length));
            if (length) bytes.insert(bytes.end(), payload, payload + length);
        }

        void WriteBits(std::uint8_t* data, const std::size_t position, const std::uint32_t value, const unsigned count) {
            for (unsigned index = 0; index < count; ++index) {
                const std::size_t bit = position + index;
                const auto mask = static_cast<std::uint8_t>(1u << (bit & 7));
                if ((value >> index) & 1u) {
                    data[bit >> 3] |= mask;
                } else {
                    data[bit >> 3] &= static_cast<std::uint8_t>(~mask);
                }
            }
        }

        class BitReader {
        public:
            BitReader(const std::uint8_t* data, const std::size_t bits) : data_(data), bits_(bits) {}

            std::uint32_t Read(const unsigned count) {
                std::uint32_t value = 0;
                for (unsigned index = 0; index < count; ++index) {
                    if (position_ >= bits_) {
                        failed_ = true;
                        return 0;
                    }
                    value |= static_cast<std::uint32_t>((data_[position_ >> 3] >> (position_ & 7)) & 1u) << index;
                    ++position_;
                }
                return value;
            }

            void Skip(const std::size_t count) {
                if (count > bits_ - position_) {
                    failed_ = true;
                    return;
                }
                position_ += count;
            }

            std::size_t Position() const {
                return position_;
            }

            bool AtEnd() const {
                return failed_ || position_ >= bits_;
            }

            bool Failed() const {
                return failed_;
            }

        private:
            const std::uint8_t* data_;
            std::size_t bits_;
            std::size_t position_ = 0;
            bool failed_ = false;
        };

        class BitWriter {
        public:
            void Put(const std::uint32_t value, const unsigned count) {
                for (unsigned index = 0; index < count; ++index)
                    PutBit(((value >> index) & 1u) != 0);
            }

            void Copy(const std::uint8_t* data, const std::size_t begin, const std::size_t end) {
                for (std::size_t bit = begin; bit < end; ++bit)
                    PutBit(((data[bit >> 3] >> (bit & 7)) & 1u) != 0);
            }

            void Overwrite(const std::size_t position, const std::uint32_t value, const unsigned count) {
                WriteBits(bytes_.data(), position, value, count);
            }

            std::size_t Position() const {
                return bits_;
            }

            // Appends the end-of-packet marker bit the receiver searches for.
            Bytes Finish() {
                PutBit(true);
                return std::move(bytes_);
            }

        private:
            void PutBit(const bool bit) {
                if ((bits_ & 7) == 0) bytes_.push_back(0);
                if (bit) bytes_.back() |= static_cast<std::uint8_t>(1u << (bits_ & 7));
                ++bits_;
            }

            Bytes bytes_;
            std::size_t bits_ = 0;
        };

        // UNetConnection::ReceivedRawPacket: the highest set bit of the last byte ends the packet.
        bool PacketBits(const Record& record, std::size_t& bits) {
            if (record.length == 0 || record.length > kMaximumPacketBytes) return false;
            std::uint8_t last = record.payload[record.length - 1];
            if (last == 0) return false;
            bits = static_cast<std::size_t>(record.length) * 8 - 1;
            while ((last & 0x80) == 0) {
                last = static_cast<std::uint8_t>(last << 1);
                --bits;
            }
            return true;
        }

        // UNetConnection::ReceivedPacket. Acknowledgement items are skipped.
        bool ParsePacket(const Record& record, std::vector<Bunch>& bunches) {
            bunches.clear();
            std::size_t bits = 0;
            if (!PacketBits(record, bits)) return false;

            BitReader reader(record.payload, bits);
            reader.Read(kPacketIdBits);
            while (!reader.AtEnd()) {
                if (reader.Read(1) != 0) {
                    reader.Read(kPacketIdBits);
                    continue;
                }

                Bunch bunch;
                bunch.begin = reader.Position();
                const bool control = reader.Read(1) != 0;
                bunch.open = control && reader.Read(1) != 0;
                bunch.close = control && reader.Read(1) != 0;
                bunch.reliable = reader.Read(1) != 0;
                bunch.channel = reader.Read(kChannelBits);
                if (bunch.reliable) {
                    bunch.sequenceBit = reader.Position();
                    bunch.sequence = reader.Read(kSequenceBits);
                }
                if (bunch.reliable || bunch.open) reader.Read(kChannelTypeBits);
                reader.Skip(reader.Read(kBunchSizeBits));
                if (reader.Failed()) return false;
                bunch.end = reader.Position();
                bunches.push_back(bunch);
            }
            return !reader.Failed() && reader.Position() == bits;
        }

        // Mirrors the receiver: a channel exists from an opening or reliable
        // bunch until a closing one. Each new life of a channel index gets a
        // new number.
        class ChannelLives {
        public:
            // The life the bunch belongs to, or 0 when its channel is closed.
            std::uint32_t Observe(const Bunch& bunch) {
                Life& life = lives_[bunch.channel];
                if (!life.open && (bunch.open || bunch.reliable)) {
                    life.open = true;
                    ++life.count;
                }
                const std::uint32_t current = life.open ? life.count : 0;
                if (bunch.close) life.open = false;
                return current;
            }

            std::uint32_t OpenLife(const std::size_t channel) const {
                return lives_[channel].open ? lives_[channel].count : 0;
            }

        private:
            struct Life {
                std::uint32_t count = 0;
                bool open = false;
            };
            std::array<Life, kChannelCount> lives_{};
        };

        std::uint32_t Renumber(const std::uint32_t sequence, const std::uint32_t dropped) {
            return (sequence + kSequenceCount - dropped % kSequenceCount) % kSequenceCount;
        }

        // A finished demo: framing intact, frames contiguous from 0, and the
        // header's frame count equal to the last frame.
        bool ReadRecords(const std::uint8_t* bytes, const std::size_t size, Header& header, std::vector<Record>& records) {
            records.clear();
            if (size < kHeaderBytes) return false;
            header.version = ReadUnaligned<std::int32_t>(bytes);
            header.changelist = ReadUnaligned<std::int32_t>(bytes + 4);
            header.frames = ReadUnaligned<std::int32_t>(bytes + 8);
            if (header.frames < 0 || ReadUnaligned<std::int32_t>(bytes + 12) != 0) return false;

            std::size_t offset = kHeaderBytes;
            std::int32_t lastFrame = 0;
            while (offset < size) {
                if (size - offset < kRecordHeaderBytes) return false;
                Record record;
                record.delta = ReadUnaligned<float>(bytes + offset);
                record.frame = ReadUnaligned<std::int32_t>(bytes + offset + 4);
                record.length = ReadUnaligned<std::uint32_t>(bytes + offset + 8);
                offset += kRecordHeaderBytes;
                if (!std::isfinite(record.delta) || record.delta < 0.0f || record.length > kMaximumPacketBytes || record.length > size - offset) return false;
                if (record.frame != lastFrame && record.frame != lastFrame + 1) return false;
                record.payload = bytes + offset;
                offset += record.length;
                lastFrame = record.frame;
                records.push_back(record);
            }
            return !records.empty() && lastFrame == header.frames;
        }

        // Checks what the receiver relies on: every packet parses, packet ids
        // run on by one, and each channel's reliable sequences run on by one.
        bool Verify(const Bytes& clip) {
            Header header;
            std::vector<Record> records;
            if (!ReadRecords(clip.data(), clip.size(), header, records)) return false;

            std::array<std::uint32_t, kChannelCount> sequences{};
            std::vector<Bunch> bunches;
            std::uint32_t expectedId = 0;
            for (const Record& record : records) {
                if (record.length == 0) continue;
                if (!ParsePacket(record, bunches)) return false;
                BitReader reader(record.payload, static_cast<std::size_t>(record.length) * 8);
                if (reader.Read(kPacketIdBits) != expectedId) return false;
                expectedId = (expectedId + 1) % kPacketIdCount;
                for (const Bunch& bunch : bunches) {
                    if (!bunch.reliable) continue;
                    std::uint32_t& last = sequences[bunch.channel];
                    if (bunch.sequence != (last + 1) % kSequenceCount) return false;
                    last = bunch.sequence;
                }
            }
            return true;
        }

        class MappedFile {
        public:
            explicit MappedFile(const std::wstring& path) {
                const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file == INVALID_HANDLE_VALUE) return;

                LARGE_INTEGER fileSize{};
                const bool sized = GetFileSizeEx(file, &fileSize) && fileSize.QuadPart > 0 && static_cast<unsigned long long>(fileSize.QuadPart) <= (std::numeric_limits<std::size_t>::max)();
                const HANDLE mapping = sized ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
                CloseHandle(file);
                if (!mapping) return;

                size_ = static_cast<std::size_t>(fileSize.QuadPart);
                bytes_ = static_cast<const std::uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, size_));
                CloseHandle(mapping);
                if (!bytes_) size_ = 0;
            }

            ~MappedFile() {
                if (bytes_) UnmapViewOfFile(bytes_);
            }

            MappedFile(const MappedFile&) = delete;
            MappedFile& operator=(const MappedFile&) = delete;

            const std::uint8_t* Bytes() const {
                return bytes_;
            }

            std::size_t Size() const {
                return size_;
            }

        private:
            const std::uint8_t* bytes_ = nullptr;
            std::size_t size_ = 0;
        };

        // Writes beside the destination and renames, so the library never lists a partial clip.
        bool WriteFileAtomically(const std::wstring& path, const Bytes& bytes) {
            const std::wstring partial = path + L".part";
            const HANDLE file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;

            bool written = true;
            std::size_t offset = 0;
            while (written && offset < bytes.size()) {
                const DWORD chunk = static_cast<DWORD>((std::min)(bytes.size() - offset, std::size_t{1} << 24));
                DWORD wrote = 0;
                written = WriteFile(file, bytes.data() + offset, chunk, &wrote, nullptr) && wrote == chunk;
                offset += wrote;
            }
            CloseHandle(file);
            if (written && MoveFileExW(partial.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
            DeleteFileW(partial.c_str());
            return false;
        }

        Result Fail(const char* error) {
            Result result;
            result.error = error;
            return result;
        }
    } // namespace

    Result Write(const std::wstring& sourcePath, const std::wstring& outputPath, const int startFrame, const int endFrame) {
        const MappedFile source(sourcePath);
        if (!source.Bytes()) return Fail("The replay file could not be read.");

        Header header;
        std::vector<Record> records;
        if (!ReadRecords(source.Bytes(), source.Size(), header, records)) return Fail("The replay file is incomplete or damaged.");

        // Frame 0 holds the connection setup; it always belongs to the preamble.
        const std::int32_t start = (std::max)(startFrame, 1);
        const std::int32_t end = (std::min)(endFrame, header.frames);
        if (start > end) return Fail("The clip is empty.");

        std::vector<Bunch> bunches;
        ChannelLives prefixLives;
        for (const Record& record : records) {
            if (record.frame >= start) break;
            if (record.length == 0) continue;
            if (!ParsePacket(record, bunches)) return Fail("The replay contains packets this version cannot cut.");
            for (const Bunch& bunch : bunches)
                prefixLives.Observe(bunch);
        }

        Bytes clip;
        clip.reserve(source.Size());
        Append(clip, header.version);
        Append(clip, header.changelist);
        Append(clip, end - start + kFirstClipFrame);
        Append(clip, std::int32_t{0});
        // The empty first record marks the file as a clip.
        AppendRecord(clip, 0.0f, 0, nullptr, 0);

        // Preamble: the bunches of each channel's life that is still open at
        // the cut. Reliable bunches of closed lives are left out, so later
        // sequences on their channel move down by that count.
        std::array<std::uint32_t, kChannelCount> dropped{};
        ChannelLives lives;
        std::uint32_t packetId = 0;
        for (const Record& record : records) {
            if (record.frame >= start) break;
            if (record.length == 0) continue;
            ParsePacket(record, bunches);

            BitWriter packet;
            packet.Put(packetId, kPacketIdBits);
            bool kept = false;
            for (const Bunch& bunch : bunches) {
                const std::uint32_t life = lives.Observe(bunch);
                if (life == 0 || life != prefixLives.OpenLife(bunch.channel)) {
                    if (bunch.reliable) ++dropped[bunch.channel];
                    continue;
                }
                packet.Put(0, 1);
                const std::size_t begin = packet.Position();
                packet.Copy(record.payload, bunch.begin, bunch.end);
                if (bunch.reliable) packet.Overwrite(begin + (bunch.sequenceBit - bunch.begin), Renumber(bunch.sequence, dropped[bunch.channel]), kSequenceBits);
                kept = true;
            }
            if (!kept) continue;
            const Bytes bytes = packet.Finish();
            AppendRecord(clip, 0.0f, 0, bytes.data(), bytes.size());
            packetId = (packetId + 1) % kPacketIdCount;
        }
        AppendRecord(clip, 0.0f, kSentinelFrame, nullptr, 0);

        Result result;
        std::int32_t lastFrame = start - 1;
        Bytes payload;
        for (const Record& record : records) {
            if (record.frame < start) continue;
            if (record.frame > end) break;

            payload.assign(record.payload, record.payload + record.length);
            if (record.length != 0) {
                if (!ParsePacket(record, bunches)) return Fail("The replay contains packets this version cannot cut.");
                WriteBits(payload.data(), 0, packetId, kPacketIdBits);
                packetId = (packetId + 1) % kPacketIdCount;
                for (const Bunch& bunch : bunches) {
                    if (bunch.reliable && dropped[bunch.channel] != 0) WriteBits(payload.data(), bunch.sequenceBit, Renumber(bunch.sequence, dropped[bunch.channel]), kSequenceBits);
                }
            }
            if (record.frame != lastFrame) {
                result.seconds += record.delta;
                lastFrame = record.frame;
            }
            AppendRecord(clip, record.delta, record.frame - start + kFirstClipFrame, payload.data(), payload.size());
        }

        if (!Verify(clip)) return Fail("The clip failed its consistency check and was not saved.");
        if (!WriteFileAtomically(outputPath, clip)) return Fail("The clip could not be written to the replay folder.");
        result.written = true;
        result.frames = end - start + kFirstClipFrame;
        return result;
    }

    bool IsClip(const std::wstring& path) {
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;

        std::uint8_t start[kHeaderBytes + kRecordHeaderBytes]{};
        DWORD read = 0;
        const bool complete = ReadFile(file, start, sizeof(start), &read, nullptr) && read == sizeof(start);
        CloseHandle(file);
        if (!complete || ReadUnaligned<std::int32_t>(start + 12) != 0) return false;
        return ReadUnaligned<float>(start + kHeaderBytes) == 0.0f && ReadUnaligned<std::int32_t>(start + kHeaderBytes + 4) == 0 && ReadUnaligned<std::uint32_t>(start + kHeaderBytes + 8) == 0;
    }
} // namespace ReplayClipFile
