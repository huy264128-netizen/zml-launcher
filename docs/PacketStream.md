# 池化块链 I/O

`IO/PacketStream.hpp` 提供 `zml::io::PacketStream`。收、发各建一个对象，在创建线程内操作，不要在设备读写回调中重入修改同一个流。每个线程默认共享块池，每池 256 个 4096 字节块。释放的块可复用，池会保留到管理器销毁。

## 直接读写

对支持无缓冲的设备，在打开时指定 `QIODevice::Unbuffered` 并使用二进制模式。接口不更改设备打开方式，也无法关闭设备自身或操作系统的缓冲。每次 `readSome(device)` 直接读入尾块，`writeSome(device)` 直接写出首块的有效部分，不分配中间字节数组。返回 -1 时处理设备错误，返回 0 时停止本轮操作，由调用方根据设备判断 EOF 或等待下一次就绪。正数仅表示本次传输量，短写后剩余字节留在流中。

接入原生 I/O 时可直接使用以下两对接口。

- `prepare(limit)` 取可写连续区，长度可能小于 limit。读完调用 `commit(n)`，失败或暂时没有数据也要调用 `commit(0)`。提交前不要再次申请或清空。
- `front()` 取只读连续区，写完调用 `consume(n)`。只提交或消费实际完成的字节数。流变更后重新获取视图。

## 按包传输

沿用 MaoTL 的 4 字节小端无符号总长，含包头。默认最大负载 16 MiB，可通过构造参数调整。发送端 `enqueue` 将包头和负载复制进块链，接收端 `popPacket` 切出负载并共享底层块，不拼接整包。

```cpp
zml::io::PacketStream tx, rx;
tx.enqueue(std::as_bytes(std::span("hello", 5)));
// 可写时调用 tx.writeSome(output)，检查返回值，直到 tx.empty()。
// 每次 rx.readSome(input) 有进展后取走所有完整包。
while (auto packet = rx.popPacket()) {
    for (auto segment : *packet)
        handleBytes(segment);
    finishPacket(); // 空负载也会到达这里
}
```

调用 `enqueue(quint8 type, body)` 可在正文前加一个类型字节，免去调用方拼接。类型计入负载上限，接收时是包负载的首字节。示例见 [ZML Host 协议](JniGameRunner.md)。

包只能移动，允许比原流存活更久。遍历得到的分段借用包的内存。半包返回 `std::nullopt`，确认 EOF 后若仍有残留字节则为截断包。非法长度抛出 `std::length_error`，应停止接收该流。单包限制不限制积压字节总数，调用方应及时取包并控制写入队列长度。

底层头文件取自 MaoTL（cce6013），随附 [MIT 许可](../include/MaoTL/LICENSE)。不依赖 Asio。

```sh
cmake -S tests/io -B build/io-tests
cmake --build build/io-tests -j2
ctest --test-dir build/io-tests --output-on-failure
```
