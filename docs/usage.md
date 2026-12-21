# benchtop-host 2.0.1 使用说明

首次联调从源码构建 [仪器端](../examples/nexus/server.cpp) 和 [上位机](../examples/nexus/client.cpp)。两端使用内存中的模拟数据，不需要测量板。`examples/nexus` 目录也支持独立链接已安装的 SDK。已下载 2.0.1 二进制包时，在解压根目录运行下方命令，再按第 1、2 节设置令牌和通信参数。下载链接见第 5 节。

```bash
cmake -S examples/nexus -B build-app -DBENCHTOP_SDK="$PWD"
cmake --build build-app --config Release --parallel 4
```

单配置生成器的程序位于 `build-app/`，多配置生成器通常放在 `build-app/Release/`。源码构建和 SDK 示例构建使用不同目录。

## 1. 从源码跑通 TCP

准备 CMake 3.16+、C++17 编译器、Qt 5.12+ 或 Qt 6 的 Core、Network、SerialPort 开发包。Linux 示例测试还需 Python 3.8+。在仓库根目录执行以下命令。

```bash
cmake -S . -B build-demo -DBENCHTOP_QT_MAJOR=5 \
  -DBENCHTOP_EXAMPLES=ON -DBENCHTOP_TESTS=ON
cmake --build build-demo --parallel 4
(cd build-demo && ctest --output-on-failure)
```

Qt 6 改用 `-DBENCHTOP_QT_MAJOR=6` 和新构建目录。多套 Qt 并存时传 `-DCMAKE_PREFIX_PATH=/path/to/Qt/5.12.12/gcc_64`。只需 TCP 可加 `-DBENCHTOP_ENABLE_SERIAL=OFF`。仅构建示例可省略 `-DBENCHTOP_TESTS=ON`。

在两个终端分别从仓库根目录启动。下面的令牌仅供本机演示。两端必须设置相同的非空值。

```bash
# 终端 A
export BENCHTOP_DEMO_TOKEN=local-demo-only
build-demo/examples/nexus/server --trace
```

```bash
# 终端 B
export BENCHTOP_DEMO_TOKEN=local-demo-only
build-demo/examples/nexus/client --log-dir "$PWD/build-demo/logs"
```

看到 `verified points 615`、`control.release ok` 且客户端以 0 退出，表示正常流程通过。服务端继续运行，按 Ctrl+C 结束。默认监听 `127.0.0.1` 的 9000 和 9001。换端口时服务端传 `--port 19000 --data-port 19001`，客户端传 `--host 127.0.0.1 --port 19000`。客户端通过 `system.getInfo` 发现数据端口。服务端端口设 0 可动态分配。跨机时用 `--bind` 指定仪器的可达 IP，放通两个端口。令牌和数据均为明文，请使用受控网络或加密隧道。

### 观察一次任务

1. 客户端登录进入 `ReadOnly`，查询能力、读取 `instrument.getState`，订阅 `demo.notice`。调用 `control.acquire` 获权后发送 `demo.echo`，检查回显和通知。
2. `demo.start` 返回 `taskId` 和 `state=running`。服务端每 250 ms 追加实时样本 `demo.sample`，每 200 ms 生成一批 205 个 `demo.point`。正常任务共三批。
3. SDK 自动分页拉取，收到 `task.finished` 后继续收尾。客户端核对 `index` 从 0 连续到 614、`value=index*2`、总数和 `dataIncomplete`，然后取消订阅并释放主控。示例服务端在终态后保留任务缓存 30 秒。

### 复现异常和接管

以下命令在 `build-demo/examples/nexus` 下执行，沿用上面的环境变量。客户端各模式互斥。切换服务端参数前先结束原进程。

