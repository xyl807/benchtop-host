# Benchtop Host 2.0.1

2.0.1 新增逐会话主控审批。服务端在 listen() 前调用 requireControlApproval()，监听 controlRequested 后通过 resolveControlRequest() 答复，收到 controlRequestClosed 时关闭提示。客户端等待审批期间继续发送心跳。请同步更新头文件和动态库并重新编译。

[构建、运行示例与排查](docs/usage.md) · [可运行的 CMake 示例](examples/nexus/CMakeLists.txt)

面向台式仪器的 C++17 通信库。支持 Qt 5.12 及以上的 Qt 5 版本和 Qt 6。主机和嵌入式端分别编译，支持 TCP、串口和 USB 转串口。无需 WorkstationPlatform、mpu_base 或 MCU 驱动。

| 包 | 入口 | 范围 |
| --- | --- | --- |
| InstrumentProtocol | InstrumentProtocol/FrameCodec.h、Protocol.h、StreamEvents.h | 长度前缀、JSON、请求和错误结构、公共常量 |
| InstrumentClient | InstrumentClient/InstrumentClient.h | 独立 I/O 线程、登录、能力查询、事件、主控续租、重连和数据拉取 |
| InstrumentServer | InstrumentServer/InstrumentServer.h | TCP 双端口与串口、认证、会话绑定、主控互斥、方法注册、事件和数据缓存 |

编解码、客户端及分页缓存取自 uv-spectrophotometer-host 的 upper_api 和 uvc-qt 的 remote_api。服务端监听与分发改为 Qt 事件循环和回调，移除了对 InstrumentControlFacade、ScanDataHub 的依赖。原有 UV 应用无需修改。当前只覆盖公共通信协议，业务方法、旧指令别名、操作就绪检查、任务执行与持久化由各产品实现。

## 2.0 通信方式

本节针对 2.0.1 源码。Nexus 的 1.2.0 包仅支持 TCP。新配置改变了 C++ 对象布局，升级时请同步更换头文件和库，重新编译使用方。TCP 报文和默认端口保持不变。

默认构建需要 Qt SerialPort，部署时随应用提供匹配的 Qt5SerialPort 或 Qt6SerialPort 运行库。Linux 并存多套 Qt 时，用 `ldd` 核对 Core、Network、SerialPort 均来自对应 Qt 安装目录，必要时为进程指定 `LD_LIBRARY_PATH`。纯 TCP 环境可以传入 `-DBENCHTOP_ENABLE_SERIAL=OFF`，此时选择串口会失败，不会回退到 TCP。静态构建仍使用 `-DBENCHTOP_BUILD_SHARED=OFF`。Linux 原生测试使用 Python 3 和两对私有伪终端。

### 仪器端

以下对象由应用长期持有，双方使用相同的非空令牌和业务事件名。

```cpp
benchtop::InstrumentServer server;
benchtop::ServerConfig sc;
sc.token = token;
sc.tcpEnabled = true;       // 默认开启，设为 false 可仅启用串口
sc.serialEnabled = true;    // 默认关闭
sc.serial.portName = "/dev/ttyS3";  // 按仪器实际接线填写
sc.serial.baudRate = 115200;
// 按原方式 registerCommand、registerMethod
if (!server.listen(sc))
    qWarning("Cannot start instrument server");
```

TCP 默认仅监听本机。需要对局域网开放时显式设置 sc.address。初次启动时任一启用的通道打开失败都会回滚。运行中串口丢失不影响 TCP，服务端每隔 serial.reopenIntervalMs 尝试重开，默认 3000 ms，设为 0 可关闭重试。选择独立的点对点全双工串口，避免占用 MCU 的 Modbus 端口。此模式不处理 RS485 多站寻址和半双工方向切换。

### 上位机

```cpp
benchtop::InstrumentClient client;
benchtop::ClientConfig cc;
cc.token = token;
cc.transport = benchtop::TransportType::Serial;
cc.serial.portName = "/dev/ttyUSB0"; // Windows 可用 COM3，CDC ACM 可用 /dev/ttyACM0
cc.serial.baudRate = 115200;
client.configure(cc);
client.start();
```

