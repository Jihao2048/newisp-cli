# newisp 1.1.2 发行说明

- 基线版本：`1.1.0`（提交 `8de2d8f`）
- 本版本提交范围：`8de2d8f`（不含）至本 tag，共 7 次提交
- 文档日期：2026-12-12

---

## 一、概述

本版本修正了两处 **Windows 串口设备识别** 的行为，并把 **hidapi 源码内置** 进项目，使编译产物不再依赖系统中安装的 hidapi。同时补上了持续集成流水线与自动发布。

> **注意版本号**：`1.1.0` 发布时 `CMakeLists.txt` 中的 `VERSION` 仍为 `1.0.0`，因此那版的二进制执行 `newisp version` 显示的是 `1.0.0`。本版本已将其修正为 `1.1.2`，并新增 CI 校验：tag 名称与 `CMakeLists.txt` 版本不一致时发布会直接失败。

---

## 二、主要变更

### 2.1 Windows 串口列表不再显示蓝牙端口

Windows 会为每个已配对的蓝牙设备（耳机、手机、鼠标等）创建 SPP 虚拟串口。这些端口：

- 在 `newisp list` 中占据大量条目，却没有一块开发板在后面；
- 更麻烦的是，**自动选择设备时会把它们计入候选**。当实际只插了一块板子、但系统里存在多个蓝牙串口时，工具会判定"存在多个串口"而拒绝自动选择。

现在按设备实例 ID 的 `BTH*` 枚举器（`BTHENUM`、`BTHMODEM` 等）识别并跳过这类端口，并以设备友好名作为兜底。

这一处理 **只影响列表显示**：显式指定 `-d COM5` 仍然可以打开被过滤掉的端口。

### 2.2 串口显示名改用设备上报的名称

此前，接在微软通用串行驱动（`usbser.sys`）上的端口一律显示为通用的"USB 串行设备"——这个名称来自驱动，与插入了什么设备无关，在英文系统上是 "USB Serial Device"。

现在读取设备向 USB 栈上报的产品名（`DEVPKEY_Device_BusReportedDeviceDesc`），取不到时才回退到驱动名，再回退到设备描述。例如：

| 设备 | 1.1.0 显示 | 1.1.2 显示 |
|---|---|---|
| 自编测试设备 | `USB 串行设备 (COM10)` | `IAS Blaster` |
| STC USB 桥接 | `USB 串行设备 (COM6)` | `STC USB Serial` |

此外，`RefreshSerialPortIdentity()` 不再用同一厂商的 HID 设备名去覆盖已经存在的名称——设备自己上报的名称优先。

### 2.3 hidapi 源码内置

hidapi **0.16.0** 的 hidraw（Linux）与 IOKit（macOS）后端源码已放入 `third_party/hidapi/` 并直接编译进构建。

- 编译产物 **不再依赖系统的 `libhidapi`**，换机器即可运行，无需 `apt install libhidapi-dev` / `brew install hidapi`。
- 仍在用的系统库只有 hidapi 自身依赖的那些：Linux 的 `libudev`，macOS 的 IOKit 与 CoreFoundation。
- Windows 不受影响：其 HID 后端直接调用 `hid.dll` + SetupAPI，本来就不经过 hidapi。

许可证与升级方式见 `third_party/hidapi/README.md`（采用 BSD 许可）。

### 2.4 持续集成与自动发布

新增 `.github/workflows/ci.yml`：

- **Windows（MSVC）** 与 **Linux（GCC）** 两个平台，各编译 **中文 / 英文** 两种语言，共 4 个 job。
- 推送 tag（`1.*`）时自动构建、运行全部测试，并将 **4 个产物** 上传到对应的 GitHub Release。
- 发布前校验 tag 与 `CMakeLists.txt` 中的版本号一致。

---

## 三、产物说明

本版 Release 附带 4 个文件：

| 文件 | 平台 | 语言 |
|---|---|---|
| `newisp-1.1.2-windows-x64-zh-CN.exe` | Windows x64 | 中文 |
| `newisp-1.1.2-windows-x64-en.exe` | Windows x64 | 英文 |
| `newisp-1.1.2-linux-x64-zh-CN` | Linux x64 | 中文 |
| `newisp-1.1.2-linux-x64-en` | Linux x64 | 英文 |

- **Windows**：解压即用，除系统自带的 `setupapi` / `hid.dll` 外无其他依赖。
- **Linux**：已内置 hidapi，但**仍链接系统的 `libstdc++` 与 `glibc`**。按构建环境（Ubuntu 22.04 / GCC 11）实际要求 `GLIBC_2.34` 与 `GLIBCXX_3.4.29`，即 **Ubuntu 22.04、Debian 12 及更新版本** 可直接运行；更旧的发行版（如 Ubuntu 20.04、Debian 11、CentOS）需要自行编译。
- **语言在编译期固定**：一个二进制只输出一种语言，没有运行时切换开关。需要另一种语言请下载对应文件，或自行用 `-DNEWISP_LANG=en` 编译。

---

## 四、已知限制

- Linux 产物未做静态链接，较旧发行版无法直接运行（见上）。
- 蓝牙端口过滤基于设备实例 ID 中的 `BTH*` 前缀。若某厂商驱动把蓝牙串口挂在非标准枚举器下，可能漏过滤；此时设备仍可通过 `-d` 显式指定使用。
- 本次改动未在实体蓝牙串口以外的虚拟串口（如蓝牙串口以外的 USB 转串口模拟器）上逐一验证。