| 场景 | 服务端 | 客户端 | 预期 |
| --- | --- | --- | --- |
| 只读观察 | `./server --trace` | `./client --observe --log-dir ./logs` | 保持连接，在另一终端运行 `./client` 可看到通知。观察端按 Ctrl+C 退出 |
| 主动停止 | `./server` | `./client --stop` | 首次进度后发出停止命令，终态原因 `stopped` |
| 模拟失败 | `./server` | `./client --fail` | 首批数据后收到 `task.failed`，原因 `demo_failure` |
| 本机接管 | `./server --reclaim` | `./client --reclaim` | 首批后撤回主控，原因 `local_preempt`，约 1.5 秒后重新开放申请 |

短任务可能在首次心跳前结束。让观察端保持连接至少 10 秒，再检查 `logs/benchtop-heartbeat.log` 和 `logs/benchtop.log`。服务端 `--trace` 仅输出请求、响应耗时和事件摘要。详见[通信日志](../README.md#通信日志)。

## 2. 串口和双通道

用一对互连的全双工端口，两端分别填写本地设备名。默认 115200、8N1、无流控。Windows 可将设备名换成 `COM3` 等。不要占用测量板 Modbus 端口。以下仍在示例可执行文件目录运行。

```bash
# A，纯串口
./server --serial /dev/ttyUSB0 --baud 115200 --trace
# B
./client --serial /dev/ttyUSB1 --baud 115200
```

双通道时将 A 改为 `./server --serial /dev/ttyUSB0 --also-tcp --trace`。B 保持不变，另开 TCP 客户端 `./client --observe` 可观察通知。两路共享主控和数据，串口一次只对应一个对端。串口控制与数据共线，无需配置 TCP 数据端口。JSON 配置、USB 设备筛选和重连见[通信方式](../README.md#20-通信方式)。示例从命令行和环境变量读取参数。

Linux 原生构建的 `bench_examples` 使用动态回环端口和私有伪终端，不接触物理串口。可单独运行或替换其中一端的路径进行跨 Qt 版本验证。纯 TCP 构建加 `--tcp-only`。

```bash
python3 examples/nexus/smoke.py build-demo/examples/nexus/server build-demo/examples/nexus/client
```

## 3. 独立使用 SDK

每个进程的 SDK 必须匹配自身的 Qt、架构和编译器 ABI。两端可以使用不同 Qt 版本。升级 1.x 时同步替换头文件和库，清理旧 CMake 缓存并重新编译应用。Linux 动态库 SONAME 已升至 `.so.2`。

```bash
cmake --install build-demo --prefix "$PWD/sdk-demo"
cmake -S examples/nexus -B build-app -DBENCHTOP_SDK="$PWD/sdk-demo"
cmake --build build-app --parallel 4
```

生成 `build-app/server` 和 `build-app/client`，参数与第 1 节相同。仅需一端时设置 `-DBUILD_CLIENT=OFF` 或 `-DBUILD_SERVER=OFF`。SDK 前缀下应直接包含 `include/`、`lib/cmake/`。静态构建使用 `-DBENCHTOP_BUILD_SHARED=OFF` 并完整安装协议库。已有 CMake 工程将安装前缀加入 `CMAKE_PREFIX_PATH`，按需选择对应目标。

```cmake
find_package(InstrumentClient 2.0.1 EXACT CONFIG REQUIRED)
target_link_libraries(host PRIVATE InstrumentClient::InstrumentClient)

find_package(InstrumentServer 2.0.1 EXACT CONFIG REQUIRED)
target_link_libraries(device PRIVATE InstrumentServer::InstrumentServer)
```

### ARM64 仪器

用指向目标 Qt 和 sysroot 的工具链构建。若已有 ARM64 SDK，可直接执行第二组配置和构建命令并调整前缀。

```bash
toolchain=/path/to/aarch64-linux-gnu.cmake
cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DBENCHTOP_QT_MAJOR=5
cmake --build build-arm --parallel 4
cmake --install build-arm --prefix "$PWD/sdk-arm"

cmake -S examples/nexus -B build-arm-app -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
  -DBENCHTOP_SDK="$PWD/sdk-arm" -DBUILD_CLIENT=OFF
cmake --build build-arm-app --parallel 4
readelf -h build-arm-app/server | grep Machine
readelf -d build-arm-app/server | grep InstrumentServer
```

默认动态构建预期为 AArch64 和 `libInstrumentServer.so.2`。部署时保留版本文件及符号链接，例如 `cp -a sdk-arm/lib/libInstrumentServer.so* app/lib/`。在目标机用 `ldd ./server` 检查实际加载路径，按部署目录配置 RUNPATH 或进程级 `LD_LIBRARY_PATH`。

### Windows 工作站

在已配置匹配的 MinGW、Ninja 和 CMake 的 PowerShell 中执行，按本机修改 Qt 路径。两个终端都要设置 Path 和令牌。

```powershell
$qt = 'C:\Qt\6.5.3\mingw_64'
$env:Path = "$qt\bin;$env:Path"
$env:BENCHTOP_DEMO_TOKEN = 'local-demo-only'
cmake -S . -B build-win -G Ninja "-DCMAKE_PREFIX_PATH=$qt" -DBENCHTOP_QT_MAJOR=6 -DBENCHTOP_EXAMPLES=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --parallel 4
# 终端 A
.\build-win\examples\nexus\server.exe --trace
# 终端 B
.\build-win\examples\nexus\client.exe
```

示例会复制所需的 Instrument DLL 到程序旁。发布时还需匹配的 Qt 和编译器运行库。MinGW 与 MSVC 分别构建 SDK。

## 4. 八波长联调与排查

`8w-col-qt` 与 PT901 上位机使用产品命令。通用示例的 `demo.*` 只在示例服务端注册。联调时先确认产品版本和能力列表。

1. 仪器进程设置 `EW_HOST_TOKEN`、`EW_HOST_CONTROL=1`。`EW_HOST_TRANSPORT` 可选 `tcp`、`serial`、`both`，串口配置 `EW_HOST_SERIAL_PORT` 和 `EW_HOST_SERIAL_BAUD`。`EW_MODBUS_MOCK=1` 模拟测量板响应，保留真实上位机通信。工作站连接实际仪器服务时关闭自身模拟器（`simulator.enabled=false`）。
2. 仪器登录、解锁并回到空闲首页。上位机使用相同令牌和 `eight.sample`、`eight.point` 流名。确认 `control.getState` 后申请主控。刚启动时若返回 `NO_SAMPLE`，先检查实时采样是否已经产生数据。
3. 吸光度流程依次执行 `eight.selfCheck`、`eight.configure`、`eight.zero`、`eight.measureAbsorbance`，保留配置返回的 `setupId` 和调零得到的 `zeroId`。异步操作按 `taskId` 用 `eight.getTask` 核对终态，再继续下一步。停止前订阅 `eight.stopFinished`，`eight.stop` 受理后仍需检查事件中的 `ok`。
4. 仪器端由产品写入 `benchtop-server.log` 和 `benchtop-server-heartbeat.log`。与客户端日志按请求 ID 和时间对照。断线重连后重新申请主控，命令超时先查询任务状态，避免重复执行。

| 现象 | 检查项 |
| --- | --- |
| 找不到 SDK 或版本不兼容 | 确认前缀、目标架构和 `lib/cmake` 目录，独立示例要求 2.0.1 |
| 找不到 Qt SerialPort | 安装同版本开发包，或重建纯 TCP SDK |
| `Qt_5.15 not found` | 用 `ldd` 核对 Qt Core、Network、SerialPort 的路径 |
| 登录成功却收不到点 | 检查 TCP 数据端口、流名、任务 ID、终态的 `dataIncomplete` 和点序号 |
| 串口打不开 | 检查设备权限、占用和 USB 筛选条件，双通道启动时任一通道失败都会回滚 |
| `NO_WRITE_PRIVILEGE` 或 `LEASE_DENIED` | 查询 `control.getState`，确认本会话获权且无其他主控 |
| `COMMAND_NOT_FOUND` | 用 `system.getCapabilities` 核对 `commands` 和大小写 |

## 5. Nexus 与旧版下载

[fetch.py](../examples/nexus/fetch.py) 使用 Python 3.8+ 标准库，默认精确查找 2.0.1。找不到包时报告 `SDK not found`，不会自动降级。脚本通过分页查询获取资产，核对 SHA256 后将压缩包写到当前目录。

### 2.0.1 已发布包

| 目标环境 | 下载 | 脚本参数 |
| --- | --- | --- |
| Linux x86_64，Qt 5.12 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/x86linux/qt5.12/benchtop-host-2.0.1-x86linux-x86_64-qt5.12.tar.gz) | `x86linux 5.12` |
| Linux x86_64，Qt 5.15 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/x86linux/qt5.15/benchtop-host-2.0.1-x86linux-x86_64-qt5.15.tar.gz) | `x86linux 5.15` |
| Linux x86_64，Qt 6.5.3 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/x86linux/qt6.5.3/benchtop-host-2.0.1-x86linux-x86_64-qt6.5.3.tar.gz) | `x86linux 6.5.3` |
| Linux ARM64，Qt 5.12 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/armlinux/qt5.12/benchtop-host-2.0.1-armlinux-aarch64-qt5.12.tar.gz) | `armlinux 5.12` |
| Windows x64，Qt 6.5.3，MinGW 13 | [zip](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/windows/qt6.5.3/benchtop-host-2.0.1-windows-x64-mingw13-qt6.5.3.zip) | `windows 6.5.3` |