切换连接时先调用 stop()，再 configure() 和 start()。选择 `TransportType::Tcp` 时沿用 host 和 port。两种连接都先进入 ReadOnly，调用 control.acquire 获得主控后再使用 sendCommand。TCP 和串口共享主控、事件和数据缓存。重连后须重新申请主控，不重放断线前的命令。

ClientConfig::fromJsonFile 也接受以下格式，可放在 upperApi 下。

```json
{
  "transport": "serial",
  "token": "replace-me",
  "serial": { "portName": "COM3", "baudRate": 115200, "dataBits": 8,
              "parity": "none", "stopBits": 1, "flowControl": "none", "maxFrameBytes": 4096 }
}
```

- 串口和 USB 转串口使用同一套驱动接口。两端的波特率、校验、停止位、流控和帧上限应一致。固定 8 位数据，parity 支持 none、odd、even，stopBits 支持 1 或 2，flowControl 支持 none 或 hardware。
- 也可用 serial.vendorId、serial.productId（十进制整数）和 serial.serialNumber 筛选 USB 设备。设置任一条件后忽略 portName，每次打开时重新匹配。无匹配或多个匹配均拒绝打开。客户端重试使用 autoReconnect 和 reconnectMaxAttempts 等现有配置。
- 串口帧依次为 AA 55、版本 01、通道 01（控制）或 02（数据）、4 字节大端 JSON 长度、UTF-8 JSON、2 字节小端 CRC-16/MODBUS（覆盖帧头至 JSON 末尾）。除登录外请求携带顶层 sessionId。控制和数据复用一个串口，数据拉取无需另开连接。
- maxFrameBytes 限制 JSON 字节数，范围 512 至 1048576。数据按字节分页，单条记录和命令不能跨帧。控制帧优先于等待中的数据帧。低波特率时应根据帧长调整拉取间隔、超时和心跳。CRC 用于检错，令牌和数据均以明文传输。

## 链接与部署

默认 `BENCHTOP_BUILD_SHARED=ON`。InstrumentProtocol 始终编译为静态库，分别链接进客户端和服务端。两端互不依赖，运行时无需单独部署协议库。仍需提供匹配的 Qt Core、Network 和编译器运行库。

| 部署端 | Linux 运行库（SONAME） | Windows 运行库 |
| --- | --- | --- |
| 上位机 | libInstrumentClient.so.2 | InstrumentClient.dll |
| 仪器 | libInstrumentServer.so.2 | InstrumentServer.dll |

Linux 安装时保留版本文件及其符号链接。Windows 的 DLL 安装到 bin，导入库安装到 lib。使用 CMake 导出目标会自动传递 DLL 导入宏。不同 Qt 版本、平台、编译器和链接模式请使用独立的构建和安装目录。

## 构建和安装

在仓库根目录执行。安装了多个 Qt 5 版本时，用 `-DCMAKE_PREFIX_PATH=/path/to/Qt/5.12.12/gcc_64` 指定要验证的 Qt 5.12 安装目录。两个 Qt 版本使用独立的安装前缀。

```bash
cmake -S . -B build6 -DBENCHTOP_QT_MAJOR=6 -DBENCHTOP_TESTS=ON
cmake --build build6 -j4
cmake --install build6 --prefix "$PWD/install6"
cmake -S . -B build5 -DBENCHTOP_QT_MAJOR=5 -DBENCHTOP_TESTS=ON -DBENCHTOP_OTHER_BUILD="$PWD/build6"
cmake --build build5 -j4
cmake --install build5 --prefix "$PWD/install5"
(cd build5 && ctest --output-on-failure)
```

测试使用本机动态端口。单版本可省略 BENCHTOP_OTHER_BUILD。交叉编译时指定对应工具链，保持 BENCHTOP_TESTS=OFF。配置业务工程时将对应的安装前缀加入 CMAKE_PREFIX_PATH。

```cmake
# 上位机
find_package(InstrumentClient CONFIG REQUIRED)
target_link_libraries(host PRIVATE InstrumentClient::InstrumentClient)

# 下位机
find_package(InstrumentServer CONFIG REQUIRED)
target_link_libraries(device PRIVATE InstrumentServer::InstrumentServer)
```

