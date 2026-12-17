# ESP32-C3 开发计划与交接手册

这份手册记录 ESP32-C3 固件的当前进度、串口接线和开发命令，供后续开发交接。

## 当前进度

| 项目 | 已知状态 |
| --- | --- |
| 模块 | ESP32-C3-MINI-1。模块自带 ESP-AT `v4.1.1.0(MINI-1)`，由此前 `AT+GMR` 实测确认。 |
| 原厂 AT 验证 | 手机连过 ESP 热点，分配到 `192.168.10.2`；TCP 服务 `192.168.10.1:8080` 实测能收数据并回 `pong`。正常 AT 模式下，上行有 `+IPD`、下行要 `CIPSEND`，所以计划用自写固件来承担 Wi‑Fi/TCP。 |
| ESP-IDF | 已装 `v6.1.1` 到 `D:\software_config\esp-idf`，PowerShell 7 已验证 `idf.py --version`。ESP32-C3 工具链和 Python 环境也在 D 盘。 |
| 独立工程 | `D:\program_CC\25_esp_test`，目标为 `esp32c3`，当前入口为 `main/softap_main.c`。 |
| Flash | 板上启动日志检测到 4 MB，固件与烧录配置已设为 4 MB，沿用现有单应用分区表。 |
| 板上进度 | 已验证 Hello World 烧录、UART 回显、手机连接 SoftAP、TCP 与串口双向透传，以及热点配置掉电保存和完整密码回读。TCP 客户端断开后，UART1 的 `+ESP:DISCONNECTED` 通知已上板验证。`AT+RESET` 已编译通过，待确认上板验收。 |

## 串口接线与用途

| ESP32-C3 串口 | 接线 | 用途 |
| --- | --- | --- |
| UART0 | 模组 11 脚 RXD（GPIO20），12 脚 TXD（GPIO21） | 沿用原厂下载口接线与 ESP-IDF 标准控制台配置。用于烧录及查看 ESP32 应用和二级 Bootloader 的 `INFO` 日志，日志波特率为 `115200`。 |
| UART1 | GPIO6 RX 接 AT32 UART5 的 PE10 TX，GPIO7 TX 接 AT32 UART5 的 PE11 RX，两端共地 | `115200 8N1`，承载 TCP 双向透传、热点 AT 配置和 ESP 状态通知。 |

后续新增的 MCU 通信功能都放在 UART1。AT32 和外接串口工具都通过 GPIO6/GPIO7 测试 AT 指令。烧录时按实际接线选择 Windows COM 口，COM 编号由 Windows 分配。

- **透传** · 上位机连 `192.168.4.1:8080`，继续收发原业务字节。ESP 与 AT32 之间通过 UART1 的 `01` 帧转发。
- **自定义 AT 协议** · 指令、应答、状态通知和恢复出厂验收步骤见 [ESP32-C3 自定义 AT 指令](ESP32-C3_AT指令.md)。

## 开发命令

在 PowerShell 7 中执行。激活命令前面的点和空格要保留，每个新终端激活一次。目标已经设好，不必每次重新 `set-target`。

```powershell
. 'D:\software_config\esp-idf\activate.ps1'
Set-Location 'D:\program_CC\25_esp_test'
idf.py --version
idf.py build
```

确认好烧录口、模块能进下载模式，并且已记录原 AT 固件的恢复来源或做好备份，再执行下面的命令。`COMx` 要换成 ESP 的实际端口。如模块仍在运行原 AT 固件，烧录会覆盖它。

```powershell
idf.py -p COMx -b 115200 flash monitor
```

烧录前关闭占用同一 COM 口的串口工具；用应用和二级 Bootloader 的日志确认固件正常启动。用 `Ctrl+]` 退出 IDF Monitor。如果 ESP 接在语音板上，先核对是否存在 AT32 和外置串口同时驱动同一 RX 的情况，按接线确认后再烧录。

## 后续验证

- **恢复出厂配置** · 按 [AT 指令文档](ESP32-C3_AT指令.md) 验证 `AT+RESET` 的应答、重启、默认值恢复和断电后回读。
- **AT32 联调** · 第一轮已完成实板初验，`8080` 卡口基础功能、PV/BMS 的 21/109 字节回复及 CRC 已验证。上电读配置和重连查询可按 AT 指令文档复测。
- **第二轮日志联调** · ESP 的 `8081` 接收 AT32 的 `02` 日志，与 `8080` 独立。两端升级后，按 [第二轮日志口验收](ESP32-C3_AT指令.md#第二轮日志口验收) 上板验证。


## AT32 业务联调参考

- AT32 工程根目录：`D:\program_CC\20_VOICE_CHECKPOINT\01_Prg\App\voice_checkpointe_app`。改这边前先读 `AGENTS.md` 和相关层目录规则；工作区已有改动，保留现状。
- AT32 当前 UART5：`PE10 = TX`、`PE11 = RX`，`115200 8N1`，无硬件流控，见 `project/src/wk_usart.c` 的 `wk_uart5_init()`。连接时按实际原理图确认 ESP 的 RX/TX 对端、共地和电平。**AT32 的 PE10/PE11 不是 ESP 端 GPIO 编号。**
- `PE12` 是 `EXOUT_EN3_PE12_PIN`，板级绑定为 `BOARD_GPIO_WIFI_POWER_EN_PIN`；当前工作区的 `project/src/wk_gpio.c` 在初始化时把它置高。这是 AT32 代码状态，不代表已经实测该脚或模块电源。
- `project/src/log_uart_port.c` 目前持有 UART5 的日志输出和中断。接业务前先统一 UART5 发送出口，保留 `plat_log_*` 的调用方式，避免 Logger 和业务各自往 UART 写裸字节。细节见 `.agents/logging.md`。
- 现有卡口协议已有共用入口，RS485 从机与 4G 已板测，ESP 侧卡口协议待联调。可从 `02_Service/comm_protocol_service.*`、`06_Component/Protocol/proto_rx.*` 和 `99_Doc/卡口多串口接入.md` 查实现。ESP 到 MCU 的串口封装应在通讯入口剥掉，里面的业务数据交给现有协议层。

## 本机官方例程

相对于 `D:\software_config\esp-idf\v6.1.1\esp-idf`，以下目录均已确认存在。参考或复制到自己的工程，不直接修改 SDK。

- `examples/get-started/hello_world`：编译、烧录与看日志。
- `examples/peripherals/uart/uart_echo`：UART 收发。
- `examples/wifi/getting_started/softAP`：手机连接 ESP 热点。
- `examples/protocols/sockets/tcp_server`：TCP 服务和回显。

## 可直接贴到新会话的开场

> 请读取 `D:\program_CC\25_esp_test\ESP32-C3_开发交接手册.md`，按“当前进度”和“串口接线与用途”继续。UART0 沿用原厂下载口接线及 ESP-IDF 标准控制台配置，UART1（GPIO6 RX、GPIO7 TX）接 AT32 UART5，负责 TCP 双向透传。自定义指令和状态通知见同目录的 `ESP32-C3_AT指令.md`。Windows 工具使用 PowerShell 7，临时文件放 `D:\codex-temp`。