[2.0.1 SHA256SUMS](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/2.0.1/SHA256SUMS) 可用于手工校验。各包为 Release 动态库，运行时需要对应版本的 Qt Core、Network 和 SerialPort。

```bash
python3 examples/nexus/fetch.py x86linux 5.12
```

旧项目需显式指定版本。

```bash
python3 examples/nexus/fetch.py x86linux 5.12 --version 1.2.0
```

以下表格的脚本参数均需追加 `--version 1.2.0`。这些包只支持 TCP，无法用于本页的 2.0.1 示例。

进入内网 [raw-build-deps / benchtop-host](http://192.168.3.13:8081/#browse/browse:raw-build-deps:benchtop-host)，依次展开版本、平台、Qt 目录。网页地址中的 `#browse` 供浏览器导航。脚本下载使用 `/repository/raw-build-deps/benchtop-host/` 下的文件地址。

### 1.2.0 已发布包

| 目标环境 | 下载 | 脚本参数 |
| --- | --- | --- |
| Linux x86_64，Qt 5.12 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/1.2.0/x86linux/qt5.12/benchtop-host-1.2.0-x86linux-x86_64-qt5.12.tar.gz) | `x86linux 5.12` |
| Linux x86_64，Qt 5.15 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/1.2.0/x86linux/qt5.15/benchtop-host-1.2.0-x86linux-x86_64-qt5.15.tar.gz) | `x86linux 5.15` |
| Linux ARM64，Qt 5.12 | [tar.gz](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/1.2.0/armlinux/qt5.12/benchtop-host-1.2.0-armlinux-aarch64-qt5.12.tar.gz) | `armlinux 5.12` |
| Windows x64，Qt 6.5.3，MinGW 13 | [zip](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/1.2.0/windows/qt6.5.3/benchtop-host-1.2.0-windows-x64-mingw13-qt6.5.3.zip) | `windows 6.5.3` |

手工下载后用 `sha256sum <包名>` 或 PowerShell 的 `Get-FileHash <包名> -Algorithm SHA256` 与 [SHA256SUMS](http://192.168.3.13:8081/repository/raw-build-deps/benchtop-host/1.2.0/SHA256SUMS) 中对应行比对。Nexus 使用 HTTP，包和摘要来自同一服务，请在可信内网使用。