动态模式可按端安装 SDK，例如只安装仪器端的动态库、CMake 配置和所需头文件。上位机用 `--component InstrumentClient`。

```bash
cmake --install build5 --prefix "$PWD/server-sdk" --component InstrumentServer
```

保留全静态库构建方式，使用同样的 CMake 目标名。静态模式请执行完整安装，CMake 会自动链接 InstrumentProtocol。Qt 自身的链接方式由所选 Qt SDK 决定。

```bash
cmake -S . -B build-static -DBENCHTOP_QT_MAJOR=5 -DBENCHTOP_BUILD_SHARED=OFF -DBENCHTOP_TESTS=ON
cmake --build build-static -j4
(cd build-static && ctest --output-on-failure)
cmake --install build-static --prefix "$PWD/install-static"
```

动态模式下，直接使用 FrameCodec、buildRequest 等协议函数的应用还需安装 `InstrumentProtocol` 组件，调用 `find_package(InstrumentProtocol CONFIG REQUIRED)` 并链接 `InstrumentProtocol::InstrumentProtocol`。源码集成可在父工程中用 `add_subdirectory` 引入根目录，使用相同的目标名。

## 主控与恢复

认证成功后为只读。通过 control.getState 查询主控，remoteControlActive 表示有人持有租约，controlGranted 只表示当前会话获权。canAcquire 是申请前的提示，最终以 control.acquire 响应为准。客户端断线后清除授权，重连需重新申请。服务端以 Access::Control 校验每次写操作。

- 服务端线程用 setControlAvailable(false) 暂停新申请，保留当前租约。忙碌时返回 INSTRUMENT_BUSY。
- reclaimLocalControl() 立即收回租约并保留本地控制，有远程主控时发出 stopRequested。emergencyStop() 无条件发出停止请求。本地通过 setLocalControl(false) 放开申请。
- controlChanged 供本机更新锁屏，control.changed 供订阅者刷新。心跳或租约到期会撤权并发出 stopRequested。主动释放、注销、到期前关闭 TCP 或检测到串口设备断开时只撤权。对端静默时依赖心跳超时。
- 产品负责实际停机。异步停机时立即暂停新申请，保持界面和写操作受限，确认成功后再恢复。公共库不会直接操作硬件。回归用例见 [tests/control.cpp](tests/control.cpp) 和 [tests/serial.cpp](tests/serial.cpp)。

## 示例与产品接口

运行 [示例服务端](examples/nexus/server.cpp) 和 [示例客户端](examples/nexus/client.cpp) 可验证登录、订阅、主控、任务分页、停止和本机接管。按 [快速入门](docs/usage.md) 构建，默认在本机通过 TCP 验证 615 个点，也可使用串口。`demo.*` 只用于这对示例。回归测试 [tests/server.cpp](tests/server.cpp) 和 [tests/client.cpp](tests/client.cpp) 中的 `eight.start` 也仅供测试。实际设备以 `system.getCapabilities` 返回的命令为准。

1. 下位机持有长生命周期的 benchtop::InstrumentServer。设置 ServerConfig.token，默认只监听本机。实机将 address 设为仪器网卡地址。默认控制端口 9000，数据端口 9001。两端将 streams 设置为相同的事件名，例如 {"eight.sample", "eight.point"}。默认值沿用 UV 事件名。
2. 用 registerMethod 注册 instrument.getState 和仪器业务。Access::Read 允许已认证会话读取，Access::Control 要求独占主控。调用 setLocalControl(true) 可以让本地界面接管。业务回调在服务端所属线程执行，应立即返回。耗时操作交给仪器原有工作线程，使用 Qt 队列连接回到服务端线程发布结果。不要阻塞心跳。
3. 上位机持有 benchtop::InstrumentClient，设置 ClientConfig.host、port、token、streams，调用 configure 和 start。等待 phaseChanged 进入 ReadOnly 后再 callAsync。先调用 control.acquire，进入 Ready 后发送控制方法。connectedChanged 只表示传输通道已打开。登录失败通过 traceRecorded 查看错误码。调用 stop 停止并清空回调。
4. 实时数据调用 appendSample。异步测量先返回包含唯一 taskId 和 state=running 的结果，再调用 appendTaskPoint 追加各点，最后 publish 发送带相同 taskId 的 task.finished 或 task.failed。单台客户端同时跟踪一个测量任务。终态到达后会继续拉取尾页，超时或尾页请求失败时终态数据带 dataIncomplete=true。业务应检查点数和序号，对丢失的数据执行补取或提示。
5. 每任务最多缓存 20000 条，实时流最多 4096 条。过期游标返回 INVALID_PARAM 及 nextOffset。缓存仅在内存中，确认业务已消费后由应用调用 clearTask。跨会话续传、结果归档、task.getResult 和 task.ackResult 由业务注册，不会自动清除历史任务。

