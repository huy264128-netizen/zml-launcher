#include "IO/PacketStream.hpp"

#include <QIODevice>
#include <QtEndian>

namespace zml::io {
PacketStream::PacketStream(std::size_t maxPayload) : maxPayload_(maxPayload) {
    if (maxPayload > std::numeric_limits<quint32>::max() - headerSize)
        throw std::invalid_argument("packet limit exceeds wire format");
}

qint64 PacketStream::readSome(QIODevice &device, std::size_t limit) {
    auto target = prepare(limit);
    if (target.empty())
        return 0;
    qint64 count;
    try {
        count = device.read(reinterpret_cast<char *>(target.data()), qint64(target.size()));
    } catch (...) {
        commit(0);
        throw;
    }
    commit(count > 0 ? std::size_t(count) : 0);
    return count;
}

qint64 PacketStream::writeSome(QIODevice &device, std::size_t limit) {
    check_owner();
    const auto bytes = front();
    const auto size = std::min(bytes.size(), limit);
    if (!size)
        return 0;
    const auto count = device.write(reinterpret_cast<const char *>(bytes.data()), qint64(size));
    if (count > 0)
        consume(std::size_t(count));
    return count;
}

void PacketStream::enqueue(std::span<const std::byte> payload) {
    if (payload.size() > maxPayload_)
        throw std::length_error("packet payload too large");
    std::array<std::byte, headerSize> header;
    qToLittleEndian(quint32(headerSize + payload.size()), header.data());
    append(header, payload);
}

void PacketStream::enqueue(quint8 type, std::span<const std::byte> body) {
    if (body.size() >= maxPayload_)
        throw std::length_error("packet payload too large");
    std::array<std::byte, headerSize + 1> header;
    qToLittleEndian(quint32(header.size() + body.size()), header.data());
    header.back() = std::byte(type);
    append(header, body);
}

std::optional<Packet> PacketStream::popPacket() {
    check_owner();
    if (size_bytes() < headerSize)
        return std::nullopt;

    // 默认块至少容纳一个包头，只有贴近块尾时需要拼接。
    quint32 length;
    if (front().size() >= headerSize) {
        length = qFromLittleEndian<quint32>(front().data());
    } else {
        std::array<std::byte, headerSize> header;
        std::span<std::byte> remaining(header);
        visit([&](std::span<const std::byte> part) {
            const auto count = std::min(remaining.size(), part.size());
            std::copy_n(part.data(), count, remaining.data());
            remaining = remaining.subspan(count);
            return !remaining.empty();
        });
        length = qFromLittleEndian<quint32>(header.data());
    }
    if (length < headerSize || length - headerSize > maxPayload_)
        throw std::length_error("invalid packet length");
    if (size_bytes() < length)
        return std::nullopt;

    consume(headerSize);
    return extract(length - headerSize);
}
} // namespace zml::io
