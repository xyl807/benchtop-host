# Benchtop Host

面向台式仪器的 C++17 通信库。支持 Qt 5.12 及以上的 Qt 5 版本和 Qt 6。主机和嵌入式端分别编译，跨 Qt 版本只交换 TCP 报文。无需 WorkstationPlatform、mpu_base 或 MCU 驱动。

| 包 | 入口 | 范围 |
| --- | --- | --- |
| InstrumentProtocol | InstrumentProtocol/FrameCodec.h、Protocol.h、StreamEvents.h | 长度前缀、JSON、请求和错误结构、公共常量 |
| InstrumentClient | InstrumentClient/InstrumentClient.h | 独立 I/O 线程、登录、能力查询、事件、主控续租、重连和数据拉取 |
| InstrumentServer | InstrumentServer/InstrumentServer.h | 双端口、认证、会话绑定、主控互斥、方法注册、事件和数据缓存 |

编解码、客户端及分页缓存取自 uv-spectrophotometer-host 的 upper_api 和 uvc-qt 的 remote_api。服务端监听与分发改为 Qt 事件循环和回调，移除了对 InstrumentControlFacade、ScanDataHub 的依赖。原有 UV 应用无需修改。当前只覆盖公共通信协议，业务方法、旧指令别名、操作就绪检查、任务执行与持久化由各产品实现。

## 链接与部署

默认 `BENCHTOP_BUILD_SHARED=ON`。InstrumentProtocol 始终编译为静态库，分别链接进客户端和服务端。两端互不依赖，运行时无需单独部署协议库。仍需提供匹配的 Qt Core、Network 和编译器运行库。

| 部署端 | Linux 运行库（SONAME） | Windows 运行库 |
| --- | --- | --- |
| 上位机 | libInstrumentClient.so.1 | InstrumentClient.dll |
| 仪器 | libInstrumentServer.so.1 | InstrumentServer.dll |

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
ctest --test-dir build5 --output-on-failure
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
ctest --test-dir build-static --output-on-failure
cmake --install build-static --prefix "$PWD/install-static"
```

动态模式下，直接使用 FrameCodec、buildRequest 等协议函数的应用还需安装 `InstrumentProtocol` 组件，调用 `find_package(InstrumentProtocol CONFIG REQUIRED)` 并链接 `InstrumentProtocol::InstrumentProtocol`。源码集成可在父工程中用 `add_subdirectory` 引入根目录，使用相同的目标名。

## 1.2 主控与恢复

认证成功后为只读。通过 control.getState 查询主控，remoteControlActive 表示有人持有租约，controlGranted 只表示当前会话获权。canAcquire 是申请前的提示，最终以 control.acquire 响应为准。客户端断线后清除授权，重连需重新申请。服务端以 Access::Control 校验每次写操作。

- 服务端线程用 setControlAvailable(false) 暂停新申请，保留当前租约。忙碌时返回 INSTRUMENT_BUSY。
- reclaimLocalControl() 立即收回租约并保留本地控制，有远程主控时发出 stopRequested。emergencyStop() 无条件发出停止请求。本地通过 setLocalControl(false) 放开申请。
- controlChanged 供本机更新锁屏，control.changed 供订阅者刷新。心跳或租约到期会撤权并发出 stopRequested。主动释放、注销、到期前关闭 TCP 只撤权。
- 产品负责实际停机。异步停机时立即暂停新申请，保持界面和写操作受限，确认成功后再恢复。公共库不会直接操作硬件。回归用例见 [tests/control.cpp](tests/control.cpp)。

## 八波长接入示例

可运行的模拟下位机见 [tests/server.cpp](tests/server.cpp)，上位机见 [tests/client.cpp](tests/client.cpp)。示例的 eight.start、eight.sample、eight.point 和 channels 只是测试约定，待具体型号确定波长、单位、通道顺序和结果格式。测试令牌仅限回环模拟。

1. 下位机持有长生命周期的 benchtop::InstrumentServer。设置 ServerConfig.token，默认只监听本机。实机将 address 设为仪器网卡地址。默认控制端口 9000，数据端口 9001。两端将 streams 设置为相同的事件名，例如 {"eight.sample", "eight.point"}。默认值沿用 UV 事件名。
2. 用 registerMethod 注册 instrument.getState 和仪器业务。Access::Read 允许已认证会话读取，Access::Control 要求独占主控。调用 setLocalControl(true) 可以让本地界面接管。业务回调在服务端所属线程执行，应立即返回。耗时操作交给仪器原有工作线程，使用 Qt 队列连接回到服务端线程发布结果。不要阻塞心跳。
3. 上位机持有 benchtop::InstrumentClient，设置 ClientConfig.host、port、token、streams，调用 configure 和 start。等待 phaseChanged 进入 ReadOnly 后再 callAsync。先调用 control.acquire，进入 Ready 后发送控制方法。connectedChanged 只表示 TCP 已连接。登录失败通过 traceRecorded 查看错误码。调用 stop 停止并清空回调。
4. 实时数据调用 appendSample。异步测量先返回包含唯一 taskId 和 state=running 的结果，再调用 appendTaskPoint 追加各点，最后 publish 发送带相同 taskId 的 task.finished 或 task.failed。单台客户端同时跟踪一个测量任务。终态到达后会继续拉取尾页，超时或尾页请求失败时终态数据带 dataIncomplete=true。业务应检查点数和序号，对丢失的数据执行补取或提示。
5. 每任务最多缓存 20000 条，实时流最多 4096 条。过期游标返回 INVALID_PARAM 及 nextOffset。缓存仅在内存中，确认业务已消费后由应用调用 clearTask。跨会话续传、结果归档、task.getResult 和 task.ackResult 由业务注册，不会自动清除历史任务。

## 控制命令

通过 `registerCommand` 注册产品命令，认证后的主控用 `sendCommand` 调用。只读查询仍使用 `registerMethod` 和 `callAsync`。控制权申请、续租和释放沿用 `control.*`。

```cpp
server.registerCommand("eight.start", [](const QJsonObject &args) {
    return startMeasurement(args);
});
client.sendCommand("eight.start", {{"points", 405}}, callback);
```

`system.getCapabilities` 的 commands 数组按名称列出已注册命令，有命令时 capabilities 包含 instrument.command。命令名区分大小写，空名称、首尾空白、空处理器和重复注册会被拒绝。instrument.command 为保留方法。未注册任何命令时该方法不可用。

```json
{"version":"1.0","id":"42","method":"instrument.command","params":{"command":"eight.start","args":{"points":405}}}
```

服务端先检查主控权，再按名称查找处理器，只传入 args 对象，缺省为空对象。未持有主控返回 NO_WRITE_PRIVILEGE，格式错误返回 INVALID_PARAM，未知命令返回 COMMAND_NOT_FOUND。处理器直接返回 Reply，异步任务沿用 taskId 与终态事件。sendCommand 第四个参数 timeoutMs 只限制响应等待时间，超时不会自动取消或重发操作。

## 报文

4 字节大端无符号长度，后接 UTF-8 JSON 对象，正文上限 1 MiB。控制口使用 version、id、method、params 请求，响应携带同一 id、ok 和 result 或 error。订阅事件走 event、seq、data。数据口使用控制会话的 sessionId 执行 stream.attach，通过 stream.pull 分页获取 items 和 nextOffset。控制连接释放后对应数据连接关闭。

服务端默认拒绝空令牌。当前协议使用明文 TCP，部署时按设备配置独立令牌并限制网络访问。默认客户端每 5 秒心跳和续租，服务端超时 10 秒。实际硬件联调前需验证仪器操作权限、本地接管、断网和异常任务恢复。