## 控制命令

通过 `registerCommand` 注册产品命令，认证后的主控用 `sendCommand` 调用。只读查询仍使用 `registerMethod` 和 `callAsync`。控制权申请、续租和释放沿用 `control.*`。

```cpp
server.registerCommand("demo.echo", [&server](const QJsonObject &args) {
    server.publish("demo.notice", args);
    return benchtop::Reply{args, {}};
});
client.sendCommand("demo.echo", {{"message", "hello"}}, callback);
```

`system.getCapabilities` 的 commands 数组按名称列出已注册命令，有命令时 capabilities 包含 instrument.command。命令名区分大小写，空名称、首尾空白、空处理器和重复注册会被拒绝。instrument.command 为保留方法。未注册任何命令时该方法不可用。

```json
{"version":"1.0","id":"42","method":"instrument.command","params":{"command":"demo.echo","args":{"message":"hello"}}}
```

服务端先检查主控权，再按名称查找处理器，只传入 args 对象，缺省为空对象。未持有主控返回 NO_WRITE_PRIVILEGE，格式错误返回 INVALID_PARAM，未知命令返回 COMMAND_NOT_FOUND。处理器直接返回 Reply，异步任务沿用 taskId 与终态事件。sendCommand 第四个参数 timeoutMs 只限制响应等待时间，超时不会自动取消或重发操作。

## 报文

SDK 版本为 2.0.1，JSON 请求仍使用 `"version":"1.0"`。串口帧见上文，串口无需 `stream.attach`。TCP 帧使用 4 字节大端无符号长度，后接 UTF-8 JSON 对象，正文上限 1 MiB。控制口使用 version、id、method、params 请求，响应携带同一 id、ok 和 result 或 error。订阅事件走 event、seq、data。数据口使用控制会话的 sessionId 执行 stream.attach，通过 stream.pull 分页获取 items 和 nextOffset。控制连接释放后对应数据连接关闭。

服务端默认拒绝空令牌。当前协议使用明文传输，部署时按设备配置独立令牌并限制网络访问。默认客户端每 5 秒心跳和续租，服务端超时 10 秒。实际硬件联调前需验证仪器操作权限、本地接管、断网和异常任务恢复。

## 通信日志

客户端在启动前调用 `TrafficLogger::instance().configure(directory)`，示例通过 `--log-dir` 设置目录。日志记录控制请求、响应、超时和推送事件。数据通道的 `stream.attach` 和 `stream.pull` 不在这份日志中。

| 客户端文件 | 记录范围 | 单文件上限 | 备份数 |
| --- | --- | --- | --- |
| `benchtop.log` | 常规通信，含 `control.renew` | 10 MiB | 4 |
| `benchtop-heartbeat.log` | `session.heartbeat` | 5 MiB | 2 |

客户端对 JSON 对象递归处理 `token`、`sessionId`、`leaseId`，键名区分大小写。数组内的对象和自定义业务字段需额外检查，分享日志前请复核敏感信息。

服务端由应用连接以下信号决定如何落盘。[示例](examples/nexus/server.cpp) 的 `--trace` 仅在控制台打印摘要。信号参数可能包含明文凭据，避免直接记录完整报文。

- `requestReceived(id, method, params)` 提供请求标识、方法和参数。
- `responseSent(method, response, latencyMs)` 的耗时从解析请求算到响应进入发送队列，不包含对端接收时间。
- `eventSent(event)` 按成功发送的订阅连接触发，同一事件可出现多次。
