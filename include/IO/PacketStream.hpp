#pragma once

#include "MaoTL/network/detail/stream_buffer.hpp"
#include <QtGlobal>

class QIODevice;

namespace zml::io {
using Packet = maotl::network::packet;

// 单向字节流。每个方向使用独立对象，只在创建线程操作。
// 同一方向选择裸字节或长度分包，调用设备期间禁止重入修改流。
class PacketStream final : private maotl::network::detail::basic_stream_buffer<
                               maotl::network::default_block_size> {
    using Base = maotl::network::detail::basic_stream_buffer<maotl::network::default_block_size>;

public:
    static constexpr auto blockSize = maotl::network::default_block_size;
    static constexpr std::size_t headerSize = sizeof(quint32);
    static constexpr std::size_t defaultMaxPayload = 16 * 1024 * 1024;

    explicit PacketStream(std::size_t maxPayload = defaultMaxPayload);

    using Base::clear;
    using Base::empty;
    using Base::size_bytes;

    // 直接填充尾块，必须配对 commit，未读到数据时 commit(0)。
    using Base::prepare;
    using Base::commit;
    // 直接发送首块的有效区，只消费实际发送的字节。
    using Base::front;
    using Base::consume;

    // 最多一次设备调用，返回实际字节数、0（无进展）或 -1（设备错误）。
    [[nodiscard]] qint64 readSome(QIODevice &device, std::size_t limit = blockSize);
    [[nodiscard]] qint64 writeSome(QIODevice &device, std::size_t limit = blockSize);

    // 小端 uint32 总长含头。出队只返回负载，半包返回 nullopt。
    // 非法长度抛 std::length_error，接收端应终止该流。
    void enqueue(std::span<const std::byte> payload);
    // 类型字节计入负载上限，避免在业务层拼接大包。
    void enqueue(quint8 type, std::span<const std::byte> body);
    [[nodiscard]] std::optional<Packet> popPacket();

private:
    const std::size_t maxPayload_;
};
} // namespace zml::io
